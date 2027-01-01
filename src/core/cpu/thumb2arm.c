/* Written for NDSpire (#115) from the ARM Architecture Reference Manual, ARM DDI 0100I. */
#include "thumb2arm.h"

#include <stddef.h>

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
    return T2A_UDF_BASE | (hw & 0xFFF) << 8 | hw >> 12;
}

/* 0x4000 to 0x43FF: <op> Rd, Rm */
static inline uint32_t data_processing_register(uint32_t hw)
{
    /* the values of op (A6.4.3, format 5) that are not an ARM opcode, or one without Rn or Rd */
    enum { LSL = 2, LSR, ASR, ROR = 7, TST, NEG, CMP, CMN, MUL = 13, MVN = 15 };
    const uint32_t op = hw >> 6 & 15;
    const uint32_t word = 0xE0100000 | op << 21 | low(hw, 3, RM);       /* the others are the ARM opcode (table A3-2) */

    switch (op) {
    case LSL: case LSR: case ASR: case ROR:                     /* MOVS Rd, Rd, shift Rs */
        return 0xE1B00010 | low(hw, 0, RD) | low(hw, 3, RS) | (op == ROR ? 3 : op - LSL) << 5 | low(hw, 0, RM);
    case NEG:                                                   /* RSBS Rd, Rm, #0 */
        return 0xE2700000 | low(hw, 3, RN) | low(hw, 0, RD);
    case MUL:                                                   /* Rd of a multiply is in bits 19 to 16 (A7.1.45) */
        return 0xE0100090 | low(hw, 0, 16) | low(hw, 0, RS) | low(hw, 3, RM);
    case TST: case CMP: case CMN:
        return word | low(hw, 0, RN);
    case MVN:
        return word | low(hw, 0, RD);
    default:                                                    /* AND EOR ADC SBC ORR BIC */
        return word | low(hw, 0, RN) | low(hw, 0, RD);
    }
}

/* 0x4400 to 0x47FF: the instructions that reach r8 to r15 */
static inline uint32_t special_data_processing(uint32_t hw)
{
    const uint32_t rm = hw >> 3 & 15, rd = (hw & 7) | (hw >> 4 & 8);

    switch (hw >> 8 & 3) {
    case 0:  return 0xE0800000 | rd << RN | rd << RD | rm;      /* ADD */
    case 1:  return 0xE1500000 | rd << RN | rm;                 /* CMP */
    case 2:  return 0xE1A00000 | rd << RD | rm;                 /* MOV */
    default: return 0xE12FFF10 | (hw & 0x80) >> 2 | rm;         /* BX; BLX with bit 7 set */
    }
}

/* 0x5000 to 0x5FFF: <op> Rd, [Rn, Rm] */
static inline uint32_t load_store_register(uint32_t hw)
{
    static const uint32_t op_word[8] = {
        0xE7800000, 0xE18000B0, 0xE7C00000, 0xE19000D0,         /* STR STRH STRB LDRSB */
        0xE7900000, 0xE19000B0, 0xE7D00000, 0xE19000F0          /* LDR LDRH LDRB LDRSH */
    };

    return op_word[hw >> 9 & 7] | low(hw, 3, RN) | low(hw, 0, RD) | low(hw, 6, RM);
}

/* 0xB000 to 0xBFFF, figure A6-2 */
static inline uint32_t miscellaneous(uint32_t hw)
{
    switch (hw >> 8 & 15) {
    case 0x0:                                                   /* ADD and SUB SP, SP, #imm7 * 4; 0xF00: rotate_imm 15 */
        return (hw & 0x80 ? 0xE24DDF00 : 0xE28DDF00) | (hw & 0x7F);
    case 0x4: case 0x5:                                         /* PUSH; bit 8 is LR */
        return 0xE92D0000 | (hw & 0x100) << 6 | (hw & 0xFF);
    case 0xC: case 0xD:                                         /* POP; bit 8 is the PC */
        return 0xE8BD0000 | (hw & 0x100) << 7 | (hw & 0xFF);
    default:
        return undefined(hw);
    }
}

uint32_t thumb_to_arm(uint32_t hw, uint32_t *pc_aligned)
{
    /* the ARM words by the upper five bits of the halfword; 0 where those do not decide it */
    static const uint32_t line_word[32] = {
        0xE1B00000, 0xE1B00020, 0xE1B00040, 0,                  /* MOVS Rd, Rm, LSL LSR ASR #; ADD SUB Rd, Rn, Rm or # */
        0xE3B00000, 0xE3500000, 0xE2900000, 0xE2500000,         /* MOVS CMP ADDS SUBS #imm8 */
        0,          0xE59F0000, 0,          0,                  /* registers; LDR Rd, [PC, #]; loads and stores [Rn, Rm] */
        0xE5800000, 0xE5900000, 0xE5C00000, 0xE5D00000,         /* STR LDR STRB LDRB Rd, [Rn, #] */
        0xE1C000B0, 0xE1D000B0, 0xE58D0000, 0xE59D0000,         /* STRH LDRH Rd, [Rn, #]; STR LDR Rd, [SP, #] */
        0xE28F0F00, 0xE28D0F00, 0,          0,                  /* ADD Rd, PC and SP, # (0xF00: rotate_imm 15); 0xBxxx */
        0xE8A00000, 0xE8B00000, 0x0A000000, 0x0A000000,         /* STMIA LDMIA Rn!; B<cond> */
        0xEA000000, T2A_MARKER_BASE, T2A_MARKER_BASE, T2A_MARKER_BASE   /* B; halves of BL and BLX(1) */
    };
    const uint32_t line = hw >> 11, imm5 = hw >> 6 & 31, imm8 = hw & 0xFF;
    uint32_t word = line_word[line];

    if (pc_aligned) *pc_aligned = line == 0x09 || line == 0x14;
    switch (line) {
    case 0x00: case 0x01: case 0x02:
        return word | low(hw, 0, RD) | imm5 << 7 | low(hw, 3, RM);
    case 0x03:                                                  /* ADDS SUBS; bit 10: the third operand is an immediate */
        word = (hw & 0x200 ? 0xE0500000 : 0xE0900000) | (hw & 0x400) << 15;
        return word | low(hw, 3, RN) | low(hw, 0, RD) | low(hw, 6, RM);
    case 0x04: case 0x14: case 0x15:
        return word | low(hw, 8, RD) | imm8;
    case 0x06: case 0x07:
        return word | low(hw, 8, RN) | low(hw, 8, RD) | imm8;
    case 0x08:
        return hw & 0x400 ? special_data_processing(hw) : data_processing_register(hw);
    case 0x09: case 0x12: case 0x13:
        return word | low(hw, 8, RD) | imm8 << 2;
    case 0x0A: case 0x0B:
        return load_store_register(hw);
    case 0x0C: case 0x0D:
        return word | low(hw, 3, RN) | low(hw, 0, RD) | imm5 << 2;
    case 0x0E: case 0x0F:
        return word | low(hw, 3, RN) | low(hw, 0, RD) | imm5;
    case 0x10: case 0x11:                                       /* imm5 * 2, in two halves (A5.3.1) */
        return word | low(hw, 3, RN) | low(hw, 0, RD) | (imm5 & 0x18) << 5 | (imm5 & 7) << 1;
    case 0x16: case 0x17:
        return miscellaneous(hw);
    case 0x19:                                                  /* no writeback onto a loaded register (A7.1.27) */
        if (imm8 >> low(hw, 8, 0) & 1) word &= ~0x00200000u;
        /* fall through */
    case 0x05: case 0x18:
        return word | low(hw, 8, RN) | imm8;
    case 0x1A: case 0x1B:
        if (hw >= 0xDF00) return 0xEF000000 | imm8 << 16;       /* SWI */
        if (hw >= 0xDE00) return undefined(hw);
        return word | (hw & 0xF00) << 20 | (((imm8 ^ 0x80) - 0x80) & 0xFFFFFF);         /* the sign of bit 7 extended */
    case 0x1C:
        return word | ((((hw & 0x7FF) ^ 0x400) - 0x400) & 0xFFFFFF);                    /* of bit 10 */
    case 0x1D:
        if (hw & 1) return undefined(hw);                       /* not a BLX suffix (A7.1.17, note on bit 0) */
        /* fall through */
    default:
        return word | hw << 5;
    }
}

int thumb_class(uint32_t hw)
{
    if (hw < 0xB000) return THUMB_NORMAL;
    if (hw >= 0xF800) return THUMB_BL_SUFFIX;
    if (hw >= 0xF000) return THUMB_BL_PREFIX;
    if (hw >= 0xE800) return hw & 1 ? THUMB_UNDEF : THUMB_BLX_SUFFIX;
    switch (hw >> 8) {
    case 0xB1: case 0xB2: case 0xB3: case 0xB6: case 0xB7:      /* the lines of A6.8, and those of ARMv6 in figure A6-2 */
    case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBF:
    case 0xDE:
        return THUMB_UNDEF;
    case 0xBE:
        return THUMB_BKPT;
    case 0xDF:
        return THUMB_SWI;
    default:
        return THUMB_NORMAL;
    }
}
