/* Packed scan job ABI shared by the scalar renderer, ARM band loop and tests. */
#ifndef R3DF_SCAN_JOB_H
#define R3DF_SCAN_JOB_H

/* Offsets consumed by r3df_scan_arm.S. Keep the four-row indexing,
 * 64-byte job stride and 8-byte curve stride checked below. */
#define JOB_TEX 0
#define JOB_LUT 4
#define JOB_FL 8
#define JOB_MASK 12
#define JOB_TOP 16
#define JOB_BOT 18
#define JOB_RCP 20
#define JOB_X 24
#define JOB_CURVE 40
#define JOB_SL 44
#define JOB_SR 46
#define JOB_EL 48
#define JOB_ER 50
#define JOB_T0 52
#define JOB_DT 56
#define JOB_ROWS 60
#define JOB_XR 28
#define JOB_DXL 32
#define JOB_DXR 36
#define JOB_SHIFT 6
#define JOB_SP 24
#define SPAN_X 0
#define SPAN_WIDTH 2
#define SPAN_E0 4
#define SPAN_E1 6
#define SPAN_Z 8
#define SPAN_DZ 12
#define SPAN_S0 16
#define SPAN_S1 18
#define SPAN_T0 20
#define SPAN_T1 22
#define SPAN_W0 24
#define SPAN_W1 26
#define SPAN_SIZE 28
#define EDGE_U 12
#define EDGE_B 16
#define EDGE_XPOS 32
#define EDGE_W0 48
#define EDGE_LEN 56
#define EDGE_T 64
#define EDGE_WA 68
#define EDGE_RCP 76
#define VERTEX_Z 8
#define VERTEX_ST 16
#define SIDE_ROWS 16
#define SIDE_REC 40
#define BAND_LINES 4
#define BAND_COLOUR 16
#define BAND_TRANS 20
#define BAND_START 24
#define BAND_BIAS 28
#define PAL_SOLID 4096
#define PAL_MIX 4608
#define FLAG_HOLE 2097152
#define TOKEN_SHIFT 22
#define FLAG_COLUMN 32768
#define FLAG_SINGLE 65536
#define FLAG_TRANS 256
#define FLAG_TILE 4096
#define FLAG_FIXED_S 8192
#define FLAG_FLIP 512
#define FLAG_GOUR 1024
#define FLAG_MOD 2048

#ifndef __ASSEMBLER__
#include "r3df.h"
#include "r3df_int.h"
#include <stddef.h>

enum { SCAN_EDGE = 64, SCAN_CLEAR = 128, SCAN_TRANS = 256, SCAN_FLIP = 512, SCAN_GOUR = 1024,
    SCAN_MOD = 2048, SCAN_TILE = 4096, SCAN_FIXED_S = 8192, SCAN_COLUMN = 32768, SCAN_SINGLE = 65536,
    SCAN_LIMIT = 512, SCAN_ACTIVE = 192, SCAN_BAND = 4 };
typedef struct __attribute__((may_alias)) {
    uint32_t zd;
    uint32_t f;
} scan_curve;
typedef struct __attribute__((may_alias)) {
    uint16_t x, width, e0, e1;
    uint32_t z, dz;
    int16_t s0, s1, t0, t1;
    uint16_t w0, w1;
} scan_span;
typedef struct __attribute__((may_alias)) {
    int16_t r[2], g[2], b[2];
} scan_rgb;
typedef struct __attribute__((may_alias)) {
    _Alignas(32) const uint8_t *tex;
    const uint32_t *lut;
    uint32_t flags;
    uint32_t mask;
    uint16_t top, bottom;
    const uint32_t *rcp;
    union {
        struct {
            int32_t xl, xr, dxl, dxr;
            const scan_curve *curve;
            int16_t sl, sr, el, er;
            int32_t t0, dt;
            const uint8_t *rowFlags;
        };
        struct {
            scan_span *sp;
            scan_rgb *rgb;
            uint32_t mod;
            const r3d_poly *poly;
        };
    };
} scan_job;

/* One side of a flat polygon while its rows are made (r3df_scan.h): the edge from the upper vertex l to r, u and b in
 * the order of X where it is wide */
typedef struct scan_edge {
    const r3d_vertex *v, *l, *r, *u, *b;
    int k, step, left, x, inc, wide, dx, w0, w1, len, h, t;
    uint32_t wa;
    rcp div;
} scan_edge;
/* a tile's depth profile already made in this list, by hash */
typedef struct __attribute__((may_alias)) {
    int z0, z1, w0, w1, h;
    const scan_curve *ptr;
} scan_curve_key;
#if defined(__arm__)
/* r3df_raster.c's (static there, as its profile knows them) */
int r3df_scan_edge_ref(scan_edge *e, const r3d_poly *a, int n);
int r3df_scan_sides_ref(scan_span *sp, const r3df_poly *p, int single);
/* r3dx_sides.c (the arguments r3df_scan.h's functions get there: the callers keep their size) */
int r3df_scan_sides_fast(scan_span *sp, const r3df_poly *p, int single);
#define SCAN_SIDES(sp, p, single) r3df_scan_sides_fast(sp, p, single)
const scan_curve *r3df_scan_profile_fast(uint32_t **cursor, uint32_t *end, const r3d_vertex *l, const r3d_vertex *b, int w0,
    int w1, int h, int isolated);
#define SCAN_PROFILE(m, cursor, end, l, b, w0, w1, h, isolated) \
    ((r3df_use_asm && (r3df_scan_stream & 4)) ? r3df_scan_profile_fast(cursor, end, l, b, w0, w1, h, isolated) \
                                              : r3df_scan_profile(m, cursor, end, l, b, w0, w1, h, isolated))
extern uint32_t r3df_rcp32_ref[513]; /* 0xFFFFFFFF / d */
#define SCAN_CURVES ((scan_curve_key *)(void *)(r3df_ringmem + SCAN_CURVES_AT)) /* the frame's scan_mem.curves */
#define SCAN_CURVES_AT 29232
#else
#define SCAN_PROFILE(m, cursor, end, l, b, w0, w1, h, isolated) r3df_scan_profile(m, cursor, end, l, b, w0, w1, h, isolated)
#define SCAN_SIDES(sp, p, single) r3df_scan_sides(sp, p, single)
#endif

#if defined(__arm__)
#define SCAN_OFFSET(field, offset) _Static_assert(offsetof(scan_job, field) == offset, "scan_job." #field)
SCAN_OFFSET(tex, JOB_TEX);
SCAN_OFFSET(lut, JOB_LUT);
SCAN_OFFSET(flags, JOB_FL);
SCAN_OFFSET(mask, JOB_MASK);
SCAN_OFFSET(top, JOB_TOP);
SCAN_OFFSET(bottom, JOB_BOT);
SCAN_OFFSET(rcp, JOB_RCP);
SCAN_OFFSET(xl, JOB_X);
SCAN_OFFSET(curve, JOB_CURVE);
SCAN_OFFSET(sl, JOB_SL);
SCAN_OFFSET(sr, JOB_SR);
SCAN_OFFSET(el, JOB_EL);
SCAN_OFFSET(er, JOB_ER);
SCAN_OFFSET(t0, JOB_T0);
SCAN_OFFSET(dt, JOB_DT);
SCAN_OFFSET(rowFlags, JOB_ROWS);
SCAN_OFFSET(xr, JOB_XR);
SCAN_OFFSET(dxl, JOB_DXL);
SCAN_OFFSET(dxr, JOB_DXR);
SCAN_OFFSET(sp, JOB_SP);
#undef SCAN_OFFSET
#define SPAN_OFFSET(field, offset) _Static_assert(offsetof(scan_span, field) == offset, "scan_span." #field)
SPAN_OFFSET(x, SPAN_X);
SPAN_OFFSET(width, SPAN_WIDTH);
SPAN_OFFSET(e0, SPAN_E0);
SPAN_OFFSET(e1, SPAN_E1);
SPAN_OFFSET(z, SPAN_Z);
SPAN_OFFSET(dz, SPAN_DZ);
SPAN_OFFSET(s0, SPAN_S0);
SPAN_OFFSET(s1, SPAN_S1);
SPAN_OFFSET(t0, SPAN_T0);
SPAN_OFFSET(t1, SPAN_T1);
SPAN_OFFSET(w0, SPAN_W0);
SPAN_OFFSET(w1, SPAN_W1);
#undef SPAN_OFFSET
#define EDGE_OFFSET(field, offset) _Static_assert(offsetof(scan_edge, field) == offset, "scan_edge." #field)
EDGE_OFFSET(u, EDGE_U);
EDGE_OFFSET(b, EDGE_B);
EDGE_OFFSET(x, EDGE_XPOS);
EDGE_OFFSET(inc, EDGE_XPOS + 4);
EDGE_OFFSET(wide, EDGE_XPOS + 8);
EDGE_OFFSET(dx, EDGE_XPOS + 12);
EDGE_OFFSET(w0, EDGE_W0);
EDGE_OFFSET(w1, EDGE_W0 + 4);
EDGE_OFFSET(len, EDGE_LEN);
EDGE_OFFSET(t, EDGE_T);
EDGE_OFFSET(wa, EDGE_WA);
EDGE_OFFSET(div.m, EDGE_RCP);
#undef EDGE_OFFSET
_Static_assert(offsetof(r3d_vertex, x) == 0 && offsetof(r3d_vertex, z) == VERTEX_Z && offsetof(r3d_vertex, s) == VERTEX_ST &&
    offsetof(r3d_vertex, t) == VERTEX_ST + 2, "r3d_vertex as r3df_side_rows_arm reads it");
_Static_assert(sizeof(scan_span) == SPAN_SIZE, "packed span stride");
_Static_assert(sizeof(scan_job) == (1 << JOB_SHIFT), "packed job stride");
_Static_assert(sizeof(scan_curve) == 8 && offsetof(scan_curve, zd) == 0 && offsetof(scan_curve, f) == 4,
    "packed curve layout");

typedef struct {
    uint32_t *depth[SCAN_BAND], *colour;
    uint8_t *trans;
    int start;
    uint32_t bias; /* palette bands only, (-minimum vertex Z) << 8 */
} scan_band;
_Static_assert(SCAN_BAND == BAND_LINES && BAND_LINES == 4 && offsetof(scan_band, depth) == 0 &&
    offsetof(scan_band, colour) == BAND_COLOUR && offsetof(scan_band, trans) == BAND_TRANS &&
    offsetof(scan_band, start) == BAND_START && offsetof(scan_band, bias) == BAND_BIAS, "packed band row layout");
_Static_assert(SCAN_TRANS == FLAG_TRANS && SCAN_TILE == FLAG_TILE && SCAN_FIXED_S == FLAG_FIXED_S &&
    SCAN_COLUMN == FLAG_COLUMN && SCAN_SINGLE == FLAG_SINGLE &&
    SCAN_FLIP == FLAG_FLIP && SCAN_GOUR == FLAG_GOUR && SCAN_MOD == FLAG_MOD,
    "packed band flags");
extern void r3df_palette_band_arm(scan_job *, const uint16_t *, const uint16_t *, const scan_band *);
extern void r3df_pal_tquad_arm(scan_job *, int, int, const scan_band *);
extern void r3df_pal_tgen_arm(scan_job *, int, int, const scan_band *);
extern void r3df_pal_flip_arm(scan_job *, int, int, const scan_band *);
int r3df_palette_slow(scan_job *, int, int, const scan_band *);
extern void r3df_scan_band_arm(scan_job *, const uint16_t *, const uint16_t *, const scan_band *);
extern uint8_t r3df_scan_finish_arm(const uint32_t *z, const uint32_t *up, const uint32_t *down,
    uint32_t *co, uint32_t marks, uint32_t candidates, uint32_t clear, const uint32_t *edge6);
int r3df_scan_slow(scan_job *, int, int, const scan_band *);
extern uint32_t r3df_scan_cc;
#endif
#endif
#endif
