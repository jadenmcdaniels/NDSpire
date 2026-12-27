/* r3df_bands.c (EXP-0118): parts of the frame driver (r3df_raster.c r3df_frame, r3df_frame_setup) that are not in the
 * profiled module: a change of its control flow or of a function's line would cost the module its profile
 * (docs/ROADMAP.md). Once a frame or once a band, out of line in .palext. */
#include <stddef.h>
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
 *   - any other clear plane without fog: r3df_cov_arm. The coverage is 1 where the clear alpha is 0 and the drawn
 *     range is not the whole line, and 3 where the walker has proved it: the spans of polygons without a hole cover
 *     the line, all nearer than the clear plane. A pixel such a span does not write holds something nearer, opaque or
 *     (never after a translucent polygon that writes its depth: newd) blended over it. Else the row is read. */
_Static_assert(R3DF_KF_TRANS << 9 == R3DF_KF_NEWD, "r3df_classify's newd");
_Static_assert(offsetof(struct r3df_solid, newd) == sizeof(void *) && (sizeof(void *) != 4 ||
    (offsetof(struct r3df_solid, fb) == 8 && offsetof(struct r3df_solid, clear0) == 12)), "r3df_cov_arm's offsets");
uint32_t r3df_dframe, r3df_dcov;
struct r3df_solid r3df_solid;
uint32_t r3df_at_stale[64];
BD_FN void r3df_frame_open(const r3d_ctx *c) {
    r3df_lcd_end(0);
    const uint32_t d3 = c->disp3DCnt, cc = c->clearColor;
    const int edge = d3 >> 5 & 1, blend = d3 >> 3 & 1, fog = d3 >> 7 & 1;
    const int opaque = (cc >> 16 & 31) == 31, fogKeeps = !fog || ((c->fogColor >> 16 & 31) == 31 && !(cc >> 15 & 1));
    uint32_t df = 0;
    if (blend && edge && !fog) df = DF_DIRECT | DF_SCAN | DF_EDGECOV;
    else if (blend && fogKeeps) df = DF_DIRECT;
    r3df_dframe = df;
    r3df_dcov = opaque ? 3 : 0;
    /* (a W depth is at most 0xFFFF << 8: nearer than a clear plane at 0xFFFFFF) */
    const int solid = df == DF_DIRECT && !opaque && !fog && r3df_direct && c->clearDepth == 0x7FFF;
    r3df_cuts = solid ? r3df_cuts | R3DF_CUT_SOLID : r3df_cuts & ~R3DF_CUT_SOLID;
    r3df_solid.ln = solid ? lnR : 0;
    r3df_solid.newd = 0;
    r3df_solid.fb = c->fb[0];
    r3df_solid.clear0 = !(cc >> 16 & 31);
    r3df_solid.fog = 0u - ((cc >> 15 | d3 >> 14 | !(r3df_cuts & R3DF_CUT_FOG)) & 1); /* (bit 14: a clear image has its own) */
    r3df_solid.cov = r3df_dcov;
    r3df_solid.fogOn = 0u - (uint32_t)fog;
    r3df_solid.at = 0u - (uint32_t)(edge | !(r3df_cuts & R3DF_CUT_ATTR));
}

/* the fog pass reads a line's attribute words for their fog bits, 60 cycles a group of four pixels (cache misses). nsmb-map
 * has fog on and not one polygon with it, zeldaph fogs 8 pixels in 100. A line without: its coverage as in a frame without
 * fog (above) */
void r3df_fog_line_ref(const r3d_ctx *c, int line, int x0, int x1); /* r3df_raster.c r3df_fog_line */
BD_FN void r3df_fog_row(const r3d_ctx *c, int line, int x0, int x1) {
    if (r3df_solid.fog >> (line >> 3) & 1) r3df_fog_line_ref(c, line, x0, x1);
    else r3df_dcov = r3df_solid.cov;
}

/* r3df_int.h. In place: range k ends at a line >= 2k - 1, so r[2k + 1] is written after r[0 .. 2k - 1] were read and,
 * with the counts one entry behind (c), never before r[2k] and r[2k + 1] were */
int32_t r3df_polylines;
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

BD_FN void r3df_prep_rows(int L0, uint32_t lm, uint32_t ccol, int32_t cdep, uint32_t cat) {
    for (uint32_t m = lm; m; m &= m - 1) {
        const int l = L0 + __builtin_ctz(m);
        const uint32_t s = (uint32_t)l & 63, need = AT_NEED(l);
        if (need & r3df_at_stale[s]) { r3df_rg_lo[s] = 0; r3df_rg_hi[s] = 256; }
        r3df_at_stale[s] = ~need;
    }
    r3df_prep_band_ref(L0, lm, ccol, cdep, cat);
}
