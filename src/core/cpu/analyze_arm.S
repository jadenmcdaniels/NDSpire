/* Written for NDSpire (#115) from the ARM Architecture Reference Manual, ARM DDI 0100I. */
/* ARMv5TE instruction decoder, fused Thumb decoder, block scanner, liveness and idle-loop check (analyze.h).
 *
 * Record layout (an_rec_t, 32 bytes, verified by _Static_assert in analyze.c):
 *   +0  word (u32)      +4  pc (u32)       +8  pc_value (u32)   +12 target (u32)
 *   +16 reads|writes    +20 flags|nr|nw    +24 hw|kind|0        +28 live|nzcv_live (untouched by decode/scan)
 *
 * Block layout (an_block_t, 20 bytes):
 *   +0  pc (u32)        +4  next_pc (u32)  +8  count (u16)      +10 thumb (u8)
 *   +11 arm9 (u8)       +12 end (u8)       +13 idle (u8)        +16 rec (an_rec_t *)
 */
#if defined(__arm__) && !defined(__thumb__)
    .syntax unified
    .arm

    @ AK_* kinds (shifted << 16 for packing into r12 = hw | (kind << 16))
    .equ K_ALU,        (0  << 16)
    .equ K_MUL,        (1  << 16)
    .equ K_MULL,       (2  << 16)
    .equ K_DSPMUL,     (3  << 16)
    .equ K_QARITH,     (4  << 16)
    .equ K_CLZ,        (5  << 16)
    .equ K_LDR,        (6  << 16)
    .equ K_STR,        (7  << 16)
    .equ K_LDRD,       (8  << 16)
    .equ K_STRD,       (9  << 16)
    .equ K_LDM,        (10 << 16)
    .equ K_STM,        (11 << 16)
    .equ K_SWP,        (12 << 16)
    .equ K_B,          (13 << 16)
    .equ K_BL,         (14 << 16)
    .equ K_BLX_IMM,    (15 << 16)
    .equ K_BX,         (16 << 16)
    .equ K_BLX_REG,    (17 << 16)
    .equ K_BL_PREFIX,  (18 << 16)
    .equ K_BL_SUFFIX,  (19 << 16)
    .equ K_SWI,        (20 << 16)
    .equ K_MRS,        (21 << 16)
    .equ K_MSR,        (22 << 16)
    .equ K_MRC,        (23 << 16)
    .equ K_MCR,        (24 << 16)
    .equ K_COP,        (25 << 16)
    .equ K_BKPT,       (26 << 16)
    .equ K_UNDEF,      (27 << 16)

    @ =========================================================================
    @ Internal 0-push leaf ARM decoder:
    @   In:  r4 = an_rec_t *r, r0 = word, r1 = pc, r9[0] = v5 (ARMv5TE)
    @   Out: stores [r4+0..27] via one stmia; r0 = word, r3 = target, r11 = flags
    @   Clobbers: r2, r3, r10, r11, r12 (preserves r4..r9!)
    @ =========================================================================
    .section .text.an_decode_arm,"ax",%progbits
    .align 5
    .global an_decode_arm
    .type an_decode_arm, %function
/* void an_decode_arm(an_rec_t *r [r0], uint32_t word [r1], uint32_t pc [r2], int arm9 [r3]) */
an_decode_arm:
    push    {r4, r9, r10, r11, lr}
    mov     r4, r0
    mov     r0, r1
    mov     r1, r2
    cmp     r3, #0
    movne   r9, #1
    moveq   r9, #0
    bl      an_dec_arm_in
    pop     {r4, r9, r10, r11, pc}
    .size   an_decode_arm, .-an_decode_arm

    .section .text.an_dec_arm_in,"ax",%progbits
    .align 5
    .type an_dec_arm_in, %function
an_dec_arm_in:
    cmn     r0, #0x10000000         @ w >= 0xF0000000 (cond == 15)?
    bhs     .La_uncond
    lsr     r2, r0, #25
    and     r2, r2, #7              @ bits[27:25]
    mov     r3, #0                  @ default target = 0
    add     pc, pc, r2, lsl #2
    nop
    b       .La_cls0                @ 000: DP reg / Control / Mul / LoadStoreExtra
    b       .La_cls1                @ 001: DP imm / MSR imm / UNDEF
    b       .La_ldst_imm            @ 010: LDR / STR imm
    b       .La_ldst_reg            @ 011: LDR / STR reg / UNDEF
    b       .La_ldmstm              @ 100: LDM / STM
    b       .La_branch              @ 101: B / BL
    b       .La_cop                 @ 110: LDC / STC (AK_COP)
    b       .La_cls7                @ 111: SWI / MRC / MCR / CDP

    @ ---- 001: Data processing immediate ----
.La_cls1:
    and     r2, r0, #0x01900000
    cmp     r2, #0x01000000         @ bits[24:23]==10 && S==0?
    beq     .La_ctrl_imm
    lsr     r2, r0, #21
    and     r2, r2, #15             @ op
    and     ip, r2, #13
    cmp     ip, #13                 @ MOV(13) or MVN(15)?
    mov     r10, #0
    lsrne   ip, r0, #16
    andne   ip, ip, #15
    movne   r10, #1
    lslne   r10, r10, ip            @ reads Rn
    mov     r11, #0
    sub     ip, r2, #5
    cmp     ip, #2                  @ ADC(5), SBC(6), RSC(7)?
    orrls   r11, r11, #0x00020000   @ TESTS(AN_C)
    tst     r0, #0x00100000         @ S bit?
    bne     .La_dp_imm_s
    lsr     ip, r0, #12
    and     ip, ip, #15
    mov     r2, #0x10000
    orr     r10, r10, r2, lsl ip    @ WRITES(Rd)
    mov     r12, #K_ALU
    @ fall through to .La_finish!

    @ ---- Shared single epilogue ----
.La_finish:
    cmn     r0, #0x20000000         @ cond < 14 (w < 0xE0000000)?
    bcc     .La_cond
.La_finish_nc:
    cmp     r10, #0                 @ bit 31 = WRITES(PC)
    blt     .La_writes_pc
.La_store:
    add     r2, r1, #8              @ pc_value = pc + 8
    stmia   r4, {r0, r1, r2, r3, r10, r11, r12}
    bx      lr
.La_writes_pc:
    orr     r11, r11, #2            @ AF_BRANCH
    tst     r11, #4                 @ AF_DIRECT?
    orreq   r11, r11, #16           @ AF_INDIRECT
    add     r2, r1, #8
    stmia   r4, {r0, r1, r2, r3, r10, r11, r12}
    bx      lr
.La_cond:
    ldr     r3, .La_cond_mask       @ 0x0D961824 (hoisted: 0 load-use stall; r3 is always 0 here)
    lsr     r2, r0, #29             @ cond >> 1
    lsl     r2, r2, #2
    lsr     r3, r3, r2
    and     r3, r3, #15
    orr     r11, r11, #1            @ AF_COND
    orr     r11, r11, r3, lsl #16   @ TESTS(cond_flags)
    mov     r3, #0
    cmp     r10, #0                 @ bit 31 = WRITES(PC)
    blt     .La_writes_pc
    add     r2, r1, #8
    stmia   r4, {r0, r1, r2, r3, r10, r11, r12}
    bx      lr

.La_dp_imm_s:
    and     ip, r2, #7
    cmp     r2, #12
    rsbslo  ip, ip, #1              @ LO (CC) iff arith (2..7, 10..11)
    orrlo   r11, r11, #0x0F000000   @ SETS(NZCV)
    bhs     .La_dp_imm_log
.La_dp_s_rd:
    and     ip, r2, #12
    cmp     ip, #8                  @ TST..CMN?
    beq     .La_dp_s_done
    lsr     ip, r0, #12
    and     ip, ip, #15
    mov     r2, #0x10000
    orrs    r10, r10, r2, lsl ip    @ N set iff WRITES(PC)
    orrmi   r11, r11, #0x1F000000   @ SETS(ALL_FLAGS)
    orrmi   r11, r11, #0x0400       @ AF_SETS_PC_MODE
.La_dp_s_done:
    mov     r12, #K_ALU
    b       .La_finish
.La_dp_imm_log:
    tst     r0, #0x00000F00         @ rotate_imm != 0?
    orreq   r11, r11, #0x0C000000   @ SETS(NZ)
    orrne   r11, r11, #0x0E000000   @ SETS(NZ|C)
    b       .La_dp_s_rd

    @ ---- 000: Data processing register / Control / Mul / LoadStoreExtra ----
.La_cls0:
    and     r2, r0, #0x90
    cmp     r2, #0x90
    beq     .La_mul_ext
    and     r2, r0, #0x01900000
    cmp     r2, #0x01000000
    beq     .La_ctrl_reg
    lsr     r2, r0, #21
    and     r2, r2, #15             @ op
    and     ip, r0, #15
    mov     r10, #1
    lsl     r10, r10, ip            @ reads Rm
    mov     r11, #0
    and     ip, r2, #13
    cmp     ip, #13
    lsrne   ip, r0, #16
    andne   ip, ip, #15
    movne   r3, #1
    orrne   r10, r10, r3, lsl ip    @ reads Rn
    tst     r0, #0x10               @ shift by register?
    bne     .La_dp_shreg
    and     ip, r0, #0xFF0
    cmp     ip, #0x60               @ RRX?
    orreq   r11, r11, #0x00020000   @ TESTS(AN_C)
.La_dp_reg_c:
    mov     r3, #0
    sub     ip, r2, #5
    cmp     ip, #2
    orrls   r11, r11, #0x00020000   @ TESTS(AN_C)
    tst     r0, #0x00100000         @ S bit?
    bne     .La_dp_reg_s
    lsr     ip, r0, #12
    and     ip, ip, #15
    mov     r2, #0x10000
    orr     r10, r10, r2, lsl ip    @ WRITES(Rd)
    mov     r12, #K_ALU
    b       .La_finish
.La_dp_shreg:
    lsr     ip, r0, #8
    and     ip, ip, #15
    mov     r3, #1
    orr     r10, r10, r3, lsl ip    @ reads Rs
    b       .La_dp_reg_c
.La_dp_reg_s:
    and     ip, r2, #7
    cmp     r2, #12
    rsbslo  ip, ip, #1
    orrlo   r11, r11, #0x0F000000   @ SETS(NZCV)
    blo     .La_dp_s_rd
    tst     r0, #0x10               @ shift by reg?
    bne     .La_dp_reg_s_shreg
    tst     r0, #0xFF0              @ LSL #0 leaves C alone
    orreq   r11, r11, #0x0C000000   @ SETS(NZ)
    orrne   r11, r11, #0x0E000000   @ SETS(NZ|C)
    b       .La_dp_s_rd
.La_dp_reg_s_shreg:
    orr     r11, r11, #0x0E000000   @ SETS(NZ|C)
    orr     r11, r11, #0x00020000   @ TESTS(C): shift by 0 preserves C
    b       .La_dp_s_rd

    @ ---- 010: LDR / STR immediate ----
.La_ldst_imm:
    lsr     ip, r0, #16
    and     ip, ip, #15
    mov     r2, #1
    lsl     r2, r2, ip              @ base = 1 << Rn
    lsr     ip, r0, #12
    and     ip, ip, #15
    mov     r3, #1
    lsl     r3, r3, ip              @ rd = 1 << Rd
    tst     r0, #0x00100000         @ L_BIT
    orrne   r10, r2, r3, lsl #16    @ LDR: base | WRITES(rd)
    movne   r11, #0x20              @ AF_MEM_R
    movne   r12, #K_LDR
    orreq   r10, r2, r3             @ STR: base | rd
    moveq   r11, #0x40              @ AF_MEM_W
    moveq   r12, #K_STR
    and     r3, r0, #0x01200000     @ P | W
    cmp     r3, #0x01000000
    orrne   r10, r10, r2, lsl #16
    mov     r3, #0
    b       .La_finish

    @ ---- 011: LDR / STR register / UNDEF ----
.La_ldst_reg:
    tst     r0, #0x10
    bne     .La_undef
    lsr     ip, r0, #16
    and     ip, ip, #15
    mov     r2, #1
    lsl     r2, r2, ip              @ base
    lsr     ip, r0, #12
    and     ip, ip, #15
    mov     r3, #1
    lsl     r3, r3, ip              @ rd
    tst     r0, #0x00100000
    orrne   r10, r2, r3, lsl #16
    movne   r11, #0x20
    movne   r12, #K_LDR
    orreq   r10, r2, r3
    moveq   r11, #0x40
    moveq   r12, #K_STR
    and     r3, r0, #0x01200000
    cmp     r3, #0x01000000
    orrne   r10, r10, r2, lsl #16   @ writeback
    and     r3, r0, #15
    mov     r2, #1
    orr     r10, r10, r2, lsl r3    @ reads Rm
    and     r3, r0, #0xFF0
    cmp     r3, #0x60               @ RRX?
    orreq   r11, r11, #0x00020000
    mov     r3, #0
    b       .La_finish

    @ ---- 100: LDM / STM ----
.La_ldmstm:
    lsl     r10, r0, #16
    lsr     r10, r10, #16           @ list = w & 0xFFFF
    lsr     ip, r0, #16
    and     ip, ip, #15
    mov     r2, #1
    lsl     r2, r2, ip              @ base
    tst     r0, #0x00100000         @ L_BIT
    orrne   r10, r2, r10, lsl #16   @ LDM
    movne   r11, #0x20
    movne   r12, #K_LDM
    orreq   r10, r2, r10            @ STM
    moveq   r11, #0x40
    moveq   r12, #K_STM
    tst     r0, #0x00200000         @ W_BIT
    orrne   r10, r10, r2, lsl #16
    tst     r0, #0x00400000         @ S_BIT
    beq     .La_finish
    tst     r0, #0x00100000         @ L && (list & PC)?
    tstne   r0, #0x8000
    orrne   r11, r11, #0x1F000000   @ SETS(ALL_FLAGS)
    orrne   r11, r11, #0x0400       @ AF_SETS_PC_MODE
    orreq   r11, r11, #0x1000       @ AF_USER_REGS
    b       .La_finish

    @ ---- 101: B / BL ----
.La_branch:
    add     r2, r1, #8              @ pc_value
    lsl     r3, r0, #8
    add     r3, r2, r3, asr #6      @ target = pc_value + branch_offset(w)
    tst     r0, #0x01000000         @ L bit
    movne   r10, #0xC0000000        @ WRITES(LR|PC)
    movne   r11, #14                @ AF_BRANCH | AF_DIRECT | AF_LINK
    movne   r12, #K_BL
    moveq   r10, #0x80000000        @ WRITES(PC)
    moveq   r11, #6                 @ AF_BRANCH | AF_DIRECT
    moveq   r12, #K_B
    cmn     r0, #0x20000000         @ unconditional?
    bcc     .La_br_cond
    stmia   r4, {r0, r1, r2, r3, r10, r11, r12}
    bx      lr
.La_br_cond:
    ldr     r2, .La_cond_mask
    lsr     ip, r0, #29
    lsl     ip, ip, #2
    lsr     r2, r2, ip
    and     r2, r2, #15
    orr     r11, r11, #1            @ AF_COND
    orr     r11, r11, r2, lsl #16
    tst     r0, #0x01000000
    movne   r12, #K_BL
    moveq   r12, #K_B
    add     r2, r1, #8
    stmia   r4, {r0, r1, r2, r3, r10, r11, r12}
    bx      lr

    @ ---- 000 with bits[7:4] = 1xx1: Multiply / SWP / Halfword / Doubleword ----
.La_mul_ext:
    tst     r0, #0x01000000         @ P_BIT
    tsteq   r0, #0x60               @ or bits[6:5] != 0
    beq     .La_mul
    lsr     ip, r0, #16
    and     ip, ip, #15
    mov     r2, #1
    lsl     r2, r2, ip              @ base = 1 << Rn
    lsr     ip, r0, #12
    and     ip, ip, #15
    mov     r3, #1
    lsl     r3, r3, ip              @ rd = 1 << Rd
    tst     r0, #0x60
    beq     .La_swp
    tst     r0, #0x00100000         @ L_BIT
    bne     .La_lse_load
    tst     r0, #0x40               @ signed store slot = LDRD/STRD
    beq     .La_lse_str
    tst     r9, #1                  @ ARMv5TE only
    beq     .La_undef_r3
    tst     r0, #0x1000             @ Rd must be even
    bne     .La_undef_r3
    orr     r3, r3, r3, lsl #1      @ rd |= rd << 1
    tst     r0, #0x20               @ 0 = LDRD, 1 = STRD
    bne     .La_lse_strd
    mov     r11, #0x20              @ AF_MEM_R
    orr     r10, r2, r3, lsl #16    @ base | WRITES(rd)
    mov     r12, #K_LDRD
    b       .La_lse_fin
.La_lse_load:
    mov     r11, #0x20              @ AF_MEM_R
    orr     r10, r2, r3, lsl #16    @ base | WRITES(rd)
    mov     r12, #K_LDR
    b       .La_lse_fin
.La_lse_str:
    mov     r11, #0x40              @ AF_MEM_W
    orr     r10, r2, r3             @ base | rd
    mov     r12, #K_STR
    b       .La_lse_fin
.La_lse_strd:
    mov     r11, #0x40              @ AF_MEM_W
    orr     r10, r2, r3             @ base | rd
    mov     r12, #K_STRD
.La_lse_fin:
    and     r3, r0, #0x01200000     @ P | W
    cmp     r3, #0x01000000
    orrne   r10, r10, r2, lsl #16   @ writeback: writes Rn
    tst     r0, #0x00400000         @ I bit: 0 = reg offset Rm
    andeq   r3, r0, #15
    moveq   r2, #1
    orreq   r10, r10, r2, lsl r3    @ reads Rm (r2 dead after)
    mov     r3, #0
    b       .La_finish

.La_swp:
    tst     r0, #0x00B00000
    tsteq   r0, #0x00000F00
    bne     .La_undef_r3
    and     ip, r0, #15
    mov     r11, #1
    orr     r10, r2, r11, lsl ip    @ base | Rm
    orr     r10, r10, r3, lsl #16   @ | WRITES(rd)
    mov     r3, #0
    mov     r11, #0x60              @ AF_MEM_R | AF_MEM_W
    mov     r12, #K_SWP
    b       .La_finish
.La_undef_r3:
    mov     r3, #0
    b       .La_undef

.La_mul:
    and     ip, r0, #0x00C00000
    cmp     ip, #0x00400000         @ UMAAL / unallocated
    beq     .La_undef
    tst     r0, #0x00100000         @ S_BIT
    movne   r11, #0x0C000000        @ SETS(NZ)
    moveq   r11, #0
    and     ip, r0, #15
    mov     r2, #1
    lsl     r10, r2, ip             @ Rm
    lsr     ip, r0, #8
    and     ip, ip, #15
    orr     r10, r10, r2, lsl ip    @ | Rs
    lsr     ip, r0, #16
    and     ip, ip, #15
    lsl     r3, r2, ip              @ high = reg(w, 16)
    orr     r10, r10, r3, lsl #16   @ | WRITES(high)
    lsr     ip, r0, #12
    and     ip, ip, #15
    lsl     r2, r2, ip              @ low = reg(w, 12)
    tst     r0, #0x00800000         @ long multiply?
    bne     .La_mull
    tst     r0, #0x00200000         @ accumulate?
    orrne   r10, r10, r2            @ reads low
    mov     r3, #0
    mov     r12, #K_MUL
    b       .La_finish
.La_mull:
    orr     r10, r10, r2, lsl #16   @ WRITES(low)
    tst     r0, #0x00200000         @ accumulate?
    orrne   r10, r10, r3            @ reads high
    orrne   r10, r10, r2            @ reads low
    mov     r3, #0
    mov     r12, #K_MULL
    b       .La_finish

    @ ---- Control / Misc (bits[24:23]=10, S=0) ----
.La_ctrl_imm:
    tst     r0, #0x00200000         @ op1 & 1 -> MSR imm
    beq     .La_undef
    mov     r10, #0
    b       .La_msr_flags

.La_ctrl_reg:
    and     r2, r0, #0x00600000     @ op1 << 21
    and     ip, r0, #0xF0           @ op2 << 4
    cmp     ip, #0x10
    cmpeq   r2, #0x00200000         @ BX (op2=1, op1=1) - hottest control op!
    beq     .La_bx
    cmp     ip, #0                  @ op2 == 0: MRS / MSR reg
    beq     .La_mrs_msr
    tst     r9, #1                  @ ARMv5TE only for everything below
    beq     .La_undef
    tst     ip, #0x80               @ op2 & 8: DSP multiplies (1yx0)
    bne     .La_dspmul
    cmp     ip, #0x50               @ QADD/QSUB/QDADD/QDSUB
    beq     .La_qarith
    cmp     ip, #0x10
    cmpeq   r2, #0x00600000         @ CLZ (op2=1, op1=3)
    beq     .La_clz
    cmp     ip, #0x30
    cmpeq   r2, #0x00200000         @ BLX(2) (op2=3, op1=1)
    beq     .La_blx_reg
    cmp     ip, #0x70
    cmpeq   r2, #0x00200000         @ BKPT (op2=7, op1=1)
    bne     .La_undef
    mov     r10, #0
    mov     r11, #0x80              @ AF_SYSTEM
    mov     r12, #K_BKPT
    b       .La_finish

.La_bx:
    mvn     ip, r0
    tst     ip, #0x000FF000
    tsteq   ip, #0x00000F00
    bne     .La_undef
    and     ip, r0, #15
    mov     r10, #1
    lsl     r10, r10, ip
    orr     r10, r10, #0x80000000   @ Rm | WRITES(PC)
    mov     r11, #0
    mov     r12, #K_BX
    b       .La_finish

.La_blx_reg:
    mvn     ip, r0
    tst     ip, #0x000FF000
    tsteq   ip, #0x00000F00
    bne     .La_undef
    and     ip, r0, #15
    mov     r10, #1
    lsl     r10, r10, ip
    orr     r10, r10, #0xC0000000   @ Rm | WRITES(LR|PC)
    mov     r11, #8                 @ AF_LINK
    mov     r12, #K_BLX_REG
    b       .La_finish

.La_mrs_msr:
    tst     r0, #0x00200000         @ op1 & 1: 1=MSR, 0=MRS
    beq     .La_mrs
    and     ip, r0, #15
    mov     r10, #1
    lsl     r10, r10, ip            @ reads Rm
.La_msr_flags:
    mov     r11, #0x80              @ AF_SYSTEM
    and     ip, r0, #0x00480000
    cmp     ip, #0x00080000         @ R==0 && field f?
    orreq   r11, r11, #0x1F000000   @ SETS(ALL_FLAGS)
    mov     r12, #K_MSR
    b       .La_finish

.La_mrs:
    lsr     ip, r0, #12
    and     ip, ip, #15
    mov     r10, #0x10000
    lsl     r10, r10, ip            @ WRITES(Rd)
    mov     r11, #0x001F0000        @ TESTS(ALL_FLAGS)
    orr     r11, r11, #0x80         @ AF_SYSTEM
    mov     r12, #K_MRS
    b       .La_finish

.La_dspmul:
    and     ip, r0, #15
    mov     r11, #1
    lsl     r10, r11, ip            @ Rm
    lsr     ip, r0, #8
    and     ip, ip, #15
    orr     r10, r10, r11, lsl ip   @ | Rs
    lsr     ip, r0, #16
    and     ip, ip, #15
    lsl     r3, r11, ip             @ high = reg(w, 16)
    orr     r10, r10, r3, lsl #16   @ | WRITES(high)
    lsr     ip, r0, #12
    and     ip, ip, #15
    lsl     ip, r11, ip             @ low = reg(w, 12)
    mov     r11, #0
    cmp     r2, #0x00400000         @ op == 2 (SMLALxy)?
    beq     .La_dsp_smlal
    cmp     r2, #0                  @ op == 0 (SMLAxy)?
    beq     .La_dsp_q
    cmp     r2, #0x00200000         @ op == 1 && !(w & 0x20) (SMLAWy)?
    tsteq   r0, #0x20
    bne     .La_dsp_done
.La_dsp_q:
    orr     r10, r10, ip            @ reads low
    mov     r11, #0x10000000        @ SETS(AN_Q)
    orr     r11, r11, #0x00100000   @ TESTS(AN_Q)
.La_dsp_done:
    mov     r3, #0
    mov     r12, #K_DSPMUL
    b       .La_finish
.La_dsp_smlal:
    orr     r10, r10, r3            @ reads high
    orr     r10, r10, ip            @ reads low
    orr     r10, r10, ip, lsl #16   @ WRITES(low)
    b       .La_dsp_done

.La_qarith:
    and     ip, r0, #15
    mov     r2, #1
    lsl     r10, r2, ip             @ Rm
    lsr     ip, r0, #16
    and     ip, ip, #15
    orr     r10, r10, r2, lsl ip    @ | Rn
    lsr     ip, r0, #12
    and     ip, ip, #15
    mov     r2, #0x10000
    orr     r10, r10, r2, lsl ip    @ | WRITES(Rd)
    mov     r11, #0x10000000
    orr     r11, r11, #0x00100000   @ TESTS(Q) | SETS(Q)
    mov     r12, #K_QARITH
    b       .La_finish

.La_clz:
    and     ip, r0, #15
    mov     r2, #1
    lsl     r10, r2, ip             @ Rm
    lsr     ip, r0, #12
    and     ip, ip, #15
    mov     r2, #0x10000
    orr     r10, r10, r2, lsl ip    @ | WRITES(Rd)
    mov     r11, #0
    mov     r12, #K_CLZ
    b       .La_finish

    @ ---- 110 / 111: Coprocessor & SWI ----
.La_cls7:
    tst     r0, #0x01000000         @ SWI?
    bne     .La_swi
    tst     r9, #1                  @ ARMv5TE cp15 MRC/MCR?
    beq     .La_cop
    and     ip, r0, #0x0F10
    cmp     ip, #0x0F10
    bne     .La_cop
    mov     r11, #0x80              @ AF_SYSTEM
    tst     r0, #0x00100000         @ L_BIT: 1=MRC, 0=MCR
    bne     .La_mrc
    lsr     ip, r0, #12
    and     ip, ip, #15
    mov     r10, #1
    lsl     r10, r10, ip            @ reads Rd
    mov     r12, #K_MCR
    b       .La_finish
.La_mrc:
    and     ip, r0, #0xF000
    cmp     ip, #0xF000             @ MRC to r15 -> sets NZCV, no reg write!
    moveq   r10, #0
    orreq   r11, r11, #0x0F000000   @ SETS(NZCV)
    lsrne   ip, ip, #12
    movne   r10, #0x10000
    lslne   r10, r10, ip            @ WRITES(Rd)
    mov     r12, #K_MRC
    b       .La_finish
.La_swi:
    mov     r10, #0x000F0000
    orr     r10, r10, #0x000F       @ reads+writes r0..r3
    mov     r11, #0x80              @ AF_SYSTEM
    mov     r12, #K_SWI
    b       .La_finish
.La_cop:
    mov     r10, #0
    mov     r11, #0x80              @ AF_SYSTEM
    mov     r12, #K_COP
    b       .La_finish

    @ ---- Undefined (cond < 15) ----
.La_undef:
    mov     r10, #0
    mov     r11, #0x80              @ AF_SYSTEM
    mov     r12, #K_UNDEF
    b       .La_finish

    @ ---- Unconditional (cond == 15, w >= 0xF0000000) ----
.La_uncond:
    add     r2, r1, #8              @ pc_value
    tst     r9, #1                  @ ARMv5TE?
    beq     .La_undef_uc
    and     ip, r0, #0x0E000000
    cmp     ip, #0x0A000000         @ BLX(1)?
    bne     .La_undef_uc
    lsl     r3, r0, #8
    add     r3, r2, r3, asr #6
    lsr     ip, r0, #23
    and     ip, ip, #2
    add     r3, r3, ip
    orr     r3, r3, #1              @ target (Thumb)
    mov     r10, #0xC0000000        @ WRITES(LR|PC)
    mov     r11, #14                @ AF_BRANCH | AF_DIRECT | AF_LINK
    mov     r12, #K_BLX_IMM
    stmia   r4, {r0, r1, r2, r3, r10, r11, r12}
    bx      lr
.La_undef_uc:
    mov     r3, #0
    mov     r10, #0
    mov     r11, #0x80              @ AF_SYSTEM
    mov     r12, #K_UNDEF
    stmia   r4, {r0, r1, r2, r3, r10, r11, r12}
    bx      lr

.La_cond_mask:
    .word   0x0D961824
    .size   an_dec_arm_in, .-an_dec_arm_in


    @ =========================================================================
    @ Fused 0-push leaf Thumb decoder:
    @   Decodes 16-bit Thumb halfword directly into BOTH ARM word and an_rec_t!
    @   Zero calls to thumb_to_arm, an_decode_word, an_decode_rare, join_halves!
    @   In:  r4 = an_rec_t *r, r0 = hw, r1 = pc, r9[0] = v5, r9[1] = prev_bl_prefix
    @   Out: stores [r4+0..27] via one stmia; r3 = target, r11 = flags; updates r9[1]
    @   Clobbers: r0, r2, r3, r10, r11, r12 (preserves r1, r4..r8, r9 except bit 1!)
    @ =========================================================================
    .section .text.an_decode_thumb,"ax",%progbits
    .align 5
    .global an_decode_thumb
    .type an_decode_thumb, %function
/* void an_decode_thumb(an_rec_t *r [r0], uint32_t hw [r1], uint32_t pc [r2], int arm9 [r3]) */
an_decode_thumb:
    push    {r4, r9, r10, r11, lr}
    mov     r4, r0
    mov     r0, r1
    mov     r1, r2
    cmp     r3, #0
    movne   r9, #1                  @ v5, bit 1 (prev_bl_prefix) = 0!
    moveq   r9, #0
    bl      an_dec_thumb_in
    pop     {r4, r9, r10, r11, pc}
    .size   an_decode_thumb, .-an_decode_thumb

    .section .text.an_dec_thumb_in,"ax",%progbits
    .align 5
    .type an_dec_thumb_in, %function
an_dec_thumb_in:
    lsl     r12, r0, #16
    lsr     r12, r12, #16           @ r12 = hw & 0xFFFF (preserved throughout!)
    lsr     r2, r12, #11            @ line = 0..31
    mov     r3, #0                  @ default target = 0
    add     pc, pc, r2, lsl #2
    nop
    b       .Lt_sh                  @ 0x00 LSLS #imm5
    b       .Lt_sh                  @ 0x01 LSRS #imm5
    b       .Lt_sh                  @ 0x02 ASRS #imm5
    b       .Lt_addsub3             @ 0x03 ADDS/SUBS 3-op
    b       .Lt_movs8               @ 0x04 MOVS #imm8
    b       .Lt_cmp8                @ 0x05 CMP #imm8
    b       .Lt_addsub8             @ 0x06 ADDS #imm8
    b       .Lt_addsub8             @ 0x07 SUBS #imm8
    b       .Lt_dp08                @ 0x08 DP reg / Special DP
    b       .Lt_ldr_pc              @ 0x09 LDR [PC, #imm8*4]
    b       .Lt_ldst_reg            @ 0x0A STR/H/B/LDRSB reg
    b       .Lt_ldst_reg            @ 0x0B LDR/H/B/LDRSH reg
    b       .Lt_ldst_w              @ 0x0C STR [Rn, #imm5*4]
    b       .Lt_ldst_w              @ 0x0D LDR [Rn, #imm5*4]
    b       .Lt_ldst_b              @ 0x0E STRB [Rn, #imm5]
    b       .Lt_ldst_b              @ 0x0F LDRB [Rn, #imm5]
    b       .Lt_ldst_h              @ 0x10 STRH [Rn, #imm5*2]
    b       .Lt_ldst_h              @ 0x11 LDRH [Rn, #imm5*2]
    b       .Lt_ldst_sp             @ 0x12 STR [SP, #imm8*4]
    b       .Lt_ldst_sp             @ 0x13 LDR [SP, #imm8*4]
    b       .Lt_add_pcsp            @ 0x14 ADD Rd, PC, #imm8*4
    b       .Lt_add_pcsp            @ 0x15 ADD Rd, SP, #imm8*4
    b       .Lt_misc_lo             @ 0x16 ADD/SUB SP, PUSH, UNDEF
    b       .Lt_misc_hi             @ 0x17 POP, BKPT, UNDEF
    b       .Lt_stmia               @ 0x18 STMIA
    b       .Lt_ldmia               @ 0x19 LDMIA
    b       .Lt_bcond               @ 0x1A B<cond 0..7>
    b       .Lt_bcond_hi            @ 0x1B B<cond 8..13>, UNDEF, SWI
    b       .Lt_b11                 @ 0x1C B imm11
    b       .Lt_blx_suf             @ 0x1D BLX suffix / UNDEF
    b       .Lt_bl_pre              @ 0x1E BL prefix
    b       .Lt_bl_suf              @ 0x1F BL suffix

    @ ---- Shared epilogue for all Thumb ops except BL prefix & aligned-PC ----
.Lt_store:
    add     r2, r1, #4              @ pc_value = pc + 4
    bic     r9, r9, #2              @ clear prev_bl_prefix
    stmia   r4, {r0, r1, r2, r3, r10, r11, r12}
    bx      lr

    @ ---- 0x0C/0x0D: STR / LDR Rd, [Rn, #imm5*4] ----
.Lt_ldst_w:
    and     r2, r12, #0x38          @ Rn<<3
    and     r0, r12, #7             @ Rd
    mov     r11, #1
    lsr     r10, r2, #3
    lsl     r10, r11, r10           @ base = 1<<Rn
    lsl     r11, r11, r0            @ rd = 1<<Rd
    and     r3, r12, #0x7C0
    lsl     r0, r0, #12
    orr     r0, r0, r2, lsl #13
    orr     r0, r0, r3, lsr #4
    orr     r0, r0, #0xE5000000
    mov     r3, #0
    tst     r12, #0x800             @ L bit
    orrne   r0, r0, #0x00900000
    orrne   r10, r10, r11, lsl #16  @ LDR: base | WRITES(rd)
    movne   r11, #0x0820            @ AF_THUMB | AF_MEM_R
    orrne   r12, r12, #K_LDR
    orreq   r0, r0, #0x00800000
    orreq   r10, r10, r11           @ STR: base | rd
    moveq   r11, #0x0840            @ AF_THUMB | AF_MEM_W
    orreq   r12, r12, #K_STR
    b       .Lt_store

    @ ---- 0x04: MOVS Rd, #imm8 ----
.Lt_movs8:
    lsr     r2, r12, #8
    and     r2, r2, #7              @ Rd
    and     r0, r12, #0xFF
    orr     r0, r0, r2, lsl #12
    orr     r0, r0, #0xE3000000
    orr     r0, r0, #0x00B00000
    mov     r10, #0x10000
    lsl     r10, r10, r2            @ WRITES(Rd)
    mov     r11, #0x0C000000        @ SETS(NZ)
    orr     r11, r11, #0x0800       @ AF_THUMB  (K_ALU == 0!)
    b       .Lt_store

    @ ---- 0x00..0x02: LSLS / LSRS / ASRS Rd, Rm, #imm5 ----
.Lt_sh:
    and     r0, r12, #7             @ Rd
    mov     r10, #0x10000
    lsl     r10, r10, r0            @ WRITES(Rd)
    lsr     r3, r12, #3
    and     r3, r3, #7              @ Rm
    mov     r11, #1
    orr     r10, r10, r11, lsl r3   @ reads Rm
    lsl     r0, r0, #12
    orr     r0, r0, r3              @ Rd<<12 | Rm
    and     r3, r12, #0x7C0         @ imm5<<6
    orr     r0, r0, r3, lsl #1      @ | imm5<<7
    orr     r0, r0, r2, lsl #5      @ | shift_type<<5
    orr     r0, r0, #0xE1000000
    orr     r0, r0, #0x00B00000
    orrs    r2, r2, r3              @ zero iff LSLS #0 (line==0 && imm5==0)!
    moveq   r11, #0x0C000000        @ SETS(NZ)
    movne   r11, #0x0E000000        @ SETS(NZ|C)
    orr     r11, r11, #0x0800       @ AF_THUMB
    mov     r3, #0
    b       .Lt_store

    @ ---- 0x1E: BL / BLX prefix (sets r9[1] = prev_bl_prefix!) ----
.Lt_bl_pre:
    mov     r0, #0xE6000000
    orr     r0, r0, #0x10
    orr     r0, r0, r12, lsl #5
    mov     r10, #0x40000000        @ WRITES(LR)
    mov     r11, #0x0800            @ AF_THUMB
    orr     r12, r12, #K_BL_PREFIX
    add     r2, r1, #4
    orr     r9, r9, #2              @ remember BL prefix for next halfword!
    stmia   r4, {r0, r1, r2, r3, r10, r11, r12}
    bx      lr

    @ ---- 0x1F: BL suffix (fuses inline if r9[1] set!) ----
.Lt_bl_suf:
    mov     r0, #0xE6000000
    orr     r0, r0, #0x10
    orr     r0, r0, r12, lsl #5
    tst     r9, #2                  @ immediately after BL prefix?
    bne     .Lt_bl_fuse
.Lt_bl_unfused:
    mov     r10, #0xC0000000
    orr     r10, r10, #0x4000       @ reads LR | WRITES(LR|PC)
    mov     r11, #0x0800
    orr     r11, r11, #0x1A         @ AF_THUMB | AF_BRANCH | AF_LINK | AF_INDIRECT
    orr     r12, r12, #K_BL_SUFFIX
    b       .Lt_store
.Lt_bl_fuse:
    ldrh    r2, [r4, #-12]          @ r[-1].flags
    orr     r2, r2, #0x0200         @ AF_FUSED_HEAD
    strh    r2, [r4, #-12]
    ldr     r3, [r4, #-24]          @ r[-1].pc_value
    ldrh    r2, [r4, #-8]           @ r[-1].hw
    lsl     r2, r2, #21
    add     r3, r3, r2, asr #9      @ + sext11(prefix) << 12
    lsl     r2, r12, #21
    lsr     r2, r2, #20             @ + (hw & 0x7FF) * 2
    add     r3, r3, r2
    tst     r12, #0x1000            @ H=11 (BL) vs H=01 (BLX)
    orrne   r3, r3, #1
    orrne   r12, r12, #K_BL
    biceq   r3, r3, #3
    orreq   r12, r12, #K_BLX_IMM
    mov     r10, #0xC0000000        @ reads 0 | WRITES(LR|PC)
    mov     r11, #0x0900
    orr     r11, r11, #0x0E         @ AF_THUMB | AF_FUSED | AF_LINK | AF_DIRECT | AF_BRANCH
    b       .Lt_store

    @ ---- 0x1D: BLX(1) suffix / UNDEF ----
.Lt_blx_suf:
    tst     r12, #1                 @ odd -> UNDEF
    bne     .Lt_udf
    mov     r0, #0xE6000000
    orr     r0, r0, #0x10
    orr     r0, r0, r12, lsl #5
    tst     r9, #1                  @ ARMv5TE only
    beq     .Lt_udf_keepw
    tst     r9, #2                  @ immediately after BL prefix?
    bne     .Lt_bl_fuse
    b       .Lt_bl_unfused

    @ ---- 0x05: CMP Rn, #imm8 ----
.Lt_cmp8:
    lsr     r2, r12, #8
    and     r2, r2, #7
    and     r0, r12, #0xFF
    orr     r0, r0, r2, lsl #16
    orr     r0, r0, #0xE3000000
    orr     r0, r0, #0x00500000
    mov     r10, #1
    lsl     r10, r10, r2            @ reads Rn
    mov     r11, #0x0F000000        @ SETS(NZCV)
    orr     r11, r11, #0x0800
    b       .Lt_store

    @ ---- 0x06/0x07: ADDS / SUBS Rd, Rd, #imm8 ----
.Lt_addsub8:
    lsr     r2, r12, #8
    and     r2, r2, #7
    and     r0, r12, #0xFF
    orr     r0, r0, r2, lsl #16
    orr     r0, r0, r2, lsl #12
    orr     r0, r0, #0xE2000000
    tst     r12, #0x800
    orreq   r0, r0, #0x00900000     @ ADDS
    orrne   r0, r0, #0x00500000     @ SUBS
    mov     r10, #0x10000
    orr     r10, r10, #1
    lsl     r10, r10, r2            @ reads Rd | WRITES(Rd)
    mov     r11, #0x0F000000        @ SETS(NZCV)
    orr     r11, r11, #0x0800
    b       .Lt_store

    @ ---- 0x03: ADDS / SUBS Rd, Rn, Rm/imm3 ----
.Lt_addsub3:
    and     r0, r12, #7             @ Rd
    lsr     r2, r12, #3
    and     r2, r2, #7              @ Rn
    lsr     r3, r12, #6
    and     r3, r3, #7              @ Rm / imm3
    mov     r10, #0x10000
    lsl     r10, r10, r0            @ WRITES(Rd)
    mov     r11, #1
    orr     r10, r10, r11, lsl r2   @ reads Rn
    lsl     r0, r0, #12
    orr     r0, r0, r2, lsl #16
    orr     r0, r0, r3
    orr     r0, r0, #0xE0000000
    tst     r12, #0x200
    orreq   r0, r0, #0x00900000     @ ADDS
    orrne   r0, r0, #0x00500000     @ SUBS
    tst     r12, #0x400             @ imm3?
    orrne   r0, r0, #0x02000000
    orreq   r10, r10, r11, lsl r3   @ reg form reads Rm
    mov     r3, #0
    mov     r11, #0x0F000000        @ SETS(NZCV)
    orr     r11, r11, #0x0800
    b       .Lt_store

    @ ---- 0x1A: B<cond 0..7> ----
.Lt_bcond:
    and     r2, r12, #0x700         @ cond<<8
    lsl     r0, r12, #24
    asr     r0, r0, #24             @ sext8
    add     r3, r1, #4
    add     r3, r3, r0, lsl #1
    orr     r3, r3, #1              @ target (Thumb)
    bic     r0, r0, #0xFF000000
    orr     r0, r0, #0x0A000000
    orr     r0, r0, r2, lsl #20     @ cond<<28
    lsr     r2, r2, #9              @ cond>>1
    lsl     r2, r2, #2
    ldr     r11, .Lt_cond_mask
    lsr     r11, r11, r2
    and     r11, r11, #15
    lsl     r11, r11, #16
    orr     r11, r11, #0x0800
    orr     r11, r11, #7            @ AF_THUMB | AF_DIRECT | AF_BRANCH | AF_COND
    mov     r10, #0x80000000        @ WRITES(PC)
    orr     r12, r12, #K_B
    b       .Lt_store

    @ ---- 0x1B: B<cond 8..13>, UNDEF (0xDE), SWI (0xDF) ----
.Lt_bcond_hi:
    and     r2, r12, #0xF00
    cmp     r2, #0xE00
    bhs     .Lt_swi_udf
    lsl     r0, r12, #24
    asr     r0, r0, #24
    add     r3, r1, #4
    add     r3, r3, r0, lsl #1
    orr     r3, r3, #1
    bic     r0, r0, #0xFF000000
    orr     r0, r0, #0x0A000000
    orr     r0, r0, r2, lsl #20
    lsr     r2, r2, #9
    lsl     r2, r2, #2
    ldr     r11, .Lt_cond_mask
    lsr     r11, r11, r2
    and     r11, r11, #15
    lsl     r11, r11, #16
    orr     r11, r11, #0x0800
    orr     r11, r11, #7
    mov     r10, #0x80000000
    orr     r12, r12, #K_B
    b       .Lt_store

.Lt_swi_udf:
    cmp     r2, #0xF00
    bne     .Lt_udf
    and     r0, r12, #0xFF
    lsl     r0, r0, #16
    orr     r0, r0, #0xEF000000
    mov     r10, #0x000F0000
    orr     r10, r10, #0x000F
    mov     r11, #0x0880            @ AF_THUMB | AF_SYSTEM
    orr     r12, r12, #K_SWI
    b       .Lt_store

    @ ---- 0x1C: B imm11 ----
.Lt_b11:
    lsl     r0, r12, #21
    asr     r0, r0, #21             @ sext11
    add     r3, r1, #4
    add     r3, r3, r0, lsl #1
    orr     r3, r3, #1
    bic     r0, r0, #0xFF000000
    orr     r0, r0, #0xEA000000
    mov     r10, #0x80000000
    mov     r11, #0x0800
    orr     r11, r11, #6            @ AF_THUMB | AF_DIRECT | AF_BRANCH
    orr     r12, r12, #K_B
    b       .Lt_store

    @ ---- 0x09: LDR Rd, [PC, #imm8*4]  (pc_value = (pc + 4) & ~2!) ----
.Lt_ldr_pc:
    lsr     r2, r12, #8
    and     r2, r2, #7              @ Rd
    and     r0, r12, #0xFF
    lsl     r0, r0, #2
    orr     r0, r0, r2, lsl #12
    orr     r0, r0, #0xE5000000
    orr     r0, r0, #0x009F0000
    mov     r10, #0x10000
    lsl     r10, r10, r2            @ WRITES(Rd)
    orr     r10, r10, #0x8000       @ reads PC
    mov     r11, #0x0820            @ AF_THUMB | AF_MEM_R
    orr     r12, r12, #K_LDR
    add     r2, r1, #4
    bic     r2, r2, #2              @ aligned PC!
    bic     r9, r9, #2
    stmia   r4, {r0, r1, r2, r3, r10, r11, r12}
    bx      lr

    @ ---- 0x12/0x13: STR / LDR Rd, [SP, #imm8*4] ----
.Lt_ldst_sp:
    lsr     r2, r12, #8
    and     r2, r2, #7              @ Rd
    and     r0, r12, #0xFF
    lsl     r0, r0, #2
    orr     r0, r0, r2, lsl #12
    orr     r0, r0, #0xE5000000
    orr     r0, r0, #0x000D0000
    mov     r11, #1
    lsl     r11, r11, r2            @ rd
    mov     r10, #0x2000            @ reads SP
    tst     r12, #0x800
    orrne   r0, r0, #0x00900000
    orrne   r10, r10, r11, lsl #16  @ WRITES(rd)
    movne   r11, #0x0820
    orrne   r12, r12, #K_LDR
    orreq   r0, r0, #0x00800000
    orreq   r10, r10, r11           @ reads rd
    moveq   r11, #0x0840
    orreq   r12, r12, #K_STR
    b       .Lt_store

    @ ---- 0x08: DP register (0x4000..0x43FF) & Special DP (0x4400..0x47FF) ----
.Lt_dp08:
    tst     r12, #0x400
    bne     .Lt_spec_dp
    lsr     r2, r12, #6
    and     r2, r2, #15             @ op
    and     r0, r12, #7             @ Rd
    lsr     r3, r12, #3
    and     r3, r3, #7              @ Rm
    mov     r11, #1
    lsl     r10, r11, r3            @ reads Rm
    lsl     r11, r11, r0            @ rd_mask = 1<<Rd
    mov     r3, #0x2200
    orr     r3, r3, #0x9C
    mov     r3, r3, lsr r2
    tst     r3, #1
    bne     .Lt_dp_rare
    @ Standard DP ops: AND(0), EOR(1), ADC(5), SBC(6), TST(8), CMP(10), CMN(11), ORR(12), BIC(14), MVN(15)
    lsr     r3, r12, #3
    and     r3, r3, #7              @ Rm
    orr     r3, r3, r2, lsl #21
    orr     r3, r3, #0xE0000000
    orr     r3, r3, #0x00100000     @ 0xE0100000 | op<<21 | Rm
    cmp     r2, #15                 @ MVN does not read Rn
    orrne   r3, r3, r0, lsl #16     @ Rn = Rd
    orrne   r10, r10, r11           @ reads Rd
    and     r11, r2, #12
    cmp     r11, #8                 @ TST/CMP/CMN do not write Rd
    orrne   r3, r3, r0, lsl #12
    movne   r11, #0x10000
    orrne   r10, r10, r11, lsl r0   @ WRITES(Rd)
    mov     r0, r3
    mov     r3, #0
    @ Flags: ADC(5)/SBC(6) -> NZCV+TESTS(C); CMP(10)/CMN(11) -> NZCV; rest -> NZ
    and     r11, r2, #7
    cmp     r2, #12
    rsbslo  r11, r11, #1            @ LO iff arith (5,6,10,11)
    movlo   r11, #0x0F000000
    movhs   r11, #0x0C000000
    sub     r2, r2, #5
    cmp     r2, #1                  @ ADC(5) or SBC(6)?
    orrls   r11, r11, #0x00020000   @ TESTS(C)
    orr     r11, r11, #0x0800       @ AF_THUMB
    b       .Lt_store

.Lt_dp_rare:
    @ r0 = Rd, r2 = op (2,3,4,7,9,13), r10 = 1<<Rm, r11 = 1<<Rd
    lsr     r3, r12, #3
    and     r3, r3, #7              @ Rm
    cmp     r2, #9                  @ NEG
    beq     .Lt_dp_neg
    cmp     r2, #13                 @ MUL
    beq     .Lt_dp_mul
    @ LSL(2), LSR(3), ASR(4), ROR(7)
    orr     r10, r10, r11           @ reads Rd | Rm
    orr     r10, r10, r11, lsl #16  @ WRITES(Rd)
    cmp     r2, #7
    moveq   r2, #3
    subne   r2, r2, #2
    orr     r0, r0, r0, lsl #12     @ Rd<<12 | Rd
    orr     r0, r0, r3, lsl #8      @ | Rm<<8
    orr     r0, r0, r2, lsl #5      @ | sh<<5
    orr     r0, r0, #0xE1000000
    orr     r0, r0, #0x00B00000
    orr     r0, r0, #0x10
    mov     r3, #0
    mov     r11, #0x0E000000        @ SETS(NZ|C)
    orr     r11, r11, #0x00020000   @ TESTS(C)
    orr     r11, r11, #0x0800
    b       .Lt_store
.Lt_dp_neg:
    orr     r10, r10, r11, lsl #16  @ reads Rm | WRITES(Rd)
    lsl     r0, r0, #12
    orr     r0, r0, r3, lsl #16
    orr     r0, r0, #0xE2000000
    orr     r0, r0, #0x00700000
    mov     r3, #0
    mov     r11, #0x0F000000
    orr     r11, r11, #0x0800
    b       .Lt_store
.Lt_dp_mul:
    orr     r10, r10, r11           @ reads Rd | Rm
    orr     r10, r10, r11, lsl #16  @ WRITES(Rd)
    lsl     r2, r0, #16
    orr     r0, r2, r0, lsl #8
    orr     r0, r0, r3
    orr     r0, r0, #0xE0000000
    orr     r0, r0, #0x00100000
    orr     r0, r0, #0x90
    mov     r3, #0
    mov     r11, #0x0C000000
    orr     r11, r11, #0x0800
    orr     r12, r12, #K_MUL
    b       .Lt_store

.Lt_spec_dp:
    lsr     r2, r12, #8
    and     r2, r2, #3              @ op (0=ADD, 1=CMP, 2=MOV, 3=BX/BLX)
    lsr     r3, r12, #3
    and     r3, r3, #15             @ Rm
    mov     r11, #1
    lsl     r10, r11, r3            @ reads Rm
    cmp     r2, #3
    beq     .Lt_spec_bx
    and     r0, r12, #7
    tst     r12, #0x80
    orrne   r0, r0, #8              @ Rd
    lsl     r11, r11, r0            @ rd_mask
    cmp     r2, #2                  @ MOV
    beq     .Lt_spec_mov
    cmp     r2, #1                  @ CMP
    beq     .Lt_spec_cmp
    @ ADD Rd, Rd, Rm
    orr     r10, r10, r11
    orrs    r10, r10, r11, lsl #16  @ N set iff Rd == 15!
    lsl     r2, r0, #16
    orr     r0, r2, r0, lsl #12
    orr     r0, r0, r3
    orr     r0, r0, #0xE0000000
    orr     r0, r0, #0x00800000
    mov     r3, #0
    mov     r11, #0x0800
    orrmi   r11, r11, #0x12         @ AF_BRANCH | AF_INDIRECT
    b       .Lt_store
.Lt_spec_mov:
    orrs    r10, r10, r11, lsl #16  @ N set iff Rd == 15!
    lsl     r0, r0, #12
    orr     r0, r0, r3
    orr     r0, r0, #0xE1000000
    orr     r0, r0, #0x00A00000
    mov     r3, #0
    mov     r11, #0x0800
    orrmi   r11, r11, #0x12
    b       .Lt_store
.Lt_spec_cmp:
    orr     r10, r10, r11           @ reads Rd | Rm
    lsl     r0, r0, #16
    orr     r0, r0, r3
    orr     r0, r0, #0xE1000000
    orr     r0, r0, #0x00500000
    mov     r3, #0
    mov     r11, #0x0F000000
    orr     r11, r11, #0x0800
    b       .Lt_store
.Lt_spec_bx:
    and     r2, r12, #0x80
    mov     r0, #0xE1000000
    orr     r0, r0, #0x00200000
    orr     r0, r0, #0x000FF000
    orr     r0, r0, #0x00000F10
    orr     r0, r0, r2, lsr #2
    orr     r0, r0, r3
    mov     r3, #0
    cmp     r2, #0                  @ BX vs BLX
    bne     .Lt_spec_blx
    orr     r10, r10, #0x80000000   @ WRITES(PC)
    mov     r11, #0x0800
    orr     r11, r11, #0x12         @ AF_THUMB | AF_BRANCH | AF_INDIRECT
    orr     r12, r12, #K_BX
    b       .Lt_store
.Lt_spec_blx:
    tst     r9, #1                  @ ARMv5TE only
    beq     .Lt_udf_keepw
    orr     r10, r10, #0xC0000000   @ WRITES(LR|PC)
    mov     r11, #0x0800
    orr     r11, r11, #0x1A         @ AF_THUMB | AF_BRANCH | AF_LINK | AF_INDIRECT
    orr     r12, r12, #K_BLX_REG
    b       .Lt_store

    @ ---- 0x0A/0x0B: LDR / STR register [Rn, Rm] ----
.Lt_ldst_reg:
    lsr     r2, r12, #9
    and     r2, r2, #7              @ op 0..7
    lsr     r3, r12, #3
    and     r3, r3, #7              @ Rn
    mov     r11, #1
    lsl     r10, r11, r3            @ reads Rn
    lsr     r0, r12, #6
    and     r0, r0, #7              @ Rm
    orr     r10, r10, r11, lsl r0   @ | Rm
    orr     r0, r0, r3, lsl #16     @ Rn<<16 | Rm
    and     r3, r12, #7             @ Rd
    lsl     r11, r11, r3            @ rd_mask
    orr     r0, r0, r3, lsl #12     @ | Rd<<12
    adr     r3, .Lt_ldst_tab
    ldr     r3, [r3, r2, lsl #2]
    orr     r0, r0, r3
    mov     r3, #0
    cmp     r2, #3                  @ op >= 3 -> load (LDRSB, LDR, LDRH, LDRB, LDRSH)
    orrhs   r10, r10, r11, lsl #16
    movhs   r11, #0x0820
    orrhs   r12, r12, #K_LDR
    orrlo   r10, r10, r11
    movlo   r11, #0x0840
    orrlo   r12, r12, #K_STR
    b       .Lt_store
.Lt_ldst_tab:
    .word   0xE7800000, 0xE18000B0, 0xE7C00000, 0xE19000D0
    .word   0xE7900000, 0xE19000B0, 0xE7D00000, 0xE19000F0

    @ ---- 0x0E/0x0F: STRB / LDRB [Rn, #imm5] ----
.Lt_ldst_b:
    and     r2, r12, #0x38
    and     r0, r12, #7
    mov     r11, #1
    lsr     r10, r2, #3
    lsl     r10, r11, r10
    lsl     r11, r11, r0
    and     r3, r12, #0x7C0
    lsl     r0, r0, #12
    orr     r0, r0, r2, lsl #13
    orr     r0, r0, r3, lsr #6
    orr     r0, r0, #0xE5000000
    mov     r3, #0
    tst     r12, #0x800
    orrne   r0, r0, #0x00D00000
    orrne   r10, r10, r11, lsl #16
    movne   r11, #0x0820
    orrne   r12, r12, #K_LDR
    orreq   r0, r0, #0x00C00000
    orreq   r10, r10, r11
    moveq   r11, #0x0840
    orreq   r12, r12, #K_STR
    b       .Lt_store

    @ ---- 0x10/0x11: STRH / LDRH [Rn, #imm5*2] ----
.Lt_ldst_h:
    and     r2, r12, #0x38
    and     r0, r12, #7
    mov     r11, #1
    lsr     r10, r2, #3
    lsl     r10, r11, r10
    lsl     r11, r11, r0
    lsl     r0, r0, #12
    orr     r0, r0, r2, lsl #13
    and     r2, r12, #0x600
    and     r3, r12, #0x1C0
    orr     r0, r0, r2, lsr #1
    orr     r0, r0, r3, lsr #5
    orr     r0, r0, #0xE1000000
    orr     r0, r0, #0xB0
    mov     r3, #0
    tst     r12, #0x800
    orrne   r0, r0, #0x00D00000
    orrne   r10, r10, r11, lsl #16
    movne   r11, #0x0820
    orrne   r12, r12, #K_LDR
    orreq   r0, r0, #0x00C00000
    orreq   r10, r10, r11
    moveq   r11, #0x0840
    orreq   r12, r12, #K_STR
    b       .Lt_store

    @ ---- 0x14/0x15: ADD Rd, PC / SP, #imm8*4 ----
.Lt_add_pcsp:
    lsr     r2, r12, #8
    and     r2, r2, #7
    and     r0, r12, #0xFF
    orr     r0, r0, r2, lsl #12
    orr     r0, r0, #0xE2000000
    orr     r0, r0, #0x00800000
    orr     r0, r0, #0x00000F00
    mov     r10, #0x10000
    lsl     r10, r10, r2            @ WRITES(Rd)
    mov     r11, #0x0800            @ AF_THUMB (K_ALU == 0)
    tst     r12, #0x800             @ 0=PC, 1=SP
    bne     .Lt_add_sp
    orr     r0, r0, #0x000F0000
    orr     r10, r10, #0x8000       @ reads PC
    add     r2, r1, #4
    bic     r2, r2, #2              @ aligned PC!
    bic     r9, r9, #2
    stmia   r4, {r0, r1, r2, r3, r10, r11, r12}
    bx      lr
.Lt_add_sp:
    orr     r0, r0, #0x000D0000
    orr     r10, r10, #0x2000       @ reads SP
    b       .Lt_store

    @ ---- 0x16: ADD/SUB SP, PUSH, UNDEF ----
.Lt_misc_lo:
    and     r2, r12, #0x600
    cmp     r2, #0x400              @ PUSH?
    bne     .Lt_misc_sp
    and     r2, r12, #0x100
    and     r0, r12, #0xFF
    orr     r0, r0, r2, lsl #6      @ list (with LR)
    mov     r10, #0x20000000        @ WRITES(SP)
    orr     r10, r10, #0x2000       @ reads SP
    orr     r10, r10, r0            @ reads list
    orr     r0, r0, #0xE9000000
    orr     r0, r0, #0x002D0000
    mov     r11, #0x0840            @ AF_THUMB | AF_MEM_W
    orr     r12, r12, #K_STM
    b       .Lt_store
.Lt_misc_sp:
    tst     r12, #0xF00
    bne     .Lt_udf
    and     r0, r12, #0x7F
    tst     r12, #0x80
    orreq   r0, r0, #0xE2000000
    orreq   r0, r0, #0x008D0000
    orrne   r0, r0, #0xE2000000
    orrne   r0, r0, #0x004D0000
    orr     r0, r0, #0x0000DF00
    mov     r10, #0x20000000
    orr     r10, r10, #0x2000       @ reads+writes SP
    mov     r11, #0x0800            @ AF_THUMB (K_ALU == 0)
    b       .Lt_store

    @ ---- 0x17: POP, BKPT (0xBE), UNDEF ----
.Lt_misc_hi:
    and     r2, r12, #0x600
    cmp     r2, #0x400              @ POP?
    bne     .Lt_misc_bkpt
    and     r2, r12, #0x100         @ PC bit
    and     r0, r12, #0xFF
    orr     r0, r0, r2, lsl #7      @ list (with PC)
    mov     r10, #0x20000000        @ WRITES(SP)
    orr     r10, r10, r0, lsl #16   @ WRITES(list)
    orr     r10, r10, #0x2000       @ reads SP
    orr     r0, r0, #0xE8000000
    orr     r0, r0, #0x00BD0000
    mov     r11, #0x0820            @ AF_THUMB | AF_MEM_R
    cmp     r2, #0
    orrne   r11, r11, #0x12         @ AF_BRANCH | AF_INDIRECT
    orr     r12, r12, #K_LDM
    b       .Lt_store
.Lt_misc_bkpt:
    and     r2, r12, #0xF00
    cmp     r2, #0xE00              @ 0xBExx BKPT?
    bne     .Lt_udf
    lsl     r0, r12, #20
    lsr     r0, r0, #12
    orr     r0, r0, r12, lsr #12
    orr     r0, r0, #0xE7000000
    orr     r0, r0, #0x00F00000
    orr     r0, r0, #0xF0
    mov     r10, #0
    mov     r11, #0x0880
    tst     r9, #1                  @ ARMv5TE -> AK_BKPT, ARMv4T -> AK_UNDEF
    orrne   r12, r12, #K_BKPT
    orreq   r12, r12, #K_UNDEF
    b       .Lt_store

    @ ---- 0x18: STMIA Rn!, {list} ----
.Lt_stmia:
    lsr     r2, r12, #8
    and     r2, r2, #7
    and     r0, r12, #0xFF
    mov     r10, #0x10000
    orr     r10, r10, #1
    lsl     r10, r10, r2            @ reads+writes Rn
    orr     r10, r10, r0            @ reads list
    orr     r0, r0, r2, lsl #16
    orr     r0, r0, #0xE8000000
    orr     r0, r0, #0x00A00000
    mov     r11, #0x0840
    orr     r12, r12, #K_STM
    b       .Lt_store

    @ ---- 0x19: LDMIA Rn!, {list} ----
.Lt_ldmia:
    lsr     r2, r12, #8
    and     r2, r2, #7              @ Rn
    and     r0, r12, #0xFF          @ list
    mov     r10, #0x10000
    orr     r10, r10, #1
    lsl     r10, r10, r2            @ reads Rn | WRITES(Rn)
    orr     r10, r10, r0, lsl #16   @ WRITES(list)
    lsr     r11, r0, r2
    tst     r11, #1                 @ Rn in list -> clear W bit in word
    orreq   r0, r0, #0x00B00000
    orrne   r0, r0, #0x00900000
    orr     r0, r0, #0xE8000000
    orr     r0, r0, r2, lsl #16
    mov     r11, #0x0820
    orr     r12, r12, #K_LDM
    b       .Lt_store

    @ ---- Undefined Thumb halfword ----
.Lt_udf:
    lsl     r0, r12, #20
    lsr     r0, r0, #12
    orr     r0, r0, r12, lsr #12
    orr     r0, r0, #0xE7000000
    orr     r0, r0, #0x00F00000
    orr     r0, r0, #0xF0
.Lt_udf_keepw:
    mov     r10, #0
    mov     r11, #0x0880            @ AF_THUMB | AF_SYSTEM
    orr     r12, r12, #K_UNDEF
    b       .Lt_store

.Lt_cond_mask:
    .word   0x0D961824
    .size   an_dec_thumb_in, .-an_dec_thumb_in


    @ =========================================================================
    @ Unified an_scan_block & an_scan_block_join (zero duplicate code!)
    @   int an_scan_block(b, buf, pc, thumb, arm9, fetch, ctx)
    @   int an_scan_block_join(b, buf, pc, thumb, arm9, fetch, ctx, join)
    @ =========================================================================
    .section .text.an_scan_block,"ax",%progbits
    .align 5
    .global an_scan_block
    .type an_scan_block, %function
an_scan_block:
    push    {r4-r11, lr}
    mov     ip, #0                  @ join = NULL
    b       .Lscan_common
    .size   an_scan_block, .-an_scan_block

    .section .text.an_scan_block_join,"ax",%progbits
    .align 2
    .global an_scan_block_join
    .type an_scan_block_join, %function
an_scan_block_join:
    push    {r4-r11, lr}
    ldr     ip, [sp, #48]           @ 8th arg (join): sp+36(regs)+12 = sp+48
    @ fall into shared scanner (or branch to .Lscan_common)
    b       .Lscan_common
    .size   an_scan_block_join, .-an_scan_block_join

    .section .text.an_scan_block,"ax",%progbits
    @ Stack layout after `sub sp, sp, #28` (total pushed = 36 + 28 = 64, 8-byte aligned!):
    @   [sp, #0]  outgoing 5th arg (ctx for join)
    @   [sp, #4]  b
    @   [sp, #8]  buf
    @   [sp, #12] pc (block start)
    @   [sp, #16] loop (UINT32_MAX)
    @   [sp, #20] join
    @   [sp, #24] saved flags across join call
    @   [sp, #64] caller arm9, [sp, #68] fetch, [sp, #72] ctx
    @ Live loop regs:
    @   r4 = r, r5 = at, r6 = stop, r7 = fetch, r8 = ctx
    @   r9 = (zeros << 16) | (hit_page << 2) | (prev_bl_prefix << 1) | v5
.Lscan_common:
    sub     sp, sp, #28
    ldr     r9, [sp, #64]           @ arm9
    ldr     r7, [sp, #68]           @ fetch
    ldr     r8, [sp, #72]           @ ctx
    cmp     r9, #0
    movne   r9, #1
    str     r0, [sp, #4]            @ b
    str     r1, [sp, #8]            @ buf
    str     r2, [sp, #12]           @ pc
    mvn     r4, #0
    str     r4, [sp, #16]           @ loop = UINT32_MAX
    str     ip, [sp, #20]           @ join
    str     r2, [r0, #0]            @ b->pc = pc
    strb    r9, [r0, #11]           @ b->arm9 = v5
    str     r1, [r0, #16]           @ b->rec = buf
    mov     r4, r1                  @ r = buf
    mov     r5, r2                  @ at = pc
    lsl     ip, r2, #20
    lsr     ip, ip, #20             @ pc & 0xFFF
    rsb     ip, ip, #0x1000         @ bytes left in page
    cmp     r3, #0
    bne     .Lscan_thumb_init

    @ ---- ARM scan init ----
    mov     r3, #0
    strb    r3, [r0, #10]           @ b->thumb = 0
    lsr     ip, ip, #2              @ page_rem
    cmp     ip, #64                 @ AN_MAX_INSNS
    orrlo   r9, r9, #4              @ hit_page = 1
    movhs   ip, #64
    sub     ip, ip, #1
    add     r6, r4, ip, lsl #5      @ stop = buf + (count - 1) * 32

    @ ---- ARM scan hot loop ----
.Lscan_arm_loop:
    mov     r0, r8                  @ ctx
    mov     r1, r5                  @ at
    mov     r2, #4
    blx     r7                      @ code = fetch(ctx, at, 4)
    teq     r0, #0
    bicne   r9, r9, #0x70000        @ zeros = 0
    addeq   r9, r9, #0x10000        @ zeros++
    mov     r1, r5                  @ pc = at
    bl      an_dec_arm_in           @ writes *r4; r11 = flags, r3 = target
    add     r5, r5, #4              @ at += 4
    tst     r9, #0x40000            @ zeros == 4?
    bne     .Lscan_end_zeros
    tst     r11, #0x82              @ AF_BRANCH | AF_SYSTEM?
    bne     .Larm_special
.Lscan_arm_next:
    cmp     r4, r6                  @ r == stop?
    addne   r4, r4, #32
    bne     .Lscan_arm_loop
    tst     r9, #4                  @ hit_page?
    movne   ip, #4                  @ AN_END_PAGE
    moveq   ip, #3                  @ AN_END_CAP
    b       .Lscan_done

.Larm_special:
    tst     r11, #2                 @ AF_BRANCH?
    beq     .Larm_chk_sys
    and     r2, r11, #12            @ AF_DIRECT | AF_LINK
    cmp     r2, #4                  @ == AF_DIRECT?
    bne     .Larm_chk_uncond
    ldr     r2, [sp, #12]           @ pc
    bic     r0, r3, #1              @ target & ~1
    subs    r0, r0, r2              @ to = (target & ~1) - pc
    beq     .Larm_chk_uncond
    sub     r1, r5, #4
    sub     r1, r1, r2              @ at - step - pc
    cmp     r0, r1
    bhs     .Larm_chk_uncond
    ldr     r1, [sp, #16]           @ loop
    cmp     r0, r1
    strlo   r0, [sp, #16]           @ loop = to
.Larm_chk_uncond:
    tst     r11, #1                 @ AF_COND?
    bne     .Larm_chk_sys
    ldr     ip, [sp, #20]           @ join
    cmp     ip, #0
    bne     .Larm_call_join
    mov     ip, #1                  @ AN_END_BRANCH
    b       .Lscan_done
.Larm_chk_sys:
    tst     r11, #0x80              @ AF_SYSTEM?
    beq     .Lscan_arm_next
    mov     ip, #2                  @ AN_END_SYSTEM
    b       .Lscan_done
.Lscan_end_zeros:
    mov     ip, #6                  @ AN_END_ZEROS
.Lscan_done:
    ldmib   sp, {r0, r1, r2, r3}    @ r0=b, r1=buf, r2=pc, r3=loop
    cmn     r3, #1                  @ loop != UINT32_MAX?
    addne   r5, r2, r3              @ at = pc + loop
    movne   ip, #5                  @ AN_END_LOOPHEAD
    strb    ip, [r0, #12]           @ b->end
    str     r5, [r0, #4]            @ b->next_pc = at
    sub     r3, r5, r2
    tst     r9, #8                  @ thumb?
    lsreq   r3, r3, #2
    lsrne   r3, r3, #1
    strh    r3, [r0, #8]            @ b->count
    mov     r0, r3
    add     sp, sp, #28
    pop     {r4-r11, pc}

.Larm_call_join:
    str     r11, [sp, #24]
    str     r8, [sp, #0]            @ 5th arg: ctx
    ldr     r0, [sp, #4]            @ b
    ldr     r1, [sp, #8]            @ buf
    sub     r2, r4, r1
    asr     r2, r2, #5
    add     r2, r2, #1              @ n = (r - buf) + 1
    mov     r3, r7                  @ fetch
    blx     ip
    ldr     r11, [sp, #24]
    cmp     r0, #0
    bne     .Larm_chk_sys
    mov     ip, #1                  @ AN_END_BRANCH
    b       .Lscan_done

    @ ---- Thumb scan init ----
.Lscan_thumb_init:
    mov     r3, #1
    strb    r3, [r0, #10]           @ b->thumb = 1
    orr     r9, r9, #8              @ thumb flag in r9[3]
    lsr     ip, ip, #1              @ page_rem
    cmp     ip, #64
    orrlo   r9, r9, #4              @ hit_page = 1
    movhs   ip, #64
    sub     ip, ip, #1
    add     r6, r4, ip, lsl #5      @ stop

    @ ---- Thumb scan hot loop ----
.Lscan_thumb_loop:
    mov     r0, r8                  @ ctx
    mov     r1, r5                  @ at
    mov     r2, #2
    blx     r7                      @ code = fetch(ctx, at, 2)
    teq     r0, #0
    bicne   r9, r9, #0x70000
    addeq   r9, r9, #0x10000
    mov     r1, r5                  @ pc = at
    bl      an_dec_thumb_in         @ fused decode + BL join! r11 = flags, r3 = target
    add     r5, r5, #2              @ at += 2
    tst     r9, #0x40000            @ zeros == 4?
    bne     .Lscan_end_zeros
    tst     r11, #0x82              @ AF_BRANCH | AF_SYSTEM?
    bne     .Lthumb_special
.Lscan_thumb_next:
    cmp     r4, r6                  @ r == stop?
    addne   r4, r4, #32
    bne     .Lscan_thumb_loop
    tst     r9, #4
    movne   ip, #4                  @ AN_END_PAGE
    moveq   ip, #3                  @ AN_END_CAP
    b       .Lscan_done

.Lthumb_special:
    tst     r11, #2                 @ AF_BRANCH?
    beq     .Lthumb_chk_sys
    and     r2, r11, #12            @ AF_DIRECT | AF_LINK
    cmp     r2, #4                  @ == AF_DIRECT?
    bne     .Lthumb_chk_uncond
    ldr     r2, [sp, #12]           @ pc
    bic     r0, r3, #1
    subs    r0, r0, r2
    beq     .Lthumb_chk_uncond
    sub     r1, r5, #2
    sub     r1, r1, r2
    cmp     r0, r1
    bhs     .Lthumb_chk_uncond
    ldr     r1, [sp, #16]
    cmp     r0, r1
    strlo   r0, [sp, #16]
.Lthumb_chk_uncond:
    tst     r11, #1                 @ AF_COND?
    bne     .Lthumb_chk_sys
    ldr     ip, [sp, #20]           @ join
    cmp     ip, #0
    bne     .Lthumb_call_join
    mov     ip, #1                  @ AN_END_BRANCH
    b       .Lscan_done
.Lthumb_chk_sys:
    tst     r11, #0x80              @ AF_SYSTEM?
    beq     .Lscan_thumb_next
    mov     ip, #2                  @ AN_END_SYSTEM
    b       .Lscan_done

.Lthumb_call_join:
    str     r11, [sp, #24]
    str     r8, [sp, #0]
    ldr     r0, [sp, #4]
    ldr     r1, [sp, #8]
    sub     r2, r4, r1
    asr     r2, r2, #5
    add     r2, r2, #1
    mov     r3, r7
    blx     ip
    ldr     r11, [sp, #24]
    cmp     r0, #0
    bne     .Lthumb_chk_sys
    mov     ip, #1
    b       .Lscan_done


    @ =========================================================================
    @ int an_is_idle_loop(const an_rec_t *rec [r0], int count [r1])
    @ =========================================================================
    .section .text.an_is_idle_loop,"ax",%progbits
    .align 2
    .global an_is_idle_loop
    .type an_is_idle_loop, %function
an_is_idle_loop:
    push    {r4, r5}
    cmp     r1, #0
    movle   r0, #1
    pople   {r4, r5}
    bxle    lr
    mov     r2, #0                  @ always_written (bits 15:0, hi16 == 0)
    mov     r3, #0                  @ may_write      (bits 15:0, hi16 == 0)
    mov     r4, #0                  @ before         (bits 15:0 valid)
    sub     r1, r1, #1
    add     r1, r0, r1, lsl #5      @ last = &rec[count - 1]
.Lidle_loop:
    ldrh    ip, [r0, #20]           @ flags
    tst     ip, #0xC0               @ AF_MEM_W | AF_SYSTEM?
    bne     .Lidle_no
    cmp     r0, r1
    bhs     .Lidle_body
    tst     ip, #2                  @ AF_BRANCH before last?
    bne     .Lidle_no
.Lidle_body:
    ldr     r5, [r0, #16]           @ reads (lo16) | writes (hi16)
    tst     ip, #1                  @ AF_COND?
    bic     ip, r5, r2              @ lo16 = reads & ~always_written
    orr     r4, r4, ip              @ before |= reads & ~always_written
    orr     r3, r3, r5, lsr #16     @ may_write |= writes
    orreq   r2, r2, r5, lsr #16     @ if (!cond) always_written |= writes
    cmp     r0, r1
    addlo   r0, r0, #32
    blo     .Lidle_loop
    and     r3, r3, r4              @ may_write & before (hi16 == 0)
    bics    r3, r3, #0x8000         @ & ~PC
    moveq   r0, #1
    movne   r0, #0
    pop     {r4, r5}
    bx      lr
.Lidle_no:
    mov     r0, #0
    pop     {r4, r5}
    bx      lr
    .size   an_is_idle_loop, .-an_is_idle_loop


    @ =========================================================================
    @ int an_analyze(an_block_t *b [r0], an_rec_t *buf [r1], uint32_t pc [r2],
    @                int thumb [r3], int arm9 [sp+0], an_fetch_fn fetch [sp+4], void *ctx [sp+8])
    @ =========================================================================
    .section .text.an_analyze,"ax",%progbits
    .align 2
    .global an_analyze
    .type an_analyze, %function
an_analyze:
    push    {r4-r9, lr}
    sub     sp, sp, #20             @ 28 + 20 = 48 (8-byte aligned!)
    ldr     ip, [sp, #48]           @ arm9
    ldr     r8, [sp, #52]           @ fetch
    ldr     r9, [sp, #56]           @ ctx
    str     ip, [sp, #0]
    str     r8, [sp, #4]
    str     r9, [sp, #8]
    mov     r4, r0                  @ b
    mov     r5, r1                  @ buf
    mov     r6, r2                  @ pc
    bl      an_scan_block           @ r0 = count
    mov     r7, r0                  @ save count
    cmp     r0, #0
    beq     .Lana_no_idle
    sub     r1, r0, #1
    add     r1, r5, r1, lsl #5      @ cur = &buf[count - 1]
    mvn     r2, #0                  @ live = 0xFFFF (hi16 don't care)
    mov     r3, #0x1F               @ nzcv = ALL_FLAGS (bits 31:8 don't care)
    mov     r8, #0                  @ first = NULL
.Lana_loop:
    ldr     r9, [r1, #20]           @ flags | nzcv_read<<16 | nzcv_write<<24
    ldr     ip, [r1, #16]           @ reads | writes<<16
    tst     r9, #2                  @ AF_BRANCH?
    movne   r8, r1                  @ first = r
    mvnne   r2, #0                  @ live = 0xFFFF
    movne   r3, #0x1F               @ nzcv = ALL_FLAGS
    strh    r2, [r1, #28]           @ r->live
    strb    r3, [r1, #30]           @ r->nzcv_live
    tst     r9, #1                  @ AF_COND?
    biceq   r2, r2, ip, lsr #16     @ live &= ~writes
    biceq   r3, r3, r9, lsr #24     @ nzcv &= ~nzcv_write
    orr     r2, r2, ip              @ live |= reads (lo16)
    orr     r3, r3, r9, lsr #16     @ nzcv |= nzcv_read (lo8)
    cmp     r1, r5
    subhi   r1, r1, #32
    bhi     .Lana_loop

    cmp     r8, #0                  @ first != NULL?
    beq     .Lana_no_idle
    ldrh    r2, [r8, #20]           @ first->flags
    and     r2, r2, #12             @ AF_DIRECT | AF_LINK
    cmp     r2, #4                  @ == AF_DIRECT?
    bne     .Lana_no_idle
    ldrb    r2, [r4, #10]           @ b->thumb
    ldr     r3, [r8, #12]           @ first->target
    orr     r2, r6, r2              @ pc | b->thumb
    cmp     r3, r2
    bne     .Lana_no_idle
    mov     r0, r5                  @ buf
    sub     r1, r8, r5
    asr     r1, r1, #5
    add     r1, r1, #1              @ (first - buf) + 1
    bl      an_is_idle_loop
    strb    r0, [r4, #13]           @ b->idle
    mov     r0, r7                  @ return count
    add     sp, sp, #20
    pop     {r4-r9, pc}
.Lana_no_idle:
    mov     r0, #0
    strb    r0, [r4, #13]           @ b->idle = 0
    mov     r0, r7                  @ return count
    add     sp, sp, #20
    pop     {r4-r9, pc}
    .size   an_analyze, .-an_analyze
#endif
