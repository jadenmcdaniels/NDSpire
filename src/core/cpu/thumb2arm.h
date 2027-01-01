/* Written for NDSpire (#115) from the ARM Architecture Reference Manual, ARM DDI 0100I. */
#ifndef NDS4_THUMB2ARM_H
#define NDS4_THUMB2ARM_H

/*
 * Turns a Thumb halfword into the ARM word that does the same, so that the code behind it has one instruction set to know.
 * Chapter A7 of the manual gives the equivalent ARM instruction on the page of nearly every Thumb instruction.
 *
 * Where the word is not simply that equivalent:
 * - B and B<cond> keep their offset in halfwords (ARM counts words): take their target from thumb2arm_branch_target.
 * - The halves of BL and BLX(1) have no equivalent. They become a marker: an undefined ARM word that holds the halfword.
 * - BKPT and the undefined halfwords become an ARM word of the architecturally undefined space (A3.16.5).
 * - SWI has its number in bits 23 to 16, where the system of the DS looks for the number of an ARM SWI.
 * - r15 reads as the address of the instruction + 4 in Thumb state (A2.4.3). The word does not change that.
 */

#include <stdint.h>

/* BKPT and undefined: (hw & 0xFFF) << 8 and hw >> 12 are added to it */
#define T2A_UDF_BASE      0xE7F000F0u

/*
 * Half of a BL or BLX(1): hw << 5 is added to it. (word & MASK) == VALUE holds for every marker, but also for the words made
 * from T2A_UDF_BASE. Those have bit 24 set, and markers never have.
 */
#define T2A_MARKER_BASE   0xE6000010u   /* an undefined ARM encoding: bits 27 to 25 = 011 and bit 4 = 1 (A3.16.1) */
#define T2A_MARKER_MASK   0x0E000010u
#define T2A_MARKER_VALUE  0x06000010u
#define T2A_MARKER_SUFFIX 0x00010000u   /* set for a suffix, clear for a prefix */
#define T2A_MARKER_BL     0x00020000u   /* set for the prefix and the BL suffix, clear for the BLX suffix */

enum {
    THUMB_NORMAL,
    THUMB_SWI,
    THUMB_BKPT,
    THUMB_UNDEF,        /* undefined in ARMv5TE */
    THUMB_BL_PREFIX,    /* first half of BL and BLX(1) */
    THUMB_BL_SUFFIX,    /* second half of BL */
    THUMB_BLX_SUFFIX    /* second half of BLX(1) */
};

/*
 * The ARM word for the halfword hw (0 to 0xFFFF). *pc_aligned (if pc_aligned is not NULL) becomes 1 for the two instructions
 * that use the PC rounded down to a multiple of 4, LDR Rd, [PC, #] and ADD Rd, PC, #, and 0 for all others.
 */
uint32_t thumb_to_arm(uint32_t hw, uint32_t *pc_aligned);

/* THUMB_*: what kind of halfword hw is, for a caller that has to treat some of them in its own way */
int thumb_class(uint32_t hw);

/*
 * Where the word of a Thumb B or B<cond> goes (A7.1.13, A7.1.14). pc_value is the PC as the instruction reads it: its
 * address + 4. Shifting left by 8 and back by 7 extends the sign of imm24 and doubles it.
 */
static inline uint32_t thumb2arm_branch_target(uint32_t word, uint32_t pc_value)
{
    return pc_value + (uint32_t) ((int32_t) (word << 8) >> 7);
}

#endif
