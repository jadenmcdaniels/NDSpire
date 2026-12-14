/* divsqrt: the DIV/SQRT unit (src/noods/core/io/div_sqrt.cpp) against the NooDS code that computes on every operand
 * write, kept below as the reference (RefDivSqrt: the WI-2 divide() and squareRoot() unchanged). Written for M2's
 * "compute on the first result read" (measured under 1%, reverted: DEVNOTES "M2 free wins" item 4); it stays as the
 * oracle for any later change to the unit (DraStic's io9.c version at M6). Random sequences of register writes (all masks, all modes, operands biased
 * to the edge cases: 0, -1, INT32_MIN, INT64_MIN, powers of two) with every register read after each write, and
 * read-free runs of writes followed by reads; every value read must be equal, including DIVCNT's division-by-zero
 * bit and the 64-bit modes. A state save/load round trip in the middle of a sequence must keep them equal too. */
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

// The reference: computes on every write (NooDS io/div_sqrt.cpp before M2)
struct RefDivSqrt {
    uint16_t divCnt = 0;
    int64_t divNumer = 0, divDenom = 0, divResult = 0, divRemResult = 0;
    uint16_t sqrtCnt = 0;
    uint32_t sqrtResult = 0;
    uint64_t sqrtParam = 0;

    void divide() {
        divDenom ? (divCnt &= ~BIT(14)) : (divCnt |= BIT(14));
        switch (divCnt & 0x3) {
        case 0:
            if ((int32_t)divNumer == INT32_MIN && (int32_t)divDenom == -1) {
                divResult = (int32_t)divNumer ^ (0xFFFFFFFFULL << 32);
                divRemResult = 0;
            }
            else if ((int32_t)divDenom != 0) {
                divResult = (int32_t)divNumer / (int32_t)divDenom;
                divRemResult = (int32_t)divNumer % (int32_t)divDenom;
            }
            else {
                divResult = (((int32_t)divNumer < 0) ? 1 : -1) ^ (0xFFFFFFFFULL << 32);
                divRemResult = (int32_t)divNumer;
            }
            break;
        case 1: case 3:
            if (divNumer == INT64_MIN && (int32_t)divDenom == -1) {
                divResult = divNumer;
                divRemResult = 0;
            }
            else if ((int32_t)divDenom != 0) {
                divResult = divNumer / (int32_t)divDenom;
                divRemResult = divNumer % (int32_t)divDenom;
            }
            else {
                divResult = (divNumer < 0) ? 1 : -1;
                divRemResult = divNumer;
            }
            break;
        case 2:
            if (divNumer == INT64_MIN && divDenom == -1) {
                divResult = divNumer;
                divRemResult = 0;
            }
            else if (divDenom != 0) {
                divResult = divNumer / divDenom;
                divRemResult = divNumer % divDenom;
            }
            else {
                divResult = (divNumer < 0) ? 1 : -1;
                divRemResult = divNumer;
            }
            break;
        }
    }
    void squareRoot() { sqrtResult = (sqrtCnt & 1) ? isqrt64(sqrtParam) : isqrt64((uint32_t)sqrtParam); }

    void writeDivCnt(uint16_t mask, uint16_t value) { mask &= 3; divCnt = (divCnt & ~mask) | (value & mask); divide(); }
    void writeDivNumerL(uint32_t mask, uint32_t value) { divNumer = (divNumer & ~((uint64_t)mask)) | (value & mask); divide(); }
    void writeDivNumerH(uint32_t mask, uint32_t value) { divNumer = (divNumer & ~((uint64_t)mask << 32)) | ((uint64_t)(value & mask) << 32); divide(); }
    void writeDivDenomL(uint32_t mask, uint32_t value) { divDenom = (divDenom & ~((uint64_t)mask)) | (value & mask); divide(); }
    void writeDivDenomH(uint32_t mask, uint32_t value) { divDenom = (divDenom & ~((uint64_t)mask << 32)) | ((uint64_t)(value & mask) << 32); divide(); }
    void writeSqrtCnt(uint16_t mask, uint16_t value) { mask &= 1; sqrtCnt = (sqrtCnt & ~mask) | (value & mask); squareRoot(); }
    void writeSqrtParamL(uint32_t mask, uint32_t value) { sqrtParam = (sqrtParam & ~((uint64_t)mask)) | (value & mask); squareRoot(); }
    void writeSqrtParamH(uint32_t mask, uint32_t value) { sqrtParam = (sqrtParam & ~((uint64_t)mask << 32)) | ((uint64_t)(value & mask) << 32); squareRoot(); }
};

uint64_t rng = 0x2545F4914F6CDD1Dull;
uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 16); }
uint32_t value() {
    switch (rnd() % 8) {
    case 0: return 0;
    case 1: return 0xFFFFFFFFu;
    case 2: return 0x80000000u;
    case 3: return 1u << (rnd() & 31);
    case 4: return rnd() & 0xFF;
    case 5: return 0x7FFFFFFFu;
    default: return rnd();
    }
}
uint32_t maskv() { static const uint32_t m[] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFF, 0xFFFF0000u, 0xFF, 0xFF00 }; return m[rnd() % 7]; }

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
