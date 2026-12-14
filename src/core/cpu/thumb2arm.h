/* Thumb -> ARM re-encoder (port of SeedlessDS-Core cpu/arm.c:485-800, arm_thumb_to_arm).
 * One Thumb halfword becomes one ARM word, so there is a single ARM-only semantic path (analyzer, JIT emitter,
 * block interpreter). The ARM word is not always a literal ARM equivalent: where the guest PC matters, or the
 * Thumb immediate scale differs, the word carries the Thumb form and the consumer applies the rules below.
 *
 * Conventions of the re-encoded word (all cond = AL unless a Thumb Bcond):
 *  - S bit: Thumb data-processing sets flags like ARM's S forms: every ALU, shift, MOV/CMP/ADD/SUB imm8, add/sub
 *    3-bit and MUL/NEG/MVN word has S=1 (Thumb ADD/MOV/CMP Rd,Rm on high registers: ADD and MOV have S=0, CMP S=1).
 *    ADD/SUB SP,#imm, ADD Rd,SP/PC,#imm and loads/stores never set flags.
 *  - PC alignment: LDR Rd,[PC,#imm] and ADD Rd,PC,#imm read Align(PC,4); the re-encoder returns aux = 1 for them
 *    and the analyzer then records pc_value = (addr + 4) & ~3 instead of addr + 4.
 *  - Branches keep the Thumb offset unit: B / Bcond carry the signed halfword count in the imm24 field; the target
 *    is pc_value + 2 * sext24(word) (thumb2arm_branch_target), not + 4 * as for a real ARM branch.
 *  - SWI: 0xEF000000 | (imm8 << 16), the DS ARM-state SWI number layout.
 *  - BL / BLX halves (0xE800-0xFFFF, bits 12:11 != 00) become the marker 0xE6000010 | (hw << 5) (an undefined ARM
 *    encoding that no real ARM word has, bits 27:25 = 011 and bit 4 = 1): bit 16 = suffix, bit 17 = BL (else
 *    BLX when a suffix); the analyzer fuses a prefix + suffix pair into one B/BL/BLX word.
 *  - BKPT (0xBExx) and the encodings ARMv5TE Thumb leaves undefined (thumb_class THUMB_UNDEF) become the ARM
 *    permanently-undefined word 0xE7F000F0 | (hw & 0xFFF) << 8 | hw >> 12. SeedlessDS re-encoded them as a PUSH/POP
 *    or a branch (a BKPT became POP {rlist}); this port does not, so no consumer can run them as real code.
 *    Callers still classify (thumb_class) and never run SWI/BKPT/undefined natively.
 *  - Deviations from SeedlessDS's words, all so that every re-encoded word is a defined ARMv5 encoding with the
 *    Thumb semantics (the JIT emits ALU words natively; qemu-arm -cpu arm926 rejects SBZ fields): CMP Rd,#imm8 has
 *    Rd = 0 (SDS put Rd in bits 15:12); MUL is MULS Rd,Rs,Rd (SDS: MULS Rd,Rd,Rs, Rd == Rm is UNPREDICTABLE on
 *    ARMv5, and NooDS times the Thumb MUL on Rd, which is then the Rs field); LDMIA Rb!,{list} with Rb in the list
 *    is LDMIA Rb,{list} (W = 0: Thumb never writes the base back over a loaded base, ARMv5 ARM LDM does); 0xBFxx is
 *    undefined (THUMB_UNDEF). NooDS runs odd BLX suffixes (0xE801..) as BLX (blxOffT); hardware and melonDS
 *    treat them as undefined, and so does this re-encoder: the block interpreter keeps NooDS's behaviour itself. */
#ifndef NDS4_THUMB2ARM_H
#define NDS4_THUMB2ARM_H
#include <stdint.h>

#define T2A_UDF_BASE      0xE7F000F0u   /* ARM permanently undefined (UDF): BKPT and undefined Thumb encodings become this */
#define T2A_MARKER_BASE   0xE6000010u
#define T2A_MARKER_MASK   0x0E000010u
#define T2A_MARKER_VALUE  0x06000010u
#define T2A_MARKER_SUFFIX 0x00010000u   /* set in a marker word: BL/BLX suffix (clear: BL prefix) */
#define T2A_MARKER_BL     0x00020000u   /* set: prefix, or BL suffix (clear with SUFFIX: BLX suffix) */

/* Re-encodes one Thumb halfword. *pc_aligned (may be NULL) is set to 1 when the instruction reads Align(PC,4). */
uint32_t thumb_to_arm(uint32_t hw, uint32_t *pc_aligned);

/* Classes of a Thumb halfword that the tests and the analyzer treat apart. */
enum {
    THUMB_NORMAL = 0,
    THUMB_SWI,          /* 0xDFxx */
    THUMB_BKPT,         /* 0xBExx */
    THUMB_UNDEF,        /* the other encodings ARMv5TE leaves undefined: 0xB1xx-B3xx, 0xB6xx-BBxx, 0xBFxx, 0xDExx, odd 0xE800-0xEFFF */
    THUMB_BL_PREFIX,    /* 0xF000-0xF7FF */
    THUMB_BL_SUFFIX,    /* 0xF800-0xFFFF */
    THUMB_BLX_SUFFIX    /* 0xE800-0xEFFF */
};
int thumb_class(uint32_t hw);

/* Target of a re-encoded Thumb B/Bcond/BL/BLX-immediate word: pc_value + 2 * sext24(imm24). */
static inline uint32_t thumb2arm_branch_target(uint32_t word, uint32_t pc_value)
{
    return pc_value + (uint32_t) (((int32_t) (word << 8) >> 8) * 2);
}
#endif
