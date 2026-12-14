/* Thumb -> ARM re-encoder. Port of SeedlessDS-Core cpu/arm.c:485-800 (arm_thumb_to_arm), rewritten with named
 * fields and one decode step per Thumb format; the output words are identical to the original for all 65,536
 * halfwords (checked once with a differential run, see DEVNOTES.md WI-6). Conventions: thumb2arm.h. */
#include "thumb2arm.h"

#define ARM_AL 0xE0000000u

static inline uint32_t bits(uint32_t v, int lo, int n) { return (v >> lo) & ((1u << n) - 1u); }

int thumb_class(uint32_t hw)
{
    hw &= 0xFFFFu;
    uint32_t hi = hw >> 8;
    if (hi == 0xDF) return THUMB_SWI;
    if (hi == 0xBE) return THUMB_BKPT;
    if (hi == 0xDE || hi == 0xBF) return THUMB_UNDEF;   /* 0xBFxx: undefined before ARMv6T2 (IT/hints); NooDS unkThumb */
    if (hi >= 0xB1 && hi <= 0xB3) return THUMB_UNDEF;
    if (hi >= 0xB6 && hi <= 0xBB) return THUMB_UNDEF;
    if (hw >= 0xF000) return hw < 0xF800 ? THUMB_BL_PREFIX : THUMB_BL_SUFFIX;
    if (hw >= 0xE800) return (hw & 1) ? THUMB_UNDEF : THUMB_BLX_SUFFIX;   /* BLX suffix needs bit 0 = 0 */
    return THUMB_NORMAL;
}

uint32_t thumb_to_arm(uint32_t hw, uint32_t *pc_aligned)
{
    hw &= 0xFFFFu;
    if (pc_aligned) *pc_aligned = 0;
    { int c = thumb_class(hw);
      if (c == THUMB_BKPT || c == THUMB_UNDEF)      /* deviation from SeedlessDS: it re-encoded these as PUSH/POP or */
          return T2A_UDF_BASE | (hw & 0xFFFu) << 8 | hw >> 12;    /* a branch; a permanently undefined word is safe */
    }
    uint32_t rd3 = bits(hw, 0, 3), rs3 = bits(hw, 3, 3), rn3 = bits(hw, 6, 3), rd8 = bits(hw, 8, 3);
    uint32_t imm8 = hw & 0xFF;

    switch (hw >> 13) {
    case 0:                                         /* 000: shift by immediate, add/sub 3-bit */
        if (bits(hw, 11, 2) == 3) {                 /* ADDS/SUBS Rd,Rs,Rn|#imm3 */
            uint32_t op = (hw & 0x200) ? 0x400000u : 0x800000u;           /* SUB : ADD */
            return (hw & 0x400 ? 0xE2100000u : 0xE0100000u) | op | rd3 << 12 | rs3 << 16 | rn3;
        }
        /* MOVS Rd,Rs,<lsl|lsr|asr> #imm5 */
        return 0xE1B00000u | bits(hw, 11, 2) << 5 | bits(hw, 6, 5) << 7 | rd3 << 12 | rs3;

    case 1: {                                       /* 001: MOV/CMP/ADD/SUB Rd,#imm8 */
        uint32_t op = bits(hw, 11, 2);
        if (op == 0) return 0xE3B00000u | rd8 << 12 | imm8;               /* MOVS */
        static const uint32_t opcode[4] = { 13u, 10u, 4u, 2u };           /* -, CMP, ADD, SUB */
        /* deviation from SeedlessDS: CMP gets Rd = 0 (SBZ); qemu-arm -cpu arm926 rejects CMP with Rd != 0 as
         * undefined, and the ARMv5 ARM calls the non-zero form UNPREDICTABLE, so the JIT must not emit it */
        return 0xE2100000u | opcode[op] << 21 | rd8 << 16 | (op == 1 ? 0u : rd8 << 12) | imm8;
    }

    case 2:
        switch (bits(hw, 10, 3)) {
        case 0: {                                   /* 010000: ALU operations */
            uint32_t op = bits(hw, 6, 4);
            uint32_t rd = rd3, rs = rs3;
            switch (op) {
            case 2: case 3: case 4: case 7: {       /* LSL LSR ASR ROR by register: MOVS Rd,Rd,<sh> Rs */
                static const uint32_t type[8] = { 0, 0, 0, 1, 2, 0, 0, 3 };
                return 0xE1B00010u | type[op] << 5 | rd << 12 | rd | rs << 8;
            }
            case 8: case 10: case 11:               /* TST CMP CMN Rd,Rs */
                return 0xE0100000u | (op == 8 ? 8u : op) << 21 | rd << 16 | rs;
            case 9:  return 0xE2700000u | rs << 16 | rd << 12;            /* NEG: RSBS Rd,Rs,#0 */
            case 13: return 0xE0100090u | rd << 16 | rs | rd << 8;        /* MUL: MULS Rd,Rs,Rd (deviation: SDS Rm=Rd) */
            case 15: return 0xE1F00000u | rd << 12 | rs;                 /* MVN: MVNS Rd,Rs */
            default: {                              /* AND EOR ADC SBC ORR BIC: <op>S Rd,Rd,Rs */
                static const uint32_t opc[16] = { 0, 1, 0, 0, 0, 5, 6, 0, 0, 0, 0, 0, 12, 0, 14, 0 };
                return 0xE0100000u | opc[op] << 21 | rd << 16 | rd << 12 | rs;
            }
            }
        }
        case 1: {                                   /* 010001: hi-register ops, BX/BLX */
            uint32_t rd = rd3 | bits(hw, 7, 1) << 3, rm = bits(hw, 3, 4);
            switch (bits(hw, 8, 2)) {
            case 0:  return 0xE0800000u | rd << 16 | rd << 12 | rm;      /* ADD Rd,Rm (no flags) */
            case 1:  return 0xE1500000u | rd << 16 | rm;                 /* CMP Rd,Rm */
            case 2:  return 0xE1A00000u | rd << 12 | rm;                 /* MOV Rd,Rm (no flags) */
            default: return 0xE12FFF10u | (hw & 0x80 ? 0x20u : 0u) | rm; /* BX / BLX Rm */
            }
        }
        case 2: case 3:                             /* 01001: LDR Rd,[PC,#imm8*4] */
            if (pc_aligned) *pc_aligned = 1;
            return 0xE59F0000u | rd8 << 12 | imm8 << 2;
        default: {                                  /* 0101: load/store register offset */
            if (hw & 0x200) {                       /* STRH LDSB LDRH LDSH */
                static const uint32_t sh[4] = { 1, 2, 1, 3 };
                uint32_t sel = bits(hw, 10, 2);
                return 0xE1800090u | sh[sel] << 5 | (sel != 0) << 20 | rn3 | rd3 << 12 | rs3 << 16;
            }                                       /* STR STRB LDR LDRB */
            return 0xE7800000u | bits(hw, 11, 1) << 20 | bits(hw, 10, 1) << 22 | rn3 | rd3 << 12 | rs3 << 16;
        }
        }

    case 3: {                                       /* 011: LDR/STR/LDRB/STRB imm5 */
        uint32_t byte = bits(hw, 12, 1), imm5 = bits(hw, 6, 5);
        return 0xE5800000u | bits(hw, 11, 1) << 20 | byte << 22 | (byte ? imm5 : imm5 << 2) | rd3 << 12 | rs3 << 16;
    }

    case 4:
        if (hw & 0x1000)                            /* 1001: LDR/STR Rd,[SP,#imm8*4] */
            return 0xE58D0000u | bits(hw, 11, 1) << 20 | rd8 << 12 | imm8 << 2;
        {                                           /* 1000: LDRH/STRH imm5*2 */
            uint32_t off = bits(hw, 6, 5) << 1;
            return 0xE1C000B0u | bits(hw, 11, 1) << 20 | (off >> 4) << 8 | (off & 0xF) | rd3 << 12 | rs3 << 16;
        }

    case 5:
        if (hw & 0x1000) {                          /* 1011: misc */
            if ((hw & 0xF00) == 0)                  /* ADD/SUB SP,#imm7*4 */
                return (hw & 0x80 ? 0xE24DDF00u : 0xE28DDF00u) | (hw & 0x7F);
            if (hw & 0x800)                         /* POP {rlist[,PC]} = LDMIA sp!, */
                return 0xE8BD0000u | imm8 | (hw & 0x100) << 7;
            return 0xE92D0000u | imm8 | (hw & 0x100) << 6;                /* PUSH {rlist[,LR]} = STMDB sp!, */
        }                                           /* 1010: ADD Rd,SP|PC,#imm8*4 */
        if (hw & 0x800) return 0xE28D0F00u | rd8 << 12 | imm8;
        if (pc_aligned) *pc_aligned = 1;
        return 0xE28F0F00u | rd8 << 12 | imm8;

    case 6:
        if (hw & 0x1000) {                          /* 1101: Bcond / SWI */
            uint32_t cond = bits(hw, 8, 4);
            if (cond != 0xF) return cond << 28 | 0x0A000000u | ((uint32_t) (int32_t) (int8_t) imm8 & 0xFFFFFFu);
            return 0xEF000000u | imm8 << 16;
        }                                           /* 1100: STMIA/LDMIA Rn!,{rlist} */
        /* deviation from SeedlessDS: LDMIA with the base in the list gets W = 0. Thumb LDMIA never writes the base
         * back over a loaded base (NooDS ldmiaT, melonDS T_LDMIA); ARMv5 ARM LDM with W = 1 would (melonDS A_LDM) */
        if ((hw & 0x800) && (imm8 >> rd8 & 1)) return 0xE8900000u | rd8 << 16 | imm8;
        return 0xE8A00000u | bits(hw, 11, 1) << 20 | rd8 << 16 | imm8;

    default:                                        /* 111: B, BL/BLX halves */
        if (hw & 0x1800) return T2A_MARKER_BASE | hw << 5;
        return 0xEA000000u | ((uint32_t) ((int32_t) (hw << 21) >> 21) & 0xFFFFFFu);
    }
}
