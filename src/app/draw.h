/* Drawing into platform_screen() (RGB565 320x240): after PocketSNES frontend/draw.h (f166d34), with the colours
 * of DESIGN.md section 4 (gpSP-Nspire's dark slate). Everything is clipped to the screen. */
#ifndef APP_DRAW_H
#define APP_DRAW_H
#include <stdint.h>
#include "fonts.h"
#include "platform.h"

/* 0xRRGGBB as RGB565. */
#define HEX(rgb) ((uint16_t) ((((rgb) >> 8) & 0xF800) | (((rgb) >> 5) & 0x07E0) | (((rgb) >> 3) & 0x001F)))

#define COLOR_BG        HEX(0x161A21)
#define COLOR_CARD      HEX(0x232934)
#define COLOR_CARD_EDGE HEX(0x343C4B)
#define COLOR_TEXT      HEX(0xE6E9EF)
#define COLOR_DIM       HEX(0x8A93A3)
#define COLOR_FAINT     HEX(0x5A6272)
#define COLOR_ACCENT    HEX(0x4C8DF0)
#define COLOR_VALUE     HEX(0xFFD27A)
#define COLOR_GOOD      HEX(0x6EE19A)
#define COLOR_BAD       HEX(0xFF7B7B)
#define COLOR_BLACK     HEX(0x000000)
#define COLOR_WHITE     HEX(0xFFFFFF)

#define FONT_SMALL  (&font_6x12)
#define FONT_MEDIUM (&font_8x16)
#define FONT_LARGE  (&font_12x24)

void draw_fill(uint16_t color);
void draw_rect(int x, int y, int w, int h, uint16_t color);
void draw_gradient(int x, int y, int w, int h, uint16_t top, uint16_t bottom);
void draw_round_rect(int x, int y, int w, int h, int r, uint16_t color);
void draw_round_frame(int x, int y, int w, int h, int r, uint16_t color);
/* Darkens what's there: to a half (1) or a quarter (2). */
void draw_shade(int x, int y, int w, int h, int amount);
void draw_pixels(int x, int y, int w, int h, const uint16_t *pixels);

/* UTF-8 (other bytes as Latin-1); only the letters' pixels are drawn. draw_string returns the x after the text. */
int  text_width(const struct Font *font, const char *text);
int  draw_string(const struct Font *font, const char *text, int x, int y, uint16_t color);
void draw_string_fit(const struct Font *font, const char *text, int x, int y, int max_w, uint16_t color);
void draw_string_right(const struct Font *font, const char *text, int right, int y, uint16_t color);
void draw_string_center(const struct Font *font, const char *text, int center, int y, uint16_t color);
#endif
