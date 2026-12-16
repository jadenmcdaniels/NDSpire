/* g2d: the 2D line renderer (DESIGN.md 2.3 "2D"). Replaces Gpu2D::drawScanline's drawing; NooDS's own code stays
 * as the oracle (make pc V2D=check, tests/suites/v2d). It reads the same emulated state as NooDS: the glue
 * (src/noods/core/gpu/gpu_2d_g2d.cpp) copies the engine registers into a g2d_engine every line and hands over the
 * palette, OAM, extended palette and VRAM page pointers; g2d writes the framebuffer row and the raw line (NooDS's
 * layers[0], which display capture reads) in NooDS's format, and advances the affine reference points.
 *
 * Pixel words are NooDS's output words throughout: RGB6 (b << 12 | g << 6 | r) from the palette shadows, plus
 * BIT(25) for a semi-transparent OBJ; a 3D pixel is the 3D renderer's word (RGB6 + alpha << 18 + BIT(26)).
 * In the layered path's per-layer lines, G2D_CLEAR (bit 31, which no pixel word has) marks "transparent". */
#define G2D_CLEAR 0x80000000u
#ifndef G2D_H
#define G2D_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define G2D_LINES 192

typedef struct g2d_engine {
    /* ---- copied from Gpu2D by the glue every line ---- */
    uint32_t dispcnt;
    uint16_t bgcnt[4], hofs[4], vofs[4];
    int16_t pa[2], pb[2], pc[2], pd[2];
    int32_t ix[2], iy[2];          /* internal reference points (in; advanced on return exactly like NooDS) */
    uint16_t winx1[2], winx2[2];   /* NooDS keeps X1 <= X2 and a flip flag */
    uint8_t winhflip[2], winvflag[2];
    uint16_t winin, winout, bldcnt, bldalpha, mosaic, mbright;
    uint8_t bldy, engine;
    uint8_t fbflag24;              /* in: Gpu2D::fbFlag24[line] (set by the glue per line): the row may hold BIT(24);
                                    * out (lines drawn): the same for the row as g2d left it */
    const uint8_t *pal;            /* this engine's 1 KB of palette RAM: BG 0x000-0x1FF, OBJ 0x200-0x3FF */
    const uint32_t *palsh;         /* its RGB6 shadow (Memory::palShadow): BG 0-255, OBJ 256-511 */
    const uint8_t *oam;            /* this engine's 1 KB of OAM */
    const uint8_t *extpal[5];      /* BG slots 0-3, OBJ (NULL = unmapped) */
    uint32_t mapgen;               /* Memory::mapGen: bumps whenever the ARM9 page tables change */
    uint32_t oamgen;               /* Memory::oamGen[engine]: bumps on every write to this engine's OAM */
    uint32_t palgen;               /* Memory::palGen[engine]: bumps when this engine's palette shadow changes */
    uint8_t *const *map9;          /* Memory::readMap9A (4 KB pages) */
    int (*vram_count)(void *ctx, uint32_t addr);   /* VRAM mappings ORed at addr (0 = unmapped, >1 = overlap) */
    const uint32_t *(*get3d)(void *ctx, int line); /* the 3D line (called exactly when NooDS would call it) */
    /* r3d4 (the one entry for the 3D rasteriser's flag, DEVNOTES "3D drawing when little is drawn"): per line, 1 when
     * the line get3d returns has every word equal to its first (the fast 3D mode's lines no polygon drew on); NULL =
     * never. Read right after get3d for the same line */
    const uint8_t *d3uni;
    /* per line 3D coverage from r3df_out.cov: 0=unknown, 1=has alpha 0, 2=all alpha!=0, 3=all alpha==63; NULL=unknown */
    const uint8_t *d3cov;
    /* caller sets 1 when drawing into a scratch row for RGB565 (no raw/fbrow needed): g2d may return 3 with direct_row */
    uint8_t allow_direct3d;
    const uint32_t *direct_row;
    void (*vram_display)(void *ctx, int line, uint32_t *fbrow);  /* display mode 2 */
    void *ctx;

    /* ---- g2d's caches (zero-initialise the struct once) ---- */
    const uint8_t *bgpg[256];      /* BG VRAM 4 KB pages over 1 MB from the BG base (every BG offset NooDS forms
                                    * is below 0xCC000), read from readMap9A so the mirrors are NooDS's */
    const uint8_t *objpg[128];     /* OBJ VRAM pages over 512 KB (OBJ offsets stay below 0x50000) */
    uint16_t bgrun[256];           /* pages from bgpg[i] on that are contiguous in host memory (i included) */
    uint32_t pg_gen;               /* mapgen + 1 the tables were built for (0 = never) */
    int pg_bad;                    /* an overlapping or misaligned page: lines go to NooDS */
    uint32_t ol_gen;               /* oamgen + 1 the OBJ line lists were built for */
    uint16_t ol_mosaic;            /* the MOSAIC value they were built with */
    uint32_t ol_bits[G2D_LINES][4];/* per line: the sprites (bit i = OAM entry i) that cover it */
    /* RGB6 shadows of the extended palette slots (BG 0-3, OBJ 4), converted on first use after a VRAM remap:
     * a slot's bank cannot be written while it is mapped as an extended palette, so mapgen covers it.
     * The transparent entry of each BG bank holds the backdrop for the backmost text BG painter. */
    const uint8_t *extsh_src[5];
    uint32_t extsh_gen[5];
    uint32_t extsh[5][4096];
    /* the BG palette shadow with BLDY brightness applied, for uniform-brightness lines */
    uint32_t brsh[512];            /* BG 0-255, OBJ 256-511 */
    uint32_t br_gen, br_key;       /* palgen + 1 and (mode << 8 | BLDY) it was built for */
    uint8_t brlut[64];             /* the BLDY channel table, for brlut_key - 1 = mode << 8 | BLDY */
    uint32_t brlut_key;
    const uint32_t *objbr;         /* set by the driver for one line: OBJ colours from brsh + 256 */
    /* dec09-2dcache: g2d_batch_565's even turn row waiting for its odd line. Per engine instance (not a static
     * shared by every core: two cores in one process, as the out565 suite has, lost it and crashed turnLine) */
    uint16_t held565[256] __attribute__((aligned(4)));
    uint8_t held_valid;
} g2d_engine;

/* Draw one line: fbrow = framebuffer + line * 256 (read for NooDS's stale BIT(24) object-window flags, written),
 * raw = NooDS's layers[0] (the blended line before display mode and master brightness; display capture reads
 * engine A's), or NULL when nothing reads it (engine B). Returns 1; 2 when raw was not written because fbrow
 * holds the same words (display mode 1, no master brightness): the raw line is then fbrow; 0 when the line must
 * be drawn by NooDS (overlapping VRAM banks), nothing changed. */
int g2d_draw_line(g2d_engine *e, int line, uint32_t *fbrow, uint32_t *raw);

/* draw5: a finished row (output words) as RGB565, R in the top 5 bits: the frontend's formula (src/app/layout.c
 * conv_rgb6_to_565), ((a << 10) & 0xF800) | (a & 0x0FC0) >> 1 | ((a >> 13) & 0x1F); the flag bits above bit 17 are
 * dropped. 256 pixels; out is 4-byte aligned. g2d_row565 is the ARM kernel on ARM, the C reference elsewhere. */
void g2d_row565_c(const uint32_t *row, uint16_t *out);
#if defined(__arm__) && !defined(G2D_NO_ASM)
void g2d_row565_arm(const uint32_t *row, uint16_t *out);
#define g2d_row565 g2d_row565_arm
#else
#define g2d_row565 g2d_row565_c
#endif

/* dec05 twod (DEVNOTES "The picture turned straight into the LCD buffer"): two finished rows, a = line l and b = line
 * l + 1 (output words), turned for a portrait panel as RGB565 with g2d_row565's formula c: for x = 0..255 the word at
 * d + x * pitch bytes is c(b[x]) | c(a[x]) << 16 (line l + 1 in the low half: the panel's column of line l + 1 comes
 * first). d 4-byte aligned, pitch a multiple of 4. g2d_turn2 is the ARM kernel on ARM, the C reference elsewhere. */
void g2d_turn2_c(const uint32_t *a, const uint32_t *b, uint32_t *d, int pitch);
#if defined(__arm__) && !defined(G2D_NO_ASM)
void g2d_turn2_arm(const uint32_t *a, const uint32_t *b, uint32_t *d, int pitch);
#define g2d_turn2 g2d_turn2_arm
#else
#define g2d_turn2 g2d_turn2_c
#endif

/* raster-census (DEVNOTES "raster-census"): eight finished rows that lie 256 words apart (row0 = line l, the next
 * ones lines l + 1..7, as fb[0]'s rows do), turned like four g2d_turn2 calls: for x = 0..255 the four words at
 * d + x * pitch bytes are c(line l+7) | c(line l+6) << 16, c(l+5) | c(l+4) << 16, c(l+3) | c(l+2) << 16 and
 * c(l+1) | c(l) << 16, i.e. g2d_turn2(line l + 2k, line l + 2k + 1) at d + (3 - k) words. The ARM kernel stores the
 * four words of an LCD line with one STM (one write-buffer entry of 4 words instead of 4 scattered entries of 1).
 * g2d_turn8_on (default 1 since integ/r6; headless turn8=0|1) chooses it in g2d_batch_565's pure 3D strips; 0 is the
 * referee (the 2-line turn). */
extern int g2d_turn8_on;
extern uint32_t g2d_turn8_calls;
void g2d_turn8_c(const uint32_t *row0, uint32_t *d, int pitch);
#if defined(__arm__) && !defined(G2D_NO_ASM)
void g2d_turn8_arm(const uint32_t *row0, uint32_t *d, int pitch);
#define g2d_turn8 g2d_turn8_arm
#else
#define g2d_turn8 g2d_turn8_c
#endif

/* A line that is not drawn (skip paths): only the per-line state a drawn line advances, i.e. the affine
 * reference points of the rotscale BGs this mode draws (e->ix/iy; the glue writes them back). */
void g2d_skip_line(g2d_engine *e);
/* dec05 twod (DEVNOTES "A 3D line again"): g2d_draw_line's return 3 (the 3D line itself is the row) for a line that
 * returned 3 in a frame whose 2D inputs were all the same (Gpu2D::flushDue decides that): only the 3D coverage test is
 * made again, on the new line, from the per-line answers the rasteriser keeps (e->d3uni, e->d3cov); 0 when they do
 * not decide it (the caller draws the line) */
int g2d_d3_again(g2d_engine *e, int line);

/* dec09-2dcache: batched 16-bit RGB565 tile-strip 2D renderer (default 1; headless g2dfast=0 for one-binary A/B). */
extern int nds_g2d_fast;

typedef struct g2d_batch_out {
    uint16_t *fb565;        /* linear 256x192 RGB565 framebuffer (or NULL when turning) */
    uint16_t *turn_at;      /* portrait turn target base (GpuTurn::at[s], or NULL) */
    int turn_pitch_bytes;   /* portrait turn column stride in bytes (atPitch[s] * 2) */
    const uint8_t *due_win; /* per-line latched window Y flags (bit 0 WIN0, bit 1 WIN1) */
    const uint32_t *d3_was; /* previous frame's direct-3D line bitmap (6 words), or NULL */
    uint32_t *d3_now;       /* out: direct-3D line bitmap (6 words, ORed in), or NULL */
    uint32_t *d3_again_cnt; /* out: incremented per line decided via d3_was, or NULL */
} g2d_batch_out;

/* Render lines [y_from .. y_from + n - 1] directly to RGB565 in D-cache-resident tile strips.
 * Caller guarantees display mode 1, no stale BIT(24) on any line in the batch, no raw/capture output needed.
 * When turn_at != NULL, handles arbitrary even/odd y_from and n using an internal 512-byte held RGB565 row.
 * Returns 1 if handled (affine ix/iy advanced by n lines), 0 to fall back to per-line g2d_draw_line. */
int g2d_batch_565(g2d_engine *e, int y_from, int n, const g2d_batch_out *out);
/* Internal batch entry for r3df_out.palette. packed is NULL or a native fb[0] layer
 * with exact d3cov, no uniform rows and scratch space beyond its RGBA palette. */
int g2d_batch_565_layer(g2d_engine *e, int y_from, int n, const g2d_batch_out *out, uint32_t *packed);
/* If g2d_batch_565 held a trailing even RGB565 row for engine (0/1) on an odd mid-frame turn split, convert it
 * back to RGB6 into dst_rgb6 and clear the held flag (returns 1 if a row was flushed, 0 otherwise). */
int g2d_fast_take_held(g2d_engine *e, uint32_t *dst_rgb6);
void g2d_fast_clear_held(g2d_engine *e);

/* Debug: the layer id (0-3 BG, 4 OBJ, 5 backdrop) the layered compose puts on top at x on the last line drawn. */
int g2d_debug_top_id(int x);
extern int g2d_force_layered;
extern int g2d_trace;            /* host builds: 1 = print each line's state and path to stderr */
#if !defined(__arm__)
extern int g2d_stats_on;         /* host builds: 1 = count drawn lines by path and register state */
void g2d_stats_print(void);      /* the counts, to stderr (G2D_STATS=1 in the check build: at exit) */
#endif

#ifdef __cplusplus
}
#endif
#endif
