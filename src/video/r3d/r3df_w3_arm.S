@ r3df_w3_arm.S: the general stepping walker's line loop (r3d8, lane wwalk), ARMv5TE, ARM state, aligned accesses
@ only. C reference: w3_run (how 0) and w3_side_x, w3_side_vals, w3_side_step in r3df_walk3.h; offsets: the static
@ assert beside w3a there. tests/suites/r3df compares every kernel call it makes with the band walker's.

    .syntax unified
    .arm

@ r3df_kspan offsets (static asserts in r3df_span.c and r3df_walk3.h)
    .equ K_D, 16
    .equ K_RED, 24
    .equ K_Q, 48
    .equ K_N, 72
    .equ K_ST, 80
    .equ K_ATTR, 140
    .equ K_FLAGS, 172
    .equ K_CO, 188                  @ the colour word's offset from the depth word (rfin)
@ w3side
    .equ S_XP, 24
    .equ S_FL, 28
    .equ S_F, 32                    @ the stepped factor: q r den m dd A9
    .equ S_W0, 56                   @ w0 dw s0 ds t0 dt r0 dr g0 dg b0 db
    .equ S_XE1, 104                 @ the per-line factor: xe1 xe2 bh wa
    .equ SF_XMAJ, 1
    .equ SF_NEG, 2
    .equ SF_FSTEP, 16
    .equ SF_FLINE, 32
@ w3a
    .equ W3_S1, 304
    .equ W3_K, 608
    .equ W3_L, 612
    .equ W3_LE, 616
    .equ W3_ATTRI, 620
    .equ W3_TOP, 624
    .equ W3_BOTM1, 628
    .equ W3_PF, 632
    .equ W3_LNBASE, 636
    .equ W3_DPROW, 640
    .equ W3_STBASE, 644
    .equ W3_RCP, 648
    .equ W3_FLAGS, 652
    .equ W3_KERNP, 656
    .equ W3_STCLR, 660
    .equ W3_COLINE, 664
    .equ PF_TEX, 1
    .equ PF_GOUR, 2
    .equ PF_MASK, 4
    .equ PF_CLIP, 8
    .equ PF_HL, 16
    .equ PF_HR, 32
    .equ PF_TRANSNC, 64
@ the frame: x1 x2 x3 x4, va, vb, W, the left side's W S T R G B, the right side's, a word
    .equ F_X4, 12
    .equ F_VA, 16
    .equ F_VB, 20
    .equ F_W, 24
    .equ F_VL, 28
    .equ F_VR, 52
    .equ F_T, 76
    .equ F_SIZE, 80

@ a stepped value at \base (v r R K d0 d1): r += R; a carry (r >= 0): r -= K, v += d1; else v += d0 (W2_STEP)
    .macro W3STEP base
    ldmia   \base, {r0-r3, r12, lr}
    adds    r1, r1, r2
    subpl   r1, r1, r3
    movpl   r12, lr
    add     r0, r0, r12
    stmia   \base, {r0, r1}
    .endm
@ the factor at \base (q r den m dd A9) to the next line: den += dd; r += A9 - q dd; q += m; r -= m den; then q and m
@ one at a time until 0 <= r < den (w3_side_step, r3d6's W2FSTEP)
    .macro W3FSTEP base
    ldmia   \base, {r0-r3, r12, lr}
    add     r2, r2, r12
    add     r1, r1, lr
    mul     lr, r0, r12
    add     r0, r0, r3
    sub     r1, r1, lr
    mul     lr, r3, r2
    subs    r1, r1, lr
    bmi     2f
    cmp     r1, r2
    blt     4f
1:  add     r0, r0, #1
    add     r3, r3, #1
    sub     r1, r1, r2
    cmp     r1, r2
    bge     1b
    b       4f
2:  sub     r0, r0, #1
    sub     r3, r3, #1
    adds    r1, r1, r2
    bmi     2b
4:  stmia   \base, {r0-r3}
    .endm
@ a side's X bounds (w3_side_x) at \base into \lo, \hi: Y-major v >> 6; X-major (v + 1) >> 1 at the line (xp) and the
@ next one (v), in X order. r0-r2 change
    .macro W3SIDEX base, off, lo, hi, done
    ldr     r0, [\base, #\off + S_FL]
    ldr     r1, [\base, #\off]
    tst     r0, #SF_XMAJ
    moveq   \lo, r1, lsr #6
    moveq   \hi, \lo
    beq     \done
    ldr     r2, [\base, #\off + S_XP]
    add     r1, r1, #1
    add     r2, r2, #1
    tst     r0, #SF_NEG
    movne   \lo, r1, lsr #1
    movne   \hi, r2, lsr #1
    moveq   \lo, r2, lsr #1
    moveq   \hi, r1, lsr #1
    .endm

    .section .text.r3df_w3_lines_arm,"ax",%progbits
    .global r3df_w3_lines_arm
    .type r3df_w3_lines_arm, %function
    .balign 32
@ int r3df_w3_lines_arm(w3a *c): the lines c->l .. c->le - 1 of a W-buffered polygon (one pair of sides), each a
@ perspective span through c->kernP. Returns the line it stopped at: c->le, the sides stepped to it; or a line it
@ does not make (the sides cross, a linear span, a span r3df_draw_span draws: W 0 at both ends, W * width >= 2^23, a
@ translucent span clipped by a hidden edge pixel), the sides at that line and nothing of it written.
@ r4 c, r5 k, r6 the line, r7 c->pf, r8 the line's depth row; per line r9 x1, r10 x2, r11 x3, r12 x4
r3df_w3_lines_arm:
    push    {r3-r11, lr}
    sub     sp, sp, #F_SIZE
    mov     r4, r0
    ldr     r5, [r4, #W3_K]
    ldr     r6, [r4, #W3_L]
    ldr     r7, [r4, #W3_PF]
    ldr     r8, [r4, #W3_DPROW]
.Lw3line:
    W3SIDEX r4, 0, r9, r10, 30f
30: W3SIDEX r4, W3_S1, r11, r12, 31f
31: @ drawPolygon's bound fixes
    cmp     r10, r9
    subhi   r10, r10, #1
    cmp     r12, r11
    subhi   r12, r12, #1
    cmp     r10, r11
    movhi   r10, r11
    cmp     r9, r10
    movhi   r10, r9
    cmp     r10, r11
    movhi   r11, r10
    cmp     r11, r12
    movhi   r11, r12
    cmp     r9, r12
    bhi     .Lw3out                 @ the sides cross: the edge values at the other bounds (the band walker's)
    cmp     r9, #256
    bhs     .Lw3none                @ nothing visible
    stmia   sp, {r9-r12}
    @ the span [va, vb): hidden edge pixels clip it (no edge marking, not all-translucent)
    add     r0, r12, #1
    cmp     r0, #256
    movhi   r0, #256                @ vb (xend)
    mov     r1, r9                  @ va
    tst     r7, #PF_CLIP
    beq     33f
    mov     r2, r9                  @ x1e
    add     r3, r12, #1             @ x4e
    tst     r7, #PF_HL
    addne   r2, r10, #1
    tst     r7, #PF_HR
    movne   r3, r11
    and     lr, r7, #(PF_HL | PF_HR)
    cmp     lr, #(PF_HL | PF_HR)
    beq     32f
    cmp     r3, r2
    addls   r3, r2, #1              @ x4e <= x1e: x1e + 1
32: cmp     r2, r1
    movgt   r1, r2
    mov     lr, r0
    cmp     r3, r0
    movlt   r0, r3
    tst     r7, #PF_TRANSNC
    beq     33f
    cmp     r1, r9
    cmpeq   r0, lr
    bne     .Lw3out                 @ a translucent span clipped: r3df_draw_span's
33: str     r1, [sp, #F_VA]
    str     r0, [sp, #F_VB]
    sub     r0, r12, r9
    add     r0, r0, #1
    str     r0, [sp, #F_W]          @ W = x4 + 1 - x1
    @ the side values at xe: x1 / x4 on an X-major side, else the line
    ldr     r2, [r4, #S_FL]
    mov     r0, r4
    tst     r2, #SF_XMAJ
    movne   r1, r9
    moveq   r1, r6
    add     r2, sp, #F_VL
    bl      r3df_w3_vals
    add     r0, r4, #W3_S1
    ldr     r2, [r0, #S_FL]
    tst     r2, #SF_XMAJ
    ldrne   r1, [sp, #F_X4]
    moveq   r1, r6
    add     r2, sp, #F_VR
    bl      r3df_w3_vals
    @ a perspective span: not equal W with bits 0-6 clear (a linear span), not W 0 at both ends, max W * W < 2^23
    ldr     r0, [sp, #F_VL]
    ldr     r1, [sp, #F_VR]
    cmp     r0, r1
    bne     34f
    tst     r0, #0x7F
    beq     .Lw3out
34: orrs    r2, r0, r1
    beq     .Lw3out
    cmp     r0, r1
    movhs   r2, r0
    movlo   r2, r1
    ldr     r3, [sp, #F_W]
    mul     r12, r2, r3
    cmp     r12, #0x800000
    bhs     .Lw3out
    @ the line is made: the stencil group rule, then nothing more without a pixel
    bl      r3df_w3_stencil
    ldr     r1, [sp, #F_VA]
    ldr     r0, [sp, #F_VB]
    cmp     r0, r1
    ble     .Lw3next
    @ the line's drawn range
    ldr     r2, [r4, #W3_LNBASE]
    add     r2, r2, r6, lsl #2
    ldrh    r3, [r2]
    cmp     r1, r3
    strhlo  r1, [r2]
    ldrh    r3, [r2, #2]
    cmp     r0, r3
    strhhi  r0, [r2, #2]
    @ n, dp, st
    sub     r3, r0, r1              @ kn
    add     r12, r8, r1, lsl #2
    add     lr, r5, #K_N
    stmia   lr, {r3, r12}
    ldr     r12, [r4, #W3_STBASE]
    and     lr, r6, #63
    add     r12, r12, lr, lsl #8
    add     r12, r12, r1
    str     r12, [r5, #K_ST]
    ldr     r12, [r4, #W3_COLINE]
    ldr     r12, [r12, r6, lsl #2]
    str     r12, [r5, #K_CO]            @ the line's colour offset (rfin: -1024, or into fb[0]'s row)
    @ the edge range: all edge on the polygon's first and last lines and where x3 <= x2 + 1; else e0 x2 + 1 - va,
    @ e1 x3 - va, no edge word when they hold the whole span
    ldr     r0, [r4, #W3_ATTRI]
    ldr     r2, [r4, #W3_TOP]
    ldr     r12, [r4, #W3_BOTM1]
    cmp     r6, r2
    cmpne   r6, r12
    beq     35f
    add     r2, r10, #1
    cmp     r11, r2
    bls     35f
    sub     r2, r2, r1              @ e0
    sub     r12, r11, r1            @ e1
    orr     lr, r0, #0x4000
    cmp     r2, #0
    bgt     36f
    cmp     r12, r3
    blt     36f
    mov     lr, r0
    mov     r2, #0
    mov     r12, r3
    b       36f
35: orr     r0, r0, #0x4000
    mov     lr, r0
    mov     r2, #0
    mov     r12, r3
36: str     lr, [r5, #K_ATTR]
    add     lr, r5, #K_ATTR + 4
    stmia   lr, {r0, r2, r12}       @ attrI e0 e1
    @ D = wl << 8, dD = wr - wl; the factor at va: q r den c dden m
    ldr     r10, [sp, #F_VL]
    ldr     r11, [sp, #F_VR]
    mov     r0, r10, lsl #8
    sub     r1, r11, r10
    add     r2, r5, #K_D
    stmia   r2, {r0, r1}
    ldr     r9, [sp, #F_W]
    ldr     r3, [sp, #F_VA]
    ldr     r2, [sp]
    sub     r3, r3, r2              @ k0 = va - x1
    cmp     r10, r11
    bne     37f
    @ equal W: den W, c 256, the factor at k0: 256 k0 / W
    mov     r0, #0
    mov     r1, #0
    cmp     r3, #0
    movne   r0, r3, lsl #8
    movne   r1, r9
    blne    r3df_w3_udiv
    mov     r2, r9
    mov     r3, #256
    mov     r12, #0
    b       39f
37: @ den = wr (W - k0) + wl k0, q = (wl k0 << 8) / den; c = (wl << 8) - q (wl - wr)
    cmp     r3, #0
    bne     38f
    mul     r2, r11, r9
    mov     r0, #0
    mov     r1, #0
    b       381f
38: mul     r0, r10, r3
    sub     r1, r9, r3
    mul     r2, r11, r1
    add     r1, r2, r0
    str     r1, [sp, #F_T]
    mov     r0, r0, lsl #8
    bl      r3df_w3_udiv
    ldr     r2, [sp, #F_T]
381: sub    r12, r10, r11
    mul     lr, r0, r12
    rsb     r3, lr, r10, lsl #8
39: ldr     lr, [r4, #W3_RCP]
    ldr     lr, [lr, r9, lsl #2]
    mov     lr, lr, lsr #24
    cmp     r9, #2
    movlo   lr, #0
    add     r9, r5, #K_Q
    stmia   r9, {r0-r3, r12, lr}
    @ S T dS dT, R G B dR dG dB
    tst     r7, #PF_TEX
    beq     40f
    ldr     r0, [sp, #F_VL + 4]
    ldr     r1, [sp, #F_VL + 8]
    ldr     r2, [sp, #F_VR + 4]
    ldr     r3, [sp, #F_VR + 8]
    sub     r2, r2, r0
    sub     r3, r3, r1
    mov     r0, r0, lsl #12
    mov     r1, r1, lsl #12
    mov     r2, r2, lsl #4
    mov     r3, r3, lsl #4
    stmia   r5, {r0-r3}
40: tst     r7, #PF_GOUR
    beq     41f
    add     lr, sp, #F_VL + 12
    ldmia   lr, {r0-r2}
    add     r9, sp, #F_VR + 12
    ldmia   r9, {r3, r12, lr}
    sub     r3, r3, r0
    sub     r12, r12, r1
    sub     lr, lr, r2
    mov     r0, r0, lsl #12
    mov     r1, r1, lsl #12
    mov     r2, r2, lsl #12
    mov     r3, r3, lsl #4
    mov     r12, r12, lsl #4
    mov     lr, lr, lsl #4
    add     r9, r5, #K_RED
    stmia   r9, {r0-r3, r12, lr}
41: ldr     r0, [r4, #W3_FLAGS]
    mov     r1, #0
    add     r2, r5, #K_FLAGS
    stmia   r2, {r0, r1}            @ flags, onlyTrans
    mov     r0, r5
    ldr     r3, [r4, #W3_KERNP]
    blx     r3
.Lw3next:
    add     r6, r6, #1
    add     r8, r8, #3104
    @ the sides to the next line (w3_side_step): an X-major side's value at the line is the last next-line value
    ldr     r0, [r4, #S_FL]
    tst     r0, #SF_XMAJ
    ldrne   r1, [r4]
    strne   r1, [r4, #S_XP]
    W3STEP  r4
    ldr     r0, [r4, #S_FL]
    tst     r0, #SF_FSTEP
    beq     42f
    add     r9, r4, #S_F
    W3FSTEP r9
42: add     r10, r4, #W3_S1
    ldr     r0, [r10, #S_FL]
    tst     r0, #SF_XMAJ
    ldrne   r1, [r10]
    strne   r1, [r10, #S_XP]
    W3STEP  r10
    ldr     r0, [r10, #S_FL]
    tst     r0, #SF_FSTEP
    beq     43f
    add     r9, r10, #S_F
    W3FSTEP r9
43: ldr     r0, [r4, #W3_LE]
    cmp     r6, r0
    blt     .Lw3line
.Lw3out:
    mov     r0, r6
    add     sp, sp, #F_SIZE
    pop     {r3-r11, pc}
.Lw3none:
    bl      r3df_w3_stencil
    b       .Lw3next

@ the side r0's W S T R G B at xe = r1 into r2[0..5] (w3_side_vals of a W-buffered side: from the factor, stepped,
@ per line or none). r7 the polygon's flags. r0-r3, r12 change
r3df_w3_vals:
    push    {r4-r6, lr}
    mov     r4, r0
    mov     r5, r2
    ldr     r3, [r4, #S_FL]
    tst     r3, #SF_FSTEP
    ldrne   r6, [r4, #S_F]
    bne     3f
    mov     r6, #0                  @ nothing varies: any factor
    tst     r3, #SF_FLINE
    beq     3f
    @ the factor at xe (w3_fdirect): 0 / 512 at and past the ends, else (A (xe - xe1) << 9) / (B (xe2 - xe) +
    @ wa (xe - xe1)); A (K - 1) < 2^23 and B or wa not 0 (W3S_NOASM otherwise)
    add     r12, r4, #S_XE1
    ldmia   r12, {r0, r2, r3, r12}  @ xe1 xe2 bh wa
    cmp     r1, r0
    bls     3f
    cmp     r1, r2
    movhs   r6, #512
    bhs     3f
    sub     r0, r1, r0              @ xe - xe1
    sub     r2, r2, r1              @ xe2 - xe
    mul     r1, r2, r3
    mla     r1, r12, r0, r1         @ den
    ldr     r2, [r4, #S_W0]
    mov     r2, r2, lsr #1          @ A
    mul     r3, r0, r2
    mov     r0, r3, lsl #9
    bl      r3df_w3_udiv
    cmp     r0, #512
    movhi   r0, #512
    mov     r6, r0
3:  add     r12, r4, #S_W0
    ldmia   r12, {r0-r3}            @ w0 dw s0 ds
    mul     r1, r6, r1
    add     r0, r0, r1, asr #9
    str     r0, [r5]
    tst     r7, #PF_TEX
    beq     4f
    mul     r3, r6, r3
    add     r2, r2, r3, asr #9
    str     r2, [r5, #4]
    ldr     r0, [r4, #S_W0 + 16]
    ldr     r1, [r4, #S_W0 + 20]
    mul     r1, r6, r1
    add     r0, r0, r1, asr #9
    str     r0, [r5, #8]
4:  tst     r7, #PF_GOUR
    popeq   {r4-r6, pc}
    add     r12, r4, #S_W0 + 24
    ldmia   r12, {r0-r3}            @ r0 dr g0 dg
    mul     r1, r6, r1
    add     r0, r0, r1, asr #9
    mul     r3, r6, r3
    add     r2, r2, r3, asr #9
    str     r0, [r5, #12]
    str     r2, [r5, #16]
    ldr     r0, [r4, #S_W0 + 40]
    ldr     r1, [r4, #S_W0 + 44]
    mul     r1, r6, r1
    add     r0, r0, r1, asr #9
    str     r0, [r5, #20]
    pop     {r4-r6, pc}

@ r0 = floor(r0 / r1), r1 = the remainder, for r1 >= 1: udiv32's estimate from r3d_recip_table (never above the
@ quotient), then exact corrections. r2, r3, r12 change
r3df_w3_udiv:
    clz     r2, r1
    mov     r3, r1, lsl r2
    mov     r3, r3, lsr #23
    and     r3, r3, #0xFF
    ldr     r12, 2f
    ldr     r3, [r12, r3, lsl #2]
    umull   r12, r3, r0, r3
    rsb     r2, r2, #31
    mov     r3, r3, lsr r2
    mul     r12, r3, r1
    sub     r12, r0, r12
1:  cmp     r12, r1
    addhs   r3, r3, #1
    subhs   r12, r12, r1
    bhs     1b
    mov     r0, r3
    mov     r1, r12
    bx      lr
2:  .word   r3d_recip_table

@ the stencil group rule for line r6 (r4 c, r7 the polygon's flags): a shadow mask clears the line's stencil once per
@ group of masks; any other polygon ends the group. r0-r3, r12 change
r3df_w3_stencil:
    ldr     r0, [r4, #W3_STCLR]
    tst     r7, #PF_MASK
    bne     1f
    mov     r1, #0
    strb    r1, [r0, r6]
    bx      lr
1:  ldrb    r1, [r0, r6]
    cmp     r1, #0
    bxne    lr
    mov     r1, #1
    strb    r1, [r0, r6]
    ldr     r0, [r4, #W3_STBASE]
    and     r1, r6, #63
    add     r0, r0, r1, lsl #8
    mov     r1, #0
    mov     r2, #256
    b       memset
    .size r3df_w3_lines_arm, .-r3df_w3_lines_arm

    .section .note.GNU-stack,"",%progbits
