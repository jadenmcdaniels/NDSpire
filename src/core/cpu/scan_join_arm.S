/* Written for NDSpire (#115) from the ARM Architecture Reference Manual, ARM DDI 0100I. */
/* Fast direct-page ARM/Thumb block-boundary scanner for interp_scan_block (interp.c interp_build_block).
 *
 * Hot/warm sections are sized to slot into free on-chip SRAM gaps in pgo/hot_tns.ld without moving any
 * other function:
 *   .text.interp_scan_block        <= 308 B  (nds_kspan_room after jit_g_write)
 *   .text.interp_scan_arm_hi       <= 128 B  (before Spu::startWindow, MAX +0x849c)
 *   .text.interp_scan_thumb_hi     <= 116 B  (before Gpu3D::processVertices, MAX +0x3680)
 *   .text.interp_scan_thumb_br     <=  92 B  (before DivSqrt::squareRoot, MAX +0xa3bc)
 *   .text.interp_scan_arm_rd15     <=  92 B  (before Timers::writeTmCntL, MAX +0x2148)
 *   .text.interp_scan_arm_cls0_hot <=  72 B  (before Dma::readDmaCnt, MAX +0x11b0)
 *   .text.interp_scan_arm_lse_hot  <=  68 B  (before Core lambda, MAX +0x400)
 *   .text.interp_scan_arm_mul_hot  <=  52 B  (before Gpu3D::runCommands, MAX +0xa54c)
 *   .text.interp_scan_arm_rare     (nds_an1: rare ARM ops, zeros==4, join, fallback)
 *
 * Offsets verified by _Static_assert in scan_join.c:
 *   offsetof(interp_cpu_t, rmap) == 88
 *   sizeof(an_rec_t) == 32, offsetof(an_rec_t, word) == 0, offsetof(an_rec_t, hw) == 24
 */
#if defined(__arm__) && !defined(__thumb__) && !defined(IP_STATS)
    .syntax unified
    .arm

    @ =========================================================================
    @ Hot core (308 bytes: fits in SRAM nds_kspan_room + 0x2c8 after jit_g_write)
    @ int interp_scan_block(an_block_t *b [r0], an_rec_t *buf [r1], uint32_t pc [r2],
    @                       int thumb [r3], int arm9 [sp+0], an_fetch_fn fetch [sp+4], void *ctx [sp+8])
    @ =========================================================================
    .section .text.interp_scan_block,"ax",%progbits
    .align 2
    .global interp_scan_block
    .type interp_scan_block, %function
interp_scan_block:
    push    {r4-r6, lr}             @ sp -= 16: arm9=[sp,#16], fetch=[sp,#20], ctx=[sp,#24]
    ldr     ip, [sp, #24]           @ ctx = st
    cmp     r2, #0x10000000         @ pc >= MAPB?
    bhs     .Ls_fallback_pop
    ldr     r4, [ip, #88]           @ st->rmap
    lsr     r5, r2, #12             @ pc >> 12
    ldr     r4, [r4, r5, lsl #2]    @ page = st->rmap[pc >> 12]
    lsl     ip, r2, #20             @ off << 20 (fills load-use slot of r4)
    cmp     r4, #0                  @ page == NULL?
    beq     .Ls_fallback_pop
    lsr     ip, ip, #20             @ off = pc & 0xFFF
    add     r4, r4, ip              @ p = page + off
    rsb     ip, ip, #0x1000         @ bytes_left = 0x1000 - off
    mov     r5, r4                  @ p_start = p
    mvn     r6, #0                  @ loop = UINT32_MAX
    cmp     r3, #0                  @ thumb?
    bne     .Lt_init

    @ ---- ARM fast loop ----
    tst     r4, #3                  @ word-aligned?
    bne     .Ls_fallback_pop
    lsr     r3, ip, #2              @ rem = bytes_left >> 2
    cmp     r3, #64                 @ AN_MAX_INSNS
    movhi   r3, #64
.La_loop:
    ldr     r0, [r4], #4            @ fetch word (1-cyc latency)
    add     r1, r1, #32             @ advance abuf (fills 1-cyc latency!)
    str     r0, [r1, #-32]          @ abuf[i].word = w
    teq     r0, #0                  @ w == 0?
    beq     .La_zero
    cmn     r0, #0x10000000         @ cond == 15?
    bhs     .La_stop                @ ALL cond==15 stop (BLX imm or UNDEF)!
    tst     r0, #0x08000000         @ bits[27] == 1 (LDM/STM, B/BL, COP/SWI)?
    bne     interp_scan_arm_hi
    mvn     ip, r0                  @ ~w
    tst     ip, #0xF000             @ Rd == 15?
    beq     interp_scan_arm_rd15
    tst     r0, #0x04000000         @ class 010/011 (LDR/STR)?
    bne     .La_ldst
    tst     r0, #0x02000000         @ class 001 (DP imm)?
    tsteq   ip, #0x90               @ if 000: (~w & 0x90) == 0 -> mul/LSE/SWP
    beq     interp_scan_arm_cls0_hot
    and     ip, r0, #0x01900000
    cmp     ip, #0x01000000         @ control / MSR / BX / UNDEF?
    beq     interp_scan_arm_cls0_hot
.La_next:
    subs    r3, r3, #1
    bne     .La_loop
.La_stop:
    sub     r0, r4, r5              @ bytes scanned
    cmn     r6, #1                  @ loop != UINT32_MAX?
    movne   r0, r6                  @ truncate to loop head
    lsr     r0, r0, #2              @ count = bytes >> 2
    pop     {r4-r6, pc}

.La_ldst:
    tst     r0, #0x02000000         @ class 011 (reg offset)?
    tstne   r0, #0x10               @ bit 4 == 1 -> UNDEF (AF_SYSTEM)
    bne     .La_stop
    and     lr, r0, #0x01200000     @ P | W (preserves ip = ~w!)
    cmp     lr, #0x01000000         @ no writeback (P=1, W=0)?
    beq     .La_next
    b       .La_cold_ldst_wb

    @ ---- Thumb fast loop ----
.Lt_init:
    tst     r4, #1                  @ halfword-aligned?
    bne     .Ls_fallback_pop
    lsr     r3, ip, #1              @ rem = bytes_left >> 1
    cmp     r3, #64
    movhi   r3, #64
.Lt_loop:
    ldrh    r0, [r4], #2            @ fetch hw
    add     r1, r1, #32             @ advance abuf
    strh    r0, [r1, #-8]           @ abuf[i].hw = hw (offset +24 - 32 = -8)
    teq     r0, #0                  @ hw == 0?
    beq     .Lt_zero
    cmp     r0, #0x4400             @ 0x0000..0x43FF: always continue
    subhs   ip, r0, #0x4800         @ 0x4400..0x47FF wraps to >= 0xFFFFFC00
    cmphs   ip, #0x6800             @ 0x4800..0xAFFF: always continue
    bhs     interp_scan_thumb_hi
.Lt_next:
    subs    r3, r3, #1
    bne     .Lt_loop
.Lt_stop:
    sub     r0, r4, r5              @ bytes scanned
    cmn     r6, #1                  @ loop != UINT32_MAX?
    movne   r0, r6                  @ truncate to loop head
    lsr     r0, r0, #1              @ count = bytes >> 1
    pop     {r4-r6, pc}
    .size   interp_scan_block, .-interp_scan_block


    @ =========================================================================
    @ SRAM tail 1 (124 B <= 128 B): ARM bits[27]==1 (LDM/STM, B/BL, COP/SWI)
    @ =========================================================================
    .section .text.interp_scan_arm_hi,"ax",%progbits
    .align 2
    .type interp_scan_arm_hi, %function
interp_scan_arm_hi:
    tst     r0, #0x04000000         @ bits[27:26] == 11 (COP/SWI)?
    bne     .La_stop                @ ALL 11x have AF_SYSTEM -> STOP!
    tst     r0, #0x02000000         @ bits[27:25] == 101 (B/BL)?
    bne     .La_br
    @ bits[27:25] == 100 (LDM/STM)
    cmn     r0, #0x20000000         @ cond < 14?
    bcc     .La_next
    tst     r0, #0x00100000         @ L_BIT?
    tstne   r0, #0x8000             @ list & PC?
    bne     .La_stop
    and     ip, r0, #0x002F0000     @ W_BIT | Rn
    cmp     ip, #0x002F0000         @ W==1 && Rn==15?
    beq     .La_stop
    b       .La_next
.La_br:
    and     ip, r0, #0x01800000     @ L (bit 24) | sign (bit 23)
    cmp     ip, #0x00800000         @ backward B (L==0 && sign==1)?
    bne     .La_br_chk
    sub     lr, r4, r5              @ cur + 4
    sub     lr, lr, #4              @ lr = cur = at - pc
    lsl     ip, r0, #8
    add     ip, lr, ip, asr #6
    adds    ip, ip, #8              @ to = cur + 8 + off
    beq     .La_br_chk
    cmp     ip, lr                  @ unsigned: 0 < to < cur?
    cmplo   ip, r6                  @ to < loop?
    movlo   r6, ip                  @ loop = to
.La_br_chk:
    cmn     r0, #0x20000000         @ cond == 14?
    bcc     .La_next
    teq     r0, #0xEA000000         @ B +0 (join candidate)?
    cmneq   r6, #1                  @ and loop == UINT32_MAX?
    beq     .La_join_chk
    b       .La_stop
    .size   interp_scan_arm_hi, .-interp_scan_arm_hi


    @ =========================================================================
    @ SRAM tail 2 (80 B <= 92 B): Thumb special ranges 0x44..47, 0xE8..FF + dispatch
    @ =========================================================================
    .section .text.interp_scan_thumb_hi,"ax",%progbits
    .align 2
    .type interp_scan_thumb_hi, %function
interp_scan_thumb_hi:
    cmp     r0, #0xB000             @ 0x4400..0x47FF?
    blo     .Lt_44
    cmp     r0, #0xD000             @ 0xB000..0xCFFF?
    blo     interp_scan_thumb_bc
    cmp     r0, #0xE000             @ 0xD000..0xDFFF (Bcond/UDF/SWI)?
    blo     interp_scan_thumb_br
    cmp     r0, #0xE800             @ 0xE000..0xE7FF (uncond B)?
    blo     .Lt_b
    eor     ip, r0, #0xF000         @ 0xF000..0xF7FF (BL prefix)?
    cmp     ip, #0x0800
    blo     .Lt_next
    b       .Lt_stop                @ 0xE800..0xEFFF / 0xF800..0xFFFF -> STOP!
.Lt_44:
    cmp     r0, #0x4700             @ BX / BLX?
    bhs     .Lt_stop
    tst     r0, #0x0100             @ CMP hi (0x45xx)?
    bne     .Lt_next
    mvn     ip, r0
    tst     ip, #0x87               @ Rd == 15?
    beq     .Lt_stop
    b       .Lt_next
    .size   interp_scan_thumb_hi, .-interp_scan_thumb_hi


    @ =========================================================================
    @ SRAM tail 2b (40 B <= 48 B): Thumb 0xB000..0xCFFF (Misc / STMIA / LDMIA)
    @ =========================================================================
    .section .text.interp_scan_thumb_bc,"ax",%progbits
    .align 2
    .type interp_scan_thumb_bc, %function
interp_scan_thumb_bc:
    cmp     r0, #0xC000             @ 0xC000..0xCFFF (STMIA/LDMIA)?
    bhs     .Lt_next
    lsr     ip, r0, #8
    and     ip, ip, #15
    mov     lr, #0x8C000000         @ bit-reversed 0x1031: bits 31,27,26,19 -> 0xB0,B4,B5,BC
    orr     lr, lr, #0x00080000
    movs    lr, lr, lsl ip          @ N set iff continue!
    bmi     .Lt_next
    b       .Lt_stop
    .size   interp_scan_thumb_bc, .-interp_scan_thumb_bc


    @ =========================================================================
    @ SRAM tail 3 (44 B <= 48 B): Thumb Bcond / B dispatch
    @ =========================================================================
    .section .text.interp_scan_thumb_br,"ax",%progbits
    .align 2
    .type interp_scan_thumb_br, %function
interp_scan_thumb_br:
    cmp     r0, #0xDE00             @ UDF / SWI?
    bhs     .Lt_stop
    tst     r0, #0x80               @ forward Bcond?
    beq     .Lt_next
    lsl     ip, r0, #24
    asr     ip, ip, #23             @ sext8(hw) << 1
    b       interp_scan_thumb_back
.Lt_b:
    tst     r0, #0x0400             @ forward B?
    beq     .Lt_stop
    lsl     ip, r0, #21
    asr     ip, ip, #20             @ sext11(hw) << 1
    b       interp_scan_thumb_back
    .size   interp_scan_thumb_br, .-interp_scan_thumb_br


    @ =========================================================================
    @ SRAM tail 3b (44 B <= 48 B): Thumb backward loophead check
    @ =========================================================================
    .section .text.interp_scan_thumb_back,"ax",%progbits
    .align 2
    .type interp_scan_thumb_back, %function
interp_scan_thumb_back:
    sub     lr, r4, r5              @ cur + 2
    sub     lr, lr, #2              @ lr = cur = at - pc
    add     ip, lr, ip
    adds    ip, ip, #4              @ to = cur + 4 + off
    beq     .Lt_back_done
    cmp     ip, lr                  @ unsigned: 0 < to < cur?
    cmplo   ip, r6                  @ to < loop?
    movlo   r6, ip
.Lt_back_done:
    cmp     r0, #0xE000             @ Bcond continues, B stops
    blo     .Lt_next
    b       .Lt_stop
    .size   interp_scan_thumb_back, .-interp_scan_thumb_back


    @ =========================================================================
    @ SRAM tail 4 (92 B <= 92 B): ARM Rd==15 + LDR/STR writeback fast check
    @ =========================================================================
    .section .text.interp_scan_arm_rd15,"ax",%progbits
    .align 2
    .type interp_scan_arm_rd15, %function
interp_scan_arm_rd15:
    @ bits[27] == 0, cond <= 14, Rd == 15, ip == ~r0
    tst     r0, #0x04000000         @ class 010/011 (LDR/STR)?
    bne     .La_rd15_ldst
    tst     r0, #0x02000000         @ class 001 (DP imm)?
    tsteq   ip, #0x90               @ if 000: mul/LSE/SWP?
    beq     interp_scan_arm_cls0_hot
    and     lr, r0, #0x01900000
    cmp     lr, #0x01000000         @ control / MSR / BX / UNDEF?
    beq     interp_scan_arm_cls0_hot
    @ Normal DP with Rd == 15: writes PC iff cond==14 && not TST..CMN (lr != 0x01100000)
    cmn     r0, #0x20000000         @ cond < 14?
    bcc     .La_next
    cmp     lr, #0x01100000         @ TST..CMN (bits 24:23==10, S==1)?
    beq     .La_next
    b       .La_stop
.La_rd15_ldst:
    tst     r0, #0x02000000         @ class 011?
    tstne   r0, #0x10               @ UNDEF?
    bne     .La_stop
    cmn     r0, #0x20000000         @ cond < 14?
    bcc     .La_next
    tst     r0, #0x00100000         @ L_BIT (LDR pc)?
    bne     .La_stop
.La_cold_ldst_wb:
    @ ip == ~r0! Fast check Rn != 15 (covers STR pc, LDR/STR wb, LDRH/STRH wb!)
    tst     ip, #0x000F0000         @ Rn != 15?
    bne     .La_next
    b       .La_cold_rn15_wb        @ Rn == 15: check cond==14 && writeback in cold
    .size   interp_scan_arm_rd15, .-interp_scan_arm_rd15


    @ =========================================================================
    @ SRAM tail 5 (72 B <= 72 B): ARM cls0 dispatch + BX fast path
    @ =========================================================================
    .section .text.interp_scan_arm_cls0_hot,"ax",%progbits
    .align 2
    .type interp_scan_arm_cls0_hot, %function
interp_scan_arm_cls0_hot:
    tst     r0, #0x02000000         @ I_BIT == 1 (MSR imm / UNDEF)?
    bne     .La_stop                @ ALWAYS AF_SYSTEM!
    and     ip, r0, #0x90
    cmp     ip, #0x90               @ mul / SWP / LSE?
    beq     interp_scan_arm_lse_hot
    and     ip, r0, #0xF0           @ op2 << 4
    cmp     ip, #0x10               @ BX / CLZ?
    bne     .La_cold_ctrl
    and     ip, r0, #0x00600000     @ op1 << 21
    cmp     ip, #0x00200000         @ BX (op1=1, op2=1)?
    bne     .La_cold_ctrl
    mvn     ip, r0
    tst     ip, #0x000FF000
    tsteq   ip, #0x00000F00
    bne     .La_stop                @ bad SBO -> UNDEF
    cmn     r0, #0x20000000
    bhs     .La_stop
    b       .La_next
    .size   interp_scan_arm_cls0_hot, .-interp_scan_arm_cls0_hot


    @ =========================================================================
    @ SRAM tail 6 (64 B <= 68 B): ARM LDRH / LDRSB / LDRSH / STRH fast path
    @ =========================================================================
    .section .text.interp_scan_arm_lse_hot,"ax",%progbits
    .align 2
    .type interp_scan_arm_lse_hot, %function
interp_scan_arm_lse_hot:
    tst     r0, #0x60               @ bits[6:5] == 0 -> MUL / SWP
    beq     interp_scan_arm_mul_hot
    tst     r0, #0x00100000         @ L_BIT (LDRH/LDRSB/LDRSH)?
    bne     .La_lse_ld_hot
    tst     r0, #0x40               @ bit 6 == 1 -> LDRD / STRD (rare)
    bne     .La_cold_ldrd
    cmn     r0, #0x20000000         @ STRH: cond < 14?
    bcc     .La_next
    mvn     ip, r0
    b       .La_cold_ldst_wb
.La_lse_ld_hot:
    cmn     r0, #0x20000000
    bcc     .La_next
    mvn     ip, r0
    tst     ip, #0xF000             @ Rd == 15?
    beq     .La_stop
    b       .La_cold_ldst_wb
    .size   interp_scan_arm_lse_hot, .-interp_scan_arm_lse_hot


    @ =========================================================================
    @ SRAM tail 7 (52 B <= 52 B): ARM MUL / MLA fast path
    @ =========================================================================
    .section .text.interp_scan_arm_mul_hot,"ax",%progbits
    .align 2
    .type interp_scan_arm_mul_hot, %function
interp_scan_arm_mul_hot:
    tst     r0, #0x01000000         @ P_BIT -> SWP
    bne     .La_cold_swp
    and     ip, r0, #0x00C00000
    cmp     ip, #0x00400000         @ UMAAL / unallocated -> UNDEF
    beq     .La_stop
    cmn     r0, #0x20000000
    bcc     .La_next
    mvn     ip, r0
    tst     ip, #0x000F0000         @ high (Rn) == 15?
    beq     .La_stop
    tst     r0, #0x00800000         @ long multiply?
    bne     .La_cold_mull
    b       .La_next
    .size   interp_scan_arm_mul_hot, .-interp_scan_arm_mul_hot


    @ =========================================================================
    @ Cold tail (in nds_an1): rare ARM ops, zeros==4, join, fallback
    @ =========================================================================
    .section .text.interp_scan_arm_rare,"ax",%progbits
    .align 2
.La_cold_rn15_wb:
    cmn     r0, #0x20000000         @ cond < 14?
    bcc     .La_next
    and     ip, r0, #0x01200000     @ P | W
    cmp     ip, #0x01000000         @ no writeback?
    beq     .La_next
    b       .La_stop

.La_cold_ldrd:
    ldr     ip, [sp, #16]           @ arm9 (v5)
    cmp     ip, #0
    beq     .La_stop                @ !v5 -> UNDEF
    tst     r0, #0x1000             @ odd Rd -> UNDEF
    bne     .La_stop
    cmn     r0, #0x20000000
    bcc     .La_next
    tst     r0, #0x20               @ 0 = LDRD, 1 = STRD
    bne     .La_cold_lse_wb
    and     ip, r0, #0xF000
    cmp     ip, #0xE000             @ LDRD r14 writes r14|PC!
    beq     .La_stop
.La_cold_lse_wb:
    mvn     ip, r0
    tst     ip, #0x000F0000
    bne     .La_next
    b       .La_cold_rn15_wb

.La_cold_swp:
    tst     r0, #0x00B00000
    tsteq   r0, #0x00000F00
    bne     .La_stop                @ UNDEF
    cmn     r0, #0x20000000
    bcc     .La_next
    mvn     ip, r0
    tst     ip, #0xF000             @ Rd == 15?
    beq     .La_stop
    b       .La_next

.La_cold_mull:
    @ ip == ~r0, cond == 14, Rn != 15 already verified
    tst     ip, #0xF000             @ low (Rd) == 15?
    beq     .La_stop
    b       .La_next

.La_cold_ctrl:
    @ I_BIT == 0, bits[7:4] != 1xx1, bits[24:23]==10, S==0, not BX
    and     ip, r0, #0xF0           @ op2 << 4
    cmp     ip, #0                  @ MRS / MSR reg -> ALWAYS AF_SYSTEM!
    beq     .La_stop
    ldr     lr, [sp, #16]           @ arm9 (v5)
    cmp     lr, #0
    beq     .La_stop                @ !v5 -> UNDEF
    and     lr, r0, #0x00600000     @ op1 << 21
    tst     ip, #0x80               @ DSP multiply (op2 & 8)?
    bne     .La_ctrl_dsp
    cmp     ip, #0x50               @ QADD/QSUB/QDADD/QDSUB
    beq     .La_ctrl_rd15
    cmp     ip, #0x10
    cmpeq   lr, #0x00600000         @ CLZ (op2=1, op1=3)
    beq     .La_ctrl_rd15
    cmp     ip, #0x30
    cmpeq   lr, #0x00200000         @ BLX(2) (op2=3, op1=1)
    bne     .La_stop                @ BKPT or UNDEF -> ALWAYS AF_SYSTEM!
    mvn     ip, r0
    tst     ip, #0x000FF000
    tsteq   ip, #0x00000F00
    bne     .La_stop                @ bad SBO -> UNDEF
    cmn     r0, #0x20000000
    bhs     .La_stop
    b       .La_next
.La_ctrl_dsp:
    cmn     r0, #0x20000000
    bcc     .La_next
    mvn     ip, r0
    tst     ip, #0x000F0000         @ high (Rn) == 15?
    beq     .La_stop
    cmp     lr, #0x00400000         @ SMLALxy (op1 == 2)?
    bne     .La_next
    tst     ip, #0xF000             @ low (Rd) == 15?
    beq     .La_stop
    b       .La_next
.La_ctrl_rd15:
    cmn     r0, #0x20000000
    bcc     .La_next
    mvn     ip, r0
    tst     ip, #0xF000             @ Rd == 15?
    beq     .La_stop
    b       .La_next

.La_zero:
    sub     ip, r4, r5
    cmp     ip, #16
    blo     .La_next
    ldr     ip, [r4, #-8]
    ldr     lr, [r4, #-12]
    orr     ip, ip, lr
    ldr     lr, [r4, #-16]
    orrs    ip, ip, lr
    beq     .La_stop
    b       .La_next

.Lt_zero:
    sub     ip, r4, r5
    cmp     ip, #8
    blo     .Lt_next
    ldrh    ip, [r4, #-4]
    ldrh    lr, [r4, #-6]
    orr     ip, ip, lr
    ldrh    lr, [r4, #-8]
    orrs    ip, ip, lr
    beq     .Lt_stop
    b       .Lt_next

.La_join_chk:
    sub     ip, r4, r5              @ bytes = 4 * n
    cmp     ip, #8                  @ n >= 2?
    blo     .La_stop
    ldr     lr, [r4, #-8]           @ w0 = buf[n - 2].word
    cmn     lr, #0x20000000         @ cond(w0) < 14?
    bhs     .La_stop
    bic     lr, lr, #0xF0000000
    cmp     lr, #0x0A000000         @ (w0 & 0x0FFFFFFF) == 0x0A000000?
    bne     .La_stop
    sub     r0, r1, ip, lsl #3      @ buf = r1 - 32 * n
    lsr     r5, ip, #2              @ n = bytes >> 2
    mov     r1, r2                  @ pc
    ldr     r2, [sp, #16]           @ arm9
    ldr     r3, [sp, #20]           @ fetch
    ldr     ip, [sp, #24]           @ ctx
    sub     sp, sp, #8
    str     ip, [sp, #0]            @ ctx
    str     r5, [sp, #4]            @ n
    bl      interp_scan_join_cold
    add     sp, sp, #8
    pop     {r4-r6, pc}

.Ls_fallback_pop:
    pop     {r4-r6, lr}
    b       interp_scan_fallback
#endif
