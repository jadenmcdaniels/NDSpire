/* C twin of gen_vectors.py gen_rom(): the synthetic ROM behind small.ndz. */
#ifndef NDZ_VEC_H
#define NDZ_VEC_H
#include <stdint.h>
#define VEC_SIZE 0x19234u
#define VEC_BANNER 0x2000u
static inline uint32_t vec_xs(uint32_t x) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x; }
static inline void vec_gen(uint8_t *r)
{
    uint32_t x = 0x1234567, i;
    for (i = 0; i < VEC_SIZE; i++) {
        x = vec_xs(x);
        r[i] = (i >= 0x8000 && i < 0x10000) || i % 5 == 0 ? (uint8_t)(x >> 24) : (uint8_t)(i >> 5);
    }
    x = 0x7654321;
    for (i = 0; i < 0x840; i++) {
        x = vec_xs(x);
        r[VEC_BANNER + i] = (i >= 0x220 && i < 0x240) ? (uint8_t)((x >> 24) & 0xF) : (uint8_t)(x >> 24);
    }
    r[0xC] = 'A'; r[0xD] = 'M'; r[0xE] = 'C'; r[0xF] = 'E';
    r[0x68] = VEC_BANNER & 255; r[0x69] = VEC_BANNER >> 8; r[0x6A] = r[0x6B] = 0;
    r[0x80] = r[0x81] = r[0x82] = r[0x83] = 0;
}
#endif
