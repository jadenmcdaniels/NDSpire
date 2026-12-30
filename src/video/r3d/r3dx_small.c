/* The polygon-bands of the Z-buffered frames (EXP-0118), but for those of the flat textured walker (r3df_w2_band_arm): a
 * flat-on polygon, its vertices all at one W (NSMB's), by r3df_small_lines_arm (r3dx_small_arm.S), every other one by
 * r3df_w3z_poly_arm (r3dx_wz_arm.S), and what that leaves by r3df_small_poly (r3df_raster.c, the reference: small_run up
 * to R3DF_SMALL_LINES lines, else the band walker). Out of line in .palext. */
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
enum { SMF_EDGE = 1, SMF_TRANS = 2, SMF_ALLTRANS = 4, SMF_GOUR = 8, SMF_TEX = 16, SMF_CW = 32, SMF_FAR = 64 /* R3DF_CUT_FAR << 1 */, SMF_SOLID = 128 };
_Static_assert(SMF_FAR == R3DF_CUT_FAR << 1 && offsetof(r3df_kspan, over) == 192, "r3df_small_lines_arm's spans over the clear plane");
_Static_assert(R3D_CORNERS == 64, "the vertices in the frames of r3df_small_lines_arm (SF_VT) and r3df_w3_poly_arm (BF_VT)");
int r3df_small_lines_arm(const r3df_poly *P, int la, int lb, uint32_t features, r3df_kspan *k, r3df_kernel_fn kernL, uint32_t flagsL);
void r3df_small_poly_ref(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k);
int r3df_w3z_poly_arm(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k);
#define SM_FN __attribute__((noinline, section(".palext")))
#if defined(_TINSPIRE) || defined(NDS_TNS_PARITY)
#define Z_CAP 0
#else
#define Z_CAP 1
void (*r3df_z_rest_cap)(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k); /* (tests: the calls recorded) */
#endif

/* the lines from la on that r3df_w3z_poly_arm does not make: a linear side or span, sides that cross, a wireframe .. */
SM_FN void r3df_z_rest(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) {
#if Z_CAP
    if (r3df_z_rest_cap) { r3df_z_rest_cap(P, la, lb, d3, k); return; }
#endif
    r3df_small_poly_ref(P, la, lb, d3, k);
}

/* (No look at the vertices' W before r3df_small_lines_arm is asked, which looks itself: it saves jamclown 0.2 to 0.3 ms and
 * costs nsmb-intro, with 1,750 such polygons a frame, 0.15 ms, remembered from polygon to polygon or not) */
SM_FN void r3df_small_poly_fast(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) {
    const r3d_poly *p = P->p;
    if (!r3df_use_asm || R3DF_COUNTING || p->wBuffer || (r3df_walk2 & R3DF_SMALL_OFF)) { r3df_small_poly_ref(P, la, lb, d3, k); return; }
    const uint32_t solid = r3df_solid.ln && R3DF_SOLID(P); /* (if it is nearer than the clear plane) */
    if (p->mode != 3 && p->alpha) {
        uint32_t f = (d3 >> 5 & 1) * SMF_EDGE | (r3df_cuts & R3DF_CUT_FAR) << 1 | solid * SMF_SOLID;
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
    if (r3df_walk2 & R3DF_W3_OFF) r3df_small_poly_ref(P, la, lb, d3, k);
    else r3df_w3z_poly_arm(P, la, lb, d3 | (uint32_t)(solid && r3df_poly_nearer(P)) << 31, k);
}
#endif
