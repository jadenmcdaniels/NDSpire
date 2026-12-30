/* r3df_band_poly's body, included twice by r3df_raster.c (so no include guard): one polygon over lines [la, lb) of
 * a band. BP_NAME names the function; BP_TEST is 1 in the unit tests' instance (walkCap: the kernel calls recorded,
 * the single-pass kernels' too) and 0 in the frame's, which calls the kernels by name. Both keep 73df0bd's check of
 * walkTest (each line compared with the per-line walk instead of drawn; set only around r3df_band_poly_test's calls):
 * without it GCC allocates the frame's line loop worse (MKDS +54K instructions a frame, NSMB +6.7K).
 *
 * rfin: one body as plain source for both instances, not an always_inline function with a constant argument: for
 * the same statements GCC 14 -O3 allocates the inlined form's line loop worse (MKDS +60K instructions a frame, NSMB
 * +5K); the hook and the kernel pointers in the frame's function had cost NSMB 6% and MKDS 4% of its instructions
 * (DEVNOTES "The band walker without its test hooks"). Measure the frame's instance after any edit here. */
static __attribute__((noinline)) void BP_NAME(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *ks) {
    const r3d_poly *polygon = P->p;
    ewalk w;
    r3df_walk_init(P, &w);
    eside *E = w.E; /* E[0], E[1]: the current pair; .a == 0: not made */
    E[0].a = E[1].a = 0;
    sidev sv[2];
    const int stencilGroup = polygon->mode == 3 && polygon->id == 0;
    if (polygon->mode == 3 && !walkTest) for (int l = la; l < lb; l++) stDirty[RSLOT(l)] = 1; /* shadows write the stencil */
    const int tex = (P->kflags & R3DF_KF_ANYTEX) != 0, gour = !P->flat, trans = P->trans, wbuf = polygon->wBuffer;
    const int edgeMark = (d3 & R3DF_BIT(5)) != 0, hide = polygon->alpha != 0 && !edgeMark;
    const int fastOK = polygon->alpha != 0 && !walkTest, top = P->top, botm1 = P->bot - 1;
    /* hidden edge pixels draw translucent pixels only (onlyTrans); a shadow mask writes only the stencil, and a
     * polygon with alpha < 31 and blending on draws no opaque pixel (every modulated alpha is < 63): for those the
     * hidden pixels draw exactly as the others, and the attribute values are never written, so one call over the
     * whole span is the same as drawPolygon's segments */
    const int allTrans = (polygon->mode == 3 && polygon->id == 0) || (trans && polygon->alpha < 31 && (d3 & R3DF_BIT(3)));
    uint32_t kflagsP = P->kflags | R3DF_KF_PERSP;
    r3df_kernel_fn kernP = P->kernP;
    r3df_kernel_fn kernL = P->kern;
    /* If r3df_kspan_poly pre-modulated the 8-bit LUT for a flat textured opaque polygon, promote KB_MOD -> KB_WHITE. */
    if (ks && ks->color == 0xFFFFFFu && P->color != 0xFFFFFFu && P->cls == R3DF_CLS_TEX_FLAT && kernP != r3df_k_generic &&
        !(P->kflags & (R3DF_KF_WHITE | R3DF_KF_EQUAL | R3DF_KF_UNCACHED | R3DF_KF_DECAL | R3DF_KF_TOON | R3DF_KF_HIGHL))) {
        const int fl = (P->kflags & R3DF_KF_FLIP) != 0;
        kflagsP |= R3DF_KF_WHITE;
        kernL = r3df_ktab[R3DF_KB_WHITE][0][0][fl];
        kernP = r3df_ktab[R3DF_KB_WHITE][0][wbuf ? 2 : 1][fl];
    }
#if BP_TEST
    if (walkCap) { kernP = cap_kernP; kernL = cap_kernL; }
#endif
    /* the single-pass kernels' polygons, drawn by the kernels (ARM) or, in the tests, recorded */
#if BP_TEST || defined(__arm__)
#if BP_TEST
    const int dOK = walkCap && !capNoDirect;
#else
    const int dOK = r3df_use_asm;
#endif
    const int canDirectWhite8 = dOK && !wbuf &&
        (kflagsP & (R3DF_KF_WHITE | R3DF_KF_TEX8 | R3DF_KF_FLIP | R3DF_KF_TRANS | R3DF_KF_EQUAL |
                    R3DF_KF_WRAPX | R3DF_KF_UNCACHED | R3DF_KF_TEX32 | R3DF_KF_DECAL | R3DF_KF_TOON |
                    R3DF_KF_HIGHL | R3DF_KF_GOUR | R3DF_KF_MASK | R3DF_KF_SHADOW)) == (R3DF_KF_WHITE | R3DF_KF_TEX8);
    const int canDirectTrans8 = dOK && !wbuf && ks && ks->color == 0xFFFFFFu &&
        (kflagsP & (R3DF_KF_TRANS | R3DF_KF_BLEND | R3DF_KF_NEWD | R3DF_KF_TEX8 | R3DF_KF_FLIP |
                    R3DF_KF_GOUR | R3DF_KF_EQUAL | R3DF_KF_WRAPX | R3DF_KF_UNCACHED | R3DF_KF_TEX32 |
                    R3DF_KF_DECAL | R3DF_KF_TOON | R3DF_KF_HIGHL | R3DF_KF_MASK | R3DF_KF_SHADOW)) ==
        (R3DF_KF_TRANS | R3DF_KF_BLEND | R3DF_KF_TEX8);
#endif
    const uint32_t attrI = ((uint32_t)polygon->fog << 13) | polygon->id;
#if R3DF_COUNTING
    /* (the ARM builds' direct-kernel conditions, for the path counters) */
    const int cntW8 = !wbuf && (kflagsP & (R3DF_KF_WHITE | R3DF_KF_TEX8 | R3DF_KF_FLIP | R3DF_KF_TRANS | R3DF_KF_EQUAL |
        R3DF_KF_WRAPX | R3DF_KF_UNCACHED | R3DF_KF_TEX32 | R3DF_KF_DECAL | R3DF_KF_TOON | R3DF_KF_HIGHL | R3DF_KF_GOUR |
        R3DF_KF_MASK | R3DF_KF_SHADOW)) == (R3DF_KF_WHITE | R3DF_KF_TEX8);
    const int cntT8 = !wbuf && ks && ks->color == 0xFFFFFFu && (kflagsP & (R3DF_KF_TRANS | R3DF_KF_BLEND | R3DF_KF_NEWD |
        R3DF_KF_TEX8 | R3DF_KF_FLIP | R3DF_KF_GOUR | R3DF_KF_EQUAL | R3DF_KF_WRAPX | R3DF_KF_UNCACHED | R3DF_KF_TEX32 |
        R3DF_KF_DECAL | R3DF_KF_TOON | R3DF_KF_HIGHL | R3DF_KF_MASK | R3DF_KF_SHADOW)) == (R3DF_KF_TRANS | R3DF_KF_BLEND | R3DF_KF_TEX8);
    int cntShared = 0;
    if (!walkTest) r3df_st.wkBands++;
#endif
    for (int l = la; l < lb; ) {
        const r3d_vertex *pr[4];
        int nl = r3df_vwalk(P, &w, l, pr);
        int le = nl < lb ? nl : lb;
        if (le <= l) le = l + 1;
        const int l0 = l, n = le - l;   /* the lines of the segment the side runs make */
        if (n <= 0) { l = le; continue; }   /* (never: le > l; kept for GCC's code, DEVNOTES "3D detail removed") */
        for (int s = 0; s < 2; s++) if (!(E[s].a == pr[2 * s] && E[s].b == pr[2 * s + 1])) r3df_side_make(&E[s], pr[2 * s], pr[2 * s + 1], polygon);
        const int vadj = E[0].p0->x != E[0].p1->x || E[0].p0->x != E[1].a->x;
        const int hideL = E[0].hideL, hideR = E[1].hideR;
        r3df_side_x(&E[0], l0, n, 0, 0, &sv[0]);
        r3df_side_x(&E[1], l0, n, 1, vadj, &sv[1]);
        r3df_side_values(&E[0], P, l0, n, 0, &sv[0]);
        int first = 0;
#if defined(__arm__) && !R3DF_COUNTING
        if (fastOK && edgeMark && (canDirectWhite8 || canDirectTrans8)) {
            first = r3df_shared_rows(E, sv, l0, n, P, ks, attrI, kflagsP, canDirectWhite8 | (BP_TEST ? 2 : 0));
            if (first == n) { l = le; continue; }
        }
#endif
        r3df_side_values(&E[1], P, l0, n, 1, &sv[1]);
#if R3DF_COUNTING
        if (!walkTest) r3df_st.wkSegs++;
        if (!walkTest) r3df_st.wkKind[((E[0].xattr | E[1].xattr | E[0].kH | E[1].kH) ? 1 : 0) | ((E[0].lin | E[1].lin) ? 2 : 0) |
            (gour ? 4 : 0) | (wbuf ? 8 : 0) | (tex ? 0 : 16)] += (uint32_t)(n - first);
        cntShared = (fastOK && edgeMark && (cntW8 || cntT8)) ? r3df_shared_count(E, sv, n) : 0;
#endif
        for (int i = first; i < n; i++) {
            int l = l0 + i;
            /* (dec06 rastcuts: an opaque l, so GCC indexes stClear, lnR and coLine from it instead of keeping one
             * pointer induction per array, spilled and stepped through the stack each line: NSMB -8,188 instructions
             * a frame, Twinleaf -2,739; DEVNOTES "dec06 rastcuts") */
            __asm__("" : "+r"(l));
            espan e;
            R3DF_CNT(r3df_st.polyLines++);
#if R3DF_COUNTING
            int cpath = 6; uint32_t cpx = 0;
#define WK(pth, px) do { cpath = (pth); cpx = (uint32_t)(px); if (!walkTest) { r3df_st.wkLines[i < cntShared ? 0 : cpath]++; r3df_st.wkPx[i < cntShared ? 0 : cpath] += cpx; } } while (0)
#else
#define WK(pth, px) ((void)0)
#endif
            uint32_t x1 = sv[0].lo[i], x2 = sv[0].hi[i], x3 = sv[1].lo[i], x4 = sv[1].hi[i];
            if (x2 > x1) x2--;
            if (x4 > x3) x4--;
            if (x2 > x3) x2 = x3;
            if (x1 > x2) x2 = x1;
            if (x2 > x3) x3 = x2;
            if (x3 > x4) x3 = x4;
            int vis;
            if (x1 > x4) {
                /* the sides cross: the edge values are taken at the other bounds; the reference walk makes the line */
                ewalk wr;
                r3df_walk_init(P, &wr);
                vis = r3df_walk_line(P, &wr, l, &e, d3);
                WK(vis ? 5 : 6, vis ? (int)((uint32_t)(e.x4 < 256 ? e.x4 : 256) - (uint32_t)e.x1) : 0);
            }
            else {
                if (stencilGroup) { if (!stClear[l]) { memset(stR[RSLOT(l)], 0, 256); stClear[l] = 1; } }
                else stClear[l] = 0;
                uint32_t x1e = x1, x4e = x4 + 1;
                if (hide) {
                    if (hideL) x1e = x2 + 1;
                    if (hideR) x4e = x3;
                    if (!(hideL && hideR) && x4e <= x1e) x4e = x1e + 1;
                }
                vis = !(x1 >= x4 + 1 || x1 >= 256);
                if (vis && fastOK) {
                    /* r3df_draw_span for a perspective span drawn by one kernel call over [va, vb) (an opaque
                     * polygon, or nothing hidden), straight from the side values; the edge bit through the
                     * interior range */
                    const uint32_t we0 = (uint32_t)sv[0].w[i], we1 = (uint32_t)sv[1].w[i];
                    const uint32_t W = x4 + 1 - x1, mx = we0 > we1 ? we0 : we1;
                    /* the incremental factor needs max W * width in its bounds (R3DF_WIDE); wider spans divide per
                     * pixel (r3df_draw_span) */
                    const int32_t w0s = (int32_t)we0, w1s = (int32_t)we1;
                    const int wide = R3DF_WIDE(mx, W);
                    int va = (int)x1, vb = x4 + 1 < 256 ? (int)x4 + 1 : 256;
                    const int xend = vb;
                    if (!edgeMark && !allTrans) { if ((int)x1e > va) va = (int)x1e; if ((int)x4e < vb) vb = (int)x4e; }
                    if (!(we0 == we1 && !(we0 & 0x7F)) && (w0s | w1s) && !wide && (!trans || allTrans || (va == (int)x1 && vb == xend))) {
                        R3DF_CNT(r3df_st.spans++);
                        R3DF_CNT(r3df_st.classSpans[P->cls]++);
                        if (vb <= va) { WK(6, 0); continue; }
                        R3DF_CNT(r3df_st.classPx[P->cls] += (uint32_t)(vb - va));
                        R3DF_CNT(cntDrawn |= 1u << (l % BAND));
                        ks->over = R3DF_OVER(l, va, vb);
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
#if R3DF_COUNTING
                        WK((w0s == w1s && (cntW8 || cntT8) && sv[1].z[i] == sv[0].z[i] && sv[0].t[i] == sv[1].t[i] && e0 <= e1) ? 1 : 2, kn);
#endif
                        uint32_t D, dD;
                        if (wbuf) { D = we0 << 8; dD = we1 - we0; }
                        else {
                            const int32_t dzv = (int32_t)((uint32_t)sv[1].z[i] - (uint32_t)sv[0].z[i]);
                            if (!dzv) { D = (uint32_t)sv[0].z[i] << 8; dD = 0; }
                            else {
                                const int32_t dZ = ceil_step(dzv, rcp_make(W), 8);
                                D = ((uint32_t)sv[0].z[i] << 8) + (uint32_t)dZ * (uint32_t)k0; dD = (uint32_t)dZ;
                            }
                        }
                        int32_t q = 0, r = 0, den, cc, dden = w0s - w1s;
                        const int slot = (int)RSLOT(l);
                        r3df_kspan *k = ks;
                        if (!dden) {
                            den = (int32_t)W;
                            cc = 256;
                            if (k0) {
                                uint32_t num = (uint32_t)k0 << 8;
                                q = (int32_t)r3df_udiv(num, W);
                                r = (int32_t)num - q * den;
                            }
#if BP_TEST || defined(__arm__)
                            if ((canDirectWhite8 || canDirectTrans8) && !dD && sv[0].t[i] == sv[1].t[i] && e0 <= e1) {
                                const int32_t s0 = sv[0].s[i], s1 = sv[1].s[i];
                                k->S = (int32_t)((uint32_t)s0 << 12); k->dS = (int32_t)((uint32_t)(s1 - s0) << 4); k->T = (int32_t)((uint32_t)sv[0].t[i] << 12);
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
                                const int32_t stepQ = W <= 256 ? (int32_t)(256u / W) : 0; /* (tests: the records) */
                                const int32_t stepR = W <= 256 ? (int32_t)(256u % W) : 256;
#endif
#if BP_TEST
                                (canDirectWhite8 ? cap_white8 : cap_trans8)(k, stepQ, stepR);
#else
                                if (canDirectWhite8) r3df_white8_eqw_flatzt_arm(k, stepQ, stepR);
                                else r3df_trans8_eqw_flatzt_arm(k, stepQ, stepR);
#endif
                                continue;
                            }
#endif
                        } else {
                            den = (int32_t)((uint32_t)w1s * W);
                            if (k0) {
                                uint32_t a = (uint32_t)w0s * (uint32_t)k0;
                                den = (int32_t)((uint32_t)w1s * (uint32_t)(W - (uint32_t)k0) + a);
                                q = (int32_t)r3df_udiv(a << 8, (uint32_t)den); r = (int32_t)((a << 8) - (uint32_t)q * (uint32_t)den);
                            }
                            cc = (w0s << 8) - q * dden;
                        }
                        const int32_t m = W < 2 ? 0 : (int32_t)((W <= 512 ? rcp32[W] : r3df_udiv(0xFFFFFFFFu, W)) >> 24);
                        if (tex) {
                            const int32_t s0 = sv[0].s[i], s1 = sv[1].s[i], t0 = sv[0].t[i], t1 = sv[1].t[i];
                            k->S = (int32_t)((uint32_t)s0 << 12); k->dS = (int32_t)((uint32_t)(s1 - s0) << 4);
                            k->T = (int32_t)((uint32_t)t0 << 12); k->dT = (int32_t)((uint32_t)(t1 - t0) << 4);
                        }
                        if (gour) {
                            k->R = (int32_t)((uint32_t)sv[0].r[i] << 12); k->dR = (int32_t)((uint32_t)(sv[1].r[i] - sv[0].r[i]) << 4);
                            k->G = (int32_t)((uint32_t)sv[0].g[i] << 12); k->dG = (int32_t)((uint32_t)(sv[1].g[i] - sv[0].g[i]) << 4);
                            k->B = (int32_t)((uint32_t)sv[0].b[i] << 12); k->dB = (int32_t)((uint32_t)(sv[1].b[i] - sv[0].b[i]) << 4);
                        }
                        k->e0 = e0; k->e1 = e1; k->n = kn;
                        k->dp = RINGL(slot).dep + va; k->st = stR[slot] + va; k->co = coLine[l];
                        k->D = D; k->dD = dD;
                        k->q = q; k->r = r; k->den = den; k->dden = dden; k->m = m;
                        k->c = cc;
                        k->flags = kflagsP | R3DF_KF_NOEND;
                        k->onlyTrans = 0; k->attrI = kattrI; k->attr = kattr;
                        OCC_CALL(kernP(k), P, k, l, !dD);
                        continue;
                    }
                    /* r3d4: the same for a linear span (drawPolygon's fallback: equal W with bits 0-6 clear), as
                     * r3df_draw_span's linear branch makes it (values at x1 stepped by ceil_step, moved to va) */
                    if (we0 == we1 && !(we0 & 0x7F) && (!trans || allTrans || (va == (int)x1 && vb == xend))) {
                        R3DF_CNT(r3df_st.spans++);
                        R3DF_CNT(r3df_st.classSpans[P->cls]++);
                        if (vb <= va) { WK(6, 0); continue; }
                        WK(3, vb - va);
                        R3DF_CNT(r3df_st.classPx[P->cls] += (uint32_t)(vb - va));
                        R3DF_CNT(cntDrawn |= 1u << (l % BAND));
                        ks->over = R3DF_OVER(l, va, vb);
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
                        const rcp rw = rcp_make(W);
                        r3df_kspan *k = ks;
                        if (wbuf) { k->D = we0 << 8; k->dD = 0; }
                        else {
                            const int32_t dzv = (int32_t)((uint32_t)sv[1].z[i] - (uint32_t)sv[0].z[i]);
                            if (!dzv) { k->D = (uint32_t)sv[0].z[i] << 8; k->dD = 0; }
                            else {
                                const int32_t dZ = ceil_step(dzv, rw, 8);
                                k->D = ((uint32_t)sv[0].z[i] << 8) + (uint32_t)dZ * (uint32_t)k0; k->dD = (uint32_t)dZ;
                            }
                        }
                        if (tex) {
                            const int32_t dS = ceil_step(sv[1].s[i] - sv[0].s[i], rw, 12), dT = ceil_step(sv[1].t[i] - sv[0].t[i], rw, 12);
                            k->S = (int32_t)(((uint32_t)sv[0].s[i] << 12) + (uint32_t)dS * (uint32_t)k0); k->dS = dS;
                            k->T = (int32_t)(((uint32_t)sv[0].t[i] << 12) + (uint32_t)dT * (uint32_t)k0); k->dT = dT;
                        }
                        else { k->S = k->T = 0; k->dS = k->dT = 0; }
                        if (gour) {
                            const int32_t dR = ceil_step(sv[1].r[i] - sv[0].r[i], rw, 12), dG = ceil_step(sv[1].g[i] - sv[0].g[i], rw, 12);
                            const int32_t dB = ceil_step(sv[1].b[i] - sv[0].b[i], rw, 12);
                            k->R = (int32_t)(((uint32_t)sv[0].r[i] << 12) + (uint32_t)dR * (uint32_t)k0); k->dR = dR;
                            k->G = (int32_t)(((uint32_t)sv[0].g[i] << 12) + (uint32_t)dG * (uint32_t)k0); k->dG = dG;
                            k->B = (int32_t)(((uint32_t)sv[0].b[i] << 12) + (uint32_t)dB * (uint32_t)k0); k->dB = dB;
                        }
                        else { k->R = k->G = k->B = 0; k->dR = k->dG = k->dB = 0; }
                        k->e0 = e0; k->e1 = e1; k->n = kn;
                        k->dp = RINGL(l).dep + va; k->st = stR[RSLOT(l)] + va; k->co = coLine[l];
                        k->flags = (kflagsP & ~R3DF_KF_PERSP) | R3DF_KF_NOEND;
                        k->onlyTrans = 0; k->attrI = kattrI; k->attr = kattr;
                        OCC_CALL(kernL(k), P, k, l, !k->dD);
                        continue;
                    }
                }
                WK(vis ? 4 : 6, vis ? (int)(x4 + 1 < 256 ? x4 + 1 : 256) - (int)x1 : 0);
                if (vis) {
                    e.x1 = (int)x1; e.x2 = (int)x2; e.x3 = (int)x3; e.x4 = (int)(x4 + 1);
                    e.x1e = (int)x1e; e.x4e = (int)x4e;
                    e.horizontal = (l == P->top || l == P->bot - 1);
                    for (int s = 0; s < 2; s++) {
                        e.we[s] = sv[s].w[i];
                        if (!wbuf) e.ze[s] = sv[s].z[i];
                        if (tex) { e.se[s] = sv[s].s[i]; e.te[s] = sv[s].t[i]; }
                        if (gour) { e.re[s] = sv[s].r[i]; e.ge[s] = sv[s].g[i]; e.be[s] = sv[s].b[i]; }
                    }
                }
            }
            if (walkTest) {
                ewalk wr; espan er;
                memset(stClear, 1, sizeof stClear);
                r3df_walk_init(P, &wr);
                int visr = r3df_walk_line(P, &wr, l, &er, d3);
                walkTestLines++;
                if (vis != visr || (vis && span_differs(P, &e, &er))) {
                    if (walkTestBad++ < 4) fprintf(stderr, "r3df_test_walk poly %d line %d vis %d/%d x %d %d %d %d / %d %d %d %d we %d %d / %d %d\n",
                        P->idx, l, vis, visr, e.x1, e.x2, e.x3, e.x4, er.x1, er.x2, er.x3, er.x4, e.we[0], e.we[1], er.we[0], er.we[1]);
                }
                continue;
            }
#ifdef R3DF_WALK_CHECK
            {
                ewalk wr; espan er;
                r3df_walk_init(P, &wr);
                int visr = r3df_walk_line(P, &wr, l, &er, d3);
                if (vis != visr || (vis && span_differs(P, &e, &er))) {
                    if (r3df_st.walkDiff++ < 8) fprintf(stderr, "r3df-walk-diff poly %d line %d vis %d/%d x %d %d %d %d / %d %d %d %d\n",
                        P->idx, l, vis, visr, e.x1, e.x2, e.x3, e.x4, er.x1, er.x2, er.x3, er.x4);
                    e = er; vis = visr;
                }
            }
#endif
#if BP_TEST
            if (vis && walkCap) { cap_span(P, l, &e); continue; }
#endif
            if (vis) r3df_draw_span(P, l, &e, d3, ks);
        }
        l = le;
    }
}
#undef WK
#undef BP_NAME
#undef BP_TEST
