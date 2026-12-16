/* ARMv5TE 20.12 matrix products. Load one column of the right operand before
 * storing its results so d may equal b. Each sum wraps at 64 bits. */
#if defined(__arm__) && !defined(__thumb__)
    .syntax unified
    .arm

/* d = a * b. The destination must not overlap a. */
    .section .text.geom_matmul_arm,"ax",%progbits
    .align 2
    .global geom_matmul_arm
    .type geom_matmul_arm, %function
geom_matmul_arm:
    push    {r4-r11, lr}
    mov     r3, #4
1:
    ldr     r4, [r2, #0]
    ldr     r5, [r2, #16]
    ldr     r6, [r2, #32]
    ldr     r7, [r2, #48]
    .irp row, 0, 16, 32, 48
    ldmia   r1!, {r8, r9, r12, lr}
    smull   r10, r11, r8, r4
    smlal   r10, r11, r9, r5
    smlal   r10, r11, r12, r6
    smlal   r10, r11, lr, r7
    mov     r10, r10, lsr #12
    orr     r10, r10, r11, lsl #20
    str     r10, [r0, #\row]
    .endr
    sub     r1, r1, #64
    add     r0, r0, #4
    add     r2, r2, #4
    subs    r3, r3, #1
    bne     1b
    pop     {r4-r11, pc}
    .size geom_matmul_arm, .-geom_matmul_arm

/* b = packed(params) * b. The DS supplies three words per row. The fourth
 * column is (0,0,0,4096), so row 3 adds the original row 3 of b. A 3x3
 * product omits that row entirely, leaving it unchanged. */
    .macro packed_mul name, rows
    .section .text.\name,"ax",%progbits
    .align 2
    .global \name
    .type \name, %function
\name:
    push    {r4-r11}
    mov     r2, #4
1:
    ldr     r4, [r0, #0]
    ldr     r5, [r0, #16]
    ldr     r6, [r0, #32]
    .irp row, 0, 16, 32, 48
    .if \row < \rows * 16
    ldmia   r1!, {r7, r8, r9}
    smull   r10, r11, r7, r4
    smlal   r10, r11, r8, r5
    smlal   r10, r11, r9, r6
    .if \row == 48
    ldr     r12, [r0, #48]
    .endif
    mov     r10, r10, lsr #12
    orr     r10, r10, r11, lsl #20
    .if \row == 48
    add     r10, r10, r12
    .endif
    str     r10, [r0, #\row]
    .endif
    .endr
    sub     r1, r1, #(\rows * 12)
    add     r0, r0, #4
    subs    r2, r2, #1
    bne     1b
    pop     {r4-r11}
    bx      lr
    .size \name, .-\name
    .endm

    packed_mul geom_matmul43_in_arm, 4
    packed_mul geom_matmul33_in_arm, 3
#endif
#if defined(__ELF__)
    .section .note.GNU-stack,"",%progbits
#endif
