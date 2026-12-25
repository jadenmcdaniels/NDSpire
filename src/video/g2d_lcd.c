/* W1.3 (EXP-0113): the pure 3D strips of g2d_batch_565_layer. Those the raster has written into the target already
 * (r3d/r3df_lcd.h) are left alone. A file of its own: g2d_fast.c is compiled with a trained profile. */
#include "g2d_int.h"
#include "r3d/r3df.h"

#define LUT565 (R3DF_PALETTE_OFFSET + 1024)   /* (g2d_fast.c) */

static R3DF_LCD_FN int sent(const g2d_batch_out *out)
{
    if (!r3df_lcd.sent) return 0;
    if (!out->turn_at) return r3df_lcd.sent == out->fb565 && r3df_lcd.dy > 0;
    return r3df_lcd.sent == out->turn_at && r3df_lcd.dy < 0 && r3df_lcd.dx * 2 == out->turn_pitch_bytes;
}

/* g2d_batch_565_layer leaves the table out when the raster sent the picture: made here when a strip needs it after all */
static R3DF_LCD_FN void table(const uint32_t *lut)
{
    if (!r3df_lcd.lutless) return;
    uint32_t *t = (uint32_t *) lut;
    const uint32_t *pal = lut - LUT565 + R3DF_PALETTE_OFFSET;
    r3df_lcd.lutless = 0;
    g2d_touch_lines(t, 1024 * 4 / 32);
    for (int i = 0; i < 1024; i++) t[i] = r3df_lcd_565(pal[i]);
}

R3DF_LCD_FN void g2d_lcd_turn8(const g2d_batch_out *out, const uint32_t *row, uint32_t *dst, const uint32_t *lut)
{
    if (sent(out)) { r3df_lcd.strips += 2; return; }
    table(lut);
    g2d_turn8_tokens(row, dst, out->turn_pitch_bytes, lut);
}

/* strip: the caller's strip buffer, `direct` its way out through it */
R3DF_LCD_FN void g2d_lcd_emit(const g2d_batch_out *out, g2d_engine *e, int y, int h, const uint32_t *const *rows,
                  const uint32_t *lut, void *strip, uint32_t strip_bytes, g2d_emit_fn direct)
{
    if (lut) {
        if (sent(out) && (!out->turn_at || !((y | h) & 1))) { r3df_lcd.strips++; return; }
        table(lut);
        if (!out->turn_at) {   /* the picture as it is: no way by the strip buffer */
            uint16_t *d = out->fb565 + y * 256;
            for (int r = 0; r < h; r++, d += 256)
                for (int i = 0; i < 128; i += 2) {
                    uint32_t a = rows[r][i], b = rows[r][i + 1];
                    uint32_t *p = (uint32_t *) (void *) (d + 2 * i);
                    uint32_t v = lut[a & 1023] | lut[a >> 16] << 16;
                    p[0] = v;
                    p[1] = lut[b & 1023] | lut[b >> 16] << 16;
                }
            return;
        }
        g2d_touch_lines(strip, (int) (h * strip_bytes / 32));
    }
    direct(out, e, y, h, rows, lut);
}
