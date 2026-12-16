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
    @ Words 7..20 hold the general span constants. SP stays aligned.
    .equ FRAME, 84
    .equ L_TL, 28
    .equ L_MT, 32
    .equ L_SH, 36
    .equ L_P0, 44
    .equ L_SPAN, 48
    .equ L_INC, 52
    .equ L_DX, 56
    .equ L_DEN, 60
    .equ L_DN, 64
    .equ L_SL, 68
    .equ L_DS, 72
    .equ L_DT, 76
    .equ L_MS, 80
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

    @ Compare both pixels before either fetch. Fully opaque pairs can
    @ advance the pointer and write both packed words with one STM.
    .macro TILE_PAIRS name, cut
.L\name:
    ldmia   r0, {ip, lr}
    cmp     r5, ip, lsr #11
    bhs     .Lpartial\@
    cmp     r5, lr, lsr #11
    bhs     .Lmixed
    smlabt  ip, r7, r2, r6
    add     r2, r2, r3
    smlabt  lr, r7, r2, r6
    and     ip, r9, ip, lsr #12
    ldrb    ip, [r10, ip]
    and     lr, r9, lr, lsr #12
    ldrb    lr, [r10, lr]
    add     r2, r2, r3
    .if \cut
    cmp     ip, #0
    addne   ip, ip, r4
    strne   ip, [r0]
    cmp     lr, #0
    addne   lr, lr, r4
    strne   lr, [r0, #4]
    add     r0, r0, #8
    .else
    add     ip, ip, r4
    add     lr, lr, r4
    stmia   r0!, {ip, lr}
    .endif
    subs    r1, r1, #2
    bne     .L\name
    b       .Llast
.Lpartial\@:
    @ If only one Z test passed, select its factor and destination.
    cmp     r5, lr, lsr #11
    blo     .Lmixed_right
    add     r2, r2, r3, lsl #1
    add     r0, r0, #8
    subs    r1, r1, #2
    bne     .L\name
    b       .Llast
    .endm

    TILE_PAIRS solid, 0
    TILE_PAIRS cut, 1
.Lmixed_right:
    add     lr, r2, r3
    add     ip, r0, #4
    b       .Lone
.Lmixed:
    mov     lr, r2
    mov     ip, r0
.Lone:
    smlabt  lr, r7, lr, r6
    add     r2, r2, r3, lsl #1
    and     lr, r9, lr, lsr #12
    ldrb    lr, [r10, lr]
    add     r0, r0, #8
    cmp     lr, r11
    addgt   lr, lr, r4
    strgt   lr, [ip]
    subs    r1, r1, #2
    bne     .Ldispatch
.Llast:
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
    beq     .Luniform_last
    tst     r1, #1
    bne     .Luniform_odd
.Luniform_loop:
    ldmia   r0, {ip, lr}
    cmp     r5, ip, lsr #11
    strlo   r4, [r0]
    cmp     r5, lr, lsr #11
    strlo   r4, [r0, #4]
    add     r0, r0, #8
    subs    r1, r1, #2
    bne     .Luniform_loop
    b       .Luniform_last
.Luniform_odd:
    UNIFORM_PIXEL r4
    subs    r1, r1, #1
    bne     .Luniform_loop
.Luniform_last:
    UNIFORM_PIXEL r6
    b       .Lend
.Lcuts:
    .word   r3df_scan_cuts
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
    @ General spans retain interpolation and scalar escapes from the
    @ scan band. r8 (hole limit), r10 (texture) and r11 (token base)
    @ survive all rows of a job, including calls into the scalar path.
.Lgjob:
    ldr     r6, [r0, #JOB_MASK]
    ldr     r10, [r0, #JOB_TEX]
    HOLE_LIMIT r8, r9
    mov     r11, r9, lsr #TOKEN_SHIFT
    mov     ip, r6, lsl #22
    mov     ip, ip, lsr #22
    str     ip, [sp, #L_MS]
    mov     ip, r6, lsl #12
    mov     ip, ip, lsr #22
    str     ip, [sp, #L_MT]
    mov     ip, r6, lsr #20
    str     ip, [sp, #L_SH]
.Lgrow:
    str     r1, [sp, #20]
    ldrh    ip, [r0, #JOB_TOP]
    ldr     r4, [r0, #JOB_SP]
    ldr     r9, [r0, #JOB_FL]
    sub     ip, r1, ip
    rsb     ip, ip, ip, lsl #3
    add     r4, r4, ip, lsl #2          @ the row's span (28 bytes)
    tst     r9, #(FLAG_FLIP|FLAG_GOUR|FLAG_MOD)
    bne     .Lgc
    ldrh    r5, [r4, #SPAN_WIDTH]
    tst     r9, #FLAG_SINGLE
    beq     .Lusual
    cmp     r5, #1
    beq     .Lsingle
.Lusual:
    ldrh    r6, [r4, #SPAN_W0]
    ldrh    r7, [r4, #SPAN_W1]
    cmp     r5, #0
    beq     .Lgnext
    subs    lr, r6, r7                  @ dx
    bne     .Lgdx
    tst     r6, #127
    beq     .Lgc                        @ equal W on a multiple of 128
    b       .Lgok
.Lgdx:
    cmp     lr, #0
    rsblt   ip, lr, #0
    movge   ip, lr
    cmp     r7, ip, lsl #5
    bhs     .Lgok
    ldr     ip, .Lcuts
    ldr     ip, [ip]
    tst     ip, #1
    beq     .Lgc                        @ abs(dx)*32 > w1 divides
    orr     r9, r9, #16384
.Lgok:
    ldr     ip, [r3, #BAND_START]
    str     lr, [sp, #L_DX]
    ldr     r0, [r0, #JOB_RCP]
    sub     ip, r1, ip
    ldr     r2, [r3, ip, lsl #2]        @ depth row
    ldr     r3, [r3, #BAND_BIAS]
    mul     r7, r5, r7                  @ den = w1 * width
    mov     r6, r6, lsl #8              @ dn = w0 << 8
    ldr     ip, [r0, r5, lsl #2]        @ rcp32[width]
    str     r7, [sp, #L_DEN]
    str     r6, [sp, #L_DN]
    mov     ip, ip, lsr #8
    add     ip, ip, #1
    tst     r9, #16384
    movne   ip, #0
    str     ip, [sp, #L_INC]
    ldrh    r0, [r4, #SPAN_X]
    ldrh    r6, [r4, #SPAN_E0]
    ldrh    r7, [r4, #SPAN_E1]
    rsb     r1, r0, #256
    cmp     r5, r1
    movlt   r1, r5                      @ cap
    add     r0, r2, r0, lsl #2          @ depth at x
    add     ip, r0, r6, lsl #2
    add     ip, ip, #4
    str     ip, [sp, #L_P0]             @ edge iff post-index - P0 >= SPAN (unsigned)
    subs    ip, r7, r6
    movlt   ip, #0
    mov     ip, ip, lsl #2
    str     ip, [sp, #L_SPAN]
    ldrsh   r6, [r4, #SPAN_S0]
    ldrsh   r7, [r4, #SPAN_S1]
    ldrsh   r5, [r4, #SPAN_T0]
    ldrsh   ip, [r4, #SPAN_T1]
    ldr     r2, [r4, #SPAN_Z]
    add     r2, r2, r3                  @ biased 24.8, retain fractional carry
    ldr     r3, [r4, #SPAN_DZ]
    sub     r7, r7, r6                  @ ds
    sub     ip, ip, r5                  @ dt
    mov     r6, r6, lsl #8              @ sl
    mov     r5, r5, lsl #8              @ tl
    str     r5, [sp, #L_TL]
    orrs    lr, lr, r3
    bne     .Lpersp_t
    @ Equal W and depth: the factor's upper half drives SMLABT/SMLATT
    @ when both deltas are signed halfwords.
    mov     lr, r7, lsl #16
    cmp     r7, lr, asr #16
    moveq   r4, ip, lsl #16
    cmpeq   ip, r4, asr #16
    bne     .Lpersp_t
    mov     lr, lr, lsr #16
    orr     r7, lr, r4                  @ dt:ds
    ldr     r5, [sp, #L_INC]
    ldr     r3, [sp, #L_MS]
    mov     r2, r2, lsr #8
    mov     r4, #0
.Llvl:
    ldr     ip, [r0], #4
    cmp     r2, ip, lsr #11
    bhs     .Llvl_skip
    ldr     ip, [sp, #L_TL]
    smlabt  lr, r7, r4, r6
    ldr     r9, [sp, #L_MT]
    smlatt  ip, r7, r4, ip
    and     lr, r3, lr, asr #12
    and     ip, r9, ip, asr #12
    ldr     r9, [sp, #L_SH]
    add     lr, lr, ip, lsl r9
    ldrb    lr, [r10, lr]
    ldr     r9, [sp, #L_P0]
    sub     r9, r0, r9
    ldr     ip, [sp, #L_SPAN]
    cmp     lr, r8
    ble     .Llvl_skip
    cmp     r9, ip
    add     lr, lr, r11
    orrhs   lr, lr, #1024
    orr     lr, lr, r2, lsl #11
    str     lr, [r0, #-4]
.Llvl_skip:
    add     r4, r4, r5
    subs    r1, r1, #1
    bne     .Llvl
    b       .Lgnext
    .macro SCAN_Q label
    ldr     r5, [sp, #L_INC]
    ldr     r6, [sp, #L_DX]
    cmp     r5, #0
    beq     .L\label\()_divide
    mul     r7, r5, r4
    cmp     r6, #0
    mov     r7, r7, lsr #16             @ q
    beq     .L\label\()_q
    ldr     r9, [sp, #L_DEN]
    ldr     r5, [sp, #L_DN]
    mla     r9, r6, r4, r9              @ dv = den + dx*i
    mul     r5, r4, r5                  @ i*dn
    mul     r6, r7, r9
    sub     r5, r5, r6                  @ rem
.L\label\()_up:
    cmp     r5, r9
    subge   r5, r5, r9
    addge   r7, r7, #1
    bge     .L\label\()_up
.L\label\()_down:
    cmp     r5, #0
    addlt   r5, r5, r9
    sublt   r7, r7, #1
    blt     .L\label\()_down
    b       .L\label\()_q
.L\label\()_divide:
    ldr     r9, [sp, #L_DEN]
    ldr     r5, [sp, #L_DN]
    mla     r9, r6, r4, r9
    mul     r5, r4, r5
    @ q = 256*i*w0 / ((width-i)*w1 + i*w0) < 256, w0,w1 in 1..32767.
    @ The upper endpoint reciprocal (r3d_tables.c) underestimates by at most
    @ 1/257 + 2^-31 relatively. Thus one exact remainder correction suffices.
    clz     r6, r9
    mov     r7, r9, lsl r6
    ldr     ip, .Lrec
    mov     r7, r7, lsr #23
    and     r7, r7, #255
    ldr     ip, [ip, r7, lsl #2]
    rsb     r6, r6, #31
    umull   lr, r7, ip, r5
    mov     r7, r7, lsr r6
    mul     ip, r7, r9
    sub     r5, r5, ip
    cmp     r5, r9
    addhs   r7, r7, #1
.L\label\()_q:
    .endm

.Lpersp_t:
    str     r6, [sp, #L_SL]
    str     r7, [sp, #L_DS]
    str     ip, [sp, #L_DT]
    mov     r4, #0
.Lpsp:
    ldr     ip, [r0], #4
    mov     lr, r2, lsr #8
    cmp     lr, ip, lsr #11
    bhs     .Lpsp_skip
    SCAN_Q  psp
    ldr     r5, [sp, #L_SL]
    ldr     r6, [sp, #L_DS]
    ldr     r9, [sp, #L_TL]
    ldr     lr, [sp, #L_DT]
    mla     r5, r7, r6, r5
    mla     r9, r7, lr, r9
    ldr     r6, [sp, #L_MS]
    ldr     lr, [sp, #L_MT]
    ldr     r7, [sp, #L_SH]
    and     r5, r6, r5, asr #12
    and     r9, lr, r9, asr #12
    add     r5, r5, r9, lsl r7
    ldrb    r5, [r10, r5]
    ldr     r6, [sp, #L_P0]
    ldr     r7, [sp, #L_SPAN]
    cmp     r5, r8
    ble     .Lpsp_skip
    sub     r6, r0, r6
    mov     lr, r2, lsr #8
    cmp     r6, r7
    add     r5, r5, r11
    orrhs   r5, r5, #1024
    orr     r5, r5, lr, lsl #11
    str     r5, [r0, #-4]
.Lpsp_skip:
    add     r2, r2, r3
    add     r4, r4, #1
    subs    r1, r1, #1
    bne     .Lpsp
    b       .Lgnext

.Lsingle:
    @ Only the left vertex matters for this opaque span. Both texture
    @ coordinates use factor zero and the only pixel is an edge.
    and     ip, r1, #(BAND_LINES-1)
    ldr     r2, [r3, ip, lsl #2]
    ldrh    r0, [r4, #SPAN_X]
    ldr     r5, [r4, #SPAN_Z]
    ldr     r6, [r2, r0, lsl #2]
    ldr     lr, [r3, #BAND_BIAS]
    add     r5, r5, lr
    mov     r5, r5, lsr #8
    cmp     r5, r6, lsr #11
    bhs     .Lgnext
    ldrsh   r6, [r4, #SPAN_S0]
    ldrsh   r7, [r4, #SPAN_T0]
    ldr     lr, [sp, #L_MS]
    ldr     r1, [sp, #L_MT]
    and     r6, lr, r6, lsr #4
    and     r7, r1, r7, lsr #4
    ldr     lr, [sp, #L_SH]
    add     r6, r6, r7, lsl lr
    ldrb    r6, [r10, r6]
    orr     r5, r11, r5, lsl #11
    cmp     r6, r8
    orr     r5, r5, #1024
    addgt   r5, r5, r6
    strgt   r5, [r2, r0, lsl #2]
    b       .Lgnext
.Lgc:
    ldr     r0, [sp, #16]
    ldr     r1, [sp, #20]
    ldr     r3, [sp, #12]
    add     r2, r1, #1
    bl      r3df_palette_slow
.Lgnext:
    ldr     r1, [sp, #20]
    ldr     r2, [sp, #24]
    add     r1, r1, #1
    cmp     r1, r2
    ldrlt   r0, [sp, #16]
    ldrlt   r3, [sp, #12]
    blt     .Lgrow
    ldmia   sp, {r0-r3}
    b       .Ljob
    .size r3df_palette_band_arm, . - r3df_palette_band_arm

    @ A uniform translucent row leaves opaque ID, depth and edge intact.
    @ Cache the most recent (RGBA,id) operation on each destination token.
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
    ldr     r8, [sp, #32]
    ldr     r9, [sp, #36]
    mov     r10, #1024
    sub     r10, r10, #1
.Lmix:
    ldr     r3, [r4], #4
    cmp     r3, r6
    bls     .Lmix_skip
    and     r0, r3, r10
    ldr     r2, [r8, r0, lsl #2]
    mov     ip, r0, lsl #1
    cmp     r2, r7
    bne     .Lmiss
    ldrh    r0, [r9, ip]
.Lmix_out:
    bic     r3, r3, r10
    orr     r3, r3, r0
    str     r3, [r4, #-4]
.Lmix_skip:
    subs    r5, r5, #1
    bne     .Lmix
    pop     {r4-r10, pc}
.Lmiss:
    mov     r1, r7
    bl      r3df_pal_blend
    ldr     r3, [r4, #-4]
    b       .Lmix_out
    .size r3df_pal_uniform_arm, . - r3df_pal_uniform_arm
