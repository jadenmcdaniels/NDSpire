/* exact_div: the 3D renderer's and geometry engine's division helpers (src/noods/core/gpu/exact_div.h) against the
 * plain C division they replace, over the operand ranges the core uses and beyond.
 *   RecipU32 (span and edge divisors): every divisor 1..1024 with numerators k*d-1, k*d, k*d+1 over the whole
 *     32-bit range plus random numerators; random divisors over the 32-bit range.
 *   udivVar (the per-pixel perspective factor): exhaustive over the factor's domain for W values of every bit
 *     length (n = (w0 * a) << 8, d = w1 * b + w0 * a, a + b = span length <= 257), plus random full-range pairs.
 *   udiv64Small (the per-edge W factor): its operand ranges, random 64-bit pairs and 2^40 - 1 over many divisors.
 *   RecipS64 (the per-vertex viewport transform): x, y, z numerators exactly as Gpu3D::processVertices forms them
 *     for random and edge-case vertices (|x|, |y|, |z|, w over the int32 range, viewport sizes 0..511), plus random
 *     64-bit pairs that take the slow path.
 * The ARM build (qemu) runs a smaller sample of the same loops. */
extern "C" {
#include "check.h"
}
#include <cstdint>
#include "exact_div.h"

#ifdef __arm__
#define SCALE 16
#else
#define SCALE 1
#endif

static uint64_t rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd32() { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 16); }
static uint64_t rnd64() { return ((uint64_t)rnd32() << 32) | rnd32(); }

static void test_recip_u32()
{
    uint32_t bad = 0, n_checked = 0;
    for (uint32_t d = 1; d <= 1024; d++) {
        RecipU32 r;
        r.set(d);
        uint32_t step = 0xFFFFFFFFu / 2048 * SCALE / d * d + d; // a multiple of d plus d: walks k*d
        for (uint64_t base = d; base < 0x100000000ull; base += step) {
            for (int o = -1; o <= 1; o++) {
                uint32_t n = (uint32_t)(base + o);
                if (r.div(n) != n / d) bad++;
                n_checked++;
            }
        }
        for (uint32_t i = 0; i < 2000 / SCALE; i++) {
            uint32_t n = rnd32();
            if (r.div(n) != n / d) bad++;
            n_checked++;
        }
        if (r.div(0xFFFFFFFFu) != 0xFFFFFFFFu / d || r.div(0) != 0) bad++;
    }
    for (uint32_t i = 0; i < 200000 / SCALE; i++) {
        uint32_t d = rnd32() >> (rnd32() & 31);
        if (!d) d = 1;
        RecipU32 r;
        r.set(d);
        uint32_t n = rnd32();
        if (r.div(n) != n / d || r.div(n / d * d) != n / d) bad++;
        n_checked += 2;
    }
    CHECK_EQ_U32(bad, 0);
    CHECK(n_checked > 1000000 / SCALE);
}

static void test_udiv_var()
{
    uint32_t bad = 0;
    // The factor of Gpu3DRenderer::drawPolygon: we in 0..0xFFFF (W-shifted to 16 bits), span 2..257, x1 < x < x4
    static const uint32_t ws[] = { 1, 2, 3, 0x7F, 0x80, 0x81, 0xFF, 0x100, 0x3FF, 0x1000, 0x7FFF, 0x8000, 0xFFFE, 0xFFFF };
    const int nw = sizeof ws / sizeof *ws;
    for (int i = 0; i < nw; i++)
        for (int j = 0; j < nw; j++)
            for (uint32_t len = 2; len <= 257; len += SCALE)
                for (uint32_t a = 1; a < len; a++) {
                    uint32_t w0 = ws[i], w1 = ws[j], b = len - a;
                    uint32_t n = (w0 * a) << 8, d = w1 * b + w0 * a;
                    if (udivVar(n, d) != n / d) bad++;
                }
    for (uint32_t i = 0; i < 3000000 / SCALE; i++) {
        uint32_t w0 = rnd32() & 0xFFFF, w1 = rnd32() & 0xFFFF, len = 2 + rnd32() % 256, a = 1 + rnd32() % (len - 1);
        uint32_t n = (w0 * a) << 8, d = w1 * (len - a) + w0 * a;
        if (d && udivVar(n, d) != n / d) bad++;
        uint32_t n2 = rnd32(), d2 = rnd32() >> (rnd32() & 31);
        if (!d2) d2 = 1;
        if (udivVar(n2, d2) != n2 / d2) bad++;
    }
    for (uint32_t d = 1; d < 70000; d += SCALE) {
        if (udivVar(0xFFFFFFFFu, d) != 0xFFFFFFFFu / d || udivVar(d - 1, d) != 0 || udivVar(d, d) != 1) bad++;
        if (udivVar(d * 256 + d - 1, d) != (d * 256 + d - 1) / d) bad++;
    }
    CHECK_EQ_U32(bad, 0);
}

static void test_udiv64_small()
{
    uint32_t bad = 0;
    // The edge factor of Gpu3DRenderer::drawPolygon: n = ((ws0 >> 1) * a) << 9, d = (ws1 >> 1) * b + wa * a
    for (uint32_t i = 0; i < 3000000 / SCALE; i++) {
        uint32_t w0 = rnd32() & 0xFFFF, w1 = rnd32() & 0xFFFF, len = 2 + rnd32() % 511, a = 1 + rnd32() % (len - 1);
        uint32_t wa = (w0 >> 1) + ((w0 & 1) && !(w1 & 1));
        uint64_t n = uint64_t((w0 >> 1) * a) << 9;
        uint32_t d = (w1 >> 1) * (len - a) + wa * a;
        if (d && udiv64Small(n, d) != n / d) bad++;
        uint64_t n2 = rnd64() >> (rnd32() & 63);
        uint32_t d2 = rnd32() >> (rnd32() & 31);
        if (d2 && udiv64Small(n2, d2) != n2 / d2) bad++;
    }
    for (uint32_t d = 1; d < 100000; d += SCALE) {
        uint64_t n = ((uint64_t)1 << 40) - 1;
        if (udiv64Small(n, d) != n / d || udiv64Small((uint64_t)d << 9, d) != 512) bad++;
    }
    CHECK_EQ_U32(bad, 0);
}

static int32_t pick32()
{
    switch (rnd32() & 7) {
    case 0: return (int32_t)rnd32();
    case 1: return (int32_t)rnd32() >> (rnd32() & 31);
    case 2: return (int32_t)(rnd32() & 0xFFFF) - 0x8000;
    case 3: return (int32_t)(rnd32() & 0x3FFFFF) - 0x200000;
    case 4: { static const int32_t e[] = { 0, 1, -1, 2, -2, 0x7FFFFFFF, (int32_t)0x80000000, 0x1000, -0x1000, 0xFFFF, 0x10000 }; return e[rnd32() % 11]; }
    default: return (int32_t)(rnd32() & 0xFFFFF) - 0x80000;
    }
}

static void test_recip_s64()
{
    uint32_t bad = 0;
    for (uint32_t i = 0; i < 3000000 / SCALE; i++) {
        int32_t x = pick32(), y = pick32(), z = pick32(), w = pick32();
        if (!w) continue;
        // inside-the-frustum vertices most of the time, as after clipping
        if (rnd32() & 1) { int64_t aw = w < 0 ? -(int64_t)w : w; if (aw < 0x7FFFFFFF) { x = (int32_t)((int64_t)x % (aw + 1)); y = (int32_t)((int64_t)y % (aw + 1)); z = (int32_t)((int64_t)z % (aw + 1)); } }
        uint16_t vw = rnd32() & 0x1FF, vh = rnd32() & 0x1FF;
        RecipS64 r;
        r.set((int64_t)w * 2);
        int64_t nx = ((int64_t)x + w) * vw, ny = (-(int64_t)y + w) * vh, nz = (int64_t)z * (1 << 14) * 2;
        if (r.div(nx) != nx / ((int64_t)w * 2)) bad++;
        if (r.div(ny) != ny / ((int64_t)w * 2)) bad++;
        if (r.div(nz) != ((int64_t)z * (1 << 14)) / w) bad++;
    }
    for (uint32_t i = 0; i < 300000 / SCALE; i++) {
        int64_t n = (int64_t)rnd64() >> (rnd32() & 63), d = (int64_t)rnd64() >> (rnd32() & 63);
        if (!d || (n == INT64_MIN && d == -1)) continue;
        RecipS64 r;
        r.set(d);
        if (r.div(n) != n / d) bad++;
    }
    CHECK_EQ_U32(bad, 0);
}

extern "C" void suite_run(void)
{
    test_recip_u32();
    test_udiv_var();
    test_recip_s64();
    test_udiv64_small();
}
