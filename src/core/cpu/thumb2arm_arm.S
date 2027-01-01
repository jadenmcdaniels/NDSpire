/* Written for NDSpire (#115) from the ARM Architecture Reference Manual, ARM DDI 0100I. */
/* ARMv5TE compact re-encoder for Thumb -> ARM (thumb_to_arm) and classifier (thumb_class).
 *
 * Variant T3: 16-way dispatch on bits[15:12] with merged symmetric handlers, zero stack frame,
 * zero D-cache jump tables, and zero literal pools. Packed to ~950 bytes (~30 I-cache lines)
 * to minimize real-game cold I-cache misses (~103 cycles/miss on ARM926EJ-S SDRAM).
 */
#if defined(__arm__) && !defined(__thumb__)
    .syntax unified
    .arm

    .section .text.thumb_to_arm,"ax",%progbits
    .align 2
    .global thumb_to_arm
    .type thumb_to_arm, %function
/* uint32_t thumb_to_arm(uint32_t hw [r0], uint32_t *pc_aligned [r1]) */
thumb_to_arm:
    lsl     r0, r0, #16             @ clear any garbage upper 16 bits
    lsr     r0, r0, #16
    cmp     r1, #0
    movne   r3, #0
    strne   r3, [r1]                @ *pc_aligned = 0 (default; r1 preserved until needed)
    lsr     r2, r0, #12             @ bits[15:12] (0..15)
    mov     ip, #0xE0000000         @ AL condition preloaded
    add     pc, pc, r2, lsl #2
    nop
    b       t2a_shimm               @ 0: 0x0000..0x0FFF  LSL / LSR imm
    b       .Lt3_1                  @ 1: 0x1000..0x1FFF  ASR imm / ADD / SUB reg & imm3
    b       t2a_mov_cmp_imm         @ 2: 0x2000..0x2FFF  MOV / CMP imm8
    b       .Lt3_3                  @ 3: 0x3000..0x3FFF  ADD / SUB imm8
    b       .Lt3_4                  @ 4: 0x4000..0x4FFF  DP reg / Special DP / LDR literal
    b       .Lt3_5                  @ 5: 0x5000..0x5FFF  LDR / STR register offset
    b       t2a_ldst_imm            @ 6: 0x6000..0x6FFF  STR / LDR word imm
    b       t2a_ldst_imm            @ 7: 0x7000..0x7FFF  STRB / LDRB byte imm
    b       .Lt3_8                  @ 8: 0x8000..0x8FFF  STRH / LDRH imm
    b       t2a_ldst_sp             @ 9: 0x9000..0x9FFF  STR / LDR SP-relative
    b       .Lt3_a                  @ A: 0xA000..0xAFFF  ADD Rd, PC / SP, #imm
    b       .Lt3_b                  @ B: 0xB000..0xBFFF  Misc (ADD/SUB SP, PUSH, POP, BKPT, UDF)
    b       .Lt3_c                  @ C: 0xC000..0xCFFF  STMIA / LDMIA
    b       .Lt3_d                  @ D: 0xD000..0xDFFF  Bcond / UDF / SWI
    b       .Lt3_e                  @ E: 0xE000..0xEFFF  B / BLX suffix
    @ F: 0xF000..0xFFFF  BL prefix / BL suffix (fall-through! 4 insns, total 112 B <= 116 B SRAM gap)
    orr     r0, ip, r0, lsl #5      @ T2A_MARKER_BASE (0xE6000010) | (hw << 5)
    orr     r0, r0, #0x06000000
    orr     r0, r0, #0x10
    bx      lr
    .size   thumb_to_arm, .-thumb_to_arm

    @ ---- 2: MOV / CMP imm8 (36 B <= 40 B SRAM gap) ----
    .section .text.t2a_mov_cmp_imm,"ax",%progbits
    .align 2
    .type t2a_mov_cmp_imm, %function
t2a_mov_cmp_imm:
    and     r1, r0, #0x700          @ reg << 8
    and     r3, r0, #0xFF           @ imm8
    tst     r0, #0x0800             @ 0=MOV, 1=CMP
    orreq   r0, ip, #0x03B00000
    orreq   r0, r0, r1, lsl #4      @ rd << 12
    orrne   r0, ip, #0x03500000
    orrne   r0, r0, r1, lsl #8      @ rn << 16
    orr     r0, r0, r3
    bx      lr
    .size   t2a_mov_cmp_imm, .-t2a_mov_cmp_imm

    @ ---- 0 / 1a: LSL / LSR / ASR immediate (40 B <= 40 B SRAM gap) ----
    .section .text.t2a_shimm,"ax",%progbits
    .align 2
    .type t2a_shimm, %function
t2a_shimm:
    and     r1, r0, #7              @ rd
    and     r2, r0, #0x1800         @ op << 11
    and     r3, r0, #0x38           @ rm << 3
    and     r0, r0, #0x7C0          @ imm5 << 6
    orr     r0, ip, r0, lsl #1      @ 0xE0000000 | (imm5 << 7)
    orr     r0, r0, #0x01B00000
    orr     r0, r0, r2, lsr #6      @ op << 5
    orr     r0, r0, r1, lsl #12     @ rd << 12
    orr     r0, r0, r3, lsr #3      @ rm
    bx      lr
    .size   t2a_shimm, .-t2a_shimm

    @ ---- 6 / 7: STR / LDR / STRB / LDRB imm5 (52 B <= 52 B SRAM gap) ----
    .section .text.t2a_ldst_imm,"ax",%progbits
    .align 2
    .type t2a_ldst_imm, %function
t2a_ldst_imm:
    and     r1, r0, #7              @ rd
    and     r3, r0, #0x38           @ rn << 3
    and     r2, r0, #0x7C0          @ imm5 << 6
    tst     r0, #0x1000             @ B bit (0x7xxx)
    orreq   r2, ip, r2, lsr #4      @ 0xE0000000 | (imm5 << 2)
    orrne   r2, ip, r2, lsr #6      @ 0xE0000000 | imm5
    orrne   r2, r2, #0x00400000     @ B_BIT
    tst     r0, #0x0800             @ L bit
    orrne   r2, r2, #0x00100000     @ L_BIT
    orr     r2, r2, #0x05800000
    orr     r2, r2, r3, lsl #13     @ rn << 16
    orr     r0, r2, r1, lsl #12     @ rd << 12
    bx      lr
    .size   t2a_ldst_imm, .-t2a_ldst_imm

    @ ---- 9: STR / LDR SP-relative (36 B <= 36 B SRAM gap) ----
    .section .text.t2a_ldst_sp,"ax",%progbits
    .align 2
    .type t2a_ldst_sp, %function
t2a_ldst_sp:
    and     r1, r0, #0x700
    and     r3, r0, #0xFF
    tst     r0, #0x0800
    orr     r0, ip, #0x05800000
    orrne   r0, r0, #0x00100000
    orr     r0, r0, #0x000D0000
    orr     r0, r0, r1, lsl #4
    orr     r0, r0, r3, lsl #2
    bx      lr
    .size   t2a_ldst_sp, .-t2a_ldst_sp

    @ ---- 4b: LDR Rd, [PC, #imm8*4] (36 B <= 36 B SRAM gap) ----
    .section .text.t2a_ldr_lit,"ax",%progbits
    .align 2
    .type t2a_ldr_lit, %function
t2a_ldr_lit:
    cmp     r1, #0
    movne   r3, #1
    strne   r3, [r1]                @ *pc_aligned = 1
    and     r2, r0, #0x700
    and     r3, r0, #0xFF
    orr     r0, ip, #0x05900000
    orr     r0, r0, #0x000F0000
    orr     r0, r0, r2, lsl #4
    orr     r0, r0, r3, lsl #2
    bx      lr
    .size   t2a_ldr_lit, .-t2a_ldr_lit

    @ ---- Remaining compact handlers (placed conflict-free in nds_an2) ----
    .section .text.t2a_body,"ax",%progbits
    .align 5
    .type t2a_body, %function
t2a_body:
    @ ---- 1: ASR imm / ADD / SUB reg & imm3 (0x1000..0x1FFF) ----
.Lt3_1:
    tst     r0, #0x0800             @ 0x1000..0x17FF (ASR)?
    beq     t2a_shimm
    and     r1, r0, #7              @ rd
    and     r2, r0, #0x38           @ rn << 3
    and     r3, r0, #0x1C0          @ rm/imm3 << 6
    orr     r3, ip, r3, lsr #6
    tst     r0, #0x0400             @ I bit (imm3)
    orrne   r3, r3, #0x02000000
    tst     r0, #0x0200             @ SUB?
    orreq   r3, r3, #0x00900000
    orrne   r3, r3, #0x00500000
    orr     r3, r3, r2, lsl #13     @ rn << 16
    orr     r0, r3, r1, lsl #12     @ rd << 12
    bx      lr

    @ ---- 3: ADD / SUB imm8 (0x3000..0x3FFF) ----
.Lt3_3:
    and     r1, r0, #0x700
    and     r3, r0, #0xFF
    tst     r0, #0x0800             @ 0=ADD, 1=SUB
    orreq   r0, ip, #0x02900000
    orrne   r0, ip, #0x02500000
    orr     r0, r0, r1, lsl #8
    orr     r0, r0, r1, lsl #4
    orr     r0, r0, r3
    bx      lr

    @ ---- 4: LDR literal / Special DP / DP reg (0x4000..0x4FFF) ----
.Lt3_4:
    tst     r0, #0x0800             @ 0x4800..0x4FFF: LDR literal
    bne     t2a_ldr_lit
    tst     r0, #0x0400             @ 0x4400..0x47FF: Special DP
    bne     .Lt3_spec_dp
    @ 0x4000..0x43FF: DP register
    lsr     r2, r0, #6
    and     r2, r2, #15             @ op
    mov     r3, #0x2200
    orr     r3, r3, #0x9C           @ rare mask: shifts(2,3,4,7), NEG(9), MUL(13)
    lsr     r3, r3, r2
    tst     r3, #1
    bne     .Lt3_dp_rare
    and     r1, r0, #7              @ rd
    and     r3, r0, #0x38           @ rm << 3
    orr     r0, ip, #0x00100000
    orr     r0, r0, r2, lsl #21
    orr     r0, r0, r3, lsr #3
    cmp     r2, #15                 @ MVN omits Rn
    orrne   r0, r0, r1, lsl #16
    and     r2, r2, #12
    cmp     r2, #8                  @ TST/CMP/CMN omit Rd
    orrne   r0, r0, r1, lsl #12
    bx      lr

.Lt3_spec_dp:
    lsr     r2, r0, #8
    and     r2, r2, #3              @ op
    lsr     r3, r0, #3
    and     r3, r3, #15             @ rm
    cmp     r2, #3                  @ BX / BLX
    beq     .Lt3_bx
    and     r1, r0, #7
    tst     r0, #0x80
    orrne   r1, r1, #8              @ rd
    cmp     r2, #2                  @ MOV (hottest)
    orreq   r0, ip, #0x01A00000
    orreq   r0, r0, r1, lsl #12
    orreq   r0, r0, r3
    bxeq    lr
    cmp     r2, #1                  @ CMP
    orreq   r0, ip, #0x01500000
    orreq   r0, r0, r1, lsl #16
    orreq   r0, r0, r3
    bxeq    lr
    orr     r0, ip, #0x00800000     @ ADD
    orr     r0, r0, r1, lsl #16
    orr     r0, r0, r1, lsl #12
    orr     r0, r0, r3
    bx      lr
.Lt3_bx:
    and     r1, r0, #0x80
    orr     r0, ip, #0x01200000
    orr     r0, r0, #0x000FF000
    orr     r0, r0, #0x00000F10
    orr     r0, r0, r1, lsr #2      @ bit 7 -> bit 5 (BLX)
    orr     r0, r0, r3
    bx      lr

    @ ---- D: Bcond / UDF / SWI (0xD000..0xDFFF) ----
.Lt3_d:
    and     r2, r0, #0x0F00
    cmp     r2, #0x0E00
    bhs     .Lt3_d_hi
    lsl     r0, r0, #24
    asr     r0, r0, #24
    bic     r0, r0, #0xFF000000
    orr     r0, r0, #0x0A000000
    orr     r0, r0, r2, lsl #20
    bx      lr
.Lt3_d_hi:
    beq     .Lt3_udf
    and     r0, r0, #0xFF
    orr     r0, ip, r0, lsl #16     @ SWI: imm8 in bits[23:16]
    orr     r0, r0, #0x0F000000
    bx      lr

    @ ---- E: B / BLX suffix (0xE000..0xEFFF) ----
.Lt3_e:
    tst     r0, #0x0800
    bne     .Lt3_blx_sfx
    lsl     r0, r0, #21
    asr     r0, r0, #21
    bic     r0, r0, #0xFF000000
    orr     r0, r0, ip
    orr     r0, r0, #0x0A000000
    bx      lr
.Lt3_blx_sfx:
    tst     r0, #1
    bne     .Lt3_udf
    orr     r0, ip, r0, lsl #5
    orr     r0, r0, #0x06000000
    orr     r0, r0, #0x10
    bx      lr

    @ ---- B: Misc (ADD/SUB SP, PUSH, POP, BKPT, UDF) (0xB000..0xBFFF) ----
.Lt3_b:
    and     r2, r0, #0x0F00
    cmp     r2, #0x0400
    cmpne   r2, #0x0500
    beq     .Lt3_push
    cmp     r2, #0x0C00
    cmpne   r2, #0x0D00
    beq     .Lt3_pop
    cmp     r2, #0
    bne     .Lt3_udf
    @ ADD / SUB SP, #imm7*4
    and     r3, r0, #0x7F
    tst     r0, #0x80
    orreq   r0, ip, #0x02800000
    orrne   r0, ip, #0x02400000
    orr     r0, r0, #0x000D0000
    orr     r0, r0, #0x0000DF00
    orr     r0, r0, r3
    bx      lr
.Lt3_push:
    and     r1, r0, #0x100
    and     r3, r0, #0xFF
    orr     r0, ip, #0x09200000
    orr     r0, r0, #0x000D0000
    orr     r0, r0, r1, lsl #6      @ bit 8 -> bit 14 (LR)
    orr     r0, r0, r3
    bx      lr
.Lt3_pop:
    and     r1, r0, #0x100
    and     r3, r0, #0xFF
    orr     r0, ip, #0x08B00000
    orr     r0, r0, #0x000D0000
    orr     r0, r0, r1, lsl #7      @ bit 8 -> bit 15 (PC)
    orr     r0, r0, r3
    bx      lr

    @ ---- 8: STRH / LDRH imm5*2 (0x8000..0x8FFF) ----
.Lt3_8:
    and     r1, r0, #7              @ rd
    and     r2, r0, #0x38           @ rn << 3
    and     r3, r0, #0x600          @ imm_hi << 9
    orr     r2, ip, r2, lsl #13     @ 0xE0000000 | (rn << 16)
    orr     r2, r2, r1, lsl #12     @ | (rd << 12)
    orr     r2, r2, #0x01C00000
    orr     r2, r2, #0xB0
    orr     r2, r2, r3, lsr #1      @ | ((hw & 0x600) >> 1)
    and     r3, r0, #0x1C0
    orr     r2, r2, r3, lsr #5      @ | ((hw & 0x1C0) >> 5)
    tst     r0, #0x0800
    orrne   r2, r2, #0x00100000
    mov     r0, r2
    bx      lr

    @ ---- A: ADD Rd, PC / SP, #imm8*4 (0xA000..0xAFFF) ----
.Lt3_a:
    and     r2, r0, #0x700
    and     r3, r0, #0xFF
    tst     r0, #0x0800             @ 0=PC, 1=SP
    bne     .Lt3_a_sp
    cmp     r1, #0
    movne   r0, #1
    strne   r0, [r1]                @ *pc_aligned = 1
    orr     r0, ip, #0x02800000
    orr     r0, r0, #0x000F0000
    b       .Lt3_a_fin
.Lt3_a_sp:
    orr     r0, ip, #0x02800000
    orr     r0, r0, #0x000D0000
.Lt3_a_fin:
    orr     r0, r0, #0x0F00
    orr     r0, r0, r2, lsl #4
    orr     r0, r0, r3
    bx      lr

    @ ---- C: STMIA / LDMIA (0xC000..0xCFFF) ----
.Lt3_c:
    and     r1, r0, #0x700          @ rn << 8
    and     r3, r0, #0xFF           @ list
    tst     r0, #0x0800             @ 0=STMIA, 1=LDMIA
    orreq   r0, ip, #0x08A00000
    beq     .Lt3_c_fin
    lsr     r2, r1, #8
    lsr     r2, r3, r2
    tst     r2, #1                  @ rn in list -> clear W bit
    orreq   r0, ip, #0x08B00000
    orrne   r0, ip, #0x08900000
.Lt3_c_fin:
    orr     r0, r0, r1, lsl #8
    orr     r0, r0, r3
    bx      lr

    @ ---- 5: LDR / STR register offset (0x5000..0x5FFF) ----
.Lt3_5:
    and     r1, r0, #7              @ rd
    and     r2, r0, #0x38           @ rn << 3
    and     r3, r0, #0x1C0          @ rm << 6
    orr     r2, ip, r2, lsl #13     @ 0xE0000000 | (rn << 16)
    orr     r2, r2, r1, lsl #12     @ | (rd << 12)
    orr     r2, r2, r3, lsr #6      @ | rm
    tst     r0, #0x0200             @ odd op: STRH/LDRSB/LDRH/LDRSH
    bne     .Lt3_5_ex
    tst     r0, #0x0800             @ L bit
    orrne   r2, r2, #0x00100000
    tst     r0, #0x0400             @ B bit
    orrne   r2, r2, #0x00400000
    orr     r0, r2, #0x07800000
    bx      lr
.Lt3_5_ex:
    orr     r2, r2, #0x01800000
    tst     r0, #0x0C00             @ op != 1 -> L bit
    orrne   r2, r2, #0x00100000
    tst     r0, #0x0400             @ 0 -> B0 (STRH/LDRH), 1 -> D0/F0
    orreq   r0, r2, #0xB0
    bxeq    lr
    tst     r0, #0x0800
    orreq   r0, r2, #0xD0
    orrne   r0, r2, #0xF0
    bx      lr

    @ ---- Cold tails: DP rare (LSL/LSR/ASR/ROR reg, NEG, MUL) & UDF ----
.Lt3_dp_rare:
    and     r1, r0, #7              @ rd
    and     r3, r0, #0x38           @ rm << 3
    cmp     r2, #9                  @ NEG
    beq     .Lt3_dp_neg
    cmp     r2, #13                 @ MUL
    beq     .Lt3_dp_mul
    cmp     r2, #7                  @ ROR (op=7 -> shift=3)
    moveq   r2, #3
    subne   r2, r2, #2              @ LSL(2)->0, LSR(3)->1, ASR(4)->2
    orr     r0, ip, #0x01B00000
    orr     r0, r0, #0x10
    orr     r0, r0, r1, lsl #12     @ rd << 12
    orr     r0, r0, r3, lsl #5      @ rm << 8
    orr     r0, r0, r2, lsl #5      @ shift << 5
    orr     r0, r0, r1              @ rd
    bx      lr
.Lt3_dp_neg:
    orr     r0, ip, #0x02700000
    orr     r0, r0, r3, lsl #13     @ rm << 16
    orr     r0, r0, r1, lsl #12     @ rd << 12
    bx      lr
.Lt3_dp_mul:
    orr     r0, ip, #0x00100000
    orr     r0, r0, #0x90
    orr     r0, r0, r1, lsl #16     @ rd << 16
    orr     r0, r0, r1, lsl #8      @ rd << 8
    orr     r0, r0, r3, lsr #3      @ rm
    bx      lr

.Lt3_udf:
    lsl     r1, r0, #20
    lsr     r1, r1, #12             @ (hw & 0xFFF) << 8
    orr     r0, r1, r0, lsr #12     @ | (hw >> 12)
    orr     r0, r0, ip              @ 0xE0000000
    orr     r0, r0, #0x07F00000
    orr     r0, r0, #0xF0           @ T2A_UDF_BASE = 0xE7F000F0
    bx      lr
    .size   t2a_body, .-t2a_body

    @ =========================================================================
    @ int thumb_class(uint32_t hw [r0])
    @ =========================================================================
    .section .text.thumb_class,"ax",%progbits
    .align 2
    .global thumb_class
    .type thumb_class, %function
thumb_class:
    lsl     r0, r0, #16
    lsr     r0, r0, #16
    cmp     r0, #0xB000
    movlo   r0, #0                  @ THUMB_NORMAL
    bxlo    lr
    cmp     r0, #0xF800
    movhs   r0, #5                  @ THUMB_BL_SUFFIX
    bxhs    lr
    cmp     r0, #0xF000
    movhs   r0, #4                  @ THUMB_BL_PREFIX
    bxhs    lr
    cmp     r0, #0xE800
    bhs     .Ltc_blx
    cmp     r0, #0xC000
    blo     .Ltc_misc
    and     r1, r0, #0xFF00
    cmp     r1, #0xDE00
    moveq   r0, #3                  @ THUMB_UNDEF
    bxeq    lr
    cmp     r1, #0xDF00
    moveq   r0, #1                  @ THUMB_SWI
    movne   r0, #0                  @ THUMB_NORMAL
    bx      lr
.Ltc_blx:
    tst     r0, #1
    moveq   r0, #6                  @ THUMB_BLX_SUFFIX
    movne   r0, #3                  @ THUMB_UNDEF
    bx      lr
.Ltc_misc:
    lsr     r1, r0, #8
    and     r1, r1, #15
    cmp     r1, #14
    moveq   r0, #2                  @ THUMB_BKPT
    bxeq    lr
    mov     r2, #0x3000
    orr     r2, r2, #0x31           @ 0x3031: bits 0,4,5,12,13
    lsr     r2, r2, r1
    tst     r2, #1
    movne   r0, #0                  @ THUMB_NORMAL
    moveq   r0, #3                  @ THUMB_UNDEF
    bx      lr
    .size   thumb_class, .-thumb_class
#endif
