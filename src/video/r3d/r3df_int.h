/* r3df internals shared by r3df_raster.c, r3df_span.c and r3df_tex.c */
#ifndef R3DF_INT_H
#define R3DF_INT_H
#include "r3df.h"
#include "../../common/wrap.h"
#define R3DF_INLINE static inline __attribute__((always_inline))
/* EXP-0118: new code of the profiled units: behind all that was there (cold_tail_*.ld .palextx) */
#if defined(__arm__)
#define R3DF_PALEXTX __attribute__((noinline, section(".palextx")))
#else
#define R3DF_PALEXTX __attribute__((noinline))
#endif
#define R3DF_BIT(i) (1U << (i))
/* per-span and per-pixel counters: PC builds (r3dstats=1); compiled out of the ARM builds the bench measures */
#if !defined(__arm__) || defined(R3DF_COUNT)
#define R3DF_CNT(x) (x)
#define R3DF_COUNTING 1
#else
#define R3DF_COUNTING 0
#define R3DF_CNT(x) ((void)0)
#endif

enum { R3DF_TEX_NONE = 0, R3DF_TEX_IDX8, R3DF_TEX_RAW32, R3DF_TEX_IDX16 };
typedef struct r3df_tex {
    uint32_t k0, k1, k2;   /* key: address | format << 24 | transparent0 << 28, palette address, sizeS | sizeT << 16 */
    uint32_t hash;         /* of the source bytes at decode */
    uint32_t frame;        /* last frame the hash was checked */
    uint32_t palLo, palHi; /* 4x4: the palette byte range the blocks read (relative to the palette address) */
    uint8_t kind, shT, opaque;
    uint16_t nsets;        /* 4x4: the palette sets' words (their 8 palette bytes are what the hash covers) */
    uint16_t lutN;         /* IDX8: reachable LUT entry count (4, 16, 256, or 4*nsets/ncol for 4x4) */
    const uint8_t *rowFlags; /* bit 0: single colour; bit 1: all texels opaque */
    const uint16_t *sets;
    void *data;            /* uint8_t[] (IDX8), uint16_t[] (IDX16: 4x4 with more than 64 palette sets) or uint32_t[]
                            * (RAW32), sizeS * sizeT texels, row-major */
    const uint32_t *lut;   /* IDX8: 256 RGBA6 words; IDX16: 4 per palette set */
    uint32_t slots, epoch;   /* r3dx_texgen.c: the VRAM slots its hash reads, and when it was last known to hold */
} r3df_tex;

#define R3DF_TEX_ENTRIES 512
#define R3DF_TEX_MAX (256 * 256) /* texels; a larger texture is read from VRAM */
/* The palette sets a 4x4 texture may have: one per block, in the largest one. r3df_decode must not give up on a
 * texture for any reason but a full arena: r3df_tex_get takes a failure for one and empties the whole cache, on every
 * frame that uses the texture (EXP-0118: a limit of 1,536 sets cost sm64ds 42 ms a frame). r3df_tex.c is profiled and
 * GCC checks the profile by line: keep the functions there on their lines. */
#define R3DF_TEX_SETS (R3DF_TEX_MAX / 16)
#ifdef V35_LIVE
extern const r3df_tex *const strip_tex_entries;
extern uint16_t strip_tex_ids[R3DF_TEX_ENTRIES];
extern int strip_tex_dirty;
#endif

void r3df_tex_frame_begin(const r3df_out *output);
void r3df_tex_frame_open(const r3d_ctx *c); /* r3dx_texgen.c: the slots' changes, then r3df_tex_frame_begin */
void r3df_slots_now(const r3d_ctx *c);
uint32_t r3df_known_hash(const r3d_ctx *c, const r3d_poly *p, r3df_tex *e);
int r3df_tex_reset_happened(void);
/* A perspective span whose factor is divided at every pixel, as NooDS does (R3DF_KF_DIV): W * width from 2^25 on (W: the
 * larger one), which 16-bit W on a span of up to 512 pixels never has; it was 2^23 (EXP-0118). Stepped otherwise: the
 * numerator less the last factor's part of the new denominator, rem + c - q dden, is at most den + 256 W, the last
 * increment m had m den at most that, so rem stays within den + 512 W, below 2^26. The first pixel's numerator, 256 W times
 * the up to 255 pixels left of it, is an unsigned 32-bit number */
#define R3DF_WIDE(W, width) ((uint64_t)(W) * (width) >= (1u << 25))
/* r3df_raster.c: the constant fields of a polygon's spans; the calls go to r3dx_w3_set_arm.S's (EXP-0118) */
struct r3df_poly;
void r3df_kspan_poly_ref(const struct r3df_poly *P, r3df_kspan *k);
#if defined(__arm__)
void r3df_kspan_poly_arm(const struct r3df_poly *P, r3df_kspan *k);
#define r3df_kspan_poly(P, k) r3df_kspan_poly_arm(P, k) /* (whatever r3df_use_asm is: the suite compares the two themselves) */
#endif
const r3df_tex *r3df_tex_get(const r3d_ctx *c, const r3d_poly *p);
const r3df_tex *r3df_tex_overflow(void);
int r3df_tex_changed_since(const r3d_ctx *c, const r3d_poly *p, const r3df_tex *e);

/* per polygon, made once per frame */
typedef struct r3df_poly {
    const r3d_poly *p;
    const r3df_tex *tex;
    const r3d_ctx *ctx;
    uint16_t idx;
    int16_t top, bot;      /* lines [top, bot) after the horizontal-line rule, unclipped */
    uint8_t cls, flat, white, trans;
    uint8_t w2;            /* the assembler stepping walker's polygon: set by r3df_w2_mask in the frames it runs in only
                            * (rfin; a padding byte: the record stays 40 bytes) */
    uint32_t kflags;
    r3df_kernel_fn kern;   /* the span kernel for linear spans (edge W equal) */
    r3df_kernel_fn kernP;  /* and for perspective spans */
    uint32_t color;        /* flat colour RGBA6 with the polygon alpha */
} r3df_poly;

typedef struct rcp { uint32_t d, m; } rcp; /* a divisor and its reciprocal (r3df_raster.c) */
extern int r3df_use_asm;
#if R3DF_COUNTING
/* counting builds only (dec05 others, r3dstats=1): kernel calls, pixel visits and pass-1 survivors by the kernel's
 * flag word (R3DF_KF_*; bit 31 a two-pass kernel, bit 30 the generic kernel), r3df_span.c; printed at exit */
void r3df_knt_add(uint32_t key, uint32_t px, uint32_t pass);
void r3df_knt_print(void);
#endif
#if defined(__arm__)
extern const uint16_t r3df_eqw_q[257];
extern const uint8_t r3df_eqw_r[257];
int32_t r3df_white8_eqw_flatzt_arm(const r3df_kspan *k, int32_t stepQ, int32_t stepR);
int32_t r3df_trans8_eqw_flatzt_arm(const r3df_kspan *k, int32_t stepQ, int32_t stepR);
#endif

/* the frame's polygon lists (r3df_raster.c, EXP-0118). An entry of byBand / active is the polygon's index << 3 | the
 * last band it reaches: the order of the entries is the drawing order, and the bands' merge reads no polygon. In the
 * set-up, active[i] holds polygon i's first band and its last one, unclipped (PL_OF), or PL_NONE. A polygon is two
 * data-cache lines that miss each time (its line range was read in four passes a band: 0.5 M cycles a frame on mkds,
 * 1.2 M on nsmb-intro) */
#define PIDX(v) ((v) >> 3)
#define PL_NONE 0xFFFFu
#define PL_OF(t, bot) (uint16_t)((uint32_t)((t) >> 5) << 12 | (uint32_t)((bot) - 1) >> 5) /* 0 <= t < 192, t < bot < 2^15 */
#define PL_FIRST(e) ((e) >> 12)
#define PL_LAST(e) ((e) & 0xFFF)
/* the end of a pass of the set-up over the polygons (r3dx_bands.c): r3df_tex_reset_happened's answer, and the frame's
 * line ranges from r[l], the polygons that start at line l less those that end there (l <= 192): r[0] the number of
 * ranges, r[2k] and r[2k + 1] range k's first line and the line after its last (k from 1), in line order;
 * r3df_polylines the sum of the polygons' heights. (One call in place of another: GCC counts the calls of a profiled
 * function in its control flow) */
extern int32_t r3df_polylines;
int r3df_setup_pass_end(int16_t r[194]);
/* the set-up in one pass (r3dx_setup.c), and r3df_raster.c's functions and lists for it */
int r3df_frame_setup_1p(const r3d_ctx *c, int count, int resetAt);
int r3df_frame_setup_ref(const r3d_ctx *c, int count, int resetAt);
void r3df_classify_ref(r3df_poly *P, const r3d_ctx *c);
struct r3df_clrrow { int32_t dp[256]; uint32_t at[256]; };
extern struct r3df_clrrow r3df_clrrow_ref;
extern r3df_poly r3df_pf_ref[2048];
extern uint16_t r3df_byband_ref[2048], r3df_active_ref[2048], r3df_bandcount_ref[49];
extern int16_t r3df_linerun[194]; /* (r3dx_setup.c) */
extern int r3df_framepolys_ref, r3df_frameuses_ref;
extern int32_t r3df_w2share_ref;
/* how the frame is drawn (r3dx_bands.c r3df_frame_open, once a frame): the DF_* bits. r3df_frame's tests are its
 * profile's, so a bit sits where the DISP3DCNT or r3df_cuts bit it stands for did */
#define DF_DIRECT (R3DF_BIT(5) | R3DF_BIT(3)) /* the colour straight into fb[0]'s rows */
#define DF_SCAN (R3DF_CUT_SCAN | R3DF_CUT_FUSE) /* the packed path may take the frame */
#define DF_EDGECOV R3DF_BIT(0)                /* a direct frame whose edge pass makes the lines' coverage */
extern uint32_t r3df_dframe;
/* edge marking (EXP-0118): m[line] the units of 8 pixels that can hold an edge word (bit x >> 3), made in the bands with
 * R3DF_CUT_LAZY by the general walker (r3df_w3_arm.S .Lkedge) and for all else that draws there by r3dx_rows.c, whose
 * edge pass reads by them. on: a frame with edge marking whose edge pass does not make the coverage */
extern struct r3df_edges { uint32_t on, m[192]; } r3df_edges;
extern r3d_ctx r3df_noedge; /* and that frame's registers with the edge marking off */
/* the line ring's memory and where it starts in it (r3dx_bands.c ring_place) */
#define R3DF_RING_SLACK 7168
extern uint8_t r3df_ringmem[];
#define RING_MEM ((lblk *)(void *)r3df_ringmem) /* the packed path's scratch, wherever the ring starts */
extern void *r3df_ringp;
extern uint32_t r3df_ovl_lut[7][256];
extern int r3df_ringkey_ref;
extern uint32_t r3df_dcov; /* a direct frame's lines' coverage (r3df_out.cov) where the row need not be read: 3 for the
                            * whole frame, or the line's from its attribute words (r3df_fog_line); else 0 */
/* a line's drawn range, pixels lo .. hi1 (none: lo 255, hi1 0), and, in the frames with R3DF_CUT_SOLID, what is proved
 * to hold opaque pixels at its ends: 0 .. a - 1 and b1 + 1 .. 255 (none: a 0, b1 255; the whole line when a > b1).
 * One word: a walker updates all of it with one load */
typedef struct lnrange { uint8_t b1, a, lo, hi1; } lnrange;
#define LN_NONE (lnrange){ 255, 0, 255, 0 }
#define LN_NONE_W 0x00FF00FFu /* its word */
/* in those frames too: a line's groups of eight pixels proved to hold opaque ones, a bit each. A span proves those it covers
 * whole when its polygon is opaque without a hole and nearer than the clear plane: a pixel it does not write holds something
 * nearer, and that is opaque. The walkers of the Z-buffered polygons fill it, whose lines are seldom drawn from an end on
 * (delve: 1 line in 130 proved from the ends, and 3 of 4 groups so). That of the W-buffered ones keeps to the ends (85 lines
 * of 100 on mkds, where the group with a seam that nearly every line has costs more). r3df_cov_arm reads neither */
extern uint32_t r3df_full[192];
/* a Z-buffered polygon that proves them: R3DF_SOLID and nearer. Its depths lie between its vertices', a span's a unit past them at most */
R3DF_INLINE int r3df_poly_nearer(const r3df_poly *P) {
    const r3d_vertex *v = P->ctx->verts + P->p->vertices;
    uint32_t z = 0;
    for (int i = P->p->size; i--; v++) if ((uint32_t)v->z > z) z = (uint32_t)v->z;
    return z < 0xFFFFFE;
}
#define R3DF_SOLID(P) (!(P)->trans && !((P)->kflags & (R3DF_KF_EQUAL | R3DF_KF_MASK | R3DF_KF_SHADOW)) && \
    ((P)->kflags & R3DF_KF_OPAQUETEX || !((P)->kflags & R3DF_KF_ANYTEX)))
#define lnR r3df_lnR
extern lnrange lnR[];
/* a polygon-band in the frames without a stepping walker (r3dx_small.c, EXP-0118; r3df_small_poly elsewhere) */
#if defined(__arm__)
void r3df_small_poly_fast(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k);
#define SMALL_POLY r3df_small_poly_fast
#define R3DF_REST r3df_small_poly_fast /* the same for what the flat textured walker leaves of a polygon */
/* a W-buffered polygon in the general walker's frames (r3dx_w3_set_arm.S, EXP-0118; r3df_w3_band_arm its reference) */
int r3df_w3_poly_arm(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k);
#define W3_BAND r3df_w3_poly_arm
#else
#define SMALL_POLY r3df_small_poly
#define R3DF_REST r3df_band_poly
#endif
/* for r3df_cov_arm, a direct frame's lines without r3df_dcov: ln the lines whose a and b are made (or 0), fb the output's
 * first row, clear0 the clear alpha is 0.
 * fog: the rows of eight lines where a pixel can have the fog bit (r3df_classify: a polygon with fog; all with a clear
 * plane that has it), cov: r3df_dcov on the others. */
extern struct r3df_solid { const lnrange *ln; const uint32_t *fb; uint32_t clear0, fog, cov; } r3df_solid;
void r3df_fog_row(const r3d_ctx *c, int line, int x0, int x1); /* r3dx_bands.c: r3df_fog_line where there can be fog */
/* r3df_classify's word for r3df_solid.fog: the rows of the polygon's lines on the screen, clamped without a branch (the
 * function's profile) */
#define LN_MIN0(v) ((v) & ~((v) >> 31))
#define LN_MAX191(v) (191 + (((v) - 191) & (((v) - 191) >> 31)))
#define LN_ROW(v) (LN_MIN0(LN_MAX191((int32_t)(v))) >> 3)
#define FOG_ROWS(P, p) (((2u << LN_ROW((P)->bot - 1)) - (1u << LN_ROW((P)->top))) & (0u - (uint32_t)(p)->fog))
void r3df_frame_open(const r3d_ctx *c);
/* r3dx_rows.c: the rows cleared as the drawn ranges grow. lines: the lines of the band from L0 on whose words outside their
 * drawn range are still the last frame's, in the ring from d0 to d1; out: the frame's output state */
#if defined(__arm__)
extern struct r3df_lz { uint32_t ccol, cdep, cat, lines; int L0; r3df_out *out; _Alignas(4) uint16_t d0[32], d1[32]; } r3df_lz;
void r3df_prep_rows(int L0, uint32_t lm, uint32_t ccol, int32_t cdep, uint32_t cat, int walker);
void r3df_band_poly_rows(const struct r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k);
void r3df_finish_rows(const r3d_ctx *c, int line, int haveUp);
void r3df_copy_rows(const r3d_ctx *c, int L0);
void r3df_rows_clear(uint32_t m);
void r3df_span_clear(const r3df_kspan *k);
/* (r3df_raster.c's) */
void r3df_prep_band_ref(int L0, uint32_t lm, uint32_t ccol, int32_t cdep, uint32_t cat);
int r3df_w3_band_ref(const struct r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k);
void r3df_band_poly_ref(const struct r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k);
void r3df_finish_line_ref(const r3d_ctx *c, int line, int haveUp);
void r3df_copy_band_ref(const r3d_ctx *c, int L0);
#else
#define r3df_prep_rows(L0, lm, ccol, cdep, cat, walker) r3df_prep_band(L0, lm, ccol, cdep, cat)
#define r3df_band_poly_rows r3df_band_poly
#define r3df_finish_rows r3df_finish_line
#define r3df_copy_rows r3df_copy_band
#endif
/* The variables of the r3dx_* files that r3df_tex.c has the room for: its tables for 4x4 textures' colours are 2 KB smaller than
 * their profile's version's, and a unit whose .bss keeps its size moves nothing behind it (EXP-0118: docs/experiments) */
struct r3df_slot { const uint8_t *p; uint32_t gen, epoch; };
extern struct r3df_slot r3df_slots[10]; /* texture 0-3, palette 0-5 (r3dx_texgen.c) */
void r3df_hash_pal_words(const r3d_ctx *c, uint32_t *ha, uint32_t *hb, uint32_t addr, uint32_t nwords);
extern const uint16_t r3df_zero2[2];
#define R3DF_NZ_MASK(u) ((uintptr_t)((intptr_t)((uintptr_t)(u) | ((uintptr_t)0 - (uintptr_t)(u))) >> (sizeof(uintptr_t) * 8 - 1)))
static inline __attribute__((always_inline)) const uint8_t *r3df_tex_at(const r3d_ctx *c, uint32_t a) {
    uintptr_t u = (uintptr_t)R3D_SLOT(c->tex3D, a >> 17, 4);
    return (const uint8_t *)(u + ((a & 0x1FFFF) & R3DF_NZ_MASK(u)));
}
static inline __attribute__((always_inline)) const uint8_t *r3df_pal_at(const r3d_ctx *c, uint32_t a) {
    uintptr_t u = (uintptr_t)R3D_SLOT(c->pal3D, a >> 14, 6);
    return (const uint8_t *)(u + ((a & 0x3FFF) & R3DF_NZ_MASK(u)));
}
static inline __attribute__((always_inline)) int r3df_pal_pair(const r3d_ctx *c, uint32_t pa, uintptr_t *u0, uintptr_t *u1) {
    *u0 = (uintptr_t)r3df_pal_at(c, pa);
    *u1 = (uintptr_t)r3df_pal_at(c, pa + 4);
    if (!(*u0 | *u1) || !c->pal3D) return 0;
    return 1;
}
extern int32_t r3df_vcu[257];
_Static_assert(sizeof(void *) != 4 || sizeof r3df_vcu + sizeof r3df_edges + sizeof r3df_noedge + sizeof r3df_slots + sizeof r3df_solid +
    sizeof r3df_polylines == 2052, "r3df_tex.c's .bss");
/* r3df_stats_print's last two counts, on the PC (the ARM builds' text and strings keep their size) */
#if defined(__arm__)
#define R3DF_KNOWN_FMT
#define R3DF_KNOWN_ARGS
#else
#define R3DF_KNOWN_FMT " known=%u known_wrong=%u"
#define R3DF_KNOWN_ARGS , r3df_texknown[0], r3df_texknown[1]
#endif
/* a colour table modulated by a flat polygon's colour (r3dx_modlut.c): w made from src with col this frame (n words) */
extern struct r3df_modlut { const uint32_t *src; uint32_t col, frame; uint16_t n; uint32_t w[256]; } r3df_ml;
void r3df_mod_lut(const uint32_t *src, uint32_t c, uint32_t n);
void r3df_mod_lut_to(uint32_t *dst, const uint32_t *src, uint32_t c, uint32_t n);
/* line l's colour row: the ring's or, in a direct frame, fb[0]'s (r3df_raster.c) */
#define COLP(l) ((uint32_t *)((uintptr_t)DEPR(l) + (uintptr_t)coLine[l]))
/* the two-pass kernels' list: a pixel that passed the depth test, u the factor or the index, then its texel (r3df_span.c) */
typedef struct r3df_k2item { int32_t u; int32_t *p; int32_t d; } r3df_k2item;
extern r3df_k2item r3df_k2list[257];
int r3df_unflip(r3df_kspan *k, int32_t u1); /* r3dx_unflip.c */
void r3df_k_vcol_w(r3df_kspan *k);          /* r3dx_vcol.c: perspective spans of the classes without a kernel */
/* the kernels by name (r3df_span.c KT): r3dx_unflip.c picks between a class's plain and mirrored / clamped ones, and
 * its own (r3df_u_*) are r3df_ktab's flip column for perspective spans */
#define R3DF_KNAMES1(c) void r3df_k_##c##_8l(r3df_kspan *), r3df_k_##c##_8l_f(r3df_kspan *), \
    r3df_k_##c##_8p(r3df_kspan *), r3df_k_##c##_8p_f(r3df_kspan *), r3df_u_##c##_8p_f(r3df_kspan *), \
    r3df_k_##c##_8w(r3df_kspan *), r3df_k_##c##_8w_f(r3df_kspan *), r3df_u_##c##_8w_f(r3df_kspan *), \
    r3df_k_##c##_16l(r3df_kspan *), r3df_k_##c##_16l_f(r3df_kspan *), \
    r3df_k_##c##_16p(r3df_kspan *), r3df_k_##c##_16p_f(r3df_kspan *), r3df_u_##c##_16p_f(r3df_kspan *), \
    r3df_k_##c##_16w(r3df_kspan *), r3df_k_##c##_16w_f(r3df_kspan *), r3df_u_##c##_16w_f(r3df_kspan *);
R3DF_KNAMES1(white) R3DF_KNAMES1(mod) R3DF_KNAMES1(gour) R3DF_KNAMES1(trans) R3DF_KNAMES1(transnd)
#define KROW2(k, u, s, l, lf) { { { l##_8, lf##_8 }, { s##_8p, u##_8p_f }, { s##_8w, u##_8w_f } }, \
                                { { l##_16, lf##_16 }, { s##_16p, u##_16p_f }, { s##_16w, u##_16w_f } } }
/* the linear spans' (r3dx_lin_arm.S; the two-pass kernels elsewhere, and for the translucent classes) */
#if defined(__arm__)
void r3df_l_white_8(r3df_kspan *k), r3df_l_white_16(r3df_kspan *k), r3df_l_mod_8(r3df_kspan *k), r3df_l_mod_16(r3df_kspan *k);
void r3df_l_gour_8(r3df_kspan *k), r3df_l_gour_16(r3df_kspan *k);
void r3df_lf_white_8(r3df_kspan *k), r3df_lf_white_16(r3df_kspan *k), r3df_lf_mod_8(r3df_kspan *k), r3df_lf_mod_16(r3df_kspan *k);
void r3df_lf_gour_8(r3df_kspan *k), r3df_lf_gour_16(r3df_kspan *k); /* mirrored or clamped */
void r3df_l_tflat(r3df_kspan *k), r3df_l_tflatnd(r3df_kspan *k), r3df_l_tgour(r3df_kspan *k); /* no texture, blended */
void r3df_l_oflat(r3df_kspan *k), r3df_l_ogour(r3df_kspan *k); /* no texture, opaque (r3dx_lin.c) */
r3df_k2item *r3df_p1_l_arm(r3df_kspan *k, r3df_k2item *out);
#else
#define r3df_l_white_8 r3df_k_white_8l
#define r3df_l_white_16 r3df_k_white_16l
#define r3df_l_oflat r3df_k_flat_c
#define r3df_l_ogour r3df_k_generic
#define r3df_l_mod_8 r3df_k_mod_8l
#define r3df_l_mod_16 r3df_k_mod_16l
#define r3df_l_gour_8 r3df_k_gour_8l
#define r3df_l_gour_16 r3df_k_gour_16l
#define r3df_lf_white_8 r3df_k_white_8l_f
#define r3df_lf_white_16 r3df_k_white_16l_f
#define r3df_lf_mod_8 r3df_k_mod_8l_f
#define r3df_lf_mod_16 r3df_k_mod_16l_f
#define r3df_lf_gour_8 r3df_k_gour_8l_f
#define r3df_lf_gour_16 r3df_k_gour_16l_f
#endif
#define r3df_lf_trans_8 r3df_k_trans_8l_f
#define r3df_lf_trans_16 r3df_k_trans_16l_f
#define r3df_lf_transnd_8 r3df_k_transnd_8l_f
#define r3df_lf_transnd_16 r3df_k_transnd_16l_f
#define r3df_l_trans_8 r3df_k_trans_8l
#define r3df_l_trans_16 r3df_k_trans_16l
#define r3df_l_transnd_8 r3df_k_transnd_8l
#define r3df_l_transnd_16 r3df_k_transnd_16l
/* the white class's perspective W spans without flip: r3df_spw_arm.S on ARM, spw_ok's choice in C elsewhere */
#if defined(__arm__)
#define r3df_kw_white_8w r3df_spw_white8_arm
#define r3df_cw_white_8w r3df_spwc_white8_arm /* the same over the clear plane: no depth test */
#define r3df_cw_white_16w r3df_spwc_white16_arm
void r3df_spwc_white8_arm(r3df_kspan *k);
void r3df_spwc_white16_arm(r3df_kspan *k);
#define r3df_kw_white_16w r3df_spw_white16_arm
#else
#define r3df_cw_white_8w r3df_kw_white_8w
#define r3df_cw_white_16w r3df_kw_white_16w
#endif
/* the other textured classes' (r3dx_spl_arm.S; the two-pass kernels elsewhere) */
#if defined(__arm__)
void r3df_s_mod_8w(r3df_kspan *k), r3df_s_mod_16w(r3df_kspan *k), r3df_s_gour_8w(r3df_kspan *k), r3df_s_gour_16w(r3df_kspan *k);
void r3df_s_trans_8w(r3df_kspan *k), r3df_s_transnd_8w(r3df_kspan *k);
#else
#define r3df_s_mod_8w r3df_k_mod_8w
#define r3df_s_mod_16w r3df_k_mod_16w
#define r3df_s_gour_8w r3df_k_gour_8w
#define r3df_s_gour_16w r3df_k_gour_16w
#define r3df_s_trans_8w r3df_k_trans_8w
#define r3df_s_transnd_8w r3df_k_transnd_8w
#endif
/* Z-buffered perspective spans: every textured class in one loop (r3df_spw_arm.S, r3dx_spl_arm.S) */
#if defined(__arm__)
void r3df_s_white_8p(r3df_kspan *k), r3df_s_white_16p(r3df_kspan *k), r3df_s_mod_8p(r3df_kspan *k), r3df_s_mod_16p(r3df_kspan *k);
void r3df_s_gour_8p(r3df_kspan *k), r3df_s_gour_16p(r3df_kspan *k), r3df_s_trans_8p(r3df_kspan *k), r3df_s_trans_16p(r3df_kspan *k);
void r3df_s_transnd_8p(r3df_kspan *k), r3df_s_transnd_16p(r3df_kspan *k);
#else
#define r3df_s_white_8p r3df_k_white_8p
#define r3df_s_white_16p r3df_k_white_16p
#define r3df_s_mod_8p r3df_k_mod_8p
#define r3df_s_mod_16p r3df_k_mod_16p
#define r3df_s_gour_8p r3df_k_gour_8p
#define r3df_s_gour_16p r3df_k_gour_16p
#define r3df_s_trans_8p r3df_k_trans_8p
#define r3df_s_trans_16p r3df_k_trans_16p
#define r3df_s_transnd_8p r3df_k_transnd_8p
#define r3df_s_transnd_16p r3df_k_transnd_16p
#endif
/* k->over for a span of pixels [a, b) of line l, before the line's drawn range takes it in: it lies outside that range, in
 * a frame whose clear plane is behind everything (r3df.h). 0 again before a span whose caller does not say */
#define R3DF_OVER(l, a, b) ((r3df_cuts & R3DF_CUT_FAR) && ((b) <= (int)lnR[l].lo || (a) > (int)lnR[l].hi1 || lnR[l].lo > lnR[l].hi1))
#define r3df_s_trans_16w r3df_k_trans_16w
#define r3df_s_transnd_16w r3df_k_transnd_16w
void r3df_kw_white_8w(r3df_kspan *k);
void r3df_kw_white_16w(r3df_kspan *k);
int r3df_unflip(r3df_kspan *k, int32_t u1);

#endif
