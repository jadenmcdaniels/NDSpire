/* r3df_setup.c (EXP-0118): the frame's polygon list in one pass.
 *
 * r3df_frame_setup (r3df_raster.c) reads every polygon twice: its line range and colour from the vertices, then its
 * texture and class. A polygon is 36 bytes of the geometry engine's and 40 of the renderer's; after a thousand others both
 * are out of the 8 KB data cache, 300 cycles a polygon a second time (0.8 ms a frame on nsmb-intro). The second pass is
 * one of its own only for the frame in which the texture store fills up: it is emptied and every texture is resolved again.
 * Here a polygon is done while it is in the cache, its record made on the stack and written once; that frame, and one the
 * packed path left half done (resetAt), are r3df_frame_setup's, which is the reference (tests/suites/r3df).
 *
 * Polygons come in runs of one material: texture and class are the last polygon's where all they are made from is equal
 * (the texture's words, the polygon's mode, alpha and depth rules, one colour or several, white or not). Not kept: a class
 * of the generic kernel's (it is counted, r3df_st.specialWhy) and shadows (their class is the polygon ID's, too). */
#include <limits.h>
#include <stddef.h>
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

/* what the texture and the class are made from: the record's words without its vertices, wShift, order and fog */
typedef uint32_t __attribute__((may_alias)) word;
typedef struct material { uint32_t tex[4], misc, tone; } material;
_Static_assert(offsetof(r3d_poly, textureAddr) == 0 && offsetof(r3d_poly, sizeS) == 8 && offsetof(r3d_poly, textureFmt) == 12 &&
    offsetof(r3d_poly, repeatS) == 13 && offsetof(r3d_poly, repeatT) == 14 && offsetof(r3d_poly, flipT) == 16 &&
    offsetof(r3d_poly, transparent0) == 17 && offsetof(r3d_poly, vertices) == 18 && offsetof(r3d_poly, wBuffer) == 22 &&
    offsetof(r3d_poly, crossed) == 23 && offsetof(r3d_poly, clockwise) == 24 && offsetof(r3d_poly, mode) == 25 &&
    offsetof(r3d_poly, alpha) == 26 && offsetof(r3d_poly, id) == 27 && offsetof(r3d_poly, transNewDepth) == 28 &&
    offsetof(r3d_poly, depthTestEqual) == 29 && offsetof(r3d_poly, fog) == 30 && sizeof(r3d_poly) == 32, "same_material's words");
/* tone: 0 colours that differ, 1 one colour, 3 white; m is the last polygon's */
static inline int same_material(material *m, const r3d_poly *p, uint32_t tone) {
    const word *const w = (const word *)(const void *)p;
    const uint32_t a = w[0], b = w[1], c = w[2], d = w[3];
    const uint32_t e4 = w[4] << 16, e5 = w[5] & 0xFF0000, e6 = w[6] & 0xFFFF00, e7 = w[7] & 0xFFFF;
    /* (flags of 0 and 1, alpha 0-63, mode 0-3: no two overlap) */
    const uint32_t misc = e4 | e5 << 9 | e6 >> 8 | e7 << 14;
    const uint32_t diff = (a ^ m->tex[0]) | (b ^ m->tex[1]) | (c ^ m->tex[2]) | (d ^ m->tex[3]) | (misc ^ m->misc) | (tone ^ m->tone);
    if (!diff) return 1;
    m->tex[0] = a; m->tex[1] = b; m->tex[2] = c; m->tex[3] = d; m->misc = misc; m->tone = tone;
    return 0;
}
/* r3df_classify's test of a clamped texture: 1 when a coordinate is outside it, R3DF_KF_FLIP then */
static int outside(const r3d_poly *p, const r3d_vertex *v) {
    int s0 = 0, s1 = 0, t0 = 0, t1 = 0;
    for (int i = p->size; i--; v++) {
        const int s = v->s >> 4, t = v->t >> 4;
        s0 |= s; s1 |= p->sizeS - 1 - s; t0 |= t; t1 |= p->sizeT - 1 - t;
    }
    return (!p->repeatS && (s0 | s1) < 0) || (!p->repeatT && (t0 | t1) < 0);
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
    r3df_poly P;
    material last = { .tone = ~0u };
    P.ctx = c; P.w2 = 0;
    for (int pass = 0; pass < 2; pass++) {
        const int m = pass ? nt : count;
        for (int j = 0; j < m; j++) {
            const int i = pass ? transIdx[j] : j;
            const r3d_poly *p = &c->polys[i];
            if (!pass && (p->alpha < 0x3F || p->textureFmt == 1 || p->textureFmt == 6)) { transIdx[nt++] = (uint16_t)i; continue; }
            P.p = p; P.idx = (uint16_t)i;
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
            const int seen = bot > 0 && top < 192;
            if (seen && same_material(&last, p, flat ? (c0 & 0x3FFFF) == 0x3FFFF ? 3 : 1 : 0) &&
                ((p->repeatS && p->repeatT) || !p->textureFmt || (p->repeatS && p->flipS) || (p->repeatT && p->flipT) ||
                 outside(p, v) == ((P.kflags & R3DF_KF_FLIP) != 0)))
                r3df_solid.fog |= FOG_ROWS(&P, p);
            else {
                P.tex = 0;
                if (p->textureFmt && seen) {
                    P.tex = r3df_tex_get(c, p);
                    if (!P.tex) uses |= R3DF_USES_UNCACHED;
                }
                r3df_classify_ref(&P, c);
                if (!seen || P.cls == R3DF_CLS_SPECIAL || p->mode == 3) last.tone = ~0u;
            }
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
