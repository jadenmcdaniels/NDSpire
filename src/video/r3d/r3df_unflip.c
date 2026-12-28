/* r3df_unflip.c (EXP-0118): the mirrored / clamped textured spans that stay on one side of every texture edge, drawn
 * by the plain kernels.
 *
 * The flip kernels (R3DF_KF_FLIP) mirror and clamp S and T at every pixel: six limits read from the stack and eight
 * compares, and no single-pass kernel. S is linear in the factor u, S(u) = S + dS u, so over a span its texel lies
 * between those at the two ends. When both ends are in the same period of a mirrored axis, or on the same side of a
 * clamped one, the whole span is a plain span of other constants, exactly:
 *   an even period, or inside a clamped texture:  S(u) as it is (the plain kernel's mask takes the period off);
 *   an odd period:   the texel is ~(S(u) >> 16), which is (~S(u)) >> 16 = ((~S) + (-dS) u) >> 16 (with S and dS
 *                    multiples of 16, as every walker's, also with ~S's low four bits cleared);
 *   below / above a clamped texture:  texel 0 / size - 1 all along (dS 0).
 * Anything else (a span that crosses an edge) keeps the flip kernel.
 *
 * u is the factor floor(256 w0 k / (w1 (W - k) + w0 k)) of a perspective span, k < W: at most 255 when w1 > 0, and
 * 256 when w1 is 0 (k->c is (w0 << 8) - q dden and dden is w0 - w1, so 256 w1 is c + (q - 256) dden).
 *
 * Linear spans keep the flip kernels: with two copies of each linear kernel in turn (they are C) nsmb-intro lost
 * 0.6 to 1.2 ms to instruction fetches and saved 0.2 ms of texel work. A span of fewer than UF_MIN pixels goes to the
 * flip kernel at once: the test costs more than so few pixels save.
 *
 * The span's S, T, dS and dT are changed in place: with R3DF_KF_NOEND (every walker's call) nobody reads them after
 * the call; without it they are put back. The code is out of line in .palext, so nothing of the profiled modules
 * moves. */
#include "r3df_int.h"

#if defined(__arm__)
#define UF_FN __attribute__((noinline, section(".palext")))
#else
#define UF_FN __attribute__((noinline))
#endif

/* one axis: 1 when done (*v, *d the plain span's), 0 when the span crosses an edge */
R3DF_INLINE int unflip_axis(int32_t *v, int32_t *d, int32_t u1, int32_t lo, uint32_t fb, uint32_t mask) {
    const int32_t v0 = *v;
    const uint32_t a = (uint32_t)(v0 >> 16), b = (uint32_t)((v0 + *d * u1) >> 16);
    if (lo) { /* (INT32_MIN: the axis repeats; fb: its size when it is mirrored, else 0) */
        if (!fb) return 1;
        if ((a ^ b) & ~mask) return 0;
        if (a & fb) { *v = (v0 | *d) & 15 ? ~v0 : ~v0 & ~15; *d = -*d; } /* (the fraction's low four bits stay 0: r3df_spl_arm.S) */
        return 1;
    }
    if (!((a | b) & ~mask)) return 1;
    if ((int32_t)(a & b) < 0) { *v = 0; *d = 0; return 1; }
    if ((int32_t)a > (int32_t)mask && (int32_t)b > (int32_t)mask) { *v = (int32_t)(mask << 16); *d = 0; return 1; }
    return 0;
}

UF_FN int r3df_unflip(r3df_kspan *k, int32_t u1) {
    int32_t S = k->S, T = k->T, dS = k->dS, dT = k->dT;
    if (!unflip_axis(&S, &dS, u1, k->loS, (uint32_t)k->fbS, k->maskS) ||
        !unflip_axis(&T, &dT, u1, k->loT, (uint32_t)k->fbT, k->maskT)) return 0;
    k->S = S; k->T = T; k->dS = dS; k->dT = dT;
    return 1;
}

/* (a call that wants the end state: tests) */
UF_FN static void unflip_end(r3df_kspan *k, r3df_kernel_fn plain, r3df_kernel_fn flip, int32_t u1) {
    const int32_t S = k->S, T = k->T, dS = k->dS, dT = k->dT;
    if (!r3df_unflip(k, u1)) { flip(k); return; }
    plain(k);
    k->S = S; k->T = T; k->dS = dS; k->dT = dT;
}

#define UF_MIN 4u
/* a kernel of the table's flip column: PLAIN when the span is a plain one, else FLIP */
#define UF1(name, plain, flip) \
    UF_FN void name(r3df_kspan *k) { \
        if (k->n < UF_MIN) { flip(k); return; } \
        const int32_t u1 = k->c + (k->q - 256) * k->dden > 0 ? 255 : 256; \
        if (!(k->flags & R3DF_KF_NOEND)) unflip_end(k, plain, flip, u1); \
        else if (r3df_unflip(k, u1)) plain(k); \
        else flip(k); \
    }
/* (the W spans' plain kernels: the white class's single-pass one, r3df_kw_white_*, and the others' r3df_s_*) */
#define UF(cls, w) \
    UF1(r3df_u_##cls##_8p_f, r3df_k_##cls##_8p, r3df_k_##cls##_8p_f) \
    UF1(r3df_u_##cls##_8w_f, w##_8w, r3df_k_##cls##_8w_f) \
    UF1(r3df_u_##cls##_16p_f, r3df_k_##cls##_16p, r3df_k_##cls##_16p_f) \
    UF1(r3df_u_##cls##_16w_f, w##_16w, r3df_k_##cls##_16w_f)
/* (the white class's: over the clear plane, k->over, its loops without a depth test) */
#if defined(__arm__)
/* a span of an opaque texture over the clear plane has rows that were not cleared (R3DF_CUT_LAZY, r3df_w3_arm.S PF_FULL):
 * cleared here unless r3df_spwc_white*_arm's loops write every pixel (its SPWCHECK) */
#define UFW_RAW(k, over) ((over) && ((k)->flags & R3DF_KF_OPAQUETEX) && (r3df_cuts & R3DF_CUT_LAZY))
#define UFW_CLEAR(k) r3df_span_clear(k)
#else
#define UFW_RAW(k, over) 0
#define UFW_CLEAR(k) (void)0
#endif
#define UFW_LOOPS(k) ((r3df_cuts & R3DF_CUT_WPASS) && (k)->dsh == 8 && !((k)->dlsh & 3) && (k)->dlsh <= 8 && \
    (k)->dden == -(int32_t)(k)->dD && (k)->e0 <= (k)->e1 && !(k)->onlyTrans)
#define UFW(bits) \
    UF1(r3df_u_white_##bits##p_f, r3df_k_white_##bits##p, r3df_k_white_##bits##p_f) \
    UF_FN void r3df_u_white_##bits##w_f(r3df_kspan *k) { \
        const uint32_t over = k->over; \
        k->over = 0; \
        if (UFW_RAW(k, over) && (k->n < UF_MIN || !(k->flags & R3DF_KF_NOEND) || !UFW_LOOPS(k))) UFW_CLEAR(k); \
        if (k->n < UF_MIN) { r3df_k_white_##bits##w_f(k); return; } \
        const int32_t u1 = k->c + (k->q - 256) * k->dden > 0 ? 255 : 256; \
        if (!(k->flags & R3DF_KF_NOEND)) unflip_end(k, r3df_kw_white_##bits##w, r3df_k_white_##bits##w_f, u1); \
        else if (!r3df_unflip(k, u1)) { if (UFW_RAW(k, over) && UFW_LOOPS(k)) UFW_CLEAR(k); r3df_k_white_##bits##w_f(k); } \
        else if (over) r3df_cw_white_##bits##w(k); \
        else r3df_kw_white_##bits##w(k); \
    }
UFW(8)
UFW(16)
UF(mod, r3df_s_mod)
UF(gour, r3df_s_gour)
UF(trans, r3df_s_trans)
UF(transnd, r3df_s_transnd)

#if defined(__arm__)
/* The same for the two-pass kernels' texel pass, whatever the span: its list's u (the factor, or the pixel's number in a
 * linear span) only grows, so S and T at the first and at the last entry bound all of them, the pixels that are drawn
 * alone. One loop is chosen for another here, not a kernel for a kernel (above). A list with an edge inside is drawn in
 * pieces, from edge to edge. it: {u, p, d} a pixel */
void r3df_p2a_o8_arm(const r3df_kspan *, uint32_t *, int), r3df_p2a_o8f_arm(const r3df_kspan *, uint32_t *, int);
void r3df_p2a_o16_arm(const r3df_kspan *, uint32_t *, int), r3df_p2a_o16f_arm(const r3df_kspan *, uint32_t *, int);
void r3df_p2a_t8_arm(const r3df_kspan *, uint32_t *, int), r3df_p2a_t8f_arm(const r3df_kspan *, uint32_t *, int);
void r3df_p2a_t16_arm(const r3df_kspan *, uint32_t *, int), r3df_p2a_t16f_arm(const r3df_kspan *, uint32_t *, int);
/* the plain span's constants for the entries u0 .. u1: 1, or 0 when an edge is between */
R3DF_INLINE int texels_one(r3df_kspan *k, const int32_t v[4], uint32_t u0, uint32_t u1) {
    int32_t s = (int32_t)((uint32_t)v[0] + (uint32_t)v[2] * u0), t = (int32_t)((uint32_t)v[1] + (uint32_t)v[3] * u0), ds = v[2], dt = v[3];
    if (!unflip_axis(&s, &ds, (int32_t)(u1 - u0), k->loS, (uint32_t)k->fbS, k->maskS) ||
        !unflip_axis(&t, &dt, (int32_t)(u1 - u0), k->loT, (uint32_t)k->fbT, k->maskT)) return 0;
    k->S = (int32_t)((uint32_t)s - (uint32_t)ds * u0); k->T = (int32_t)((uint32_t)t - (uint32_t)dt * u0); k->dS = ds; k->dT = dt;
    return 1;
}
#define TX_MIN 8 /* the fewest pixels between two edges that are worth looking for the next one */
UF_FN static void texels(r3df_kspan *k, uint32_t *it, int n, void (*plain)(const r3df_kspan *, uint32_t *, int),
    void (*flip)(const r3df_kspan *, uint32_t *, int)) {
    const int32_t v[4] = { k->S, k->T, k->dS, k->dT };
    while (!texels_one(k, v, it[0], it[3 * n - 3])) {
        /* the entries before the next edge: 0 .. a (S and T go one way each) */
        int a = 0, b = n - 1;
        if (n >= 2 * TX_MIN && texels_one(k, v, it[0], it[3 * TX_MIN - 3])) {
            a = TX_MIN - 1;
            while (b - a > 1) { const int m = (a + b) >> 1; if (texels_one(k, v, it[0], it[3 * m])) a = m; else b = m; }
            /* (the constants are the last answer 1's, which any 0 .. m of this side of the edge has) */
            plain(k, it, a + 1);
        }
        k->S = v[0]; k->T = v[1]; k->dS = v[2]; k->dT = v[3];
        if (!a) { flip(k, it, n); return; }
        it += 3 * (a + 1); n -= a + 1;
        if (n < 4) { flip(k, it, n); return; }
    }
    plain(k, it, n);
    k->S = v[0]; k->T = v[1]; k->dS = v[2]; k->dT = v[3];
}
#define TEXELS(name, plain, flip) \
    UF_FN void name(const r3df_kspan *k, uint32_t *it, int n) { \
        if (n < 4) flip(k, it, n); \
        else texels((r3df_kspan *)(uintptr_t)k, it, n, plain, flip); \
    }
TEXELS(r3df_p2a_o8u_arm, r3df_p2a_o8_arm, r3df_p2a_o8f_arm)
TEXELS(r3df_p2a_o16u_arm, r3df_p2a_o16_arm, r3df_p2a_o16f_arm)
TEXELS(r3df_p2a_t8u_arm, r3df_p2a_t8_arm, r3df_p2a_t8f_arm)
TEXELS(r3df_p2a_t16u_arm, r3df_p2a_t16_arm, r3df_p2a_t16f_arm)
#endif
