/* r3df_walk3.h: the general stepping walker (r3d8, lane wwalk), included once by r3df_raster.c after the stepping
 * walker r3d6 (it uses its w2step, W2_STEP, r3df_w2_step_init and its test helpers).
 *
 * (DEVNOTES "The W-buffered stepping walker, whole polygons (wwalk2)".) In a frame it runs only on W-buffered
 * polygons, in W-buffered frames r3d6's assembler does not take (r3df_frame's w3on, w3_takes); the calculator has only
 * its assembler instance (W3H_ASM). The C body (tests, PC) is general. r3d6's walker steps the sides of flat
 * polygons with Y-major sides; this one steps every side kind, for every polygon but wireframes: W- or Z-buffered,
 * flat or Gouraud, textured or not, shadows and their masks, translucent ones, X-major sides of either direction, horizontal sides (a
 * polygon of no height), hidden edge pixels (the span clipped on the left as well as on the right). A line is
 * r3df_band_poly's line body (its every branch: the perspective table kernel with its factor at the clipped start,
 * the linear kernel, the single-pass kernels), from side values made as r3df_side_x and r3df_side_values make them;
 * a span the band walker gives r3df_draw_span goes there, and a line whose sides cross is the reference walk's (as in
 * the band walker). Only a vertex outside 0..511 (or a wireframe) leaves a polygon to the band walker.
 *
 * The side values, each exactly the reference's integer on every line:
 *   X of a Y-major side: (a.x << 6) + floor(D k / K), or (a.x << 6) - 1 - floor(D k / K) (a.x > b.x), >> 6
 *         (r3d6's proof: the floor stepped with its remainder; one carry a line).
 *   X of an X-major side: interpolateLinear(a.x << 1, b.x << 1, a.y, line, b.y) at the line and the next one. It is
 *         (a.x << 1) + floor(D k / K) for a.x < b.x and (b.x << 1) + floor(D (K - k) / K) = (a.x << 1) - ceil(D k / K)
 *         for a.x > b.x (floor(D - x) = D - ceil(x)), for k = 0 .. K: the value at k = K is b.x << 1, which is the
 *         clamp interpolateLinear applies at line + 1 == b.y. Both are r3d6's stepped floor (the ceiling from
 *         r = K - 1). The value at the line is the last line's value at line + 1: one step a line. D K < 2^20.
 *   Attributes of a Y-major side (xe = the line, k = line - a.y): Z, and S, T and the colours of a linear edge, are
 *         interpolateLinear of the vertex values: v1 + floor(D k / K) or v1 - ceil(D k / K), stepped (u32 products
 *         below 2^32 checked; Z, where NooDS's product can wrap, is the per-line formula instead). The 9-bit factor of
 *         a perspective edge is r3d6's stepped quotient under r3df_factor_run's conditions, else the per-line
 *         formula (fdirect: the same udiv32, exact).
 *   Attributes of an X-major side (xe = the side's own bound: x1 on the left, x4 after its decrement on the right):
 *         the per-line formulas (fdirect, ilin_c), as r3df_side_values makes them: nothing is carried but the
 *         side's constants.
 *   W, S, T and the colours of a perspective side: v0 + ((dv * f) >> 9) from the line's factor (the formula). A
 *         side on which nothing varies keeps its constants (the formula gives them for any factor).
 * Everything a line does after its side values is r3df_band_poly's code with the arrays replaced by these values. */

/* side flags: X-major, X-major from right to left, Z stepped, Z per line, the factor stepped, the factor per line
 * (neither: nothing varies), not the assembler's (a linear edge, or a per-line factor outside its conditions) */
enum { W3S_XMAJ = 1, W3S_NEG = 2, W3S_ZSTEP = 4, W3S_ZLINE = 8, W3S_FSTEP = 16, W3S_FLINE = 32, W3S_NOASM = 64 };
enum { W3M_CONST = 0, W3M_LIN = 1, W3M_LINX = 2, W3M_FSTEP = 3, W3M_FLINE = 4, W3_D1 = 128 /* (a unit of a side's delta) */ };
typedef struct w3side {
    /* (what r3df_w3_lines_arm reads: offsets in the static assert below) */
    w2step x;                    /* Y-major: (a.x << 6) - (a.x > b.x) stepped; X-major: (a.x << 1) at the next line */
    int32_t xp;                  /* X-major: the value at the line */
    uint32_t fl;                 /* W3S_* */
    int32_t q, r, den, m, dd, A9;                           /* the factor (W3S_FSTEP) */
    int32_t w0, dw, s0, ds, t0, dt, r0, dr, g0, dg, b0, db; /* the values from the factor (deltas in W3_D1); w0, s0, t0 constants */
    uint32_t xe1, xe2, bh, wa;   /* the per-line factor (W3S_FLINE): bh = w1 >> 1 */
    int32_t hideL, hideR;
    /* (the C body's) */
    int32_t mode;                /* W3M_* */
    uint32_t w1;
    w2step z;                    /* Z (W3S_ZSTEP) */
    w2step lv[5];                /* a linear Y-major side's S, T and colours (W3M_LIN) */
    rcp ra;
    const r3d_vertex *a, *b, *p0, *p1;
} w3side;
/* a polygon-band's walk (the assembler's argument) */
typedef struct w3a {
    w3side S[2];
    r3df_kspan *k;
    int32_t l, le;               /* the next line, the end of the segment */
    uint32_t attrI;              /* the interior attribute word */
    int32_t top, botm1;          /* the polygon's first and last lines: all edge */
    uint32_t pf;                 /* W3P_* */
    lnrange *lnbase;             /* lnR */
    int32_t *dprow;              /* RINGL(l).dep */
    uint8_t *stbase;             /* stR[0] */
    int32_t lb;                  /* the end of the polygon-band: the sides are not stepped to it */
    uint32_t flags;              /* kflagsP | R3DF_KF_NOEND */
    r3df_kernel_fn kernP;
    uint8_t *stclr;              /* stClear */
    const intptr_t *coline;      /* coLine: the colour word's offset from the depth word per line (rfin) */
} w3a;
/* the polygon (and the segment's hidden edges): textured, Gouraud, a shadow mask (the stencil group rule), the
 * span clipped to the hidden edges (no edge marking, not all-translucent), the left / right edge pixel hidden,
 * translucent and not all-translucent (a clipped span is r3df_draw_span's); a shadow, edge marking; (1 << 17: R3DF_CUT_WPASS, 1 << 22: R3DF_CUT_SOLID, 1 << 21: R3DF_CUT_FAR, 1 << 23: R3DF_CUT_LAZY) */
enum { W3P_TEX = 1, W3P_GOUR = 2, W3P_MASK = 4, W3P_ST = 8, W3P_TRANSNC = 16, W3P_HR = 32, W3P_HL = 64, W3P_EDGE = 128, W3P_CLIP = 1 << 16 };
#if W2_ASM
_Static_assert(sizeof(w3side) == 304 && offsetof(w3side, xp) == 24 && offsetof(w3side, fl) == 28 && offsetof(w3side, q) == 32 &&
    offsetof(w3side, w0) == 56 && offsetof(w3side, xe1) == 104 && offsetof(w3side, wa) == 116 &&
    offsetof(w3a, k) == 608 && offsetof(w3a, l) == 612 && offsetof(w3a, le) == 616 && offsetof(w3a, attrI) == 620 &&
    offsetof(w3a, top) == 624 && offsetof(w3a, botm1) == 628 && offsetof(w3a, pf) == 632 && offsetof(w3a, lnbase) == 636 &&
    offsetof(w3a, dprow) == 640 && offsetof(w3a, stbase) == 644 && offsetof(w3a, lb) == 648 && offsetof(w3a, flags) == 652 &&
    offsetof(w3a, kernP) == 656 && offsetof(w3a, stclr) == 660 && offsetof(w3a, coline) == 664 &&
    offsetof(r3df_kspan, S) == 0 && offsetof(r3df_kspan, dS) == 8 && offsetof(r3df_kspan, D) == 16 && offsetof(r3df_kspan, R) == 24 &&
    offsetof(r3df_kspan, dR) == 36 && offsetof(r3df_kspan, q) == 48 && offsetof(r3df_kspan, n) == 72 && offsetof(r3df_kspan, dp) == 76 &&
    offsetof(r3df_kspan, attr) == 140 && offsetof(r3df_kspan, e1) == 152 && offsetof(r3df_kspan, flags) == 172 &&
    offsetof(r3df_kspan, co) == 188 && offsetof(r3df_kspan, over) == 192 && sizeof(lnrange) == 4 && !offsetof(lnrange, b1) && offsetof(lnrange, a) == 1 && offsetof(lnrange, lo) == 2 && offsetof(lnrange, hi1) == 3,
    "r3df_w3_lines_arm's offsets (r3df_w3_arm.S)");
int r3df_w3_lines_arm(w3a *c);
#endif

/* w3_run's instances (`how`, a constant in each): W3H_TEST compares every line with the per-line walk (nothing
 * drawn); W3H_ASM the assembler's line loop (W-buffered polygons); W3H_CAP the tests' recording (the kernel calls
 * through r3df_band_consts' recording kernels, walkCap set by the caller; r3df_draw_span's spans recorded). The
 * frame's instances (0, W3H_ASM) hold nothing of the tests: the calculator build has only W3H_ASM's (W3_C) */
enum { W3H_TEST = 1, W3H_ASM = 2, W3H_CAP = 4 };
#if defined(_TINSPIRE) || defined(NDS_TNS_PARITY)
#define W3_C 0
#else
#define W3_C 1
#endif
#if W3_C
static long w3AsmMade; /* (tests: the lines the assembler made; not in the calculator build) */
#endif
/* the side a -> b (Y order, a.y < b.y) at `line`: 0 when it is not this walker's (a coordinate outside 0..511, or
 * an X-major side with the switch off). zok: 0 in the W-buffered polygons' instance (r3df_w3_side_make_w: no Z) */
R3DF_INLINE int w3_side_body(w3side *S, const r3d_vertex *a, const r3d_vertex *b, const r3df_poly *P, int line, int right,
    int vadj, int tex, int gour, const int zok) {
    if (((uint32_t)a->y | (uint32_t)b->y | (uint32_t)a->x | (uint32_t)b->x) > 511u) return 0;
    const r3d_poly *p = P->p;
    S->a = a; S->b = b;
    const int32_t dy = b->y - a->y, dx = b->x - a->x;
    if ((r3df_walk2 & R3DF_W3_NOXMAJ) && abs(dx) > dy) return 0;
    const uint32_t ky = (uint32_t)(line - a->y);
    const r3d_vertex *p0, *p1;
    int xattr;
    if (!dy) {
        /* horizontal (a polygon of no height, its one line): X from min(a.x, b.x) to max(a.x, b.x) (r3df_side_x),
         * written as an X-major side's two values that do not move; X-attribute unless a.x == b.x */
        p0 = dx < 0 ? b : a; p1 = dx < 0 ? a : b;
        S->x.v = 2 * p1->x - 1; S->x.r = -1; S->x.R = 0; S->x.K = 0; S->x.d0 = S->x.d1 = 0;
        S->xp = 2 * p0->x - 1;
        S->fl = W3S_XMAJ;
        xattr = dx != 0;
        if (xattr) { S->xe1 = (uint32_t)p0->x; S->xe2 = (uint32_t)p1->x; }
        else { S->xe1 = S->xe2 = (uint32_t)p0->y; }
        S->hideL = S->hideR = 0;
    }
    else if (abs(dx) > dy) {
        const rcp ry = rcp_make((uint32_t)dy);
        /* X-major: interpolateLinear of x << 1 at the line (xp) and at the next one (x) */
        r3df_w2_step_init(&S->x, (uint32_t)a->x << 1, (uint32_t)abs(dx) << 1, dx < 0 ? 2 : 0, (uint32_t)dy, ky, ry);
        S->xp = S->x.v;
        W2_STEP(S->x);
        S->fl = W3S_XMAJ | (dx < 0 ? W3S_NEG : 0);
        p0 = dx < 0 ? b : a; p1 = dx < 0 ? a : b;
        xattr = 1;
        S->xe1 = (uint32_t)p0->x; S->xe2 = (uint32_t)p1->x;
        S->hideL = p0->y < p1->y; S->hideR = p0->y > p1->y;
    } else {
        r3df_w2_step_init(&S->x, ((uint32_t)a->x << 6) - (uint32_t)(dx < 0), (uint32_t)abs(dx) << 6, dx < 0,
            (uint32_t)dy, ky, rcp_make((uint32_t)dy));
        if (right && !dx && vadj && a->x > 0) S->x.v -= 64; /* the vertical right edge rule (r3df_side_x) */
        S->fl = 0;
        p0 = a; p1 = b;
        xattr = 0;
        S->xe1 = (uint32_t)a->y; S->xe2 = (uint32_t)b->y;
        S->hideL = 0; S->hideR = a->x != b->x;
    }
    S->p0 = p0; S->p1 = p1;
    const uint32_t K = S->xe2 - S->xe1, k = (uint32_t)line - S->xe1; /* (k only for Y-major sides: xe = the line) */
    S->ra = rcp_make(K);
    if (zok && !p->wBuffer) {
        const uint32_t z1 = (uint32_t)p0->z, z2 = (uint32_t)p1->z, D = z1 <= z2 ? z2 - z1 : z1 - z2;
        if (!xattr && !(((uint64_t)D * K) >> 32)) {
            S->fl |= W3S_ZSTEP; r3df_w2_step_init(&S->z, z1, D, z1 <= z2 ? 0 : 2, K, k, S->ra);
        }
        else S->fl |= W3S_ZLINE;
    }
    uint32_t w0, w1;
    if (p->wShift >= 0) { w0 = (uint32_t)p0->w >> p->wShift; w1 = (uint32_t)p1->w >> p->wShift; }
    else { w0 = (uint32_t)p0->w << -p->wShift; w1 = (uint32_t)p1->w << -p->wShift; }
    S->w0 = (int32_t)w0; S->w1 = w1; S->bh = w1 >> 1;
    S->wa = (w0 >> 1) + ((w0 & 1) && !(w1 & 1));
    const int32_t ca = (int32_t)p0->color, cb = (int32_t)p1->color;
    S->s0 = p0->s; S->t0 = p0->t;
    S->r0 = (ca & 0x3F) << 3; S->g0 = ((ca >> 6) & 0x3F) << 3; S->b0 = ((ca >> 12) & 0x3F) << 3;
    if (!K) {
        /* a point (a horizontal side with a.x == b.x): every value is p0's (xe <= xe1 in every formula) */
        S->dw = S->ds = S->dt = S->dr = S->dg = S->db = 0;
        S->mode = W3M_CONST;
        return 1;
    }
    if (w0 == w1 && !(w0 & 0xFE)) {
        /* a linear edge: W constant, S, T and the colours interpolateLinear (S and T through + 0xFFFF: the same as
         * v1 + floor or v1 - ceil of the signed difference) */
        S->dw = 0;
        S->fl |= W3S_NOASM;
        if (xattr) { S->mode = W3M_LINX; return 1; }
        S->mode = W3M_LIN;
        const int32_t v1[5] = { p0->s, p0->t, S->r0, S->g0, S->b0 },
            v2[5] = { p1->s, p1->t, (cb & 0x3F) << 3, ((cb >> 6) & 0x3F) << 3, ((cb >> 12) & 0x3F) << 3 };
        for (int i = tex ? 0 : 2, e = gour ? 5 : 2; i < e; i++)
            r3df_w2_step_init(&S->lv[i], (uint32_t)v1[i], (uint32_t)abs(v2[i] - v1[i]), v2[i] >= v1[i] ? 0 : 2, K, k,
                S->ra);
        return 1;
    }
    S->dw = (int32_t)(w1 - w0) * W3_D1; /* (the deltas << 7: r3df_w3_lines_arm's SMLAWB) */
    S->ds = tex ? (p1->s - p0->s) * W3_D1 : 0; S->dt = tex ? (p1->t - p0->t) * W3_D1 : 0;
    S->dr = gour ? (((cb & 0x3F) - (ca & 0x3F)) * (8 * W3_D1)) : 0;
    S->dg = gour ? ((((cb >> 6) & 0x3F) - ((ca >> 6) & 0x3F)) * (8 * W3_D1)) : 0;
    S->db = gour ? ((((cb >> 12) & 0x3F) - ((ca >> 12) & 0x3F)) * (8 * W3_D1)) : 0;
    if (!S->dw && !S->ds && !S->dt && !S->dr && !S->dg && !S->db) { S->mode = W3M_CONST; return 1; }
    const uint32_t A = w0 >> 1, B = w1 >> 1, wa = S->wa;
    if (xattr || !((int32_t)S->xe1 >= 0 && K < 512 && A * K < (1u << 21) && B < (1u << 16) && wa < (1u << 16) &&
                   A != 0 && !(B == 0 && wa == 0))) {
        /* the per-line formula; the assembler's where its numerator stays below 2^23 (no shift) and its denominator
         * is not 0 between the ends */
        S->mode = W3M_FLINE;
        S->fl |= W3S_FLINE | ((uint64_t)A * (K - 1) >= (1u << 23) || (B == 0 && wa == 0) ? W3S_NOASM : 0);
        return 1;
    }
    /* r3d6's stepped factor (r3df_factor_run's conditions) */
    S->mode = W3M_FSTEP;
    S->fl |= W3S_FSTEP;
    S->dd = (int32_t)wa - (int32_t)B; S->A9 = (int32_t)(A << 9);
    S->m = (int32_t)(rcp32[K] >> 23);
    if (!k) { S->q = 0; S->r = 0; S->den = (int32_t)(B * K); }
    else {
        const uint32_t den = B * (K - k) + wa * k, num = (A << 9) * k, q = r3df_udiv(num, den);
        S->q = (int32_t)q; S->r = (int32_t)(num - q * den); S->den = (int32_t)den;
    }
    return 1;
}

#if W3_C
static __attribute__((noinline)) int r3df_w3_side_make(w3side *S, const r3d_vertex *a, const r3d_vertex *b, const r3df_poly *P,
    int line, int right, int vadj, int tex, int gour) {
    return w3_side_body(S, a, b, P, line, right, vadj, tex, gour, 1);
}
#endif
/* (the assembler's instance: W-buffered polygons only) */
static __attribute__((noinline)) int r3df_w3_side_make_w(w3side *S, const r3d_vertex *a, const r3d_vertex *b, const r3df_poly *P,
    int line, int right, int vadj, int tex, int gour) {
    return w3_side_body(S, a, b, P, line, right, vadj, tex, gour, 0);
}

/* the side to the next line */
R3DF_INLINE void w3_side_step(w3side *S, int tex, int gour) {
    if (S->fl & W3S_XMAJ) S->xp = S->x.v;
    W2_STEP(S->x);
    if (S->fl & W3S_ZSTEP) W2_STEP(S->z);
    if (S->mode == W3M_FSTEP) {
        int32_t q = S->q, m = S->m, den = S->den + S->dd, r = S->r + S->A9 - q * S->dd;
        q += m; r -= m * den;
        if (r >= den) { do { q++; m++; r -= den; } while (r >= den); }
        else if (r < 0) { do { q--; m--; r += den; } while (r < 0); }
        S->q = q; S->m = m; S->den = den; S->r = r;
    }
    else if (S->mode == W3M_LIN) {
        for (int i = tex ? 0 : 2, e = gour ? 5 : 2; i < e; i++) W2_STEP(S->lv[i]);
    }
}

/* (the assembler's instance: the sides stepped after a line the C body made) */
static __attribute__((noinline)) void r3df_w3_side_step_c(w3side *S, int tex, int gour) {
    w3_side_step(&S[0], tex, gour);
    w3_side_step(&S[1], tex, gour);
}

/* the side's X bounds at the line (r3df_side_x: lo, hi) */
R3DF_INLINE void w3_side_x(const w3side *S, uint32_t *lo, uint32_t *hi) {
    if (!(S->fl & W3S_XMAJ)) { *lo = *hi = (uint32_t)S->x.v >> 6; return; }
    const uint32_t c = ((uint32_t)S->xp + 1) >> 1, n = ((uint32_t)S->x.v + 1) >> 1;
    if (S->fl & W3S_NEG) { *lo = n; *hi = c; } else { *lo = c; *hi = n; }
}

/* drawPolygon's 9-bit edge factor at xe (fdirect, with the exact udiv32) */
R3DF_INLINE int32_t w3_fdirect(const w3side *S, uint32_t xe) {
    const uint32_t xe1 = S->xe1, xe2 = S->xe2;
    if (xe <= xe1) return 0;
    if (xe >= xe2) return 512;
    const uint32_t w0 = (uint32_t)S->w0;
    uint32_t num = (w0 >> 1) * (xe - xe1);
    uint32_t den = (S->w1 >> 1) * (xe2 - xe) + S->wa * (xe - xe1);
    while (num >= (1u << 23)) { num >>= 1; den >>= 1; }
    const uint32_t q = r3df_udiv(num << 9, den);
    return (int32_t)(q > 512 ? 512 : q);
}

/* the side's edge values at xe (r3df_side_values for one line): v[0..6] = W, S, T, R, G, B, Z */
R3DF_INLINE void w3_side_vals(const w3side *S, uint32_t xe, int tex, int gour, int zbuf, int32_t *v) {
    if (zbuf) {
        if (S->fl & W3S_ZSTEP) v[6] = S->z.v;
        else v[6] = (int32_t)ilin_c((uint32_t)S->p0->z, (uint32_t)S->p1->z, S->xe1, xe, S->xe2, S->ra);
    }
    switch (S->mode) {
    case W3M_CONST:
        v[0] = S->w0; v[1] = S->s0; v[2] = S->t0; v[3] = S->r0; v[4] = S->g0; v[5] = S->b0;
        return;
    case W3M_LIN:
        v[0] = S->w0;
        for (int i = tex ? 0 : 2, e = gour ? 5 : 2; i < e; i++) v[1 + i] = S->lv[i].v;
        return;
    case W3M_LINX: {
        /* S and T through + 0xFFFF (equal ends: the value itself), the colours << 3: one interpolateLinear each */
        const r3d_vertex *a = S->p0, *b = S->p1;
        const uint32_t ca = a->color, cb = b->color;
        uint32_t va[6], vb[6];
        va[1] = (uint32_t)(a->s + 0xFFFF); vb[1] = (uint32_t)(b->s + 0xFFFF);
        va[2] = (uint32_t)(a->t + 0xFFFF); vb[2] = (uint32_t)(b->t + 0xFFFF);
        va[3] = (ca & 0x3F) << 3; vb[3] = (cb & 0x3F) << 3;
        va[4] = ((ca >> 6) & 0x3F) << 3; vb[4] = ((cb >> 6) & 0x3F) << 3;
        va[5] = ((ca >> 12) & 0x3F) << 3; vb[5] = ((cb >> 12) & 0x3F) << 3;
        v[0] = S->w0;
        for (int i = tex ? 1 : 3, e = gour ? 6 : 3; i < e; i++)
            v[i] = (int32_t)(va[i] == vb[i] ? va[i] : ilin_c(va[i], vb[i], S->xe1, xe, S->xe2, S->ra)) - (i < 3 ? 0xFFFF : 0);
        return;
    }
    default: {
        const int32_t f = S->mode == W3M_FSTEP ? S->q : w3_fdirect(S, xe);
        v[0] = S->w0 + ((S->dw / W3_D1 * f) >> 9);
        v[1] = S->s0 + ((S->ds / W3_D1 * f) >> 9); v[2] = S->t0 + ((S->dt / W3_D1 * f) >> 9);
        v[3] = S->r0 + ((S->dr / W3_D1 * f) >> 9); v[4] = S->g0 + ((S->dg / W3_D1 * f) >> 9); v[5] = S->b0 + ((S->db / W3_D1 * f) >> 9);
        return;
    }
    }
}

#if R3DF_COUNTING
/* (PC counting builds: lines by what the walker did with them; the first four given back to the band walker, with the
 * lines to the band's end) */
static uint32_t w3Back[10];
static const char *const w3BackName[10] = { "wireframe", "unused", "unused", "side", "cross-refwalk", "drawspan",
    "unused", "noasm-segment-lines", "linear-span", "unused" };
#endif

/* (the assembler's polygons' C lines: W-buffered, one copy of the side values) */
static __attribute__((noinline)) void r3df_w3_side_vals_w(const w3side *S, uint32_t xe, int tex, int gour, int32_t *v) {
    w3_side_vals(S, xe, tex, gour, 0, v);
}

/* a polygon-band's constants for its lines */
typedef struct w3ctx {
    const r3df_poly *P;
    r3df_kspan *k;
    bandc bc;
    uint32_t d3, attrI, kflagsP;
    int tex, gour, trans, wbuf, edgeMark, top, botm1, stencilGroup, allTrans;
} w3ctx;

/* the sides cross on line l: drawPolygon swaps them and takes the edge values at the other bounds; the reference walk
 * makes the line's span (its stencil rule included), as the band walker does. Returns whether it is visible */
static __attribute__((noinline)) int r3df_w3_cross_span(const r3df_poly *P, int l, uint32_t d3, espan *e) {
    ewalk wr;
    r3df_walk_init(P, &wr);
    return r3df_walk_line(P, &wr, l, e, d3);
}

/* line l from the sides' state: r3df_band_poly's line body with its arrays replaced by the side values (a span it
 * gives r3df_draw_span, it gives r3df_draw_span here; a line whose sides cross is the reference walk's) */
R3DF_INLINE void w3_line(const w3ctx *c, w3side *S, int l, const int how) {
    const r3df_poly *P = c->P;
    r3df_kspan *k = c->k;
    /* (the assembler's instance: W-buffered polygons only, so no Z and no single-pass kernel: r3df_band_consts) */
    const int tex = c->tex, gour = c->gour, wbuf = (how & W3H_ASM) ? 1 : c->wbuf, top = c->top, botm1 = c->botm1;
    const uint32_t attrI = c->attrI, kflagsP = c->kflagsP;
    uint32_t x1, x2, x3, x4;
    w3_side_x(&S[0], &x1, &x2);
    w3_side_x(&S[1], &x3, &x4);
    if (x2 > x1) x2--;
    if (x4 > x3) x4--;
    if (x2 > x3) x2 = x3;
    if (x1 > x2) x2 = x1;
    if (x2 > x3) x3 = x2;
    if (x3 > x4) x3 = x4;
    if (x1 > x4) {
        if (how & W3H_TEST) return;
        R3DF_CNT(w3Back[4] += 1);
        espan e;
        if (r3df_w3_cross_span(P, l, c->d3, &e)) {
#if W3_C
            if (how & W3H_CAP) cap_span(P, l, &e); else
#endif
            r3df_draw_span(P, l, &e, c->d3, k);
        }
        return;
    }
    const int hideL = S[0].hideL, hideR = S[1].hideR;
    uint32_t x1e = x1, x4e = x4 + 1;
    if (!c->edgeMark) {
        if (hideL) x1e = x2 + 1;
        if (hideR) x4e = x3;
        if (!(hideL && hideR) && x4e <= x1e) x4e = x1e + 1;
    }
    const int vis = !(x1 >= x4 + 1 || x1 >= 256);
    int32_t vl[7] = { 0, 0, 0, 0, 0, 0, 0 }, vr[7] = { 0, 0, 0, 0, 0, 0, 0 };
    if (how & W3H_ASM) {
        r3df_w3_side_vals_w(&S[0], (S[0].fl & W3S_XMAJ) ? x1 : (uint32_t)l, tex, gour, vl);
        r3df_w3_side_vals_w(&S[1], (S[1].fl & W3S_XMAJ) ? x4 : (uint32_t)l, tex, gour, vr);
    } else {
        w3_side_vals(&S[0], (S[0].fl & W3S_XMAJ) ? x1 : (uint32_t)l, tex, gour, !wbuf, vl);
        w3_side_vals(&S[1], (S[1].fl & W3S_XMAJ) ? x4 : (uint32_t)l, tex, gour, !wbuf, vr);
    }
    /* the span as r3df_draw_span and the per-line walk take it */
#define W3_ESPAN(e) do { \
        e.x1 = (int)x1; e.x2 = (int)x2; e.x3 = (int)x3; e.x4 = (int)x4 + 1; e.x1e = (int)x1e; e.x4e = (int)x4e; \
        e.horizontal = l == top || l == botm1; \
        e.we[0] = vl[0]; e.we[1] = vr[0]; e.se[0] = vl[1]; e.se[1] = vr[1]; e.te[0] = vl[2]; e.te[1] = vr[2]; \
        e.re[0] = vl[3]; e.re[1] = vr[3]; e.ge[0] = vl[4]; e.ge[1] = vr[4]; e.be[0] = vl[5]; e.be[1] = vr[5]; \
        e.ze[0] = vl[6]; e.ze[1] = vr[6]; } while (0)
    if (how & W3H_TEST) {
        espan e;
        W3_ESPAN(e);
        w2_test_line(P, l, c->d3, &e, vis);
        return;
    }
    /* the stencil group rule runs on every line before anything is drawn (drawPolygon's order) */
    if (c->stencilGroup) { if (!stClear[l]) { memset(stR[RSLOT(l)], 0, 256); stClear[l] = 1; } }
    else stClear[l] = 0;
    R3DF_CNT(r3df_st.polyLines++);
    if (!vis) return;
    const uint32_t we0 = (uint32_t)vl[0], we1 = (uint32_t)vr[0];
    const uint32_t W = x4 + 1 - x1, mx = we0 > we1 ? we0 : we1;
    const int32_t w0s = (int32_t)we0, w1s = (int32_t)we1;
    const int wide = R3DF_WIDE(mx, W);
    int va = (int)x1, vb = x4 + 1 < 256 ? (int)x4 + 1 : 256;
    const int xend = vb;
    if (!c->edgeMark && !c->allTrans) { if ((int)x1e > va) va = (int)x1e; if ((int)x4e < vb) vb = (int)x4e; }
    const int lin = we0 == we1 && !(we0 & 0x7F);
    if (!(!c->trans || c->allTrans || (va == (int)x1 && vb == xend)) || (!lin && (!(w0s | w1s) || wide))) {
        /* a translucent span a hidden edge pixel clips, W 0 at both ends, or R3DF_WIDE: r3df_draw_span's */
        R3DF_CNT(w3Back[5] += 1);
        espan e;
        W3_ESPAN(e);
#if W3_C
        if (how & W3H_CAP) cap_span(P, l, &e); else
#endif
        r3df_draw_span(P, l, &e, c->d3, k);
        return;
    }
#undef W3_ESPAN
    R3DF_CNT(r3df_st.spans++);
    R3DF_CNT(r3df_st.classSpans[P->cls]++);
    if (vb <= va) return;
    R3DF_CNT(r3df_st.classPx[P->cls] += (uint32_t)(vb - va));
    R3DF_CNT(cntDrawn |= 1u << (l % BAND));
    if (va < lnR[l].lo) lnR[l].lo = (uint8_t)va;
    if (vb - 1 > lnR[l].hi1) lnR[l].hi1 = (uint8_t)(vb - 1);
    const int32_t k0 = va - (int)x1;
    const uint32_t kn = (uint32_t)(vb - va);
    uint32_t kattr, kattrI;
    int32_t e0, e1;
    if (l == top || l == botm1 || x3 <= x2 + 1) {
        kattr = attrI | R3DF_BIT(14);
        kattrI = kattr;
        e0 = 0; e1 = (int32_t)kn;
    } else {
        e0 = (int32_t)x2 + 1 - va; e1 = (int32_t)x3 - va;
        if (e0 <= 0 && e1 >= (int32_t)kn) {
            kattr = attrI; kattrI = attrI;
            e0 = 0; e1 = (int32_t)kn;
        } else {
            kattr = attrI | R3DF_BIT(14); kattrI = attrI;
        }
    }
    const int slot = (int)RSLOT(l);
    if (!lin) {
        uint32_t D, dD;
        if (wbuf) { D = we0 << 8; dD = we1 - we0; }
        else {
            const int32_t dzv = (int32_t)((uint32_t)vr[6] - (uint32_t)vl[6]);
            if (!dzv) { D = (uint32_t)vl[6] << 8; dD = 0; }
            else {
                const int32_t dZ = ceil_step(dzv, rcp_make(W), 8);
                D = ((uint32_t)vl[6] << 8) + (uint32_t)dZ * (uint32_t)k0; dD = (uint32_t)dZ;
            }
        }
        int32_t q = 0, r = 0, den, cc, dden = w0s - w1s;
        if (!dden) {
            den = (int32_t)W;
            cc = 256;
            if (k0) {
                const uint32_t num = (uint32_t)k0 << 8;
                q = (int32_t)r3df_udiv(num, W);
                r = (int32_t)num - q * den;
            }
            if (!(how & W3H_ASM) && c->bc.direct && !dD && vl[2] == vr[2] && e0 <= e1) {
                const int32_t s0 = vl[1], s1 = vr[1];
                k->S = (int32_t)((uint32_t)s0 << 12); k->dS = (int32_t)((uint32_t)(s1 - s0) << 4); k->T = (int32_t)((uint32_t)vl[2] << 12);
                k->e0 = e0; k->e1 = e1; k->n = kn;
                k->dp = RINGL(slot).dep + va; k->co = coLine[l];
                k->D = D;
                k->q = q; k->r = r; k->den = den;
                k->flags = kflagsP | R3DF_KF_NOEND;
                k->attrI = kattrI; k->attr = kattr;
#if defined(__arm__)
                const int32_t stepQ = W <= 256 ? r3df_eqw_q[W] : 0;
                const int32_t stepR = W <= 256 ? r3df_eqw_r[W] : 256;
#else
                const int32_t stepQ = W <= 256 ? (int32_t)(256u / W) : 0;
                const int32_t stepR = W <= 256 ? (int32_t)(256u % W) : 256;
#endif
                c->bc.direct(k, stepQ, stepR);
                return;
            }
        } else {
            den = (int32_t)((uint32_t)w1s * W);
            if (k0) {
                const uint32_t a = (uint32_t)w0s * (uint32_t)k0;
                den = (int32_t)((uint32_t)w1s * (uint32_t)(W - (uint32_t)k0) + a);
                q = (int32_t)r3df_udiv(a << 8, (uint32_t)den); r = (int32_t)((a << 8) - (uint32_t)q * (uint32_t)den);
            }
            cc = (w0s << 8) - q * dden;
        }
        const int32_t m = W < 2 ? 0 : (int32_t)((W <= 512 ? rcp32[W] : r3df_udiv(0xFFFFFFFFu, W)) >> 24);
        if (tex) {
            k->S = (int32_t)((uint32_t)vl[1] << 12); k->dS = (int32_t)((uint32_t)(vr[1] - vl[1]) << 4);
            k->T = (int32_t)((uint32_t)vl[2] << 12); k->dT = (int32_t)((uint32_t)(vr[2] - vl[2]) << 4);
        }
        if (gour) {
            k->R = (int32_t)((uint32_t)vl[3] << 12); k->dR = (int32_t)((uint32_t)(vr[3] - vl[3]) << 4);
            k->G = (int32_t)((uint32_t)vl[4] << 12); k->dG = (int32_t)((uint32_t)(vr[4] - vl[4]) << 4);
            k->B = (int32_t)((uint32_t)vl[5] << 12); k->dB = (int32_t)((uint32_t)(vr[5] - vl[5]) << 4);
        }
        k->e0 = e0; k->e1 = e1; k->n = kn;
        k->dp = RINGL(slot).dep + va; k->st = stR[slot] + va; k->co = coLine[l];
        k->D = D; k->dD = dD;
        k->q = q; k->r = r; k->den = den; k->dden = dden; k->m = m;
        k->c = cc;
        k->flags = kflagsP | R3DF_KF_NOEND;
        k->onlyTrans = 0; k->attrI = kattrI; k->attr = kattr;
        OCC_CALL(c->bc.kernP(k), P, k, l, !dD);
    } else {
        R3DF_CNT(w3Back[8] += 1);
        const rcp rw = rcp_make(W);
        if (wbuf) { k->D = we0 << 8; k->dD = 0; }
        else {
            const int32_t dzv = (int32_t)((uint32_t)vr[6] - (uint32_t)vl[6]);
            if (!dzv) { k->D = (uint32_t)vl[6] << 8; k->dD = 0; }
            else {
                const int32_t dZ = ceil_step(dzv, rw, 8);
                k->D = ((uint32_t)vl[6] << 8) + (uint32_t)dZ * (uint32_t)k0; k->dD = (uint32_t)dZ;
            }
        }
        /* (S, T, R, G, B: the steps by one ceil_step in a loop; 0 where the polygon has none) */
        int32_t d[6] = { 0, 0, 0, 0, 0, 0 }, v0[6] = { 0, 0, 0, 0, 0, 0 };
        for (int i = tex ? 1 : 3, e = gour ? 6 : 3; i < e; i++) { d[i] = ceil_step(vr[i] - vl[i], rw, 12); v0[i] = (int32_t)(((uint32_t)vl[i] << 12) + (uint32_t)d[i] * (uint32_t)k0); }
        k->S = v0[1]; k->dS = d[1]; k->T = v0[2]; k->dT = d[2];
        k->R = v0[3]; k->dR = d[3]; k->G = v0[4]; k->dG = d[4]; k->B = v0[5]; k->dB = d[5];
        k->e0 = e0; k->e1 = e1; k->n = kn;
        k->dp = RINGL(slot).dep + va; k->st = stR[slot] + va; k->co = coLine[l];
        k->flags = (kflagsP & ~R3DF_KF_PERSP) | R3DF_KF_NOEND;
        k->onlyTrans = 0; k->attrI = kattrI; k->attr = kattr;
        OCC_CALL(c->bc.kernL(k), P, k, l, !k->dD);
    }
}

#if W2_ASM
/* (the assembler's polygons: a line it does not make, by the C body; and the tests' recording instance) */
static R3DF_PALEXTX void r3df_w3_line_c(const w3ctx *c, w3side *S, int l) { w3_line(c, S, l, W3H_ASM); }
#if W3_C
static __attribute__((noinline)) void r3df_w3_line_c_cap(const w3ctx *c, w3side *S, int l) { w3_line(c, S, l, W3H_ASM | W3H_CAP); }
#endif
#endif

/* the polygon's lines [la, lb) of a band; returns the first line it did not make (lb: all made; la: a wireframe;
 * between: a side outside 0..511, or an X-major one with the switch off). how (W3H_*): 0 draw, W3H_TEST compare
 * every line with the per-line walk (tests), W3H_ASM draw with the assembler's line loop (W-buffered polygons; a
 * segment with a side it does not take, and a line it does not make, by the C body); W3H_CAP record (tests) */
#if W3_C
#define W3_SIDE_MAKE r3df_w3_side_make
#else
#define W3_SIDE_MAKE r3df_w3_side_make_w /* (not called: the calculator has the W3H_ASM instance only) */
#endif
R3DF_INLINE int w3_run(const r3df_poly *P, int la, const int lb, uint32_t d3, r3df_kspan *k, const int how) {
    const r3d_poly *polygon = P->p;
    const int test = (how & W3H_TEST) != 0;
    if (polygon->alpha == 0) { R3DF_CNT(w3Back[0] += test ? 0u : (uint32_t)(lb - la)); return la; } /* wireframes */
    const r3d_vertex *vt = P->ctx->verts + polygon->vertices;
    const int size = polygon->size;
    const int cx = polygon->crossed;
#define W3_VT(i) (&vt[(i) ^ (((i) >> 1) & cx)])
    int start = 0;
    for (int i = 1; i < size; i++) if (W3_VT(start)->y > W3_VT(i)->y) start = i;
    int v0 = start, v1 = start + 1 == size ? 0 : start + 1, v2 = start, v3 = start == 0 ? size - 1 : start - 1;
    int fdone = 0, bdone = 0;
    w3ctx c;
    c.P = P; c.k = k; c.d3 = d3;
    r3df_band_consts(P, k, &c.bc);
    c.tex = (P->kflags & R3DF_KF_ANYTEX) != 0; c.gour = !P->flat; c.trans = P->trans; c.wbuf = polygon->wBuffer;
    c.edgeMark = (d3 & R3DF_BIT(5)) != 0; c.top = P->top; c.botm1 = P->bot - 1;
    c.stencilGroup = polygon->mode == 3 && polygon->id == 0;
    c.allTrans = c.stencilGroup || (c.trans && polygon->alpha < 31 && (d3 & R3DF_BIT(3)));
    c.attrI = ((uint32_t)polygon->fog << 13) | polygon->id;
    c.kflagsP = c.bc.kflagsP;
    const int tex = c.tex, gour = c.gour;
    if (polygon->mode == 3 && !test) for (int l = la; l < lb; l++) stDirty[RSLOT(l)] = 1; /* shadows write the stencil */
    w3a A;
    w3side *const S = A.S;
    S[0].a = S[0].b = S[1].a = S[1].b = 0;
#if W2_ASM
    /* the assembler's lines: a W-buffered polygon (r3df_w3_band_arm is called for no other) */
    const uint32_t pf = (tex ? W3P_TEX : 0) | (gour ? W3P_GOUR : 0) | (c.stencilGroup ? W3P_MASK : 0) |
        (!c.edgeMark && !c.allTrans ? W3P_CLIP : 0) | (c.trans && !c.allTrans ? W3P_TRANSNC : 0) | (uint32_t)c.edgeMark << 7 | ((polygon->mode + 1u) & 4u) << 1 | (r3df_cuts & (R3DF_CUT_WPASS | R3DF_CUT_SOLID | R3DF_CUT_FAR | R3DF_CUT_LAZY)) << 16;
    if (how & W3H_ASM) {
        A.k = k; A.top = c.top; A.botm1 = c.botm1; A.attrI = c.attrI; A.lnbase = lnR; A.stbase = stR[0]; A.lb = lb;
        A.flags = c.kflagsP | R3DF_KF_NOEND; A.kernP = c.bc.kernP; A.stclr = stClear; A.coline = coLine;
    }
#endif
    for (int l = la; l < lb; ) {
        /* drawPolygon's vertex walk (r3df_vwalk): a chain that comes round to the top vertex (a polygon of no height)
         * stays at its first side */
        while (!fdone && W3_VT(v1)->y <= l) { v0 = v1; v1 = v1 + 1 == size ? 0 : v1 + 1; if (v0 == start) fdone = 1; }
        while (!bdone && W3_VT(v3)->y <= l) { v2 = v3; v3 = v3 == 0 ? size - 1 : v3 - 1; if (v2 == start) bdone = 1; }
        const int n1 = fdone ? lb : W3_VT(v1)->y, n3 = bdone ? lb : W3_VT(v3)->y;
        const r3d_vertex *aL = W3_VT(v0), *bL = W3_VT(v1), *aR = W3_VT(v2), *bR = W3_VT(v3);
        if (polygon->clockwise) { const r3d_vertex *t = aL; aL = aR; aR = t; t = bL; bL = bR; bR = t; }
        if (aL->y > bL->y) { const r3d_vertex *t = aL; aL = bL; bL = t; }
        if (aR->y > bR->y) { const r3d_vertex *t = aR; aR = bR; bR = t; }
        int le = n1 < n3 ? n1 : n3;
        if (le > lb) le = lb;
        const int chgL = S[0].a != aL || S[0].b != bL, chgR = S[1].a != aR || S[1].b != bR || (chgL && aR->x == bR->x);
        if (chgL && !((how & W3H_ASM) ? r3df_w3_side_make_w(&S[0], aL, bL, P, l, 0, 0, tex, gour) : W3_SIDE_MAKE(&S[0], aL, bL, P, l, 0, 0, tex, gour))) { R3DF_CNT(w3Back[3] += test ? 0u : (uint32_t)(lb - l)); return l; }
        if (chgR && !((how & W3H_ASM) ? r3df_w3_side_make_w(&S[1], aR, bR, P, l, 1, aL->x != bL->x || aL->x != aR->x, tex, gour) :
                      W3_SIDE_MAKE(&S[1], aR, bR, P, l, 1, aL->x != bL->x || aL->x != aR->x, tex, gour))) { R3DF_CNT(w3Back[3] += test ? 0u : (uint32_t)(lb - l)); return l; }
        R3DF_CNT(w3Back[7] += c.wbuf && !test && ((S[0].fl | S[1].fl) & W3S_NOASM) ? (uint32_t)(le - l) : 0u);
#if W2_ASM
        const int asmOK = (how & W3H_ASM) && !((S[0].fl | S[1].fl) & W3S_NOASM);
        if (asmOK) A.pf = pf | (!c.edgeMark && S[0].hideL ? W3P_HL : 0) | (!c.edgeMark && S[1].hideR ? W3P_HR : 0);
#endif
        for (;;) {
#if W2_ASM
            if (asmOK) {
                A.l = l; A.le = le; A.dprow = RINGL(l).dep;
                l = r3df_w3_lines_arm(&A);
#if W3_C
                if (how & W3H_CAP) w3AsmMade += l - A.l;
#endif
                if (l >= le) break;
                /* a line it does not make */
#if W3_C
                if (how & W3H_CAP) r3df_w3_line_c_cap(&c, S, l); else
#endif
                r3df_w3_line_c(&c, S, l);
            }
#if W3_C
            else if (how == (W3H_ASM | W3H_CAP)) r3df_w3_line_c_cap(&c, S, l);
#endif
            else if (how & W3H_ASM) r3df_w3_line_c(&c, S, l);
            else
#endif
            w3_line(&c, S, l, how);
            l++;
            if (l >= lb) return lb;
            if (how & W3H_ASM) r3df_w3_side_step_c(S, tex, gour);
            else { w3_side_step(&S[0], tex, gour); w3_side_step(&S[1], tex, gour); }
            if (l >= le) break;
        }
    }
#undef W3_VT
    return lb;
}

/* the frame's instances: the C body (PC and qemu builds; the calculator runs the assembler's) and the assembler's */
#if W3_C
static __attribute__((noinline)) int r3df_w3_band(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) {
    return w3_run(P, la, lb, d3, k, 0);
}
#endif
#if W2_ASM
static __attribute__((noinline)) int r3df_w3_band_arm(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) {
    return w3_run(P, la, lb, d3, k, W3H_ASM);
}
#endif
/* the tests' instances (tests/suites/r3df through r3df_test_walk3; none in the calculator build) */
#if W3_C
static __attribute__((noinline)) int r3df_w3_band_test(const r3df_poly *P, int la, int lb, uint32_t d3) {
    return w3_run(P, la, lb, d3, 0, W3H_TEST);
}
static __attribute__((noinline)) int r3df_w3_band_cap(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) {
    return w3_run(P, la, lb, d3, k, W3H_CAP);
}
#if W2_ASM
static __attribute__((noinline)) int r3df_w3_band_arm_cap(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) {
    return w3_run(P, la, lb, d3, k, W3H_ASM | W3H_CAP);
}
#endif
#endif
