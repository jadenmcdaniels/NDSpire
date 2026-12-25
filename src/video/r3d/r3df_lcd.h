/* W1.3 (EXP-0113): the packed 3D picture written into the frontend's portrait buffer (or, without a turn target, the
 * GPU's 256 x 192 RGB565 picture) while its rows are at hand
 * (the depth rows in on-chip memory, or a block of a stored view just decoded in the data cache), so that the 2D batch
 * need not read the 96 KB of tokens back from SDRAM. The tokens are still written: the 2D batch, a capture, a state
 * load or the next frame may read them. Only the 2D batch knows whether the picture is pure 3D, long after the raster
 * ran, so the target is a guess: g2d skips a strip of pure 3D only when `sent` is the target it draws to. */
#ifndef R3DF_LCD_H
#define R3DF_LCD_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint16_t *at;     /* where pixel (0, 0) of the next batch goes, NULL: nowhere (set around the batch by the core) */
    int dx, dy;       /* in halfwords: pixel (x, y) at at[x * dx + y * dy]: pitch and -1 turned, 1 and 256 not */
    int on;           /* this batch has written its picture so far */
    uint16_t *sent;   /* the target that holds the whole packed picture of this frame, or NULL */
    int lutless;      /* 1024: sent, so the 2D batch need not make its own table (g2d_lcd.c); else 0 */
    int screen;
    uint8_t flat[2];  /* per screen: a batch wrote over its RGB565 picture (Gpu::turnLatch) */
    unsigned n[2];    /* table entries made, lower and upper half */
    uint32_t frames, strips;   /* pictures sent, 4-line strips the 2D batch did not have to turn (not state) */
    uint16_t *lut;    /* 1024-entry token->RGB565 table (2 KB in scanRows SRAM + 6144, or heap fallback) */
} r3df_lcd_t;
extern r3df_lcd_t r3df_lcd;
extern int nds_r3d_emit;   /* headless r3demit=0: off, 1: when the guess is good (default), 2: always (tests) */
static inline uint16_t r3df_lcd_565(uint32_t c)
{
    return (uint16_t)(((c << 10) & 0xF800) | ((c & 0xFC0) >> 1) | ((c >> 13) & 31));
}
/* Everything below is out of line in .palext, last in the code, so that the raster's hot functions and the code of
 * scenes that never send a picture move as little as they can (EXP-0113) */
#ifdef __arm__
#define R3DF_LCD_FN __attribute__((noinline, section(".palext")))
void r3df_lcd_rows_arm(const uint32_t *z, uint32_t *d, int pitch, const uint16_t *lut);
void r3df_lcd_rows_flat_arm(const uint32_t *z, uint32_t *d, const uint16_t *lut);
void r3df_lcd_tokens_arm(const uint16_t *t, uint32_t *d, int pitch, const uint16_t *lut);
void r3df_lcd_tokens_flat_arm(const uint16_t *t, uint32_t *d, const uint16_t *lut);
#else
#define R3DF_LCD_FN __attribute__((noinline))
#endif
/* a token stored over the picture later on (off: its index in the layer), a colour added to the table */
void r3df_lcd_put(unsigned off, unsigned token);
void r3df_lcd_color(unsigned ix, uint32_t c);
/* at the start of a batch: does it write its picture? */
int r3df_lcd_begin(void);
/* the batch's picture is whole (packed: as tokens), or nothing of it counts */
void r3df_lcd_end(int packed);
/* the table from a whole palette */
void r3df_lcd_palette(const uint32_t *pal, unsigned n);
/* rows y..y+3 (y a multiple of 4) from the depth rows, or from tokens 256 apart */
void r3df_lcd_rows(const uint32_t *z, int y);
void r3df_lcd_tokens(const uint16_t *t, int y);
#ifdef __cplusplus
}
#endif
#endif
