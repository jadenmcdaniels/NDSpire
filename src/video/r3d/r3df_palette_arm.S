@ Opaque indexed jobs. The packed word is Z:21, edge:1, palette token:10.
    .syntax unified
    .arm
#include "r3df_scan_job.h"
    @ A signed comparison against 0 rejects holes, against -1 accepts all.
    .macro HOLE_LIMIT reg, flags
    tst     \flags, #FLAG_HOLE
    movne   \reg, #0
    mvneq   \reg, #0
    .endm

    @ Tile: r0 depth pointer, r1 count, r2 factor, r3 step, r4 packed base,
    @ r5 relative Z, r6 S0 << 8, r7 ds, r8 packed edge base,
    @ r9 S mask, r10 texture row, r11 hole limit.
    .macro TILE_PIXEL base
    ldr     ip, [r0], #4
    smlabt  lr, r7, r2, r6
    add     r2, r2, r3
    cmp     r5, ip, lsr #11
    bhs     .Lskip\@
    and     lr, r9, lr, lsr #12
    ldrb    lr, [r10, lr]
    cmp     lr, r11
    addgt   lr, lr, \base
    strgt   lr, [r0, #-4]
.Lskip\@:
    .endm
    @ r0 job base, r1..r2 halfword index range, r3 band row pointers.
    @ Stack words 0..3 hold the four arguments (r1 advances by two).
    @ Words 4..6 hold current job, absolute Y and exclusive row limit.
    @ Words 7.. hold a general job's constants and its row's, L_Q the row's
    @ perspective factors, a byte a pixel. SP stays aligned.
    .equ FRAME, 324
    .equ L_SP, 28                       @ the row's span
    .equ L_RCP, 32
    .equ L_SH, 36
    .equ L_MS, 40                       @ S mask
    .equ L_MT, 44                       @ (T mask << shift) | hole << 16
    .equ L_CAP, 48
    .equ L_NEXT, 52                     @ the runs after this one: n2 | n3 << 16
    .equ L_DS, 56
    .equ L_DT, 60
    .equ L_Q, 64
    .section .text.r3df_palette_band_arm,"ax",%progbits
    .global r3df_palette_band_arm
    .type r3df_palette_band_arm, %function
    .balign 32
r3df_palette_band_arm:
    push    {r4-r11, lr}
    sub     sp, sp, #FRAME
    stmia   sp, {r0-r3}
.Ljob:
    cmp     r1, r2
    beq     .Ldone
    ldrh    ip, [r1], #2
    ldr     r4, [r3, #BAND_START]
    str     r1, [sp, #4]
    add     r0, r0, ip, lsl #JOB_SHIFT
    ldrh    r1, [r0, #JOB_TOP]
    ldrh    r2, [r0, #JOB_BOT]
    ldr     r9, [r0, #JOB_FL]
    cmp     r1, r4
    movlo   r1, r4
    add     r4, r4, #BAND_LINES
    add     r2, r2, #1
    cmp     r2, r4
    movhi   r2, r4
    add     ip, sp, #16
    stmia   ip, {r0-r2}
    tst     r9, #(FLAG_TRANS|FLAG_GOUR|FLAG_MOD)
    bne     .Lspecial
    tst     r9, #FLAG_TILE
    beq     .Lgjob
.Lrow:
    and     ip, r1, #(BAND_LINES-1)
    ldr     r2, [r3, ip, lsl #2]
    ldr     r8, [r3, #BAND_BIAS]
    ldrh    r4, [r0, #JOB_TOP]
    ldr     r5, [r0, #JOB_CURVE]
    ldrh    r6, [r0, #JOB_BOT]
    sub     r7, r1, r4
    add     r5, r5, r7, lsl #3
    ldmia   r5, {r4, ip}           @ packed Z (bit 0=linear), vertical factor
    cmp     r7, #0
    cmpne   r1, r6
    add     r4, r4, r8
    mov     r5, r4, lsr #8
    mov     r8, r9, lsr #TOKEN_SHIFT
    orreq   r8, r8, #1024
    orr     r8, r8, r5, lsl #11
    mov     r7, r9
    HOLE_LIMIT r11, r9
    ldr     r3, [r0, #JOB_DT]
    ldr     r1, [r0, #JOB_T0]
    ldr     r9, [r0, #JOB_MASK]
    mul     r3, ip, r3
    add     r1, r1, r3, asr #9
    ldr     r10, [r0, #JOB_TEX]
    mov     lr, r9, lsr #20
    mov     r3, r9, lsl #12
    mov     r3, r3, lsr #22
    tst     r7, #FLAG_COLUMN
    bne     .Lcolumn
    and     r1, r3, r1, lsr #4
    add     r10, r10, r1, lsl lr
    @ Classify the wrapped row before computing S. Unclassified rows use
    @ the same interpolation and sampling as before.
    ldr     r3, [r0, #JOB_ROWS]
    cmp     r3, #0
    ldrbne  r3, [r3, r1]
    tst     r3, #1
    bne     .Luniform
    @ An opaque row of a cutout texture cannot sample the hole.
    tst     r3, #2
    mvnne   r11, #0
    tst     r4, #1                  @ linear, nonuniform
    bne     .Lback
    mov     r9, r9, lsl #22
    mov     r9, r9, lsr #22
    tst     r7, #FLAG_FIXED_S
    ldrsh   r6, [r0, #JOB_SL]
    ldrsh   r7, [r0, #JOB_SR]
    bne     .Lfixed
    ldrsh   r1, [r0, #JOB_EL]
    ldrsh   r3, [r0, #JOB_ER]
    sub     r1, r1, r6
    sub     r3, r3, r7
    mul     r1, ip, r1
    mul     r3, ip, r3
    add     r6, r6, r1, asr #9
    add     r7, r7, r3, asr #9
.Lfixed:
    subs    r7, r7, r6
    beq     .Lconstant
    mov     r6, r6, lsl #8
    mov     r1, r7, lsl #16
    cmp     r7, r1, asr #16
    bne     .Lback                  @ signed halfword delta for SMLABT
    .macro SCAN_X
    add     lr, r0, #JOB_X
    ldmia   lr, {r1, r3, ip, lr}
    add     ip, r1, ip
    add     lr, r3, lr
    str     ip, [r0, #JOB_X]
    str     lr, [r0, #JOB_XR]
    .endm
    .macro SCAN_WIDTH
    mov     r1, r1, lsr #16
    add     r0, r2, r1, lsl #2
    rsb     r1, r1, r3, lsr #16
    add     r1, r1, #1
    .endm
.Lsample:
    mov     r4, r8
    orr     r8, r8, #1024
    SCAN_X
    ldr     ip, [r0, #JOB_RCP]
    SCAN_WIDTH
    ldr     r3, [ip, r1, lsl #2]
    mov     r2, #0
    mov     r3, r3, lsr #8
    add     r3, r3, #1
    TILE_PIXEL r8
    subs    r1, r1, #2
    blt     .Lend
    beq     .Llast
    tst     r1, #1
    beq     .Ldispatch
    TILE_PIXEL r4
    subs    r1, r1, #1
    beq     .Llast
.Ldispatch:
    cmp     r11, #0
    beq     .Lcut

    @ Four pixels at a time (EXP-0094's groups, EXP-0118): all four depths
    @ are compared before any fetch, and r8 and r11, which the row's last
    @ pixel wants again, hold depths and texels. Nine groups in ten are
    @ wholly in front or wholly behind; of the others two pixels are drawn
    @ one by one before the next four are tried. r1, even, counts them.
    .macro TILE_GROUPS name, cut
.L\name:
    subs    r1, r1, #4
    blt     .L\name\()_two
.L\name\()_four:
    ldmia   r0, {r8, r11, ip, lr}
    cmp     r5, r8, lsr #11
    cmplo   r5, r11, lsr #11
    cmplo   r5, ip, lsr #11
    cmplo   r5, lr, lsr #11
    bhs     .L\name\()_behind
    smlabt  r8, r7, r2, r6
    add     r2, r2, r3
    smlabt  r11, r7, r2, r6
    add     r2, r2, r3
    smlabt  ip, r7, r2, r6
    add     r2, r2, r3
    smlabt  lr, r7, r2, r6
    add     r2, r2, r3
    and     r8, r9, r8, lsr #12
    ldrb    r8, [r10, r8]
    and     r11, r9, r11, lsr #12
    ldrb    r11, [r10, r11]
    and     ip, r9, ip, lsr #12
    ldrb    ip, [r10, ip]
    and     lr, r9, lr, lsr #12
    ldrb    lr, [r10, lr]
    .if \cut
    cmp     r8, #0
    addne   r8, r8, r4
    strne   r8, [r0]
    cmp     r11, #0
    addne   r11, r11, r4
    strne   r11, [r0, #4]
    cmp     ip, #0
    addne   ip, ip, r4
    strne   ip, [r0, #8]
    cmp     lr, #0
    addne   lr, lr, r4
    strne   lr, [r0, #12]
    add     r0, r0, #16
    .else
    add     r8, r8, r4
    add     r11, r11, r4
    add     ip, ip, r4
    add     lr, lr, r4
    stmia   r0!, {r8, r11, ip, lr}
    .endif
.L\name\()_next:
    subs    r1, r1, #4
    bge     .L\name\()_four
.L\name\()_two:
    adds    r1, r1, #4
    .if \cut
    mov     r11, #0
    .else
    mvn     r11, #0
    .endif
    beq     .Llast
    b       .Lpair
.L\name\()_behind:
    cmp     r5, r8, lsr #11
    cmphs   r5, r11, lsr #11
    cmphs   r5, ip, lsr #11
    cmphs   r5, lr, lsr #11
    blo     .L\name\()_two
    add     r2, r2, r3, lsl #2
    add     r0, r0, #16
    b       .L\name\()_next
    .endm

    TILE_GROUPS solid, 0
    TILE_GROUPS cut, 1
.Lpair:
    TILE_PIXEL r4
    TILE_PIXEL r4
    subs    r1, r1, #2
    bne     .Ldispatch
.Llast:
    orr     r8, r4, #1024
    TILE_PIXEL r8
.Lend:
    add     ip, sp, #16
    ldmia   ip, {r0-r2}
    add     r1, r1, #1
.Ladvance:
    cmp     r1, r2
    bge     .Lnext
    str     r1, [sp, #20]
    ldr     r3, [sp, #12]
    ldr     r9, [r0, #JOB_FL]
    b       .Lrow
.Lnext:
    ldmia   sp, {r0-r3}
    b       .Ljob
.Ldone:
    add     sp, sp, #FRAME
    pop     {r4-r11, pc}
.Lcolumn:
    @ S is constant. Scale the starting T, dT and mask by the texture
    @ stride to reuse both indexed kernels. SMLABT sees a signed halfword
    @ delta checked by the classifier. After >>12 the low 20 bits suffice
    @ for every texture index, including on a wrapped negative T.
    tst     r4, #1
    bne     .Lback
    mov     r9, r9, lsl #22
    mov     r9, r9, lsr #22
    and     r1, r9, r1, lsr #4
    add     r10, r10, r1
    mov     r9, r3, lsl lr
    ldrsh   r6, [r0, #JOB_SL]
    ldrsh   r7, [r0, #JOB_SR]
    subs    r7, r7, r6
    mov     r6, r6, lsl lr
    beq     .Lconstant
    mov     r7, r7, lsl lr
    mov     r6, r6, lsl #8
    b       .Lsample
.Lconstant:
    @ One texel for the whole row.
    and     r6, r9, r6, lsr #4
    add     r10, r10, r6
.Luniform:
    @ Every S maps to the same decoded colour, even with different indices.
    @ Advance the quad's edges once, also for a fully transparent row.
    ldrb    r7, [r10]
    SCAN_X
    cmp     r7, r11
    ble     .Lend
    add     r4, r8, r7
    SCAN_WIDTH
    orr     r6, r4, #1024
    .macro UNIFORM_PIXEL depth
    ldr     ip, [r0], #4
    cmp     r5, ip, lsr #11
    strlo   \depth, [r0, #-4]
    .endm
    UNIFORM_PIXEL r6
    subs    r1, r1, #2
    blt     .Lend
    tst     r1, #1
    beq     .Luniform_even
    UNIFORM_PIXEL r4
.Luniform_even:
    tst     r1, #2
    beq     .Luniform_four
    UNIFORM_PIXEL r4
    UNIFORM_PIXEL r4
.Luniform_four:
    subs    r1, r1, #4
    blt     .Luniform_last
.Luniform_loop:
    ldmia   r0, {r7, r8, ip, lr}
    cmp     r5, r7, lsr #11
    strlo   r4, [r0]
    cmp     r5, r8, lsr #11
    strlo   r4, [r0, #4]
    cmp     r5, ip, lsr #11
    strlo   r4, [r0, #8]
    cmp     r5, lr, lsr #11
    strlo   r4, [r0, #12]
    add     r0, r0, #16
    subs    r1, r1, #4
    bge     .Luniform_loop
.Luniform_last:
    UNIFORM_PIXEL r6
    b       .Lend
.Lrec:
    .word   r3d_recip_table
.Lspecial:
    bl      r3df_palette_slow
    b       .Lnext
.Lback:
    add     ip, sp, #16
    ldmia   ip, {r0-r2}
    ldr     r3, [sp, #12]
    bl      r3df_palette_slow
    mov     r1, r0
    ldr     r0, [sp, #16]
    ldr     r2, [sp, #24]
    b       .Ladvance
    @ General jobs (EXP-0118). One pass makes the perspective factor of
    @ every pixel of a row (r3df_pal_q), the next samples, with all it needs
    @ in registers. S and T are scaled so that both parts of the texel's
    @ index come out of the upper halfword, modulo 2^32: S << 16 is one
    @ texel, T << 16 one texel row's bytes. The edge pixels at both ends
    @ are runs of their own with the edge bit in the token.
.Lgjob:
    tst     r9, #FLAG_FLIP
    bne     .Lspecial
    ldr     r6, [r0, #JOB_MASK]
    ldr     r10, [r0, #JOB_TEX]
    mov     r4, r6, lsl #22
    mov     r4, r4, lsr #22
    mov     r5, r6, lsl #12
    mov     r5, r5, lsr #22
    mov     r6, r6, lsr #20
    mov     r5, r5, lsl r6
    cmp     r5, #65536
    bhs     .Lspecial                   @ over 64K texels
    tst     r9, #FLAG_HOLE
    orrne   r5, r5, #65536
    mov     r11, r9, lsr #TOKEN_SHIFT
    ldrh    ip, [r0, #JOB_TOP]
    ldr     r8, [r0, #JOB_SP]
    ldr     r7, [r0, #JOB_RCP]
    sub     ip, r1, ip
    rsb     ip, ip, ip, lsl #3
    add     r8, r8, ip, lsl #2          @ the first row's span (28 bytes)
    str     r8, [sp, #L_SP]
    str     r7, [sp, #L_RCP]
    str     r6, [sp, #L_SH]
    str     r4, [sp, #L_MS]
    str     r5, [sp, #L_MT]
    mov     r4, r8
.Lgrow:
    ldr     r5, [r4, #SPAN_X]           @ x, width
    ldr     r7, [r4, #SPAN_W0]          @ w0, w1
    str     r1, [sp, #20]
    mov     ip, r5, lsl #16
    movs    r5, r5, lsr #16
    beq     .Lgnext
    cmp     r5, #1
    beq     .Lsingle
    rsb     ip, ip, #0x1000000
    mov     r1, r5
    cmp     r5, ip, lsr #16
    movhi   r1, ip, lsr #16             @ the pixels on the screen
    str     r1, [sp, #L_CAP]
    mov     r6, r7, lsl #16
    mov     r7, r7, lsr #16
    cmp     r7, r6, lsr #16
    tsteq   r7, #127
    beq     .Lglinear                   @ equal W on a multiple of 128
    ldr     r0, [sp, #L_RCP]
    mov     r6, r6, lsr #16
    add     ip, sp, #L_Q
    bl      r3df_pal_q
    @ r0 depth pointer, r2 Z, r3 its step, r1 the edges (e0, e1), r6 S0 and
    @ r7 T0 << 12, r4 dS and r5 dT << 4 (T not yet scaled by the row size)
    .macro GENERAL_LOAD
    ldr     r8, [sp, #20]
    ldr     ip, [sp, #12]
    ldrh    r0, [r4, #SPAN_X]
    and     r8, r8, #(BAND_LINES-1)
    ldmib   r4, {r1-r5}
    ldr     lr, [ip, #BAND_BIAS]
    ldr     r8, [ip, r8, lsl #2]
    mov     r6, r4, lsl #16
    mov     r7, r5, lsl #16
    add     r2, r2, lr                  @ biased 24.8, retain fractional carry
    add     r0, r8, r0, lsl #2
    mov     r6, r6, asr #4
    mov     r7, r7, asr #4
    .endm
    GENERAL_LOAD
    mov     r4, r4, asr #16
    mov     r5, r5, asr #16
    mov     r4, r4, lsl #4
    mov     r5, r5, lsl #4
    sub     r4, r4, r6, asr #8
    sub     r5, r5, r7, asr #8
.Lgdraw:
    ldr     r8, [sp, #L_SH]
    ldr     ip, [sp, #L_CAP]
    mov     r5, r5, lsl r8
    mov     r7, r7, lsl r8
    ldrd    r8, [sp, #L_MS]
    mov     lr, r1, lsr #16
    mov     r1, r1, lsl #16
    cmp     ip, r1, lsr #16
    movhs   r1, r1, lsr #16
    movlo   r1, ip                      @ the left edge's pixels
    cmp     lr, ip
    movhi   lr, ip
    cmp     lr, r1
    movlo   lr, r1
    sub     ip, ip, lr                  @ the right edge's
    sub     lr, lr, r1                  @ those between them
    orr     lr, lr, ip, lsl #16
    str     lr, [sp, #L_NEXT]
    orr     r11, r11, #1024
    sub     r8, r8, #65536
    cmp     r1, #0
    add     r8, r8, r1, lsl #16
    add     r1, sp, #L_Q
    beq     .Lgrun
.Lgpx:
    ldr     ip, [r0], #4
    ldrb    lr, [r1], #1
    mov     ip, ip, lsr #11
    cmp     ip, r2, lsr #8
    bls     .Lgskip
    mla     ip, lr, r4, r6
    mla     lr, r5, lr, r7
    and     ip, r8, ip, lsr #16
    and     lr, r9, lr, lsr #16
    add     lr, lr, ip
    ldrb    ip, [r10, lr]
    mov     lr, r2, lsr #8
    cmp     ip, r9, lsr #16
    addhs   ip, ip, r11
    orrhs   ip, ip, lr, lsl #11
    strhs   ip, [r0, #-4]
.Lgskip:
    add     r2, r2, r3
    subs    r8, r8, #65536
    bhs     .Lgpx
.Lgrun:
    ldr     lr, [sp, #L_NEXT]
    eor     r11, r11, #1024
    cmp     lr, #0
    mov     ip, lr, lsr #16
    beq     .Lgnext
    str     ip, [sp, #L_NEXT]
    movs    ip, lr, lsl #16
    beq     .Lgrun
    add     r8, r8, ip
    b       .Lgpx
.Lgnext:
    ldr     r4, [sp, #L_SP]
    ldr     r1, [sp, #20]
    ldr     r2, [sp, #24]
    add     r4, r4, #SPAN_SIZE
    add     r1, r1, #1
    str     r4, [sp, #L_SP]
    cmp     r1, r2
    blt     .Lgrow
    ldmia   sp, {r0-r3}
    b       .Ljob

.Lsingle:
    @ Only the left vertex matters for one pixel: the factor is zero, and
    @ it is an edge.
    ldr     r3, [sp, #12]
    and     lr, r1, #(BAND_LINES-1)
    ldr     r2, [r3, lr, lsl #2]
    ldr     r5, [r4, #SPAN_Z]
    ldr     lr, [r3, #BAND_BIAS]
    ldr     r6, [r2, ip, lsr #14]!
    add     r5, r5, lr
    mov     r5, r5, lsr #8
    cmp     r5, r6, lsr #11
    bhs     .Lgnext
    ldrsh   r7, [r4, #SPAN_T0]
    ldrsh   r6, [r4, #SPAN_S0]
    ldr     ip, [sp, #L_SH]
    ldrd    r8, [sp, #L_MS]
    mov     r7, r7, lsl #12
    mov     r7, r7, lsl ip
    and     r6, r8, r6, lsr #4
    and     r7, r9, r7, lsr #16
    add     r6, r6, r7
    ldrb    r6, [r10, r6]
    orr     r5, r11, r5, lsl #11
    orr     r5, r5, #1024
    cmp     r6, r9, lsr #16
    addhs   r5, r5, r6
    strhs   r5, [r2]
    b       .Lgnext

    @ The perspective factors of a span's pixels, exact:
    @ floor(256 i w0 / ((width - i) w1 + i w0)), i < width <= 256, or, at
    @ equal W, (i ((rcp32[width] >> 8) + 1)) >> 16, a byte each.
    @ r0 rcp32, r1 the pixels to make (1..width), r5 width, r6 w0, r7 w1,
    @ ip where. Keeps r4, r10 and r11.
    @ The numerator and the denominator are linear in i. From one pixel to
    @ the next the factor grows by m, last pixel's increment, and the
    @ remainder by delta = dn - q dx - m (the next den); what is left over
    @ is corrected by one at a time. m itself changes only when the next
    @ pixel would need the same correction. Where W changes so much in so
    @ few pixels that this takes many corrections, each pixel divides.
    .global r3df_pal_q
    .type r3df_pal_q, %function
    .balign 32
r3df_pal_q:
    mov     r2, #0
    subs    r1, r1, #1
    strb    r2, [ip], #1                @ pixel 0: 0
    bxeq    lr
    subs    r3, r6, r7                  @ dx
    ldr     r0, [r0, r5, lsl #2]
    beq     .Lq_level
    mul     r8, r7, r5                  @ den
    mov     r9, r3
    rsblt   r9, r3, #0
    cmp     r7, r9, lsl #5
    mov     r6, r6, lsl #8              @ dn, the numerator's step
    blo     .Lq_steep
    mov     r0, r0, lsr #24             @ m: 256 / width
.Lq_start:
    mul     r7, r0, r3
    add     r5, r8, r3
    mul     r9, r0, r5
    mov     r7, r7, lsl #1              @ 2 m dx
    sub     r5, r6, r9                  @ delta
    mov     r9, #0                      @ q
.Lq_step:
    add     r8, r8, r3
    add     r2, r2, r5
    sub     r5, r5, r7
    add     r9, r9, r0
    cmp     r2, r8                      @ unsigned: a remainder below 0, too
    bhs     .Lq_fix
.Lq_put:
    subs    r1, r1, #1
    strb    r9, [ip], #1
    bne     .Lq_step
    bx      lr
.Lq_fix:
    cmp     r2, #0
    blt     .Lq_less
.Lq_more:
    sub     r2, r2, r8
    add     r9, r9, #1
    sub     r5, r5, r3
    cmp     r2, r8
    bge     .Lq_m_more
    add     r6, r2, r5
    sub     r6, r6, r8
    cmp     r6, r3
    blt     .Lq_put
.Lq_m_more:
    sub     r5, r5, r8
    sub     r5, r5, r3
    add     r7, r7, r3, lsl #1
    add     r0, r0, #1
    cmp     r2, r8
    bge     .Lq_more
    b       .Lq_put
.Lq_less:
    adds    r2, r2, r8
    sub     r9, r9, #1
    add     r5, r5, r3
    bmi     .Lq_m_less
    adds    r6, r2, r5
    bpl     .Lq_put
.Lq_m_less:
    add     r5, r5, r8
    add     r5, r5, r3
    sub     r7, r7, r3, lsl #1
    sub     r0, r0, #1
    cmp     r2, #0
    blt     .Lq_less
    b       .Lq_put
.Lq_level:
    mov     r0, r0, lsr #8
    add     r0, r0, #1
.Lq_even:
    add     r2, r2, r0
    subs    r1, r1, #1
    mov     r3, r2, lsr #16
    strb    r3, [ip], #1
    bne     .Lq_even
    bx      lr
    @ q = n / den < 256, w0 and w1 in 1..32767. The upper endpoint
    @ reciprocal (r3d_tables.c) underestimates by at most 1/257 + 2^-31
    @ relatively. Thus one exact remainder correction suffices.
.Lq_steep:
    mul     r7, r8, r5                  @ w1 width^2, below 2^31
    ldr     r0, .Lrec
    cmp     r7, r9, lsl #9
    bls     .Lq_all
    @ Few corrections: divide for pixel 1 only, its factor is the first m.
    .macro PERSP_DIV q, n, den, lo, hi, m, sh
    clz     \sh, \den
    mov     \m, \den, lsl \sh
    mov     \m, \m, lsr #23
    and     \m, \m, #255
    ldr     \m, [r0, \m, lsl #2]
    rsb     \sh, \sh, #31
    umull   \lo, \hi, \m, \n
    mov     \q, \hi, lsr \sh
    mul     \m, \q, \den
    sub     \m, \n, \m
    cmp     \m, \den
    addhs   \q, \q, #1
    .endm
    push    {r4, r10}
    add     r5, r8, r3
    PERSP_DIV r0, r6, r5, r4, r10, r7, r9
    pop     {r4, r10}
    b       .Lq_start
.Lq_all:
    push    {r4, lr}
.Lq_divide:
    add     r8, r8, r3
    add     r2, r2, r6
    PERSP_DIV r9, r2, r8, r4, r9, r7, r5
    subs    r1, r1, #1
    strb    r9, [ip], #1
    bne     .Lq_divide
    pop     {r4, pc}
    .size r3df_palette_band_arm, . - r3df_palette_band_arm

    @ Rows at equal W on a multiple of 128 (in r3df_palette_band_arm's
    @ frame): the factor is the pixel's number and dS and dT are steps,
    @ rounded up, with twelve fraction bits (ceil_step). r1 the pixels, r4
    @ the span, r5 its width, two or more.
    .section .palext,"ax",%progbits
    .balign 4
.Lglinear:
    add     ip, sp, #L_Q
    mov     r2, #0
1:  strb    r2, [ip, r2]
    add     r2, r2, #1
    cmp     r2, r1
    bne     1b
    ldr     r0, [sp, #L_RCP]
    ldr     r2, [r4, #SPAN_S0]
    ldr     r3, [r4, #SPAN_T0]
    ldr     r0, [r0, r5, lsl #2]
    .macro CEIL_STEP reg
    mov     r8, \reg, lsl #16
    mov     \reg, \reg, asr #16
    sub     \reg, \reg, r8, asr #16
    movs    r8, \reg, lsl #12
    rsbmi   r8, r8, #0
    addpl   r8, r8, r5
    subpl   r8, r8, #1
    umull   r9, lr, r8, r0
    mul     r9, lr, r5
    sub     r8, r8, r9
    cmp     r8, r5
    addhs   lr, lr, #1
    subhs   r8, r8, r5
    cmp     r8, r5
    addhs   lr, lr, #1
    cmp     \reg, #0
    movge   \reg, lr
    rsblt   \reg, lr, #0
    .endm
    CEIL_STEP r2
    CEIL_STEP r3
    str     r2, [sp, #L_DS]
    str     r3, [sp, #L_DT]
    GENERAL_LOAD
    ldrd    r4, [sp, #L_DS]
    b       .Lgdraw

    @ A uniform translucent row leaves opaque ID, depth and edge intact.
    @ Cache the most recent (RGBA,id) operation on each destination token
    @ in palWork->mix[2*t] = {source, dest} (single cache line per entry).
    .section .text.r3df_pal_uniform_arm,"ax",%progbits
    .global r3df_pal_uniform_arm
    .type r3df_pal_uniform_arm, %function
    .balign 32
r3df_pal_uniform_arm:
    push    {r4-r10, lr}
    mov     r4, r0
    mov     r5, r1
    mov     r6, r2
    mov     r7, r3
    ldr     r8, [sp, #32]                   @ palWork->mix
    mov     r10, #1024
    sub     r10, r10, #1
.Lmix:
    ldr     r3, [r4], #4
    cmp     r3, r6
    bls     .Lmix_skip
    and     r0, r3, r10
    add     ip, r8, r0, lsl #3
    ldmia   ip, {r1, r2}                    @ r1 = source[t], r2 = dest[t]
    cmp     r1, r7
    bne     .Lmiss
.Lmix_out:
    bic     r3, r3, r10
    orr     r3, r3, r2
    str     r3, [r4, #-4]
.Lmix_skip:
    subs    r5, r5, #1
    bne     .Lmix
    pop     {r4-r10, pc}
.Lmiss:
    mov     r1, r7
    bl      r3df_pal_blend
    mov     r2, r0
    ldr     r3, [r4, #-4]
    b       .Lmix_out
    .size r3df_pal_uniform_arm, . - r3df_pal_uniform_arm

    @ Translucent tile jobs (FLAG_TILE | FLAG_TRANS, no GOUR/MOD; includes
    @ FLAG_COLUMN). Uniform translucent rows dispatch to r3df_pal_uniform_arm;
    @ non-uniform rows use interleaved palWork->mix and palWork->solid caches.
    @ Linear-W / wide-dS rows fall back to C.
    .equ TQ_FRAME, 44
    .equ TQ_J, 0
    .equ TQ_Y, 4
    .equ TQ_LIM, 8
    .equ TQ_B, 12
    .equ TQ_ID, 16
    .equ TQ_HEDGE, 20
    .equ TQ_ZFIRST, 24
    .equ TQ_ZLAST, 28
    .equ TQ_PW, 32
    .equ TQ_ZROW, 36
    .section .palext,"ax",%progbits
    .global r3df_pal_tquad_arm
    .type r3df_pal_tquad_arm, %function
    .balign 32
r3df_pal_tquad_arm:
    push    {r4-r11, lr}
    sub     sp, sp, #TQ_FRAME
    stmia   sp, {r0-r3}
    ldr     r4, [r0, #JOB_FL]
    ldr     r5, [r3, #BAND_COLOUR]          @ palWork
    and     r4, r4, #63
    str     r4, [sp, #TQ_ID]
    str     r5, [sp, #TQ_PW]
.Ltq_row:
    cmp     r1, r2
    bge     .Ltq_done
    str     r1, [sp, #TQ_Y]
    and     ip, r1, #(BAND_LINES-1)
    ldr     r2, [r3, ip, lsl #2]            @ z_row
    str     r2, [sp, #TQ_ZROW]
    ldr     r8, [r3, #BAND_BIAS]
    ldrh    r4, [r0, #JOB_TOP]
    ldrh    r6, [r0, #JOB_BOT]
    sub     r7, r1, r4                      @ i = y - top
    cmp     r7, #0
    cmpne   r1, r6
    moveq   ip, #1024
    movne   ip, #0
    str     ip, [sp, #TQ_HEDGE]
    ldr     r5, [r0, #JOB_CURVE]
    add     r5, r5, r7, lsl #3
    ldmia   r5, {r4, ip}                    @ r4 = zd (bit 0=linear), ip = f
    add     r8, r4, r8
    mov     r8, r8, lsr #8                  @ d
    ldr     r3, [r0, #JOB_DT]
    ldr     r1, [r0, #JOB_T0]
    ldr     r9, [r0, #JOB_MASK]
    mul     r3, ip, r3
    add     r1, r1, r3, asr #9              @ tl
    mov     lr, r9, lsr #20                 @ sh
    mov     r3, r9, lsl #12
    mov     r3, r3, lsr #22                 @ mt
    ldr     r10, [r0, #JOB_TEX]
    ldr     r5, [r0, #JOB_FL]
    tst     r5, #FLAG_COLUMN
    bne     .Ltq_col
    and     r1, r3, r1, lsr #4              @ ty = (tl >> 4) & mt
    add     r10, r10, r1, lsl lr            @ texture row
    ldr     r3, [r0, #JOB_ROWS]
    cmp     r3, #0
    ldrbne  r3, [r3, r1]
    tst     r3, #1
    beq     .Ltq_nonuni
    ldrb    r6, [r10]
    ldr     r5, [r0, #JOB_LUT]
    ldr     r6, [r5, r6, lsl #2]            @ c = lut[tex[0]]
    mov     r7, r6, lsr #18
    cmp     r7, #63
    beq     .Ltq_nonuni
    add     lr, r0, #JOB_X
    ldmia   lr, {r1, r3, r5, lr}
    add     r5, r1, r5
    add     lr, r3, lr
    str     r5, [r0, #JOB_X]
    str     lr, [r0, #JOB_XR]
    mov     r1, r1, asr #16                 @ xl
    cmp     r1, #256
    bge     .Ltq_next_row
    cmp     r7, #0
    beq     .Ltq_next_row
    mov     r3, r3, asr #16                 @ xr
    cmp     r3, r1
    movlt   r3, r1
    cmp     r3, #255
    movgt   r3, #255
    sub     r3, r3, r1
    ldr     r0, [sp, #TQ_ZROW]
    add     r0, r0, r1, lsl #2              @ z_row + xl
    add     r1, r3, #1                      @ cap
    mov     r2, r8, lsl #11
    orr     r2, r2, #0x700
    orr     r2, r2, #0x0ff                  @ threshold = (d << 11) | 2047
    ldr     r3, [sp, #TQ_ID]
    orr     r3, r3, r6, lsl #6              @ key = (c << 6) | id
    ldr     r4, [sp, #TQ_PW]
    add     r4, r4, #PAL_MIX
    push    {r4, r5}                        @ 5th arg at [sp], 8-byte aligned
    bl      r3df_pal_uniform_arm
    add     sp, sp, #8
    b       .Ltq_next_row
.Ltq_col:
    tst     r4, #1                          @ linear-W -> C
    bne     .Ltq_c_fallback
    mov     r9, r9, lsl #22
    mov     r9, r9, lsr #22                 @ ms
    and     r1, r9, r1, lsr #4              @ (tl >> 4) & ms
    add     r10, r10, r1                    @ tex + ((tl >> 4) & ms)
    mov     r9, r3, lsl lr                  @ mt << sh
    ldrsh   r6, [r0, #JOB_SL]
    ldrsh   r7, [r0, #JOB_SR]
    sub     r7, r7, r6
    mov     r7, r7, lsl lr                  @ (sr - sl) << sh
    mov     r1, r7, lsl #16
    cmp     r7, r1, asr #16
    bne     .Ltq_c_fallback
    mov     r6, r6, lsl #8
    mov     r6, r6, lsl lr                  @ (sl << 8) << sh
    b       .Ltq_sample
.Ltq_nonuni:
    tst     r4, #1                          @ linear-W -> C
    bne     .Ltq_c_fallback
    ldr     r3, [r0, #JOB_FL]
    ldrsh   r6, [r0, #JOB_SL]
    ldrsh   r7, [r0, #JOB_SR]
    tst     r3, #FLAG_FIXED_S
    bne     .Ltq_fixed_s
    ldrsh   r1, [r0, #JOB_EL]
    ldrsh   r3, [r0, #JOB_ER]
    sub     r1, r1, r6
    sub     r3, r3, r7
    mul     r1, ip, r1
    mul     r3, ip, r3
    add     r6, r6, r1, asr #9
    add     r7, r7, r3, asr #9
.Ltq_fixed_s:
    sub     r7, r7, r6                      @ ds = sr - sl
    mov     r1, r7, lsl #16
    cmp     r7, r1, asr #16
    bne     .Ltq_c_fallback                 @ wide ds -> C
    mov     r6, r6, lsl #8                  @ sl << 8
    mov     r9, r9, lsl #22
    mov     r9, r9, lsr #22                 @ ms
.Ltq_sample:
    add     lr, r0, #JOB_X
    ldmia   lr, {r1, r3, r5, lr}
    add     r5, r1, r5
    add     lr, r3, lr
    str     r5, [r0, #JOB_X]
    str     lr, [r0, #JOB_XR]
    mov     r1, r1, asr #16                 @ xl
    cmp     r1, #256
    bge     .Ltq_next_row
    mov     r3, r3, asr #16                 @ xr
    cmp     r3, r1
    movlt   r3, r1
    sub     r2, r3, r1
    add     r2, r2, #1                      @ w = xr - xl + 1 (unclamped for rcp32)
    ldr     r5, [r0, #JOB_RCP]
    ldr     r4, [sp, #TQ_ZROW]
    add     ip, r4, r3, lsl #2
    add     ip, ip, #4
    str     ip, [sp, #TQ_ZLAST]             @ z_row + xr + 1
    cmp     r3, #255
    movgt   r3, #255
    sub     r3, r3, r1
    add     r11, r3, #1                     @ cap = min(xr, 255) - xl + 1
    ldr     r3, [r5, r2, lsl #2]            @ rcp32[w]
    ldr     r5, [r0, #JOB_LUT]
    add     r0, r4, r1, lsl #2              @ zptr = z_row + xl
    add     ip, r0, #4
    str     ip, [sp, #TQ_ZFIRST]            @ z_row + xl + 1
    mov     r1, r11                         @ cap
    mov     r2, #0                          @ q
    mov     r3, r3, lsr #8
    add     r3, r3, #1                      @ step
    mov     r4, r8, lsl #11
    orr     r4, r4, #0x700
    orr     r4, r4, #0x0ff                  @ threshold = (d << 11) | 2047
    ldr     r8, [sp, #TQ_PW]
    add     r8, r8, #PAL_MIX
.Ltq_px:
    ldr     ip, [r0], #4
    smlabt  lr, r7, r2, r6
    add     r2, r2, r3
    cmp     ip, r4
    bls     .Ltq_next
    and     lr, r9, lr, lsr #12
    ldrb    lr, [r10, lr]
    mov     r11, ip, lsl #22
    mov     r11, r11, lsr #22               @ t = old_z & 1023
    ldr     lr, [r5, lr, lsl #2]            @ c = lut[ix]
    movs    ip, lr, lsr #18
    beq     .Ltq_next
    cmp     ip, #63
    beq     .Ltq_solid
    ldr     ip, [sp, #TQ_ID]
    orr     lr, ip, lr, lsl #6              @ key = (c << 6) | id
    ldr     ip, [r8, r11, lsl #3]           @ palWork->mix[2*t] (source)
    cmp     ip, lr
    bne     .Ltq_miss
    add     ip, r8, r11, lsl #3
    ldr     lr, [ip, #4]                    @ palWork->mix[2*t+1] (dest, same line)
.Ltq_blend_wr:
    ldr     ip, [r0, #-4]
    sub     ip, ip, r11
    orr     ip, ip, lr
    str     ip, [r0, #-4]
.Ltq_next:
    subs    r1, r1, #1
    bne     .Ltq_px
    b       .Ltq_next_row
.Ltq_miss:
    push    {r0-r3}
    mov     r0, r11
    mov     r1, lr
    bl      r3df_pal_blend
    mov     lr, r0
    pop     {r0-r3}
    b       .Ltq_blend_wr
.Ltq_solid:
    ldr     r11, .Ltq_hash
    ldr     ip, [sp, #TQ_ID]
    mul     r11, lr, r11
    orr     lr, ip, lr, lsl #6              @ key = (c << 6) | id (c <= 0xffffff)
    sub     ip, r8, #(PAL_MIX - PAL_SOLID)  @ palWork->solid
    mov     r11, r11, lsr #26               @ slot
    add     ip, ip, r11, lsl #3
    ldr     r11, [ip]                       @ solid[2*slot] (key)
    cmp     r11, lr
    bne     .Ltq_solid_miss
    ldr     lr, [ip, #4]                    @ solid[2*slot+1] (result, same line)
.Ltq_solid_ok:
    bic     ip, r4, #0x700
    bic     ip, ip, #0x0ff                  @ d << 11
    orr     lr, lr, ip
    ldr     ip, [sp, #TQ_HEDGE]
    ldr     r11, [sp, #TQ_ZFIRST]
    cmp     r0, r11
    ldrne   r11, [sp, #TQ_ZLAST]
    cmpne   r0, r11
    orreq   ip, ip, #1024
    orr     lr, lr, ip
    str     lr, [r0, #-4]
    b       .Ltq_next
.Ltq_solid_miss:
    push    {r0-r3}
    mov     r0, lr, lsr #6
    and     r1, lr, #63
    bl      r3df_pal_solid_miss
    mov     lr, r0
    pop     {r0-r3}
    b       .Ltq_solid_ok
.Ltq_c_fallback:
    ldr     r0, [sp, #TQ_J]
    ldr     r1, [sp, #TQ_Y]
    ldr     r2, [sp, #TQ_ZROW]
    bl      r3df_pal_quad
.Ltq_next_row:
    ldr     r0, [sp, #TQ_J]
    ldr     r1, [sp, #TQ_Y]
    ldr     r2, [sp, #TQ_LIM]
    ldr     r3, [sp, #TQ_B]
    add     r1, r1, #1
    b       .Ltq_row
.Ltq_done:
    add     sp, sp, #TQ_FRAME
    pop     {r4-r11, pc}
.Ltq_hash:
    .word   2654435761
    .size r3df_pal_tquad_arm, . - r3df_pal_tquad_arm

    @ Translucent general jobs (FLAG_TRANS, no TILE/FLIP/GOUR/MOD).
    @ The factors come from r3df_pal_q; hits interleaved palWork->mix and
    @ palWork->solid caches inline.
    .equ TG_FRAME, 332
    .equ TG_J, 0
    .equ TG_Y, 4
    .equ TG_LIM, 8
    .equ TG_B, 12
    .equ TG_ID, 16
    .equ TG_PW, 20
    .equ TG_P0, 24
    .equ TG_SPAN, 28
    .equ TG_ZP, 32
    .equ TG_CAP, 36
    .equ TG_Q, 76                    @ the factors, a byte a pixel
    .equ TG_SL, 48
    .equ TG_DS, 52
    .equ TG_TL, 56
    .equ TG_DT, 60
    .equ TG_MS, 64
    .equ TG_MT, 68
    .equ TG_SH, 72
    .section .palext,"ax",%progbits
    .global r3df_pal_tgen_arm
    .type r3df_pal_tgen_arm, %function
    .balign 32
r3df_pal_tgen_arm:
    push    {r4-r11, lr}
    sub     sp, sp, #TG_FRAME
    stmia   sp, {r0-r3}
    ldr     r4, [r0, #JOB_FL]
    ldr     r5, [r3, #BAND_COLOUR]          @ palWork
    and     r4, r4, #63
    str     r4, [sp, #TG_ID]
    str     r5, [sp, #TG_PW]
    ldr     r10, [r0, #JOB_TEX]
    ldr     r11, [r0, #JOB_LUT]
    ldr     r6, [r0, #JOB_MASK]
    mov     r4, r6, lsl #22
    mov     r4, r4, lsr #22                 @ ms
    mov     r5, r6, lsl #12
    mov     r5, r5, lsr #22                 @ mt
    mov     r6, r6, lsr #20                 @ sh
    add     ip, sp, #TG_MS
    stmia   ip, {r4-r6}
.Ltg_row:
    cmp     r1, r2
    bge     .Ltg_done
    str     r1, [sp, #TG_Y]
    ldrh    ip, [r0, #JOB_TOP]
    ldr     r4, [r0, #JOB_SP]
    sub     ip, r1, ip                      @ row = y - top
    rsb     ip, ip, ip, lsl #3
    add     r4, r4, ip, lsl #2              @ a = j->sp + row (28 bytes)
    ldrh    r5, [r4, #SPAN_WIDTH]
    cmp     r5, #0
    beq     .Ltg_next_row
    ldrh    r6, [r4, #SPAN_W0]
    ldrh    r7, [r4, #SPAN_W1]
    cmp     r6, r7
    tsteq   r6, #127
    beq     .Ltg_c_fallback                 @ linear-W -> C
    ldr     ip, [r3, #BAND_START]
    ldrh    r2, [r4, #SPAN_X]
    sub     ip, r1, ip
    ldr     lr, [r3, ip, lsl #2]            @ z_row
    rsb     r1, r2, #256
    add     lr, lr, r2, lsl #2              @ zptr = z_row + x
    cmp     r5, r1
    movlt   r1, r5                          @ cap
    cmp     r1, #0
    ble     .Ltg_next_row
    str     lr, [sp, #TG_ZP]
    str     r1, [sp, #TG_CAP]
    ldr     r0, [r0, #JOB_RCP]
    add     ip, sp, #TG_Q
    bl      r3df_pal_q
    ldr     r8, [sp, #TG_PW]
    ldr     r0, [sp, #TG_ZP]
    add     r8, r8, #PAL_MIX
    ldr     r1, [sp, #TG_CAP]
    ldr     r3, [sp, #TG_B]
    ldrh    r6, [r4, #SPAN_E0]
    ldrh    r7, [r4, #SPAN_E1]
    add     ip, r0, r6, lsl #2
    add     ip, ip, #4
    str     ip, [sp, #TG_P0]
    subs    ip, r7, r6
    movlt   ip, #0
    mov     ip, ip, lsl #2
    str     ip, [sp, #TG_SPAN]
    ldr     r3, [r3, #BAND_BIAS]
    ldrsh   r5, [r4, #SPAN_S0]
    ldrsh   r6, [r4, #SPAN_S1]
    ldrsh   r7, [r4, #SPAN_T0]
    ldrsh   r9, [r4, #SPAN_T1]
    sub     r6, r6, r5                      @ ds
    sub     r9, r9, r7                      @ dt
    mov     r5, r5, lsl #8                  @ sl
    mov     r7, r7, lsl #8                  @ tl
    add     ip, sp, #TG_SL
    stmia   ip, {r5-r7, r9}
    ldr     r2, [r4, #SPAN_Z]
    add     r2, r2, r3                      @ z + bias
    ldr     r3, [r4, #SPAN_DZ]
    add     r4, sp, #TG_Q                   @ the factors
.Ltg_px:
    ldr     ip, [r0], #4
    ldrb    r7, [r4], #1                    @ q
    mov     lr, r2, lsr #8
    cmp     lr, ip, lsr #11
    bhs     .Ltg_skip
    add     ip, sp, #TG_SL
    ldmia   ip, {r5, r6, r9, lr}            @ sl, ds, tl, dt
    mla     r5, r7, r6, r5
    mla     r9, r7, lr, r9
    add     ip, sp, #TG_MS
    ldmia   ip, {r6, r7, lr}                @ ms, mt, sh
    and     r5, r6, r5, asr #12
    and     r9, r7, r9, asr #12
    add     r5, r5, r9, lsl lr
    ldrb    r5, [r10, r5]                   @ ix
    ldr     r6, [r0, #-4]                   @ old_z (L1 hit, fills ldrb slot 1)
    mov     r7, r6, lsl #22
    mov     r7, r7, lsr #22                 @ t = old_z & 1023 (fills ldrb slot 2)
    ldr     r5, [r11, r5, lsl #2]           @ c = lut[ix]
    movs    ip, r5, lsr #18
    beq     .Ltg_skip
    cmp     ip, #63
    beq     .Ltg_solid
    ldr     ip, [sp, #TG_ID]
    orr     r9, ip, r5, lsl #6              @ key = (c << 6) | id
    add     ip, r8, r7, lsl #3
    ldmia   ip, {ip, lr}                    @ ip = source[t], lr = dest[t] (1 line)
    cmp     ip, r9
    bne     .Ltg_miss
.Ltg_blend_wr:
    sub     r6, r6, r7
    orr     r6, r6, lr
    str     r6, [r0, #-4]
.Ltg_skip:
    add     r2, r2, r3
    subs    r1, r1, #1
    bne     .Ltg_px
    b       .Ltg_next_row
.Ltg_miss:
    push    {r0-r3}
    mov     r0, r7
    mov     r1, r9
    bl      r3df_pal_blend
    mov     lr, r0
    pop     {r0-r3}
    b       .Ltg_blend_wr
.Ltg_solid:
    ldr     r6, .Ltg_hash
    ldr     r7, [sp, #TG_ID]
    mul     r6, r5, r6
    orr     r9, r7, r5, lsl #6              @ key = (c << 6) | id
    sub     ip, r8, #(PAL_MIX - PAL_SOLID)  @ palWork->solid
    mov     r6, r6, lsr #26
    add     ip, ip, r6, lsl #3
    ldmia   ip, {r6, r7}                    @ r6 = key, r7 = result (1 line)
    cmp     r6, r9
    bne     .Ltg_solid_miss
.Ltg_solid_ok:
    mov     ip, r2, lsr #8
    ldr     r6, [sp, #TG_P0]
    ldr     r9, [sp, #TG_SPAN]
    sub     r6, r0, r6
    orr     r7, r7, ip, lsl #11
    cmp     r6, r9
    orrhs   r7, r7, #1024
    str     r7, [r0, #-4]
    b       .Ltg_skip
.Ltg_solid_miss:
    push    {r0-r3}
    mov     r0, r5
    ldr     r1, [sp, #(TG_ID + 16)]
    bl      r3df_pal_solid_miss
    mov     r7, r0
    pop     {r0-r3}
    b       .Ltg_solid_ok
.Ltg_c_fallback:
    ldr     r0, [sp, #TG_J]
    ldr     r1, [sp, #TG_Y]
    ldr     r3, [sp, #TG_B]
    and     ip, r1, #(BAND_LINES-1)
    ldr     r2, [r3, ip, lsl #2]            @ z_row
    ldrh    ip, [r0, #JOB_TOP]
    sub     r1, r1, ip                      @ row = y - top
    bl      r3df_pal_general
.Ltg_next_row:
    ldr     r0, [sp, #TG_J]
    ldr     r1, [sp, #TG_Y]
    ldr     r2, [sp, #TG_LIM]
    ldr     r3, [sp, #TG_B]
    add     r1, r1, #1
    b       .Ltg_row
.Ltg_done:
    add     sp, sp, #TG_FRAME
    pop     {r4-r11, pc}
.Ltg_hash:
    .word   2654435761
    .size r3df_pal_tgen_arm, . - r3df_pal_tgen_arm

    @ Opaque clamped/mirrored general jobs (FLAG_FLIP, no TILE/TRANS/GOUR/MOD).
    @ Skips LUT lookup entirely and evaluates scan_coord inline from mode bits
    @ packed in r2>>16: bit 0=repS, 1=flipS, 2=repT, 3=flipT. Linear-W -> C.
    .equ TF_FRAME, 332
    .equ TF_J, 0
    .equ TF_Y, 4
    .equ TF_LIM, 8
    .equ TF_B, 12
    .equ TF_MODE, 16
    .equ TF_HOLE, 20                @ hole limit
    .equ TF_P0, 24
    .equ TF_SPAN, 28
    .equ TF_ZP, 32
    .equ TF_CAP, 36
    .equ TF_Q, 76                    @ the factors, a byte a pixel
    .equ TF_SL, 48
    .equ TF_DS, 52
    .equ TF_TL, 56
    .equ TF_DT, 60
    .equ TF_MS, 64
    .equ TF_MT, 68
    .equ TF_SH, 72
    .section .palext,"ax",%progbits
    .global r3df_pal_flip_arm
    .type r3df_pal_flip_arm, %function
    .balign 32
r3df_pal_flip_arm:
    push    {r4-r11, lr}
    sub     sp, sp, #TF_FRAME
    mov     r4, r2, lsr #16                 @ mode
    mov     r2, r2, lsl #16
    mov     r2, r2, lsr #16                 @ limit
    stmia   sp, {r0-r3}
    str     r4, [sp, #TF_MODE]
    ldr     r9, [r0, #JOB_FL]
    HOLE_LIMIT r8, r9
    str     r8, [sp, #TF_HOLE]
    mov     r11, r9, lsr #TOKEN_SHIFT
    ldr     r10, [r0, #JOB_TEX]
    ldr     r6, [r0, #JOB_MASK]
    mov     r4, r6, lsl #22
    mov     r4, r4, lsr #22                 @ ms
    mov     r5, r6, lsl #12
    mov     r5, r5, lsr #22                 @ mt
    mov     r6, r6, lsr #20                 @ sh
    add     ip, sp, #TF_MS
    stmia   ip, {r4-r6}
.Ltf_row:
    cmp     r1, r2
    bge     .Ltf_done
    str     r1, [sp, #TF_Y]
    ldrh    ip, [r0, #JOB_TOP]
    ldr     r4, [r0, #JOB_SP]
    sub     ip, r1, ip
    rsb     ip, ip, ip, lsl #3
    add     r4, r4, ip, lsl #2              @ a = j->sp + row
    ldrh    r5, [r4, #SPAN_WIDTH]
    cmp     r5, #0
    beq     .Ltf_next_row
    ldrh    r6, [r4, #SPAN_W0]
    ldrh    r7, [r4, #SPAN_W1]
    cmp     r6, r7
    tsteq   r6, #127
    beq     .Ltf_c_fallback                 @ linear-W -> C
    ldr     ip, [r3, #BAND_START]
    ldrh    r2, [r4, #SPAN_X]
    sub     ip, r1, ip
    ldr     lr, [r3, ip, lsl #2]            @ z_row
    rsb     r1, r2, #256
    add     lr, lr, r2, lsl #2              @ zptr = z_row + x
    cmp     r5, r1
    movlt   r1, r5                          @ cap
    cmp     r1, #0
    ble     .Ltf_next_row
    str     lr, [sp, #TF_ZP]
    str     r1, [sp, #TF_CAP]
    ldr     r0, [r0, #JOB_RCP]
    add     ip, sp, #TF_Q
    bl      r3df_pal_q
    ldr     r8, [sp, #TF_HOLE]
    ldr     r0, [sp, #TF_ZP]
    ldr     r1, [sp, #TF_CAP]
    ldr     r3, [sp, #TF_B]
    ldrh    r6, [r4, #SPAN_E0]
    ldrh    r7, [r4, #SPAN_E1]
    add     ip, r0, r6, lsl #2
    add     ip, ip, #4
    str     ip, [sp, #TF_P0]
    subs    ip, r7, r6
    movlt   ip, #0
    mov     ip, ip, lsl #2
    str     ip, [sp, #TF_SPAN]
    ldr     r3, [r3, #BAND_BIAS]
    ldrsh   r5, [r4, #SPAN_S0]
    ldrsh   r6, [r4, #SPAN_S1]
    ldrsh   r7, [r4, #SPAN_T0]
    ldrsh   r9, [r4, #SPAN_T1]
    sub     r6, r6, r5                      @ ds
    sub     r9, r9, r7                      @ dt
    mov     r5, r5, lsl #8                  @ sl
    mov     r7, r7, lsl #8                  @ tl
    add     ip, sp, #TF_SL
    stmia   ip, {r5-r7, r9}
    ldr     r2, [r4, #SPAN_Z]
    add     r2, r2, r3                      @ z + bias
    ldr     r3, [r4, #SPAN_DZ]
    add     r4, sp, #TF_Q                   @ the factors
.Ltf_px:
    ldr     ip, [r0], #4
    ldrb    r7, [r4], #1                    @ q
    mov     lr, r2, lsr #8
    cmp     lr, ip, lsr #11
    bhs     .Ltf_skip
    add     ip, sp, #TF_SL
    ldmia   ip, {r5, r6, r9, lr}            @ sl, ds, tl, dt
    mla     r5, r7, r6, r5
    mla     r9, r7, lr, r9
    add     ip, sp, #TF_MS
    ldmia   ip, {r6, r7}                    @ ms, mt
    mov     r5, r5, asr #12                 @ tx (signed)
    mov     r9, r9, asr #12                 @ ty (signed)
    ldr     ip, [sp, #TF_MODE]
    tst     ip, #1                          @ repeatS?
    bne     .Ltf_rep_s
    cmp     r5, #0
    movlt   r5, #0
    cmp     r5, r6
    movgt   r5, r6
    b       .Ltf_do_t
.Ltf_rep_s:
    tst     ip, #2                          @ flipS?
    addne   lr, r6, #1
    tstne   r5, lr
    mvnne   r5, r5
    and     r5, r5, r6
.Ltf_do_t:
    tst     ip, #4                          @ repeatT?
    bne     .Ltf_rep_t
    cmp     r9, #0
    movlt   r9, #0
    cmp     r9, r7
    movgt   r9, r7
    b       .Ltf_tex
.Ltf_rep_t:
    tst     ip, #8                          @ flipT?
    addne   lr, r7, #1
    tstne   r9, lr
    mvnne   r9, r9
    and     r9, r9, r7
.Ltf_tex:
    ldr     lr, [sp, #TF_SH]
    add     r5, r5, r9, lsl lr
    ldrb    r5, [r10, r5]                   @ ix
    ldr     r6, [sp, #TF_P0]
    ldr     r7, [sp, #TF_SPAN]
    cmp     r5, r8
    ble     .Ltf_skip
    sub     r6, r0, r6
    mov     lr, r2, lsr #8
    add     r5, r5, r11
    cmp     r6, r7
    orrhs   r5, r5, #1024
    orr     r5, r5, lr, lsl #11
    str     r5, [r0, #-4]
.Ltf_skip:
    add     r2, r2, r3
    subs    r1, r1, #1
    bne     .Ltf_px
    b       .Ltf_next_row
.Ltf_c_fallback:
    ldr     r0, [sp, #TF_J]
    ldr     r1, [sp, #TF_Y]
    ldr     r3, [sp, #TF_B]
    and     ip, r1, #(BAND_LINES-1)
    ldr     r2, [r3, ip, lsl #2]
    ldrh    ip, [r0, #JOB_TOP]
    sub     r1, r1, ip
    bl      r3df_pal_general
.Ltf_next_row:
    ldr     r0, [sp, #TF_J]
    ldr     r1, [sp, #TF_Y]
    ldr     r2, [sp, #TF_LIM]
    ldr     r3, [sp, #TF_B]
    add     r1, r1, #1
    b       .Ltf_row
.Ltf_done:
    add     sp, sp, #TF_FRAME
    pop     {r4-r11, pc}
    .size r3df_pal_flip_arm, . - r3df_pal_flip_arm
