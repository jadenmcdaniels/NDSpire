/* r3dx_lin.c (EXP-0118): the kernels of the polygons without a texture, which had the generic one (180 cycles a pixel; half
 * of mph's intro is drawn so): linear spans of a Gouraud polygon, translucent (the depth test, the colours, the blend) or
 * opaque, and an opaque polygon of one colour, whose Z-buffered spans are linear too. The loops are r3dx_lin_arm.S's and
 * r3df_arm.S's; the textured classes' linear spans have r3dx_lin_arm.S's own kernels. Out of line in .palextz. */
#include <stddef.h>
#include "r3df_int.h"

#if defined(__arm__)
typedef r3df_k2item item;
void r3df_vc_lin_arm(const r3df_kspan *k, item *it, int count), r3df_gour_write_arm(const r3df_kspan *k, item *it, int count);
struct flatrun { int32_t n; uint32_t color; intptr_t co; uint32_t attr; };
void r3df_flat_run_arm(int32_t *dp, uint32_t D, uint32_t dD, const struct flatrun *f);
void r3df_fill_words_arm(uint32_t *dst, uint32_t val, int n);
void r3df_p2b_trans_arm(const r3df_kspan *, item *, int), r3df_p2b_transnd_arm(const r3df_kspan *, item *, int);
_Static_assert(offsetof(r3df_kspan, S) == 0 && offsetof(r3df_kspan, T) == 4 && offsetof(r3df_kspan, dS) == 8 && offsetof(r3df_kspan, dT) == 12 &&
    offsetof(r3df_kspan, D) == 16 && offsetof(r3df_kspan, dD) == 20 && offsetof(r3df_kspan, R) == 24 && offsetof(r3df_kspan, G) == 28 &&
    offsetof(r3df_kspan, B) == 32 && offsetof(r3df_kspan, dR) == 36 && offsetof(r3df_kspan, dG) == 40 && offsetof(r3df_kspan, dB) == 44 &&
    offsetof(r3df_kspan, n) == 72 && offsetof(r3df_kspan, dp) == 76 && offsetof(r3df_kspan, tex8) == 84 && offsetof(r3df_kspan, tex16) == 88 &&
    offsetof(r3df_kspan, lut) == 96 && offsetof(r3df_kspan, maskS) == 100 && offsetof(r3df_kspan, maskT) == 104 && offsetof(r3df_kspan, shT) == 108 &&
    offsetof(r3df_kspan, color) == 136 && offsetof(r3df_kspan, attr) == 140 && offsetof(r3df_kspan, attrI) == 144 && offsetof(r3df_kspan, e0) == 148 &&
    offsetof(r3df_kspan, e1) == 152 && offsetof(r3df_kspan, polyId) == 156 && offsetof(r3df_kspan, fogBit) == 160 && offsetof(r3df_kspan, dsh) == 164 &&
    offsetof(r3df_kspan, dlsh) == 168 && offsetof(r3df_kspan, flags) == 172 && offsetof(r3df_kspan, onlyTrans) == 176 && offsetof(r3df_kspan, co) == 188 &&
    offsetof(r3df_kspan, over) == 192 && offsetof(r3df_kspan, fbS) == 112 && offsetof(r3df_kspan, fbT) == 116 && offsetof(r3df_kspan, loS) == 120 && offsetof(r3df_kspan, loT) == 128 &&
    R3DF_KF_NOEND == 0x200000 && R3DF_KF_GOUR == 4 && R3DF_KF_WHITE == 0x4000 && R3DF_KF_TEX16 == 0x20000 && R3DF_KF_FLIP == 0x40000 &&
    sizeof(item) == 12, "r3dx_lin_arm.S's offsets and flags");

#define LN_FN __attribute__((noinline, section(".palextz")))
#define LN_OTHER(k) (!((k)->flags & R3DF_KF_NOEND) || (k)->dsh != 8 || (k)->dlsh)

LN_FN void r3df_l_tgour(r3df_kspan *k) {
    if (LN_OTHER(k)) { r3df_k_generic(k); return; }
    item *const l = r3df_k2list;
    const int cnt = (int)(r3df_p1_l_arm(k, l) - l);
    if (!cnt) return;
    r3df_vc_lin_arm(k, l, cnt);
    const uint32_t color = k->color; /* (in the items now; the polygon's, so it is put back) */
    k->color = 0xFFFFFF;
    ((k->flags & R3DF_KF_NEWD) ? r3df_p2b_transnd_arm : r3df_p2b_trans_arm)(k, l, cnt);
    k->color = color;
}

/* the span's pixels [*a, *b) with the inner attribute (kern_body's rule); empty: all of them edge pixels */
R3DF_INLINE void inner(const r3df_kspan *k, int32_t *a, int32_t *b) {
    const int32_t n = (int32_t)k->n;
    *a = k->attr == k->attrI || k->e0 < 0 ? 0 : k->e0 > n ? n : k->e0;
    *b = k->attr == k->attrI || k->e1 > n ? n : k->e1 < *a ? *a : k->e1;
}
/* opaque Gouraud, a linear span */
LN_FN void r3df_l_ogour(r3df_kspan *k) {
    if (LN_OTHER(k) || k->onlyTrans) { r3df_k_generic(k); return; }
    item *const l = r3df_k2list, *const e = r3df_p1_l_arm(k, l);
    if (e == l) return;
    r3df_gour_write_arm(k, l, (int)(e - l));
    int32_t a, b;
    inner(k, &a, &b);
    for (const item *i = l; i < e && i->u < a; i++) i->p[256] = (int32_t)k->attr;
    for (const item *i = e - 1; i >= l && i->u >= b; i--) i->p[256] = (int32_t)k->attr;
}
/* opaque, one colour: a linear span, or a perspective one of a Z-buffered polygon. Over the clear plane at one depth: fills */
LN_FN void r3df_l_oflat(r3df_kspan *k) {
    if (LN_OTHER(k) || k->onlyTrans) { r3df_k_generic(k); return; }
    int32_t a, b;
    inner(k, &a, &b);
    const int32_t end[3] = { a, b, (int32_t)k->n };
    const int fill = k->over && !k->dD && k->D < 0xFFFFFF00u;
    struct flatrun f = { 0, (k->color & 0xFFFFFF) | R3DF_BIT(26), k->co, 0 };
    for (int32_t i = 0, x = 0; i < 3; x = end[i++]) {
        f.n = end[i] - x;
        if (f.n <= 0) continue;
        f.attr = i == 1 ? k->attrI : k->attr;
        int32_t *const dp = k->dp + x;
        if (fill) {
            r3df_fill_words_arm((uint32_t *)dp, k->D >> 8, f.n);
            r3df_fill_words_arm((uint32_t *)((uintptr_t)dp + (uintptr_t)f.co), f.color, f.n);
            r3df_fill_words_arm((uint32_t *)dp + 256, f.attr, f.n);
        }
        else r3df_flat_run_arm(dp, k->D + k->dD * (uint32_t)x, k->dD, &f);
    }
}
#endif
