/* probe_math: timer and MB/s arithmetic of calc_probe, the profile thresholds and the strip turn. */
#include <string.h>
#include "check.h"
#include "probe_core.h"

void suite_run(void)
{
    /* wrap-safe elapsed */
    CHECK_EQ_U32(probe_elapsed(10, 110), 100);
    CHECK_EQ_U32(probe_elapsed(0xFFFFFF00u, 0x100u), 0x200);
    CHECK_EQ_U32(probe_elapsed(5, 5), 0);
    /* ticks to us / ms*100 at 32768 Hz */
    CHECK_EQ_U32(probe_ticks_to_us(32768), 1000000);
    CHECK_EQ_U32(probe_ticks_to_us(1), 31);          /* 30.52 */
    CHECK_EQ_U32(probe_ticks_to_us(0), 0);
    CHECK_EQ_U32(probe_ticks_to_ms_x100(32768), 100000);
    CHECK_EQ_U32(probe_ticks_to_ms_x100(76), 232);   /* the 2.33 ms strip turn is about 76 ticks */
    CHECK_EQ_U32(probe_ticks_to_ms_x100(56), 171);   /* 1.71 ms */
    CHECK_EQ_U32(probe_ticks_to_ms_x100(32768u * 3600), 360000000);   /* one hour: the 64-bit intermediate does not overflow */
    /* MiB/s * 100 */
    CHECK_EQ_U32(probe_mbps_x100(1u << 20, 32768), 100);            /* 1 MiB in 1 s */
    CHECK_EQ_U32(probe_mbps_x100(32u << 20, 32768 * 15), 213);      /* 32 MiB in 15 s = 2.13 */
    CHECK_EQ_U32(probe_mbps_x100(8u << 20, 100), 262144);
    CHECK_EQ_U32(probe_mbps_x100(1000, 0), 0);
    CHECK_EQ_U32(probe_mbps_x100(0, 100), 0);
    CHECK_EQ_U32(probe_mbps_x100(4000000000ull, 32768), 381470);    /* 64-bit: 3814.70 MiB/s */
    /* profile thresholds */
    CHECK(!strcmp(probe_profile(64), "A"));
    CHECK(!strcmp(probe_profile(12), "A"));
    CHECK(!strcmp(probe_profile(11), "B"));
    CHECK(!strcmp(probe_profile(8), "B"));
    CHECK(!strcmp(probe_profile(7), "C"));
    CHECK(!strcmp(probe_profile(0), "C"));
    /* strip turn: dst[x*h + (h-1-y)] == src[y*w + x] for sizes that are and are not multiples of 8 */
    static const uint32_t sizes[][2] = { {320, 240}, {256, 192}, {13, 11}, {1, 1}, {8, 9} };
    for (unsigned k = 0; k < sizeof sizes / sizeof sizes[0]; k++) {
        uint32_t w = sizes[k][0], h = sizes[k][1];
        static uint16_t s[320 * 240], d[320 * 240];
        for (uint32_t i = 0; i < w * h; i++) { s[i] = (uint16_t) (i * 40503u + 1); d[i] = 0; }
        probe_turn(d, s, w, h);
        uint32_t bad = 0;
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++)
                bad += d[x * h + (h - 1 - y)] != s[y * w + x];
        CHECK_EQ_U32(bad, 0);
    }
}
