#include "banner.h"

void banner_icon_rgb565(const uint8_t *b, uint16_t out[32 * 32])
{
    const uint8_t *data = b + 0x20, *pal = b + 0x220;
    int ty, tx, y, x;
    for (ty = 0; ty < 4; ty++)
        for (tx = 0; tx < 4; tx++)
            for (y = 0; y < 8; y++)
                for (x = 0; x < 8; x++) {
                    uint32_t i = (uint32_t)((ty * 4 + tx) * 64 + y * 8 + x), idx = (i & 1) ? data[i >> 1] >> 4 : data[i >> 1] & 15;
                    uint32_t c = idx ? (uint32_t)(pal[idx * 2] | pal[idx * 2 + 1] << 8) : 0xFFFFu;
                    uint32_t r = (c & 31) * 255 / 31, g = (c >> 5 & 31) * 255 / 31, bl = (c >> 10 & 31) * 255 / 31;
                    out[(ty * 8 + y) * 32 + tx * 8 + x] = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (bl >> 3));
                }
}

void banner_title(const uint8_t *b, int lang, char *out, uint32_t n)
{
    const uint8_t *t = b + 0x240 + 0x100 * lang;
    uint32_t i, k = 0;
    if (!n) return;
    if (lang < 0 || lang > 5) { out[0] = 0; return; }
    for (i = 0; i < 128 && k + 1 < n; i++) {
        uint32_t u = t[i * 2] | t[i * 2 + 1] << 8;
        if (!u) break;
        out[k++] = u == '\n' ? ' ' : (u >= 0x20 && u < 0x7F) ? (char)u : '?';
    }
    out[k] = 0;
}
