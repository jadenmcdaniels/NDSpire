/* r3df_vcol.c (EXP-0118): the perspective W spans of two textured classes that had the generic kernel only, 200 to 310
 * cycles a pixel: Gouraud colours on a translucent polygon (zeldaph's and sm64ds's light, smoke and shadows) and toon
 * shading (zeldaph's characters). They are the two-pass kernels' passes with the colour in between:
 *   the factor and the depth test (r3df_p1_w<ws>_arm), the texels (r3df_p2a_t*), the vertex colour or the toon table's
 *   into the texel (r3df_vc_gour_arm, r3df_vc_toon_arm), the write or blend (r3df_p2b_trans[nd]_arm).
 * Every other span (linear, Z-buffered, depth-equal, decal, highlight, shadows, untextured, ...) goes on to the generic
 * kernel. Out of line in .palext: nothing of the profiled modules moves. */
#include <stddef.h>
#include "r3df_int.h"

#if defined(__arm__)
typedef r3df_k2item item;
item *r3df_p1_w0_arm(r3df_kspan *, item *), *r3df_p1_w4_arm(r3df_kspan *, item *), *r3df_p1_w8_arm(r3df_kspan *, item *);
void r3df_p2a_t8_arm(const r3df_kspan *, item *, int), r3df_p2a_t8f_arm(const r3df_kspan *, item *, int);
void r3df_p2a_t16_arm(const r3df_kspan *, item *, int), r3df_p2a_t16f_arm(const r3df_kspan *, item *, int);
void r3df_p2b_trans_arm(const r3df_kspan *, item *, int), r3df_p2b_transnd_arm(const r3df_kspan *, item *, int);
void r3df_vc_u_arm(const item *, int, int32_t *);
void r3df_vc_gour_arm(const r3df_kspan *, item *, int, const int32_t *);
void r3df_vc_toon_arm(const r3df_kspan *, item *, int, const int32_t *);
_Static_assert(offsetof(r3df_kspan, R) == 24 && offsetof(r3df_kspan, G) == 28 && offsetof(r3df_kspan, B) == 32 &&
    offsetof(r3df_kspan, dR) == 36 && offsetof(r3df_kspan, dG) == 40 && offsetof(r3df_kspan, dB) == 44 &&
    offsetof(r3df_kspan, color) == 136 && offsetof(r3df_kspan, dsh) == 164 && offsetof(r3df_kspan, polyId) == 156 && offsetof(r3df_kspan, fogBit) == 160 &&
    sizeof(item) == 12, "r3df_vc_*_arm's and r3df_p2b_trans_arm's offsets (r3df_arm.S)");

void r3df_edges_t(const r3df_kspan *k, int cnt), r3df_edges_o(const r3df_kspan *k, int cnt);
_Static_assert(offsetof(r3df_kspan, S) == 0 && offsetof(r3df_kspan, T) == 4 && offsetof(r3df_kspan, dS) == 8 && offsetof(r3df_kspan, dT) == 12 &&
    offsetof(r3df_kspan, D) == 16 && offsetof(r3df_kspan, dD) == 20 && offsetof(r3df_kspan, q) == 48 && offsetof(r3df_kspan, r) == 52 &&
    offsetof(r3df_kspan, den) == 56 && offsetof(r3df_kspan, c) == 60 && offsetof(r3df_kspan, dden) == 64 && offsetof(r3df_kspan, m) == 68 &&
    offsetof(r3df_kspan, n) == 72 && offsetof(r3df_kspan, dp) == 76 && offsetof(r3df_kspan, tex8) == 84 && offsetof(r3df_kspan, tex16) == 88 &&
    offsetof(r3df_kspan, lut) == 96 && offsetof(r3df_kspan, maskS) == 100 && offsetof(r3df_kspan, maskT) == 104 && offsetof(r3df_kspan, shT) == 108 &&
    offsetof(r3df_kspan, attr) == 140 && offsetof(r3df_kspan, attrI) == 144 && offsetof(r3df_kspan, dsh) == 164 && offsetof(r3df_kspan, dlsh) == 168 &&
    offsetof(r3df_kspan, flags) == 172 && offsetof(r3df_kspan, onlyTrans) == 176 && R3DF_KF_NOEND == 0x200000,
    "r3df_spl_arm.S's offsets and flag");

static int32_t vcU[257];

/* the edge bit on the edge pixels written opaque; the items are in pixel order, so only runs at both ends are edge pixels.
 * _t: k2_body's rule for translucent classes: they hold the item's depth and are not translucent. _o (r3df_spl_arm.S):
 * every item was written */
__attribute__((noinline, section(".palext"))) void r3df_edges_t(const r3df_kspan *k, int cnt) {
    const int n = (int)k->n, e0 = k->e0 < 0 ? 0 : k->e0 > n ? n : k->e0, e1 = k->e1 < 0 ? 0 : k->e1 > n ? n : k->e1;
    const int32_t *const p0 = k->dp + e0, *const p1 = k->dp + e1;
    const int32_t attr = (int32_t)k->attr;
    const item *const l = r3df_k2list;
    for (int j = 0; j < cnt && l[j].p < p0; j++) if (*l[j].p == l[j].d && !(l[j].p[256] & 0x1000)) l[j].p[256] = attr;
    for (int j = cnt - 1; j >= 0 && l[j].p >= p1; j--) if (*l[j].p == l[j].d && !(l[j].p[256] & 0x1000)) l[j].p[256] = attr;
}
__attribute__((noinline, section(".palext"))) void r3df_edges_o(const r3df_kspan *k, int cnt) {
    const int n = (int)k->n, e0 = k->e0 < 0 ? 0 : k->e0 > n ? n : k->e0, e1 = k->e1 < 0 ? 0 : k->e1 > n ? n : k->e1;
    const int32_t *const p0 = k->dp + e0, *const p1 = k->dp + e1;
    const int32_t attr = (int32_t)k->attr;
    const item *const l = r3df_k2list;
    for (int j = 0; j < cnt && l[j].p < p0; j++) l[j].p[256] = attr;
    for (int j = cnt - 1; j >= 0 && l[j].p >= p1; j--) l[j].p[256] = attr;
}

__attribute__((noinline, section(".palext"))) void r3df_k_vcol_w(r3df_kspan *k) {
    const uint32_t F = k->flags;
    const uint32_t must = R3DF_KF_PERSP | R3DF_KF_WBUF | R3DF_KF_NOEND;
    const uint32_t not = R3DF_KF_EQUAL | R3DF_KF_WRAPX | R3DF_KF_UNCACHED | R3DF_KF_TEX32 | R3DF_KF_DECAL | R3DF_KF_HIGHL |
        R3DF_KF_MASK | R3DF_KF_SHADOW | R3DF_KF_DIV | R3DF_KF_WHITE;
    if ((F & (must | not)) != must || !(F & (R3DF_KF_TEX8 | R3DF_KF_TEX16)) || !(F & (R3DF_KF_TOON | R3DF_KF_GOUR)) ||
        (F & (R3DF_KF_TRANS | R3DF_KF_BLEND)) == R3DF_KF_TRANS || k->onlyTrans || (k->dsh | 4) != 12 || k->dlsh > 8 || (k->dlsh & 3) ||
        !r3df_use_asm) { r3df_k_generic(k); return; }
    int flip = (F & R3DF_KF_FLIP) != 0;
    if (flip && k->n >= 4) flip = !r3df_unflip(k, k->c + (k->q - 256) * k->dden > 0 ? 255 : 256);
    item *const l = r3df_k2list;
    item *const end = k->dlsh == 0 ? r3df_p1_w0_arm(k, l) : k->dlsh == 4 ? r3df_p1_w4_arm(k, l) : r3df_p1_w8_arm(k, l);
    const int cnt = (int)(end - l);
    if (!cnt) return;
    r3df_vc_u_arm(l, cnt, vcU);
    if (F & R3DF_KF_TEX8) (flip ? r3df_p2a_t8f_arm : r3df_p2a_t8_arm)(k, l, cnt);
    else (flip ? r3df_p2a_t16f_arm : r3df_p2a_t16_arm)(k, l, cnt);
    const uint32_t color = k->color;
    if (F & R3DF_KF_TOON) {
        if (!(F & R3DF_KF_GOUR)) { k->R = (int32_t)(color & 0x3F) << 15; k->dR = 0; }
        r3df_vc_toon_arm(k, l, cnt, vcU);
    }
    else r3df_vc_gour_arm(k, l, cnt, vcU);
    k->color = 0xFFFFFFu; /* (it is in the texels) */
    ((F & R3DF_KF_NEWD) ? r3df_p2b_transnd_arm : r3df_p2b_trans_arm)(k, l, cnt);
    k->color = color;
    if (k->attr != k->attrI) r3df_edges_t(k, cnt);
}
#else
void r3df_k_vcol_w(r3df_kspan *k) { r3df_k_generic(k); }
#endif
