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
    @ Uses the exact perspective reciprocal + 1 correction instead of r3df_udiv
    @ and hits interleaved palWork->mix and palWork->solid caches inline.
    .equ TG_FRAME, 76
    .equ TG_J, 0
    .equ TG_Y, 4
    .equ TG_LIM, 8
    .equ TG_B, 12
    .equ TG_ID, 16
    .equ TG_PW, 20
    .equ TG_P0, 24
    .equ TG_SPAN, 28
    .equ TG_INC, 32
    .equ TG_DX, 36
    .equ TG_DEN, 40
    .equ TG_DN, 44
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
    add     r8, r5, #PAL_MIX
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
    subs    lr, r6, r7                      @ dx = w0 - w1
    bne     .Ltg_dx
    tst     r6, #127
    beq     .Ltg_c_fallback                 @ linear-W -> C
    mov     r9, #0
    b       .Ltg_ok
.Ltg_dx:
    cmp     lr, #0
    rsblt   ip, lr, #0
    movge   ip, lr
    cmp     r7, ip, lsl #5
    movhs   r9, #0
    movlo   r9, #1                          @ abs(dx)*32 > w1 -> exact reciprocal divide
.Ltg_ok:
    ldr     ip, [r3, #BAND_START]
    str     lr, [sp, #TG_DX]
    ldr     r0, [r0, #JOB_RCP]
    sub     ip, r1, ip
    ldr     r2, [r3, ip, lsl #2]            @ z_row
    ldr     r3, [r3, #BAND_BIAS]
    mul     r7, r5, r7                      @ den = w1 * width
    mov     r6, r6, lsl #8                  @ dn = w0 << 8
    ldr     ip, [r0, r5, lsl #2]            @ rcp32[width]
    str     r7, [sp, #TG_DEN]
    str     r6, [sp, #TG_DN]
    mov     ip, ip, lsr #8
    add     ip, ip, #1
    cmp     r9, #0
    movne   ip, #0
    str     ip, [sp, #TG_INC]
    ldrh    r0, [r4, #SPAN_X]
    ldrh    r6, [r4, #SPAN_E0]
    ldrh    r7, [r4, #SPAN_E1]
    rsb     r1, r0, #256
    cmp     r5, r1
    movlt   r1, r5                          @ cap
    cmp     r1, #0
    ble     .Ltg_next_row
    add     r0, r2, r0, lsl #2              @ zptr = z_row + x
    add     ip, r0, r6, lsl #2
    add     ip, ip, #4
    str     ip, [sp, #TG_P0]
    subs    ip, r7, r6
    movlt   ip, #0
    mov     ip, ip, lsl #2
    str     ip, [sp, #TG_SPAN]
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
    mov     r4, #0                          @ i
.Ltg_px:
    ldr     ip, [r0], #4
    mov     lr, r2, lsr #8
    cmp     lr, ip, lsr #11
    bhs     .Ltg_skip
    ldr     r5, [sp, #TG_INC]
    ldr     r6, [sp, #TG_DX]
    cmp     r5, #0
    beq     .Ltg_divide
    mul     r7, r5, r4
    cmp     r6, #0
    mov     r7, r7, lsr #16
    beq     .Ltg_q
    ldr     r9, [sp, #TG_DEN]
    ldr     r5, [sp, #TG_DN]
    mla     r9, r6, r4, r9                  @ dv = den + dx*i
    mul     r5, r4, r5                      @ i*dn
    mul     r6, r7, r9
    sub     r5, r5, r6                      @ rem
.Ltg_up:
    cmp     r5, r9
    subge   r5, r5, r9
    addge   r7, r7, #1
    bge     .Ltg_up
.Ltg_down:
    cmp     r5, #0
    addlt   r5, r5, r9
    sublt   r7, r7, #1
    blt     .Ltg_down
.Ltg_q:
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
    add     r4, r4, #1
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
.Ltg_divide:
    ldr     r9, [sp, #TG_DEN]
    ldr     r5, [sp, #TG_DN]
    mla     r9, r6, r4, r9
    mul     r5, r4, r5
    clz     r6, r9
    mov     r7, r9, lsl r6
    ldr     ip, .Ltg_rec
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
    b       .Ltg_q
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
.Ltg_rec:
    .word   r3d_recip_table
.Ltg_hash:
    .word   2654435761
    .size r3df_pal_tgen_arm, . - r3df_pal_tgen_arm

    @ Opaque clamped/mirrored general jobs (FLAG_FLIP, no TILE/TRANS/GOUR/MOD).
    @ Skips LUT lookup entirely and evaluates scan_coord inline from mode bits
    @ packed in r2>>16: bit 0=repS, 1=flipS, 2=repT, 3=flipT. Linear-W -> C.
    .equ TF_FRAME, 76
    .equ TF_J, 0
    .equ TF_Y, 4
    .equ TF_LIM, 8
    .equ TF_B, 12
    .equ TF_MODE, 16
    .equ TF_P0, 24
    .equ TF_SPAN, 28
    .equ TF_INC, 32
    .equ TF_DX, 36
    .equ TF_DEN, 40
    .equ TF_DN, 44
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
    subs    lr, r6, r7                      @ dx = w0 - w1
    bne     .Ltf_dx
    tst     r6, #127
    beq     .Ltf_c_fallback                 @ linear-W -> C
    mov     r9, #0
    b       .Ltf_ok
.Ltf_dx:
    cmp     lr, #0
    rsblt   ip, lr, #0
    movge   ip, lr
    cmp     r7, ip, lsl #5
    movhs   r9, #0
    movlo   r9, #1
.Ltf_ok:
    ldr     ip, [r3, #BAND_START]
    str     lr, [sp, #TF_DX]
    ldr     r0, [r0, #JOB_RCP]
    sub     ip, r1, ip
    ldr     r2, [r3, ip, lsl #2]            @ z_row
    ldr     r3, [r3, #BAND_BIAS]
    mul     r7, r5, r7                      @ den = w1 * width
    mov     r6, r6, lsl #8                  @ dn = w0 << 8
    ldr     ip, [r0, r5, lsl #2]            @ rcp32[width]
    str     r7, [sp, #TF_DEN]
    str     r6, [sp, #TF_DN]
    mov     ip, ip, lsr #8
    add     ip, ip, #1
    cmp     r9, #0
    movne   ip, #0
    str     ip, [sp, #TF_INC]
    ldrh    r0, [r4, #SPAN_X]
    ldrh    r6, [r4, #SPAN_E0]
    ldrh    r7, [r4, #SPAN_E1]
    rsb     r1, r0, #256
    cmp     r5, r1
    movlt   r1, r5                          @ cap
    cmp     r1, #0
    ble     .Ltf_next_row
    add     r0, r2, r0, lsl #2              @ zptr = z_row + x
    add     ip, r0, r6, lsl #2
    add     ip, ip, #4
    str     ip, [sp, #TF_P0]
    subs    ip, r7, r6
    movlt   ip, #0
    mov     ip, ip, lsl #2
    str     ip, [sp, #TF_SPAN]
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
    mov     r4, #0                          @ i
.Ltf_px:
    ldr     ip, [r0], #4
    mov     lr, r2, lsr #8
    cmp     lr, ip, lsr #11
    bhs     .Ltf_skip
    ldr     r5, [sp, #TF_INC]
    ldr     r6, [sp, #TF_DX]
    cmp     r5, #0
    beq     .Ltf_divide
    mul     r7, r5, r4
    cmp     r6, #0
    mov     r7, r7, lsr #16
    beq     .Ltf_q
    ldr     r9, [sp, #TF_DEN]
    ldr     r5, [sp, #TF_DN]
    mla     r9, r6, r4, r9
    mul     r5, r4, r5
    mul     r6, r7, r9
    sub     r5, r5, r6
.Ltf_up:
    cmp     r5, r9
    subge   r5, r5, r9
    addge   r7, r7, #1
    bge     .Ltf_up
.Ltf_down:
    cmp     r5, #0
    addlt   r5, r5, r9
    sublt   r7, r7, #1
    blt     .Ltf_down
.Ltf_q:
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
    add     r4, r4, #1
    subs    r1, r1, #1
    bne     .Ltf_px
    b       .Ltf_next_row
.Ltf_divide:
    ldr     r9, [sp, #TF_DEN]
    ldr     r5, [sp, #TF_DN]
    mla     r9, r6, r4, r9
    mul     r5, r4, r5
    clz     r6, r9
    mov     r7, r9, lsl r6
    ldr     ip, .Ltf_rec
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
    b       .Ltf_q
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
.Ltf_rec:
    .word   r3d_recip_table
    .size r3df_pal_flip_arm, . - r3df_pal_flip_arm
