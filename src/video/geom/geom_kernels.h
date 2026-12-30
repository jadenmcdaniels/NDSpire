/* M6 geometry kernels (Gpu3D, src/noods/core/gpu/gpu_3d.cpp): exact integer replacements for the 64-bit
 * operators and divisions of NooDS's code, checked against their references in tests/suites/geom. */
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "../../noods/core/gpu/exact_div.h"
#include "../../noods/core/gpu/gpu_3d.h"

// M6 geometry kernels. One row of a vertex x matrix product with W = 1 (the fourth term is the last row shifted):
// (x*a + y*b + z*c + 4096*d) >> 12, truncated to 32 bits, exactly as Vertex::operator* computes it with w = 1 << 12;
// three 32x32->64 multiply-accumulates (smull/smlal). mulRow3 is the same without the fourth term (Vector::operator*).
// The fourth term is a multiply-accumulate by 4096 in a register the compiler cannot see through (one smlal in
// place of the six instructions of a 64-bit shift and add).
static inline int32_t mulRow(int32_t x, int32_t y, int32_t z, int32_t a, int32_t b, int32_t c, int32_t d) {
    int32_t one = 1 << 12;
    __asm__("" : "+r"(one));
    uint64_t s = (uint64_t)((int64_t)x * a) + (uint64_t)((int64_t)y * b) + (uint64_t)((int64_t)z * c) + (uint64_t)((int64_t)d * one);
    return (int32_t)((int64_t)s >> 12);
}
static inline int32_t mulRow3(int32_t x, int32_t y, int32_t z, int32_t a, int32_t b, int32_t c) {
    uint64_t s = (uint64_t)((int64_t)x * a) + (uint64_t)((int64_t)y * b) + (uint64_t)((int64_t)z * c);
    return (int32_t)((int64_t)s >> 12);
}

// d = a x b in 20.12 fixed point. Load a column of b before writing any of its results,
// so d may be b but must not alias a. The packed variants take 4 or 3 rows of 3 words;
// the other entries are implicit from the identity matrix.
#if defined(__arm__) && !defined(__thumb__) && !defined(GEOM_MATMUL_C)
extern "C" {
void geom_matmul_arm(int32_t *d, const int32_t *a, const int32_t *b);
void geom_matmul43_in_arm(int32_t *b, const uint32_t *params);
void geom_matmul33_in_arm(int32_t *b, const uint32_t *params);
}
static inline void geomMatMul(int32_t *d, const int32_t *a, const int32_t *b) {
    geom_matmul_arm(d, a, b);
}
static inline void geomMatMulIn(int32_t *b, const int32_t *a) {
    geom_matmul_arm(b, a, b);
}
static inline void geomMatMul43In(int32_t *b, const uint32_t *params) {
    geom_matmul43_in_arm(b, params);
}
static inline void geomMatMul33In(int32_t *b, const uint32_t *params) {
    geom_matmul33_in_arm(b, params);
}
#else
static __attribute__((noinline)) void geomMatMul(int32_t *d, const int32_t *a, const int32_t *b) {
    for (int x = 0; x < 4; x++) {
        int32_t b0 = b[0 + x], b1 = b[4 + x], b2 = b[8 + x], b3 = b[12 + x];
        for (int y = 0; y < 4; y++) {
            uint64_t s = (uint64_t)((int64_t)a[y * 4 + 0] * b0) + (uint64_t)((int64_t)a[y * 4 + 1] * b1) +
                         (uint64_t)((int64_t)a[y * 4 + 2] * b2) + (uint64_t)((int64_t)a[y * 4 + 3] * b3);
            d[y * 4 + x] = (int32_t)(s >> 12);
        }
    }
}
static inline void geomMatMulIn(int32_t *b, const int32_t *a) {
    geomMatMul(b, a, b);
}
static inline void geomMatMul43In(int32_t *b, const uint32_t *params) {
    Matrix a;
    for (int r = 0; r < 4; r++) memcpy(a.data + 4 * r, params + 3 * r, 3 * sizeof(*params));
    geomMatMulIn(b, a.data);
}
static inline void geomMatMul33In(int32_t *b, const uint32_t *params) {
    Matrix a;
    for (int r = 0; r < 3; r++) memcpy(a.data + 4 * r, params + 3 * r, 3 * sizeof(*params));
    geomMatMulIn(b, a.data);
}
#endif

// MTX_SCALE's product diag(s0, s1, s2, 1) x m in place: rows 0-2 scaled ((s * m) >> 12, the other terms are 0), row
// 3 unchanged ((4096 * m) >> 12 == m exactly): 12 products for the 64 of Matrix::operator*, the same entries
static inline void geomScaleRows(int32_t *m, int32_t s0, int32_t s1, int32_t s2) {
    for (int x = 0; x < 4; x++) {
        m[x] = (int32_t)(((int64_t)s0 * m[x]) >> 12);
        m[4 + x] = (int32_t)(((int64_t)s1 * m[4 + x]) >> 12);
        m[8 + x] = (int32_t)(((int64_t)s2 * m[8 + x]) >> 12);
    }
}
// MTX_TRANS's product (identity with row 3 = (tx, ty, tz, 1)) x m in place: rows 0-2 unchanged, row 3 = (tx * m0 +
// ty * m1 + tz * m2 + 4096 * m3) >> 12 (the same 64-bit sum)
static inline void geomTransRow(int32_t *m, int32_t tx, int32_t ty, int32_t tz) {
    for (int x = 0; x < 4; x++)
        m[12 + x] = mulRow(tx, ty, tz, m[x], m[4 + x], m[8 + x], m[12 + x]);
}

// A whole _Polygon (padding bytes included, as the struct assignment copies them), word by word: no memcpy call
static inline void copyPolygon(_Polygon *dst, const _Polygon *src) {
    static_assert(sizeof(_Polygon) % 4 == 0 && alignof(_Polygon) == 4, "_Polygon is copied in words");
    uint32_t *d = reinterpret_cast<uint32_t*>(dst);
    const uint32_t *s = reinterpret_cast<const uint32_t*>(src);
    for (unsigned i = 0; i < sizeof(_Polygon) / 4; i++) d[i] = s[i];
}

// ARMv5TE geometry kernels (dec02-geom): exact replacements for vertex transform, normal transform,
// polygon cross/dot culling, and small-quotient division (checked against geom_ref.cpp in tests/suites/geom).
static inline void geomXformVertex(Vertex *__restrict v, const Vertex *__restrict sv, const int32_t *__restrict clip) {
    static_assert(offsetof(Vertex, x) == 0 && offsetof(Vertex, y) == 4 &&
                  offsetof(Vertex, z) == 8 && offsetof(Vertex, w) == 12 &&
                  offsetof(Vertex, s) == 16 && offsetof(Vertex, t) == 18 &&
                  offsetof(Vertex, color) == 20 && alignof(Vertex) == 4, "Vertex layout");
#if defined(__arm__) && !defined(__thumb__) && !defined(GEOM_VTX_C)
    register const int32_t *r0_c __asm__("r0") = clip;
    register const Vertex *r2_sv __asm__("r2") = sv;
    register Vertex *r3_v __asm__("r3") = v;
    __asm__ volatile(
        "ldr   r1, [r2, #0]\n\t"
        "ldmia r0!, {r12, lr}\n\t"
        "smull r4, r5, r12, r1\n\t"
        "smull r6, r7, lr, r1\n\t"
        "ldmia r0!, {r12, lr}\n\t"
        "smull r8, r9, r12, r1\n\t"
        "smull r10, r11, lr, r1\n\t"

        "ldr   r1, [r2, #4]\n\t"
        "ldmia r0!, {r12, lr}\n\t"
        "smlal r4, r5, r12, r1\n\t"
        "smlal r6, r7, lr, r1\n\t"
        "ldmia r0!, {r12, lr}\n\t"
        "smlal r8, r9, r12, r1\n\t"
        "smlal r10, r11, lr, r1\n\t"

        "ldr   r1, [r2, #8]\n\t"
        "ldmia r0!, {r12, lr}\n\t"
        "smlal r4, r5, r12, r1\n\t"
        "smlal r6, r7, lr, r1\n\t"
        "ldmia r0!, {r12, lr}\n\t"
        "smlal r8, r9, r12, r1\n\t"
        "smlal r10, r11, lr, r1\n\t"

        "mov   r4, r4, lsr #12\n\t"
        "orr   r4, r4, r5, lsl #20\n\t"
        "mov   r6, r6, lsr #12\n\t"
        "orr   r6, r6, r7, lsl #20\n\t"
        "mov   r8, r8, lsr #12\n\t"
        "orr   r8, r8, r9, lsl #20\n\t"
        "mov   r10, r10, lsr #12\n\t"
        "orr   r10, r10, r11, lsl #20\n\t"
        "ldmia r0!, {r12, lr}\n\t"
        "add   r4, r4, r12\n\t"
        "add   r6, r6, lr\n\t"
        "ldmia r0!, {r12, lr}\n\t"
        "add   r8, r8, r12\n\t"
        "add   r10, r10, lr\n\t"
        "stmia r3, {r4, r6, r8, r10}\n\t"
        "ldr   r4, [r2, #16]\n\t"
        "ldr   r5, [r2, #20]\n\t"
        "str   r4, [r3, #16]\n\t"
        "str   r5, [r3, #20]\n\t"
        : "+r"(r0_c)
        : "r"(r2_sv), "r"(r3_v)
        : "r1", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r11", "r12", "lr", "memory");
#else
    int32_t x = sv->x, y = sv->y, z = sv->z;
    v->x = mulRow(x, y, z, clip[0], clip[4], clip[8], clip[12]);
    v->y = mulRow(x, y, z, clip[1], clip[5], clip[9], clip[13]);
    v->z = mulRow(x, y, z, clip[2], clip[6], clip[10], clip[14]);
    v->w = mulRow(x, y, z, clip[3], clip[7], clip[11], clip[15]);
    v->s = sv->s;
    v->t = sv->t;
    v->color = sv->color;
#endif
}

// If every vertex is beyond one plane and inside all preceding planes, the
// clipper drops the polygon without generating intersections. Only try X/Y;
// crossing, boundary and unusual signed-W cases take the ordinary path.
static inline bool geomOutsideXY(const Vertex *v, int count) {
    const int32_t w = v[0].w;
    if (w < 0) return false;
    if (v[0].x < -w) {
        for (int i = 1; i < count; ++i)
            if (v[i].w < 0 || v[i].x >= -v[i].w) return false;
        return true;
    }
    if (v[0].x > w) {
        for (int i = 1; i < count; ++i)
            if (v[i].w < 0 || v[i].x <= v[i].w) return false;
        return true;
    }
    bool below = v[0].y < -w;
    if (!below && v[0].y <= w) return false;
    for (int i = 1; i < count; ++i) {
        int32_t wi = v[i].w;
        if (wi < 0 || v[i].x < -wi || v[i].x > wi) return false;
        if (below ? v[i].y >= -wi : v[i].y <= wi) return false;
    }
    return true;
}

static inline void geomNormalXform(const int32_t *__restrict d, int32_t &nx, int32_t &ny, int32_t &nz) {
#if defined(__arm__) && !defined(__thumb__) && !defined(GEOM_NORM_C)
    int32_t ix = nx, iy = ny, iz = nz;
    int32_t lo0, hi0, lo1, hi1, lo2, hi2, t;
    __asm__ volatile(
        "ldr   %[t], [%[d], #0]\n\t"
        "smull %[lo0], %[hi0], %[t], %[ix]\n\t"
        "ldr   %[t], [%[d], #4]\n\t"
        "smull %[lo1], %[hi1], %[t], %[ix]\n\t"
        "ldr   %[t], [%[d], #8]\n\t"
        "smull %[lo2], %[hi2], %[t], %[ix]\n\t"
        "ldr   %[t], [%[d], #16]\n\t"
        "smlal %[lo0], %[hi0], %[t], %[iy]\n\t"
        "ldr   %[t], [%[d], #20]\n\t"
        "smlal %[lo1], %[hi1], %[t], %[iy]\n\t"
        "ldr   %[t], [%[d], #24]\n\t"
        "smlal %[lo2], %[hi2], %[t], %[iy]\n\t"
        "ldr   %[t], [%[d], #32]\n\t"
        "smlal %[lo0], %[hi0], %[t], %[iz]\n\t"
        "ldr   %[t], [%[d], #36]\n\t"
        "smlal %[lo1], %[hi1], %[t], %[iz]\n\t"
        "ldr   %[t], [%[d], #40]\n\t"
        "smlal %[lo2], %[hi2], %[t], %[iz]\n\t"
        "mov   %[lo0], %[lo0], lsr #12\n\t"
        "orr   %[lo0], %[lo0], %[hi0], lsl #20\n\t"
        "mov   %[lo1], %[lo1], lsr #12\n\t"
        "orr   %[lo1], %[lo1], %[hi1], lsl #20\n\t"
        "mov   %[lo2], %[lo2], lsr #12\n\t"
        "orr   %[lo2], %[lo2], %[hi2], lsl #20\n\t"
        : [lo0] "=&r"(lo0), [hi0] "=&r"(hi0), [lo1] "=&r"(lo1), [hi1] "=&r"(hi1),
          [lo2] "=&r"(lo2), [hi2] "=&r"(hi2), [t] "=&r"(t)
        : [d] "r"(d), [ix] "r"(ix), [iy] "r"(iy), [iz] "r"(iz)
        : "memory");
    nx = lo0; ny = lo1; nz = lo2;
#else
    int32_t ix = nx, iy = ny, iz = nz;
    nx = mulRow3(ix, iy, iz, d[0], d[4], d[8]);
    ny = mulRow3(ix, iy, iz, d[1], d[5], d[9]);
    nz = mulRow3(ix, iy, iz, d[2], d[6], d[10]);
#endif
}

// Fast exact cross-product + 32-bit reduction + dot product for addPolygon() (matches NooDS's 32-bit vertex diffs).
static inline int64_t geomPolyDot(const Vertex *u0, const Vertex *u1, const Vertex *u2) {
#if defined(__arm__) && !defined(__thumb__) && !defined(GEOM_POLY_C)
    register const Vertex *r0_u0 __asm__("r0") = u0;
    register uint32_t r1_io __asm__("r1") = (uint32_t)(uintptr_t)u1;
    register uint32_t r2_io __asm__("r2") = (uint32_t)(uintptr_t)u2;
    __asm__ volatile(
        "ldr   r10, [r0, #0]\n\t"
        "ldr   r11, [r0, #4]\n\t"
        "ldr   r12, [r0, #12]\n\t"
        "ldr   lr, [r1, #0]\n\t"
        "sub   r4, lr, r10\n\t"
        "ldr   lr, [r1, #4]\n\t"
        "sub   r5, lr, r11\n\t"
        "ldr   lr, [r1, #12]\n\t"
        "sub   r6, lr, r12\n\t"
        // A horizontal first edge cancels its Y and W deltas. Only two
        // cross-product components survive the usual four-bit normalization.
        "orrs  lr, r5, r6\n\t"
        "beq   6f\n\t"
        "ldr   lr, [r2, #0]\n\t"
        "sub   r7, lr, r10\n\t"
        "ldr   lr, [r2, #4]\n\t"
        "sub   r8, lr, r11\n\t"
        "ldr   lr, [r2, #12]\n\t"
        "sub   r9, lr, r12\n\t"
        "smull r10, r11, r5, r9\n\t"
        "smull r12, lr, r6, r8\n\t"
        "subs  r10, r10, r12\n\t"
        "sbc   r11, r11, lr\n\t"
        "smull r1, r2, r6, r7\n\t"
        "smull r12, lr, r4, r9\n\t"
        "subs  r1, r1, r12\n\t"
        "sbc   r2, r2, lr\n\t"
        "smull r6, r9, r4, r8\n\t"
        "smull r12, lr, r5, r7\n\t"
        "subs  r6, r6, r12\n\t"
        "sbc   r9, r9, lr\n\t"
        "eor   r4, r11, r10, asr #31\n\t"
        "eor   r5, r2, r1, asr #31\n\t"
        "orr   r4, r4, r5\n\t"
        "eor   r5, r9, r6, asr #31\n\t"
        "orrs  r4, r4, r5\n\t"
        "beq   2f\n\t"
        "eor   r4, r11, r11, asr #31\n\t"
        "eor   r5, r2, r2, asr #31\n\t"
        "orr   r4, r4, r5\n\t"
        "eor   r5, r9, r9, asr #31\n\t"
        "orr   r4, r4, r5\n\t"
        "clz   r4, r4\n\t"
        "rsb   r4, r4, #36\n\t"
        "bic   r4, r4, #3\n\t"
        "rsb   r5, r4, #32\n\t"
        "mov   r10, r10, lsr r4\n\t"
        "orr   r10, r10, r11, lsl r5\n\t"
        "mov   r1, r1, lsr r4\n\t"
        "orr   r1, r1, r2, lsl r5\n\t"
        "mov   r6, r6, lsr r4\n\t"
        "orr   r6, r6, r9, lsl r5\n\t"
        "2:\n\t"
        "ldr   r4, [r0, #0]\n\t"
        "ldr   r5, [r0, #4]\n\t"
        "ldr   r7, [r0, #12]\n\t"
        "smull r8, r12, r10, r4\n\t"
        "smlal r8, r12, r1, r5\n\t"
        "smlal r8, r12, r6, r7\n\t"
        "mov   r1, r8\n\t"
        "mov   r2, r12\n\t"
        "b 8f\n\t"
        // yc = -dx * dw2, wc = dx * dy2. r11 and r12 still hold y0 and w0.
        "6: ldr r7, [r2, #4]\n\t"
        "sub r7, r7, r11\n\t"
        "ldr r8, [r2, #12]\n\t"
        "sub r8, r8, r12\n\t"
        "smull r1, r2, r4, r8\n\t"
        "rsbs r1, r1, #0\n\t"
        "rsc r2, r2, #0\n\t"
        "smull r6, r9, r4, r7\n\t"
        "eor r5, r2, r1, asr #31\n\t"
        "eor r4, r9, r6, asr #31\n\t"
        "orrs r5, r5, r4\n\t"
        "beq 7f\n\t"
        "eor r5, r2, r2, asr #31\n\t"
        "eor r4, r9, r9, asr #31\n\t"
        "orr r4, r4, r5\n\t"
        "clz r4, r4\n\t"
        "rsb r4, r4, #36\n\t"
        "bic r4, r4, #3\n\t"
        "rsb r5, r4, #32\n\t"
        "mov r1, r1, lsr r4\n\t"
        "orr r1, r1, r2, lsl r5\n\t"
        "mov r6, r6, lsr r4\n\t"
        "orr r6, r6, r9, lsl r5\n\t"
        "7: smull r1, r2, r11, r1\n\t"
        "smlal r1, r2, r6, r12\n\t"
        "8:\n\t"
        : "+r"(r1_io), "+r"(r2_io)
        : "r"(r0_u0)
        : "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r11", "r12", "lr", "cc", "memory");
    return (int64_t)(((uint64_t)r2_io << 32) | r1_io);
#else
    int64_t x1 = (int32_t)((uint32_t)u1->x - (uint32_t)u0->x);
    int64_t y1 = (int32_t)((uint32_t)u1->y - (uint32_t)u0->y);
    int64_t w1 = (int32_t)((uint32_t)u1->w - (uint32_t)u0->w);
    int64_t x2 = (int32_t)((uint32_t)u2->x - (uint32_t)u0->x);
    int64_t y2 = (int32_t)((uint32_t)u2->y - (uint32_t)u0->y);
    int64_t w2 = (int32_t)((uint32_t)u2->w - (uint32_t)u0->w);
    int64_t xc = y1 * w2 - w1 * y2;
    int64_t yc = w1 * x2 - x1 * w2;
    int64_t wc = x1 * y2 - y1 * x2;
    while (xc != (int32_t)xc || yc != (int32_t)yc || wc != (int32_t)wc) {
        xc >>= 4;
        yc >>= 4;
        wc >>= 4;
    }
    uint64_t acc = (uint64_t)((int64_t)(int32_t)xc * u0->x);
    acc += (uint64_t)((int64_t)(int32_t)yc * u0->y);
    acc += (uint64_t)((int64_t)(int32_t)wc * u0->w);
    return (int64_t)acc;
#endif
}

// processVertices' fast division. geomRecip16: about 2^32 / dh for 2^15 <= dh < 2^16 (exact_div.h's 256-entry table,
// then one Newton step: within a few units of floor((2^32 - 1) / dh), never 2^17 or more), no division.
static inline uint32_t geomRecip16(uint32_t dh) {
    uint32_t m0 = ExactDiv::recipTable[(dh >> 7) & 0xFF] >> 15; // < 2^32 / dh: dh * m0 < 2^32
    uint32_t e = 0u - dh * m0;                                    // 2^32 - dh * m0
    return m0 + (uint32_t)(((uint64_t)m0 * e) >> 32);
}
// floor(n / d) for d < 2^32 with 2^(l-1) <= d < 2^l, l >= 16, m = geomRecip16(d >> (l - 16)), n < 2^46 and a
// quotient below 2^15: the estimate floor(n * m / 2^(l + 16)) is within a few units; the remainder corrects it
static inline uint32_t geomDivSmall(uint64_t n, uint32_t d, uint32_t m, int sh) {
    uint32_t nl = (uint32_t)n, nh = (uint32_t)(n >> 32);
#if defined(__arm__) && !defined(__thumb__) && !defined(GEOM_DIVSMALL_C)
    uint32_t q;
    __asm__(
        "umull r12, %[q], %[nl], %[m]\n\t"
        "mla   %[q], %[nh], %[m], %[q]\n\t"
        "mov   %[q], %[q], lsr %[sh]\n\t"
        "umull r12, lr, %[q], %[d]\n\t"
        "subs  r12, %[nl], r12\n\t"
        "sbc   lr, %[nh], lr\n\t"
        "cmp   lr, #0\n\t"
        "bge   2f\n\t"
        "1:\n\t"
        "sub   %[q], %[q], #1\n\t"
        "adds  r12, r12, %[d]\n\t"
        "adcs  lr, lr, #0\n\t"
        "bmi   1b\n\t"
        "b     4f\n\t"
        "2:\n\t"
        "bne   3f\n\t"
        "cmp   r12, %[d]\n\t"
        "blo   4f\n\t"
        "3:\n\t"
        "add   %[q], %[q], #1\n\t"
        "subs  r12, r12, %[d]\n\t"
        "sbcs  lr, lr, #0\n\t"
        "bne   3b\n\t"
        "cmp   r12, %[d]\n\t"
        "bhs   3b\n\t"
        "4:\n\t"
        : [q] "=&r"(q)
        : [nl] "r"(nl), [nh] "r"(nh), [d] "r"(d), [m] "r"(m), [sh] "r"(sh)
        : "r12", "lr", "cc");
    return q;
#else
    uint32_t hi = (uint32_t)(((uint64_t)nl * m) >> 32) + nh * m;
    uint32_t q = hi >> sh;
    int64_t r = (int64_t)(n - (uint64_t)q * d);
    while (r < 0) { q--; r += d; }
    while (r >= (int64_t)d) { q++; r -= d; }
    return q;
#endif
}

// floor(n / d) for 2^15 <= d < 2^22 (16 <= l <= 22), sh = l - 16, m = geomRecip16(d >> sh), n < 2^30:
// pure 32-bit numerator and remainder (no 64-bit remainder/mla).
static inline uint32_t geomDivSmallMid(uint32_t n, uint32_t d, uint32_t m, int sh) {
#if defined(__arm__) && !defined(__thumb__) && !defined(GEOM_DIVSMALL_C)
    uint32_t q;
    __asm__(
        "umull r12, %[q], %[n], %[m]\n\t"
        "mov   %[q], %[q], lsr %[sh]\n\t"
        "mul   r12, %[q], %[d]\n\t"
        "subs  r12, %[n], r12\n\t"
        "bmi   1f\n\t"
        "cmp   r12, %[d]\n\t"
        "blo   3f\n\t"
        "2:\n\t"
        "add   %[q], %[q], #1\n\t"
        "sub   r12, r12, %[d]\n\t"
        "cmp   r12, %[d]\n\t"
        "bhs   2b\n\t"
        "b     3f\n\t"
        "1:\n\t"
        "sub   %[q], %[q], #1\n\t"
        "adds  r12, r12, %[d]\n\t"
        "bmi   1b\n\t"
        "3:\n\t"
        : [q] "=&r"(q)
        : [n] "r"(n), [d] "r"(d), [m] "r"(m), [sh] "r"(sh)
        : "r12", "cc");
    return q;
#else
    uint32_t q = (uint32_t)(((uint64_t)n * m) >> 32) >> sh;
    int32_t r = (int32_t)(n - q * d);
    while (r < 0) { q--; r += (int32_t)d; }
    while (r >= (int32_t)d) { q++; r -= (int32_t)d; }
    return q;
#endif
}

// floor(n / d) for 2 <= d < 32768 (l = bitlen(d) in 2..15), m = geomRecip16(d << (16 - l)), n < 2^30,
// sh = l + 16 (in 18..31), s32 = 32 - sh (in 1..14): pure 32-bit numerator and remainder, exact.
static inline uint32_t geomDivSmall32(uint32_t n, uint32_t d, uint32_t m, int sh, int s32) {
#if defined(__arm__) && !defined(__thumb__) && !defined(GEOM_DIVSMALL_C)
    uint32_t q;
    __asm__(
        "umull r12, lr, %[n], %[m]\n\t"
        "mov   %[q], r12, lsr %[sh]\n\t"
        "orr   %[q], %[q], lr, lsl %[s32]\n\t"
        "mul   r12, %[q], %[d]\n\t"
        "subs  r12, %[n], r12\n\t"
        "bmi   1f\n\t"
        "cmp   r12, %[d]\n\t"
        "blo   3f\n\t"
        "2:\n\t"
        "add   %[q], %[q], #1\n\t"
        "sub   r12, r12, %[d]\n\t"
        "cmp   r12, %[d]\n\t"
        "bhs   2b\n\t"
        "b     3f\n\t"
        "1:\n\t"
        "sub   %[q], %[q], #1\n\t"
        "adds  r12, r12, %[d]\n\t"
        "bmi   1b\n\t"
        "3:\n\t"
        : [q] "=&r"(q)
        : [n] "r"(n), [d] "r"(d), [m] "r"(m), [sh] "r"(sh), [s32] "r"(s32)
        : "r12", "lr", "cc");
    return q;
#else
    (void)s32;
    uint64_t p = (uint64_t)n * m;
    uint32_t q = (uint32_t)(p >> sh);
    int32_t r = (int32_t)(n - q * d);
    while (r < 0) { q--; r += (int32_t)d; }
    while (r >= (int32_t)d) { q++; r -= (int32_t)d; }
    return q;
#endif
}


// RecipS64 (exact_div.h) with its 16-bit reciprocal from geomRecip16 instead of recip16 (whose 0xFFFFFFFF / dh has
// a 17-bit quotient, so udivVar always fell back to a real division). Still exact: div() corrects every estimate
// with the remainder (up to 8 steps each way, then the exact loop), and geomRecip16 is within a few units of the
// exact reciprocal and below 2^17 (div's no-overflow condition).
struct GeomRecipS64 : RecipS64 {
    void set(int64_t divisor) {
        neg = divisor < 0;
        ud = neg ? (uint64_t)0 - (uint64_t)divisor : (uint64_t)divisor;
        int len = bitLength(ud);
        uint32_t dh = (len > 16) ? (uint32_t)(ud >> (len - 16)) : (uint32_t)(ud << (16 - len));
        m = geomRecip16(dh);
        shift = len + 16;
    }
};

// Exact C division n / d (truncation) for 1 <= |d| < 2^32 and |n / d| < 2^31, |n| < 2^63: the clipper's
// interpolations (intersection(): a weighted mean of two 32-bit values). set() computes exact m = floor(2^63 / du)
// once per clipped edge (du = ud << (32 - l), m = 0 for power-of-2 ud). div() then needs one 32x32->64 estimate
// q = ((un >> (l-1)) * m) >> 32, which satisfies 0 <= Q - q <= 2 (never overestimates), followed by at most 2 adds.
struct GeomDiv32 {
    uint32_t ud = 1, m = 0;
    int sh = 0;
    bool neg = false;

    void set(int64_t d) {
        neg = d < 0;
        ud = (uint32_t)(neg ? (uint64_t)0 - (uint64_t)d : (uint64_t)d);
        int l = 32 - __builtin_clz(ud);
        sh = l - 1;
        uint32_t du = ud << (32 - l);
        if (du == 0x80000000u) {
            m = 0;
        } else {
            uint32_t dh = du >> 16; // 0x8000..0xFFFF
            uint32_t q16 = (dh == 0xFFFFu) ? 0x10000u : geomRecip16(dh + 1u); // < 2^32 / (dh + 1) => q * du < 2^63 strictly
            uint32_t q = q16 << 15;
            uint64_t rem = (1ULL << 63) - (uint64_t)q * du;
            uint32_t corr = (uint32_t)(((rem >> 17) * q16) >> 31);
            int64_t r2 = (int64_t)rem - (int64_t)((uint64_t)corr * du);
            while (r2 < 0) { corr--; r2 += du; }
            while ((uint64_t)r2 >= du) { corr++; r2 -= du; }
            m = q + corr;
        }
    }
    __attribute__((noinline)) int64_t div(int64_t n) const {
        bool nneg = n < 0;
        uint64_t un = nneg ? (uint64_t)0 - (uint64_t)n : (uint64_t)n;
        uint64_t shifted = un >> sh;
        uint64_t uq;
        if (m == 0) {
            uq = shifted;
        } else if (__builtin_expect((uint32_t)(shifted >> 32) != 0, 0)) {
            uq = udiv64Slow(un, ud);
        } else {
            uint32_t u32 = (uint32_t)shifted;
#if defined(__arm__) && !defined(__thumb__) && !defined(GEOM_DIVSMALL_C)
            uint32_t unl = (uint32_t)un, unh = (uint32_t)(un >> 32), q;
            __asm__(
                "umull r12, %[q], %[u32], %[m]\n\t"
                "umull r12, lr, %[q], %[ud]\n\t"
                "subs  r12, %[unl], r12\n\t"
                "sbc   lr, %[unh], lr\n\t"
                "1:\n\t"
                "cmp   lr, #0\n\t"
                "bne   2f\n\t"
                "cmp   r12, %[ud]\n\t"
                "blo   3f\n\t"
                "2:\n\t"
                "add   %[q], %[q], #1\n\t"
                "subs  r12, r12, %[ud]\n\t"
                "sbc   lr, lr, #0\n\t"
                "b     1b\n\t"
                "3:\n\t"
                : [q] "=&r"(q)
                : [u32] "r"(u32), [m] "r"(m), [ud] "r"(ud), [unl] "r"(unl), [unh] "r"(unh)
                : "r12", "lr", "cc");
            uq = q;
#else
            uint32_t q = (uint32_t)(((uint64_t)u32 * m) >> 32);
            uint64_t r = un - (uint64_t)q * ud;
            while (r >= ud) { q++; r -= ud; }
            uq = q;
#endif
        }
        return (nneg != neg) ? -(int64_t)uq : (int64_t)uq;
    }
};
