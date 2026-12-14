/* Screen layouts on 320x240 (DESIGN.md 2.3 "Screen layouts"), the picture conversion (core RGB6 -> RGB565), the
 * filtered 8:5 scale, the 4:1 inset and the touchpad -> DS touch mapping. Pure functions over buffers: no platform
 * calls, so the unit suites test them directly. */
#ifndef APP_LAYOUT_H
#define APP_LAYOUT_H
#include <stdint.h>
#include "platform.h"

#define DS_W 256
#define DS_H 192

enum {
    LAYOUT_SINGLE = 0,  /* L1: one screen 1:1, 256x192 at (32,24) */
    LAYOUT_INSET,       /* L2: main 256x192 at (0,24) + 64x48 inset of the other at (256,24) */
    LAYOUT_SIDE,        /* L3: both 160x120 side by side at y=60 */
    LAYOUT_STACKED,     /* L4 here: both 160x120 stacked, centred (80,0) and (80,120): the DS's own arrangement */
    LAYOUT_COUNT
};

/* Where a screen is drawn: rect, and its scale (1 = 1:1 256x192, 2 = 160x120 filtered, 4 = 64x48 inset), or w 0
 * when not shown. */
typedef struct { app_rect r; int kind; } screen_place;
enum { PLACE_NONE = 0, PLACE_1X = 1, PLACE_5_8 = 2, PLACE_QUARTER = 4 };

typedef struct {
    int layout;
    int swap;        /* 0: the main/first place shows the top screen; 1: the bottom */
    int peek;        /* L1 only: touch-peek active (the bottom screen shown while the pad is touched) */
} view_state;

/* The places of DS screen 0 (top) and 1 (bottom) for a view. */
void layout_places(const view_state *v, screen_place out[2]);
/* NDS_SHOW_* mask of the screens a view draws. */
uint32_t layout_shown_mask(const view_state *v);
const char *layout_name(int layout);
/* The rectangle free for the HUD in a layout (in a margin, never over a screen). */
app_rect layout_hud_rect(const view_state *v);
/* fe/polish2: the toasts' band at the bottom: below the picture where the layout has room, over its bottom edge where
 * not (STACKED); never over the HUD */
app_rect layout_toast_rect(const view_state *v);

/* Core RGB6 words (R bits 0-5, G 6-11, B 12-17) -> RGB565, n pixels (n even). */
void conv_rgb6_to_565(const uint32_t *src, uint16_t *dst, uint32_t n);
/* 256x192 RGB565 -> 160x120 at dst (dst_pitch pixels a line): an 8:5 box filter in both directions (output pixel
 * k of 5 covers source [1.6k, 1.6k+1.6) with integer weights 5 3 / 2 5 1 / 4 4 / 1 5 2 / 3 5, sum 8). */
void scale_5_8(const uint16_t *src, uint16_t *dst, int dst_pitch);
/* 256x192 -> 64x48: the mean of the 2x2 pixels at the centre of each 4x4 block. */
void scale_quarter(const uint16_t *src, uint16_t *dst, int dst_pitch);
/* 256x192 -> 256x192 at dst (copy with a pitch). */
void blit_1x(const uint16_t *src, uint16_t *dst, int dst_pitch);
/* Also keeps a contiguous 256x192 copy for later redraws and thumbnails. */
void blit_1x_retain(const uint16_t *src, uint16_t *retained, uint16_t *dst, int dst_pitch);
/* Draws screen pic (256x192 RGB565) into the 320x240 buffer at its place. */
void layout_draw_screen(uint16_t *screen, const screen_place *p, const uint16_t *pic);

/* Touchpad -> DS bottom-screen pixel (DESIGN.md 2.5): x = tx*256/width, y = 191 - ty*192/height (the pad's y grows
 * upward), with a 2% dead zone at each edge (the edges map to 0 and 255/191). Returns 0 when the pad has no size. */
int touch_map(int tx, int ty, int width, int height, int *dsx, int *dsy);
/* A DS bottom-screen pixel -> the 320x240 position where the bottom screen shows it, for the cursor. 0 when the
 * bottom screen is not shown. */
int touch_to_screen(const screen_place *bottom, int dsx, int dsy, int *sx, int *sy);
#endif
