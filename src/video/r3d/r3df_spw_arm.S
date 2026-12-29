@ r3df_spw_arm.S (dec11 wpass): the white class's perspective W-buffered spans in one pass, ARMv5TE, ARM state,
@ aligned accesses only. C reference: r3df_spw_white_c (r3df_span.c, the comment above it has the arithmetic); the
@ two-pass kernels it replaces are r3df_p1_w<ws>_arm + r3df_p2_white<8|16>_arm (r3df_arm.S) under k2_body.
@ tests/suites/r3df checks it against r3df_spw_white_c and kern_body on random spans.
@
@ void r3df_spw_white<8|16>_arm(r3df_kspan *k): the entry checks what the loop assumes (spw_ok in r3df_span.c)
@ and tail-calls the two-pass kernel r3df_k_white_<8|16>w otherwise; then picks the loop by depth shift
@ (dlsh 0/4/8) and R3DF_KF_OPAQUETEX (no alpha-0 texel: the depth is written at the test).
@
@ Loop registers: r0 dp (post-incremented by the depth load), r1 the pixels left in the segment less one << 17 | maskS
@ (<< 1 for 16-bit indices: at most 11 bits; a coordinate shifted down has 17 bits at most, so the AND with r1 is the
@ AND with maskS), r2 rem, r3 den, r4 delta, r5 dW (= -dden), r6 m dW, r7 Dacc, r8 Sacc, r9 m dS, r10 Tsc, r11 m dTsc,
@ r12 / lr scratch.
@ Frame (48 bytes): 0 maskT << shT (<< 1 for 16-bit indices), 4 tex, 8 lut, 12 co - 4 (the colour word from the
@ post-incremented depth pointer: the ring's or, in a direct frame, fb[0]'s, EXP-0118), 16 the segment's attribute,
@ 20 dS, 24 dTsc, 28 the next segment's r1 (negative: none), 32 its attribute, 36 the third segment's r1, 40 its
@ attribute, 44 the first segment's r1, then the first pixel of the run being drawn, 48 the loop, 52 where it returns
@ to (the words are r3df_w3_lines_arm's too).
@
@ The attribute is one word for a whole segment, so it is not written with every pixel (a load and a store that waits for
@ the write buffer): a run of drawn pixels gets it in stores of four words when it ends, at a pixel that is not drawn, at
@ the segment's end or at the span's (EXP-0118).
@
@ r3df_spw<0|1>_loops (1: 16-bit indices): the loops, for a caller that makes the registers and the frame itself
@ (r3df_w3_lines_arm: what the entry checks and most of the frame are the polygon's); r3df_spwc_loops: the ones for spans
@ over the clear plane (SPWCLEAR).
@
@ void r3df_s_white_<8|16>p(r3df_kspan *k): the same loops for Z-buffered spans (\z 1): the depth is D >> 8, stepped by dD a
@ pixel (word 56 of the frame, 64 bytes there) and not with the factor; r5 is -dden all the same, for the factor's second
@ difference. With k->over the span lies over the clear plane: no depth test when all of it is nearer than 0xFFFFFF.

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
    .equ K_OVER, 192
    .equ KF_NOEND, 0x200000
    .equ KF_OPAQUETEX, 0x100000
    .equ CUT_WPASS, 2
    .equ ONE, 1 << 17               @ one pixel in r1

@ the W depth ((Dacc >> 8) << ws) into \rd
    .macro SPWDEPTH rd, ws, z=0
    .if \z
    mov     \rd, r7, lsr #8
    .elseif \ws == 8
    bic     \rd, r7, #0xFF
    .else
    mov     \rd, r7, asr #8
    .if \ws
    mov     \rd, \rd, lsl #\ws
    .endif
    .endif
    .endm

@ a span's set-up (one for the six loops of an index width); r0 = k, r1 = the loop (SPWLOOP's first pixel)
    .macro SPWSETUP w16, z=0
    push    {r4-r11, lr}
    ldr     r2, 94f
    sub     sp, sp, #(56 + 8 * \z)
    str     r1, [sp, #48]
    str     r2, [sp, #52]
    @ the texture
    ldr     r1, [r0, #K_SHT]
    ldr     r12, [r0, #K_MASKS]
    ldr     r2, [r0, #K_MASKT]
    .if \w16
    ldr     r3, [r0, #K_TEX16]
    .else
    ldr     r3, [r0, #K_TEX8]
    .endif
    ldr     r4, [r0, #K_LUT]
    ldr     r5, [r0, #K_CO]
    mov     r2, r2, lsl r1
    .if \w16
    mov     r12, r12, lsl #1
    mov     r2, r2, lsl #1
    .endif
    sub     r5, r5, #4
    stmia   sp, {r2-r5}
    sub     r12, r12, #ONE          @ maskS and a count of -1
    @ the edge segments: [0, e0) attr, [e0, e1) attrI, [e1, n) attr (e0 <= e1, clamped to [0, n]); empty ones dropped
    ldr     lr, [r0, #K_N]
    ldr     r4, [r0, #K_ATTR]
    ldr     r5, [r0, #K_ATTRI]
    str     r12, [sp, #28]
    str     r12, [sp, #36]
    cmp     r4, r5
    beq     22f                     @ one attribute: one segment
    ldr     r2, [r0, #K_E0]
    ldr     r3, [r0, #K_E1]
    cmp     r2, #0
    movlt   r2, #0
    cmp     r2, lr
    movgt   r2, lr                  @ e0c
    cmp     r3, #0
    movlt   r3, #0
    cmp     r3, lr
    movgt   r3, lr                  @ e1c >= e0c
    subs    r6, r3, r2              @ interior pixels
    beq     21f                     @ none: every pixel an edge pixel
    sub     r7, lr, r3              @ pixels after e1c
    add     r6, r12, r6, lsl #17
    add     r7, r12, r7, lsl #17    @ (none: negative)
    cmp     r2, #0
    beq     20f
    add     r2, r12, r2, lsl #17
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
22: add     lr, r12, lr, lsl #17
    str     lr, [sp, #44]           @ (n, r5)
    str     r5, [sp, #16]
23:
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
    .if \z
    ldr     r5, [r0, #K_DDEN]
    ldr     r12, [r0, #K_DD]
    ldr     r7, [r0, #K_D]          @ D
    rsb     r5, r5, #0
    str     r12, [sp, #56]
    mul     r6, r5, lr              @ -m dden
    .else
    ldr     r5, [r0, #K_DD]         @ dW
    ldr     r7, [r0, #K_D]
    mul     r6, r5, lr              @ m dW
    mla     r7, r5, r12, r7         @ Dacc
    .endif
    ldr     r2, [r0, #K_R]          @ rem
    ldr     r3, [r0, #K_DEN]        @ den
    ldr     r4, [r0, #K_C]
    mul     r12, r3, lr
    sub     r4, r4, r12
    add     r4, r4, r6              @ delta = c - m den - m dden (dden = -dW)
    ldr     r1, [sp, #44]
    ldr     r0, [r0, #K_DP]
    str     r0, [sp, #44]
    ldr     pc, [sp, #48]
    .endm

@ the loop for one (index width, depth shift, opaque-texture) case, entered at \name
    .macro SPWNEXT w16
    ldr     r1, [sp, #28]
    ldr     r12, [sp, #44]          @ the run's first pixel
    cmp     r1, #0
    blt     .Lspwend\w16
    str     r0, [sp, #44]
    cmp     r12, r0
    blne    .Lspwfill\w16
    ldr     r12, [sp, #32]
    str     r12, [sp, #16]
    ldr     r12, [sp, #36]
    str     r12, [sp, #28]
    ldr     r12, [sp, #40]
    str     r12, [sp, #32]
    mvn     r12, #0
    str     r12, [sp, #36]
    .endm
    .macro SPWHOLE w16
    ldr     r12, [sp, #44]
    str     r0, [sp, #44]
    sub     lr, r0, #4
    cmp     r12, lr
    blne    .Lspwfillp\w16
    subs    r1, r1, #ONE
    .endm
    .macro SPWFIX z=0
    @ corrections of q by one: the increment was larger (rem >= den) or smaller (rem < 0). m itself changes only when
    @ this pixel or the next one would need another (r3df_arm.S P1W: half as many corrections, EXP-0118)
5:  ldr     r12, [sp, #20]          @ dS
    ldr     lr, [sp, #24]           @ dTsc
    cmp     r2, #0
    blt     6f
51: sub     r2, r2, r3              @ rem -= den
    add     r4, r4, r5              @ delta -= dden
    .if !\z
    add     r7, r7, r5
    .endif
    add     r8, r8, r12
    add     r10, r10, lr
    cmp     r2, r3
    bge     52f
    add     lr, r2, r4
    add     lr, lr, r5
    cmp     lr, r3                  @ rem + delta >= den + dden: the next pixel's, too
    blt     1b
    ldr     lr, [sp, #24]
52: sub     r4, r4, r3              @ m + 1: delta -= den + dden
    add     r4, r4, r5
    add     r6, r6, r5
    add     r9, r9, r12
    add     r11, r11, lr
    cmp     r2, r3
    bge     51b
    b       1b
6:  adds    r2, r2, r3              @ rem += den
    sub     r4, r4, r5              @ delta += dden
    .if !\z
    sub     r7, r7, r5
    .endif
    sub     r8, r8, r12
    sub     r10, r10, lr
    bmi     62f
    adds    lr, r2, r4              @ rem + delta < 0: the next pixel's, too
    bpl     1b
    ldr     lr, [sp, #24]
62: add     r4, r4, r3              @ m - 1: delta += den + dden
    sub     r4, r4, r5
    sub     r6, r6, r5
    sub     r9, r9, r12
    sub     r11, r11, lr
    cmp     r2, #0
    blt     6b
    b       1b
    .endm
    .macro SPWLOOP name, w16, ws, opq, z=0
    @ the next pixel: the factor by the last increment, then corrected (r3df_arm.S P1W)
4:
    .if \z
    ldr     lr, [sp, #56]
    .endif
    sub     r3, r3, r5              @ den += dden
    add     r2, r2, r4              @ rem += delta
    add     r4, r4, r6, lsl #1      @ delta -= 2 m dden
    .if \z
    add     r7, r7, lr              @ D += dD
    .else
    add     r7, r7, r6              @ Dacc += m dW
    .endif
    add     r8, r8, r9              @ Sacc += m dS
    add     r10, r10, r11           @ Tsc += m dTsc
    cmp     r2, r3                  @ unsigned: rem >= den, or rem < 0
    bhs     5f
\name:
1:  ldr     r12, [r0], #4           @ the old depth
    SPWDEPTH lr, \ws, \z
    cmp     r12, lr
    ble     3f
    .if \opq
    str     lr, [r0, #-4]
    .endif
    ldmia   sp, {r12, lr}           @ maskTsh, tex
    and     r12, r12, r10, lsr #(16 - \w16)
    add     lr, lr, r12
    and     r12, r1, r8, lsr #(16 - \w16) @ (r1's low bits: maskS)
    .if \w16
    ldrh    r12, [lr, r12]
    .else
    ldrb    r12, [lr, r12]
    .endif
    ldr     lr, [sp, #8]            @ lut
    .if \opq
    subs    r1, r1, #ONE            @ (in the loads' delay)
    .endif
    ldr     r12, [lr, r12, lsl #2]
    .if !\opq
    SPWDEPTH lr, \ws, \z
    tst     r12, #0xFC0000
    beq     3f                      @ alpha 0: not drawn
    str     lr, [r0, #-4]
    .endif
    ldr     lr, [sp, #12]           @ co - 4
    .if !\opq
    subs    r1, r1, #ONE
    .endif
    orr     r12, r12, #0x4000000
    str     r12, [r0, lr]           @ the colour
    bpl     4b
    @ the segment's end: the next one, or the span's end
9:  SPWNEXT \w16
    b       4b
    @ not drawn: the run before this pixel ends
3:  SPWHOLE \w16
    bpl     4b
    b       9b
    SPWFIX \z
    .endm
    @ the same for a span over pixels nothing was drawn on (EXP-0118: outside the line's drawn range, over a clear plane at
    @ 0xFFFFFF): nearer than what is there, whatever its depth, so the old depth is not read (a data-cache miss every
    @ eight pixels) and no pixel is hidden
    .macro SPWCLEAR name, w16, ws, opq, z=0
    .balign 32
4:
    .if \z
    ldr     lr, [sp, #56]
    .endif
    sub     r3, r3, r5
    add     r2, r2, r4
    add     r4, r4, r6, lsl #1
    .if \z
    add     r7, r7, lr
    .else
    add     r7, r7, r6
    .endif
    add     r8, r8, r9
    add     r10, r10, r11
    cmp     r2, r3
    bhs     5f
\name:
1:
    .if \opq
    SPWDEPTH lr, \ws, \z
    str     lr, [r0], #4
    .else
    add     r0, r0, #4
    .endif
    ldmia   sp, {r12, lr}           @ maskTsh, tex
    and     r12, r12, r10, lsr #(16 - \w16)
    add     lr, lr, r12
    and     r12, r1, r8, lsr #(16 - \w16)
    .if \w16
    ldrh    r12, [lr, r12]
    .else
    ldrb    r12, [lr, r12]
    .endif
    ldr     lr, [sp, #8]            @ lut
    .if \opq
    subs    r1, r1, #ONE
    .endif
    ldr     r12, [lr, r12, lsl #2]
    .if !\opq
    SPWDEPTH lr, \ws, \z
    tst     r12, #0xFC0000
    beq     3f
    str     lr, [r0, #-4]
    .endif
    ldr     lr, [sp, #12]           @ co - 4
    .if !\opq
    subs    r1, r1, #ONE
    .endif
    orr     r12, r12, #0x4000000
    str     r12, [r0, lr]
    bpl     4b
9:  SPWNEXT \w16
    b       4b
    .if !\opq
3:  SPWHOLE \w16
    bpl     4b
    b       9b
    .endif
    SPWFIX \z
    .endm

@ the entry: the checks (spw_ok), then the loop for dlsh and the texture
    .macro SPWCHECK                 @ to 90 when not; r2 dlsh, r12 the flags
    ldr     r12, [r0, #K_FLAGS]
    ldr     r2, [r0, #K_DD]
    ldr     r3, [r0, #K_DDEN]
    tst     r12, #KF_NOEND
    beq     90f
    cmn     r2, r3                  @ dden == -dD
    bne     90f
    ldr     r1, [r0, #K_DSH]
    ldr     r2, [r0, #K_E0]
    ldr     r3, [r0, #K_E1]
    cmp     r1, #8
    bne     90f
    cmp     r2, r3
    bgt     90f
    ldr     r2, 91f
    ldr     r3, [r0, #K_ONLYTRANS]
    ldr     r2, [r2]
    tst     r2, #CUT_WPASS
    beq     90f
    ldr     r2, [r0, #K_DLSH]
    cmp     r3, #0
    bxne    lr                      @ a white pixel is opaque: nothing to draw (no end state with NOEND)
    tst     r2, #3
    bne     90f
    cmp     r2, #8
    bhi     90f
    .endm
    .macro SPWENTRY name, w16, fallback
    .section .text.\name,"ax",%progbits
    .global \name
    .type \name, %function
    .balign 32
\name:
    SPWCHECK
    adr     r3, 93f
    tst     r12, #KF_OPAQUETEX
    addne   r3, r3, #12
    ldr     r1, [r3, r2]            @ (dlsh 0/4/8: a word each)
    SPWSETUP \w16
98: add     sp, sp, #56
    pop     {r4-r11, pc}
90: b       \fallback
    .balign 4
91: .word   r3df_cuts
94: .word   98b
    .global r3df_spw\w16\()_loops
r3df_spw\w16\()_loops:               @ [opaque texture][dlsh / 4]
93: .word   .Lspw\w16\()_0_0, .Lspw\w16\()_0_4, .Lspw\w16\()_0_8
    .word   .Lspw\w16\()_1_0, .Lspw\w16\()_1_4, .Lspw\w16\()_1_8
    @ the attribute of the run from r12 up to r0 (.Lspwfillp: to the pixel before r0), more of the span to come
.Lspwfillp\w16:
    push    {r0-r3, lr}
    sub     r1, r0, #4
    b       1f
.Lspwfill\w16:
    push    {r0-r3, lr}
    mov     r1, r0
1:  ldr     r0, [sp, #20 + 16]
    sub     lr, r1, r12
    add     r12, r12, #1024
    mov     r1, r0
    mov     r2, r0
    mov     r3, r0
    subs    lr, lr, #16
    blt     3f
2:  stmia   r12!, {r0-r3}
    subs    lr, lr, #16
    bge     2b
3:  tst     lr, #8
    stmiane r12!, {r0, r1}
    tst     lr, #4
    strne   r0, [r12]
    pop     {r0-r3, pc}
    @ the same at the span's end: no other register is needed any more
.Lspwend\w16:
    ldr     lr, [sp, #16]
    subs    r1, r0, r12
    beq     3f
    add     r12, r12, #1024
    mov     r2, lr
    mov     r3, lr
    mov     r4, lr
    subs    r1, r1, #16
    blt     2f
1:  stmia   r12!, {r2-r4, lr}
    subs    r1, r1, #16
    bge     1b
2:  tst     r1, #8
    stmiane r12!, {r2, r3}
    tst     r1, #4
    strne   r2, [r12]
3:  ldr     pc, [sp, #52]
    SPWLOOP .Lspw\w16\()_1_0, \w16, 0, 1
    SPWLOOP .Lspw\w16\()_1_4, \w16, 4, 1
    SPWLOOP .Lspw\w16\()_1_8, \w16, 8, 1
    SPWLOOP .Lspw\w16\()_0_0, \w16, 0, 0
    SPWLOOP .Lspw\w16\()_0_4, \w16, 4, 0
    SPWLOOP .Lspw\w16\()_0_8, \w16, 8, 0
    .size \name, . - \name
    .endm

    SPWENTRY r3df_spw_white8_arm, 0, r3df_k_white_8w
    SPWENTRY r3df_spw_white16_arm, 1, r3df_k_white_16w

    .section .palextx,"ax",%progbits
    .global r3df_spwc_loops
    .balign 4
r3df_spwc_loops:                    @ [16-bit indices][opaque texture][dlsh / 4]
    .word   .Lspwc0_0_0, .Lspwc0_0_4, .Lspwc0_0_8, .Lspwc0_1_0, .Lspwc0_1_4, .Lspwc0_1_8
    .word   .Lspwc1_0_0, .Lspwc1_0_4, .Lspwc1_0_8, .Lspwc1_1_0, .Lspwc1_1_4, .Lspwc1_1_8
    @ void r3df_spwc_white<8|16>_arm(r3df_kspan *k): r3df_spw_white<8|16>_arm for a span over the clear plane
    .macro SPWCENTRY name, w16, plain
    .global \name
    .type \name, %function
    .balign 32
\name:
    SPWCHECK
    ldr     r3, 93f
    tst     r12, #KF_OPAQUETEX
    addne   r3, r3, #12
    ldr     r1, [r3, r2]
    SPWSETUP \w16
98: add     sp, sp, #56
    pop     {r4-r11, pc}
90: b       \plain
    .balign 4
91: .word   r3df_cuts
93: .word   r3df_spwc_loops + 24 * \w16
94: .word   98b
    .size \name, . - \name
    .endm
    SPWCENTRY r3df_spwc_white8_arm, 0, r3df_spw_white8_arm
    SPWCENTRY r3df_spwc_white16_arm, 1, r3df_spw_white16_arm
    SPWCLEAR .Lspwc0_1_0, 0, 0, 1
    SPWCLEAR .Lspwc0_1_4, 0, 4, 1
    SPWCLEAR .Lspwc0_1_8, 0, 8, 1
    SPWCLEAR .Lspwc0_0_0, 0, 0, 0
    SPWCLEAR .Lspwc0_0_4, 0, 4, 0
    SPWCLEAR .Lspwc0_0_8, 0, 8, 0
    SPWCLEAR .Lspwc1_1_0, 1, 0, 1
    SPWCLEAR .Lspwc1_1_4, 1, 4, 1
    SPWCLEAR .Lspwc1_1_8, 1, 8, 1
    SPWCLEAR .Lspwc1_0_0, 1, 0, 0
    SPWCLEAR .Lspwc1_0_4, 1, 4, 0
    SPWCLEAR .Lspwc1_0_8, 1, 8, 0

    .section .palextz,"ax",%progbits
    @ the Z-buffered spans' entries: an end state wanted, a depth shift or a span of equal W, Z and T (r3df_k_white_8p has
    @ loops for flat rows) go to \fallback
    .macro SPZENTRY name, w16, fallback
    .global \name
    .type \name, %function
    .balign 32
\name:
    ldr     r12, [r0, #K_FLAGS]
    ldr     r1, [r0, #K_DSH]
    ldr     r2, [r0, #K_DLSH]
    tst     r12, #KF_NOEND
    beq     90f
    ldr     r3, [r0, #K_ONLYTRANS]
    eor     r1, r1, #8
    orrs    r1, r1, r2
    bne     90f
    cmp     r3, #0
    bxne    lr                      @ a white pixel is opaque: nothing to draw
    ldr     r1, [r0, #K_E0]
    ldr     r2, [r0, #K_E1]
    ldr     r3, [r0, #K_DD]
    cmp     r1, r2
    bgt     90f
    .if !\w16
    ldr     r1, [r0, #K_DDEN]
    ldr     r2, [r0, #K_DT]
    orr     r1, r1, r3
    orrs    r1, r1, r2
    beq     90f
    .endif
    ldr     r2, [r0, #K_OVER]
    ldr     r1, 93f
    tst     r12, #KF_OPAQUETEX
    addne   r1, r1, #4
    cmp     r2, #0
    bne     2f
1:  ldr     r1, [r1]
    SPWSETUP \w16, 1
98: add     sp, sp, #64
    pop     {r4-r11, pc}
2:  @ over the clear plane: both ends nearer (the depth is linear)
    ldr     r2, [r0, #K_D]
    ldr     r12, [r0, #K_N]
    cmn     r2, #0x100
    bcs     1b
    mla     r2, r3, r12, r2
    sub     r2, r2, r3
    cmn     r2, #0x100
    addcc   r1, r1, #8
    b       1b
90: b       \fallback
    .balign 4
93: .word   .Lspz\w16\()_loops
94: .word   98b
    .global r3df_spz\w16\()_loops
r3df_spz\w16\()_loops:              @ [over the clear plane][opaque texture]
.Lspz\w16\()_loops:
    .word   .Lspz\w16\()_0, .Lspz\w16\()_1, .Lspzc\w16\()_0, .Lspzc\w16\()_1
    .size \name, . - \name
    .endm
    SPZENTRY r3df_s_white_8p, 0, r3df_k_white_8p
    SPWCLEAR .Lspzc0_1, 0, 0, 1, 1
    SPWCLEAR .Lspzc0_0, 0, 0, 0, 1
    .balign 32
    SPWLOOP .Lspz0_1, 0, 0, 1, 1
    .balign 32
    SPWLOOP .Lspz0_0, 0, 0, 0, 1
    SPZENTRY r3df_s_white_16p, 1, r3df_k_white_16p
    SPWCLEAR .Lspzc1_1, 1, 0, 1, 1
    SPWCLEAR .Lspzc1_0, 1, 0, 0, 1
    .balign 32
    SPWLOOP .Lspz1_1, 1, 0, 1, 1
    .balign 32
    SPWLOOP .Lspz1_0, 1, 0, 0, 1
