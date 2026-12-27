/* r3df_bands.c (EXP-0118): parts of the frame driver (r3df_raster.c r3df_frame, r3df_frame_setup) that are not in the
 * profiled module: a change of its control flow or of a function's line would cost the module its profile
 * (docs/ROADMAP.md). Once a frame or once a band, out of line in .palext. */
#include "r3df_int.h"

#if defined(__arm__)
#define BD_FN __attribute__((noinline, section(".palext")))
#else
#define BD_FN __attribute__((noinline))
#endif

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
