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

#include <cmath>
#include "../core.h"

void DivSqrt::saveState(FILE *file) {
    // gx1: due results first (the file holds them as every operand write left them)
    if (divDirty) divide();
    if (sqrtDirty) squareRoot();

    // Write state data to the file
    fwrite(&divCnt, sizeof(divCnt), 1, file);
    fwrite(&divNumer, sizeof(divNumer), 1, file);
    fwrite(&divDenom, sizeof(divDenom), 1, file);
    fwrite(&divResult, sizeof(divResult), 1, file);
    fwrite(&divRemResult, sizeof(divRemResult), 1, file);
    fwrite(&sqrtCnt, sizeof(sqrtCnt), 1, file);
    fwrite(&sqrtResult, sizeof(sqrtResult), 1, file);
    fwrite(&sqrtParam, sizeof(sqrtParam), 1, file);
}

void DivSqrt::loadState(FILE *file) {
    // Read state data from the file
    fread(&divCnt, sizeof(divCnt), 1, file);
    fread(&divNumer, sizeof(divNumer), 1, file);
    fread(&divDenom, sizeof(divDenom), 1, file);
    fread(&divResult, sizeof(divResult), 1, file);
    fread(&divRemResult, sizeof(divRemResult), 1, file);
    fread(&sqrtCnt, sizeof(sqrtCnt), 1, file);
    fread(&sqrtResult, sizeof(sqrtResult), 1, file);
    fread(&sqrtParam, sizeof(sqrtParam), 1, file);
    divDirty = sqrtDirty = false; // the file holds the results
}

void DivSqrt::divide() {
    divDirty = false;
    divideCalls++;

    // Set the division by zero bit based on the full 64-bit denominator, even in 32-bit mode
    divDenom ? (divCnt &= ~BIT(14)) : (divCnt |= BIT(14));

    // Calculate the division result and remainder
    switch (divCnt & 0x3) { // Division mode
    case 0: // 32-bit / 32-bit
        if ((int32_t)divNumer == INT32_MIN && (int32_t)divDenom == -1) { // Overflow
            divResult = (int32_t)divNumer ^ (0xFFFFFFFFULL << 32);
            divRemResult = 0;
        }
        else if ((int32_t)divDenom != 0) {
            divResult = (int32_t)divNumer / (int32_t)divDenom;
            divRemResult = (int32_t)divNumer % (int32_t)divDenom;
        }
        else { // Division by 0
            divResult = (((int32_t)divNumer < 0) ? 1 : -1) ^ (0xFFFFFFFFULL << 32);
            divRemResult = (int32_t)divNumer;
        }
        break;

    case 1: case 3: // 64-bit / 32-bit
        if (divNumer == (int32_t)divNumer && (int32_t)divDenom != 0 && !((int32_t)divNumer == INT32_MIN && (int32_t)divDenom == -1)) {
            // gx1: a numerator that fits in 32 bits: the 32-bit quotient and remainder are the 64-bit ones (both round
            // toward zero; INT32_MIN / -1, whose quotient does not fit, takes the 64-bit division below)
            divResult = (int32_t)divNumer / (int32_t)divDenom;
            divRemResult = (int32_t)divNumer % (int32_t)divDenom;
        }
        else if (divNumer == INT64_MIN && (int32_t)divDenom == -1) { // Overflow
            divResult = divNumer;
            divRemResult = 0;
        }
        else if ((int32_t)divDenom != 0) {
            divResult = divNumer / (int32_t)divDenom;
            divRemResult = divNumer % (int32_t)divDenom;
        }
        else { // Division by 0
            divResult = (divNumer < 0) ? 1 : -1;
            divRemResult = divNumer;
        }
        break;

    case 2: // 64-bit / 64-bit
        if (divNumer == (int32_t)divNumer && divDenom == (int32_t)divDenom && divDenom != 0 &&
            !((int32_t)divNumer == INT32_MIN && (int32_t)divDenom == -1)) {
            // gx1: both operands fit in 32 bits (as in case 1)
            divResult = (int32_t)divNumer / (int32_t)divDenom;
            divRemResult = (int32_t)divNumer % (int32_t)divDenom;
        }
        else if (divNumer == INT64_MIN && divDenom == -1) { // Overflow
            divResult = divNumer;
            divRemResult = 0;
        }
        else if (divDenom != 0) {
            divResult = divNumer / divDenom;
            divRemResult = divNumer % divDenom;
        }
        else { // Division by 0
            divResult = (divNumer < 0) ? 1 : -1;
            divRemResult = divNumer;
        }
        break;
    }
}

// Integer square root, rounded down: the same result as the original's sqrt()/sqrtl() truncated to an integer
// (both are exact for these ranges), without double or long double (no FPU, and the core must not call libm)
static uint32_t isqrt64(uint64_t n) {
    // gx1: from the highest power of 4 <= n (the original shifted down from 2^62 to it: the same steps after), and in
    // 32-bit arithmetic for n < 2^32 (every value of the loop is then below 2^32)
    if (n < ((uint64_t)1 << 32)) {
        uint32_t m = (uint32_t)n, res = 0;
        if (m == 0) return 0;
        uint32_t bit = 1u << ((31 - __builtin_clz(m)) & ~1);
        while (bit) {
            if (m >= res + bit) { m -= res + bit; res = (res >> 1) + bit; }
            else res >>= 1;
            bit >>= 2;
        }
        return res;
    }
    uint64_t res = 0, bit = (uint64_t)1 << ((63 - __builtin_clzll(n)) & ~1);
    while (bit) {
        if (n >= res + bit) { n -= res + bit; res = (res >> 1) + bit; }
        else res >>= 1;
        bit >>= 2;
    }
    return (uint32_t)res;
}

void DivSqrt::squareRoot() {
    sqrtDirty = false;

    // Calculate the square root result
    switch (sqrtCnt & 0x1) { // Square root mode
    case 0: // 32-bit
        sqrtResult = isqrt64((uint32_t)sqrtParam);
        break;

    case 1: // 64-bit
        sqrtResult = isqrt64(sqrtParam);
        break;
    }
}
