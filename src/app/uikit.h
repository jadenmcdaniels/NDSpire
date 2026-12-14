/* The menus' drawing kit, after gpSP r19's nspire_ui.c / nspire_ui_screens.c (its look, docs/ui/r19.txt in
 * the gpSP tree): a white page, black type in one monospaced face (IBM Plex Mono) at one size in two weights, every
 * letter a capital, things shown as a shop shows them (a picture with one name under it), the picked thing a block
 * with its type in white. Names are uk_* (src/app/dev has ui_* names of its own for the exit panel). Everything
 * draws into platform_screen() (320x240 RGB565) and is clipped to it. Integer only. PROVENANCE.md has what came
 * from where. */
#ifndef APP_UIKIT_H
#define APP_UIKIT_H
#include <stddef.h>
#include <stdint.h>
#include "platform.h"

/* ---- type ---- */
struct uk_glyph { uint16_t bits; int8_t x, y; uint8_t w, h; };
struct uk_kern { uint16_t pair; int16_t adjust; };
struct uk_font {
    const struct uk_glyph *glyphs;   /* [char][phase] */
    const uint8_t *bits;             /* 4 bits a pixel, rows padded to bytes */
    const uint16_t *advance;         /* 1/64 pixel */
    const struct uk_kern *kern;
    uint16_t kern_count;
    uint8_t ascent, descent;
    uint8_t phases;                  /* positions between pixels its glyphs are drawn at */
};
/* The one size (12 px, capitals 9 high), two weights: names and choices bold, the rest regular. */
extern const struct uk_font uk_font, uk_font_bold;

/* Characters drawn from control codes (the font's slots 1-8). */
#define UK_ELLIPSIS "\x01"
#define UK_DOT      "\x02"   /* the middle dot between facts */
#define UK_ARROW_L  "\x05"
#define UK_ARROW_U  "\x06"
#define UK_ARROW_R  "\x07"
#define UK_ARROW_D  "\x08"

/* ---- colour ---- */
#define UK_RGB(r, g, b) ((uint16_t) ((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
#define UK_BG     UK_RGB(0xFF, 0xFF, 0xFF)
#define UK_TEXT   UK_RGB(0x00, 0x00, 0x00)
#define UK_MUTED  UK_RGB(0x54, 0x54, 0x54)   /* the one grey: what is in the back */
#define UK_INK    UK_RGB(0xFF, 0xFF, 0xFF)   /* type on the black block */
/* The body's picked block: black, or the game's accent colour (DESIGN.md 4, uk_accent_of) with its type white or
 * black, whichever reads. The top row's block is always black. */
extern uint16_t uk_accent, uk_accent_ink;
void uk_set_accent(uint16_t accent);         /* 0: black */
/* A banner icon's accent: the most saturated colour of its 16-colour palette (banner + 0x220, 15-bit BGR; colour 0
 * is transparent and left out), lightened toward white when it is too dark to read as a colour. 0 when the
 * palette has no colour at all (greys only). */
uint16_t uk_accent_of(const uint8_t *banner);
/* Black (UK_TEXT) or white type on colour c, whichever contrasts more. */
uint16_t uk_ink_on(uint16_t c);

/* ---- the grid every screen uses (pixels; text y is a baseline): r19 nspire_ui.h ---- */
#define UK_MARGIN     8      /* the one left edge */
#define UK_HEAD_BASE  18     /* the top row's baseline (the tabs, or a page's path) */
#define UK_HEAD_Y     5      /* the top row's block: rows 5-22 */
#define UK_TOP        36     /* the body's first line */
#define UK_LINE_H     18
#define UK_LINE_BASE  13
#define UK_LINES      10     /* the body's lines: it ends on row 216 */
#define UK_FOOT_Y     222    /* the band */
#define UK_FOOT_BASE  235
/* the items' grid: three by two, a picture and its name under it (r19 G_*; the picture 96 x 72 here: the DS's 4:3
 * at 3/8, where gpSP's GBA pictures are 96 x 64) */
#define UK_PIC_W      96
#define UK_PIC_H      72
#define UK_G_X(c)     (8 + (c) * (UK_PIC_W + 8))   /* x 8, 112, 216 */
#define UK_G_Y0       30
#define UK_G_RSTEP    96
#define UK_G_BLOCK    (UK_PIC_H + 1)   /* the name's block under the picture's top: 18 rows */
#define UK_G_PLATE    4                /* the picked one's block reaches this far either side of its picture */
#define UK_GRID_ITEMS 6
/* settings as tiles: a name over its value, rows of 45 from UK_TOP, four on the screen */
#define UK_TILE_PITCH 45
#define UK_TILE_BLOCK 29
#define UK_TILE_ROWS  4

/* ---- shapes ---- */
void uk_fill(uint16_t color);
void uk_rect(int x, int y, int w, int h, uint16_t color);
void uk_frame(int x, int y, int w, int h, uint16_t color);   /* a 1-pixel outline */

/* ---- text (every letter a capital, whatever is passed) ---- */
int  uk_text(int x, int y, const char *s, const struct uk_font *f, uint16_t color);   /* returns the x after it */
int  uk_text_width(const char *s, const struct uk_font *f);
int  uk_text_right(int right, int y, const char *s, const struct uk_font *f, uint16_t color);
int  uk_text_center(int center, int y, const char *s, const struct uk_font *f, uint16_t color);
void uk_clip(int x0, int x1);                 /* text only between x0 and x1; uk_clip(0, SCREEN_W) resets */
char *uk_fit(const char *s, const struct uk_font *f, int max_w, char *out, size_t size);   /* cut with "..." */
/* s in lines of at most max_w (breaking at spaces), at most max_lines (the last one cut); returns the lines taken */
int  uk_wrap(int x, int y, int line_h, int max_w, int max_lines, const char *s, const struct uk_font *f, uint16_t color);
int  uk_wrap_center(int center, int y, int line_h, int max_w, int max_lines, const char *s, const struct uk_font *f,
                    uint16_t color);
/* A text w wide at x: cut with "...", except while picked, where after a second it runs left a pixel at a time (30
 * px a second) and comes round again from the right after a gap (ms: how long it has been picked). Returns 1 while
 * it runs (the screen is drawn again while it moves). */
int  uk_line_text(int x, int y, int w, const char *s, const struct uk_font *f, uint16_t color, int picked, unsigned ms);
int  uk_scroll_after(unsigned ms, int period);

/* ---- the screen's parts ---- */
/* The top row: a word in each corner, the ones between centred. focus: the arrows are on the row (word `on` the
 * black block, every word black); else word `on` black and the others grey. */
void uk_nav(const char *const *names, int count, int on, int focus);
/* A page's top row: where it is, "SETTINGS/KEYS" (steps before the last grey), a note at the right (or NULL). */
void uk_path(const char *path, const char *note);
/* The band (rows 222-239): at its left what the picked thing is, at its right the keys that are not obvious (pairs
 * of key and what it does: as many as fit, the first first). */
void uk_band(const char *left, const char *const *pairs, int count);
/* The band: the keys from the left. */
void uk_footer(const char *const *pairs, int count);
/* The band: what just happened (whole band). */
void uk_status(const char *text);
/* A scroll position along the right edge between y0 and y1 (nothing when everything shows). */
void uk_scrollbar(int x, int y0, int y1, int first, int shown, int count);

/* An item's name under its picture at x, y (the picture's top-left): centred; picked: white on the block (the
 * accent). Returns 1 while it runs (picked, too long). */
int  uk_item_name(int x, int y, const char *name, int picked, unsigned ms);
/* A settings tile at x, y (its top), w wide: its name over its value (value "": the name alone, in the middle);
 * picked: the block; editing: the value between < >. Returns 1 while a text in it runs. */
int  uk_tile(int x, int y, int w, const char *name, const char *value, int picked, int editing, unsigned ms);
int  uk_tile_w(int cols);
int  uk_tile_x(int cols, int col);

/* ---- pictures (RGB565) ---- */
void uk_blit(int x, int y, const uint16_t *src, int w, int h, int pitch);
/* Area-averaged scaling down (or the same size): dst is dw x dh, packed. sw up to 512. */
void uk_scale(uint16_t *dst, int dw, int dh, const uint16_t *src, int sw, int sh, int pitch);
/* A w x h picture at x, y; grey: as a black and white print (an item that is not the picked one). */
void uk_picture(int x, int y, const uint16_t *src, int w, int h, int pitch, int grey);
/* A 32x32 banner icon at twice its size (64x64, each pixel a 2x2 block: the icons are pixel art, any other
 * factor would blur or uneven them); grey as uk_picture. */
void uk_icon_2x(int x, int y, const uint16_t *icon, int grey);

/* When something happened, in words, from then and now (seconds, UTC): style 0 "JUST NOW", "5 MIN AGO", "2 HOURS
 * AGO", "YESTERDAY", "3 DAYS AGO", "LAST WEEK", "OCT 14"; style 1 (narrow) "NOW", "5 MIN", "2 H", "MON", "OCT 14".
 * "" when then is not known (before 2020) or after now. (gpSP r19 ui_when.) */
void uk_when(uint32_t then, uint32_t now, int style, char *out, size_t size);
#endif
