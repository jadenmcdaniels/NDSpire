/* r3df_rows.c (EXP-0118): the rows of a band made ready to draw as the lines' drawn ranges grow, not before (the general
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
_Static_assert(sizeof(ring_line) == 3104, "lblk (r3df_raster.c)");
extern ring_line r3df_ring_ref[64];
extern uint8_t r3df_st_ref[64][256], r3df_stdirty_ref[64], r3df_stclear_ref[192];
extern uint16_t r3df_rglo_ref[64], r3df_rghi_ref[64];
extern intptr_t r3df_coline_ref[193];
void r3df_fill_words_arm(uint32_t *dst, uint32_t val, int n);

struct r3df_lz r3df_lz; /* (ccol cdep cat: r3df_w3_arm.S .Lrows) */
_Static_assert(offsetof(struct r3df_lz, ccol) == 0 && offsetof(struct r3df_lz, cdep) == 4 && offsetof(struct r3df_lz, cat) == 8,
    "r3df_w3_arm.S .Lrows");

/* d's words [a, b) that are not in [x, y) */
static void fill_outside(uint32_t *d, uint32_t v, int a, int b, int x, int y) {
    const int e = b < x ? b : x, s = a > y ? a : y;
    if (a < e) r3df_fill_words_arm(d + a, v, e - a);
    if (s < b) r3df_fill_words_arm(d + s, v, b - s);
}

/* the clear plane's words outside the drawn ranges of the band's lines in m (bit l & 31) */
RW_FN void r3df_rows_clear(uint32_t m) {
    m &= r3df_lz.lines;
    r3df_lz.lines &= ~m;
    for (; m; m &= m - 1) {
        const int i = __builtin_ctz(m), l = r3df_lz.L0 + i;
        const lnrange r = r3df_lnR[l];
        const int x = r.lo <= r.hi1 ? r.lo : 256, y = r.lo <= r.hi1 ? r.hi1 + 1 : 256; /* (nothing drawn: all before x) */
        const int a = r3df_lz.d0[i], b = r3df_lz.d1[i];
        ring_line *const R = &r3df_ring_ref[l & 63];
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

/* r3df_prep_band, in its place: walker 1 in the general walker's sparse frames */
RW_FN void r3df_prep_rows(int L0, uint32_t lm, uint32_t ccol, int32_t cdep, uint32_t cat, int walker) {
    if (!walker || !r3df_use_asm || !(r3df_cuts & R3DF_CUT_ROWS)) {
        r3df_cuts &= ~R3DF_CUT_LAZY;
        r3df_lz.lines = 0;
        r3df_prep_band_ref(L0, lm, ccol, cdep, cat);
        return;
    }
    r3df_cuts |= R3DF_CUT_LAZY;
    r3df_lz.ccol = ccol; r3df_lz.cdep = (uint32_t)cdep; r3df_lz.cat = cat;
    r3df_lz.lines = lm; r3df_lz.L0 = L0;
    for (int i = 0; i < 32; i++) r3df_lnR[L0 + i] = LN_NONE;
    r3df_out *const o = r3df_lz.out;
    for (; lm; lm &= lm - 1) {
        const int i = __builtin_ctz(lm), l = L0 + i, s = l & 63;
        r3df_lz.d0[i] = r3df_rglo_ref[s]; r3df_lz.d1[i] = r3df_rghi_ref[s];
        if (r3df_coline_ref[l] != -1024) { /* the output's row: not the clear colour in [lo, hi) */
            if (!o->keyOk[l] || o->key[l] != ccol) { o->lo[l] = 0; o->hi[l] = 256; }
            o->keyOk[l] = 1; o->key[l] = ccol;
        }
        if (r3df_stdirty_ref[s]) { memset(r3df_st_ref[s], 0, 256); r3df_stdirty_ref[s] = 0; }
        r3df_stclear_ref[l] = 0;
    }
}

/* the walkers' other ways to draw (r3df_raster.c's functions behind the names of their calls): their lines first */
#define LINES(la, lb) (((lb) - (la) == 32 ? 0u : 1u << ((lb) - (la))) - 1u) << ((la) & 31)
RW_FN int r3df_w3_band_rows(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) {
    if (r3df_lz.lines) r3df_rows_clear(LINES(la, lb));
    return r3df_w3_band_ref(P, la, lb, d3, k);
}
RW_FN void r3df_band_poly_rows(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k) {
    if (r3df_lz.lines) r3df_rows_clear(LINES(la, lb));
    r3df_band_poly_ref(P, la, lb, d3, k);
}
/* and the band's end */
RW_FN void r3df_finish_rows(const r3d_ctx *c, int line, int haveUp) {
    if (r3df_lz.lines) r3df_rows_clear(~0u);
    r3df_finish_line_ref(c, line, haveUp);
}
RW_FN void r3df_copy_rows(const r3d_ctx *c, int L0) {
    if (r3df_lz.lines) r3df_rows_clear(~0u);
    r3df_copy_band_ref(c, L0);
}
#endif
