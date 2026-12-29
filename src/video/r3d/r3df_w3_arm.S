@ r3df_w3_arm.S: the general stepping walker's line loop (r3d8, lane wwalk; rewritten in EXP-0118), ARMv5TE, ARM
@ state, aligned accesses only. C reference: w3_run (how 0) and w3_side_x, w3_side_vals, w3_side_step in
@ r3df_walk3.h; offsets: the static assert beside w3a there. tests/suites/r3df compares every kernel call it makes
@ with the band walker's, and the white polygons' pixels (they make no call) with the C walker's.
@
@ What a line costs here is instructions, so everything that is the polygon's is done once a call: both sides' kinds
@ and the polygon's bits in one register, the span's flags and (without edge marking) its one attribute word. Both
@ sides' factors (0 .. 512) sit in one register and the values are v + ((d << 7) f >> 16) = v + (d f >> 9), one
@ SMLAWB / SMLAWT each (the deltas are kept << 7, w3_side_body). A white polygon's span goes straight into
@ r3df_spw_arm.S's loop registers; no other line of its needs the r3df_kspan.
@
@ W3Z 1 (r3dx_wz_arm.S): the Z-buffered polygons' instance, r3df_w3z_lines_arm. The sides have their depths (S_Z, r3dx_w3_set_arm.S),
@ the span's is stepped between them (ceil_step), every span goes through its kernel and is told whether it lies over the
@ clear plane (K_OVER). It draws in frames whose rows are cleared whole and whose edge pass reads whole lines: no
@ R3DF_CUT_LAZY, no r3df_edges. A span of more than 256 pixels is not made.
#ifndef W3Z
#define W3Z 0
#endif
#if W3Z
#define W3_LINES r3df_w3z_lines_arm
#define W3_COLD .palextz
#else
#define W3_LINES r3df_w3_lines_arm
#define W3_COLD .palextx
#endif

    .syntax unified
    .arm

@ r3df_kspan offsets (static asserts in r3df_span.c and r3df_walk3.h)
    .equ K_D, 16
    .equ K_RED, 24
    .equ K_Q, 48
    .equ K_N, 72
    .equ K_DP, 76
    .equ K_ST, 80
    .equ K_TEX8, 84
    .equ K_TEX16, 88
    .equ K_LUT, 96
    .equ K_MASKS, 100
    .equ K_MASKT, 104
    .equ K_SHT, 108
    .equ K_ATTR, 140                @ attr attrI e0 e1
    .equ K_DSH, 164
    .equ K_DLSH, 168
    .equ K_FLAGS, 172               @ flags onlyTrans
    .equ K_CO, 188                  @ the colour word's offset from the depth word (rfin)
    .equ K_OVER, 192                @ a span over the clear plane
    .equ KF_OPAQUETEX, 0x100000
    .equ KF_TRANS, 8
    .equ KF_EQUAL, 0x400
    .equ KF_TEXLO, 3                @ R3DF_KF_ANYTEX: TEX8 | TEX32, TEX16 | UNCACHED
    .equ KF_TEXHI, 0x28000
@ w3side
    .equ S_XP, 24
    .equ S_FL, 28
    .equ S_F, 32                    @ the factor: q r den m dd A9 (q alone where it is not stepped)
    .equ S_W0, 56                   @ w0 dw s0 ds t0 dt r0 dr g0 dg b0 db (the deltas << 7)
    .equ S_S0, 64
    .equ S_T0, 72
    .equ S_R0, 80
    .equ S_XE1, 104                 @ the per-line factor: xe1 xe2 bh wa
    .equ S_Z, 136                   @ (W3Z) along Y: v r R K d0 d1; along X: v z1 z2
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
    .equ W3_LB, 648
    .equ W3_FLAGS, 652
    .equ W3_KERNP, 656
    .equ W3_STCLR, 660
    .equ W3_COLINE, 664
@ r7: the polygon's bits (W3P_*) and, from bit 8, the sides' (W3S_*: the left ones << 8, the right ones << 10)
    .equ PF_TEX, 1
    .equ PF_GOUR, 2
    .equ PF_MASK, 4
    .equ PF_ST, 8
    .equ PF_TRANSNC, 16
    .equ PF_HR, 32
    .equ PF_HL, 64
    .equ PF_EDGE, 128
    .equ L_XMAJ, 0x100
    .equ L_NEG, 0x200
    .equ R_XMAJ, 0x400
    .equ R_NEG, 0x800
    .equ L_FSTEP, 0x1000
    .equ L_FLINE, 0x2000
    .equ R_FSTEP, 0x4000
    .equ R_FLINE, 0x8000
    .equ PF_CLIP, 0x10000
    .equ PF_SPW, 0x20000
    .equ PF_FAR, 0x200000           @ the clear plane is behind everything (R3DF_CUT_FAR)
    .equ PF_LAZY, 0x800000          @ rows are cleared as the drawn range grows (R3DF_CUT_LAZY, r3dx_rows.c)
    .equ PF_FULL, 0x2000000         @ the polygon's loop over the clear plane writes every pixel
    .equ PF_OVER, 0x1000000         @ PF_FAR, and the kernel is the white one of mirrored textures: it wants K_OVER
    .equ PF_SOLID, 0x400000         @ record where the line is opaque (R3DF_CUT_SOLID)
@ the frame: r3df_spw_arm.S's (0 .. 55), then this file's
    .equ F_CO, 12
    .equ F_ATTR, 16
    .equ F_DS, 20
    .equ F_NEXT, 28                 @ the next segments: r1, attribute, r1, attribute
    .equ F_RUN, 44                  @ the first pixel of the run being drawn
    .equ F_LOOP, 48
    .equ F_RET, 52
#if W3Z
    .equ F_DD, 56                   @ Z-buffered white loop's dD (r3df_spw_arm.S z=1)
    .equ F_KERN, 60                 @ separate from F_L: equal-W white spans fall back to .Lkspan
    .equ F_C, 64                    @ r4 r7 over a white span
    .equ F_FL, 68
    .equ F_L, 72
    .equ F_DPR, 76
    .equ F_MS, 80                   @ maskS (<< 1: 16-bit indices) and a count of -1
    .equ F_SH, 84                   @ shT + 4
    .equ F_DP, 88
    .equ F_X2, 92                   @ x2 x3 (edge marking)
    .equ F_X3, 96
    .equ F_MT, 100                  @ .Lmtab
    .equ F_COB, 104                 @ line l's colour offset (coLine)
    .equ F_DCO, 108
    .equ F_LOOPS, 112               @ the polygon's loops: [0] normal, [1] clear-plane
    .equ F_LN, 120                  @ the line's drawn range before the span
    .equ F_DLSH, 124                @ temp D during W3Z white span setup
    .equ F_SIZE, 128                @ 128 + 40 = 168 (8-byte aligned)
#else
    .equ F_C, 56                    @ r4 r7 r6 r8 over a white span
    .equ F_FL, 60
    .equ F_L, 64
    .equ F_KERN, 64                 @ the kernel of the line (no white polygon's): c->kernP or r3df_w3_clip_arm
    .equ F_DPR, 68
    .equ F_MS, 72                   @ maskS (<< 1: 16-bit indices) and a count of -1
    .equ F_SH, 76                   @ shT + 4
    .equ F_DP, 80
    .equ F_X2, 84                   @ x2 x3 (edge marking); else the hidden pixels left and right of a clipped span
    .equ F_X3, 88
    .equ F_MT, 92                   @ .Lmtab
    .equ F_COB, 96                  @ line l's colour offset (coLine): F_COB + l F_DCO, the band's rows being even
    .equ F_DCO, 100
    .equ F_LOOPS, 104               @ the polygon's loops: [0] any span, [1] one over the clear plane (the same: none)
    .equ F_LN, 112                  @ the line's drawn range before the span
    .equ F_DLSH, 116                @ a white polygon's dlsh
    .equ F_SIZE, 120
#endif

@ a stepped value at \base (v r R K d0 d1): r += R; a carry (r >= 0): r -= K, v += d1; else v += d0 (W2_STEP);
@ \xmaj: an X-major side's value at the line is the last next-line value
    .macro W3STEP base, xmaj
    ldmia   \base, {r0-r3, r12, lr}
    tst     r7, #\xmaj
    strne   r0, [\base, #S_XP]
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
    mul     lr, r12, r0
    add     r0, r0, r3
    sub     r1, r1, lr
    mul     lr, r2, r3
    subs    r1, r1, lr
    bmi     2f
    cmp     r1, r2
    blt     4f
1:  sub     r1, r1, r2
    add     r0, r0, #1
    cmp     r1, r2
    add     r3, r3, #1
    bge     1b
    b       4f
2:  adds    r1, r1, r2
    sub     r0, r0, #1
    sub     r3, r3, #1
    bmi     2b
4:  stmia   \base, {r0-r3}
    .endm
@ \n quotient bits of \r / d into \q (0 at first), \nd = -d, for r <= d: \r the remainder. r == d leaves q one short
@ and r = d
    .macro DIVBITS n, q, r, nd
    .rept   \n
    adds    \r, \nd, \r, lsl #1
    subcc   \r, \r, \nd
    adc     \q, \q, \q
    .endr
    .endm
@ side \off's factor at xe (w3_fdirect: \x on an X-major side, else the line) into its q: 0 / 512 at and past the
@ ends, else (A (xe - xe1) << 9) / (B (xe2 - xe) + wa (xe - xe1)), A <= wa, so at most 512; A (K - 1) < 2^23 and B or
@ wa not 0 (W3S_NOASM otherwise). r2 r5 r10 r11 lr change. (Not by r3d_recip_table: 28,000 instructions a frame less on
@ mkds, and 0.2 ms more, as the table's line is out of the cache at every other line)
    .macro W3FLINE off, x, xmaj, fline
    tst     r7, #\fline
    beq     9f
    tst     r7, #\xmaj
    ldr     r5, [r4, #\off + S_XE1]
    movne   lr, \x
    moveq   lr, r6
    ldr     r10, [r4, #\off + S_XE1 + 4]
    subs    r5, lr, r5              @ xe - xe1
    mov     r2, #0
    bls     8f
    subs    r10, r10, lr            @ xe2 - xe
    ldr     r11, [r4, #\off + S_XE1 + 8]
    movls   r2, #512
    bls     8f
    ldr     lr, [r4, #\off + S_XE1 + 12]
    mul     r11, r10, r11
    ldr     r10, [r4, #\off + S_W0]
    mla     r11, lr, r5, r11
    mov     r10, r10, lsr #1        @ A
    mul     r10, r5, r10
    rsb     r11, r11, #0
    DIVBITS 9, r2, r10, r11
    adds    r10, r10, r11
    adc     r2, r2, #0
8:  str     r2, [r4, #\off + S_F]
9:
    .endm

    @ the span through c->kernP
    .macro W3KSPAN
.Lkspan:
#if W3Z
    @ over the clear plane: nothing drawn on the line yet, or the span right or left of it all
    ldr     r11, [sp, #F_LN]
    add     r12, r1, r0
    sub     r12, r12, #1            @ the last pixel
    mov     r5, r11, lsr #24        @ hi1
    and     r11, r11, #0xFF0000     @ lo
    cmp     r5, r11, lsr #16
    cmphs   r5, r1
    cmphs   r12, r11, lsr #16
    ldr     r5, [r4, #W3_K]
    and     r11, r7, #PF_FAR
    movhs   r11, #0
    str     r11, [r5, #K_OVER]
#else
    tst     r7, #PF_OVER
    bne     .Lkover
.Lkspan1:
#endif
    ldr     r11, [sp, #F_COB]
    ldr     r5, [sp, #F_DCO]
    add     r12, r8, r1, lsl #2
    mla     r11, r6, r5, r11
    ldr     r5, [r4, #W3_K]
    str     r0, [r5, #K_N]
    str     r12, [r5, #K_DP]
    tst     r7, #(PF_EDGE | PF_ST)
    str     r11, [r5, #K_CO]
    bne     .Lkedge
.Lkseg:
    @ D = wl << 8, dD = wr - wl; the factor at va: q r den c dden m
#if W3Z
    @ (the depth: D = zl << 8 + k0 dD, dD = ceil((zr - zl << 8) / W), or -floor((zl - zr << 8) / W); W <= 256)
    ldr     r12, [r4, #S_Z]
    ldr     r11, [r4, #W3_S1 + S_Z]
    subs    r1, r11, r12
    mov     r12, r12, lsl #8
    beq     3f
    ldr     r0, 88f
    ldr     r0, [r0, r3, lsl #2]
    rsbmi   r1, r1, #0
    mov     r1, r1, lsl #8
    addpl   r1, r1, r3
    subpl   r1, r1, #1
    str     r12, [r5, #K_D]
    umull   r11, r12, r0, r1
    mul     r11, r12, r3
    sub     r1, r1, r11
    bmi     1f
    cmp     r1, r3
    addhs   r12, r12, #1
    subhs   r1, r1, r3
    cmphs   r1, r3
    addhs   r12, r12, #1
    b       2f
1:  cmp     r1, r3
    addhs   r12, r12, #1
    subhs   r1, r1, r3
    cmphs   r1, r3
    addhs   r12, r12, #1
    rsb     r12, r12, #0
2:  mov     r1, r12
    ldr     r12, [r5, #K_D]
    mla     r12, r1, r2, r12
3:  str     r12, [r5, #K_D]
    str     r1, [r5, #K_D + 4]
    ldr     r12, [sp, #F_MT]
    mov     r0, r9, lsl #8
    ldrb    r12, [r12, r3]
    subs    r1, r10, r9
#else
    ldr     r12, [sp, #F_MT]
    cmp     r3, #256
    ldrbls  r12, [r12, r3]
    movhi   r12, #0
    mov     r0, r9, lsl #8
    subs    r1, r10, r9
    str     r0, [r5, #K_D]
    str     r1, [r5, #K_D + 4]
#endif
    beq     .Lkeq
    cmp     r2, #0
    rsb     r11, r1, #0             @ dden
    bne     .Lkk0
    mul     r2, r10, r3             @ from x1: den = wr W, c = wl << 8
    mov     r3, r0
    mov     r0, #0
    mov     r1, #0
.Lkfactor:
    add     r9, r5, #K_Q
    stmia   r9, {r0-r3, r11, r12}
    @ S T dS dT, R G B dR dG dB
    tst     r7, #PF_TEX
    beq     40f
    ldr     r0, [r4, #S_S0]
    ldr     r1, [r4, #S_S0 + 4]
    ldr     r2, [r4, #W3_S1 + S_S0]
    ldr     r3, [r4, #W3_S1 + S_S0 + 4]
    smlawb  r0, r1, lr, r0
    smlawt  r2, r3, lr, r2
    ldr     r1, [r4, #S_T0]
    ldr     r3, [r4, #S_T0 + 4]
    ldr     r9, [r4, #W3_S1 + S_T0]
    ldr     r10, [r4, #W3_S1 + S_T0 + 4]
    smlawb  r1, r3, lr, r1
    smlawt  r3, r10, lr, r9
    sub     r2, r2, r0
    mov     r0, r0, lsl #12
    sub     r3, r3, r1
    mov     r1, r1, lsl #12
    mov     r2, r2, lsl #4
    mov     r3, r3, lsl #4
    stmia   r5, {r0-r3}
40: tst     r7, #PF_GOUR
    beq     41f
    add     r12, r4, #S_R0
    ldmia   r12, {r0-r3, r9, r10}
    smlawb  r0, r1, lr, r0
    smlawb  r1, r3, lr, r2
    smlawb  r2, r10, lr, r9
    add     r12, r4, #W3_S1 + S_R0
    ldmia   r12!, {r3, r9, r10, r11}
    smlawt  r3, r9, lr, r3
    smlawt  r9, r11, lr, r10
    ldmia   r12, {r10, r11}
    sub     r3, r3, r0
    sub     r9, r9, r1
    smlawt  r10, r11, lr, r10
    mov     r0, r0, lsl #12
    mov     r1, r1, lsl #12
    sub     r10, r10, r2
    mov     r2, r2, lsl #12
    mov     r3, r3, lsl #4
    mov     r9, r9, lsl #4
    mov     r10, r10, lsl #4
    add     r12, r5, #K_RED
    stmia   r12, {r0-r3, r9, r10}
41: ldr     r3, [sp, #F_KERN]
    mov     r0, r5
    blx     r3
    .endm

#if W3Z
@ a depth along Y to the next line (W3STEP)
    .macro W3ZSTEP side, xmaj
    tst     r7, #\xmaj
    bne     1f
    add     r9, \side, #S_Z
    ldmia   r9, {r0-r3, r12, lr}
    adds    r1, r1, r2
    subpl   r1, r1, r3
    movpl   r12, lr
    add     r0, r0, r12
    stmia   r9, {r0, r1}
1:
    .endm
@ side \off's depth on the line, along X at \x: r3df_raster.c ilin_c. r2 r5 r10 r11 lr change
    .macro W3ZLINE off, x, xmaj
    tst     r7, #\xmaj
    beq     9f
    ldr     r5, [r4, #\off + S_XE1]
    ldr     r10, [r4, #\off + S_XE1 + 4]
    ldr     r11, [r4, #\off + S_Z + 4]
    subs    r2, \x, r5              @ x - x1
    ldr     lr, [r4, #\off + S_Z + 8]
    bls     8f
    cmp     \x, r10
    movhs   r11, lr
    bhs     8f
    sub     r5, r10, r5             @ K
    subs    lr, lr, r11
    mulpl   r2, lr, r2
    bpl     1f
    sub     r2, r10, \x
    add     r11, r11, lr            @ from the nearer end
    rsb     lr, lr, #0
    mul     r2, lr, r2
1:  ldr     r10, 88f
    ldr     r10, [r10, r5, lsl #2]
    umull   lr, r10, r2, r10
    mul     lr, r10, r5
    sub     r2, r2, lr
    cmp     r2, r5
    addhs   r10, r10, #1
    subhs   r2, r2, r5
    cmphs   r2, r5
    addhs   r10, r10, #1
    add     r11, r11, r10
8:  str     r11, [r4, #\off + S_Z]
9:
    .endm
    .section .palextz,"ax",%progbits
#else
    .section .text.r3df_w3_lines_arm,"ax",%progbits
#endif
    .global W3_LINES
    .type W3_LINES, %function
    .balign 32
@ int r3df_w3_lines_arm(w3a *c): the lines c->l .. c->le - 1 of a W-buffered polygon (one pair of sides), each a
@ perspective span through c->kernP. Returns the line it stopped at: c->le, the sides stepped to it (not at c->lb,
@ where nobody needs them); or a line it does not make (the sides cross, a linear span, a span r3df_draw_span draws:
@ W 0 at both ends, a translucent span with more than 8 hidden pixels), the sides at that line and
@ nothing of it written.
@ r4 c, r6 the line, r7 the bits, r8 the line's depth row; a line's: r0 n, r1 va, r2 k0 = va - x1, r3 W, r9 wl, r10 wr,
@ lr the factors, left | right << 16
W3_LINES:
    push    {r3-r11, lr}
    sub     sp, sp, #F_SIZE
    mov     r4, r0
    add     r12, r0, #W3_K
    ldmia   r12, {r5, r6}
    ldr     r7, [r4, #W3_PF]
    ldr     r8, [r4, #W3_DPROW]
    ldr     r0, [r4, #S_FL]
    ldr     r1, [r4, #W3_S1 + S_FL]
    ldr     r9, [r4, #W3_ATTRI]
    ldr     r2, [r4, #W3_KERNP]
    orr     r7, r7, r0, lsl #8
    str     r2, [sp, #F_KERN]
    orr     r7, r7, r1, lsl #10
    ldr     r0, [r4, #W3_FLAGS]
    mov     r1, #0
    tst     r7, #L_FSTEP            @ a side whose factor is not stepped: 0 (nothing varies), or W3FLINE's
    streq   r1, [r4, #S_F]
    tst     r7, #R_FSTEP
    streq   r1, [r4, #W3_S1 + S_F]
    tst     r7, #PF_CLIP            @ hidden edge pixels clip nothing with edge marking or all-translucent
    biceq   r7, r7, #(PF_HL | PF_HR)
    tst     r7, #(PF_HL | PF_HR)
    biceq   r7, r7, #PF_TRANSNC
    add     r12, r5, #K_FLAGS
    stmia   r12, {r0, r1}           @ flags, onlyTrans
    ldr     r3, 94f
    mov     r10, r9
    mov     r11, r1
    str     r3, [sp, #F_MT]
    mov     r12, r1
    add     r2, r5, #K_ATTR
    stmia   r2, {r9-r12}            @ (without edge marking no pixel is an edge pixel; with it, below)
    ldr     r12, [r4, #W3_COLINE]
    add     r12, r12, r6, lsl #2
    ldmia   r12, {r2, r3}           @ (the entry after the band's last line is read too, and not used)
    sub     r3, r3, r2
    cmp     r3, #0x18000            @ (the ring's end between the two)
    subge   r3, r3, #0x30000
    subge   r3, r3, #0x800
    mul     r1, r6, r3
    str     r3, [sp, #F_DCO]
    sub     r2, r2, r1
    str     r2, [sp, #F_COB]
#if !W3Z
    tst     r7, #PF_SOLID
    bne     .Lsolpoly
.Lpoly:
#endif
    tst     r7, #PF_SPW
    bne     .Lwpoly
.Lw3line:
    @ the X bounds (w3_side_x, drawPolygon's fixes): r9 x1, r10 x2, r11 x3, r12 x4
    ldr     r0, [r4]
    ldr     r1, [r4, #W3_S1]
    tst     r7, #(L_XMAJ | R_XMAJ)
    mov     r9, r0, lsr #6
    mov     r12, r1, lsr #6
    bne     .Lxmaj
    cmp     r9, r12
    mov     r10, r9
    mov     r11, r12
    bhi     .Lw3out                 @ the sides cross: the edge values at the other bounds (the band walker's)
.Lbounds:
    cmp     r9, #256
    bhs     .Lnone                  @ nothing visible
    @ the span [va, vb): hidden edge pixels clip it
    add     lr, r12, #1             @ x4e
    sub     r3, lr, r9              @ W = x4 + 1 - x1
#if W3Z
    cmp     r3, #256
    bhi     .Lw3out
#endif
    cmp     lr, #256
    movls   r0, lr
    movhi   r0, #256
    mov     r1, r9
    movs    r2, r7, lsl #26         @ C: PF_HL, N: PF_HR
    addcs   r1, r10, #1             @ x1e = x2 + 1
    movmi   lr, r11                 @ x4e = x3
    bcc     1f
    bmi     2f
1:  cmp     lr, r1
    addls   lr, r1, #1              @ x4e <= x1e (not both hidden): x1e + 1
2:  cmp     lr, r0
    movlo   r0, lr
    tst     r7, #PF_TRANSNC
    bne     .Ltransnc
.Lspan:
    sub     r2, r1, r9              @ k0
    sub     r0, r0, r1              @ n
    tst     r7, #PF_EDGE
    strne   r10, [sp, #F_X2]
    strne   r11, [sp, #F_X3]
    tst     r7, #(L_FLINE | R_FLINE)
    bne     .Lfline
.Lfactors:
    ldr     lr, [r4, #W3_S1 + S_F]
    ldr     r12, [r4, #S_F]
    ldr     r9, [r4, #S_W0]
    ldr     r10, [r4, #S_W0 + 4]
    orr     lr, r12, lr, lsl #16
    ldr     r11, [r4, #W3_S1 + S_W0]
    ldr     r12, [r4, #W3_S1 + S_W0 + 4]
    smlawb  r9, r10, lr, r9         @ wl
    smlawt  r10, r12, lr, r11       @ wr
    @ a perspective span: not equal W with bits 0-6 clear (a linear span; W 0 at both ends); never R3DF_WIDE
    cmp     r9, r10
    beq     .Lequal
.Lpersp:
    @ the line is made: the stencil group rule, then nothing more without a pixel
.Lstencil:
    tst     r7, #PF_MASK
    ldr     r12, [r4, #W3_STCLR]
    mov     r11, #0
    bne     .Lmask
    strb    r11, [r12, r6]
.Lpixels:
    cmp     r0, #0
    ble     .Lw3next
    @ the line's drawn range (lnrange: b1 | a << 8 | lo << 16 | hi1 << 24)
    ldr     r12, [r4, #W3_LNBASE]
    add     r5, r1, r0
    sub     r5, r5, #1              @ the last pixel
    ldr     r11, [r12, r6, lsl #2]!
    cmp     r5, r11, lsr #24
    str     r11, [sp, #F_LN]
    mov     r11, r11, lsl #8
    bhi     .Lgrow
    cmp     r1, r11, lsr #24
    blo     .Lgrow
.Lgrown:
    tst     r7, #PF_SOLID
    bne     .Lsolid
.Lspan2:
    tst     r7, #PF_SPW
    beq     .Lkspan
#if W3Z
    cmp     r9, r10
    beq     .Lkspan                 @ equal-W perspective: keep r3df_s_white_*p (flat Z/T check)
    @ Z-buffered white span directly into r3df_spw_arm.S (.Lspz* / .Lspzc*):
    @ compute F_DP and F_CO first so r6 and r8 are free for ceil_step (zero lr/D0 stack spills).
    str     r6, [sp, #F_L]
    str     r8, [sp, #F_DPR]
    ldr     r11, [sp, #F_COB]
    ldr     r5, [sp, #F_DCO]
    add     r8, r8, r1, lsl #2
    mla     r11, r6, r5, r11
    str     r8, [sp, #F_DP]
    sub     r11, r11, #4
    str     r11, [sp, #F_CO]
    ldr     r6, [r4, #S_Z]
    ldr     r11, [r4, #W3_S1 + S_Z]
    subs    r5, r11, r6
    mov     r6, r6, lsl #8
    beq     3f
    ldr     r8, 88f
    ldr     r8, [r8, r3, lsl #2]
    rsbmi   r5, r5, #0
    mov     r5, r5, lsl #8
    addpl   r5, r5, r3
    subpl   r5, r5, #1
    umull   r11, r12, r8, r5
    mul     r11, r12, r3
    sub     r5, r5, r11
    bmi     1f
    cmp     r5, r3
    addhs   r12, r12, #1
    subhs   r5, r5, r3
    cmphs   r5, r3
    addhs   r12, r12, #1
    b       2f
1:  cmp     r5, r3
    addhs   r12, r12, #1
    subhs   r5, r5, r3
    cmphs   r5, r3
    addhs   r12, r12, #1
    rsb     r12, r12, #0
2:  mov     r5, r12
    mla     r6, r5, r2, r6
3:  str     r5, [sp, #F_DD]
    str     r6, [sp, #F_DLSH]
    tst     r7, #PF_FAR
    beq     5f
    ldr     r11, [sp, #F_LN]
    mov     r8, r11, lsr #16
    cmp     r8, #0xFF
    beq     4f
    cmp     r1, r8, lsr #8
    bhi     4f
    and     r8, r8, #0xFF
    add     r11, r1, r0
    cmp     r8, r11
    blo     5f
4:  cmn     r6, #0x100
    bcs     5f
    mla     r11, r5, r0, r6
    sub     r11, r11, r5
    cmn     r11, #0x100
    ldrcc   r5, [sp, #F_LOOPS + 4]
    bcc     6f
5:  ldr     r5, [sp, #F_LOOPS]
6:  str     r5, [sp, #F_LOOP]
    ldr     r12, [sp, #F_MS]
    tst     r7, #PF_EDGE
    add     r12, r12, r0, lsl #17
    ldrne   r6, [sp, #F_L]
    bne     .Lwedge
    mov     r1, r12
    b       .Lwseg
#else
    @ a white polygon's span into the loop's registers (r3df_spw_arm.S SPWSETUP): r1 count | maskS, r2 rem, r3 den,
    @ r4 delta, r5 dW, r6 m dW, r7 Dacc, r8 Sacc, r9 m dS, r10 Tsc, r11 m dTsc
    @ (the loop: nothing drawn on its pixels yet, that is none on the line, lo 255 and hi1 0, or the span right or left
    @ of them all)
    ldr     r11, [sp, #F_LN]
    str     r6, [sp, #F_L]
    str     r8, [sp, #F_DPR]
    mov     r12, r11, lsr #16
    cmp     r12, #0xFF
    beq     .Lwclear
    cmp     r1, r12, lsr #8         @ first > hi1
    bhi     .Lwclear
    and     r12, r12, #0xFF
    add     r5, r1, r0
    cmp     r12, r5                 @ lo > last
    bhs     .Lwclear
    @ hidden by something nearer than the whole span (its nearest depth is at an end): from the first pixel on, .Lwtrim
    cmp     r9, r10
    movls   r12, r9
    movhi   r12, r10
    ldr     r11, [sp, #F_DLSH]
    ldr     r5, [r8, r1, lsl #2]
    cmp     r5, r12, lsl r11
    ble     .Lwtrim
.Lwdrawn:
    ldr     r5, [sp, #F_LOOPS]
#endif
.Lwloop:
    str     r5, [sp, #F_LOOP]
    ldr     r11, [sp, #F_COB]
    ldr     r5, [sp, #F_DCO]
    ldr     r12, [sp, #F_MS]
    add     r8, r8, r1, lsl #2
    mla     r11, r6, r5, r11
    str     r8, [sp, #F_DP]
    tst     r7, #PF_EDGE
    sub     r11, r11, #4
    str     r11, [sp, #F_CO]
    add     r12, r12, r0, lsl #17
    bne     .Lwedge
    mov     r1, r12                 @ one segment
.Lwseg:
    ldr     r12, [sp, #F_MT]        @ m = 255 / W
#if W3Z
    ldrb    r12, [r12, r3]
#else
    cmp     r3, #256
    ldrbls  r12, [r12, r3]
    movhi   r12, #0
#endif
    cmp     r2, #0
    sub     r5, r10, r9             @ dW
    mov     r7, r9, lsl #8          @ D
    bne     .Lwk0
    @ from x1: q 0, rem 0, den = wr W, c = wl << 8 (equal W: both W times the reference's W and 256, so the same q)
    mul     r3, r10, r3
    mov     r6, #0
.Lwst:
    ldr     r8, [r4, #S_S0]
    ldr     r9, [r4, #S_S0 + 4]
    ldr     r10, [r4, #W3_S1 + S_S0]
    ldr     r11, [r4, #W3_S1 + S_S0 + 4]
    smlawb  r8, r9, lr, r8          @ sl
    smlawt  r9, r11, lr, r10        @ sr
    ldr     r10, [r4, #S_T0]
    ldr     r11, [r4, #S_T0 + 4]
    sub     r9, r9, r8
    ldr     r0, [r4, #W3_S1 + S_T0]
    smlawb  r10, r11, lr, r10       @ tl
    ldr     r11, [r4, #W3_S1 + S_T0 + 4]
    mov     r9, r9, lsl #4          @ dS
    mov     r8, r8, lsl #12         @ S
    smlawt  r11, r11, lr, r0        @ tr
    ldr     r0, [sp, #F_SH]
    cmp     r6, #0
    sub     r11, r11, r10
    mov     r10, r10, lsl #8
    mov     r11, r11, lsl r0        @ dTsc = dT << shT
    mov     r10, r10, lsl r0        @ Tsc = T << shT
    str     r9, [sp, #F_DS]
    str     r11, [sp, #F_DS + 4]
    mlane   r8, r9, r6, r8
    mlane   r10, r11, r6, r10
    mul     r6, r5, r12             @ m dW
    mul     r0, r3, r12
    mul     r9, r12, r9
    mul     r11, r12, r11
    sub     r4, r7, r0
#if W3Z
    ldr     r7, [sp, #F_DLSH]       @ Z depth at first pixel (SPWLOOP z=1)
#endif
    add     r4, r4, r6              @ delta = c - m den + m dW, c = D + q dW
    ldr     r0, [sp, #F_DP]
    str     r0, [sp, #F_RUN]
    ldr     pc, [sp, #F_LOOP]
.Lwret:
    add     r12, sp, #F_C
    ldmia   r12, {r4, r7}
    ldr     r6, [sp, #F_L]
    ldr     r8, [sp, #F_DPR]
.Lw3next:
    ldr     r0, [r4, #W3_LB]
    add     r6, r6, #1
    cmp     r6, r0
    beq     .Lw3out                 @ the polygon-band's end
    add     r1, r6, r6, lsl #1      @ the ring's next line: three blocks on, or round its end
    add     r8, r8, #9216
    and     r1, r1, #63
    add     r8, r8, #96
    cmp     r1, #3
    blo     .Lw3wrap
.Lw3wrapped:
    @ the sides to the next line (w3_side_step)
    W3STEP  r4, L_XMAJ
    tst     r7, #L_FSTEP
    beq     42f
    add     r9, r4, #S_F
    W3FSTEP r9
42: add     r10, r4, #W3_S1
#if W3Z
    W3ZSTEP r4, L_XMAJ
    W3ZSTEP r10, R_XMAJ
#endif
    W3STEP  r10, R_XMAJ
    tst     r7, #R_FSTEP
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

    W3KSPAN
    b       .Lw3next

    @ equal W: den W, c 256, dden 0
.Lkeq:
    cmp     r2, #0
    mov     r11, #0
    bne     1f
    mov     r2, r3
    mov     r3, #256
    mov     r0, #0
    mov     r1, #0
    b       .Lkfactor
1:  mov     r1, r2                  @ q, r = 256 k0 / W
    mov     r2, r3
    rsb     r9, r3, #0
    mov     r0, #0
    DIVBITS 8, r0, r1, r9
    mov     r3, #256
    b       .Lkfactor
    @ den = wr (W - k0) + wl k0, q = (wl k0 << 8) / den; c = (wl << 8) + q dD
.Lkk0:
    mul     r1, r9, r2              @ wl k0 <= den
    sub     r3, r3, r2
    mla     r2, r10, r3, r1
    mov     r10, #0
    rsb     r9, r2, #0
    DIVBITS 8, r10, r1, r9
    adds    r9, r1, r9              @ wr 0: q 256, r 0
    movcs   r1, r9
    adc     r10, r10, #0
    mul     r3, r10, r11
    sub     r3, r0, r3
    mov     r0, r10
    b       .Lkfactor

    @ (white) the same, into the loop's registers
.Lwk0:
    mul     r0, r9, r2
    sub     r3, r3, r2
    mla     r3, r10, r3, r0         @ den
    mov     r2, r0
    rsb     r8, r3, #0
    mov     r6, #0
    DIVBITS 8, r6, r2, r8
    adds    r0, r2, r8
    movcs   r2, r0
    adc     r6, r6, #0
    mla     r7, r5, r6, r7          @ D + q dW
    b       .Lwst

.Lequal:
    tst     r9, #0x7F
    bne     .Lpersp
    b       .Lw3out
    @ a translucent span: its hidden pixels are drawn where they are translucent
.Ltransnc:
    add     lr, r12, #1
    cmp     lr, #256
    movhi   lr, #256
    cmp     r1, r9
    cmpeq   r0, lr
    beq     .Lspan
    b       .Lclipped
.Lnone:
    mov     r0, #0
    b       .Lstencil
    @ a shadow mask clears the line's stencil once per group of masks; any other polygon ends the group
.Lmask:
    ldrb    r5, [r12, r6]
    cmp     r5, #0
    bne     .Lpixels
    mov     r5, #1
    strb    r5, [r12, r6]
    push    {r0-r3, r12, lr}
    ldr     r0, [r4, #W3_STBASE]
    and     r1, r6, #63
    add     r0, r0, r1, lsl #8
    mov     r1, #0
    mov     r2, #256
    bl      memset
    pop     {r0-r3, r12, lr}
    b       .Lpixels

    @ X-major sides: (v + 1) >> 1 at the line (xp) and the next one (v), in X order
.Lxmaj:
    tst     r7, #L_XMAJ
    mov     r10, r9
    beq     1f
    ldr     r2, [r4, #S_XP]
    add     r0, r0, #1
    tst     r7, #L_NEG
    add     r2, r2, #1
    movne   r9, r0, lsr #1
    movne   r10, r2, lsr #1
    moveq   r9, r2, lsr #1
    moveq   r10, r0, lsr #1
1:  tst     r7, #R_XMAJ
    mov     r11, r12
    beq     2f
    ldr     r2, [r4, #W3_S1 + S_XP]
    add     r1, r1, #1
    tst     r7, #R_NEG
    add     r2, r2, #1
    movne   r11, r1, lsr #1
    movne   r12, r2, lsr #1
    moveq   r11, r2, lsr #1
    moveq   r12, r1, lsr #1
2:  cmp     r10, r9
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
    bls     .Lbounds
    b       .Lw3out

.Lfline:
    W3FLINE 0, r9, L_XMAJ, L_FLINE
    W3FLINE W3_S1, r12, R_XMAJ, R_FLINE
#if W3Z
    W3ZLINE 0, r9, L_XMAJ
    W3ZLINE W3_S1, r12, R_XMAJ
#endif
    sub     r2, r1, r9
    b       .Lfactors

    @ edge marking: all edge on the polygon's first and last lines and where x3 <= x2 + 1; else [e0, e1) is the
    @ interior, e0 = x2 + 1 - va, e1 = x3 - va (no edge word when they hold the whole span)
.Lkedge:
    tst     r7, #PF_ST
    beq     1f
    ldr     r11, [r4, #W3_STBASE]
    and     r12, r6, #63
    add     r11, r11, r12, lsl #8
    add     r11, r11, r1
    str     r11, [r5, #K_ST]
    tst     r7, #PF_EDGE
    beq     .Lkseg
#if W3Z
1:  str     lr, [sp, #F_DP]
#else
    @ its units of 8 pixels into the line's word (r3df_edges.m): all from the first pixel's to the last's, but for a wide
    @ span not those between its edges (.Lkwide)
1:  mvn     r11, #0
    mov     r5, r1, lsr #3
    str     lr, [sp, #F_DP]
    mov     r11, r11, lsl r5
    rsb     r5, r1, #256
    sub     r5, r5, r0
    mov     r5, r5, lsr #3          @ 31 - the last one's
    mov     r11, r11, lsl r5
    ldr     r12, 89f
    mov     r11, r11, lsr r5
    cmp     r0, #24
    bge     .Lkwide
.Lkmark:
    ldr     lr, [r12, r6, lsl #2]
    ldr     r5, [r4, #W3_K]
    orr     lr, lr, r11
    str     lr, [r12, r6, lsl #2]
#endif
    ldr     lr, [r4, #W3_TOP]
    ldr     r12, [r4, #W3_BOTM1]
    ldr     r11, [r4, #W3_ATTRI]
    cmp     r6, lr
    cmpne   r6, r12
    ldr     lr, [sp, #F_X2]
    ldr     r12, [sp, #F_X3]
    beq     2f
    add     lr, lr, #1
    cmp     r12, lr
    bls     2f
    sub     lr, lr, r1              @ e0
    sub     r12, r12, r1            @ e1
    orr     r1, r11, #0x4000
    cmp     lr, #0
    bgt     3f
    cmp     r12, r0
    movge   r1, r11
    movge   lr, #0
    movge   r12, r0
    b       3f
2:  orr     r11, r11, #0x4000
    mov     r1, r11
    mov     lr, #0
    mov     r12, r0
3:  str     r1, [r5, #K_ATTR]
    str     r11, [r5, #K_ATTR + 4]
    str     lr, [r5, #K_ATTR + 8]
    str     r12, [r5, #K_ATTR + 12]
    ldr     lr, [sp, #F_DP]
    b       .Lkseg
    @ (white) the segments: r1 the first one's count; e0 >= 1, as nothing is clipped with edge marking
.Lwedge:
#if !W3Z
    mov     r7, lr                  @ (r7 is made again)
    bl      .Lwmark
    mov     lr, r7
#endif
    ldr     r5, [r4, #W3_TOP]
    ldr     r8, [r4, #W3_BOTM1]
    ldr     r11, [r4, #W3_ATTRI]
    cmp     r6, r5
    cmpne   r6, r8
    ldr     r5, [sp, #F_X2]
    ldr     r8, [sp, #F_X3]
    beq     1f
    add     r5, r5, #1
    cmp     r8, r5
    bls     1f
    sub     r8, r8, r1              @ e1 > e0
    subs    r5, r5, r1              @ e0
    ble     .Lwinside
    cmp     r5, r0
    bge     .Lwalledge
    cmp     r8, r0
    movgt   r8, r0
    ldr     r12, [sp, #F_MS]
    sub     r0, r0, r8
    sub     r8, r8, r5
    add     r1, r12, r5, lsl #17
    add     r8, r12, r8, lsl #17
    add     r0, r12, r0, lsl #17    @ (none: negative)
    orr     r5, r11, #0x4000
    str     r5, [sp, #F_ATTR]
    str     r8, [sp, #F_NEXT]
    str     r11, [sp, #F_NEXT + 4]
    str     r0, [sp, #F_NEXT + 8]
    str     r5, [sp, #F_NEXT + 12]
    b       .Lwseg
.Lwalledge:
1:  orr     r11, r11, #0x4000
    mvn     r0, #0
    str     r11, [sp, #F_ATTR]
    str     r0, [sp, #F_NEXT]
    mov     r1, r12
    b       .Lwseg

    @ the drawn range grows (r11 its word << 8)
.Lgrow:
    ldr     r11, [r12]
    cmp     r5, r11, lsr #24
    strbhi  r5, [r12, #3]
    mov     r11, r11, lsl #8
    cmp     r1, r11, lsr #24
    strblo  r1, [r12, #2]
#if W3Z
    b       .Lgrown
#else
    tst     r7, #PF_LAZY
    beq     .Lgrown
    b       .Lrows
.Lwclear:
    ldr     r5, [sp, #F_LOOPS + 4]
    b       .Lwloop
    @ (the same question for a mirrored one's kernel)
.Lkover:
    ldr     r11, [sp, #F_LN]
    ldr     r5, [r4, #W3_K]
    mov     r12, r11, lsr #16
    mov     r11, #1
    cmp     r12, #0xFF
    beq     1f
    cmp     r1, r12, lsr #8
    bhi     1f
    and     r12, r12, #0xFF
    sub     r12, r12, r1
    cmp     r12, r0                 @ lo - first >= n
    movlt   r11, #0
1:  str     r11, [r5, #K_OVER]
    b       .Lkspan1
#endif

#if W3Z
    @ the pixels r1 .. r5 are opaque from here on: the groups of eight among them (r3df_full)
.Lsolid:
    add     r11, r1, #7
    add     r5, r5, #1
    mov     r11, r11, lsr #3        @ the first whole one
    rsbs    r5, r11, r5, lsr #3     @ their number
    ble     .Lspan2
    mvn     r12, #0
    rsb     r5, r5, #32
    mov     r12, r12, lsr r5
    mov     r11, r12, lsl r11
    ldr     r12, 99f
    ldr     r5, [r12, r6, lsl #2]!
    orr     r5, r5, r11
    str     r5, [r12]
    b       .Lspan2
#else
    @ the pixels r1 .. r5 are opaque from here on: the ends proved so far grow by a span that touches them (a at most 255
    @ and b1 at least 0: the whole line is a 255, b1 0)
.Lsolid:
    mov     r11, r11, lsl #8
    cmp     r1, r11, lsr #24        @ first <= a <= last: a = last + 1
    bhi     1f
    cmp     r5, r11, lsr #24
    blo     1f
    cmp     r5, #255
    addlo   r5, r5, #1
    strb    r5, [r12, #1]
    sublo   r5, r5, #1
1:  mov     r11, r11, lsl #8
    cmp     r5, r11, lsr #24        @ first <= b1 <= last: b1 = first - 1
    blo     .Lspan2
    cmp     r1, r11, lsr #24
    bhi     .Lspan2
    subs    r5, r1, #1
    movmi   r5, #0
    strb    r5, [r12]
    b       .Lspan2
#endif
#if !W3Z
    @ such a polygon: opaque without a hole, no depth-equal test, a depth nearer than the clear plane's 0xFFFFFF
.Lsolpoly:
    tst     r0, #KF_OPAQUETEX
    bne     1f
    tst     r0, #KF_TEXLO
    tsteq   r0, #KF_TEXHI
    bne     2f
1:  tst     r0, #KF_TRANS
    tsteq   r0, #KF_EQUAL
    ldreq   r3, [r5, #K_DLSH]
    bne     2f
    cmp     r3, #8
    bls     .Lpoly
2:  bic     r7, r7, #PF_SOLID
    b       .Lpoly

    @ the polygon's kernel is the white single-pass one (R3DF_CUT_WPASS on: PF_SPW): its loop and constants
.Lwpoly:
    ldr     r0, [r4, #W3_KERNP]
    ldr     r1, 90f
    ldr     r2, 91f
    ldr     r10, [r5, #K_DLSH]
    cmp     r0, r1
    ldreq   r11, 92f
    beq     1f
    cmp     r0, r2
    ldr     r11, 93f
    bne     8f
1:  ldr     r12, [r5, #K_DSH]
    tst     r10, #3
    bne     8f
    cmp     r10, #8
    cmpls   r12, #8                 @ (dlsh <= 8: then dsh == 8)
    bne     8f
    ldr     r1, 96f
    cmp     r0, r2
    ldr     r3, [r5, #K_FLAGS]
    addeq   r1, r1, #24
    ldr     r12, [r5, #K_SHT]
    tst     r3, #KF_OPAQUETEX
    addne   r11, r11, #12
    addne   r1, r1, #12
    ldr     r11, [r11, r10]         @ the loops
    tst     r7, #PF_FAR
    ldrne   r1, [r1, r10]
    moveq   r1, r11
    tstne   r3, #KF_OPAQUETEX
    orrne   r7, r7, #PF_FULL
    str     r11, [sp, #F_LOOPS]
    str     r1, [sp, #F_LOOPS + 4]
    ldr     r3, [r5, #K_MASKT]
    ldr     r10, [r5, #K_MASKS]
    cmp     r0, r2                  @ 16-bit indices
    mov     r3, r3, lsl r12
    moveq   r3, r3, lsl #1
    moveq   r10, r10, lsl #1
    ldrne   r1, [r5, #K_TEX8]
    ldreq   r1, [r5, #K_TEX16]
    ldr     r2, [r5, #K_LUT]
    stmia   sp, {r3}
    str     r1, [sp, #4]
    str     r2, [sp, #8]
    str     r9, [sp, #F_ATTR]
    mvn     r0, #0
    str     r0, [sp, #F_NEXT]
    ldr     r0, 95f
    str     r0, [sp, #F_RET]
    sub     r10, r10, #1 << 17
    add     r12, r12, #4
    str     r4, [sp, #F_C]
    str     r7, [sp, #F_FL]
    str     r10, [sp, #F_MS]
    str     r12, [sp, #F_SH]
    ldr     r10, [r5, #K_DLSH]
    str     r10, [sp, #F_DLSH]
    b       .Lw3line
8:  tst     r7, #PF_FAR
    ldr     r1, 97f
    ldr     r2, 98f
    bic     r7, r7, #PF_SPW
    beq     .Lw3line
    cmp     r0, r1
    cmpne   r0, r2
    bne     .Lw3line
    ldr     r3, [r5, #K_FLAGS]
    orr     r7, r7, #PF_OVER
    tst     r3, #KF_OPAQUETEX       @ (r3df_u_white_*w_f clears the span when it does not write it whole)
    orrne   r7, r7, #PF_FULL
    b       .Lw3line
#endif
#if W3Z
    @ the Z-buffered polygon's kernel is the white single-pass one (r3df_s_white_{8,16}p): its loops and constants
.Lwpoly:
    ldr     r0, [r4, #W3_KERNP]
    ldr     r1, 90f
    ldr     r2, 91f
    ldr     r12, [r5, #K_DSH]
    ldr     r10, [r5, #K_DLSH]
    cmp     r0, r1
    ldreq   r11, 92f
    beq     1f
    cmp     r0, r2
    ldr     r11, 93f
    bne     8f
1:  eor     r12, r12, #8
    orrs    r12, r12, r10
    bne     8f
    ldr     r3, [r5, #K_FLAGS]
    ldr     r12, [r5, #K_SHT]
    tst     r3, #KF_OPAQUETEX
    addne   r11, r11, #4
    ldr     r1, [r11, #8]           @ clear-plane loop
    ldr     r11, [r11]              @ normal loop
    tst     r7, #PF_FAR
    moveq   r1, r11
    str     r11, [sp, #F_LOOPS]
    str     r1, [sp, #F_LOOPS + 4]
    ldr     r3, [r5, #K_MASKT]
    ldr     r10, [r5, #K_MASKS]
    cmp     r0, r2                  @ 16-bit indices
    mov     r3, r3, lsl r12
    moveq   r3, r3, lsl #1
    moveq   r10, r10, lsl #1
    ldrne   r1, [r5, #K_TEX8]
    ldreq   r1, [r5, #K_TEX16]
    ldr     r2, [r5, #K_LUT]
    stmia   sp, {r3}
    str     r1, [sp, #4]
    str     r2, [sp, #8]
    str     r9, [sp, #F_ATTR]
    mvn     r0, #0
    str     r0, [sp, #F_NEXT]
    ldr     r0, 95f
    str     r0, [sp, #F_RET]
    sub     r10, r10, #1 << 17
    add     r12, r12, #4
    str     r4, [sp, #F_C]
    str     r7, [sp, #F_FL]
    str     r10, [sp, #F_MS]
    str     r12, [sp, #F_SH]
    b       .Lw3line
8:  bic     r7, r7, #PF_SPW
    b       .Lw3line
#endif
    .balign 4
#if W3Z
88: .word   r3df_rcp32_ref
90: .word   r3df_s_white_8p
91: .word   r3df_s_white_16p
92: .word   r3df_spz0_loops
93: .word   r3df_spz1_loops
94: .word   .Lmtab
95: .word   .Lwret
99: .word   r3df_full
#else
89: .word   r3df_edges + 4         @ .m
90: .word   r3df_spw_white8_arm
91: .word   r3df_spw_white16_arm
92: .word   r3df_spw0_loops
93: .word   r3df_spw1_loops
94: .word   .Lmtab
95: .word   .Lwret
96: .word   r3df_spwc_loops
97: .word   r3df_u_white_8w_f
98: .word   r3df_u_white_16w_f
#endif
    @ rcp32[W] >> 24, W <= 256: 255 / W, 0 for W < 2 (the first guess of the factor's increment)
.Lmtab:
    .byte   0, 0
    .set    w3w, 2
    .rept   255
    .byte   255 / w3w
    .set    w3w, w3w + 1
    .endr
    .balign 4
    .size W3_LINES, .-W3_LINES

#if !W3Z
    @ the units of a wide span (r11): without those between its edges, except on the polygon's first and last lines
    .section W3_COLD,"ax",%progbits
    .macro  EDGEWIDE done, m, a, b, t
    ldr     \a, [r4, #W3_TOP]
    ldr     \b, [r4, #W3_BOTM1]
    cmp     r6, \a
    cmpne   r6, \b
    ldr     \a, [sp, #F_X2]
    ldr     \b, [sp, #F_X3]
    beq     \done
    mov     \a, \a, lsr #3
    rsb     \b, \a, \b, lsr #3
    subs    \b, \b, #1              @ units between
    ble     \done
    mvn     \t, #0
    mvn     \t, \t, lsl \b          @ (32 or more, the right edge off the screen: all)
    add     \a, \a, #1
    bic     \m, \m, \t, lsl \a
    .endm
    .balign 32
.Lkwide:
    EDGEWIDE 1f, r11, lr, r12, r5
1:  ldr     r12, 89f
    b       .Lkmark
    @ a white span's: r5, r8 and r11 go
.Lwmark:
    str     r12, [sp, #F_NEXT]
    mvn     r11, #0
    mov     r5, r1, lsr #3
    mov     r11, r11, lsl r5
    rsb     r5, r1, #256
    sub     r5, r5, r0
    mov     r5, r5, lsr #3
    mov     r11, r11, lsl r5
    mov     r11, r11, lsr r5
    EDGEWIDE 1f, r11, r5, r8, r12
1:  ldr     r12, 89f
    ldr     r5, [r12, r6, lsl #2]
    orr     r5, r5, r11
    str     r5, [r12, r6, lsl #2]
    ldr     r12, [sp, #F_NEXT]
    bx      lr
    .balign 4
89: .word   r3df_edges + 4
#endif

    @ the line ring's end: 64 blocks of 3,104 bytes back; a direct frame's colour rows go on, their offset with them
    .section W3_COLD,"ax",%progbits
.Lw3wrap:
    ldr     r1, [sp, #F_DCO]
    sub     r8, r8, #0x30000
    sub     r8, r8, #0x800
    cmp     r1, #0
    ldrne   r1, [sp, #F_COB]
    addne   r1, r1, #0x30000
    addne   r1, r1, #0x800
    strne   r1, [sp, #F_COB]
    b       .Lw3wrapped

#if !W3Z
    @ (R3DF_CUT_LAZY) the pixels the range takes in are cleared: from the old one to the span and the span's own ones
    @ outside it, but not those of a span wholly outside it whose loop writes them all (PF_FULL)
    .section W3_COLD,"ax",%progbits
    .balign 32
.Lrows:
    push    {r0-r3, r5, r11, r12, lr}
    ldr     r11, [sp, #(32 + F_LN)]
    ldr     r12, 9f                 @ r3df_lz
    mov     r2, r11, lsr #24        @ hi1
    mov     r11, r11, lsl #8
    mov     r11, r11, lsr #24       @ lo
    add     r5, r5, #1              @ the span [r1, r5)
    cmp     r11, r2
    bhi     4f
    cmp     r5, r2
    bls     2f                      @ (last < hi1)
    @ on the right: [hi1 + 1, end), a span outside the range and written whole: up to the span
    add     r0, r2, #1
    mov     r2, r5
    cmp     r1, r0
    blo     1f
    tst     r7, #PF_FULL
    movne   r2, r1
1:  subs    r2, r2, r0
    blhi    5f
    ldmia   sp, {r0, r1}
2:  @ on the left: [first, lo)
    cmp     r1, r11
    bhs     3f
    mov     r0, r1
    cmp     r5, r11
    bhi     21f
    tst     r7, #PF_FULL
    movne   r0, r5
21: subs    r2, r11, r0
    blhi    5f
3:  pop     {r0-r3, r5, r11, r12, lr}
    b       .Lgrown
4:  @ nothing drawn yet: the span
    tst     r7, #PF_FULL
    bne     3b
    mov     r0, r1
    sub     r2, r5, r1
    bl      5f
    b       3b
    @ r2 > 0 pixels from r0 on; r5 and r11 stay
5:  push    {r4, r5, r11, lr}
    add     r5, r8, r0, lsl #2      @ the depth words
    mov     r4, r2
    ldr     r1, [r12, #4]
    mov     r0, r5
    bl      r3df_fill_words_arm
    ldr     r1, [r12, #8]
    add     r0, r5, #1024
    mov     r2, r4
    bl      r3df_fill_words_arm
    ldr     r3, [sp, #(48 + F_COB)]
    ldr     r0, [sp, #(48 + F_DCO)]
    ldr     r1, [r12]
    mla     r0, r6, r0, r3
    mov     r2, r4
    add     r0, r5, r0
    bl      r3df_fill_words_arm
    pop     {r4, r5, r11, pc}
    .balign 4
9:  .word   r3df_lz
#endif

    .section .note.GNU-stack,"",%progbits

@ A translucent polygon's span whose hidden edge pixels (without edge marking) are clipped: C makes three calls, the
@ hidden pixels' with onlyTrans, which draws them where they come out translucent, with blending on (r3df_draw_span).
@ Here the kernel draws the whole span at once, and the hidden pixels that did not come out translucent get back what
@ was there: up to 8 of them, else and for shadows the line is C's. (EXP-0118: 167 lines a frame on nsmb-map, 84 on
@ sm64ds, 2,300 cycles each)
@ in .Lspan's registers: r0 the span's end, r1 its first pixel, r9 x1, lr the end of what is on the screen, r3 the width
    .section W3_COLD,"ax",%progbits
    .balign 32
.Lclipped:
    ldr     r5, 87f
    tst     r7, #(PF_ST | PF_MASK)
    ldr     r5, [r5]
    bne     .Lw3out
    tst     r5, #0x800              @ R3DF_W3_NOCLIP
    bne     .Lw3out
    cmp     r1, lr
    movhi   r1, lr
    cmp     r0, r1
    movlo   r0, r1                  @ (both ends hidden, and all between)
    sub     r2, r1, r9
    sub     r5, lr, r0
    add     r0, r2, r5
    cmp     r0, #8
    bhi     .Lw3out
    str     r2, [sp, #F_X2]
    str     r5, [sp, #F_X3]
    ldr     r5, 88f
    mov     r1, r9
    mov     r0, lr
    str     r5, [sp, #F_KERN]
    b       .Lspan
87: .word   r3df_walk2
88: .word   r3df_w3_clip_arm

@ the kernel of such a line, called in r3df_w3_lines_arm's frame: r0 k, r4 c
    .type r3df_w3_clip_arm, %function
r3df_w3_clip_arm:
    ldr     r1, [sp, #F_X2]
    ldr     r2, [sp, #F_X3]
    ldr     r3, [r4, #W3_KERNP]
    str     r3, [sp, #F_KERN]       @ (the next line's)
    push    {r4-r11, lr}
    sub     sp, sp, #(8 * 16 + 4)   @ (sp a multiple of 8 at the call)
    ldr     r8, [r0, #K_DP]
    ldr     r9, [r0, #K_N]
    ldr     r10, [r0, #K_CO]
    ldr     r4, [r0, #K_FLAGS]
    sub     r9, r9, r2
    add     r9, r8, r9, lsl #2      @ the first one right of the span
    mov     r11, sp
    and     r4, r4, #0x10           @ R3DF_KF_BLEND
    mov     r4, r4, lsl #8          @ the attribute's translucent bit; without blending none stays
1:  subs    r1, r1, #1
    ldrpl   r5, [r8]
    ldrpl   r6, [r8, #1024]
    ldrpl   r7, [r8, r10]
    stmiapl r11!, {r5-r8}
    addpl   r8, r8, #4
    bpl     1b
2:  subs    r2, r2, #1
    ldrpl   r5, [r9]
    ldrpl   r6, [r9, #1024]
    ldrpl   r7, [r9, r10]
    movpl   r8, r9
    stmiapl r11!, {r5-r8}
    addpl   r9, r9, #4
    bpl     2b
    blx     r3
    b       4f
3:  ldmdb   r11!, {r5-r8}
    ldr     r0, [r8, #1024]
    tst     r0, r4
    streq   r5, [r8]
    streq   r6, [r8, #1024]
    streq   r7, [r8, r10]
4:  cmp     r11, sp
    bne     3b
    add     sp, sp, #(8 * 16 + 4)
    pop     {r4-r11, pc}
    .size r3df_w3_clip_arm, . - r3df_w3_clip_arm

#if !W3Z
@ A white span over drawn pixels whose first one is hidden by something nearer than the whole span: the run of such pixels
@ at its start is taken off. (EXP-0118: a hidden pixel costs the loop 28 cycles; of its 11,500 a frame on zeldaph this
@ takes 4,600, of 12,300 on nsmb-map 2,500: the others are nearer than their own pixel only, not than the span's nearest.)
@ r12 the smaller W, r11 dlsh; r0 pixels, r1 the first, r2 k0; r5 r6 r8 r11 r12 go
    .section W3_COLD,"ax",%progbits
    .balign 32
.Lwtrim:
    push    {r7, r9}
    mov     r12, r12, lsl r11       @ the span's nearest depth
    add     r11, r8, r1, lsl #2
    mov     r5, r0
1:  subs    r5, r5, #4
    blt     2f
    ldmia   r11!, {r6-r9}
    cmp     r6, r12
    cmple   r7, r12
    cmple   r8, r12
    cmple   r9, r12
    ble     1b
    sub     r11, r11, #16
2:  adds    r5, r5, #4
    beq     4f
3:  ldr     r6, [r11], #4
    cmp     r6, r12
    bgt     5f
    subs    r5, r5, #1
    bne     3b
4:  pop     {r7, r9}                @ all of it
    ldr     r6, [sp, #F_L]
    ldr     r8, [sp, #F_DPR]
    b       .Lw3next
5:  pop     {r7, r9}
    sub     r11, r0, r5
    ldr     r6, [sp, #F_L]
    ldr     r8, [sp, #F_DPR]
    cmp     r11, #3                 @ (a span that starts right of its side needs a factor: 45 cycles)
    blo     .Lwdrawn
    add     r1, r1, r11
    add     r2, r2, r11
    mov     r0, r5
    b       .Lwdrawn
#endif
    .section W3_COLD,"ax",%progbits
    @ (edge marking) such a span without its left edge pixels: r5 e0 <= 0, r8 e1, r11 the attribute
.Lwinside:
    cmp     r8, #0
    ble     .Lwalledge
    cmp     r8, r0
    movgt   r8, r0
    ldr     r12, [sp, #F_MS]
    sub     r0, r0, r8
    orr     r5, r11, #0x4000
    str     r11, [sp, #F_ATTR]
    add     r1, r12, r8, lsl #17
    add     r0, r12, r0, lsl #17    @ (none: negative)
    mvn     r8, #0
    str     r0, [sp, #F_NEXT]
    str     r5, [sp, #F_NEXT + 4]
    str     r8, [sp, #F_NEXT + 8]
    b       .Lwseg
