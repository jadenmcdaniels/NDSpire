    .syntax unified
    .arm
    .section .text.r3df_pal_pack_arm,"ax",%progbits
    .global r3df_pal_pack_arm
    .type r3df_pal_pack_arm, %function
    .balign 32
r3df_pal_pack_arm:
    @ r0 depth, r1 packed colour output, r2/r3 nonzero-ID/edge masks.
    @ Returns whether a pixel is untouched, including a translucent one over
    @ clear. The masks' bits are rotated in through the carry, the edge mask
    @ behind a marker that falls out after its 32 groups. An untouched depth
    @ is all ones, so only a group with bit 31 in the OR of its words, made
    @ for the masks anyway, is looked at pixel by pixel (EXP-0118).
    push    {r2-r11,lr}
    mov     r2, #0
    push    {r2}
    mov     r3, #0x80000000
    mov     ip, #1024
    sub     ip, ip, #1
.Lpack:
    ldmia   r0!, {r4-r11}
    .macro PACK a,b
    and     lr, ip, \a
    orr     \a, \a, \b
    and     \b, ip, \b
    orr     \b, lr, \b, lsl #16
    .endm
    PACK r4,r5
    PACK r6,r7
    PACK r8,r9
    PACK r10,r11
    orr     r4, r4, r6
    orr     r8, r8, r10
    orr     r4, r4, r8
    stmia   r1!, {r5,r7,r9,r11}
    movs    r5, r4, lsl #23             @ C: 512
    mov     r2, r2, rrx
    cmp     r4, #0
    bmi     .Lpack_far
.Lpack_near:
    movs    r5, r4, lsl #22             @ C: 1024
    movs    r3, r3, rrx
    bcc     .Lpack
    pop     {r0,r4,r5}
    str     r2, [r4]
    str     r3, [r5]
    pop     {r4-r11,pc}
.Lpack_far:
    ldmdb   r0, {r5-r11,lr}
    cmn     r5, #2048
    cmnlo   r6, #2048
    cmnlo   r7, #2048
    cmnlo   r8, #2048
    cmnlo   r9, #2048
    cmnlo   r10, #2048
    cmnlo   r11, #2048
    cmnlo   lr, #2048
    movhs   r5, #1
    strhs   r5, [sp]
    b       .Lpack_near
    .size r3df_pal_pack_arm, . - r3df_pal_pack_arm

    @ The finish reads IDs from the original depth words. Only the output
    @ halfwords change, so neighbouring rows still see the old opaque ID.
    .section .text.r3df_pal_edge_arm,"ax",%progbits
    .global r3df_pal_edge_arm
    .type r3df_pal_edge_arm, %function
    .balign 32
r3df_pal_edge_arm:
    push    {r4-r11,lr}
    ldr     r4, [sp, #36]             @ candidate groups, nonzero
    ldr     r11, [sp, #44]            @ token to opaque ID
    mov     r10, #1024
    sub     r10, r10, #1
    sub     r1, r1, r0
    sub     r2, r2, r0
.Lgroup:
    clz     r5, r4
    rsb     r5, r5, #31
    mov     ip, #1
    bic     r4, r4, ip, lsl r5
    add     r5, r0, r5, lsl #5
    add     r6, r5, #32
    .macro TEST_NEIGHBOUR n,mark
    cmp     lr, \n, lsr #11
    bhs     .Lskip\@
    and     ip, \n, r10
    ldrb    ip, [r11, ip]
    cmp     ip, r9
    bne     \mark
.Lskip\@:
    .endm
.Lpair:
    ldmia   r5, {r7,r8}
    orr     ip, r7, r8
    tst     ip, #1024
    beq     .Lnext
    tst     r7, #1024
    beq     .Lsecond
    and     r9, r7, r10
    mov     lr, r7, lsr #11
    ldrb    r9, [r11, r9]
    TEST_NEIGHBOUR r8,.Lmark0
    cmp     r5, r0
    ldreq   ip, [sp, #40]             @ clear word
    ldrne   ip, [r5, #-4]
    TEST_NEIGHBOUR ip,.Lmark0
    ldr     ip, [r5, r1]
    TEST_NEIGHBOUR ip,.Lmark0
    ldr     ip, [r5, r2]
    TEST_NEIGHBOUR ip,.Lmark0
    b       .Lsecond
.Lmark0:
    sub     ip, r5, r0
    mov     r9, r9, lsr #3
    mov     ip, ip, lsr #1
    strh    r9, [r3, ip]
.Lsecond:
    tst     r8, #1024
    beq     .Lnext
    and     r9, r8, r10
    mov     lr, r8, lsr #11
    ldrb    r9, [r11, r9]
    TEST_NEIGHBOUR r7,.Lmark1
    sub     ip, r5, r0
    cmp     ip, #1016
    ldreq   ip, [sp, #40]
    ldrne   ip, [r5, #8]
    TEST_NEIGHBOUR ip,.Lmark1
    add     r7, r5, #4
    ldr     ip, [r7, r1]
    TEST_NEIGHBOUR ip,.Lmark1
    ldr     ip, [r7, r2]
    TEST_NEIGHBOUR ip,.Lmark1
    b       .Lnext
.Lmark1:
    sub     ip, r5, r0
    mov     r9, r9, lsr #3
    add     ip, r3, ip, lsr #1
    strh    r9, [ip, #2]
.Lnext:
    add     r5, r5, #8
    cmp     r5, r6
    bne     .Lpair
    cmp     r4, #0
    bne     .Lgroup
    pop     {r4-r11,pc}
    .size r3df_pal_edge_arm, . - r3df_pal_edge_arm

    @ W1.3 (EXP-0113, r3df_lcd.h): the same, each edge pixel also into the output. Three more arguments.
    .macro LCD_MARK
    @ The edge colour of the pixel into the output too: ip twice its column, r9 its token.
    ldr     lr, [sp, #56]             @ token to RGB565
    add     lr, lr, r9, lsl #1
    ldrh    r9, [lr]                  @ RGB565 (issued early to hide LDRH latency)
    ldr     lr, [sp, #52]             @ halfwords from a pixel to the next (1 on turn=0 -> 1 cyc mul)
    mul     lr, ip, lr
    ldr     ip, [sp, #48]             @ this row's first pixel
    strh    r9, [ip, lr]
    .endm
    .section .text.r3df_pal_edge_lcd_arm,"ax",%progbits
    .global r3df_pal_edge_lcd_arm
    .type r3df_pal_edge_lcd_arm, %function
    .balign 32
r3df_pal_edge_lcd_arm:
    push    {r4-r11,lr}
    ldr     r4, [sp, #36]             @ candidate groups, nonzero
    ldr     r11, [sp, #44]            @ token to opaque ID
    mov     r10, #1024
    sub     r10, r10, #1
    sub     r1, r1, r0
    sub     r2, r2, r0
.Lxgroup:
    clz     r5, r4
    rsb     r5, r5, #31
    mov     ip, #1
    bic     r4, r4, ip, lsl r5
    add     r5, r0, r5, lsl #5
    add     r6, r5, #32
.Lxpair:
    ldmia   r5, {r7,r8}
    orr     ip, r7, r8
    tst     ip, #1024
    beq     .Lxnext
    tst     r7, #1024
    beq     .Lxsecond
    and     r9, r7, r10
    mov     lr, r7, lsr #11
    ldrb    r9, [r11, r9]
    TEST_NEIGHBOUR r8,.Lxmark0
    cmp     r5, r0
    ldreq   ip, [sp, #40]             @ clear word
    ldrne   ip, [r5, #-4]
    TEST_NEIGHBOUR ip,.Lxmark0
    ldr     ip, [r5, r1]
    TEST_NEIGHBOUR ip,.Lxmark0
    ldr     ip, [r5, r2]
    TEST_NEIGHBOUR ip,.Lxmark0
    b       .Lxsecond
.Lxmark0:
    sub     ip, r5, r0
    mov     r9, r9, lsr #3
    mov     ip, ip, lsr #1
    strh    r9, [r3, ip]
    LCD_MARK
.Lxsecond:
    tst     r8, #1024
    beq     .Lxnext
    and     r9, r8, r10
    mov     lr, r8, lsr #11
    ldrb    r9, [r11, r9]
    TEST_NEIGHBOUR r7,.Lxmark1
    sub     ip, r5, r0
    cmp     ip, #1016
    ldreq   ip, [sp, #40]
    ldrne   ip, [r5, #8]
    TEST_NEIGHBOUR ip,.Lxmark1
    add     r7, r5, #4
    ldr     ip, [r7, r1]
    TEST_NEIGHBOUR ip,.Lxmark1
    ldr     ip, [r7, r2]
    TEST_NEIGHBOUR ip,.Lxmark1
    b       .Lxnext
.Lxmark1:
    sub     ip, r5, r0
    mov     r9, r9, lsr #3
    mov     ip, ip, lsr #1
    add     ip, ip, #2
    strh    r9, [r3, ip]
    LCD_MARK
.Lxnext:
    add     r5, r5, #8
    cmp     r5, r6
    bne     .Lxpair
    cmp     r4, #0
    bne     .Lxgroup
    pop     {r4-r11,pc}
    .size r3df_pal_edge_lcd_arm, . - r3df_pal_edge_lcd_arm

    @ Fused token pack + flat RGB565 emit (turn=0): reads each SRAM depth row once instead of twice.
    @ unsigned r3df_pal_pack_lcd_flat_arm(const uint32_t *z, uint32_t *out, uint32_t *nz, uint32_t *ed,
    @                                     uint32_t *lcd, const uint16_t *lut)
    .section .text.r3df_pal_pack_lcd_flat_arm,"ax",%progbits
    .global r3df_pal_pack_lcd_flat_arm
    .type r3df_pal_pack_lcd_flat_arm, %function
    .balign 32
r3df_pal_pack_lcd_flat_arm:
    push    {r2-r11, lr}
    mov     r2, #0
    push    {r2}                      @ [sp]=any, [sp+4]=nz_ptr, [sp+8]=ed_ptr, [sp+48]=lcd, [sp+52]=lut
    ldr     r2, [sp, #48]             @ lcd
    ldr     r3, [sp, #52]             @ lut (2 KB SRAM)
    mov     r8, #0                    @ nz_mask
    mov     r9, #0x80000000           @ ed_mask + 32-group sentinel
    mov     r11, #0x800
    sub     r11, r11, #2              @ 0x7FE (10-bit mask << 1)
.Lplf:
    ldmia   r0!, {r4-r7}
    orr     r10, r4, r5
    orr     r10, r10, r6
    orr     r10, r10, r7
    and     r4, r11, r4, lsl #1
    and     r5, r11, r5, lsl #1
    and     r6, r11, r6, lsl #1
    and     r7, r11, r7, lsl #1
    mov     ip, r4, lsr #1
    mov     lr, r6, lsr #1
    orr     ip, ip, r5, lsl #15
    orr     lr, lr, r7, lsl #15
    ldrh    r4, [r3, r4]
    ldrh    r5, [r3, r5]
    ldrh    r6, [r3, r6]
    ldrh    r7, [r3, r7]
    stmia   r1!, {ip, lr}
    orr     r4, r4, r5, lsl #16
    orr     r6, r6, r7, lsl #16
    stmia   r2!, {r4, r6}
    ldmia   r0!, {r4-r7}
    orr     r10, r10, r4
    orr     r10, r10, r5
    orr     r10, r10, r6
    orr     r10, r10, r7
    and     r4, r11, r4, lsl #1
    and     r5, r11, r5, lsl #1
    and     r6, r11, r6, lsl #1
    and     r7, r11, r7, lsl #1
    mov     ip, r4, lsr #1
    mov     lr, r6, lsr #1
    orr     ip, ip, r5, lsl #15
    orr     lr, lr, r7, lsl #15
    ldrh    r4, [r3, r4]
    ldrh    r5, [r3, r5]
    ldrh    r6, [r3, r6]
    ldrh    r7, [r3, r7]
    stmia   r1!, {ip, lr}
    movs    ip, r10, lsl #23          @ C: bit 9 (nz)
    mov     r8, r8, rrx
    orr     r4, r4, r5, lsl #16
    orr     r6, r6, r7, lsl #16
    stmia   r2!, {r4, r6}
    cmp     r10, #0
    bmi     .Lplf_far
.Lplf_near:
    movs    ip, r10, lsl #22          @ C: bit 10 (ed)
    movs    r9, r9, rrx
    bcc     .Lplf
    pop     {r0, r4, r5}
    str     r8, [r4]
    str     r9, [r5]
    pop     {r4-r11, pc}
.Lplf_far:
    sub     ip, r0, #32
    ldmia   ip!, {r4-r7}
    cmn     r4, #2048
    cmnlo   r5, #2048
    cmnlo   r6, #2048
    cmnlo   r7, #2048
    ldmialo ip, {r4-r7}
    cmnlo   r4, #2048
    cmnlo   r5, #2048
    cmnlo   r6, #2048
    cmnlo   r7, #2048
    movhs   r4, #1
    strhs   r4, [sp]
    b       .Lplf_near
    .size r3df_pal_pack_lcd_flat_arm, . - r3df_pal_pack_lcd_flat_arm

    @ Fused token pack + transposed RGB565 emit for turn=1 (real CX II orientation):
    @ reads all four SRAM depth rows once instead of twice (replaces 4x r3df_pal_pack_arm + r3df_lcd_rows_arm).
    @ unsigned r3df_pal_pack_lcd_turn_arm(const uint32_t *z0, uint32_t *out0, uint32_t *nz, uint32_t *ed,
    @                                     uint32_t *lcd, int pitch, const uint16_t *lut)
    @ Returns 4-bit mask: bit r set iff row r has any untouched depth (>= 0xFFFFF800).
    .section .palextz,"ax",%progbits
    .global r3df_pal_pack_lcd_turn_arm
    .type r3df_pal_pack_lcd_turn_arm, %function
    .balign 32
r3df_pal_pack_lcd_turn_arm:
    push    {r4-r11, lr}
    sub     sp, sp, #60               @ 60 + 36 = 96 (8-byte aligned)
    @ Stack frame:
    @   0..15:  nz[0..3]
    @   16, 20: col0/col1 LCD word 0 ({y+3, y+2})
    @   24:     bit (1 << group, 1..0x80000000)
    @   28:     pitch (bytes between LCD columns)
    @   32:     anyMask (bits 0..3)
    @   36..51: ed[0..3]
    @   52, 56: nz_ptr, ed_ptr
    @   96..104: incoming args lcd, pitch, lut
    ldr     r4, [sp, #96]             @ lcd
    ldr     r5, [sp, #100]            @ pitch
    ldr     r6, [sp, #104]            @ lut
    str     r5, [sp, #28]
    str     r2, [sp, #52]
    str     r3, [sp, #56]
    mov     r2, r4                    @ r2 = lcd
    mov     r3, r6                    @ r3 = lut
    mov     r4, #0
    mov     r5, #0
    mov     r6, #0
    mov     r7, #0
    stmia   sp, {r4-r7}               @ nz[0..3] = 0
    mov     ip, #1
    str     ip, [sp, #24]             @ bit = 1 << 0
    str     r4, [sp, #32]             @ anyMask = 0
    add     ip, sp, #36
    stmia   ip, {r4-r7}               @ ed[0..3] = 0
    mov     ip, #0x800
    sub     ip, ip, #2                @ 0x7FE (10-bit mask << 1; preserved across whole loop)

    .macro PLT_PAIR first
    @ Row 3 (+3072, out +1536)
    ldr     r4, [r0, #3072]
    ldr     r5, [r0, #3076]
    .if \first
    orr     r11, r4, r5
    .else
    orr     r11, r11, r4
    orr     r11, r11, r5
    .endif
    and     r4, ip, r4, lsl #1
    and     r5, ip, r5, lsl #1
    mov     lr, r4, lsr #1
    orr     lr, lr, r5, lsl #15
    ldrh    r4, [r3, r4]
    ldrh    r5, [r3, r5]
    str     lr, [r1, #1536]
    @ Row 2 (+2048, out +1024)
    ldr     r6, [r0, #2048]
    ldr     r7, [r0, #2052]
    .if \first
    orr     r10, r6, r7
    .else
    orr     r10, r10, r6
    orr     r10, r10, r7
    .endif
    and     r6, ip, r6, lsl #1
    and     r7, ip, r7, lsl #1
    mov     lr, r6, lsr #1
    orr     lr, lr, r7, lsl #15
    ldrh    r6, [r3, r6]
    ldrh    r7, [r3, r7]
    str     lr, [r1, #1024]           @ hides ldrh r6 latency
    ldr     lr, [r0, #1024]           @ preload row 1 col 0 (hides ldrh r6/r7 latency)
    orr     r4, r4, r6, lsl #16
    orr     r5, r5, r7, lsl #16
    str     r4, [sp, #16]
    str     r5, [sp, #20]
    @ Row 1 (+1024, out +512): lr already holds row 1 col 0
    ldr     r5, [r0, #1028]
    .if \first
    orr     r9, lr, r5
    .else
    orr     r9, r9, lr
    orr     r9, r9, r5
    .endif
    and     r4, ip, lr, lsl #1
    and     r5, ip, r5, lsl #1
    mov     lr, r4, lsr #1
    orr     lr, lr, r5, lsl #15
    ldrh    r4, [r3, r4]
    ldrh    r5, [r3, r5]
    str     lr, [r1, #512]
    @ Row 0 (+0, out +0) -> emit both LCD columns with 0 load-use stalls
    ldmia   r0!, {r6, r7}
    .if \first
    orr     r8, r6, r7
    .else
    orr     r8, r8, r6
    orr     r8, r8, r7
    .endif
    and     r6, ip, r6, lsl #1
    and     r7, ip, r7, lsl #1
    mov     lr, r6, lsr #1
    orr     lr, lr, r7, lsl #15
    ldrh    r6, [r3, r6]
    ldrh    r7, [r3, r7]
    str     lr, [r1], #4              @ hides ldrh r6 latency
    ldr     lr, [sp, #28]             @ pitch (hides ldrh r6/r7 latency)
    orr     r6, r4, r6, lsl #16
    ldr     r4, [sp, #16]             @ col0 w0
    orr     r7, r5, r7, lsl #16
    ldr     r5, [sp, #20]             @ col1 w0 (hides ldr r4 latency)
    stmia   r2, {r4, r6}
    add     r2, r2, lr
    stmia   r2, {r5, r7}
    add     r2, r2, lr
    .endm

.Lplt_group:
    PLT_PAIR 1
    PLT_PAIR 0
    PLT_PAIR 0
    PLT_PAIR 0
    @ Group end: check far (bit 31), edge (bit 10), nz (bit 9)
    orr     lr, r8, r9
    orr     r4, r10, r11
    orrs    lr, lr, r4
    bmi     .Lplt_far
.Lplt_after_far:
    tst     lr, #1024
    bne     .Lplt_ed
.Lplt_after_ed:
    tst     lr, #512
    ldr     lr, [sp, #24]             @ bit = 1 << g
    beq     .Lplt_adv
    ldmia   sp, {r4-r7}
    tst     r8, #512
    orrne   r4, r4, lr
    tst     r9, #512
    orrne   r5, r5, lr
    tst     r10, #512
    orrne   r6, r6, lr
    tst     r11, #512
    orrne   r7, r7, lr
    stmia   sp, {r4-r7}
.Lplt_adv:
    movs    lr, lr, lsl #1
    strne   lr, [sp, #24]
    bne     .Lplt_group
    ldr     r2, [sp, #52]             @ nz_ptr
    ldr     r3, [sp, #56]             @ ed_ptr
    ldmia   sp, {r4-r7}
    stmia   r2, {r4-r7}
    add     r2, sp, #36
    ldmia   r2, {r4-r7}
    stmia   r3, {r4-r7}
    ldr     r0, [sp, #32]             @ anyMask
    add     sp, sp, #60
    pop     {r4-r11, pc}

.Lplt_ed:
    add     r4, sp, #36
    ldr     r5, [sp, #24]             @ bit
    ldmia   r4, {r6, r7}
    tst     r8, #1024
    orrne   r6, r6, r5
    tst     r9, #1024
    orrne   r7, r7, r5
    stmia   r4!, {r6, r7}
    ldmia   r4, {r6, r7}
    tst     r10, #1024
    orrne   r6, r6, r5
    tst     r11, #1024
    orrne   r7, r7, r5
    stmia   r4, {r6, r7}
    b       .Lplt_after_ed

.Lplt_far:
    @ Test each row whose OR has bit 31 set against 0xFFFFF800 (cmn #2048); preserves lr, ip, r0..r3, r8..r11.
    push    {r2, lr}
    ldr     r4, [sp, #40]             @ anyMask (32 + 8)
    .macro PLT_CHK_ROW reg, off, bit
    cmp     \reg, #0
    bpl     1f
    tst     r4, #\bit
    bne     1f
    add     r2, r0, #(\off - 32)
    ldmia   r2!, {r5-r7, lr}
    cmn     r5, #2048
    cmnlo   r6, #2048
    cmnlo   r7, #2048
    cmnlo   lr, #2048
    ldmialo r2, {r5-r7, lr}
    cmnlo   r5, #2048
    cmnlo   r6, #2048
    cmnlo   r7, #2048
    cmnlo   lr, #2048
    orrhs   r4, r4, #\bit
1:
    .endm
    PLT_CHK_ROW r8, 0, 1
    PLT_CHK_ROW r9, 1024, 2
    PLT_CHK_ROW r10, 2048, 4
    PLT_CHK_ROW r11, 3072, 8
    str     r4, [sp, #40]
    pop     {r2, lr}
    b       .Lplt_after_far
    .size r3df_pal_pack_lcd_turn_arm, . - r3df_pal_pack_lcd_turn_arm
