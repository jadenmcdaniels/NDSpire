@ r3df_spw_arm.S (dec11 wpass): the white class's perspective W-buffered spans in one pass, ARMv5TE, ARM state,
@ aligned accesses only. C reference: r3df_spw_white_c (r3df_span.c, the comment above it has the arithmetic); the
@ two-pass kernels it replaces are r3df_p1_w<ws>_arm + r3df_p2_white<8|16>_arm (r3df_arm.S) under k2_body.
@ tests/suites/r3df checks it against r3df_spw_white_c and kern_body on random spans.
@
@ void r3df_spw_white<8|16>_arm(r3df_kspan *k): the entry checks what the loop assumes (spw_ok in r3df_span.c, and
@ r3df_use_asm) and tail-calls the two-pass kernel r3df_k_white_<8|16>w otherwise; then picks the loop by depth shift
@ (dlsh 0/4/8) and R3DF_KF_OPAQUETEX (no alpha-0 texel: the depth is written at the test).
@
@ Loop registers: r0 dp (post-incremented by the depth load), r1 pixels left in the segment, r2 rem, r3 den, r4 delta,
@ r5 dW (= -dden), r6 m dW, r7 Dacc, r8 Sacc, r9 m dS, r10 Tsc, r11 m dTsc, r12 / lr scratch.
@ Frame (48 bytes): 0 maskS, 4 maskT << shT (both << 1 for 16-bit indices), 8 tex, 12 lut, 16 the segment's attribute,
@ 20 dS, 24 dTsc, 28 the next segment's count, 32 its attribute, 36 the third segment's count, 40 its attribute,
@ 44 the first segment's count.

    .syntax unified
    .arm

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
    .equ K_TEX8, 84
    .equ K_TEX16, 88
    .equ K_LUT, 96
    .equ K_MASKS, 100
    .equ K_MASKT, 104
    .equ K_SHT, 108
    .equ K_ATTR, 140
    .equ K_ATTRI, 144
    .equ K_E0, 148
    .equ K_E1, 152
    .equ K_DSH, 164
    .equ K_DLSH, 168
    .equ K_FLAGS, 172
    .equ K_ONLYTRANS, 176
    .equ K_CO, 188
    .equ KF_NOEND, 0x200000
    .equ KF_OPAQUETEX, 0x100000
    .equ CUT_WPASS, 2

@ the W depth ((Dacc >> 8) << ws) into \rd
    .macro SPWDEPTH rd, ws
    .if \ws == 8
    bic     \rd, r7, #0xFF
    .else
    mov     \rd, r7, asr #8
    .if \ws
    mov     \rd, \rd, lsl #\ws
    .endif
    .endif
    .endm

@ the loop for one (index width, depth shift, opaque-texture) case; r0 = k
    .macro SPWLOOP w16, ws, opq
    push    {r4-r11, lr}
    sub     sp, sp, #48
    @ the edge segments: [0, e0) attr, [e0, e1) attrI, [e1, n) attr (e0 <= e1, clamped to [0, n]); empty ones dropped
    ldr     r1, [r0, #K_N]
    ldr     r4, [r0, #K_ATTR]
    ldr     r5, [r0, #K_ATTRI]
    mov     r6, #0
    str     r6, [sp, #28]
    str     r6, [sp, #36]
    cmp     r4, r5
    beq     22f                     @ one attribute: one segment
    ldr     r2, [r0, #K_E0]
    ldr     r3, [r0, #K_E1]
    cmp     r2, #0
    movlt   r2, #0
    cmp     r2, r1
    movgt   r2, r1                  @ e0c
    cmp     r3, #0
    movlt   r3, #0
    cmp     r3, r1
    movgt   r3, r1                  @ e1c >= e0c
    subs    r6, r3, r2              @ interior pixels
    beq     21f                     @ none: every pixel an edge pixel
    sub     r7, r1, r3              @ pixels after e1c
    cmp     r2, #0
    beq     20f
    str     r2, [sp, #44]           @ (e0c, attr), (interior, attrI), (rest, attr)
    str     r4, [sp, #16]
    str     r6, [sp, #28]
    str     r5, [sp, #32]
    str     r7, [sp, #36]
    str     r4, [sp, #40]
    b       23f
20: str     r6, [sp, #44]           @ (interior, attrI), (rest, attr)
    str     r5, [sp, #16]
    str     r7, [sp, #28]
    str     r4, [sp, #32]
    b       23f
21: mov     r5, r4
22: str     r1, [sp, #44]           @ (n, r5)
    str     r5, [sp, #16]
23: @ the texture
    ldr     r1, [r0, #K_SHT]
    ldr     r2, [r0, #K_MASKS]
    ldr     r3, [r0, #K_MASKT]
    mov     r3, r3, lsl r1
    .if \w16
    mov     r2, r2, lsl #1
    mov     r3, r3, lsl #1
    ldr     r4, [r0, #K_TEX16]
    .else
    ldr     r4, [r0, #K_TEX8]
    .endif
    ldr     r5, [r0, #K_LUT]
    stmia   sp, {r2-r5}
    @ the accumulators: Sacc = S + dS q, m dS; Tsc = (T + dT q) << shT, m dTsc; Dacc = D + dW q, m dW
    ldmia   r0, {r8-r11}            @ S T dS dT
    mov     r9, r9, lsl r1
    mov     r11, r11, lsl r1        @ dTsc
    str     r10, [sp, #20]
    str     r11, [sp, #24]
    ldr     r12, [r0, #K_Q]
    ldr     lr, [r0, #K_M]
    mla     r8, r10, r12, r8        @ Sacc
    mul     r2, r10, lr             @ m dS
    mla     r10, r11, r12, r9       @ Tsc
    mul     r3, r11, lr             @ m dTsc
    mov     r9, r2
    mov     r11, r3
    ldr     r5, [r0, #K_DD]         @ dW
    ldr     r7, [r0, #K_D]
    mul     r6, r5, lr              @ m dW
    mla     r7, r5, r12, r7         @ Dacc
    ldr     r2, [r0, #K_R]          @ rem
    ldr     r3, [r0, #K_DEN]        @ den
    ldr     r4, [r0, #K_C]
    mul     r12, r3, lr
    sub     r4, r4, r12
    add     r4, r4, r6              @ delta = c - m den - m dden (dden = -dW)
    ldr     r1, [sp, #44]
    ldr     r0, [r0, #K_DP]
    b       1f
    @ the next pixel: the factor by the last increment, then corrected (r3df_arm.S P1W)
4:  sub     r3, r3, r5              @ den += dden
    add     r2, r2, r4              @ rem += delta
    add     r4, r4, r6, lsl #1      @ delta -= 2 m dden
    add     r7, r7, r6              @ Dacc += m dW
    add     r8, r8, r9              @ Sacc += m dS
    add     r10, r10, r11           @ Tsc += m dTsc
    cmp     r2, r3                  @ unsigned: rem >= den, or rem < 0
    bhs     5f
1:  ldr     r12, [r0], #4           @ the old depth
    SPWDEPTH lr, \ws
    cmp     r12, lr
    ble     3f
    .if \opq
    str     lr, [r0, #-4]
    .endif
    ldmia   sp, {r12, lr}           @ maskS, maskTsh
    and     r12, r12, r8, lsr #(16 - \w16)
    and     lr, lr, r10, lsr #(16 - \w16)
    add     r12, r12, lr
    ldr     lr, [sp, #8]            @ tex
    .if \opq
    subs    r1, r1, #1              @ (in the load's delay)
    .endif
    .if \w16
    ldrh    r12, [lr, r12]
    .else
    ldrb    r12, [lr, r12]
    .endif
    ldr     lr, [sp, #12]           @ lut
    ldr     r12, [lr, r12, lsl #2]
    .if !\opq
    tst     r12, #0xFC0000
    beq     3f                      @ alpha 0: not drawn
    SPWDEPTH lr, \ws
    str     lr, [r0, #-4]
    .endif
    ldr     lr, [sp, #16]           @ the segment's attribute
    .if !\opq
    subs    r1, r1, #1
    .endif
    orr     r12, r12, #0x4000000
    str     r12, [r0, #-1028]       @ the colour (co = -1024)
    str     lr, [r0, #1020]
    bne     4b
    b       9f
3:  subs    r1, r1, #1
    bne     4b
    @ the segment's end: the next one, or the span's end
9:  ldr     r1, [sp, #28]
    cmp     r1, #0
    beq     99f
    ldr     r12, [sp, #32]
    str     r12, [sp, #16]
    ldr     r12, [sp, #36]
    str     r12, [sp, #28]
    ldr     r12, [sp, #40]
    str     r12, [sp, #32]
    mov     r12, #0
    str     r12, [sp, #36]
    b       4b
99: add     sp, sp, #48
    pop     {r4-r11, pc}
    @ corrections of q by one: the increment was larger (rem >= den) or smaller (rem < 0)
5:  ldr     r12, [sp, #20]          @ dS
    ldr     lr, [sp, #24]           @ dTsc
    cmp     r2, #0
    blt     6f
51: sub     r2, r2, r3              @ rem -= den
    sub     r4, r4, r3              @ delta -= den + 2 dden
    add     r4, r4, r5, lsl #1
    add     r7, r7, r5
    add     r6, r6, r5
    add     r8, r8, r12
    add     r9, r9, r12
    add     r10, r10, lr
    add     r11, r11, lr
    cmp     r2, r3
    bge     51b
    b       1b
6:  add     r2, r2, r3              @ rem += den
    add     r4, r4, r3              @ delta += den + 2 dden
    sub     r4, r4, r5, lsl #1
    sub     r7, r7, r5
    sub     r6, r6, r5
    sub     r8, r8, r12
    sub     r9, r9, r12
    sub     r10, r10, lr
    sub     r11, r11, lr
    cmp     r2, #0
    blt     6b
    b       1b
    .endm

@ the entry: the checks (spw_ok and r3df_use_asm), then the loop for dlsh and the texture
    .macro SPWENTRY name, w16, fallback
    .section .text.\name,"ax",%progbits
    .global \name
    .type \name, %function
    .balign 32
\name:
    ldr     r12, [r0, #K_FLAGS]
    ldr     r1, [r0, #K_CO]
    ldr     r2, [r0, #K_DD]
    ldr     r3, [r0, #K_DDEN]
    tst     r12, #KF_NOEND
    beq     90f
    cmn     r1, #1024
    cmneq   r2, r3                  @ dden == -dD
    bne     90f
    ldr     r1, [r0, #K_DSH]
    ldr     r2, [r0, #K_E0]
    ldr     r3, [r0, #K_E1]
    cmp     r1, #8
    bne     90f
    cmp     r2, r3
    bgt     90f
    ldr     r2, 91f
    ldr     r3, 92f
    ldr     r2, [r2]
    ldr     r3, [r3]
    tst     r2, #CUT_WPASS
    beq     90f
    cmp     r3, #0
    beq     90f
    ldr     r1, [r0, #K_ONLYTRANS]
    ldr     r2, [r0, #K_DLSH]
    cmp     r1, #0
    bxne    lr                      @ a white pixel is opaque: nothing to draw (no end state with NOEND)
    tst     r12, #KF_OPAQUETEX
    bne     80f
    cmp     r2, #4
    beq     14f
    cmp     r2, #8
    beq     18f
    cmp     r2, #0
    beq     10f
90: b       \fallback
80: cmp     r2, #4
    beq     34f
    cmp     r2, #8
    beq     38f
    cmp     r2, #0
    bne     90b
30: SPWLOOP \w16, 0, 1
34: SPWLOOP \w16, 4, 1
38: SPWLOOP \w16, 8, 1
10: SPWLOOP \w16, 0, 0
14: SPWLOOP \w16, 4, 0
18: SPWLOOP \w16, 8, 0
    .balign 4
91: .word   r3df_cuts
92: .word   r3df_use_asm
    .size \name, . - \name
    .endm

    SPWENTRY r3df_spw_white8_arm, 0, r3df_k_white_8w
    SPWENTRY r3df_spw_white16_arm, 1, r3df_k_white_16w
