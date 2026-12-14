/* Banner (icon + titles) of a DS ROM, as stored in .ndz (ndz_info.banner, 0x840 bytes). */
#ifndef ROM_BANNER_H
#define ROM_BANNER_H
#include <stdint.h>
/* Decodes the 32x32 icon (4 bpp 8x8 tiles, 15-bit palette) to RGB565, row-major. Palette index 0 is
 * opaque white, as NooDS ui/nds_icon.cpp draws it. Each channel is c5*255/31 reduced like the 8-bit
 * result NooDS makes (r,b >> 3, g >> 2). */
void banner_icon_rgb565(const uint8_t *banner, uint16_t out[32 * 32]);
/* Title text of language 0..5 (0 Japanese, 1 English, 2 French, 3 German, 4 Italian, 5 Spanish) as
 * ASCII: UTF-16 code units above 0x7E become '?'; lines are joined with ' '. Writes at most n-1 bytes + NUL. */
void banner_title(const uint8_t *banner, int lang, char *out, uint32_t n);
#endif
