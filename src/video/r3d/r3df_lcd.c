/* W1.3 (EXP-0113): see r3df_lcd.h. The C kernels are the reference of r3df_lcd_arm.S. */
#include "r3df_lcd.h"
#include <stdlib.h>
r3df_lcd_t r3df_lcd;
typedef uint32_t __attribute__((may_alias)) r3df_lcd_pair;
int nds_r3d_emit = 1;
extern int r3df_use_asm;
extern void *r3df_rows(void);

static R3DF_LCD_FN int ensure_lut(void)
{
    uint8_t *rows = (uint8_t *)r3df_rows();
    if (rows) {
        /* 8 KB on-chip SRAM block (r3df_scan.h): z[4][256] (0..4095) and prev[2][256] (4096..6143) leave
         * 6144..8191 (2 KB) unused by r3df_pal_frame and v35_fetch. Zero extra .bss, 5x faster refills. */
        r3df_lcd.lut = (uint16_t *)(void *)(rows + 6144);
        return 1;
    }
    static uint16_t *fallback;
    if (!fallback) fallback = (uint16_t *)malloc(1024 * sizeof(uint16_t));
    if (!fallback) return 0;
    r3df_lcd.lut = fallback;
    return 1;
}

R3DF_LCD_FN void r3df_lcd_rows(const uint32_t *z, int y)
{
    const uint16_t *lut = r3df_lcd.lut;
    if (r3df_lcd.dy > 0) {
        uint16_t *o = r3df_lcd.at + y * r3df_lcd.dy;
#ifdef __arm__
        if (r3df_use_asm) { r3df_lcd_rows_flat_arm(z, (uint32_t *)(void *)o, lut); return; }
#endif
        for (int i = 0; i < 1024; i++) o[i] = lut[z[i] & 1023];
        return;
    }
    r3df_lcd_pair *d = (r3df_lcd_pair *)(void *)(r3df_lcd.at - (y + 3));
#ifdef __arm__
    if (r3df_use_asm) { r3df_lcd_rows_arm(z, d, r3df_lcd.dx * 2, lut); return; }
#endif
    for (int x = 0; x < 256; x++, z++) {
        r3df_lcd_pair *p = d + x * (r3df_lcd.dx / 2);
        p[0] = lut[z[768] & 1023] | (uint32_t)lut[z[512] & 1023] << 16;
        p[1] = lut[z[256] & 1023] | (uint32_t)lut[z[0] & 1023] << 16;
    }
}

R3DF_LCD_FN void r3df_lcd_tokens(const uint16_t *t, int y)
{
    const uint16_t *lut = r3df_lcd.lut;
    if (r3df_lcd.dy > 0) {
        uint16_t *o = r3df_lcd.at + y * r3df_lcd.dy;
#ifdef __arm__
        if (r3df_use_asm && !((uintptr_t)t & 3)) {
            r3df_lcd_tokens_flat_arm(t, (uint32_t *)(void *)o, lut);
            return;
        }
#endif
        for (int i = 0; i < 1024; i += 2)
            *(r3df_lcd_pair *)(void *)(o + i) = lut[t[i]] | (uint32_t)lut[t[i + 1]] << 16;
        return;
    }
    r3df_lcd_pair *d = (r3df_lcd_pair *)(void *)(r3df_lcd.at - (y + 3));
#ifdef __arm__
    if (r3df_use_asm) {
        r3df_lcd_tokens_arm(t, d, r3df_lcd.dx * 2, lut);
        return;
    }
#endif
    for (int x = 0; x < 256; x++, t++) {
        r3df_lcd_pair *p = d + x * (r3df_lcd.dx / 2);
        p[0] = lut[t[768]] | (uint32_t)lut[t[512]] << 16;
        p[1] = lut[t[256]] | (uint32_t)lut[t[0]]   << 16;
    }
}

R3DF_LCD_FN void r3df_lcd_put(unsigned off, unsigned token)
{
    if (r3df_lcd.on) r3df_lcd.at[(int)(off & 255) * r3df_lcd.dx + (int)(off >> 8) * r3df_lcd.dy] = r3df_lcd.lut[token];
}
R3DF_LCD_FN void r3df_lcd_color(unsigned ix, uint32_t c)
{
    if (r3df_lcd.on) r3df_lcd.lut[ix] = r3df_lcd_565(c);
}
R3DF_LCD_FN int r3df_lcd_begin(void)
{
    r3df_lcd.on = r3df_lcd.at != 0 && ensure_lut();
    r3df_lcd.n[0] = 0;
    r3df_lcd.n[1] = 512;
    if (r3df_lcd.on && r3df_lcd.dy > 0) r3df_lcd.flat[r3df_lcd.screen] = 1;
    return r3df_lcd.on;
}
R3DF_LCD_FN void r3df_lcd_end(int packed)
{
    r3df_lcd.sent = 0;
    r3df_lcd.lutless = 0;
    if (packed && r3df_lcd.on) {
        r3df_lcd.sent = r3df_lcd.at;
        r3df_lcd.lutless = 1024;
        r3df_lcd.frames++;
    }
    r3df_lcd.on = 0;
}
R3DF_LCD_FN void r3df_lcd_palette(const uint32_t *pal, unsigned n)
{
    uint16_t *lut = r3df_lcd.lut;
    for (unsigned k = 0; k < n; k++) lut[k] = r3df_lcd_565(pal[k]);
}
