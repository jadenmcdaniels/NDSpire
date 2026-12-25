/* W1.3 (EXP-0113): see r3df_lcd.h. The C kernels are the reference of r3df_lcd_arm.S. */
#include "r3df_lcd.h"
r3df_lcd_t r3df_lcd;
typedef uint32_t __attribute__((may_alias)) r3df_lcd_pair;
int nds_r3d_emit = 1;
extern int r3df_use_asm;
#ifdef __arm__
void r3df_lcd_rows_arm(const uint32_t *z, uint32_t *d, int pitch, const uint16_t *lut);
void r3df_lcd_tokens_arm(const uint16_t *t, uint32_t *d, int pitch, const uint16_t *lut);
void r3df_lcd_rows_flat_arm(const uint32_t *z, uint32_t *d, const uint16_t *lut);
void r3df_lcd_tokens_flat_arm(const uint16_t *t, uint32_t *d, const uint16_t *lut);
#endif
void r3df_lcd_rows(const uint32_t *z, int y)
{
    if (r3df_lcd.dy > 0) {
        uint16_t *o = r3df_lcd.at + y * r3df_lcd.dy;
#ifdef __arm__
        if (r3df_use_asm) { r3df_lcd_rows_flat_arm(z, (uint32_t *)(void *)o, r3df_lcd.lut); return; }
#endif
        for (int i = 0; i < 1024; i++) o[i] = r3df_lcd.lut[z[i] & 1023];
        return;
    }
    r3df_lcd_pair *d = (r3df_lcd_pair *)(void *)(r3df_lcd.at - (y + 3));
    const uint16_t *lut = r3df_lcd.lut;
#ifdef __arm__
    if (r3df_use_asm) { r3df_lcd_rows_arm(z, d, r3df_lcd.dx * 2, lut); return; }
#endif
    for (int x = 0; x < 256; x++, z++) {
        r3df_lcd_pair *p = d + x * (r3df_lcd.dx / 2);
        p[0] = lut[z[768] & 1023] | (uint32_t)lut[z[512] & 1023] << 16;
        p[1] = lut[z[256] & 1023] | (uint32_t)lut[z[0] & 1023] << 16;
    }
}
void r3df_lcd_tokens(const uint16_t *t, int y)
{
    if (r3df_lcd.dy > 0) {
        uint16_t *o = r3df_lcd.at + y * r3df_lcd.dy;
#ifdef __arm__
        if (r3df_use_asm && !((uintptr_t)t & 3)) { r3df_lcd_tokens_flat_arm(t, (uint32_t *)(void *)o, r3df_lcd.lut); return; }
#endif
        for (int i = 0; i < 1024; i += 2)
            *(r3df_lcd_pair *)(void *)(o + i) = r3df_lcd.lut[t[i]] | (uint32_t)r3df_lcd.lut[t[i + 1]] << 16;
        return;
    }
    r3df_lcd_pair *d = (r3df_lcd_pair *)(void *)(r3df_lcd.at - (y + 3));
    const uint16_t *lut = r3df_lcd.lut;
#ifdef __arm__
    if (r3df_use_asm) { r3df_lcd_tokens_arm(t, d, r3df_lcd.dx * 2, lut); return; }
#endif
    for (int x = 0; x < 256; x++, t++) {
        r3df_lcd_pair *p = d + x * (r3df_lcd.dx / 2);
        p[0] = lut[t[768]] | (uint32_t)lut[t[512]] << 16;
        p[1] = lut[t[256]] | (uint32_t)lut[t[0]] << 16;
    }
}
