/* r3df_setup.c (EXP-0118): the frame's polygon list in one pass.
 *
 * r3df_frame_setup (r3df_raster.c) reads every polygon twice: its line range and colour from the vertices, then its
 * texture and class. A polygon is 36 bytes of the geometry engine's and 40 of the renderer's; after a thousand others both
 * are out of the 8 KB data cache, 300 cycles a polygon a second time (0.8 ms a frame on nsmb-intro). The second pass is
 * one of its own only for the frame in which the texture store fills up: it is emptied and every texture is resolved again.
 * Here a polygon is done while it is in the cache, its record made on the stack and written once; that frame, and one the
 * packed path left half done (resetAt), are r3df_frame_setup's, which is the reference (tests/suites/r3df). */
#include <limits.h>
#include <string.h>
#include "r3df_int.h"

#if defined(__arm__)
#define SU_FN __attribute__((noinline, section(".palext")))
#else
#define SU_FN __attribute__((noinline))
#endif

extern uint32_t r3df_toon6[32], r3df_highlight;
/* (r3df_raster.c's two of the same names) */
static inline uint32_t rgba5to6(uint32_t color) {
    uint32_t r = ((color >> 0) & 0x1F) * 2; if (r > 0) r++;
    uint32_t g = ((color >> 5) & 0x1F) * 2; if (g > 0) g++;
    uint32_t b = ((color >> 10) & 0x1F) * 2; if (b > 0) b++;
    uint32_t a = ((color >> 15) & 0x1F) * 2; if (a > 0) a++;
    return (a << 18) | (b << 12) | (g << 6) | r;
}
static inline int w2_asm_flags(uint32_t f) {
    return !(f & (R3DF_KF_WBUF | R3DF_KF_GOUR | R3DF_KF_MASK | R3DF_KF_SHADOW)) && (f & R3DF_KF_ANYTEX);
}

SU_FN int r3df_frame_setup_1p(const r3d_ctx *c, int count, int resetAt) {
    if (resetAt >= 0) return r3df_frame_setup_ref(c, count, resetAt);
    const uint32_t d3 = c->disp3DCnt;
    if (d3 & R3DF_BIT(5)) {
        const uint32_t cid = (c->clearColor >> 24) & 0x3F;
        const int32_t cdepth = (c->clearDepth == 0x7FFF) ? 0xFFFFFF : (int32_t)(c->clearDepth << 9);
        if (r3df_clrrow_ref.at[0] != cid || r3df_clrrow_ref.dp[0] != cdepth)
            for (int x = 0; x < 256; x++) { r3df_clrrow_ref.at[x] = cid; r3df_clrrow_ref.dp[x] = cdepth; }
    }
    r3df_highlight = d3 & R3DF_BIT(1);
    uint16_t *const transIdx = r3df_byband_ref; /* (the translucent ones: byBand itself is made at the end) */
    uint16_t *const active = r3df_active_ref, *const bandCount = r3df_bandcount_ref;
    int16_t *const lineRun = r3df_linerun_ref;
    uint32_t why0[8];
    int n = 0, nt = 0, uses = 0;
    int32_t share = 0;
    memcpy(why0, r3df_st.specialWhy, sizeof why0);
    memset(bandCount, 0, 49 * sizeof *bandCount);
    memset(lineRun, 0, 194 * sizeof *lineRun);
    for (int pass = 0; pass < 2; pass++) {
        const int m = pass ? nt : count;
        for (int j = 0; j < m; j++) {
            const int i = pass ? transIdx[j] : j;
            const r3d_poly *p = &c->polys[i];
            if (!pass && (p->alpha < 0x3F || p->textureFmt == 1 || p->textureFmt == 6)) { transIdx[nt++] = (uint16_t)i; continue; }
            r3df_poly P;
            P.p = p; P.ctx = c; P.idx = (uint16_t)i; P.tex = 0; P.w2 = 0;
            const r3d_vertex *v = c->verts + p->vertices;
            const uint32_t c0 = v[0].color;
            int top = 192 * 2, bot = 0, flat = 1;
            for (int k = 0, e = p->size; k < e; k++) {
                const int y = v[k].y;
                if (y < top) top = y;
                if (y > bot) bot = y;
                flat &= v[k].color == c0;
            }
            if (top == bot) bot++;
            P.top = (int16_t)top; P.bot = (int16_t)bot; P.flat = (uint8_t)flat;
            P.color = ((uint32_t)(p->alpha ? p->alpha : 0x3F) << 18) | (c0 & 0x3FFFF);
            top = P.top; bot = P.bot;
            if (p->textureFmt && bot > 0 && top < 192) {
                P.tex = r3df_tex_get(c, p);
                if (!P.tex) uses |= R3DF_USES_UNCACHED;
            }
            r3df_classify_ref(&P, c);
            if (p->mode == 2) uses |= R3DF_USES_TOON;
            const int t = top < 0 ? 0 : top;
            active[n] = PL_NONE;
            if (t >= 192 || bot <= 0 || bot <= t) P.top = 192;
            else {
                const int b = bot < 192 ? bot : 192;
                bandCount[(t >> 5) + 1]++; active[n] = PL_OF(t, bot); lineRun[t]++; lineRun[b]--;
                if (w2_asm_flags(P.kflags)) share += b - t;
            }
            r3df_pf_ref[n++] = P;
        }
    }
    if (r3df_setup_pass_end(lineRun)) { /* the store was emptied on the way: all again, with the textures it has now */
        memcpy(r3df_st.specialWhy, why0, sizeof why0);
        return r3df_frame_setup_ref(c, count, INT_MAX); /* (its second attempt at once: no polygon INT_MAX) */
    }
    r3df_st.polys += (uint32_t)n;
    r3df_framepolys_ref = n; r3df_frameuses_ref = uses; r3df_w2share_ref = share;
    if (uses & R3DF_USES_TOON) for (int i = 0; i < 32; i++) r3df_toon6[i] = rgba5to6(c->toonTable[i]);

    /* counting sort by first band */
    uint16_t pos[49];
    int nSorted = 0, sum = 0;
    for (int b = 0; b < 49; b++) { sum += bandCount[b]; bandCount[b] = pos[b] = (uint16_t)sum; }
    for (int i = 0; i < n; i++) {
        const uint32_t e = active[i];
        if (e == PL_NONE) continue;
        const uint32_t last = PL_LAST(e) > 5 ? 5 : PL_LAST(e);
        r3df_byband_ref[pos[PL_FIRST(e)]++] = (uint16_t)((uint32_t)i << 3 | last);
        nSorted++;
    }
    return nSorted;
}
