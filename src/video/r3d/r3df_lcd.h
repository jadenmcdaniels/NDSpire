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
    uint16_t lut[1024] __attribute__((aligned(32)));   /* token to RGB565 */
} r3df_lcd_t;
extern r3df_lcd_t r3df_lcd;
extern int nds_r3d_emit;   /* headless r3demit=0: off, 1: when the guess is good (default), 2: always (tests) */
static inline uint16_t r3df_lcd_565(uint32_t c)
{
    return (uint16_t)(((c << 10) & 0xF800) | ((c & 0xFC0) >> 1) | ((c >> 13) & 31));
}
/* a token stored over the picture later on (off: its index in the layer) */
static inline void r3df_lcd_put(unsigned off, unsigned token)
{
    if (r3df_lcd.on) r3df_lcd.at[(int)(off & 255) * r3df_lcd.dx + (int)(off >> 8) * r3df_lcd.dy] = r3df_lcd.lut[token];
}
static inline void r3df_lcd_color(unsigned ix, uint32_t c)
{
    if (r3df_lcd.on) r3df_lcd.lut[ix] = r3df_lcd_565(c);
}
/* at the start of a batch: does it write its picture? */
static inline int r3df_lcd_begin(void)
{
    r3df_lcd.on = r3df_lcd.at != 0;
    if (r3df_lcd.on && r3df_lcd.dy > 0) r3df_lcd.flat[r3df_lcd.screen] = 1;
    return r3df_lcd.on;
}
/* rows y..y+3 (y a multiple of 4) from the depth rows, or from tokens 256 apart */
void r3df_lcd_rows(const uint32_t *z, int y);
void r3df_lcd_tokens(const uint16_t *t, int y);
#ifdef __cplusplus
}
#endif
#endif
