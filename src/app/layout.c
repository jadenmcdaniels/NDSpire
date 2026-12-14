/* Layout geometry, picture conversion and scaling, touch mapping (layout.h). Integer only. */
#include <string.h>
#include "fe_api.h"
#include "layout.h"

static const char *const names[LAYOUT_COUNT] = { "Single 1:1", "Main + inset", "Side by side", "Stacked" };

const char *layout_name(int layout)
{
    return layout >= 0 && layout < LAYOUT_COUNT ? names[layout] : "?";
}

static app_rect rect(int x, int y, int w, int h)
{
    app_rect r = { (int16_t) x, (int16_t) y, (int16_t) w, (int16_t) h };
    return r;
}

void layout_places(const view_state *v, screen_place out[2])
{
    int first = v->swap ? 1 : 0, second = first ^ 1;
    memset(out, 0, 2 * sizeof *out);
    switch (v->layout) {
    default:
    case LAYOUT_SINGLE: {
        int shown = v->peek ? 1 : first;
        out[shown].r = rect(32, 24, DS_W, DS_H);
        out[shown].kind = PLACE_1X;
        break;
    }
    case LAYOUT_INSET:
        out[first].r = rect(0, 24, DS_W, DS_H);
        out[first].kind = PLACE_1X;
        out[second].r = rect(256, 24, 64, 48);
        out[second].kind = PLACE_QUARTER;
        break;
    case LAYOUT_SIDE:
        out[first].r = rect(0, 60, 160, 120);
        out[second].r = rect(160, 60, 160, 120);
        out[first].kind = out[second].kind = PLACE_5_8;
        break;
    case LAYOUT_STACKED:
        out[first].r = rect(80, 0, 160, 120);
        out[second].r = rect(80, 120, 160, 120);
        out[first].kind = out[second].kind = PLACE_5_8;
        break;
    }
}

uint32_t layout_shown_mask(const view_state *v)
{
    screen_place p[2];
    layout_places(v, p);
    return (p[0].kind ? NDS_SHOW_TOP : 0) | (p[1].kind ? NDS_SHOW_BOTTOM : 0);
}

app_rect layout_hud_rect(const view_state *v)
{
    switch (v->layout) {
    case LAYOUT_INSET:   return rect(256, 216, 64, 24);  /* under the inset, bottom right */
    case LAYOUT_SIDE:    return rect(0, 0, 320, 14);     /* the top band */
    case LAYOUT_STACKED: return rect(0, 0, 80, 40);      /* the left margin */
    default:             return rect(0, 0, 320, 24);     /* L1: the 24 px top band */
    }
}

app_rect layout_toast_rect(const view_state *v)
{
    switch (v->layout) {
    case LAYOUT_INSET:   return rect(0, 216, 256, 24);   /* under the big screen, beside the HUD */
    case LAYOUT_STACKED: return rect(80, 216, 160, 24);  /* over the bottom screen's last 24 lines (no room below) */
    default:             return rect(0, 216, 320, 24);   /* L1: the 24 px band under the picture; SIDE: the bottom margin */
    }
}

void conv_rgb6_to_565(const uint32_t *src, uint16_t *dst, uint32_t n)
{
    uint32_t *d = (uint32_t *) dst;
    for (uint32_t i = 0; i < n; i += 2) {
        uint32_t a = src[i], b = src[i + 1];
        uint32_t pa = ((a << 10) & 0xF800) | (a & 0x0FC0) >> 1 | ((a >> 13) & 0x1F);
        uint32_t pb = ((b << 10) & 0xF800) | (b & 0x0FC0) >> 1 | ((b >> 13) & 0x1F);
        *d++ = pa | pb << 16;
    }
}

/* RGB565 spread so each channel has 3 bits of headroom: G in bits 21-26, R 11-15, B 0-4. */
#define SPREAD(c) (((uint32_t) (c) & 0xF81Fu) | (((uint32_t) (c) & 0x07E0u) << 16))
#define SPMASK 0x07E0F81Fu
#define PACK(s) ((uint16_t) (((s) & 0xF81Fu) | (((s) >> 16) & 0x07E0u)))

/* 8 source pixels (spread) -> 5 outputs, each a weighted sum of 8ths (left in 8x scale). */
static inline void h5(const uint32_t *s, uint32_t *o)
{
    o[0] = s[0] * 5 + s[1] * 3;
    o[1] = s[1] * 2 + s[2] * 5 + s[3];
    o[2] = (s[3] + s[4]) * 4;
    o[3] = s[4] + s[5] * 5 + s[6] * 2;
    o[4] = s[6] * 3 + s[7] * 5;
}

/* Filter an 8x8 tile horizontally, then vertically, rounding at each pass. */
void scale_5_8(const uint16_t *src, uint16_t *dst, int dst_pitch)
{
    for (int y = 0; y < DS_H; y += 8) {
        for (int x = 0; x < DS_W; x += 8) {
            uint32_t rows[8][5];
            for (int row = 0; row < 8; row++) {
                uint32_t samples[8];
                const uint16_t *line = src + (y + row) * DS_W + x;
                for (int i = 0; i < 8; i++) samples[i] = SPREAD(line[i]);
                h5(samples, rows[row]);
            }
            for (int col = 0; col < 5; col++) {
                uint32_t samples[8], filtered[5];
                for (int i = 0; i < 8; i++) samples[i] = (rows[i][col] >> 3) & SPMASK;
                h5(samples, filtered);
                for (int k = 0; k < 5; k++)
                    dst[((y / 8) * 5 + k) * dst_pitch + (x / 8) * 5 + col] = PACK(filtered[k] >> 3);
            }
        }
    }
}

void scale_quarter(const uint16_t *src, uint16_t *dst, int dst_pitch)
{
    for (int y = 0; y < 48; y++) {
        const uint16_t *s = src + (y * 4 + 1) * DS_W + 1;
        uint16_t *d = dst + y * dst_pitch;
        for (int x = 0; x < 64; x++, s += 4) {
            uint32_t sum = SPREAD(s[0]) + SPREAD(s[1]) + SPREAD(s[DS_W]) + SPREAD(s[DS_W + 1]);
            d[x] = PACK((sum >> 2) & SPMASK);
        }
    }
}

#if defined(__arm__) && !defined(__thumb__)
static void copy_row_256(uint16_t *dst, const uint16_t *src)
{
    if ((((uintptr_t) dst | (uintptr_t) src) & 3) == 0) {
        const uint32_t *s = (const uint32_t *) src;
        uint32_t *d = (uint32_t *) dst;
        const uint32_t *end = s + 128; /* 256 uint16_t = 128 words = 16 x 8 words */
        __asm__ volatile (
            "1:\n\t"
            "ldmia %[s]!, {r4-r10, r12}\n\t"
            "stmia %[d]!, {r4-r10, r12}\n\t"
            "cmp %[s], %[e]\n\t"
            "bne 1b\n\t"
            : [s] "+r" (s), [d] "+r" (d)
            : [e] "r" (end)
            : "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r12", "cc", "memory");
        return;
    }
    memcpy(dst, src, DS_W * sizeof *dst);
}

static void copy_row_256_dual(uint16_t *dst1, uint16_t *dst2, const uint16_t *src)
{
    if ((((uintptr_t) dst1 | (uintptr_t) dst2 | (uintptr_t) src) & 3) == 0) {
        const uint32_t *s = (const uint32_t *) src;
        uint32_t *d1 = (uint32_t *) dst1;
        uint32_t *d2 = (uint32_t *) dst2;
        const uint32_t *end = s + 128;
        __asm__ volatile (
            "1:\n\t"
            "ldmia %[s]!, {r4-r10, r12}\n\t"
            "stmia %[d1]!, {r4-r10, r12}\n\t"
            "stmia %[d2]!, {r4-r10, r12}\n\t"
            "cmp %[s], %[e]\n\t"
            "bne 1b\n\t"
            : [s] "+r" (s), [d1] "+r" (d1), [d2] "+r" (d2)
            : [e] "r" (end)
            : "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r12", "cc", "memory");
        return;
    }
    memcpy(dst1, src, DS_W * sizeof *dst1);
    memcpy(dst2, src, DS_W * sizeof *dst2);
}
#endif

void blit_1x(const uint16_t *src, uint16_t *dst, int dst_pitch)
{
    for (int y = 0; y < DS_H; y++)
#if defined(__arm__) && !defined(__thumb__)
        copy_row_256(dst + y * dst_pitch, src + y * DS_W);
#else
        memcpy(dst + y * dst_pitch, src + y * DS_W, DS_W * 2);
#endif
}

void blit_1x_retain(const uint16_t *src, uint16_t *retained, uint16_t *dst, int dst_pitch)
{
    for (int y = 0; y < DS_H; y++) {
        const uint16_t *row = src + y * DS_W;
#if defined(__arm__) && !defined(__thumb__)
        copy_row_256_dual(retained + y * DS_W, dst + y * dst_pitch, row);
#else
        memcpy(retained + y * DS_W, row, DS_W * sizeof *row);
        memcpy(dst + y * dst_pitch, row, DS_W * sizeof *row);
#endif
    }
}

void layout_draw_screen(uint16_t *screen, const screen_place *p, const uint16_t *pic)
{
    uint16_t *d = screen + p->r.y * SCREEN_W + p->r.x;
    switch (p->kind) {
    case PLACE_1X: blit_1x(pic, d, SCREEN_W); break;
    case PLACE_5_8: scale_5_8(pic, d, SCREEN_W); break;
    case PLACE_QUARTER: scale_quarter(pic, d, SCREEN_W); break;
    default: break;
    }
}

int touch_map(int tx, int ty, int width, int height, int *dsx, int *dsy)
{
    if (width <= 0 || height <= 0) return 0;
    /* 2% dead zone at each edge: the usable span is the middle 96% */
    int dx = width / 50, dy = height / 50, uw = width - 2 * dx, uh = height - 2 * dy;
    int x = tx - dx, y = ty - dy;
    if (x < 0) x = 0;
    if (x > uw - 1) x = uw - 1;
    if (y < 0) y = 0;
    if (y > uh - 1) y = uh - 1;
    *dsx = x * DS_W / uw;
    *dsy = DS_H - 1 - y * DS_H / uh;
    return 1;
}

int touch_to_screen(const screen_place *bottom, int dsx, int dsy, int *sx, int *sy)
{
    switch (bottom->kind) {
    case PLACE_1X: *sx = bottom->r.x + dsx; *sy = bottom->r.y + dsy; return 1;
    case PLACE_5_8: *sx = bottom->r.x + dsx * 5 / 8; *sy = bottom->r.y + dsy * 5 / 8; return 1;
    case PLACE_QUARTER: *sx = bottom->r.x + dsx / 4; *sy = bottom->r.y + dsy / 4; return 1;
    default: return 0;
    }
}
