/* The polygon-bands of the frames without a stepping walker (NSMB's; EXP-0118): a flat-on polygon, its vertices all at
 * one W, by r3df_small_lines_arm (r3df_small_arm.S), every other one by r3df_small_poly (r3df_raster.c, the reference:
 * small_run up to R3DF_SMALL_LINES lines, else the band walker). Out of line in .palext. */
#include <stddef.h>
#include "r3df_int.h"
#if defined(__arm__)
_Static_assert(offsetof(r3d_vertex, x) == 0 && offsetof(r3d_vertex, y) == 4 && offsetof(r3d_vertex, z) == 8 && offsetof(r3d_vertex, w) == 12 &&
    offsetof(r3d_vertex, s) == 16 && offsetof(r3d_vertex, t) == 18 && offsetof(r3d_vertex, color) == 20 && sizeof(r3d_vertex) == 24 &&
    offsetof(r3d_poly, vertices) == 18 && offsetof(r3d_poly, size) == 20 && offsetof(r3d_poly, wShift) == 21 &&
    offsetof(r3d_poly, crossed) == 23 && offsetof(r3d_poly, id) == 27 && offsetof(r3d_poly, fog) == 30 && offsetof(r3d_ctx, verts) == 36 &&
    offsetof(r3df_poly, p) == 0 && offsetof(r3df_poly, ctx) == 8 && offsetof(r3df_poly, top) == 14 && offsetof(r3df_poly, bot) == 16 &&
    offsetof(r3df_poly, kflags) == 24 && offsetof(r3df_poly, kern) == 28,
    "r3df_small_lines_arm's vertex and polygon offsets");
_Static_assert(offsetof(r3df_kspan, S) == 0 && offsetof(r3df_kspan, T) == 4 && offsetof(r3df_kspan, dS) == 8 && offsetof(r3df_kspan, dT) == 12 &&
    offsetof(r3df_kspan, D) == 16 && offsetof(r3df_kspan, dD) == 20 && offsetof(r3df_kspan, R) == 24 && offsetof(r3df_kspan, B) == 32 &&
    offsetof(r3df_kspan, dR) == 36 && offsetof(r3df_kspan, dB) == 44 && offsetof(r3df_kspan, n) == 72 && offsetof(r3df_kspan, dp) == 76 &&
    offsetof(r3df_kspan, st) == 80 && offsetof(r3df_kspan, attr) == 140 && offsetof(r3df_kspan, attrI) == 144 && offsetof(r3df_kspan, e0) == 148 &&
    offsetof(r3df_kspan, e1) == 152 && offsetof(r3df_kspan, flags) == 172 && offsetof(r3df_kspan, onlyTrans) == 176 &&
    offsetof(r3df_kspan, co) == 188 && offsetof(lnrange, lo) == 2 && offsetof(lnrange, hi1) == 3 && sizeof(lnrange) == 4 &&
    R3DF_KF_NOEND == 1 << 21, "r3df_small_lines_arm's kernel record");
enum { SMF_EDGE = 1, SMF_TRANS = 2, SMF_ALLTRANS = 4, SMF_GOUR = 8, SMF_TEX = 16, SMF_CW = 32 };
int r3df_small_lines_arm(const r3df_poly *P, int la, int lb, uint32_t features, r3df_kspan *k, r3df_kernel_fn kernL, uint32_t flagsL);
void r3df_small_poly_ref(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k);

__attribute__((noinline, section(".palext"))) void r3df_small_poly_fast(const r3df_poly *P, int la, int lb, uint32_t d3,
    r3df_kspan *k) {
    const r3d_poly *p = P->p;
    if (r3df_use_asm && !R3DF_COUNTING && !p->wBuffer && p->mode != 3 && p->alpha && !(r3df_walk2 & R3DF_SMALL_OFF)) {
        uint32_t f = (d3 >> 5 & 1) * SMF_EDGE;
        if (P->trans) f |= SMF_TRANS | (p->alpha < 31 && (d3 & 8) ? SMF_ALLTRANS : 0);
        if (!P->flat) f |= SMF_GOUR;
        if (P->kflags & R3DF_KF_ANYTEX) f |= SMF_TEX;
        if (p->clockwise) f |= SMF_CW;
        /* r3df_band_consts' kernel of the linear spans: the white one when r3df_kspan_poly modulated the palette */
        r3df_kernel_fn kern = P->kern;
        uint32_t flags = P->kflags | R3DF_KF_NOEND;
        if (k->color == 0xFFFFFFu && P->color != 0xFFFFFFu && P->cls == R3DF_CLS_TEX_FLAT &&
            !(flags & (R3DF_KF_WHITE | R3DF_KF_EQUAL | R3DF_KF_UNCACHED | R3DF_KF_DECAL | R3DF_KF_TOON | R3DF_KF_HIGHL))) {
            kern = r3df_ktab[R3DF_KB_WHITE][0][0][(flags & R3DF_KF_FLIP) != 0];
            flags |= R3DF_KF_WHITE;
        }
        if (r3df_small_lines_arm(P, la, lb, f, k, kern, flags)) return;
    }
    r3df_small_poly_ref(P, la, lb, d3, k);
}
#endif
