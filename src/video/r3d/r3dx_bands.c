/* r3dx_bands.c (EXP-0118): parts of the frame driver (r3df_raster.c r3df_frame, r3df_frame_setup) that are not in the
 * profiled module: a change of its control flow or of a function's line would cost the module its profile
 * (docs/ROADMAP.md). Once a frame or once a band, out of line in .palext. */
#include <stddef.h>
#include <string.h>
#include "r3df_int.h"

#if defined(__arm__)
#define BD_FN __attribute__((noinline, section(".palext")))
#else
#define BD_FN __attribute__((noinline))
#endif

/* Which frames draw their colour straight into the output (rfin's direct frames; r3df_direct 0 turns them all off).
 * All need blending: a translucent write's alpha is then max(old, new), or new over alpha 0.
 *   - edge marking, no fog: the edge pass reads every attribute word and makes the coverage (rfin);
 *   - EXP-0118: a clear plane of alpha 31, and no fog or fog of alpha 31 that leaves the clear plane alone. Every pixel
 *     then ends with alpha 63: the clear one, an opaque write's, max(63, new), an edge colour's, and the fog's
 *     (63 d + 63 (128 - d)) >> 7. The coverage is 3 without a look at the row, and nothing is copied (the copy of a
 *     whole screen: 0.94 M cycles a frame). Outside the drawn range the row holds the clear colour, which is the
 *     frame's uniform word as the clear plane has no fog bit;
 *   - any other clear plane with such fog: the fog pass reads every attribute word (bits 16 and 17, as the edge pass;
 *     fog can make a translucent pixel over nothing opaque, and the line is then called 2, not 3: only less is known);
 *   - any other clear plane, on the lines without fog: r3df_cov_arm. The coverage is 1 where the clear alpha is 0 and the drawn
 *     range is not the whole line, and 3 where the walker has proved it: the spans of opaque polygons without a hole
 *     cover the line, all nearer than the clear plane. A pixel such a span does not write holds something nearer, and
 *     that is opaque: the polygons with a translucent pixel are drawn after all the others (r3df_frame_setup). What
 *     they blend over alpha 63 keeps it. Else the row is read, but for the ends and the groups of pixels that are proved. */
_Static_assert(sizeof(void *) != 4 || (offsetof(struct r3df_solid, fb) == 4 && offsetof(struct r3df_solid, clear0) == 8),
    "r3df_cov_arm's offsets");
uint32_t r3df_dframe, r3df_dcov;
_Static_assert(offsetof(struct r3df_edges, m) == 4, "r3df_w3_arm.S");
/* Where the line ring starts: a pixel's depth word is written, then its colour word, in a direct frame the output's. The
 * SDRAM has four banks of 2 KB rows, and a word in another row of the bank of the word before waits for it: 25 cycles
 * (tools/calib/measured_timings.txt rowgap, EXP-0100). Line l + 1's block is three blocks (9,312 bytes: 1 KB and 96 bytes
 * past a multiple of 8 KB) after line l's and the output's row 1 KB after, so the distance between them modulo the
 * 8 KB of the four banks drifts by 96 bytes a line and comes back when the ring wraps: with the ring's first block 1 to
 * 2 KB past the output's first row no depth or attribute word is ever in the bank of its colour word. (In order, 3,104
 * bytes a line, a quarter of the pixels were, wherever the two lay: 2 ms a frame on mkds) */
static const uint32_t *ringFor;
void *r3df_ringp = r3df_ringmem;
/* v35_capture.inc's tables, 7 x 1 KB: here because the ring's slack is as large, and r3df_raster.c's data keeps its size */
uint32_t r3df_ovl_lut[7][256];
uint32_t r3df_full[192];
_Static_assert(sizeof r3df_ovl_lut == R3DF_RING_SLACK, "r3df_raster.c's .bss");
BD_FN static void ring_place(const uint32_t *fb) {
    ringFor = fb;
    const uint32_t at = (uint32_t)((uintptr_t)r3df_ringmem - (uintptr_t)fb) & 8191;
    r3df_ringp = r3df_ringmem + (at >= 1024 && at <= 2048 ? 0 : ((1024 - at) & 8191 & ~31u) + (at & 31 ? 32 : 0));
    r3df_ringkey_ref = 0; /* (every line's words again) */
}

BD_FN void r3df_frame_open(const r3d_ctx *c) {
    if (c->fb[0] != ringFor) ring_place(c->fb[0]);
    r3df_lcd_end(0);
    const uint32_t d3 = c->disp3DCnt, cc = c->clearColor;
    const int edge = d3 >> 5 & 1, blend = d3 >> 3 & 1, fog = d3 >> 7 & 1;
    const int opaque = (cc >> 16 & 31) == 31, fogKeeps = !fog || ((c->fogColor >> 16 & 31) == 31 && !(cc >> 15 & 1));
    uint32_t df = 0;
    if (blend && edge && !fog) df = DF_DIRECT | DF_SCAN | DF_EDGECOV;
    else if (blend && fogKeeps) df = DF_DIRECT;
    r3df_dframe = df;
    static int edgesDirty;
    r3df_edges.on = edge && !(df & DF_EDGECOV);
    if (r3df_edges.on) {
        if (edgesDirty) { memset(r3df_edges.m, 0, sizeof r3df_edges.m); edgesDirty = 0; }
        r3df_noedge = *c; r3df_noedge.disp3DCnt = d3 & ~R3DF_BIT(5);
    } else if (edge) edgesDirty = 1;
    r3df_dcov = opaque ? 3 : 0;
    /* (a W depth is at most 0xFFFF << 8: nearer than a clear plane at 0xFFFFFF) */
    const int solid = df == DF_DIRECT && !opaque && r3df_direct && c->clearDepth == 0x7FFF;
    r3df_cuts = solid ? r3df_cuts | R3DF_CUT_SOLID : r3df_cuts & ~R3DF_CUT_SOLID;
    r3df_cuts = c->clearDepth == 0x7FFF && (r3df_cuts & R3DF_CUT_CLEAR) ? r3df_cuts | R3DF_CUT_FAR : r3df_cuts & ~R3DF_CUT_FAR;
    r3df_solid.ln = solid ? lnR : 0;
    r3df_solid.fb = c->fb[0];
    r3df_solid.clear0 = !(cc >> 16 & 31);
    r3df_solid.fog = 0u - ((cc >> 15 | d3 >> 14 | !(r3df_cuts & R3DF_CUT_FOG)) & 1); /* (bit 14: a clear image has its own) */
    r3df_solid.cov = r3df_dcov;
#if defined(__arm__)
    r3df_lz.out = c->out;
#endif
}

/* the fog pass reads a line's attribute words for their fog bits, 60 cycles a group of four pixels (cache misses). nsmb-map
 * has fog on and not one polygon with it, zeldaph fogs 8 pixels in 100. A line without: its coverage as in a frame without
 * fog (above) */
void r3df_fog_line_ref(const r3d_ctx *c, int line, int x0, int x1); /* r3df_raster.c r3df_fog_line */
#if defined(__arm__)
struct r3df_fogk { uint32_t ra, gb; int32_t off; uint32_t k; const uint8_t *tbl; };
_Static_assert(sizeof(struct r3df_fogk) == 20 && offsetof(struct r3df_fogk, off) == 8 && offsetof(struct r3df_fogk, tbl) == 16, "r3df_fog_line_arm");
uint32_t r3df_fog_line_arm(const int32_t *dp, intptr_t co, int n, const struct r3df_fogk *f); /* r3dx_spl_arm.S */
extern intptr_t r3df_coLine[193]; /* r3df_raster.c */
#endif
BD_FN void r3df_fog_row(const r3d_ctx *c, int line, int x0, int x1) {
    if (!(r3df_solid.fog >> (line >> 3) & 1)) { r3df_dcov = r3df_solid.cov; return; }
#if defined(__arm__)
    const uint32_t d3 = c->disp3DCnt, fc = c->fogColor, shift = d3 >> 8 & 15;
    if (r3df_use_asm && !(d3 & R3DF_BIT(6)) && shift <= 10) { /* (bit 6: only the alpha is blended) */
#define FOG6(v) (((v) & 31) * 2 + (((v) & 31) != 0)) /* (rgba5to6, r3df_raster.c) */
        const struct r3df_fogk f = { FOG6(fc) | FOG6(fc >> 16) << 18, FOG6(fc >> 5) | FOG6(fc >> 10) << 16,
            (int32_t)c->fogOffset, 10 - shift, c->fogTable };
        const int32_t *const dep = (const int32_t *)((uintptr_t)r3df_ringp + ((uint32_t)line * 3u & 63) * 3104u + 1024);
        const uint32_t acc = r3df_fog_line_arm(dep + x0, r3df_coLine[line], x1 - x0, &f);
        r3df_dcov = 3 - (acc >> 17 & 1) - (acc >> 16 & 1);
        return;
    }
#endif
    r3df_fog_line_ref(c, line, x0, x1);
}

/* r3df_int.h. In place: range k ends at a line >= 2k - 1, so r[2k + 1] is written after r[0 .. 2k - 1] were read and,
 * with the counts one entry behind (c), never before r[2k] and r[2k + 1] were */
BD_FN int r3df_setup_pass_end(int16_t r[194]) {
    int n = 0, in = 0, top = 0;
    int32_t sum = 0;
    int c0 = r[0], c1 = r[1];
    for (int l = 0; l <= 192; l++) {
        const int c = c0, was = in;
        c0 = c1; c1 = l + 2 < 194 ? r[l + 2] : 0;
        in += c;
        sum += in;
        if (!was && in) top = l;
        else if (was && !in) { n++; r[2 * n] = (int16_t)top; r[2 * n + 1] = (int16_t)l; }
    }
    r[0] = (int16_t)n;
    r3df_polylines = sum;
    return r3df_tex_reset_happened();
}
