/* r3df: the fast mode's frame batch (DEVNOTES "3D rasteriser fast mode (r3df)").
 * Structure (DESIGN 2.3 "3D raster", after DraStic's gpu3d/bands.c):
 *   - once per frame: the polygons in drawing order (opaque by index, then translucent by index: the order every
 *     line of Gpu3DRenderer draws them in), their line ranges, class, kernel and decoded texture, then a counting
 *     sort by first band;
 *   - bands of 4 lines, top to bottom: an active list kept in drawing order, each polygon walked over its lines of
 *     the band (polygon-major inside the band, so its vertices and setup stay in cache), the band's depth,
 *     attribute and stencil rows in an 8-line ring (16 KB of D-cache would not hold a whole frame's), colours
 *     written straight into the output line;
 *   - the edge bounds of a line are NooDS's (gpu_3d_renderer.cpp drawPolygon: the same x-major/y-major rounding,
 *     right-edge rule, crossed-edge fixes, hidden edges), so coverage matches the exact mode; the edge values
 *     (W, Z, S, T, colour) come from the 9-bit edge factor in 32-bit arithmetic (shifted down where NooDS's
 *     64-bit numerator would not fit), linear where the W values are equal;
 *   - spans: the hardware's 8-bit factor computed exactly at every 8th pixel, values stepped linearly between;
 *     linear over the whole span when the edge W values are equal; Z-buffer depth always linear;
 *   - finish one line behind: edge marking (flagged pixels only) and fog, layer 0 only (no anti-aliasing). */
#include "r3df_int.h"
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

int nds_r3d_mode = R3D_MODE_EXACT;
int nds_r3d_watch = 0;
r3df_stats r3df_st;
uint32_t r3df_toon6[32];
uint32_t r3df_highlight;

/* bands of 32 lines: each polygon is set up once per band it touches (MKDS's polygons are ~6 lines tall), against
 * the D-cache locality of shorter bands; measured 4 / 8 / 16 / 32 / 64 (DEVNOTES stage 3). The ring holds the band
 * and the two lines above it (the last line's finish reads them); 64 lines (192 KB), not 34: 2.4% fewer cycles on MKDS */
#define BAND 32
#define RING 64
#define RSLOT(l) ((uint32_t)(l) & (RING - 1))
/* one block per line of the ring: colour staging (copied to the output line when the line is finished), depth and
 * attributes at fixed offsets from each other, so a kernel walks one pointer (depth) and reaches the colour at
 * -1 KB and the attributes at +1 KB. The 32-byte pad: lines l-1, l, l+1 at other sets of the 64 of the D-cache. RINGL: line
 * l's block, 3 further than line l-1's, and where the ring starts (r3dx_bands.c ring_place): the SDRAM's banks (EXP-0118) */
typedef struct lblk { uint32_t col[256]; int32_t dep[256]; uint32_t att[256]; uint32_t pad[8]; } lblk; _Alignas(32) uint8_t r3df_ringmem[RING * sizeof(lblk) + R3DF_RING_SLACK];
#define ringB (*(lblk (*)[RING])r3df_ringp)
static uint8_t stR[RING][256];
#define RINGL(l) ringB[((uint32_t)(l) * 3u) & (RING - 1)]
#define COLR(l) (RINGL(l).col)
#define DEPR(l) (RINGL(l).dep)
#define ATTR(l) (RINGL(l).att)
static _Alignas(4) uint8_t stClear[192];
/* r3d4 (DEVNOTES "3D drawing when little is drawn"): what a frame costs follows what it draws.
 *   - ring slot s holds the clear values (ringCol / ringDep / ringAtt) in its colour, depth and attribute words
 *     outside [rgLo[s], rgHi[s]) (empty when lo >= hi), and a zero stencil unless stDirty[s]: a line is cleared
 *     only where an earlier line of the slot wrote;
 *   - per frame, lnLo / lnHi [l]: the x range the kernels were given on line l (empty: lo >= hi), lnHas[l]: the
 *     line holds a drawn pixel. Lines that hold none are not cleared, finished or copied: they are uniform
 *     (r3df_out.uni), their word the clear colour, fogged when the clear attributes carry the fog bit;
 *   - the finish (edge marking, fog) and the copy to fb[0] run over [lnLo, lnHi) of the drawn lines only. */
int r3df_sparse = 1;
static _Alignas(4) uint16_t rgLo[RING], rgHi[RING];
static _Alignas(4) uint8_t stDirty[RING];
static uint32_t ringCol, ringAtt;
static int32_t ringDep;
static int ringKeyOk;
/* (one pair per line: a walker updates both with one cache line; word-aligned: r3df_prep_band empties a band's
 * ranges with one word store a line) */
/* (the type: r3df_int.h) */
lnrange lnR[192 + BAND] __attribute__((aligned(4)));
static uint8_t lnHas[192 + BAND];
static int sparse;          /* the frame's mode: r3df_sparse and an output state to keep */
static uint32_t frameU;     /* the word of the frame's uniform lines */
/* rfin (DEVNOTES "The colour straight into the output"): a frame with edge marking, alpha blending, no fog and an
 * output state draws its colour into fb[0]'s rows, not the ring's: the kernels reach the colour at k->co bytes from
 * the depth word, coLine[l] for line l (-1024, the ring's colour, in every other frame); the line's coverage comes
 * from attribute bits 16 (alpha 0) and 17 (alpha not 63), kept by every write and ORed in the edge-marking pass;
 * nothing is copied. The ring's colour words are then out of step with rgLo / rgHi: the next frame through the ring
 * clears every slot it uses */
int r3df_direct = 1;
int r3df_cuts = ~(R3DF_CUT_ORDER | R3DF_CUT_SOLID | R3DF_CUT_FAR | R3DF_CUT_LAZY); /* (r3df.h R3DF_CUT_*) */
static int direct;              /* the frame's mode */
static intptr_t coLine[193];    /* per line (+1 sentinel for ldmia on line 191): colour offset from depth (COLP, r3df_int.h) */
static int coMode;              /* what coLine holds: 1 the ring's, 2 direct into coFb's rows, 0 nothing yet */
static uint32_t *coFb;          /* (fb[0] of the frame when direct) */
static r3df_out *frameOut;      /* the frame's output state (c->out) */
static int ringColStale;        /* a direct frame left the ring's colour words as they were */
#define ATT_Z 0x10000u          /* attribute bit 16: the pixel's alpha is 0 */
#define ATT_N 0x20000u          /* attribute bit 17: the pixel's alpha is not 63 */

static _Alignas(32) r3df_poly pf[2048]; int r3df_pf_onchip;   /* (EXP-0116: 1 while its first pages are: sram.c; r3df_scan.h) */
_Static_assert(sizeof(void *) != 4 || sizeof(r3df_poly) == 40, "r3df_poly: 40 bytes on the calculator (w2 in padding)");
static uint16_t byBand[2048], active[2048]; /* (EXP-0118: r3df_int.h PIDX, r3df_setup_pass_end) */
/* Packed draws and conversion never run inside the ordinary band merge.
 * The ordinary walker writes merged[0..m) before its only read. */
static union {
    uint16_t merged[2048];
    uint32_t palette[1024];
} scanWork;
static uint16_t bandCount[49];
static uint32_t rcp32[513];
static int framePolys; /* floor((2^32 - 1) / d) */
extern const uint32_t r3d_recip_table[256];

/* ---- helpers ---------------------------------------------------------------------------------------------- */
R3DF_INLINE uint32_t rgba5to6(uint32_t color) {
    uint32_t r = ((color >> 0) & 0x1F) * 2; if (r > 0) r++;
    uint32_t g = ((color >> 5) & 0x1F) * 2; if (g > 0) g++;
    uint32_t b = ((color >> 10) & 0x1F) * 2; if (b > 0) b++;
    uint32_t a = ((color >> 15) & 0x1F) * 2; if (a > 0) a++;
    return (a << 18) | (b << 12) | (g << 6) | r;
}
/* n / d for 32-bit operands (the 256-entry reciprocal and up to two corrections; exact) */
R3DF_INLINE uint32_t udiv32(uint32_t n, uint32_t d) {
    if (d == 0) return 0;
    uint32_t s = __builtin_clz(d);
    uint32_t rec = r3d_recip_table[((d << s) >> 23) & 0xFF];
    uint32_t q = (uint32_t)(((uint64_t)n * rec) >> 32) >> (31 - s);
    uint32_t r = n - q * d;
    if (r >= d) { q++; r -= d; if (r >= d) { q++; r -= d; if (r >= d) q += r / d; } }
    return q;
}
R3DF_INLINE int32_t mulsh(int32_t a, int32_t b, int sh) { return (int32_t)(((int64_t)a * b) >> sh); }
R3DF_INLINE uint32_t rcp_of(uint32_t d) { return d <= 512 ? rcp32[d] : udiv32(0xFFFFFFFFu, d); }

/* interpolateLinear / interpolateLinRev (gpu_3d_renderer.cpp), for the edge X positions: exact */
R3DF_INLINE uint32_t ilin(uint32_t v1, uint32_t v2, uint32_t x1, uint32_t x, uint32_t x2) {
    if (x <= x1) return v1;
    if (x >= x2) return v2;
    if (v1 <= v2) return v1 + udiv32((v2 - v1) * (x - x1), x2 - x1);
    return v2 + udiv32((v1 - v2) * (x2 - x), x2 - x1);
}
R3DF_INLINE uint32_t ilinrev(uint32_t v1, uint32_t v2, uint32_t x1, uint32_t x, uint32_t x2) {
    if (x <= x1) return v1;
    if (x >= x2) return v2;
    if (v1 <= v2) return v2 - udiv32((v2 - v1) * (x2 - x), x2 - x1);
    return v1 - udiv32((v1 - v2) * (x - x1), x2 - x1);
}

/* ---- exact division by a cached reciprocal --------------------------------------------------------------------- */
/* (typedef struct rcp { uint32_t d, m; }: r3df_int.h) m = floor((2^32 - 1) / d) for d >= 2 */
R3DF_INLINE rcp rcp_make(uint32_t d) { rcp r; r.d = d; r.m = d > 1 ? rcp_of(d) : 0; return r; }
/* floor(n / r.d), exact (two corrections cover every n < 2^32) */
R3DF_INLINE uint32_t rdiv(rcp r, uint32_t n) {
    if (r.d <= 1) return n;
    uint32_t q = (uint32_t)(((uint64_t)n * r.m) >> 32), rem = n - q * r.d;
    if (rem >= r.d) { q++; rem -= r.d; if (rem >= r.d) q++; }
    return q;
}
/* interpolateLinear / interpolateLinRev with x2 - x1 == r.d (whenever x1 < x < x2): exact, u32 products as NooDS */
R3DF_INLINE uint32_t ilin_c(uint32_t v1, uint32_t v2, uint32_t x1, uint32_t x, uint32_t x2, rcp r) {
    if (x <= x1) return v1;
    if (x >= x2) return v2;
    if (v1 <= v2) return v1 + rdiv(r, (v2 - v1) * (x - x1));
    return v2 + rdiv(r, (v1 - v2) * (x2 - x));
}
R3DF_INLINE uint32_t ilinrev_c(uint32_t v1, uint32_t v2, uint32_t x1, uint32_t x, uint32_t x2, rcp r) {
    if (x <= x1) return v1;
    if (x >= x2) return v2;
    if (v1 <= v2) return v2 - rdiv(r, (v2 - v1) * (x2 - x));
    return v1 - rdiv(r, (v1 - v2) * (x - x1));
}

/* ---- the edge walk, kept per polygon over the lines of a band -------------------------------------------------- */
/* One edge as drawPolygon sees it once its two vertices are in Y order; everything here is the same on every line
 * the edge is used, so it is made once per edge pair (when the vertex walk moves) */
typedef struct eside {
    const r3d_vertex *a, *b;   /* Y order */
    const r3d_vertex *p0, *p1; /* after the "lower X first" swap of horizontal and X-major edges */
    uint8_t kH, kV, kX;        /* horizontal, vertical (the right-edge rule), X-major (else Y-major) */
    uint8_t neg, xattr, lin, hideL, hideR;
    rcp ry, ra;                /* b.y - a.y (the X positions), xe2 - xe1 (the attributes) */
    uint32_t xe1, xe2;
    uint32_t w0, w1, wa;       /* W of p0, p1 after the W-shift; (w0 >> 1) rounded as drawPolygon does */
} eside;

typedef struct ewalk {
    const r3d_vertex *vt[10];
    int size, start, v[4], fdone, bdone, key;
    eside E[2];                /* the pair after the clockwise swap: [0] left, [1] right (before the leftmost swap) */
} ewalk;

/* the line's span: drawPolygon's bounds and edge values (no edge alphas) */
typedef struct espan {
    int x1, x2, x3, x4, x1e, x4e, horizontal;
    int32_t we[2], ze[2], se[2], te[2], re[2], ge[2], be[2];
} espan;

static void r3df_side_make(eside *E, const r3d_vertex *a, const r3d_vertex *b, const r3d_poly *p) {
    E->a = a; E->b = b;
    E->kH = a->y == b->y;
    E->kV = !E->kH && a->x == b->x;
    E->kX = !E->kH && abs(b->x - a->x) > b->y - a->y;
    E->neg = (E->kH || E->kX) && a->x > b->x;
    E->p0 = E->neg ? b : a; E->p1 = E->neg ? a : b;
    const r3d_vertex *p0 = E->p0, *p1 = E->p1;
    E->xattr = abs(p1->x - p0->x) > abs(p1->y - p0->y);
    if (E->xattr) { E->xe1 = (uint32_t)p0->x; E->xe2 = (uint32_t)p1->x; E->hideL = p0->y < p1->y; E->hideR = p0->y > p1->y; }
    else { E->xe1 = (uint32_t)p0->y; E->xe2 = (uint32_t)p1->y; E->hideL = 0; E->hideR = p0->x != p1->x; }
    E->ry = rcp_make((uint32_t)(b->y - a->y));
    E->ra = rcp_make(E->xe2 > E->xe1 ? E->xe2 - E->xe1 : 1);
    if (p->wShift >= 0) { E->w0 = (uint32_t)p0->w >> p->wShift; E->w1 = (uint32_t)p1->w >> p->wShift; }
    else { E->w0 = (uint32_t)p0->w << -p->wShift; E->w1 = (uint32_t)p1->w << -p->wShift; }
    E->lin = E->w0 == E->w1 && !(E->w0 & 0xFE);
    E->wa = (E->w0 >> 1) + ((E->w0 & 1) && !(E->w1 & 1));
}

static void r3df_walk_init(const r3df_poly *P, ewalk *w) {
    const r3d_poly *polygon = P->p;
    const r3d_vertex *base = P->ctx->verts + polygon->vertices;
    int size = polygon->size;
    w->size = size;
    for (int i = 0; i < size; i++) w->vt[i] = &base[i];
    if (polygon->crossed && size > 3) { const r3d_vertex *t = w->vt[2]; w->vt[2] = w->vt[3]; w->vt[3] = t; }
    int start = 0;
    for (int i = 0; i < size; i++) if (w->vt[start]->y > w->vt[i]->y) start = i;
    w->start = start;
    w->v[0] = start; w->v[1] = start + 1 == size ? 0 : start + 1;
    w->v[2] = start; w->v[3] = start == 0 ? size - 1 : start - 1;
    w->fdone = w->bdone = 0;
    w->key = -1;
}

/* drawPolygon up to its pixel loop for `line`, from the walk state: 0 when no pixel is drawn */
static __attribute__((noinline)) int r3df_walk_line(const r3df_poly *P, ewalk *w, int line, espan *sp, uint32_t d3) {
    const r3d_poly *polygon = P->p;
    const r3d_vertex *const *vt = w->vt;
    const int size = w->size, start = w->start;
    /* the vertex walk (drawPolygon restarts it from the top vertex on every line; the steps it takes are a prefix
     * of the next line's, so it continues here) */
    while (!w->fdone && vt[w->v[1]]->y <= line) {
        w->v[0] = w->v[1]; w->v[1] = w->v[1] + 1 == size ? 0 : w->v[1] + 1;
        if (w->v[0] == start) w->fdone = 1;
    }
    while (!w->bdone && vt[w->v[3]]->y <= line) {
        w->v[2] = w->v[3]; w->v[3] = w->v[3] == 0 ? size - 1 : w->v[3] - 1;
        if (w->v[2] == start) w->bdone = 1;
    }
    int key = w->v[0] | (w->v[1] << 4) | (w->v[2] << 8) | (w->v[3] << 12);
    if (key != w->key) {
        w->key = key;
        int v0 = w->v[0], v1 = w->v[1], v2 = w->v[2], v3 = w->v[3], t;
        if (polygon->clockwise) { t = v0; v0 = v2; v2 = t; t = v1; v1 = v3; v3 = t; }
        if (vt[v0]->y > vt[v1]->y) { t = v0; v0 = v1; v1 = t; }
        if (vt[v2]->y > vt[v3]->y) { t = v2; v2 = v3; v3 = t; }
        r3df_side_make(&w->E[0], vt[v0], vt[v1], polygon);
        r3df_side_make(&w->E[1], vt[v2], vt[v3], polygon);
    }
    const eside *L = &w->E[0], *R = &w->E[1];
    uint32_t x1, x2, x3, x4;
    {
        const r3d_vertex *a = L->a, *b = L->b;
        if (L->kH) { x1 = (uint32_t)L->p0->x; x2 = (uint32_t)L->p1->x; }
        else if (L->kX) {
            uint32_t xa = ilin_c((uint32_t)a->x << 1, (uint32_t)b->x << 1, (uint32_t)a->y, (uint32_t)line, (uint32_t)b->y, L->ry) + 1;
            uint32_t xb = ilin_c((uint32_t)a->x << 1, (uint32_t)b->x << 1, (uint32_t)a->y, (uint32_t)line + 1, (uint32_t)b->y, L->ry) + 1;
            if (L->neg) { x1 = xb; x2 = xa; } else { x1 = xa; x2 = xb; }
            x1 >>= 1; x2 >>= 1;
        }
        else {
            if (a->x > b->x) x1 = ilinrev_c((uint32_t)a->x << 6, (uint32_t)b->x << 6, (uint32_t)a->y, (uint32_t)line, (uint32_t)b->y, L->ry) - 1;
            else x1 = ilin_c((uint32_t)a->x << 6, (uint32_t)b->x << 6, (uint32_t)a->y, (uint32_t)line, (uint32_t)b->y, L->ry);
            x2 = x1 >>= 6;
        }
    }
    {
        const r3d_vertex *a = R->a, *b = R->b;
        if (R->kH) { x3 = (uint32_t)R->p0->x; x4 = (uint32_t)R->p1->x; }
        else if (R->kV) {
            x3 = (uint32_t)a->x;
            if ((L->p0->x != L->p1->x || L->p0->x != a->x) && x3 > 0) x3--;
            x4 = x3;
        }
        else if (R->kX) {
            uint32_t xa = ilin_c((uint32_t)a->x << 1, (uint32_t)b->x << 1, (uint32_t)a->y, (uint32_t)line, (uint32_t)b->y, R->ry) + 1;
            uint32_t xb = ilin_c((uint32_t)a->x << 1, (uint32_t)b->x << 1, (uint32_t)a->y, (uint32_t)line + 1, (uint32_t)b->y, R->ry) + 1;
            if (R->neg) { x3 = xb; x4 = xa; } else { x3 = xa; x4 = xb; }
            x3 >>= 1; x4 >>= 1;
        }
        else {
            if (a->x > b->x) x3 = ilinrev_c((uint32_t)a->x << 6, (uint32_t)b->x << 6, (uint32_t)a->y, (uint32_t)line, (uint32_t)b->y, R->ry) - 1;
            else x3 = ilin_c((uint32_t)a->x << 6, (uint32_t)b->x << 6, (uint32_t)a->y, (uint32_t)line, (uint32_t)b->y, R->ry);
            x4 = x3 >>= 6;
        }
    }
    if (x2 > x1) x2--;
    if (x4 > x3) x4--;
    if (x2 > x3) x2 = x3;
    if (x1 > x2) x2 = x1;
    if (x2 > x3) x3 = x2;
    if (x3 > x4) x3 = x4;
    if (x1 > x4) { const eside *t = L; L = R; R = t; uint32_t u = x1; x1 = x3; x3 = u; u = x2; x2 = x4; x4 = u; }

    /* the stencil group rule runs before the empty-span return, as in drawPolygon */
    if (polygon->mode == 3 && polygon->id == 0) {
        if (!stClear[line]) { memset(stR[RSLOT(line)], 0, 256); stClear[line] = 1; }
    }
    else stClear[line] = 0;

    uint32_t x1e = x1, x4e = x4 + 1;
    if (polygon->alpha != 0 && !(d3 & R3DF_BIT(5))) {
        if (L->hideL) x1e = x2 + 1;
        if (R->hideR) x4e = x3;
        if (!(L->hideL && R->hideR) && x4e <= x1e) x4e = x1e + 1;
    }
    if (x1 >= x4 + 1 || x1 >= 256) return 0;

    const uint32_t kf = P->kflags;
    for (int i = 0; i < 2; i++) {
        const eside *E = i ? R : L;
        const r3d_vertex *a = E->p0, *b = E->p1;
        uint32_t xe = E->xattr ? (i ? x4 : x1) : (uint32_t)line;
        const uint32_t xe1 = E->xe1, xe2 = E->xe2;
        if (!polygon->wBuffer) sp->ze[i] = (int32_t)ilin_c((uint32_t)a->z, (uint32_t)b->z, xe1, xe, xe2, E->ra);
        if (E->lin) {
            /* drawPolygon's linear edge: interpolateLinear, exact */
            sp->we[i] = (int32_t)E->w0;
            if (kf & R3DF_KF_ANYTEX) {
                sp->se[i] = (int32_t)ilin_c((uint32_t)(a->s + 0xFFFF), (uint32_t)(b->s + 0xFFFF), xe1, xe, xe2, E->ra) - 0xFFFF;
                sp->te[i] = (int32_t)ilin_c((uint32_t)(a->t + 0xFFFF), (uint32_t)(b->t + 0xFFFF), xe1, xe, xe2, E->ra) - 0xFFFF;
            }
            if (!P->flat) {
                uint32_t ca = a->color, cb = b->color;
                sp->re[i] = (int32_t)ilin_c((ca & 0x3F) << 3, (cb & 0x3F) << 3, xe1, xe, xe2, E->ra);
                sp->ge[i] = (int32_t)ilin_c(((ca >> 6) & 0x3F) << 3, ((cb >> 6) & 0x3F) << 3, xe1, xe, xe2, E->ra);
                sp->be[i] = (int32_t)ilin_c(((ca >> 12) & 0x3F) << 3, ((cb >> 12) & 0x3F) << 3, xe1, xe, xe2, E->ra);
            }
            continue;
        }
        /* the 9-bit edge factor: (w0/2 * (xe - xe1)) << 9 over w1/2 * (xe2 - xe) + wa * (xe - xe1), its 64-bit
         * numerator brought to 32 bits by shifting both down where it would not fit */
        int32_t f;
        if (xe <= xe1) f = 0;
        else if (xe >= xe2) f = 512;
        else {
            uint32_t num = (E->w0 >> 1) * (xe - xe1);
            uint32_t den = (E->w1 >> 1) * (xe2 - xe) + E->wa * (xe - xe1);
            while (num >= (1u << 23)) { num >>= 1; den >>= 1; }
            uint32_t q = udiv32(num << 9, den);
            f = (int32_t)(q > 512 ? 512 : q);
        }
        sp->we[i] = (int32_t)E->w0 + (((int32_t)(E->w1 - E->w0) * f) >> 9);
        if (kf & R3DF_KF_ANYTEX) {
            sp->se[i] = a->s + (((b->s - a->s) * f) >> 9);
            sp->te[i] = a->t + (((b->t - a->t) * f) >> 9);
        }
        if (!P->flat) {
            int32_t ca = (int32_t)a->color, cb = (int32_t)b->color;
            sp->re[i] = ((ca & 0x3F) * 8) + (((((cb & 0x3F) - (ca & 0x3F)) * 8) * f) >> 9);
            sp->ge[i] = (((ca >> 6) & 0x3F) * 8) + ((((((cb >> 6) & 0x3F) - ((ca >> 6) & 0x3F)) * 8) * f) >> 9);
            sp->be[i] = (((ca >> 12) & 0x3F) * 8) + ((((((cb >> 12) & 0x3F) - ((ca >> 12) & 0x3F)) * 8) * f) >> 9);
        }
    }
    sp->x1 = (int)x1; sp->x2 = (int)x2; sp->x3 = (int)x3; sp->x4 = (int)(x4 + 1);
    sp->x1e = (int)x1e; sp->x4e = (int)x4e;
    sp->horizontal = (line == P->top || line == P->bot - 1);
    return 1;
}

/* floor(v1 + dv * k / D) for every k, in fixed point with P fraction bits, as V(k) = V0 + k * step with
 * V0 = v1 << P and step = ceil(dv * 2^P / D): the fixed-point value is never below the exact one and above it by
 * less than k * 2^-P, so the floor (what interpolateLinear returns, for either sign of dv) is exact except within
 * k * 2^-P below an integer */
R3DF_INLINE int32_t ceil_step(int32_t dv, rcp r, int P) {
    if (dv >= 0) return (int32_t)rdiv(r, ((uint32_t)dv << P) + r.d - 1);
    return (int32_t)(0u - rdiv(r, (0u - (uint32_t)dv) << P));
}

/* ---- the band walker (stage 3) --------------------------------------------------------------------------------
 * The spans r3df_walk_line (the reference, kept for tests/suites/r3df and R3DF_WALK_CHECK builds) makes, line by
 * line, made side by side instead: for one polygon in one band, the vertex walk splits the band's lines into
 * segments with one pair of sides; for each side, tight loops over the segment's lines compute its X bounds and
 * its edge values (state in registers, no per-line division where an exact step exists); then one loop over the
 * lines merges the two sides (drawPolygon's bound fixes, hidden edges, the stencil rule) and draws the spans.
 *   - X bounds: interpolateLinear / interpolateLinRev of a side is c0 +- floor(D * k / dy) with k = line - y1 or
 *     y2 - line; floor and remainder are stepped by (D / dy, D % dy) per line, exactly (the same integer quotient,
 *     no rounding). Allowed when NooDS's u32 product cannot wrap (D * dy < 2^32) and y1 >= 0 (NooDS compares the
 *     lines unsigned: a negative y1 is a huge value there); else the per-line formula. An X-major side needs the
 *     values at line and line + 1: n + 1 values for n lines.
 *   - Y-attribute sides (the edge factor over the line): drawPolygon's 9-bit factor floor((A k) << 9 / den(k)),
 *     den(k) = B (K - k) + wa k, both linear in k: quotient and remainder stepped with the last increment as the
 *     guess and an exact correction loop. Allowed when A K < 2^21 (no shift-down of NooDS's 64-bit numerator, and
 *     every intermediate, the guess times the denominator included, fits 31 bits). Z of Z-buffered sides the same
 *     way as the X bounds. X-attribute sides (the factor over the bound x1 / x4) keep the division per line: their
 *     bound is the side's own outer bound unless the sides cross (x1 > x4, drawPolygon's swap), and such a line is
 *     made by the reference walk. */
/* the set-up code at -O2: -O3's unrolled copies of these short loops cost more I-cache misses than they save */
#pragma GCC push_options
#pragma GCC optimize("O2")
typedef struct sidev {             /* one side over the lines of a segment */
    uint32_t lo[BAND], hi[BAND];   /* drawPolygon's x1, x2 (left) or x3, x4 (right) before the fixes */
    int32_t w[BAND], s[BAND], t[BAND], z[BAND], r[BAND], g[BAND], b[BAND];
} sidev;

static __attribute__((noinline)) uint32_t r3df_udiv(uint32_t n, uint32_t d) { return udiv32(n, d); }

/* drawPolygon's 9-bit edge factor at xe (r3df_walk_line: the factor block) */
R3DF_INLINE int32_t fdirect(uint32_t xe1, uint32_t xe2, uint32_t xe, uint32_t w0, uint32_t w1, uint32_t wa) {
    if (xe <= xe1) return 0;
    if (xe >= xe2) return 512;
    uint32_t num = (w0 >> 1) * (xe - xe1);
    uint32_t den = (w1 >> 1) * (xe2 - xe) + wa * (xe - xe1);
    while (num >= (1u << 23)) { num >>= 1; den >>= 1; }
    uint32_t q = r3df_udiv(num << 9, den);
    return (int32_t)(q > 512 ? 512 : q);
}

/* v[i] = interpolateLinear (rev 0) / interpolateLinRev (rev 1) (v1, v2, y1, l0 + i, y2) for i in [0, n) */
static __attribute__((noinline)) void r3df_lin_run(uint32_t *out, int n, uint32_t v1, uint32_t v2, int32_t y1, int32_t y2,
    int l0, int rev) {
    if (v1 == v2) {
        for (int i = 0; i < n; i++) out[i] = v1;
        return;
    }
    const uint32_t dy = (uint32_t)(y2 - y1);
    const uint32_t D = v1 <= v2 ? v2 - v1 : v1 - v2;
    if (!(y1 >= 0 && y2 > y1 && ((uint64_t)D * dy) < (1ull << 32))) {
        rcp r = rcp_make(dy);
        for (int i = 0; i < n; i++)
            out[i] = rev ? ilinrev_c(v1, v2, (uint32_t)y1, (uint32_t)(l0 + i), (uint32_t)y2, r)
                         : ilin_c(v1, v2, (uint32_t)y1, (uint32_t)(l0 + i), (uint32_t)y2, r);
        return;
    }
    /* c0 +- q, q = floor(D k / dy), k = line - y1 (fwd) or y2 - line */
    const int fwd = rev ? v1 > v2 : v1 <= v2;
    const uint32_t c0 = rev ? (v1 <= v2 ? v2 : v1) : (v1 <= v2 ? v1 : v2);
    int i = 0;
    for (; i < n && l0 + i <= y1; i++) out[i] = v1;
    if (i < n && l0 + i < y2) {
        /* once per side and segment; by the reciprocal (exact: rdiv), not libgcc's division (r3d4) */
        const rcp rdy = rcp_make(dy);
        const uint32_t Q = rdiv(rdy, D), R = D - Q * dy;
        int32_t L = l0 + i;
        uint32_t k = fwd ? (uint32_t)(L - y1) : (uint32_t)(y2 - L);
        uint32_t t = D * k, q = rdiv(rdy, t), r = t - q * dy;
        /* lines < y2, then the clamp (k reaches 0 / dy exactly at y2) */
        int end = y2 - l0; if (end > n) end = n;
        if (fwd) {
            if (!rev) for (;;) { out[i++] = c0 + q; if (i >= end) break; q += Q; r += R; if (r >= dy) { r -= dy; q++; } }
            else for (;;) { out[i++] = c0 - q; if (i >= end) break; q += Q; r += R; if (r >= dy) { r -= dy; q++; } }
        }
        else {
            if (!rev) for (;;) { out[i++] = c0 + q; if (i >= end) break; q -= Q; if (r >= R) r -= R; else { r += dy - R; q--; } }
            else for (;;) { out[i++] = c0 - q; if (i >= end) break; q -= Q; if (r >= R) r -= R; else { r += dy - R; q--; } }
        }
    }
    for (; i < n; i++) out[i] = v2;
}

/* the factor of a Y-attribute side for lines l0, l0 + 1, ... (n of them) */
static __attribute__((noinline)) void r3df_factor_run(int32_t *f, int n, const eside *E, int l0) {
    const uint32_t xe1 = E->xe1, xe2 = E->xe2, w0 = E->w0, w1 = E->w1, wa = E->wa;
    const uint32_t A = w0 >> 1, B = w1 >> 1, K = xe2 - xe1;
    int i = 0;
    if ((int32_t)xe1 >= 0 && (int32_t)xe2 > (int32_t)xe1 && K < 512 && A * K < (1u << 21) && B < (1u << 16) &&
        wa < (1u << 16) && A != 0 && !(B == 0 && wa == 0)) {
        for (; i < n && l0 + i <= (int32_t)xe1; i++) f[i] = 0;
        int end = (int32_t)xe2 - l0; if (end > n) end = n;
        if (i < end) {
            uint32_t k = (uint32_t)(l0 + i) - xe1;
            if (wa == B && A == B) {
                /* constant-W fast path: (A * k << 9) / (A * K) == (k << 9) / K, exact and multiply-free */
                const rcp rK = rcp_make(K);
                const uint32_t Q = rdiv(rK, 512u), R = 512u - Q * K;
                uint32_t t = k << 9, q = rdiv(rK, t), r = t - q * K;
                for (;;) {
                    f[i++] = (int32_t)(q > 512 ? 512 : q);
                    if (i >= end) break;
                    q += Q; r += R; if (r >= K) { r -= K; q++; }
                }
            } else {
                int32_t den = (int32_t)(B * (K - k) + wa * k), dd = (int32_t)wa - (int32_t)B, A9 = (int32_t)(A << 9);
                int32_t q = (int32_t)r3df_udiv((A << 9) * k, (uint32_t)den), r = (int32_t)((A << 9) * k) - q * den;
                int32_t m = (int32_t)(rcp32[K] >> 23); /* the mean increment 512 / K: the first guess */
                for (;;) {
                    f[i++] = q > 512 ? 512 : q;
                    if (i >= end) break;
                    den += dd; r += A9 - q * dd;
                    q += m; r -= m * den;
                    if (r >= den) { do { q++; m++; r -= den; } while (r >= den); }
                    else if (r < 0) { do { q--; m--; r += den; } while (r < 0); }
                }
            }
        }
        for (; i < n; i++) f[i] = 512;
        return;
    }
    for (; i < n; i++) f[i] = fdirect(xe1, xe2, (uint32_t)(l0 + i), w0, w1, wa);
}

/* the edge values of side E for the n lines from l0 (xe: the line, or the side's own outer bound) */
static void r3df_side_values(const eside *E, const r3df_poly *P, int l0, int n, int right, sidev *o) {
    const r3d_poly *p = P->p;
    const int tex = (P->kflags & R3DF_KF_ANYTEX) != 0, gour = !P->flat;
    const r3d_vertex *a = E->p0, *b = E->p1;
    uint32_t xe[BAND];
    if (E->xattr) for (int i = 0; i < n; i++) xe[i] = right ? o->hi[i] - (o->hi[i] > o->lo[i]) : o->lo[i];
    else for (int i = 0; i < n; i++) xe[i] = (uint32_t)(l0 + i);
    if (!p->wBuffer) {
        if (a->z == b->z) {
            const int32_t z0 = a->z;
            for (int i = 0; i < n; i++) o->z[i] = z0;
        }
        else if (E->xattr) for (int i = 0; i < n; i++) o->z[i] = (int32_t)ilin_c((uint32_t)a->z, (uint32_t)b->z, E->xe1, xe[i], E->xe2, E->ra);
        else r3df_lin_run((uint32_t *)o->z, n, (uint32_t)a->z, (uint32_t)b->z, (int32_t)E->xe1, (int32_t)E->xe2, l0, 0);
    }
    if (E->lin) {
        const int32_t w0 = (int32_t)E->w0;
        for (int i = 0; i < n; i++) o->w[i] = w0;
        if (tex) {
            if (a->s == b->s) { const int32_t s0 = a->s; for (int i = 0; i < n; i++) o->s[i] = s0; }
            else for (int i = 0; i < n; i++) o->s[i] = (int32_t)ilin_c((uint32_t)(a->s + 0xFFFF), (uint32_t)(b->s + 0xFFFF), E->xe1, xe[i], E->xe2, E->ra) - 0xFFFF;
            if (a->t == b->t) { const int32_t t0 = a->t; for (int i = 0; i < n; i++) o->t[i] = t0; }
            else for (int i = 0; i < n; i++) o->t[i] = (int32_t)ilin_c((uint32_t)(a->t + 0xFFFF), (uint32_t)(b->t + 0xFFFF), E->xe1, xe[i], E->xe2, E->ra) - 0xFFFF;
        }
        if (gour) {
            uint32_t ca = a->color, cb = b->color;
            for (int i = 0; i < n; i++) {
                o->r[i] = (int32_t)ilin_c((ca & 0x3F) << 3, (cb & 0x3F) << 3, E->xe1, xe[i], E->xe2, E->ra);
                o->g[i] = (int32_t)ilin_c(((ca >> 6) & 0x3F) << 3, ((cb >> 6) & 0x3F) << 3, E->xe1, xe[i], E->xe2, E->ra);
                o->b[i] = (int32_t)ilin_c(((ca >> 12) & 0x3F) << 3, ((cb >> 12) & 0x3F) << 3, E->xe1, xe[i], E->xe2, E->ra);
            }
        }
        return;
    }
    const int32_t w0 = (int32_t)E->w0, dw = (int32_t)(E->w1 - E->w0);
    const int32_t s0 = a->s, ds = tex ? b->s - s0 : 0;
    const int32_t t0 = a->t, dt = tex ? b->t - t0 : 0;
    if (!dw && !ds && !dt && !gour) {
        for (int i = 0; i < n; i++) o->w[i] = w0;
        if (tex) for (int i = 0; i < n; i++) { o->s[i] = s0; o->t[i] = t0; }
        return;
    }
    int32_t f[BAND];
    if (E->xattr) for (int i = 0; i < n; i++) f[i] = fdirect(E->xe1, E->xe2, xe[i], E->w0, E->w1, E->wa);
    else r3df_factor_run(f, n, E, l0);
    if (!dw) for (int i = 0; i < n; i++) o->w[i] = w0;
    else for (int i = 0; i < n; i++) o->w[i] = w0 + ((dw * f[i]) >> 9);
    if (tex) {
        if (!ds) for (int i = 0; i < n; i++) o->s[i] = s0;
        else for (int i = 0; i < n; i++) o->s[i] = s0 + ((ds * f[i]) >> 9);
        if (!dt) for (int i = 0; i < n; i++) o->t[i] = t0;
        else for (int i = 0; i < n; i++) o->t[i] = t0 + ((dt * f[i]) >> 9);
    }
    if (gour) {
        int32_t ca = (int32_t)a->color, cb = (int32_t)b->color;
        const int32_t r0 = (ca & 0x3F) * 8, dr = ((cb & 0x3F) - (ca & 0x3F)) * 8;
        const int32_t g0 = ((ca >> 6) & 0x3F) * 8, dg = (((cb >> 6) & 0x3F) - ((ca >> 6) & 0x3F)) * 8;
        const int32_t b0 = ((ca >> 12) & 0x3F) * 8, db = (((cb >> 12) & 0x3F) - ((ca >> 12) & 0x3F)) * 8;
        for (int i = 0; i < n; i++) { o->r[i] = r0 + ((dr * f[i]) >> 9); o->g[i] = g0 + ((dg * f[i]) >> 9); o->b[i] = b0 + ((db * f[i]) >> 9); }
    }
}

/* the X bounds of side E for the n lines from l0 (vadj: the vertical right edge rule, from the left side) */
static void r3df_side_x(const eside *E, int l0, int n, int right, int vadj, sidev *o) {
    const r3d_vertex *a = E->a, *b = E->b;
    if (E->kH) { for (int i = 0; i < n; i++) { o->lo[i] = (uint32_t)E->p0->x; o->hi[i] = (uint32_t)E->p1->x; } }
    else if (E->kV) {
        uint32_t x;
        if (!right) x = ((uint32_t)a->x << 6) >> 6; /* the Y-major formula of equal values */
        else { x = (uint32_t)a->x; if (vadj && x > 0) x--; }
        for (int i = 0; i < n; i++) o->lo[i] = o->hi[i] = x;
    }
    else if (E->kX) {
        uint32_t v[BAND + 1];
        const uint32_t *v1 = v + 1; /* the values at line + 1 */
        r3df_lin_run(v, n + 1, (uint32_t)a->x << 1, (uint32_t)b->x << 1, a->y, b->y, l0, 0);
        if (E->neg) for (int i = 0; i < n; i++) { o->lo[i] = (v1[i] + 1) >> 1; o->hi[i] = (v[i] + 1) >> 1; }
        else for (int i = 0; i < n; i++) { o->lo[i] = (v[i] + 1) >> 1; o->hi[i] = (v1[i] + 1) >> 1; }
    }
    else {
        int rev = a->x > b->x;
        r3df_lin_run(o->lo, n, (uint32_t)a->x << 6, (uint32_t)b->x << 6, a->y, b->y, l0, rev);
        if (rev) for (int i = 0; i < n; i++) o->lo[i] = o->hi[i] = (o->lo[i] - 1) >> 6;
        else for (int i = 0; i < n; i++) o->lo[i] = o->hi[i] = o->lo[i] >> 6;
    }
}

/* the vertex walk of drawPolygon up to `line` (it restarts from the top vertex on every line; the steps it takes are
 * a prefix of the next line's, so it continues); returns the next line it can move at. Inline in the band walker
 * (nodetail: with the half-line code gone GCC called it out of line, from SDRAM: +4,800 instructions a Twinleaf
 * frame) */
R3DF_INLINE int r3df_vwalk(const r3df_poly *P, ewalk *w, int line, const r3d_vertex **pair) {
    const r3d_vertex *const *vt = w->vt;
    const int size = w->size, start = w->start;
    while (!w->fdone && vt[w->v[1]]->y <= line) {
        w->v[0] = w->v[1]; w->v[1] = w->v[1] + 1 == size ? 0 : w->v[1] + 1;
        if (w->v[0] == start) w->fdone = 1;
    }
    while (!w->bdone && vt[w->v[3]]->y <= line) {
        w->v[2] = w->v[3]; w->v[3] = w->v[3] == 0 ? size - 1 : w->v[3] - 1;
        if (w->v[2] == start) w->bdone = 1;
    }
    int v0 = w->v[0], v1 = w->v[1], v2 = w->v[2], v3 = w->v[3], t;
    if (P->p->clockwise) { t = v0; v0 = v2; v2 = t; t = v1; v1 = v3; v3 = t; }
    if (vt[v0]->y > vt[v1]->y) { t = v0; v0 = v1; v1 = t; }
    if (vt[v2]->y > vt[v3]->y) { t = v2; v2 = v3; v3 = t; }
    pair[0] = vt[v0]; pair[1] = vt[v1]; pair[2] = vt[v2]; pair[3] = vt[v3];
    int n1 = w->fdone ? 1 << 30 : vt[w->v[1]]->y, n3 = w->bdone ? 1 << 30 : vt[w->v[3]]->y;
    return n1 < n3 ? n1 : n3;
}

static void r3df_draw_span(const r3df_poly *P, int line, const espan *e, uint32_t d3, r3df_kspan *k);
static int span_differs(const r3df_poly *P, const espan *a, const espan *b);
static void cap_span(const r3df_poly *P, int line, const espan *e);
static int walkTest, walkTestBad, walkTestLines; /* r3df_test_walk: compare with the reference instead of drawing */
#if R3DF_COUNTING
static uint32_t cntDrawn; /* counting builds: lines of the band (bit l % BAND) a kernel drew on */
#endif

/* the single-pass kernels of an equal-W span with flat Z and T (r3df_arm.S), called with the step of the factor */
typedef int32_t (*r3df_direct_fn)(const r3df_kspan *k, int32_t stepQ, int32_t stepR);

static int walkCap; /* (tests: kernel calls are recorded, below) */
#if R3DF_COUNTING
/* the occlusion ceiling (r3dstats=1, PC): around every kernel call, which of the span's pixels it wrote (a colour,
 * depth or attribute word changed), and per pixel how many writes of each class lie under the last opaque one.
 * An opaque write over them makes those earlier writes work for nothing: it passed the depth test against them, so
 * against what was under them too. occW[c]: pixels written by class c; occLost[c][0]: of them, overwritten later
 * by an opaque pixel; [1]: by one of a span with constant depth; occSkip[c]: pixels a span of class c was given and
 * did not write (the depth test, a transparent texel) */
static uint8_t occCnt[192][256][R3DF_CLS_COUNT];
/* the edge pass's candidates as a walker could know them: per line, the 8-pixel groups a kernel was given an edge
 * attribute word for (the span's first e0 pixels and those from e1, or all of it) */
static uint32_t occEdgeMask[192];
static uint32_t occSnap[3][256];
static uint32_t occFrame = 0xFFFFFFFFu;
static void occ_before(const r3df_kspan *k) {
    if (walkTest || walkCap) return;
    if (occFrame != r3df_st.frames) { occFrame = r3df_st.frames; memset(occCnt, 0, sizeof occCnt); memset(occEdgeMask, 0, sizeof occEdgeMask); }
    const uint32_t *dp = (const uint32_t *)k->dp;
    memcpy(occSnap[0], (const uint8_t *)dp + k->co, k->n * 4); memcpy(occSnap[1], dp, k->n * 4); memcpy(occSnap[2], dp + 256, k->n * 4);
}
static void occ_after(const r3df_poly *P, const r3df_kspan *k, int line, int flatz) {
    if (walkTest || walkCap || line < 0 || line >= 192) return;
    const uint32_t *dp = (const uint32_t *)k->dp, *cp = (const uint32_t *)((const uint8_t *)k->dp + k->co);
    const int x0 = (int)((const int32_t *)k->dp - RINGL(line).dep), c = P->cls, opaque = !P->trans;
    for (int i = 0; i < (int)k->n; i++)
        if ((k->attrI & 0x4000) || i < k->e0 || i >= k->e1) occEdgeMask[line] |= 1u << ((x0 + i) >> 3);
    for (uint32_t i = 0; i < k->n; i++) {
        if (cp[i] == occSnap[0][i] && dp[i] == occSnap[1][i] && dp[i + 256] == occSnap[2][i]) { r3df_st.occSkip[c]++; continue; }
        uint8_t *cn = occCnt[line][x0 + (int)i];
        r3df_st.occW[c]++;
        if (opaque) for (int j = 0; j < R3DF_CLS_COUNT; j++) {
            r3df_st.occLost[j][0] += cn[j]; if (flatz) r3df_st.occLost[j][1] += cn[j];
            cn[j] = 0;
        }
        if (cn[c] < 255) cn[c]++;
    }
}
/* r3d7 stage 0 (r3dstats=1, PC): the span resolve simulated on the kernel calls as they come. A span is eligible
 * when each of its pixels does exactly "if (old depth > d) write (colour, d, attribute)" with one d for the span:
 * an opaque polygon, depth test less, no shadow or mask, not hidden-only, dD == 0, and every texel it can read
 * opaque (an untextured or decal polygon, a texture with no transparent entry, or one texture row that has none).
 * Per line and pixel the simulation keeps: clear (the plane's clear value), pending (owned by an eligible span not
 * yet shaded, its depth known) or materialised (the plane holds it). An eligible span compares its d with a
 * clear or pending pixel's depth (one test per run in the real resolve) and with a materialised pixel's plane
 * depth (a compare-only visit); any other span first shades the pending pixels it touches (materialised) and then
 * runs as today. At the end of the frame every pending pixel is shaded once. The depths the simulation keeps are
 * checked against the planes the real (eager) run leaves, and the attribute of every pending pixel too.
 * Variants (environment R3D7_MODE, bits; PC probe only):
 *   1 lazy: an opaque span that is not eligible (it reads only the depth row) gets the pending depths in the row,
 *     not the pending pixels shaded; a pending pixel whose depth it changed was overwritten (never shaded), the
 *     others stay pending;
 *   2 closed form: an opaque span with a depth slope (Z-buffered or linear: d_i = (D + i dD) >> dsh << dlsh) whose
 *     texels are opaque is eligible, its depth known per pixel;
 *   4 holes: an opaque span whose texels can be transparent (depth constant, or a slope with 2) skips the pixels
 *     where its depth fails against a known (clear or pending) depth; the others it visits as today. */
enum { SP_CLEAR = 0, SP_PEND = 1, SP_MAT = 2 };
static uint8_t spSt[192][256];
static int32_t spOwn[192][256], spDep[192][256];
static uint8_t spUsed[192], spVis[256]; /* spVis: the current call's pixels visited eagerly */
static int32_t spId;
static uint32_t spFrame = 0xFFFFFFFFu;
static int spMode = -1;
#define SP_MAXID (1 << 17)
static uint32_t *spAttr; /* per eligible span: attr, attrI */
static int32_t *spE;     /* and its edge range [x0 + e0, x0 + e1) */
static struct {
    uint64_t calls, callsE, callsH, px, pxE, pxH, why[10], whyPx[10];
    uint64_t lost, pass, dropped, matCmp, matPass, matLost, matShade, matSegs, finalPx, finalSegs, allRuns, lines;
    uint64_t holeSkip, holeVis, lazyDrop, lazyKeep, segTouched, recCat[5], badDepth, badAttr, frames, maxSegs;
    uint64_t texPass, texWrote, texFail; /* opaque spans with transparent texels: pixels that pass the depth test and are
                                          * written / not written (a transparent texel), pixels that fail it */
} spn;
static int spnWhy0;
/* the reason a span is not eligible (0: eligible); slope: the depth slope is allowed (closed form) */
static int spn_why(const r3df_poly *P, const r3df_kspan *k, int slope) {
    const uint32_t F = k->flags;
    if (F & (R3DF_KF_TRANS | R3DF_KF_SHADOW)) return 1;
    if (F & R3DF_KF_MASK) return 2;
    if (F & R3DF_KF_EQUAL) return 3;
    if (k->onlyTrans) return 4;
    if (k->dD && (!slope || ((F & R3DF_KF_PERSP) && (F & R3DF_KF_WBUF)))) return 5;
    if (!(F & R3DF_KF_ANYTEX) || (F & R3DF_KF_DECAL)) return 0;
    if (F & R3DF_KF_UNCACHED) return 6;
    if (P->tex && P->tex->opaque) return 0;
    if (F & R3DF_KF_WRAPX) return 8;
    /* the texture rows the span can read (T at the factor 0 and 256, or at its first and last pixel), each
     * addressed as the kernel does; eligible when every texel of them is opaque */
    if (P->tex && P->tex->rowFlags) {
        int64_t ta = k->T >> 16, tb;
        if (F & R3DF_KF_PERSP) tb = ((int64_t)k->T + (int64_t)k->dT * 256) >> 16;
        else tb = ((int64_t)k->T + (int64_t)k->dT * ((int64_t)k->n - 1)) >> 16;
        if (tb < ta) { const int64_t x = ta; ta = tb; tb = x; }
        if (tb - ta > 2 * (int64_t)P->p->sizeT + 2) { ta = 0; tb = 2 * (int64_t)P->p->sizeT + 2; }
        for (int64_t tt = ta; tt <= tb; tt++) {
            int t = (int)tt;
            if (F & R3DF_KF_FLIP) {
                if (t & (int)k->fbT) t = ~t;
                t = t < k->loT ? k->loT : t > k->hiT ? k->hiT : t;
            }
            if (!(P->tex->rowFlags[(uint32_t)t & k->maskT] & 2)) return 7;
        }
        return 0;
    }
    return 7;
}
/* the kernel's depth at pixel i of a span whose depth does not depend on the factor */
static inline int32_t spn_depth(const r3df_kspan *k, int i) {
    if ((k->flags & R3DF_KF_PERSP) && (k->flags & R3DF_KF_WBUF)) return (int32_t)((((int32_t)k->D) >> k->dsh) << k->dlsh);
    return (int32_t)(((k->D + (uint32_t)i * k->dD) >> k->dsh) << k->dlsh);
}
static void spn_end_frame(void) {
    if (spFrame == 0xFFFFFFFFu) return;
    spn.frames++;
    for (int l = 0; l < 192; l++) {
        if (!spUsed[l]) continue;
        spn.lines++;
        int prevKey = -5, segs = 0;
        for (int x = 0; x < 256; x++) {
            const int key = spSt[l][x] == SP_PEND ? spOwn[l][x] : -(int)spSt[l][x] - 1;
            if (key != prevKey) { spn.allRuns++; if (spSt[l][x] == SP_PEND) { spn.finalSegs++; segs++; } prevKey = key; }
            if (spSt[l][x] == SP_PEND) spn.finalPx++;
        }
        if ((uint64_t)segs > spn.maxSegs) spn.maxSegs = (uint64_t)segs;
    }
}
static int spnKind; /* the current call: -1 not simulated, 0 eager, 1 eligible, 2 holes */
static int spnLazy; /* the current eager call may leave pending pixels pending (mode 1, an opaque span) */
static void spn_before(const r3df_poly *P, const r3df_kspan *k, int line) {
    spnKind = -1;
    if (walkTest || walkCap || line < 0 || line >= 192) return;
    if (spMode < 0) { const char *e = getenv("R3D7_MODE"); spMode = e ? atoi(e) : 0; }
    if (spFrame != r3df_st.frames) {
        spn_end_frame();
        spFrame = r3df_st.frames;
        memset(spSt, SP_CLEAR, sizeof spSt); memset(spUsed, 0, sizeof spUsed);
        for (int l = 0; l < 192; l++) for (int x = 0; x < 256; x++) spDep[l][x] = ringDep;
        spId = 0;
        if (!spAttr) { spAttr = (uint32_t *)malloc(SP_MAXID * 2 * sizeof *spAttr); spE = (int32_t *)malloc(SP_MAXID * 2 * sizeof *spE); }
    }
    spUsed[line] = 1;
    const int32_t *dp = k->dp;
    const int x0 = (int)(dp - RINGL(line).dep), n = (int)k->n;
    const int why0 = spn_why(P, k, 0), why = spn_why(P, k, (spMode & 2) != 0);
    spn.calls++; spn.px += (uint64_t)n; spn.why[why0]++; spn.whyPx[why0] += (uint64_t)n;
    for (int x = x0; x < x0 + n; x++)
        if (spSt[line][x] != SP_MAT && spDep[line][x] != dp[x - x0]) spn.badDepth++;
    /* holes: an opaque span with transparent texels whose depth is known per pixel */
    const int holes = (spMode & 4) && (why == 7 || why == 8 || why == 6) &&
        (!k->dD || ((spMode & 2) && !((k->flags & R3DF_KF_PERSP) && (k->flags & R3DF_KF_WBUF))));
    spnKind = why == 0 ? 1 : holes ? 2 : 0;
    spnWhy0 = why0;
    spnLazy = (spMode & 1) && why0 != 1 && why0 != 2 && why0 != 3 && why0 != 4; /* opaque, depth test less */
    if (spnKind == 0) {
        int prevOwn = -1;
        for (int x = x0; x < x0 + n; x++) {
            spVis[x] = 1;
            if (spSt[line][x] == SP_PEND && !spnLazy) {
                spn.matShade++;
                if (spOwn[line][x] != prevOwn) spn.matSegs++;
                prevOwn = spOwn[line][x];
                spSt[line][x] = SP_MAT;
            } else prevOwn = -1;
        }
        return;
    }
    if (spnKind == 2) {
        spn.callsH++; spn.pxH += (uint64_t)n;
        int prevOwn = -1;
        for (int x = x0; x < x0 + n; x++) {
            const int32_t d = spn_depth(k, x - x0);
            spVis[x] = !(spSt[line][x] != SP_MAT && spDep[line][x] <= d);
            if (!spVis[x]) { spn.holeSkip++; prevOwn = -1; continue; }
            spn.holeVis++;
            if (spSt[line][x] == SP_PEND && !spnLazy) {
                spn.matShade++;
                if (spOwn[line][x] != prevOwn) spn.matSegs++;
                prevOwn = spOwn[line][x];
                spSt[line][x] = SP_MAT;
            } else prevOwn = -1;
        }
        return;
    }
    const int id = spId < SP_MAXID - 1 ? ++spId : spId;
    spAttr[id * 2] = k->attr; spAttr[id * 2 + 1] = k->attrI; spE[id * 2] = x0 + k->e0; spE[id * 2 + 1] = x0 + k->e1;
    spn.callsE++; spn.pxE += (uint64_t)n;
    /* the record it would need: 0 an equal-W perspective span with T flat (the direct kernels' 32 bytes), 1 another
     * perspective span, 2 a linear one, 3 untextured, 4 a depth slope */
    spn.recCat[k->dD ? 4 : !(k->flags & R3DF_KF_ANYTEX) ? 3 : !(k->flags & R3DF_KF_PERSP) ? 2 : (k->dden == 0 && k->dT == 0) ? 0 : 1]++;
    int prevKey = -5;
    for (int x = x0; x < x0 + n; x++) {
        const int32_t d = spn_depth(k, x - x0);
        const uint8_t s = spSt[line][x];
        const int key = s == SP_PEND ? spOwn[line][x] : -(int)s - 1;
        if (key != prevKey) { spn.segTouched++; prevKey = key; }
        if (s == SP_MAT) {
            spn.matCmp++;
            if (dp[x - x0] > d) { spn.matPass++; spSt[line][x] = SP_PEND; spOwn[line][x] = id; spDep[line][x] = d; }
            else spn.matLost++;
        }
        else if (spDep[line][x] > d) {
            spn.pass++;
            if (s == SP_PEND) spn.dropped++;
            spSt[line][x] = SP_PEND; spOwn[line][x] = id; spDep[line][x] = d;
        }
        else spn.lost++;
    }
}
static void spn_after(const r3df_kspan *k, int line) {
    if (spnKind < 0) return;
    const int32_t *dp = k->dp, *cp = (const int32_t *)((const uint8_t *)k->dp + k->co);
    const uint32_t *at = (const uint32_t *)dp + 256;
    const int x0 = (int)(dp - RINGL(line).dep), n = (int)k->n;
    for (int x = x0; x < x0 + n; x++) {
        const int i = x - x0;
        if (spnKind != 1) {
            const int changed = dp[i] != (int32_t)occSnap[1][i] || cp[i] != (int32_t)occSnap[0][i] || at[i] != occSnap[2][i];
            if ((spnWhy0 == 7 || spnWhy0 == 8) && !((k->flags & R3DF_KF_PERSP) && (k->flags & R3DF_KF_WBUF) && k->dD)) {
                if ((int32_t)occSnap[1][i] > spn_depth(k, i)) { spn.texPass++; if (changed) spn.texWrote++; }
                else spn.texFail++;
            }
            if (!spVis[x]) { if (changed) spn.badDepth++; continue; } /* (a skipped pixel must not change) */
            spVis[x] = 0;
            if (spSt[line][x] == SP_CLEAR && changed) spSt[line][x] = SP_MAT;
            else if (spSt[line][x] == SP_PEND) {
                /* lazy: the depth row held the pending depth; a write changes it (it passed: old > d) */
                if (dp[i] != spDep[line][x]) { spn.lazyDrop++; spSt[line][x] = SP_MAT; }
                else spn.lazyKeep++;
            }
            continue;
        }
        if (spSt[line][x] == SP_MAT) continue;
        if (spDep[line][x] != dp[i]) spn.badDepth++;
        if (spSt[line][x] == SP_PEND) {
            const int o = spOwn[line][x];
            const uint32_t want = (x >= spE[o * 2] && x < spE[o * 2 + 1]) ? spAttr[o * 2 + 1] : spAttr[o * 2];
            if (at[i] != want) spn.badAttr++;
        }
    }
}
static void spn_print(void) {
    spn_end_frame(); spFrame = 0xFFFFFFFFu;
    if (!spn.calls) return;
    const double fr = spn.frames ? (double)spn.frames : 1.0;
    fprintf(stderr, "r3d7-spans mode=%d frames=%llu calls=%llu eligible=%llu (%.1f%%) px=%llu eligible=%llu (%.1f%%); per drawing frame: calls %.0f px %.0f\n",
        spMode, (unsigned long long)spn.frames, (unsigned long long)spn.calls, (unsigned long long)spn.callsE, 100.0 * spn.callsE / spn.calls,
        (unsigned long long)spn.px, (unsigned long long)spn.pxE, 100.0 * spn.pxE / spn.px, spn.calls / fr, spn.px / fr);
    static const char *wn[10] = { "eligible", "translucent/shadow", "mask", "equal", "hidden-only", "depth-slope", "uncached", "transparent-texels", "wrapx", "?" };
    fprintf(stderr, "r3d7-spans by rule 3 (calls/px):");
    for (int i = 0; i < 9; i++) if (spn.why[i]) fprintf(stderr, " %s=%llu/%llu", wn[i], (unsigned long long)spn.why[i], (unsigned long long)spn.whyPx[i]);
    const uint64_t saved = spn.lost + spn.matLost + spn.dropped + spn.holeSkip + spn.lazyDrop;
    const uint64_t eager = spn.px - spn.pxE - spn.holeSkip;
    fprintf(stderr, "\nr3d7-spans eligible px: lost vs clear/pending=%llu passed=%llu (overwritten while pending=%llu) over materialised: compared=%llu passed=%llu lost=%llu\n",
        (unsigned long long)spn.lost, (unsigned long long)spn.pass, (unsigned long long)spn.dropped, (unsigned long long)spn.matCmp,
        (unsigned long long)spn.matPass, (unsigned long long)spn.matLost);
    fprintf(stderr, "r3d7-spans holes: calls=%llu px=%llu skipped=%llu visited=%llu; lazy: pending px under an eager opaque span overwritten=%llu kept=%llu\n",
        (unsigned long long)spn.callsH, (unsigned long long)spn.pxH, (unsigned long long)spn.holeSkip, (unsigned long long)spn.holeVis,
        (unsigned long long)spn.lazyDrop, (unsigned long long)spn.lazyKeep);
    fprintf(stderr, "r3d7-spans opaque spans with transparent texels: px passing the depth test=%llu written=%llu (a transparent texel: %llu) failing it=%llu\n",
        (unsigned long long)spn.texPass, (unsigned long long)spn.texWrote, (unsigned long long)(spn.texPass - spn.texWrote), (unsigned long long)spn.texFail);
    fprintf(stderr, "r3d7-spans materialised px=%llu (segments %llu) shaded at the end px=%llu segments=%llu; runs at the end=%llu lines=%llu max pending segments a line=%llu\n",
        (unsigned long long)spn.matShade, (unsigned long long)spn.matSegs, (unsigned long long)spn.finalPx, (unsigned long long)spn.finalSegs,
        (unsigned long long)spn.allRuns, (unsigned long long)spn.lines, (unsigned long long)spn.maxSegs);
    fprintf(stderr, "r3d7-spans visits: today=%llu resolve=%llu (eager %llu + materialised %llu + final %llu) + compare-only %llu; saved %llu (%.1f%%); per drawing frame saved %.0f\n",
        (unsigned long long)spn.px, (unsigned long long)(eager + spn.matShade + spn.finalPx), (unsigned long long)eager, (unsigned long long)spn.matShade,
        (unsigned long long)spn.finalPx, (unsigned long long)spn.matCmp, (unsigned long long)saved, 100.0 * saved / spn.px, saved / fr);
    fprintf(stderr, "r3d7-spans per line: records(eligible)=%.2f calls=%.2f segments touched per eligible span=%.2f pending segments at the end=%.2f runs=%.2f; records eqw-flatT/persp/linear/untextured/slope=%llu/%llu/%llu/%llu/%llu\n",
        (double)spn.callsE / spn.lines, (double)spn.calls / spn.lines, spn.callsE ? (double)spn.segTouched / spn.callsE : 0.0,
        (double)spn.finalSegs / spn.lines, (double)spn.allRuns / spn.lines, (unsigned long long)spn.recCat[0], (unsigned long long)spn.recCat[1],
        (unsigned long long)spn.recCat[2], (unsigned long long)spn.recCat[3], (unsigned long long)spn.recCat[4]);
    fprintf(stderr, "r3d7-spans check: depth mismatches=%llu attribute mismatches=%llu (must be 0)\n",
        (unsigned long long)spn.badDepth, (unsigned long long)spn.badAttr);
}
#define OCC_CALL(call, P, k, line, flatz) do { occ_before(k); spn_before(P, k, line); call; occ_after(P, k, line, flatz); spn_after(k, line); } while (0)
#else
#define OCC_CALL(call, P, k, line, flatz) call
#endif

/* tests/suites/r3df (r3df_test_walk2): the kernel calls of a polygon-band recorded instead of made. One record per
 * call: which kernel, and every field that call's walker path sets for it */
#define CAP_W 30
static int capN, capMax; static int32_t capEdge = -1, capAttr = -1, capSt = -1; /* (masks: r3df_w3_lines_arm makes no edge words without edge marking, no stencil pointer without a shadow) */
static int32_t *capBuf;
static int32_t *cap_new(int kind) {
    if (capN + CAP_W > capMax) { capN = capMax + 1; return 0; }
    int32_t *o = capBuf + capN;
    capN += CAP_W;
    memset(o, 0, CAP_W * sizeof *o);
    o[0] = kind;
    return o;
}
static void cap_common(int32_t *o, const r3df_kspan *k) {
    o[1] = (int32_t)(k->dp - ringB[0].dep); o[2] = (int32_t)k->n; o[3] = k->e0 & capEdge; o[4] = k->e1 & capEdge; o[5] = (int32_t)k->attr & capAttr;
    o[6] = (int32_t)k->attrI & capAttr; o[7] = (int32_t)k->flags; o[8] = (int32_t)k->D;
#if !defined(_TINSPIRE) && !defined(NDS_TNS_PARITY)
    o[CAP_W - 1] = (int32_t)k->co; /* (wwalk2: the colour offset, rfin) */
#endif
}
static void cap_table(int kind, const r3df_kspan *k) {
    int32_t *o = cap_new(kind);
    if (!o) return;
    cap_common(o, k);
    o[9] = (int32_t)k->dD; o[10] = (int32_t)k->onlyTrans; o[11] = (int32_t)(k->st - stR[0]) & capSt;
    if (kind == 2 || (k->flags & R3DF_KF_ANYTEX)) { o[12] = k->S; o[13] = k->dS; o[14] = k->T; o[15] = k->dT; }
    if (kind == 2 || (k->flags & R3DF_KF_GOUR)) { o[16] = k->R; o[17] = k->dR; o[18] = k->G; o[19] = k->dG; o[20] = k->B; o[21] = k->dB; }
    if (kind == 1) { o[22] = k->q; o[23] = k->r; o[24] = k->den; o[25] = k->c; o[26] = k->dden; o[27] = k->m; }
}
static void cap_kernP(r3df_kspan *k) { cap_table(1, k); }
static void cap_kernL(r3df_kspan *k) { cap_table(2, k); }
static int32_t cap_dir(int kind, const r3df_kspan *k, int32_t stepQ, int32_t stepR) {
    int32_t *o = cap_new(kind);
    if (!o) return 0;
    cap_common(o, k);
    o[9] = k->S; o[10] = k->dS; o[11] = k->T; o[12] = k->q; o[13] = k->r; o[14] = k->den; o[15] = stepQ; o[16] = stepR;
    return 0;
}
static int capNoDirect; /* 1: no single-pass kernels (r3df_w3z_poly_arm leaves the flat rows to the kernel of the others) */
static int32_t cap_white8(const r3df_kspan *k, int32_t stepQ, int32_t stepR) { return cap_dir(3, k, stepQ, stepR); }
static int32_t cap_trans8(const r3df_kspan *k, int32_t stepQ, int32_t stepR) { return cap_dir(4, k, stepQ, stepR); }

/* per polygon and band: the kernels its spans are drawn by (the stepping walker's) */
typedef struct bandc { uint32_t kflagsP; r3df_kernel_fn kernP, kernL; r3df_direct_fn direct; } bandc;
R3DF_INLINE void r3df_band_consts(const r3df_poly *P, const r3df_kspan *ks, bandc *c) {
    const int wbuf = P->p->wBuffer;
    c->kflagsP = P->kflags | R3DF_KF_PERSP;
    c->kernP = P->kernP;
    c->kernL = P->kern;
    /* If r3df_kspan_poly pre-modulated the 8-bit LUT for a flat textured opaque polygon, promote KB_MOD -> KB_WHITE. */
    if (ks && ks->color == 0xFFFFFFu && P->color != 0xFFFFFFu && P->cls == R3DF_CLS_TEX_FLAT && c->kernP != r3df_k_generic &&
        !(P->kflags & (R3DF_KF_WHITE | R3DF_KF_EQUAL | R3DF_KF_UNCACHED | R3DF_KF_DECAL | R3DF_KF_TOON | R3DF_KF_HIGHL))) {
        const int fl = (P->kflags & R3DF_KF_FLIP) != 0;
        c->kflagsP |= R3DF_KF_WHITE;
        c->kernL = r3df_ktab[R3DF_KB_WHITE][0][0][fl];
        c->kernP = r3df_ktab[R3DF_KB_WHITE][0][wbuf ? 2 : 1][fl];
    }
    c->direct = 0;
    const uint32_t f = c->kflagsP;
    int dk = 0; /* 1: the white single-pass kernel's polygon, 2: the translucent one's */
    if (!wbuf) {
        if ((f & (R3DF_KF_WHITE | R3DF_KF_TEX8 | R3DF_KF_FLIP | R3DF_KF_TRANS | R3DF_KF_EQUAL | R3DF_KF_WRAPX |
                  R3DF_KF_UNCACHED | R3DF_KF_TEX32 | R3DF_KF_DECAL | R3DF_KF_TOON | R3DF_KF_HIGHL | R3DF_KF_GOUR |
                  R3DF_KF_MASK | R3DF_KF_SHADOW)) == (R3DF_KF_WHITE | R3DF_KF_TEX8))
            dk = 1;
        else if (ks && ks->color == 0xFFFFFFu &&
            (f & (R3DF_KF_TRANS | R3DF_KF_BLEND | R3DF_KF_NEWD | R3DF_KF_TEX8 | R3DF_KF_FLIP | R3DF_KF_GOUR |
                  R3DF_KF_EQUAL | R3DF_KF_WRAPX | R3DF_KF_UNCACHED | R3DF_KF_TEX32 | R3DF_KF_DECAL | R3DF_KF_TOON |
                  R3DF_KF_HIGHL | R3DF_KF_MASK | R3DF_KF_SHADOW)) == (R3DF_KF_TRANS | R3DF_KF_BLEND | R3DF_KF_TEX8))
            dk = 2;
    }
    if (__builtin_expect(walkCap, 0)) {
        c->kernP = cap_kernP; c->kernL = cap_kernL;
        if (dk) c->direct = dk == 1 ? cap_white8 : cap_trans8;
        return;
    }
#if defined(__arm__)
    if (dk && r3df_use_asm) c->direct = dk == 1 ? r3df_white8_eqw_flatzt_arm : r3df_trans8_eqw_flatzt_arm;
#endif
}

#if defined(__arm__) && !R3DF_COUNTING
/* On a flat textured quad, opposite Y-major sides often have identical W/Z/T
 * endpoints and a constant S offset. Their interpolation is then identical
 * at each line (up to that S offset). The right edge only supplies X.
 * Return the first line that requires the general walker. */
static __attribute__((noinline)) int r3df_shared_rows(const eside edges[2], sidev sides[2],
    int l0, int n, const r3df_poly *P, r3df_kspan *k, uint32_t baseAttr, uint32_t flags, int kind) {
    /* kind: bit 0 the white kernel's polygon (else the translucent one's), bit 1 the tests' recording kernels
     * (an int, not the function: the band walker's frame instance passes a value it holds, rfin) */
    const r3df_direct_fn direct = (kind & 2) ? ((kind & 1) ? cap_white8 : cap_trans8) :
        (kind & 1) ? r3df_white8_eqw_flatzt_arm : r3df_trans8_eqw_flatzt_arm;
    const eside *left = edges, *right = edges + 1;
    if (left->xattr || right->xattr || left->kH || right->kH ||
        left->xe1 != right->xe1 || left->xe2 != right->xe2 ||
        left->w0 != right->w0 || left->w1 != right->w1)
        return 0;
    const r3d_vertex *a = left->p0, *b = left->p1, *c = right->p0, *d = right->p1;
    const int ds = c->s - a->s;
    if (a->z != c->z || b->z != d->z || a->t != c->t || b->t != d->t || d->s - b->s != ds)
        return 0;

    k->dS = ds * 16;
    k->q = k->r = 0;
    k->flags = flags | R3DF_KF_NOEND;
    for (int i = 0; i < n; i++) {
        const int line = l0 + i;
        const uint32_t x = sides[0].lo[i], last = sides[1].lo[i];
        if (last < x || last >= 256) return i;
        const uint32_t width = last - x + 1, w = (uint32_t)sides[0].w[i];
        if (!(w & 0x7f) || (uint64_t)w * width >= (1u << 23)) return i;
        stClear[line] = 0;
        if (x < lnR[line].lo) lnR[line].lo = (uint8_t)x;
        if (last > lnR[line].hi1) lnR[line].hi1 = (uint8_t)last;
        k->S = sides[0].s[i] * 4096;
        k->T = sides[0].t[i] * 4096;
        k->D = (uint32_t)sides[0].z[i] << 8;
        k->dp = DEPR(line) + x; k->co = coLine[line];
        k->n = width;
        k->den = (int32_t)width;
        const int horizontal = line == P->top || line == P->bot - 1 || width <= 2;
        k->attr = baseAttr | R3DF_BIT(14);
        k->attrI = horizontal ? k->attr : baseAttr;
        k->e0 = horizontal ? 0 : 1;
        k->e1 = horizontal ? (int32_t)width : (int32_t)width - 1;
        direct(k, r3df_eqw_q[width], r3df_eqw_r[width]);
    }
    return n;
}
#endif

#if R3DF_COUNTING
/* counting builds: the lines r3df_shared_rows would take (its conditions, nothing drawn) */
static int r3df_shared_count(const eside edges[2], const sidev sides[2], int n) {
    const eside *left = edges, *right = edges + 1;
    if (left->xattr || right->xattr || left->kH || right->kH || left->xe1 != right->xe1 || left->xe2 != right->xe2 ||
        left->w0 != right->w0 || left->w1 != right->w1) return 0;
    const r3d_vertex *a = left->p0, *b = left->p1, *c = right->p0, *d = right->p1;
    const int ds = c->s - a->s;
    if (a->z != c->z || b->z != d->z || a->t != c->t || b->t != d->t || d->s - b->s != ds) return 0;
    for (int i = 0; i < n; i++) {
        const uint32_t x = sides[0].lo[i], last = sides[1].lo[i];
        if (last < x || last >= 256) return i;
        const uint32_t width = last - x + 1, w = (uint32_t)sides[0].w[i];
        if (!(w & 0x7f) || (uint64_t)w * width >= (1u << 23)) return i;
    }
    return n;
}
#endif

/* one polygon over lines [la, lb) of a band: the frame's instance and the unit tests' (r3df_band_body.h) */
#define BP_NAME r3df_band_poly
#define BP_TEST 0
#include "r3df_band_body.h"
#define BP_NAME r3df_band_poly_test
#define BP_TEST 1
#include "r3df_band_body.h"

/* ---- the stepping walker (r3d6) --------------------------------------------------------------------------------
 * The band walker above makes each side's values for a segment's lines in arrays (one pass per value, 2.3 KB of
 * stack) and merges the two sides in a line loop that serves every kind of side and span: 473 instructions a
 * polygon-line on Twinleaf outside the kernels. This one keeps a side as stepped state (116 bytes) and makes a
 * line from it in one pass, for the polygons and sides Platinum's scenes are made of: flat-shaded polygons that
 * are not shadows or wireframes, sides that are Y-major or vertical, vertices on the screen's coordinate range.
 * Everything else is the band walker's, from the line where this one stops (it restarts its vertex walk there), so
 * every kernel is called with the values the band walker would have given it.
 *
 * What a line needs from a side whose edge is a -> b (a.y <= line < b.y, K = b.y - a.y, k = line - a.y):
 *   X     (a.x << 6) + floor(D k / K) >> 6, D = (b.x - a.x) << 6          (a.x <= b.x: interpolateLinear)
 *         (a.x << 6) - floor(D k / K) - 1 >> 6, D = (a.x - b.x) << 6      (a.x > b.x: interpolateLinRev)
 *   Z     a.z + floor(D k / K) (a.z <= b.z) or b.z + floor(D (K - k) / K) = a.z - ceil(D k / K) (a.z > b.z)
 *   W, S, T of a linear edge (equal W with bits 1-7 clear): W; S and T as Z, from a.s, b.s and a.t, b.t
 *   W, S, T of any other edge: v0 + ((v1 - v0) * f >> 9) with the 9-bit factor
 *         f = floor(512 A k / (B (K - k) + wa k)), A = w0 >> 1, B = w1 >> 1, wa = A + (w0 odd and w1 even)
 * The quotients are stepped with their remainders:
 *   floor(D k / K): D k = q K + r, 0 <= r < K. With D = Q K + R: D (k + 1) = (q + Q) K + (r + R), and r + R < 2 K,
 *         so q += Q, r += R, and one carry (r -= K, q++) restores the invariant. The value is the same integer
 *         as the division's, on every line.
 *   ceil(D k / K) = floor((D k + K - 1) / K): the same step from r = K - 1 at k = 0.
 *   f:    N = 512 A k and den = B (K - k) + wa k are linear in k; q = floor(N / den) is kept with r = N - q den:
 *         den += wa - B, r += 512 A - q (wa - B) (the same q against the new N and den), then q moves by a guess m
 *         (r -= m den) and is corrected one at a time until 0 <= r < den, m following. Any guess gives
 *         floor(N / den); with m the mean step 512 / K at the start and the last step after, every intermediate
 *         fits 31 bits under r3df_factor_run's conditions (A K < 2^21, B and wa < 2^16, K < 512): N and q den are
 *         below 2^30, and m den is within the last step's N - N' + den + 512 |wa - B|. den >= wa k >= k > 0 for
 *         k >= 1 (A != 0), and N / den <= 512 A k / (wa k) <= 512: the clamp to 512 does nothing. Equal W
 *         (A = B = wa, r3df_factor_run's floor(512 k / K)) is the same quotient: 512 A k / (A K).
 * The conditions under which r3df_lin_run and r3df_factor_run step (and NooDS's u32 products do not wrap) are
 * checked when a side is made (r3df_w2_side_x, r3df_w2_side_vals); a side that fails them stops the walker.
 * A line is then r3df_band_poly's line body with x1 == x2 and x3 == x4 (no X-major side) and k0 == 0 (hidden
 * edges only clip the right end). Two sides with the same Y range, W, Z and T at both ends and S apart by a
 * constant have the same values on every line (S apart by that constant): the right side then only steps X (what
 * r3df_shared_rows found from the arrays).
 * On the calculator the lines are made in assembler (r3df_w2_lines_arm, r3df_arm.S: the same line body, the state
 * in the same structure) for textured Z-buffered polygons, and r3df_w2_band_arm is only the set-up around it:
 * every other polygon, and every line the assembler does not make, is the band walker's there (the C line body
 * below is no faster than the band walker; it is the PC build's and the unit tests' reference for the assembler). */
int r3df_walk2 = 1;
static long w2AsmMade; /* (tests: the lines the assembler made) */

/* a stepped value: v, the remainder minus K (a carry when it reaches 0), D % K, K, the steps without and with a carry */
typedef struct w2step { int32_t v, r, R, K, d0, d1; } w2step;
typedef struct w2side {
    w2step x, z;
    union {
        struct { w2step s, t; } l;                                          /* mode 0: W constant, S and T stepped */
        struct { int32_t q, r, den, m, dd, A9, w0, dw, s0, ds, t0, dt; } f;  /* mode 2: from the factor q */
    } u;
    int32_t w0, mode, full;
    const r3d_vertex *a, *b;
} w2side;
/* a polygon-band's walk (the assembler's argument) */
typedef struct w2a {
    w2side S[2];
    r3df_kspan *k;
    int32_t l, le;           /* the next line, the end of the segment (one pair of sides) */
    uint32_t attrI;          /* the interior attribute word */
    int32_t top, botm1;      /* the polygon's first and last lines: all edge */
    uint32_t fl;             /* W2F_* */
    lnrange *lnbase;         /* lnR */
    int32_t *dprow;          /* RINGL(l).dep */
    uint8_t *stbase;         /* stR[0] */
    const uint32_t *rcp;     /* rcp32 */
    const uint16_t *eqwq;    /* r3df_eqw_q */
    uint32_t flags, flagsL;  /* kflagsP | R3DF_KF_NOEND; the same without R3DF_KF_PERSP (linear spans) */
    r3df_kernel_fn kernP, kernL;
    r3df_direct_fn direct;
    int32_t dsc;             /* shared sides: S apart by this */
    const intptr_t *coline;  /* coLine (the colour's offset per line, rfin) */
} w2a;
enum { W2F_SHARED = 1, W2F_LINL = 2, W2F_LINR = 4, W2F_NODIRECT = 8, W2F_FAR = 16 /* R3DF_CUT_FAR >> 1 */ };
#if defined(__arm__)
_Static_assert(sizeof(w2side) == 116 && offsetof(w2side, z) == 24 && offsetof(w2side, u) == 48 && offsetof(w2side, u.f.w0) == 72 &&
    offsetof(w2side, u.l.t) == 72 && offsetof(w2side, w0) == 96 &&
    offsetof(w2a, k) == 232 && offsetof(w2a, l) == 236 && offsetof(w2a, le) == 240 && offsetof(w2a, attrI) == 244 &&
    offsetof(w2a, top) == 248 && offsetof(w2a, botm1) == 252 && offsetof(w2a, fl) == 256 && offsetof(w2a, lnbase) == 260 &&
    offsetof(w2a, dprow) == 264 && offsetof(w2a, stbase) == 268 && offsetof(w2a, rcp) == 272 && offsetof(w2a, eqwq) == 276 &&
    offsetof(w2a, flags) == 280 && offsetof(w2a, flagsL) == 284 && offsetof(w2a, kernP) == 288 && offsetof(w2a, kernL) == 292 &&
    offsetof(w2a, direct) == 296 && offsetof(w2a, dsc) == 300 && offsetof(w2a, coline) == 304 && sizeof(lblk) == 3104 && sizeof(lnrange) == 4 &&
    offsetof(lnrange, lo) == 2 && offsetof(lnrange, hi1) == 3 && sizeof(stR[0]) == 256 && RING == 64 &&
    offsetof(r3df_kspan, onlyTrans) == 176 && offsetof(r3df_kspan, st) == 80 && offsetof(r3df_kspan, co) == 188 &&
    offsetof(r3df_kspan, over) == 192 && W2F_FAR == R3DF_CUT_FAR >> 1, "r3df_w2_lines_arm's offsets (r3df_arm.S)");
int r3df_w2_lines_arm(w2a *c);
#define W2_ASM (!R3DF_COUNTING)
#else
#define W2_ASM 0
#endif

#define W2_STEP(st) do { int32_t r_ = (st).r + (st).R, d_ = (st).d0; if (r_ >= 0) { r_ -= (st).K; d_ = (st).d1; } \
                         (st).r = r_; (st).v += d_; } while (0)

/* v1 + floor(D k / K) (dir 0), v1 - floor(D k / K) (dir 1) or v1 - ceil(D k / K) (dir 2) at k; D K < 2^32 */
static void r3df_w2_step_init(w2step *st, uint32_t v1, uint32_t D, int dir, uint32_t K, uint32_t k, rcp rK) {
    st->K = (int32_t)K;
    if (!D) { st->v = (int32_t)v1; st->r = -1; st->R = 0; st->d0 = st->d1 = 0; return; }
    const uint32_t Q = rdiv(rK, D), R = D - Q * K;
    uint32_t q = 0, r = 0;
    if (k) { const uint32_t t = D * k; q = rdiv(rK, t); r = t - q * K; }
    if (dir == 2) { if (r) { q++; r--; } else r = K - 1; }
    st->R = (int32_t)R;
    st->r = (int32_t)r - (int32_t)K;
    if (dir) { st->v = (int32_t)(v1 - q); st->d0 = -(int32_t)Q; st->d1 = -(int32_t)Q - 1; }
    else { st->v = (int32_t)(v1 + q); st->d0 = (int32_t)Q; st->d1 = (int32_t)Q + 1; }
}

/* a side r3df_side_x's stepped Y-major form applies to: every coordinate in 0..511 (a.y >= 0 as r3df_lin_run
 * asks, no u32 product of the formulas wraps, a span is at most 512 wide: rcp32's range), not X-major */
R3DF_INLINE int w2_side_ok(const r3d_vertex *a, const r3d_vertex *b) {
    if (((uint32_t)a->y | (uint32_t)b->y | (uint32_t)a->x | (uint32_t)b->x) > 511u) return 0;
    return abs(b->x - a->x) <= b->y - a->y;
}
/* the side's X at `line` */
static void r3df_w2_side_x(w2side *S, const r3d_vertex *a, const r3d_vertex *b, int line) {
    S->a = a; S->b = b;
    const int32_t dy = b->y - a->y, dx = b->x - a->x;
    r3df_w2_step_init(&S->x, ((uint32_t)a->x << 6) - (uint32_t)(dx < 0), (uint32_t)abs(dx) << 6, dx < 0, (uint32_t)dy,
        (uint32_t)(line - a->y), rcp_make((uint32_t)dy));
}

/* the side's Z, W, S, T at `line` (r3df_side_values for a Y-attribute side of a flat polygon): 0 when one of its
 * per-line formulas applies instead of a stepped one */
static int r3df_w2_side_vals(w2side *S, const r3df_poly *P, int line, int tex) {
    const r3d_poly *p = P->p;
    const r3d_vertex *a = S->a, *b = S->b;
    const uint32_t K = (uint32_t)S->x.K, k = (uint32_t)(line - a->y);
    const rcp rK = rcp_make(K);
    if (!p->wBuffer) {
        const uint32_t z1 = (uint32_t)a->z, z2 = (uint32_t)b->z, D = z1 <= z2 ? z2 - z1 : z1 - z2;
        if (((uint64_t)D * K) >> 32) return 0;
        r3df_w2_step_init(&S->z, z1, D, z1 <= z2 ? 0 : 2, K, k, rK);
    }
    else S->z.v = 0;
    uint32_t w0, w1;
    if (p->wShift >= 0) { w0 = (uint32_t)a->w >> p->wShift; w1 = (uint32_t)b->w >> p->wShift; }
    else { w0 = (uint32_t)a->w << -p->wShift; w1 = (uint32_t)b->w << -p->wShift; }
    const int32_t s0 = a->s, ds = tex ? b->s - s0 : 0, t0 = a->t, dt = tex ? b->t - t0 : 0;
    const int32_t dw = (int32_t)(w1 - w0);
    S->w0 = (int32_t)w0;
    if ((w0 == w1 && !(w0 & 0xFE)) || (!dw && !ds && !dt)) {
        /* a linear edge (interpolateLinear of S + 0xFFFF and T + 0xFFFF, less 0xFFFF), or nothing varies */
        S->mode = 0;
        r3df_w2_step_init(&S->u.l.s, (uint32_t)s0, (uint32_t)abs(ds), ds >= 0 ? 0 : 2, K, k, rK);
        r3df_w2_step_init(&S->u.l.t, (uint32_t)t0, (uint32_t)abs(dt), dt >= 0 ? 0 : 2, K, k, rK);
        return 1;
    }
    const uint32_t wa = (w0 >> 1) + ((w0 & 1) && !(w1 & 1)), A = w0 >> 1, B = w1 >> 1;
    if (!(K < 512 && A * K < (1u << 21) && B < (1u << 16) && wa < (1u << 16) && A != 0 && !(B == 0 && wa == 0))) return 0;
    S->mode = 2;
    S->u.f.w0 = (int32_t)w0; S->u.f.dw = dw; S->u.f.s0 = s0; S->u.f.ds = ds; S->u.f.t0 = t0; S->u.f.dt = dt;
    S->u.f.dd = (int32_t)wa - (int32_t)B; S->u.f.A9 = (int32_t)(A << 9);
    S->u.f.m = (int32_t)(rcp32[K] >> 23);
    if (!k) { S->u.f.q = 0; S->u.f.r = 0; S->u.f.den = (int32_t)(B * K); }
    else {
        const uint32_t den = B * (K - k) + wa * k, num = (A << 9) * k, q = r3df_udiv(num, den);
        S->u.f.q = (int32_t)q; S->u.f.r = (int32_t)(num - q * den); S->u.f.den = (int32_t)den;
    }
    return 1;
}

/* the side's values to the next line */
R3DF_INLINE void w2_vals_step(w2side *S, int zbuf) {
    if (zbuf) W2_STEP(S->z);
    if (S->mode == 2) {
        int32_t q = S->u.f.q, m = S->u.f.m, den = S->u.f.den + S->u.f.dd, r = S->u.f.r + S->u.f.A9 - q * S->u.f.dd;
        q += m; r -= m * den;
        if (r >= den) { do { q++; m++; r -= den; } while (r >= den); }
        else if (r < 0) { do { q--; m--; r += den; } while (r < 0); }
        S->u.f.q = q; S->u.f.m = m; S->u.f.den = den; S->u.f.r = r;
        return;
    }
    W2_STEP(S->u.l.s);
    W2_STEP(S->u.l.t);
}
R3DF_INLINE void w2_vals(const w2side *S, int32_t *w, int32_t *s, int32_t *t) {
    if (S->mode == 0) { *w = S->w0; *s = S->u.l.s.v; *t = S->u.l.t.v; }
    else {
        const int32_t f = S->u.f.q;
        *w = S->u.f.w0 + ((S->u.f.dw * f) >> 9); *s = S->u.f.s0 + ((S->u.f.ds * f) >> 9); *t = S->u.f.t0 + ((S->u.f.dt * f) >> 9);
    }
}

static void w2_test_line(const r3df_poly *P, int l, uint32_t d3, const espan *e, int vis);

/* the polygon's lines [la, lb) of a band; returns the first line it did not make (lb: all made). `how`: 0 the C
 * line body, 1 the same compared with the per-line walk instead of drawn (tests), 2 the assembler's lines only */
R3DF_INLINE int w2_run(const r3df_poly *P, int la, const int lb, uint32_t d3, r3df_kspan *k, const int how) {
    const int test = how == 1;
    const r3d_poly *polygon = P->p;
    const r3d_vertex *vt = P->ctx->verts + polygon->vertices;
    const int size = polygon->size;
    /* a crossed quad: vertices 2 and 3 change places (r3df_walk_init) */
    const int cx = polygon->crossed;
#define W2_VT(i) (&vt[(i) ^ (((i) >> 1) & cx)])
    int start = 0;
    for (int i = 1; i < size; i++) if (W2_VT(start)->y > W2_VT(i)->y) start = i;
    int v0 = start, v1 = start + 1 == size ? 0 : start + 1, v2 = start, v3 = start == 0 ? size - 1 : start - 1;
    bandc bc;
    r3df_band_consts(P, k, &bc);
    const int tex = (P->kflags & R3DF_KF_ANYTEX) != 0, trans = P->trans, wbuf = polygon->wBuffer;
    const int edgeMark = (d3 & R3DF_BIT(5)) != 0, top = P->top, botm1 = P->bot - 1;
    const int allTrans = trans && polygon->alpha < 31 && (d3 & R3DF_BIT(3)); /* (not a shadow: r3df_band_poly's rule) */
    const int transOK = !trans || allTrans;
    const uint32_t attrI = ((uint32_t)polygon->fog << 13) | polygon->id;
    const uint32_t kflagsP = bc.kflagsP;
    w2a A;
    w2side *const S = A.S;
    S[0].a = S[0].b = S[1].a = S[1].b = 0;
    S[1].full = 0;
#if W2_ASM
    if (how == 2) {
        A.k = k; A.top = top; A.botm1 = botm1; A.attrI = attrI; A.lnbase = lnR; A.stbase = stR[0]; A.rcp = rcp32;
        A.eqwq = r3df_eqw_q; A.flags = kflagsP | R3DF_KF_NOEND; A.flagsL = (kflagsP & ~R3DF_KF_PERSP) | R3DF_KF_NOEND;
        A.kernP = bc.kernP; A.kernL = bc.kernL; A.direct = bc.direct; A.coline = coLine;
    }
#endif
    for (int l = la; l < lb; ) {
        /* drawPolygon's vertex walk (r3df_vwalk); a chain that comes round to the top vertex is the band walker's */
        while (W2_VT(v1)->y <= l) { v0 = v1; v1 = v1 + 1 == size ? 0 : v1 + 1; if (v0 == start) return l; }
        while (W2_VT(v3)->y <= l) { v2 = v3; v3 = v3 == 0 ? size - 1 : v3 - 1; if (v2 == start) return l; }
        const r3d_vertex *aL = W2_VT(v0), *bL = W2_VT(v1), *aR = W2_VT(v2), *bR = W2_VT(v3);
        if (polygon->clockwise) { const r3d_vertex *t = aL; aL = aR; aR = t; t = bL; bL = bR; bR = t; }
        int le = bL->y < bR->y ? bL->y : bR->y;
        if (le > lb) le = lb;
        const int chgL = S[0].a != aL || S[0].b != bL, chgR = S[1].a != aR || S[1].b != bR || (chgL && aR->x == bR->x);
        if ((chgL && !w2_side_ok(aL, bL)) || (chgR && !w2_side_ok(aR, bR))) return l;
        if (chgL) { r3df_w2_side_x(&S[0], aL, bL, l); if (!r3df_w2_side_vals(&S[0], P, l, tex)) return l; }
        const int32_t dsc = aR->s - aL->s;
        const int shared = aL->y == aR->y && bL->y == bR->y && aL->w == aR->w && bL->w == bR->w && aL->z == aR->z &&
            bL->z == bR->z && aL->t == aR->t && bL->t == bR->t && bR->s - bL->s == dsc;
        if (chgR) {
            r3df_w2_side_x(&S[1], aR, bR, l);
            /* the vertical right edge rule (r3df_side_x) */
            if (aR->x == bR->x && (aL->x != bL->x || aL->x != aR->x) && aR->x > 0) S[1].x.v -= 64;
            S[1].full = 0;
        }
        if (shared) S[1].full = 0;
        else if (!S[1].full) { if (!r3df_w2_side_vals(&S[1], P, l, tex)) return l; S[1].full = 1; }
        const int clipR = !edgeMark && !allTrans && aR->x != bR->x; /* the hidden right edge pixel */
        /* the assembler's lines: a textured Z-buffered polygon, no hidden pixel, no span with W * width >= 2^23
         * (W below 2^15 at both ends of both sides, so between them on every line; it does not make spans wider
         * than 256) */
        int asmSeg = tex && !wbuf && !clipR;
        if (asmSeg) {
            uint32_t mw = (uint32_t)S[0].w0 | (S[0].mode ? (uint32_t)(S[0].u.f.w0 + S[0].u.f.dw) : 0);
            if (!shared) mw |= (uint32_t)S[1].w0 | (S[1].mode ? (uint32_t)(S[1].u.f.w0 + S[1].u.f.dw) : 0);
            asmSeg = mw < 0x8000;
        }
        R3DF_CNT(r3df_st.w2Lines[asmSeg ? 4 : 5] += (uint32_t)(le - l));
#if W2_ASM
        if (how == 2) {
            if (!asmSeg) return l;
            for (int i = l; i < le; i++) stClear[i] = 0;
            A.l = l; A.le = le; A.dprow = RINGL(l).dep; A.dsc = dsc;
            A.fl = (shared ? W2F_SHARED : S[1].mode ? 0 : W2F_LINR) | (S[0].mode ? 0 : W2F_LINL) | (bc.direct ? 0 : W2F_NODIRECT) | (r3df_cuts & R3DF_CUT_FAR) >> 1;
            const int l0 = l;
            l = r3df_w2_lines_arm(&A);
            if (walkCap) w2AsmMade += l - l0;
            if (l < le) return l; /* a line it does not make */
            continue;
        }
#endif
        for (;;) {
            const uint32_t xl = (uint32_t)S[0].x.v >> 6, xr = (uint32_t)S[1].x.v >> 6;
            if (xl > xr) return l; /* the sides cross */
            int32_t wl, sl, tl, wr, sr, tr, zl = S[0].z.v, zr;
            w2_vals(&S[0], &wl, &sl, &tl);
            if (shared) { wr = wl; sr = sl + dsc; tr = tl; zr = zl; }
            else { zr = S[1].z.v; w2_vals(&S[1], &wr, &sr, &tr); }
            if (test) {
                espan e;
                e.x1 = e.x2 = (int)xl; e.x3 = (int)xr; e.x4 = (int)xr + 1;
                e.x1e = (int)xl; e.x4e = (!edgeMark && aR->x != bR->x) ? (xr > xl ? (int)xr : (int)xl + 1) : (int)xr + 1;
                e.horizontal = l == top || l == botm1;
                e.we[0] = wl; e.we[1] = wr; e.ze[0] = zl; e.ze[1] = zr; e.se[0] = sl; e.se[1] = sr; e.te[0] = tl; e.te[1] = tr;
                e.re[0] = e.re[1] = e.ge[0] = e.ge[1] = e.be[0] = e.be[1] = 0;
                w2_test_line(P, l, d3, &e, xl < 256);
            }
            else {
                stClear[l] = 0;
                if (xl < 256) {
                    /* r3df_band_poly's line body for x1 == x2 == xl, x3 == x4 == xr */
                    const uint32_t we0 = (uint32_t)wl, we1 = (uint32_t)wr, W = xr + 1 - xl;
                    const int va = (int)xl;
                    int vb = xr + 1 < 256 ? (int)xr + 1 : 256;
                    const int xend = vb;
                    if (clipR) { const int x4e = xr > xl ? (int)xr : (int)xl + 1; if (x4e < vb) vb = x4e; }
                    const int lin = we0 == we1 && !(we0 & 0x7F);
                    if (!(transOK || vb == xend)) return l;
                    if (!lin && (!(wl | wr) || (uint64_t)(we0 > we1 ? we0 : we1) * W >= (1u << 23))) return l;
                    R3DF_CNT(r3df_st.polyLines++);
                    R3DF_CNT(r3df_st.spans++);
                    R3DF_CNT(r3df_st.classSpans[P->cls]++);
                    R3DF_CNT(r3df_st.classPx[P->cls] += (uint32_t)(vb - va));
                    R3DF_CNT(cntDrawn |= 1u << (l % BAND));
                    if (va < lnR[l].lo) lnR[l].lo = (uint8_t)va;
                    if (vb - 1 > lnR[l].hi1) lnR[l].hi1 = (uint8_t)(vb - 1);
                    const uint32_t kn = (uint32_t)(vb - va);
                    const uint32_t kattr = attrI | R3DF_BIT(14);
                    uint32_t kattrI = attrI;
                    int32_t e0 = 1, e1 = (int32_t)(xr - xl);
                    if (l == top || l == botm1 || xr <= xl + 1) { kattrI = kattr; e0 = 0; e1 = (int32_t)kn; }
                    const int slot = (int)RSLOT(l);
                    if (!lin) {
                        uint32_t D, dD;
                        if (wbuf) { D = we0 << 8; dD = we1 - we0; }
                        else {
                            const int32_t dzv = (int32_t)((uint32_t)zr - (uint32_t)zl);
                            D = (uint32_t)zl << 8; dD = 0;
                            if (dzv) dD = (uint32_t)ceil_step(dzv, rcp_make(W), 8);
                        }
                        int32_t den, cc;
                        const int32_t dden = wl - wr;
                        if (!dden) {
                            den = (int32_t)W; cc = 256;
                            if (bc.direct && !dD && tl == tr && e0 <= e1) {
                                k->S = (int32_t)((uint32_t)sl << 12); k->dS = (int32_t)((uint32_t)(sr - sl) << 4); k->T = (int32_t)((uint32_t)tl << 12);
                                k->e0 = e0; k->e1 = e1; k->n = kn;
                                k->dp = RINGL(slot).dep + va; k->co = coLine[l];
                                k->D = D;
                                k->q = 0; k->r = 0; k->den = den;
                                k->flags = kflagsP | R3DF_KF_NOEND;
                                k->attrI = kattrI; k->attr = kattr;
#if defined(__arm__)
                                const int32_t stepQ = W <= 256 ? r3df_eqw_q[W] : 0, stepR = W <= 256 ? r3df_eqw_r[W] : 256;
#else
                                const int32_t stepQ = W <= 256 ? (int32_t)(256u / W) : 0, stepR = W <= 256 ? (int32_t)(256u % W) : 256;
#endif
                                R3DF_CNT(r3df_st.w2Lines[0]++);
                                bc.direct(k, stepQ, stepR);
                                goto next;
                            }
                        }
                        else { den = (int32_t)((uint32_t)wr * W); cc = wl << 8; }
                        const int32_t m = W < 2 ? 0 : (int32_t)(rcp32[W] >> 24); /* (W <= 512) */
                        if (tex) {
                            k->S = (int32_t)((uint32_t)sl << 12); k->dS = (int32_t)((uint32_t)(sr - sl) << 4);
                            k->T = (int32_t)((uint32_t)tl << 12); k->dT = (int32_t)((uint32_t)(tr - tl) << 4);
                        }
                        k->e0 = e0; k->e1 = e1; k->n = kn;
                        k->dp = RINGL(slot).dep + va; k->st = stR[slot] + va; k->co = coLine[l];
                        k->D = D; k->dD = dD;
                        k->q = 0; k->r = 0; k->den = den; k->dden = dden; k->m = m;
                        k->c = cc;
                        k->flags = kflagsP | R3DF_KF_NOEND;
                        k->onlyTrans = 0; k->attrI = kattrI; k->attr = kattr;
                        R3DF_CNT(r3df_st.w2Lines[1]++);
                        OCC_CALL(bc.kernP(k), P, k, l, !dD);
                    }
                    else {
                        const rcp rw = rcp_make(W);
                        if (wbuf) { k->D = we0 << 8; k->dD = 0; }
                        else {
                            const int32_t dzv = (int32_t)((uint32_t)zr - (uint32_t)zl);
                            k->D = (uint32_t)zl << 8; k->dD = 0;
                            if (dzv) k->dD = (uint32_t)ceil_step(dzv, rw, 8);
                        }
                        if (tex) {
                            const int32_t dS = ceil_step(sr - sl, rw, 12), dT = ceil_step(tr - tl, rw, 12);
                            k->S = (int32_t)((uint32_t)sl << 12); k->dS = dS; k->T = (int32_t)((uint32_t)tl << 12); k->dT = dT;
                        }
                        else { k->S = k->T = 0; k->dS = k->dT = 0; }
                        k->R = k->G = k->B = 0; k->dR = k->dG = k->dB = 0;
                        k->e0 = e0; k->e1 = e1; k->n = kn;
                        k->dp = RINGL(slot).dep + va; k->st = stR[slot] + va; k->co = coLine[l];
                        k->flags = (kflagsP & ~R3DF_KF_PERSP) | R3DF_KF_NOEND;
                        k->onlyTrans = 0; k->attrI = kattrI; k->attr = kattr;
                        R3DF_CNT(r3df_st.w2Lines[2]++);
                        OCC_CALL(bc.kernL(k), P, k, l, !k->dD);
                    }
                }
                else { R3DF_CNT(r3df_st.polyLines++); R3DF_CNT(r3df_st.w2Lines[3]++); }
            }
        next:
            l++;
            if (l >= lb) return lb;
            W2_STEP(S[0].x);
            W2_STEP(S[1].x);
            w2_vals_step(&S[0], !wbuf);
            if (!shared) w2_vals_step(&S[1], !wbuf);
            if (l >= le) break;
        }
    }
    return lb;
}

static __attribute__((noinline)) int r3df_w2_band(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) {
    return w2_run(P, la, lb, d3, k, 0);
}
#if W2_ASM
static __attribute__((noinline)) int r3df_w2_band_arm(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) {
    return w2_run(P, la, lb, d3, k, 2);
}
#endif
/* the polygon-lines (heights on the screen) of the frame's assembler polygons (counted by w2_asm_flags: the
 * wireframes and crossed triangles it also counts only move the frame's choice, never a picture) */
static int32_t w2Share; /* (every sorted polygon's: r3df_polylines, EXP-0118) */
/* the stepping walker's polygons: bit 0 the C body's (flat-shaded, not a wireframe, not a shadow or its mask;
 * crossed ones only as quads: its vertex order), bit 1 the assembler's (those textured and Z-buffered) */
R3DF_INLINE int w2_bits(const r3d_poly *p, int flat, int tex) {
    const int c = flat && p->alpha != 0 && p->mode != 3 && (!p->crossed || p->size == 4);
    return c | (c && tex && !p->wBuffer ? 2 : 0);
}
/* w2_bits' bit 1 is w2_asm_flags && w2_asm_rest: the first from the classified flags (GOUR is !flat, MASK and SHADOW
 * are mode 3, WBUF is wBuffer, ANYTEX a texture format: r3df_classify), the rest from the polygon (rfin: nothing
 * made per polygon in a frame without the walker beyond w2_asm_flags for the share; W-buffered polygons, all of
 * MKDS's, and Gouraud ones, most of NSMB's, are out at its first test) */
R3DF_INLINE int w2_asm_flags(uint32_t f) {
    return !(f & (R3DF_KF_WBUF | R3DF_KF_GOUR | R3DF_KF_MASK | R3DF_KF_SHADOW)) && (f & R3DF_KF_ANYTEX);
}
R3DF_INLINE int w2_asm_rest(const r3d_poly *p) { return p->alpha != 0 && (!p->crossed || p->size == 4); }
/* which polygons the frame's walker takes: 1 the C body's (w2_bits bit 0), 2 the assembler's (P->w2), 0 none. The
 * assembler's only in a frame where they hold at least half of the polygon-lines: where they are few (NSMB: the
 * frame is Gouraud polygons and a few flat ones) two walkers taking turns cost more instruction fetches than the
 * stepping saves (NSMB World 1-1 measured: the rasteriser +13% cycles, 2,455 more fetch misses a frame). EXP-0118:
 * the set-up has the frame's polygon-lines (r3df_polylines) from its line ranges; the polygons are read here, to mark
 * them, only in a frame the walker runs in */
static int r3df_w2_mask(int nSorted) {
    if (!(W2_ASM && r3df_use_asm)) return 1;
    if (r3df_walk2 != 2 && w2Share * 2 < r3df_polylines) return 0;
    /* the frame's polygon-lines, and its assembler polygons marked for the band loop (P->w2, read only in a frame
     * this returns 2 for) */
    int32_t all = 0;
    for (int i = 0; i < nSorted; i++) {
        r3df_poly *P = &pf[PIDX(byBand[i])];
        all += (P->bot < 192 ? P->bot : 192) - (P->top < 0 ? 0 : P->top);
        P->w2 = (uint8_t)(w2_asm_flags(P->kflags) && w2_asm_rest(P->p));
    }
    return r3df_walk2 == 2 || w2Share * 2 >= all ? 2 : 0;
}

/* the fields of an espan the kernels read for this polygon (the others are unused: Z of W-buffered polygons, S/T
 * of untextured ones, the colours of flat ones) */
static int span_differs(const r3df_poly *P, const espan *a, const espan *b) {
    if (a->x1 != b->x1 || a->x2 != b->x2 || a->x3 != b->x3 || a->x4 != b->x4 || a->x1e != b->x1e || a->x4e != b->x4e ||
        a->horizontal != b->horizontal) return 1;
    for (int s = 0; s < 2; s++) {
        if (a->we[s] != b->we[s]) return 1;
        if (!P->p->wBuffer && a->ze[s] != b->ze[s]) return 1;
        if ((P->kflags & R3DF_KF_ANYTEX) && (a->se[s] != b->se[s] || a->te[s] != b->te[s])) return 1;
        if (!P->flat && (a->re[s] != b->re[s] || a->ge[s] != b->ge[s] || a->be[s] != b->be[s])) return 1;
    }
    return 0;
}

/* tests: a span given to r3df_draw_span, recorded (the fields its kernels read) */
static void cap_span(const r3df_poly *P, int line, const espan *e) {
    int32_t *o = cap_new(5);
    if (!o) return;
    o[1] = line; o[2] = e->x1; o[3] = e->x2; o[4] = e->x3; o[5] = e->x4; o[6] = e->x1e; o[7] = e->x4e; o[8] = e->horizontal;
    for (int s = 0; s < 2; s++) {
        o[9 + s] = e->we[s];
        if (!P->p->wBuffer) o[11 + s] = e->ze[s];
        if (P->kflags & R3DF_KF_ANYTEX) { o[13 + s] = e->se[s]; o[15 + s] = e->te[s]; }
        if (!P->flat) { o[17 + s] = e->re[s]; o[19 + s] = e->ge[s]; o[21 + s] = e->be[s]; }
    }
}

/* tests: a line of the stepping walker against the per-line walk */
static void w2_test_line(const r3df_poly *P, int l, uint32_t d3, const espan *e, int vis) {
    ewalk wr; espan er;
    memset(stClear, 1, sizeof stClear);
    r3df_walk_init(P, &wr);
    const int visr = r3df_walk_line(P, &wr, l, &er, d3);
    walkTestLines++;
    if (vis != visr || (vis && span_differs(P, e, &er))) {
        if (walkTestBad++ < 4) fprintf(stderr, "r3df_test_walk2 poly %d line %d vis %d/%d x %d %d %d %d (%d %d) / %d %d %d %d (%d %d) we %d %d / %d %d\n",
            P->idx, l, vis, visr, e->x1, e->x2, e->x3, e->x4, e->x1e, e->x4e, er.x1, er.x2, er.x3, er.x4, er.x1e, er.x4e,
            e->we[0], e->we[1], er.we[0], er.we[1]);
    }
}
static __attribute__((noinline)) int r3df_w2_band_test(const r3df_poly *P, int la, int lb, uint32_t d3) {
    return w2_run(P, la, lb, d3, 0, 1);
}

#include "r3df_walk3.h"
/* the general walker's polygons in its frames (w3on, r3df_frame): W-buffered ones that are not wireframes
 * (r3df_walk2's bits 5 and up switch a class of them off) */
R3DF_INLINE int w3_takes(const r3df_poly *P) {
    const int off = r3df_walk2;
    if (!P->p->wBuffer || P->p->alpha == 0) return 0;
    if ((off & R3DF_W3_NOGOUR) && !P->flat) return 0;
    if ((off & R3DF_W3_NOSHADOW) && P->p->mode == 3) return 0;
    return 1;
}

/* ---- the span driver ------------------------------------------------------------------------------------------ */

/* Pre-modulated 8-bit LUT cache: folds flat RGB/alpha modulation into the LUT once per (tex, color) so
 * KB_MOD polygons run on the zero-modulation KB_WHITE path and colored/alpha<63 KB_TRANS polygons run on
 * the color==0xFFFFFF fast path (including single-pass r3df_trans8_eqw_flatzt_arm). Exact: modulate(x, 63) == x. */
#define modLut r3df_ml.w /* (r3dx_modlut.c makes it) */
#define modLutSrc r3df_ml.src
#define modLutCol r3df_ml.col
#define modLutFrame r3df_ml.frame
#define modLutN r3df_ml.n
struct r3df_modlut r3df_ml; /* (Blank lines in the place of the C version, r3df_mod_lut_c now: the functions below stay on their lines, which their
 * profiles are kept by.) */



























/* per polygon and band: the kernel's constant fields */
static void (r3df_kspan_poly)(const r3df_poly *P, r3df_kspan *k) {
    const r3d_poly *p = P->p;
    k->tex8 = 0; k->tex16 = 0; k->tex32 = 0; k->lut = 0; k->shT = 0; k->maskS = k->maskT = 0;
    k->color = P->color;
    k->rowFlags = P->tex ? P->tex->rowFlags : NULL;
    if (P->tex) {
        if (P->tex->kind == R3DF_TEX_IDX8) {
            k->tex8 = (const uint8_t *)P->tex->data;
            k->lut = P->tex->lut;
            const uint16_t ln = P->tex->lutN;
            if (P->flat && P->color != 0xFFFFFFu && ln > 0 &&
                !(P->kflags & (R3DF_KF_DECAL | R3DF_KF_TOON | R3DF_KF_HIGHL | R3DF_KF_UNCACHED | R3DF_KF_MASK | R3DF_KF_SHADOW))) {
                const int hit = (modLutSrc == P->tex->lut && modLutCol == P->color && modLutFrame == r3df_st.frames && modLutN >= ln);
                if (hit || ln <= 64 || (P->bot - P->top) >= 4) {
                    if (!hit) r3df_mod_lut(P->tex->lut, P->color, ln);
                    k->lut = modLut;
                    k->color = 0xFFFFFFu;
                }
            }
        }
        else if (P->tex->kind == R3DF_TEX_IDX16) { k->tex16 = (const uint16_t *)P->tex->data; k->lut = P->tex->lut; }
        else k->tex32 = (const uint32_t *)P->tex->data;
        k->shT = P->tex->shT;
        k->maskS = p->sizeS - 1u; k->maskT = p->sizeT - 1u;
    }
    k->fbS = (p->repeatS && p->flipS) ? p->sizeS : 0;
    k->fbT = (p->repeatT && p->flipT) ? p->sizeT : 0;
    k->loS = p->repeatS ? INT32_MIN : 0; k->hiS = p->repeatS ? INT32_MAX : (int32_t)p->sizeS - 1;
    k->loT = p->repeatT ? INT32_MIN : 0; k->hiT = p->repeatT ? INT32_MAX : (int32_t)p->sizeT - 1;
    k->polyId = p->id; k->fogBit = ((uint32_t)p->fog << 13) | ATT_N; /* (a translucent write keeps the N bit: rfin) */
    k->poly = P;
    /* depth: W-buffer (W << 8 from the factor) as interpolateFactor(...) << wShift (>> -wShift); Z-buffer z << 8 */
    if (p->wBuffer && p->wShift >= 0) { k->dsh = 8; k->dlsh = (uint32_t)p->wShift; }
    else if (p->wBuffer) { k->dsh = 8u + (uint32_t)(-p->wShift); k->dlsh = 0; }
    else { k->dsh = 8; k->dlsh = 0; }
    k->dsk = R3DF_DSK(k->dsh); k->S = k->T = k->R = k->G = k->B = 0; k->dS = k->dT = k->dR = k->dG = k->dB = 0; k->D = 0; k->dD = 0;
    k->q = k->r = k->den = k->c = k->dden = k->m = 0; k->over = 0;
}

/* the kernel's stepped state at pixel xa (the span's values at x1 moved on; the perspective factor's quotient,
 * remainder and steps at xa) */
R3DF_INLINE void r3df_span_state(r3df_kspan *k, int xa, int x1, int x4, int persp, int wbuf, int32_t S0, int32_t T0,
    int32_t dS, int32_t dT, int32_t R0, int32_t G0, int32_t B0, int32_t dR, int32_t dG, int32_t dB, uint32_t D0,
    int32_t dZ, int32_t w0s, int32_t w1s, rcp rw, const espan *e) {
    const int32_t k0 = xa - x1;
    if (!persp) {
        k->S = S0 + dS * k0; k->T = T0 + dT * k0;
        k->R = R0 + dR * k0; k->G = G0 + dG * k0; k->B = B0 + dB * k0;
        k->dS = dS; k->dT = dT; k->dR = dR; k->dG = dG; k->dB = dB;
        k->D = D0 + (uint32_t)dZ * (uint32_t)k0; k->dD = (uint32_t)dZ;
        return;
    }
    k->S = S0; k->dS = dS; k->T = T0; k->dT = dT;
    k->R = R0; k->dR = dR; k->G = G0; k->dG = dG; k->B = B0; k->dB = dB;
    if (wbuf) { k->D = D0; k->dD = (uint32_t)(e->we[1] - e->we[0]); }
    else { k->D = D0 + (uint32_t)dZ * (uint32_t)k0; k->dD = (uint32_t)dZ; }
    if (k->flags & R3DF_KF_DIV) { /* kern_body divides per pixel: x - x1, the width, the edge W values */
        k->q = k0; k->den = x4 - x1; k->c = w0s; k->dden = w1s; k->r = 0; k->m = 0;
        return;
    }
    int32_t dden = w0s - w1s;
    if (!dden && w0s > 0) {
        int32_t den = x4 - x1, q = 0, r = 0;
        if (k0 && den > 0) {
            uint32_t num = (uint32_t)k0 << 8;
            q = (int32_t)udiv32(num, (uint32_t)den);
            r = (int32_t)num - q * den;
        }
        k->q = q; k->r = r; k->den = den; k->dden = 0;
        k->m = (int32_t)(((uint64_t)256 * rw.m) >> 32);
        k->c = 256;
        return;
    }
    uint32_t a = (uint32_t)w0s * (uint32_t)k0;
    int32_t num = (int32_t)(a << 8), den = (int32_t)((uint32_t)w1s * (uint32_t)(x4 - xa) + a);
    int32_t q = 0, r = 0;
    if (den > 0) { q = (int32_t)udiv32((uint32_t)num, (uint32_t)den); r = (int32_t)((uint32_t)num - (uint32_t)q * (uint32_t)den); }
    /* else x == x1 with w1 == 0: the factor is 0 there (x <= x1) */
    k->q = q; k->r = r; k->den = den; k->dden = dden;
    k->m = (int32_t)(((uint64_t)256 * rw.m) >> 32); /* the mean increment, 256 / width */
    k->c = (w0s << 8) - q * dden;
}

static __attribute__((noinline)) void r3df_draw_span(const r3df_poly *P, int line, const espan *e, uint32_t d3, r3df_kspan *k) {
    const r3d_poly *p = P->p;
    const uint32_t kf = P->kflags;
    const int tex = (kf & R3DF_KF_ANYTEX) != 0, wbuf = p->wBuffer, GOUR = !P->flat;
    const int x1 = e->x1, x4 = e->x4, xend = x4 < 256 ? x4 : 256;
    if (x4 <= x1 || x1 >= 256 || x1 < 0) return;
    const uint32_t W = (uint32_t)(x4 - x1);
    const rcp rw = rcp_make(W);
    int persp = !(e->we[0] == e->we[1] && !(e->we[0] & 0x7F)); /* drawPolygon's linear fallback */
    int32_t w0s = 0, w1s = 0, wide = 0;
    if (persp) {
        uint32_t w0 = (uint32_t)e->we[0], w1 = (uint32_t)e->we[1], mx = w0 > w1 ? w0 : w1;
        /* the incremental factor needs den in its bounds (R3DF_WIDE); wider spans divide per pixel
         * as NooDS does (R3DF_KF_DIV, generic kernel) */
        w0s = (int32_t)w0; w1s = (int32_t)w1;
        wide = R3DF_WIDE(mx, W);
        if (w0s == 0 && w1s == 0) persp = 0;
    }
    /* values at x1 and steps (linear) or deltas (perspective): S/T texel << 16, colour 6-bit << 15, D depth << 8 */
    int32_t S0 = 0, T0 = 0, dS = 0, dT = 0, R0 = 0, G0 = 0, B0 = 0, dR = 0, dG = 0, dB = 0, dZ = 0;
    uint32_t D0;
    if (!wbuf) { D0 = (uint32_t)e->ze[0] << 8; dZ = ceil_step((int32_t)((uint32_t)e->ze[1] - (uint32_t)e->ze[0]), rw, 8); }
    else D0 = (uint32_t)e->we[0] << 8;
    if (tex) { S0 = (int32_t)((uint32_t)e->se[0] << 12); T0 = (int32_t)((uint32_t)e->te[0] << 12); }
    if (GOUR) { R0 = (int32_t)((uint32_t)e->re[0] << 12); G0 = (int32_t)((uint32_t)e->ge[0] << 12); B0 = (int32_t)((uint32_t)e->be[0] << 12); }
    if (persp) {
        /* value = base + (delta << 4) * f: (s0 << 12 + ds * f << 4) >> 16 == (s0 + (ds * f >> 8)) >> 4 */
        if (tex) { dS = (int32_t)((uint32_t)(e->se[1] - e->se[0]) << 4); dT = (int32_t)((uint32_t)(e->te[1] - e->te[0]) << 4); }
        if (GOUR) {
            dR = (int32_t)((uint32_t)(e->re[1] - e->re[0]) << 4);
            dG = (int32_t)((uint32_t)(e->ge[1] - e->ge[0]) << 4);
            dB = (int32_t)((uint32_t)(e->be[1] - e->be[0]) << 4);
        }
    }
    else {
        if (tex) { dS = ceil_step(e->se[1] - e->se[0], rw, 12); dT = ceil_step(e->te[1] - e->te[0], rw, 12); }
        if (GOUR) { dR = ceil_step(e->re[1] - e->re[0], rw, 12); dG = ceil_step(e->ge[1] - e->ge[0], rw, 12); dB = ceil_step(e->be[1] - e->be[0], rw, 12); }
    }
    const int slot = (int)RSLOT(line);
    int32_t *dp = RINGL(slot).dep; uint8_t *st = stR[slot];
    const r3df_kernel_fn fn = !persp ? P->kern : wide ? r3df_k_generic : P->kernP;
    k->flags = kf | (persp ? R3DF_KF_PERSP : 0) | (persp && wide ? R3DF_KF_DIV : 0) | R3DF_KF_NOEND; k->over = 0;
    const uint32_t attrBase = ((uint32_t)p->fog << 13) | p->id;

    const uint32_t attrBase2 = attrBase;
    /* one call for the whole span when nothing is hidden (or the polygon is opaque, where hidden pixels are not
     * drawn: the range is clipped) and it is not a wireframe: edge pixels get the edge bit through the kernel's
     * interior range [e0, e1) */
    if (p->alpha != 0) {
        int va = x1, vb = xend;
        if (!(d3 & R3DF_BIT(5))) {
            if (e->x1e > va) va = e->x1e;
            if (e->x4e < vb) vb = e->x4e;
        }
        int hiddenAny = va != x1 || vb != xend;
        if (!(hiddenAny && P->trans)) {
            R3DF_CNT(r3df_st.spans++);
            R3DF_CNT(r3df_st.classSpans[P->cls]++);
            if (vb <= va) return;
            R3DF_CNT(r3df_st.classPx[P->cls] += (uint32_t)(vb - va));
            R3DF_CNT(cntDrawn |= 1u << (line % BAND));
            if (va < lnR[line].lo) lnR[line].lo = (uint8_t)va;
            if (vb - 1 > lnR[line].hi1) lnR[line].hi1 = (uint8_t)(vb - 1);
            k->onlyTrans = 0;
            k->n = (uint32_t)(vb - va);
            if (e->horizontal || e->x3 <= e->x2 + 1) {
                k->attr = attrBase2 | R3DF_BIT(14);
                k->attrI = k->attr;
                k->e0 = 0; k->e1 = (int)k->n;
            } else {
                int e0 = e->x2 + 1 - va, e1 = e->x3 - va;
                if (e0 <= 0 && e1 >= (int)k->n) {
                    k->attr = attrBase2;
                    k->attrI = attrBase2;
                    k->e0 = 0; k->e1 = (int)k->n;
                } else {
                    k->attr = attrBase2 | R3DF_BIT(14);
                    k->attrI = attrBase2;
                    k->e0 = e0; k->e1 = e1;
                }
            }
            k->dp = dp + va; k->st = st + va; k->co = coLine[line];
            r3df_span_state(k, va, x1, x4, persp, wbuf, S0, T0, dS, dT, R0, G0, B0, dR, dG, dB, D0, dZ, w0s, w1s, rw, e);
            OCC_CALL(fn(k), P, k, line, !k->dD);
            return;
        }
    }
    k->e0 = k->e1 = 0;
    /* segments: edge pixels (x <= x2, x >= x3, or the polygon's top/bottom line) and the interior; hidden-edge
     * pixels (outside [x1e, x4e), only without edge marking) draw translucent pixels only; wireframe skips the
     * interior */
    int sa[3], sb[3], se[3], sh[3], ns = 0;
    if (d3 & R3DF_BIT(5) || p->alpha == 0) {
        int a = e->x2 + 1, b = e->x3;
        if (e->horizontal || b <= a) { sa[0] = x1; sb[0] = xend; se[0] = 1; sh[0] = 0; ns = 1; }
        else {
            sa[0] = x1; sb[0] = a; se[0] = 1;
            sa[1] = a; sb[1] = b; se[1] = 0;
            sa[2] = b; sb[2] = xend; se[2] = 1;
            sh[0] = sh[1] = sh[2] = 0;
            ns = 3;
            if (p->alpha == 0) { sa[1] = sb[1]; } /* wireframe */
        }
    }
    else {
        sa[0] = x1; sb[0] = e->x1e; sh[0] = 1;
        sa[1] = e->x1e > x1 ? e->x1e : x1; sb[1] = e->x4e; sh[1] = 0;
        sa[2] = e->x4e > sa[1] ? e->x4e : sa[1]; sb[2] = xend; sh[2] = 1; /* all hidden when x4e <= x1e */
        se[0] = se[1] = se[2] = 1;
        ns = 3;
    }
    R3DF_CNT(r3df_st.spans++);
    R3DF_CNT(r3df_st.classSpans[P->cls]++);
    for (int i = 0; i < ns; i++) {
        int xa = sa[i], xb = sb[i] < xend ? sb[i] : xend;
        if (xa < x1) xa = x1;
        if (xb <= xa) continue;
        if (sh[i] && !P->trans) continue;
        k->onlyTrans = (uint32_t)sh[i];
        k->attr = attrBase | ((uint32_t)se[i] << 14);
        R3DF_CNT(r3df_st.classPx[P->cls] += (uint32_t)(xb - xa));
        R3DF_CNT(cntDrawn |= 1u << (line % BAND));
        if (xa < lnR[line].lo) lnR[line].lo = (uint8_t)xa;
        if (xb - 1 > lnR[line].hi1) lnR[line].hi1 = (uint8_t)(xb - 1);
        k->n = (uint32_t)(xb - xa);
        k->dp = dp + xa; k->st = st + xa; k->co = coLine[line];
        r3df_span_state(k, xa, x1, x4, persp, wbuf, S0, T0, dS, dT, R0, G0, B0, dR, dG, dB, D0, dZ, w0s, w1s, rw, e);
        k->attrI = k->attr;
        OCC_CALL(fn(k), P, k, line, !k->dD);
    }
}


/* ---- small polygons (perf/small-poly, DEVNOTES "A direct path for polygons of a few lines") -----------------------
 * A polygon-band of at most R3DF_SMALL_LINES lines in the frames without a walker (r3df_frame's first loop: NSMB's; on
 * the PC also r3d6's C walker's frames; never w3's) is made line by line by r3df_walk_line's formulas (the vertex
 * walk, the sides made when it moves, the bounds and their fixes, the crossed sides, the hidden edges, the edge
 * values: r3df_sp_x, r3df_sp_vals) and r3df_band_poly's line body (r3df_band_body.h) with its side arrays replaced by
 * those values: no segments, no side arrays, no stepping set-up. A line whose sides cross and a span the band walker
 * gives r3df_draw_span go there. Every kernel gets the fields the band walker gives it (r3df_test_small). The pictures
 * are the same with it off (r3df_walk2 bit R3DF_SMALL_OFF, headless r3dwalk2=1025).
 * Linked after all other code (ARM: section .r3dsmall, placed in the cold block by src/core/sram/cold_tail_*.ld):
 * every function and table of the base keeps its address, so the games that never take it (Platinum, MKDS) run
 * the base's layout; r3df_frame calls r3df_small_poly where it called r3df_band_poly (the same instruction count),
 * and r3df_small_poly gives the band walker every band it does not take. No new data (the switch is a bit of
 * r3df_walk2, the kernel record's words are found by arithmetic).
 * PITFALL: small_run's span code (below) is a copy of r3df_band_body.h's line body (the perspective and linear
 * spans) and of r3df_draw_span's linear branch: a change to either must be made here too (the r3df suite's
 * small_tests catch a difference). */
/* (not in the lockstep objects, -DNDS_LOCKSTEP: jit_fuzz, jit_mem, `make arm-qemu LOCKSTEP=1`. Their cold sound code
 * is 57,460 B, not 40,348, and with this path's 6,048 B the fixed 60 KB block overflows (cold_tail_arm.ld's ASSERT):
 * there the path lies with the ordinary code; DEVNOTES "A direct path for polygons of a few lines") */
#if defined(__arm__) && !defined(NDS_LOCKSTEP)
#define R3DF_SMALL_SECT __attribute__((section(".r3dsmall")))
/* (the tests' code and message: sections of their own, which the program links drop: nothing references them) */
#define R3DF_SMALL_TEST __attribute__((section(".r3dsmall.test")))
#define R3DF_SMALL_TRO __attribute__((section(".r3dsmall.tro")))
#else
#define R3DF_SMALL_SECT
#define R3DF_SMALL_TEST
#define R3DF_SMALL_TRO
#endif
#if R3DF_COUNTING
static uint32_t smallVisits, smallLines, smallDraw; /* (counting builds: visits, lines, lines given r3df_draw_span) */
#endif
/* (the code is kept small on purpose: one copy of each formula, the values in loops; a second walker that does not fit
 * the instruction cache beside the kernels costs more fetch misses than it saves, DEVNOTES r3d6 "two walkers taking
 * turns") */
/* interpolateLinear of side E's attribute range at xe (r3df_walk_line's ilin_c over [xe1, xe2]) */
static R3DF_SMALL_SECT __attribute__((noinline)) uint32_t r3df_sp_ilin(const eside *E, uint32_t xe, uint32_t v1, uint32_t v2) {
    return ilin_c(v1, v2, E->xe1, xe, E->xe2, E->ra);
}
/* side E's X bounds on `line` (r3df_walk_line: a horizontal, X-major or Y-major side; the vertical right side's rule is
 * the caller's) into o[0], o[1] */
static R3DF_SMALL_SECT __attribute__((noinline)) void r3df_sp_x(const eside *E, uint32_t line, uint32_t *o) {
    const r3d_vertex *a = E->a, *b = E->b;
    if (E->kH) { o[0] = (uint32_t)E->p0->x; o[1] = (uint32_t)E->p1->x; return; }
    const uint32_t y1 = (uint32_t)a->y, y2 = (uint32_t)b->y;
    if (E->kX) {
        uint32_t v[2];
        for (int i = 0; i < 2; i++) v[i] = ilin_c((uint32_t)a->x << 1, (uint32_t)b->x << 1, y1, line + (uint32_t)i, y2, E->ry) + 1;
        o[E->neg] = v[0] >> 1; o[!E->neg] = v[1] >> 1;
        return;
    }
    uint32_t x;
    if (a->x > b->x) x = ilinrev_c((uint32_t)a->x << 6, (uint32_t)b->x << 6, y1, line, y2, E->ry) - 1;
    else x = ilin_c((uint32_t)a->x << 6, (uint32_t)b->x << 6, y1, line, y2, E->ry);
    o[0] = o[1] = x >> 6;
}
/* side E's edge values at xe (r3df_walk_line's), into o[0] (W), o[2] (Z), o[4], o[6] (S, T), o[8], o[10], o[12] (the
 * colours): an espan's words of one side */
static R3DF_SMALL_SECT __attribute__((noinline)) void r3df_sp_vals(const eside *E, const r3df_poly *P, uint32_t xe, int32_t *o) {
    const r3d_vertex *a = E->p0, *b = E->p1;
    if (!P->p->wBuffer) o[2] = (int32_t)r3df_sp_ilin(E, xe, (uint32_t)a->z, (uint32_t)b->z);
    const int32_t ca = (int32_t)a->color, cb = (int32_t)b->color;
    const int32_t va[5] = { a->s, a->t, (ca & 0x3F) << 3, ((ca >> 6) & 0x3F) << 3, ((ca >> 12) & 0x3F) << 3 };
    const int32_t vb[5] = { b->s, b->t, (cb & 0x3F) << 3, ((cb >> 6) & 0x3F) << 3, ((cb >> 12) & 0x3F) << 3 };
    const int j0 = (P->kflags & R3DF_KF_ANYTEX) ? 0 : 2, j1 = P->flat ? 2 : 5;
    if (E->lin) {
        /* drawPolygon's linear edge: interpolateLinear, S and T through + 0xFFFF */
        o[0] = (int32_t)E->w0;
        for (int j = j0; j < j1; j++) {
            const int32_t bias = j < 2 ? 0xFFFF : 0;
            o[4 + 2 * j] = (int32_t)r3df_sp_ilin(E, xe, (uint32_t)(va[j] + bias), (uint32_t)(vb[j] + bias)) - bias;
        }
        return;
    }
    const int32_t f = fdirect(E->xe1, E->xe2, xe, E->w0, E->w1, E->wa);
    o[0] = (int32_t)E->w0 + (((int32_t)(E->w1 - E->w0) * f) >> 9);
    for (int j = j0; j < j1; j++) o[4 + 2 * j] = va[j] + (((vb[j] - va[j]) * f) >> 9);
}
/* the kernel record's words (from S) of S, T, R, G, B: S T dS dT D dD R G B dR dG dB */
_Static_assert(offsetof(r3df_kspan, T) == offsetof(r3df_kspan, S) + 4 && offsetof(r3df_kspan, dS) == offsetof(r3df_kspan, S) + 8 &&
    offsetof(r3df_kspan, dT) == offsetof(r3df_kspan, S) + 12 && offsetof(r3df_kspan, R) == offsetof(r3df_kspan, S) + 24 &&
    offsetof(r3df_kspan, G) == offsetof(r3df_kspan, S) + 28 && offsetof(r3df_kspan, B) == offsetof(r3df_kspan, S) + 32 &&
    offsetof(r3df_kspan, dR) == offsetof(r3df_kspan, S) + 36 && offsetof(r3df_kspan, dB) == offsetof(r3df_kspan, S) + 44,
    "r3df_kspan: small_run's word arithmetic");
#define SP_VAL(j) ((j) < 2 ? (j) : (j) + 4)
#define SP_STEP(j) ((j) < 2 ? (j) + 2 : (j) + 7)

/* (cap: the tests' instance, r3df_test_small: a span for r3df_draw_span recorded instead; the kernels recorded by
 * r3df_band_consts' recording kernels, walkCap set by the caller) */
R3DF_INLINE void small_run(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k, const int cap) {
    const r3d_poly *polygon = P->p;
    ewalk w;
    r3df_walk_init(P, &w);
    bandc bc;
    r3df_band_consts(P, k, &bc);
    if (polygon->mode == 3 && !cap) for (int l = la; l < lb; l++) stDirty[RSLOT(l)] = 1; /* shadows write the stencil */
    const int tex = (P->kflags & R3DF_KF_ANYTEX) != 0, gour = !P->flat, wbuf = polygon->wBuffer;
    const int edgeMark = (d3 & R3DF_BIT(5)) != 0, fastOK = polygon->alpha != 0, hide = fastOK && !edgeMark;
    const int stencilGroup = polygon->mode == 3 && polygon->id == 0;
    const int allTrans = stencilGroup || (P->trans && polygon->alpha < 31 && (d3 & R3DF_BIT(3)));
    const int transClip = P->trans && !allTrans; /* a translucent span a hidden edge pixel clips: r3df_draw_span */
    const uint32_t attrI = ((uint32_t)polygon->fog << 13) | polygon->id, kflagsP = bc.kflagsP;
    const r3d_vertex *const *vt = w.vt;
    const int size = w.size, start = w.start;
    R3DF_CNT(smallVisits += !cap);
    for (int l = la; l < lb; l++) {
        R3DF_CNT(r3df_st.polyLines += !cap);
        R3DF_CNT(smallLines += !cap);
        /* r3df_walk_line: the vertex walk, the sides when it moved, the bounds and their fixes, the crossed sides'
         * swap, the stencil group rule, the hidden edges, the edge values */
        while (!w.fdone && vt[w.v[1]]->y <= l) { w.v[0] = w.v[1]; w.v[1] = w.v[1] + 1 == size ? 0 : w.v[1] + 1; if (w.v[0] == start) w.fdone = 1; }
        while (!w.bdone && vt[w.v[3]]->y <= l) { w.v[2] = w.v[3]; w.v[3] = w.v[3] == 0 ? size - 1 : w.v[3] - 1; if (w.v[2] == start) w.bdone = 1; }
        const int key = w.v[0] | (w.v[1] << 4) | (w.v[2] << 8) | (w.v[3] << 12);
        if (key != w.key) {
            w.key = key;
            int v0 = w.v[0], v1 = w.v[1], v2 = w.v[2], v3 = w.v[3], t;
            if (polygon->clockwise) { t = v0; v0 = v2; v2 = t; t = v1; v1 = v3; v3 = t; }
            if (vt[v0]->y > vt[v1]->y) { t = v0; v0 = v1; v1 = t; }
            if (vt[v2]->y > vt[v3]->y) { t = v2; v2 = v3; v3 = t; }
            r3df_side_make(&w.E[0], vt[v0], vt[v1], polygon);
            r3df_side_make(&w.E[1], vt[v2], vt[v3], polygon);
        }
        const eside *L = &w.E[0], *R = &w.E[1];
        uint32_t xb[4];
        r3df_sp_x(L, (uint32_t)l, xb);
        if (R->kV) {
            uint32_t x = (uint32_t)R->a->x;
            if ((L->p0->x != L->p1->x || L->p0->x != R->a->x) && x > 0) x--;
            xb[2] = xb[3] = x;
        }
        else r3df_sp_x(R, (uint32_t)l, xb + 2);
        uint32_t x1 = xb[0], x2 = xb[1], x3 = xb[2], x4 = xb[3];
        if (x2 > x1) x2--;
        if (x4 > x3) x4--;
        if (x2 > x3) x2 = x3;
        if (x1 > x2) x2 = x1;
        if (x2 > x3) x3 = x2;
        if (x3 > x4) x3 = x4;
        const int cross = x1 > x4;
        if (cross) { const eside *t = L; L = R; R = t; uint32_t u = x1; x1 = x3; x3 = u; u = x2; x2 = x4; x4 = u; }
        if (stencilGroup) { if (!stClear[l]) { memset(stR[RSLOT(l)], 0, 256); stClear[l] = 1; } }
        else stClear[l] = 0;
        uint32_t x1e = x1, x4e = x4 + 1;
        if (hide) {
            if (L->hideL) x1e = x2 + 1;
            if (R->hideR) x4e = x3;
            if (!(L->hideL && R->hideR) && x4e <= x1e) x4e = x1e + 1;
        }
#ifdef R3DF_WALK_CHECK
        ewalk wr; espan er;
        if (!cap) { r3df_walk_init(P, &wr); }
        const int visr = cap ? 1 : r3df_walk_line(P, &wr, l, &er, d3);
#endif
        if (x1 >= x4 + 1 || x1 >= 256) {
#ifdef R3DF_WALK_CHECK
            if (visr && !cap && r3df_st.walkDiff++ < 8)
                fprintf(stderr, "r3df-walk-diff (small) poly %d line %d vis 0/1\n", P->idx, l);
#endif
            continue;
        }
        espan e;
        r3df_sp_vals(L, P, L->xattr ? x1 : (uint32_t)l, &e.we[0]);
        r3df_sp_vals(R, P, R->xattr ? x4 : (uint32_t)l, &e.we[1]);
#ifdef R3DF_WALK_CHECK
        /* (the walk-check build: this line's bounds and edge values against the reference walk's) */
        if (!cap) {
            e.x1 = (int)x1; e.x2 = (int)x2; e.x3 = (int)x3; e.x4 = (int)(x4 + 1); e.x1e = (int)x1e; e.x4e = (int)x4e;
            e.horizontal = l == P->top || l == P->bot - 1;
            if ((!visr || span_differs(P, &e, &er)) && r3df_st.walkDiff++ < 8)
                fprintf(stderr, "r3df-walk-diff (small) poly %d line %d vis 1/%d x %d %d %d %d / %d %d %d %d\n", P->idx, l,
                    visr, e.x1, e.x2, e.x3, e.x4, er.x1, er.x2, er.x3, er.x4);
        }
#endif
        const uint32_t W = x4 + 1 - x1;
        const uint32_t we0 = (uint32_t)e.we[0], we1 = (uint32_t)e.we[1], mx = we0 > we1 ? we0 : we1;
        const int32_t w0s = (int32_t)we0, w1s = (int32_t)we1;
        int va = (int)x1, vb = x4 + 1 < 256 ? (int)x4 + 1 : 256;
        const int xend = vb;
        if (!edgeMark && !allTrans) { if ((int)x1e > va) va = (int)x1e; if ((int)x4e < vb) vb = (int)x4e; }
        const int lin = we0 == we1 && !(we0 & 0x7F);
        const int horizontal = l == P->top || l == P->bot - 1;
        if (cross || !fastOK || (transClip && (va != (int)x1 || vb != xend)) ||
            (!lin && (!(w0s | w1s) || R3DF_WIDE(mx, W)))) {
            /* the band walker's r3df_draw_span lines (a line whose sides cross: the reference walk's span, as here) */
            e.x1 = (int)x1; e.x2 = (int)x2; e.x3 = (int)x3; e.x4 = (int)(x4 + 1); e.x1e = (int)x1e; e.x4e = (int)x4e;
            e.horizontal = horizontal;
            R3DF_CNT(smallDraw += !cap);
            if (cap) cap_span(P, l, &e); else
            r3df_draw_span(P, l, &e, d3, k);
            continue;
        }
        R3DF_CNT(r3df_st.spans++);
        R3DF_CNT(r3df_st.classSpans[P->cls]++);
        if (vb <= va) continue;
        R3DF_CNT(r3df_st.classPx[P->cls] += (uint32_t)(vb - va));
        R3DF_CNT(cntDrawn |= 1u << (l % BAND));
        k->over = R3DF_OVER(l, va, vb);
        if (va < lnR[l].lo) lnR[l].lo = (uint8_t)va;
        if (vb - 1 > lnR[l].hi1) lnR[l].hi1 = (uint8_t)(vb - 1);
        const int32_t k0 = va - (int)x1;
        const uint32_t kn = (uint32_t)(vb - va);
        uint32_t kattr = attrI | R3DF_BIT(14), kattrI = kattr;
        int32_t e0 = 0, e1 = (int32_t)kn;
        if (!horizontal && x3 > x2 + 1) {
            e0 = (int32_t)x2 + 1 - va; e1 = (int32_t)x3 - va;
            if (e0 <= 0 && e1 >= (int32_t)kn) { kattr = attrI; e0 = 0; e1 = (int32_t)kn; }
            kattrI = attrI;
        }
        const int slot = (int)RSLOT(l);
        k->e0 = e0; k->e1 = e1; k->n = kn;
        k->dp = RINGL(slot).dep + va; k->co = coLine[l];
        k->attrI = kattrI; k->attr = kattr;
        /* the span's width as an exact reciprocal (rcp_make without its inline division) */
        rcp rw; rw.d = W; rw.m = W < 2 ? 0 : W <= 512 ? rcp32[W] : r3df_udiv(0xFFFFFFFFu, W);
        uint32_t D, dD;
        if (wbuf) { D = we0 << 8; dD = lin ? 0 : we1 - we0; }
        else {
            const int32_t dzv = (int32_t)((uint32_t)e.ze[1] - (uint32_t)e.ze[0]);
            if (!dzv) { D = (uint32_t)e.ze[0] << 8; dD = 0; }
            else {
                const int32_t dZ = ceil_step(dzv, rw, 8);
                D = ((uint32_t)e.ze[0] << 8) + (uint32_t)dZ * (uint32_t)k0; dD = (uint32_t)dZ;
            }
        }
        int32_t *const kw = &k->S;
        const int32_t *const ev = &e.se[0]; /* S, T, R, G, B: pairs (left, right) */
        const int j0 = tex ? 0 : 2, j1 = gour ? 5 : 2;
        k->D = D;
        if (!lin) {
            int32_t q = 0, r = 0, den, cc, dden = w0s - w1s;
            if (!dden) {
                den = (int32_t)W;
                cc = 256;
                if (k0) {
                    const uint32_t num = (uint32_t)k0 << 8;
                    q = (int32_t)r3df_udiv(num, W);
                    r = (int32_t)num - q * den;
                }
                if (bc.direct && !dD && e.te[0] == e.te[1] && e0 <= e1) {
                    /* the single-pass kernels (r3df_band_consts: Z-buffered polygons only) */
                    k->S = (int32_t)((uint32_t)e.se[0] << 12); k->dS = (int32_t)((uint32_t)(e.se[1] - e.se[0]) << 4); k->T = (int32_t)((uint32_t)e.te[0] << 12);
                    k->q = q; k->r = r; k->den = den;
                    k->flags = kflagsP | R3DF_KF_NOEND;
#if defined(__arm__)
                    const int32_t stepQ = W <= 256 ? r3df_eqw_q[W] : 0;
                    const int32_t stepR = W <= 256 ? r3df_eqw_r[W] : 256;
#else
                    const int32_t stepQ = W <= 256 ? (int32_t)(256u / W) : 0;
                    const int32_t stepR = W <= 256 ? (int32_t)(256u % W) : 256;
#endif
                    bc.direct(k, stepQ, stepR);
                    continue;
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
            /* value = base + (delta << 4) * f (the polygon's other values as they were: the band walker's) */
            for (int j = j0; j < j1; j++) {
                kw[SP_VAL(j)] = (int32_t)((uint32_t)ev[2 * j] << 12);
                kw[SP_STEP(j)] = (int32_t)((uint32_t)(ev[2 * j + 1] - ev[2 * j]) << 4);
            }
            k->st = stR[slot] + va;
            k->dD = dD;
            k->q = q; k->r = r; k->den = den; k->dden = dden; k->m = (int32_t)(rw.m >> 24);
            k->c = cc;
            k->flags = kflagsP | R3DF_KF_NOEND;
            k->onlyTrans = 0;
            OCC_CALL(bc.kernP(k), P, k, l, !dD);
        } else {
            /* r3df_draw_span's linear branch: the values at x1 stepped by ceil_step, moved to va (0 where the polygon
             * has none) */
            for (int j = 0; j < 5; j++) {
                int32_t v = 0, d = 0;
                if (j >= j0 && j < j1) { d = ceil_step(ev[2 * j + 1] - ev[2 * j], rw, 12); v = (int32_t)(((uint32_t)ev[2 * j] << 12) + (uint32_t)d * (uint32_t)k0); }
                kw[SP_VAL(j)] = v; kw[SP_STEP(j)] = d;
            }
            k->dD = dD;
            k->st = stR[slot] + va;
            k->flags = (kflagsP & ~R3DF_KF_PERSP) | R3DF_KF_NOEND;
            k->onlyTrans = 0;
            OCC_CALL(bc.kernL(k), P, k, l, !k->dD);
        }
    }
}
/* r3df_frame's band walker call in the frames without a walker: the small polygons here, the others to the band walker */
static R3DF_SMALL_SECT __attribute__((noinline)) void r3df_small_poly(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) {
    if (lb - la > R3DF_SMALL_LINES || (r3df_walk2 & R3DF_SMALL_OFF)) { r3df_band_poly(P, la, lb, d3, k); return; }
    small_run(P, la, lb, d3, k, 0);
}
#if !defined(_TINSPIRE) && !defined(NDS_TNS_PARITY)
static R3DF_SMALL_TEST __attribute__((noinline)) void r3df_small_poly_cap(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) {
    small_run(P, la, lb, d3, k, 1);
}
#endif

#pragma GCC pop_options

/* ---- the finish passes ---------------------------------------------------------------------------------------- */
/* edge marking of one finished line: a pixel with the edge bit is marked when a neighbour (left, right, above,
 * below; the clear plane outside the frame) has another polygon ID and a greater depth. The rows above and below
 * that do not exist read as a row of the clear plane; the edge colours as RGBA6 once per frame. Pixels [x0, x1)
 * (multiples of 4): only those can hold the edge bit (sparse frames: the line's drawn range); a neighbour line
 * that holds no drawn pixel is the clear plane too (sparse frames do not clear its ring slot) */
static struct { int32_t dp[256]; uint32_t at[256]; } clrRow;
static uint32_t edge6[8];
#if defined(__arm__) && !defined(__thumb__) && !R3DF_COUNTING
extern uint32_t r3df_edge_mark_arm(uint32_t *at, const uint32_t *atU, const uint32_t *atD, const uint32_t *edge6, int count,
                                   intptr_t fbOff);
#endif
/* (returns the OR of the attribute words of [x0, x1): a direct frame's coverage, rfin. A pixel it marks becomes the
 * edge colour, alpha 63, and held alpha 63 already: only an opaque write sets bit 14, and with blending on a
 * translucent write over alpha 63 keeps 63) */
static __attribute__((noinline)) uint32_t r3df_edge_mark(const r3d_ctx *c, int line, int haveUp, int x0, int x1) {
    _Static_assert(offsetof(lblk, att) - offsetof(lblk, dep) == 1024 &&
                   offsetof(lblk, att) - offsetof(lblk, col) == 2048, "lblk offsets");
    uint32_t *at = ATTR(line);
    const int32_t *dp = DEPR(line);
    const int up = line > 0 && haveUp && (!sparse || lnHas[line - 1]), down = line < 191 && (!sparse || lnHas[line + 1]);
    const uint32_t *atU = up ? ATTR(line - 1) : clrRow.at, *atD = down ? ATTR(line + 1) : clrRow.at;
    const int32_t *dpU = up ? DEPR(line - 1) : clrRow.dp, *dpD = down ? DEPR(line + 1) : clrRow.dp;
    uint32_t *fb = direct ? c->fb[0] + line * 256 : COLR(line);
    const uint32_t cid = (c->clearColor >> 24) & 0x3F;
    const int32_t cdepth = (c->clearDepth == 0x7FFF) ? 0xFFFFFF : (int32_t)(c->clearDepth << 9);
    uint32_t acc = 0;
#if defined(__arm__) && !defined(__thumb__) && !R3DF_COUNTING
    int xa = x0, xb = x1;
    if (xa < 4 && xa < xb) {
        int end = xb < 4 ? xb : 4;
        const uint32_t g = at[0] | at[1] | at[2] | at[3];
        acc |= g;
        if (g & 0x4000) {
            for (int x = xa; x < end; x++) {
                const uint32_t a = at[x];
                if (!(a & 0x4000)) continue;
                const uint32_t id = a & 0x3F;
                const int32_t d = dp[x];
                const uint32_t idL = x > 0 ? at[x - 1] & 0x3F : cid, idR = at[x + 1] & 0x3F;
                const int32_t dL = x > 0 ? dp[x - 1] : cdepth, dR = dp[x + 1];
                if ((id != idL && d < dL) || (id != idR && d < dR) || (id != (atU[x] & 0x3F) && d < dpU[x]) ||
                    (id != (atD[x] & 0x3F) && d < dpD[x]))
                    fb[x] = edge6[id >> 3];
            }
        }
        xa = end;
    }
    int midEnd = xb > 252 ? 252 : xb;
    if (xa < midEnd)
        acc |= r3df_edge_mark_arm(at + xa, atU + xa, atD + xa, edge6, midEnd - xa, (intptr_t)fb - (intptr_t)at);
    if (xb > 252 && midEnd < xb) {
        int start = xa > 252 ? xa : 252;
        const uint32_t g = at[252] | at[253] | at[254] | at[255];
        acc |= g;
        if (g & 0x4000) {
            for (int x = start; x < xb; x++) {
                const uint32_t a = at[x];
                if (!(a & 0x4000)) continue;
                const uint32_t id = a & 0x3F;
                const int32_t d = dp[x];
                const uint32_t idL = at[x - 1] & 0x3F, idR = x < 255 ? at[x + 1] & 0x3F : cid;
                const int32_t dL = dp[x - 1], dR = x < 255 ? dp[x + 1] : cdepth;
                if ((id != idL && d < dL) || (id != idR && d < dR) || (id != (atU[x] & 0x3F) && d < dpU[x]) ||
                    (id != (atD[x] & 0x3F) && d < dpD[x]))
                    fb[x] = edge6[id >> 3];
            }
        }
    }
#else
#if R3DF_COUNTING
    for (int x8 = x0 & ~7; x8 < x1; x8 += 8) {
        uint32_t any = 0;
        for (int x = x8; x < x8 + 8; x++) any |= at[x];
        r3df_st.edgeGroups[0]++; if (any & 0x4000) r3df_st.edgeGroups[1]++;
        if (line < 192 && (occEdgeMask[line] >> (x8 >> 3)) & 1) r3df_st.edgeGroups[3]++;
        else if (any & 0x4000) r3df_st.edgeGroups[4]++; /* (an edge pixel no walker announced: must stay 0) */
    }
    r3df_st.edgeGroups[2] += (uint32_t)(x1 - x0);
#endif
    for (int x4 = x0; x4 < x1; x4 += 4) {
        const uint32_t g = at[x4] | at[x4 + 1] | at[x4 + 2] | at[x4 + 3];
        acc |= g;
        if (!(g & 0x4000)) continue;
        for (int x = x4; x < x4 + 4; x++) {
            const uint32_t a = at[x];
            if (!(a & 0x4000)) continue;
            const uint32_t id = a & 0x3F;
            const int32_t d = dp[x];
            R3DF_CNT(r3df_st.edgeMarkPx++);
            const uint32_t idL = x > 0 ? at[x - 1] & 0x3F : cid, idR = x < 255 ? at[x + 1] & 0x3F : cid;
            const int32_t dL = x > 0 ? dp[x - 1] : cdepth, dR = x < 255 ? dp[x + 1] : cdepth;
            if ((id != idL && d < dL) || (id != idR && d < dR) || (id != (atU[x] & 0x3F) && d < dpU[x]) ||
                (id != (atD[x] & 0x3F) && d < dpD[x]))
                fb[x] = edge6[id >> 3];
        }
    }
#endif
    return acc;
}

/* fog (NooDS finishScanline: density from the depth through the fog table, blend towards the fog colour) */
typedef struct fogp {
    const uint8_t *tbl;
    int32_t fogOffset;
    int fogShift, fogStep;
    uint32_t onlyAlpha, fa, fr, fg, fbl;
} fogp;
R3DF_INLINE void fog_params(const r3d_ctx *c, fogp *f) {
    uint32_t d3 = c->disp3DCnt, fc = c->fogColor;
    uint32_t fog = rgba5to6(((fc & 0x001F0000) >> 1) | (fc & 0x00007FFF));
    f->fogShift = (int)((d3 & 0x0F00) >> 8);
    f->tbl = c->fogTable;
    f->fogOffset = (int32_t)c->fogOffset;
    f->fogStep = 0x400 >> f->fogShift;
    f->onlyAlpha = d3 & R3DF_BIT(6);
    f->fa = (fog >> 18) & 0x3F; f->fr = fog & 0x3F; f->fg = (fog >> 6) & 0x3F; f->fbl = (fog >> 12) & 0x3F;
}
R3DF_INLINE uint32_t fog_density(const fogp *f, int32_t dv) {
    const int fogShift = f->fogShift, fogStep = f->fogStep;
    const uint8_t *tbl = f->tbl;
    uint32_t density;
    int32_t offset = ((dv >= 0) ? (dv >> 9) : -((-dv) >> 9)) - f->fogOffset;
    if (fogStep > 0) {
        int32_t q = (offset >= 0) ? (offset >> (10 - fogShift)) : -((-offset) >> (10 - fogShift));
        int n = q - 1;
        if (n >= 31) density = tbl[31];
        else if (n < 0) density = tbl[0];
        else {
            int32_t m = offset - q * fogStep;
            density = (m >= 0) ? ((((uint32_t)tbl[n + 1] * (uint32_t)m + (uint32_t)tbl[n] * (uint32_t)(fogStep - m)) >> (10 - fogShift)) & 0xFF) : tbl[0];
        }
    }
    else density = (offset > 0) ? tbl[31] : tbl[0];
    if (density == 127) density++;
    return density;
}
R3DF_INLINE uint32_t fog_blend(const fogp *f, uint32_t p, uint32_t density) {
    uint32_t a = ((f->fa * density + ((p >> 18) & 0x3F) * (128 - density)) >> 7) & 0xFF;
    if (f->onlyAlpha) return (p & ~(0x3Fu << 18)) | (a << 18);
    uint32_t r = ((f->fr * density + ((p >> 0) & 0x3F) * (128 - density)) >> 7) & 0xFF;
    uint32_t g = ((f->fg * density + ((p >> 6) & 0x3F) * (128 - density)) >> 7) & 0xFF;
    uint32_t b = ((f->fbl * density + ((p >> 12) & 0x3F) * (128 - density)) >> 7) & 0xFF;
    return R3DF_BIT(26) | (a << 18) | (b << 12) | (g << 6) | r;
}

/* fog over pixels [x0, x1) (multiples of 4) of a finished line */
static __attribute__((noinline)) void r3df_fog_line(const r3d_ctx *c, int line, int x0, int x1) {
    const uint32_t *at = ATTR(line);
    const int32_t *dp = DEPR(line);
    uint32_t *fb = COLP(line);
    fogp f;
    fog_params(c, &f);
    int32_t lastDepth = 0; int haveDepth = 0;
    uint32_t density = 0, lastIn = 0xFFFFFFFFu, lastOut = 0, lastDen = 0xFFFFFFFFu, acc = 0;
    for (int x4 = x0; x4 < x1; x4 += 4) {
        const uint32_t g = at[x4] | at[x4 + 1] | at[x4 + 2] | at[x4 + 3]; acc |= g;
        if (!(g & 0x2000)) continue;
        for (int x = x4; x < x4 + 4; x++) { if (!(at[x] & 0x2000)) continue;
            R3DF_CNT(r3df_st.fogPx++);
            int32_t dv = dp[x];
            if (!haveDepth || dv != lastDepth) {
                haveDepth = 1; lastDepth = dv;
                density = fog_density(&f, dv);
            }
            uint32_t p = fb[x];
            if (p == lastIn && density == lastDen) { fb[x] = lastOut; continue; }
            lastIn = p; lastDen = density;
            lastOut = fog_blend(&f, p, density); fb[x] = lastOut;
        }
    }
    r3df_dcov = 3 - (acc >> 17 & 1) - (acc >> 16 & 1); /* (a direct frame's line: ATT_N and ATT_Z, which has both) */
}

#if defined(__arm__) && !defined(__thumb__)
extern void r3df_fill_words_arm(uint32_t *dst, uint32_t val, int n);
extern uint32_t r3df_copy_cov_arm(uint32_t *dst, const uint32_t *src, int n);
R3DF_INLINE void fill_words(uint32_t *d, uint32_t v, int n) { r3df_fill_words_arm(d, v, n); }
R3DF_INLINE uint8_t copy_words_cov(uint32_t *d, const uint32_t *s, int n) {
    return (uint8_t)r3df_copy_cov_arm(d, s, n);
}
#else
R3DF_INLINE void fill_words(uint32_t *d, uint32_t v, int n) { for (int i = 0; i < n; i++) d[i] = v; }
R3DF_INLINE uint8_t copy_words_cov(uint32_t *d, const uint32_t *s, int n) { /* (d == s: a direct frame's row, looked at) */
    uint32_t allOp = 0xFC0000u;
    int hasZero = 0;
    for (int i = 0; i < n; i++) {
        uint32_t w = s[i];
        d[i] = w;
        allOp &= w;
        if (!(w & 0xFC0000u)) hasZero = 1;
    }
    return hasZero ? 1 : (allOp == 0xFC0000u) ? 3 : 2;
}
#endif
R3DF_INLINE void copy_words(uint32_t *restrict d, const uint32_t *restrict s, int n) { for (int i = 0; i < n; i++) d[i] = s[i]; }

/* the finished ring line to the output */
static __attribute__((noinline)) void r3df_out_line(const r3d_ctx *c, int line) {
    const uint8_t cov = copy_words_cov(c->fb[0] + line * 256, COLP(line), 256);
    r3df_out *o = c->out;
    if (o) { o->uni[line] = 0; o->cov[line] = cov; o->keyOk[line] = 0; }
}

/* sparse frames: a drawn line to the output. fb[0]'s row holds key outside [lo, hi): only the words that are not
 * the frame's uniform word there already are written, then the drawn range [a, b) from the ring */
static __attribute__((noinline)) void r3df_out_drawn(const r3d_ctx *c, int line, int a, int b) {
    r3df_out *o = c->out;
    const uint32_t U = frameU;
    const uint8_t ucov = !(U & 0xFC0000u) ? 1 : ((U & 0xFC0000u) == 0xFC0000u) ? 3 : 2;
    uint32_t *d = c->fb[0] + line * 256;
    if (o->keyOk[line] && o->key[line] == U) {
        const int lo = o->lo[line], hi = o->hi[line];
        if (lo < a) fill_words(d + lo, U, (hi < a ? hi : a) - lo);
        if (hi > b) { int s0 = lo > b ? lo : b; fill_words(d + s0, U, hi - s0); }
    }
    else { fill_words(d, U, a); fill_words(d + b, U, 256 - b); }
    uint8_t cov = copy_words_cov(d + a, COLP(line) + a, b - a);
    if ((a > 0 || b < 256) && ucov < cov) cov = ucov;
    o->uni[line] = 0; o->cov[line] = cov; o->keyOk[line] = 1; o->key[line] = U; o->lo[line] = (uint16_t)a; o->hi[line] = (uint16_t)b;
}

/* sparse frames: a line with no drawn pixel is the uniform row */
R3DF_INLINE void r3df_out_uni(const r3d_ctx *c, int line) {
    c->out->uni[line] = 1;
    c->out->cov[line] = 0;
}

/* a direct frame's line (rfin): edge marking in fb[0]'s row, the coverage from the attribute words' bits 16 and 17
 * over [x0, x1) (outside it the clear plane's), the row's key: the clear colour outside the drawn range
 * (r3df_prep_band filled the row with it) */
static __attribute__((noinline)) void r3df_finish_direct(const r3d_ctx *c, int line, int haveUp) {
    r3df_out *o = c->out;
    const int has = lnHas[line];
    if (sparse && !has) { r3df_out_uni(c, line); return; }
    const int x0 = sparse ? lnR[line].lo & ~3 : 0, x1 = sparse ? (lnR[line].hi1 + 4) & ~3 : 256;
    uint32_t acc = r3df_edge_mark(c, line, haveUp, x0, x1);
    if (x0 > 0 || x1 < 256) acc |= ringAtt;
    o->uni[line] = 0;
    o->cov[line] = (acc & ATT_Z) ? 1 : (acc & ATT_N) ? 2 : 3;
    o->keyOk[line] = 1; o->key[line] = ringCol;
    o->lo[line] = has ? lnR[line].lo : 0; o->hi[line] = has ? lnR[line].hi1 + 1 : 0;
}

static void r3df_finish_line(const r3d_ctx *c, int line, int haveUp) {
    uint32_t d3 = c->disp3DCnt;
    if (direct & r3df_dframe) { r3df_finish_direct(c, line, haveUp); return; } /* (bit 0: coverage by the edge pass) */
    if (sparse) {
        if (!lnHas[line]) { r3df_out_uni(c, line); return; }
        const int x0 = lnR[line].lo & ~3, x1 = (lnR[line].hi1 + 4) & ~3;
        if (d3 & R3DF_BIT(5)) r3df_edge_mark(c, line, haveUp, x0, x1);
        if (d3 & R3DF_BIT(7)) r3df_fog_row(c, line, x0, x1);
        r3df_out_drawn(c, line, lnR[line].lo, lnR[line].hi1 + 1);
        return;
    }
    if (d3 & R3DF_BIT(5)) r3df_edge_mark(c, line, haveUp, 0, 256);
    if (d3 & R3DF_BIT(7)) r3df_fog_row(c, line, 0, 256);
    r3df_out_line(c, line);
}

static void r3df_copy_band(const r3d_ctx *c, int L0) {
    for (int l = L0; l < L0 + BAND; l++) {
        if (!sparse) r3df_out_line(c, l);
        else if (!lnHas[l]) r3df_out_uni(c, l);
        else r3df_out_drawn(c, l, lnR[l].lo, lnR[l].hi1 + 1);
    }
}

/* the output state (r3df.h r3df_out) */
_Static_assert(offsetof(r3df_out, lo) == 1606 && sizeof(r3df_out) == 3144,
    "palette occupies the old alignment byte");
#ifdef V35_LIVE
int r3df_scan_palette = 3;
#else
int r3df_scan_palette = 2;
#endif
#define scanPalette scanWork.palette
void r3df_out_unpack(r3df_out *o, uint32_t *fb0) {
    if (!o->palette) return;
    /* Expansion crosses the table, so preserve it first. */
    memcpy(scanPalette, fb0 + R3DF_PALETTE_OFFSET, sizeof scanPalette);
    for (int i = R3DF_PALETTE_OFFSET; i--;) {
        uint32_t pair = fb0[i];
        fb0[2*i+1] = scanPalette[pair >> 16];
        fb0[2*i] = scanPalette[pair & 1023];
    }
    o->palette = 0;
}
void r3df_out_reset(r3df_out *o) {
    o->palette = 0;
    memset(o->uni, 0, sizeof o->uni);
    memset(o->cov, 0, sizeof o->cov);
    memset(o->keyOk, 0, sizeof o->keyOk);
}
const r3df_out *r3df_test_last_out(int *dir) { if (dir) *dir = direct; return frameOut; }
void r3df_out_materialise(r3df_out *o, uint32_t *fb0) {
    if (o->palette) r3df_out_unpack(o, fb0);
    for (int l = 0; l < 192; l++) {
        if (!o->uni[l]) continue;
        fill_words(fb0 + l * 256, o->u, 256);
        o->uni[l] = 0; o->cov[l] = 0; o->keyOk[l] = 1; o->key[l] = o->u; o->lo[l] = o->hi[l] = 0;
    }
}

/* ---- polygon classes ------------------------------------------------------------------------------------------ */

/* (P->flat and P->color are made with the line range, r3df_frame_setup's first pass) */
static void r3df_classify(r3df_poly *P, const r3d_ctx *c) {
    const r3d_poly *p = P->p;
    const r3d_vertex *v = c->verts + p->vertices;
    uint32_t d3 = c->disp3DCnt;
    const int flat = P->flat;
    uint32_t alpha = p->alpha ? p->alpha : 0x3F;
    int textured = p->textureFmt != 0;
    int transFmt = p->textureFmt == 1 || p->textureFmt == 6;
    P->trans = (uint8_t)(alpha < 0x3F || transFmt || p->mode == 3);
    uint32_t f = 0;
    if (textured) {
        if (P->tex) f |= P->tex->kind == R3DF_TEX_IDX8 ? R3DF_KF_TEX8 : P->tex->kind == R3DF_TEX_IDX16 ? R3DF_KF_TEX16 : R3DF_KF_TEX32;
        else f |= R3DF_KF_UNCACHED;
        /* masks are enough on repeating axes and on clamping axes whose coordinates stay inside [0, size) */
        if ((p->repeatS && p->flipS) || (p->repeatT && p->flipT)) f |= R3DF_KF_FLIP;
        else if (!p->repeatS || !p->repeatT) {
            int s0 = 0, s1 = 0, t0 = 0, t1 = 0;
            for (int i = 0; i < p->size; i++) {
                int s = v[i].s >> 4, t = v[i].t >> 4;
                s0 |= s; s1 |= p->sizeS - 1 - s; t0 |= t; t1 |= p->sizeT - 1 - t;
            }
            if ((!p->repeatS && (s0 | s1) < 0) || (!p->repeatT && (t0 | t1) < 0)) f |= R3DF_KF_FLIP;
        }
    }
    if (!flat) f |= R3DF_KF_GOUR;
    if (P->trans) f |= R3DF_KF_TRANS;
    if (d3 & R3DF_BIT(3)) f |= R3DF_KF_BLEND;
    if (p->depthTestEqual) f |= R3DF_KF_EQUAL;
    if (p->wBuffer) f |= R3DF_KF_WBUF;
    if (p->transNewDepth) f |= R3DF_KF_NEWD;
    if (p->mode == 1 || (p->mode == 3 && textured)) { if (textured) f |= R3DF_KF_DECAL; }
    if (p->mode == 2) f |= (d3 & R3DF_BIT(1)) ? R3DF_KF_HIGHL : R3DF_KF_TOON;
    if (p->mode == 3) f |= p->id == 0 ? R3DF_KF_MASK : R3DF_KF_SHADOW;
    if (textured && !(f & (R3DF_KF_GOUR | R3DF_KF_DECAL | R3DF_KF_TOON | R3DF_KF_HIGHL)) && alpha == 0x3F &&
        (P->color & 0x3FFFF) == 0x3FFFF)
        f |= R3DF_KF_WHITE;
    if (P->tex && P->tex->opaque) f |= R3DF_KF_OPAQUETEX;
    P->kflags = f; r3df_solid.fog |= FOG_ROWS(P, p);

    /* the kernel */
    const uint32_t special = R3DF_KF_EQUAL | R3DF_KF_WRAPX | R3DF_KF_UNCACHED | R3DF_KF_TEX32 | R3DF_KF_DECAL |
        R3DF_KF_TOON | R3DF_KF_HIGHL;
    P->kern = r3df_k_generic;
    P->kernP = 0;
    int kb = -1;
    if (f & R3DF_KF_MASK) { P->cls = R3DF_CLS_MASK; if (!(f & R3DF_KF_EQUAL)) P->kern = r3df_k_mask_c; }
    else if (f & R3DF_KF_SHADOW) {
        P->cls = R3DF_CLS_SHADOW;
        if (!(f & (special | R3DF_KF_ANYTEX | R3DF_KF_GOUR | R3DF_KF_NEWD)) && (f & R3DF_KF_BLEND)) P->kern = r3df_k_shadow_c;
    }
    else if (f & special) {
        P->cls = R3DF_CLS_SPECIAL;
        static const uint32_t why[7] = { R3DF_KF_EQUAL, R3DF_KF_WRAPX, R3DF_KF_UNCACHED, R3DF_KF_TEX32, R3DF_KF_DECAL, R3DF_KF_TOON, R3DF_KF_HIGHL };
        for (int i = 0; i < 7; i++) if (f & why[i]) r3df_st.specialWhy[i]++;
    }
    else if (P->trans) {
        P->cls = R3DF_CLS_TRANS;
        if ((f & (R3DF_KF_TEX8 | R3DF_KF_TEX16)) && !(f & R3DF_KF_GOUR) && (f & R3DF_KF_BLEND))
            kb = (f & R3DF_KF_NEWD) ? R3DF_KB_TRANS_ND : R3DF_KB_TRANS;
#if defined(__arm__)
        else if (!(f & R3DF_KF_ANYTEX) && (f & R3DF_KF_BLEND)) {
            P->kern = f & R3DF_KF_GOUR ? r3df_l_tgour : f & R3DF_KF_NEWD ? r3df_l_tflatnd : r3df_l_tflat;
            if (!(f & (R3DF_KF_GOUR | R3DF_KF_WBUF))) P->kernP = P->kern; /* (one colour, and Z steps linearly) */
        }
#endif
    }
    else if (f & (R3DF_KF_TEX8 | R3DF_KF_TEX16)) {
        if (f & R3DF_KF_GOUR) { P->cls = R3DF_CLS_TEX_GOUR; kb = R3DF_KB_GOUR; }
        else { P->cls = R3DF_CLS_TEX_FLAT; kb = (f & R3DF_KF_WHITE) ? R3DF_KB_WHITE : R3DF_KB_MOD; }
    }
    else if (f & R3DF_KF_GOUR) { P->cls = R3DF_CLS_GOUR; P->kern = r3df_l_ogour; }
    else { P->cls = R3DF_CLS_FLAT; P->kern = r3df_l_oflat; if (!(f & R3DF_KF_WBUF)) P->kernP = P->kern; } /* (Z steps linearly) */
    /* the specialised textured kernels cover Z and W, opaque formats, depth less */
    if (kb >= 0 && !(f & R3DF_KF_EQUAL)) {
        int w16 = (f & R3DF_KF_TEX16) != 0;
        int fl = (f & R3DF_KF_FLIP) != 0;
        P->kern = r3df_ktab[kb][w16][0][fl];
        P->kernP = r3df_ktab[kb][w16][(f & R3DF_KF_WBUF) ? 2 : 1][fl];
    }
    if (!P->kernP) {
        /* the untextured kernels' perspective variants (W depth from the factor); else the generic kernel, which
         * reads the PERSP flag of the span */
        if (P->kern == r3df_k_mask_c && (f & R3DF_KF_WBUF)) P->kernP = r3df_k_mask_pw_c;
        else if (P->kern == r3df_k_shadow_c && (f & R3DF_KF_WBUF)) P->kernP = r3df_k_shadow_pw_c;
        else if (P->cls == R3DF_CLS_FLAT && (f & R3DF_KF_WBUF)) P->kernP = r3df_k_flat_pw_c;
        else P->kernP = r3df_k_vcol_w;
    }
#if defined(__arm__)
    if (!r3df_use_asm) P->kern = P->kernP = r3df_k_generic; /* (tests: all in C) */
#endif
}

#if R3DF_COUNTING
/* the stepping walker's sizing (lane wwalk; counting builds, r3dstats=1): every polygon-line the walkers are given,
 * by what a stepping walker needs for it, made with the band walker's own side functions; and the polygon-band
 * visits by their line count. Nothing here draws or changes the walkers' state. */
enum {
    WWC_WBUF = 1 << 0, WWC_GOUR = 1 << 1, WWC_TEX = 1 << 2, WWC_SHADOW = 1 << 3, WWC_TRANS = 1 << 4, WWC_WIRE = 1 << 5,
    WWC_LX = 1 << 6, WWC_LH = 1 << 7, WWC_RX = 1 << 8, WWC_RH = 1 << 9, /* side kinds (else Y-major or vertical) */
    WWC_LXA = 1 << 10, WWC_RXA = 1 << 11,         /* the side's attributes over X (the factor at its own bound) */
    WWC_LLIN = 1 << 12, WWC_RLIN = 1 << 13,       /* a linear edge (equal W, bits 1-7 clear) */
    WWC_LEQW = 1 << 14, WWC_REQW = 1 << 15,       /* equal W at both ends, not linear */
    WWC_LNOSTEP = 1 << 16, WWC_RNOSTEP = 1 << 17, /* a perspective side outside r3df_factor_run's step conditions */
    WWC_SHIFT = 1 << 18,                          /* a side whose factor numerator can reach 2^23 (shifted down) */
    WWC_RANGE = 1 << 19,                          /* a vertex of the pair outside 0..511 */
    WWC_CROSS = 1 << 20,                          /* the sides cross on the line (x1 > x4) */
    WWC_NONE = 1 << 21,                           /* no visible span */
    WWC_LSPAN = 1 << 22,                          /* a linear span (we0 == we1, bits 0-6 clear) */
    WWC_WIDE = 1 << 23,                           /* a perspective span with max W * width >= 2^23 or W 0 at both ends */
    WWC_HIDE = 1 << 24,                           /* hidden edge pixels clip the span */
    WWC_XQUAD = 1 << 25,                          /* a crossed quad */
    WWC_EDGE = 1 << 26,                           /* edge marking on */
    WWC_DRAW = 1 << 27,                           /* today's band walker gives the line to r3df_draw_span */
    WWC_W2 = 1 << 28,                             /* the polygon has a stepping-walker bit (P->w2) */
};
enum { WWT = 8192 };
static struct { uint32_t key, lines, px; } wwTab[WWT];
static uint32_t wwVisits[2][BAND + 1][16]; /* [a continued polygon][lines][wbuf | gour << 1 | tex << 2 | shadow << 3] */
static uint32_t wwSegs[2];                 /* side pairs made by visits: [0] first visits, [1] continued */
static void ww_add(uint32_t key, uint32_t px) {
    uint32_t h = (key * 2654435761u) >> 19;
    while (wwTab[h].lines && wwTab[h].key != key) h = (h + 1) & (WWT - 1);
    wwTab[h].key = key; wwTab[h].lines++; wwTab[h].px += px;
}
static uint32_t ww_side(const eside *E, int right) {
    uint32_t c = 0;
    if (E->kH) c |= right ? WWC_RH : WWC_LH;
    else if (E->kX) c |= right ? WWC_RX : WWC_LX;
    if (E->xattr) c |= right ? WWC_RXA : WWC_LXA;
    if (E->lin) c |= right ? WWC_RLIN : WWC_LLIN;
    else {
        if (E->w0 == E->w1) c |= right ? WWC_REQW : WWC_LEQW;
        const uint32_t A = E->w0 >> 1, B = E->w1 >> 1, K = E->xe2 - E->xe1, wa = E->wa;
        if (!((int32_t)E->xe1 >= 0 && (int32_t)E->xe2 > (int32_t)E->xe1 && K < 512 && A * K < (1u << 21) &&
              B < (1u << 16) && wa < (1u << 16) && A != 0 && !(B == 0 && wa == 0))) c |= right ? WWC_RNOSTEP : WWC_LNOSTEP;
        if ((int32_t)E->xe2 > (int32_t)E->xe1 && (uint64_t)A * (E->xe2 - E->xe1 - 1) >= (1u << 23)) c |= WWC_SHIFT;
    }
    if (((uint32_t)E->a->x | (uint32_t)E->a->y | (uint32_t)E->b->x | (uint32_t)E->b->y) > 511u) c |= WWC_RANGE;
    return c;
}
static void ww_count(const r3df_poly *P, int la, int lb, uint32_t d3) {
    if (walkTest || walkCap) return;
    const r3d_poly *polygon = P->p;
    const int tex = (P->kflags & R3DF_KF_ANYTEX) != 0, gour = !P->flat, shadow = polygon->mode == 3;
    const int edgeMark = (d3 & R3DF_BIT(5)) != 0, hide = polygon->alpha != 0 && !edgeMark;
    const int allTrans = (polygon->mode == 3 && polygon->id == 0) || (P->trans && polygon->alpha < 31 && (d3 & R3DF_BIT(3)));
    const uint32_t base = (polygon->wBuffer ? WWC_WBUF : 0) | (gour ? WWC_GOUR : 0) | (tex ? WWC_TEX : 0) |
        (shadow ? WWC_SHADOW : P->trans ? WWC_TRANS : 0) | (polygon->alpha == 0 ? WWC_WIRE : 0) |
        (polygon->crossed && polygon->size > 3 ? WWC_XQUAD : 0) | (edgeMark ? WWC_EDGE : 0) | (P->w2 ? WWC_W2 : 0);
    const int cont = la > P->top;
    wwVisits[cont][lb - la][(polygon->wBuffer ? 1 : 0) | (gour ? 2 : 0) | (tex ? 4 : 0) | (shadow ? 8 : 0)]++;
    ewalk w;
    r3df_walk_init(P, &w);
    eside E[2];
    E[0].a = E[1].a = 0;
    for (int l = la; l < lb; l++) {
        const r3d_vertex *pr[4];
        r3df_vwalk(P, &w, l, pr);
        int made = 0;
        for (int s = 0; s < 2; s++) if (!(E[s].a == pr[2 * s] && E[s].b == pr[2 * s + 1])) { r3df_side_make(&E[s], pr[2 * s], pr[2 * s + 1], polygon); made = 1; }
        if (made) wwSegs[cont]++;
        sidev sv[2];
        const int vadj = E[0].p0->x != E[0].p1->x || E[0].p0->x != E[1].a->x;
        r3df_side_x(&E[0], l, 1, 0, 0, &sv[0]);
        r3df_side_x(&E[1], l, 1, 1, vadj, &sv[1]);
        r3df_side_values(&E[0], P, l, 1, 0, &sv[0]);
        r3df_side_values(&E[1], P, l, 1, 1, &sv[1]);
        uint32_t c = base | ww_side(&E[0], 0) | ww_side(&E[1], 1), px = 0;
        uint32_t x1 = sv[0].lo[0], x2 = sv[0].hi[0], x3 = sv[1].lo[0], x4 = sv[1].hi[0];
        if (x2 > x1) x2--;
        if (x4 > x3) x4--;
        if (x2 > x3) x2 = x3;
        if (x1 > x2) x2 = x1;
        if (x2 > x3) x3 = x2;
        if (x3 > x4) x3 = x4;
        if (x1 > x4) c |= WWC_CROSS | WWC_DRAW;
        else if (x1 >= x4 + 1 || x1 >= 256) c |= WWC_NONE;
        else {
            uint32_t x1e = x1, x4e = x4 + 1;
            if (hide) {
                if (E[0].hideL) x1e = x2 + 1;
                if (E[1].hideR) x4e = x3;
                if (!(E[0].hideL && E[1].hideR) && x4e <= x1e) x4e = x1e + 1;
            }
            int va = (int)x1, vb = x4 + 1 < 256 ? (int)x4 + 1 : 256;
            const int xend = vb;
            if (!edgeMark && !allTrans) { if ((int)x1e > va) va = (int)x1e; if ((int)x4e < vb) vb = (int)x4e; }
            if (va != (int)x1 || vb != xend) c |= WWC_HIDE;
            const uint32_t we0 = (uint32_t)sv[0].w[0], we1 = (uint32_t)sv[1].w[0], W = x4 + 1 - x1, mx = we0 > we1 ? we0 : we1;
            const int lspan = we0 == we1 && !(we0 & 0x7F);
            if (lspan) c |= WWC_LSPAN;
            else if (!(we0 | we1) || R3DF_WIDE(mx, W)) c |= WWC_WIDE;
            if (polygon->alpha == 0 || (c & WWC_WIDE) || (P->trans && !allTrans && (c & WWC_HIDE))) c |= WWC_DRAW;
            px = vb > va ? (uint32_t)(vb - va) : 0;
        }
        ww_add(c, px);
    }
}
static void ww_print(void) {
    for (int i = 0; i < WWT; i++) if (wwTab[i].lines) fprintf(stderr, "r3df-ww key=0x%08x lines=%u px=%u\n", wwTab[i].key, wwTab[i].lines, wwTab[i].px);
    for (int c = 0; c < 2; c++) for (int n = 1; n <= BAND; n++) for (int k = 0; k < 16; k++)
        if (wwVisits[c][n][k]) fprintf(stderr, "r3df-wwv cont=%d lines=%d cls=%d visits=%u\n", c, n, k, wwVisits[c][n][k]);
    fprintf(stderr, "r3df-wws segs first=%u cont=%u\n", wwSegs[0], wwSegs[1]);
    for (int i = 0; i < 10; i++) fprintf(stderr, "r3df-w3back %s=%u\n", w3BackName[i], w3Back[i]);
}
#endif

/* ---- the frame -------------------------------------------------------------------------------------------- */
static void r3df_init_tables(void) {
    if (rcp32[2]) return;
    rcp32[0] = rcp32[1] = 0xFFFFFFFFu;
    for (uint32_t d = 2; d <= 512; d++) rcp32[d] = 0xFFFFFFFFu / d;
}


/* the frame's set-up (named for the speed model): the polygons in drawing order, their line ranges, textures,
 * classes and kernels, the counting sort by first band; returns the number of sorted polygons */
static int frameUses;
static __attribute__((noinline)) int r3df_frame_setup(const r3d_ctx *c, int count, int resetAt) {
    uint32_t d3 = c->disp3DCnt;
    if (d3 & R3DF_BIT(5)) {
        const uint32_t cid = (c->clearColor >> 24) & 0x3F;
        const int32_t cdepth = (c->clearDepth == 0x7FFF) ? 0xFFFFFF : (int32_t)(c->clearDepth << 9);
        if (clrRow.at[0] != cid || clrRow.dp[0] != cdepth) for (int x = 0; x < 256; x++) { clrRow.at[x] = cid; clrRow.dp[x] = cdepth; }
    }
    r3df_highlight = d3 & R3DF_BIT(1);

    /* the polygons in drawing order (opaque by index, then translucent by index), their line ranges, flatness and
     * flat colour: one pass over the lists (r3d4: the opaque ones as they come, the translucent ones from a list of
     * their indices), each polygon and its vertices read once here */
    static uint16_t transIdx[2048];
    int n = 0, nt = 0;
    for (int pass = 0; pass < 2; pass++) {
        const int m = pass ? nt : count;
        for (int j = 0; j < m; j++) {
            const int i = pass ? transIdx[j] : j;
            const r3d_poly *p = &c->polys[i];
            if (!pass && (p->alpha < 0x3F || p->textureFmt == 1 || p->textureFmt == 6)) { transIdx[nt++] = (uint16_t)i; continue; }
            r3df_poly *P = &pf[n++];
            P->p = p; P->ctx = c; P->idx = (uint16_t)i; P->tex = 0;
            const r3d_vertex *v = c->verts + p->vertices;
            const uint32_t c0 = v[0].color;
            int top = 192 * 2, bot = 0, flat = 1;
            for (int k = 0; k < p->size; k++) { if (v[k].y < top) top = v[k].y; if (v[k].y > bot) bot = v[k].y; flat &= v[k].color == c0; }
            if (top == bot) bot++;
            P->top = (int16_t)top; P->bot = (int16_t)bot;
            P->flat = (uint8_t)flat;
            P->color = ((uint32_t)(p->alpha ? p->alpha : 0x3F) << 18) | (c0 & 0x3FFFF);
        }
    }
    r3df_st.polys += (uint32_t)n;
    framePolys = n;
    /* If a packed attempt emptied the texture arena, resolve the
     * remaining first-pass lookups in order. The second pass below
     * then sees exactly the same cache as a normal setup after reset. */
    if (resetAt >= 0) {
        int i = 0;
        while (i < n && pf[i].idx != resetAt) i++;
        for (++i; i < n; i++) {
            if (pf[i].p->textureFmt && pf[i].bot > 0 && pf[i].top < 192)
                r3df_tex_get(c, pf[i].p);
        }
    }
    /* textures (in drawing order), classes and the count of polygons by first band in one pass over pf */
    int uses = 0;
    int32_t share = 0;
    uint32_t why0[8];
    memcpy(why0, r3df_st.specialWhy, sizeof why0);
    for (int attempt = (resetAt >= 0); attempt < 2; attempt++) {
        uses = 0;
        memset(bandCount, 0, sizeof(bandCount));
        memcpy(r3df_st.specialWhy, why0, sizeof why0);
        share = 0; memset(r3df_linerun, 0, sizeof r3df_linerun);
        for (int i = 0; i < n; i++) {
            r3df_poly *P = &pf[i];
            const r3d_poly *p = P->p;
            P->tex = 0;
            if (p->textureFmt && P->bot > 0 && P->top < 192) {
                P->tex = r3df_tex_get(c, p);
                if (!P->tex) uses |= R3DF_USES_UNCACHED;
            }
            r3df_classify(P, c);
            if (p->mode == 2) uses |= R3DF_USES_TOON;
            const int t = P->top < 0 ? 0 : P->top; active[i] = PL_NONE; /* (active: the third pass's, till the bands) */
            if (t >= 192 || P->bot <= 0 || P->bot <= t) P->top = 192;
            else {
                bandCount[t / BAND + 1]++; { const int b = P->bot < 192 ? P->bot : 192; active[i] = PL_OF(t, P->bot); r3df_linerun[t]++; r3df_linerun[b]--; }
                if (w2_asm_flags(P->kflags)) share += (P->bot < 192 ? P->bot : 192) - t;
            }
        }
        /* the arena was emptied while resolving: every entry handed out before it is gone; resolve again (the
         * entries decoded after the reset are found again; a second overflow reads from VRAM) */
        if (!r3df_setup_pass_end(r3df_linerun)) break; /* (the frame's line ranges too) */
    }
    frameUses = uses;
    w2Share = share;
    /* the toon table as RGBA6: read by the toon / highlight polygons only */
    if (uses & R3DF_USES_TOON) for (int i = 0; i < 32; i++) r3df_toon6[i] = rgba5to6(c->toonTable[i]);

    /* counting sort by first band */
    for (int b = 1; b < 49; b++) bandCount[b] += bandCount[b - 1];
    int nSorted = 0;
    {
        static uint16_t pos[49];
        memcpy(pos, bandCount, sizeof(pos));
        for (int i = 0; i < n; i++) {
            if (active[i] == PL_NONE) continue; /* (no polygon read again: they miss the data cache, EXP-0118) */
            const int last = PL_LAST(active[i]) > 5 ? 5 : PL_LAST(active[i]);
            byBand[pos[PL_FIRST(active[i])]++] = (uint16_t)(i << 3 | last);
            nSorted++;
        }
    }
    return nSorted;
}

/* the band's lines of the ring made ready to draw (named for the speed model): the lines of mask lm (bit l - L0) set
 * to the clear values where they may differ from them (all of each line when not sparse), their stencil zeroed
 * where a shadow polygon wrote it, their drawn ranges emptied */
static __attribute__((noinline)) void r3df_prep_band(int L0, uint32_t lm, uint32_t ccol, int32_t cdep, uint32_t cat) {
    lnrange *r = &lnR[L0];
#pragma GCC unroll 32
    for (int i = 0; i < BAND; i++) *(uint32_t *)(void *)&r[i] = LN_NONE_W; /* (one word store a line: aligned) */
    for (; lm; lm &= lm - 1) {
        const int l = L0 + __builtin_ctz(lm), s = (int)RSLOT(l);
        int a = rgLo[s], b = rgHi[s];
        if (!sparse) { a = 0; b = 256; }
        if (a < b) {
            const int n = b - a;
            if (!direct) fill_words(COLR(l) + a, ccol, n);
            fill_words((uint32_t *)(DEPR(l) + a), (uint32_t)cdep, n);
            fill_words(ATTR(l) + a, cat, n);
        }
        if (direct) {
            /* the colour: fb[0]'s row to the clear colour (where it is not already) */
            r3df_out *o = frameOut;
            uint32_t *d = coFb + l * 256;
            if (!o->keyOk[l] || o->key[l] != ccol) fill_words(d, ccol, 256);
            else if (o->lo[l] < o->hi[l]) fill_words(d + o->lo[l], ccol, o->hi[l] - o->lo[l]);
            o->keyOk[l] = 1; o->key[l] = ccol; o->lo[l] = o->hi[l] = 0;
        }
        if (stDirty[s] || !sparse) { memset(stR[s], 0, 256); stDirty[s] = 0; }
        stClear[l] = 0;
    }
}

#include "r3df_scan.h"
#ifdef V35_LIVE
#include "v35_view.inc"
#endif

#if R3DF_COUNTING
/* (census, counting builds) which packed-path tests a batch and its polygons fail, weighted by pixel visits */
enum { CEN_RANGE, CEN_NOTEX8, CEN_MODE, CEN_WIRE, CEN_WBUF, CEN_EQUAL, CEN_NEWD, CEN_WSH, CEN_SHAPE, CEN_VXY, CEN_VZ,
    CEN_WS, CEN_N };
static const char *cenName[CEN_N] = { "range", "notex8", "mode", "wire", "wbuf", "equal", "newd", "wshift", "shape",
    "vxy", "vz", "ws" };
static uint64_t cenBatches, cenBatchMask[8], cenBatchPx[8], cenFirst[CEN_N + 1][2], cenEach[CEN_N][2], cenFmt[8][2],
    cenMode[4][2], cenTrans[2], cenGour[2], cenRows, cenPx, cenElig[3][2], cenOnlyW[2], cenWshift[64];
static uint64_t cenWsKind[3][2], cenBatchCount[4], cenAA, cenHas[CEN_N + 4], cenMaxPolys, cenRest[2], cenRestB, cenTex16[2], cenNewdOpq[2];
static void scan_census(const r3d_ctx *c, int nSorted, int firstLine, uint32_t d3) {
    static int on = -1;
    if (on < 0) on = getenv("R3DF_CENSUS") != NULL;
    if (!on) return;
    cenBatches++;
    /* batch gate: 1 = not direct (edge marking off / blending off / fog on), 2 = not the first line, 4 = list size */
    const int bm = (!((d3 & R3DF_BIT(5)) && (d3 & R3DF_BIT(3)) && !(d3 & R3DF_BIT(7))) ? 1 : 0) | (firstLine ? 2 : 0) |
        (nSorted < 48 || nSorted > 512 ? 4 : 0);
    cenBatchMask[bm]++;
    cenBatchCount[(d3 >> 5) & 1]++;
    cenBatchCount[2 + ((d3 >> 7) & 1)]++;
    uint64_t bpx = 0;
    int allOk = 1, onlyW = 1;
    uint32_t has = 0;
    if (d3 & R3DF_BIT(4)) cenAA++;
    if ((uint64_t)framePolys > cenMaxPolys) cenMaxPolys = (uint64_t)framePolys;
    uint64_t restPx = 0; int restOk = 1;
    for (int i = 0; i < framePolys; i++) {
        r3df_poly *p = pf + i;
        if (p->top >= 192) continue;
        const r3d_poly *a = p->p;
        const r3d_vertex *v = c->verts + a->vertices;
        uint32_t f = 0;
        if (p->top < 0 || p->bot > 192 || p->bot <= p->top) f |= 1u << CEN_RANGE;
        if (!(p->kflags & R3DF_KF_TEX8)) f |= 1u << CEN_NOTEX8;
        if (a->mode) f |= 1u << CEN_MODE;
        if (!a->alpha) f |= 1u << CEN_WIRE;
        if (a->wBuffer) f |= 1u << CEN_WBUF;
        if (a->depthTestEqual) f |= 1u << CEN_EQUAL;
        if (a->transNewDepth) f |= 1u << CEN_NEWD;
        if (a->wShift < -30 || a->wShift > 30) f |= 1u << CEN_WSH;
        if (!a->size || a->size > 10 || a->crossed > 1 || a->id >= 64) f |= 1u << CEN_SHAPE;
        for (int k = 0; k < a->size; k++) {
            if ((uint32_t)v[k].x > 256 || (uint32_t)v[k].y > 192) f |= 1u << CEN_VXY;
            if ((uint32_t)v[k].z >= 0x1000000u) f |= 1u << CEN_VZ;
            if (scan_w(v + k, a->wShift) - 1u >= 32767u) f |= 1u << CEN_WS;
            if (k == a->size - 1 && (f >> CEN_WS & 1)) {
                int z0 = 0, big = 0;
                for (int q = 0; q < a->size; q++) { uint32_t ww = scan_w(v + q, a->wShift); z0 |= !ww; big |= ww > 32767u; }
                cenWsKind[z0 ? 0 : big ? 1 : 2][0]++;
            }
        }
        /* pixel visits: the reference walk's spans, clipped */
        uint64_t px = 0, rows = 0;
        {
            ewalk w;
            r3df_walk_init(p, &w);
            const int t = p->top < 0 ? 0 : p->top, b = p->bot > 192 ? 192 : p->bot;
            for (int l = t; l < b; l++) {
                espan e;
                if (!r3df_walk_line(p, &w, l, &e, d3)) continue;
                int x1 = e.x1 < 0 ? 0 : e.x1, x4 = e.x4 > 256 ? 256 : e.x4;
                if (x4 > x1) { px += (uint64_t)(x4 - x1); rows++; }
            }
        }
        bpx += px; cenRows += rows; cenPx += px;
        int first = 0;
        while (first < CEN_N && !(f >> first & 1)) first++;
        cenFirst[first][0]++; cenFirst[first][1] += px;
        for (int k = 0; k < CEN_N; k++) if (f >> k & 1) { cenEach[k][0]++; cenEach[k][1] += px; }
        cenFmt[a->textureFmt & 7][0]++; cenFmt[a->textureFmt & 7][1] += px;
        cenMode[a->mode & 3][0]++; cenMode[a->mode & 3][1] += px;
        if (p->trans) { cenTrans[0]++; cenTrans[1] += px; }
        if (!p->flat) { cenGour[0]++; cenGour[1] += px; }
        cenWshift[(a->wShift + 32) & 63]++;
        if (f >> CEN_WS & 1) { int q = 0; for (; q < 3 && !cenWsKind[q][0]; q++); }
        if (f) allOk = 0;
        if (f & ~(1u << CEN_WBUF)) onlyW = 0;
        has |= f;
        if (p->kflags & R3DF_KF_TEX16) { cenTex16[0]++; cenTex16[1] += px; }
        if (a->transNewDepth && !p->trans) { cenNewdOpq[0]++; cenNewdOpq[1] += px; }
        /* what still fails with W, TEX16 and opaque new-depth admitted */
        uint32_t g = f & ~((1u << CEN_WBUF) | (1u << CEN_VZ));
        if ((p->kflags & R3DF_KF_TEX16) && !a->mode) g &= ~(1u << CEN_NOTEX8);
        if (!p->trans) g &= ~(1u << CEN_NEWD);
        if (g) { restOk = 0; restPx += px; }
    }
    cenBatchPx[bm] += bpx;
    for (int k = 0; k < CEN_N; k++) if (has >> k & 1) cenHas[k]++;
    cenRest[0] += restPx; cenRest[1] += bpx;
    if (restOk) cenRestB++;
    /* batches whose every polygon passes (0: as now; 1: W admitted) with the batch gate passed */
    if (!bm && allOk) { cenElig[0][0]++; cenElig[0][1] += bpx; }
    if (!bm && onlyW) { cenElig[1][0]++; cenElig[1][1] += bpx; }
    if (onlyW) { cenOnlyW[0]++; cenOnlyW[1] += bpx; }
}
static void scan_census_print(void) {
    if (!cenBatches) return;
    fprintf(stderr, "r3df-census batches=%llu edge_on=%llu edge_off=%llu fog_on=%llu polys_rows=%llu px=%llu\n",
        (unsigned long long)cenBatches, (unsigned long long)cenBatchCount[1], (unsigned long long)cenBatchCount[0],
        (unsigned long long)cenBatchCount[3], (unsigned long long)cenRows, (unsigned long long)cenPx);
    for (int i = 0; i < 8; i++) if (cenBatchMask[i])
        fprintf(stderr, "r3df-census gate notdirect=%d notfirst=%d size=%d batches=%llu px=%llu\n", i & 1, i >> 1 & 1, i >> 2 & 1,
            (unsigned long long)cenBatchMask[i], (unsigned long long)cenBatchPx[i]);
    fprintf(stderr, "r3df-census eligible now=%llu/%llu px, with W=%llu/%llu px, polys pass but W (any gate)=%llu/%llu px\n",
        (unsigned long long)cenElig[0][0], (unsigned long long)cenElig[0][1], (unsigned long long)cenElig[1][0],
        (unsigned long long)cenElig[1][1], (unsigned long long)cenOnlyW[0], (unsigned long long)cenOnlyW[1]);
    fprintf(stderr, "r3df-census ws-fail polys: w0=%llu over32767=%llu other=%llu\n", (unsigned long long)cenWsKind[0][0],
        (unsigned long long)cenWsKind[1][0], (unsigned long long)cenWsKind[2][0]);
    fprintf(stderr, "r3df-census aa=%llu maxpolys=%llu tex16 polys=%llu px=%llu newd-on-opaque polys=%llu px=%llu\n",
        (unsigned long long)cenAA, (unsigned long long)cenMaxPolys, (unsigned long long)cenTex16[0], (unsigned long long)cenTex16[1],
        (unsigned long long)cenNewdOpq[0], (unsigned long long)cenNewdOpq[1]);
    fprintf(stderr, "r3df-census with W+TEX16+opaque-newd admitted: batches all-pass=%llu; px of still-failing polys=%llu of %llu\n",
        (unsigned long long)cenRestB, (unsigned long long)cenRest[0], (unsigned long long)cenRest[1]);
    for (int k = 0; k < CEN_N; k++) if (cenHas[k]) fprintf(stderr, "r3df-census batches-with %s=%llu\n", cenName[k], (unsigned long long)cenHas[k]);
    for (int k = 0; k <= CEN_N; k++) if (cenFirst[k][0])
        fprintf(stderr, "r3df-census first-fail %s polys=%llu px=%llu\n", k < CEN_N ? cenName[k] : "none",
            (unsigned long long)cenFirst[k][0], (unsigned long long)cenFirst[k][1]);
    for (int k = 0; k < CEN_N; k++) if (cenEach[k][0])
        fprintf(stderr, "r3df-census fails %s polys=%llu px=%llu\n", cenName[k], (unsigned long long)cenEach[k][0],
            (unsigned long long)cenEach[k][1]);
    for (int k = 0; k < 8; k++) if (cenFmt[k][0])
        fprintf(stderr, "r3df-census fmt %d polys=%llu px=%llu\n", k, (unsigned long long)cenFmt[k][0], (unsigned long long)cenFmt[k][1]);
    for (int k = 0; k < 4; k++) if (cenMode[k][0])
        fprintf(stderr, "r3df-census mode %d polys=%llu px=%llu\n", k, (unsigned long long)cenMode[k][0], (unsigned long long)cenMode[k][1]);
    fprintf(stderr, "r3df-census trans polys=%llu px=%llu gouraud polys=%llu px=%llu\n", (unsigned long long)cenTrans[0],
        (unsigned long long)cenTrans[1], (unsigned long long)cenGour[0], (unsigned long long)cenGour[1]);
    fprintf(stderr, "r3df-census wshift");
    for (int k = 0; k < 64; k++) if (cenWshift[k]) fprintf(stderr, " %d=%llu", k - 32, (unsigned long long)cenWshift[k]);
    fprintf(stderr, "\n");
}
#endif

int r3df_frame(const r3d_ctx *c, int count, int firstLine) {
    r3df_init_tables();
    r3df_st.frames++;
    r3df_frame_open(c); /* (r3df_lcd_end(0), and r3df_dframe: how the frame is drawn, EXP-0118) */
    uint32_t d3 = c->disp3DCnt;
    /* the clear values */
    uint32_t cc = c->clearColor;
    uint32_t ccol = R3DF_BIT(26) | rgba5to6(((cc & 0x001F0000) >> 1) | (cc & 0x00007FFF));
    int32_t cdep = (c->clearDepth == 0x7FFF) ? 0xFFFFFF : (int32_t)(c->clearDepth << 9);
    uint32_t cat = ((cc & R3DF_BIT(15)) >> 2) | ((cc & 0x3F000000) >> 18) | ((cc & 0x3F000000) >> 24) |
        ((uint32_t)(((cc & 0x001F0000) && ((cc & 0x001F0000) >> 16) < 31)) << 12);
    /* (rfin) the clear pixel's alpha in bits 16 (0) and 17 (not 63) */
    if (!(ccol & 0xFC0000u)) cat |= ATT_Z | ATT_N;
    else if ((ccol & 0xFC0000u) != 0xFC0000u) cat |= ATT_N;

    int firstBand = firstLine / BAND;
    r3df_out *const o = c->out;
    if (o && o->palette) {
        if (firstLine) r3df_out_unpack(o, c->fb[0]);
        else o->palette = 0;
    }
    sparse = r3df_sparse && o;
    /* (rfin) the colour straight into fb[0]: which frames, r3dx_bands.c r3df_frame_open. DF_*'s bits stand where
     * DISP3DCNT's and r3df_cuts' did (the control flow here is the profile's) */
    const uint32_t df = r3df_dframe;
    direct = r3df_direct && o && (df & R3DF_BIT(5)) && (df & R3DF_BIT(3)) && !(df & R3DF_BIT(7));
    frameOut = o;
    if (d3 & R3DF_BIT(5)) {
        for (int i = 0; i < 8; i++) edge6[i] = R3DF_BIT(26) | rgba5to6((0x1Fu << 15) | c->edgeColor[i]);
    }
    r3df_tex_frame_open(c);
    int resetAt = -1;
    const int fuse = R3DF_CUT_SCAN | R3DF_CUT_FUSE;
    if (direct && !firstLine && !nds_r3d_watch && (r3df_cuts & fuse & df) == fuse &&
        count >= 48 && count <= SCAN_LIMIT && !c->polys->wBuffer) {
#ifdef V35_LIVE
        int result = v35_try(c, ccol, cdep, cat, count);
        V35_COUNT(if (r3df_scan_palette >= 3) v35_line(result));
#ifdef V35_VERIFY
        if (result) v35_oracle(c, ccol, cdep, cat, count);
#endif
        if (!result) {
            c->out->palette = 0;
            r3df_lcd.on = 0;
            result = r3df_scan_frame(c, ccol, cdep, cat, count);
        }
#else
        int result = r3df_scan_frame(c, ccol, cdep, cat, count);
#endif
        if (result > 0) {
            framePolys = 0; /* no watch list */
            r3df_st.polys += (uint32_t)count;
            r3df_lcd_end(c->out->palette);
            return 0; /* every polygon is textured, cached and mode 0 */
        }
        if (result < 0) resetAt = -1 - result;
    }
    const int nSorted = r3df_frame_setup_1p(c, count, resetAt);
    const int uses = frameUses;
#if R3DF_COUNTING
    scan_census(c, nSorted, firstLine, d3);
#endif
    if (direct && firstLine == 0 && (r3df_cuts & df & R3DF_CUT_SCAN) && nSorted >= 48 && nSorted <= 512 &&
        !pf[PIDX(byBand[0])].p->wBuffer && r3df_scan_frame(c, ccol, cdep, cat, 0)) {
        r3df_lcd_end(c->out->palette);
        return uses;
    }
    /* (r3dwalk2's bits 0-1 switch r3d6; bits 4 and up the general walker, R3DF_W3_ONLY: r3d6 off for its tests) */
    const int w2on = (r3df_walk2 & 3) && !(r3df_walk2 & R3DF_W3_ONLY) ? r3df_w2_mask(nSorted) : 0;
    /* the general walker (r3df_walk3.h): W-buffered frames (NooDS sets wBuffer for a whole list at SWAP_BUFFERS) in
     * which r3d6's assembler does not run (one walker a frame on the calculator: two taking turns cost instruction
     * fetches, r3d6); on the PC beside r3d6's C body. Only W-buffered polygons are its */
    const int w3on = (r3df_walk2 & 3) && !(r3df_walk2 & R3DF_W3_OFF) && w2on != 2 && nSorted &&
        pf[PIDX(byBand[0])].p->wBuffer;

    if (direct) {
        if (coMode != 2 || coFb != c->fb[0]) {
            for (int l = 0; l < 192; l++) coLine[l] = (intptr_t)(c->fb[0] + l * 256) - (intptr_t)DEPR(l);
            coMode = 2; coFb = c->fb[0];
        }
        ringColStale = 1;
    }
    else {
        if (coMode != 1) { for (int l = 0; l < 192; l++) coLine[l] = -1024; coMode = 1; }
        if (ringColStale) { ringKeyOk = 0; ringColStale = 0; }
    }
    /* the ring's clean words: a change of the clear values makes every slot dirty */
    if (!ringKeyOk || ringCol != ccol || ringDep != cdep || ringAtt != cat) {
        for (int s = 0; s < RING; s++) { rgLo[s] = 0; rgHi[s] = 256; }
        ringCol = ccol; ringDep = cdep; ringAtt = cat; ringKeyOk = 1;
    }
    if (sparse) {
        /* the uniform word: the clear colour, fogged when the clear attributes carry the fog bit */
        uint32_t U = ccol;
        if ((d3 & R3DF_BIT(7)) && (cat & 0x2000)) {
            fogp f;
            fog_params(c, &f);
            U = fog_blend(&f, ccol, fog_density(&f, cdep));
        }
        if (!o->rowOk || o->u != U) {
            /* lines above the bands drawn now (a re-render from a later band) still show the old row: into fb[0] */
            if (o->rowOk && firstBand > 0) {
                for (int l = 0; l < firstBand * BAND; l++)
                    if (o->uni[l]) { fill_words(c->fb[0] + l * 256, o->u, 256); o->uni[l] = 0; o->cov[l] = 0; o->keyOk[l] = 1; o->key[l] = o->u; o->lo[l] = o->hi[l] = 0; }
            }
            fill_words(o->row, U, 256);
            o->u = U; o->rowOk = 1;
        }
        frameU = U;
    }
    int nActive = 0, next = 0;
    /* polygons that start above firstBand and reach it */
    while (next < nSorted) {
        const int v = byBand[next];
        /* (the counting sort left the polygons of band b at bandCount[b] .. bandCount[b + 1] - 1) */
        if (next >= bandCount[firstBand]) break;
        if ((v & 7) >= firstBand) active[nActive++] = (uint16_t)v;
        next++;
    }
    /* keep them in drawing order (pf index order) */
    for (int i = 1; i < nActive; i++) { uint16_t v = active[i]; int j = i; while (j > 0 && active[j - 1] > v) { active[j] = active[j - 1]; j--; } active[j] = v; }

    const int nBands = 192 / BAND;
    for (int band = firstBand; band < nBands; band++) {
        int L0 = band * BAND;
        /* merge the polygons starting in this band (already in drawing order) into the active list */
        int a = 0, m = 0, start = next;
        while (next < nSorted) {
            /* (the band's starting polygons end where the counting sort put the next band's: no polygon read here nor in
             * the merge, whose test is the entry's last band, EXP-0118) */
            if (next >= bandCount[band + 1]) break;
            next++;
        }
        int b = start;
        while (a < nActive || b < next) {
            uint16_t va = a < nActive ? active[a] : 0xFFFF, vb = b < next ? byBand[b] : 0xFFFF;
            uint16_t v;
            if (va < vb) { v = va; a++; } else { v = vb; b++; }
            if ((v & 7) >= band) scanWork.merged[m++] = v;
        }
        memcpy(active, scanWork.merged, (size_t)m * sizeof(uint16_t));
        nActive = m;

        /* the band's lines inside some polygon's line range (sparse); every line otherwise */
        uint32_t lm = 0xFFFFFFFFu;
        if (sparse) {
            lm = 0; /* (from the frame's line ranges merged, r3df_setup_pass_end: one to three as a rule, not every polygon) */
            for (int k = 1; k <= r3df_linerun[0]; k++) {
                const int la = r3df_linerun[2 * k] > L0 ? r3df_linerun[2 * k] - L0 : 0;
                const int lb = r3df_linerun[2 * k + 1] < L0 + BAND ? r3df_linerun[2 * k + 1] - L0 : BAND;
                if (la < lb) lm |= (lb - la == 32 ? 0xFFFFFFFFu : ((1u << (lb - la)) - 1)) << la;
            }
        }
#if R3DF_COUNTING
        {
            uint32_t lmc = 0;
            for (int k = 0; k < nActive; k++) {
                const r3df_poly *P = &pf[PIDX(active[k])]; int la = P->top > L0 ? P->top : L0, lb = P->bot < L0 + BAND ? P->bot : L0 + BAND;
                for (int l = la; l < lb && l < 192; l++) lmc |= 1u << (l - L0);
            }
            r3df_st.linesPoly += (uint32_t)__builtin_popcount(lmc);
            cntDrawn = 0;
        }
#endif
        r3df_prep_rows(L0, lm, ccol, cdep, cat, w3on & sparse);
        /* (a frame without a stepping walker has its own loop: no test per polygon-band, rfin) */
        if (!(w2on | w3on)) for (int k = 0; k < nActive; k++) {
            r3df_poly *P = &pf[PIDX(active[k])];
            int la = P->top > L0 ? P->top : L0, lb = P->bot < L0 + BAND ? P->bot : L0 + BAND;
            if (la >= lb) continue;
            r3df_kspan ks;
            r3df_kspan_poly(P, &ks);
#if R3DF_COUNTING
            ww_count(P, la, lb, d3);
#endif
            R3DF_CNT(r3df_st.w2Back[0] += (uint32_t)(lb - la));
            SMALL_POLY(P, la, lb, d3, &ks); /* (perf/small-poly: the band walker for every band it does not take) */
        }
        /* the general walker's frames (wwalk2): its polygons whole (it gives a band back only for a vertex outside
         * 0..511 or a switched-off class) */
        else if (w3on) for (int k = 0; k < nActive; k++) {
            r3df_poly *P = &pf[PIDX(active[k])];
            int la = P->top > L0 ? P->top : L0, lb = P->bot < L0 + BAND ? P->bot : L0 + BAND;
            if (la >= lb) continue;
            r3df_kspan ks;
            r3df_kspan_poly(P, &ks);
#if R3DF_COUNTING
            ww_count(P, la, lb, d3);
#endif
            /* (no small-polygon path here: w3 makes MKDS's polygons of 1..8 lines for 2,980 cycles a visit against
             * r3df_small_poly's 4,400, and the extra code costs kspan_poly fetches: +4.54 ms at 8 lines, +2.98 ms at
             * 1 line, DEVNOTES "A direct path for polygons of a few lines") */
            int lw = la;
            const int w3go = w3_takes(P);
            if (w3go) {
#if W2_ASM
                if (r3df_use_asm) lw = W3_BAND(P, la, lb, d3, &ks); else
#endif
#if W3_C
                lw = r3df_w3_band(P, la, lb, d3, &ks);
#else
                {}
#endif
            }
            R3DF_CNT(r3df_st.w2Back[w3go ? 1 : 0] += (uint32_t)(lb - lw));
            if (lw < lb) r3df_band_poly_rows(P, lw, lb, d3, &ks);
        }
        else for (int k = 0; k < nActive; k++) {
            r3df_poly *P = &pf[PIDX(active[k])];
            int la = P->top > L0 ? P->top : L0, lb = P->bot < L0 + BAND ? P->bot : L0 + BAND;
            if (la >= lb) continue;
            r3df_kspan ks;
            r3df_kspan_poly(P, &ks);
#if R3DF_COUNTING
            ww_count(P, la, lb, d3);
#endif
#if !defined(__arm__)
            /* (w2on 1: the PC's C walker, where the calculator has no walker: the same small polygons) */
            if (w2on == 1 && lb - la <= R3DF_SMALL_LINES && !(r3df_walk2 & R3DF_SMALL_OFF)) { r3df_small_poly(P, la, lb, d3, &ks); continue; }
#endif
            int lw = la;
            const int w2go = w2on == 2 ? P->w2 : (w2_bits(P->p, P->flat, (P->kflags & R3DF_KF_ANYTEX) != 0) & 1);
            if (w2go) {
#if W2_ASM
                if (w2on == 2) lw = r3df_w2_band_arm(P, la, lb, d3, &ks); else
#endif
                lw = r3df_w2_band(P, la, lb, d3, &ks);
            }
            R3DF_CNT(r3df_st.w2Back[w2go ? 1 : 0] += (uint32_t)(lb - lw));
            if (lw < lb) R3DF_REST(P, lw, lb, d3, &ks);
        }
        R3DF_CNT(r3df_st.linesDrawn += (uint32_t)__builtin_popcount(cntDrawn));
        /* what the band's lines hold now: their drawn ranges (fog on the clear plane makes a whole line dirty when
         * it is not sparse) */
        for (uint32_t m = lm; m; m &= m - 1) {
            const int l = L0 + __builtin_ctz(m), s = (int)RSLOT(l);
            lnHas[l] = lnR[l].lo <= lnR[l].hi1;
            /* (the finish runs over the range rounded to 4 pixels: fog changes the clear pixels there too) */
            if (sparse) { rgLo[s] = lnR[l].lo & ~3; rgHi[s] = (lnR[l].hi1 + 4) & ~3; }
            else { rgLo[s] = 0; rgHi[s] = 256; }
        }
        if (sparse) for (uint32_t m = ~lm; m; m &= m - 1) lnHas[L0 + __builtin_ctz(m)] = 0;
        /* finish one line behind (edge marking reads the line below): the line above this band, then the band's
         * lines but its last; without edge marking and fog the band's lines are final now */
        if (d3 & (R3DF_BIT(5) | R3DF_BIT(7))) {
            if (band > firstBand) r3df_finish_rows(c, L0 - 1, 1);
            for (int l = L0; l < L0 + BAND - 1; l++) r3df_finish_rows(c, l, l > firstBand * BAND);
            if (band == nBands - 1) r3df_finish_rows(c, 191, 1);
        }
        else r3df_copy_rows(c, L0);
    }
    return uses;
}

void r3df_watch_end(const r3d_ctx *c, uint32_t mapGenBatch, uint32_t mapGenNow) {
    (void)c;
    if (mapGenBatch != mapGenNow) r3df_st.midMapChange++;
    /* the textures of the batch: any source changed since? */
    static uint32_t lastFrame;
    if (lastFrame == r3df_st.frames) return;
    lastFrame = r3df_st.frames;
    for (int i = 0; i < framePolys; i++) {
        if (!pf[i].tex) continue;
        if (r3df_tex_changed_since(pf[i].ctx, pf[i].p, pf[i].tex)) { r3df_st.midTexChange++; break; }
    }
}

void r3df_stats_print(void) {

    const r3df_stats *s = &r3df_st;
    static const char *cls[R3DF_CLS_COUNT] = { "flat", "texflat", "texgour", "gour", "trans", "mask", "shadow", "special" };
    fprintf(stderr, "r3df frames=%u rerenders=%u polys=%u polylines=%u spans=%u edgepx=%u fogpx=%u walk_diff=%u lines_poly=%u lines_drawn=%u\n",
        s->frames, s->rerenders, s->polys, s->polyLines, s->spans, s->edgeMarkPx, s->fogPx, s->walkDiff, s->linesPoly, s->linesDrawn);
#if R3DF_COUNTING
    fprintf(stderr, "r3df-small on=%d max_lines=%d visits=%u lines=%u drawspan=%u\n", !(r3df_walk2 & R3DF_SMALL_OFF), R3DF_SMALL_LINES,
        smallVisits, smallLines, smallDraw);
#endif
    fprintf(stderr, "r3df-tex lookups=%u hits=%u decodes=%u mismatch=%u overflow256=%u uncached=%u resets=%u hashed=%u decoded=%u"
        " arena_peak=%u arena=%u mid_tex_change=%u mid_map_change=%u" R3DF_KNOWN_FMT "\n", s->texLookups, s->texHits, s->texDecodes,
        s->texMismatch, s->texOverflow, s->texUncached, s->texResets, s->texBytesHashed, s->texBytesDecoded,
        s->arenaPeak, s->arenaSize, s->midTexChange, s->midMapChange R3DF_KNOWN_ARGS);
    fprintf(stderr, "r3df-walk bands=%u segs=%u lines shared=%u direct=%u persp=%u linear=%u drawspan=%u cross=%u none=%u\n", s->wkBands,
        s->wkSegs, s->wkLines[0], s->wkLines[1], s->wkLines[2], s->wkLines[3], s->wkLines[4], s->wkLines[5], s->wkLines[6]);
    fprintf(stderr, "r3df-walk2 lines direct=%u persp=%u linear=%u none=%u back: polygon=%u line=%u segment lines: asm=%u c=%u\n",
        s->w2Lines[0], s->w2Lines[1], s->w2Lines[2], s->w2Lines[3], s->w2Back[0], s->w2Back[1], s->w2Lines[4], s->w2Lines[5]);
    fprintf(stderr, "r3df-occ written/lost-under-opaque/lost-under-flat-depth-opaque/not-written:");
    for (int i = 0; i < R3DF_CLS_COUNT; i++) if (s->occW[i] | s->occSkip[i]) fprintf(stderr, " %s=%u/%u/%u/%u", cls[i], s->occW[i],
        s->occLost[i][0], s->occLost[i][1], s->occSkip[i]);
    fprintf(stderr, "\nr3df-edge groups of 8 pixels scanned=%u with an edge pixel=%u pixels scanned=%u; groups a kernel was given an edge"
        " word for=%u, edge pixels outside them=%u\n", s->edgeGroups[0], s->edgeGroups[1], s->edgeGroups[2], s->edgeGroups[3], s->edgeGroups[4]);
    fprintf(stderr, "r3df-walk kinds");
    for (int i = 0; i < 32; i++) if (s->wkKind[i]) fprintf(stderr, " %s%s%s%s%s=%u", i & 1 ? "X" : "Y", i & 2 ? "l" : "p", i & 4 ? "g" : "f",
        i & 8 ? "w" : "z", i & 16 ? "n" : "t", s->wkKind[i]);
    fprintf(stderr, "\n");
    fprintf(stderr, "r3df-walk px shared=%u direct=%u persp=%u linear=%u drawspan=%u cross=%u\n", s->wkPx[0], s->wkPx[1],
        s->wkPx[2], s->wkPx[3], s->wkPx[4], s->wkPx[5]);
    fprintf(stderr, "r3df-special equal=%u wrap=%u uncached=%u tex32=%u decal=%u toon=%u highlight=%u\n", s->specialWhy[0],
        s->specialWhy[1], s->specialWhy[2], s->specialWhy[3], s->specialWhy[4], s->specialWhy[5], s->specialWhy[6]);
    fprintf(stderr, "r3df-class");
    for (int i = 0; i < R3DF_CLS_COUNT; i++) fprintf(stderr, " %s=%u/%u", cls[i], s->classPx[i], s->classSpans[i]);
    fprintf(stderr, "\n");
#if R3DF_COUNTING
    spn_print();
    scan_census_print();
    scan_general_print();
    ww_print();
    r3df_knt_print();
#endif
}

/* tests/suites/r3df: the band walker (r3df_band_poly) against the per-line walk (r3df_walk_line) on every line of
 * every polygon of c's list, in bands of BAND lines from line `first`: returns the number of lines whose spans differ
 * (bounds, the edge values the polygon's kernels read, visibility); nothing is drawn */
int r3df_test_walk(const r3d_ctx *c, int count, int first) {
    r3df_init_tables();
    walkTest = 1; walkTestBad = 0; walkTestLines = 0;
    for (int i = 0; i < count; i++) {
        r3df_poly P;
        memset(&P, 0, sizeof P);
        const r3d_poly *p = &c->polys[i];
        const r3d_vertex *v = c->verts + p->vertices;
        P.p = p; P.ctx = c; P.idx = (uint16_t)i;
        int top = 192 * 2, bot = -1000, flat = 1;
        for (int j = 0; j < p->size; j++) { if (v[j].y < top) top = v[j].y; if (v[j].y > bot) bot = v[j].y; flat &= v[j].color == v[0].color; }
        if (top == bot) bot++;
        P.top = (int16_t)top; P.bot = (int16_t)bot; P.flat = (uint8_t)flat;
        P.kflags = p->textureFmt ? R3DF_KF_TEX8 : 0;
        int la = top > first ? top : first, lb = bot < 192 ? bot : 192;
        for (int L0 = la - la % BAND; L0 < lb; L0 += BAND) {
            int a = la > L0 ? la : L0, b = lb < L0 + BAND ? lb : L0 + BAND;
            if (a < b) r3df_band_poly_test(&P, a, b, c->disp3DCnt, 0);
        }
    }
    walkTest = 0;
    return walkTestBad;
}

/* tests/suites/r3df: the assembler walker's polygons as the frame finds them (rfin: w2_asm_flags on the classified
 * flags, then w2_asm_rest) against w2_bits' bit 1, on every polygon of c's list; returns the polygons that differ */
int r3df_test_w2class(const r3d_ctx *c, int count) {
    r3df_init_tables();
    int bad = 0;
    for (int i = 0; i < count; i++) {
        r3df_poly P;
        memset(&P, 0, sizeof P);
        const r3d_poly *p = &c->polys[i];
        const r3d_vertex *v = c->verts + p->vertices;
        int flat = 1;
        for (int j = 0; j < p->size; j++) flat &= v[j].color == v[0].color;
        P.p = p; P.ctx = c; P.idx = (uint16_t)i; P.flat = (uint8_t)flat;
        P.color = ((uint32_t)(p->alpha ? p->alpha : 0x3F) << 18) | (v[0].color & 0x3FFFF);
        r3df_classify(&P, c);
        const int a = w2_asm_flags(P.kflags) && w2_asm_rest(p), b = (w2_bits(p, flat, p->textureFmt != 0) & 2) != 0;
        if (a != b && bad++ < 4)
            fprintf(stderr, "r3df_test_w2class poly %d: flags %d / w2_bits %d (fmt %d wbuf %d flat %d mode %d alpha %d crossed %d size %d)\n",
                i, a, b, p->textureFmt, p->wBuffer, flat, p->mode, p->alpha, p->crossed, p->size);
    }
    return bad;
}

/* tests/suites/r3df: the stepping walker (r3df_w2_band) on every polygon of c's list, in bands of BAND lines from
 * line `first`. mode 0: every line it makes against the per-line walk (r3df_walk_line): bounds, the edge values
 * the polygon's kernels read, visibility; returns the lines that differ. mode 1: every polygon-band drawn with it
 * (and the band walker from the line where it stops) against the band walker alone, the kernel calls recorded
 * instead of made: which kernel, every field the call's path sets (r3df_draw_span's spans included), and the
 * lines' drawn ranges and stencil-clear marks after; returns the polygon-bands that differ. *made: the lines
 * (mode 0) or kernel calls and lines (mode 1: [0] calls, [1] lines) the stepping walker made. kf: per polygon,
 * kernel flags to add (R3DF_KF_WHITE, R3DF_KF_TRANS | R3DF_KF_BLEND: the single-pass kernels' polygons) */
int r3df_test_walk2(const r3d_ctx *c, int count, int first, int mode, const uint32_t *kf, long *made) {
    enum { CAPMAX = CAP_W * 4 * BAND };
    static int32_t capA[CAPMAX], capB[CAPMAX];
    static lnrange lnA[BAND];
    static uint8_t stA[BAND];
    r3df_init_tables();
    int bad = 0;
    walkTestBad = 0; walkTestLines = 0;
    for (int i = 0; i < count; i++) {
        r3df_poly P;
        memset(&P, 0, sizeof P);
        const r3d_poly *p = &c->polys[i];
        const r3d_vertex *v = c->verts + p->vertices;
        P.p = p; P.ctx = c; P.idx = (uint16_t)i;
        int top = 192 * 2, bot = -1000, flat = 1;
        for (int j = 0; j < p->size; j++) { if (v[j].y < top) top = v[j].y; if (v[j].y > bot) bot = v[j].y; flat &= v[j].color == v[0].color; }
        if (top == bot) bot++;
        P.top = (int16_t)top; P.bot = (int16_t)bot; P.flat = (uint8_t)flat;
        P.kflags = (p->textureFmt ? R3DF_KF_TEX8 | (kf ? kf[i] : 0) : 0) | (p->wBuffer ? R3DF_KF_WBUF : 0) | (flat ? 0 : R3DF_KF_GOUR);
        P.trans = (P.kflags & R3DF_KF_TRANS) != 0;
        P.cls = p->textureFmt ? R3DF_CLS_TEX_FLAT : R3DF_CLS_FLAT;
        P.color = 0xFFFFFFu;
        P.kern = P.kernP = cap_kernL;
        const int w2 = w2_bits(p, flat, (P.kflags & R3DF_KF_ANYTEX) != 0);
        int la = top > first ? top : first, lb = bot < 192 ? bot : 192;
        for (int L0 = la - la % BAND; L0 < lb; L0 += BAND) {
            const int a = la > L0 ? la : L0, b = lb < L0 + BAND ? lb : L0 + BAND;
            if (a >= b) continue;
            if (mode == 0) { if (w2) r3df_w2_band_test(&P, a, b, c->disp3DCnt); continue; }
            r3df_kspan ks;
            int nA, lw = a;
            walkCap = 1; capMax = CAPMAX;
            for (int pass = 0; pass < 2; pass++) {
                for (int l = a; l < b; l++) { lnR[l].lo = 255; lnR[l].hi1 = 0; stClear[l] = 1; }
                capBuf = pass ? capB : capA; capN = 0;
                r3df_kspan_poly(&P, &ks);
                if (pass && w2) {
#if W2_ASM
                    if ((w2 & 2) && r3df_use_asm) lw = r3df_w2_band_arm(&P, a, b, c->disp3DCnt, &ks); else
#endif
                    lw = r3df_w2_band(&P, a, b, c->disp3DCnt, &ks);
                    if (made) { made[0] += capN / CAP_W; made[1] += lw - a; made[2] += w2AsmMade; }
                    w2AsmMade = 0;
                }
                if (!pass || lw < b) r3df_band_poly_test(&P, pass ? lw : a, b, c->disp3DCnt, &ks);
                if (!pass) {
                    nA = capN;
                    memcpy(lnA, lnR + a, (size_t)(b - a) * sizeof lnA[0]); memcpy(stA, stClear + a, (size_t)(b - a));
                }
            }
            walkCap = 0;
            int d = nA != capN || nA > CAPMAX || memcmp(capA, capB, (size_t)(nA > CAPMAX ? 0 : nA) * sizeof capA[0]) ||
                memcmp(lnA, lnR + a, (size_t)(b - a) * sizeof lnA[0]) || memcmp(stA, stClear + a, (size_t)(b - a));
            if (d && bad++ < 4) {
                int r = 0;
                while (r < nA && r < capN && capA[r] == capB[r]) r++;
                fprintf(stderr, "r3df_test_walk2 poly %d lines %d-%d (stepped to %d): %d / %d words, first difference in call %d word %d: %d / %d (kind %d / %d)\n",
                    i, a, b, lw, nA, capN, r / CAP_W, r % CAP_W, r < nA ? capA[r] : -1, r < capN ? capB[r] : -1,
                    capA[r - r % CAP_W], capB[r - r % CAP_W]);
            }
        }
    }
    if (mode == 0) { if (made) made[0] += walkTestLines; return walkTestBad; }
    return bad;
}

/* tests/suites/r3df (perf/small-poly): the small-polygon path (r3df_small_poly's body) on every polygon-band of c's list
 * of at most maxLines lines, in bands of BAND lines from line `first`, against the band walker (r3df_band_poly's
 * body): every kernel call recorded (which kernel and every field its path sets; r3df_draw_span's spans as their
 * espan), the lines' drawn ranges and stencil-clear marks after; returns the polygon-bands that differ. made[0]:
 * kernel calls, made[1]: lines compared. kf: per polygon, kernel flags to add. The polygon's record as
 * r3df_test_walk3 makes it */
#if !defined(_TINSPIRE) && !defined(NDS_TNS_PARITY)
/* (in the small path's section, its buffers allocated, its message there too: nothing of the base moves) */
static const char smallTestMsg[] R3DF_SMALL_TRO =
    "r3df_test_small poly %d lines %d-%d: %d / %d words, first difference in call %d word %d: %d / %d (kind %d / %d)\n";
R3DF_SMALL_TEST int r3df_test_small(const r3d_ctx *c, int count, int first, int maxLines, const uint32_t *kf, long *made) {
    enum { CAPMAX = CAP_W * 4 * BAND };
    int32_t *const capA = malloc(2 * CAPMAX * sizeof *capA), *const capB = capA ? capA + CAPMAX : NULL;
    lnrange lnA[BAND];
    uint8_t stA[BAND];
    if (!capA) return -1;
    r3df_init_tables();
    int bad = 0;
    for (int l = 0; l < 192; l++) coLine[l] = 1024 * (intptr_t)l + (intptr_t)ringB - (intptr_t)DEPR(l); /* (as a direct frame's) */
    coMode = 0;
    for (int i = 0; i < count; i++) {
        r3df_poly P;
        memset(&P, 0, sizeof P);
        const r3d_poly *p = &c->polys[i];
        const r3d_vertex *v = c->verts + p->vertices;
        P.p = p; P.ctx = c; P.idx = (uint16_t)i;
        int top = 192 * 2, bot = -1000, flat = 1;
        for (int j = 0; j < p->size; j++) { if (v[j].y < top) top = v[j].y; if (v[j].y > bot) bot = v[j].y; flat &= v[j].color == v[0].color; }
        if (top == bot) bot++;
        P.top = (int16_t)top; P.bot = (int16_t)bot; P.flat = (uint8_t)flat;
        P.kflags = (p->textureFmt ? R3DF_KF_TEX8 | (kf ? kf[i] : 0) : 0) | (p->wBuffer ? R3DF_KF_WBUF : 0) | (flat ? 0 : R3DF_KF_GOUR) |
            (p->mode == 3 ? (p->id == 0 ? R3DF_KF_MASK : R3DF_KF_SHADOW) | R3DF_KF_TRANS : 0) |
            (p->depthTestEqual ? R3DF_KF_EQUAL : 0) | (p->transNewDepth ? R3DF_KF_NEWD : 0);
        P.trans = (P.kflags & R3DF_KF_TRANS) != 0;
        P.cls = p->textureFmt ? R3DF_CLS_TEX_FLAT : R3DF_CLS_FLAT;
        P.color = 0xFFFFFFu;
        P.kern = P.kernP = cap_kernL;
        int la = top > first ? top : first, lb = bot < 192 ? bot : 192;
        for (int L0 = la - la % BAND; L0 < lb; L0 += BAND) {
            const int a = la > L0 ? la : L0, b = lb < L0 + BAND ? lb : L0 + BAND;
            if (a >= b || b - a > maxLines) continue;
            r3df_kspan ks;
            int nA = 0;
            walkCap = 1; capMax = CAPMAX;
            for (int pass = 0; pass < 2; pass++) {
                for (int l = a; l < b; l++) { lnR[l].lo = 255; lnR[l].hi1 = 0; stClear[l] = (uint8_t)((l * 7 + i) & 1); }
                capBuf = pass ? capB : capA; capN = 0;
                r3df_kspan_poly(&P, &ks);
                if (pass) r3df_small_poly_cap(&P, a, b, c->disp3DCnt, &ks);
                else r3df_band_poly_test(&P, a, b, c->disp3DCnt, &ks);
                if (!pass) {
                    nA = capN;
                    memcpy(lnA, lnR + a, (size_t)(b - a) * sizeof lnA[0]); memcpy(stA, stClear + a, (size_t)(b - a));
                }
            }
            walkCap = 0;
            if (made) { made[0] += capN / CAP_W; made[1] += b - a; }
            int d = nA != capN || nA > CAPMAX || memcmp(capA, capB, (size_t)(nA > CAPMAX ? 0 : nA) * sizeof capA[0]) ||
                memcmp(lnA, lnR + a, (size_t)(b - a) * sizeof lnA[0]) || memcmp(stA, stClear + a, (size_t)(b - a));
            if (d && bad++ < 4) {
                int r = 0;
                while (r < nA && r < capN && capA[r] == capB[r]) r++;
                fprintf(stderr, smallTestMsg, i, a, b, nA, capN, r / CAP_W, r % CAP_W, r < nA ? capA[r] : -1, r < capN ? capB[r] : -1,
                    capA[r - r % CAP_W], capB[r - r % CAP_W]);
            }
        }
    }
    free(capA);
    return bad;
}
#endif

#if defined(__arm__) && W3_C
/* (r3df_test_walk3: what r3df_w3z_poly_arm leaves, by the band walker with its calls recorded) */
extern void (*r3df_z_rest_cap)(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k);
int r3df_w3z_poly_arm(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k);
static long w3zRest;
static void w3z_rest_cap(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) { w3zRest += lb - la; r3df_band_poly_test(P, la, lb, d3, k); }
#endif
/* tests/suites/r3df: the general stepping walker (r3df_w3_band) on every polygon of c's list, as r3df_test_walk2:
 * mode 0 every line it makes against the per-line walk; mode 1 every polygon-band drawn with it (and the band walker
 * from the line where it stops) against the band walker alone, the kernel calls recorded (made[0] calls, made[1]
 * lines it made; of them made[2] by r3df_w3_lines_arm, made[3] by r3df_w3z_poly_arm). kf: per polygon, kernel flags to add.
 * The record as r3df_classify makes the fields the walkers read: trans for shadows, the mask and shadow flags, Gouraud, W-buffer */
#if W3_C
int r3df_test_walk3(const r3d_ctx *c, int count, int first, int mode, const uint32_t *kf, long *made) {
    enum { CAPMAX = CAP_W * 4 * BAND };
    static int32_t capA[CAPMAX], capB[CAPMAX];
    static lnrange lnA[BAND];
    static uint8_t stA[BAND];
    r3df_init_tables();
    int bad = 0;
    walkTestBad = 0; walkTestLines = 0;
    /* (wwalk2) a colour offset of its own for every line (recorded with each kernel call, never dereferenced: the
     * recording kernels draw nothing); the next frame makes coLine again */
    for (int l = 0; l < 192; l++) coLine[l] = 1024 * (intptr_t)l + (intptr_t)ringB - (intptr_t)DEPR(l); /* (as a direct frame's) */
    coMode = 0;
    for (int i = 0; i < count; i++) {
        r3df_poly P;
        memset(&P, 0, sizeof P);
        const r3d_poly *p = &c->polys[i];
        const r3d_vertex *v = c->verts + p->vertices;
        P.p = p; P.ctx = c; P.idx = (uint16_t)i;
        int top = 192 * 2, bot = -1000, flat = 1;
        for (int j = 0; j < p->size; j++) { if (v[j].y < top) top = v[j].y; if (v[j].y > bot) bot = v[j].y; flat &= v[j].color == v[0].color; }
        if (top == bot) bot++;
        P.top = (int16_t)top; P.bot = (int16_t)bot; P.flat = (uint8_t)flat;
        P.kflags = (p->textureFmt ? R3DF_KF_TEX8 | (kf ? kf[i] : 0) : 0) | (p->wBuffer ? R3DF_KF_WBUF : 0) | (flat ? 0 : R3DF_KF_GOUR) |
            (p->mode == 3 ? (p->id == 0 ? R3DF_KF_MASK : R3DF_KF_SHADOW) | R3DF_KF_TRANS : 0);
        P.trans = (P.kflags & R3DF_KF_TRANS) != 0;
        P.cls = p->textureFmt ? R3DF_CLS_TEX_FLAT : R3DF_CLS_FLAT;
        P.color = 0xFFFFFFu;
        P.kern = P.kernP = cap_kernL;
        int la = top > first ? top : first, lb = bot < 192 ? bot : 192;
        for (int L0 = la - la % BAND; L0 < lb; L0 += BAND) {
            const int a = la > L0 ? la : L0, b = lb < L0 + BAND ? lb : L0 + BAND;
            if (a >= b) continue;
            if (mode == 0) { r3df_w3_band_test(&P, a, b, c->disp3DCnt); continue; }
            r3df_kspan ks;
            int nA, lw = a;
            walkCap = 1; capMax = CAPMAX; capEdge = c->disp3DCnt & 0x20 ? -1 : 0; capAttr = capEdge | ~0x4000; capSt = p->mode == 3 ? -1 : 0;
            capNoDirect = W2_ASM && !p->wBuffer && r3df_use_asm;
            for (int pass = 0; pass < 2; pass++) {
                for (int l = a; l < b; l++) { lnR[l].lo = 255; lnR[l].hi1 = 0; stClear[l] = (uint8_t)((l * 7 + i) & 1); }
                capBuf = pass ? capB : capA; capN = 0;
                r3df_kspan_poly(&P, &ks);
                if (pass) {
#if W2_ASM
                    if (p->wBuffer && r3df_use_asm) lw = r3df_w3_band_arm_cap(&P, a, b, c->disp3DCnt, &ks); else
                    if (r3df_use_asm) {
                        w3zRest = 0; r3df_z_rest_cap = w3z_rest_cap;
                        P.kernP = cap_kernP;
                        r3df_w3z_poly_arm(&P, a, b, c->disp3DCnt, &ks);
                        P.kernP = cap_kernL;
                        r3df_z_rest_cap = 0; lw = b;
                        if (made) made[3] += b - a - w3zRest;
                    }
                    else
#endif
                    lw = r3df_w3_band_cap(&P, a, b, c->disp3DCnt, &ks);
                    if (made) { made[0] += capN / CAP_W; made[1] += lw - a; made[2] += w3AsmMade; }
                    w3AsmMade = 0;
                }
                if (!pass || lw < b) r3df_band_poly_test(&P, pass ? lw : a, b, c->disp3DCnt, &ks);
                if (!pass) {
                    nA = capN;
                    memcpy(lnA, lnR + a, (size_t)(b - a) * sizeof lnA[0]); memcpy(stA, stClear + a, (size_t)(b - a));
                }
            }
            walkCap = 0; capEdge = capAttr = capSt = -1; capNoDirect = 0;
            int d = nA != capN || nA > CAPMAX || memcmp(capA, capB, (size_t)(nA > CAPMAX ? 0 : nA) * sizeof capA[0]) ||
                memcmp(lnA, lnR + a, (size_t)(b - a) * sizeof lnA[0]) || memcmp(stA, stClear + a, (size_t)(b - a));
            if (d && bad++ < 4) {
                int r = 0;
                while (r < nA && r < capN && capA[r] == capB[r]) r++;
                fprintf(stderr, "r3df_test_walk3 poly %d lines %d-%d (stepped to %d): %d / %d words, first difference in call %d word %d: %d / %d (kind %d / %d)\n",
                    i, a, b, lw, nA, capN, r / CAP_W, r % CAP_W, r < nA ? capA[r] : -1, r < capN ? capB[r] : -1,
                    capA[r - r % CAP_W], capB[r - r % CAP_W]);
            }
        }
    }
    if (mode == 0) { if (made) made[0] += walkTestLines; return walkTestBad; }
    return bad;
}

/* tests/suites/r3df (EXP-0118): the W-buffered polygons of c's list as white textured ones, drawn (not recorded) by
 * the walker's assembler instance (on the PC its C body) and by the band walker with the two-pass kernels: every
 * line's colour, depth and attribute words (the edge bit only with edge marking), its drawn range and stencil mark
 * must be the same. Every other eight of them are translucent ones in place of white, with and without blending and the new
 * depth: hidden ends (r3df_w3_clip_arm). tex8 / tex16: a texture of 64 x 32 indices below 256, lut its colours, some of
 * alpha 0, then 256 opaque ones, then 256 of any alpha. made: [0] pixels drawn, [1] lines */
int r3df_test_walk3_white(const r3d_ctx *c, int count, const uint8_t *tex8, const uint16_t *tex16, const uint32_t *lut, long *made) {
    static lblk before[BAND], ref[BAND];
    static uint32_t row[BAND][260], rowRef[BAND][260];
    static lnrange lnA[BAND];
    static uint8_t stA[BAND];
    r3df_init_tables();
    int bad = 0;
    const int cuts = r3df_cuts;
    uint32_t seed = 0x9E3779B9u;
    for (int i = 0; i < count; i++) {
        r3d_poly q = c->polys[i];
        if (!q.wBuffer) continue;
        const r3d_vertex *v = c->verts + q.vertices;
        const int w16 = i & 1, opaque = (i >> 1) & 1, own = (i >> 2) & 1, edge = (c->disp3DCnt >> 5) & 1, trans = (i >> 3) & 1, nd = trans & (i >> 4), blend = (c->disp3DCnt >> 3) & 1;
        q.mode = 0; q.transNewDepth = (uint8_t)nd; q.alpha = 0x3F; q.textureFmt = 3; q.sizeS = 64; q.sizeT = 32; q.repeatS = q.repeatT = 1; q.flipS = q.flipT = 0;
        r3df_tex t;
        memset(&t, 0, sizeof t);
        t.kind = w16 ? R3DF_TEX_IDX16 : R3DF_TEX_IDX8; t.data = w16 ? (void *)tex16 : (void *)tex8; t.lut = lut + 256 * (trans ? 2 : opaque); t.lutN = 256; t.shT = 6;
        r3df_poly P;
        memset(&P, 0, sizeof P);
        P.p = &q; P.ctx = c; P.idx = (uint16_t)i; P.tex = &t;
        int top = 192 * 2, bot = -1000;
        for (int j = 0; j < q.size; j++) { if (v[j].y < top) top = v[j].y; if (v[j].y > bot) bot = v[j].y; }
        if (top == bot) bot++;
        P.top = (int16_t)top; P.bot = (int16_t)bot; P.flat = 1;
        P.kflags = (w16 ? R3DF_KF_TEX16 : R3DF_KF_TEX8) | R3DF_KF_WBUF | R3DF_KF_WHITE | (opaque ? R3DF_KF_OPAQUETEX : 0);
        P.cls = R3DF_CLS_TEX_FLAT; P.color = 0xFFFFFFu;
        P.kern = r3df_ktab[R3DF_KB_WHITE][w16][0][0]; P.kernP = r3df_ktab[R3DF_KB_WHITE][w16][2][0];
        if (trans) {
            P.trans = 1; P.cls = R3DF_CLS_TRANS;
            P.kflags = (w16 ? R3DF_KF_TEX16 : R3DF_KF_TEX8) | R3DF_KF_WBUF | R3DF_KF_TRANS | (blend ? R3DF_KF_BLEND : 0) | (nd ? R3DF_KF_NEWD : 0);
            P.kern = blend ? r3df_ktab[nd ? R3DF_KB_TRANS_ND : R3DF_KB_TRANS][w16][0][0] : r3df_k_generic;
            P.kernP = blend ? r3df_ktab[nd ? R3DF_KB_TRANS_ND : R3DF_KB_TRANS][w16][2][0] : r3df_k_vcol_w;
        }
        for (int L0 = top - top % BAND; L0 < bot && L0 < 192; L0 += BAND) {
            const int a = top > L0 ? top : L0, b0 = bot < 192 ? bot : 192, b = b0 < L0 + BAND ? b0 : L0 + BAND, n = b - a;
            if (a >= b) continue;
            for (int l = 0; l < n; l++) for (int x = 0; x < 256; x++) {
                seed = seed * 1664525u + 1013904223u;
                before[l].col[x] = seed >> 6; before[l].dep[x] = (int32_t)(seed >> ((seed >> 5 & 3) ? 8 : 12)); before[l].att[x] = seed >> 15;
            }
            /* (something nearer in front of the line's left part, or all of it) */
            if (i >> 5 & 1) for (int l = 0; l < n; l++) {
                seed = seed * 1664525u + 1013904223u;
                for (int x = 0, e = (seed >> 9 & 7) ? (int)(seed >> 12 & 255) : 256; x < e; x++) before[l].dep[x] = (int32_t)(seed >> 30);
            }
            r3df_kspan ks;
            for (int pass = 0; pass < 2; pass++) {
                r3df_cuts = pass ? cuts | R3DF_CUT_WPASS : cuts & ~R3DF_CUT_WPASS;
                for (int l = a; l < b; l++) {
                    RINGL(l) = before[l - a];
                    lnR[l].lo = i >> 5 & 1 ? 0 : 255; lnR[l].hi1 = i >> 5 & 1 ? 255 : 0; stClear[l] = (uint8_t)((l * 7 + i) & 1);
                    memset(row[l - a], 0x5A, sizeof row[0]);
                    coLine[l] = own ? (intptr_t)(row[l - a] + 2) - (intptr_t)RINGL(l).dep : -1024;
                }
                r3df_kspan_poly(&P, &ks);
                int lw = a;
                if (pass) {
#if W2_ASM
                    if (r3df_use_asm) lw = W3_BAND(&P, a, b, c->disp3DCnt, &ks); else
#endif
                    lw = r3df_w3_band(&P, a, b, c->disp3DCnt, &ks);
                }
                if (lw < b) r3df_band_poly(&P, lw, b, c->disp3DCnt, &ks);
                for (int l = a; l < b; l++) if (!edge) for (int x = 0; x < 256; x++) RINGL(l).att[x] &= ~0x4000u;
                if (!pass) {
                    for (int l = a; l < b; l++) ref[l - a] = RINGL(l);
                    memcpy(rowRef, row, sizeof row); memcpy(lnA, lnR + a, (size_t)n * sizeof lnA[0]); memcpy(stA, stClear + a, (size_t)n);
                }
            }
            r3df_cuts = cuts;
            int d = memcmp(rowRef, row, sizeof row) || memcmp(lnA, lnR + a, (size_t)n * sizeof lnA[0]) || memcmp(stA, stClear + a, (size_t)n);
            for (int l = a; l < b; l++) {
                d |= memcmp(&ref[l - a], &RINGL(l), sizeof ref[0]) != 0;
                if (made) { made[1]++; for (int x = 0; x < 256; x++) made[0] += ref[l - a].dep[x] != before[l - a].dep[x]; }
            }
            if (d && bad++ < 4) fprintf(stderr, "r3df_test_walk3_white poly %d (16-bit %d opaque %d own row %d edge %d) lines %d-%d differ\n", i, w16, opaque, own, edge, a, b);
        }
    }
    coMode = 0;
    return bad;
}
#endif

#if defined(__arm__)
/* EXP-0118: the packed scan's edge walk and its spans in C, for r3dx_sides.c */
int r3df_scan_edge_ref(scan_edge *e, const r3d_poly *a, int n) __attribute__((alias("r3df_scan_edge")));
int r3df_scan_sides_ref(scan_span *sp, const r3df_poly *p, int single) __attribute__((alias("r3df_scan_sides")));
const scan_curve *r3df_scan_profile_ref(scan_mem *m, uint32_t **cursor, uint32_t *end, const r3d_vertex *l,
    const r3d_vertex *b, int w0, int w1, int h, int isolated) __attribute__((alias("r3df_scan_profile")));
_Static_assert(offsetof(scan_mem, curves) == SCAN_CURVES_AT, "scan_mem.curves");
/* the small polygons' lines and the tables they write to, for r3dx_small.c and r3dx_small_arm.S */
void r3df_small_poly_ref(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) __attribute__((alias("r3df_small_poly")));
extern uint8_t r3df_st_ref[RING][256] __attribute__((alias("stR")));
extern uint8_t r3df_stclear_ref[192] __attribute__((alias("stClear")));
extern intptr_t r3df_coline_ref[193] __attribute__((alias("coLine")));
extern uint32_t r3df_rcp32_ref[513] __attribute__((alias("rcp32")));
/* the general walker's polygons in C and its marks, for r3dx_w3_set_arm.S */
#if W2_ASM
int r3df_w3_band_ref(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) __attribute__((alias("r3df_w3_band_arm")));
#endif
extern uint8_t r3df_stdirty_ref[RING] __attribute__((alias("stDirty")));
_Static_assert(offsetof(w3side, x) == 0 && offsetof(w3side, s0) == 64 && offsetof(w3side, ds) == 68 && offsetof(w3side, t0) == 72 && offsetof(w3side, dt) == 76 && offsetof(w3side, r0) == 80 && offsetof(w3side, dr) == 84 && offsetof(w3side, g0) == 88 && offsetof(w3side, dg) == 92 && offsetof(w3side, b0) == 96 && offsetof(w3side, db) == 100 && offsetof(w3side, hideL) == 120 && offsetof(w3a, S) == 0 && sizeof(w3a) == 668 && sizeof(lblk) == 3104 &&
    offsetof(lblk, dep) == 1024 && W3S_XMAJ == 1 && W3S_NEG == 2 && W3S_FSTEP == 16 && W3S_FLINE == 32 && W3P_TEX == 1 && W3P_GOUR == 2 &&
    W3P_MASK == 4 && W3P_ST == 8 && W3P_TRANSNC == 16 && W3P_HR == 32 && W3P_HL == 64 && W3P_EDGE == 128 && W3P_CLIP == 0x10000 &&
    W3_D1 == 128 && offsetof(r3df_poly, cls) == 18 && offsetof(r3df_poly, flat) == 19 && offsetof(r3df_poly, trans) == 21 &&
    offsetof(r3df_poly, kernP) == 32 && offsetof(r3df_poly, color) == 36 && offsetof(r3d_poly, clockwise) == 24 &&
    offsetof(r3d_poly, mode) == 25 && offsetof(r3d_poly, alpha) == 26 && offsetof(r3df_kspan, color) == 136 &&
    R3DF_CLS_TEX_FLAT == 1 && R3DF_KB_WHITE == 0 && (R3DF_CUT_WPASS | R3DF_CUT_SOLID | R3DF_CUT_FAR | R3DF_CUT_LAZY) == 0xE2 && R3DF_W3_NOXMAJ == 0x40 &&
    R3DF_KF_ANYTEX == 0x28003 && (R3DF_KF_WHITE | R3DF_KF_EQUAL | R3DF_KF_UNCACHED | R3DF_KF_DECAL | R3DF_KF_TOON | R3DF_KF_HIGHL) == 0xC4E0,
    "r3df_w3_poly_arm's offsets and bits (r3dx_w3_set_arm.S)");
#endif
/* (r3dx_bands.c r3df_fog_row) */
void r3df_fog_line_ref(const r3d_ctx *c, int line, int x0, int x1) __attribute__((alias("r3df_fog_line")));
extern intptr_t r3df_coLine[193] __attribute__((alias("coLine")));
#if defined(__arm__)
/* (r3dx_rows.c) */
extern uint16_t r3df_rglo_ref[RING] __attribute__((alias("rgLo"))), r3df_rghi_ref[RING] __attribute__((alias("rgHi")));
void r3df_prep_band_ref(int L0, uint32_t lm, uint32_t ccol, int32_t cdep, uint32_t cat) __attribute__((alias("r3df_prep_band")));
void r3df_band_poly_ref(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) __attribute__((alias("r3df_band_poly")));
void r3df_finish_line_ref(const r3d_ctx *c, int line, int haveUp) __attribute__((alias("r3df_finish_line")));
void r3df_copy_band_ref(const r3d_ctx *c, int L0) __attribute__((alias("r3df_copy_band")));
#endif
/* (r3dx_setup.c) */
extern r3df_poly r3df_pf_ref[2048] __attribute__((alias("pf")));
extern uint16_t r3df_byband_ref[2048] __attribute__((alias("byBand"))), r3df_active_ref[2048] __attribute__((alias("active")));
extern uint16_t r3df_bandcount_ref[49] __attribute__((alias("bandCount")));
extern struct r3df_clrrow r3df_clrrow_ref __attribute__((alias("clrRow")));
_Static_assert(sizeof(struct r3df_clrrow) == sizeof clrRow, "clrRow");
extern int r3df_framepolys_ref __attribute__((alias("framePolys"))), r3df_frameuses_ref __attribute__((alias("frameUses")));
extern int32_t r3df_w2share_ref __attribute__((alias("w2Share")));
int r3df_frame_setup_ref(const r3d_ctx *c, int count, int resetAt) __attribute__((alias("r3df_frame_setup")));
void r3df_classify_ref(r3df_poly *P, const r3d_ctx *c) __attribute__((alias("r3df_classify")));
/* (r3dx_bands.c ring_place) */
extern int r3df_ringkey_ref __attribute__((alias("ringKeyOk")));
extern uint8_t r3df_lnhas_ref[192 + BAND] __attribute__((alias("lnHas")));
extern uint32_t r3df_edge6_ref[8] __attribute__((alias("edge6")));
/* (r3dx_w3_set_arm.S r3df_kspan_poly_arm; the calls: r3df_int.h) */
void r3df_kspan_poly_ref(const r3df_poly *P, r3df_kspan *k) __attribute__((alias("r3df_kspan_poly")));
#if defined(__arm__)
_Static_assert(offsetof(r3df_poly, p) == 0 && offsetof(r3df_poly, tex) == 4 && offsetof(r3df_poly, flat) == 19 && offsetof(r3df_poly, color) == 36 &&
    offsetof(r3df_tex, kind) == 28 && offsetof(r3df_tex, shT) == 29 && offsetof(r3df_tex, rowFlags) == 36 && offsetof(r3df_tex, data) == 44 &&
    offsetof(r3df_tex, lut) == 48 && R3DF_TEX_IDX8 == 1 && R3DF_TEX_IDX16 == 3 && ATT_N == 0x20000, "r3df_kspan_poly_arm: P, tex");
_Static_assert(offsetof(r3d_poly, sizeS) == 8 && offsetof(r3d_poly, sizeT) == 10 && offsetof(r3d_poly, repeatS) == 13 && offsetof(r3d_poly, repeatT) == 14 &&
    offsetof(r3d_poly, flipS) == 15 && offsetof(r3d_poly, flipT) == 16 && offsetof(r3d_poly, wShift) == 21 && offsetof(r3d_poly, wBuffer) == 22 &&
    offsetof(r3d_poly, id) == 27 && offsetof(r3d_poly, fog) == 30, "r3df_kspan_poly_arm: the polygon");
_Static_assert(offsetof(r3df_kspan, S) == 0 && offsetof(r3df_kspan, m) == 68 && offsetof(r3df_kspan, tex8) == 84 && offsetof(r3df_kspan, tex16) == 88 &&
    offsetof(r3df_kspan, tex32) == 92 && offsetof(r3df_kspan, lut) == 96 && offsetof(r3df_kspan, maskS) == 100 && offsetof(r3df_kspan, maskT) == 104 &&
    offsetof(r3df_kspan, shT) == 108 && offsetof(r3df_kspan, fbS) == 112 && offsetof(r3df_kspan, fbT) == 116 && offsetof(r3df_kspan, loS) == 120 &&
    offsetof(r3df_kspan, hiS) == 124 && offsetof(r3df_kspan, loT) == 128 && offsetof(r3df_kspan, hiT) == 132 && offsetof(r3df_kspan, color) == 136 &&
    offsetof(r3df_kspan, polyId) == 156 && offsetof(r3df_kspan, fogBit) == 160 && offsetof(r3df_kspan, dsh) == 164 && offsetof(r3df_kspan, dlsh) == 168 &&
    offsetof(r3df_kspan, poly) == 180 && offsetof(r3df_kspan, rowFlags) == 184 && offsetof(r3df_kspan, over) == 192 && offsetof(r3df_kspan, dsk) == 196, "r3df_kspan_poly_arm: k");
#endif
