/* A line renderer for dense, Z-buffered indexed-texture scenes. The pixel loop sees
 * one packed depth/attribute row, one colour row, a byte per translucent ID.
 *
 * Z lives in bits 8..31, the last opaque ID in 0..5. Bit 6 marks a polygon
 * edge, bit 7 an untouched depth (possibly blended colour). Comparing the
 * old word with (new Z << 8) | 255 implements strict depth independent of ID.
 * The opaque pass precedes every translucent job, so only an opaque texel
 * in the translucent pass needs to invalidate an earlier translucent ID.
 *
 * Jobs occupy two ARM926 cache lines. The complete job list, band lists,
 * four active and two saved depth rows, spans, profiles and LUTs overlay ringB.
 * may_alias permits this use in the host build with strict aliasing on. */
#include "r3df_scan_job.h"
#ifdef R3DF_PLANE_TRACE
#include <stdio.h>
static FILE *scanTrace;
#endif

/* scan_curve_key: defined in r3df_scan_job.h */
typedef struct __attribute__((may_alias)) {
    const uint32_t *lut;
    uint32_t mod;
    const uint32_t *dst;
} scan_lut_key;
/* The four depth rows fit in the first page of the optional rows block.
 * The saved boundary and the translucent IDs live in its second page. */
typedef struct __attribute__((may_alias)) {
    uint32_t z[SCAN_BAND][256];
    uint32_t prev[2][256];
    uint8_t trans[SCAN_BAND][256];
} scan_rows;
_Static_assert(sizeof(scan_rows) <= R3DF_ROWS_BYTES && R3DF_ROWS_BYTES % 4096u == 0 &&
    sizeof(((scan_rows *)0)->z) == 4096u, "one page for active depth rows");

/* Only setup needs these keys. Before drawing a single line the
 * palette builder has consumed all of them and the rows can reuse it. */
typedef struct __attribute__((may_alias)) {
    const r3df_tex *tex[SCAN_LIMIT];
    uint32_t mod[SCAN_LIMIT];
    uint16_t link[SCAN_LIMIT];
} pal_material;
_Static_assert(sizeof(pal_material) <= sizeof(scan_rows), "palette setup fits local rows");
typedef struct __attribute__((may_alias)) {
    union {
        scan_rows local;
        pal_material material;
    };
    uint32_t empty[256];
    /* Keep the same ringB scratch budget as the original six 264-word
     * rows and 258-word clear row, including the two side guards.
     * A list that used to overflow must still take the normal walker. */
    uint32_t reserved[(SCAN_BAND+2)*8 + 2 - sizeof(void *) / 4];
    scan_job *job;       /* the frame's jobs: jobs[] below, or pf's memory (r3df_scan_frame) */
    uint32_t nz[194], ed[192], orz[192];
    uint16_t count[192 / SCAN_BAND];
    uint16_t rows[192 / SCAN_BAND][SCAN_ACTIVE];
    scan_curve_key curves[64];
    scan_lut_key colors[64];
    _Alignas(32) scan_job jobs[SCAN_LIMIT];
} scan_mem;
_Static_assert(sizeof(((scan_mem *)0)->jobs) <= sizeof(pf), "pf holds a packed frame's jobs");
static scan_rows *scanRows;
void r3df_set_rows(void *block) {
    scanRows = (scan_rows *)block;
}
void *r3df_rows(void) { return scanRows; }

R3DF_INLINE uint32_t scan_w(const r3d_vertex *v, int s) {
    return s < 0 ? (uint32_t)v->w << -s : (uint32_t)v->w >> s;
}
R3DF_INLINE uint32_t scan_blend(uint32_t x, uint32_t y) {
    uint32_t a = (y >> 18) & 63, b = 63 - a;
    if (!(x & 0xFC0000u)) return y;
    /* For 0 <= p <= 63^2, floor(p/63) = (p + (p>>6) + 1)>>6.
     * Red and blue are twelve bits apart, enough to do both at once. */
    const uint32_t rb = 0x3F03Fu, g = 0xFC0u;
    uint32_t p = (x & rb) * b + (y & rb) * a, q = (x & g) * b + (y & g) * a;
    p += ((p >> 6) & rb) + 0x1001u;
    q += ((q >> 6) & g) + 0x40u;
    uint32_t old = x & 0xFC0000u, src = y & 0xFC0000u;
    return ((p >> 6) & rb) | ((q >> 6) & g) | (old > src ? old : src);
}

R3DF_INLINE uint32_t scan_mod(uint32_t t, uint32_t c) {
    const uint32_t r = (((t & 63) + 1) * ((c & 63) + 1) - 1) >> 6;
    const uint32_t g = ((((t >> 6) & 63) + 1) * (((c >> 6) & 63) + 1) - 1) >> 6;
    const uint32_t b = ((((t >> 12) & 63) + 1) * (((c >> 12) & 63) + 1) - 1) >> 6;
    const uint32_t a = ((((t >> 18) & 63) + 1) * (((c >> 18) & 63) + 1) - 1) >> 6;
    return r | g << 6 | b << 12 | a << 18;
}
/* The clear colour of the batch. A pixel whose depth still holds SCAN_CLEAR
 * and whose ID byte is 255 is untouched: its colour word may be stale until
 * the band is finished, so a blend reads the clear colour instead. */
uint32_t r3df_scan_cc;
/* Headless scancuts bits: wide perspective, mixed alpha tiles. */
int r3df_scan_cuts = 3;
/* Headless scanstream bits: axis-aligned UVs, one-pixel opaque spans,
 * exact edge quotients in the depth profiles. */
int r3df_scan_stream = 7;
#if R3DF_COUNTING
/* (raster-census, counting builds only) what the depth-passing pixels of the packed path become, by the row class
 * scan_general_count / r3df_scan_quad's census gave the row (scanCur): 0 alpha-0 texel (nothing written), 1 opaque
 * write (colour + depth), 2 translucent blend, 3 translucent texel on a pixel its own ID already blended (nothing);
 * and per batch: pixels touched at the end (scanCov), edge pixels recoloured by the finish (scanEdgePx), candidate
 * groups of 8 the finish scanned (scanEdgeGroups) */
enum { SW_N = 16 };
static int scanCur;
static uint64_t scanOut[SW_N][4], scanCov, scanEdgePx, scanEdgeGroups, scanBatches, scanRowsUsed;
#define SCAN_OUT(k) (scanOut[scanCur][k]++)
#else
#define SCAN_OUT(k) ((void)0)
#endif
R3DF_INLINE void scan_write(uint32_t *z, uint32_t *co, uint8_t *tr, int x, uint32_t flags,
    uint32_t word, uint32_t d, int edge) {
    const uint32_t a = (word >> 18) & 63;
    if (!a) { SCAN_OUT(0); return; }
    uint32_t id = flags & 63;
    if (a == 63) {
        SCAN_OUT(1);
        z[x] = d << 8 | id | (edge ? SCAN_EDGE : 0);
        co[x] = word | R3DF_BIT(26);
        if (flags & SCAN_TRANS) tr[x] = 255;
    } else if ((flags & SCAN_TRANS) && tr[x] != id) {
        SCAN_OUT(2);
        co[x] = scan_blend(tr[x] & z[x] & SCAN_CLEAR ? r3df_scan_cc : co[x], word) | R3DF_BIT(26);
        tr[x] = (uint8_t)id;
    } else SCAN_OUT(3);
}

R3DF_INLINE int scan_coord(int v, uint32_t size, int rep, int flip) {
    if (rep) {
        if (flip && (v & (int)size)) v = ~v;
        return v & (int)(size - 1);
    }
    return v < 0 ? 0 : v >= (int)size ? (int)size - 1 : v;
}


/* Equal W spans use the same 8-bit quotient at every depth. With
 * q=floor(i*ceil(2^24/width)/2^16), the excess is < 1/256,
 * smaller than any nonzero distance to the next whole factor. */
static __attribute__((noinline)) void r3df_scan_level(const scan_job *j, const scan_span *a,
        uint32_t *z, uint32_t *co, uint8_t *tr) {
    const int x = a->x, width = a->width;
    const int cap = x + width > 256 ? 256 - x : width;
    const uint32_t inc = (rcp32[width] >> 8) + 1;
    const int sl = a->s0 * 256, tl = a->t0 * 256;
    const int ds = a->s1 - a->s0, dt = a->t1 - a->t0;
    const int ms = j->mask & 1023, mt = (j->mask >> 10)&1023, sh = j->mask >> 20;
    const uint32_t flags = j->flags;
    const uint32_t d = a->z >> 8;
    const uint8_t *tex = j->tex;
    const uint32_t *lut = j->lut;
    const int e0 = a->e0, e1 = a->e1;
    uint32_t q = 0;
    if (!(flags & (SCAN_TRANS|SCAN_FLIP))) {
        uint32_t id = (d<<8) | (flags & 63);
        z += x; co += x;
        for (int i = 0; i < cap; i++, q += inc) {
            if ((z[i]>>8) <= d) continue;
            int f = q>>16;
            int tx = (sl + f * ds) >> 12, ty = (tl + f * dt) >> 12;
            uint32_t c = lut[tex[((ty & mt)<<sh) + (tx & ms)]];
            if (c >> 18) {
                SCAN_OUT(1);
                z[i] = id | (i < e0 || i >= e1 ? SCAN_EDGE : 0);
                co[i] = c | R3DF_BIT(26);
            } else SCAN_OUT(0);
        }
        return;
    }
    for (int i = 0; i < cap; i++, q += inc) {
        if ((z[x+i]>>8) <= d) continue;
        int f = q>>16;
        int tx = (sl + f * ds) >> 12, ty = (tl + f * dt) >> 12;
        if (flags & SCAN_FLIP) {
            const r3d_poly *p = j->poly;
            tx = scan_coord(tx, ms+1, p->repeatS, p->flipS);
            ty = scan_coord(ty, mt+1, p->repeatT, p->flipT);
        }
        uint32_t c = lut[tex[((ty & mt)<<sh) + (tx & ms)]];
        scan_write(z, co, tr, x+i, flags, c, d, i < e0 || i >= e1);
    }
}

static __attribute__((noinline)) void r3df_scan_opaque(const scan_job *j, const scan_span *a, uint32_t *z, uint32_t *co) {
    const int x = a->x, width = a->width;
    z += x; co += x;
    const uint32_t cap = width + x > 256 ? 256 - x : width;
    const int ms = j->mask & 1023, mt = (j->mask >> 10)&1023, sh = j->mask >> 20;
    const int sl = (int)a->s0 * 256, tl = (int)a->t0 * 256;
    const int ds = a->s1 - a->s0, dt = a->t1 - a->t0;
    const uint32_t inc = (rcp32[width] >> 8) + 1;
    const int dx = a->w0 - a->w1, den = a->w1 * width;
    const uint32_t dn = ((uint32_t)a->w0 << 8);
    /* Start near the perspective quotient with the equal-W factor.
     * Fall back to division when the correction could be expensive. */
    const int divide = abs(dx)*32 > a->w1;
    const uint32_t id = j->flags & 63, e0 = a->e0, e1 = a->e1;
    const uint8_t *tex = j->tex;
    const uint32_t *lut = j->lut;
    for (unsigned i = 0; i < cap; i++) {
        uint32_t d = (a->z + i * a->dz) & 0xFFFFFF00u;
        if ((d | 255) >= z[i]) continue;
        int q = (int)(inc * i >> 16);
        if (dx) {
            int dv = den + dx * (int)i;
            if (divide) q = (int)r3df_udiv(i * dn, (uint32_t)dv);
            else {
                int rem = (int)(i * dn) - q * dv;
                while (rem >= dv) { rem -= dv; q++; }
                while (rem < 0) { rem += dv; q--; }
            }
        }
        int tx = (sl + q * ds) >> 12, ty = (tl + q * dt) >> 12;
        uint32_t c = lut[tex[((ty & mt) << sh) + (tx & ms)]];
        if (c >> 18) {
            SCAN_OUT(1);
            z[i] = d | id | (i < e0 || i >= e1 ? SCAN_EDGE : 0);
            co[i] = c | R3DF_BIT(26);
        } else SCAN_OUT(0);
    }
}

#if R3DF_COUNTING
/* (counting builds) general rows by the class the ARM band loop gives them (r3df_scan_arm.S .Lgrow):
 * 0-3 ARM (level opaque, level translucent, perspective opaque, perspective opaque with Z slope or wide deltas at
 * equal W), 4.. C: Gouraud, modulated, flipped, linear W, translucent perspective, translucent level with Z slope
 * or wide deltas, dividing; rows, pixel visits, depth-passing visits */
enum { SGC_N = 14 };
static const char *sgcName[SGC_N] = { "arm-level", "arm-trans-level", "arm-persp", "arm-flat-slope", "c-gour", "c-mod",
    "c-flip", "c-linear", "c-trans-persp", "c-trans-slope", "c-divide", "tile-arm", "tile-arm-uniform", "tile-c" };
static uint64_t sgcCount[SGC_N][3], sgcTrans[SGC_N][2];
static void scan_general_count(const scan_job *j, const scan_span *a, const uint32_t *z) {
    const uint32_t fl = j->flags;
    int c;
    const int dx = a->w0 - a->w1;
    const int ds = a->s1 - a->s0, dt = a->t1 - a->t0;
    const int half = ds == (int16_t)ds && dt == (int16_t)dt;
    if (fl & SCAN_GOUR) c = 4;
    else if (fl & SCAN_MOD) c = 5;
    else if (fl & SCAN_FLIP) c = 6;
    else if (!dx && !(a->w0 & 127)) c = 7;
    else if (dx && (fl & SCAN_TRANS)) c = 8;
    else if (dx && abs(dx) * 32 > a->w1) c = 10;
    else if (!dx && !a->dz && half) c = (fl & SCAN_TRANS) ? 1 : 0;
    else if (fl & SCAN_TRANS) c = 9;
    else c = dx ? 2 : 3;
    const int cap = a->x + a->width > 256 ? 256 - a->x : a->width;
    uint64_t pass = 0;
    for (int i = 0; i < cap; i++) if ((z[a->x + i] >> 8) > ((a->z + (uint32_t)i * a->dz) >> 8)) pass++;
    sgcCount[c][0]++; sgcCount[c][1] += (uint64_t)cap; sgcCount[c][2] += pass;
    if (fl & SCAN_TRANS) { sgcTrans[c][0]++; sgcTrans[c][1] += (uint64_t)cap; }
    scanCur = c;
}
static void scan_general_print(void) {
    for (int c = 0; c < SGC_N; c++) if (sgcCount[c][0])
        fprintf(stderr, "r3df-scanrows %s rows=%llu px=%llu pass=%llu trans_rows=%llu trans_px=%llu"
            " alpha0=%llu opaque=%llu blend=%llu sameid=%llu\n", sgcName[c],
            (unsigned long long)sgcCount[c][0], (unsigned long long)sgcCount[c][1], (unsigned long long)sgcCount[c][2],
            (unsigned long long)sgcTrans[c][0], (unsigned long long)sgcTrans[c][1], (unsigned long long)scanOut[c][0],
            (unsigned long long)scanOut[c][1], (unsigned long long)scanOut[c][2], (unsigned long long)scanOut[c][3]);
    if (scanBatches)
        fprintf(stderr, "r3df-scanout batches=%llu rows_used=%llu touched_px=%llu edge_groups=%llu edge_px=%llu\n",
            (unsigned long long)scanBatches, (unsigned long long)scanRowsUsed, (unsigned long long)scanCov,
            (unsigned long long)scanEdgeGroups, (unsigned long long)scanEdgePx);
}
#endif

#include "r3df_palette.h"
/* Exact perspective quotient q = floor(256 * i * w0 / ((width - i) * w1 + i * w0)) < 256
 * for w0, w1 in 1..32767 and width <= 256. The upper-endpoint reciprocal (r3d_tables.c)
 * underestimates by at most 1/257 + 2^-31 relatively, so one correction suffices. */
#if defined(__arm__)
static __attribute__((noinline, section(".palext"))) int r3df_pal_persp_q(uint32_t n, uint32_t dv) {
    unsigned s = (unsigned)__builtin_clz(dv);
    unsigned m = r3d_recip_table[((dv << s) >> 23) & 255];
    unsigned q = (unsigned)(((uint64_t)n * m) >> 32) >> (31 - s);
    return (int)(q + (n - q * dv >= dv));
}
#else
R3DF_INLINE int r3df_pal_persp_q(uint32_t n, uint32_t dv) {
    unsigned s = (unsigned)__builtin_clz(dv);
    unsigned m = r3d_recip_table[((dv << s) >> 23) & 255];
    unsigned q = (unsigned)(((uint64_t)n * m) >> 32) >> (31 - s);
    return (int)(q + (n - q * dv >= dv));
}
#endif

R3DF_INLINE void scan_general_body(const scan_job *j, int row, uint32_t *z, uint32_t *co, uint8_t *tr, int pal) {
    const scan_span *a = j->sp + row;
    const int x = a->x, width = a->width;
    if (!width) return;
#if R3DF_COUNTING
    scan_general_count(j, a, z);
#endif
    const uint32_t flags = j->flags;
    if (!pal && !(flags & (SCAN_GOUR|SCAN_MOD)) && !a->dz && a->w0 == a->w1 && (a->w0 & 127)) {
        r3df_scan_level(j,a,z,co,tr);
        return;
    }
    if (!pal && !(flags & (SCAN_TRANS|SCAN_FLIP|SCAN_GOUR|SCAN_MOD)) && (a->w0 != a->w1 || (a->w0 & 127))) {
        r3df_scan_opaque(j, a, z, co);
        return;
    }
    int s = (int)a->s0 * 4096, t = (int)a->t0 * 4096;
    int ds = a->s1 - a->s0, dt = a->t1 - a->t0;
    int lin = a->w0 == a->w1 && !(a->w0 & 127);
    int r = 0, g = 0, b = 0, dr = 0, dg = 0, db = 0;
    if (flags & SCAN_GOUR) {
        const scan_rgb *rgb = j->rgb + row;
        r = rgb->r[0] * 4096; g = rgb->g[0] * 4096; b = rgb->b[0] * 4096;
        dr = rgb->r[1] - rgb->r[0]; dg = rgb->g[1] - rgb->g[0]; db = rgb->b[1] - rgb->b[0];
    }
    if (lin) {
        rcp rw = rcp_make((uint32_t)width);
        ds = ceil_step(ds, rw, 12); dt = ceil_step(dt, rw, 12);
        if (flags & SCAN_GOUR) { dr = ceil_step(dr, rw, 12); dg = ceil_step(dg, rw, 12); db = ceil_step(db, rw, 12); }
    } else {
        ds *= 16; dt *= 16; dr *= 16; dg *= 16; db *= 16;
    }
    int dx = a->w0 - a->w1, den = a->w1 * width;
    const uint32_t cap = width + x > 256 ? 256 - x : width;
    int mS = j->mask & 1023, mT = (j->mask >> 10) & 1023, shT = j->mask >> 20;
    const uint32_t partial = (rcp32[width] >> 8) + 1;
    for (unsigned i = 0; i < cap; i++) {
        uint32_t d = (a->z + i * a->dz + (pal ? palWork->bias : 0)) >> 8;
        if (z[x + i] >> (pal ? 11 : 8) <= d) continue;
        int q = lin ? (int)i : !dx ? (int)((partial*i)>>16) : pal ? r3df_pal_persp_q(((uint32_t)a->w0 * i) << 8, (uint32_t)(den + dx * (int)i)) : (int)r3df_udiv(((uint32_t)a->w0 * i) << 8, (uint32_t)(den + dx * (int)i));
        int tx = (s + ds*q) >> 16, ty = (t + dt*q) >> 16;
        if (flags & SCAN_FLIP) {
            const r3d_poly *p = j->poly;
            tx = scan_coord(tx, p->sizeS, p->repeatS, p->flipS);
            ty = scan_coord(ty, p->sizeT, p->repeatT, p->flipT);
        }
        unsigned ix = j->tex[((ty & mT) << shT) + (tx & mS)];
        uint32_t c = j->lut[ix];
        if (flags & SCAN_GOUR) {
            uint32_t vc = (j->mod & 0xFC0000u) | ((uint32_t)((b + db*q) >> 15) << 12) |
                ((uint32_t)((g + dg*q) >> 15) << 6) | (uint32_t)((r + dr*q) >> 15);
            c = scan_mod(c, vc);
        } else if (flags & SCAN_MOD) c = scan_mod(c, j->mod);
        if (pal) r3df_pal_write(z+x+i,j,ix,c,d,i < a->e0 || i >= a->e1);
        else scan_write(z, co, tr, x + (int)i, flags, c, d, i < a->e0 || i >= a->e1);
    }
}

/* A trapezoid with horizontal parallel edges. Interpolate Z, W and T once for
 * the row and evaluate the exact 8-bit horizontal factor at each pixel. */
R3DF_INLINE void scan_quad_body(scan_job *j, int y, uint32_t *z, uint32_t *co, uint8_t *tr, int pal) {
    int i = y - j->top;
    const scan_curve *curve = j->curve + i;
    int xl = j->xl >> 16, xr = j->xr >> 16;
    j->xl += j->dxl; j->xr += j->dxr;
    if (xl >= 256) return;
    if (xr < xl) xr = xl;
    int w = xr - xl + 1;
    int f = (int)curve->f;
    int sl = j->sl + (((j->el - j->sl) * f) >> 9), sr = j->sr + (((j->er - j->sr) * f) >> 9);
    int tl = j->t0 + ((j->dt * f) >> 9);
    const int ms = j->mask & 1023, mt = (j->mask >> 10) & 1023, sh = j->mask >> 20;
    /* Column jobs store T in sl/sr and S in t0/dt. Only the address
     * calculation changes, including on the linear-W fallback. */
    const int col = (j->flags & SCAN_COLUMN) != 0;
    const uint8_t *tex = j->tex + (col ? ((tl >> 4) & ms) : (((tl >> 4) & mt) << sh));
    const uint32_t *lut = j->lut;
    const uint32_t flags = j->flags;
    const uint32_t d = (curve->zd + (pal ? palWork->bias : 0)) >> 8;
    const int h = i == 0 || y == j->bottom;
    if (pal && (flags & SCAN_TRANS) && j->rowFlags && (j->rowFlags[(tl >> 4) & mt] & 1)) {
        uint32_t c = lut[tex[0]];
        if (c >> 18 != 63) {
            r3df_pal_uniform(z+xl, xr < 256 ? w : 256-xl, d, c, flags & 63);
            return;
        }
    }
    int ds = (sr - sl) * 16, s = sl * 4096;
    int step = w > 1 ? (int)(rcp32[w] >> 8) + 1 : (1 << 24);
    if (curve->zd & 1) { ds = ceil_step(sr - sl, rcp_make((uint32_t)w), 12); step = 65536; }
#if R3DF_COUNTING
    {
        const uint8_t *rf = j->rowFlags;
        const int uni = rf && (rf[(tl >> 4) & mt] & 1);
        int c;
        if (uni) c = (flags & SCAN_TRANS) && ((lut[tex[0]] >> 18) & 63) == 63 ? 13 : 12;
        else if ((flags & SCAN_TRANS) || (curve->zd & 1) || (sr - sl) != (int16_t)(sr - sl)) c = 13;
        else c = 11;
        const int cap = (xr < 256 ? xr : 255) - xl + 1;
        uint64_t pass = 0;
        for (int x = xl; x <= xr && x < 256; x++) if (d < (z[x] >> 8)) pass++;
        sgcCount[c][0]++; sgcCount[c][1] += (uint64_t)(cap > 0 ? cap : 0); sgcCount[c][2] += pass;
        if (flags & SCAN_TRANS) { sgcTrans[c][0]++; sgcTrans[c][1] += (uint64_t)(cap > 0 ? cap : 0); }
        scanCur = c;
    }
#endif
    uint32_t q = 0;
    for (int x = xl; x <= xr && x < 256; x++, q += (uint32_t)step) {
        if (d >= (z[x] >> (pal ? 11 : 8))) continue;
        int tx = (s + ds * (int)(q >> 16)) >> 16;
        unsigned ix = tex[col ? ((tx & mt) << sh) : (tx & ms)];
        uint32_t c = lut[ix];
        if (pal) r3df_pal_write(z+x,j,ix,c,d,h || x == xl || x == xr);
        else scan_write(z, co, tr, x, flags, c, d, h || x == xl || x == xr);
    }
}

static __attribute__((noinline)) void r3df_scan_general(const scan_job *j, int row, uint32_t *z, uint32_t *co, uint8_t *tr) {
    scan_general_body(j,row,z,co,tr,0);
}
static __attribute__((noinline, optimize("Os"))) void r3df_scan_quad(scan_job *j, int y, uint32_t *z, uint32_t *co, uint8_t *tr) {
    scan_quad_body(j,y,z,co,tr,0);
}
__attribute__((noinline)) void r3df_pal_general(const scan_job *j, int row, uint32_t *z) {
    scan_general_body(j,row,z,NULL,NULL,1);
}
__attribute__((noinline)) void r3df_pal_quad(scan_job *j, int y, uint32_t *z) {
    scan_quad_body(j,y,z,NULL,NULL,1);
}
#if defined(__arm__)
static __attribute__((noinline, section(".palext"))) int r3df_pal_slow_ext(scan_job *j, int y, int limit, const scan_band *b) {
    unsigned f = j->flags;
    if (f & SCAN_TILE) {
        if (!(f & PAL_SPECIAL)) limit = y+1;
        else if ((f & (SCAN_TRANS | SCAN_GOUR | SCAN_MOD)) == SCAN_TRANS) {
            r3df_pal_tquad_arm(j, y, limit, b);
            return limit;
        }
        for (; y<limit; y++) r3df_pal_quad(j, y, b->depth[y-b->start]);
        return limit;
    }
    unsigned sp = f & (SCAN_TRANS | SCAN_FLIP | SCAN_GOUR | SCAN_MOD);
    if (sp == SCAN_TRANS) {
        r3df_pal_tgen_arm(j, y, limit, b);
        return limit;
    }
    if (sp == SCAN_FLIP) {
        const r3d_poly *p = j->poly;
        unsigned mode = (p->repeatS ? (p->flipS ? 3u : 1u) : 0u) |
                        ((p->repeatT ? (p->flipT ? 3u : 1u) : 0u) << 2);
        r3df_pal_flip_arm(j, y, limit | (int)(mode << 16), b);
        return limit;
    }
    for (; y < limit; y++) r3df_pal_general(j,y-j->top,b->depth[y-b->start]);
    return limit;
}
int r3df_palette_slow(scan_job *j, int y, int limit, const scan_band *b) {
    return r3df_pal_slow_ext(j, y, limit, b);
}
#endif

#if defined(__arm__)
/* The band loop calls out once per general job. For an exceptional tile
 * row, leave the following rows eligible for the static kernels. */
int r3df_scan_slow(scan_job *j, int y, int limit, const scan_band *b) {
    if (j->flags & SCAN_TILE) {
        int r = y - b->start;
        r3df_scan_quad(j, y, b->depth[r], b->colour + 256*r, b->trans + 256*r);
        return y + 1;
    }
    for (; y < limit; y++) {
        int r = y - b->start;
        r3df_scan_general(j, y - j->top, b->depth[r], b->colour + 256*r, b->trans + 256*r);
    }
    return limit;
}
#endif

/* A one-pixel span only uses the starting depth. Form its unused
 * step in unsigned 24.8 to keep the packed kernel selection and avoid
 * signed overflow when ceil_step would negate INT32_MIN. Wider spans
 * divide the 24.8 delta by at least two, so the quotient fits int32. */
R3DF_INLINE uint32_t scan_z_step(int delta, unsigned width) {
    return width == 1 ? (uint32_t)delta << 8 : (uint32_t)ceil_step(delta, rcp_make(width), 8);
}

/* One side of a flat polygon: the edges from the top vertex down to the
 * bottom in one direction, a row at a time. r3df_scan_edge starts the
 * next edge with height > 0 as the one-side walk did. */
/* scan_edge: defined in r3df_scan_job.h (shared with r3dx_sides.c and r3df_palette_arm.S). */

R3DF_INLINE const r3d_vertex *scan_vertex(const r3d_poly *a, const r3d_vertex *v, int k) {
    return v + (a->crossed && (k == 2 || k == 3) ? k^1 : k);
}

static __attribute__((noinline)) int r3df_scan_edge(scan_edge *e, const r3d_poly *a, int n) {
    while (e->left > 0) {
        e->left--;
        e->k += e->step;
        if (e->k == n) e->k = 0;
        if (e->k < 0) e->k = n-1;
        const r3d_vertex *l = e->l, *r = scan_vertex(a, e->v, e->k);
        int h = r->y - l->y;
        if (h < 0) return 0;
        if (!h) { e->l = r; continue; }
        int dx = r->x - l->x, wide = abs(dx) > h;
        e->x = (l->x << 16) + (wide ? 32768 : -(dx < 0));
        e->inc = dx < 0 && !wide ? -ceil_step(-dx, rcp_make(h), 16) : ceil_step(dx, rcp_make(h), 16);
        e->u = wide && dx < 0 ? r : l;
        e->b = e->u == l ? r : l;
        e->w0 = scan_w(e->u, a->wShift); e->w1 = scan_w(e->b, a->wShift);
        if (e->w0 == e->w1 && !(e->w0 & 254)) return 0;
        e->wa = (e->w0 >> 1) + ((e->w0 & 1) && !(e->w1 & 1));
        e->len = wide ? abs(dx) : h;
        e->div = (rcp){ (unsigned)e->len, rcp32[e->len] };
        e->r = r; e->dx = dx; e->wide = wide; e->h = h; e->t = 0;
        return 1;
    }
    return 0;
}

/* fdirect at interior points, length <= 256, W in 1..32767. The unshifted
 * numerator is below 2^22 and wa >= w0/2 (integer division), so the quotient
 * never exceeds 512. If the denominator is zero so is n. The upper-endpoint
 * reciprocal's relative error is <= 1/257 + 2^-31: two corrections suffice. */
R3DF_INLINE int scan_factor(const scan_edge *e, unsigned pos) {
    if (pos >= (unsigned)e->len) return 512;
    unsigned n = (e->w0 >> 1) * pos << 9;
    if (!n) return 0;
    unsigned d = (e->w1 >> 1) * (e->len - pos) + e->wa * pos;
    unsigned s = __builtin_clz(d);
    unsigned m = r3d_recip_table[((d << s) >> 23) & 255];
    unsigned q = (unsigned)(((uint64_t)n * m) >> 32) >> (31 - s);
    unsigned r = n - q * d;
    return (int)(q + (r >= d) + (r >= d*2));
}

/* Exact floor for both signs of Z slope. The product is below 2^32,
 * and floor((2^32-1)/len) differs from 2^32/len by at most one, so
 * multiply-high needs at most one upward correction, including len 1. */
R3DF_INLINE unsigned scan_edge_z(unsigned a, unsigned b, unsigned pos, rcp div) {
    unsigned n = a <= b ? (b-a) * pos : (a-b) * (div.d-pos);
    unsigned q = (unsigned)(((uint64_t)n * div.m) >> 32);
    return (a <= b ? a : b) + q + (n - q*div.d >= div.d);
}

static __attribute__((noinline, optimize("Os"))) const scan_curve *r3df_scan_profile(scan_mem *m, uint32_t **cursor, uint32_t *end,
    const r3d_vertex *l, const r3d_vertex *b, int w0, int w1, int h, int isolated) {
    const uint32_t hash = ((uint32_t)(w0*37 + w1*13 + h)) & 63;
    scan_curve_key *key = &m->curves[hash];
    if (!isolated && key->ptr && key->z0 == l->z && key->z1 == b->z && key->w0 == w0 && key->w1 == w1 && key->h == h)
        return key->ptr;
    /* An isolated tile replaces a general job. Reserve its span space and leave
     * the profile cache alone so a later job cannot change the batch's
     * fallback decision, even at the exact end of ringB. */
    size_t words = h * (isolated ? sizeof(scan_span) : sizeof(scan_curve)) / 4;
    if ((size_t)(end - *cursor) < words) return NULL;
    scan_curve *curve = (scan_curve *)*cursor;
    *cursor += words;
    if (!isolated) *key = (scan_curve_key){ l->z, b->z, w0, w1, h, curve };
    const uint32_t wa = ((uint32_t)w0 >> 1) + ((w0 & 1) && !(w1 & 1));
    if (r3df_scan_stream & 4) {
        /* Same bounds as the flat edge walk. Copy the endpoints before
         * writing may_alias scratch and reuse its exact reciprocals. */
        scan_edge e;
        e.w0 = w0; e.w1 = w1; e.len = h; e.wa = wa;
        const rcp rh = { (unsigned)h, rcp32[h] };
        const unsigned z0 = l->z, z1 = b->z;
        for (int k = 0; k < h; k++) {
            int f = scan_factor(&e, k);
            uint32_t z = scan_edge_z(z0, z1, k, rh);
            uint32_t w = (uint32_t)(w0 + (((w1 - w0) * f) >> 9));
            curve[k] = (scan_curve){ (z << 8) | !(w & 127), (uint32_t)f };
        }
        return curve;
    }
    rcp rh = rcp_make((uint32_t)h);
    for (int k = 0; k < h; k++) {
        int f = fdirect(0, (uint32_t)h, (uint32_t)k, w0, w1, wa);
        uint32_t z = ilin_c((uint32_t)l->z, (uint32_t)b->z, 0, (uint32_t)k, (uint32_t)h, rh);
        uint32_t w = (uint32_t)(w0 + (((w1 - w0) * f) >> 9));
        curve[k] = (scan_curve){ (z << 8) | !(w & 127), (uint32_t)f };
    }
    return curve;
}

/* Differential test hook. The unit suite supplies positive W, 24-bit Z and
 * positions from 0 through len (1..256), after the reciprocal table init. */
int r3df_test_scan_edge(int z0, int z1, int w0, int w1, int len, int pos) {
    scan_edge e = {.w0 = w0, .w1 = w1, .len = len, .wa = (w0 >> 1) + ((w0 & 1) && !(w1 & 1))};
    unsigned z = scan_edge_z(z0, z1, pos, (rcp){(unsigned)len, rcp32[len]});
    return z == ilin_c(z0, z1, 0, pos, len, rcp_make(len)) &&
           scan_factor(&e, pos) == fdirect(0, len, pos, w0, w1, e.wa);
}

/* For flat polygons walk both sides at once, top to bottom, and store each
 * span once. Each edge owns [a.y,b.y), so the vertex search, orientation and
 * reciprocals are paid once per edge. The left side's values are truncated
 * to the span's field widths before the right side reads them, as when the
 * two sides were separate passes over the stored spans. */
static __attribute__((noinline)) int r3df_scan_sides(scan_span *sp, const r3df_poly *p, int single) {
    const r3d_poly *a = p->p;
    const r3d_vertex *v = p->ctx->verts + a->vertices;
    const int n = a->size;
    int k = 0;
    const r3d_vertex *top = NULL;
    for (; k < n; k++) {
        top = scan_vertex(a, v, k);
        if (top->y == p->top) break;
    }
    if (k == n) return 0;
    /* (fields assigned one by one: an initialiser zero-fills through memset) */
    scan_edge L, R;
    L.v = R.v = v; L.l = R.l = top; L.k = R.k = k; L.left = R.left = n;
    L.step = a->clockwise == 0 ? 1 : -1; R.step = a->clockwise == 1 ? 1 : -1;
    if (!r3df_scan_edge(&L, a, n) || !r3df_scan_edge(&R, a, n)) return 0;
    const int rows = p->bot - p->top;
    scan_span *s = sp;
    for (int row = 0; row < rows; row++, s++) {
        if (L.t == L.h) { L.l = L.r; if (!r3df_scan_edge(&L, a, n)) return 0; }
        if (R.t == R.h) { R.l = R.r; if (!r3df_scan_edge(&R, a, n)) return 0; }
        /* left */
        int first = L.x >> 16;
        L.x += L.inc;
        int last = first;
        if (L.wide) {
            if (L.dx < 0) { last = first-1; first = L.x >> 16; }
            else last = (L.x >> 16)-1;
        }
        const uint16_t lx = (uint16_t)first, le0 = (uint16_t)last, le1 = (uint16_t)(L.dx == 0);
        int pos = L.wide ? first - L.u->x : L.t;
        if ((unsigned)pos > (unsigned)L.len) pos = L.len;
        int f = scan_factor(&L, pos);
        int z = scan_edge_z(L.u->z, L.b->z, pos, L.div);
        s->w0 = (uint16_t)(L.w0 + (((L.w1-L.w0)*f)>>9));
        s->s0 = (int16_t)(L.u->s + (((L.b->s-L.u->s)*f)>>9));
        s->t0 = (int16_t)(L.u->t + (((L.b->t-L.u->t)*f)>>9));
        const uint32_t lz = (uint32_t)z << 8;
        L.t++;
        /* right */
        first = R.x >> 16;
        R.x += R.inc;
        last = first;
        if (R.wide) {
            if (R.dx < 0) { last = first-1; first = R.x >> 16; }
            else last = (R.x >> 16)-1;
        }
        if (!R.dx && first && !(le1 && first == lx)) { first--; last--; }
        const int x1 = lx;
        if (last < x1) return 0;
        if (first < x1) first = x1;
        if (last < first) last = first;
        const int width = last-x1+1;
        if (width > 256 || x1 >= 256) return 0;
        s->x = lx;
        s->width = (uint16_t)width;
        s->e0 = (uint16_t)((le0 < first ? le0 : first) + 1 - x1);
        s->e1 = (uint16_t)(first - x1);
        /* For one opaque texel the right side contributes only X.
         * Keep a defined degenerate constant span for scalar consumers. */
        if (width == 1 && single) {
            s->z = lz;
            s->dz = 0;
            s->s1 = s->t1 = 0;
            s->w1 = s->w0;
            R.t++;
            continue;
        }
        pos = R.wide ? last - R.u->x : R.t;
        if ((unsigned)pos > (unsigned)R.len) pos = R.len;
        f = scan_factor(&R, pos);
        z = scan_edge_z(R.u->z, R.b->z, pos, R.div);
        s->w1 = (uint16_t)(R.w0 + (((R.w1-R.w0)*f)>>9));
        s->s1 = (int16_t)(R.u->s + (((R.b->s-R.u->s)*f)>>9));
        s->t1 = (int16_t)(R.u->t + (((R.b->t-R.u->t)*f)>>9));
        s->z = lz;
        const int dz = z - (int)(lz >> 8);
        s->dz = dz ? scan_z_step(dz, (unsigned)width) : 0;
        R.t++;
    }
    return 1;
}

/* Exact-boundary clamped quads. When the right coordinate is exactly
 * size*16 the horizontal factor never reaches it. In the linear-W kernel
 * the ceiling step overestimates by < 256/4096 coordinate units, so keep
 * at least 16/256 units of margin there. For a bottom endpoint at the
 * limit, w1 >= 2 keeps the vertical perspective factor below 512.
 * All coordinates inside the base texture also satisfy mirrored repeat. */
static __attribute__((noinline)) int r3df_scan_inside(const r3d_poly *a, const r3d_vertex *l,
        const r3d_vertex *r, const r3d_vertex *lb, const r3d_vertex *rb, int col, int w1) {
    const int left = col ? l->t : l->s, right = col ? r->t : r->s;
    const int top = col ? l->s : l->t, bottom = col ? lb->s : lb->t;
    const int w = (col ? a->sizeT : a->sizeS) * 16;
    const int h = (col ? a->sizeS : a->sizeT) * 16;
    if (!col && (left != lb->s || right != rb->s)) return 0;
    return left >= 0 && left < w && right >= 0 && (right < w || (right == w && w-left >= 16)) &&
        top >= 0 && top < h && bottom >= 0 && (bottom < h || (bottom == h && w1 >= 2));
}

static __attribute__((noinline, optimize("Os"))) int r3df_scan_shapes(scan_mem *m, uint32_t **cursor, uint32_t *end,
    const r3df_poly *p, scan_job *j) {
    const r3d_poly *a = p->p;
    const r3d_vertex *v = p->ctx->verts + a->vertices;
    int h = p->bot - p->top;
    if (a->size == 4 && !(j->flags & (SCAN_GOUR | SCAN_MOD))) {
        int k = 0;
        for (; k < 4; k++) if (v[k].y == p->top) break;
        const int cx = a->crossed;
#define SV(i) v[(i) ^ (((i) >> 1) & cx)]
        k ^= ((k >> 1) & cx);
        int q = (k + 1) & 3;
        if (SV(q).y != p->top) { q = k; k = (q + 3) & 3; }
        const r3d_vertex *l = &SV(q), *lb = &SV((q + 1) & 3), *r = &SV(k), *rb = &SV((k + 3) & 3);
#undef SV
        if (a->clockwise) {
            const r3d_vertex *tmp = l; l = r; r = tmp;
            tmp = lb; lb = rb; rb = tmp;
        }
        const int dl = lb->x - l->x, dr = rb->x - r->x;
        const int w0 = (int)scan_w(l, a->wShift), w1 = (int)scan_w(lb, a->wShift);
        if (l->y == p->top && r->y == p->top && lb->y == p->bot && rb->y == p->bot &&
            abs(dl) <= h && abs(dr) <= h && l->z == r->z && lb->z == rb->z && l->w == r->w &&
            lb->w == rb->w && !(w0 == w1 && !(w0 & 0xFE)) &&
            l->x < r->x && lb->x < rb->x && l->x > 0 - (dl >= 0) && r->x <= 256 - (dr > 0) &&
            !(l->x == 0 && (r->x == 256 || rb->x == 256) && dr)) {
            const int col = l->t != r->t || lb->t != rb->t;
            const int isolated = col || (j->flags & SCAN_FLIP);
            /* Keep at least two pixels between these endpoints before
             * applying the right-edge rule. This covers a one-pixel
             * rounding bias or vertical-right decrement on every row. */
            if (isolated && (!(r3df_scan_stream & 1) || a->clockwise > 1 ||
                r->x - l->x < 2 || rb->x - lb->x < 2)) goto general;
            if (col) {
                /* A texture column instead of a texture row. The two
                 * non-wide edges have the same depth and W, constant T
                 * on each edge and identical S across every span. */
                if (p->tex->shT > 10) goto general;
                int delta = (r->t - l->t) * (1 << p->tex->shT);
                if (l->s != r->s || lb->s != rb->s || l->t != lb->t || r->t != rb->t ||
                    delta != (int16_t)delta) goto general;
            }
            if (j->flags & SCAN_FLIP) {
                if (!r3df_scan_inside(a, l, r, lb, rb, col, w1)) goto general;
                j->flags &= ~SCAN_FLIP;
            }
            const scan_curve *profile = SCAN_PROFILE(m, cursor, end, l, lb, w0, w1, h, isolated);
            if (!profile) return 0;
            j->curve = profile;
            j->flags |= SCAN_TILE;
            const rcp rh = rcp_make((uint32_t)h);
            j->xl = (l->x << 16) - (dl < 0);
            j->xr = (r->x << 16) - (dr < 0) - (!dr ? 65536 : 0);
            j->dxl = dl < 0 ? -ceil_step(-dl, rh, 16) : ceil_step(dl,rh,16);
            j->dxr = dr < 0 ? -ceil_step(-dr, rh, 16) : ceil_step(dr,rh,16);
            if (col) {
                j->flags |= SCAN_COLUMN;
                j->sl = j->el = l->t; j->sr = j->er = r->t;
                j->t0 = l->s; j->dt = lb->s - l->s;
                j->rowFlags = NULL;
                return 1;
            }
            j->sl = l->s; j->sr = r->s; j->el = lb->s; j->er = rb->s;
            j->t0 = l->t; j->dt = lb->t - l->t;
            j->rowFlags = p->tex->rowFlags;
#if defined(__arm__)
            if (l->s == lb->s && r->s == rb->s) j->flags |= SCAN_FIXED_S;
#endif
            return 1;
        }
    }
general:
    if ((size_t)(end - *cursor) < h * ((sizeof(scan_span) + (!p->flat ? sizeof(scan_rgb) : 0)) / 4)) return 0;
    scan_span *sp = (scan_span *)*cursor;
    *cursor += h * (sizeof(scan_span) / 4);
    scan_rgb *rgb = (scan_rgb *)*cursor;
    if (!p->flat) *cursor += h * (sizeof(scan_rgb) / 4);
    j->sp = sp; j->rgb = rgb; j->poly = a; j->mod = p->color;
    const int single = (r3df_scan_stream & 2) && !(j->flags & (SCAN_GOUR | SCAN_TRANS | SCAN_MOD | SCAN_FLIP));
    if (p->flat && a->size >= 3 && (!a->crossed || a->size >= 4) && SCAN_SIDES(sp, p, single)) {
        if (single) j->flags |= SCAN_SINGLE;
        sp[0].e0 = sp[0].width;
        sp[h-1].e0 = sp[h-1].width;
        return 1;
    }
    ewalk w;
    r3df_walk_init(p, &w);
    for (int row=0; row<h; row++) {
        espan e;
        if (!r3df_walk_line(p, &w, row+p->top, &e, p->ctx->disp3DCnt)) { sp[row].width = 0; continue; }
        int x = e.x1, width = e.x4 - x;
        if ((unsigned)x >= 256 || (unsigned)(width-1) > 255) return 0;
        scan_span *s = sp + row;
        s->x = (uint16_t)x; s->width = (uint16_t)width;
        s->e0 = (uint16_t)(e.horizontal ? width : e.x2 + 1 - x);
        s->e1 = (uint16_t)(e.horizontal ? width : e.x3 - x);
        s->z = (uint32_t)e.ze[0] << 8;
        s->dz = scan_z_step((int32_t)((uint32_t)e.ze[1] - (uint32_t)e.ze[0]), (uint32_t)width);
        s->s0 = (int16_t)e.se[0]; s->s1 = (int16_t)e.se[1]; s->t0 = (int16_t)e.te[0]; s->t1 = (int16_t)e.te[1];
        s->w0 = (uint16_t)e.we[0]; s->w1 = (uint16_t)e.we[1];
        if (!p->flat) for (int t = 0; t < 2; t++) {
            rgb[row].r[t] = (int16_t)e.re[t]; rgb[row].g[t] = (int16_t)e.ge[t]; rgb[row].b[t] = (int16_t)e.be[t];
        }
    }
    return 1;
}

#if defined(__arm__)
extern uint32_t r3df_scan_reduce_arm(const uint32_t *z, uint32_t *nz, uint32_t *ed);
#endif
R3DF_INLINE uint32_t scan_reduce(const uint32_t *z, uint32_t *nz, uint32_t *ed) {
#if defined(__arm__)
    if (r3df_use_asm) return r3df_scan_reduce_arm(z, nz, ed);
#endif
    uint32_t n = 0, e = 0, marks = 0;
    for (int i = 0; i < 32; i++) {
        uint32_t a = 0;
        for (int k=0;k<8;k++) a |= z[8*i+k];
        if (a & 63) n |= 1u << i;
        if (a & SCAN_EDGE) e |= 1u << i;
        marks |= a;
    }
    *nz=n; *ed=e;
    return marks;
}

static __attribute__((noinline)) uint8_t r3df_scan_finish(const uint32_t *z, const uint32_t *up, const uint32_t *down,
    uint32_t *co, uint32_t marks, uint32_t candidates, uint32_t clear) {
    while (candidates) {
        int j = 31 - __builtin_clz(candidates);
        candidates ^= 1u << j;
        R3DF_CNT(scanEdgeGroups++);
        for (int x = j*8; x < j*8+8; x++) {
            const uint32_t a = z[x];
            if (!(a & SCAN_EDGE)) continue;
#define SCAN_OUTSIDE(v) (((a ^ (v)) & 63u) && (a | 255) < (v))
            const uint32_t zl = x > 0 ? z[x-1] : clear;
            const uint32_t zr = x < 255 ? z[x+1] : clear;
            if (SCAN_OUTSIDE(zl) || SCAN_OUTSIDE(zr) || SCAN_OUTSIDE(up[x]) || SCAN_OUTSIDE(down[x])) {
                R3DF_CNT(scanEdgePx++);
                co[x] = edge6[(a & 63) >> 3];
            }
#undef SCAN_OUTSIDE
        }
    }
    if (!(marks & SCAN_CLEAR)) return 3;
    uint32_t opaque = 0xFC0000u;
    for (int x=0; x<256; x++) {
        uint32_t a = co[x] & 0xFC0000u;
        if (!a) return 1;
        opaque &= a;
    }
    return opaque == 0xFC0000u ? 3 : 2;
}
/* One bit per eight pixels. Expand the nonzero-ID mask horizontally
 * and include vertical neighbours, with both screen edges eligible. */
R3DF_INLINE uint32_t scan_candidates(const scan_mem *m, int y) {
    const uint32_t n = m->nz[y+1];
    return (n | (n << 1) | (n >> 1) | m->nz[y] | m->nz[y+2] | 0x80000001u) & m->ed[y];
}

R3DF_INLINE uint8_t scan_finish(const uint32_t *z, const uint32_t *up, const uint32_t *down,
    uint32_t *co, uint32_t marks, uint32_t candidates, uint32_t clear) {
    if (!candidates && !(marks & SCAN_CLEAR)) return 3;
#if defined(__arm__) && !R3DF_COUNTING
    if (r3df_use_asm) return r3df_scan_finish_arm(z, up, down, co, marks, candidates, clear, edge6);
#endif
    return r3df_scan_finish(z, up, down, co, marks, candidates, clear);
}

/* Vertex Z bounds cover every packed kernel. ilin_c clamps at the ends;
 * its interior numerator fits because the 24-bit Z delta is multiplied
 * by a distance <= 256. Span Z uses a ceiling step in 24.8: for width
 * W <= 256 and sample i < W, the excess over exact Z is below one:
 * zero at i == 0 and < i/256 otherwise. Flooring stays within the
 * integer endpoints. Even at 0xffffff the accumulator stays below
 * 2^32. A width of one samples only the start, regardless of the step.
 * Dropping eight depth bits widens the effective comparison intervals. */
static __attribute__((noinline)) int r3df_scan_insert(scan_mem *m, uint16_t *nearZ,
    unsigned job, const r3d_vertex *v, unsigned size, int first, int last) {
    const int opaque = !(m->job[job].flags & SCAN_TRANS);
    unsigned lo = 0, hi = 0;
    if (opaque) {
        lo = hi = (unsigned)v->z;
        for (unsigned k = 1; k < size; k++) {
            unsigned z = (unsigned)v[k].z;
            if (z < lo) lo = z;
            if (z > hi) hi = z;
        }
    }
    nearZ[job] = (uint16_t)(lo >> 8);
    hi >>= 8;
    for (int band = first; band <= last; band++) {
        uint16_t *row = m->rows[band];
        int i = m->count[band];
        if (i == SCAN_ACTIVE) return 0;
        m->count[band] = (uint16_t)(i + 1);
        if (opaque) {
            const int stop = i > 16 ? i - 16 : 0;
            for (; i > stop; i--) {
                unsigned prev = row[i - 1];
                /* A translucent predecessor has nearZ == 0 and blocks
                 * every job. Equality also blocks a move. */
                if (hi >= nearZ[prev]) break;
                row[i] = (uint16_t)prev;
            }
        }
        row[i] = (uint16_t)job;
    }
    return 1;
}

/* Rows that held untouched pixels in the previous packed batch get the
 * clear colour before rasterisation; every other row is filled afterwards,
 * pixel by pixel, only where it still has untouched pixels. */
static uint32_t scanPrefill[6] = { ~0u, ~0u, ~0u, ~0u, ~0u, ~0u };

static __attribute__((noinline)) void r3df_scan_fill_untouched(const uint32_t *z, const uint8_t *tr, uint32_t *co, uint32_t cc) {
    for (int x = 0; x < 256; x++)
        if (tr[x] & z[x] & SCAN_CLEAR) co[x] = cc;
}

/* Validate and prepare the whole list before the first framebuffer write.
 * Every early return goes back to the ordinary walker. Forget its cached
 * clear bounds before the very first scratch write, even on a late failure. */
#include "r3df_pal_band.h"

#ifdef V35_LIVE
/* Keep the scan and display-list helpers in their original page group. */
__attribute__((optimize("O2")))
#endif
static __attribute__((noinline)) int r3df_scan_frame(const r3d_ctx *c, uint32_t cc, int32_t cd, uint32_t ca, int raw) {
    if ((cc & 0xFC0000u) && (cc & 0xFC0000u) != 0xFC0000u) return 0;
    const uint32_t clear = ((uint32_t)cd << 8) | SCAN_CLEAR | (ca & 63);
    scan_mem *m = (scan_mem *)(void *)RING_MEM;
    _Static_assert(sizeof(*m) < sizeof(lblk[RING]), "room for line data");
    uint32_t *cursor = (uint32_t *)(void *)(m + 1);
    uint32_t *end = (uint32_t *)(void *)(RING_MEM + RING);
    ringKeyOk = 0;
    /* EXP-0116: a frame drawn from the projected list has no pf: with pf's first pages on-chip its jobs go there (jobs[]
     * keeps its room in ringB, so the scratch budget and every fallback stay the same). frame_setup writes pf from
     * scratch if this attempt fails. With raw 0, pf is the input: the jobs stay in ringB */
    m->job = raw && r3df_pf_onchip ? (scan_job *)(void *)pf : m->jobs;
    memset(m->count, 0, sizeof(m->count));
    memset(m->curves, 0, sizeof(m->curves));
    memset(m->colors, 0, sizeof(m->colors));
    uint16_t nearZ[SCAN_LIMIT];
    unsigned minZ = 0xffffff, maxZ = 0;
    const int order = r3df_cuts & R3DF_CUT_ORDER;
    int n = 0;
    /* raw > 0: try the projected GX list before building pf. Visit in
     * frame_setup order, borrowing byBand for the translucent indices.
     * Only the shape builder needs this polygon, no job retains &one. */
    uint32_t lk0 = 0xFFFFFFFFu, lk1 = 0, lk2 = 0;
    const r3df_tex *ltex = NULL;
    int nl = 0;
    r3df_poly one;
    for (int i = 0; i < (raw ? raw + nl : framePolys); i++) {
        r3df_poly *p;
        const r3d_poly *a;
        if (raw) {
            a = &c->polys[i < raw ? i : byBand[i - raw]];
            if (i < raw && (a->alpha < 63 || a->textureFmt == 1 || a->textureFmt == 6)) {
                byBand[nl++] = (uint16_t)i;
                continue;
            }
            if (!a->textureFmt) return 0;
            p = &one;
        } else {
            p = pf + i;
            if (p->top >= 192) continue;
            if (p->top < 0 || p->bot > 192 || p->bot <= p->top || !(p->kflags & R3DF_KF_TEX8)) return 0;
            a = p->p;
        }
        if (a->mode || !a->alpha || a->wBuffer || a->depthTestEqual || a->transNewDepth || a->wShift < -30 ||
            a->wShift > 30 || !a->size || a->size > 10 || a->crossed > 1 || a->id >= 64 || n == SCAN_LIMIT) return 0;
        const r3d_vertex *v = c->verts + a->vertices;
        /* Keep Z in 24 bits and the horizontal denominator below 2^23.
         * With raw input, also find the y bounds, flat colour and clamps/mirrors
         * in this walk. A signed 12.4 coordinate is inside [0, size) iff
         * its unsigned value is below 16 times that size (period 0 is even, so
         * mirrored axes staying inside [0, size) match plain repeat). */
        int top = 192, bot = 0, flat = 1;
        uint32_t color = v->color;
        int flip = 0;
        const int chkS = !a->repeatS || a->flipS, chkT = !a->repeatT || a->flipT;
        const uint32_t limS = (uint32_t)a->sizeS << 4, limT = (uint32_t)a->sizeT << 4;
        for (int k=0; k<a->size; k++) {
            if ((uint32_t)v[k].x > 256 || (uint32_t)v[k].y > 192 || (uint32_t)v[k].z >= 0x1000000u ||
                scan_w(v+k, a->wShift) - 1u >= 32767u) return 0;
            if ((unsigned)v[k].z < minZ) minZ = v[k].z;
            if ((unsigned)v[k].z > maxZ) maxZ = v[k].z;
            if (raw) {
                if (v[k].y < top) top = v[k].y;
                if (v[k].y > bot) bot = v[k].y;
                flat &= v[k].color == color;
                flip |= (chkS && (unsigned)v[k].s >= limS) || (chkT && (unsigned)v[k].t >= limT);
            }
        }
        if (raw) {
            if (top == 192) continue;
            p->p = a;
            p->ctx = c;
            const uint32_t k0 = a->textureAddr | ((uint32_t)a->textureFmt << 24) | ((uint32_t)a->transparent0 << 28);
            const uint32_t k1 = a->textureFmt == 7 ? 0 : a->paletteAddr;
            const uint32_t k2 = (uint32_t)a->sizeS | ((uint32_t)a->sizeT << 16);
            if (k0 == lk0 && k1 == lk1 && k2 == lk2) p->tex = ltex;
            else {
                p->tex = r3df_tex_get(c, a);
                /* A reset invalidates every earlier job. Report the triggering
                 * polygon so frame_setup can finish the original lookup pass. */
                if (!p->tex) return r3df_tex_reset_happened() ? -1 - (int)(a - c->polys) : 0;
                lk0 = k0; lk1 = k1; lk2 = k2; ltex = p->tex;
            }
            if (p->tex->kind != R3DF_TEX_IDX8) return 0;
            p->top = (int16_t)top;
            p->bot = (int16_t)(bot + (top == bot));
            p->flat = (uint8_t)flat;
            p->color = ((uint32_t)a->alpha << 18) | (color & 0x3FFFF);
            p->trans = i >= raw;
            p->kflags = R3DF_KF_TEX8 | (flip ? R3DF_KF_FLIP : 0);
        }
        scan_job *j = &m->job[n];
        j->top = p->top; j->bottom = p->bot-1;
        j->rcp = rcp32;
        j->flags = a->id | (p->trans ? SCAN_TRANS : 0) | (!p->flat ? SCAN_GOUR : 0) |
            (p->kflags & R3DF_KF_FLIP ? SCAN_FLIP : 0);
        j->tex = (const uint8_t *)p->tex->data;
        j->lut = p->tex->lut;
        j->mask = (a->sizeS - 1) | (a->sizeT - 1) << 10 | (uint32_t)p->tex->shT << 20;
#ifdef V35_LIVE
        uint32_t *before = cursor;
#endif
        if (p->flat && p->color != 0xFFFFFFu) {
            unsigned ln = p->tex->lutN;
            if (ln && (ln <= 64 || p->bot - p->top >= 4)) {
                scan_lut_key *key = m->colors + ((((uintptr_t)j->lut >> 3) ^ (p->color * 2654435761u >> 26)) & 63);
                if (key->lut != j->lut || key->mod != p->color) {
                    if ((size_t)(end - cursor) < ln) return 0;
                    r3df_mod_lut_to(cursor, j->lut, p->color, ln);
                    *key = (scan_lut_key){ j->lut, p->color, cursor };
                    cursor += ln;
                }
#ifdef V35_LIVE
                if (record && cursor == before) extra += ln * 4;
#endif
                j->lut = key->dst;
            } else j->flags |= SCAN_MOD;
        }
#ifdef V35_LIVE
        before = cursor;
#endif
        if (!r3df_scan_shapes(m, &cursor, end, p, j)) return 0;
#ifdef V35_LIVE
        if (record) {
            if (cursor == before && (j->flags & SCAN_TRANS)) extra += (p->bot - p->top) * sizeof(scan_curve);
            track(p, j, v);
        }
#endif
        if (r3df_scan_palette) { m->material.tex[n] = p->tex; m->material.mod[n] = p->color; }
        const int first = p->top / SCAN_BAND, last = (p->bot - 1) / SCAN_BAND;
        if (order) {
            if (!r3df_scan_insert(m, nearZ, (unsigned)n, v, a->size, first, last)) return 0;
        } else for (int y = first; y <= last; y++) {
            if (m->count[y] == SCAN_ACTIVE) return 0;
            m->rows[y][m->count[y]++] = (uint16_t)n;
        }
        n++;
    }
    if (n < 48) return 0;
#ifdef V35_LIVE
    if (record && !v35_bounds(m, raw, end - cursor, &minZ, &maxZ, (unsigned)cd)) return 0;
#endif
    /* Use the vertex bounds proved above scan_insert. The top biased
     * depth is reserved for clear, including a blend over clear. Keep
     * packed-plane diagnostics on the representation they describe. */
#if !defined(R3DF_PLANE_TRACE) && !defined(R3DF_COUNT)
    if (r3df_scan_palette && maxZ-minZ < 0x1fffffu && maxZ < (unsigned)cd) {
        if (r3df_pal_frame(m, c, cc, ca, n, 0u - (minZ << 8))) goto finished;
    }
#endif
#ifdef V35_LIVE
    if (record) {
        if (ovlRecord) ovl_cancel();
        return 0;
    }
#endif
    fill_words(m->empty, clear, 256);
    uint32_t *fb = c->fb[0];
    m->nz[0]=m->nz[193]=0xFFFFFFFFu;
    r3df_scan_cc = cc;
    scan_rows *const rows = scanRows ? scanRows : &m->local;
    uint32_t (*const zr)[256] = rows->z;
    uint32_t (*const pr)[256] = rows->prev;
    uint8_t (*const tr)[256] = rows->trans;
    for (int band = 0; band < 192 / SCAN_BAND; band++) {
        int start = band * SCAN_BAND, stop = start + SCAN_BAND;
#if defined(__arm__) && !defined(__thumb__)
        /* One assembly fill across the whole contiguous depth page. */
        fill_words(zr[0], clear, SCAN_BAND * 256);
#else
        /* Keep the C fill within its array bounds on every row. */
        for (int r = 0; r < SCAN_BAND; r++) fill_words(zr[r], clear, 256);
#endif
        {
            const uint32_t pfMask = (scanPrefill[start >> 5] >> (start & 31)) & 15u;
            if (pfMask == 15u) fill_words(fb + start * 256, cc, SCAN_BAND * 256);
            else if (pfMask) {
                for (int r = 0; r < SCAN_BAND; r++)
                    if (pfMask & (1u << r)) fill_words(fb + (start + r) * 256, cc, 256);
            }
        }
        memset(tr, 255, sizeof(rows->trans));
        const int count = m->count[band];
#if defined(__arm__)
        if (r3df_use_asm) {
            scan_band b;
            b.colour = fb + start*256;
            b.trans = &tr[0][0];
            b.start = start;
            for (int r = 0; r < SCAN_BAND; r++) b.depth[r] = zr[r];
            r3df_scan_band_arm(m->job, m->rows[band], m->rows[band]+count, &b);
        } else
#endif
        for (int i = 0; i < count; i++) {
            scan_job *j = &m->job[m->rows[band][i]];
            int lo = j->top > start ? j->top : start, hi = j->bottom + 1 < stop ? j->bottom + 1 : stop;
            if (j->flags & SCAN_TILE) {
                for (int y=lo; y<hi; y++) {
                    uint32_t *z = zr[y-start], *co = fb + y*256;
                    r3df_scan_quad(j, y, z, co, tr[y-start]);
                }
            } else {
                for (int y=lo; y<hi; y++)
                    r3df_scan_general(j, y-j->top, zr[y-start], fb + y*256, tr[y-start]);
            }
        }
#ifdef R3DF_PLANE_TRACE
        /* raster-mem: the packed planes trace (TESTING "3D rows block and packed planes trace"; a build with -DR3DF_PLANE_TRACE only): each band's
         * depth rows with their halos, colour rows before the finish and translucent IDs, appended to planes.raw in
         * the run's folder; copied out first (a file call is never handed a moved page: sram.h sram_io_check) */
        {
            static uint32_t tz[258], tc[256];
            static uint8_t tt[256];
            if (!scanTrace) scanTrace = fopen("planes.raw", "ab");
            for (int y = start; y < stop && scanTrace; y++) {
                tz[0] = tz[257] = clear;
                memcpy(tz + 1, zr[y - start], 1024);
                memcpy(tc, fb + y * 256, sizeof tc);
                memcpy(tt, tr[y - start], sizeof tt);
                fwrite(tz, 4, 258, scanTrace);
                fwrite(tc, 4, 256, scanTrace);
                fwrite(tt, 1, 256, scanTrace);
            }
        }
#endif
        /* Delay finishing the last row until its lower neighbour exists. */
        for (int r = 0; r < SCAN_BAND; r++) {
            const int y = start + r;
            const uint32_t *z = zr[r], bit = 1u << (y & 31);
#if R3DF_COUNTING
            {
                uint32_t t = 0;
                for (int x = 0; x < 256; x++) t += !(tr[r][x] & z[x] & SCAN_CLEAR);
                scanCov += t; scanRowsUsed += t != 0;
            }
#endif
            const uint32_t marks = m->orz[y] = scan_reduce(z, m->nz+y+1, m->ed+y);
            if (marks & SCAN_CLEAR) {
                if (!(scanPrefill[y >> 5] & bit)) r3df_scan_fill_untouched(z, tr[r], fb + y*256, cc);
                scanPrefill[y >> 5] |= bit;
            } else scanPrefill[y >> 5] &= ~bit;
        }
        if (start) {
            const int y = start - 1;
            const uint32_t candidates = scan_candidates(m, y);
            c->out->cov[y] = scan_finish(pr[1], pr[0], zr[0], fb + y*256, m->orz[y], candidates, clear);
        }
        for (int r = 0; r < SCAN_BAND - 1; r++) {
            const int y = start + r;
            const uint32_t *up = r ? zr[r-1] : (start ? pr[1] : m->empty);
            const uint32_t candidates = scan_candidates(m, y);
            c->out->cov[y] = scan_finish(zr[r], up, zr[r+1], fb + y*256, m->orz[y], candidates, clear);
        }
        if (stop == 192) {
            const int y = 191;
            const uint32_t candidates = scan_candidates(m, y);
            c->out->cov[y] = scan_finish(zr[SCAN_BAND-1], zr[SCAN_BAND-2], m->empty, fb + y*256, m->orz[y], candidates, clear);
        } else {
            /* The last row is also the upper neighbour of the next
             * band. The penultimate row is only read vertically from
             * an edge in the last row, so save those groups alone. */
            uint32_t e3 = m->ed[stop - 1];
            while (e3) {
                int g = 31 - __builtin_clz(e3);
                e3 ^= 1u << g;
                memcpy(pr[0] + g * 8, zr[SCAN_BAND - 2] + g * 8, 32);
            }
            memcpy(pr[1], zr[SCAN_BAND - 1], sizeof(pr[1]));
        }
    }
#ifdef R3DF_PLANE_TRACE
    if (scanTrace) {   /* (and the batch's finished colour and coverage, copied out the same way) */
        static uint32_t tc[256];
        static uint8_t tv[192];
        for (int y = 0; y < 192; y++) { memcpy(tc, fb + y * 256, sizeof tc); fwrite(tc, 4, 256, scanTrace); }
        memcpy(tv, c->out->cov, sizeof tv);
        fwrite(tv, 1, sizeof tv, scanTrace);
        fflush(scanTrace);
    }
#endif
finished:
    memset(c->out->uni, 0, sizeof(c->out->uni));
    memset(c->out->keyOk, 0, sizeof(c->out->keyOk));
    r3df_st.scanFrames++;
    R3DF_CNT(scanBatches++);
    return 1;
}
