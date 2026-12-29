@ r3df ARM kernels (ARMv5TE, ARM state, aligned loads only). C references: k2_pass1 / k2_pass2 in r3df_span.c;
@ tests/suites/r3df checks every one against them on random spans. The two-pass split: pass 1 tracks the exact 8-bit
@ perspective factor (or the pixel index) and does the depth test, appending {u, pixel pointer, depth} for each
@ pixel that passes; pass 2 fetches the texel and writes colour (-1 KB), depth and attributes (+1 KB) of the line
@ block (r3df_raster.c lblk).

    .syntax unified
    .arm
    .text

@ r3df_kspan offsets (static asserts in r3df_span.c)
    .equ K_S, 0
    .equ K_T, 4
    .equ K_DS, 8
    .equ K_DT, 12
    .equ K_D, 16
    .equ K_DD, 20
    .equ K_Q, 48
    .equ K_R, 52
    .equ K_DEN, 56
    .equ K_C, 60
    .equ K_DDEN, 64
    .equ K_M, 68
    .equ K_N, 72
    .equ K_DP, 76
    .equ K_ST, 80
    .equ K_TEX8, 84
    .equ K_TEX16, 88
    .equ K_LUT, 96
    .equ K_MASKS, 100
    .equ K_MASKT, 104
    .equ K_SHT, 108
    .equ K_FBS, 112
    .equ K_FBT, 116
    .equ K_LOS, 120
    .equ K_HIS, 124
    .equ K_LOT, 128
    .equ K_HIT, 132
    .equ K_COLOR, 136
    .equ K_ATTR, 140
    .equ K_ATTRI, 144
    .equ K_E0, 148
    .equ K_E1, 152
    .equ K_POLYID, 156
    .equ K_FOGBIT, 160
    .equ K_DSH, 164
    .equ K_DLSH, 168
    .equ K_FLAGS, 172
    .equ K_ROWFLAGS, 184
    .equ K_CO, 188                  @ the colour word: K_CO bytes from the depth word (r3df.h, rfin)
    .equ K_RED, 24
    .equ K_GREEN, 28
    .equ K_BLUE, 32
    .equ K_DRED, 36
    .equ K_DGREEN, 40
    .equ K_DBLUE, 44

@ ---------------------------------------------------------------------------------------------------------------
@ k2item *r3df_p1_w<ws>_arm(r3df_kspan *k, k2item *out): perspective, W-buffer, depth ((W0 << 8) + dW * q) >> 8 << ws.
@ Returns the end of the items. Writes back q, r, den, c, m.
@ Multiply-free second-difference inner loop (exact mod 2^32):
@   m_dden = m * dden, delta = c - m * den - m_dden, Dacc = D0 + dW * q, m_dW = m * dW.
@ r0 q, r1 n, r2 dp, r3 old_depth / scratch, r4 rem, r5 den, r6 delta, r7 m, r8 dden,
@ r9 m_dden, r10 Dacc, r11 out, r12 m_dW, lr depth; [sp, #0] k, [sp, #4] dW
@ q steps by m, corrected by one where the increment is another. The increments go between two neighbouring numbers, so
@ m follows them only when the next pixel (or this one still) would need the same correction again (EXP-0118): one
@ correction for each of the rarer of the two, not one at every change from one to the other.
@ A span of 16 pixels or more whose first or last pixel is hidden by something nearer than the whole span: the hidden
@ runs at its ends are taken off first (r3df_p1_trim_arm, EXP-0118; in nsmb-map 64% of these kernels' pixels are hidden,
@ and all but 0.2% of them by something nearer than the whole span).
    .macro P1W name, ws
    .if \ws >= 0
    .section .text.\name,"ax",%progbits
    .global \name
    .else
    .section .palextx,"ax",%progbits
    .endif
    .type \name, %function
    .balign 32
\name:
    .if \ws >= 0
    push    {r4-r11, lr}
    ldr     lr, [r0, #K_DD]         @ dW
    mov     r11, r1                 @ out
    ldr     r1, [r0, #K_N]          @ n
    push    {r0, lr}                @ [sp, #0] = k, [sp, #4] = dW
    ldr     r2, [r0, #K_DP]         @ dp
    cmp     r1, #16
    blhs    r3df_p1_trim_arm        @ (r1, r2 and k's factor changed; or it returns for this kernel)
    .endif
    .if \ws == 0
    ldr     r3, [r0, #K_DSH]
    cmp     r3, #8
    bne     r3df_p1_wm4             @ dsh 12
    .endif
    ldr     lr, [sp, #4]
    ldr     r3, [r0, #K_D]          @ D0
    ldr     r4, [r0, #K_R]          @ rem
    ldr     r5, [r0, #K_DEN]        @ den
    ldr     r6, [r0, #K_C]          @ c
    ldr     r7, [r0, #K_M]          @ m
    ldr     r8, [r0, #K_DDEN]       @ dden
    ldr     r0, [r0, #K_Q]          @ q
    mul     r9, r8, r7              @ m_dden = dden * m
    mul     r12, lr, r7             @ m_dW = dW * m
    mla     r10, lr, r0, r3         @ Dacc = D0 + dW * q
    mul     r3, r5, r7              @ den * m
    sub     r6, r6, r9              @ c - m_dden
    sub     r6, r6, r3              @ delta = c - m * den - m_dden
    b       1f
4:  add     r5, r5, r8              @ den += dden (the step to the next pixel; none after the last)
    add     r4, r4, r6              @ rem += delta
    sub     r6, r6, r9, lsl #1      @ delta -= 2 * m_dden
    add     r0, r0, r7              @ q += m
    add     r10, r10, r12           @ Dacc += m_dW
    cmp     r4, r5                  @ unsigned: catches rem >= den (signed) AND rem < 0 (den > 0)
    bhs     5f
1:  ldr     r3, [r2]                @ old depth
    .if \ws == 8
    bic     lr, r10, #0xFF          @ ((Dacc >> 8) << 8) == Dacc & ~0xFF
    .elseif \ws < 0
    mov     lr, r10, asr #(8 - (\ws))
    .else
    mov     lr, r10, asr #8
    .if \ws
    mov     lr, lr, lsl #\ws
    .endif
    .endif
    cmp     r3, lr
    stmiagt r11!, {r0, r2, lr}      @ {u = q, p = dp, d = depth}
    add     r2, r2, #4
    subs    r1, r1, #1
    bne     4b
    add     r6, r6, r9              @ delta + m_dden
    mla     r6, r5, r7, r6          @ c = delta + m_dden + den * m
    pop     {r2, r3}
    str     r0, [r2, #K_Q]
    str     r4, [r2, #K_R]
    str     r5, [r2, #K_DEN]
    str     r6, [r2, #K_C]
    str     r7, [r2, #K_M]
    mov     r0, r11                 @ the end of the items
    pop     {r4-r11, pc}
5:  cmp     r4, #0
    blt     6f
    ldr     r3, [sp, #4]            @ dW
51: add     r0, r0, #1              @ the increment was larger: q++
    sub     r4, r4, r5
    sub     r6, r6, r8              @ delta -= dden
    add     r10, r10, r3            @ Dacc += dW
    cmp     r4, r5
    bge     52f
    add     lr, r4, r6              @ the next pixel's: rem + delta >= den + dden
    sub     lr, lr, r8
    cmp     lr, r5
    blt     1b
52: add     r7, r7, #1              @ m++
    sub     r6, r6, r5              @ delta -= den + dden
    sub     r6, r6, r8
    add     r9, r9, r8              @ m_dden += dden
    add     r12, r12, r3            @ m_dW += dW
    cmp     r4, r5
    bge     51b
    b       1b
6:  ldr     r3, [sp, #4]            @ dW
61: adds    r4, r4, r5
    sub     r0, r0, #1              @ smaller: q--
    add     r6, r6, r8              @ delta += dden
    sub     r10, r10, r3            @ Dacc -= dW
    bmi     62f
    adds    lr, r4, r6              @ the next pixel's: rem + delta < 0
    bpl     1b
62: sub     r7, r7, #1              @ m--
    add     r6, r6, r5              @ delta += den + dden
    add     r6, r6, r8
    sub     r9, r9, r8              @ m_dden -= dden
    sub     r12, r12, r3            @ m_dW -= dW
    cmp     r4, #0
    blt     61b
    b       1b
    .size \name, . - \name
    .endm

@ For P1W, in its frame: r0 k, r1 n, r2 dp, r11 out. Takes the pixels hidden by something nearer than the whole span off
@ both ends: r1 the pixels left and r2 the first one's depth word, with k's q, r, den and c that pixel's (m, a guess,
@ stays); with none left, P1W's return. Only where nobody reads the span's end state (R3DF_KF_NOEND). The span's nearest
@ depth (r12) is at one of its ends, as 0 <= q <= 256.
@ The factor of pixel k0 of a span is 256 w0 k0 / den, so both numerators here are multiples of 256, and w0 k0 <= den.
    .section .palextx,"ax",%progbits
    .global r3df_p1_trim_arm
    .type r3df_p1_trim_arm, %function
    .balign 32
r3df_p1_trim_arm:
    ldr     r5, [sp, #4]            @ dW
    ldr     r12, [r0, #K_D]
    ldr     r6, [r0, #K_DLSH]
    cmp     r5, #0
    addlt   r12, r12, r5, lsl #8
    add     r9, r2, r1, lsl #2      @ the end
    ldr     r3, [r0, #K_DSH]
    ldr     r4, [r2]
    ldr     r5, [r9, #-4]
    mov     r12, r12, asr r3
    mov     r12, r12, lsl r6
    cmp     r4, r12
    cmpgt   r5, r12
    bxgt    lr
    ldr     r3, [r0, #K_FLAGS]
    tst     r3, #0x200000           @ R3DF_KF_NOEND
    bxeq    lr
    cmp     r5, r12
    bgt     3f
1:  sub     r3, r9, r2
    cmp     r3, #16
    blo     2f
    ldmdb   r9!, {r3-r6}
    cmp     r3, r12
    cmple   r4, r12
    cmple   r5, r12
    cmple   r6, r12
    ble     1b
    add     r9, r9, #16
2:  cmp     r9, r2
    beq     6f
    ldr     r3, [r9, #-4]!
    cmp     r3, r12
    ble     2b
    add     r9, r9, #4
3:  mov     r8, r2                  @ the first pixel; the last one left is not hidden, which ends the loops
4:  sub     r3, r9, r8
    cmp     r3, #16
    blo     5f
    ldmia   r8!, {r3-r6}
    cmp     r3, r12
    cmple   r4, r12
    cmple   r5, r12
    cmple   r6, r12
    ble     4b
    sub     r8, r8, #16
5:  ldr     r3, [r8], #4
    cmp     r3, r12
    ble     5b
    sub     r8, r8, #4
    subs    r7, r8, r2
    sub     r1, r9, r8
    mov     r1, r1, lsr #2
    bxeq    lr                      @ the first pixel is still that one
    mov     r2, r8
    mov     r7, r7, lsr #2          @ the pixels taken off in front
    add     r9, r0, #K_Q
    ldmia   r9, {r3-r6, r10}        @ q r den c dden
    mla     r6, r3, r10, r6         @ 256 w0 = c + q dden
    mla     r4, r3, r5, r4          @ the numerator, q den + r
    mla     r4, r7, r6, r4          @ at the new first pixel
    mla     r5, r7, r10, r5         @ and the denominator
    mov     r4, r4, lsr #8
    rsb     r8, r5, #0
    mov     r3, #0
    .rept   8
    adds    r4, r8, r4, lsl #1
    subcc   r4, r4, r8
    adc     r3, r3, r3
    .endr
    adds    r7, r4, r8              @ (w1 0: the factor is 256)
    movcs   r4, r7
    adc     r3, r3, #0
    mul     r7, r3, r10
    sub     r6, r6, r7              @ c = 256 w0 - q dden
    stmia   r9, {r3-r6}
    bx      lr
6:  add     sp, sp, #8              @ all of it hidden: no items
    mov     r0, r11
    pop     {r4-r11, pc}
    .size r3df_p1_trim_arm, . - r3df_p1_trim_arm

    P1W r3df_p1_w0_arm, 0
    P1W r3df_p1_wm4, -4
    P1W r3df_p1_w4_arm, 4
    P1W r3df_p1_w8_arm, 8

@ ---------------------------------------------------------------------------------------------------------------
@ k2item *r3df_p1_z_arm(r3df_kspan *k, k2item *out): perspective, Z-buffer: depth D >> 8, D += dD; u = q.
@ r0 q, r1 n, r2 dp, r3 old_depth, r4 rem, r5 den, r6 delta, r7 m, r8 dden, r9 D, r10 dD, r11 out, r12 m_dden, lr depth
    .section .text.r3df_p1_z_arm,"ax",%progbits
    .global r3df_p1_z_arm
    .type r3df_p1_z_arm, %function
    .balign 32
r3df_p1_z_arm:
    push    {r4-r11, lr}
    push    {r0}
    mov     r11, r1                 @ out
    ldr     r4, [r0, #K_R]
    ldr     r5, [r0, #K_DEN]
    ldr     r6, [r0, #K_C]
    ldr     r7, [r0, #K_M]
    ldr     r8, [r0, #K_DDEN]
    ldr     r9, [r0, #K_D]
    ldr     r10, [r0, #K_DD]
    ldr     r1, [r0, #K_N]
    ldr     r2, [r0, #K_DP]
    ldr     r0, [r0, #K_Q]
    mul     r12, r8, r7             @ m_dden = dden * m
    mul     r3, r5, r7              @ den * m
    sub     r6, r6, r12
    sub     r6, r6, r3              @ delta = c - m * den - m_dden
    b       1f
4:  add     r5, r5, r8
    add     r4, r4, r6
    sub     r6, r6, r12, lsl #1
    add     r0, r0, r7
    cmp     r4, r5
    bhs     5f
1:  ldr     r3, [r2]
    mov     lr, r9, lsr #8
    add     r9, r9, r10
    cmp     r3, lr
    stmiagt r11!, {r0, r2, lr}
    add     r2, r2, #4
    subs    r1, r1, #1
    bne     4b
    add     r6, r6, r12
    mla     r6, r5, r7, r6          @ c = delta + m_dden + den * m
    pop     {r2}
    str     r0, [r2, #K_Q]
    str     r4, [r2, #K_R]
    str     r5, [r2, #K_DEN]
    str     r6, [r2, #K_C]
    str     r7, [r2, #K_M]
    str     r9, [r2, #K_D]
    mov     r0, r11
    pop     {r4-r11, pc}
5:  cmp     r4, #0
    blt     6f
51: add     r0, r0, #1              @ (as in P1W)
    sub     r4, r4, r5
    sub     r6, r6, r8
    cmp     r4, r5
    bge     52f
    add     lr, r4, r6
    sub     lr, lr, r8
    cmp     lr, r5
    blt     1b
52: add     r7, r7, #1
    sub     r6, r6, r5
    sub     r6, r6, r8
    add     r12, r12, r8
    cmp     r4, r5
    bge     51b
    b       1b
6:  adds    r4, r4, r5
    sub     r0, r0, #1
    add     r6, r6, r8
    bmi     62f
    adds    lr, r4, r6
    bpl     1b
62: sub     r7, r7, #1
    add     r6, r6, r5
    add     r6, r6, r8
    sub     r12, r12, r8
    cmp     r4, #0
    blt     6b
    b       1b
    .size r3df_p1_z_arm, . - r3df_p1_z_arm

@ ---------------------------------------------------------------------------------------------------------------
@ k2item *r3df_p1_z_eqw_arm(r3df_kspan *k, k2item *out, int32_t stepQ, int32_t stepR):
@ Equal-W perspective Z-buffer pass 1 (dden == 0, den > 0, 0 <= rem < den, 0 <= stepR < den, c = stepQ*den + stepR).
@ Zero multiplies, zero wrap branches. Specialised constant-depth (dD == 0: 11 insns/px) and sloped-depth (13 insns/px).
@ Writes back exact k->q, k->r, k->m, k->D. The remainder is kept as rem - den in r4 (dec06 rastcuts): a wrap is the sum
@ turning non-negative, one instruction less a pixel than the compare (rem, stepR < den < 2^30: no overflow).
@ r0 q, r1 n, r2 dp, r3 old, r4 rem, r5 den, r6 stepQ, r7 stepR, r8 D, r9 dD, r10 k, r11 out, r12 n_orig, lr depth
    .section .text.r3df_p1_z_eqw_arm,"ax",%progbits
    .global r3df_p1_z_eqw_arm
    .type r3df_p1_z_eqw_arm, %function
    .balign 32
r3df_p1_z_eqw_arm:
    push    {r4-r11, lr}
    mov     r10, r0                 @ k
    mov     r11, r1                 @ out
    ldr     r1, [r10, #K_N]         @ n
    cmp     r1, #0
    beq     9f
    mov     r12, r1                 @ n_orig
    mov     r6, r2                  @ stepQ
    mov     r7, r3                  @ stepR
    ldr     r0, [r10, #K_Q]         @ q
    ldr     r2, [r10, #K_DP]        @ dp
    ldr     r4, [r10, #K_R]         @ rem
    ldr     r5, [r10, #K_DEN]       @ den
    ldr     r8, [r10, #K_D]         @ D
    ldr     r9, [r10, #K_DD]        @ dD
    sub     r4, r4, r5              @ rem - den
    cmp     r9, #0
    bne     11f
    mov     lr, r8, lsr #8          @ constant depth = D >> 8
    b       21f
20: add     r0, r0, r6              @ q += stepQ
    adds    r4, r4, r7              @ rem += stepR (as rem - den: >= 0 is a wrap)
    subpl   r4, r4, r5
    addpl   r0, r0, #1
21: ldr     r3, [r2]
    cmp     r3, lr
    stmiagt r11!, {r0, r2, lr}
    add     r2, r2, #4
    subs    r1, r1, #1
    bne     20b
    b       8f
10: add     r0, r0, r6              @ q += stepQ
    adds    r4, r4, r7              @ rem += stepR (as rem - den: >= 0 is a wrap)
    subpl   r4, r4, r5
    addpl   r0, r0, #1
11: ldr     r3, [r2]
    mov     lr, r8, lsr #8
    add     r8, r8, r9              @ D += dD
    cmp     r3, lr
    stmiagt r11!, {r0, r2, lr}
    add     r2, r2, #4
    subs    r1, r1, #1
    bne     10b
8:  add     r4, r4, r5              @ rem
    str     r0, [r10, #K_Q]
    str     r4, [r10, #K_R]
    str     r8, [r10, #K_D]
    cmp     r12, #1                 @ if n_orig > 1: m = (rem < stepR) ? stepQ + 1 : stepQ
    ble     9f
    cmp     r4, r7
    addlt   r6, r6, #1
    str     r6, [r10, #K_M]
9:  mov     r0, r11
    pop     {r4-r11, pc}
    .size r3df_p1_z_eqw_arm, . - r3df_p1_z_eqw_arm
@ ---------------------------------------------------------------------------------------------------------------
@ (dec06 rastcuts: the version before the biased remainder, run with r3dcuts bit 0 clear)
@ k2item *r3df_p1_z_eqw0_arm(r3df_kspan *k, k2item *out, int32_t stepQ, int32_t stepR):
@ Equal-W perspective Z-buffer pass 1 (dden == 0, den > 0, 0 <= rem < den, 0 <= stepR < den, c = stepQ*den + stepR).
@ Zero multiplies, zero wrap branches. Specialised constant-depth (dD == 0: 11 insns/px) and sloped-depth (13 insns/px).
@ Writes back exact k->q, k->r, k->m, k->D.
@ r0 q, r1 n, r2 dp, r3 old, r4 rem, r5 den, r6 stepQ, r7 stepR, r8 D, r9 dD, r10 k, r11 out, r12 n_orig, lr depth
    .section .text.r3df_p1_z_eqw0_arm,"ax",%progbits
    .global r3df_p1_z_eqw0_arm
    .type r3df_p1_z_eqw0_arm, %function
    .balign 32
r3df_p1_z_eqw0_arm:
    push    {r4-r11, lr}
    mov     r10, r0                 @ k
    mov     r11, r1                 @ out
    ldr     r1, [r10, #K_N]         @ n
    cmp     r1, #0
    beq     9f
    mov     r12, r1                 @ n_orig
    mov     r6, r2                  @ stepQ
    mov     r7, r3                  @ stepR
    ldr     r0, [r10, #K_Q]         @ q
    ldr     r2, [r10, #K_DP]        @ dp
    ldr     r4, [r10, #K_R]         @ rem
    ldr     r5, [r10, #K_DEN]       @ den
    ldr     r8, [r10, #K_D]         @ D
    ldr     r9, [r10, #K_DD]        @ dD
    cmp     r9, #0
    bne     11f
    mov     lr, r8, lsr #8          @ constant depth = D >> 8
    b       21f
20: add     r0, r0, r6              @ q += stepQ
    add     r4, r4, r7              @ rem += stepR
    cmp     r4, r5
    subge   r4, r4, r5
    addge   r0, r0, #1
21: ldr     r3, [r2]
    cmp     r3, lr
    stmiagt r11!, {r0, r2, lr}
    add     r2, r2, #4
    subs    r1, r1, #1
    bne     20b
    b       8f
10: add     r0, r0, r6              @ q += stepQ
    add     r4, r4, r7              @ rem += stepR
    cmp     r4, r5
    subge   r4, r4, r5
    addge   r0, r0, #1
11: ldr     r3, [r2]
    mov     lr, r8, lsr #8
    add     r8, r8, r9              @ D += dD
    cmp     r3, lr
    stmiagt r11!, {r0, r2, lr}
    add     r2, r2, #4
    subs    r1, r1, #1
    bne     10b
8:  str     r0, [r10, #K_Q]
    str     r4, [r10, #K_R]
    str     r8, [r10, #K_D]
    cmp     r12, #1                 @ if n_orig > 1: m = (rem < stepR) ? stepQ + 1 : stepQ
    ble     9f
    cmp     r4, r7
    addlt   r6, r6, #1
    str     r6, [r10, #K_M]
9:  mov     r0, r11
    pop     {r4-r11, pc}
    .size r3df_p1_z_eqw0_arm, . - r3df_p1_z_eqw0_arm

@ ---------------------------------------------------------------------------------------------------------------
@ int32_t r3df_white8_eqw_flatzt_arm(const r3df_kspan *k, int32_t stepQ, int32_t stepR):
@ Single-pass white 8-bit textured perspective Z-buffer kernel for dden == 0, dD == 0, dT == 0, dsh == 8, dlsh == 0,
@ !flip, !onlyTrans, e0 <= e1. Handles left/interior/right edge-bit phases in one pass with zero mla and zero k2list.
@ Specialised fast paths for constant S (dS == 0: 7 insns/px, skips alpha-0 spans entirely) and exact stepR == 0
@ (12/13 insns/px, 6 insns/Z-fail, zero wrap/rem math, zero load-use stall). Returns final remainder rem.
@ Loop regs: r0 dp, r1 cnt, r2 S_cur, r3 rem, r4 depth, r5 attr, r6 stepS, r7 dS/old, r8 den, r9 stepR,
@            r10 rowBase, r11 lut, r12 maskS, lr scratch. Stack: pending (count, attr) pairs ending in a zero count.
@ The colour is K_CO bytes from the depth word (rfin): r8 in loops C, A0, B0; r5 in A and B (below).
    .section .text.r3df_white8_eqw_flatzt_arm,"ax",%progbits
    .global r3df_white8_eqw_flatzt_arm
    .type r3df_white8_eqw_flatzt_arm, %function
    .balign 32
r3df_white8_eqw_flatzt_arm:
    push    {r4-r11, lr}
    ldr     r12, [r0, #K_N]         @ n
    cmp     r12, #0
    ldreq   r0, [r0, #K_R]
    beq     99f
    mov     r6, r1                  @ stepQ
    mov     r9, r2                  @ stepR
    mov     r1, #0
    push    {r1, r5}                @ zero-count sentinel beneath pending phases
    ldr     r5, [r0, #K_ATTRI]      @ attrI
    ldr     r4, [r0, #K_ATTR]       @ attrE
    cmp     r4, r5
    moveq   r1, r12                 @ single phase (n, attrI)
    beq     1f
    ldr     r7, [r0, #K_E0]         @ e0 (guaranteed <= e1)
    ldr     r8, [r0, #K_E1]         @ e1
    cmp     r7, #0
    movlt   r7, #0
    cmp     r7, r12
    movgt   r7, r12                 @ e0c in [0, n]
    cmp     r8, #0
    movlt   r8, #0
    cmp     r8, r12
    movgt   r8, r12                 @ e1c in [0, n]
    subs    r10, r8, r7             @ nM = e1c - e0c
    bgt     2f
    mov     r1, r12                 @ nM == 0: entire span is attrE
    mov     r5, r4
    b       1f
2:  subs    r11, r12, r8            @ nR = n - e1c
    mov     r1, r11
    pushgt  {r1, r4}                @ last phase (nR, attrE)
    cmp     r7, #0
    mov     r1, r10
    beq     1f                      @ start with the interior
    push    {r1, r5}                @ middle phase (nM, attrI)
    mov     r1, r7                  @ first phase (nL, attrE)
    mov     r5, r4
1:  ldr     r10, [r0, #K_T]
    ldr     r11, [r0, #K_MASKT]
    ldr     r12, [r0, #K_SHT]
    and     r10, r11, r10, lsr #16
    ldr     r3, [r0, #K_ROWFLAGS]      @ optional row flags
    cmp     r3, #0
    ldrbne  r3, [r3, r10]
    ldr     lr, [r0, #K_FLAGS]
    tst     r3, #2
    orrne   lr, lr, #0x100000       @ every texel on this row is opaque
    tst     r3, #1
    ldr     r11, [r0, #K_TEX8]
    add     r10, r11, r10, lsl r12  @ rowBase = tex8 + (((T >> 16) & maskT) << shT)
    ldr     r2, [r0, #K_S]
    ldr     r7, [r0, #K_DS]
    movne   r7, #0                  @ one colour across the row
    ldr     r3, [r0, #K_Q]
    mla     r2, r7, r3, r2          @ S_cur = S + dS * q (ARMv5TE: Rd=r2 != Rm=r7)
    mul     r6, r7, r6              @ stepS = dS * stepQ (ARMv5TE: Rd=r6 != Rm=r7)
    ldr     r3, [r0, #K_R]          @ rem
    ldr     r4, [r0, #K_D]
    mov     r4, r4, lsr #8          @ constant depth = D >> 8
    ldr     r8, [r0, #K_DEN]        @ den
    ldr     r11, [r0, #K_LUT]       @ lut
    ldr     r12, [r0, #K_MASKS]     @ maskS
    cmp     r9, #0                  @ stepR == 0 (no remainder wrap; r3 untouched -> returns exact rem): C, A0, B0
    beq     6f
    cmp     r7, #0
    bne     5f                      @ dS != 0, stepR != 0: the general loops
    tst     lr, #0x200000           @ dS == 0, stepR != 0: loop C only with R3DF_KF_NOEND (no exact rem needed)
    beq     5f
6:  ldr     r8, [r0, #K_CO]         @ (no den in loops C, A0, B0)
    ldr     r0, [r0, #K_DP]         @ dp
    sub     r8, r8, #4              @ the colour, from the post-incremented depth pointer
    cmp     r7, #0                  @ dS == 0? (constant texel across entire span)
    bne     4f
    and     r2, r12, r2, lsr #16
    ldrb    r2, [r10, r2]
    ldr     r2, [r11, r2, lsl #2]
    tst     r2, #0xFC0000
    beq     91f                     @ entire span is transparent: discard the pending phases
    orr     r2, r2, #0x4000000
@ Loop C: constant texel (dS == 0), 7 insns/px, zero branches on Z-fail
30: ldr     lr, [r0], #4
    cmp     lr, r4
    strgt   r2, [r0, r8]
    strgt   r4, [r0, #-4]
    strgt   r5, [r0, #1020]
    subs    r1, r1, #1
    bne     30b
    pop     {r1, r5}                @ count and attribute of the next phase
    cmp     r1, #0
    bgt     30b
    b       90f
4:  tst     lr, #0x100000           @ R3DF_KF_OPAQUETEX
    beq     51f
@ Loop A0: stepR == 0, R3DF_KF_OPAQUETEX (12 insns/opaque px, 6 insns/Z-fail px, zero load-use stall)
41: ldr     r7, [r0], #4
    and     lr, r12, r2, lsr #16
    add     r2, r2, r6
    cmp     r7, r4
    ble     42f
    ldrb    lr, [r10, lr]
    ldr     lr, [r11, lr, lsl #2]
    orr     lr, lr, #0x4000000
    str     lr, [r0, r8]
    str     r4, [r0, #-4]
    str     r5, [r0, #1020]
42: subs    r1, r1, #1
    bne     41b
    pop     {r1, r5}                @ count and attribute of the next phase
    cmp     r1, #0
    bgt     41b
    b       90f
@ Loop B0: stepR == 0, alpha-0 check (13 insns/drawn or alpha-0 px, 6 insns/Z-fail px)
51: ldr     r7, [r0], #4
    and     lr, r12, r2, lsr #16
    add     r2, r2, r6
    cmp     r7, r4
    ble     52f
    ldrb    lr, [r10, lr]
    ldr     lr, [r11, lr, lsl #2]
    tst     lr, #0xFC0000
    orrne   lr, lr, #0x4000000
    strne   lr, [r0, r8]
    strne   r4, [r0, #-4]
    strne   r5, [r0, #1020]
52: subs    r1, r1, #1
    bne     51b
    pop     {r1, r5}                @ count and attribute of the next phase
    cmp     r1, #0
    bgt     51b
    b       90f
@ Loops A and B take every register: the current phase stays on the stack (its attribute at [sp, #4]), r5 holds
@ K_CO - 4 and r3 holds rem - den (a wrap is the sum turning non-negative: one instruction less than a compare)
5:  push    {r1, r5}                @ the current phase
    ldr     r5, [r0, #K_CO]
    ldr     r0, [r0, #K_DP]         @ dp
    sub     r5, r5, #4              @ the colour, from the post-incremented depth pointer
    sub     r3, r3, r8              @ rem - den
    tst     lr, #0x100000           @ R3DF_KF_OPAQUETEX
    beq     21f
    b       11f
@ Loop A: general stepR != 0, R3DF_KF_OPAQUETEX (17 insns/opaque px, 8 insns/Z-fail px)
10: add     r2, r2, r6              @ S_cur += stepS
    adds    r3, r3, r9              @ rem += stepR (kept as rem - den: >= 0 is a wrap)
    subpl   r3, r3, r8
    addpl   r2, r2, r7              @ S_cur += dS on wrap
11: ldr     lr, [r0], #4
    cmp     lr, r4
    ble     12f
    and     lr, r12, r2, lsr #16
    ldrb    lr, [r10, lr]
    ldr     lr, [r11, lr, lsl #2]
    orr     lr, lr, #0x4000000
    str     lr, [r0, r5]
    ldr     lr, [sp, #4]            @ the phase's attribute
    str     r4, [r0, #-4]
    str     lr, [r0, #1020]
12: subs    r1, r1, #1
    bne     10b
    ldr     r1, [sp, #8]!           @ the next phase (the sentinel's zero count ends it)
    cmp     r1, #0
    bgt     10b
    b       92f
@ Loop B: general stepR != 0, alpha-0 check (18 insns/drawn px, 15 alpha-0 px, 8 insns/Z-fail px)
20: add     r2, r2, r6
    adds    r3, r3, r9
    subpl   r3, r3, r8
    addpl   r2, r2, r7
21: ldr     lr, [r0], #4
    cmp     lr, r4
    ble     22f
    and     lr, r12, r2, lsr #16
    ldrb    lr, [r10, lr]
    ldr     lr, [r11, lr, lsl #2]
    tst     lr, #0xFC0000
    orrne   lr, lr, #0x4000000
    strne   lr, [r0, r5]
    ldrne   lr, [sp, #4]
    strne   r4, [r0, #-4]
    strne   lr, [r0, #1020]
22: subs    r1, r1, #1
    bne     20b
    ldr     r1, [sp, #8]!
    cmp     r1, #0
    bgt     20b
92: add     r0, r3, r8              @ rem
    pop     {r1, r2, r4-r11, pc}    @ (the sentinel into r1, r2)
90: mov     r0, r3                  @ return rem_final
99: pop     {r4-r11, pc}
91: pop     {r1, r5}
    cmp     r1, #0
    bne     91b
    b       90b
    .size r3df_white8_eqw_flatzt_arm, . - r3df_white8_eqw_flatzt_arm

@ ---------------------------------------------------------------------------------------------------------------
@ int32_t r3df_trans8_eqw_flatzt_arm(const r3df_kspan *k, int32_t stepQ, int32_t stepR):
@ Single-pass white-RGB translucent 8-bit textured perspective Z-buffer kernel for dden == 0, dD == 0, dT == 0,
@ dsh == 8, dlsh == 0, !flip, !onlyTrans, !transNewDepth, blending on, color == 0xFFFFFF, e0 <= e1.
@ LUT entries carry bits 31:24 == 0, so cmp lr, #0x040000 rejects alpha 0 and cmp lr, #0xFC0000 separates opaque
@ alpha 63 (inline write with exact phase attr) from 1..62 (out-of-line icolor63 blend).
@ Returns final remainder rem after (n - 1) steps.
@ [sp]: 0 cnt1, 4 attr1, 8 cnt2, 12 attr2, 16 keepMask, 20 transAttr, 24 polyId6, 28 retLabel, 32 the current
@ phase's attribute (rfin: r5 holds K_CO - 4, the colour from the post-incremented depth pointer; loop T keeps
@ rem - den in r3)
    .section .text.r3df_trans8_eqw_flatzt_arm,"ax",%progbits
    .global r3df_trans8_eqw_flatzt_arm
    .type r3df_trans8_eqw_flatzt_arm, %function
    .balign 32
r3df_trans8_eqw_flatzt_arm:
    push    {r4-r11, lr}
    sub     sp, sp, #36
    ldr     r12, [r0, #K_N]         @ n
    cmp     r12, #0
    ldreq   r0, [r0, #K_R]
    beq     99f
    mov     r6, r1                  @ stepQ
    mov     r9, r2                  @ stepR
    mov     r1, #0
    str     r1, [sp, #0]            @ cnt1 = 0
    str     r1, [sp, #8]            @ cnt2 = 0
    ldr     r2, [r0, #K_FOGBIT]
    ldr     r3, =0x403F
    orr     r2, r2, r3
    str     r2, [sp, #16]           @ keepMask = 0x403F | fogBit
    ldr     r2, [r0, #K_POLYID]
    mov     r2, r2, lsl #6
    str     r2, [sp, #24]           @ polyId << 6
    orr     r2, r2, #0x1000
    str     r2, [sp, #20]           @ transAttr = 0x1000 | (polyId << 6)
    ldr     r5, [r0, #K_ATTRI]      @ attrI
    ldr     r4, [r0, #K_ATTR]       @ attrE
    cmp     r4, r5
    moveq   r1, r12                 @ single phase (n, attrI)
    beq     1f
    ldr     r7, [r0, #K_E0]         @ e0 (guaranteed <= e1)
    ldr     r8, [r0, #K_E1]         @ e1
    cmp     r7, #0
    movlt   r7, #0
    cmp     r7, r12
    movgt   r7, r12
    cmp     r8, #0
    movlt   r8, #0
    cmp     r8, r12
    movgt   r8, r12
    subs    r10, r8, r7
    bgt     2f
    mov     r1, r12
    mov     r5, r4
    b       1f
2:  sub     r11, r12, r8
    cmp     r7, #0
    beq     3f
    mov     r1, r7
    str     r10, [sp, #0]
    str     r5, [sp, #4]
    mov     r5, r4
    cmp     r11, #0
    strgt   r11, [sp, #8]
    strgt   r4, [sp, #12]
    b       1f
3:  mov     r1, r10
    cmp     r11, #0
    strgt   r11, [sp, #0]
    strgt   r4, [sp, #4]
1:  ldr     r10, [r0, #K_T]
    ldr     r11, [r0, #K_MASKT]
    ldr     r12, [r0, #K_SHT]
    and     r10, r11, r10, lsr #16
    ldr     r11, [r0, #K_TEX8]
    add     r10, r11, r10, lsl r12  @ rowBase
    ldr     r2, [r0, #K_S]
    ldr     r7, [r0, #K_DS]
    ldr     r3, [r0, #K_Q]
    mla     r2, r7, r3, r2          @ S_cur = S + dS * q
    mul     r6, r7, r6              @ stepS = dS * stepQ
    ldr     r3, [r0, #K_R]          @ rem
    ldr     r4, [r0, #K_D]
    mov     r4, r4, lsr #8          @ constant depth = D >> 8
    ldr     r8, [r0, #K_DEN]        @ den
    ldr     r11, [r0, #K_LUT]       @ lut
    ldr     r12, [r0, #K_MASKS]     @ maskS
    str     r5, [sp, #32]           @ the current phase's attribute (r5: the colour offset)
    ldr     r5, [r0, #K_CO]
    ldr     r0, [r0, #K_DP]         @ dp
    sub     r5, r5, #4              @ the colour, from the post-incremented depth pointer
    cmp     r9, #0                  @ stepR == 0?
    bne     15f
    adr     lr, 42f
    str     lr, [sp, #28]
@ Loop T0: stepR == 0 (r3 untouched -> returns exact rem)
41: ldr     r7, [r0], #4
    and     lr, r12, r2, lsr #16
    add     r2, r2, r6
    cmp     r7, r4
    ble     42f
    ldrb    lr, [r10, lr]
    ldr     lr, [r11, lr, lsl #2]
    cmp     lr, #0x040000           @ alpha == 0?
    blo     42f
    cmp     lr, #0xFC0000           @ alpha == 63?
    blo     50f
    orr     lr, lr, #0x4000000
    str     lr, [r0, r5]
    ldr     lr, [sp, #32]           @ the phase's attribute
    str     r4, [r0, #-4]
    str     lr, [r0, #1020]
42: subs    r1, r1, #1
    bne     41b
    ldr     r1, [sp, #0]
    cmp     r1, #0
    beq     90f
    ldr     lr, [sp, #4]
    str     lr, [sp, #32]
    ldr     lr, [sp, #8]
    str     lr, [sp, #0]
    ldr     lr, [sp, #12]
    str     lr, [sp, #4]
    mov     lr, #0
    str     lr, [sp, #8]
    b       41b
15: adr     lr, 12f
    str     lr, [sp, #28]
    sub     r3, r3, r8              @ rem - den (a wrap: the sum turning non-negative)
    b       11f
@ Loop T: general stepR != 0
10: add     r2, r2, r6
    adds    r3, r3, r9
    subpl   r3, r3, r8
    addpl   r2, r2, r7
11: ldr     lr, [r0], #4
    cmp     lr, r4
    ble     12f
    and     lr, r12, r2, lsr #16
    ldrb    lr, [r10, lr]
    ldr     lr, [r11, lr, lsl #2]
    cmp     lr, #0x040000
    blo     12f
    cmp     lr, #0xFC0000
    blo     50f
    orr     lr, lr, #0x4000000
    str     lr, [r0, r5]
    ldr     lr, [sp, #32]           @ the phase's attribute
    str     r4, [r0, #-4]
    str     lr, [r0, #1020]
12: subs    r1, r1, #1
    bne     10b
    ldr     r1, [sp, #0]
    cmp     r1, #0
    beq     92f
    ldr     lr, [sp, #4]
    str     lr, [sp, #32]
    ldr     lr, [sp, #8]
    str     lr, [sp, #0]
    ldr     lr, [sp, #12]
    str     lr, [sp, #4]
    mov     lr, #0
    str     lr, [sp, #8]
    b       10b
@ Out-of-line translucent blend (1 <= a6 <= 62, !transNewDepth)
50: push    {r1-r3, r6-r11}         @ 36 bytes: sp+52 keepMask, +56 transAttr, +60 polyId6, +64 retLabel
    ldr     r9, [r0, #1020]         @ old attributes
    tst     r9, #0x1000
    beq     51f
    and     r2, r9, #0xFC0
    ldr     r3, [sp, #60]
    cmp     r2, r3
    beq     59f                     @ translucent with same polygon ID: skip
51: ldr     r8, [r0, r5]            @ old colour
    tst     r8, #0xFC0000
    beq     55f                     @ over empty pixel: write col directly (lr already holds col)
    mov     r10, lr                 @ r10 = col (with a6 << 18 intact)
    mov     r1, lr, lsr #18         @ a6
    ldr     r2, =0x8209
    mul     r6, r1, r2              @ a * 0x8209
    rsb     r3, r1, #0x3F
    mul     r7, r3, r2              @ (63 - a) * 0x8209
    and     r2, r8, #0x3F           @ red: v1
    and     r3, r10, #0x3F          @ v2
    subs    r11, r3, r2
    mulge   lr, r11, r6
    addge   lr, r2, lr, lsr #21
    rsblt   r11, r11, #0
    mullt   lr, r11, r7
    addlt   lr, r3, lr, lsr #21
    and     r2, r8, #0xFC0          @ green
    mov     r2, r2, lsr #6
    and     r3, r10, #0xFC0
    mov     r3, r3, lsr #6
    subs    r11, r3, r2
    mulge   r1, r11, r6
    addge   r1, r2, r1, lsr #21
    rsblt   r11, r11, #0
    mullt   r1, r11, r7
    addlt   r1, r3, r1, lsr #21
    orr     lr, lr, r1, lsl #6
    and     r2, r8, #0x3F000        @ blue
    mov     r2, r2, lsr #12
    and     r3, r10, #0x3F000
    mov     r3, r3, lsr #12
    subs    r11, r3, r2
    mulge   r1, r11, r6
    addge   r1, r2, r1, lsr #21
    rsblt   r11, r11, #0
    mullt   r1, r11, r7
    addlt   r1, r3, r1, lsr #21
    orr     lr, lr, r1, lsl #12
    and     r2, r8, #0xFC0000       @ alpha: max(old, col)
    and     r3, r10, #0xFC0000
    cmp     r2, r3
    movlo   r2, r3
    orr     lr, lr, r2
55: orr     lr, lr, #0x4000000
    str     lr, [r0, r5]
    ldr     r2, [sp, #52]
    and     r9, r9, r2
    ldr     r3, [sp, #56]
    orr     r9, r9, r3
    str     r9, [r0, #1020]
59: ldr     lr, [sp, #64]
    pop     {r1-r3, r6-r11}
    bx      lr
92: add     r3, r3, r8              @ rem
90: mov     r0, r3
99: add     sp, sp, #36
    pop     {r4-r11, pc}
    .ltorg
    .size r3df_trans8_eqw_flatzt_arm, . - r3df_trans8_eqw_flatzt_arm

@ ---------------------------------------------------------------------------------------------------------------
@ uint32_t r3df_edge_mark_arm(uint32_t *at, const uint32_t *atU, const uint32_t *atD, const uint32_t *edge6, int count,
@                              intptr_t fbOff)
@ Interior 4-aligned edge marking over count pixels (count > 0, count % 4 == 0, 4 <= x <= 252 - count).
@ Relies on dp == at - 1024, dpU == atU - 1024, dpD == atD - 1024 (lblk & clrRow layout); the colour at fbOff bytes
@ from the attribute word (-2048 in the ring, the output row in a direct frame: rfin). Returns the OR of the
@ attribute words (a direct frame's coverage, r3df_raster.c r3df_finish_direct).
@ r0 at, r1 atU, r2 atD, r3 edge6, [sp,#36] count -> r8, [sp,#40] fbOff -> r11, r10 the OR, r9 p
    .section .text.r3df_edge_mark_arm,"ax",%progbits
    .global r3df_edge_mark_arm
    .type r3df_edge_mark_arm, %function
    .balign 32
r3df_edge_mark_arm:
    push    {r4-r11, lr}
    ldr     r8, [sp, #36]           @ count (9 regs pushed = 36 bytes)
    ldr     r11, [sp, #40]          @ fbOff
    mov     r10, #0
1:  ldmia   r0!, {r4, r5, r6, r7}
    orr     r12, r4, r5
    orr     lr, r6, r7
    orr     r12, r12, lr
    orr     r10, r10, r12
    tst     r12, #0x4000
    bne     2f
    add     r1, r1, #16
    add     r2, r2, #16
    subs    r8, r8, #4
    bgt     1b
    mov     r0, r10
    pop     {r4-r11, pc}
2:  sub     r9, r0, #16             @ p = &at[x4]
3:  ldr     r4, [r9]
    tst     r4, #0x4000
    beq     5f
    and     r5, r4, #0x3F           @ id
    ldr     r6, [r9, #-4]           @ at[x - 1]
    ldr     r7, [r9, #4]            @ at[x + 1]
    ldr     r12, [r1]               @ atU[x]
    ldr     lr, [r2]                @ atD[x]
    eor     r6, r6, r5
    eor     r7, r7, r5
    eor     r12, r12, r5
    eor     lr, lr, r5
    orr     r4, r6, r7
    orr     r4, r4, r12
    orr     r4, r4, lr
    tst     r4, #0x3F
    beq     5f                      @ all 4 neighbors match id: skip all dep[] loads!
    ldr     r4, [r9, #-1024]        @ d = dp[x] (loaded only when at least one neighbor differs)
    tst     r6, #0x3F
    beq     31f
    ldr     r6, [r9, #-1028]        @ dp[x - 1]
    cmp     r4, r6
    blt     4f
31: tst     r7, #0x3F
    beq     32f
    ldr     r7, [r9, #-1020]        @ dp[x + 1]
    cmp     r4, r7
    blt     4f
32: tst     r12, #0x3F
    beq     33f
    ldr     r12, [r1, #-1024]       @ dpU[x]
    cmp     r4, r12
    blt     4f
33: tst     lr, #0x3F
    beq     5f
    ldr     lr, [r2, #-1024]        @ dpD[x]
    cmp     r4, lr
    bge     5f
4:  mov     r7, r5, lsr #3
    ldr     r7, [r3, r7, lsl #2]
    str     r7, [r9, r11]           @ fb[x] = edge6[id >> 3]
5:  add     r9, r9, #4
    add     r1, r1, #4
    add     r2, r2, #4
    cmp     r9, r0
    bne     3b
    subs    r8, r8, #4
    bgt     1b
    mov     r0, r10
    pop     {r4-r11, pc}
    .size r3df_edge_mark_arm, . - r3df_edge_mark_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void r3df_edge_units_arm(const uint32_t *at, intptr_t dU, intptr_t dD, const uint32_t *edge6, uint32_t m, intptr_t fbOff)
@ (EXP-0118) The same marks, of a line's units of 8 pixels in m (bit x >> 3) alone: a cache line of attribute words each,
@ and the others are never read. dU, dD: from at to the attribute words of the lines above and below, less 4. (Pixels 0
@ and 255 have a neighbour outside the line: r3dx_rows.c does them and takes their bit 14 off first.)
@ r0 the unit's end, r1 dU, r2 dD, r3 edge6, r10 m, r11 fbOff - 4, r9 the next pixel, r8 at
    .section .palextx,"ax",%progbits
    .global r3df_edge_units_arm
    .type r3df_edge_units_arm, %function
    .balign 32
r3df_edge_units_arm:
    push    {r4-r11, lr}
    ldr     r10, [sp, #36]
    ldr     r11, [sp, #40]
    mov     r8, r0
    sub     r11, r11, #4
1:  clz     r4, r10                 @ from the right
    rsb     r4, r4, #31
    mov     r5, #1
    bic     r10, r10, r5, lsl r4
    add     r9, r8, r4, lsl #5
    add     r0, r9, #16
    ldmia   r9, {r4, r5, r6, r7}
    orr     r4, r4, r5
    orr     r6, r6, r7
    orr     r4, r4, r6
    tst     r4, #0x4000
    bne     3f
2:  tst     r0, #31                 @ the second half (at is a multiple of 32: r0 one: it was)
    beq     6f
    mov     r9, r0
    add     r0, r0, #16
    ldmia   r9, {r4, r5, r6, r7}
    orr     r4, r4, r5
    orr     r6, r6, r7
    orr     r4, r4, r6
    tst     r4, #0x4000
    beq     6f
3:  ldr     r4, [r9], #4
    tst     r4, #0x4000
    bne     5f
4:  cmp     r9, r0
    bne     3b
    b       2b
5:  and     r5, r4, #0x3F           @ id
    ldr     r6, [r9, #-8]           @ at[x - 1]
    ldr     r7, [r9]                @ at[x + 1]
    ldr     r12, [r9, r1]           @ atU[x]
    ldr     lr, [r9, r2]            @ atD[x]
    eor     r6, r6, r5
    eor     r7, r7, r5
    eor     r12, r12, r5
    eor     lr, lr, r5
    orr     r4, r6, r7
    orr     r4, r4, r12
    orr     r4, r4, lr
    tst     r4, #0x3F
    beq     4b                      @ the polygon's own on all four sides
    ldr     r4, [r9, #-1028]        @ d = dp[x]
    tst     r6, #0x3F
    beq     51f
    ldr     r6, [r9, #-1032]        @ dp[x - 1]
    cmp     r4, r6
    blt     54f
51: tst     r7, #0x3F
    beq     52f
    ldr     r7, [r9, #-1024]        @ dp[x + 1]
    cmp     r4, r7
    blt     54f
52: tst     r12, #0x3F
    beq     53f
    add     r12, r9, r1
    ldr     r12, [r12, #-1024]      @ dpU[x]
    cmp     r4, r12
    blt     54f
53: tst     lr, #0x3F
    beq     4b
    add     lr, r9, r2
    ldr     lr, [lr, #-1024]        @ dpD[x]
    cmp     r4, lr
    bge     4b
54: mov     r7, r5, lsr #3
    ldr     r7, [r3, r7, lsl #2]
    str     r7, [r9, r11]           @ fb[x] = edge6[id >> 3]
    b       4b
6:  cmp     r10, #0
    bne     1b
    pop     {r4-r11, pc}
    .size r3df_edge_units_arm, . - r3df_edge_units_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void r3df_fill_words_arm(uint32_t *dst, uint32_t val, int n)
@ 4-byte aligned word fill with 8-word stmia bursts.
    .section .text.r3df_fill_words_arm,"ax",%progbits
    .global r3df_fill_words_arm
    .type r3df_fill_words_arm, %function
    .balign 32
r3df_fill_words_arm:
    cmp     r2, #8
    blt     3f
    push    {r4-r9}
    mov     r3, r1
    mov     r4, r1
    mov     r5, r1
    mov     r6, r1
    mov     r7, r1
    mov     r8, r1
    mov     r9, r1
    subs    r2, r2, #8
1:  stmia   r0!, {r1, r3-r9}
    subs    r2, r2, #8
    bge     1b
    adds    r2, r2, #8
    pop     {r4-r9}
    bxeq    lr
3:  cmp     r2, #0
    bxle    lr
4:  str     r1, [r0], #4
    subs    r2, r2, #1
    bne     4b
    bx      lr
    .size r3df_fill_words_arm, . - r3df_fill_words_arm

@ ---------------------------------------------------------------------------------------------------------------
@ uint32_t r3df_copy_cov_arm(uint32_t *dst, const uint32_t *src, int n)
@ 4-byte aligned copy of n RGBA6 words, returning coverage:
@   3 = all words have alpha == 63 (0xFC0000), 2 = all have alpha != 0 (some < 63), 1 = some has alpha == 0.
@ dst == src: a direct frame's row (EXP-0118), its coverage alone (r3df_cov_arm).
    .section .text.r3df_copy_cov_arm,"ax",%progbits
    .global r3df_copy_cov_arm
    .type r3df_copy_cov_arm, %function
    .balign 32
r3df_copy_cov_arm:
    cmp     r0, r1
    beq     r3df_cov_arm
    push    {r4-r11, lr}
    mov     r3, #3
    mov     r12, #0xFC0000
    subs    r2, r2, #8
    blt     25f
1:  ldmia   r1!, {r4-r11}
    stmia   r0!, {r4-r11}
    cmp     r3, #1
    beq     2f
    and     lr, r4, r5
    and     lr, lr, r6
    and     lr, lr, r7
    and     lr, lr, r8
    and     lr, lr, r9
    and     lr, lr, r10
    and     lr, lr, r11
    and     lr, lr, r12
    cmp     lr, r12
    beq     2f
    mov     r3, #2
    tst     r4, r12
    tstne   r5, r12
    tstne   r6, r12
    tstne   r7, r12
    tstne   r8, r12
    tstne   r9, r12
    tstne   r10, r12
    tstne   r11, r12
    moveq   r3, #1
2:  subs    r2, r2, #8
    bge     1b
25: adds    r2, r2, #8
    beq     9f
3:  ldr     r4, [r1], #4
    str     r4, [r0], #4
    ands    lr, r4, r12
    moveq   r3, #1
    beq     4f
    cmp     lr, r12
    beq     4f
    cmp     r3, #3
    moveq   r3, #2
4:  subs    r2, r2, #1
    bne     3b
9:  mov     r0, r3
    pop     {r4-r11, pc}
    .size r3df_copy_cov_arm, . - r3df_copy_cov_arm

@ ---------------------------------------------------------------------------------------------------------------
@ uint32_t r3df_cov_arm(const uint32_t *, const uint32_t *row, int n): the coverage of n words (r3df_copy_cov_arm's
@ answer) without a copy: r3df_dcov when that is known; 1 for less than a line over a clear plane of alpha 0; 3 for a
@ line the walker proved opaque, and else the words it did not prove are read (r3df_solid, r3df_full). Out of line: the
@ copy's code stays put
    .section .palextx,"ax",%progbits
    .global r3df_cov_arm
    .type r3df_cov_arm, %function
    .balign 32
r3df_cov_arm:
    ldr     r3, 9f
    ldr     r0, [r3]
    cmp     r0, #0
    bxne    lr                      @ known
    push    {r4-r10, lr}
    ldr     r3, 9f + 4
    ldmia   r3, {r4, r6, r7}        @ r3df_solid: ln fb clear0
    cmp     r2, #256
    bne     7f
    cmp     r4, #0
    beq     8f
    sub     r6, r1, r6
    ldr     r4, [r4, r6, lsr #8]    @ the line's b1 | a << 8 | ...: a word for 1,024 bytes
    mov     r0, #3
    and     r5, r4, #0xFF
    and     r4, r4, #0xFF00
    cmp     r5, r4, lsr #8
    poplo   {r4-r10, pc}            @ a > b1
    mov     r4, r4, lsr #8          @ a .. b1 are not proved: the groups of eight they lie in are read, no others
    bic     r4, r4, #7
    orr     r5, r5, #7
    add     r1, r1, r4, lsl #2
    sub     r2, r5, r4
    add     r2, r2, #1
    b       .Lcovgroups
7:  cmp     r7, #0
    movne   r0, #1
    popne   {r4-r10, pc}
.Lcovall:
8:
    mov     r12, #0xFC0000
    mov     r3, r12                 @ the AND of every alpha
    mov     r0, #3
    subs    r2, r2, #8
    blt     2f
1:  ldmia   r1!, {r4-r10, lr}
    tst     r4, r12
    tstne   r5, r12
    tstne   r6, r12
    tstne   r7, r12
    tstne   r8, r12
    tstne   r9, r12
    tstne   r10, r12
    tstne   lr, r12
    beq     5f                      @ an alpha of 0: 1, whatever follows
    and     r3, r3, r4
    and     r3, r3, r5
    and     r3, r3, r6
    and     r3, r3, r7
    and     r3, r3, r8
    and     r3, r3, r9
    and     r3, r3, r10
    and     r3, r3, lr
    subs    r2, r2, #8
    bge     1b
2:  adds    r2, r2, #8
    beq     4f
3:  ldr     r4, [r1], #4
    tst     r4, r12
    beq     5f
    and     r3, r3, r4
    subs    r2, r2, #1
    bne     3b
4:  cmp     r3, r12
    movne   r0, #2
    pop     {r4-r10, pc}
5:  mov     r0, #1
    pop     {r4-r10, pc}
9:  .word   r3df_dcov
    .word   r3df_solid
    .size r3df_cov_arm, . - r3df_cov_arm
    @ from the first pixel r4 (row r1) r2 pixels are not proved from the ends: those in groups with their bit in r3df_full
    @ are not read either; r6 1,024 times the line
    .section .palextz,"ax",%progbits
    .balign 32
.Lcovgroups:
    ldr     r7, 9f
    ldr     r7, [r7, r6, lsr #8]
    mvn     r5, #0
    cmp     r7, #0
    beq     .Lcovall
    sub     r1, r1, r4, lsl #2      @ the row
    mov     r2, r2, lsr #3          @ (1 .. 32)
    mov     r4, r4, lsr #3
    rsb     r2, r2, #32
    mov     r5, r5, lsr r2
    mov     r5, r5, lsl r4
    bics    r2, r5, r7              @ the groups to read
    popeq   {r4-r10, pc}            @ (r0 3)
    mov     r12, #0xFC0000
    mov     r3, r12
1:  rsb     r0, r2, #0              @ the lowest of them
    and     r0, r0, r2
    eor     r2, r2, r0
    clz     r0, r0
    rsb     r0, r0, #31
    add     r0, r1, r0, lsl #5
    ldmia   r0, {r4-r10, lr}
    tst     r4, r12
    tstne   r5, r12
    tstne   r6, r12
    tstne   r7, r12
    tstne   r8, r12
    tstne   r9, r12
    tstne   r10, r12
    tstne   lr, r12
    moveq   r0, #1                  @ an alpha of 0
    popeq   {r4-r10, pc}
    and     r3, r3, r4
    and     r3, r3, r5
    and     r3, r3, r6
    and     r3, r3, r7
    and     r3, r3, r8
    and     r3, r3, r9
    and     r3, r3, r10
    and     r3, r3, lr
    cmp     r2, #0
    bne     1b
    cmp     r3, r12
    moveq   r0, #3
    movne   r0, #2
    pop     {r4-r10, pc}
9:  .word   r3df_full

@ ---------------------------------------------------------------------------------------------------------------
@ void r3df_p2_white<8|16>_arm(const r3df_kspan *k, k2item *it, int count): the white class (modulation by
@ white, alpha 31, opaque texture format), no flip/clamp: texel = lut[tex[((t & maskT) << shT) + (s & maskS)]] with
@ s = (S + dS * u) >> 16 and (t & maskT) << shT = ((T << shT) + (dT << shT) * u) >> 16 & (maskT << shT) (exact
@ mod 2^32 for textures of at most 2^16 texels); alpha 0 skipped (unless R3DF_KF_OPAQUETEX); colour | bit 26, depth,
@ the interior attribute. Uses sentinel it[count].p = NULL. The colour K_CO bytes from the depth (rfin): r1 holds
@ K_CO, the interior attribute is read from [sp] per drawn pixel (in the load slot of the texel fetch).
@ r0 item, r1 co, r2 S, r3 dS, r4 Tsc, r5 dTsc, r6 maskS, r7 maskT << shT, r8 tex, r9 lut, r10/r11 scratch,
@ r12 p, lr d
    .macro P2WHITE name, w16
    .section .text.\name,"ax",%progbits
    .global \name
    .type \name, %function
    .balign 32
\name:
    cmp     r2, #0
    bxle    lr
    push    {r4-r11, lr}
    add     r11, r1, r2, lsl #3
    add     r11, r11, r2, lsl #2    @ &it[count]
    mov     r10, #0
    str     r10, [r11, #4]          @ sentinel: it[count].p = NULL (k2list has 257 entries)
    mov     r12, r1                 @ item pointer
    ldr     r10, [r0, #K_ATTRI]
    ldr     r1, [r0, #K_CO]         @ r1 = co
    push    {r10, r11}              @ [sp] = attrI (8 bytes: the stack stays 8-aligned)
    ldr     r11, [r0, #K_FLAGS]
    ldr     r2, [r0, #K_S]
    ldr     r3, [r0, #K_DS]
    ldr     r10, [r0, #K_SHT]
    ldr     r4, [r0, #K_T]
    ldr     r5, [r0, #K_DT]
    ldr     r6, [r0, #K_MASKS]
    ldr     r7, [r0, #K_MASKT]
    mov     r4, r4, lsl r10
    mov     r5, r5, lsl r10
    mov     r7, r7, lsl r10
    .if \w16
    ldr     r8, [r0, #K_TEX16]
    .else
    ldr     r8, [r0, #K_TEX8]
    .endif
    ldr     r9, [r0, #K_LUT]
    mov     r0, r12                 @ r0 item
    tst     r11, #0x100000          @ R3DF_KF_OPAQUETEX: no alpha-0 entries in LUT
    bne     5f
    ldmia   r0!, {r10, r12, lr}     @ u, p, d
1:  mla     r11, r3, r10, r2        @ S + dS * u
    mla     r10, r5, r10, r4        @ Tsc + dTsc * u
    and     r11, r6, r11, lsr #16
    and     r10, r7, r10, lsr #16
    add     r10, r10, r11
    .if \w16
    mov     r10, r10, lsl #1
    ldrh    r10, [r8, r10]
    .else
    ldrb    r10, [r8, r10]
    .endif
    ldr     r11, [sp]               @ attrI (in the texel load's delay)
    ldr     r10, [r9, r10, lsl #2]
    tst     r10, #0xFC0000
    orrne   r10, r10, #0x4000000
    strne   r10, [r12, r1]
    strne   lr, [r12]
    strne   r11, [r12, #1024]
    ldmia   r0!, {r10, r12, lr}
    teq     r12, #0
    bne     1b
    add     sp, sp, #8
    pop     {r4-r11, pc}
5:  ldmia   r0!, {r10, r12, lr}     @ opaque-texture fast path: every LUT entry has alpha == 63
6:  mla     r11, r3, r10, r2        @ S + dS * u
    mla     r10, r5, r10, r4        @ Tsc + dTsc * u
    and     r11, r6, r11, lsr #16
    and     r10, r7, r10, lsr #16
    add     r10, r10, r11
    .if \w16
    mov     r10, r10, lsl #1
    ldrh    r10, [r8, r10]
    .else
    ldrb    r10, [r8, r10]
    .endif
    str     lr, [r12]               @ hides load-use latency of ldrb/ldrh
    ldr     r10, [r9, r10, lsl #2]
    ldr     r11, [sp]               @ attrI (hides load-use latency of ldr)
    orr     r10, r10, #0x4000000
    str     r10, [r12, r1]
    str     r11, [r12, #1024]
    ldmia   r0!, {r10, r12, lr}
    teq     r12, #0
    bne     6b
    add     sp, sp, #8
    pop     {r4-r11, pc}
    .size \name, . - \name
    .endm

    P2WHITE r3df_p2_white8_arm, 0
    P2WHITE r3df_p2_white16_arm, 1


@ ---------------------------------------------------------------------------------------------------------------
@ Pass 2 in two parts for the classes other than white (stage 3). Part a fetches the texel of every item:
@ void r3df_p2a_<o|t><8|16>[f]_arm(const r3df_kspan *k, k2item *it, int count)
@   o (opaque classes: modulate / Gouraud / white with flip): an opaque polygon's pixel is drawn exactly when the
@     texel's alpha is not 0 (opaque texture formats: alpha 0 or 63, polygon alpha 63), so the depth is written
@     here and the texel replaces the item's depth: {u, p, texel}
@   t (translucent classes): the texel replaces u: {texel, p, d}
@   f: flip and clamp (k2_pass2's R3DF_KF_FLIP: s = ~s where s & fbS, clamped to [loS, hiS], then masked)
@ Part b colours and writes: r3df_p2b_<white|mod|gour>_arm (items {u, p, texel}), r3df_p2b_trans[nd]_arm ({texel,
@ p, d}). The C wrapper (r3df_span.c k2_body) sets the edge bit afterwards, as for the white kernel.
@ non-flip registers: r0 item, r1 end, r2 S, r3 dS, r4 Tsc, r5 dTsc, r6 maskS, r7 maskT << shT, r8 tex, r9 lut,
@ r10 u / t, r11 s / texel, r12 p, lr d / scratch; flip: [sp] fbS fbT loS hiS loT hiT shT, r4 T, r5 dT, r7 maskT
    .macro P2A name, w16, trans
    .section .text.\name,"ax",%progbits
    .global \name
    .type \name, %function
    .balign 32
\name:
    push    {r4-r11, lr}
    sub     sp, sp, #32
    add     r12, r1, r2, lsl #3
    add     r12, r12, r2, lsl #2    @ end = it + 12 * count
    str     r12, [sp, #28]
    mov     r12, r1
    ldr     r2, [r0, #K_S]
    ldr     r3, [r0, #K_DS]
    ldr     r4, [r0, #K_T]
    ldr     r5, [r0, #K_DT]
    ldr     r6, [r0, #K_MASKS]
    ldr     r7, [r0, #K_MASKT]
    ldr     r10, [r0, #K_SHT]
    mov     r4, r4, lsl r10
    mov     r5, r5, lsl r10
    mov     r7, r7, lsl r10
    .if \w16
    ldr     r8, [r0, #K_TEX16]
    .else
    ldr     r8, [r0, #K_TEX8]
    .endif
    ldr     r9, [r0, #K_LUT]
    mov     r0, r12
    ldr     r1, [sp, #28]
    cmp     r0, r1
    bhs     9f
1:  ldmia   r0!, {r10, r12, lr}     @ u, p, d
    mla     r11, r3, r10, r2        @ S + dS * u
    and     r11, r6, r11, lsr #16
    mla     r10, r5, r10, r4        @ Tsc + dTsc * u
    and     r10, r7, r10, lsr #16
    add     r11, r11, r10
    .if \w16
    mov     r11, r11, lsl #1
    ldrh    r11, [r8, r11]
    .else
    ldrb    r11, [r8, r11]
    .endif
    ldr     r11, [r9, r11, lsl #2]
    .if \trans
    str     r11, [r0, #-12]         @ {texel, p, d}
    .else
    tst     r11, #0xFC0000
    strne   lr, [r12]               @ the depth of a pixel that will be drawn
    str     r11, [r0, #-4]          @ {u, p, texel}
    .endif
    cmp     r0, r1
    blo     1b
9:  add     sp, sp, #32
    pop     {r4-r11, pc}
    .size \name, . - \name
    .endm

@ The same for a texture that is mirrored or clamped on either axis (EXP-0118). One form does all three, in registers:
@   t = s & T ? ~(s >> sh) : s, then t & mask      (s the coordinate in 16.16, >> with its sign)
@ mirrored: T the period's bit, sh 0; clamped: T the bits above the mask, sh 31 (~-1 = 0 below, ~0 = the mask above);
@ repeated: T 0. sh is in the mask's low byte, where a register shift takes it from; the bits it lets through are
@ shifted out (16 for S; 16 - shT, 6 at least, for T: sh has 5). The list's count - 1 is in bits 8-15 of S's mask.
@ r0 item, r1/lr scratch, r2 S, r3 dS, r4 T, r5 dT, r6 maskS << 16 | (count - 1) << 8 | shS, r7 maskT << 16 | shT,
@ r8 texels, r9 lut, r10 T of S, r11 T of T, r12 16 - K_SHT
    .macro P2AF name, w16, trans
    .section .text.\name,"ax",%progbits
    .global \name
    .type \name, %function
    .balign 32
\name:
    subs    r12, r2, #1
    bxlt    lr
    push    {r4-r11, lr}
    ldr     r6, [r0, #K_MASKS]
    ldr     r7, [r0, #K_MASKT]
    ldr     r10, [r0, #K_FBS]
    ldr     r11, [r0, #K_FBT]
    ldr     r2, [r0, #K_LOS]
    ldr     r3, [r0, #K_LOT]
    mov     r6, r6, lsl #16
    mov     r7, r7, lsl #16
    mov     r10, r10, lsl #16
    mov     r11, r11, lsl #16
    cmp     r2, #0                  @ (clamped: 0, else INT32_MIN)
    eoreq   r10, r6, #0xFF000000
    eoreq   r10, r10, #0xFF0000
    orreq   r6, r6, #31
    cmp     r3, #0
    eoreq   r11, r7, #0xFF000000
    eoreq   r11, r11, #0xFF0000
    orreq   r7, r7, #31
    orr     r6, r6, r12, lsl #8
    ldr     r12, [r0, #K_SHT]
    ldr     r2, [r0, #K_S]
    ldr     r3, [r0, #K_DS]
    ldr     r4, [r0, #K_T]
    ldr     r5, [r0, #K_DT]
    .if \w16
    ldr     r8, [r0, #K_TEX16]
    .else
    ldr     r8, [r0, #K_TEX8]
    .endif
    ldr     r9, [r0, #K_LUT]
    rsb     r12, r12, #16
    mov     r0, r1
1:  ldr     r1, [r0], #12           @ u
    mla     lr, r3, r1, r2          @ S + dS * u
    mla     r1, r5, r1, r4          @ T + dT * u
    tst     lr, r10
    mvnne   lr, lr, asr r6
    tst     r1, r11
    mvnne   r1, r1, asr r7
    and     lr, lr, r6
    and     r1, r1, r7
    mov     lr, lr, lsr #16
    add     lr, lr, r1, lsr r12
    .if \w16
    add     lr, lr, lr
    ldrh    lr, [r8, lr]
    .else
    ldrb    lr, [r8, lr]
    .endif
    .if \trans
    tst     r6, #0xFF00
    sub     r6, r6, #0x100
    ldr     lr, [r9, lr, lsl #2]
    str     lr, [r0, #-12]          @ {texel, p, d}
    .else
    ldr     r1, [r0, #-4]           @ d
    ldr     lr, [r9, lr, lsl #2]
    str     lr, [r0, #-4]           @ {u, p, texel}
    tst     lr, #0xFC0000
    ldrne   lr, [r0, #-8]           @ p
    strne   r1, [lr]                @ the depth of a pixel that will be drawn
    tst     r6, #0xFF00
    sub     r6, r6, #0x100
    .endif
    bne     1b
    pop     {r4-r11, pc}
    .size \name, . - \name
    .endm

    P2A r3df_p2a_o8_arm, 0, 0
    P2A r3df_p2a_o16_arm, 1, 0
    P2AF r3df_p2a_o8f_arm, 0, 0
    P2AF r3df_p2a_o16f_arm, 1, 0
    P2A r3df_p2a_t8_arm, 0, 1
    P2A r3df_p2a_t16_arm, 1, 1
    P2AF r3df_p2a_t8f_arm, 0, 1
    P2AF r3df_p2a_t16f_arm, 1, 1
    .space  68                      @ (EXP-0118: what the two unlisted loops, this one and transnd, lost: the code behind keeps its place)

@ void r3df_p2b_white_arm(const r3df_kspan *k, const k2item *it, int count): items {u, p, texel}
    .section .text.r3df_p2b_white_arm,"ax",%progbits
    .global r3df_p2b_white_arm
    .type r3df_p2b_white_arm, %function
    .balign 32
r3df_p2b_white_arm:
    push    {r4, lr}
    add     r3, r1, r2, lsl #3
    add     r3, r3, r2, lsl #2
    ldr     r4, [r0, #K_ATTRI]
    ldr     r2, [r0, #K_CO]         @ the colour: r2 bytes from the depth
    mov     r0, r1
    cmp     r0, r3
    bhs     9f
1:  ldmia   r0!, {r1, r12, lr}
    tst     lr, #0xFC0000
    orrne   lr, lr, #0x4000000
    strne   lr, [r12, r2]
    strne   r4, [r12, #1024]
    cmp     r0, r3
    blo     1b
9:  pop     {r4, pc}
    .size r3df_p2b_white_arm, . - r3df_p2b_white_arm

@ void r3df_p2b_mod_arm(const r3df_kspan *k, const k2item *it, int count): items {u, p, texel}; the texel modulated
@ by the flat colour (alpha 63): ((t + 1) * (c + 1) - 1) >> 6 = (t * (c + 1) + c) >> 6 per channel
@ r0 item, r1 end, r2 cr+1, r3 cr, r4 texel, r5 co (the colour's offset from the depth), r6/r7 scratch, r8 cg+1,
@ r9 cg << 6, r10 cb+1, r11 cb << 12, r12 p, lr attrI
    .section .text.r3df_p2b_mod_arm,"ax",%progbits
    .global r3df_p2b_mod_arm
    .type r3df_p2b_mod_arm, %function
    .balign 32
r3df_p2b_mod_arm:
    push    {r4-r11, lr}
    add     r12, r1, r2, lsl #3
    add     r12, r12, r2, lsl #2
    ldr     lr, [r0, #K_ATTRI]
    ldr     r6, [r0, #K_COLOR]
    ldr     r5, [r0, #K_CO]
    mov     r0, r1
    mov     r1, r12
    and     r3, r6, #0x3F
    add     r2, r3, #1
    and     r9, r6, #0xFC0
    mov     r8, r9, lsr #6
    add     r8, r8, #1
    and     r11, r6, #0x3F000
    mov     r10, r11, lsr #12
    add     r10, r10, #1
    cmp     r0, r1
    bhs     9f
1:  ldmia   r0!, {r6, r12}          @ (u unused)
    ldr     r4, [r0], #4
    tst     r4, #0xFC0000
    beq     2f
    and     r6, r4, #0x3F
    mla     r6, r2, r6, r3
    and     r7, r4, #0xFC0
    mla     r7, r8, r7, r9
    mov     r6, r6, lsr #6
    mov     r7, r7, lsr #6
    bic     r7, r7, #0x3F
    orr     r6, r6, r7
    and     r7, r4, #0x3F000
    mla     r7, r10, r7, r11
    mov     r7, r7, lsr #6
    and     r7, r7, #0x3F000
    orr     r6, r6, r7
    orr     r6, r6, #0xFC0000
    orr     r6, r6, #0x4000000
    str     r6, [r12, r5]
    str     lr, [r12, #1024]
2:  cmp     r0, r1
    blo     1b
9:  pop     {r4-r11, pc}
    .size r3df_p2b_mod_arm, . - r3df_p2b_mod_arm

@ void r3df_p2b_gour_arm(const r3df_kspan *k, k2item *it, int count): items {u, p, texel}; the Gouraud colour
@ c = (C + dC * u) >> 15 per channel, modulated: ((t + 1) * (c + 1) - 1) >> 6 = (t * c + t + c) >> 6; alpha 63
@ The three channels stay at their places in the texel (12-bit products at bits 0, 6 and 12) and are shifted down together,
@ no result is used by the next instruction, and a transparent item behind the last one ends the loop (the list has room
@ for one more than a line), so the pixels drawn have no test for the end (EXP-0118).
@ r0 item, r1 attrI, r2 R, r3 G, r8 B, r9 dR, r10 dG, r11 dB, r4 u / green / scratch, r5 p, r6 texel, r7 red / blue,
@ r12 blue / green, lr red; [sp] the end, [sp, #4] co (the colour's offset from the depth, rfin)
    .section .text.r3df_p2b_gour_arm,"ax",%progbits
    .global r3df_p2b_gour_arm
    .type r3df_p2b_gour_arm, %function
    .balign 32
r3df_p2b_gour_arm:
    push    {r4-r11, lr}
    add     r12, r1, r2, lsl #3
    add     r12, r12, r2, lsl #2
    ldr     lr, [r0, #K_CO]
    push    {r12, lr}
    str     r2, [r12, #8]           @ (the count: no alpha bits)
    add     r12, r0, #K_RED
    ldmia   r12, {r2, r3, r8-r11}
    mov     r0, r1
    ldr     r1, [r12, #(K_ATTRI - K_RED)]
    cmp     r2, r3                  @ grey along the span?
    cmpeq   r3, r8
    cmpeq   r9, r10
    cmpeq   r10, r11
    bne     3f
    b       r3df_p2b_grey
    .balign 32
1:  mla     r7, r9, r4, r2
    mla     r12, r11, r4, r8
    mla     r4, r10, r4, r3
    mov     r7, r7, asr #15         @ red
    and     lr, r6, #0x3F
    mla     lr, r7, lr, lr
    mov     r12, r12, asr #15       @ blue
    add     lr, lr, r7
    and     r7, r6, #0x3F000
    mla     r7, r12, r7, r7
    mov     r4, r4, asr #15         @ green
    add     r7, r7, r12, lsl #12
    and     r12, r6, #0xFC0
    mla     r12, r4, r12, r12
    and     r7, r7, #0xFC0000
    orr     r7, r7, lr
    add     r12, r12, r4, lsl #6
    and     r12, r12, #0x3F000
    ldr     r4, [sp, #4]
    orr     r7, r7, r12
    mov     r7, r7, lsr #6
    orr     r7, r7, #0xFC0000
    orr     r7, r7, #0x4000000
    str     r7, [r5, r4]
    str     r1, [r5, #1024]
3:  ldmia   r0!, {r4, r5, r6}
    tst     r6, #0xFC0000
    bne     1b
    ldr     r4, [sp]
    cmp     r0, r4                  @ (past it: that was the item behind the last)
    bls     3b
    add     sp, sp, #8
    pop     {r4-r11, pc}
    .size r3df_p2b_gour_arm, . - r3df_p2b_gour_arm

@ ... with one colour for the three channels (every Gouraud span of mkds, all but 1 in 700 of zeldaph's): one
@ interpolation c, then t (c + 1) + c in two multiplications, red and blue in their places in one word (12-bit products
@ at bits 0 and 12), green in the other. Entered from r3df_p2b_gour_arm, with its frame.
@ r0 item, r1 attrI, r2 C, r9 dC, r3 0x3F03F, r8 co, r10 0xFC0FC0, r11 bit 26 | alpha 63, r4 u / c, r5 p, r6 texel, r7 / r12
    .section .palextx,"ax",%progbits
    .type r3df_p2b_grey, %function
    .balign 32
r3df_p2b_grey:
    ldr     r8, [sp, #4]
    mov     r3, #0x3F
    orr     r3, r3, #0x3F000
    mov     r10, r3, lsl #6
    mov     r11, #0xFC0000
    orr     r11, r11, #0x4000000
    b       3f
1:  mla     r4, r9, r4, r2
    and     r7, r6, r3              @ red and blue
    and     r12, r6, #0xFC0
    mov     r4, r4, asr #15
    mla     r7, r4, r7, r7
    mla     r12, r4, r12, r12
    add     r7, r7, r4
    add     r7, r7, r4, lsl #12
    add     r12, r12, r4, lsl #6
    and     r7, r7, r10
    and     r12, r12, #0x3F000
    orr     r7, r7, r12
    orr     r7, r11, r7, lsr #6
    str     r7, [r5, r8]
    str     r1, [r5, #1024]
3:  ldmia   r0!, {r4, r5, r6}
    tst     r6, #0xFC0000
    bne     1b
    ldr     r4, [sp]
    cmp     r0, r4
    bls     3b
    add     sp, sp, #8
    pop     {r4-r11, pc}
    .size r3df_p2b_grey, . - r3df_p2b_grey

@ void r3df_p2b_trans[nd]_arm(const r3df_kspan *k, const k2item *it, int count): items {texel, p, d}; translucent
@ classes with blending on (DISP3DCNT bit 3), never onlyTrans: col = modulate(texel, colour) with the alpha; alpha 0
@ skipped, 63 written opaque (attrI; the edge bit afterwards), else drawn unless the old pixel is translucent with
@ the same polygon ID: blended with icolor63 when the old pixel's alpha is not 0, attribute (a & (0x403F | fog)) |
@ 0x1000 | id << 6, the depth only with nd (transNewDepth)
@ The blend (icolor63) per channel is v1 + (v2 - v1) a / 63 or v2 + (v1 - v2) (63 - a) / 63, rounded down: both are
@ N / 63 with N = v1 (63 - a) + v2 a <= 3969, and N / 63 = (N + (N >> 6) + 1) >> 6 for these N (checked for every v1, v2
@ and a, EXP-0118). A field needs 12 bits, so red and blue go through one MUL and one MLA in their places in the word;
@ alpha max(old, a). A polygon colour that is not white (rare: r3df_build_mod_lut) is taken into the texels first.
@ r0 item, r1 end, r2 co (the colour's offset from the depth, rfin), r3 0x3F03F, r4 the new colour, r5 a, r6 / r7 / r10 /
@ r11 scratch, r8 the old colour, r9 the old attributes, r12 p, lr d; [sp]: 0 keep mask, 4 id << 6 | 0x1000, 8 attrI
    .macro P2BTRANS name, nd
    .section .text.\name,"ax",%progbits
    .global \name
    .type \name, %function
    .balign 32
\name:
    cmp     r2, #0
    bxle    lr
    push    {r4-r11, lr}
    sub     sp, sp, #12
    ldr     r4, [r0, #K_FOGBIT]
    ldr     r5, [r0, #K_POLYID]
    ldr     r6, [r0, #K_ATTRI]
    orr     r4, r4, #0x4000
    orr     r4, r4, #0x3F
    mov     r5, r5, lsl #6
    orr     r5, r5, #0x1000
    stmia   sp, {r4, r5, r6}
    ldr     r5, [r0, #K_COLOR]
    ldr     r7, [r0, #K_CO]
    mov     r0, r1
    add     r1, r1, r2, lsl #3
    add     r1, r1, r2, lsl #2      @ the end
    mvn     r6, #0xFF000000
    cmp     r5, r6
    bne     10f
9:  mov     r2, r7
    mov     r3, #0x3F
    orr     r3, r3, #0x3F000
1:  ldmia   r0!, {r4, r12, lr}
    ands    r5, r4, #0xFC0000
    beq     8f
    cmp     r5, #0xFC0000
    beq     7f
    ldr     r9, [r12, #1024]
    mov     r5, r5, lsr #18
    and     r6, r4, r3
    tst     r9, #0x1000
    bne     6f
2:  ldr     r8, [r12, r2]
    mul     r6, r5, r6
    rsb     r10, r5, #63
    tst     r8, #0xFC0000
    beq     5f
    and     r7, r8, r3
    mla     r6, r10, r7, r6         @ red and blue: N
    and     r7, r4, #0xFC0
    mul     r7, r5, r7
    and     r11, r8, #0xFC0
    mla     r7, r10, r11, r7        @ green: N << 6
    and     r11, r3, r6, lsr #6
    add     r6, r6, r11
    add     r6, r6, #0x1000
    add     r6, r6, #1
    and     r6, r3, r6, lsr #6
    and     r11, r7, #0x3F000
    add     r7, r7, r11, lsr #6
    add     r7, r7, #0x40
    and     r7, r7, #0x3F000
    orr     r6, r6, r7, lsr #6
    and     r8, r8, #0xFC0000
    cmp     r8, r5, lsl #18
    movlo   r8, r5, lsl #18
    orr     r6, r6, r8
3:  ldmia   sp, {r10, r11}
    orr     r6, r6, #0x4000000
    str     r6, [r12, r2]
    .if \nd
    str     lr, [r12]
    .endif
    and     r9, r9, r10
    orr     r9, r9, r11
    str     r9, [r12, #1024]
8:  cmp     r0, r1
    blo     1b
    add     sp, sp, #12
    pop     {r4-r11, pc}
5:  mov     r6, r4                  @ over an empty pixel: the colour as it is
    b       3b
6:  ldr     r11, [sp, #4]           @ translucent already: not drawn with the same polygon ID
    eor     r7, r9, r11
    tst     r7, #0xFC0
    bne     2b
    b       8b
7:  ldr     r9, [sp, #8]            @ written opaque (attrI; the edge bit afterwards)
    orr     r4, r4, #0x4000000
    str     r4, [r12, r2]
    str     lr, [r12]
    str     r9, [r12, #1024]
    b       8b
    @ every texel modulated by the colour r5: (t (c + 1) + c) >> 6 per channel. r6 / r8 cr + 1, cr, r9 / r10 cg + 1,
    @ cg << 6, r11 / r12 cb + 1, cb << 12, lr ca + 1
10: push    {r0, r7}
    and     r8, r5, #0x3F
    add     r6, r8, #1
    and     r10, r5, #0xFC0
    mov     r9, r10, lsr #6
    add     r9, r9, #1
    and     r12, r5, #0x3F000
    mov     r11, r12, lsr #12
    add     r11, r11, #1
    mov     lr, r5, lsr #18
    and     lr, lr, #0x3F
    add     lr, lr, #1
11: ldr     r4, [r0]
    and     r3, r4, #0x3F
    mla     r2, r6, r3, r8
    and     r3, r4, #0xFC0
    mla     r5, r9, r3, r10
    mov     r2, r2, lsr #6
    and     r3, r4, #0x3F000
    mov     r5, r5, lsr #6
    bic     r5, r5, #0x3F
    orr     r2, r2, r5
    mla     r5, r11, r3, r12
    and     r3, r4, #0xFC0000
    mov     r3, r3, lsr #18
    mov     r5, r5, lsr #6
    and     r5, r5, #0x3F000
    orr     r2, r2, r5
    mla     r5, lr, r3, lr
    sub     r5, r5, #1
    mov     r5, r5, lsr #6
    orr     r2, r2, r5, lsl #18
    str     r2, [r0], #12
    cmp     r0, r1
    blo     11b
    pop     {r0, r7}
    b       9b
    .size \name, . - \name
    .endm

    P2BTRANS r3df_p2b_trans_arm, 0
    P2BTRANS r3df_p2b_transnd_arm, 1
    .space  296                     @ (as r3df_p2a_t16f_arm)

@ ---------------------------------------------------------------------------------------------------------------
@ The vertex colours of the classes without a pass of their own (r3dx_vcol.c, EXP-0118): the texel of every item
@ {texel, p, d} is replaced by the pixel's colour, which r3df_p2b_trans[nd]_arm then writes or blends.
@ void r3df_vc_u_arm(const k2item *it, int count, int32_t *us): the items' u kept for them (count > 0)
@ void r3df_vc_<gour|toon>_arm(const r3df_kspan *k, k2item *it, int count, const int32_t *us)
@   gour: the texel modulated by (C + dC u) >> 15 per channel
@   toon: by the toon table's colour for the red (R + dR u) >> 15, >> 1
@   the alpha both by the polygon's: (ta (ca + 1) + ca) >> 6
@ r0 item, r1 end, r2 R, r3 dR, r4 texel, r5 u, r6 / r7 / lr scratch, r8 G, r9 dG, r10 B, r11 dB, r12 us; [sp] ca + 1
    .section .palextx,"ax",%progbits
    .global r3df_vc_u_arm
    .type r3df_vc_u_arm, %function
    .balign 32
r3df_vc_u_arm:
    push    {r4, lr}
    subs    r1, r1, #2
    blt     2f
1:  ldr     r3, [r0], #12
    ldr     r4, [r0], #12
    subs    r1, r1, #2
    str     r3, [r2], #4
    str     r4, [r2], #4
    bge     1b
2:  adds    r1, r1, #2
    ldrne   r3, [r0]
    strne   r3, [r2]
    pop     {r4, pc}
    .size r3df_vc_u_arm, . - r3df_vc_u_arm

    .global r3df_vc_gour_arm
    .type r3df_vc_gour_arm, %function
    .balign 32
r3df_vc_gour_arm:
    push    {r4-r11, lr}
    mov     r12, r3
    ldr     r4, [r0, #K_COLOR]
    mov     r4, r4, lsr #18
    and     r4, r4, #0x3F
    add     r4, r4, #1
    push    {r4}
    add     r5, r1, r2, lsl #3
    add     r5, r5, r2, lsl #2
    ldr     r2, [r0, #K_RED]
    ldr     r3, [r0, #K_DRED]
    ldr     r8, [r0, #K_GREEN]
    ldr     r9, [r0, #K_DGREEN]
    ldr     r10, [r0, #K_BLUE]
    ldr     r11, [r0, #K_DBLUE]
    mov     r0, r1
    mov     r1, r5
1:  ldr     r4, [r0], #12
    ldr     r5, [r12], #4
    tst     r4, #0xFC0000
    beq     2f
    mla     r6, r3, r5, r2          @ red
    and     r7, r4, #0x3F
    mov     r6, r6, asr #15
    mla     lr, r7, r6, r7
    add     lr, lr, r6
    mla     r6, r9, r5, r8          @ green
    and     r7, r4, #0xFC0
    mov     lr, lr, lsr #6
    mov     r6, r6, asr #15
    mla     r7, r6, r7, r7
    add     r7, r7, r6, lsl #6
    mla     r6, r11, r5, r10        @ blue
    mov     r7, r7, lsr #6
    bic     r7, r7, #0x3F
    orr     lr, lr, r7
    and     r7, r4, #0x3F000
    mov     r6, r6, asr #15
    mla     r7, r6, r7, r7
    add     r7, r7, r6, lsl #12
    ldr     r5, [sp]                @ the alpha
    mov     r7, r7, lsr #6
    and     r7, r7, #0x3F000
    orr     lr, lr, r7
    and     r4, r4, #0xFC0000
    mov     r4, r4, lsr #18
    mla     r6, r5, r4, r5
    sub     r6, r6, #1
    mov     r6, r6, lsr #6
    orr     lr, lr, r6, lsl #18
    str     lr, [r0, #-12]
2:  cmp     r0, r1
    blo     1b
    add     sp, sp, #4
    pop     {r4-r11, pc}
    .size r3df_vc_gour_arm, . - r3df_vc_gour_arm

@ r0 item, r1 end, r2 R, r3 dR, r4 texel, r5 u / the toon colour, r6 / r7 / r8 / lr scratch, r9 the toon table, r11 ca + 1,
@ r12 us
    .global r3df_vc_toon_arm
    .type r3df_vc_toon_arm, %function
    .balign 32
r3df_vc_toon_arm:
    push    {r4-r9, r11, lr}
    mov     r12, r3
    ldr     r4, [r0, #K_COLOR]
    ldr     r9, 9f
    mov     r4, r4, lsr #18
    and     r4, r4, #0x3F
    add     r11, r4, #1
    add     r5, r1, r2, lsl #3
    add     r5, r5, r2, lsl #2
    ldr     r2, [r0, #K_RED]
    ldr     r3, [r0, #K_DRED]
    mov     r0, r1
    mov     r1, r5
1:  ldr     r4, [r0], #12
    ldr     r5, [r12], #4
    tst     r4, #0xFC0000
    beq     2f
    mla     r6, r3, r5, r2
    and     r7, r4, #0x3F
    mov     r6, r6, asr #16         @ red >> 1
    ldr     r5, [r9, r6, lsl #2]
    and     r8, r4, #0xFC0
    and     r6, r5, #0x3F           @ red
    mla     lr, r7, r6, r7
    add     lr, lr, r6
    mov     r6, r5, lsr #6          @ green
    and     r6, r6, #0x3F
    mla     r7, r6, r8, r8
    mov     lr, lr, lsr #6
    add     r7, r7, r6, lsl #6
    mov     r7, r7, lsr #6
    bic     r7, r7, #0x3F
    orr     lr, lr, r7
    and     r8, r4, #0x3F000        @ blue
    mov     r6, r5, lsr #12
    and     r6, r6, #0x3F
    mla     r7, r6, r8, r8
    and     r4, r4, #0xFC0000       @ the alpha
    add     r7, r7, r6, lsl #12
    mov     r7, r7, lsr #6
    and     r7, r7, #0x3F000
    orr     lr, lr, r7
    mov     r4, r4, lsr #18
    mla     r6, r11, r4, r11
    sub     r6, r6, #1
    mov     r6, r6, lsr #6
    orr     lr, lr, r6, lsl #18
    str     lr, [r0, #-12]
2:  cmp     r0, r1
    blo     1b
    pop     {r4-r9, r11, pc}
9:  .word   r3df_toon6
    .size r3df_vc_toon_arm, . - r3df_vc_toon_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void r3df_mask_w<ws>_arm(r3df_kspan *k): the shadow mask class (mode 3, ID 0) on a perspective W-buffer span:
@ depth ((W0 << 8) + dW * q) >> 8 << ws as P1W; where the depth test fails, stencil bit 0 set (kern_body R3DF_KF_MASK)
@ r0 dp, r1 n, r2 old depth, r3 q, r4 rem, r5 den, r6 c, r7 m, r8 dden, r9 D0, r10 dW, r11 stencil, r12 scratch,
@ lr depth
    .macro MASKW name, ws
    .section .text.\name,"ax",%progbits
    .global \name
    .type \name, %function
    .balign 32
\name:
    push    {r4-r11, lr}
    push    {r0}
    ldr     r3, [r0, #K_Q]
    ldr     r4, [r0, #K_R]
    ldr     r5, [r0, #K_DEN]
    ldr     r6, [r0, #K_C]
    ldr     r7, [r0, #K_M]
    ldr     r8, [r0, #K_DDEN]
    ldr     r9, [r0, #K_D]
    ldr     r10, [r0, #K_DD]
    ldr     r11, [r0, #K_ST]
    ldr     r1, [r0, #K_N]
    ldr     r0, [r0, #K_DP]
    b       1f
4:  add     r5, r5, r8
    add     r4, r4, r6
    mul     r2, r7, r5
    sub     r4, r4, r2
    add     r3, r3, r7
    mul     r2, r7, r8
    sub     r6, r6, r2
    cmp     r4, r5
    bge     5f
    cmp     r4, #0
    blt     6f
1:  mla     lr, r10, r3, r9
    ldr     r2, [r0], #4
    mov     lr, lr, asr #8
    .if \ws
    mov     lr, lr, lsl #\ws
    .endif
    cmp     r2, lr
    ldrble  r12, [r11]
    orrle   r12, r12, #1
    strble  r12, [r11]
    add     r11, r11, #1
    subs    r1, r1, #1
    bne     4b
    pop     {r0}
    str     r3, [r0, #K_Q]
    str     r4, [r0, #K_R]
    str     r5, [r0, #K_DEN]
    str     r6, [r0, #K_C]
    str     r7, [r0, #K_M]
    pop     {r4-r11, pc}
5:  add     r3, r3, #1
    add     r7, r7, #1
    sub     r4, r4, r5
    sub     r6, r6, r8
    cmp     r4, r5
    bge     5b
    b       1b
6:  sub     r3, r3, #1
    sub     r7, r7, #1
    add     r4, r4, r5
    add     r6, r6, r8
    cmp     r4, #0
    blt     6b
    b       1b
    .size \name, . - \name
    .endm

    MASKW r3df_mask_w0_arm, 0
    MASKW r3df_mask_w4_arm, 4
    MASKW r3df_mask_w8_arm, 8

    .section .note.GNU-stack,"",%progbits

@ ---------------------------------------------------------------------------------------------------------------
@ int r3df_w2_lines_arm(w2a *c): the stepping walker's lines c->l .. c->le - 1 of a textured Z-buffered polygon
@ (r3df_raster.c, "the stepping walker": w2_run's line body, W2_STEP and w2_vals_step, the same integers instruction
@ for instruction; tests/suites/r3df compares every kernel call with the band walker's). Each side is in stepped
@ form, a perspective side (mode 2, values from its factor) or a linear one (mode 0, W constant, S and T stepped), or
@ the right side shares the left's values (c->fl). Returns the line it stopped at: c->le, the sides stepped to it; or a
@ line it does not make (the sides cross, the span starts at x >= 256 or is wider than 256), the sides at that line
@ and nothing of it written. Offsets: static asserts beside w2a.
    .equ W2_Z, 24                   @ w2side: x at 0 (v r R K d0 d1), z
    .equ W2_F, 48                   @ mode 2: the factor (q r den m dd A9), then w0 dw s0 ds t0 dt
    .equ W2_FC, 72
    .equ W2_LS, 48                  @ mode 0: the S and T steppers (their values first), W
    .equ W2_LT, 72
    .equ W2_W0, 96
    .equ W2_R, 116                  @ the right side
    .equ W2_K, 232
    .equ W2_L, 236
    .equ W2_LE, 240
    .equ W2_ATTRI, 244              @ attrI, top, botm1
    .equ W2_FL, 256
    .equ W2_LNBASE, 260
    .equ W2_DPROW, 264
    .equ W2_STBASE, 268
    .equ W2_RCP, 272
    .equ W2_EQWQ, 276
    .equ W2_FLAGS, 280
    .equ W2_FLAGSL, 284
    .equ W2_KERNP, 288
    .equ W2_KERNL, 292
    .equ W2_DIRECT, 296
    .equ W2_DSC, 300
    .equ W2_COLINE, 304
    .equ K_ONLYTRANS, 176
    .equ W2F_SHARED, 1              @ c->fl: the right side's values are the left's (S apart by c->dsc)
    .equ W2F_LINL, 2                @ the left side is linear
    .equ W2F_LINR, 4                @ the right side is linear
    .equ W2F_NODIRECT, 8            @ no single-pass kernel for this polygon
    .equ W2F_FAR, 16                @ the clear plane is behind everything (r3df.h R3DF_CUT_FAR)
    .equ K_OVER, 192

@ a stepped value at \base (v r R K d0 d1): r += R; a carry (r >= 0): r -= K, v += d1; else v += d0
    .macro W2STEP base
    ldmia   \base, {r0-r3, r12, lr}
    adds    r1, r1, r2
    subpl   r1, r1, r3
    movpl   r12, lr
    add     r0, r0, r12
    stmia   \base, {r0, r1}
    .endm
@ the factor at r9 (q r den m dd A9) to the next line: den += dd; r += A9 - q dd; q += m; r -= m den; then q and m
@ one at a time until 0 <= r < den
    .macro W2FSTEP
    ldmia   r9, {r0-r3, r12, lr}
    add     r2, r2, r12
    add     r1, r1, lr
    mul     lr, r0, r12
    add     r0, r0, r3
    sub     r1, r1, lr
    mul     lr, r3, r2
    subs    r1, r1, lr
    bmi     22f
    cmp     r1, r2
    blt     24f
21: add     r0, r0, #1
    add     r3, r3, #1
    sub     r1, r1, r2
    cmp     r1, r2
    bge     21b
    b       24f
22: sub     r0, r0, #1
    sub     r3, r3, #1
    adds    r1, r1, r2
    bmi     22b
24: stmia   r9, {r0-r3}
    .endm

    .section .text.r3df_w2_lines_arm,"ax",%progbits
    .global r3df_w2_lines_arm
    .type r3df_w2_lines_arm, %function
    .balign 32
@ r4 c, r5 k, r6 line, r7 c->fl, r8 the line's depth row; per line r9 xl, r10 xr then vb, r11 W
r3df_w2_lines_arm:
    push    {r3-r11, lr}
    mov     r4, r0
    ldr     r5, [r4, #W2_K]
    ldr     r6, [r4, #W2_L]
    ldr     r7, [r4, #W2_FL]
    ldr     r8, [r4, #W2_DPROW]
    @ what no kernel changes: the flags (the linear kernel's are set around its call), the edge attribute word
    ldr     r0, [r4, #W2_FLAGS]
    ldr     r1, [r4, #W2_ATTRI]
    str     r0, [r5, #K_FLAGS]
    orr     r1, r1, #0x4000
    str     r1, [r5, #K_ATTR]
1:  ldr     r0, [r4]
    ldr     r1, [r4, #W2_R]
    mov     r9, r0, lsr #6              @ xl
    mov     r10, r1, lsr #6             @ xr
    cmp     r9, r10
    cmpls   r9, #255
    bhi     9f                          @ the sides cross, or nothing visible
    sub     r11, r10, r9
    add     r11, r11, #1                @ W
    cmp     r11, #256
    bhi     9f                          @ (wider than the screen: not here; below, a zero Z step means equal Z)
    add     r10, r10, #1
    cmp     r10, #256
    movhi   r10, #256                   @ vb
    ldr     r0, [r4, #W2_LNBASE]
    add     r0, r0, r6, lsl #2          @ (lnrange)
    ldrb    r1, [r0, #2]
    ldrb    r2, [r0, #3]
    sub     r3, r10, #1
    cmp     r1, r2                      @ over the clear plane: none drawn yet, or the span right or left of them all
    cmpls   r9, r2
    cmpls   r1, r3
    and     r12, r7, #W2F_FAR
    movls   r12, #0
    str     r12, [r5, #K_OVER]
    cmp     r9, r1
    strblo  r9, [r0, #2]
    cmp     r3, r2
    strbhi  r3, [r0, #3]
    @ n, dp; all edge (the polygon's first and last lines, spans of 1 or 2 pixels): e0 0, e1 n, the edge word inside
    @ too; else e0 1, e1 xr - xl
    add     r0, r4, #W2_ATTRI
    ldmia   r0, {r0, r1, r2}            @ attrI, top, botm1
    sub     r3, r10, r9                 @ n
    add     r12, r8, r9, lsl #2         @ dp
    add     lr, r5, #K_N
    stmia   lr, {r3, r12}
    ldr     r12, [r4, #W2_COLINE]
    ldr     r12, [r12, r6, lsl #2]
    str     r12, [r5, #K_CO]            @ the line's colour offset (rfin)
    cmp     r6, r1
    cmpne   r6, r2
    cmpne   r11, #2
    movls   r1, #0
    movhi   r1, #1
    movls   r2, r3
    subhi   r2, r11, #1
    orrls   r0, r0, #0x4000
    add     lr, r5, #K_ATTRI
    stmia   lr, {r0, r1, r2}            @ attrI, e0, e1
    @ the left side's W, S, T
    tst     r7, #W2F_LINL
    bne     30f
    ldr     r10, [r4, #W2_F]
    add     r12, r4, #W2_FC
    ldmia   r12, {r0-r3, r12, lr}       @ w0 dw s0 ds t0 dt
    mul     r1, r10, r1
    mul     r3, r10, r3
    mul     lr, r10, lr
    add     r0, r0, r1, asr #9          @ wl
    add     r2, r2, r3, asr #9          @ sl
    add     r12, r12, lr, asr #9        @ tl
31: mov     r1, r2, lsl #12
    mov     r3, r12, lsl #12
    stmia   r5, {r1, r3}                @ S, T
    ldr     r3, [r4, #W2_Z]             @ zl
    tst     r7, #W2F_SHARED
    bne     33f
    tst     r7, #W2F_LINR
    bne     32f
    @ the right side's: sr - sl, tr - tl, wr, zr - zl
    ldr     r10, [r4, #W2_R + W2_F]
    ldr     r1, [r4, #W2_R + W2_FC + 8]
    ldr     lr, [r4, #W2_R + W2_FC + 12]
    mul     lr, r10, lr
    add     r1, r1, lr, asr #9          @ sr
    sub     r2, r1, r2
    ldr     r1, [r4, #W2_R + W2_FC + 16]
    ldr     lr, [r4, #W2_R + W2_FC + 20]
    mul     lr, r10, lr
    add     r1, r1, lr, asr #9          @ tr
    sub     r12, r1, r12
    ldr     r1, [r4, #W2_R + W2_FC]
    ldr     lr, [r4, #W2_R + W2_FC + 4]
    mul     lr, r10, lr
    add     lr, r1, lr, asr #9          @ wr
34: ldr     r1, [r4, #W2_R + W2_Z]
    sub     r1, r1, r3
    b       4f
30: ldr     r0, [r4, #W2_W0]            @ a linear left side
    ldr     r2, [r4, #W2_LS]
    ldr     r12, [r4, #W2_LT]
    b       31b
32: ldr     r1, [r4, #W2_R + W2_LS]     @ a linear right side
    ldr     lr, [r4, #W2_R + W2_LT]
    sub     r2, r1, r2
    sub     r12, lr, r12
    ldr     lr, [r4, #W2_R + W2_W0]
    b       34b
33: mov     lr, r0                      @ shared
    ldr     r2, [r4, #W2_DSC]
    mov     r12, #0
    mov     r1, #0
    @ r0 wl, lr wr, r1 zr - zl, r2 sr - sl, r12 tr - tl, r3 zl; r9 xl, r11 W
4:  mov     r3, r3, lsl #8
    str     r3, [r5, #K_D]              @ D = zl << 8
    cmp     r0, lr
    tsteq   r0, #0x7f
    beq     50f                         @ equal W with bits 0-6 clear: a linear span
    mov     r2, r2, lsl #4
    str     r2, [r5, #K_DS]
    sub     r3, r0, lr                  @ dden
    orr     r10, r1, r12
    orrs    r10, r10, r3
    tsteq   r7, #W2F_NODIRECT
    bne     6f
    @ equal W, flat Z and T and a single-pass kernel: that one
    mov     r1, #0
    mov     r2, #0
    add     r3, r5, #K_Q
    stmia   r3, {r1, r2, r11}           @ q, r, den
    ldr     r3, [r4, #W2_EQWQ]
    add     r3, r3, r11, lsl #1
    ldrh    r1, [r3]                    @ 256 / W
    mul     r2, r1, r11
    rsb     r2, r2, #256                @ 256 % W
    mov     r0, r5
    ldr     r3, [r4, #W2_DIRECT]
    blx     r3
    b       8f
    @ the table kernel: r0 wl, lr wr, r3 dden, r1 zr - zl, r12 tr - tl
6:  mov     r12, r12, lsl #4
    str     r12, [r5, #K_DT]
    str     r3, [r5, #K_DDEN]
    cmp     r3, #0
    mulne   r12, r11, lr                @ den = wr * W, c = wl << 8
    moveq   r12, r11                    @ or W and 256
    movne   r0, r0, lsl #8
    moveq   r0, #256
    str     r12, [r5, #K_DEN]
    str     r0, [r5, #K_C]
    mov     r0, #0
    str     r0, [r5, #K_Q]
    str     r0, [r5, #K_R]
    str     r0, [r5, #K_ONLYTRANS]
    and     r12, r6, #63
    ldr     r3, [r4, #W2_STBASE]
    add     r3, r3, r12, lsl #8
    add     r3, r3, r9
    str     r3, [r5, #K_ST]
    ldr     r2, [r4, #W2_RCP]
    ldr     r2, [r2, r11, lsl #2]       @ rcp32[W]
    cmp     r11, #2
    movlo   r3, #0
    movhs   r3, r2, lsr #24             @ m
    str     r3, [r5, #K_M]
    movs    r0, r1
    blne    r3df_w2_ceil8               @ dD = ceil_step(zr - zl, W, 8)
    str     r0, [r5, #K_DD]
    mov     r0, r5
    ldr     r3, [r4, #W2_KERNP]
    blx     r3
    b       8f
    @ the linear kernel: dS, dT and dD by ceil_step, no colour steps
50: and     r3, r6, #63
    ldr     r10, [r4, #W2_STBASE]
    add     r10, r10, r3, lsl #8
    add     r10, r10, r9
    str     r10, [r5, #K_ST]
    mov     r9, r12
    movs    r0, r2
    ldr     r2, [r4, #W2_RCP]
    ldr     r2, [r2, r11, lsl #2]
    blne    r3df_w2_ceil12
    str     r0, [r5, #K_DS]
    movs    r0, r9
    blne    r3df_w2_ceil12
    str     r0, [r5, #K_DT]
    movs    r0, r1
    blne    r3df_w2_ceil8
    str     r0, [r5, #K_DD]
    mov     r0, #0
    mov     r1, #0
    mov     r2, #0
    add     r3, r5, #K_RED
    stmia   r3!, {r0-r2}
    stmia   r3, {r0-r2}
    str     r0, [r5, #K_ONLYTRANS]
    ldr     r3, [r4, #W2_FLAGSL]
    str     r3, [r5, #K_FLAGS]
    mov     r0, r5
    ldr     r3, [r4, #W2_KERNL]
    blx     r3
    ldr     r3, [r4, #W2_FLAGS]
    str     r3, [r5, #K_FLAGS]
    @ the next line (the sides are stepped past the band's last line too: nothing reads them then)
8:  add     r6, r6, #1
    add     r0, r6, r6, lsl #1      @ the ring's next line (r3df_raster.c RINGL): three blocks on, or round its end
    and     r0, r0, #63
    cmp     r0, #3
    add     r8, r8, #9216
    add     r8, r8, #96
    sublo   r8, r8, #0x30000
    sublo   r8, r8, #0x800
    W2STEP  r4
    add     r9, r4, #W2_R
    W2STEP  r9
    add     r9, r4, #W2_Z
    W2STEP  r9
    add     r9, r4, #W2_F
    tst     r7, #W2F_LINL
    bne     81f
    W2FSTEP
82: tst     r7, #W2F_SHARED
    bne     5f
    add     r9, r4, #W2_R + W2_Z
    W2STEP  r9
    add     r9, r4, #W2_R + W2_F
    tst     r7, #W2F_LINR
    bne     83f
    W2FSTEP
5:  ldr     r0, [r4, #W2_LE]
    cmp     r6, r0
    blt     1b
9:  mov     r0, r6
    pop     {r3-r11, pc}
81: W2STEP  r9                          @ a linear side's S and T
    add     r9, r4, #W2_LT
    W2STEP  r9
    b       82b
83: W2STEP  r9
    add     r9, r4, #W2_R + W2_LT
    W2STEP  r9
    b       5b

@ r0 = ceil_step(r0, W, 8 or 12) (r3df_raster.c): r0 the difference, not 0, the flags set from it; r2 = rcp32[W],
@ r11 = W. ceil((d << P) / W) for d > 0, -floor((-d << P) / W) for d < 0, the quotient by the reciprocal with rdiv's
@ two corrections. r3, r10, r12 change.
r3df_w2_ceil12:
    mov     r12, r0
    rsbmi   r0, r0, #0
    mov     r0, r0, lsl #12
    b       1f
r3df_w2_ceil8:
    mov     r12, r0
    rsbmi   r0, r0, #0
    mov     r0, r0, lsl #8
1:  cmp     r12, #0
    addgt   r0, r0, r11
    subgt   r0, r0, #1
    cmp     r11, #1
    bls     2f
    umull   r3, r10, r0, r2
    mul     r3, r10, r11
    sub     r3, r0, r3
    cmp     r3, r11
    addhs   r10, r10, #1
    subhs   r3, r3, r11
    cmphs   r3, r11
    addhs   r10, r10, #1
    mov     r0, r10
2:  cmp     r12, #0
    rsblt   r0, r0, #0
    bx      lr
    .size r3df_w2_lines_arm, .-r3df_w2_lines_arm
