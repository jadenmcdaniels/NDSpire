@ NDSpire 3D renderer: a flat-on polygon's lines (EXP-0118). ARMv5TE, ARM state, arm926ej-s.
@
@ int r3df_small_lines_arm(const r3df_poly *P, int la, int lb, uint32_t features, r3df_kspan *k, r3df_kernel_fn kernL,
@                          uint32_t flagsL)
@
@ r3df_small_poly's lines (r3df_raster.c small_run: the same bounds, clipping, values and kernel calls) for a Z-buffered
@ polygon whose vertices all have one W, a multiple of 256 after the W-shift: every side and every span is linear, and
@ what small_run asks a line at a time is known at the start. NSMB's screens are drawn so, 1.5 lines a polygon and most
@ lines one pixel. Returns 1, or 0 with nothing written: another polygon (r3dx_small.c gives it to small_run).
@
@ The bounds. With k = line - a.y, a Y-major side's ilin / ilinrev of x << 6, >> 6, is a.x + floor(|dx| k / dy), or
@ a.x - 1 - floor(..) towards the left. An X-major side's 2x at j lines from its left end is floor(2 |dx| j / dy),
@ rounded up to x. (No line is at or below b.y but a horizontal polygon's one, whose sides are horizontal.)
@ The divisions. rcp32[d] = floor((2^32 - 1) / d); floor(n (rcp32[d] + 1) / 2^32) is floor(n / d) for n d < 2^32: the
@ positions, S, T and colours along a side (|S| < 2^16, d <= 256) and the colours' steps. The others (Z; S and T
@ across a span) use rcp32[d] itself and one correction, exact for every n < 2^32. d = 1 has rcp32 + 1 = 0: it only
@ meets n = 0 there, a one-line X-major side is made as a horizontal one, and a span of one pixel has no steps
@ (they are written as 0: no kernel reads them).
@ AAPCS: 36 bytes pushed and SF_SIZE: sp stays a multiple of 8 at the kernel calls.
    .syntax unified
    .arm
    .arch armv5te

    .equ SF_VT, 0                   @ the vertices in polygon order (R3D_CORNERS pointers: issue #93)
    .equ SF_WALK, 256                @ offsets into SF_VT: forward from and to, backward from and to
    .equ SF_SIZE4, 272               @ 4 * the number of vertices
    .equ SF_FL, 276                  @ SMF_*
    .equ SF_L, 280                   @ the left side: p0, p1, SMS_*
    .equ SF_R, 292                   @ the right side
    .equ SF_X, 304                   @ x1, x2 of the left side
    .equ SF_LV, 312                  @ values: z s t r g b on the left, then on the right
    .equ SF_RV, 336
    .equ SF_P, 360
    .equ SF_LB, 364
    .equ SF_W, 368                  @ the span: its width, first pixel (va), end (vb), x1
    .equ SF_VA, 372
    .equ SF_LR, 376                 @ (vb's word: a return address once vb is used)
    .equ SF_X1, 380
    .equ SF_SEG, 384                @ x1e, x4e, xend (a translucent span with hidden ends)
    .equ SF_BASE, 396               @ its values at x1: S T dS dT D dD R G B dR dG dB
    .equ SF_CROSS, 444
    .equ SF_ATTRI, 448
    .equ SF_SIZE, 452
    .equ SF_K, SF_SIZE + 36
    .equ SF_KERN, SF_K + 4
    .equ SF_FLAGS, SF_K + 8

    @ features (r3dx_small.c)
    .equ SMF_EDGE, 1                @ edge marking: hidden edges are drawn
    .equ SMF_TRANS, 2               @ translucent pixels possible
    .equ SMF_ALLTRANS, 4            @ every pixel translucent and blended: hidden edges are drawn
    .equ SMF_GOUR, 8
    .equ SMF_TEX, 16
    .equ SMF_CW, 32
    .equ SMF_FAR, 64                @ the clear plane is behind everything (r3df.h R3DF_CUT_FAR)
    .equ SMF_SOLID, 128             @ opaque without a hole: r3df_full is wanted, if it is nearer than the clear plane
    .equ SMF_NEAR, 256              @ (this file's) it is
    @ a side
    .equ SMS_HIDEL, 1
    .equ SMS_HIDER, 2
    .equ SMS_Y, 4                   @ values along Y (the offset of a vertex's y)
    .equ SMS_VERT, 8

    .equ VT_Z, 8
    .equ VT_W, 12
    .equ VT_S, 16
    .equ VT_T, 18
    .equ VT_COLOR, 20
    .equ PO_CTX, 8                  @ r3df_poly
    .equ PO_TOP, 14
    .equ PO_BOT, 16
    .equ PO_KFLAGS, 24
    .equ PO_KERN, 28
    .equ GP_VERTICES, 18            @ r3d_poly
    .equ GP_SIZE, 20
    .equ GP_WSHIFT, 21
    .equ GP_CROSSED, 23
    .equ GP_ID, 27
    .equ GP_FOG, 30
    .equ CTX_VERTS, 36
    .equ KS_D, 16
    .equ KS_R, 24
    .equ KS_N, 72                   @ n, dp, st
    .equ KS_ATTR, 140               @ attr, attrI, e0, e1
    .equ KS_FLAGS, 172              @ flags, onlyTrans
    .equ KS_CO, 188
    .equ KS_OVER, 192
    .equ KF_NOEND, 1 << 21
    .equ LINE_BYTES, 3104

    .section .palext, "ax", %progbits

    @ v0 = v0 + floor((v1 - v0) t / d) or v1 + floor((v0 - v1) u / d), t + u == d; \m = rcp32[d] + 1
    .macro LERP v0, v1, t, u, m, x, y
    subs    \x, \v1, \v0
    mulge   \y, \x, \t
    rsblt   \x, \x, #0
    mullt   \y, \x, \u
    movlt   \v0, \v1
    umull   \x, \y, \m, \y
    add     \v0, \v0, \y
    .endm

    .balign 32
    .global r3df_small_lines_arm
    .type r3df_small_lines_arm, %function
r3df_small_lines_arm:
    push    {r4-r11, lr}
    sub     sp, sp, #SF_SIZE
    ldr     ip, [r0]
    mov     r11, r1                 @ the line
    str     r2, [sp, #SF_LB]
    ldr     r1, [r0, #PO_CTX]
    ldrh    r2, [ip, #GP_VERTICES]
    str     r3, [sp, #SF_FL]
    ldr     r1, [r1, #CTX_VERTS]
    str     r0, [sp, #SF_P]
    add     r2, r2, r2, lsl #1
    ldrsb   r3, [ip, #GP_WSHIFT]
    add     r4, r1, r2, lsl #3
    ldr     r10, [r4, #VT_W]
    ldrb    r5, [ip, #GP_SIZE]
    cmp     r3, #0
    movge   r0, r10, lsr r3
    rsblt   r3, r3, #0
    movlt   r0, r10, lsl r3
    tst     r0, #255
    bne     .Lsm_no
    ldrb    r0, [ip, #GP_ID]
    ldrb    r1, [ip, #GP_FOG]
    ldrb    lr, [ip, #GP_CROSSED]
    mov     r6, sp
    orr     r0, r0, r1, lsl #13
    str     r0, [sp, #SF_ATTRI]
    mov     r7, #1024               @ the smallest y, r8 its first vertex, r9 the largest
    mov     r9, #0
1:  ldmia   r4, {r0-r3}
    str     r4, [r6], #4
    add     r4, r4, #24
    cmp     r0, #256
    cmpls   r1, #192
    bhi     .Lsm_no
    cmp     r3, r10
    bne     .Lsm_no
    cmp     r1, r7
    movlt   r7, r1
    movlt   r8, r6
    cmp     r1, r9
    movgt   r9, r1
    subs    r5, r5, #1
    bne     1b
    sub     r3, r6, sp              @ 4 * size
    sub     r4, r8, sp
    sub     r4, r4, #4              @ the first vertex
    cmp     lr, #0
    cmpne   r3, #12
    bhi     .Lsm_crossed
.Lsm_walk0:
    str     r3, [sp, #SF_SIZE4]
    mov     r6, r4
    add     r5, r4, #4
    cmp     r5, r3
    moveq   r5, #0
    subs    r7, r4, #4
    sublt   r7, r3, #4
    ldr     r10, .Lsm_rcp
    ldr     r0, [r8, #-4]
    mov     r8, r3
    ldr     r0, [r0, #4]
    cmp     r0, r9
    bne     1f
    @ a horizontal polygon: one line, the walk as it started
    ldr     r1, [sp, r5]
    ldr     r3, [sp, r7]
    b       .Lsm_sides

.Lsm_line:
    add     ip, sp, #SF_WALK
    ldmia   ip, {r4-r8}
1:  ldr     r1, [sp, r5]
    ldr     r2, [r1, #4]
    cmp     r2, r11
    bgt     2f
    mov     r4, r5
    add     r5, r5, #4
    cmp     r5, r8
    moveq   r5, #0
    b       1b
2:  ldr     r3, [sp, r7]
    ldr     r2, [r3, #4]
    cmp     r2, r11
    bgt     3f
    mov     r6, r7
    subs    r7, r7, #4
    sublt   r7, r8, #4
    b       2b
3:  add     ip, sp, #SF_WALK
    stmia   ip, {r4-r7}
.Lsm_sides:
    ldr     ip, [sp, #SF_FL]
    ldr     r0, [sp, r4]
    ldr     r2, [sp, r6]
    tst     ip, #SMF_CW
    add     ip, sp, #SF_R
    stmiaeq ip, {r2, r3}
    stmiane ip, {r0, r1}
    movne   r0, r2
    movne   r1, r3
    bl      .Lsm_side
    add     ip, sp, #SF_L
    stmia   ip, {r0, r1, r9}
    str     r2, [sp, #SF_X]
    str     r3, [sp, #(SF_X + 4)]
    ldr     r0, [sp, #SF_R]
    ldr     r1, [sp, #(SF_R + 4)]
    bl      .Lsm_side
    tst     r9, #SMS_VERT
    add     ip, sp, #SF_R
    stmia   ip, {r0, r1, r9}
    mov     r6, r2
    mov     r7, r3
    beq     1f
    @ a vertical right side: one to the left, but for a vertical line's two sides
    ldr     r0, [sp, #SF_L]
    ldr     r1, [sp, #(SF_L + 4)]
    ldr     r0, [r0]
    ldr     r1, [r1]
    cmp     r0, r1
    cmpeq   r0, r2
    beq     1f
    cmp     r2, #0
    subne   r6, r2, #1
    mov     r7, r6
1:  ldr     r4, [sp, #SF_X]
    ldr     r5, [sp, #(SF_X + 4)]
    cmp     r7, r6
    subhi   r7, r7, #1
    cmp     r5, r4
    subhi   r5, r5, #1
    cmp     r5, r6
    movhi   r5, r6
    cmp     r4, r5
    movhi   r5, r4
    cmp     r5, r6
    movhi   r6, r5
    cmp     r6, r7
    movhi   r6, r7
    ldr     r8, [sp, #SF_FL]
    mov     r9, #0
    cmp     r4, r7
    bhi     .Lsm_cross
.Lsm_bounds:                        @ r4 to r7: x1 to x4 (inclusive), r9: the sides changed places
    ldr     r0, .Lsm_stclear
    mov     r1, #0
    strb    r1, [r0, r11]
    add     ip, r7, #1
    cmp     r4, ip
    bhs     .Lsm_next
    cmp     r4, #256
    bhs     .Lsm_next
    str     r9, [sp, #SF_CROSS]
    sub     r1, ip, r4              @ the width
    mov     r2, r4                  @ the first pixel and the end
    cmp     ip, #256
    movlo   r3, ip
    movhs   r3, #256
    tst     r8, #SMF_EDGE
    bne     .Lsm_clipped
    ldr     r0, [sp, #(SF_L + 8)]
    ldr     lr, [sp, #(SF_R + 8)]
    and     r0, r0, #SMS_HIDEL
    and     lr, lr, #SMS_HIDER
    orrs    r0, r0, lr
    beq     .Lsm_clipped
    @ hidden ends: x1e in lr, x4e in ip
    tst     r0, #SMS_HIDEL
    addne   lr, r5, #1
    moveq   lr, r4
    tst     r0, #SMS_HIDER
    movne   ip, r6
    cmp     r0, #(SMS_HIDEL | SMS_HIDER)
    beq     1f
    cmp     ip, lr
    addls   ip, lr, #1
1:  tst     r8, #SMF_TRANS
    bne     .Lsm_transclip
    cmp     lr, r2
    movgt   r2, lr
    cmp     ip, r3
    movlt   r3, ip
    cmp     r3, r2
    ble     .Lsm_next
.Lsm_clipped:
    add     ip, sp, #SF_W
    stmia   ip, {r1-r4}
    @ the line's drawn range
    ldr     r0, .Lsm_lnr
    sub     ip, r3, #1
    add     r0, r0, r11, lsl #2
    ldrb    r9, [r0, #2]
    ldrb    lr, [r0, #3]
    sub     r8, r3, r2
    cmp     r8, #4                  @ (r3dx_lin_arm.S r3df_l_few asks for nothing)
    bhi     .Lsm_over
.Lsm_over1:
    cmp     r2, r9
    strblo  r2, [r0, #2]
    cmp     ip, lr
    strbhi  ip, [r0, #3]
    @ the edges: all of a first or last line; otherwise pixels up to x2 and from x3
    ldr     r0, [sp, #SF_P]
    ldr     lr, [sp, #SF_ATTRI]
    sub     r3, r3, r2              @ n
    ldrsh   r9, [r0, #PO_TOP]
    ldrsh   r8, [r0, #PO_BOT]
    orr     ip, lr, #0x4000         @ attr, attrI, e0, e1
    mov     r0, #0
    cmp     r9, r11
    sub     r8, r8, #1
    cmpne   r8, r11
    mov     r9, r3
    mov     r8, ip
    beq     2f
    add     r5, r5, #1
    cmp     r6, r5
    ble     2f
    mov     r8, lr
    sub     r5, r5, r2
    sub     r6, r6, r2
    cmp     r5, #0
    cmple   r3, r6
    movle   ip, lr
    movgt   r0, r5
    movgt   r9, r6
2:  ldr     r5, [sp, #SF_K]
    str     ip, [r5, #KS_ATTR]
    str     r8, [r5, #(KS_ATTR + 4)]
    str     r0, [r5, #(KS_ATTR + 8)]
    str     r9, [r5, #(KS_ATTR + 12)]
    @ where the pixels go
    ldr     ip, .Lsm_ring
    add     r0, r11, r11, lsl #1    @ RINGL
    ldr     ip, [ip]
    and     r0, r0, #63
    mov     r6, #LINE_BYTES & 0xFF
    orr     r6, r6, #LINE_BYTES & 0xFF00
    mla     r6, r0, r6, ip
    and     r0, r11, #63
    ldr     r8, .Lsm_st
    ldr     r9, .Lsm_coline
    add     r8, r8, r0, lsl #8
    ldr     r9, [r9, r11, lsl #2]
    add     r6, r6, r2, lsl #2
    add     r8, r8, r2
    add     r6, r6, #1024
    str     r3, [r5, #KS_N]
    str     r6, [r5, #(KS_N + 4)]
    str     r8, [r5, #(KS_N + 8)]
    str     r9, [r5, #KS_CO]
    mov     r0, #0
    str     r0, [r5, #(KS_FLAGS + 4)]
    cmp     r3, #4                  @ (.Lsm_over ran only for n > 4; r3df_l_oflat reads k->over at any width)
    strle   r0, [r5, #KS_OVER]
    bl      .Lsm_values
    @ the kernel (a line whose sides crossed: the polygon's own, as r3df_draw_span)
    ldr     r3, [sp, #SF_CROSS]
    ldr     r0, [sp, #SF_K]
    ldr     r2, [sp, #SF_FLAGS]
    cmp     r3, #0
    ldr     r3, [sp, #SF_KERN]
    bne     3f
    str     r2, [r0, #KS_FLAGS]
    blx     r3
.Lsm_next:
    ldr     r0, [sp, #SF_LB]
    add     r11, r11, #1
    cmp     r11, r0
    blt     .Lsm_line
    mov     r0, #1
.Lsm_ret:
    add     sp, sp, #SF_SIZE
    pop     {r4-r11, pc}
.Lsm_no:
    mov     r0, #0
    b       .Lsm_ret
3:  ldr     r1, [sp, #SF_P]
    ldr     r2, [r1, #PO_KFLAGS]
    ldr     r3, [r1, #PO_KERN]
    orr     r2, r2, #KF_NOEND
    str     r2, [r0, #KS_FLAGS]
    blx     r3
    b       .Lsm_next

.Lsm_crossed:                       @ vertices 2 and 3 change places
    ldr     r0, [sp, #8]
    ldr     r1, [sp, #12]
    str     r0, [sp, #12]
    str     r1, [sp, #8]
    ldr     r0, [r0, #4]
    ldr     r1, [r1, #4]
    cmp     r0, r1
    beq     .Lsm_walk0
    cmp     r4, #8
    cmpne   r4, #12
    eoreq   r4, r4, #4
    addeq   r8, sp, r4
    addeq   r8, r8, #4
    b       .Lsm_walk0

.Lsm_cross:                         @ the sides change places
    add     ip, sp, #SF_L
    ldmia   ip, {r0-r3, r9, lr}     @ (the left's p0 p1 and SMS_*, then the right's)
    stmia   ip!, {r3, r9, lr}
    stmia   ip, {r0-r2}
    mov     r0, r4
    mov     r4, r6
    mov     r6, r0
    mov     r0, r5
    mov     r5, r7
    mov     r7, r0
    mov     r9, #1
    b       .Lsm_bounds

    @ a side on line r11: a in r0, b in r1 (a.y <= the line < b.y, or a.y == b.y); r10 = rcp32
    @ out: r0, r1 = p0, p1; r2, r3 = its first and last x; r9 = SMS_*
.Lsm_side:
    ldmia   r0, {r2, r3}
    ldmia   r1, {r4, r5}
    subs    r5, r5, r3              @ dy
    beq     .Lsm_hor
    subs    r4, r4, r2              @ dx
    rsbmi   r6, r4, #0
    movpl   r6, r4
    sub     r3, r11, r3             @ k
    cmp     r6, r5
    bhi     .Lsm_xmajor
    ldr     r8, [r10, r5, lsl #2]
    mul     r7, r6, r3
    add     r8, r8, #1
    umull   r9, r7, r8, r7
    mov     r9, #SMS_Y
    cmp     r4, #0
    orrne   r9, r9, #SMS_HIDER
    orreq   r9, r9, #SMS_VERT
    addge   r2, r2, r7
    mvnlt   r7, r7
    addlt   r2, r2, r7
    mov     r3, r2
    bx      lr
.Lsm_xmajor:
    cmp     r4, #0
    mov     r9, #SMS_HIDEL
    bge     1f
    mov     r9, #SMS_HIDER
    mov     r7, r0                  @ p0: the lower x
    mov     r0, r1
    mov     r1, r7
    add     r2, r2, r4
    sub     r3, r5, r3
    sub     r3, r3, #1
1:  cmp     r5, #1
    beq     2f
    ldr     r8, [r10, r5, lsl #2]
    mov     r6, r6, lsl #1
    mul     r7, r6, r3
    add     r8, r8, #1
    add     r3, r7, r6
    umull   r4, r7, r8, r7
    umull   r4, r3, r8, r3
    add     r7, r7, #1
    add     r3, r3, #1
    add     r3, r2, r3, lsr #1
    add     r2, r2, r7, lsr #1
    bx      lr
2:  add     r3, r2, r6
    bx      lr
.Lsm_hor:
    subs    r4, r4, r2
    mov     r9, #0
    moveq   r9, #SMS_Y
    add     r3, r2, r4
    bxge    lr
    mov     r7, r0
    mov     r0, r1
    mov     r1, r7
    mov     r7, r2
    mov     r2, r3
    mov     r3, r7
    bx      lr

    @ the span's values at its first pixel and their steps into *k
.Lsm_values:
    str     lr, [sp, #SF_LR]
    add     ip, sp, #SF_L
    ldmia   ip, {r0-r2}
    ldr     r3, [sp, #SF_X1]
    add     ip, sp, #SF_LV
    bl      .Lsm_ends
    ldr     r1, [sp, #SF_W]
    ldr     r0, [sp, #SF_X1]
    cmp     r1, #1
    bne     .Lsm_wide
    @ one pixel
    ldr     r5, [sp, #SF_K]
    add     ip, sp, #SF_LV
    ldmia   ip, {r0-r2}
    ldr     lr, [sp, #SF_FL]
    mov     r8, #0
    mov     r9, #0
    mov     r3, r0, lsl #8          @ D, dD
    mov     r4, #0
    mov     r6, r1, lsl #12
    mov     r7, r2, lsl #12
    str     r3, [r5, #KS_D]
    str     r4, [r5, #(KS_D + 4)]
    stmia   r5, {r6-r9}
    tst     lr, #SMF_GOUR
    ldreq   pc, [sp, #SF_LR]
    add     ip, sp, #(SF_LV + 12)
    ldmia   ip, {r0-r2}
    add     r5, r5, #KS_R
    mov     r0, r0, lsl #12
    mov     r1, r1, lsl #12
    mov     r2, r2, lsl #12
    mov     r3, #0
    stmia   r5, {r0-r4, r9}
    ldr     pc, [sp, #SF_LR]

.Lsm_wide:
    add     r3, r0, r1              @ x4
    add     ip, sp, #SF_R
    sub     r3, r3, #1
    ldmia   ip, {r0-r2}
    add     ip, sp, #SF_RV
    bl      .Lsm_ends
    ldr     r7, [sp, #SF_W]
    ldr     r8, [sp, #SF_VA]
    ldr     r0, [sp, #SF_X1]
    ldr     r5, [sp, #SF_K]
    ldr     r6, [r10, r7, lsl #2]   @ r7 the width, r6 its reciprocal
    sub     r8, r8, r0              @ pixels from x1
    @ (value on the left and right in r0, r1) << \p: the value at the first pixel and the step, away from the
    @ smaller value's side (ceil_step, by the sign of the 32-bit difference: depths wrap in front of the near plane)
    .macro ACROSS p
    subs    r1, r1, r0
    mov     r0, r0, lsl #\p
    beq     9f
    rsbmi   r2, r1, #0
    addpl   r3, r7, r1, lsl #\p
    movmi   r3, r2, lsl #\p
    subpl   r3, r3, #1
    umull   r2, r4, r6, r3
    mul     r2, r7, r4
    sub     r3, r3, r2
    cmp     r3, r7
    addhs   r4, r4, #1
    cmp     r1, #0
    rsblt   r1, r4, #0
    movge   r1, r4
    mla     r0, r1, r8, r0
9:
    .endm
    ldr     r0, [sp, #SF_LV]
    ldr     r1, [sp, #SF_RV]
    ACROSS  8
    str     r0, [r5, #KS_D]
    str     r1, [r5, #(KS_D + 4)]
    ldr     lr, [sp, #SF_FL]
    tst     lr, #SMF_TEX
    moveq   r0, #0
    moveq   r1, #0
    streq   r0, [r5]
    streq   r1, [r5, #8]
    streq   r0, [r5, #4]
    streq   r1, [r5, #12]
    beq     1f
    ldr     r0, [sp, #(SF_LV + 4)]
    ldr     r1, [sp, #(SF_RV + 4)]
    ACROSS  12
    str     r0, [r5]
    str     r1, [r5, #8]
    ldr     r0, [sp, #(SF_LV + 8)]
    ldr     r1, [sp, #(SF_RV + 8)]
    ACROSS  12
    str     r0, [r5, #4]
    str     r1, [r5, #12]
1:  tst     lr, #SMF_GOUR
    ldreq   pc, [sp, #SF_LR]
    @ the colours: no correction
    add     r6, r6, #1
    sub     r9, r7, #1
    add     ip, sp, #(SF_LV + 12)
    add     r5, r5, #KS_R
    mov     lr, #3
2:  ldr     r1, [ip, #(SF_RV - SF_LV)]
    ldr     r0, [ip], #4
    subs    r1, r1, r0
    mov     r0, r0, lsl #12
    beq     3f
    addgt   r3, r9, r1, lsl #12
    rsblt   r3, r1, #0
    movlt   r3, r3, lsl #12
    umull   r2, r4, r6, r3
    movgt   r1, r4
    rsblt   r1, r4, #0
    mla     r0, r1, r8, r0
3:  str     r1, [r5, #12]
    subs    lr, lr, #1
    str     r0, [r5], #4
    bne     2b
    ldr     pc, [sp, #SF_LR]

    @ a side's values at x r3 (r11 for one along Y): p0, p1, SMS_* in r0 to r2; out: z s t r g b at ip
.Lsm_ends:
    and     r2, r2, #SMS_Y
    ldr     r4, [r0, r2]
    ldr     r5, [r1, r2]
    cmp     r2, #0
    movne   r3, r11
    subs    r8, r3, r4              @ t
    bls     1f
    subs    r9, r5, r3              @ u
    bhi     .Lsm_inside
    mov     r0, r1
1:  @ at a vertex
    ldr     r6, [sp, #SF_FL]
    ldr     r1, [r0, #VT_Z]
    ldrsh   r2, [r0, #VT_S]
    ldrsh   r3, [r0, #VT_T]
    tst     r6, #SMF_TEX
    moveq   r2, #0
    moveq   r3, #0
    stmia   ip!, {r1-r3}
    tst     r6, #SMF_GOUR
    bxeq    lr
    ldr     r0, [r0, #VT_COLOR]
    mov     r4, #(63 << 3)
    and     r1, r4, r0, lsl #3
    and     r2, r4, r0, lsr #3
    and     r3, r4, r0, lsr #9
    stmia   ip, {r1-r3}
    bx      lr

.Lsm_inside:
    add     r5, r8, r9
    ldr     r7, [r10, r5, lsl #2]
    ldr     r3, [r0, #VT_Z]
    ldr     r4, [r1, #VT_Z]
    subs    r6, r4, r3              @ Z: unsigned, corrected
    mulhs   r2, r6, r8
    rsblo   r6, r6, #0
    mullo   r2, r6, r9
    movlo   r3, r4
    umull   r4, r6, r7, r2
    mul     r4, r5, r6
    sub     r2, r2, r4
    cmp     r2, r5
    adc     r3, r3, r6
    ldr     r6, [sp, #SF_FL]
    add     r7, r7, #1
    str     r3, [ip], #4
    tst     r6, #SMF_TEX
    moveq   r2, #0
    streq   r2, [ip]
    streq   r2, [ip, #4]
    beq     2f
    ldrsh   r2, [r0, #VT_S]
    ldrsh   r3, [r1, #VT_S]
    LERP    r2, r3, r8, r9, r7, r4, r5
    str     r2, [ip]
    ldrsh   r2, [r0, #VT_T]
    ldrsh   r3, [r1, #VT_T]
    LERP    r2, r3, r8, r9, r7, r4, r5
    str     r2, [ip, #4]
2:  add     ip, ip, #8
    tst     r6, #SMF_GOUR
    bxeq    lr
    ldr     r0, [r0, #VT_COLOR]
    ldr     r1, [r1, #VT_COLOR]
    mov     r6, #(63 << 3)
    and     r2, r6, r0, lsl #3
    and     r3, r6, r1, lsl #3
    LERP    r2, r3, r8, r9, r7, r4, r5
    str     r2, [ip]
    and     r2, r6, r0, lsr #3
    and     r3, r6, r1, lsr #3
    LERP    r2, r3, r8, r9, r7, r4, r5
    str     r2, [ip, #4]
    and     r2, r6, r0, lsr #9
    and     r3, r6, r1, lsr #9
    LERP    r2, r3, r8, r9, r7, r4, r5
    str     r2, [ip, #8]
    bx      lr

    @ hidden ends of a polygon with translucent pixels: x1e in lr, x4e in ip, x1 and the end in r2, r3
.Lsm_transclip:
    tst     r8, #SMF_ALLTRANS       @ (all translucent and not crossed: drawn whole)
    beq     1f
    ldr     r0, [sp, #SF_CROSS]
    cmp     r0, #0
    beq     .Lsm_clipped
1:
    cmp     lr, r2
    cmple   r3, ip
    ble     .Lsm_clipped            @ nothing is hidden
    @ three parts (r3df_draw_span): hidden, drawn, hidden; the hidden ones draw their translucent pixels
    str     lr, [sp, #SF_SEG]
    str     ip, [sp, #(SF_SEG + 4)]
    str     r3, [sp, #(SF_SEG + 8)]
    add     r0, sp, #SF_W
    stmia   r0, {r1-r4}             @ (the values at x1)
    bl      .Lsm_values
    ldr     r5, [sp, #SF_K]
    add     r6, sp, #SF_BASE
    ldmia   r5!, {r0-r3, r7, r8}
    stmia   r6!, {r0-r3, r7, r8}
    ldmia   r5, {r0-r3, r7, r8}
    stmia   r6, {r0-r3, r7, r8}
    ldr     r1, [sp, #SF_ATTRI]
    ldr     r0, [sp, #SF_P]
    orr     r1, r1, #0x4000
    ldr     r2, [r0, #PO_KFLAGS]
    mov     r3, #0
    orr     r2, r2, #KF_NOEND
    str     r1, [r5, #(KS_ATTR - KS_R)]
    str     r1, [r5, #(KS_ATTR + 4 - KS_R)]
    str     r3, [r5, #(KS_ATTR + 8 - KS_R)]
    str     r3, [r5, #(KS_ATTR + 12 - KS_R)]
    str     r2, [r5, #(KS_FLAGS - KS_R)]
    ldr     r4, [sp, #SF_X1]        @ first part: x1 to x1e
    ldr     r5, [sp, #SF_SEG]
    mov     r6, #1
    bl      .Lsm_part
    ldr     r5, [sp, #SF_SEG]       @ second: x1e (not before x1) to x4e
    ldr     r4, [sp, #SF_X1]
    cmp     r5, r4
    movgt   r4, r5
    str     r4, [sp, #SF_SEG]
    ldr     r5, [sp, #(SF_SEG + 4)]
    mov     r6, #0
    bl      .Lsm_part
    ldr     r4, [sp, #SF_SEG]       @ third: x4e (not before the second's start) to the end
    ldr     r5, [sp, #(SF_SEG + 4)]
    cmp     r5, r4
    movgt   r4, r5
    ldr     r5, [sp, #(SF_SEG + 8)]
    mov     r6, #1
    bl      .Lsm_part
    b       .Lsm_next

    @ pixels r4 to r5 (not past the end), r6: hidden
.Lsm_part:
    ldr     r0, [sp, #(SF_SEG + 8)]
    cmp     r5, r0
    movgt   r5, r0
    cmp     r5, r4
    bxle    lr
    str     lr, [sp, #SF_LR]
    ldr     r0, .Lsm_lnr
    sub     ip, r5, #1
    add     r0, r0, r11, lsl #2
    ldrb    r9, [r0, #2]
    ldrb    lr, [r0, #3]
    cmp     r4, r9
    strblo  r4, [r0, #2]
    cmp     ip, lr
    strbhi  ip, [r0, #3]
    ldr     lr, [sp, #SF_K]
    str     r6, [lr, #(KS_FLAGS + 4)]
    sub     r5, r5, r4
    ldr     ip, .Lsm_ring
    add     r0, r11, r11, lsl #1    @ RINGL
    ldr     ip, [ip]
    and     r0, r0, #63
    mov     r6, #LINE_BYTES & 0xFF
    orr     r6, r6, #LINE_BYTES & 0xFF00
    mla     r6, r0, r6, ip
    and     r0, r11, #63
    ldr     r8, .Lsm_st
    ldr     r9, .Lsm_coline
    add     r8, r8, r0, lsl #8
    ldr     r9, [r9, r11, lsl #2]
    add     r6, r6, r4, lsl #2
    add     r8, r8, r4
    add     r6, r6, #1024
    str     r5, [lr, #KS_N]
    str     r6, [lr, #(KS_N + 4)]
    str     r8, [lr, #(KS_N + 8)]
    str     r9, [lr, #KS_CO]
    mov     r0, #0
    str     r0, [lr, #KS_OVER]
    @ the values: base + pixels * step
    ldr     r0, [sp, #SF_X1]
    add     ip, sp, #SF_BASE
    sub     r4, r4, r0
    ldmia   ip!, {r0-r3, r5, r6}
    mla     r0, r2, r4, r0
    mla     r1, r3, r4, r1
    mla     r5, r6, r4, r5
    stmia   lr, {r0-r3, r5, r6}
    ldmia   ip, {r0-r3, r5, r6}
    mla     r0, r3, r4, r0
    mla     r1, r5, r4, r1
    mla     r2, r6, r4, r2
    add     ip, lr, #KS_R
    stmia   ip, {r0-r3, r5, r6}
    ldr     r1, [sp, #SF_P]
    mov     r0, lr
    ldr     r3, [r1, #PO_KERN]
    blx     r3
    ldr     pc, [sp, #SF_LR]

.Lsm_rcp:
    .word   r3df_rcp32_ref
.Lsm_stclear:
    .word   r3df_stclear_ref
.Lsm_lnr:
    .word   r3df_lnR
.Lsm_ring:
    .word   r3df_ringp
.Lsm_st:
    .word   r3df_st_ref
.Lsm_coline:
    .word   r3df_coline_ref
    .size r3df_small_lines_arm, . - r3df_small_lines_arm

    @ (r1, r4, r7 and r8 are free where it is asked)
    .section .palextz, "ax", %progbits
    .balign 32
.Lsm_over:                          @ over the clear plane: nothing drawn on the line yet, or the span right or left of it all
    ldr     r8, [sp, #SF_FL]        @ (r1 and r4 are on the stack, r7 is done with)
    cmp     r9, lr
    cmpls   r2, lr
    cmpls   r9, ip
    ldr     r1, [sp, #SF_K]
    and     r7, r8, #SMF_FAR
    movls   r7, #0
    str     r7, [r1, #KS_OVER]
    tst     r8, #SMF_SOLID
    beq     .Lsm_over1
    @ the groups of eight pixels it covers whole
    add     r4, r2, #7
    mov     r4, r4, lsr #3
    rsbs    r1, r4, r3, lsr #3
    ble     .Lsm_over1
    tst     r8, #SMF_NEAR
    beq     3f
2:  mvn     r8, #0
    rsb     r1, r1, #32
    ldr     r7, .Lsm_full
    mov     r8, r8, lsr r1
    ldr     r1, [r7, r11, lsl #2]!
    orr     r1, r1, r8, lsl r4
    str     r1, [r7]
    b       .Lsm_over1
    @ the polygon's first such span: is every vertex nearer than the clear plane? (r3df_int.h r3df_poly_nearer; few polygons
    @ of NSMB have a span of eight pixels, and reading all their vertices for it took 0.23 ms of nsmb-intro)
3:  ldr     r7, [sp, #SF_SIZE4]
    push    {r2, r3}
    add     r2, sp, #(8 + SF_VT)
    bic     r8, r8, #SMF_SOLID
4:  ldr     r3, [r2], #4
    subs    r7, r7, #4
    ldr     r3, [r3, #VT_Z]
    adds    r3, r3, #2
    bcs     5f                      @ (-1, -2)
    movs    r3, r3, lsr #24         @ (z + 2 of 25 bits, or more: 0xFFFFFE and past it)
    bne     5f
    cmp     r7, #0
    bne     4b
    orr     r8, r8, #(SMF_SOLID | SMF_NEAR)
5:  pop     {r2, r3}
    str     r8, [sp, #SF_FL]
    tst     r8, #SMF_SOLID
    bne     2b
    b       .Lsm_over1
    .balign 4
.Lsm_full:
    .word   r3df_full
    .section .note.GNU-stack, "", %progbits
