/* The spans of a flat polygon in the packed scan's set-up, a few rows of both sides at a time (EXP-0118): what
 * r3df_scan_sides (r3df_scan.h, the reference) makes, 370 cycles a row there. The two assembler kernels of
 * r3df_palette_arm.S do the rows: r3df_side_rows_arm one side's, r3df_side_merge_arm the spans between two sides.
 * Once a polygon, out of line in .palext. */
#include "r3df_scan_job.h"
#if defined(__arm__)
/* r3df_scan.h's profile in C, which gets the frame's scan_mem (a type of r3df_raster.c) */
const scan_curve *r3df_scan_profile_ref(void *m, uint32_t **cursor, uint32_t *end, const r3d_vertex *l, const r3d_vertex *b, int w0,
    int w1, int h, int isolated);
extern int r3df_scan_stream;
/* n rows (1..SIDE_ROWS, inside the edge) of one side into the records from rec on; the edge moves on by n rows */
void r3df_side_rows_arm(scan_edge *e, uint32_t *rec, int n, int right);
/* the spans of n rows (sel (n - 1) << 1 | single); the next span's address, or NULL when a row's ends make none */
scan_span *r3df_side_merge_arm(const uint32_t *rec, scan_span *sp, int sel, const uint32_t *rcp32);

/* the edges are walked as r3df_scan_sides does, but one side's rows are made before the other's: a polygon that is
 * refused is refused either way, whatever its spans hold then */
__attribute__((noinline, section(".palext"))) int r3df_scan_sides_fast(scan_span *sp, const r3df_poly *p, int single) {
    if (!r3df_use_asm) return r3df_scan_sides_ref(sp, p, single);
    const r3d_poly *a = p->p;
    const r3d_vertex *v = p->ctx->verts + a->vertices, *top = NULL;
    const int n = a->size;
    int k = 0;
    for (; k < n; k++) {
        top = v + (a->crossed && (k == 2 || k == 3) ? k ^ 1 : k);
        if (top->y == p->top) break;
    }
    if (k == n) return 0;
    scan_edge E[2];
    for (int i = 0; i < 2; i++) {
        scan_edge *e = &E[i];
        e->v = v; e->l = top; e->k = k; e->left = n;
        e->step = a->clockwise == i ? 1 : -1;
        if (!r3df_scan_edge_ref(e, a, n)) return 0;
    }
    _Alignas(8) uint32_t rec[SIDE_ROWS * SIDE_REC / 4];
    for (int rows = p->bot - p->top; rows > 0; rows -= SIDE_ROWS) {
        const int part = rows < SIDE_ROWS ? rows : SIDE_ROWS;
        for (int i = 0; i < 2; i++) {
            scan_edge *e = &E[i];
            for (int row = 0; row < part;) {
                if (e->t == e->h) {
                    e->l = e->r;
                    if (!r3df_scan_edge_ref(e, a, n)) return 0;
                }
                const int m = part - row < e->h - e->t ? part - row : e->h - e->t;
                r3df_side_rows_arm(e, rec + row * (SIDE_REC / 4), m, i);
                row += m;
            }
        }
        sp = r3df_side_merge_arm(rec, sp, (part - 1) << 1 | (single != 0), r3df_rcp32_ref);
        if (!sp) return 0;
    }
    return 1;
}

/* rows 0..n-1 of a profile (e: w0, w1, len, wa, div, u the upper vertex and b the lower one) */
void r3df_scan_curve_arm(scan_curve *curve, const scan_edge *e, int n);

/* r3df_scan_profile (the reference, which other builds run): the profile of a tile with parallel horizontal edges. An
 * isolated tile replaces a general job: it reserves that job's span space and leaves the cache alone, so that a later
 * job cannot change the batch's fallback decision. (The profile takes just the words it needs: the stored views count
 * what is left, v35_view.inc.) */
__attribute__((noinline, section(".palext"))) const scan_curve *r3df_scan_profile_fast(uint32_t **cursor,
    uint32_t *end, const r3d_vertex *l, const r3d_vertex *b, int w0, int w1, int h, int isolated) {
    if (!r3df_use_asm || !(r3df_scan_stream & 4)) /* (r3df_ringmem: the frame's scan_mem) */
        return r3df_scan_profile_ref(r3df_ringmem, cursor, end, l, b, w0, w1, h, isolated);
    scan_curve_key *key = &SCAN_CURVES[(uint32_t)(w0 * 37 + w1 * 13 + h) & 63];
    if (!isolated && key->ptr && key->z0 == l->z && key->z1 == b->z && key->w0 == w0 && key->w1 == w1 && key->h == h)
        return key->ptr;
    const int words = h * (int)((isolated ? sizeof(scan_span) : sizeof(scan_curve)) / 4);
    if (end - *cursor < words) return NULL;
    scan_curve *curve = (scan_curve *)*cursor;
    *cursor += words;
    if (!isolated) {
        key->z0 = l->z; key->z1 = b->z; key->w0 = w0; key->w1 = w1; key->h = h; key->ptr = curve;
    }
    scan_edge e;
    e.u = l; e.b = b; e.w0 = w0; e.w1 = w1; e.len = h;
    e.wa = ((uint32_t)w0 >> 1) + ((w0 & 1) && !(w1 & 1));
    e.div.d = (uint32_t)h; e.div.m = r3df_rcp32_ref[h];
    r3df_scan_curve_arm(curve, &e, h);
    return curve;
}
#endif
