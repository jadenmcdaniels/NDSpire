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
    ldr     lr, [sp, #52]             @ halfwords from a pixel to the next
    mul     lr, ip, lr
    ldr     ip, [sp, #48]             @ this row's first pixel
    add     lr, lr, ip
    ldr     ip, [sp, #56]             @ token to RGB565
    add     ip, ip, r9, lsl #1
    ldrh    r9, [ip]
    strh    r9, [lr]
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
