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
    sub     r7, r7, r6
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
    sub     r7, r7, r6
    mov     r7, r7, lsl lr
    mov     r6, r6, lsl #8
    mov     r6, r6, lsl lr
    b       .Lsample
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
    mla     ip, r4, lr, r6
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
    mul     r7, r3, r0
    add     r5, r8, r3
    mul     r9, r5, r0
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
.Lpalext:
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
    add     ip, r8, r11, lsl #3
    ldr     r11, [ip]                       @ palWork->mix[2*t] (source)
    cmp     r11, lr
    bne     .Ltq_miss
    ldr     lr, [ip, #4]                    @ palWork->mix[2*t+1] (dest)
.Ltq_blend_wr:
    ldr     ip, [r0, #-4]
    bic     ip, ip, #0x300
    bic     ip, ip, #0x0ff
    orr     ip, ip, lr
    str     ip, [r0, #-4]
.Ltq_next:
    subs    r1, r1, #1
    bne     .Ltq_px
    b       .Ltq_next_row
.Ltq_miss:
    push    {r0-r3}
    ldr     r0, [r0, #-4]
    mov     r0, r0, lsl #22
    mov     r0, r0, lsr #22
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
    @ Factors from r3df_pal_q; S, T, masks and ID stay in registers (like .Lgpx),
    @ eliminating per-pixel stack reloads. Linear-W or >64K textures -> C.
    .equ TG_TMP, 0                          @ 2 words: saved r4, r5 during blend/solid
    .equ TG_J, 8
    .equ TG_Y, 12
    .equ TG_LIM, 16
    .equ TG_B, 20
    .equ TG_MIX, 24                         @ palWork->mix
    .equ TG_P0, 28
    .equ TG_SPAN, 32
    .equ TG_ZP, 36
    .equ TG_CAP, 40
    .equ TG_SH, 44
    .equ TG_MS, 48
    .equ TG_M9, 52                          @ (id << 16) | (mt << sh)
    .equ TG_Q, 56                           @ the factors, a byte a pixel
    .equ TG_FRAME, 316                      @ 316 + 36 (pushed) = 352 (8-byte aligned)
    .section .palext,"ax",%progbits
    .global r3df_pal_tgen_arm
    .type r3df_pal_tgen_arm, %function
    .balign 32
r3df_pal_tgen_arm:
    push    {r4-r11, lr}
    sub     sp, sp, #TG_FRAME
    add     ip, sp, #TG_J
    stmia   ip, {r0-r3}
    ldr     r4, [r0, #JOB_FL]
    ldr     r5, [r3, #BAND_COLOUR]          @ palWork
    ldr     r6, [r0, #JOB_MASK]
    and     r4, r4, #63                     @ id
    add     r5, r5, #PAL_MIX
    str     r5, [sp, #TG_MIX]
    ldr     r10, [r0, #JOB_TEX]
    ldr     r11, [r0, #JOB_LUT]
    mov     r7, r6, lsl #22
    mov     r7, r7, lsr #22                 @ ms
    mov     r8, r6, lsl #12
    mov     r8, r8, lsr #22                 @ mt
    mov     r6, r6, lsr #20                 @ sh
    mov     r8, r8, lsl r6                  @ mt << sh
    cmp     r8, #65536
    bhs     .Ltg_c_all                      @ > 64K texels -> C
    orr     r9, r8, r4, lsl #16             @ (id << 16) | (mt << sh)
    str     r6, [sp, #TG_SH]
    str     r7, [sp, #TG_MS]
    str     r9, [sp, #TG_M9]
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
    ldr     r0, [sp, #TG_ZP]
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
    ldr     r8, [sp, #TG_MS]
    ldr     r9, [sp, #TG_M9]
    sub     r1, r1, #1
    add     r8, r8, r1, lsl #16             @ (cap - 1) << 16 | ms
    ldr     lr, [sp, #TG_SH]
    ldr     ip, [r3, #BAND_BIAS]
    ldr     r2, [r4, #SPAN_Z]
    ldr     r3, [r4, #SPAN_DZ]
    add     r2, r2, ip                      @ z + bias
    ldrsh   r6, [r4, #SPAN_S0]
    ldrsh   r5, [r4, #SPAN_S1]
    ldrsh   r7, [r4, #SPAN_T0]
    ldrsh   ip, [r4, #SPAN_T1]
    sub     r4, r5, r6                      @ ds
    sub     r5, ip, r7                      @ dt
    mov     r4, r4, lsl #4                  @ ds << 4
    mov     r5, r5, lsl #4
    mov     r5, r5, lsl lr                  @ dt << (4 + sh)
    mov     r6, r6, lsl #12                 @ sl << 12
    mov     r7, r7, lsl #12
    mov     r7, r7, lsl lr                  @ tl << (12 + sh)
    add     r1, sp, #TG_Q
.Ltg_px:
    ldr     ip, [r0], #4
    ldrb    lr, [r1], #1                    @ q (0..255)
    mov     ip, ip, lsr #11
    cmp     ip, r2, lsr #8
    bls     .Ltg_skip
    mla     ip, r4, lr, r6                  @ S (Rs = lr -> 2 cyc)
    mla     lr, r5, lr, r7                  @ T (Rs = lr -> 2 cyc)
    and     ip, r8, ip, lsr #16
    and     lr, r9, lr, lsr #16
    add     lr, lr, ip
    ldrb    ip, [r10, lr]                   @ ix
    ldr     ip, [r11, ip, lsl #2]           @ c = lut[ix]
    movs    lr, ip, lsr #18
    beq     .Ltg_skip
    stmia   sp, {r4, r5}
    cmp     lr, #63
    beq     .Ltg_solid
    ldr     r4, [r0, #-4]                   @ old_z (L1 hit)
    ldr     r5, [sp, #TG_MIX]
    mov     lr, r4, lsl #22
    mov     lr, lr, lsr #22                 @ t = old_z & 1023
    add     r5, r5, lr, lsl #3
    mov     lr, r9, lsr #16                 @ id
    orr     ip, lr, ip, lsl #6              @ key = (c << 6) | id
    ldmia   r5, {r5, lr}                    @ source[t], dest[t]
    cmp     r5, ip
    bne     .Ltg_miss
.Ltg_blend_wr:
    mov     r5, r4, lsl #22
    sub     r4, r4, r5, lsr #22
    orr     r4, r4, lr
    str     r4, [r0, #-4]
    ldmia   sp, {r4, r5}
.Ltg_skip:
    add     r2, r2, r3
    subs    r8, r8, #65536
    bhs     .Ltg_px
    b       .Ltg_next_row
.Ltg_miss:
    push    {r0-r3}
    mov     r0, r4, lsl #22
    mov     r0, r0, lsr #22
    mov     r1, ip
    bl      r3df_pal_blend
    mov     lr, r0
    pop     {r0-r3}
    b       .Ltg_blend_wr
.Ltg_solid:
    ldr     r4, .Ltg_hash
    mov     r5, r9, lsr #16                 @ id
    mul     r4, ip, r4
    orr     lr, r5, ip, lsl #6              @ key = (c << 6) | id
    ldr     r5, [sp, #TG_MIX]
    mov     r4, r4, lsr #26
    sub     r5, r5, #(PAL_MIX - PAL_SOLID)
    add     r5, r5, r4, lsl #3
    ldmia   r5, {r4, r5}                    @ key, result
    cmp     r4, lr
    bne     .Ltg_solid_miss
.Ltg_solid_ok:
    mov     ip, r2, lsr #8
    ldr     r4, [sp, #TG_P0]
    ldr     lr, [sp, #TG_SPAN]
    sub     r4, r0, r4
    orr     r5, r5, ip, lsl #11
    cmp     r4, lr
    orrhs   r5, r5, #1024
    str     r5, [r0, #-4]
    ldmia   sp, {r4, r5}
    b       .Ltg_skip
.Ltg_solid_miss:
    push    {r0-r3}
    mov     r0, ip
    mov     r1, r9, lsr #16
    bl      r3df_pal_solid_miss
    mov     r5, r0
    pop     {r0-r3}
    b       .Ltg_solid_ok
.Ltg_c_all:
    cmp     r1, r2
    bge     .Ltg_done
    str     r1, [sp, #TG_Y]
    and     ip, r1, #(BAND_LINES-1)
    ldr     r2, [r3, ip, lsl #2]
    ldrh    ip, [r0, #JOB_TOP]
    sub     r1, r1, ip
    bl      r3df_pal_general
    add     ip, sp, #TG_J
    ldmia   ip, {r0-r3}
    add     r1, r1, #1
    b       .Ltg_c_all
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
    add     ip, sp, #TG_J
    ldmia   ip, {r0-r3}
    add     r1, r1, #1
    b       .Ltg_row
.Ltg_done:
    add     sp, sp, #TG_FRAME
    pop     {r4-r11, pc}
.Ltg_hash:
    .word   2654435761
    .size r3df_pal_tgen_arm, . - r3df_pal_tgen_arm

    @ Opaque clamped/mirrored general jobs (FLAG_FLIP, no TILE/TRANS/GOUR/MOD).
    @ Evaluates scan_coord inline from mode bits packed in r2>>16:
    @ bit 0=repS, 1=flipS, 2=repT, 3=flipT. S, T, masks in registers; edges
    @ peeled into runs (like .Lgpx). Linear-W -> C.
    .equ TF_TMP, 0                          @ 2 words: saved r4, r5
    .equ TF_J, 8
    .equ TF_Y, 12
    .equ TF_LIM, 16
    .equ TF_B, 20
    .equ TF_MSH, 24                         @ (sh << 4) | mode
    .equ TF_MS, 28
    .equ TF_M9, 32                          @ (hole << 16) | mt
    .equ TF_ZP, 36
    .equ TF_CAP, 40
    .equ TF_NEXT, 44                        @ remaining runs: n2 | (n3 << 16)
    .equ TF_Q, 48                           @ the factors, a byte a pixel
    .equ TF_FRAME, 308                      @ 308 + 36 = 344 (8-byte aligned)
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
    add     ip, sp, #TF_J
    stmia   ip, {r0-r3}
    ldr     r9, [r0, #JOB_FL]
    mov     r11, r9, lsr #TOKEN_SHIFT
    ldr     r10, [r0, #JOB_TEX]
    ldr     r6, [r0, #JOB_MASK]
    mov     r5, r6, lsl #22
    mov     r5, r5, lsr #22                 @ ms
    mov     r7, r6, lsl #12
    mov     r7, r7, lsr #22                 @ mt
    mov     r6, r6, lsr #20                 @ sh
    orr     r4, r4, r6, lsl #4              @ (sh << 4) | mode
    tst     r9, #FLAG_HOLE
    orrne   r7, r7, #65536                  @ (hole << 16) | mt
    str     r4, [sp, #TF_MSH]
    str     r5, [sp, #TF_MS]
    str     r7, [sp, #TF_M9]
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
    ldr     r0, [sp, #TF_ZP]
    ldr     ip, [sp, #TF_CAP]
    ldr     r3, [sp, #TF_B]
    ldr     r1, [r4, #SPAN_E0]              @ e0 | (e1 << 16)
    mov     lr, r1, lsr #16
    mov     r1, r1, lsl #16
    cmp     ip, r1, lsr #16
    movhs   r1, r1, lsr #16
    movlo   r1, ip                          @ left edge run
    cmp     lr, ip
    movhi   lr, ip
    cmp     lr, r1
    movlo   lr, r1
    sub     ip, ip, lr                      @ right edge run
    sub     lr, lr, r1                      @ interior run
    orr     lr, lr, ip, lsl #16
    str     lr, [sp, #TF_NEXT]
    ldr     r8, [sp, #TF_MS]
    ldr     r9, [sp, #TF_M9]
    orr     r11, r11, #1024
    sub     r8, r8, #65536
    ldr     ip, [r3, #BAND_BIAS]
    ldr     r2, [r4, #SPAN_Z]
    ldr     r3, [r4, #SPAN_DZ]
    add     r2, r2, ip                      @ z + bias
    ldrsh   r6, [r4, #SPAN_S0]
    ldrsh   r5, [r4, #SPAN_S1]
    ldrsh   r7, [r4, #SPAN_T0]
    ldrsh   ip, [r4, #SPAN_T1]
    sub     r4, r5, r6                      @ ds
    sub     r5, ip, r7                      @ dt
    mov     r6, r6, lsl #8                  @ sl << 8
    mov     r7, r7, lsl #8                  @ tl << 8
    cmp     r1, #0
    add     r8, r8, r1, lsl #16
    add     r1, sp, #TF_Q
    beq     .Ltf_run
.Ltf_px:
    ldr     ip, [r0], #4
    ldrb    lr, [r1], #1                    @ q (0..255)
    mov     ip, ip, lsr #11
    cmp     ip, r2, lsr #8
    bls     .Ltf_skip
    mla     ip, r4, lr, r6                  @ sl<<8 + ds*q (Rs=lr -> 2 cyc)
    mla     lr, r5, lr, r7                  @ tl<<8 + dt*q (Rs=lr -> 2 cyc)
    stmia   sp, {r4, r5}
    mov     r4, ip, asr #12                 @ tx (signed)
    mov     r5, lr, asr #12                 @ ty (signed)
    ldr     ip, [sp, #TF_MSH]
    mov     lr, r8, lsl #16
    mov     lr, lr, lsr #16                 @ ms
    tst     ip, #1                          @ repeatS?
    bne     .Ltf_rep_s
    cmp     r4, #0
    movlt   r4, #0
    cmp     r4, lr
    movgt   r4, lr
    b       .Ltf_do_t
.Ltf_rep_s:
    tst     ip, #2                          @ flipS?
    beq     1f
    add     lr, lr, #1
    tst     r4, lr
    mvnne   r4, r4
    sub     lr, lr, #1
1:  and     r4, r4, lr
.Ltf_do_t:
    mov     lr, r9, lsl #16
    mov     lr, lr, lsr #16                 @ mt
    tst     ip, #4                          @ repeatT?
    bne     .Ltf_rep_t
    cmp     r5, #0
    movlt   r5, #0
    cmp     r5, lr
    movgt   r5, lr
    b       .Ltf_tex
.Ltf_rep_t:
    tst     ip, #8                          @ flipT?
    beq     2f
    add     lr, lr, #1
    tst     r5, lr
    mvnne   r5, r5
    sub     lr, lr, #1
2:  and     r5, r5, lr
.Ltf_tex:
    mov     ip, ip, lsr #4                  @ sh
    add     r4, r4, r5, lsl ip
    ldrb    ip, [r10, r4]                   @ ix
    ldmia   sp, {r4, r5}
    mov     lr, r2, lsr #8
    cmp     ip, r9, lsr #16
    addhs   ip, ip, r11
    orrhs   ip, ip, lr, lsl #11
    strhs   ip, [r0, #-4]
.Ltf_skip:
    add     r2, r2, r3
    subs    r8, r8, #65536
    bhs     .Ltf_px
.Ltf_run:
    ldr     lr, [sp, #TF_NEXT]
    eor     r11, r11, #1024
    cmp     lr, #0
    mov     ip, lr, lsr #16
    beq     .Ltf_next_row
    str     ip, [sp, #TF_NEXT]
    movs    ip, lr, lsl #16
    beq     .Ltf_run
    add     r8, r8, ip
    b       .Ltf_px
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
    bic     r11, r11, #1024
    add     ip, sp, #TF_J
    ldmia   ip, {r0-r3}
    add     r1, r1, #1
    b       .Ltf_row
.Ltf_done:
    add     sp, sp, #TF_FRAME
    pop     {r4-r11, pc}
    .size r3df_pal_flip_arm, . - r3df_pal_flip_arm

    @ The packed scan's set-up (r3dx_sides.c): r2 rows (1..SIDE_ROWS, all of
    @ one edge) of the left (r3 = 0) or the right side (1) into the records
    @ at r1. A record is a row's:
    @   +0 left, +8 right:   first | last << 16, Z | (vertical edge) << 31
    @   +16 left, +28 right: S, T and W in the upper halfwords
    @ In short passes, each with its state in registers: the positions (and
    @ the depth, stepped exactly, of an edge with a row a step), the factors,
    @ the attributes. scan_factor and scan_edge_z (r3df_scan.h) bit for bit.
    .equ SR_LIST, 0                     @ positions, then factors
    .equ SR_OUT, 32
    .equ SR_N, 36
    .equ SR_OUT1, 40
    .equ SR_FRAME, 44
    .section .palextx,"ax",%progbits
    .global r3df_side_rows_arm
    .type r3df_side_rows_arm, %function
    .balign 32
r3df_side_rows_arm:
    push    {r4-r11, lr}
    sub     sp, sp, #SR_FRAME
    add     r1, r1, r3, lsl #3
    add     ip, r1, #16
    add     ip, ip, r3, lsl #2          @ +16 or +28
    str     ip, [sp, #SR_OUT]
    str     r2, [sp, #SR_N]
    ldmib   r0, {r4-r7}                 @ (l, r) u, b
    ldr     r4, [r6, #VERTEX_Z]
    ldr     r5, [r7, #VERTEX_Z]
    ldr     r10, [r0, #EDGE_LEN]
    ldr     r11, [r0, #EDGE_RCP]
    ldr     lr, [r0, #(EDGE_XPOS + 8)]
    cmp     lr, #0
    bne     .Lsr_wide

    @ Z = low + floor(D pos / len), or D (len - pos): quotient and remainder
    @ of the first row, then stepped by those of D.
    ldr     r8, [r0, #EDGE_T]
    subs    r9, r5, r4                  @ D
    movlt   r4, r5                      @ low
    rsblt   r9, r9, #0
    sublt   r8, r10, r8
    mul     r3, r9, r8
    mov     r7, #0
    movlt   r7, #1                      @ falling
    umull   ip, r5, r3, r11
    mul     ip, r5, r10
    sub     r6, r3, ip                  @ the remainder
    cmp     r6, r10
    subhs   r6, r6, r10
    addhs   r5, r5, #1
    add     r5, r5, r4                  @ Z
    umull   ip, r8, r9, r11
    mul     ip, r8, r10
    sub     r9, r9, ip
    cmp     r9, r10
    subhs   r9, r9, r10
    addhs   r8, r8, #1                  @ its step r8, r9
    cmp     r7, #0
    beq     1f
    rsb     r8, r8, #0
    cmp     r9, #0
    subne   r8, r8, #1
    rsbne   r9, r9, r10
1:  ldr     lr, [r0, #(EDGE_XPOS + 12)]
    ldr     r3, [r0, #EDGE_XPOS]
    ldr     ip, [r0, #(EDGE_XPOS + 4)]
    cmp     lr, #0
    orreq   r5, r5, #0x80000000
2:  mov     r4, r3, lsr #16
    orr     r4, r4, r4, lsl #16
    add     r3, r3, ip
    strd    r4, [r1], #SIDE_REC
    add     r5, r5, r8
    add     r6, r6, r9
    cmp     r6, r10
    subhs   r6, r6, r10
    addhs   r5, r5, #1
    subs    r2, r2, #1
    bne     2b
    str     r3, [r0, #EDGE_XPOS]

    @ The factors: 512 pos (w0 >> 1) / ((w1 >> 1) (len - pos) + wa pos).
    @ The upper-endpoint reciprocal needs two corrections at most; leaves the
    @ exact remainder in \b.
    .macro SIDE_DIV q, n, d, rec, a, b
    clz     \a, \d
    mov     \b, \d, lsl \a
    mov     \b, \b, lsr #23
    and     \b, \b, #255
    ldr     \b, [\rec, \b, lsl #2]
    rsb     \a, \a, #31
    umull   lr, \q, \b, \n
    mov     \q, \q, lsr \a
    mul     \b, \q, \d
    sub     \b, \n, \b
    cmp     \b, \d
    subhs   \b, \b, \d
    addhs   \q, \q, #1
    cmp     \b, \d
    subhs   \b, \b, \d
    addhs   \q, \q, #1
    .endm
    ldr     r2, [sp, #SR_N]
    ldr     r3, [r0, #EDGE_T]
    add     r4, r3, r2
    str     r4, [r0, #EDGE_T]
    ldr     r5, [r0, #EDGE_W0]
    ldr     r6, [r0, #(EDGE_W0 + 4)]
    ldr     r7, [r0, #EDGE_WA]
    movs    r5, r5, lsr #1
    add     r1, sp, #SR_LIST
    beq     .Lsr_fzero                  @ w0 < 2: every factor is 0
    mov     r6, r6, lsr #1              @ B
    cmp     r6, r7
    movlo   lr, r6
    movhs   lr, r7                      @ min(B, wa)
    mov     r5, r5, lsl #9              @ dn = (w0 >> 1) << 9
    subs    r7, r7, r6                  @ dx = wa - B
    mov     ip, r7
    rsblt   ip, r7, #0                  @ |dx|
    mul     r8, r6, r10                 @ B * len
    cmp     r2, #3
    cmphs   lr, ip                      @ n >= 3 and min(B, wa) >= |dx|?
    blo     .Lsr_fdiv
    @ Stepped factors (exact, no division per row): q, rem, den, delta, m.
    cmp     r3, #0
    beq     .Lsr_fstep0
    mla     r8, r7, r3, r8              @ den(t)
    mul     r9, r5, r3                  @ num(t)
    ldr     r4, .Lsr_rec
    SIDE_DIV ip, r9, r8, r4, r6, r3     @ ip = q(t), r3 = rem(t)
    mov     r9, ip
    mov     r4, r3
    b       .Lsr_finit
.Lsr_fstep0:
    mov     r9, #0
    mov     r4, #0
.Lsr_finit:
    strh    r9, [r1], #2
    sub     r2, r2, #1
    mov     r3, r7                      @ dx
    mov     r7, r11, lsr #23            @ m = floor(512 / len)
    mul     lr, r3, r9                  @ q * dx
    sub     r5, r5, lr                  @ dn - q * dx
    add     ip, r8, r3                  @ den + dx
    mul     lr, ip, r7                  @ m * (den + dx)
    mul     r6, r3, r7                  @ m * dx
    sub     r5, r5, lr                  @ delta = dn - q*dx - m*(den + dx)
    mov     r6, r6, lsl #1              @ 2 * m * dx
.Lsr_fstep:
    add     r8, r8, r3
    add     r4, r4, r5
    sub     r5, r5, r6
    add     r9, r9, r7
    cmp     r4, r8
    bhs     .Lsr_ffix
.Lsr_fput:
    subs    r2, r2, #1
    strh    r9, [r1], #2
    bne     .Lsr_fstep
    b       .Lsr_values
.Lsr_ffix:
    cmp     r4, #0
    blt     .Lsr_fless
.Lsr_fmore:
    sub     r4, r4, r8
    add     r9, r9, #1
    sub     r5, r5, r3
    cmp     r4, r8
    bge     .Lsr_fm_more
    add     ip, r4, r5
    sub     ip, ip, r8
    cmp     ip, r3
    blt     .Lsr_fput
.Lsr_fm_more:
    sub     r5, r5, r8
    sub     r5, r5, r3
    add     r6, r6, r3, lsl #1
    add     r7, r7, #1
    cmp     r4, r8
    bge     .Lsr_fmore
    b       .Lsr_fput
.Lsr_fless:
    adds    r4, r4, r8
    sub     r9, r9, #1
    add     r5, r5, r3
    bmi     .Lsr_fm_less
    adds    ip, r4, r5
    bpl     .Lsr_fput
.Lsr_fm_less:
    add     r5, r5, r8
    add     r5, r5, r3
    sub     r6, r6, r3, lsl #1
    sub     r7, r7, #1
    cmp     r4, #0
    blt     .Lsr_fless
    b       .Lsr_fput
.Lsr_fzero:
    mov     ip, #0
1:  subs    r2, r2, #1
    strh    ip, [r1], #2
    bne     1b
    b       .Lsr_values
.Lsr_fdiv:
    mla     r8, r7, r3, r8              @ the denominator
    mul     r9, r5, r3                  @ the numerator
    ldr     r4, .Lsr_rec
    cmp     r9, #0
    bne     4f
3:  mov     ip, #0                      @ position 0
    subs    r2, r2, #1
    strh    ip, [r1], #2
    beq     .Lsr_values
    add     r8, r8, r7
    adds    r9, r9, r5
    beq     3b
4:  SIDE_DIV ip, r9, r8, r4, r6, r3
    subs    r2, r2, #1
    strh    ip, [r1], #2
    add     r8, r8, r7
    add     r9, r9, r5
    bne     4b

    @ S, T and W from the factors: base << 16 + (delta << 7) factor.
.Lsr_values:
    ldr     r1, [r0, #EDGE_U]
    ldr     r2, [r0, #EDGE_B]
    ldr     r3, [r0, #EDGE_W0]
    ldr     ip, [r0, #(EDGE_W0 + 4)]
    ldrsh   r4, [r1, #VERTEX_ST]
    ldrsh   r5, [r1, #(VERTEX_ST + 2)]
    ldrsh   r6, [r2, #VERTEX_ST]
    ldrsh   r7, [r2, #(VERTEX_ST + 2)]
    sub     ip, ip, r3
    sub     r6, r6, r4
    sub     r7, r7, r5
    mov     r8, ip, lsl #7
    mov     r6, r6, lsl #7
    mov     r7, r7, lsl #7
    mov     r9, r3, lsl #16
    mov     r4, r4, lsl #16
    mov     r5, r5, lsl #16
    ldr     r2, [sp, #SR_N]
    ldr     r0, [sp, #SR_OUT]
    add     r1, sp, #SR_LIST
5:  ldrh    r3, [r1], #2
    subs    r2, r2, #1
    mla     r10, r6, r3, r4
    mla     r11, r7, r3, r5
    mla     ip, r8, r3, r9
    stmia   r0, {r10, r11, ip}
    add     r0, r0, #SIDE_REC
    bne     5b
    add     sp, sp, #SR_FRAME
    pop     {r4-r11, pc}

    @ An edge with more than a pixel a row: the row's part of it from first
    @ to last. The values are the first pixel's, on the right side the last
    @ one's (or the first one's, when the row has none of it).
.Lsr_wide:
    str     r1, [sp, #SR_OUT1]
    ldr     r7, [r6]                    @ u's X
    ldr     r9, [r0, #EDGE_XPOS]
    ldr     r8, [r0, #(EDGE_XPOS + 4)]
    ldr     ip, [r0, #(EDGE_XPOS + 12)]
    add     lr, sp, #SR_LIST
1:  mov     r4, r9, asr #16
    add     r9, r9, r8
    mov     r5, r9, asr #16
    cmp     ip, #0
    subge   r5, r5, #1
    sublt   r6, r4, #1
    movlt   r4, r5                      @ first
    movlt   r5, r6                      @ last
    cmp     r3, #0
    moveq   r6, r4
    movne   r6, r5
    cmp     r6, r4
    movlt   r6, r4
    sub     r6, r6, r7
    cmp     r6, r10
    movhi   r6, r10
    strh    r6, [lr], #2
    mov     r4, r4, lsl #16
    mov     r4, r4, lsr #16
    orr     r4, r4, r5, lsl #16
    str     r4, [r1], #SIDE_REC
    subs    r2, r2, #1
    bne     1b
    str     r9, [r0, #EDGE_XPOS]
    ldr     r1, [sp, #SR_OUT1]
    ldr     r2, [sp, #SR_N]
    ldr     r3, [r0, #EDGE_T]
    ldr     r6, [r0, #EDGE_U]
    ldr     r7, [r0, #EDGE_B]
    add     r3, r3, r2
    str     r3, [r0, #EDGE_T]
    ldr     r4, [r6, #VERTEX_Z]
    ldr     r5, [r7, #VERTEX_Z]
    mov     r6, #0
    subs    r9, r5, r4
    movlt   r4, r5
    rsblt   r9, r9, #0
    movlt   r6, #1                      @ falling
    add     lr, sp, #SR_LIST
2:  ldrh    r3, [lr], #2
    cmp     r6, #0
    rsbne   r3, r3, r10
    mul     r8, r9, r3
    umull   ip, r5, r8, r11
    mul     ip, r5, r10
    sub     r8, r8, ip
    cmp     r8, r10
    adc     r5, r5, r4                  @ (one more for a remainder over len)
    str     r5, [r1, #4]
    add     r1, r1, #SIDE_REC
    subs    r2, r2, #1
    bne     2b
    ldr     r2, [sp, #SR_N]
    ldr     r5, [r0, #EDGE_W0]
    ldr     r3, [r0, #(EDGE_W0 + 4)]
    ldr     r7, [r0, #EDGE_WA]
    mov     r5, r5, lsr #1
    mov     r3, r3, lsr #1
    mov     r5, r5, lsl #9
    mul     r6, r3, r10
    sub     r7, r7, r3
    ldr     r4, .Lsr_rec
    add     r1, sp, #SR_LIST
3:  ldrh    r3, [r1]
    mov     ip, #512
    cmp     r3, r10
    bhs     4f
    mul     r9, r5, r3
    mov     ip, #0
    cmp     r9, #0
    beq     4f
    mla     r8, r7, r3, r6
    SIDE_DIV ip, r9, r8, r4, r11, r3
4:  strh    ip, [r1], #2
    subs    r2, r2, #1
    bne     3b
    b       .Lsr_values
.Lsr_rec:
    .word   r3d_recip_table
    .size r3df_side_rows_arm, . - r3df_side_rows_arm

    @ A tile's depth profile (r3df_scan_profile): r2 rows at r0, each
    @ Z << 8 | (W a multiple of 128) and the vertical factor. r1 the edge:
    @ w0, w1, len, wa and div made, u and b its upper and lower vertex.
    @ Two register-only passes: stepped factors into curve[k].f, then Z + W flag.
    .global r3df_scan_curve_arm
    .type r3df_scan_curve_arm, %function
    .balign 32
r3df_scan_curve_arm:
    push    {r4-r11, lr}
    push    {r0-r2}
    @ Pass 1: factors into curve[k].f (r0 + 4, stride 8)
    ldr     r10, [r1, #EDGE_LEN]
    ldr     r11, [r1, #EDGE_RCP]
    ldr     r5, [r1, #EDGE_W0]
    ldr     r6, [r1, #(EDGE_W0 + 4)]
    ldr     r7, [r1, #EDGE_WA]
    add     r1, r0, #4
    mov     r9, #0
    str     r9, [r1], #8                @ row 0: factor 0
    subs    r2, r2, #1
    beq     .Lcv_pass2
    movs    r5, r5, lsr #1
    beq     .Lcv_fzero
    mov     r6, r6, lsr #1              @ B
    cmp     r6, r7
    movlo   lr, r6
    movhs   lr, r7                      @ min(B, wa)
    mov     r5, r5, lsl #9              @ dn
    subs    r7, r7, r6                  @ dx = wa - B
    mov     ip, r7
    rsblt   ip, r7, #0
    mul     r8, r6, r10                 @ den(0) = B * len
    cmp     r2, #2
    cmphs   lr, ip
    blo     .Lcv_fdiv
    @ Stepped factors: r1 out, r2 count, r3 dx, r4 rem, r5 delta, r6 2*m*dx, r7 m, r8 den, r9 q
    mov     r3, r7
    mov     r4, #0
    mov     r7, r11, lsr #23            @ m = floor(512 / len)
    add     ip, r8, r3                  @ den + dx
    mul     lr, ip, r7                  @ m * (den + dx)
    mul     r6, r3, r7                  @ m * dx
    sub     r5, r5, lr                  @ delta = dn - m * (den + dx)
    mov     r6, r6, lsl #1              @ 2 * m * dx
.Lcv_fstep:
    add     r8, r8, r3
    add     r4, r4, r5
    sub     r5, r5, r6
    add     r9, r9, r7
    cmp     r4, r8
    bhs     .Lcv_ffix
.Lcv_fput:
    subs    r2, r2, #1
    str     r9, [r1], #8
    bne     .Lcv_fstep
    b       .Lcv_pass2
.Lcv_ffix:
    cmp     r4, #0
    blt     .Lcv_fless
.Lcv_fmore:
    sub     r4, r4, r8
    add     r9, r9, #1
    sub     r5, r5, r3
    cmp     r4, r8
    bge     .Lcv_fm_more
    add     ip, r4, r5
    sub     ip, ip, r8
    cmp     ip, r3
    blt     .Lcv_fput
.Lcv_fm_more:
    sub     r5, r5, r8
    sub     r5, r5, r3
    add     r6, r6, r3, lsl #1
    add     r7, r7, #1
    cmp     r4, r8
    bge     .Lcv_fmore
    b       .Lcv_fput
.Lcv_fless:
    adds    r4, r4, r8
    sub     r9, r9, #1
    add     r5, r5, r3
    bmi     .Lcv_fm_less
    adds    ip, r4, r5
    bpl     .Lcv_fput
.Lcv_fm_less:
    add     r5, r5, r8
    add     r5, r5, r3
    sub     r6, r6, r3, lsl #1
    sub     r7, r7, #1
    cmp     r4, #0
    blt     .Lcv_fless
    b       .Lcv_fput
.Lcv_fzero:
    str     r9, [r1], #8
    subs    r2, r2, #1
    bne     .Lcv_fzero
    b       .Lcv_pass2
.Lcv_fdiv:
    ldr     r4, .Lsr_rec
    add     r8, r8, r7
    mov     r9, r5
1:  SIDE_DIV ip, r9, r8, r4, r6, r3
    subs    r2, r2, #1
    str     ip, [r1], #8
    add     r8, r8, r7
    add     r9, r9, r5
    bne     1b
.Lcv_pass2:
    pop     {r0, r1, r3}                @ r0 curve, r1 e, r3 n
    ldr     r6, [r1, #EDGE_U]
    ldr     r7, [r1, #EDGE_B]
    ldr     r10, [r1, #EDGE_LEN]
    ldr     r11, [r1, #EDGE_RCP]
    ldr     r2, [r6, #VERTEX_Z]         @ Z of row 0
    ldr     r5, [r7, #VERTEX_Z]
    subs    r9, r5, r2
    mov     r7, #0
    rsblt   r9, r9, #0
    mvnlt   r7, #0
    umull   ip, r4, r9, r11             @ r4 = z_q
    mul     ip, r4, r10
    sub     r5, r9, ip                  @ r5 = z_r
    cmp     r5, r10
    subhs   r5, r5, r10
    addhs   r4, r4, #1
    cmp     r7, #0
    beq     2f
    rsb     r4, r4, #0
    cmp     r5, #0
    subne   r4, r4, #1
    rsbne   r5, r5, r10
2:  ldr     r7, [r1, #EDGE_W0]
    ldr     r8, [r1, #(EDGE_W0 + 4)]
    sub     r8, r8, r7                  @ w1 - w0
    mov     r7, r7, lsl #9              @ w0 << 9
    mov     r1, r3                      @ count
    mov     r3, #0                      @ z_rem
    mov     r6, r10                     @ len
.Lcv_z:
    ldr     r9, [r0, #4]                @ f (L1 hit)
    mov     ip, r2, lsl #8
    mla     lr, r8, r9, r7              @ W << 9 (Rs = r9 in 0..512)
    add     r2, r2, r4
    add     r3, r3, r5
    cmp     r3, r6
    subhs   r3, r3, r6
    addhs   r2, r2, #1
    tst     lr, #0xFE00
    orreq   ip, ip, #1
    str     ip, [r0], #8
    subs    r1, r1, #1
    bne     .Lcv_z
    pop     {r4-r11, pc}
    .size r3df_scan_curve_arm, . - r3df_scan_curve_arm

    @ The spans (r1) between the two sides of the records at r0. r2 is
    @ (rows - 1) << 1 | (opaque texels only: a span of one pixel keeps just
    @ its left values), r3 rcp32. Returns the next span, 0 for a row whose
    @ ends do not make a span on the screen.
    .global r3df_side_merge_arm
    .type r3df_side_merge_arm, %function
    .balign 32
r3df_side_merge_arm:
    push    {r4-r11, lr}
1:  ldmia   r0!, {r4-r7}
    mov     r8, r4, lsl #16
    mov     r8, r8, lsr #16             @ the left side's first pixel
    mov     r9, r6, lsl #16
    mov     r9, r9, asr #16             @ the right side's first
    mov     r10, r6, asr #16            @ and last
    cmp     r7, #0
    bge     3f
    @ A vertical right edge is a pixel to the left, but not at 0 and not on
    @ a vertical left edge.
    bic     r7, r7, #0x80000000
    cmp     r9, #0
    beq     3f
    cmp     r5, #0
    bge     2f
    cmp     r9, r8
    beq     3f
2:  sub     r9, r9, #1
    sub     r10, r10, #1
3:  bic     r5, r5, #0x80000000
    cmp     r10, r8
    blt     9f
    cmp     r9, r8
    movlt   r9, r8
    cmp     r10, r9
    movlt   r10, r9
    sub     r10, r10, r8                @ width - 1
    cmp     r8, #256
    cmplo   r10, #256
    bhs     9f
    mov     r6, r4, lsr #16
    cmp     r6, r9
    movhi   r6, r9
    sub     r6, r6, r8
    sub     r9, r9, r8
    add     r6, r6, #1
    orr     r6, r6, r9, lsl #16         @ e0, e1
    add     r4, r8, r10, lsl #16
    add     r4, r4, #65536              @ x, width
    subs    r9, r7, r5                  @ the depth's step: ceil_step
    mov     ip, r5, lsl #8
    mov     r5, r6
    mov     r6, ip                      @ z
    mov     r7, #0
    beq     4f
    rsblt   r8, r9, #0
    movgt   r8, r9
    mov     r8, r8, lsl #8
    addgt   r8, r8, r10
    add     r10, r10, #1
    ldr     r11, [r3, r10, lsl #2]
    umull   ip, r7, r11, r8
    mul     ip, r7, r10
    sub     r8, r8, ip
    cmp     r8, r10
    addhs   r7, r7, #1
    cmp     r9, #0
    rsblt   r7, r7, #0
4:  cmp     r4, #0x20000
    ldmia   r0!, {r8-r11, ip, lr}
    blo     6f
5:  mov     r8, r8, lsr #16
    mov     r11, r11, lsr #16
    orr     r8, r8, r11, lsl #16
    mov     r9, r9, lsr #16
    mov     ip, ip, lsr #16
    orr     r9, r9, ip, lsl #16
    mov     r10, r10, lsr #16
    mov     lr, lr, lsr #16
    orr     r10, r10, lr, lsl #16
    subs    r2, r2, #2
    stmia   r1!, {r4-r10}
    bge     1b
    mov     r0, r1
    pop     {r4-r11, pc}
6:  tst     r2, #1
    movne   r7, #0
    movne   r11, #0
    movne   ip, #0
    movne   lr, r10
    b       5b
9:  mov     r0, #0
    pop     {r4-r11, pc}
    .size r3df_side_merge_arm, . - r3df_side_merge_arm
