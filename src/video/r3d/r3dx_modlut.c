/* r3dx_modlut.c (EXP-0118): colour tables with a flat polygon's colour modulated in (r3df_raster.c r3df_kspan_poly,
 * r3df_scan.h), so that its spans run on the kernels that do not modulate. */
#include "r3df_int.h"

#if defined(__arm__)
#define ML_FN __attribute__((noinline, section(".palext")))
#else
#define ML_FN __attribute__((noinline))
#endif


#if defined(__arm__)
void r3df_mod_lut_arm(uint32_t *dst, const uint32_t *src, uint32_t colour, uint32_t n);
#define mod_lut r3df_mod_lut_arm
#else
#define mod_lut r3df_mod_lut_c
#endif
/* (also the tests' reference) */
ML_FN void r3df_mod_lut_c(uint32_t *dst, const uint32_t *src, uint32_t c, uint32_t n) {
    const uint32_t cr = c & 0x3Fu, cg = (c >> 6) & 0x3Fu, cb = (c >> 12) & 0x3Fu, ca = (c >> 18) & 0x3Fu;
    for (uint32_t j = 0; j < n; j++) {
        const uint32_t t = src[j], a = (((t >> 18) & 0x3Fu) * (ca + 1) + ca) >> 6;
        const uint32_t r = ((t & 0x3Fu) * (cr + 1) + cr) >> 6, g = (((t >> 6) & 0x3Fu) * (cg + 1) + cg) >> 6;
        const uint32_t b = (((t >> 12) & 0x3Fu) * (cb + 1) + cb) >> 6;
        dst[j] = a ? a << 18 | b << 12 | g << 6 | r : 0;
    }
}

/* the table into dst: a job's own copy (r3df_scan_frame), or r3df_ml's */
ML_FN void r3df_mod_lut_to(uint32_t *dst, const uint32_t *src, uint32_t c, uint32_t n) {
#if defined(__arm__)
    if (r3df_use_asm) { r3df_mod_lut_arm(dst, src, c, n); return; }
#endif
    r3df_mod_lut_c(dst, src, c, n);
}

ML_FN void r3df_mod_lut(const uint32_t *src, uint32_t c, uint32_t n) {
    r3df_mod_lut_to(r3df_ml.w, src, c, n);
    r3df_ml.src = src; r3df_ml.col = c; r3df_ml.frame = r3df_st.frames; r3df_ml.n = (uint16_t)n;
}
