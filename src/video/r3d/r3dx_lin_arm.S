@ r3dx_lin_arm.S (EXP-0118): spans whose values step linearly (no perspective: one W along the span, or a polygon without
@ a texture), ARMv5TE, ARM state, aligned accesses only. Their depth test was C, 20 cycles a pixel, and the pass behind it
@ made S and T of every pixel with two multiplications although they only step (delve: 45,000 such pixels a frame).
@
@ r3df_p1_l_arm: the depth test alone, for the classes whose second pass stays (translucent, mirrored, clamped).
@ r3df_l_<mod|gour>_<8|16>: depth and texel in one loop, then the colours (r3df_p2b_*), as r3dx_spl_arm.S does it for
@ perspective spans. r3df_l_white_<8|16>: all in one loop.
@ r3df_l_few: 1 to 4 pixels of either, mirrored and clamped ones too, one by one without a list. Three of four linear spans
@ of NSMB are one pixel, and the passes' ways in and out cost 250 cycles for it. r3df_lf_<white|mod|gour>_<8|16>: the
@ mirrored and clamped classes' way there; longer spans go on to the C kernel.
@ r3df_l_tflat, r3df_l_tflatnd: a polygon of one translucent colour, blended: fades of the whole screen are drawn so (186
@ cycles a pixel in r3df_k_generic, 23 ms a frame). r3df_vc_lin_arm: the colours of a Gouraud one, for r3df_p2b_trans*.
@ r3df_flat_run_arm, r3df_gour_write_arm: the loops of the opaque polygons without a texture (r3dx_lin.c).
@ Each entry takes a depth of D >> 8 (dsh 8, dlsh 0) with R3DF_KF_NOEND (nobody reads the span's end state) and gives any
@ other span to the C kernel. tests/suites/r3df (lin_tests, opaque_tests) checks them against kern_body.

    .syntax unified
    .arm

    .equ K_S, 0
    .equ K_D, 16
    .equ K_DD, 20
    .equ K_RED, 24
    .equ K_N, 72
    .equ K_DP, 76
    .equ K_TEX8, 84
    .equ K_TEX16, 88
    .equ K_LUT, 96
    .equ K_MASKS, 100
    .equ K_MASKT, 104
    .equ K_SHT, 108
    .equ K_COLOR, 136
    .equ K_ATTR, 140
    .equ K_ATTRI, 144
    .equ K_E0, 148
    .equ K_E1, 152
    .equ K_POLYID, 156
    .equ K_FOGBIT, 160
    .equ K_DSH, 164
    .equ K_DLSH, 168
    .equ K_FBS, 112
    .equ K_FBT, 116
    .equ K_LOS, 120
    .equ K_LOT, 128
    .equ K_FLAGS, 172
    .equ K_ONLYTRANS, 176
    .equ K_CO, 188
    .equ K_OVER, 192
    .equ KF_GOUR, 0x4
    .equ KF_WHITE, 0x4000
    .equ KF_TEX16, 0x20000
    .equ KF_FLIP, 0x40000
    .equ KF_NOEND, 0x200000
    .equ FEW, 4
    .equ ONE, 1 << 17               @ one pixel in r1

    .section .palext,"ax",%progbits

@ k2item *r3df_p1_l_arm(r3df_kspan *k, k2item *out): the items {the pixel's number, its address, its depth} of the pixels in
@ front; k's D moves on by n pixels.
@ r0 number, r1 -, r2 address, r3 the old depth, r4 D, r5 dD, r6 out, r7 pixels left, r12 depth
    .global r3df_p1_l_arm
    .type r3df_p1_l_arm, %function
    .balign 32
r3df_p1_l_arm:
    push    {r4-r7, lr}
    ldr     r4, [r0, #K_D]
    ldr     r5, [r0, #K_DD]
    ldr     r7, [r0, #K_N]
    ldr     r2, [r0, #K_DP]
    mov     r6, r1
    mla     r3, r5, r7, r4
    rsb     r12, r7, #0
    and     r12, r12, #3            @ what the first round leaves out of its four
    add     r7, r7, r12
    str     r3, [r0, #K_D]
    mov     r0, #0
    rsb     r12, r12, r12, lsl #3   @ (7 instructions a pixel)
    add     pc, pc, r12, lsl #2
    nop
1:  .rept   4
    ldr     r3, [r2]
    mov     r12, r4, lsr #8
    add     r4, r4, r5
    cmp     r3, r12
    stmiagt r6!, {r0, r2, r12}
    add     r2, r2, #4
    add     r0, r0, #1
    .endr
    subs    r7, r7, #4
    bne     1b
    mov     r0, r6
    pop     {r4-r7, pc}
    .size r3df_p1_l_arm, . - r3df_p1_l_arm

@ to 90 unless the span is one of these loops' (r0 k; r1 - r3 and r12 change)
    .macro LINCHECK
    ldr     r12, [r0, #K_FLAGS]
    ldr     r1, [r0, #K_DSH]
    ldr     r2, [r0, #K_DLSH]
    ldr     r3, [r0, #K_ONLYTRANS]
    tst     r12, #KF_NOEND
    beq     90f
    eor     r1, r1, #8
    orr     r1, r1, r2
    ldr     r2, [r0, #K_N]
    orrs    r1, r1, r3
    bne     90f
    cmp     r2, #FEW
    bls     r3df_l_few
    .endm

@ k->over: the span lies over the clear plane (nothing drawn on its pixels yet). \name_over is the same kernel without the
@ depth test, for a span nearer than 0xFFFFFF at both ends (the depth is linear): the old depth is not read, a data-cache
@ miss every eight pixels. r2 n; r1, r3 and r12 change
    .macro LINOVER name
    ldr     r12, [r0, #K_OVER]
    cmp     r12, #0
    beq     1f
    ldr     r1, [r0, #K_D]
    ldr     r3, [r0, #K_DD]
    cmn     r1, #0x100
    bcs     1f
    mla     r1, r3, r2, r1
    sub     r1, r1, r3
    cmn     r1, #0x100
    bcc     \name\()_over
1:
    .endm

@ the loops' registers: r0 the depth word (post-incremented), r1 (pixels done less the run's) << 17 | maskS (<< 1 for
@ 16-bit indices), r2 D, r4 S << 5 (its 11 texel bits on top: S's low bits stay), r5 T << shT, r6 / r7 their steps, r8
@ maskT << shT (<< 1), r9 texels, r10 colour table, r3 / r12 / lr scratch; [sp] dD. (r11: the loop's own.)
    .macro LINSETUP w16
    ldr     r2, [r0, #K_D]
    ldr     r3, [r0, #K_DD]
    ldr     lr, [r0, #K_SHT]
    ldmia   r0, {r4-r7}             @ S T dS dT
    str     r3, [sp]
    ldr     r8, [r0, #K_MASKT]
    ldr     r1, [r0, #K_MASKS]
    .if \w16
    ldr     r9, [r0, #K_TEX16]
    mov     r8, r8, lsl #1
    mov     r1, r1, lsl #1
    .else
    ldr     r9, [r0, #K_TEX8]
    .endif
    ldr     r10, [r0, #K_LUT]
    mov     r8, r8, lsl lr
    mov     r5, r5, lsl lr
    mov     r7, r7, lsl lr
    mov     r4, r4, lsl #5
    mov     r6, r6, lsl #5
    .endm

@ a pixel's depth test and texel: r3 its depth, lr its colour from the table; to \hid behind the old one
    .macro LINPIXEL w16, hid, ov
    .if \ov
    ldr     lr, [sp]
    add     r0, r0, #4
    mov     r3, r2, lsr #8
    add     r2, r2, lr
    .else
    ldr     r12, [r0], #4
    ldr     lr, [sp]
    mov     r3, r2, lsr #8
    cmp     r12, r3
    add     r2, r2, lr
    ble     \hid
    .endif
    and     r12, r8, r5, lsr #(16 - \w16)
    and     lr, r1, r4, lsr #(21 - \w16)
    add     r12, r12, lr
    .if \w16
    ldrh    r12, [r9, r12]
    .else
    ldrb    r12, [r9, r12]
    .endif
    add     r4, r4, r6
    add     r5, r5, r7
    ldr     lr, [r10, r12, lsl #2]
    .endm

@ void r3df_l_<mod|gour>_<8|16>(r3df_kspan *k). The items {u, p, texel}: u counts the pixels from the span's end (-n ..
@ -1), and a Gouraud span's colours are moved to its end before (where they stay: k2_body leaves them there too)
    .macro LINCOLOUR name, w16, gour, p2b, fallback
    .global \name
    .type \name, %function
    .balign 32
\name:
    LINCHECK
    LINOVER \name
    LINCBODY \w16, \gour, \p2b, 0
90: b       \fallback
    .size \name, . - \name
    .section .palextz,"ax",%progbits
    .type \name\()_over, %function
    .balign 32
\name\()_over:
    LINCBODY \w16, \gour, \p2b, 1
    .size \name\()_over, . - \name\()_over
    .section .palext,"ax",%progbits
    .endm
    .macro LINCBODY w16, gour, p2b, ov
    push    {r4-r11, lr}
    sub     sp, sp, #12
    str     r0, [sp, #4]
    .if \gour
    ldr     r12, [r0, #K_N]
    add     r1, r0, #K_RED
    ldmia   r1, {r2-r7}             @ R G B dR dG dB
    mla     r2, r5, r12, r2
    mla     r3, r6, r12, r3
    mla     r4, r7, r12, r4
    stmia   r1, {r2-r4}
    .endif
    LINSETUP \w16
    ldr     r12, [r0, #K_N]
    ldr     r11, 91f
    ldr     r0, [r0, #K_DP]
    sub     r1, r1, r12, lsl #17
1:  LINPIXEL \w16, 3f, \ov
    sub     r12, r0, #4
    tst     lr, #0xFC0000
    beq     2f
    str     r3, [r0, #-4]
    mov     r3, r1, asr #17
    stmia   r11!, {r3, r12, lr}
2:  adds    r1, r1, #ONE
    bmi     1b
    .if !\ov
    b       4f
3:  add     r4, r4, r6
    add     r5, r5, r7
    adds    r1, r1, #ONE
    bmi     1b
    .endif
4:  ldr     r1, 91f
    ldr     r0, [sp, #4]
    ldr     r3, 92f
    subs    r2, r11, r1
    beq     9f
    ldr     r4, [r0, #K_ATTR]
    ldr     r5, [r0, #K_ATTRI]
    mov     r2, r2, lsr #2
    mul     r2, r3, r2              @ the items (12 bytes each)
    cmp     r4, r5
    bne     5f
    add     sp, sp, #12
    pop     {r4-r11, lr}
    b       \p2b
5:  mov     r4, r0
    mov     r5, r2
    bl      \p2b
    mov     r0, r4
    mov     r1, r5
    add     sp, sp, #12
    pop     {r4-r11, lr}
    b       r3df_edges_o
9:  add     sp, sp, #12
    pop     {r4-r11, pc}
    .balign 4
91: .word   r3df_k2list
92: .word   0xAAAAAAAB              @ 1 / 3
    .endm

    LINCOLOUR r3df_l_mod_8, 0, 0, r3df_p2b_mod_arm, r3df_k_mod_8l
    LINCOLOUR r3df_l_mod_16, 1, 0, r3df_p2b_mod_arm, r3df_k_mod_16l
    LINCOLOUR r3df_l_gour_8, 0, 1, r3df_p2b_gour_arm, r3df_k_gour_8l
    LINCOLOUR r3df_l_gour_16, 1, 1, r3df_p2b_gour_arm, r3df_k_gour_16l

@ void r3df_l_white_<8|16>(r3df_kspan *k). r11 the colour word from the post-incremented depth pointer; [sp, #4] the run's
@ attribute, then the runs to come: pixels << 17 (negative: none) and attribute, twice (edge pixels at both ends)
    .macro LINWHITE name, w16, fallback
    .global \name
    .type \name, %function
    .balign 32
\name:
    LINCHECK
    LINOVER \name
    LINWBODY \w16, 0
90: b       \fallback
    .size \name, . - \name
    .section .palextz,"ax",%progbits
    .type \name\()_over, %function
    .balign 32
\name\()_over:
    LINWBODY \w16, 1
    .size \name\()_over, . - \name\()_over
    .section .palext,"ax",%progbits
    .endm
    .macro LINWBODY w16, ov
    push    {r4-r11, lr}
    sub     sp, sp, #28
    LINSETUP \w16
    ldr     r12, [r0, #K_N]
    ldr     lr, [r0, #K_ATTRI]
    ldr     r3, [r0, #K_ATTR]
    mvn     r11, #0
    str     r11, [sp, #8]
    cmp     r3, lr
    bne     5f
6:  str     lr, [sp, #4]
    ldr     r11, [r0, #K_CO]
    ldr     r0, [r0, #K_DP]
    subs    r1, r1, r12, lsl #17
    sub     r11, r11, #4
    bpl     4f                      @ (no pixel before the first inner one)
1:  LINPIXEL \w16, 3f, \ov
    ldr     r12, [sp, #4]
    tst     lr, #0xFC0000
    beq     2f
    orr     lr, lr, #0x4000000
    str     r3, [r0, #-4]
    str     lr, [r0, r11]
    str     r12, [r0, #1020]
2:  adds    r1, r1, #ONE
    bmi     1b
4:  add     r12, sp, #8             @ the next run
    ldmia   r12, {r3, r12}
    cmp     r3, #0
    blt     9f
    str     r12, [sp, #4]
    ldr     r12, [sp, #16]
    ldr     lr, [sp, #20]
    str     r12, [sp, #8]
    str     lr, [sp, #12]
    mvn     r12, #0
    str     r12, [sp, #16]
    subs    r1, r1, r3
    bmi     1b
    b       4b
    .if !\ov
3:  add     r4, r4, r6
    add     r5, r5, r7
    adds    r1, r1, #ONE
    bmi     1b
    b       4b
    .endif
9:  add     sp, sp, #28
    pop     {r4-r11, pc}
5:  @ [0, e0) and [e1, n) have the edge attribute r3, [e0, e1) the inner one lr; both within 0 .. n
    str     r2, [sp, #24]
    ldr     r2, [r0, #K_E0]
    ldr     r11, [r0, #K_E1]
    cmp     r2, #0
    movlt   r2, #0
    cmp     r2, r12
    movgt   r2, r12
    cmp     r11, r2
    movlt   r11, r2
    cmp     r11, r12
    movgt   r11, r12
    sub     r12, r12, r11
    sub     r11, r11, r2
    mov     r12, r12, lsl #17
    mov     r11, r11, lsl #17
    str     r11, [sp, #8]
    str     lr, [sp, #12]
    str     r12, [sp, #16]
    str     r3, [sp, #20]
    mov     lr, r3
    mov     r12, r2
    ldr     r2, [sp, #24]
    b       6b
    .endm

    LINWHITE r3df_l_white_8, 0, r3df_k_white_8l
    LINWHITE r3df_l_white_16, 1, r3df_k_white_16l

    .macro LINFLIP name, fallback
    .global \name
    .type \name, %function
    .balign 32
\name:
    LINCHECK
90: b       \fallback
    .size \name, . - \name
    .endm

    .section .palextz,"ax",%progbits
    LINFLIP r3df_lf_white_8, r3df_k_white_8l_f
    LINFLIP r3df_lf_white_16, r3df_k_white_16l_f
    LINFLIP r3df_lf_mod_8, r3df_k_mod_8l_f
    LINFLIP r3df_lf_mod_16, r3df_k_mod_16l_f
    LINFLIP r3df_lf_gour_8, r3df_k_gour_8l_f
    LINFLIP r3df_lf_gour_16, r3df_k_gour_16l_f

@ r3df_l_few: r0 k, r12 its flags, from the entries above (which made the checks): a span of an opaque textured class,
@ kern_body's pixel for these flags. r1 the depth word, r2 D, r4 S, r5 T, r8 the pixel's depth, r11 its number; r3, r6,
@ r7, r9, r10, lr scratch
    .type r3df_l_few, %function
    .balign 32
r3df_l_few:
    push    {r4-r11, lr}
    ldmia   r0, {r4, r5}
    ldr     r1, [r0, #K_DP]
    ldr     r2, [r0, #K_D]
    mov     r11, #0
1:  ldr     r3, [r1]
    mov     r8, r2, lsr #8
    mov     r9, r4, asr #16         @ s
    cmp     r3, r8
    ble     8f
    mov     r10, r5, asr #16        @ t
    tst     r12, #KF_FLIP
    ldr     r3, [r0, #K_MASKS]
    ldr     lr, [r0, #K_MASKT]
    bne     5f
2:  and     r9, r9, r3
    ldr     r3, [r0, #K_SHT]
    and     r10, r10, lr
    ldr     lr, [r0, #K_LUT]
    add     r9, r9, r10, lsl r3
    tst     r12, #KF_TEX16
    ldreq   r3, [r0, #K_TEX8]
    ldrne   r3, [r0, #K_TEX16]
    addne   r9, r9, r9
    ldrbeq  r9, [r3, r9]
    ldrhne  r9, [r3, r9]
    ldr     r10, [r0, #K_COLOR]     @ (in the index's delay)
    and     r3, r10, #0x3F
    ldr     r9, [lr, r9, lsl #2]
    mov     r6, r10, lsr #6
    tst     r9, #0xFC0000
    beq     8f
    tst     r12, #KF_WHITE
    bne     7f
    tst     r12, #KF_GOUR
    and     r6, r6, #0x3F
    mov     r7, r10, lsr #12
    and     r7, r7, #0x3F           @ red r3, green r6, blue r7
    beq     4f
    add     lr, r0, #K_RED
    ldmia   lr!, {r3, r6, r7}
    cmp     r11, #0
    beq     31f
    ldr     r10, [lr]
    mla     r3, r10, r11, r3
    ldr     r10, [lr, #4]
    mla     r6, r10, r11, r6
    ldr     r10, [lr, #8]
    mla     r7, r10, r11, r7
31: mov     r3, r3, asr #15
    mov     r6, r6, asr #15
    mov     r7, r7, asr #15
4:  and     r10, r9, #0x3F          @ (t c + t + c) >> 6 per channel, each at its place
    mla     lr, r3, r10, r10
    and     r10, r9, #0xFC0
    add     lr, lr, r3
    mla     r3, r6, r10, r10
    and     r10, r9, #0x3F000
    add     r3, r3, r6, lsl #6
    mla     r9, r7, r10, r10
    and     r3, r3, #0x3F000
    add     r9, r9, r7, lsl #12
    orr     r3, r3, lr
    and     r9, r9, #0xFC0000
    orr     r9, r9, r3
    mov     r9, r9, lsr #6
    orr     r9, r9, #0xFC0000
7:  ldr     r3, [r0, #K_CO]
    ldr     r10, [r0, #K_ATTRI]
    ldr     lr, [r0, #K_ATTR]
    orr     r9, r9, #0x4000000
    str     r8, [r1]
    cmp     lr, r10
    str     r9, [r1, r3]
    bne     6f
61: str     r10, [r1, #1024]
8:  ldr     r3, [r0, #K_N]
    add     r11, r11, #1
    ldr     r6, [r0, #K_DD]
    cmp     r11, r3
    popge   {r4-r11, pc}
    add     lr, r0, #8
    ldmia   lr, {r7, r9}            @ dS dT
    add     r2, r2, r6
    add     r1, r1, #4
    add     r4, r4, r7
    add     r5, r5, r9
    b       1b
6:  ldr     r3, [r0, #K_E0]         @ edge pixels: the ones outside [e0, e1)
    ldr     r9, [r0, #K_E1]
    cmp     r11, r3
    movlt   r10, lr
    cmp     r11, r9
    movge   r10, lr
    b       61b
5:  ldr     r6, [r0, #K_FBS]        @ mirrored: past an odd edge
    ldr     r7, [r0, #K_FBT]
    tst     r9, r6
    mvnne   r9, r9
    tst     r10, r7
    mvnne   r10, r10
    ldr     r6, [r0, #K_LOS]        @ clamped: 0 (else INT32_MIN)
    ldr     r7, [r0, #K_LOT]
    cmp     r6, #0
    bne     51f
    cmp     r9, #0
    movlt   r9, #0
    cmp     r9, r3
    movgt   r9, r3
51: cmp     r7, #0
    bne     2b
    cmp     r10, #0
    movlt   r10, #0
    cmp     r10, lr
    movgt   r10, lr
    b       2b
    .size r3df_l_few, . - r3df_l_few

@ void r3df_l_tflat[nd](r3df_kspan *k): no texture, one colour, alpha 1 .. 62, blending on (DISP3DCNT bit 3). A pixel that
@ is translucent with the same polygon ID stays; else blended (over an empty one: the colour as it is), its attribute
@ (a & (0x403F | fog)) | 0x1000 | id << 6; nd: the depth written too. The blend is r3df_p2b_trans_arm's: a channel is
@ floor(N / 63), N = old (63 - a) + new a. The new colour's half of N is made once, with the 1 of
@ floor(N / 63) = (M + (M >> 6)) >> 6, M = N + 1 (N <= 3969).
@ r0 the depth word (post-incremented), r1 pixels left, r2 D (a step behind), r3 dD, r4 0x3F03F, r5 63 - a, r6 / r7 red and
@ blue's / green's constant, r8 the colour word from r0, r9 attributes, r10 - r12 / lr scratch;
@ [sp] 0x403F | fog, 0x1000 | id << 6, a << 18, the colour's word
    .macro LINTFLAT name, nd
    .global \name
    .type \name, %function
    .balign 32
\name:
    ldr     r12, [r0, #K_FLAGS]
    ldr     r1, [r0, #K_DSH]
    ldr     r2, [r0, #K_DLSH]
    tst     r12, #KF_NOEND
    beq     90f
    eor     r1, r1, #8
    orrs    r1, r1, r2
    bne     90f
    push    {r4-r11, lr}
    sub     sp, sp, #20
    ldr     r9, [r0, #K_COLOR]
    ldr     r10, [r0, #K_FOGBIT]
    ldr     r11, [r0, #K_POLYID]
    orr     r10, r10, #0x4000
    orr     r10, r10, #0x3F
    mov     r11, r11, lsl #6
    orr     r11, r11, #0x1000
    and     r12, r9, #0xFC0000
    orr     lr, r9, #0x4000000
    stmia   sp, {r10-r12, lr}
    mov     r12, r12, lsr #18       @ a
    mov     r4, #0x3F
    orr     r4, r4, #0x3F000
    and     r6, r9, r4
    and     r7, r9, #0xFC0
    mov     r10, #0x40
    add     r11, r10, #0xFC0
    add     r11, r11, #1            @ 0x1001
    mla     r6, r12, r6, r11
    mla     r7, r12, r7, r10
    rsb     r5, r12, #63
    ldr     r2, [r0, #K_D]
    ldr     r3, [r0, #K_DD]
    ldr     r1, [r0, #K_N]
    ldr     r8, [r0, #K_CO]
    ldr     r0, [r0, #K_DP]
    sub     r2, r2, r3
    sub     r8, r8, #4
1:  ldr     r12, [r0], #4
    add     r2, r2, r3
    cmp     r12, r2, lsr #8
    ble     8f
    ldr     r9, [r0, #1020]
    ldr     lr, [r0, r8]
    tst     r9, #0x1000
    bne     6f
2:  ands    r12, lr, #0xFC0000
    and     r10, r4, lr
    beq     5f
    mla     r10, r5, r10, r6
    and     r11, lr, #0xFC0
    mla     r11, r5, r11, r7
    ldr     lr, [sp, #8]
    cmp     r12, lr
    movlo   r12, lr                 @ alpha: the larger
    and     lr, r4, r10, lsr #6
    add     r10, r10, lr
    and     lr, r11, #0x3F000
    add     r11, r11, lr, lsr #6
    and     r10, r4, r10, lsr #6
    and     r11, r11, #0x3F000
    orr     r10, r10, r11, lsr #6
    orr     r10, r10, r12
    orr     r10, r10, #0x4000000
3:  ldmia   sp, {r11, r12}
    str     r10, [r0, r8]
    .if \nd
    mov     r10, r2, lsr #8
    str     r10, [r0, #-4]
    .endif
    and     r9, r9, r11
    orr     r9, r9, r12
    str     r9, [r0, #1020]
8:  subs    r1, r1, #1
    bne     1b
    add     sp, sp, #20
    pop     {r4-r11, pc}
5:  ldr     r10, [sp, #12]
    b       3b
6:  ldr     r12, [sp, #4]
    eor     r12, r12, r9
    tst     r12, #0xFC0
    bne     2b
    b       8b
90: b       r3df_k_generic
    .size \name, . - \name
    .endm

    LINTFLAT r3df_l_tflat, 0
    LINTFLAT r3df_l_tflatnd, 1

@ void r3df_flat_run_arm(int32_t *dp, uint32_t D, uint32_t dD, const struct r3df_flatrun *f): f->n pixels of one opaque colour,
@ depth D >> 8 stepped by dD: f the pixels, the colour's word and its distance from the depth's, the attribute word. n > 0
    .global r3df_flat_run_arm
    .type r3df_flat_run_arm, %function
    .balign 32
r3df_flat_run_arm:
    push    {r4-r7, lr}
    ldmia   r3, {r4-r7}             @ n, colour, co, attribute
    sub     r6, r6, #4
1:  ldr     r12, [r0], #4
    mov     lr, r1, lsr #8
    add     r1, r1, r2
    cmp     r12, lr
    strgt   lr, [r0, #-4]
    strgt   r5, [r0, r6]
    strgt   r7, [r0, #1020]
    subs    r4, r4, #1
    bne     1b
    pop     {r4-r7, pc}
    .size r3df_flat_run_arm, . - r3df_flat_run_arm

@ void r3df_gour_write_arm(const r3df_kspan *k, k2item *it, int count): the items of an opaque Gouraud polygon without a
@ texture drawn: their colours made (r3df_vc_lin_arm's), then depth, colour and inner attribute written. count > 0
@ r0 item, r1 end, r2 / r3 / r4 R G B, r5 / r6 / r7 their steps, r8 attribute, r9 co, r10 - r12 / lr scratch
    .global r3df_gour_write_arm
    .type r3df_gour_write_arm, %function
    .balign 32
r3df_gour_write_arm:
    push    {r4-r11, lr}
    add     r12, r1, r2, lsl #3
    add     lr, r12, r2, lsl #2
    ldr     r8, [r0, #K_ATTRI]
    ldr     r9, [r0, #K_CO]
    add     r12, r0, #K_RED
    mov     r0, r1
    mov     r1, lr
    ldmia   r12, {r2-r7}
1:  ldr     r11, [r0], #12
    mla     r10, r5, r11, r2
    mla     r12, r6, r11, r3
    mla     lr, r7, r11, r4
    mov     r10, r10, asr #15
    mov     r12, r12, asr #15
    orr     r10, r10, r12, lsl #6
    mov     lr, lr, asr #15
    orr     r10, r10, lr, lsl #12
    ldmdb   r0, {r11, r12}          @ the pixel, its depth
    orr     r10, r10, #0x4000000
    orr     r10, r10, #0xFC0000
    str     r12, [r11]
    str     r10, [r11, r9]
    str     r8, [r11, #1024]
    cmp     r0, r1
    blo     1b
    pop     {r4-r11, pc}
    .size r3df_gour_write_arm, . - r3df_gour_write_arm

@ void r3df_vc_lin_arm(const r3df_kspan *k, k2item *it, int count): the first word u of every item replaced by the colour
@ (C + dC u) >> 15 per channel with the polygon's alpha (kern_body's vc). count > 0
@ r0 item, r1 end, r2 / r3 / r4 R G B, r5 / r6 / r7 their steps, r8 alpha, r9 - r12 scratch
    .global r3df_vc_lin_arm
    .type r3df_vc_lin_arm, %function
    .balign 32
r3df_vc_lin_arm:
    push    {r4-r10, lr}
    ldr     r8, [r0, #K_COLOR]
    add     r12, r1, r2, lsl #3
    add     lr, r12, r2, lsl #2
    add     r12, r0, #K_RED
    mov     r0, r1
    mov     r1, lr
    ldmia   r12, {r2-r7}
    and     r8, r8, #0xFC0000
1:  ldr     r9, [r0]
    mla     r10, r5, r9, r2
    mla     r12, r6, r9, r3
    mla     lr, r7, r9, r4
    mov     r10, r10, asr #15
    mov     r12, r12, asr #15
    orr     r10, r10, r12, lsl #6
    mov     lr, lr, asr #15
    orr     r10, r10, lr, lsl #12
    orr     r10, r10, r8
    str     r10, [r0], #12
    cmp     r0, r1
    blo     1b
    pop     {r4-r10, pc}
    .size r3df_vc_lin_arm, . - r3df_vc_lin_arm

    .section .note.GNU-stack,"",%progbits
