/* r3df_modlut.c (EXP-0118): colour tables with a flat polygon's colour modulated in (r3df_raster.c r3df_kspan_poly,
 * r3df_scan.h), so that its spans run on the kernels that do not modulate.
 *
 * A table was made for every polygon of four lines or more: a third of nsmb-intro's 256-word ones served fewer than half
 * as many pixels as they have words. A word costs MOD_WORD cycles here (r3df_mod_lut_arm), a pixel saves about MOD_PIXEL,
 * so a table of more than 64 words is made when the polygons that ask for it one after the other (the same table and
 * colour, in one frame) have the area to pay for it; until then they keep their colour and the modulating kernels, which
 * draw the same. */
#include "r3df_int.h"

#if defined(__arm__)
#define ML_FN __attribute__((noinline, section(".palext")))
#else
#define ML_FN __attribute__((noinline))
#endif
#define MOD_WORD 21
#define MOD_PIXEL 26

struct r3df_modlut r3df_ml;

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

ML_FN void r3df_mod_lut_scan(const uint32_t *src, uint32_t c, uint32_t n) {
    mod_lut(r3df_ml.w, src, c, n);
    r3df_ml.src = src; r3df_ml.col = c; r3df_ml.frame = r3df_st.frames; r3df_ml.n = (uint16_t)n;
}

/* twice the polygon's area in pixels (its corners as they are: unclipped, crossed quads by their difference) */
static uint32_t area2(const r3df_poly *P) {
    const r3d_poly *const p = P->p;
    const r3d_vertex *const v = P->ctx->verts + p->vertices;
    int32_t sum = 0, x = v[p->size - 1].x, y = v[p->size - 1].y;
    for (int i = 0; i < p->size; i++) {
        const int32_t x1 = v[i].x, y1 = v[i].y;
        sum += x * y1 - x1 * y;
        x = x1; y = y1;
    }
    return (uint32_t)(sum < 0 ? -sum : sum);
}

/* the table and the colour polygon P's spans are to have: r3df_ml.lut, r3df_ml.lutCol */
ML_FN void r3df_mod_lut(const r3df_poly *P, uint32_t n) {
    const uint32_t *const src = P->tex->lut;
    if (n > 64) {
        if (r3df_ml.askSrc != src || r3df_ml.askCol != P->color || r3df_ml.askFrame != r3df_st.frames) {
            r3df_ml.askSrc = src; r3df_ml.askCol = P->color; r3df_ml.askFrame = r3df_st.frames;
            r3df_ml.askArea = 0;
        }
        r3df_ml.askArea += area2(P);
        if (r3df_ml.askArea * (MOD_PIXEL / 2) < n * MOD_WORD) { r3df_ml.lut = src; r3df_ml.lutCol = P->color; return; }
    }
    r3df_mod_lut_scan(src, P->color, n);
    r3df_ml.lut = r3df_ml.w; r3df_ml.lutCol = 0xFFFFFFu;
}
