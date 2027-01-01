/* Written for NDSpire (#115) from the ARM Architecture Reference Manual, ARM DDI 0100I. */
#include "thumb2arm.h"

#include <stddef.h>

#if !defined(__arm__) || defined(__thumb__) || defined(T2A_FORCE_C)
/*
 * The cases below follow the lines of figure A6-1 (A6.2). The ARM words are those of "Equivalent ARM syntax and encoding" on
 * the page of each instruction in A7.1. Each is written as the word with its variable fields 0, and then those fields.
 */

/* where an ARM word has its registers (A3.4.1, A5.1.1) */
enum { RN = 16, RD = 12, RS = 8, RM = 0 };

/* the low register (r0 to r7) in the three bits of hw from bit `from` on, moved to bit `to` */
static inline uint32_t low(uint32_t hw, int from, int to)
{
    return (hw >> from & 7) << to;
}

static inline uint32_t undefined(uint32_t hw)
{
    return T2A_UDF_BASE | (hw & 0xFFFu) << 8 | (hw >> 12 & 15u);
}

/* Cold ops of 0x4000..0x43FF (LSL, LSR, ASR, ROR, NEG, MUL): tail-called so thumb_to_arm stays a 0-push leaf. */
static __attribute__((noinline)) uint32_t thumb_to_arm_dp_rare(uint32_t hw)
{
    const uint32_t op = hw >> 6 & 15u;
    const uint32_t rd = hw & 7u, rm = hw >> 3 & 7u;

    if (op == 9u) return 0xE2700000u | rm << RN | rd << RD;     /* RSBS Rd, Rm, #0 */
    if (op == 13u) return 0xE0100090u | rd << 16 | rd << RS | rm;   /* MULS Rd, Rm, Rd */
    return 0xE1B00010u | rd << RD | rm << RS | (op == 7u ? 3u : op - 2u) << 5 | rd;
}

/* 0x4000 to 0x43FF: <op> Rd, Rm */
static inline uint32_t data_processing_register(uint32_t hw)
{
    /* A6.4.3 format 5: shifts (2,3,4,7), NEG (9) and MUL (13) do not match ARM's opcode numbering. */
    const uint32_t op = hw >> 6 & 15u;

    if (__builtin_expect((0x229Cu >> op) & 1u, 0))
        return thumb_to_arm_dp_rare(hw);
    /* AND(0) EOR(1) ADC(5) SBC(6) TST(8) CMP(10) CMN(11) ORR(12) BIC(14) MVN(15) */
    const uint32_t rd = hw & 7u, rm = hw >> 3 & 7u;
    uint32_t word = 0xE0100000u | op << 21 | rm;
    if (op != 15u) word |= rd << RN;                            /* all but MVN read Rn */
    if ((op & 12u) != 8u) word |= rd << RD;                     /* all but TST/CMP/CMN write Rd */
    return word;
}

/* 0x4400 to 0x47FF: the instructions that reach r8 to r15 */
static inline uint32_t special_data_processing(uint32_t hw)
{
    const uint32_t rm = hw >> 3 & 15u, rd = (hw & 7u) | (hw >> 4 & 8u);
    const uint32_t op = hw >> 8 & 3u;

    if (op == 2u) return 0xE1A00000u | rd << RD | rm;           /* MOV */
    if (op == 0u) {
        const uint32_t r = rd << RD;
        return 0xE0800000u | r | r << 4 | rm;                   /* ADD (shift+orr, avoids 32x32 MUL) */
    }
    if (op == 1u) return 0xE1500000u | rd << RN | rm;           /* CMP */
    return 0xE12FFF10u | (hw & 0x80u) >> 2 | rm;                /* BX; BLX with bit 7 set */
}

/* 0x5000 to 0x5FFF: <op> Rd, [Rn, Rm] */
static inline uint32_t load_store_register(uint32_t hw)
{
    static const uint32_t op_word[8] = {
        0xE7800000u, 0xE18000B0u, 0xE7C00000u, 0xE19000D0u,     /* STR STRH STRB LDRSB */
        0xE7900000u, 0xE19000B0u, 0xE7D00000u, 0xE19000F0u      /* LDR LDRH LDRB LDRSH */
    };

    return op_word[hw >> 9 & 7u] | low(hw, 3, RN) | low(hw, 0, RD) | low(hw, 6, RM);
}

/* 0xB000 to 0xBFFF, figure A6-2 */
static inline uint32_t miscellaneous(uint32_t hw)
{
    const uint32_t op = hw >> 8 & 15u;

    if (op == 0u) {                                             /* ADD/SUB SP, #imm7*4 */
        uint32_t w = 0xE28DDF00u | (hw & 0x7Fu);
        if (hw & 0x80u) w ^= 0x00C00000u;
        return w;
    }
    if ((op & 14u) == 4u) return 0xE92D0000u | (hw & 0x100u) << 6 | (hw & 0xFFu);        /* PUSH */
    if ((op & 14u) == 12u) return 0xE8BD0000u | (hw & 0x100u) << 7 | (hw & 0xFFu);       /* POP */
    return undefined(hw);
}

uint32_t thumb_to_arm(uint32_t hw, uint32_t *pc_aligned)
{
    const uint32_t line = hw >> 11 & 31u;

    if (pc_aligned) *pc_aligned = line == 0x09u || line == 0x14u;
    switch (line) {
    case 0x00: case 0x01: case 0x02:                            /* MOVS Rd, Rm, LSL/LSR/ASR #imm5 */
        return 0xE1B00000u | (hw & 0x1800u) >> 6 | (hw & 7u) << RD | (hw & 0x7C0u) << 1 | (hw >> 3 & 7u);
    case 0x03: {                                                /* ADDS SUBS; bit 10: third operand is imm3 */
        uint32_t w = 0xE0900000u | (hw & 0x400u) << 15 | (hw & 0x38u) << 13 | (hw & 7u) << RD | (hw >> 6 & 7u);
        if (hw & 0x200u) w ^= 0x00C00000u;
        return w;
    }
    case 0x04:                                                  /* MOVS Rd, #imm8 */
        return 0xE3B00000u | (hw & 0x700u) << 4 | (hw & 0xFFu);
    case 0x05:                                                  /* CMP Rn, #imm8 */
        return 0xE3500000u | (hw & 0x700u) << 8 | (hw & 0xFFu);
    case 0x06: case 0x07: {                                     /* ADDS / SUBS Rd, Rd, #imm8 */
        uint32_t w = 0xE2900000u | (hw & 0x700u) << 8 | (hw & 0x700u) << 4 | (hw & 0xFFu);
        if (hw & 0x800u) w ^= 0x00C00000u;
        return w;
    }
    case 0x08:
        return hw & 0x400u ? special_data_processing(hw) : data_processing_register(hw);
    case 0x09:                                                  /* LDR Rd, [PC, #imm8*4] */
        return 0xE59F0000u | (hw & 0x700u) << 4 | (hw & 0xFFu) << 2;
    case 0x0A: case 0x0B:
        return load_store_register(hw);
    case 0x0C: case 0x0D:                                       /* STR / LDR Rd, [Rn, #imm5*4] */
        return 0xE5800000u | (hw & 0x800u) << 9 | (hw & 0x38u) << 13 | (hw & 7u) << RD | (hw & 0x7C0u) >> 4;
    case 0x0E: case 0x0F:                                       /* STRB / LDRB Rd, [Rn, #imm5] */
        return 0xE5C00000u | (hw & 0x800u) << 9 | (hw & 0x38u) << 13 | (hw & 7u) << RD | (hw >> 6 & 31u);
    case 0x10: case 0x11:                                       /* STRH / LDRH Rd, [Rn, #imm5*2] */
        return 0xE1C000B0u | (hw & 0x800u) << 9 | (hw & 0x38u) << 13 | (hw & 7u) << RD |
               (hw & 0x600u) >> 1 | (hw & 0x1C0u) >> 5;
    case 0x12: case 0x13:                                       /* STR / LDR Rd, [SP, #imm8*4] */
        return 0xE58D0000u | (hw & 0x800u) << 9 | (hw & 0x700u) << 4 | (hw & 0xFFu) << 2;
    case 0x14: case 0x15: {                                     /* ADD Rd, PC / SP, #imm8*4 */
        uint32_t w = 0xE28F0F00u | (hw & 0x700u) << 4 | (hw & 0xFFu);
        if (hw & 0x800u) w ^= 0x00020000u;
        return w;
    }
    case 0x16: case 0x17:
        return miscellaneous(hw);
    case 0x18:                                                  /* STMIA Rn!, {list} */
        return 0xE8A00000u | (hw & 0x700u) << 8 | (hw & 0xFFu);
    case 0x19:                                                  /* LDMIA Rn!, {list} (no writeback if Rn in list) */
        return (0xE8B00000u ^ (((hw >> (hw >> 8 & 7u)) & 1u) << 21)) | (hw & 0x700u) << 8 | (hw & 0xFFu);
    case 0x1A: case 0x1B:
        if ((hw & 0xF00u) == 0xF00u) return 0xEF000000u | (hw & 0xFFu) << 16;   /* SWI */
        if ((hw & 0xF00u) == 0xE00u) return undefined(hw);
        return 0x0A000000u | (hw & 0xF00u) << 20 | ((((hw & 0xFFu) ^ 0x80u) - 0x80u) & 0xFFFFFFu);
    case 0x1C:
        return 0xEA000000u | ((((hw & 0x7FFu) ^ 0x400u) - 0x400u) & 0xFFFFFFu);
    case 0x1D:
        if (hw & 1u) return undefined(hw);                      /* not a BLX suffix (A7.1.17, note on bit 0) */
        /* fall through */
    default:
        return T2A_MARKER_BASE | (hw & 0xFFFFu) << 5;
    }
}

int thumb_class(uint32_t hw)
{
    hw &= 0xFFFFu;
    if (hw < 0xB000u) return THUMB_NORMAL;
    if (hw >= 0xF800u) return THUMB_BL_SUFFIX;
    if (hw >= 0xF000u) return THUMB_BL_PREFIX;
    if (hw >= 0xE800u) return hw & 1u ? THUMB_UNDEF : THUMB_BLX_SUFFIX;
    if (hw < 0xC000u) {
        const uint32_t op = hw >> 8 & 15u;
        if (op == 14u) return THUMB_BKPT;
        return (0x3031u >> op) & 1u ? THUMB_NORMAL : THUMB_UNDEF;
    }
    if ((hw & 0xFF00u) == 0xDE00u) return THUMB_UNDEF;
    if ((hw & 0xFF00u) == 0xDF00u) return THUMB_SWI;
    return THUMB_NORMAL;
}
#endif
