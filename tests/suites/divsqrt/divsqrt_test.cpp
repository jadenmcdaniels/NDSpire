/* Reference oracle written from GBATEK ("DS Maths"). */
/* divsqrt: the DIV/SQRT unit (src/noods/core/io/div_sqrt.cpp) against an independent GBATEK reference model
 * (RefDivSqrt) that recomputes on every control/operand write. Random sequences of register writes (all masks, all
 * modes, operands biased to the edge cases: 0, -1, INT32_MIN, INT64_MIN, powers of two) with every register read
 * after each write, and read-free runs of writes followed by reads; every value read must be equal, including
 * DIVCNT's division-by-zero bit and the 64-bit modes. A state save/load round trip in the middle of a sequence must
 * keep them equal too. */
extern "C" {
#include "check.h"
}
#include <cstdint>
#include <cstdio>
#include "div_sqrt.h"

// The NooDS objects are linked whole (div_sqrt.o pulls in the core's inline memory paths): the frontend half of
// fe_api.h as stubs, never called
extern "C" int fe_vblank(const void *) { return 1; }
extern "C" int32_t rom_read(uint32_t, void *, uint32_t) { return -1; }
extern "C" uint32_t rom_size(void) { return 0; }

#ifdef __arm__
#define SCALE 20
#else
#define SCALE 1
#endif

namespace {
#define BIT(i) (1U << (i))
static uint32_t isqrt64(uint64_t n) {
    uint64_t res = 0, bit = (uint64_t)1 << 62;
    while (bit > n) bit >>= 2;
    while (bit) {
        if (n >= res + bit) { n -= res + bit; res = (res >> 1) + bit; }
        else res >>= 1;
        bit >>= 2;
    }
    return (uint32_t)res;
}

struct RefDivSqrt {
    uint16_t divCnt = 0;
    int64_t divNumer = 0;
    int64_t divDenom = 0;
    int64_t divResult = 0;
    int64_t divRemResult = 0;

    uint16_t sqrtCnt = 0;
    uint32_t sqrtResult = 0;
    uint64_t sqrtParam = 0;

    void divide() {
        // GBATEK: DIVCNT bit 14 checks the full 64-bit denominator even in 32-bit modes.
        if (divDenom == 0)
            divCnt |= BIT(14);
        else
            divCnt &= (uint16_t)~BIT(14);

        switch (divCnt & 3) {
        case 0: { // 32-bit / 32-bit
            int32_t n = (int32_t)divNumer;
            int32_t d = (int32_t)divDenom;
            if (d == 0) {
                divResult = (n < 0) ? (int64_t)0xFFFFFFFF00000001ULL
                                    : (int64_t)0x00000000FFFFFFFFULL;
                divRemResult = (int64_t)n;
            } else if (n == INT32_MIN && d == -1) {
                divResult = (int64_t)0x0000000080000000ULL;
                divRemResult = 0;
            } else {
                divResult = (int64_t)(n / d);
                divRemResult = (int64_t)(n % d);
            }
            break;
        }
        case 1:
        case 3: { // 64-bit / 32-bit (mode 3 behaves as mode 1)
            int64_t n = divNumer;
            int32_t d = (int32_t)divDenom;
            if (d == 0) {
                divResult = (n < 0) ? 1 : -1;
                divRemResult = n;
            } else if (n == INT64_MIN && d == -1) {
                divResult = INT64_MIN;
                divRemResult = 0;
            } else {
                divResult = n / d;
                divRemResult = n % d;
            }
            break;
        }
        case 2: { // 64-bit / 64-bit
            int64_t n = divNumer;
            int64_t d = divDenom;
            if (d == 0) {
                divResult = (n < 0) ? 1 : -1;
                divRemResult = n;
            } else if (n == INT64_MIN && d == -1) {
                divResult = INT64_MIN;
                divRemResult = 0;
            } else {
                divResult = n / d;
                divRemResult = n % d;
            }
            break;
        }
        }
    }

    void squareRoot() {
        uint64_t param = (sqrtCnt & 1) ? sqrtParam : (uint64_t)(uint32_t)sqrtParam;
        sqrtResult = isqrt64(param);
    }

    void writeDivCnt(uint16_t mask, uint16_t value) {
        mask &= 0x0003u;
        divCnt = (uint16_t)((divCnt & ~mask) | (value & mask));
        divide();
    }

    void writeDivNumerL(uint32_t mask, uint32_t value) {
        uint64_t m = (uint64_t)mask;
        divNumer = (int64_t)(((uint64_t)divNumer & ~m) | (uint64_t)(value & mask));
        divide();
    }

    void writeDivNumerH(uint32_t mask, uint32_t value) {
        uint64_t m = (uint64_t)mask << 32;
        divNumer = (int64_t)(((uint64_t)divNumer & ~m) | ((uint64_t)(value & mask) << 32));
        divide();
    }

    void writeDivDenomL(uint32_t mask, uint32_t value) {
        uint64_t m = (uint64_t)mask;
        divDenom = (int64_t)(((uint64_t)divDenom & ~m) | (uint64_t)(value & mask));
        divide();
    }

    void writeDivDenomH(uint32_t mask, uint32_t value) {
        uint64_t m = (uint64_t)mask << 32;
        divDenom = (int64_t)(((uint64_t)divDenom & ~m) | ((uint64_t)(value & mask) << 32));
        divide();
    }

    void writeSqrtCnt(uint16_t mask, uint16_t value) {
        mask &= 0x0001u;
        sqrtCnt = (uint16_t)((sqrtCnt & ~mask) | (value & mask));
        squareRoot();
    }

    void writeSqrtParamL(uint32_t mask, uint32_t value) {
        uint64_t m = (uint64_t)mask;
        sqrtParam = (sqrtParam & ~m) | (uint64_t)(value & mask);
        squareRoot();
    }

    void writeSqrtParamH(uint32_t mask, uint32_t value) {
        uint64_t m = (uint64_t)mask << 32;
        sqrtParam = (sqrtParam & ~m) | ((uint64_t)(value & mask) << 32);
        squareRoot();
    }
};

uint32_t rng = 0x2468ACE1u;

uint32_t rnd() {
    uint32_t x = rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return rng = x;
}

uint32_t maskv() {
    static const uint32_t masks[] = {
        0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
        0x0000FFFFu, 0xFFFF0000u,
        0x000000FFu, 0x0000FF00u, 0x00FF0000u, 0xFF000000u
    };
    return masks[rnd() % (sizeof(masks) / sizeof(masks[0]))];
}

uint32_t value() {
    static const uint32_t edges[] = {
        0u, 1u, 2u, 3u,
        0xFFFFFFFFu, 0xFFFFFFFEu,
        0x7FFFFFFFu, 0x80000000u, 0x80000001u,
        0x0000FFFFu, 0xFFFF0000u, 0x00010000u
    };
    uint32_t r = rnd();
    switch (r & 7u) {
    case 0: case 1: case 2:
        return edges[(r >> 3) % (sizeof(edges) / sizeof(edges[0]))];
    case 3:
        return 1u << ((r >> 3) & 31u);
    case 4:
        return (1u << ((r >> 3) & 31u)) - 1u;
    default:
        return rnd();
    }
}

int compare(DivSqrt &d, RefDivSqrt &r) {
    int bad = 0;
    bad += d.readDivCnt() != r.divCnt;
    bad += d.readDivNumerL() != (uint32_t)r.divNumer;
    bad += d.readDivNumerH() != (uint32_t)((uint64_t)r.divNumer >> 32);
    bad += d.readDivDenomL() != (uint32_t)r.divDenom;
    bad += d.readDivDenomH() != (uint32_t)((uint64_t)r.divDenom >> 32);
    bad += d.readDivResultL() != (uint32_t)r.divResult;
    bad += d.readDivResultH() != (uint32_t)((uint64_t)r.divResult >> 32);
    bad += d.readDivRemResultL() != (uint32_t)r.divRemResult;
    bad += d.readDivRemResultH() != (uint32_t)((uint64_t)r.divRemResult >> 32);
    bad += d.readSqrtCnt() != r.sqrtCnt;
    bad += d.readSqrtResult() != r.sqrtResult;
    bad += d.readSqrtParamL() != (uint32_t)r.sqrtParam;
    bad += d.readSqrtParamH() != (uint32_t)(r.sqrtParam >> 32);
    return bad;
}

void write(DivSqrt &d, RefDivSqrt &r) {
    uint32_t m = maskv(), v = value();
    switch (rnd() % 8) {
    case 0: d.writeDivCnt((uint16_t)m, (uint16_t)v); r.writeDivCnt((uint16_t)m, (uint16_t)v); break;
    case 1: d.writeDivNumerL(m, v); r.writeDivNumerL(m, v); break;
    case 2: d.writeDivNumerH(m, v); r.writeDivNumerH(m, v); break;
    case 3: d.writeDivDenomL(m, v); r.writeDivDenomL(m, v); break;
    case 4: d.writeDivDenomH(m, v); r.writeDivDenomH(m, v); break;
    case 5: d.writeSqrtCnt((uint16_t)m, (uint16_t)v); r.writeSqrtCnt((uint16_t)m, (uint16_t)v); break;
    case 6: d.writeSqrtParamL(m, v); r.writeSqrtParamL(m, v); break;
    case 7: d.writeSqrtParamH(m, v); r.writeSqrtParamH(m, v); break;
    }
}
}

extern "C" void suite_run(void)
{
    int bad = 0;
    long reads = 0;
    // Directed corner cases across all modes (GBATEK: div-by-zero with/without upper 32 bits of denom,
    // INT32_MIN/-1, INT64_MIN/-1, 32-bit and 64-bit sqrt boundaries)
    {
        DivSqrt d(nullptr);
        RefDivSqrt r;
        auto set_div = [&](uint16_t mode, int64_t num, int64_t den) {
            d.writeDivCnt(0xFFFFu, mode);           r.writeDivCnt(0xFFFFu, mode);
            d.writeDivNumerL(0xFFFFFFFFu, (uint32_t)num);
            r.writeDivNumerL(0xFFFFFFFFu, (uint32_t)num);
            d.writeDivNumerH(0xFFFFFFFFu, (uint32_t)((uint64_t)num >> 32));
            r.writeDivNumerH(0xFFFFFFFFu, (uint32_t)((uint64_t)num >> 32));
            d.writeDivDenomL(0xFFFFFFFFu, (uint32_t)den);
            r.writeDivDenomL(0xFFFFFFFFu, (uint32_t)den);
            d.writeDivDenomH(0xFFFFFFFFu, (uint32_t)((uint64_t)den >> 32));
            r.writeDivDenomH(0xFFFFFFFFu, (uint32_t)((uint64_t)den >> 32));
            bad += compare(d, r);
            reads += 13;
        };
        static const int64_t nums[] = {
            0, 1, -1, 7, -7,
            INT32_MAX, INT32_MIN,
            (int64_t)0x0000000100000000LL, (int64_t)0xFFFFFFFF00000000ULL,
            INT64_MAX, INT64_MIN
        };
        static const int64_t dens[] = {
            0, 1, -1, 3, -3,
            INT32_MAX, INT32_MIN,
            (int64_t)0x00000000FFFFFFFFULL,
            (int64_t)0x0000000100000000LL,
            INT64_MAX, INT64_MIN
        };
        for (uint16_t mode = 0; mode < 4; mode++)
            for (int64_t num : nums)
                for (int64_t den : dens)
                    set_div(mode, num, den);

        static const uint64_t sparams[] = {
            0ULL, 1ULL, 2ULL, 3ULL, 4ULL,
            0x00000000FFFFFFFFULL, 0x0000000100000000ULL,
            0xFFFFFFFE00000000ULL, 0xFFFFFFFE00000001ULL,
            0xFFFFFFFFFFFFFFFFULL
        };
        for (uint16_t mode = 0; mode < 2; mode++) {
            for (uint64_t p : sparams) {
                d.writeSqrtCnt(0xFFFFu, mode);              r.writeSqrtCnt(0xFFFFu, mode);
                d.writeSqrtParamL(0xFFFFFFFFu, (uint32_t)p);
                r.writeSqrtParamL(0xFFFFFFFFu, (uint32_t)p);
                d.writeSqrtParamH(0xFFFFFFFFu, (uint32_t)(p >> 32));
                r.writeSqrtParamH(0xFFFFFFFFu, (uint32_t)(p >> 32));
                bad += compare(d, r);
                reads += 13;
            }
        }
    }
    // Every register read after every write
    {
        DivSqrt d(nullptr);
        RefDivSqrt r;
        for (int i = 0; i < 400000 / SCALE; i++) { write(d, r); bad += compare(d, r); reads += 13; }
    }
    // Runs of 1-12 writes with no read in between (the lazy path), then one read of one register or all of them
    {
        DivSqrt d(nullptr);
        RefDivSqrt r;
        for (int i = 0; i < 200000 / SCALE; i++) {
            int n = 1 + rnd() % 12;
            for (int k = 0; k < n; k++) write(d, r);
            switch (rnd() % 4) {
            case 0: bad += d.readDivResultH() != (uint32_t)((uint64_t)r.divResult >> 32); break;
            case 1: bad += d.readDivCnt() != r.divCnt; break;
            case 2: bad += d.readSqrtResult() != r.sqrtResult; break;
            default: bad += compare(d, r); break;
            }
            reads++;
        }
        bad += compare(d, r);
    }
    // A state saved with results not yet computed, loaded into a fresh unit
    {
        DivSqrt d(nullptr), e(nullptr);
        RefDivSqrt r;
        FILE *f = fopen("build/tests/divsqrt_state.bin", "w+b");
        CHECK(f != nullptr);
        if (f) {
            for (int i = 0; i < 1000; i++) {
                for (int k = 0; k < 5; k++) write(d, r);
                rewind(f);
                d.saveState(f);
                rewind(f);
                e.loadState(f);
                bad += compare(e, r);
                bad += compare(d, r);
            }
            fclose(f);
        }
    }
    // cpu4: a DIVCNT read never divides (Platinum's thread switch: the operands written back, DIVCNT and the operands
    // read, no result read): its division-by-zero bit comes from the denominator alone. A result read after it divides
    // once; a state saved while the division is due holds the result and the bit.
    {
        DivSqrt d(nullptr), e(nullptr);
        RefDivSqrt r;
        int bad2 = 0;
        uint32_t divs = 0, once = 0;
        FILE *f = fopen("build/tests/divsqrt_state2.bin", "w+b");
        CHECK(f != nullptr);
        for (int i = 0; i < 40000 / SCALE; i++) {
            int n = 1 + rnd() % 6;
            for (int k = 0; k < n; k++) write(d, r);
            uint32_t c0 = d.testDivideCalls();
            for (int k = 0; k < 3; k++) bad2 += d.readDivCnt() != r.divCnt;
            bad2 += d.readDivNumerL() != (uint32_t)r.divNumer;
            bad2 += d.readDivDenomH() != (uint32_t)((uint64_t)r.divDenom >> 32);
            bad2 += d.readSqrtCnt() != r.sqrtCnt;
            divs += d.testDivideCalls() - c0;
            if (f && (i & 7) == 0) { rewind(f); d.saveState(f); rewind(f); e.loadState(f); bad2 += compare(e, r); }
            if (rnd() & 1) {
                c0 = d.testDivideCalls();
                bad2 += d.readDivResultL() != (uint32_t)r.divResult;
                bad2 += d.readDivCnt() != r.divCnt;
                bad2 += d.readDivRemResultH() != (uint32_t)((uint64_t)r.divRemResult >> 32);
                once += d.testDivideCalls() - c0 > 1;
            }
        }
        if (f) fclose(f);
        CHECK_EQ_U32(bad2, 0);
        CHECK_EQ_U32(divs, 0);
        CHECK_EQ_U32(once, 0);
    }
    CHECK_EQ_U32(bad, 0);
    CHECK(reads > 100000 / SCALE);
}
