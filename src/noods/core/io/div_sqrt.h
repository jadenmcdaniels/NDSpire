/*
    Copyright 2019-2026 Hydr8gon

    This file is part of NooDS.

    NooDS is free software: you can redistribute it and/or modify it
    under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    NooDS is distributed in the hope that it will be useful, but
    WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
    General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with NooDS. If not, see <https://www.gnu.org/licenses/>.
*/

#pragma once

#include <cstdint>
#include <cstdio>

class Core;

class DivSqrt {
public:
    DivSqrt(Core *core): core(core) {}
    void saveState(FILE *file);
    void loadState(FILE *file);

    // gx1: the results (and DIVCNT's division-by-zero bit) are computed at the first read after an operand or mode
    // write (divDirty / sqrtDirty), and before a state save: every write recomputed them from the operands alone, so
    // the value read is the same as when each write computed it
    // cpu4: DIVCNT's read needs only its division-by-zero bit, which divide() takes from the 64-bit denominator alone
    // (and it changes no other bit of DIVCNT): the read computes that bit and leaves the division due. Platinum's
    // thread switches write the operands back and read DIVCNT 378 times a frame without reading a result.
    uint16_t readDivCnt() { return divDirty ? (uint16_t)((divCnt & ~(1U << 14)) | (divDenom ? 0 : (1U << 14))) : divCnt; }
    uint32_t readDivNumerL() { return divNumer; }
    uint32_t readDivNumerH() { return divNumer >> 32; }
    uint32_t readDivDenomL() { return divDenom; }
    uint32_t readDivDenomH() { return divDenom >> 32; }
    uint32_t readDivResultL() { if (divDirty) divide(); return divResult; }
    uint32_t readDivResultH() { if (divDirty) divide(); return divResult >> 32; }
    uint32_t readDivRemResultL() { if (divDirty) divide(); return divRemResult; }
    uint32_t readDivRemResultH() { if (divDirty) divide(); return divRemResult >> 32; }
    uint16_t readSqrtCnt() { return sqrtCnt; }
    uint32_t readSqrtResult() { if (sqrtDirty) squareRoot(); return sqrtResult; }
    uint32_t readSqrtParamL() { return sqrtParam; }
    uint32_t readSqrtParamH() { return sqrtParam >> 32; }
    uint32_t testDivideCalls() { return divideCalls; } // cpu4 (tests/suites/divsqrt)

    // cpu4: the writes in the header (they only keep the operand or the mode and mark the result due): a caller's
    // copy is a few instructions on its own line instead of a call into another cold one (Platinum's thread
    // switches write the eight registers 376 times a frame through the JIT's register functions)
    void writeDivCnt(uint16_t mask, uint16_t value) { mask &= 0x0003; divCnt = (divCnt & ~mask) | (value & mask); divDirty = true; }
    void writeDivNumerL(uint32_t mask, uint32_t value) { divNumer = (divNumer & ~((uint64_t)mask)) | (value & mask); divDirty = true; }
    void writeDivNumerH(uint32_t mask, uint32_t value) { divNumer = (divNumer & ~((uint64_t)mask << 32)) | ((uint64_t)(value & mask) << 32); divDirty = true; }
    void writeDivDenomL(uint32_t mask, uint32_t value) { divDenom = (divDenom & ~((uint64_t)mask)) | (value & mask); divDirty = true; }
    void writeDivDenomH(uint32_t mask, uint32_t value) { divDenom = (divDenom & ~((uint64_t)mask << 32)) | ((uint64_t)(value & mask) << 32); divDirty = true; }
    void writeSqrtCnt(uint16_t mask, uint16_t value) { mask &= 0x0001; sqrtCnt = (sqrtCnt & ~mask) | (value & mask); sqrtDirty = true; }
    void writeSqrtParamL(uint32_t mask, uint32_t value) { sqrtParam = (sqrtParam & ~((uint64_t)mask)) | (value & mask); sqrtDirty = true; }
    void writeSqrtParamH(uint32_t mask, uint32_t value) { sqrtParam = (sqrtParam & ~((uint64_t)mask << 32)) | ((uint64_t)(value & mask) << 32); sqrtDirty = true; }

    // cpu4: the operands as memory, for the JIT's LDM / STM runs over them (jit.c jit_ioblk): DIV_NUMER and DIV_DENOM
    // are four consecutive little-endian words from 0x4000290, SQRT_PARAM two from 0x40002B8; a whole-word store is
    // what the write functions above do with mask 0xFFFFFFFF, plus the due flag (one byte, set to 1). NULL when the
    // run is not wholly inside one of them or the fields do not lie as the registers do.
    uint8_t *jitOperands(uint32_t address, uint32_t words, uint8_t **due) {
        if ((const char *)&divDenom != (const char *)&divNumer + 8 || sizeof(bool) != 1) return nullptr;
        if (address >= 0x4000290 && address + 4 * words <= 0x40002A0 && !(address & 3)) { *due = (uint8_t *)&divDirty; return (uint8_t *)&divNumer + (address - 0x4000290); }
        if (address >= 0x40002B8 && address + 4 * words <= 0x40002C0 && !(address & 3)) { *due = (uint8_t *)&sqrtDirty; return (uint8_t *)&sqrtParam + (address - 0x40002B8); }
        return nullptr;
    }

private:
    Core *core;

    uint16_t divCnt = 0;
    int64_t divNumer = 0;
    int64_t divDenom = 0;
    int64_t divResult = 0;
    int64_t divRemResult = 0;

    uint16_t sqrtCnt = 0;
    uint32_t sqrtResult = 0;
    uint64_t sqrtParam = 0;
    bool divDirty = false, sqrtDirty = false; // gx1: a result is due (not in the state file)
    uint32_t divideCalls = 0;                 // cpu4 (tests): divisions computed (not in the state file)

    void divide();
    void squareRoot();
};
