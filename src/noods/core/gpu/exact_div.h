/* Exact integer division without libgcc's division loops in the 3D hot paths (M2 "free wins").
 * Every function returns exactly what the plain C division it replaces returns, for every input in its stated
 * domain; tests/suites/exact_div checks them exhaustively or densely against the plain division.
 * No float, no 64-bit division (project rule: no FPU): 64-bit values are only multiplied, shifted and compared. */
#pragma once
#include <cstdint>

namespace ExactDiv {
    // floor((2^32 - 1) / d) for d = 2..1023 (entries 0 and 1 unused), filled once at start-up (exact_div.cpp):
    // spans, edges and interpolateColor's divisors are all below 1024, and a 32-bit division with a 22-32 bit
    // quotient costs more than the divisions it replaces
    const int RECIP_SMALL = 1024;
    extern uint32_t recipSmall[RECIP_SMALL];
}

// Unsigned 32-bit division by a divisor used many times (a span, an edge): the reciprocal
// m = floor((2^32 - 1) / d) (a table for d < 1024), then per quotient one 32x32->64 multiply and at most one correction.
// For d >= 2: m >= (2^32 - d) / d, so n * m / 2^32 > n / d - 1 and the estimate is floor(n / d) or one less;
// m <= 2^32 / d, so it is never more. d == 1 returns n. d == 0 is not allowed (callers guard it).
struct RecipU32 {
    uint32_t d = 1, m = 0;

    void set(uint32_t divisor) {
        d = divisor;
        m = (divisor > 1) ? (divisor < (uint32_t)ExactDiv::RECIP_SMALL ? ExactDiv::recipSmall[divisor] : 0xFFFFFFFFu / divisor) : 0;
    }

    uint32_t div(uint32_t n) const {
        if (d == 1) return n;
        uint32_t q = (uint32_t)(((uint64_t)n * m) >> 32);
        if (n - q * d >= d) q++;
        return q;
    }
};

// Unsigned 32-bit division by a divisor that changes every call, d >= 1. A 256-entry table of normalised
// reciprocals (clz, one multiply) gives an estimate within a few units of the quotient when the quotient is small;
// a correction loop makes it exact for any input (large quotients fall back to the plain division).
namespace ExactDiv {
    extern const uint32_t recipTable[256];
}
static inline uint32_t udivVar(uint32_t n, uint32_t d);
namespace ExactDiv {
    // floor((2^32 - 1) / dh) for 2^15 <= dh < 2^16, through udivVar (no libgcc division loop)
    static inline uint32_t recip16(uint32_t dh) { return udivVar(0xFFFFFFFFu, dh); }
}

static inline uint32_t udivVar(uint32_t n, uint32_t d) {
    if (d == 0) return 0; // what libgcc's ARM division returns after __aeabi_idiv0 (callers never divide by 0)
    // dn = d << s has bit 31 set; table entry i = floor(2^63 / (2^31 + (i + 1) * 2^23)) <= 2^63 / dn,
    // so the estimate never exceeds n / d and is below it by less than n / (d * 2^8) + 1
    uint32_t s = __builtin_clz(d);
    uint32_t dn = d << s;
    uint32_t rec = ExactDiv::recipTable[(dn >> 23) & 0xFF];
    // p >> (63 - s) == (p >> 32) >> (31 - s), as 63 - s >= 32: one shift of the high word
    uint32_t q = (uint32_t)(((uint64_t)n * rec) >> 32) >> (31 - s);
    uint32_t r = n - q * d;
    if (r >= d) {
        q++; r -= d;
        if (r >= d) {
            q++; r -= d;
            if (r >= d) q += r / d; // big quotients only (not the 3D spans)
        }
    }
    return q;
}

// Unsigned n / d for n < 2^64, d >= 1, fast when n < 2^40 and the quotient is small (the 3D edge factor: n < 2^34,
// quotient <= 512). Exact for every input: estimates are corrected, large remainders go to a shift-and-subtract loop.
uint64_t udiv64Slow(uint64_t n, uint64_t d);
static inline uint64_t udiv64Small(uint64_t n, uint32_t d) {
    if (!(n >> 32)) return udivVar((uint32_t)n, d);
    if ((n >> 40) || d == 0) return d ? udiv64Slow(n, d) : 0;
    uint32_t s = __builtin_clz(d);
    uint32_t rec = ExactDiv::recipTable[((d << s) >> 23) & 0xFF];
    // (n >> 8) * rec / 2^(55 - s) <= n / d: an underestimate
    uint64_t q = ((uint64_t)(uint32_t)(n >> 8) * rec) >> (55 - s);
    uint64_t r = n - q * d;
    for (int i = 0; i < 4 && r >= d; i++) { q++; r -= d; }
    if (r >= d) q += udiv64Slow(r, d);
    return q;
}

// Signed 64-bit division n / d (C truncation) for numerators |n| < 2^47 and 1 <= |d| < 2^47 with one reciprocal
// per divisor: the per-vertex viewport transform divides x, y and z by the same 2w. Inputs outside the fast range,
// or estimates off by more than a few units, go through an exact shift-and-subtract loop (no 64-bit division).
struct RecipS64 {
    uint64_t ud = 1;  // |d|
    bool neg = false; // d < 0
    uint32_t m = 0;   // floor((2^32 - 1) / dh), dh = |d| normalised to 16 bits
    int shift = 0;    // bit length of |d| + 16

    static int bitLength(uint64_t v) {
        return (v >> 32) ? 64 - __builtin_clz((uint32_t)(v >> 32)) : 32 - __builtin_clz((uint32_t)v);
    }

    void set(int64_t divisor) {
        neg = divisor < 0;
        ud = neg ? (uint64_t)0 - (uint64_t)divisor : (uint64_t)divisor;
        int len = bitLength(ud);
        uint32_t dh = (len > 16) ? (uint32_t)(ud >> (len - 16)) : (uint32_t)(ud << (16 - len));
        m = ExactDiv::recip16(dh);
        shift = len + 16;
    }

    static uint64_t slowDiv(uint64_t n, uint64_t d) { return udiv64Slow(n, d); }

    __attribute__((noinline)) int64_t div(int64_t n) const {
        bool nneg = n < 0;
        uint64_t un = nneg ? (uint64_t)0 - (uint64_t)n : (uint64_t)n;
        uint64_t q;
        if ((un >> 47) || (ud >> 47)) {
            q = slowDiv(un, ud);
        }
        else {
            // un < 2^47 and m < 2^17: the product fits 64 bits
            uint64_t p = un * m;
            q = (shift < 64) ? (p >> shift) : 0;
            if ((q >> 31) != 0) {
                q = slowDiv(un, ud);
            }
            else {
                // q * ud < 2^31 * 2^47: no overflow. Correct the estimate, both ways
                int64_t r = (int64_t)(un - q * ud);
                int steps = 0;
                while (r < 0 && steps < 8) { q--; r += (int64_t)ud; steps++; }
                while (r >= (int64_t)ud && steps < 8) { q++; r -= (int64_t)ud; steps++; }
                if (steps == 8) q = slowDiv(un, ud);
            }
        }
        return (nneg != neg) ? -(int64_t)q : (int64_t)q;
    }
};
