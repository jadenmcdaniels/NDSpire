/* r3dx_rows.c (EXP-0118): the rows of a band made ready to draw as the lines' drawn ranges grow, not before (the general
 * walker's sparse frames, R3DF_CUT_ROWS).
 *
 * r3df_prep_band sets a line's depth, attribute and colour words to the clear plane's, 3 KB a line, and the first
 * polygons write nearly all of them again: a walker game's frame is covered whole, most of it by a few hundred wide
 * spans next to each other. Here the words stay as the last frame through them left them, and outside a line's drawn
 * range (r3df_lnR) they mean nothing. The range grows in r3df_w3_lines_arm alone, which clears what it takes in: the
 * pixels between the old range and the span, and the span's own unless its loop writes every one of them (an opaque
 * texture over the clear plane, r3df_spw_arm.S SPWCLEAR). Whatever else draws has its lines made ready whole first
 * (r3df_rows_clear), and so has the band before its lines are finished: the edge pass reads a pixel to each side. */
#include <stddef.h>
#include <string.h>
#include "r3df_int.h"

#if defined(__arm__)
#define RW_FN __attribute__((noinline, section(".palext")))

typedef struct ring_line { uint32_t col[256]; int32_t dep[256]; uint32_t att[256]; uint32_t pad[8]; } ring_line;
_Static_assert(sizeof(ring_line) == 3104 && offsetof(ring_line, att) == 2048 && offsetof(struct r3df_clrrow, at) == 1024, "lblk (r3df_raster.c), r3df_edge_units_arm");
extern uint8_t r3df_st_ref[64][256], r3df_stdirty_ref[64], r3df_stclear_ref[192];
extern uint16_t r3df_rglo_ref[64], r3df_rghi_ref[64];
extern intptr_t r3df_coline_ref[193];
void r3df_fill_words_arm(uint32_t *dst, uint32_t val, int n);

struct r3df_lz r3df_lz; /* (ccol cdep cat: r3df_w3_arm.S .Lrows) */
_Static_assert(offsetof(struct r3df_lz, ccol) == 0 && offsetof(struct r3df_lz, cdep) == 4 && offsetof(struct r3df_lz, cat) == 8 &&
    offsetof(struct r3df_lz, d0) % 4 == 0 && offsetof(struct r3df_lz, d1) % 4 == 0,
    "r3df_w3_arm.S .Lrows and word-aligned d0/d1");

/* d's words [a, b) that are not in [x, y) */
static void fill_outside(uint32_t *d, uint32_t v, int a, int b, int x, int y) {
    const int e = b < x ? b : x, s = a > y ? a : y;
    if (a < e) r3df_fill_words_arm(d + a, v, e - a);
    if (s < b) r3df_fill_words_arm(d + s, v, b - s);
}

typedef uint32_t __attribute__((may_alias)) word;
/* (a covered line's lo 0, hi1 255 in the high half of its range's word: 0xFF00) */
_Static_assert(offsetof(lnrange, b1) == 0 && offsetof(lnrange, lo) == 2 && offsetof(lnrange, hi1) == 3 && sizeof(lnrange) == 4, "lnrange");

/* the clear plane's words outside the drawn ranges of the band's lines in m (bit l & 31) */
RW_FN void r3df_rows_clear(uint32_t m) {
    const word *const rn = (const word *)&r3df_lnR[r3df_lz.L0];
    m &= r3df_lz.lines;
    r3df_lz.lines &= ~m;
    for (int i = 0; m; i++, m >>= 1) {
        /* a line covered whole: nothing (a direct frame's r3df_finish_direct sets its output range) */
        if (!(m & 1) || rn[i] >> 16 == 0xFF00) continue;
        const int l = r3df_lz.L0 + i;
        const lnrange r = r3df_lnR[l];
        const int x = r.lo <= r.hi1 ? r.lo : 256, y = r.lo <= r.hi1 ? r.hi1 + 1 : 256; /* (nothing drawn: all before x) */
        const int a = r3df_lz.d0[i], b = r3df_lz.d1[i];
        ring_line *const R = &((ring_line *)r3df_ringp)[(l * 3) & 63];
        if (a < x || y < b) {
            fill_outside((uint32_t *)R->dep, r3df_lz.cdep, a, b, x, y);
            fill_outside(R->att, r3df_lz.cat, a, b, x, y);
        }
        if (r3df_coline_ref[l] == -1024) { if (a < x || y < b) fill_outside(R->col, r3df_lz.ccol, a, b, x, y); }
        else {
            r3df_out *const o = r3df_lz.out;
            fill_outside((uint32_t *)((uintptr_t)R->dep + (uintptr_t)r3df_coline_ref[l]), r3df_lz.ccol, o->lo[l], o->hi[l], x, y);
            o->lo[l] = o->hi[l] = 0;
        }
    }
}

/* the clear plane's words under a span: r3df_u_white_*w_f's, when it can not use the loops that write every pixel */
RW_FN void r3df_span_clear(const r3df_kspan *k) {
    r3df_fill_words_arm((uint32_t *)k->dp, r3df_lz.cdep, (int)k->n);
    r3df_fill_words_arm((uint32_t *)k->dp + 256, r3df_lz.cat, (int)k->n);
    r3df_fill_words_arm((uint32_t *)((uintptr_t)k->dp + (uintptr_t)k->co), r3df_lz.ccol, (int)k->n);
}

/* a polygon-band that the general walker's assembler does not draw: its units of edge words (r3df_int.h r3df_edges), those
 * from the polygon's leftmost vertex to its rightmost, and a pixel more on each side. With a vertex off the left of the
 * screen a side can run past the vertices (its x is an unsigned number to the hardware): all */
static void edge_poly(const r3df_poly *P, int la, int lb) {
    if (!r3df_edges.on || !(r3df_cuts & R3DF_CUT_LAZY)) return;
    const r3d_vertex *v = P->ctx->verts + P->p->vertices;
    uint32_t lo = ~0u, hi = 0;
    for (int i = P->p->size; i--; v++) { const uint32_t x = (uint32_t)v->x; if (x < lo) lo = x; if (x > hi) hi = x; }
    uint32_t m = ~0u;
    if (hi < 512) m = (2u << (hi > 254 ? 31 : (hi + 1) >> 3)) - (1u << (lo > 255 ? 31 : lo ? (lo - 1) >> 3 : 0));
    for (int l = la; l < lb; l++) r3df_edges.m[l] |= m;
}

/* the edge pass of a line with its units (r3df_raster.c r3df_edge_mark) */
void r3df_edge_units_arm(uint32_t *at, intptr_t dU, intptr_t dD, const uint32_t *edge6, uint32_t m, intptr_t fbOff);
extern uint8_t r3df_lnhas_ref[];
extern uint32_t r3df_edge6_ref[8];
#define RL(l) (&((ring_line *)r3df_ringp)[((l) * 3) & 63])
/* pixel x (0 or 255): the neighbour outside the line is the clear plane, like clrRow's */
static void edge_end(ring_line *R, const uint32_t *atU, const uint32_t *atD, uint32_t *fb, int x) {
    const uint32_t a = R->att[x], *const n[4] = { &R->att[x ? 254 : 1], r3df_clrrow_ref.at, atU + x, atD + x };
    if (!(a & 0x4000)) return;
    R->att[x] = a & ~0x4000u;
    if (!(((n[0][0] ^ a) | (n[1][0] ^ a) | (n[2][0] ^ a) | (n[3][0] ^ a)) & 0x3F)) return; /* (no depth read, as a rule) */
    const int32_t d = R->dep[x];
    for (int i = 0; i < 4; i++)
        if (((n[i][0] ^ a) & 0x3F) && d < ((const int32_t *)n[i])[-256]) { fb[x] = r3df_edge6_ref[(a & 0x3F) >> 3]; return; }
}
RW_FN static void edge_line(int line, int haveUp, uint32_t m) {
    ring_line *const R = RL(line);
    const uint32_t *const atU = line > 0 && haveUp && r3df_lnhas_ref[line - 1] ? RL(line - 1)->att : r3df_clrrow_ref.at;
    const uint32_t *const atD = line < 191 && r3df_lnhas_ref[line + 1] ? RL(line + 1)->att : r3df_clrrow_ref.at;
    uint32_t *const fb = (uint32_t *)((uintptr_t)R->dep + (uintptr_t)r3df_coline_ref[line]);
    if (m & 1) edge_end(R, atU, atD, fb, 0);
    if (m >> 31) edge_end(R, atU, atD, fb, 255);
    r3df_edge_units_arm(R->att, (intptr_t)atU - (intptr_t)R->att - 4, (intptr_t)atD - (intptr_t)R->att - 4, r3df_edge6_ref, m,
        (intptr_t)fb - (intptr_t)R->att);
}

/* r3df_prep_band, in its place: walker 1 in the general walker's sparse frames */
RW_FN void r3df_prep_rows(int L0, uint32_t lm, uint32_t ccol, int32_t cdep, uint32_t cat, int walker) {
    if (r3df_solid.ln) memset(r3df_full + L0, 0, 32 * sizeof *r3df_full);
    if (!walker || !r3df_use_asm || !(r3df_cuts & R3DF_CUT_ROWS)) {
        r3df_cuts &= ~R3DF_CUT_LAZY;
        r3df_lz.lines = 0;
        r3df_prep_band_ref(L0, lm, ccol, cdep, cat);
        return;
    }
    r3df_cuts |= R3DF_CUT_LAZY;
    r3df_lz.ccol = ccol; r3df_lz.cdep = (uint32_t)cdep; r3df_lz.cat = cat;
    r3df_lz.lines = lm; r3df_lz.L0 = L0;
    const int s0 = L0 & 63;
    word *const rn = (word *)&r3df_lnR[L0];
    const word *const g0 = (const word *)&r3df_rglo_ref[s0], *const g1 = (const word *)&r3df_rghi_ref[s0];
    word *const d0 = (word *)r3df_lz.d0, *const d1 = (word *)r3df_lz.d1;
    for (int i = 0; i < 32; i += 4) { rn[i] = LN_NONE_W; rn[i + 1] = LN_NONE_W; rn[i + 2] = LN_NONE_W; rn[i + 3] = LN_NONE_W; }
    for (int i = 0; i < 16; i += 2) { d0[i] = g0[i]; d0[i + 1] = g0[i + 1]; d1[i] = g1[i]; d1[i + 1] = g1[i + 1]; }
    if (r3df_coline_ref[L0] != -1024) { /* (a direct frame's lines all are) the output's row: not the clear colour in [lo, hi) */
        r3df_out *const o = r3df_lz.out;
        for (uint32_t m = lm, l = (uint32_t)L0; m; l++, m >>= 1) {
            if (!(m & 1)) continue;
            if (o->key[l] != ccol || !o->keyOk[l]) { o->lo[l] = 0; o->hi[l] = 256; o->keyOk[l] = 1; o->key[l] = ccol; }
        }
    }
    const word *const sd = (const word *)&r3df_stdirty_ref[s0];
    const uint32_t dirty = sd[0] | sd[1] | sd[2] | sd[3] | sd[4] | sd[5] | sd[6] | sd[7];
    if (!dirty && lm == ~0u) { word *const sc = (word *)&r3df_stclear_ref[L0]; for (int i = 0; i < 8; i++) sc[i] = 0; return; }
    for (; lm; lm &= lm - 1) {
        const int i = __builtin_ctz(lm), s = s0 + i;
        if (r3df_stdirty_ref[s]) { memset(r3df_st_ref[s], 0, 256); r3df_stdirty_ref[s] = 0; }
        r3df_stclear_ref[L0 + i] = 0;
    }
}

/* the walkers' other ways to draw (r3df_raster.c's functions behind the names of their calls): their lines first */
#define LINES(la, lb) (r3df_lz.lines & ((((lb) - (la) == 32 ? 0u : 1u << ((lb) - (la))) - 1u) << ((la) & 31)))
RW_FN int r3df_w3_band_rows(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) {
    const uint32_t m = LINES(la, lb);
    if (m) r3df_rows_clear(m);
    edge_poly(P, la, lb);
    return r3df_w3_band_ref(P, la, lb, d3, k);
}
RW_FN void r3df_band_poly_rows(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) {
    const uint32_t m = LINES(la, lb);
    if (m) r3df_rows_clear(m);
    edge_poly(P, la, lb);
    r3df_band_poly_ref(P, la, lb, d3, k);
}
/* and the band's end */
RW_FN void r3df_finish_rows(const r3d_ctx *c, int line, int haveUp) {
    if (r3df_lz.lines) r3df_rows_clear(~0u);
    if (r3df_edges.on && (r3df_cuts & R3DF_CUT_LAZY)) {
        const uint32_t m = r3df_edges.m[line];
        r3df_edges.m[line] = 0;
        if (m && r3df_lnhas_ref[line]) edge_line(line, haveUp, m); /* (a line without a pixel drawn has no words) */
        c = &r3df_noedge;
    }
    r3df_finish_line_ref(c, line, haveUp);
}
RW_FN void r3df_copy_rows(const r3d_ctx *c, int L0) {
    if (r3df_lz.lines) r3df_rows_clear(~0u);
    r3df_copy_band_ref(c, L0);
}
#endif
