@ W1.3 (EXP-0113): packed 3D picture rows emitted into the portrait buffer or flat RGB565 output (r3df_lcd.h; C in r3df_lcd.c).
    .syntax unified
    .arm
    @ r0 four depth rows 1 KB apart, r1 LCD words of rows y+3/y+2 and y+1/y, r2 pitch in bytes, r3 halfword table (SRAM).
    @ Software-pipelined 2 columns per loop so ARM926's 3-cycle LDRH latency never stalls.
    .section .text.r3df_lcd_rows_arm,"ax",%progbits
    .global r3df_lcd_rows_arm
    .type r3df_lcd_rows_arm, %function
    .balign 32
r3df_lcd_rows_arm:
    push    {r4-r11, lr}
    mov     lr, #0x800
    sub     lr, lr, #2
    add     r12, r0, #1020          @ stop after col 254 loads (r0 == z + 1020)
    @ Prologue: col 0 into r4..r7
    ldr     r4, [r0, #3072]
    ldr     r5, [r0, #2048]
    ldr     r6, [r0, #1024]
    ldr     r7, [r0], #4
    and     r4, lr, r4, lsl #1
    and     r5, lr, r5, lsl #1
    and     r6, lr, r6, lsl #1
    and     r7, lr, r7, lsl #1
    ldrh    r4, [r3, r4]
    ldrh    r5, [r3, r5]
    ldrh    r6, [r3, r6]
    ldrh    r7, [r3, r7]
.Lrows:
    ldr     r8, [r0, #3072]
    ldr     r9, [r0, #2048]
    ldr     r10, [r0, #1024]
    ldr     r11, [r0], #4
    orr     r4, r4, r5, lsl #16
    orr     r6, r6, r7, lsl #16
    stmia   r1, {r4, r6}
    add     r1, r1, r2
    and     r8, lr, r8, lsl #1
    and     r9, lr, r9, lsl #1
    and     r10, lr, r10, lsl #1
    and     r11, lr, r11, lsl #1
    ldrh    r8, [r3, r8]
    ldrh    r9, [r3, r9]
    ldrh    r10, [r3, r10]
    ldrh    r11, [r3, r11]
    ldr     r4, [r0, #3072]
    ldr     r5, [r0, #2048]
    ldr     r6, [r0, #1024]
    ldr     r7, [r0], #4
    orr     r8, r8, r9, lsl #16
    orr     r10, r10, r11, lsl #16
    stmia   r1, {r8, r10}
    add     r1, r1, r2
    and     r4, lr, r4, lsl #1
    and     r5, lr, r5, lsl #1
    and     r6, lr, r6, lsl #1
    and     r7, lr, r7, lsl #1
    ldrh    r4, [r3, r4]
    ldrh    r5, [r3, r5]
    ldrh    r6, [r3, r6]
    ldrh    r7, [r3, r7]
    cmp     r0, r12
    bne     .Lrows
    @ Epilogue: load col 255, store col 254, finish and store col 255
    ldr     r8, [r0, #3072]
    ldr     r9, [r0, #2048]
    ldr     r10, [r0, #1024]
    ldr     r11, [r0]
    orr     r4, r4, r5, lsl #16
    orr     r6, r6, r7, lsl #16
    stmia   r1, {r4, r6}
    add     r1, r1, r2
    and     r8, lr, r8, lsl #1
    and     r9, lr, r9, lsl #1
    and     r10, lr, r10, lsl #1
    and     r11, lr, r11, lsl #1
    ldrh    r8, [r3, r8]
    ldrh    r9, [r3, r9]
    ldrh    r10, [r3, r10]
    ldrh    r11, [r3, r11]
    orr     r8, r8, r9, lsl #16
    orr     r10, r10, r11, lsl #16
    stmia   r1, {r8, r10}
    pop     {r4-r11, pc}
    .size r3df_lcd_rows_arm, . - r3df_lcd_rows_arm

    @ Four rows of halfword tokens (512 B/row = 2 KB = 1 D-cache way), rows 512 bytes apart (all below 1024).
    @ r0 tokens (may be odd-halfword aligned), r1 LCD words of rows y+3..y, r2 pitch in bytes, r3 2 KB halfword table (SRAM).
    .section .text.r3df_lcd_tokens_arm,"ax",%progbits
    .global r3df_lcd_tokens_arm
    .type r3df_lcd_tokens_arm, %function
    .balign 32
r3df_lcd_tokens_arm:
    push    {r4-r11, lr}
    tst     r0, #2
    bne     .Lhalf
    mov     lr, #0x800
    sub     lr, lr, #2
    add     r12, r0, #512
.Lpairs:
    ldr     r5, [r0, #1536]
    ldr     r6, [r0, #1024]
    ldr     r7, [r0, #512]
    ldr     r8, [r0], #4
    and     r9, lr, r5, lsl #1
    and     r10, lr, r6, lsl #1
    and     r11, lr, r7, lsl #1
    and     r4, lr, r8, lsl #1
    ldrh    r10, [r3, r10]
    ldrh    r4, [r3, r4]
    ldrh    r9, [r3, r9]
    ldrh    r11, [r3, r11]
    and     r5, lr, r5, lsr #15
    orr     r10, r9, r10, lsl #16
    orr     r11, r11, r4, lsl #16
    stmia   r1, {r10, r11}
    add     r1, r1, r2
    and     r6, lr, r6, lsr #15
    and     r7, lr, r7, lsr #15
    and     r8, lr, r8, lsr #15
    ldrh    r6, [r3, r6]
    ldrh    r8, [r3, r8]
    ldrh    r5, [r3, r5]
    ldrh    r7, [r3, r7]
    cmp     r0, r12
    orr     r10, r5, r6, lsl #16
    orr     r11, r7, r8, lsl #16
    stmia   r1, {r10, r11}
    add     r1, r1, r2
    bne     .Lpairs
    pop     {r4-r11, pc}
.Lhalf:
    add     r4, r0, #512
    add     r5, r4, #512
    add     r6, r5, #512
    mov     r12, r4
.Lhalves:
    ldrh    r7, [r6], #2
    ldrh    r8, [r5], #2
    ldrh    r9, [r4], #2
    ldrh    r10, [r0], #2
    mov     r7, r7, lsl #1
    mov     r8, r8, lsl #1
    mov     r9, r9, lsl #1
    mov     r10, r10, lsl #1
    ldrh    r8, [r3, r8]
    ldrh    r11, [r3, r10]
    ldrh    r7, [r3, r7]
    ldrh    r9, [r3, r9]
    cmp     r0, r12
    orr     r10, r7, r8, lsl #16
    orr     r11, r9, r11, lsl #16
    stmia   r1, {r10, r11}
    add     r1, r1, r2
    bne     .Lhalves
    pop     {r4-r11, pc}
    .size r3df_lcd_tokens_arm, . - r3df_lcd_tokens_arm

    @ Four depth rows as a flat 256-pixel RGB565 strip: 8 pixels per iteration in one 4-word STM.
    @ r0 depth words, r1 pixels, r2 halfword table (in SRAM).
    .section .text.r3df_lcd_rows_flat_arm,"ax",%progbits
    .global r3df_lcd_rows_flat_arm
    .type r3df_lcd_rows_flat_arm, %function
    .balign 32
r3df_lcd_rows_flat_arm:
    push    {r4-r11, lr}
    mov     lr, #0x800
    sub     lr, lr, #2
    add     r12, r0, #4096
.Lflat:
    ldmia   r0!, {r3-r10}
    and     r3, lr, r3, lsl #1
    and     r4, lr, r4, lsl #1
    and     r5, lr, r5, lsl #1
    and     r6, lr, r6, lsl #1
    and     r7, lr, r7, lsl #1
    and     r8, lr, r8, lsl #1
    and     r9, lr, r9, lsl #1
    and     r10, lr, r10, lsl #1
    ldrh    r3, [r2, r3]
    ldrh    r4, [r2, r4]
    ldrh    r5, [r2, r5]
    ldrh    r6, [r2, r6]
    ldrh    r7, [r2, r7]
    ldrh    r8, [r2, r8]
    ldrh    r9, [r2, r9]
    ldrh    r10, [r2, r10]
    orr     r3, r3, r4, lsl #16
    orr     r5, r5, r6, lsl #16
    orr     r7, r7, r8, lsl #16
    orr     r9, r9, r10, lsl #16
    stmia   r1!, {r3, r5, r7, r9}
    cmp     r0, r12
    bne     .Lflat
    pop     {r4-r11, pc}
    .size r3df_lcd_rows_flat_arm, . - r3df_lcd_rows_flat_arm

    @ Four rows of 4-byte-aligned 10-bit halfword tokens (1024 px = 2 KB) as flat RGB565.
    @ r0 tokens, r1 pixels, r2 2 KB halfword table (in SRAM).
    .section .text.r3df_lcd_tokens_flat_arm,"ax",%progbits
    .global r3df_lcd_tokens_flat_arm
    .type r3df_lcd_tokens_flat_arm, %function
    .balign 32
r3df_lcd_tokens_flat_arm:
    push    {r4-r11, lr}
    mov     lr, #0x800
    sub     lr, lr, #2
    add     r12, r0, #2048
.Lflatt:
    ldmia   r0!, {r4, r6, r8, r10}
    and     r3, lr, r4, lsl #1
    and     r4, lr, r4, lsr #15
    and     r5, lr, r6, lsl #1
    and     r6, lr, r6, lsr #15
    and     r7, lr, r8, lsl #1
    and     r8, lr, r8, lsr #15
    and     r9, lr, r10, lsl #1
    and     r10, lr, r10, lsr #15
    ldrh    r3, [r2, r3]
    ldrh    r4, [r2, r4]
    ldrh    r5, [r2, r5]
    ldrh    r6, [r2, r6]
    ldrh    r7, [r2, r7]
    ldrh    r8, [r2, r8]
    ldrh    r9, [r2, r9]
    ldrh    r10, [r2, r10]
    orr     r3, r3, r4, lsl #16
    orr     r5, r5, r6, lsl #16
    orr     r7, r7, r8, lsl #16
    orr     r9, r9, r10, lsl #16
    stmia   r1!, {r3, r5, r7, r9}
    cmp     r0, r12
    bne     .Lflatt
    pop     {r4-r11, pc}
    .size r3df_lcd_tokens_flat_arm, . - r3df_lcd_tokens_flat_arm
