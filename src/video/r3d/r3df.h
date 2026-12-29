/* r3df: the fast 3D rasteriser mode (M5 stage 2, DEVNOTES "3D rasteriser fast mode (r3df)"). DraStic's structure
 * (DESIGN 2.3 "3D raster") in integer C with ARM asm kernels: the whole frame is rasterised in one batch when its
 * first line is asked for, in 4-line bands, polygons binned once and walked polygon by polygon inside a band, span
 * kernels chosen once per polygon class, perspective by the 8-bit factor exactly every 8 pixels with linear steps
 * between, a decoded-texture cache, edge marking and fog as flagged passes, no anti-aliasing. Checked against the
 * exact rasteriser (r3d, AA masked) by image-difference limits, not bit identity. No float, no 64-bit division. */
#ifndef R3DF_H
#define R3DF_H
#include <stdint.h>
#include "r3d.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Mode switch (headless r3d=exact|fast|oracle; the frontend's option later): 0 = exact (r3d, NooDS bit-exact),
 * 1 = fast (r3df), 2 = exact with DISP3DCNT bit 4 (anti-aliasing) masked: the image-difference oracle */
enum { R3D_MODE_EXACT = 0, R3D_MODE_FAST = 1, R3D_MODE_ORACLE = 2 };
extern int nds_r3d_mode;
/* 1 = count what the fast mode cannot see (texture/palette bytes and VRAM mappings changed between the batch and
 * the frame's last line): re-hashes the frame's textures at line 191. Off by default (costs a second hash) */
extern int nds_r3d_watch;
/* counters (cumulative; r3df_stats_print prints them) */
typedef struct r3df_stats {
    uint32_t frames, rerenders;          /* batches; register changes after the batch -> bands re-rendered */
    uint32_t scanFrames;               /* dense Z batches drawn with packed rows */
    uint32_t polys, polyLines, spans, edgeMarkPx, fogPx;
    uint32_t texLookups, texHits, texDecodes, texMismatch, texOverflow, texUncached, texResets;
    uint32_t texBytesHashed, texBytesDecoded;
    uint32_t midTexChange, midMapChange; /* nds_r3d_watch: frames whose textures changed after the batch */
    uint32_t arenaUsed, arenaPeak, arenaSize;
    uint32_t classPx[16], classSpans[16]; /* by R3DF_CLS_* */
    uint32_t walkDiff;                    /* R3DF_WALK_CHECK builds: lines whose band-walker span differs from the reference */
    /* counting builds (PC, r3dstats=1): the band walker's work by path. wkBands: polygon-band visits; wkSegs: side
     * pairs made; wkLines[]: polygon-lines by what draws them: 0 the shared-rows run (ARM builds), 1 the direct
     * single-pass kernels from the general loop, 2 the perspective table kernel, 3 the linear one, 4 r3df_draw_span,
     * 5 crossing sides (the reference walk), 6 no visible span; wkPx[]: their pixel visits */
    uint32_t wkBands, wkSegs, wkLines[7], wkPx[7];
    /* polygon-lines by the segment's sides: bit 0 a horizontal or X-major side, bit 1 a linear (constant-W) side,
     * bit 2 Gouraud, bit 3 W-buffered, bit 4 untextured */
    uint32_t wkKind[32];
    /* the stepping walker: polygon-lines it made, by what drew them (0 a single-pass kernel, 1 the perspective
     * table kernel, 2 the linear one, 3 nothing visible), and the lines left to the band walker (0 the polygon
     * is not the stepping walker's or it is off, 1 a side or a line is not) */
    uint32_t w2Lines[6], w2Back[2];
    uint32_t occW[8], occLost[8][2], occSkip[8], edgeGroups[5]; /* (r3dstats=1: the occlusion and edge-group probes) */
    uint32_t specialWhy[8];               /* special-class polygons by reason: equal, wrap, uncached, tex32, decal, toon, highlight */
    uint32_t linesPoly;                   /* lines inside the line range of at least one polygon (summed over batches) */
    uint32_t linesDrawn;                  /* lines where a kernel was given at least one pixel */
} r3df_stats;
extern r3df_stats r3df_st;

enum {
    R3DF_CLS_FLAT = 0,     /* untextured, opaque */
    R3DF_CLS_TEX_FLAT,     /* textured, flat vertex colour, opaque */
    R3DF_CLS_TEX_GOUR,     /* textured, Gouraud, opaque */
    R3DF_CLS_GOUR,         /* untextured Gouraud, opaque */
    R3DF_CLS_TRANS,        /* translucent (polygon alpha < 31 or A3I5/A5I3) */
    R3DF_CLS_MASK,         /* shadow mask */
    R3DF_CLS_SHADOW,       /* shadow */
    R3DF_CLS_SPECIAL,      /* decal, toon/highlight, depth-equal, wireframe, complex wrap, uncached texture */
    R3DF_CLS_COUNT
};

/* heap: the texture cache arena (bytes), allocated once at open (checked), freed at close */
#define R3DF_ARENA_DEFAULT (640 * 1024)
int r3df_open(uint32_t arenaBytes); /* 0 ok, -1 no memory (fast mode then falls back to exact) */
void r3df_close(void);
int r3df_ready(void);
const void *r3df_arena_at(uint32_t *bytes);   /* (raster-census: where the arena is, for headless memlog=1) */

/* The colour layer the fast mode hands out (r3d4, DEVNOTES "3D drawing when little is drawn"), one per renderer
 * (Gpu3DRenderer::fastOut, reached through r3d_ctx.out). A line no polygon drew a pixel on is uniform: its 256 words
 * all equal `u`, it is not written into fb[0], and Gpu3DRenderer::getLine hands out `row` (256 copies of u) for it
 * (uni[line] = 1; the 2D engine reads uni[] too: g2d_engine.d3uni). A line that was drawn is in fb[0], which holds
 * key[line] outside [lo, hi) of that row when keyOk[line], so the next frame rewrites only what changed. Zeroed =
 * every line in fb[0], nothing known about its words (the state after r3df_out_reset) */
typedef struct r3df_out {
    uint32_t row[256];     /* the uniform line */
    uint32_t u;            /* its word, when rowOk */
    uint8_t rowOk;
    uint8_t uni[192];      /* 1: line l is `row` */
    uint8_t cov[192];      /* 0: unknown, 1: has alpha==0, 2: all alpha!=0 (some <63), 3: all alpha==63 */
    uint8_t keyOk[192];    /* fb[0] row l holds key[l] outside [lo[l], hi[l]) */
    uint8_t palette; /* uses the former alignment byte before lo; see below */
    uint16_t lo[192], hi[192];
    uint32_t key[192];
} r3df_out;
/* forget what fb[0] holds (it was written by something else: the exact mode, a test): every line from fb[0] again */
void r3df_out_reset(r3df_out *o);
/* With palette set, fb[0] starts with 192 rows of 128 words containing
 * pairs of 16-bit indices, left in the low half, followed by up to 1024
 * RGBA words. Resolve in place before a regular pixel reader. */
#define R3DF_PALETTE_OFFSET (128 * 192)
extern int r3df_scan_palette;
void r3df_out_unpack(r3df_out *o, uint32_t *fb0);
/* write the uniform lines into fb[0] (for readers of the whole layer: tests, the headless layer3d dump) */
void r3df_out_materialise(r3df_out *o, uint32_t *fb0);
/* tests (tests/suites/r3df): 0 = the stage-3 path (every line cleared, finished and copied: the reference the
 * sparse path is checked against), 1 = the sparse path (the default) */
extern int r3df_sparse;
/* the stepping walker (r3df_raster.c, "the stepping walker"): 1 (default) on, 0 every polygon by the band walker;
 * the pictures are the same either way (headless: r3dwalk2=0). Bits 4 and up switch the general stepping walker
 * (r3df_walk3.h) or one of its classes off (r3dwalk2=17: the general walker off, 33: its Gouraud polygons, ...) */
extern int r3df_walk2;
#define R3DF_W3_OFF      0x10 /* the general walker (W-buffered polygons, r3df_frame's w3on; Z-buffered ones that r3d6's
                                 * assembler and r3df_small_lines_arm do not take, r3dx_small.c) */
#define R3DF_W3_NOGOUR   0x20 /* Gouraud polygons */
#define R3DF_W3_NOXMAJ   0x40 /* X-major sides */
#define R3DF_W3_NOSHADOW 0x80 /* shadows and their masks */
#define R3DF_W3_NOCLIP   0x800 /* (tests) a translucent span with hidden ends to r3df_draw_span, not r3df_w3_clip_arm */
#define R3DF_W3_ONLY     0x200 /* (tests) r3d6's walker off: every polygon the general walker's */
#define R3DF_SMALL_OFF   0x400 /* perf/small-poly: the small-polygon path off (r3df_raster.c r3df_small_poly: a
                                 * polygon-band of at most R3DF_SMALL_LINES lines in the frames without a walker made by
                                 * the per-line walk's formulas and the band walker's line body). The pictures are the same
                                 * either way (headless: r3dwalk2=1025 off, r3dwalk2=0001 on, equal lengths for an A/B) */
#define R3DF_SMALL_LINES 8
/* rfin: frames with edge marking, alpha blending and no fog draw their colour straight into fb[0]'s rows (no copy
 * from the ring; the line's coverage from its attribute words in the edge-marking pass): 1 (default) on, 0 every
 * frame through the ring and the copy; the output is the same either way (headless: r3ddirect=0) */
extern int r3df_direct;
/* dec06 rastcuts: exact cuts, each with its bit so that on and off can be measured in one binary (headless
 * r3dcuts=MASK; default all on). The pictures, records and state are the same either way */
extern int r3df_cuts;
#define R3DF_CUT_FUSE 0x10 /* prepare packed jobs directly from projected vertices */
#define R3DF_CUT_ORDER 0x8 /* bounded front-to-back order inside packed bands */
#define R3DF_CUT_SCAN 0x4  /* dense indexed Z scenes, r3df_scan.h, r3dcuts=3 to compare */
#define R3DF_CUT_BIAS 0x1  /* item 2: r3df_p1_z_eqw_arm's remainder kept biased (rem - den) */
#define R3DF_CUT_SOLID 0x40 /* not a switch: r3df_frame_open's, the frames in which lines are proved opaque (EXP-0118) */
#define R3DF_CUT_ROWS 0x400 /* rows cleared as the drawn ranges grow (r3dx_rows.c, EXP-0118) */
#define R3DF_CUT_LAZY 0x80 /* not a switch: r3df_prep_rows's, the bands of R3DF_CUT_ROWS where it does */
#define R3DF_CUT_FOG 0x200   /* the fog pass only on the lines of polygons with fog (r3dx_bands.c, EXP-0118) */
#define R3DF_CUT_CLEAR 0x100 /* opaque spans outside a line's drawn range without a depth test (r3df_int.h R3DF_OVER, EXP-0118) */
#define R3DF_CUT_FAR 0x20  /* not a switch: r3df_frame_open's, the frames of R3DF_CUT_CLEAR whose clear plane is behind everything */
#define R3DF_CUT_WPASS 0x2 /* dec11 wpass: the white W-buffered textured spans (8/16-bit indices, no flip) in one pass
                            * (r3df_span.c spw_white, r3df_spw_arm.S) instead of k2_body's two; r3dcuts=1 turns it off */
/* raster-mem: where the packed scan path (r3df_scan.h) keeps its depth ring and translucent ID rows (scan_rows):
 * a block of R3DF_ROWS_BYTES at a 4 KB page boundary that the core gives at every open and reset (noods_core.cpp
 * new_core: the page-aligned block in the Core's tail, devices.h noods_rows_block), which level 2 of the on-chip SRAM
 * mover maps like the Core's other data pages (interp_glue.cpp sram_regions2); NULL (tests, no open core, headless
 * r3drows=0): the rows inside the line ring as before. Scratch: every word a batch reads it wrote first in the same
 * batch; never saved. The picture is the same either way. */
#define R3DF_ROWS_BYTES 8192u
void r3df_set_rows(void *block);
void *r3df_rows(void);
/* Rasterise the frame described by c (lists, registers, slots; c->fb[0] receives the colour words exactly as
 * Gpu3DRenderer::framebuffer[0] holds them) from band (firstLine / 4) down to line 191, finish passes included */
int r3df_frame(const r3d_ctx *c, int polyCount, int firstLine); /* returns R3DF_USES_* */
int r3df_same_textures(const r3d_ctx *c); int r3df_same_textures_now(const r3d_ctx *c); /* (_now: r3dx_texgen.c) */
/* r3df_frame and r3df_same_textures_now for a Gpu3DRenderer's own r3d_ctx (r3dx_vram.cpp) */
int r3dx_frame(const r3d_ctx *c, int polyCount, int firstLine); int r3dx_same_textures(const r3d_ctx *c);
/* Memory's VRAM banks (vramA on) and their mapping changes by bank (nds_vram_gen), or 0: r3dx_texgen.c. Not in r3d_ctx: that
 * is a member of Core, and every member behind it would move (its code, too) */
extern struct r3df_vram { const uint8_t *banks; const uint32_t *gen; } r3df_vram;
extern uint32_t r3df_texknown[2]; /* textures not hashed again; r3dwatch=1 on the PC: those that had changed */
#define R3DF_USES_UNCACHED 2
#define R3DF_USES_TOON 1 /* a toon/highlight polygon was drawn: the toon table matters */
/* nds_r3d_watch: called at the frame's last 3D line; compares the frame's texture sources with the batch's */
void r3df_watch_end(const r3d_ctx *c, uint32_t mapGenBatch, uint32_t mapGenNow);
/* drop every cached texture (state load, reset: the cache is derived state) */
void r3df_invalidate(void);
void r3df_stats_print(void);

/* ---- kernel interface (r3df_span.c C references, r3df_arm.S) ---- */
typedef struct r3df_kspan {
    /* per pixel stepped values, 32-bit fixed point; the kernel steps them n times */
    /* linear spans: every value stepped (S/T texel << 16, D depth << 8, R/G/B 6-bit value << 15), steps rounded up
     * so the floors are NooDS's interpolateLinear ones.
     * perspective spans: drawPolygon's 8-bit factor f = floor(num / den) tracked exactly per pixel (num and den
     * are linear in x: den += dden, r += c, while (r >= den) f++, r -= den, c -= dden), and S/T, the W depth and
     * the colour are value0 + delta * f (S = s0 << 12, dS = (s1 - s0) << 4: texel = (S + dS * f) >> 16, exactly
     * NooDS's interpolateFactor(f, 8, ...) >> 4; W depth (we0 << 8 + (we1 - we0) * f) >> 8); Z depth stepped */
    int32_t S, T, dS, dT;
    uint32_t D, dD;             /* W: (W << 8) at f = 0 and W1 - W0 (perspective) or stepped; Z: z << 8 stepped */
    int32_t R, G, B, dR, dG, dB;
    int32_t q, r, den, c, dden, m; /* perspective factor; m: the last increment (a guess for the next) */
    uint32_t n;                 /* pixels */
    int32_t *dp;                /* depth of the first pixel in its line block: attributes at dp + 256 (words), the colour
                                 * at co bytes from it (below) */
    uint8_t *st;                /* stencil band */
    const uint8_t *tex8;        /* decoded texture (8-bit index), or (16-bit index) */
    const uint16_t *tex16;
    const uint32_t *tex32;      /* decoded texture (RGBA6 words) */
    const uint32_t *lut;        /* 256 RGBA6 words for tex8 */
    uint32_t maskS, maskT, shT; /* texel address = ((t & maskT) << shT) + (s & maskS) */
    uint32_t fbS, fbT;          /* R3DF_KF_FLIP: the size bit of a flipped repeating axis, else 0 */
    int32_t loS, hiS, loT, hiT; /* R3DF_KF_FLIP: the clamp range of a clamping axis, else INT32_MIN..INT32_MAX */
    uint32_t color;             /* flat RGBA6 colour (alpha in bits 18-23) */
    uint32_t attr;              /* attribute value for an opaque write (id, fog, edge) of an edge pixel */
    uint32_t attrI;             /* the same for an interior pixel: index i in [e0, e1) */
    int32_t e0, e1;
    uint32_t polyId, fogBit;    /* translucent writes */
    uint32_t dsh, dlsh;         /* depth = (D >> dsh) << dlsh */
    uint32_t flags;             /* R3DF_KF_* for the generic kernel */
    uint32_t onlyTrans;         /* hidden edge: only translucent pixels with alpha blending on */
    const struct r3df_poly *poly;
    const uint8_t *rowFlags; /* optional indexed texture row properties */
    /* (rfin) the colour word of a pixel: co bytes from its depth word. -1024 (the ring's colour plane, lblk) or, in a
     * frame drawn straight into the output (r3df_direct), the distance from the line's depth row to its fb[0] row */
    intptr_t co;
    uint32_t over; /* not 0: a span over the clear plane (R3DF_CUT_CLEAR); r3df_u_white_*w_f zeroes it (r3dx_unflip.c) */
    uint32_t dsk;  /* 8: a dsh the assembler W kernels take, 8 or 12 (and more than 8 else): R3DF_DSK. The kernels' own test (r3df_span.c)
                    * stays the comparison with 8 that their profile and size are from */
} r3df_kspan;
#define R3DF_DSK(dsh) (8u | ((dsh) & 16u))

/* generic kernel flags */
#define R3DF_KF_TEX8    0x0001
#define R3DF_KF_TEX32   0x0002
#define R3DF_KF_GOUR    0x0004
#define R3DF_KF_TRANS   0x0008   /* translucent pixels possible */
#define R3DF_KF_BLEND   0x0010   /* DISP3DCNT bit 3 */
#define R3DF_KF_MOD     0x0000
#define R3DF_KF_DECAL   0x0020
#define R3DF_KF_TOON    0x0040
#define R3DF_KF_HIGHL   0x0080
#define R3DF_KF_MASK    0x0100   /* shadow mask */
#define R3DF_KF_SHADOW  0x0200
#define R3DF_KF_EQUAL   0x0400   /* depth test equal */
#define R3DF_KF_WBUF    0x0800   /* margin 0xFF instead of 0x200 */
#define R3DF_KF_NEWD    0x1000   /* translucent writes depth */
#define R3DF_KF_WRAPX   0x2000   /* complex wrap (flip / clamp) */
#define R3DF_KF_WHITE   0x4000   /* modulate by white, alpha 31: the texel as it is */
#define R3DF_KF_UNCACHED 0x8000  /* texture read from VRAM per texel */
#define R3DF_KF_PERSP   0x10000  /* S/T from the per-pixel 8-bit factor (else stepped linearly) */
#define R3DF_KF_TEX16   0x20000  /* 16-bit indices (4x4 with many palette sets) */
#define R3DF_KF_FLIP    0x40000  /* flip and clamp: s = ~s where s & fbS (repeat with flip), then s clamped to [loS, hiS]
                                    * (clamping axes; INT32_MIN/MAX on repeating ones), then the masks */
#define R3DF_KF_DIV     0x80000  /* perspective spans that are R3DF_WIDE (r3df_int.h): the factor divided per pixel as NooDS
                                    * does (q = x - x1, den = width, c / dden = the edge W values; generic kernel only) */
#define R3DF_KF_OPAQUETEX 0x100000 /* decoded texture has no alpha-0 entries in its LUT (skips per-pixel alpha test) */
#define R3DF_KF_NOEND   0x200000 /* caller discards stepped end-state k->q/r/den/c/m/D after kernel return */
#define R3DF_KF_ANYTEX  (R3DF_KF_TEX8 | R3DF_KF_TEX16 | R3DF_KF_TEX32 | R3DF_KF_UNCACHED)

typedef void (*r3df_kernel_fn)(r3df_kspan *k);
void r3df_k_generic(r3df_kspan *k);
/* the specialised C references (also what the asm kernels must equal): r3df_ktab[class][index width][span kind]
 * for the textured opaque/translucent classes (span kind 0 linear, 1 perspective Z-buffer, 2 perspective
 * W-buffer)[flip], plus the untextured ones */
enum { R3DF_KB_WHITE = 0, R3DF_KB_MOD, R3DF_KB_GOUR, R3DF_KB_TRANS, R3DF_KB_TRANS_ND, R3DF_KB_COUNT };
extern const r3df_kernel_fn r3df_ktab[R3DF_KB_COUNT][2][3][2]; /* [..][flip] */
extern const r3df_kernel_fn r3df_ktab_ref[R3DF_KB_COUNT][2][3][2]; /* the single-pass references */
extern const uint32_t r3df_ktab_flags[R3DF_KB_COUNT];
void r3df_k_flat_c(r3df_kspan *k);        /* untextured flat opaque, linear or Z */
void r3df_k_flat_pw_c(r3df_kspan *k);     /* the same, perspective W */
void r3df_k_mask_c(r3df_kspan *k);        /* shadow mask (depth less) */
void r3df_k_mask_pw_c(r3df_kspan *k);
void r3df_k_shadow_c(r3df_kspan *k);      /* shadow (untextured, flat), blending on */
void r3df_k_shadow_pw_c(r3df_kspan *k);
/* the uncached texel read (exact readTexture) for the generic kernel */
uint32_t r3df_tex_read_vram(const r3d_ctx *c, const r3d_poly *p, int s, int t);

/* tests: run one kernel on a span made by the caller (kernel index 0..4: white, mod, gour, flat, mask; asm=1 the
 * ARM version where there is one) */
int r3df_test_kernel(int which, int useAsm, r3df_kspan *k);
/* the band walker against the per-line walk on c's polygons, bands from line `first` (r3df_raster.c); returns
 * the number of differing lines */
int r3df_test_walk(const r3d_ctx *c, int count, int first);
int r3df_test_walk2(const r3d_ctx *c, int count, int first, int mode, const uint32_t *kf, long *made);
int r3df_test_walk3(const r3d_ctx *c, int count, int first, int mode, const uint32_t *kf, long *made);
int r3df_test_walk3_white(const r3d_ctx *c, int count, const uint8_t *tex8, const uint16_t *tex16, const uint32_t *lut, long *made);
/* perf/small-poly: the small-polygon path against the band walker on c's polygon-bands of at most maxLines lines, the
 * kernel calls recorded (made[0] calls, made[1] lines); returns the bands that differ (-1 in the calculator build) */
int r3df_test_small(const r3d_ctx *c, int count, int first, int maxLines, const uint32_t *kf, long *made);
/* the stepping walker's polygon test from the classified flags against w2_bits (rfin); returns the differing ones */
int r3df_test_w2class(const r3d_ctx *c, int count);
/* tests (rfin): the output state of the last frame r3df_frame drew (its r3d_ctx.out), and whether it was drawn
 * straight into fb[0] */
const r3df_out *r3df_test_last_out(int *direct);

#ifdef __cplusplus
}
#endif
#include "r3df_lcd.h"
#endif
