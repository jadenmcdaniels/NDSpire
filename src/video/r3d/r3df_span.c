/* r3df: span kernels (C). One inline body specialised by compile-time flags: the generic kernel takes the flags at
 * run time, the specialised C kernels fix them (and are the references the ARM kernels in r3df_arm.S are proven
 * equal to by tests/suites/r3df). Per pixel: depth from the stepped D, the depth test first, then texel, blend,
 * transparency and the write; every value steps by a constant (the raster recomputes the steps every 8 pixels
 * from the exact perspective factor). Pixel rules: Gpu3DRenderer::drawPolygon (gpu_3d_renderer.cpp) with the back
 * layer and the edge alphas gone (no anti-aliasing in fast mode). */
#include "r3df_int.h"
#include <stddef.h>
#ifndef R3DF_FBLK
#define R3DF_FBLK 0
#endif

#if R3DF_COUNTING
/* counting builds only (dec05 others, r3dstats=1): kernel calls, pixel visits and pass-1 survivors (the pixels that
 * passed the depth test and go to pass 2) by the kernel's flag word; key bit 31 = a two-pass kernel (k2_body), bit 30
 * = the generic kernel (flags at run time). Open addressing, 512 keys (a frame uses a few dozen) */
#include <stdio.h>
typedef struct { uint32_t key, used; uint64_t calls, px, pass; } knt_row;
static knt_row kntTab[512];
static uint32_t kntGen;
void r3df_knt_add(uint32_t key, uint32_t px, uint32_t pass) {
    uint32_t h = (key * 2654435761u) >> 23;
    for (int i = 0; i < 512; i++, h = (h + 1) & 511) {
        knt_row *r = &kntTab[h];
        if (!r->used) { r->used = 1; r->key = key; }
        if (r->key != key) continue;
        r->calls++; r->px += px; r->pass += pass;
        return;
    }
}
void r3df_knt_print(void) {
    static const char *fn[22] = { "tex8", "tex32", "gour", "trans", "blend", "decal", "toon", "highl", "mask", "shadow",
        "equal", "wbuf", "newd", "wrapx", "white", "uncached", "persp", "tex16", "flip", "div", "opaquetex", "noend" };
    uint64_t tot = 0;
    for (int i = 0; i < 512; i++) tot += kntTab[i].px;
    fprintf(stderr, "r3df-kernels frames=%u visits=%llu (rows: kind calls px pass flags)\n", r3df_st.frames, (unsigned long long)tot);
    for (;;) {
        int b = -1;
        for (int i = 0; i < 512; i++) if (kntTab[i].used == 1 && (b < 0 || kntTab[i].px > kntTab[b].px)) b = i;
        if (b < 0) break;
        knt_row *r = &kntTab[b];
        r->used = 2;
        fprintf(stderr, "r3df-kernel %s %llu %llu %llu", (r->key >> 31) ? "two-pass" : (r->key >> 30) & 1 ? "generic" : "single",
            (unsigned long long)r->calls, (unsigned long long)r->px, (unsigned long long)r->pass);
        for (int j = 0; j < 22; j++) if (r->key & (1u << j)) fprintf(stderr, " %s", fn[j]);
        fprintf(stderr, "\n");
    }
}
#endif

R3DF_INLINE uint32_t ich63(uint32_t v1, uint32_t v2, uint32_t a) {
    if (a == 0) return v1;
    if (a >= 63) return v2;
    if (v1 <= v2) return v1 + (((v2 - v1) * a * 0x8209u) >> 21);
    return v2 + (((v1 - v2) * (63 - a) * 0x8209u) >> 21);
}
R3DF_INLINE uint32_t icolor63(uint32_t c1, uint32_t c2, uint32_t a) {
    uint32_t r = ich63((c1 >> 0) & 0x3F, (c2 >> 0) & 0x3F, a);
    uint32_t g = ich63((c1 >> 6) & 0x3F, (c2 >> 6) & 0x3F, a);
    uint32_t b = ich63((c1 >> 12) & 0x3F, (c2 >> 12) & 0x3F, a);
    uint32_t a1 = (c1 >> 18) & 0x3F, a2 = (c2 >> 18) & 0x3F;
    return ((a1 > a2 ? a1 : a2) << 18) | (b << 12) | (g << 6) | r;
}
/* ((t + 1) * (c + 1) - 1) / 64 per channel, alpha included */
R3DF_INLINE uint32_t modulate(uint32_t t, uint32_t c) {
    uint32_t r = ((((t >> 0) & 0x3F) + 1) * (((c >> 0) & 0x3F) + 1) - 1) >> 6;
    uint32_t g = ((((t >> 6) & 0x3F) + 1) * (((c >> 6) & 0x3F) + 1) - 1) >> 6;
    uint32_t b = ((((t >> 12) & 0x3F) + 1) * (((c >> 12) & 0x3F) + 1) - 1) >> 6;
    uint32_t a = ((((t >> 18) & 0x3F) + 1) * (((c >> 18) & 0x3F) + 1) - 1) >> 6;
    return (a << 18) | (b << 12) | (g << 6) | r;
}

extern uint32_t r3df_toon6[32]; /* the frame's toon table as RGBA6 (r3df_raster.c) */
extern uint32_t r3df_highlight;  /* DISP3DCNT bit 1 */

R3DF_INLINE int wrap1(int v, uint32_t size, int repeat, int flip) {
    if (repeat) { if (flip && (v & (int)size)) v = -1 - v; return v & (int)(size - 1); }
    if (v < 0) return 0;
    if (v >= (int)size) return (int)size - 1;
    return v;
}

R3DF_INLINE void kern_body(r3df_kspan *k, const uint32_t F) {
    R3DF_CNT(r3df_knt_add(F | kntGen, k->n, 0));
    uint32_t n = k->n;
    int32_t S = k->S, T = k->T;
    const int32_t dS = k->dS, dT = k->dT;
    int32_t q = k->q, rem = k->r, den = k->den, cc = k->c, m = k->m;
    const int32_t dden = k->dden;
    uint32_t D = k->D;
    const uint32_t dD = k->dD, dsh = k->dsh, dlsh = k->dlsh;
    int32_t R = k->R, G = k->G, B = k->B;
    const int32_t dR = k->dR, dG = k->dG, dB = k->dB;
    int32_t *dp = k->dp;
    uint32_t *fb = (uint32_t *)((uintptr_t)dp + (uintptr_t)k->co); /* the colour: co bytes from the depth (r3df.h) */
    uint32_t *at = (uint32_t *)(dp + 256);
    uint8_t *st = k->st;
    const uint8_t *tex8 = k->tex8;
    const uint16_t *tex16 = k->tex16;
    const uint32_t *tex32 = k->tex32, *lut = k->lut;
    const uint32_t maskS = k->maskS, maskT = k->maskT, shT = k->shT;
    const uint32_t color = k->color, polyId = k->polyId, fogBit = k->fogBit;
    const uint32_t onlyTrans = k->onlyTrans;
    const uint32_t e0 = (uint32_t)k->e0, eN = (uint32_t)(k->e1 - k->e0);
    uint32_t idx = 0;
    for (; n; n--, fb++, dp++, at++, st++) {
        int32_t d;
        int32_t qf = q;
        if (F & R3DF_KF_DIV) {
            /* drawPolygon's per-pixel factor as it divides: q is x - x1, den the width, cc / dden the edge W values
             * (u32 products, NooDS's udivVar) */
            const uint32_t kk = (uint32_t)q;
            qf = kk ? (int32_t)r3d_udiv_var(((uint32_t)cc * kk) << 8, (uint32_t)dden * ((uint32_t)den - kk) + (uint32_t)cc * kk) : 0;
        }
        if ((F & R3DF_KF_PERSP) && (F & R3DF_KF_WBUF)) d = (int32_t)((uint32_t)((int32_t)(D + (uint32_t)dD * (uint32_t)qf) >> dsh) << dlsh);
        else d = (int32_t)((D >> dsh) << dlsh);
        int32_t old = *dp;
        int pass;
        if (F & R3DF_KF_EQUAL) {
            uint32_t m = (F & R3DF_KF_WBUF) ? 0xFF : 0x200;
            pass = (uint32_t)old >= (uint32_t)d - m && (uint32_t)old <= (uint32_t)d + m;
        }
        else pass = old > d;
        if (F & R3DF_KF_MASK) {
            if (!pass) *st |= 1;
            goto next;
        }
        if (F & R3DF_KF_SHADOW) {
            if (!pass || !(*st & 1) || (*at & 0x3F) == polyId) goto next;
        }
        else if (!pass) goto next;
        {
            uint32_t vc = color;
            if ((F & R3DF_KF_GOUR) && (F & R3DF_KF_PERSP))
                vc = (color & 0xFC0000) | ((uint32_t)((int32_t)((uint32_t)B + (uint32_t)dB * (uint32_t)qf) >> 15) << 12) |
                    ((uint32_t)((int32_t)((uint32_t)G + (uint32_t)dG * (uint32_t)qf) >> 15) << 6) |
                    (uint32_t)((int32_t)((uint32_t)R + (uint32_t)dR * (uint32_t)qf) >> 15);
            else if (F & R3DF_KF_GOUR)
                vc = (color & 0xFC0000) | ((uint32_t)(B >> 15) << 12) | ((uint32_t)(G >> 15) << 6) | (uint32_t)(R >> 15);
            uint32_t col;
            if (F & R3DF_KF_ANYTEX) {
                int s, t;
                if (F & R3DF_KF_PERSP) {
                    s = (int32_t)((uint32_t)S + (uint32_t)dS * (uint32_t)qf) >> 16;
                    t = (int32_t)((uint32_t)T + (uint32_t)dT * (uint32_t)qf) >> 16;
                }
                else { s = S >> 16; t = T >> 16; }
                uint32_t texel;
                if (F & R3DF_KF_UNCACHED) {
                    texel = r3df_tex_read_vram(k->poly->ctx, k->poly->p, s, t);
                }
                else {
                    uint32_t o;
                    if (F & R3DF_KF_WRAPX) {
                        const r3d_poly *p = k->poly->p;
                        o = ((uint32_t)wrap1(t, p->sizeT, p->repeatT, p->flipT) << shT) + (uint32_t)wrap1(s, p->sizeS, p->repeatS, p->flipS);
                    }
                    else {
                        if (F & R3DF_KF_FLIP) {
                            if (s & (int)k->fbS) s = ~s;
                            if (t & (int)k->fbT) t = ~t;
                            s = s < k->loS ? k->loS : s > k->hiS ? k->hiS : s;
                            t = t < k->loT ? k->loT : t > k->hiT ? k->hiT : t;
                        }
                        o = (((uint32_t)t & maskT) << shT) + ((uint32_t)s & maskS);
                    }
                    texel = (F & R3DF_KF_TEX8) ? lut[tex8[o]] : (F & R3DF_KF_TEX16) ? lut[tex16[o]] : tex32[o];
                }
                if (F & R3DF_KF_WHITE) col = texel;
                else if (F & R3DF_KF_DECAL) {
                    uint32_t a = (texel >> 18) & 0x3F;
                    uint32_t r = (((texel >> 0) & 0x3F) * a + ((vc >> 0) & 0x3F) * (63 - a)) >> 6;
                    uint32_t g = (((texel >> 6) & 0x3F) * a + ((vc >> 6) & 0x3F) * (63 - a)) >> 6;
                    uint32_t b = (((texel >> 12) & 0x3F) * a + ((vc >> 12) & 0x3F) * (63 - a)) >> 6;
                    col = (vc & 0xFC0000) | (b << 12) | (g << 6) | r;
                }
                else if (F & (R3DF_KF_TOON | R3DF_KF_HIGHL)) {
                    uint32_t toon = r3df_toon6[(vc & 0x3F) >> 1];
                    uint32_t a = ((((texel >> 18) & 0x3F) + 1) * (((vc >> 18) & 0x3F) + 1) - 1) >> 6;
                    if (F & R3DF_KF_HIGHL) {
                        uint32_t m = modulate(texel, vc);
                        uint32_t r = (m & 0x3F) + (toon & 0x3F); if (r > 63) r = 63;
                        uint32_t g = ((m >> 6) & 0x3F) + ((toon >> 6) & 0x3F); if (g > 63) g = 63;
                        uint32_t b = ((m >> 12) & 0x3F) + ((toon >> 12) & 0x3F); if (b > 63) b = 63;
                        col = (a << 18) | (b << 12) | (g << 6) | r;
                    }
                    else col = (modulate(texel, toon) & 0x3FFFF) | (a << 18);
                }
                else col = modulate(texel, vc);
            }
            else if (F & (R3DF_KF_TOON | R3DF_KF_HIGHL)) {
                uint32_t toon = r3df_toon6[(vc & 0x3F) >> 1];
                if (F & R3DF_KF_HIGHL) {
                    uint32_t r = (vc & 0x3F) + (toon & 0x3F); if (r > 63) r = 63;
                    uint32_t g = ((vc >> 6) & 0x3F) + ((toon >> 6) & 0x3F); if (g > 63) g = 63;
                    uint32_t b = ((vc >> 12) & 0x3F) + ((toon >> 12) & 0x3F); if (b > 63) b = 63;
                    col = (vc & 0xFC0000) | (b << 12) | (g << 6) | r;
                }
                else col = (vc & 0xFC0000) | (toon & 0x3FFFF);
            }
            else col = vc;

            uint32_t a6 = col >> 18;
            if (!a6) goto next;
            if (a6 == 0x3F) {
                if (onlyTrans) goto next;
                *fb = R3DF_BIT(26) | col;
                *dp = d;
                *at = (idx - e0 < eN) ? k->attrI : k->attr; /* drawPolygon keeps bits 6-11 (translucent ID): unread
                                                             * while bit 12 is clear */
            }
            else if (F & (R3DF_KF_TRANS | R3DF_KF_SHADOW)) {
                if (onlyTrans && !(F & R3DF_KF_BLEND)) goto next;
                uint32_t a = *at;
                if (!(a & 0x1000) || ((a >> 6) & 0x3F) != polyId) {
                    uint32_t o = *fb;
                    *fb = R3DF_BIT(26) | (((F & R3DF_KF_BLEND) && (o & 0xFC0000)) ? icolor63(o, col, a6) : col);
                    if (F & R3DF_KF_NEWD) *dp = d;
                    *at = (a & (0x403F | fogBit)) | 0x1000 | (polyId << 6);
                }
            }
        }
    next:
        idx++;
        if (F & R3DF_KF_PERSP) {
            /* next pixel: jump by the last increment m, then correct (the increment changes slowly); not after the
             * last pixel (a span's state is not continued: r3df_draw_span sets up every segment) */
            if (!(F & R3DF_KF_WBUF)) D += dD;
            if (F & R3DF_KF_DIV) { q++; continue; }
            if (n == 1) continue;
            den += dden; rem += cc;
            rem -= m * den; q += m; cc -= m * dden;
            if (rem >= den) { do { q++; m++; rem -= den; cc -= dden; } while (rem >= den && den > 0); }
            else if (rem < 0) { do { q--; m--; rem += den; cc += dden; } while (rem < 0 && den > 0); }
        }
        else {
            D += dD;
            if (F & R3DF_KF_ANYTEX) { S += dS; T += dT; }
            if (F & R3DF_KF_GOUR) { R += dR; G += dG; B += dB; }
        }
    }
    /* the state after the last pixel: the next segment of the span continues from it */
    k->q = q; k->r = rem; k->den = den; k->c = cc; k->m = m;
    k->D = D; k->S = S; k->T = T; k->R = R; k->G = G; k->B = B;
}

/* the generic kernel: flags at run time (every class, the rare ones only through here) */
void r3df_k_generic(r3df_kspan *k) { R3DF_CNT(kntGen = 1u << 30); kern_body(k, k->flags); R3DF_CNT(kntGen = 0); }

/* ---- two-pass kernels for the textured classes (what the game classes run) ---------------------------------------
 * Pass 1: the factor (perspective) or the pixel index (linear) and the depth test; the pixels that pass go to a list
 * as (index, u, depth) with u the factor or the index. Pass 2: S/T (and the Gouraud colour) as value + delta * u,
 * texel, blend, write. Each loop keeps few values live (the single-pass loop needs about 20 registers, the ARM has
 * 14). Results equal kern_body's for the same flags (tests/suites/r3df). */
typedef r3df_k2item k2item; /* (r3df_int.h) r3df_arm.S stores these with one STM */
#if defined(__arm__)
_Static_assert(sizeof(k2item) == 12 && sizeof(void *) == 4, "k2item");
_Static_assert(offsetof(r3df_kspan, q) == 48 && offsetof(r3df_kspan, dden) == 64 && offsetof(r3df_kspan, n) == 72 &&
    offsetof(r3df_kspan, dp) == 76 && offsetof(r3df_kspan, tex8) == 84 && offsetof(r3df_kspan, lut) == 96 &&
    offsetof(r3df_kspan, shT) == 108 && offsetof(r3df_kspan, attr) == 140 && offsetof(r3df_kspan, attrI) == 144 &&
    offsetof(r3df_kspan, e0) == 148 && offsetof(r3df_kspan, e1) == 152 && offsetof(r3df_kspan, D) == 16 &&
    offsetof(r3df_kspan, flags) == 172 && offsetof(r3df_kspan, rowFlags) == 184,
    "r3df_kspan offsets used by r3df_arm.S");
k2item *r3df_p1_w0_arm(r3df_kspan *k, k2item *out);
k2item *r3df_p1_w4_arm(r3df_kspan *k, k2item *out);
k2item *r3df_p1_w8_arm(r3df_kspan *k, k2item *out);
k2item *r3df_p1_z_arm(r3df_kspan *k, k2item *out);
k2item *r3df_p1_z_eqw_arm(r3df_kspan *k, k2item *out, int32_t stepQ, int32_t stepR);
k2item *r3df_p1_z_eqw0_arm(r3df_kspan *k, k2item *out, int32_t stepQ, int32_t stepR); /* (r3dcuts bit 0 clear) */
int32_t r3df_white8_eqw_flatzt_arm(const r3df_kspan *k, int32_t stepQ, int32_t stepR);
void r3df_p2_white8_arm(const r3df_kspan *k, k2item *it, int count);
void r3df_p2_white16_arm(const r3df_kspan *k, k2item *it, int count);
typedef void (*r3df_p2_fn)(const r3df_kspan *k, k2item *it, int count);
void r3df_p2a_o8_arm(const r3df_kspan *, k2item *, int);
void r3df_p2a_o16_arm(const r3df_kspan *, k2item *, int);
void r3df_p2a_o8f_arm(const r3df_kspan *, k2item *, int);
void r3df_p2a_o16f_arm(const r3df_kspan *, k2item *, int);
void r3df_p2a_t8_arm(const r3df_kspan *, k2item *, int);
void r3df_p2a_t16_arm(const r3df_kspan *, k2item *, int);
void r3df_p2a_t8f_arm(const r3df_kspan *, k2item *, int);
void r3df_p2a_t16f_arm(const r3df_kspan *, k2item *, int);
void r3df_p2b_white_arm(const r3df_kspan *, k2item *, int);
void r3df_p2b_mod_arm(const r3df_kspan *, k2item *, int);
void r3df_p2b_gour_arm(const r3df_kspan *, k2item *, int);
void r3df_p2b_trans_arm(const r3df_kspan *, k2item *, int);
void r3df_p2b_transnd_arm(const r3df_kspan *, k2item *, int);
/* [translucent][16-bit][flip] */
static const r3df_p2_fn p2a_tab[2][2][2] = {
    { { r3df_p2a_o8_arm, r3df_p2a_o8f_arm }, { r3df_p2a_o16_arm, r3df_p2a_o16f_arm } },
    { { r3df_p2a_t8_arm, r3df_p2a_t8f_arm }, { r3df_p2a_t16_arm, r3df_p2a_t16f_arm } } };
#endif
int r3df_use_asm = 1; /* tests/suites/r3df switches it off: r3df_classify then gives every polygon r3df_k_generic, the reference.
                       * Asked once a polygon, never in a kernel (8 cycles a span, and 6,000 spans a frame on mkds) */
r3df_k2item r3df_k2list[257];

R3DF_INLINE int k2_pass1(r3df_kspan *k, const uint32_t F) {
    uint32_t n = k->n;
    int32_t q = k->q, rem = k->r, den = k->den, cc = k->c, m = k->m;
    const int32_t dden = k->dden;
    uint32_t D = k->D;
    const uint32_t dD = k->dD, dsh = k->dsh, dlsh = k->dlsh;
    const int32_t *dp = k->dp;
    k2item *o = r3df_k2list;
#if R3DF_FBLK
    /* experiment: the exact factor (8.16) at every R3DF_FBLK-th pixel, linear between */
    uint32_t Fq = 0, dFq = 0;
    const int32_t A = cc + q * dden; /* 256 * w0s */
#endif
    for (int32_t i = 0; i < (int32_t)n; i++) {
        int32_t d;
#if R3DF_FBLK
        if ((F & R3DF_KF_PERSP) && !(i % R3DF_FBLK)) {
            uint32_t num0 = (uint32_t)(q * den + rem);
            uint32_t frac0 = den > 0 ? (uint32_t)(((uint64_t)(uint32_t)rem << 16) / (uint32_t)den) : 0;
            uint32_t F0 = ((uint32_t)q << 16) + frac0;
            int32_t denB = den + R3DF_FBLK * dden;
            uint32_t numB = num0 + (uint32_t)(R3DF_FBLK * A);
            uint32_t F1 = denB > 0 ? (uint32_t)(((uint64_t)numB << 16) / (uint32_t)denB) : F0;
            if (F1 > (256u << 16)) F1 = 256u << 16;
            Fq = F0; dFq = (F1 - F0) / R3DF_FBLK;
        }
        int32_t qx = (F & R3DF_KF_PERSP) ? (int32_t)(Fq >> 16) : q;
        Fq += dFq;
#define QQ qx
#else
#define QQ q
#endif
        if ((F & R3DF_KF_PERSP) && (F & R3DF_KF_WBUF)) d = (int32_t)((uint32_t)((int32_t)(D + (uint32_t)dD * (uint32_t)QQ) >> dsh) << dlsh);
        else d = (int32_t)((D >> dsh) << dlsh);
        if (dp[i] > d) { o->p = (int32_t *)dp + i; o->u = (F & R3DF_KF_PERSP) ? QQ : i; o->d = d; o++; }
        if (F & R3DF_KF_PERSP) {
            if (!(F & R3DF_KF_WBUF)) D += dD;
            if (i + 1 == (int32_t)n) break; /* no step after the last pixel (kern_body) */
            den += dden; rem += cc;
            rem -= m * den; q += m; cc -= m * dden;
            if (rem >= den) { do { q++; m++; rem -= den; cc -= dden; } while (rem >= den && den > 0); }
            else if (rem < 0) { do { q--; m--; rem += den; cc += dden; } while (rem < 0 && den > 0); }
        }
        else D += dD;
    }
    k->q = q; k->r = rem; k->den = den; k->c = cc; k->m = m; k->D = D;
    return (int)(o - r3df_k2list);
}

R3DF_INLINE void k2_pass2(r3df_kspan *k, int cnt, const uint32_t F) {
    int32_t *dp = k->dp;
    const int32_t S = k->S, T = k->T, dS = k->dS, dT = k->dT;
    const int32_t R = k->R, G = k->G, B = k->B, dR = k->dR, dG = k->dG, dB = k->dB;
    const uint8_t *tex8 = k->tex8;
    const uint16_t *tex16 = k->tex16;
    const uint32_t *lut = k->lut;
    const uint32_t maskS = k->maskS, maskT = k->maskT, shT = k->shT;
    const uint32_t color = k->color, attrE = k->attr, attrI = k->attrI, polyId = k->polyId, fogBit = k->fogBit, onlyTrans = k->onlyTrans;
    const uint32_t e0 = (uint32_t)k->e0, eN = (uint32_t)(k->e1 - k->e0);
    const intptr_t co = k->co;
    const k2item *it = r3df_k2list, *end = r3df_k2list + cnt;
    for (; it < end; it++) {
        const int32_t u = it->u;
        int32_t *px = it->p;
        int s = (int32_t)((uint32_t)S + (uint32_t)dS * (uint32_t)u) >> 16;
        int t = (int32_t)((uint32_t)T + (uint32_t)dT * (uint32_t)u) >> 16;
        if (F & R3DF_KF_FLIP) {
            if (s & (int)k->fbS) s = ~s;
            if (t & (int)k->fbT) t = ~t;
            s = s < k->loS ? k->loS : s > k->hiS ? k->hiS : s;
            t = t < k->loT ? k->loT : t > k->hiT ? k->hiT : t;
        }
        uint32_t o = (((uint32_t)t & maskT) << shT) + ((uint32_t)s & maskS);
        uint32_t texel = (F & R3DF_KF_TEX8) ? lut[tex8[o]] : lut[tex16[o]];
        uint32_t col;
        if (F & R3DF_KF_WHITE) col = texel;
        else if (F & R3DF_KF_GOUR) {
            uint32_t vc = (color & 0xFC0000) | ((uint32_t)((int32_t)((uint32_t)B + (uint32_t)dB * (uint32_t)u) >> 15) << 12) |
                ((uint32_t)((int32_t)((uint32_t)G + (uint32_t)dG * (uint32_t)u) >> 15) << 6) |
                (uint32_t)((int32_t)((uint32_t)R + (uint32_t)dR * (uint32_t)u) >> 15);
            col = modulate(texel, vc);
        }
        else col = modulate(texel, color);
        uint32_t a6 = (col >> 18) & 0x3F;
        if (!a6) continue;
        uint32_t *fb = (uint32_t *)((uintptr_t)px + (uintptr_t)co), *at = (uint32_t *)(px + 256);
        if (a6 == 0x3F) {
            if (onlyTrans) continue;
            *fb = R3DF_BIT(26) | col;
            *px = it->d;
            *at = ((uint32_t)(px - dp) - e0 < eN) ? attrI : attrE;
        }
        else if (F & R3DF_KF_TRANS) {
            if (onlyTrans && !(F & R3DF_KF_BLEND)) continue;
            uint32_t a = *at;
            if (!(a & 0x1000) || ((a >> 6) & 0x3F) != polyId) {
                uint32_t ob = *fb;
                *fb = R3DF_BIT(26) | (((F & R3DF_KF_BLEND) && (ob & 0xFC0000)) ? icolor63(ob, col & 0xFFFFFF, a6) : (col & 0xFFFFFF));
                if (F & R3DF_KF_NEWD) *px = it->d;
                *at = (a & (0x403F | fogBit)) | 0x1000 | (polyId << 6);
            }
        }
    }
}

#if defined(__arm__)
#define R3DF_EQ8(b) (uint16_t)(256u / (b)), (uint16_t)(256u / ((b) + 1)), (uint16_t)(256u / ((b) + 2)), (uint16_t)(256u / ((b) + 3)), \
                    (uint16_t)(256u / ((b) + 4)), (uint16_t)(256u / ((b) + 5)), (uint16_t)(256u / ((b) + 6)), (uint16_t)(256u / ((b) + 7))
#define R3DF_EQ64(b) R3DF_EQ8(b), R3DF_EQ8((b) + 8), R3DF_EQ8((b) + 16), R3DF_EQ8((b) + 24), \
                     R3DF_EQ8((b) + 32), R3DF_EQ8((b) + 40), R3DF_EQ8((b) + 48), R3DF_EQ8((b) + 56)
#define R3DF_ER8(b) (uint8_t)(256u % (b)), (uint8_t)(256u % ((b) + 1)), (uint8_t)(256u % ((b) + 2)), (uint8_t)(256u % ((b) + 3)), \
                    (uint8_t)(256u % ((b) + 4)), (uint8_t)(256u % ((b) + 5)), (uint8_t)(256u % ((b) + 6)), (uint8_t)(256u % ((b) + 7))
#define R3DF_ER64(b) R3DF_ER8(b), R3DF_ER8((b) + 8), R3DF_ER8((b) + 16), R3DF_ER8((b) + 24), \
                     R3DF_ER8((b) + 32), R3DF_ER8((b) + 40), R3DF_ER8((b) + 48), R3DF_ER8((b) + 56)
const uint16_t r3df_eqw_q[257] = { 0, R3DF_EQ64(1), R3DF_EQ64(65), R3DF_EQ64(129), R3DF_EQ64(193) };
const uint8_t r3df_eqw_r[257] = { 0, R3DF_ER64(1), R3DF_ER64(65), R3DF_ER64(129), R3DF_ER64(193) };
_Static_assert(sizeof(r3df_eqw_q) == 257 * 2 && sizeof(r3df_eqw_r) == 257, "eqw tables");
#endif

#if defined(__arm__)
/* a linear span with a depth shift (a W-buffered polygon's), once for all twenty linear kernels */
static __attribute__((noinline)) k2item *k2_linear(r3df_kspan *k) { return r3df_k2list + k2_pass1(k, 0); }
#endif
R3DF_INLINE void k2_body(r3df_kspan *k, const uint32_t F) {
    int cnt;
#if defined(__arm__)
    /* the ARM passes where there is one (r3df_arm.S), else the C ones */
    k2item *end = 0;
    if (!(F & R3DF_KF_PERSP)) end = k->dsh == 8 && !k->dlsh ? r3df_p1_l_arm(k, r3df_k2list) : k2_linear(k);
    else if (k->dsk == 8) { /* (dsh 8 or 12; 12 with dlsh 0 only: r3df_p1_w0_arm) */
        if (F & R3DF_KF_WBUF) {
            if (k->dlsh == 0) end = r3df_p1_w0_arm(k, r3df_k2list);
            else if (k->dlsh == 4) end = r3df_p1_w4_arm(k, r3df_k2list);
            else if (k->dlsh == 8) end = r3df_p1_w8_arm(k, r3df_k2list);
        }
        else if (k->dlsh == 0) {
            if (k->dden == 0 && k->den > 0 && k->den < 0x3FFFFFFF && k->c >= 0 && k->r >= 0 && k->r < k->den) {
                int32_t stepQ, stepR;
                if (k->c == 256) {
                    if (k->den <= 256) { stepQ = r3df_eqw_q[k->den]; stepR = r3df_eqw_r[k->den]; }
                    else { stepQ = 0; stepR = 256; }
                } else {
                    stepQ = k->c / k->den;
                    stepR = k->c - stepQ * k->den;
                }
                if ((F & (R3DF_KF_WHITE | R3DF_KF_TEX8 | R3DF_KF_FLIP | R3DF_KF_TRANS)) == (R3DF_KF_WHITE | R3DF_KF_TEX8) &&
                    k->dD == 0 && k->dT == 0 && !k->onlyTrans && k->e0 <= k->e1) {
                    int32_t rem_fin = r3df_white8_eqw_flatzt_arm(k, stepQ, stepR);
                    if (!(k->flags & R3DF_KF_NOEND)) {
                        if (k->n > 1) {
                            uint64_t num = (uint64_t)(k->n - 1u) * (uint32_t)stepR + (uint32_t)k->r - (uint32_t)rem_fin;
                            k->q += (int32_t)((k->n - 1u) * (uint32_t)stepQ + (uint32_t)(num / (uint32_t)k->den));
                            k->m = (rem_fin < stepR) ? (stepQ + 1) : stepQ;
                        }
                        k->r = rem_fin;
                    }
                    return;
                }
                if ((F & (R3DF_KF_TRANS | R3DF_KF_BLEND | R3DF_KF_NEWD | R3DF_KF_TEX8 | R3DF_KF_FLIP | R3DF_KF_GOUR)) ==
                    (R3DF_KF_TRANS | R3DF_KF_BLEND | R3DF_KF_TEX8) &&
                    k->color == 0xFFFFFFu && k->dD == 0 && k->dT == 0 && !k->onlyTrans && k->e0 <= k->e1) {
                    int32_t rem_fin = r3df_trans8_eqw_flatzt_arm(k, stepQ, stepR);
                    if (!(k->flags & R3DF_KF_NOEND)) {
                        if (k->n > 1) {
                            uint64_t num = (uint64_t)(k->n - 1u) * (uint32_t)stepR + (uint32_t)k->r - (uint32_t)rem_fin;
                            k->q += (int32_t)((k->n - 1u) * (uint32_t)stepQ + (uint32_t)(num / (uint32_t)k->den));
                            k->m = (rem_fin < stepR) ? (stepQ + 1) : stepQ;
                        }
                        k->r = rem_fin;
                    }
                    return;
                }
                end = (r3df_cuts & R3DF_CUT_BIAS) ? r3df_p1_z_eqw_arm(k, r3df_k2list, stepQ, stepR)
                                                  : r3df_p1_z_eqw0_arm(k, r3df_k2list, stepQ, stepR);
            }
            else end = r3df_p1_z_arm(k, r3df_k2list);
        }
    }
    cnt = !(F & R3DF_KF_PERSP) || end ? (int)(end - r3df_k2list) : k2_pass1(k, F);
    R3DF_CNT(r3df_knt_add(F | (1u << 31), k->n, (uint32_t)cnt));
    if (!(F & R3DF_KF_WHITE && !(F & R3DF_KF_FLIP)) && cnt && !k->onlyTrans) {
        /* pass 2 in two asm parts: the texels, then the colours (r3df_arm.S P2A / p2b) */
        const int tr = (F & R3DF_KF_TRANS) != 0;
        p2a_tab[tr][(F & R3DF_KF_TEX16) != 0][(F & R3DF_KF_FLIP) != 0](k, r3df_k2list, cnt);
        if (tr) ((F & R3DF_KF_NEWD) ? r3df_p2b_transnd_arm : r3df_p2b_trans_arm)(k, r3df_k2list, cnt);
        else ((F & R3DF_KF_WHITE) ? r3df_p2b_white_arm : (F & R3DF_KF_GOUR) ? r3df_p2b_gour_arm : r3df_p2b_mod_arm)(k, r3df_k2list, cnt);
        /* the edge bit on the edge pixels this polygon wrote opaque: the items are in pixel order, so only runs at
         * the two ends can be edge pixels; opaque classes wrote where the texel's alpha (now in .d) is not 0,
         * translucent ones where the depth is the item's and the attributes are not translucent */
        if (k->attr != k->attrI) {
            int32_t *dp = k->dp;
            const int32_t attrE = (int32_t)k->attr;
            int n = (int)k->n;
            int e0c = k->e0 < 0 ? 0 : k->e0 > n ? n : k->e0;
            int e1c = k->e1 < 0 ? 0 : k->e1 > n ? n : k->e1;
            const int32_t *pE0 = dp + e0c, *pE1 = dp + e1c;
            if (tr) {
                if (e0c > 0)
                    for (int j = 0; j < cnt && r3df_k2list[j].p < pE0; j++)
                        if (*r3df_k2list[j].p == r3df_k2list[j].d && !(r3df_k2list[j].p[256] & 0x1000)) r3df_k2list[j].p[256] = attrE;
                if (e1c < n)
                    for (int j = cnt - 1; j >= 0 && r3df_k2list[j].p >= pE1; j--)
                        if (*r3df_k2list[j].p == r3df_k2list[j].d && !(r3df_k2list[j].p[256] & 0x1000)) r3df_k2list[j].p[256] = attrE;
            }
            else {
                if (e0c > 0)
                    for (int j = 0; j < cnt && r3df_k2list[j].p < pE0; j++)
                        if (r3df_k2list[j].d & 0xFC0000) r3df_k2list[j].p[256] = attrE;
                if (e1c < n)
                    for (int j = cnt - 1; j >= 0 && r3df_k2list[j].p >= pE1; j--)
                        if (r3df_k2list[j].d & 0xFC0000) r3df_k2list[j].p[256] = attrE;
            }
        }
    }
    else if ((F & R3DF_KF_WHITE) && !(F & R3DF_KF_FLIP)) {
        if (cnt && !k->onlyTrans) {
            if (F & R3DF_KF_TEX8) r3df_p2_white8_arm(k, r3df_k2list, cnt); else r3df_p2_white16_arm(k, r3df_k2list, cnt);
            /* the edge bit on the edge pixels this polygon drew (they hold its depth): the items are in pixel order,
             * so only the first and the last ones can be edge pixels */
            if (k->attr != k->attrI) {
                int32_t *dp = k->dp;
                const int32_t attrE = (int32_t)k->attr;
                int n = (int)k->n;
                int e0c = k->e0 < 0 ? 0 : k->e0 > n ? n : k->e0;
                int e1c = k->e1 < 0 ? 0 : k->e1 > n ? n : k->e1;
                const int32_t *pE0 = dp + e0c, *pE1 = dp + e1c;
                if (e0c > 0)
                    for (int j = 0; j < cnt && r3df_k2list[j].p < pE0; j++)
                        if (*r3df_k2list[j].p == r3df_k2list[j].d) r3df_k2list[j].p[256] = attrE;
                if (e1c < n)
                    for (int j = cnt - 1; j >= 0 && r3df_k2list[j].p >= pE1; j--)
                        if (*r3df_k2list[j].p == r3df_k2list[j].d) r3df_k2list[j].p[256] = attrE;
            }
        }
    }
    else if (cnt) k2_pass2(k, cnt, F);
#else
    cnt = k2_pass1(k, F);
    R3DF_CNT(r3df_knt_add(F | (1u << 31), k->n, (uint32_t)cnt));
    if (cnt) k2_pass2(k, cnt, F);
#endif
    if (!(F & R3DF_KF_PERSP)) {
        /* linear: the stepped values move on to the next segment */
        k->S += k->dS * (int32_t)k->n; k->T += k->dT * (int32_t)k->n;
        k->R += k->dR * (int32_t)k->n; k->G += k->dG * (int32_t)k->n; k->B += k->dB * (int32_t)k->n;
    }
}

/* ---- dec11 wpass: the white W-buffered spans in one pass (R3DF_CUT_WPASS) ----------------------------------------
 * The white class (texel as it is, alpha 31, 8/16-bit indices, no flip/clamp) on perspective W spans is MKDS's
 * largest kernel class (62% of its two-pass W visits: notes/dec05-pix.md). One loop does the factor, the depth test,
 * the texel and the write, which needs more registers than the ARM has unless the values are carried differently:
 * - no q and no m: S, T and the W depth are accumulators over q (Sacc = S + dS q, Tsc = (T << shT) + (dT << shT) q,
 *   Dacc = D + dW q, all mod 2^32) stepped with their per-step increments m dS, m dT << shT, m dW; a correction of q by
 *   one moves each accumulator and increment by dS, dT << shT, dW (pass 2 computes S + dS u with u = q: the same
 *   value mod 2^32, and only bits 16.. of it under the masks are used);
 * - the factor's second difference uses m dden = -m dW: every W span the walkers make has dden = -dD (den = wr (W - k)
 *   + wl k, D = wl << 8, dD = wr - wl), checked per call;
 * - the edge attribute by segments of the span ([0, e0), [e0, e1), [e1, n)) instead of a pass over the items.
 * Conditions (else the two-pass kernel): R3DF_KF_NOEND (no end state is written), dsh 8 and dlsh 0/4/8, dden == -dD,
 * e0 <= e1; the colour row is the ring's or a direct frame's (k->co, EXP-0118). With
 * onlyTrans nothing is drawn (a white pixel is opaque). The C body below is the reference of r3df_spw_arm.S (the PC
 * runs it); tests/suites/r3df checks both against kern_body on random spans. */
R3DF_INLINE int spw_ok(const r3df_kspan *k) {
    return (r3df_cuts & R3DF_CUT_WPASS) && (k->flags & R3DF_KF_NOEND) && k->dsh == 8 &&
        (k->dlsh == 0 || k->dlsh == 4 || k->dlsh == 8) && k->dden == -(int32_t)k->dD && k->e0 <= k->e1;
}
void r3df_spw_white_c(r3df_kspan *k, int w16) {
    if (k->onlyTrans) return;
    const uint32_t ws = k->dlsh, shT = k->shT, opq = (k->flags & R3DF_KF_OPAQUETEX) != 0;
    const uint32_t maskS = k->maskS, maskTsh = k->maskT << shT;
    const uint8_t *tex8 = k->tex8;
    const uint16_t *tex16 = k->tex16;
    const uint32_t *lut = k->lut;
    const uint32_t q = (uint32_t)k->q, m = (uint32_t)k->m, dW = k->dD, dS = (uint32_t)k->dS, dTsc = (uint32_t)k->dT << shT;
    uint32_t Dacc = k->D + dW * q, m_dW = m * dW;
    uint32_t Sacc = (uint32_t)k->S + dS * q, m_dS = m * dS;
    uint32_t Tsc = ((uint32_t)k->T << shT) + dTsc * q, m_dT = m * dTsc;
    int32_t rem = k->r, den = k->den;
    uint32_t delta = (uint32_t)k->c - m * (uint32_t)den + m_dW; /* c - m den - m dden */
    const int32_t n = (int32_t)k->n;
    const int32_t e0c = k->e0 < 0 ? 0 : k->e0 > n ? n : k->e0, e1c = k->e1 < 0 ? 0 : k->e1 > n ? n : k->e1;
    int32_t *dp = k->dp;
    for (int32_t i = 0; i < n; i++) {
        if (i) {
            den -= (int32_t)dW; rem += (int32_t)delta; delta += m_dW << 1;
            Dacc += m_dW; Sacc += m_dS; Tsc += m_dT;
            if ((uint32_t)rem >= (uint32_t)den) {
                if (rem >= 0) {
                    do { rem -= den; delta = delta - (uint32_t)den + (dW << 1); Dacc += dW; m_dW += dW; Sacc += dS; m_dS += dS;
                         Tsc += dTsc; m_dT += dTsc; } while (rem >= den && den > 0);
                }
                else {
                    do { rem += den; delta = delta + (uint32_t)den - (dW << 1); Dacc -= dW; m_dW -= dW; Sacc -= dS; m_dS -= dS;
                         Tsc -= dTsc; m_dT -= dTsc; } while (rem < 0 && den > 0);
                }
            }
        }
        const int32_t d = (int32_t)((uint32_t)((int32_t)Dacc >> 8) << ws);
        if (dp[i] <= d) continue;
        const uint32_t o = ((Tsc >> 16) & maskTsh) + ((Sacc >> 16) & maskS);
        const uint32_t texel = lut[w16 ? tex16[o] : tex8[o]];
        if (!opq && !(texel & 0xFC0000)) continue;
        dp[i] = d;
        *(uint32_t *)((uintptr_t)(dp + i) + (uintptr_t)k->co) = texel | R3DF_BIT(26);
        dp[i + 256] = (int32_t)((i >= e0c && i < e1c) ? k->attrI : k->attr);
    }
}
#if defined(__arm__)
_Static_assert(offsetof(r3df_kspan, dD) == 20 && offsetof(r3df_kspan, maskS) == 100 && offsetof(r3df_kspan, maskT) == 104 &&
    offsetof(r3df_kspan, tex16) == 88 && offsetof(r3df_kspan, dsh) == 164 && offsetof(r3df_kspan, dlsh) == 168 &&
    offsetof(r3df_kspan, onlyTrans) == 176 && offsetof(r3df_kspan, co) == 188 && R3DF_CUT_WPASS == 2 &&
    R3DF_KF_NOEND == 0x200000 && R3DF_KF_OPAQUETEX == 0x100000, "r3df_kspan offsets and flags used by r3df_spw_arm.S");
void r3df_spw_white8_arm(r3df_kspan *k);  /* r3df_spw_arm.S: spw_ok, then the loop; else the two-pass kernel */
void r3df_spw_white16_arm(r3df_kspan *k);
#endif

/* [class][8/16-bit indices][linear, perspective Z, perspective W][flip/clamp]: the two-pass kernels, and the same
 * flags through kern_body (the single-pass references). The two-pass ones are global: r3df_spw_arm.S falls back to
 * r3df_k_white_8w / _16w */
#define KT1(cls, sfx, fl) \
    void r3df_k_##cls##_8l##sfx(r3df_kspan *k) { k2_body(k, (fl) | R3DF_KF_TEX8); } \
    void r3df_k_##cls##_8p##sfx(r3df_kspan *k) { k2_body(k, (fl) | R3DF_KF_TEX8 | R3DF_KF_PERSP); } \
    void r3df_k_##cls##_8w##sfx(r3df_kspan *k) { k2_body(k, (fl) | R3DF_KF_TEX8 | R3DF_KF_PERSP | R3DF_KF_WBUF); } \
    void r3df_k_##cls##_16l##sfx(r3df_kspan *k) { k2_body(k, (fl) | R3DF_KF_TEX16); } \
    void r3df_k_##cls##_16p##sfx(r3df_kspan *k) { k2_body(k, (fl) | R3DF_KF_TEX16 | R3DF_KF_PERSP); } \
    void r3df_k_##cls##_16w##sfx(r3df_kspan *k) { k2_body(k, (fl) | R3DF_KF_TEX16 | R3DF_KF_PERSP | R3DF_KF_WBUF); } \
    static void r3df_r_##cls##_8l##sfx(r3df_kspan *k) { kern_body(k, (fl) | R3DF_KF_TEX8); } \
    static void r3df_r_##cls##_8p##sfx(r3df_kspan *k) { kern_body(k, (fl) | R3DF_KF_TEX8 | R3DF_KF_PERSP); } \
    static void r3df_r_##cls##_8w##sfx(r3df_kspan *k) { kern_body(k, (fl) | R3DF_KF_TEX8 | R3DF_KF_PERSP | R3DF_KF_WBUF); } \
    static void r3df_r_##cls##_16l##sfx(r3df_kspan *k) { kern_body(k, (fl) | R3DF_KF_TEX16); } \
    static void r3df_r_##cls##_16p##sfx(r3df_kspan *k) { kern_body(k, (fl) | R3DF_KF_TEX16 | R3DF_KF_PERSP); } \
    static void r3df_r_##cls##_16w##sfx(r3df_kspan *k) { kern_body(k, (fl) | R3DF_KF_TEX16 | R3DF_KF_PERSP | R3DF_KF_WBUF); }
#define KT(cls, fl) KT1(cls, , fl) KT1(cls, _f, (fl) | R3DF_KF_FLIP)
#define F_WHITE R3DF_KF_WHITE
#define F_MOD 0
#define F_GOUR R3DF_KF_GOUR
#define F_TRANS (R3DF_KF_TRANS | R3DF_KF_BLEND)
#define F_TRANS_ND (R3DF_KF_TRANS | R3DF_KF_BLEND | R3DF_KF_NEWD)
KT(white, F_WHITE)
KT(mod, F_MOD)
KT(gour, F_GOUR)
KT(trans, F_TRANS)
KT(transnd, F_TRANS_ND)
#define KROW(pre, c) { { { pre##c##_8l, pre##c##_8l_f }, { pre##c##_8p, pre##c##_8p_f }, { pre##c##_8w, pre##c##_8w_f } }, \
                       { { pre##c##_16l, pre##c##_16l_f }, { pre##c##_16p, pre##c##_16p_f }, { pre##c##_16w, pre##c##_16w_f } } }
/* the white class's W spans without flip: one pass where spw_ok holds (dec11 wpass); names: r3df_int.h.
 * r3df_ktab's flip column (KROWU, KROWW) is r3dx_unflip.c's: perspective spans that cross no texture edge go to the plain
 * kernels (EXP-0118), the others to the flip kernels above. (Keep the functions here on their lines: the profile) */
#if !defined(__arm__)

void r3df_kw_white_8w(r3df_kspan *k) { if (spw_ok(k)) r3df_spw_white_c(k, 0); else r3df_k_white_8w(k); }
void r3df_kw_white_16w(r3df_kspan *k) { if (spw_ok(k)) r3df_spw_white_c(k, 1); else r3df_k_white_16w(k); }
#endif
#define KROWW { { { r3df_l_white_8, r3df_lf_white_8 }, { r3df_s_white_8p, r3df_u_white_8p_f }, \
                  { r3df_kw_white_8w, r3df_u_white_8w_f } }, { { r3df_l_white_16, r3df_lf_white_16 }, \
                  { r3df_s_white_16p, r3df_u_white_16p_f }, { r3df_kw_white_16w, r3df_u_white_16w_f } } }
#define KROWU(c) KROW2(r3df_k_##c, r3df_u_##c, r3df_s_##c, r3df_l_##c, r3df_lf_##c)
const r3df_kernel_fn r3df_ktab[R3DF_KB_COUNT][2][3][2] = {
    KROWW, KROWU(mod), KROWU(gour), KROWU(trans), KROWU(transnd) };
const r3df_kernel_fn r3df_ktab_ref[R3DF_KB_COUNT][2][3][2] = {
    KROW(r3df_r_, white), KROW(r3df_r_, mod), KROW(r3df_r_, gour), KROW(r3df_r_, trans), KROW(r3df_r_, transnd) };
const uint32_t r3df_ktab_flags[R3DF_KB_COUNT] = { F_WHITE, F_MOD, F_GOUR, F_TRANS, F_TRANS_ND };

void r3df_k_flat_c(r3df_kspan *k) { kern_body(k, 0); }
void r3df_k_mask_c(r3df_kspan *k) { kern_body(k, R3DF_KF_MASK); }
void r3df_k_shadow_c(r3df_kspan *k) { kern_body(k, R3DF_KF_SHADOW | R3DF_KF_BLEND); }
/* perspective spans of the untextured classes: W depth from the factor; W-buffered only (Z-buffered polygons use
 * the generic kernel there) */
void r3df_k_flat_pw_c(r3df_kspan *k) { kern_body(k, R3DF_KF_PERSP | R3DF_KF_WBUF); }
#if defined(__arm__)
void r3df_mask_w0_arm(r3df_kspan *k);
void r3df_mask_w4_arm(r3df_kspan *k);
void r3df_mask_w8_arm(r3df_kspan *k);
#endif
void r3df_k_mask_pw_c(r3df_kspan *k) {
#if defined(__arm__)
    /* r3df_arm.S MASKW: the same loop with the stencil write */
    if (k->dsh == 8) {
        if (k->dlsh == 0) { r3df_mask_w0_arm(k); return; }
        if (k->dlsh == 4) { r3df_mask_w4_arm(k); return; }
        if (k->dlsh == 8) { r3df_mask_w8_arm(k); return; }
    }
#endif
    kern_body(k, R3DF_KF_MASK | R3DF_KF_PERSP | R3DF_KF_WBUF);
}
/* the shadow class (mode 3, ID != 0, untextured, flat, blending on) in two passes: pass 1 (the depth test) as the
 * textured classes, then the stencil / polygon-ID test and the write for the pixels that passed (kern_body's
 * R3DF_KF_SHADOW branch) */
#if defined(__arm__)
static void shadow_pass2(r3df_kspan *k, int cnt) {
    int32_t *dp = k->dp;
    const uint32_t col = k->color, a6 = (col >> 18) & 0x3F, polyId = k->polyId, fogBit = k->fogBit;
    const uint32_t e0 = (uint32_t)k->e0, eN = (uint32_t)(k->e1 - k->e0);
    for (const k2item *it = r3df_k2list, *end = r3df_k2list + cnt; it < end; it++) {
        int32_t *px = it->p;
        const uint32_t i = (uint32_t)(px - dp);
        uint32_t *fb = (uint32_t *)((uintptr_t)px + (uintptr_t)k->co), *at = (uint32_t *)(px + 256);
        if (!(k->st[i] & 1) || (*at & 0x3F) == polyId) continue;
        if (!a6) continue;
        if (a6 == 0x3F) {
            if (k->onlyTrans) continue;
            *fb = R3DF_BIT(26) | col;
            *px = it->d;
            *at = (i - e0 < eN) ? k->attrI : k->attr;
            continue;
        }
        const uint32_t a = *at;
        if (!(a & 0x1000) || ((a >> 6) & 0x3F) != polyId) {
            const uint32_t o = *fb;
            *fb = R3DF_BIT(26) | ((o & 0xFC0000) ? icolor63(o, col, a6) : col);
            *at = (a & (0x403F | fogBit)) | 0x1000 | (polyId << 6);
        }
    }
}
#endif
void r3df_k_shadow_pw_c(r3df_kspan *k) {
#if defined(__arm__)
    if (k->dsk == 8 && (k->dlsh == 0 || k->dlsh == 4 || k->dlsh == 8)) {
        k2item *end = k->dlsh == 0 ? r3df_p1_w0_arm(k, r3df_k2list) : k->dlsh == 4 ? r3df_p1_w4_arm(k, r3df_k2list) : r3df_p1_w8_arm(k, r3df_k2list);
        int cnt = (int)(end - r3df_k2list);
        if (cnt) shadow_pass2(k, cnt);
        return;
    }
#endif
    kern_body(k, R3DF_KF_SHADOW | R3DF_KF_BLEND | R3DF_KF_PERSP | R3DF_KF_WBUF);
}
/* tests: the mask / shadow kernels, and their references */
void r3df_k_mask_pw(r3df_kspan *k) { r3df_k_mask_pw_c(k); }
void r3df_k_shadow_pw(r3df_kspan *k) { r3df_k_shadow_pw_c(k); }
void r3df_r_mask_pw(r3df_kspan *k) { kern_body(k, R3DF_KF_MASK | R3DF_KF_PERSP | R3DF_KF_WBUF); }
void r3df_r_shadow_pw(r3df_kspan *k) { kern_body(k, R3DF_KF_SHADOW | R3DF_KF_BLEND | R3DF_KF_PERSP | R3DF_KF_WBUF); }
