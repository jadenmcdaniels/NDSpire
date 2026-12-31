@ r3dx_w3_set_arm.S: the general stepping walker's polygon set-up (EXP-0118): the vertex walk, the sides and the segment
@ loop around r3df_w3_lines_arm. ARMv5TE, ARM state, aligned accesses only. C reference: w3_run (W3H_ASM) and
@ w3_side_body in r3df_walk3.h; offsets: the static assert at the end of r3df_raster.c.
@
@ int r3df_w3_poly_arm(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k): a W-buffered polygon's lines
@ la .. lb - 1 of a band; what r3df_w3_band_arm returns (lb, or the first line it leaves to the band walker).
@
@ What is rare is not made here: r3df_w3_band_arm makes the polygon, or what is left of it, from the line this gave up at.
@ That is a linear edge for a side, W above 16 bits or below 2, a per-line factor outside the line loop's
@ conditions, a vertex outside 0..511, and a line r3df_w3_lines_arm returns.
@
@ rcp32[d] = floor((2^32 - 1) / d); floor(n (rcp32[d] + 1) / 2^32) is floor(n / d) while n d < 2^32: the X steps have
@ n <= 511 * 64 * 192 and d <= 511. (d = 1: rcp32 + 1 is 0; a one-line side meets n = 0 there, but for an X-major
@ side's step, which is made apart, and for a Y-major side's, which nobody takes.)
@ AAPCS: 36 bytes pushed and BF_SIZE: sp stays a multiple of 8 at the calls.
@
@ W3Z 1 (r3dx_wz_arm.S assembles this file and r3df_w3_arm.S again so): the Z-buffered polygons' instance, r3df_w3z_poly_arm.
@ d3's bit 31: the polygon proves groups of pixels opaque (r3df_int.h r3df_full). A side has its depth besides: along Y stepped, v + or
@ - floor or ceil(D k / K) as w3_side_body's (S_Z: v r R K d0 d1); along X interpolated a line at a time from its two ends
@ (S_Z: this line's, then z1 z2). What is not made here goes to r3df_z_rest, from its line on.
#ifndef W3Z
#define W3Z 0
#endif
#if W3Z
#define W3_POLY r3df_w3z_poly_arm
#define W3_LINES r3df_w3z_lines_arm
#else
#define W3_POLY r3df_w3_poly_arm
#define W3_LINES r3df_w3_lines_arm
#endif
    .syntax unified
    .arm
    .arch armv5te

    @ w3side
    .equ S_XP, 24
    .equ S_FL, 28
    .equ S_F, 32                    @ q r den m dd A9
    .equ S_W0, 56                   @ w0 dw s0 ds t0 dt (the deltas << 7)
    .equ S_R0, 80                   @ r0 dr g0 dg b0 db
    .equ S_XE1, 104                 @ xe1 xe2 bh wa
    .equ S_HIDE, 120                @ (here: PF_HL or PF_HR)
    .equ S_Z, 136
    .equ S_BYTES, 304
    @ w3a, at sp
    .equ W3_K, 608                  @ k l le attrI top botm1 pf lnbase dprow stbase lb flags kernP stclr coline
    .equ W3_L, 612
    .equ W3_LE, 616
    .equ W3_ATTRI, 620
    .equ W3_PF, 632
    .equ W3_LNBASE, 636
    .equ W3_DPROW, 640
    .equ W3_STBASE, 644
    .equ W3_LB, 648
    .equ W3_STCLR, 660
    .equ W3_BYTES, 668
    @ the rest of the frame
    .equ BF_LR, 668
    .equ BF_WALK, 672               @ offsets into BF_VT: forward from and to, backward from and to
    .equ BF_SIZE4, 688              @ 4 * the number of vertices
    .equ BF_ENDS, 692               @ the sides' ends: left a b, right a b
    .equ BF_P, 708
    .equ BF_D3, 712
    .equ BF_PF, 716                 @ the polygon's W3P_*, | PF_CW
    .equ BF_WSHIFT, 720             @ W << low byte >> second byte
    .equ BF_VT, 724                 @ the vertices in polygon order (R3D_CORNERS pointers: issue #93). Last: few are used
    .equ BF_SIZE, 980

    .equ PF_TEX, 1
    .equ PF_GOUR, 2
    .equ PF_MASK, 4
    .equ PF_ST, 8
    .equ PF_TRANSNC, 16
    .equ PF_HR, 32
    .equ PF_HL, 64
    .equ PF_EDGE, 128
    .equ PF_CLIP, 0x10000
    .equ PF_CW, 0x80000000          @ (this file's: clockwise)
    .equ W3S_XMAJ, 1
    .equ W3S_NEG, 2
    .equ W3S_FSTEP, 16
    .equ W3S_FLINE, 32

    .equ VT_Z, 8
    .equ VT_W, 12
    .equ VT_S, 16
    .equ VT_T, 18
    .equ VT_COLOR, 20
    .equ PO_CTX, 8                  @ r3df_poly
    .equ PO_TOP, 14
    .equ PO_BOT, 16
    .equ PO_CLS, 18
    .equ PO_FLAT, 19
    .equ PO_TRANS, 21
    .equ PO_KFLAGS, 24
    .equ PO_KERNP, 32
    .equ PO_COLOR, 36
    .equ GP_VERTICES, 18            @ r3d_poly
    .equ GP_SIZE, 20
    .equ GP_WSHIFT, 21
    .equ GP_CROSSED, 23
    .equ GP_CLOCKWISE, 24
    .equ GP_MODE, 25
    .equ GP_ALPHA, 26
    .equ GP_ID, 27
    .equ GP_FOG, 30
    .equ CTX_VERTS, 36
    .equ KS_COLOR, 136
    .equ KF_TEXLO, 3                @ R3DF_KF_ANYTEX: TEX8 | TEX32, TEX16 | UNCACHED
    .equ KF_TEXHI, 0x28000
    .equ KF_WHITE, 0x4000
    .equ KF_FLIP, 0x40000
    .equ KF_PERSP, 0x10000
    .equ KF_NOEND, 0x200000
    .equ KF_NOWHITE1, 0x4E0         @ WHITE EQUAL UNCACHED DECAL TOON HIGHL, in two halves
    .equ KF_NOWHITE2, 0xC000
    .equ CLS_TEX_FLAT, 1
    .equ CUTS_PF, 0xE2              @ R3DF_CUT_WPASS | R3DF_CUT_SOLID | R3DF_CUT_FAR | R3DF_CUT_LAZY
    .equ CUTS_PFZ, 0x22             @ R3DF_CUT_FAR | R3DF_CUT_WPASS
    .equ PF_SOLID, 0x400000
    .equ W3_NOXMAJ, 0x40
    .equ LINE_BYTES, 3104

#if W3Z
    .section .palextz, "ax", %progbits
#else
    .section .palext, "ax", %progbits
#endif
    .balign 32
    .global W3_POLY
    .type W3_POLY, %function
W3_POLY:
    push    {r4-r11, lr}
    sub     sp, sp, #BF_SIZE
    ldr     ip, [r0]
    mov     r4, r0
    mov     r11, r1                 @ the line
    str     r2, [sp, #W3_LB]
    str     r0, [sp, #BF_P]
    str     r3, [sp, #BF_D3]
    ldrb    r5, [ip, #GP_ALPHA]
    ldrb    r6, [ip, #GP_MODE]
    ldrb    r7, [ip, #GP_ID]
    ldrb    r8, [ip, #GP_FOG]
    ldr     r9, [r4, #PO_KFLAGS]
    ldrb    r10, [r4, #PO_FLAT]
    ldrb    lr, [r4, #PO_TRANS]
    cmp     r5, #0
    beq     .Lwp_ref                @ a wireframe
    @ the polygon's bits
    mov     r2, #0
    mov     r1, #0                  @ all translucent
    tst     r9, #KF_TEXLO
    tsteq   r9, #KF_TEXHI
    orrne   r2, r2, #PF_TEX
    cmp     r10, #0
    orreq   r2, r2, #PF_GOUR
    cmp     lr, #0
    beq     1f
    cmp     r5, #31
    movlo   r1, r3, lsr #3
    and     r1, r1, #1
1:  cmp     r6, #3
    beq     .Lwp_shadow
.Lwp_bits:
    tst     r3, #32
    orrne   r2, r2, #PF_EDGE
    cmp     r1, #0
    bne     3f
    tst     r3, #32
    orreq   r2, r2, #PF_CLIP
    cmp     lr, #0
    orrne   r2, r2, #PF_TRANSNC
3:  ldr     r0, .Lwp_cuts
    ldr     r5, .Lwp_walk2
    ldr     r0, [r0]
    ldr     r5, [r5]
#if W3Z
    and     r0, r0, #CUTS_PFZ
    cmp     r3, #0
    orrmi   r2, r2, #PF_SOLID
#else
    and     r0, r0, #CUTS_PF
#endif
    orr     r2, r2, r0, lsl #16
    tst     r5, #W3_NOXMAJ
    bne     .Lwp_ref
    ldrb    r1, [ip, #GP_CLOCKWISE]
    cmp     r1, #0
    orrne   r2, r2, #PF_CW
    str     r2, [sp, #BF_PF]
    @ the kernel: r3df_band_consts' (the white one when r3df_kspan_poly modulated the palette)
    ldr     r3, [sp, #(BF_SIZE + 36)]       @ k
    ldr     r1, [r4, #PO_COLOR]
    ldr     r5, [r3, #KS_COLOR]
    mvn     r0, #0xFF000000
    ldr     r10, [r4, #PO_KERNP]
    cmp     r5, r0
    beq     .Lwp_white
.Lwp_kernel:
    orr     r9, r9, #KF_PERSP
    orr     r9, r9, #KF_NOEND
    @ the line loop's arguments
    orr     r5, r7, r8, lsl #13             @ attrI
    ldrsh   r6, [r4, #PO_TOP]
    ldrsh   r7, [r4, #PO_BOT]
    add     r0, sp, #W3_ATTRI
    sub     r7, r7, #1
    stmia   r0, {r5-r7}
    ldr     r1, .Lwp_lnr
    str     r3, [sp, #W3_K]
    str     r1, [sp, #W3_LNBASE]
    ldr     r2, .Lwp_st
    ldr     r1, .Lwp_stclear
    str     r2, [sp, #W3_STBASE]
    ldr     r2, .Lwp_coline
    add     r0, sp, #(W3_LB + 4)
    mov     r3, r9
    stmia   r0!, {r3, r10}                  @ flags, kernP
    stmia   r0, {r1, r2}                    @ stclr, coline
    @ the vertices: their order, the first of the topmost, none outside 0..511
    ldrsb   r0, [ip, #GP_WSHIFT]
    ldr     r1, [r4, #PO_CTX]
    ldrh    r2, [ip, #GP_VERTICES]
    cmp     r0, #0
    movge   r0, r0, lsl #8
    rsblt   r0, r0, #0
    str     r0, [sp, #BF_WSHIFT]
    ldr     r1, [r1, #CTX_VERTS]
    add     r2, r2, r2, lsl #1
    ldrb    r5, [ip, #GP_SIZE]
    ldrb    lr, [ip, #GP_CROSSED]
    add     r4, r1, r2, lsl #3
    add     r6, sp, #BF_VT
    mov     r7, #1024               @ the smallest y, r8 its first vertex's place, r9 the largest
    mov     r9, #0
    mov     ip, #0
5:  ldmia   r4, {r0, r1}
    str     r4, [r6], #4
    add     r4, r4, #24
    cmp     r1, r7
    movlt   r7, r1
    movlt   r8, r6
    cmp     r1, r9
    movgt   r9, r1
    orr     ip, ip, r0
    orr     ip, ip, r1
    subs    r5, r5, #1
    bne     5b
    movs    ip, ip, lsr #9
    bne     .Lwp_ref
    add     r0, sp, #BF_VT
    sub     r3, r6, r0              @ 4 * size
    sub     r4, r8, r0
    sub     r4, r4, #4              @ the first vertex
    cmp     lr, #0
    cmpne   r3, #12
    bhi     .Lwp_crossed
.Lwp_walk0:
    str     r3, [sp, #BF_SIZE4]
    mov     r8, r3
    mov     r6, r4
    add     r5, r4, #4
    cmp     r5, r3
    moveq   r5, #0
    subs    r7, r4, #4
    sublt   r7, r3, #4
    ldr     r10, .Lwp_rcp           @ (kept to the end)
    add     ip, sp, #BF_VT
    ldr     r0, [ip, r4]
    mvn     r1, #0
    str     r1, [sp, #BF_ENDS]      @ no side made
    str     r1, [sp, #(BF_ENDS + 8)]
    ldr     r0, [r0, #4]
    cmp     r0, r9
    bne     .Lwp_walk
    @ a polygon of no height: one line, the walk as it started
    ldr     r1, [ip, r5]
    ldr     r3, [ip, r7]
    ldr     r9, [sp, #W3_LB]
    b       .Lwp_ends

.Lwp_segment:
    add     ip, sp, #BF_WALK
    ldmia   ip, {r4-r8}
    add     ip, sp, #BF_VT
.Lwp_walk:
1:  ldr     r1, [ip, r5]
    ldr     r9, [r1, #4]
    cmp     r9, r11
    bgt     2f
    mov     r4, r5
    add     r5, r5, #4
    cmp     r5, r8
    moveq   r5, #0
    b       1b
2:  ldr     r3, [ip, r7]
    ldr     r2, [r3, #4]
    cmp     r2, r11
    bgt     3f
    mov     r6, r7
    subs    r7, r7, #4
    sublt   r7, r8, #4
    b       2b
3:  cmp     r9, r2                  @ the segment's end
    movgt   r9, r2
    ldr     r2, [sp, #W3_LB]
    add     lr, sp, #BF_WALK
    cmp     r9, r2
    movgt   r9, r2
    stmia   lr, {r4-r7}
.Lwp_ends:
    str     r9, [sp, #W3_LE]
    ldr     lr, [sp, #BF_PF]
    ldr     r0, [ip, r4]
    ldr     r2, [ip, r6]
    cmp     lr, #0                  @ (PF_CW)
    bpl     1f
    mov     lr, r0
    mov     r0, r2
    mov     r2, lr
    mov     lr, r1
    mov     r1, r3
    mov     r3, lr
1:  add     ip, sp, #BF_ENDS
    ldmia   ip, {r4-r7}
    stmia   ip, {r0-r3}
    cmp     r4, r0
    cmpeq   r5, r1
    beq     .Lwp_leftkept
    mov     r2, r1
    mov     r1, r0
    mov     r0, sp
    mov     ip, #0
    str     r6, [sp, #W3_L]         @ (the last right side's ends)
    str     r7, [sp, #W3_DPROW]
    bl      .Lwp_side
    add     ip, sp, #BF_ENDS
    ldr     r6, [sp, #W3_L]
    ldr     r7, [sp, #W3_DPROW]
    ldmia   ip, {r0-r3}
    ldr     r4, [r2]                @ a vertical right side is one to the left, but for two sides on one vertical
    ldr     r5, [r3]
    cmp     r4, r5
    beq     .Lwp_right              @ (it depends on the left side: made again)
.Lwp_leftkept:
    cmp     r6, r2
    cmpeq   r7, r3
    beq     .Lwp_lines
.Lwp_right:
    ldr     r4, [r0]
    ldr     r5, [r1]
    ldr     r6, [r2]
    mov     r1, r2
    mov     r2, r3
    cmp     r4, r5
    cmpeq   r4, r6
    moveq   ip, #0
    movne   ip, #1
    add     r0, sp, #S_BYTES
    bl      .Lwp_side
.Lwp_lines:
    ldr     r0, [sp, #BF_PF]
    ldr     r1, [sp, #S_HIDE]
    ldr     r2, [sp, #(S_BYTES + S_HIDE)]
    bic     r0, r0, #PF_CW
    and     r1, r1, #PF_HL
    and     r2, r2, #PF_HR
    orr     r0, r0, r1
    orr     r0, r0, r2
    str     r0, [sp, #W3_PF]
    str     r11, [sp, #W3_L]
    ldr     r3, .Lwp_ring
    add     r1, r11, r11, lsl #1    @ RINGL
    ldr     r3, [r3]
    and     r1, r1, #63
    mov     r2, #LINE_BYTES & 0xFF
    orr     r2, r2, #LINE_BYTES & 0xFF00
    mla     r3, r1, r2, r3
    mov     r0, sp
    add     r3, r3, #1024
    str     r3, [sp, #W3_DPROW]
    bl      W3_LINES
    ldr     r1, [sp, #W3_LE]
    mov     r11, r0
    cmp     r0, r1
    ldr     r2, [sp, #W3_LB]
    blt     .Lwp_ref
    cmp     r0, r2
    blt     .Lwp_segment
.Lwp_ret:
    add     sp, sp, #BF_SIZE
    pop     {r4-r11, pc}

.Lwp_ref:                           @ the C one from line r11 on
    ldr     r4, [sp, #(BF_SIZE + 36)]
    ldr     r0, [sp, #BF_P]
    mov     r1, r11
    ldr     r2, [sp, #W3_LB]
    ldr     r3, [sp, #BF_D3]
    str     r4, [sp]
#if W3Z
    bic     r3, r3, #0x80000000
    bl      r3df_z_rest
#else
    bl      r3df_w3_band_rows
#endif
    b       .Lwp_ret

.Lwp_shadow:                        @ a shadow (polygon ID 0: its mask) writes the stencil
    orr     r2, r2, #PF_ST
    cmp     r7, #0
    orreq   r2, r2, #PF_MASK
    moveq   r1, #1
    ldr     r0, .Lwp_stdirty
    ldr     r5, [sp, #W3_LB]
    mov     r6, r11
    mov     r10, #1
    str     r4, [sp]
1:  and     r4, r6, #63
    add     r6, r6, #1
    strb    r10, [r0, r4]
    cmp     r6, r5
    blt     1b
    ldr     r4, [sp]
    b       .Lwp_bits

.Lwp_white:
    ldrb    lr, [r4, #PO_CLS]
    cmp     r1, r0
    cmpne   lr, #CLS_TEX_FLAT
    bne     .Lwp_kernel
    cmp     r1, r0
    beq     .Lwp_kernel
    tst     r9, #KF_NOWHITE1
    tsteq   r9, #KF_NOWHITE2
    bne     .Lwp_kernel
    ldr     lr, .Lwp_ktabw          @ r3df_ktab[R3DF_KB_WHITE][0][2] (Z: [1])
    tst     r9, #KF_FLIP
#if W3Z
    ldreq   r10, [lr, #8]
    ldrne   r10, [lr, #12]
#else
    ldreq   r10, [lr, #16]
    ldrne   r10, [lr, #20]
#endif
    orr     r9, r9, #KF_WHITE
    b       .Lwp_kernel

.Lwp_crossed:                       @ vertices 2 and 3 change places
    ldr     r0, [sp, #(BF_VT + 8)]
    ldr     r1, [sp, #(BF_VT + 12)]
    str     r0, [sp, #(BF_VT + 12)]
    str     r1, [sp, #(BF_VT + 8)]
    ldr     r0, [r0, #4]
    ldr     r1, [r1, #4]
    cmp     r0, r1
    beq     .Lwp_walk0
    cmp     r4, #8
    cmpne   r4, #12
    eoreq   r4, r4, #4
    b       .Lwp_walk0

    @ the side from r1 down to r2 at line r11 into the w3side at r0; ip: 1 for a right side that goes one to the left
    @ when it is vertical; r10 rcp32. Leaves for .Lwp_ref when it is not one for the line loop
.Lwp_side:
    str     lr, [sp, #BF_LR]
    ldmia   r1, {r4, r5}
    ldmia   r2, {r6, r7}
    subs    r7, r7, r5              @ K = dy
    sub     r6, r6, r4              @ dx
    beq     .Lwp_horizontal
    sub     r5, r11, r5             @ k
    ldr     r9, [r10, r7, lsl #2]
    movs    r8, r6
    rsbmi   r8, r8, #0
    add     r9, r9, #1
    cmp     r8, r7
    bhi     .Lwp_xmajor
    @ Y-major: x << 6, less 1 towards the left, stepped by D / K (r3df_w2_step_init): v r R K d0 d1 = r3 r4 r5 r7 r8 r9
    mov     r3, r4, lsl #6
    cmp     r6, #0
    sublt   r3, r3, #1
    bne     1f
    cmp     ip, #0
    beq     1f
    cmp     r3, #0
    subne   r3, r3, #64
1:  mov     r8, r8, lsl #6          @ D
    umull   lr, ip, r9, r8          @ D / K
    mul     r4, r5, r8              @ D k
    mul     lr, ip, r7
    sub     r5, r8, lr              @ D % K
    umull   lr, r9, r4, r9          @ D k / K
    mul     r8, r9, r7
    sub     r4, r4, r8
    sub     r4, r4, r7              @ D k % K - K
    cmp     r6, #0
    addge   r3, r3, r9
    sublt   r3, r3, r9
    movge   r8, ip
    addge   r9, ip, #1
    rsblt   r8, ip, #0
    mvnlt   r9, ip
    stmia   r0, {r3, r4, r5, r7, r8, r9}
    ldr     r3, [r1, #4]            @ the values go along Y
    ldr     r4, [r2, #4]
    mov     r5, #0
    movs    lr, r6
    movne   lr, #PF_HR
    b       .Lwp_values

.Lwp_xmajor:                        @ x << 1 at the line and at the next one
    mov     r3, r4, lsl #1
    mov     r8, r8, lsl #1          @ D
    umull   lr, ip, r9, r8
    cmp     r7, #1
    moveq   ip, r8                  @ D / K
    mul     r4, r5, r8
    mul     lr, ip, r7
    sub     r5, r8, lr              @ D % K
    umull   lr, r9, r4, r9
    mul     r8, r9, r7
    sub     r4, r4, r8              @ D k / K, D k % K
    cmp     r6, #0
    bge     1f
    cmp     r4, #0                  @ to the left: the ceiling
    addne   r9, r9, #1
    sub     r4, r4, #1
    addeq   r4, r4, r7
    sub     r3, r3, r9
    rsb     r8, ip, #0
    mvn     r9, ip
    mov     lr, r1                  @ p0: the lower x
    mov     r1, r2
    mov     r2, lr
    mov     r6, #(W3S_XMAJ | W3S_NEG)
    mov     lr, #PF_HR
    b       2f
1:  add     r3, r3, r9
    mov     r8, ip
    add     r9, ip, #1
    mov     r6, #W3S_XMAJ
    mov     lr, #PF_HL
2:  sub     r4, r4, r7
    str     r3, [r0, #S_XP]
    adds    r4, r4, r5
    subpl   r4, r4, r7
    addpl   r3, r3, r9
    addmi   r3, r3, r8
    stmia   r0, {r3, r4, r5, r7, r8, r9}
    ldr     r3, [r1]
    ldr     r4, [r2]
    mov     r5, r6
    b       .Lwp_values

.Lwp_horizontal:                    @ X from the lower to the higher, twice; two values that do not move
    cmp     r6, #0
    moveq   r2, r1                  @ a point: every value its first vertex's
    movlt   lr, r1
    movlt   r1, r2
    movlt   r2, lr
    ldr     r3, [r1]
    ldr     r4, [r2]
    mov     r6, r3, lsl #1
    sub     r6, r6, #1
    str     r6, [r0, #S_XP]
    mov     r5, r4, lsl #1
    sub     r5, r5, #1
    mvn     r6, #0
    mov     r7, #0
    mov     r8, #0
    mov     r9, #0
    mov     ip, #0
    mov     lr, #0
    stmia   r0, {r5, r6, r7, r8, r9, ip}
    mov     r5, #W3S_XMAJ

    @ the values from p0 r1 to p1 r2, along r3 .. r4; r5 the W3S_* so far, lr the hidden edge
.Lwp_values:
    str     lr, [r0, #S_HIDE]
#if W3Z
    ldr     r6, [r1, #VT_Z]
    ldr     r7, [r2, #VT_Z]
    orr     r8, r6, r7
    movs    r8, r8, lsr #24
    bne     .Lwp_ref                @ in front of the near plane: below 0, a large number to the formulas
    tst     r5, #W3S_XMAJ
    bne     .Lwp_zalong
    push    {r1-r5}
    sub     r8, r4, r3              @ K
    sub     r9, r11, r3             @ k
    ldr     r1, [r10, r8, lsl #2]
    subs    ip, r7, r6
    mov     r2, ip
    rsbmi   r2, r2, #0              @ D
    umull   r3, r4, r2, r8
    mul     r5, r2, r9              @ D k
    cmp     r4, #0
    bne     .Lwp_zfar               @ D K past 32 bits: the formula's product wraps
    umull   r3, r4, r1, r2
    umull   r3, r7, r1, r5
    mul     r3, r4, r8
    sub     r2, r2, r3
    mul     r3, r7, r8
    sub     r5, r5, r3
    cmp     r2, r8                  @ D / K = r4, D % K = r2
    addhs   r4, r4, #1
    subhs   r2, r2, r8
    cmp     r2, r8
    addhs   r4, r4, #1
    subhs   r2, r2, r8
    cmp     r5, r8                  @ D k / K = r7, D k % K = r5
    addhs   r7, r7, #1
    subhs   r5, r5, r8
    cmp     r5, r8
    addhs   r7, r7, #1
    subhs   r5, r5, r8
    cmp     ip, #0
    bge     1f
    cmp     r5, #0                  @ to the nearer end: the ceiling
    addne   r7, r7, #1
    subne   r5, r5, #1
    subeq   r5, r8, #1
    sub     r6, r6, r7
    rsb     ip, r4, #0
    mvn     lr, r4
    b       2f
1:  add     r6, r6, r7
    mov     ip, r4
    add     lr, r4, #1
2:  sub     r5, r5, r8
    str     r6, [r0, #S_Z]
    str     r5, [r0, #(S_Z + 4)]
    str     r2, [r0, #(S_Z + 8)]
    str     r8, [r0, #(S_Z + 12)]
    str     ip, [r0, #(S_Z + 16)]
    str     lr, [r0, #(S_Z + 20)]
    pop     {r1-r5}
    mov     lr, #0
    b       .Lwp_zmade
.Lwp_zfar:
    pop     {r1-r5}
    b       .Lwp_ref
.Lwp_zalong:                        @ (this line's: where nothing varies, p0's)
    str     r6, [r0, #S_Z]
    str     r6, [r0, #(S_Z + 4)]
    str     r7, [r0, #(S_Z + 8)]
    eor     lr, r6, r7
.Lwp_zmade:
    str     lr, [r0, #S_F]          @ (a depth that varies along X wants the line loop's per-line part)
#endif
    ldr     r8, [r1, #VT_W]
    ldr     r9, [r2, #VT_W]
    ldr     ip, [sp, #BF_WSHIFT]
    mov     r8, r8, lsl ip          @ (a register shift counts its low byte)
    mov     r9, r9, lsl ip
    mov     ip, ip, lsr #8
    mov     r8, r8, lsr ip          @ w0
    mov     r9, r9, lsr ip          @ w1
    orr     r6, r8, r9
    movs    r6, r6, lsr #16
    bne     .Lwp_giveup
    subs    r7, r9, r8
    tsteq   r8, #0xFE
    beq     .Lwp_giveup             @ a linear edge
    movs    lr, r8, lsr #1          @ A
    beq     .Lwp_giveup
    bic     ip, r8, r9
    and     ip, ip, #1
    add     ip, ip, lr              @ wa
    mov     r6, r9, lsr #1          @ B
    add     lr, r0, #S_XE1
    stmia   lr, {r3, r4, r6, ip}
    mov     r9, r7, lsl #7
    str     r8, [r0, #S_W0]
    str     r9, [r0, #(S_W0 + 4)]
    @ S and T
    ldr     lr, [sp, #BF_PF]
    ldrsh   r6, [r1, #VT_S]
    ldrsh   r7, [r1, #VT_T]
    tst     lr, #PF_TEX
    str     r6, [r0, #(S_W0 + 8)]
    str     r7, [r0, #(S_W0 + 16)]
    ldrshne r8, [r2, #VT_S]
    ldrshne ip, [r2, #VT_T]
    moveq   r6, #0
    subne   r6, r8, r6
    moveq   r7, #0
    subne   r7, ip, r7
    mov     r6, r6, lsl #7
    mov     r7, r7, lsl #7
    str     r6, [r0, #(S_W0 + 12)]
    str     r7, [r0, #(S_W0 + 20)]
    orr     r9, r9, r6
    orr     r9, r9, r7              @ does anything vary
#if W3Z
    ldr     r6, [r0, #S_F]
    orr     r9, r9, r6
#endif
    tst     lr, #PF_GOUR
    bne     .Lwp_colours
1:  cmp     r9, #0
    beq     .Lwp_made
    @ the factor: stepped along a Y-major side, else a line at a time
    ldr     r8, [r0, #S_W0]
    sub     r4, r4, r3              @ K
    mov     r8, r8, lsr #1          @ A
    mul     r6, r4, r8
    tst     r5, #W3S_XMAJ
    bne     2f
    cmp     r6, #(1 << 21)
    bhs     2f
    ldr     r7, [r0, #(S_XE1 + 12)] @ wa
    ldr     r6, [r0, #(S_XE1 + 8)]  @ B
    sub     r3, r11, r3             @ k
    ldr     lr, [r10, r4, lsl #2]
    mov     r9, r8, lsl #9          @ A9
    mov     lr, lr, lsr #23         @ m
    sub     ip, r7, r6              @ dd
    str     lr, [r0, #(S_F + 12)]
    str     ip, [r0, #(S_F + 16)]
    str     r9, [r0, #(S_F + 20)]
    orr     r5, r5, #W3S_FSTEP
    str     r5, [r0, #S_FL]
    cmp     r3, #0
    sub     r4, r4, r3
    mul     r8, r6, r4              @ den = B (K - k) + wa k
    beq     3f
    mla     r8, r7, r3, r8
    mul     r9, r3, r9              @ num = (A << 9) k
    ldr     r4, .Lwp_recip          @ q = num / den, at most 512: the 256-entry reciprocal and two corrections
    clz     r5, r8
    mov     r6, r8, lsl r5
    mov     r6, r6, lsr #23
    and     r6, r6, #255
    ldr     r6, [r4, r6, lsl #2]
    rsb     r5, r5, #31
    umull   lr, r7, r6, r9
    mov     r7, r7, lsr r5
    mul     r6, r7, r8
    sub     r9, r9, r6
    cmp     r9, r8
    addhs   r7, r7, #1
    subhs   r9, r9, r8
    cmp     r9, r8
    addhs   r7, r7, #1
    subhs   r9, r9, r8
    str     r7, [r0, #S_F]
    str     r9, [r0, #(S_F + 4)]
    str     r8, [r0, #(S_F + 8)]
    ldr     pc, [sp, #BF_LR]
3:  mov     r7, #0
    str     r7, [r0, #S_F]
    str     r7, [r0, #(S_F + 4)]
    str     r8, [r0, #(S_F + 8)]
    ldr     pc, [sp, #BF_LR]
2:  sub     r6, r6, r8              @ A (K - 1) < 2^23: the line loop's own division
    cmp     r6, #(1 << 23)
    bhs     .Lwp_giveup
    orr     r5, r5, #W3S_FLINE
.Lwp_made:
    str     r5, [r0, #S_FL]
    ldr     pc, [sp, #BF_LR]

.Lwp_colours:
    ldr     r6, [r1, #VT_COLOR]
    ldr     r7, [r2, #VT_COLOR]
    mov     r8, #(63 << 3)
    add     lr, r0, #S_R0
    and     r1, r8, r6, lsl #3      @ (p0 and p1 are done with)
    and     r2, r8, r7, lsl #3
    sub     r2, r2, r1
    mov     r2, r2, lsl #7
    orr     r9, r9, r2
    stmia   lr!, {r1, r2}
    and     r1, r8, r6, lsr #3
    and     r2, r8, r7, lsr #3
    sub     r2, r2, r1
    mov     r2, r2, lsl #7
    orr     r9, r9, r2
    stmia   lr!, {r1, r2}
    and     r1, r8, r6, lsr #9
    and     r2, r8, r7, lsr #9
    sub     r2, r2, r1
    mov     r2, r2, lsl #7
    orr     r9, r9, r2
    stmia   lr, {r1, r2}
    b       1b

.Lwp_giveup:                        @ (from inside a side)
    b       .Lwp_ref

.Lwp_cuts:
    .word   r3df_cuts
.Lwp_walk2:
    .word   r3df_walk2
.Lwp_lnr:
    .word   r3df_lnR
.Lwp_st:
    .word   r3df_st_ref
.Lwp_stclear:
    .word   r3df_stclear_ref
.Lwp_stdirty:
    .word   r3df_stdirty_ref
.Lwp_coline:
    .word   r3df_coline_ref
.Lwp_rcp:
    .word   r3df_rcp32_ref
.Lwp_ring:
    .word   r3df_ringp
.Lwp_ktabw:
    .word   r3df_ktab
.Lwp_recip:
    .word   r3d_recip_table
    .size W3_POLY, . - W3_POLY
#if !W3Z
    .section .note.GNU-stack, "", %progbits

@ void r3df_kspan_poly_arm(const r3df_poly *P, r3df_kspan *k): the constant fields of a polygon's spans, the stepped ones 0
@ (r3df_raster.c r3df_kspan_poly, which makes a coloured flat polygon with 8-bit texels itself: its colour table).
@ The polygon's record is read by words: sizeS | sizeT << 16, format | repeatS << 8 | repeatT << 16 | flipS << 24,
@ flipT | .., size | wShift << 8 | wBuffer << 16, .. id << 24, .. fog << 16. Offsets: the static assert at the end of
@ r3df_raster.c.
    .equ PO_TEX, 4
    .equ PO_FLAT, 19
    .equ PO_COLOR, 36
    .equ TX_KIND, 28                @ kind, then shT
    .equ TX_ROWS, 36
    .equ TX_DATA, 44
    .equ TX_LUT, 48
    .equ KS_TEX8, 84                @ tex8 tex16 tex32 lut maskS maskT shT fbS fbT loS hiS loT hiT color
    .equ KS_POLYID, 156             @ polyId fogBit dsh dlsh
    .equ KS_POLY, 180               @ poly rowFlags
    .equ KS_OVER, 192               @ over dsk
    .section .palext,"ax",%progbits
    .global r3df_kspan_poly_arm
    .type r3df_kspan_poly_arm, %function
    .balign 32
r3df_kspan_poly_arm:
    push    {r4-r11, lr}
    ldr     r3, [r0, #PO_TEX]
    ldr     lr, [r0]                @ the polygon
    ldr     r2, [r0, #PO_COLOR]
    cmp     r3, #0
    beq     6f
    ldrh    r10, [r3, #TX_KIND]
    ldr     r4, [r3, #TX_DATA]
    ldr     r7, [r3, #TX_LUT]
    and     r12, r10, #0xFF
    ldr     r11, [r3, #TX_ROWS]
    mov     r10, r10, lsr #8        @ shT
    cmp     r12, #1                 @ R3DF_TEX_IDX8
    beq     5f
    cmp     r12, #3                 @ R3DF_TEX_IDX16, else R3DF_TEX_RAW32
    mov     r5, r4
    mov     r4, #0
    movne   r6, r5
    movne   r5, #0
    movne   r7, #0
    moveq   r6, #0
1:  ldr     r3, [lr, #8]
    str     r11, [r1, #KS_POLY + 4]
    add     r12, r1, #KS_TEX8
    mov     r9, r3, lsr #16
    sub     r8, r3, r9, lsl #16
    sub     r9, r9, #1              @ sizeT - 1
    sub     r8, r8, #1              @ sizeS - 1
    stmia   r12!, {r4-r10}
2:  ldr     r3, [lr, #12]
    ldr     r11, [lr, #16]
    mov     r10, r2                 @ the colour
    ands    r6, r3, #0x100          @ loS, repeating: INT32_MIN
    mov     r6, r6, lsl #23
    tstne   r3, #0x1000000
    addne   r4, r8, #1              @ fbS
    moveq   r4, #0
    cmp     r6, #0
    moveq   r7, r8                  @ hiS
    mvnne   r7, r6
    ands    r8, r3, #0x10000        @ loT
    mov     r8, r8, lsl #15
    tstne   r11, #0xFF
    addne   r5, r9, #1              @ fbT
    moveq   r5, #0
    cmp     r8, #0
    mvnne   r9, r8                  @ hiT
    stmia   r12, {r4-r10}
    ldr     r4, [lr, #20]
    ldr     r5, [lr, #24]
    ldr     r6, [lr, #28]
    mov     r9, #8                  @ dsh
    mov     r7, r5, lsr #24         @ polyId
    and     r8, r6, #0xFF0000
    mov     r8, r8, lsr #3
    orr     r8, r8, #0x20000        @ fogBit | ATT_N
    mov     r10, #0                 @ dlsh
    tst     r4, #0xFF0000
    beq     3f
    mov     r4, r4, lsl #16
    movs    r4, r4, asr #24         @ W: wShift
    movpl   r10, r4
    rsbmi   r9, r4, #8
3:  add     r12, r1, #KS_POLYID
    stmia   r12, {r7-r10}
    and     r9, r9, #16             @ R3DF_DSK
    orr     r9, r9, #8
    str     r9, [r1, #(KS_OVER + 4)]
    mov     r2, #0
    mov     r3, #0
    mov     r4, #0
    str     r0, [r1, #KS_POLY]
    str     r2, [r1, #KS_OVER]
    .rept 6
    stmia   r1!, {r2, r3, r4}       @ S .. m
    .endr
    pop     {r4-r11, pc}
5:  ldrb    r12, [r0, #PO_FLAT]
    mov     r5, #0
    mov     r6, #0
    cmp     r12, #0
    beq     1b
    add     r12, r2, #1
    cmp     r12, #0x1000000
    beq     1b
    pop     {r4-r11, lr}
    b       r3df_kspan_poly_ref
6:  mov     r4, #0                  @ no texture (or none in the store): its fields 0, the masks too
    mov     r5, #0
    mov     r6, #0
    mov     r7, #0
    mov     r8, #0
    mov     r9, #0
    mov     r10, #0
    add     r12, r1, #KS_TEX8
    str     r4, [r1, #KS_POLY + 4]
    stmia   r12!, {r4-r10}
    ldr     r3, [lr, #8]
    mov     r9, r3, lsr #16
    sub     r8, r3, r9, lsl #16
    sub     r9, r9, #1
    sub     r8, r8, #1
    b       2b
    .size r3df_kspan_poly_arm, . - r3df_kspan_poly_arm

@ void r3df_setup_loop_arm(struct setup_state *s, int count, int pass): the frame's polygons in one pass (r3dx_setup.c
@ setup_loop): each one's lines, colour and record, the frame's counts. pass 0: the opaque ones of the list, the others'
@ numbers go to s->transEnd; pass 1: those, the first count of r3df_byband_ref. A polygon of the last one's material (the
@ words of r3dx_setup.c same_material, one colour or several, white or not) that is on the screen and in a texture without
@ clamped axes takes texture and class from s->P; r3df_setup_material makes any other's there.
@ r11 s, r10 the polygon, r0-r7 its words, r9 its number (| top << 16), r8 the vertex
    .equ SU_POLYS, 0
    .equ SU_VERTS, 4
    .equ SU_TRANS, 8
    .equ SU_ACTIVE, 12
    .equ SU_OUT, 16
    .equ SU_LINERUN, 20
    .equ SU_BANDS, 24
    .equ SU_SHARE, 28
    .equ SU_WALKER, 32
    .equ SU_LAST, 36                @ tex[4] misc tone
    .equ SU_P, 60                   @ r3df_poly
    .equ SL_CUR, 0                  @ at sp: the next polygon, or its number's place in pass 1; the end; the pass
    .equ SL_END, 4
    .equ SL_PASS, 8
    .global r3df_setup_loop_arm
    .type r3df_setup_loop_arm, %function
    .balign 32
r3df_setup_loop_arm:
    push    {r4-r11, lr}
    sub     sp, sp, #12             @ (sp a multiple of 8 at the call)
    mov     r11, r0
    cmp     r2, #0
    ldreq   r3, [r0, #SU_POLYS]
    ldrne   r3, .Lsl_byband
    addeq   r1, r3, r1, lsl #5
    addne   r1, r3, r1, lsl #1
    str     r2, [sp, #SL_PASS]
    str     r3, [sp, #SL_CUR]
    str     r1, [sp, #SL_END]
.Lsl_next:
    ldr     r8, [sp, #SL_PASS]
    ldr     r10, [sp, #SL_CUR]
    ldr     r12, [sp, #SL_END]
    ldr     lr, [r11, #SU_POLYS]
    cmp     r10, r12
    beq     .Lsl_done
    cmp     r8, #0
    bne     .Lsl_second
    sub     r9, r10, lr
    add     r12, r10, #32
    mov     r9, r9, lsr #5
    str     r12, [sp, #SL_CUR]
    ldmia   r10, {r0-r7}
    and     r12, r6, #0xFF0000      @ alpha below 63 or a translucent format: the second pass
    and     lr, r3, #0xFF
    cmp     r12, #0x3F0000
    blo     .Lsl_trans
    cmp     lr, #1
    cmpne   lr, #6
    beq     .Lsl_trans
.Lsl_poly:
    ldr     r8, [r11, #SU_LAST]
    ldr     r12, [r11, #SU_LAST + 4]
    ldr     lr, [r11, #SU_LAST + 8]
    eor     r0, r0, r8
    eor     r1, r1, r12
    ldr     r8, [r11, #SU_LAST + 12]
    orr     r0, r0, r1
    eor     r2, r2, lr
    orr     r0, r0, r2
    eor     r8, r8, r3
    orr     r0, r0, r8
    mov     r1, r4, lsl #16         @ flipT, transparent0
    and     r2, r5, #0xFF0000
    ldr     r8, [r11, #SU_LAST + 16]
    orr     r1, r1, r2, lsl #9      @ wBuffer
    mov     r2, r6, lsl #8
    orr     r1, r1, r2, lsr #16     @ mode, alpha
    mov     r2, r7, lsl #16
    orr     r1, r1, r2, lsr #2      @ transNewDepth, depthTestEqual
    eor     r1, r1, r8
    orr     r0, r0, r1              @ 0: the last one's material but for the colours
    ldr     r8, [r11, #SU_VERTS]
    mov     r12, r4, lsr #16
    add     r12, r12, r12, lsl #1
    add     r8, r8, r12, lsl #3
    ldr     lr, [r8, #20]           @ the first vertex's colour
    mov     r1, #384                @ top
    mov     r2, #0                  @ bot
    mov     r12, #0                 @ not 0: more than one colour
    ands    r5, r5, #0xFF
    beq     2f
1:  ldr     r4, [r8, #4]
    add     r8, r8, #24
    cmp     r4, r1
    movlt   r1, r4
    cmp     r4, r2
    movgt   r2, r4
    ldr     r4, [r8, #(20 - 24)]
    subs    r5, r5, #1
    eor     r4, r4, lr
    orr     r12, r12, r4
    bne     1b
2:  cmp     r1, r2
    addeq   r2, r2, #1
    mov     r1, r1, lsl #16
    mov     r2, r2, lsl #16
    orr     r9, r9, r1              @ the record's idx and top
    mov     r1, r1, asr #16
    mov     r2, r2, asr #16
    bic     lr, lr, #0xFF000000
    bic     lr, lr, #0xFC0000
    add     r4, lr, #1
    mov     r5, #1
    mov     r4, r4, lsr #18         @ 1: white
    cmp     r12, #0
    addeq   r5, r5, r4, lsl #1
    movne   r5, #0                  @ the tone
    ldr     r4, [r11, #SU_LAST + 20]
    ands    r6, r6, #0xFF0000
    moveq   r6, #0x3F0000
    orr     lr, lr, r6, lsl #2      @ the record's colour
    eor     r4, r4, r5
    orrs    r0, r0, r4
    bne     .Lsl_other
    tst     r3, #0xFF
    beq     3f
    tst     r3, #0x100
    tstne   r3, #0x10000
    beq     .Lsl_other              @ a clamped axis: the class is the coordinates', too
3:  rsbs    r4, r1, #191
    cmpge   r2, #1
    blt     .Lsl_other              @ off the screen
    cmp     r2, r1
    ble     .Lsl_other              @ (lines past 16 bits)
    @ the record: the last one's but for the polygon, its number, lines and colour
    ldr     r12, [r11, #SU_OUT]
    add     r0, r11, #SU_P + 4
    ldmia   r0, {r3, r4}            @ tex ctx
    ldr     r5, [r11, #SU_P + 16]
    str     r10, [r12], #4
    stmia   r12!, {r3, r4, r9}
    mov     r3, r5, lsr #16         @ class, flat
    add     r0, r11, #SU_P + 20
    orr     r3, r2, r3, lsl #16
    ldmia   r0, {r4, r5, r6, r8}
    bic     r1, r1, r1, asr #31     @ the first line on the screen
    stmia   r12!, {r3, r4, r5, r6, r8, lr}
    tst     r7, #0xFF0000
    str     r12, [r11, #SU_OUT]
    bne     .Lsl_fog
.Lsl_count:                         @ r1 the first line, r2 the end
    ldr     r0, [r11, #SU_BANDS]
    mov     r3, r1, lsr #5
    mov     r5, r3, lsl #1
    ldrh    r4, [r0, r5]
    ldr     r12, [r11, #SU_ACTIVE]
    sub     r6, r2, #1
    add     r4, r4, #1
    strh    r4, [r0, r5]
    mov     r6, r6, lsr #5
    orr     r6, r6, r3, lsl #12     @ PL_OF
    strh    r6, [r12], #2
    str     r12, [r11, #SU_ACTIVE]
    ldr     r0, [r11, #SU_LINERUN]
    mov     r3, r1, lsl #1
    cmp     r2, #192
    ldrh    r4, [r0, r3]
    movgt   r2, #192
    mov     r5, r2, lsl #1
    add     r4, r4, #1
    strh    r4, [r0, r3]
    ldrh    r4, [r0, r5]
    ldr     r3, [r11, #SU_WALKER]
    sub     r2, r2, r1
    sub     r4, r4, #1
    strh    r4, [r0, r5]
    ldr     r4, [r11, #SU_SHARE]
    and     r2, r2, r3
    add     r4, r4, r2
    str     r4, [r11, #SU_SHARE]
    b       .Lsl_next
.Lsl_fog:                           @ FOG_ROWS
    ldr     r0, .Lsl_solid
    cmp     r2, #192
    movlt   r3, r2
    movge   r3, #192
    sub     r3, r3, #1
    mov     r3, r3, lsr #3
    mov     r4, #2
    mov     r4, r4, lsl r3
    mov     r5, r1, lsr #3
    mov     r6, #1
    sub     r4, r4, r6, lsl r5
    ldr     r5, [r0, #12]
    orr     r5, r5, r4
    str     r5, [r0, #12]
    b       .Lsl_count
.Lsl_second:
    ldrh    r9, [r10], #2
    str     r10, [sp, #SL_CUR]
    add     r10, lr, r9, lsl #5
    ldmia   r10, {r0-r7}
    b       .Lsl_poly
.Lsl_trans:
    ldr     r8, [r11, #SU_TRANS]
    strh    r9, [r8], #2
    str     r8, [r11, #SU_TRANS]
    b       .Lsl_next
.Lsl_other:                         @ s->P made here but for texture and class
    str     r10, [r11, #SU_P]
    str     r9, [r11, #SU_P + 12]
    add     r3, r11, #SU_P
    strh    r2, [r3, #16]
    cmp     r5, #0
    movne   r4, #1
    moveq   r4, #0
    strb    r4, [r3, #19]
    str     lr, [r3, #36]
    mov     r0, r11
    mov     r1, r5
    bl      r3df_setup_material
    mov     r9, r0
    ldr     r12, [r11, #SU_OUT]
    add     lr, r11, #SU_P
    ldmia   lr!, {r0-r7}
    stmia   r12!, {r0-r7}
    ldmia   lr, {r5, r6}
    stmia   r12!, {r5, r6}
    str     r12, [r11, #SU_OUT]
    cmp     r9, #0
    mov     r1, r3, asr #16
    mov     r2, r4, lsl #16
    bic     r1, r1, r1, asr #31
    mov     r2, r2, asr #16
    bne     .Lsl_count
    ldr     r12, [r11, #SU_ACTIVE]
    mvn     r4, #0
    strh    r4, [r12], #2           @ PL_NONE
    str     r12, [r11, #SU_ACTIVE]
    b       .Lsl_next
.Lsl_done:
    add     sp, sp, #12
    pop     {r4-r11, pc}
.Lsl_byband:
    .word   r3df_byband_ref
.Lsl_solid:
    .word   r3df_solid
    .size r3df_setup_loop_arm, . - r3df_setup_loop_arm
#endif
