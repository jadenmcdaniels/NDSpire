@ r3dx_spl_arm.S (EXP-0118): the perspective W-buffered spans of the textured classes that are not white, ARMv5TE, ARM
@ state, aligned accesses only. The two-pass kernels (r3df_span.c k2_body) went over such a span three times: the factor
@ and the depth test into a list of {u, p, d} (r3df_p1_w<ws>_arm), the texels into the list (r3df_p2a_*), the colours
@ (r3df_p2b_*). Here the first two are one loop, with S, T and the depth stepped along the factor as in r3df_spw_arm.S,
@ and a pixel whose texel has alpha 0 is not in the list at all (two thirds of the listed pixels of zeldaph's translucent
@ polygons).
@
@ void r3df_s_<mod|gour>_<8|16>w(r3df_kspan *k), r3df_s_<trans|transnd>_8w: a span that is not as below goes to the
@ two-pass kernel r3df_k_<class>_<8|16>w: R3DF_KF_NOEND (nobody reads the span's end state), dden == -dD, dsh 8 with dlsh
@ 0, 4 or 8, or dsh 12 with dlsh 0; not onlyTrans; S and dS multiples of 16 (every perspective span's: s << 12, ds << 4).
@
@ Loop registers: r0 dp (post-incremented), r1 the pixels left less one << 17 | maskS (<< 1 for 16-bit indices), r2 rem,
@ r3 den, r4 delta, r5 dW (= -dden), r6 m dW, r7 Dacc, r8 Sacc << 5 | u, r9 m dS', r10 Tsc, r11 m dTsc, r12 / lr scratch.
@ S << 5 keeps the 11 texel bits of S (maskS has 10 at most) and has nine 0 bits below, room for u (0 .. 256): dS' is
@ (dS << 5) + 1.
@ Frame: 0 maskT << shT (<< 1 for 16-bit indices), 4 tex, 8 lut, 12 the list's end, 16 dS', 20 dTsc, 24 the return,
@ 28 the loop, 32 dD (\z), 36 k, 40 dW (the last two as in P1W's frame, r3df_arm.S: r3df_p1_trim_arm wants them).
@
@ void r3df_s_<mod|gour|trans|transnd>_<8|16>p(r3df_kspan *k): the Z-buffered spans (\z 1), whose depth is D >> 8, stepped
@ by dD a pixel (r5 is -dden all the same, for the factor's second difference). With k->over an opaque class's span lies over
@ the clear plane (\ov 1): no depth test when all of it is nearer than 0xFFFFFF.

    .syntax unified
    .arm

    .equ K_S, 0
    .equ K_DS, 8
    .equ K_DT, 12
    .equ K_D, 16
    .equ K_DD, 20
    .equ K_Q, 48
    .equ K_DDEN, 64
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
    .equ K_DSH, 164
    .equ K_DLSH, 168
    .equ K_FLAGS, 172
    .equ K_COLOR, 136
    .equ K_ONLYTRANS, 176
    .equ K_OVER, 192
    .equ KF_NOEND, 0x200000
    .equ ONE, 1 << 17               @ one pixel in r1

    .section .palext,"ax",%progbits

    @ the W depth: (Dacc >> 8) << ws, or Dacc >> 12 for ws -4
    .macro SPLDEPTH rd, ws, z=0
    .if \z
    mov     \rd, r7, lsr #8
    .elseif \ws == 8
    bic     \rd, r7, #0xFF
    .elseif \ws < 0
    mov     \rd, r7, asr #(8 - (\ws))
    .else
    mov     \rd, r7, asr #8
    .if \ws
    mov     \rd, \rd, lsl #\ws
    .endif
    .endif
    .endm

    @ the loop, entered at \name. tr 0: the depth is written, items {u, p, texel}; 1: items {texel, p, d}
    .macro SPLLOOP name, w16, ws, tr, z=0, ov=0
    .balign 32
4:
    .if \z
    ldr     lr, [sp, #32]
    .endif
    sub     r3, r3, r5              @ den += dden
    add     r2, r2, r4              @ rem += delta
    add     r4, r4, r6, lsl #1      @ delta -= 2 m dden
    .if \z
    add     r7, r7, lr              @ D += dD
    .else
    add     r7, r7, r6              @ Dacc += m dW
    .endif
    add     r8, r8, r9              @ Sacc += m dS'
    add     r10, r10, r11           @ Tsc += m dTsc
    cmp     r2, r3                  @ unsigned: rem >= den, or rem < 0
    bhs     5f
\name:
    .if \tr
    @ the texel first: of zeldaph's and nsmb-map's pixels here a half has alpha 0 and a twentieth is hidden, and the old
    @ depth under a transparent run is not read (a data-cache miss every eight pixels)
1:  ldmia   sp, {r12, lr}           @ maskTsh, tex
    and     r12, r12, r10, lsr #(16 - \w16)
    add     lr, lr, r12
    and     r12, r1, r8, lsr #(21 - \w16) @ (r1's low bits: maskS)
    .if \w16
    ldrh    r12, [lr, r12]
    .else
    ldrb    r12, [lr, r12]
    .endif
    ldr     lr, [sp, #8]            @ lut
    add     r0, r0, #4
    ldr     r12, [lr, r12, lsl #2]
    ldr     lr, [sp, #12]
    tst     r12, #0xFC0000
    beq     3f                      @ alpha 0: not drawn
    str     r12, [lr]               @ (an item only when the list's end moves)
    ldr     r12, [r0, #-4]          @ the old depth
    SPLDEPTH lr, \ws, \z
    cmp     r12, lr
    ble     3f
    ldr     r12, [sp, #12]
    subs    r1, r1, #ONE
    str     lr, [r12, #8]
    sub     lr, r0, #4
    str     lr, [r12, #4]
    add     r12, r12, #12
    str     r12, [sp, #12]
    .else
1:
    .if \ov
    add     r0, r0, #4
    .else
    ldr     r12, [r0], #4           @ the old depth
    SPLDEPTH lr, \ws, \z
    cmp     r12, lr
    ble     3f
    .endif
    ldmia   sp, {r12, lr}           @ maskTsh, tex
    and     r12, r12, r10, lsr #(16 - \w16)
    add     lr, lr, r12
    and     r12, r1, r8, lsr #(21 - \w16) @ (r1's low bits: maskS)
    .if \w16
    ldrh    r12, [lr, r12]
    .else
    ldrb    r12, [lr, r12]
    .endif
    ldr     lr, [sp, #8]            @ lut
    ldr     r12, [lr, r12, lsl #2]
    SPLDEPTH lr, \ws, \z
    tst     r12, #0xFC0000
    beq     3f
    str     lr, [r0, #-4]
    ldr     lr, [sp, #12]
    subs    r1, r1, #ONE            @ (in the load's delay)
    str     r12, [lr, #8]
    mov     r12, r8, lsl #23
    mov     r12, r12, lsr #23
    str     r12, [lr], #12          @ u
    sub     r12, r0, #4
    str     r12, [lr, #-8]
    str     lr, [sp, #12]
    .endif
    bpl     4b
    ldr     pc, [sp, #24]
3:  subs    r1, r1, #ONE
    bpl     4b
    ldr     pc, [sp, #24]
    @ corrections of the factor by one (r3df_spw_arm.S SPWLOOP)
5:  ldr     r12, [sp, #16]          @ dS'
    ldr     lr, [sp, #20]           @ dTsc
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
    ldr     lr, [sp, #20]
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
    ldr     lr, [sp, #20]
62: add     r4, r4, r3              @ m - 1: delta += den + dden
    sub     r4, r4, r5
    sub     r6, r6, r5
    sub     r9, r9, r12
    sub     r11, r11, lr
    cmp     r2, #0
    blt     6b
    b       1b
    .endm

    @ the set-up: r0 k, r2 dW, r3 the entry's {loop, return} for the depth shift. The hidden ends are taken off first
    @ (r3df_p1_trim_arm: r1 and r2 the pixels left and k's factor; with none left it returns from here)
    .macro SPLSETUP w16, z=0
    .balign 32
    .if \z
.Lsplsetz\w16:
    .else
.Lsplset\w16:
    .endif
    push    {r4-r11, lr}
    push    {r0, r2}
    ldr     r1, [r0, #K_N]
    ldr     r2, [r0, #K_DP]
    .if \z
    ldr     r12, [r0, #K_DD]
    ldmia   r3, {r3, r4}
    sub     sp, sp, #36
    str     r12, [sp, #32]
    .else
    mov     r11, r3
    cmp     r1, #16
    blhs    r3df_p1_trim_arm
    ldmia   r11, {r3, r4}
    sub     sp, sp, #36
    .endif
    ldr     lr, [r0, #K_SHT]
    str     r4, [sp, #24]           @ the return
    str     r3, [sp, #28]           @ the loop
    ldr     r12, [r0, #K_MASKS]
    ldr     r4, [r0, #K_MASKT]
    .if \w16
    ldr     r5, [r0, #K_TEX16]
    mov     r12, r12, lsl #1
    mov     r4, r4, lsl #1
    .else
    ldr     r5, [r0, #K_TEX8]
    .endif
    ldr     r9, [r0, #K_DS]
    ldr     r11, [r0, #K_DT]
    ldr     r6, [r0, #K_LUT]
    ldr     r7, 1f
    mov     r4, r4, lsl lr
    mov     r9, r9, lsl #5
    mov     r11, r11, lsl lr        @ dTsc
    add     r9, r9, #1              @ dS'
    stmia   sp, {r4-r7, r9, r11}
    sub     r12, r12, #ONE
    add     r1, r12, r1, lsl #17    @ maskS and the pixels less one
    ldmia   r0, {r8, r10}           @ S T
    add     r12, r0, #K_Q
    mov     r8, r8, lsl #5
    mov     r10, r10, lsl lr
    ldr     lr, [r0, #K_D]
    ldmia   r12, {r3-r7, r12}       @ q r den c dden m
    mov     r0, r2                  @ dp
    mla     r8, r9, r3, r8          @ Sacc
    mla     r10, r11, r3, r10       @ Tsc
    rsb     r7, r7, #0              @ dW
    .if !\z
    mla     lr, r7, r3, lr          @ Dacc
    .endif
    mul     r9, r12, r9             @ m dS'
    mul     r11, r12, r11           @ m dTsc
    mov     r2, r4                  @ rem
    mov     r3, r5                  @ den
    mul     r4, r12, r5
    mov     r5, r7
    mov     r7, lr
    sub     r4, r6, r4
    mul     r6, r12, r5             @ m dW
    add     r4, r4, r6              @ delta = c - m den - m dden
    ldr     pc, [sp, #28]
1:  .word   r3df_k2list
    .endm

    SPLSETUP 0
    SPLSETUP 1

    @ after the loop: the list's colours, and the attribute of the edge pixels
    .macro SPLCOLOURS p2b, edges
98: ldr     r0, [sp, #36]
    ldr     r2, [sp, #12]
    ldr     r1, 91f
    add     sp, sp, #44
    subs    r2, r2, r1
    popeq   {r4-r11, pc}
    ldr     r3, 92f
    mov     r2, r2, lsr #2
    ldr     r4, [r0, #K_ATTR]
    ldr     r5, [r0, #K_ATTRI]
    mul     r2, r3, r2              @ the items (12 bytes each)
    cmp     r4, r5
    popeq   {r4-r11, lr}
    beq     \p2b
    mov     r4, r0
    mov     r5, r2
    sub     sp, sp, #4              @ (SP a multiple of 8 at a call)
    bl      \p2b
    mov     r0, r4
    mov     r1, r5
    add     sp, sp, #4
    pop     {r4-r11, lr}
    b       \edges
    .endm

    @ the entry: the checks, then the set-up with the loop of the depth shift; after the loop the colours (r3df_p2b_*)
    @ and, where the span has edge pixels, their attribute (r3dx_vcol.c)
    .macro SPLENTRY name, w16, tr, p2b, edges, fallback
    .global \name
    .type \name, %function
    .balign 32
\name:
    ldr     r12, [r0, #K_FLAGS]
    ldr     r2, [r0, #K_DD]
    ldr     r3, [r0, #K_DDEN]
    tst     r12, #KF_NOEND
    beq     90f
    cmn     r2, r3                  @ dden == -dD
    bne     90f
    ldr     r1, [r0, #K_DSH]
    ldr     r3, [r0, #K_DLSH]
    ldr     r12, [r0, #K_ONLYTRANS]
    sub     r1, r1, #8
    cmp     r3, #16                 @ (dlsh 16, W of 29 bits and more: no loop, and not dsh 12's number)
    add     r1, r3, r1, lsl #2      @ dlsh (dsh 8), or 16 (dsh 12)
    cmplo   r1, #17
    bhs     90f
    cmp     r12, #0
    ldr     r3, [r0, #K_S]
    ldr     r12, [r0, #K_DS]
    bne     90f
    tst     r1, #3
    orr     r12, r12, r3
    tsteq   r12, #15
    bne     90f
    adr     r3, 93f
    ldr     r12, [r3, r1, lsl #1]!
    cmp     r12, #0                 @ (dlsh 12: no loop)
    bne     .Lsplset\w16
90: b       \fallback
    SPLCOLOURS \p2b, \edges
    .balign 4
91: .word   r3df_k2list
92: .word   0xAAAAAAAB              @ 1 / 3
93: .word   .Lspl\w16\()\tr\()_0, 98b, .Lspl\w16\()\tr\()_4, 98b, .Lspl\w16\()\tr\()_8, 98b, 0, 0, .Lspl\w16\()\tr\()_12, 98b
    .size \name, . - \name
    .endm

    SPLENTRY r3df_s_gour_8w, 0, 0, r3df_p2b_gour_arm, r3df_edges_o, r3df_k_gour_8w
    SPLENTRY r3df_s_gour_16w, 1, 0, r3df_p2b_gour_arm, r3df_edges_o, r3df_k_gour_16w
    SPLENTRY r3df_s_mod_8w, 0, 0, r3df_p2b_mod_arm, r3df_edges_o, r3df_k_mod_8w
    SPLENTRY r3df_s_mod_16w, 1, 0, r3df_p2b_mod_arm, r3df_edges_o, r3df_k_mod_16w
    SPLENTRY r3df_s_trans_8w, 0, 1, r3df_p2b_trans_arm, r3df_edges_t, r3df_k_trans_8w
    SPLENTRY r3df_s_transnd_8w, 0, 1, r3df_p2b_transnd_arm, r3df_edges_t, r3df_k_transnd_8w

    @ the Z-buffered spans' entries. A translucent span of equal W, Z and T with a white polygon: r3df_k_trans_8p has a loop
    @ for flat rows
    .macro SPLZENTRY name, w16, tr, p2b, edges, fallback, flat=0
    .global \name
    .type \name, %function
    .balign 32
\name:
    ldr     r12, [r0, #K_FLAGS]
    ldr     r1, [r0, #K_DSH]
    ldr     r2, [r0, #K_DLSH]
    ldr     r3, [r0, #K_ONLYTRANS]
    tst     r12, #KF_NOEND
    beq     90f
    eor     r1, r1, #8
    orr     r1, r1, r2
    orrs    r1, r1, r3
    ldr     r3, [r0, #K_S]
    ldr     r12, [r0, #K_DS]
    bne     90f
    orr     r12, r12, r3
    tst     r12, #15
    bne     90f
    .if \flat
    ldr     r1, [r0, #K_DDEN]
    ldr     r2, [r0, #K_DT]
    ldr     r3, [r0, #K_DD]
    orr     r1, r1, r2
    ldr     r2, [r0, #K_COLOR]
    orr     r1, r1, r3
    mvn     r3, #0xFF000000
    eor     r2, r2, r3
    orrs    r1, r1, r2
    beq     90f
    .endif
    .if \tr
    adr     r3, 93f
    b       .Lsplsetz\w16
    .else
    ldr     r12, [r0, #K_OVER]
    adr     r3, 93f
    cmp     r12, #0
    beq     .Lsplsetz\w16
    @ over the clear plane: both ends nearer (the depth is linear)
    ldr     r2, [r0, #K_D]
    ldr     r1, [r0, #K_DD]
    ldr     r12, [r0, #K_N]
    cmn     r2, #0x100
    bcs     .Lsplsetz\w16
    mla     r2, r1, r12, r2
    sub     r2, r2, r1
    cmn     r2, #0x100
    addcc   r3, r3, #8
    b       .Lsplsetz\w16
    .endif
90: b       \fallback
    SPLCOLOURS \p2b, \edges
    .balign 4
91: .word   r3df_k2list
92: .word   0xAAAAAAAB              @ 1 / 3
93: .word   .Lsplz\w16\()\tr, 98b
    .if !\tr
    .word   .Lsplzc\w16, 98b
    .endif
    .size \name, . - \name
    .endm

    SPLLOOP .Lspl00_0, 0, 0, 0
    SPLLOOP .Lspl00_4, 0, 4, 0
    SPLLOOP .Lspl00_8, 0, 8, 0
    SPLLOOP .Lspl00_12, 0, -4, 0
    SPLLOOP .Lspl10_0, 1, 0, 0
    SPLLOOP .Lspl10_4, 1, 4, 0
    SPLLOOP .Lspl10_8, 1, 8, 0
    SPLLOOP .Lspl10_12, 1, -4, 0
    SPLLOOP .Lspl01_0, 0, 0, 1
    SPLLOOP .Lspl01_4, 0, 4, 1
    SPLLOOP .Lspl01_8, 0, 8, 1
    SPLLOOP .Lspl01_12, 0, -4, 1

    @ void r3df_mod_lut_arm(uint32_t *dst, const uint32_t *src, uint32_t colour, uint32_t n): RGBA6 words (a colour table)
    @ modulated by a colour, ((t + 1) (c + 1) - 1) >> 6 = (t (c + 1) + c) >> 6 per channel, alpha too; 0 where the alpha
    @ comes to 0. n >= 1. The channels stay at their places (r3df_p2b_gour_arm): red and blue
    @ in one sum. r0 dst, r1 src, r2 t, r3 n, r4 / r5 / r6 cr + 1, cg + 1, cb + 1, r7 cr | cb << 12, r8 cg << 6,
    @ r9 0x3F03F, r10 / r12 scratch, r11 ca + 1, lr sum
    .macro MODLUT alpha
    .balign 32
1:
    .if \alpha
    mov     r12, r2, lsr #18
    mul     r12, r11, r12
    and     r10, r2, #0x3F
    add     r12, r12, r11
    sub     r12, r12, #1            @ ta (ca + 1) + ca
    movs    r12, r12, lsr #6
    beq     2f
    .else
    ands    r12, r2, #0xFC0000
    and     r10, r2, #0x3F
    beq     2f
    .endif
    mla     lr, r4, r10, r7
    and     r10, r2, #0x3F000
    mla     lr, r6, r10, lr
    and     r10, r2, #0xFC0
    mla     r10, r5, r10, r8
    .if \alpha
    mov     r12, r12, lsl #18
    .endif
    and     lr, r9, lr, lsr #6
    and     r10, r10, #0x3F000
    orr     lr, lr, r10, lsr #6
    orr     r12, lr, r12
2:  subs    r3, r3, #1
    ldrne   r2, [r1], #4            @ (after the last: not read)
    str     r12, [r0], #4
    bne     1b
    pop     {r4-r11, pc}
    .endm

    .global r3df_mod_lut_arm
    .type r3df_mod_lut_arm, %function
    .balign 32
r3df_mod_lut_arm:
    push    {r4-r11, lr}
    mov     r9, #0x3F
    orr     r9, r9, #0x3F000
    and     r7, r9, r2
    and     r8, r2, #0xFC0
    and     r4, r2, #0x3F
    mov     r5, r8, lsr #6
    and     r6, r2, #0x3F000
    mov     r11, r2, lsr #18
    mov     r6, r6, lsr #12
    and     r11, r11, #0x3F
    add     r4, r4, #1
    add     r5, r5, #1
    add     r6, r6, #1
    cmp     r11, #0x3F
    ldr     r2, [r1], #4
    beq     .Lmodlut0
    add     r11, r11, #1
    MODLUT 1
.Lmodlut0:
    MODLUT 0
    .size r3df_mod_lut_arm, . - r3df_mod_lut_arm

    @ uint32_t r3df_fog_line_arm(const int32_t *dp, intptr_t co, int n, const struct r3df_fogk *f): r3df_raster.c
    @ r3df_fog_line for n pixels (a multiple of 4) from dp on, with fog that blends the colour and a step of 1 or more (a
    @ shift of 10 at most); the attribute words OR'ed. The density of a depth is kept for the next pixel, and so is a
    @ colour's blend (four fogged pixels of five on zeldaph). Two channels in one word: 63 * 128 takes 13 bits, so red goes
    @ with alpha (18 bits on) and green with blue (moved to 16). The table's bytes are 7 bits, a colour word 27.
    @ r0 the attribute words, r1 co, r2 their end, r3 f, r7 the last blend, r8 the OR (in a group: its fog bits), r9 the
    @ last depth, r10 its density, r11 the last blend's colour (all ones: none), r12 the pixel's depth word
    .global r3df_fog_line_arm
    .type r3df_fog_line_arm, %function
    .balign 32
r3df_fog_line_arm:
    push    {r4-r11, lr}
    cmp     r2, #0
    add     r0, r0, #1024
    sub     sp, sp, #4
    add     r2, r0, r2, lsl #2
    mov     r8, #0
    mov     r9, #0x80000000         @ (no depth)
    mvn     r10, #0
    mvn     r11, #0
    ble     9f
1:  ldmia   r0!, {r4-r6, r12}
    orr     lr, r4, r5
    orr     lr, lr, r6
    orr     lr, lr, r12
    orr     r8, r8, lr
    tst     lr, #0x2000
    bne     2f
    cmp     r0, r2
    blo     1b
9:  mov     r0, r8
    add     sp, sp, #4
    pop     {r4-r11, pc}
2:  str     r8, [sp]
    and     r8, r4, #0x2000
    and     r5, r5, #0x2000
    orr     r8, r8, r5, lsl #1
    and     r6, r6, #0x2000
    orr     r8, r8, r6, lsl #2
    and     r12, r12, #0x2000
    orr     r8, r8, r12, lsl #3
    orr     r8, r8, #0x20000        @ (the end of the four)
    mov     r8, r8, lsr #13
    sub     r12, r0, #1040
3:  movs    r8, r8, lsr #1
    bcc     7f
    ldr     r4, [r12]
    ldr     r5, [r12, r1]
    cmp     r4, r9
    bne     5f
4:  cmp     r5, r11
    bne     6f
    str     r7, [r12, r1]
7:  add     r12, r12, #4
    cmp     r8, #1
    bne     3b
    ldr     r8, [sp]
    cmp     r0, r2
    blo     1b
    b       9b
    @ the density of depth r4
5:  movs    r9, r4
    rsbmi   r4, r4, #0
    mov     r4, r4, asr #9          @ / 512, towards 0
    rsbmi   r4, r4, #0
    add     r6, r3, #8
    ldmia   r6, {r5, r6, lr}        @ the offset, log2 of the step, the table
    sub     r4, r4, r5
    mov     r5, r4, asr r6
    sub     r4, r4, r5, lsl r6      @ between the entries
    subs    r5, r5, #1              @ the entry
    blt     51f
    cmp     r5, #31
    bge     52f
    add     lr, lr, r5
    ldrb    r5, [lr, #1]
    ldrb    lr, [lr]
    sub     r5, r5, lr
    mul     r4, r5, r4
    add     r4, r4, lr, lsl r6
    mov     r4, r4, lsr r6
53: cmp     r4, #127
    moveq   r4, #128
    cmp     r4, r10
    ldr     r5, [r12, r1]
    movne   r10, r4
    mvnne   r11, #0
    b       4b
51: ldrb    r4, [lr]
    b       53b
52: ldrb    r4, [lr, #31]
    b       53b
    @ the blend of colour r5
6:  mov     r11, r5
    and     r4, r5, #0x3F
    and     r5, r5, #0xFC0000
    orr     r4, r4, r5              @ red, alpha
    ldmia   r3, {r5, lr}            @ the fog's: red and alpha, green and blue
    rsb     r6, r10, #128
    mul     r5, r10, r5
    mla     r5, r6, r4, r5
    mov     r4, r11, lsr #6
    and     r4, r4, #0x3F
    and     r7, r11, #0x3F000
    orr     r4, r4, r7, lsl #4      @ green, blue
    mul     lr, r10, lr
    mla     lr, r6, r4, lr
    and     r7, r5, #0x1F80
    mov     r7, r7, lsr #7
    and     r5, r5, #0x7E000000
    orr     r7, r7, r5, lsr #7
    and     r4, lr, #0x1F80
    orr     r7, r7, r4, lsr #1
    and     lr, lr, #0x1F800000
    orr     r7, r7, lr, lsr #11
    orr     r7, r7, #0x4000000
    str     r7, [r12, r1]
    b       7b
    .size r3df_fog_line_arm, . - r3df_fog_line_arm

    @ the Z-buffered spans (behind everything: nothing of the W ones moves)
    .section .palextz,"ax",%progbits
    SPLSETUP 0, 1
    SPLSETUP 1, 1
    SPLZENTRY r3df_s_mod_8p, 0, 0, r3df_p2b_mod_arm, r3df_edges_o, r3df_k_mod_8p
    SPLZENTRY r3df_s_mod_16p, 1, 0, r3df_p2b_mod_arm, r3df_edges_o, r3df_k_mod_16p
    SPLZENTRY r3df_s_gour_8p, 0, 0, r3df_p2b_gour_arm, r3df_edges_o, r3df_k_gour_8p
    SPLZENTRY r3df_s_gour_16p, 1, 0, r3df_p2b_gour_arm, r3df_edges_o, r3df_k_gour_16p
    SPLZENTRY r3df_s_trans_8p, 0, 1, r3df_p2b_trans_arm, r3df_edges_t, r3df_k_trans_8p, 1
    SPLZENTRY r3df_s_trans_16p, 1, 1, r3df_p2b_trans_arm, r3df_edges_t, r3df_k_trans_16p
    SPLZENTRY r3df_s_transnd_8p, 0, 1, r3df_p2b_transnd_arm, r3df_edges_t, r3df_k_transnd_8p
    SPLZENTRY r3df_s_transnd_16p, 1, 1, r3df_p2b_transnd_arm, r3df_edges_t, r3df_k_transnd_16p
    SPLLOOP .Lsplz00, 0, 0, 0, 1
    SPLLOOP .Lsplz10, 1, 0, 0, 1
    SPLLOOP .Lsplz01, 0, 0, 1, 1
    SPLLOOP .Lsplz11, 1, 0, 1, 1
    SPLLOOP .Lsplzc0, 0, 0, 0, 1, 1
    SPLLOOP .Lsplzc1, 1, 0, 0, 1, 1

    .section .note.GNU-stack,"",%progbits
