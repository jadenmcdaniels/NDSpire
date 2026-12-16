@ Scanline renderer for indexed-texture trapezoids. See r3df_scan.h.
    .syntax unified
    .arm
#include "r3df_scan_job.h"

@ r0 depth pointer, r1 count, r2 factor << 16, r3 factor step, r4 packed depth,
@ r5 depth threshold, r6 S0 << 8, r7 ds, r8 colour offset, r9 S mask, r10 texture, r11 LUT.
    .macro SCAN_STORE texel
    cmp     \texel, #0x40000
    orrhi   \texel, \texel, #0x4000000
    strhi   \texel, [r0, r8]
    strhi   r4, [r0, #-4]
    .endm

    .macro SCAN_PIXEL
    ldr     ip, [r0], #4
    smlabt  lr, r7, r2, r6
    add     r2, r2, r3
    cmp     ip, r5
    bls     .Lskip\@
    and     lr, r9, lr, lsr #12
    ldrb    lr, [r10, lr]
    ldr     lr, [r11, lr, lsl #2]
    SCAN_STORE lr
.Lskip\@:
    .endm

    @ r0 job base, r1..r2 halfword index range, r3 band row pointers.
    @ Stack words 0..3 hold the four arguments (r1 advances by two).
    @ Words 4..6 hold current job, absolute Y and exclusive row limit.
    @ Words 7..22 hold the flat span kernel's constants (L_* below).
    @ All registers are free in each pixel loop. SP is aligned at BL.
    .equ FRAME, 92
    .equ L_TL, 28
    .equ L_MT, 32
    .equ L_SH, 36
    .equ L_ID, 40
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
    .equ L_IDL, 84
    .equ L_TRK, 88
    .section .text.r3df_scan_band_arm,"ax",%progbits
    .global r3df_scan_band_arm
    .type r3df_scan_band_arm, %function
    .balign 32
r3df_scan_band_arm:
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
    tst     r9, #FLAG_TILE
    beq     .Lgjob
.Lrow:
    and     ip, r1, #(BAND_LINES-1)
    ldr     r2, [r3, ip, lsl #2]
    ldr     r3, [r3, #BAND_COLOUR]
    ldrh    r4, [r0, #JOB_TOP]
    add     r3, r3, ip, lsl #10
    ldr     r5, [r0, #JOB_CURVE]
    ldrh    r6, [r0, #JOB_BOT]
    sub     r7, r1, r4
    add     r5, r5, r7, lsl #3
    ldmia   r5, {r4, ip}           @ packed Z (bit 0=linear), vertical factor
    cmp     r7, #0
    cmpne   r1, r6
    and     r5, r9, #63
    orreq   r5, r5, #64
    mov     r7, r9
    sub     r8, r3, r2
    sub     r8, r8, #4
    ldr     r3, [r0, #JOB_DT]
    ldr     r1, [r0, #JOB_T0]
    ldr     r9, [r0, #JOB_MASK]
    mul     r3, ip, r3
    add     r1, r1, r3, asr #9
    ldr     r10, [r0, #JOB_TEX]
    ldr     r11, [r0, #JOB_LUT]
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
    tst     r4, #1                  @ linear, nonuniform
    bne     .Lback
    @ Share the horizontal factor and S setup with the mixed-alpha path.
    @ Bit 7 is free until the depth store (SCAN_CLEAR is never written here).
    tst     r7, #FLAG_TRANS
    orrne   r4, r4, #128
    orr     r4, r4, r5
    orr     r5, r4, #255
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
    tst     r4, #128
    bne     .Ltile_trans
    SCAN_X
    ldr     ip, [r0, #JOB_RCP]
    SCAN_WIDTH
    ldr     r3, [ip, r1, lsl #2]
    mov     r2, #0
    mov     r3, r3, lsr #8
    add     r3, r3, #1
    mov     ip, r4
    push    {ip}
    orr     r4, r4, #64
    SCAN_PIXEL
    pop     {r4}
    subs    r1, r1, #2
    blt     .Lend
    beq     .Llast
    tst     r1, #1
    beq     .Lloop
    SCAN_PIXEL
    subs    r1, r1, #1
    beq     .Llast
    @ Two interior pixels. Keep r0 at the pair until both depth
    @ tests are complete. Mixed pairs share the single-texel path.
.Lloop:
    ldmia   r0, {ip, lr}
    cmp     ip, r5
    bls     .Lleft_fail
    cmp     lr, r5
    bls     .Lmixed
    smlabt  ip, r7, r2, r6
    add     r2, r2, r3
    smlabt  lr, r7, r2, r6
    and     ip, r9, ip, lsr #12
    ldrb    ip, [r10, ip]
    and     lr, r9, lr, lsr #12
    ldrb    lr, [r10, lr]
    ldr     ip, [r11, ip, lsl #2]
    add     r2, r2, r3
    ldr     lr, [r11, lr, lsl #2]
    add     r0, r0, #4
    SCAN_STORE ip
    add     r0, r0, #4
    SCAN_STORE lr
.Lpair_next:
    subs    r1, r1, #2
    bne     .Lloop
    b       .Llast
.Lleft_fail:
    cmp     lr, r5
    bhi     .Lmixed
    add     r2, r2, r3, lsl #1
    add     r0, r0, #8
    subs    r1, r1, #2
    bne     .Lloop
    b       .Llast
.Lmixed:
    @ Exactly one texel visible. Select its factor and post-indexed
    @ depth address (HI = left), then advance past both pixels.
    cmp     ip, r5
    add     ip, r0, #8
    movhi   lr, r2
    addls   lr, r2, r3
    smlabt  lr, r7, lr, r6
    and     lr, r9, lr, lsr #12
    ldrb    lr, [r10, lr]
    subhi   r0, ip, #4
    movls   r0, ip
    ldr     lr, [r11, lr, lsl #2]
    add     r2, r2, r3, lsl #1
    SCAN_STORE lr
    mov     r0, ip
    b       .Lpair_next
.Llast:
    orr     r4, r4, #64
    SCAN_PIXEL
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
    tst     r7, #FLAG_TRANS
    orrne   r4, r4, #128
    orr     r4, r4, r5
    orr     r5, r4, #255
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
    ldrb    ip, [r10]
    tst     r7, #FLAG_TRANS
    ldr     r7, [r11, ip, lsl #2]
    bne     .Ltrans
    bic     r4, r4, #1
    orr     r4, r4, r5
    orr     r5, r4, #255
    SCAN_X
    cmp     r7, #0x40000
    bls     .Lend
    orr     r7, r7, #0x4000000
    SCAN_WIDTH
    orr     r6, r4, #64
    .macro UNIFORM_PIXEL depth
    ldr     ip, [r0], #4
    cmp     ip, r5
    strhi   r7, [r0, r8]
    strhi   \depth, [r0, #-4]
    .endm
    UNIFORM_PIXEL r6
    subs    r1, r1, #2
    blt     .Lend
    beq     .Luniform_last
    tst     r1, #1
    bne     .Luniform_odd
.Luniform_loop:
    UNIFORM_PIXEL r4
    sub     r1, r1, #1
.Luniform_odd:
    UNIFORM_PIXEL r4
    subs    r1, r1, #1
    bne     .Luniform_loop
.Luniform_last:
    UNIFORM_PIXEL r6
    b       .Lend
.Ltrans:
    @ Uniform translucent material. Alpha 63 also writes depth, edges
    @ and the invalid ID, so keep that exceptional case in scan_write.
    and     r9, r5, #63
    orr     r5, r4, #255
    mov     r6, r7, lsr #18
    and     r6, r6, #63
    cmp     r6, #63
    beq     .Lback
    SCAN_X
    cmp     r6, #0
    beq     .Lend
    mov     r4, r9
    ldr     ip, [sp, #12]
    ldr     lr, [sp, #20]
    ldr     ip, [ip, #BAND_TRANS]
    and     lr, lr, #(BAND_LINES-1)
    add     ip, ip, lr, lsl #8
    add     ip, ip, r1, lsr #16
    SCAN_WIDTH
    add     r2, r0, r8
    add     r2, r2, #4
    mov     r3, ip
    @ Preweight the source once. At .Lblend, r0/r2/r3 walk depth,
    @ colour and ID, r4=id, r5=threshold, r6=63-alpha, r7=source,
    @ r8=RB mask, r9/r10=source products for red+blue and green.
    mov     r8, #63
    orr     r8, r8, #0x3f000
    and     ip, r7, r8
    and     lr, r7, #0xfc0
    mul     r9, ip, r6
    mul     r10, lr, r6
    rsb     r6, r6, #63
.Lblend:
    ldr     ip, [r0], #4
    cmp     ip, r5
    bls     .Lstep
    ldrb    lr, [r3]
    cmp     lr, r4
    beq     .Lstep
    ldr     r11, [r2]
    strb    r4, [r3]
    and     lr, lr, ip                  @ untouched: ID 255 and SCAN_CLEAR
    tst     lr, #128
    ldrne   r11, .Lcc
    ldrne   r11, [r11]
    tst     r11, #0xfc0000
    moveq   ip, r7
    beq     .Lstore
    and     ip, r11, r8
    and     lr, r11, #0xfc0
    mla     ip, r6, ip, r9
    mla     lr, r6, lr, r10
    and     r11, r11, #0xfc0000
    cmp     r7, r11
    andhi   r11, r7, #0xfc0000
    @ Green's low six bits are zero. The fractional correction
    @ below bit 6 cannot carry into its result at bit 12.
    add     lr, lr, lr, lsr #6
    add     lr, lr, #64
    and     lr, lr, #0x3f000
    orr     lr, r11, lr, lsr #6
    and     r11, r8, ip, lsr #6
    add     ip, ip, r11
    add     ip, ip, #1
    add     ip, ip, #4096
    and     ip, r8, ip, lsr #6
    orr     ip, ip, lr
.Lstore:
    orr     ip, ip, #0x4000000
    str     ip, [r2]
.Lstep:
    add     r2, r2, #4
    add     r3, r3, #1
    subs    r1, r1, #1
    bne     .Lblend
    b       .Lend

.Ltile_trans:
    ldr     r3, .Lcuts
    ldr     r3, [r3]
    tst     r3, #2
    beq     .Lback
    @ Like r3df_scan_quad, horizontal edges mark the entire row.
    @ Leave clipped or crossed endpoints to C before advancing either edge.
    ldr     r3, [r0, #JOB_X]
    ldr     ip, [r0, #JOB_XR]
    mov     r3, r3, lsr #16
    cmp     ip, #0x1000000
    bhs     .Lback
    cmp     r3, ip, lsr #16
    bhi     .Lback
    bic     r4, r4, #128
    and     r3, r4, #63
    str     r3, [sp, #L_IDL]
    str     r9, [sp, #L_MS]
    ldr     ip, [sp, #12]
    ldr     lr, [sp, #20]
    ldr     ip, [ip, #BAND_TRANS]
    and     lr, lr, #(BAND_LINES-1)
    add     ip, ip, lr, lsl #8
    sub     ip, ip, r2, lsr #2
    sub     ip, ip, #1
    str     ip, [sp, #L_TRK]
    SCAN_X
    ldr     ip, [r0, #JOB_RCP]
    SCAN_WIDTH
    add     r9, r0, #4
    str     r9, [sp, #L_P0]
    ldr     r3, [ip, r1, lsl #2]
    mov     r2, #0
    mov     r3, r3, lsr #8
    add     r3, r3, #1
.Ltile_alpha:
    ldr     ip, [r0], #4
    smlabt  lr, r7, r2, r6
    add     r2, r2, r3
    cmp     ip, r5
    bls     .Ltile_step
    ldr     r9, [sp, #L_MS]
    and     lr, r9, lr, lsr #12
    ldrb    lr, [r10, lr]
    ldr     r9, [sp, #L_TRK]
    ldr     ip, [r11, lr, lsl #2]
    add     r9, r9, r0, lsr #2
    mov     lr, ip, lsr #18
    ands    lr, lr, #63
    beq     .Ltile_step
    cmp     lr, #63
    beq     .Ltile_solid
    bl      .Lmix
    b       .Ltile_step
.Ltile_solid:
    mvn     lr, #0
    strb    lr, [r9]
    ldr     lr, [sp, #L_P0]
    orr     ip, ip, #0x4000000
    str     ip, [r0, r8]
    cmp     r0, lr
    cmpne   r1, #1
    orreq   ip, r4, #64
    movne   ip, r4
    str     ip, [r0, #-4]
.Ltile_step:
    subs    r1, r1, #1
    bne     .Ltile_alpha
    b       .Lend

.Lcc:
    .word   r3df_scan_cc
.Lcuts:
    .word   r3df_scan_cuts
.Lrec:
    .word   r3d_recip_table
.Lback:
    add     ip, sp, #16
    ldmia   ip, {r0-r2}
    ldr     r3, [sp, #12]
    bl      r3df_scan_slow
    mov     r1, r0
    ldr     r0, [sp, #16]
    ldr     r2, [sp, #24]
    b       .Ladvance

    @ A general job, one row at a time: r0 job, r1 absolute Y, r3 band.
    @ Flat rows without flips run here, including wide W changes:
    @ opaque rows that r3df_scan_general hands to r3df_scan_level or
    @ r3df_scan_opaque, and translucent rows (level, Z slope, wide
    @ deltas or a perspective factor). r3df_scan_level's opaque loop is
    @ r3df_scan_opaque with dx = dz = 0. Gouraud, modulated, flipped,
    @ and linear-W rows go to the scalar code for that row
    @ alone. r10/r11 and the texture masks
    @ stay set across the job's rows (the C fallback preserves r10/r11).
.Lgjob:
    ldr     r6, [r0, #JOB_MASK]
    ldr     r10, [r0, #JOB_TEX]
    ldr     r11, [r0, #JOB_LUT]
    and     ip, r9, #63
    str     ip, [sp, #L_IDL]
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
    ldr     r1, [r3, #BAND_COLOUR]
    ldr     r3, [r3, #BAND_TRANS]
    add     r1, r1, ip, lsl #10         @ colour row
    add     r3, r3, ip, lsl #8          @ ID row
    mul     r7, r5, r7                  @ den = w1 * width
    mov     r6, r6, lsl #8              @ dn = w0 << 8
    ldr     ip, [r0, r5, lsl #2]        @ rcp32[width]
    str     r7, [sp, #L_DEN]
    str     r6, [sp, #L_DN]
    sub     r8, r1, r2
    mov     ip, ip, lsr #8
    add     ip, ip, #1
    tst     r9, #16384
    movne   ip, #0
    str     ip, [sp, #L_INC]
    sub     r8, r8, #4                  @ colour - depth for post-indexed depth
    ldrh    r0, [r4, #SPAN_X]
    ldrh    r6, [r4, #SPAN_E0]
    ldrh    r7, [r4, #SPAN_E1]
    rsb     r1, r0, #256
    cmp     r5, r1
    movlt   r1, r5                      @ cap
    add     r3, r3, r0                  @ ID at x
    add     r0, r2, r0, lsl #2          @ depth at x
    sub     r3, r3, r0, lsr #2
    sub     r3, r3, #1
    str     r3, [sp, #L_TRK]            @ ID byte = L_TRK + (post-index >> 2)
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
    ldr     ip, [sp, #L_IDL]
    orr     lr, r2, #255                @ threshold
    bic     r2, r2, #255
    orr     ip, ip, r2
    str     ip, [sp, #L_ID]
    mov     r2, lr
    mov     r4, #0
    tst     r9, #FLAG_TRANS
    bne     .Ltrn
.Llvl:
    ldr     ip, [r0], #4
    cmp     ip, r2
    bls     .Llvl_skip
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
    ldr     lr, [r11, lr, lsl #2]
    sub     r9, r0, r9
    ldr     ip, [sp, #L_SPAN]
    cmp     lr, #0x40000
    blo     .Llvl_skip
    cmp     r9, ip
    ldr     ip, [sp, #L_ID]
    orr     lr, lr, #0x4000000
    orrhs   ip, ip, #64
    str     lr, [r0, r8]
    str     ip, [r0, #-4]
.Llvl_skip:
    add     r4, r4, r5
    subs    r1, r1, #1
    bne     .Llvl
    b       .Lgnext

    @ Translucent level rows (r3df_scan_level's second loop without
    @ flips): r0 depth, r1 count, r2 threshold, r3 S mask, r4 factor,
    @ r5 step, r6 S0 << 8, r7 dt:ds, r8 colour offset, r10 texture,
    @ r11 LUT. L_ID holds (d << 8) | id, L_IDL the bare ID and L_TRK
    @ the ID byte address minus (depth address >> 2) after the load.
.Ltrn:
    ldr     ip, [r0], #4
    cmp     ip, r2
    bls     .Ltrn_skip
    ldr     ip, [sp, #L_TL]
    smlabt  lr, r7, r4, r6
    ldr     r9, [sp, #L_MT]
    smlatt  ip, r7, r4, ip
    and     lr, r3, lr, asr #12
    and     ip, r9, ip, asr #12
    ldr     r9, [sp, #L_SH]
    add     lr, lr, ip, lsl r9
    ldrb    lr, [r10, lr]
    ldr     r9, [sp, #L_TRK]
    ldr     lr, [r11, lr, lsl #2]
    add     r9, r9, r0, lsr #2          @ the ID byte
    mov     ip, lr, lsr #18
    ands    ip, ip, #63                 @ source alpha
    beq     .Ltrn_skip
    cmp     ip, #63
    beq     .Ltrn_solid
    mov     ip, lr
    bl      .Lmix
    b       .Ltrn_skip
.Ltrn_solid:
    mvn     ip, #0
    strb    ip, [r9]
    ldr     r9, [sp, #L_P0]
    orr     lr, lr, #0x4000000
    str     lr, [r0, r8]
    ldr     ip, [sp, #L_SPAN]
    sub     r9, r0, r9
    cmp     r9, ip
    ldr     ip, [sp, #L_ID]
    orrhs   ip, ip, #64
    str     ip, [r0, #-4]
.Ltrn_skip:
    add     r4, r4, r5
    subs    r1, r1, #1
    bne     .Ltrn
    b       .Lgnext

    @ One translucent texel of alpha 1..62 over the pixel (scan_write's
    @ blend): ip the texel, r9 the ID byte, r0 the depth word's address
    @ after the post-index, r8 colour - depth - 4. The ID byte gates it;
    @ an untouched destination reads the clear colour. Clobbers r9, ip.
.Lmix:
    push    {r1, r3, r4, r5, lr}
    mov     lr, ip
    mov     ip, ip, lsr #18
    and     ip, ip, #63                 @ source alpha
    ldr     r1, [sp, #20+L_IDL]
    ldrb    r3, [r9]
    cmp     r3, r1
    beq     .Lmix_pop
    strb    r1, [r9]
    ldr     r1, [r0, #-4]
    and     r1, r1, r3                  @ untouched: ID 255 and SCAN_CLEAR
    tst     r1, #128
    ldreq   r3, [r0, r8]                @ destination colour
    ldrne   r3, .Lcc
    ldrne   r3, [r3]
    tst     r3, #0xFC0000
    orreq   lr, lr, #0x4000000
    beq     .Lmix_store
    mov     r5, #63
    orr     r5, r5, #0x3F000            @ red and blue lanes
    rsb     r4, ip, #63
    and     r1, r3, r5
    mul     r1, r4, r1
    and     r9, lr, r5
    mla     r1, r9, ip, r1              @ p
    and     r9, r3, #0xFC0
    mul     r9, r4, r9
    and     r4, lr, #0xFC0
    mla     r9, r4, ip, r9              @ q, a multiple of 64
    and     r4, r5, r1, lsr #6
    add     r1, r1, r4
    add     r1, r1, #1
    add     r1, r1, #4096
    and     r1, r5, r1, lsr #6
    add     r9, r9, r9, lsr #6
    add     r9, r9, #64
    and     r9, r9, #0x3F000
    orr     r1, r1, r9, lsr #6
    and     r3, r3, #0xFC0000
    and     lr, lr, #0xFC0000
    cmp     r3, lr
    movlo   r3, lr
    orr     r1, r1, r3
    orr     lr, r1, #0x4000000
.Lmix_store:
    str     lr, [r0, r8]
.Lmix_pop:
    pop     {r1, r3, r4, r5, pc}

    @ The perspective factor of pixel i (r4) into r7: the equal-W factor
    @ corrected to floor(i*dn / (den + dx*i)) (r3df_scan_opaque's loops).
    @ L_INC is zero only for wide changes (bit 14 in the local flags).
    @ Clobbers r5, r6, r9, ip, lr.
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
    tst     r9, #FLAG_TRANS
    beq     .Lpsp
    @ Translucent rows with a perspective factor, a Z slope or wide
    @ deltas (r3df_scan_general / r3df_scan_level through scan_write).
.Ltps:
    ldr     ip, [r0], #4
    orr     lr, r2, #255
    cmp     lr, ip
    bhs     .Ltps_skip
    SCAN_Q  tps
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
    ldr     r9, [sp, #L_TRK]
    ldr     lr, [r11, r5, lsl #2]
    add     r9, r9, r0, lsr #2          @ the ID byte
    mov     ip, lr, lsr #18
    ands    ip, ip, #63                 @ source alpha
    beq     .Ltps_skip
    cmp     ip, #63
    beq     .Ltps_solid
    mov     ip, lr
    bl      .Lmix
    b       .Ltps_skip
.Ltps_solid:
    mvn     ip, #0
    strb    ip, [r9]
    ldr     r6, [sp, #L_P0]
    ldr     r7, [sp, #L_SPAN]
    ldr     r9, [sp, #L_IDL]
    orr     lr, lr, #0x4000000
    str     lr, [r0, r8]
    sub     r6, r0, r6
    bic     lr, r2, #255
    orr     lr, lr, r9
    cmp     r6, r7
    orrhs   lr, lr, #64
    str     lr, [r0, #-4]
.Ltps_skip:
    add     r2, r2, r3
    add     r4, r4, #1
    subs    r1, r1, #1
    bne     .Ltps
    b       .Lgnext

.Lpsp:
    ldr     ip, [r0], #4
    orr     lr, r2, #255
    cmp     lr, ip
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
    ldr     r5, [r11, r5, lsl #2]
    ldr     r7, [sp, #L_SPAN]
    cmp     r5, #0x40000
    blo     .Lpsp_skip
    ldr     r9, [sp, #L_IDL]
    sub     r6, r0, r6
    bic     lr, r2, #255
    orr     lr, lr, r9
    cmp     r6, r7
    orr     r5, r5, #0x4000000
    orrhs   lr, lr, #64
    str     r5, [r0, r8]
    str     lr, [r0, #-4]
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
    orr     lr, r5, #255
    cmp     r6, lr
    bls     .Lgnext
    ldrsh   r6, [r4, #SPAN_S0]
    ldrsh   r7, [r4, #SPAN_T0]
    ldr     lr, [sp, #L_MS]
    ldr     r1, [sp, #L_MT]
    and     r6, lr, r6, lsr #4
    and     r7, r1, r7, lsr #4
    ldr     lr, [sp, #L_SH]
    add     r6, r6, r7, lsl lr
    ldrb    r6, [r10, r6]
    and     r9, r9, #63
    ldr     r7, [r11, r6, lsl #2]
    orr     r9, r9, #64
    cmp     r7, #0x40000
    blo     .Lgnext
    ldr     r3, [r3, #BAND_COLOUR]
    orr     r5, r5, r9
    orr     r7, r7, #0x4000000
    add     r3, r3, ip, lsl #10
    str     r5, [r2, r0, lsl #2]
    str     r7, [r3, r0, lsl #2]
    b       .Lgnext
.Lgc:
    ldr     r0, [sp, #16]
    ldr     r1, [sp, #20]
    ldr     r3, [sp, #12]
    add     r2, r1, #1
    bl      r3df_scan_slow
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
    .size r3df_scan_band_arm, . - r3df_scan_band_arm

    @ Finish only the edge candidate groups from the depth reduction.
    @ r0..r3: z, up, down, co. Stack: marks, candidates, clear, edge6.
    @ Mark if the neighbour differs in ID and is strictly farther.
    .macro MARK_OUTSIDE pixel, neighbour, label
    eor     ip, \pixel, \neighbour
    tst     ip, #63
    cmpne   \neighbour, lr
    bhi     \label
    .endm
    .section .text.r3df_scan_finish_arm,"ax",%progbits
    .global r3df_scan_finish_arm
    .type r3df_scan_finish_arm, %function
    .balign 32
r3df_scan_finish_arm:
    push    {r4-r11, lr}
    ldr     r4, [sp, #40]               @ candidates
    ldr     r11, [sp, #48]              @ edge6
    cmp     r4, #0
    beq     .Lfin_cov
    sub     r1, r1, r0                  @ up - z
    sub     r2, r2, r0                  @ down - z
    sub     r3, r3, r0                  @ co - z
.Lfin_group:
    clz     r5, r4
    rsb     r5, r5, #31                 @ j = 31 - clz(candidates)
    mov     ip, #1
    bic     r4, r4, ip, lsl r5          @ candidates ^= 1u << j
    add     r5, r0, r5, lsl #5          @ &z[j*8]
    add     r6, r5, #32                 @ &z[j*8 + 8]
.Lfin_px2:
    ldmia   r5!, {r7, r8}               @ r7 = z[2k], r8 = z[2k+1]
    orr     ip, r7, r8
    tst     ip, #64
    bne     .Lfin_chk2
.Lfin_next2:
    cmp     r5, r6
    bne     .Lfin_px2
    cmp     r4, #0
    bne     .Lfin_group
    add     r3, r3, r0                  @ restore co for .Lfin_cov
    b       .Lfin_cov
.Lfin_chk2:
    tst     r7, #64
    beq     .Lfin_chk1
    sub     r10, r5, #8                 @ pz = &z[2k]
    orr     lr, r7, #255
    @ zr = r8 (x is even <= 254)
    MARK_OUTSIDE r7, r8, .Lfin_mark0
    @ zl: pz > z ? pz[-1] : clear
    cmp     r10, r0
    ldreq   r9, [sp, #44]
    ldrne   r9, [r10, #-4]
    MARK_OUTSIDE r7, r9, .Lfin_mark0
    @ up[2k]
    ldr     r9, [r10, r1]
    MARK_OUTSIDE r7, r9, .Lfin_mark0
    @ down[2k]
    ldr     r9, [r10, r2]
    eor     ip, r7, r9
    tst     ip, #63
    cmpne   r9, lr
    bls     .Lfin_chk1
.Lfin_mark0:
    and     r9, r7, #0x38
    ldr     r9, [r11, r9, lsr #1]
    str     r9, [r10, r3]
.Lfin_chk1:
    tst     r8, #64
    beq     .Lfin_next2
    sub     r10, r5, #4                 @ pz = &z[2k+1]
    orr     lr, r8, #255
    @ zl = r7 (x is odd >= 1)
    MARK_OUTSIDE r8, r7, .Lfin_mark1
    @ zr: r5 < z + 1024 ? *r5 : clear
    sub     ip, r5, r0
    cmp     ip, #1024
    ldreq   r9, [sp, #44]
    ldrne   r9, [r5]
    MARK_OUTSIDE r8, r9, .Lfin_mark1
    @ up[2k+1]
    ldr     r9, [r10, r1]
    MARK_OUTSIDE r8, r9, .Lfin_mark1
    @ down[2k+1]
    ldr     r9, [r10, r2]
    eor     ip, r8, r9
    tst     ip, #63
    cmpne   r9, lr
    bls     .Lfin_next2
.Lfin_mark1:
    and     r9, r8, #0x38
    ldr     r9, [r11, r9, lsr #1]
    str     r9, [r10, r3]
    b       .Lfin_next2
.Lfin_cov:
    ldr     r4, [sp, #36]               @ marks
    tst     r4, #128
    moveq   r0, #3
    popeq   {r4-r11, pc}
    mov     r4, #0xFC0000
    mov     r5, #64
.Lfin_cov_loop:
    ldmia   r3!, {r6, r7, r8, r9}
    ands    r6, r6, #0xFC0000
    andsne  r7, r7, #0xFC0000
    andsne  r8, r8, #0xFC0000
    andsne  r9, r9, #0xFC0000
    moveq   r0, #1
    popeq   {r4-r11, pc}
    and     r4, r4, r6
    and     r4, r4, r7
    and     r4, r4, r8
    and     r4, r4, r9
    subs    r5, r5, #1
    bne     .Lfin_cov_loop
    cmp     r4, #0xFC0000
    moveq   r0, #3
    movne   r0, #2
    pop     {r4-r11, pc}
    .size r3df_scan_finish_arm, . - r3df_scan_finish_arm

    .section .text.r3df_scan_reduce_arm,"ax",%progbits
    .global r3df_scan_reduce_arm
    .type r3df_scan_reduce_arm, %function
    .balign 32
r3df_scan_reduce_arm:
    push    {r1, r2, r4-r8, r10, r11, lr}
    mov     r10, #0
    mov     r11, #0
    mov     ip, #1
    mov     lr, #0
    @ Reduce two adjacent groups of eight per iteration. Keep one
    @ bit per group for nonzero IDs (r11) and potential edges (lr).
    .macro REDUCE_EIGHT shift
    ldmia   r0!, {r1-r8}
    orr     r1, r1, r2
    orr     r3, r3, r4
    orr     r5, r5, r6
    orr     r7, r7, r8
    orr     r1, r1, r3
    orr     r5, r5, r7
    orr     r1, r1, r5
    orr     r10, r10, r1
    tst     r1, #63
    orrne   r11, r11, ip, lsl #\shift
    tst     r1, #64
    orrne   lr, lr, ip, lsl #\shift
    .endm
.Lred:
    REDUCE_EIGHT 0
    REDUCE_EIGHT 1
    movs    ip, ip, lsl #2
    bne     .Lred
    pop     {r1, r2}
    mov     r0, r10
    str     r11, [r1]
    str     lr, [r2]
    pop     {r4-r8, r10, r11, pc}
    .size r3df_scan_reduce_arm, . - r3df_scan_reduce_arm
