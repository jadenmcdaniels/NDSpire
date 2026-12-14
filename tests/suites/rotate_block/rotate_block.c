#include "check.h"
#include "rotate.h"
#include <string.h>

static _Alignas(4) uint16_t source[320 * 192 + 1];
static _Alignas(4) uint16_t actual[240 * 320], expected[240 * 320];

static void check_block(int offset, int pitch, int x, int y, int w, int h)
{
    const uint16_t *src = source + offset;
    memset(expected, 0xa5, sizeof(expected));
    memcpy(actual, expected, sizeof(actual));
    for (int row = 0; row < h; row++)
        for (int col = 0; col < w; col++)
            expected[(x + col) * 240 + 239 - (y + row)] = src[row * pitch + col];

    rotate_block(src, pitch, x, y, w, h, actual);
    CHECK_MEM(actual, expected, sizeof(actual));
}

void suite_run(void)
{
    uint32_t state = 1;
    for (size_t i = 0; i < sizeof(source) / sizeof(source[0]); i++) {
        state = 1664525u * state + 1013904223u;
        source[i] = state >> 16;
    }
    check_block(0, 320, 32, 24, 256, 192);
    const int pitches[] = { 320, 19, 20 };
    for (int p = 0; p < 3; p++)
        for (int offset = 0; offset <= 1; offset++)
            for (int y = 0; y <= 1; y++)
                for (int w = 1; w <= 5; w++)
                    for (int h = 7; h <= 17; h++)
                        check_block(offset, pitches[p], 320 - w, y, w, h);
}
