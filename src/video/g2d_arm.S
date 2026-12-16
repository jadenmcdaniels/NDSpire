@ g2d ARM kernels (ARMv5TE, ARM state, no unaligned loads). C references: g2d_bg.c (g2d_run4_c, g2d_run8_c,
@ g2d_bg_3d_c) and g2d.c (g2d_fill_c, g2d_copy_c); tests/suites/v2d checks every one against its reference on
@ random input. The backmost BG includes the backdrop. Other tile painters write only opaque texels.

    .syntax unified
    .arm
    .text

@ g2d_runctx: pg (256 page pointers), brow, bflip, pal, palmask
@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_run4_arm(uint32_t *dst, const uint16_t *map, int n, const g2d_runctx *c)
@ 4 bpp tile rows: per tile 1 map load, the row word through the page table, per opaque texel 3 instructions
@ (ands with the nibble x 4 mask, ldrne from the palette shadow, strne).
    .section .text.g2d_run4_arm,"ax",%progbits
    .global g2d_run4_arm
    .type g2d_run4_arm, %function
    .balign 32
g2d_run4_arm:
    push    {r4-r11, lr}
    ldmia   r3, {r4-r8}             @ r4 pg, r5 brow, r6 bflip, r7 pal, r8 palmask (0x3C0)
    mov     r9, #0x3C               @ nibble x 4
1:  ldrh    r3, [r1], #2            @ t
    mov     lr, r3, lsl #22
    mov     lr, lr, lsr #17         @ (t & 0x3FF) << 5
    tst     r3, #0x800
    addeq   lr, lr, r5
    addne   lr, lr, r6
    mov     r12, lr, lsr #12
    ldr     r12, [r4, r12, lsl #2]  @ page
    mov     lr, lr, lsl #20
    ldr     r10, [r12, lr, lsr #20] @ the row: 8 texels
    and     r12, r8, r3, lsr #6
    teq     r10, #0
    beq     8f
    add     r12, r12, r7            @ the tile's 16-colour palette
    tst     r3, #0x400
    bne     5f
    ands    lr, r9, r10, lsl #2
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #0]
    ands    lr, r9, r10, lsr #2
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #4]
    ands    lr, r9, r10, lsr #6
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #8]
    ands    lr, r9, r10, lsr #10
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #12]
    ands    lr, r9, r10, lsr #14
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #16]
    ands    lr, r9, r10, lsr #18
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #20]
    ands    lr, r9, r10, lsr #22
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #24]
    ands    lr, r9, r10, lsr #26
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #28]
    b       8f
5:  ands    lr, r9, r10, lsl #2     @ h-flipped: texel k at 7 - k
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #28]
    ands    lr, r9, r10, lsr #2
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #24]
    ands    lr, r9, r10, lsr #6
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #20]
    ands    lr, r9, r10, lsr #10
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #16]
    ands    lr, r9, r10, lsr #14
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #12]
    ands    lr, r9, r10, lsr #18
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #8]
    ands    lr, r9, r10, lsr #22
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #4]
    ands    lr, r9, r10, lsr #26
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #0]
8:  add     r0, r0, #32
    subs    r2, r2, #1
    bne     1b
    pop     {r4-r11, pc}
    .size g2d_run4_arm, . - g2d_run4_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_run8_arm(uint32_t *dst, const uint16_t *map, int n, const g2d_runctx *c)
@ 8 bpp tile rows (text 8 bpp and the identity extended-tile walk): two row words, byte x 4 mask 0x3FC.
    .section .text.g2d_run8_arm,"ax",%progbits
    .global g2d_run8_arm
    .type g2d_run8_arm, %function
    .balign 32
g2d_run8_arm:
    push    {r4-r11, lr}
    ldmia   r3, {r4-r8}             @ r4 pg, r5 brow, r6 bflip, r7 pal, r8 palmask (0x3C00 or 0)
    mov     r9, #0x3FC              @ byte x 4
1:  ldrh    r3, [r1], #2            @ t
    mov     lr, r3, lsl #22
    mov     lr, lr, lsr #16         @ (t & 0x3FF) << 6
    tst     r3, #0x800
    addeq   lr, lr, r5
    addne   lr, lr, r6
    mov     r12, lr, lsr #12
    ldr     r12, [r4, r12, lsl #2]  @ page
    mov     lr, lr, lsl #20
    add     r12, r12, lr, lsr #20
    ldmia   r12, {r10, r11}         @ the row: texels 0-3, 4-7
    orrs    lr, r10, r11
    beq     8f
    and     r12, r8, r3, lsr #2
    add     r12, r12, r7            @ the tile's palette (extended: 256 entries per tile palette number)
    tst     r3, #0x400
    bne     5f
    ands    lr, r9, r10, lsl #2
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #0]
    ands    lr, r9, r10, lsr #6
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #4]
    ands    lr, r9, r10, lsr #14
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #8]
    ands    lr, r9, r10, lsr #22
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #12]
    ands    lr, r9, r11, lsl #2
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #16]
    ands    lr, r9, r11, lsr #6
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #20]
    ands    lr, r9, r11, lsr #14
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #24]
    ands    lr, r9, r11, lsr #22
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #28]
    b       8f
5:  ands    lr, r9, r10, lsl #2
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #28]
    ands    lr, r9, r10, lsr #6
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #24]
    ands    lr, r9, r10, lsr #14
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #20]
    ands    lr, r9, r10, lsr #22
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #16]
    ands    lr, r9, r11, lsl #2
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #12]
    ands    lr, r9, r11, lsr #6
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #8]
    ands    lr, r9, r11, lsr #14
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #4]
    ands    lr, r9, r11, lsr #22
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #0]
8:  add     r0, r0, #32
    subs    r2, r2, #1
    bne     1b
    pop     {r4-r11, pc}
    .size g2d_run8_arm, . - g2d_run8_arm

@ ---------------------------------------------------------------------------------------------------------------
@ g2d_run4f_arm / g2d_run8f_arm: the same with the tile data contiguous in host memory (brow/bflip are host
@ addresses; no page lookup: 4 instructions less per tile)
    .section .text.g2d_run4f_arm,"ax",%progbits
    .global g2d_run4f_arm
    .type g2d_run4f_arm, %function
    .balign 32
g2d_run4f_arm:
    push    {r4-r11, lr}
    ldmia   r3, {r4-r8}             @ r4 pg, r5 brow, r6 bflip, r7 pal, r8 palmask (0x3C0)
    mov     r9, #0x3C               @ nibble x 4
1:  ldrh    r3, [r1], #2            @ t
    mov     lr, r3, lsl #22
    tst     r3, #0x800
    addeq   lr, r5, lr, lsr #17     @ host row + (t & 0x3FF) << 5
    addne   lr, r6, lr, lsr #17
    ldr     r10, [lr]               @ the row: 8 texels
    and     r12, r8, r3, lsr #6
    teq     r10, #0
    beq     8f
    add     r12, r12, r7            @ the tile's 16-colour palette
    tst     r3, #0x400
    bne     5f
    ands    lr, r9, r10, lsl #2
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #0]
    ands    lr, r9, r10, lsr #2
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #4]
    ands    lr, r9, r10, lsr #6
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #8]
    ands    lr, r9, r10, lsr #10
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #12]
    ands    lr, r9, r10, lsr #14
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #16]
    ands    lr, r9, r10, lsr #18
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #20]
    ands    lr, r9, r10, lsr #22
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #24]
    ands    lr, r9, r10, lsr #26
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #28]
    b       8f
5:  ands    lr, r9, r10, lsl #2     @ h-flipped: texel k at 7 - k
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #28]
    ands    lr, r9, r10, lsr #2
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #24]
    ands    lr, r9, r10, lsr #6
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #20]
    ands    lr, r9, r10, lsr #10
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #16]
    ands    lr, r9, r10, lsr #14
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #12]
    ands    lr, r9, r10, lsr #18
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #8]
    ands    lr, r9, r10, lsr #22
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #4]
    ands    lr, r9, r10, lsr #26
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #0]
8:  add     r0, r0, #32
    subs    r2, r2, #1
    bne     1b
    pop     {r4-r11, pc}
    .size g2d_run4f_arm, . - g2d_run4f_arm

    .section .text.g2d_run8f_arm,"ax",%progbits
    .global g2d_run8basef_arm
    .type g2d_run8basef_arm, %function
    .balign 32
g2d_run8basef_arm:
    push    {r4-r11, lr}
    ldmia   r3, {r4-r8}
    orr     r8, r8, #0x80000000     @ paint every pixel, including the backdrop at palette index zero
    b       .Lrun8f_init
    .size g2d_run8basef_arm, . - g2d_run8basef_arm

    .global g2d_run8f_arm
    .type g2d_run8f_arm, %function
    .balign 32
g2d_run8f_arm:
    push    {r4-r11, lr}
    ldmia   r3, {r4-r8}             @ r4 pg, r5 brow, r6 bflip, r7 pal, r8 palmask (0x3C00 or 0)
.Lrun8f_init:
    mov     r9, #0x3FC              @ byte x 4
1:  ldrh    r3, [r1], #2            @ t
.Lrun8f_decode:
    mov     lr, r3, lsl #22
    tst     r3, #0x800
    addeq   lr, r5, lr, lsr #16     @ host row + (t & 0x3FF) << 6
    addne   lr, r6, lr, lsr #16
    ldmia   lr, {r10, r11}          @ the row: texels 0-3, 4-7
    cmp     r10, r11
    cmpeq   r10, r10, ror #8        @ all eight texels have the same palette index
    beq     .Lrun8f_uniform
    and     r12, r8, r3, lsr #2
    add     r12, r12, r7            @ the tile's palette (extended: 256 entries per tile palette number)
    tst     r3, #0x400
    bne     .Lrun8f_flip
.Lrun8f_pixels:
    tst     r8, #0x80000000
    bne     .Lrun8f_base_pixels
    ands    lr, r9, r10, lsl #2
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #0]
    ands    lr, r9, r10, lsr #6
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #4]
    ands    lr, r9, r10, lsr #14
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #8]
    ands    lr, r9, r10, lsr #22
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #12]
    ands    lr, r9, r11, lsl #2
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #16]
    ands    lr, r9, r11, lsr #6
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #20]
    ands    lr, r9, r11, lsr #14
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #24]
    ands    lr, r9, r11, lsr #22
    ldrne   lr, [r12, lr]
    strne   lr, [r0, #28]
    add     r0, r0, #32
    subs    r2, r2, #1
    bne     1b
    pop     {r4-r11, pc}

@ Reverse the bytes in each word and swap the halves of a horizontally mirrored row.
.Lrun8f_flip:
    eor     lr, r11, r11, ror #16
    bic     lr, lr, #0x00FF0000
    mov     r4, r11, ror #8
    eor     r4, r4, lr, lsr #8
    eor     lr, r10, r10, ror #16
    bic     lr, lr, #0x00FF0000
    mov     r11, r10, ror #8
    eor     r11, r11, lr, lsr #8
    mov     r10, r4
    b       .Lrun8f_pixels

@ Adjacent identical map entries select the same row, flip and palette within this run.
.Lrun8f_uniform:
    cmp     r10, #0
    tsteq   r8, #0x80000000
    bne     .Lrun8f_solid
    mov     r4, r3
.Lrun8f_empty_next:
    add     r0, r0, #32
    subs    r2, r2, #1
    popeq   {r4-r11, pc}
    ldrh    r3, [r1], #2
    cmp     r3, r4
    beq     .Lrun8f_empty_next
    b       .Lrun8f_decode

.Lrun8f_solid:
    and     r12, r8, r3, lsr #2
    add     r12, r12, r7
    and     lr, r9, r10, lsl #2
    ldr     r12, [r12, lr]
    mov     r10, r12
    mov     r11, r12
    mov     lr, r12
    mov     r4, r3
.Lrun8f_solid_next:
    stmia   r0!, {r10-r12, lr}
    stmia   r0!, {r10-r12, lr}
    subs    r2, r2, #1
    popeq   {r4-r11, pc}
    ldrh    r3, [r1], #2
    cmp     r3, r4
    beq     .Lrun8f_solid_next
    b       .Lrun8f_decode

@ The backmost text BG supplies the complete line. Palette entry zero is the backdrop.
.Lrun8f_base_pixels:
    .macro g2d_base_four texels
    and     r3, r9, \texels, lsl #2
    and     r4, r9, \texels, lsr #6
    and     lr, r9, \texels, lsr #22
    and     r10, r9, \texels, lsr #14
    ldr     r3, [r12, r3]
    ldr     r4, [r12, r4]
    ldr     r10, [r12, r10]
    ldr     lr, [r12, lr]
    stmia   r0!, {r3, r4, r10, lr}
    .endm
    g2d_base_four r10
    g2d_base_four r11
    subs    r2, r2, #1
    bne     1b
    pop     {r4-r11, pc}

    .size g2d_run8f_arm, . - g2d_run8f_arm

@ ---------------------------------------------------------------------------------------------------------------
@ uint32_t g2d_bg_3d_arm(const uint32_t *src, uint32_t *dst)
@ The 3D line: words with alpha (bits 18-23) != 0 are copied; returns 1 if one has 0 < alpha < 63.
@ Four words at a time: a group with no alpha anywhere costs 4 ORs and a branch.
    .section .text.g2d_bg_3d_arm,"ax",%progbits
    .global g2d_bg_3d_arm
    .type g2d_bg_3d_arm, %function
    .balign 32
g2d_bg_3d_arm:
    push    {r4-r8, lr}
    mov     r12, #64                @ groups of 4
    mov     lr, #0                  @ translucent flag
    mov     r8, #0x80000
1:  ldmia   r0!, {r2-r5}
    orr     r6, r2, r3
    orr     r6, r6, r4
    orr     r6, r6, r5
    tst     r6, #0xFC0000
    beq     8f
    tst     r2, #0xFC0000
    beq     20f
    str     r2, [r1, #0]
    add     r7, r2, #0x40000
    and     r7, r7, #0xFC0000
    cmp     r7, r8
    orrhs   lr, lr, #1
20:
    tst     r3, #0xFC0000
    beq     21f
    str     r3, [r1, #4]
    add     r7, r3, #0x40000
    and     r7, r7, #0xFC0000
    cmp     r7, r8
    orrhs   lr, lr, #1
21:
    tst     r4, #0xFC0000
    beq     22f
    str     r4, [r1, #8]
    add     r7, r4, #0x40000
    and     r7, r7, #0xFC0000
    cmp     r7, r8
    orrhs   lr, lr, #1
22:
    tst     r5, #0xFC0000
    beq     23f
    str     r5, [r1, #12]
    add     r7, r5, #0x40000
    and     r7, r7, #0xFC0000
    cmp     r7, r8
    orrhs   lr, lr, #1
23:
8:  add     r1, r1, #16
    subs    r12, r12, #1
    bne     1b
    mov     r0, lr
    pop     {r4-r8, pc}
    .size g2d_bg_3d_arm, . - g2d_bg_3d_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_bg_3d_copy_arm(const uint32_t *src, uint32_t *dst)
@ The 3D line without the translucency flag (lines whose BLDCNT has no second target): words with alpha != 0
@ copied, four at a time, one STM when all four are opaque.
    .section .text.g2d_bg_3d_copy_arm,"ax",%progbits
    .global g2d_bg_3d_copy_arm
    .type g2d_bg_3d_copy_arm, %function
    .balign 32
g2d_bg_3d_copy_arm:
    push    {r4-r6, lr}
    mov     r12, #64
1:  ldmia   r0!, {r2-r5}
    orr     r6, r2, r3
    orr     r6, r6, r4
    orr     r6, r6, r5
    tst     r6, #0xFC0000
    beq     8f
    tst     r2, #0xFC0000
    tstne   r3, #0xFC0000
    tstne   r4, #0xFC0000
    tstne   r5, #0xFC0000
    stmiane r1, {r2-r5}
    bne     8f
    tst     r2, #0xFC0000
    strne   r2, [r1, #0]
    tst     r3, #0xFC0000
    strne   r3, [r1, #4]
    tst     r4, #0xFC0000
    strne   r4, [r1, #8]
    tst     r5, #0xFC0000
    strne   r5, [r1, #12]
8:  add     r1, r1, #16
    subs    r12, r12, #1
    bne     1b
    pop     {r4-r6, pc}
    .size g2d_bg_3d_copy_arm, . - g2d_bg_3d_copy_arm

@ ---------------------------------------------------------------------------------------------------------------
@ uint32_t g2d_3d_full_arm(const uint32_t *src, uint32_t all63)
@ 1 if every word of the 3D line covers its pixel: alpha != 0 (all63 = 0) or alpha == 63 (all63 != 0); 0 at the
@ first group of eight that does not (v2d2: the layers under such a line are not drawn)
    .section .text.g2d_3d_full_arm,"ax",%progbits
    .global g2d_3d_full_arm
    .type g2d_3d_full_arm, %function
    .balign 32
g2d_3d_full_arm:
    push    {r4-r10, lr}
    mov     r12, #32
    mov     lr, #0xFC0000
    cmp     r1, #0
    bne     5f
1:  ldmia   r0!, {r2-r9}
    tst     r2, lr
    tstne   r3, lr
    tstne   r4, lr
    tstne   r5, lr
    tstne   r6, lr
    tstne   r7, lr
    tstne   r8, lr
    tstne   r9, lr
    beq     9f
    subs    r12, r12, #1
    bne     1b
    mov     r0, #1
    pop     {r4-r10, pc}
5:  ldmia   r0!, {r2-r9}
    and     r2, r2, r3
    and     r4, r4, r5
    and     r6, r6, r7
    and     r8, r8, r9
    and     r2, r2, r4
    and     r6, r6, r8
    and     r2, r2, r6
    and     r2, r2, lr
    cmp     r2, lr
    bne     9f
    subs    r12, r12, #1
    bne     5b
    mov     r0, #1
    pop     {r4-r10, pc}
9:  mov     r0, #0
    pop     {r4-r10, pc}
    .size g2d_3d_full_arm, . - g2d_3d_full_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_bg_3d_over_arm(const uint32_t *src, uint32_t *dst)
@ The 3D layer over what dst holds: alpha 63 copies the word, 0 < alpha < 63 writes NooDS's special 3D blend
@ (eva = alpha + 1, evb = 64 - eva, >> 6 per channel), alpha 0 leaves dst.
    .section .text.g2d_bg_3d_over_arm,"ax",%progbits
    .global g2d_bg_3d_over_arm
    .type g2d_bg_3d_over_arm, %function
    .balign 32
g2d_bg_3d_over_arm:
    push    {r4-r11, lr}
    mov     r12, #64
1:  ldmia   r0!, {r2-r5}
    orr     r6, r2, r3
    orr     r6, r6, r4
    orr     r6, r6, r5
    tst     r6, #0xFC0000
    beq     8f
    ands    r7, r2, #0xFC0000
    beq     20f
    cmp     r7, #0xFC0000
    streq   r2, [r1, #0]
    beq     20f
    mov     r6, r2
    add     r7, r1, #0
    bl      .Lblend3d
20:
    ands    r7, r3, #0xFC0000
    beq     21f
    cmp     r7, #0xFC0000
    streq   r3, [r1, #4]
    beq     21f
    mov     r6, r3
    add     r7, r1, #4
    bl      .Lblend3d
21:
    ands    r7, r4, #0xFC0000
    beq     22f
    cmp     r7, #0xFC0000
    streq   r4, [r1, #8]
    beq     22f
    mov     r6, r4
    add     r7, r1, #8
    bl      .Lblend3d
22:
    ands    r7, r5, #0xFC0000
    beq     23f
    cmp     r7, #0xFC0000
    streq   r5, [r1, #12]
    beq     23f
    mov     r6, r5
    add     r7, r1, #12
    bl      .Lblend3d
23:
8:  add     r1, r1, #16
    subs    r12, r12, #1
    bne     1b
    pop     {r4-r11, pc}
@ r6 = 3D word (0 < alpha < 63), r7 = &dst word; clobbers r6, r8-r11
.Lblend3d:
    str     lr, [sp, #-4]!
    mov     r8, r6, lsr #18
    and     r8, r8, #0x3F
    add     r8, r8, #1              @ eva
    rsb     r9, r8, #64             @ evb
    ldr     r10, [r7]
    and     r11, r6, #0x3F
    mul     r11, r8, r11
    and     lr, r10, #0x3F
    mla     r11, r9, lr, r11
    mov     r11, r11, lsr #6        @ r
    str     r11, [sp, #-4]!
    mov     r11, r6, lsr #6
    and     r11, r11, #0x3F
    mul     r11, r8, r11
    mov     lr, r10, lsr #6
    and     lr, lr, #0x3F
    mla     r11, r9, lr, r11
    mov     r11, r11, lsr #6        @ g
    mov     r6, r6, lsr #12
    and     r6, r6, #0x3F
    mul     r6, r8, r6
    mov     lr, r10, lsr #12
    and     lr, lr, #0x3F
    mla     r6, r9, lr, r6
    mov     r6, r6, lsr #6          @ b
    ldr     r10, [sp], #4
    orr     r10, r10, r11, lsl #6
    orr     r10, r10, r6, lsl #12
    str     r10, [r7]
    ldr     pc, [sp], #4
    .size g2d_bg_3d_over_arm, . - g2d_bg_3d_over_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_fill_arm(uint32_t *d, uint32_t v, int n)       n a multiple of 8
    .section .text.g2d_fill_arm,"ax",%progbits
    .global g2d_fill_arm
    .type g2d_fill_arm, %function
    .balign 32
g2d_fill_arm:
    push    {r4-r7, lr}
    mov     r3, r1
    mov     r4, r1
    mov     r5, r1
    mov     r6, r1
    mov     r7, r1
    mov     r12, r1
    mov     lr, r1
1:  stmia   r0!, {r1, r3-r7, r12, lr}
    subs    r2, r2, #8
    bgt     1b
    pop     {r4-r7, pc}
    .size g2d_fill_arm, . - g2d_fill_arm

@ void g2d_copy_arm(uint32_t *d, const uint32_t *s, int n)  n a multiple of 8
    .section .text.g2d_copy_arm,"ax",%progbits
    .global g2d_copy_arm
    .type g2d_copy_arm, %function
    .balign 32
g2d_copy_arm:
    push    {r4-r10}
1:  ldmia   r1!, {r3-r10}
    stmia   r0!, {r3-r10}
    subs    r2, r2, #8
    bgt     1b
    pop     {r4-r10}
    bx      lr
    .size g2d_copy_arm, . - g2d_copy_arm


@ void g2d_row565_arm(const uint32_t *row, uint16_t *out)
@ draw5: 256 output words as RGB565, R in the top 5 bits (g2d.h g2d_row565_c is the reference):
@ ((a << 10) & 0xF800) | (a & 0x0FC0) >> 1 | ((a >> 13) & 0x1F). Four identical words share one conversion.
    .section .text.g2d_row565_arm,"ax",%progbits
    .global g2d_row565_arm
    .type g2d_row565_arm, %function
    .balign 32
g2d_row565_arm:
    push    {r4-r9, lr}
    mov     r12, #0xF800
    mov     lr, #64
1:  ldmia   r0!, {r2-r5}
    cmp     r2, r3
    cmpeq   r2, r4
    cmpeq   r2, r5
    and     r6, r12, r2, lsl #10    @ R
    and     r7, r2, #0xFC0
    orr     r6, r6, r7, lsr #1      @ G
    mov     r2, r2, lsl #14
    orr     r6, r6, r2, lsr #27     @ B (bits 17-13)
    beq     .Lrow565_solid
    and     r7, r12, r3, lsl #10
    and     r8, r3, #0xFC0
    orr     r7, r7, r8, lsr #1
    mov     r3, r3, lsl #14
    orr     r7, r7, r3, lsr #27
    orr     r6, r6, r7, lsl #16
    and     r7, r12, r4, lsl #10
    and     r8, r4, #0xFC0
    orr     r7, r7, r8, lsr #1
    mov     r4, r4, lsl #14
    orr     r7, r7, r4, lsr #27
    and     r8, r12, r5, lsl #10
    and     r9, r5, #0xFC0
    orr     r8, r8, r9, lsr #1
    mov     r5, r5, lsl #14
    orr     r8, r8, r5, lsr #27
    orr     r7, r7, r8, lsl #16
.Lrow565_store:
    stmia   r1!, {r6, r7}
    subs    lr, lr, #1
    bne     1b
    pop     {r4-r9, pc}
.Lrow565_solid:
    orr     r6, r6, r6, lsl #16
    mov     r7, r6
    b       .Lrow565_store
    .size g2d_row565_arm, . - g2d_row565_arm

@ void g2d_turn2_arm(const uint32_t *a, const uint32_t *b, uint32_t *d, int pitch)
@ dec05 twod: two finished rows (a = line l, b = line l + 1, output words) turned into a portrait LCD buffer as RGB565
@ (g2d.h; g2d_turn2_c is the reference): for x = 0..255, d[x * pitch / 4] = c(b[x]) | c(a[x]) << 16 with c the
@ frontend's formula ((w << 10) & 0xF800) | (w & 0x0FC0) >> 1 | ((w >> 13) & 0x1F). pitch in bytes, d 4-byte
@ aligned. Each word goes to its own LCD line (one write-buffer entry); the rows are read once, in order. A pixel
@ pair equal to its left neighbour in both rows reuses that word (58% of Twinleaf's 3D pairs).
@ r0 a, r1 b, r2 d, r3 pitch, r4/r5 a[x], a[x + 1], r6/r7 b[x], b[x + 1], r8 word, r9 scratch, r10 count, r12 0xF800
    .section .text.g2d_turn2_arm,"ax",%progbits
    .global g2d_turn2_arm
    .type g2d_turn2_arm, %function
    .balign 32
g2d_turn2_arm:
    push    {r4-r10, lr}
    mov     r12, #0xF800
    mov     r10, #128
1:  ldmia   r0!, {r4, r5}
    ldmia   r1!, {r6, r7}
    and     r8, r12, r6, lsl #10    @ low half: line l + 1, R
    and     r9, r6, #0xFC0
    orr     r8, r8, r9, lsr #1      @ G
    and     r9, r6, #0x3E000
    orr     r8, r8, r9, lsr #13     @ B
    and     r9, r4, #0x3E
    orr     r8, r8, r9, lsl #26     @ high half: line l, R
    and     r9, r4, #0xFC0
    orr     r8, r8, r9, lsl #15     @ G
    and     r9, r4, #0x3E000
    orr     r8, r8, r9, lsl #3      @ B
    cmp     r4, r5
    cmpeq   r6, r7
    str     r8, [r2], r3
    streq   r8, [r2], r3
    beq     2f
    and     r8, r12, r7, lsl #10
    and     r9, r7, #0xFC0
    orr     r8, r8, r9, lsr #1
    and     r9, r7, #0x3E000
    orr     r8, r8, r9, lsr #13
    and     r9, r5, #0x3E
    orr     r8, r8, r9, lsl #26
    and     r9, r5, #0xFC0
    orr     r8, r8, r9, lsl #15
    and     r9, r5, #0x3E000
    orr     r8, r8, r9, lsl #3
    str     r8, [r2], r3
2:  subs    r10, r10, #1
    bne     1b
    pop     {r4-r10, pc}
    .size g2d_turn2_arm, . - g2d_turn2_arm

@ void g2d_turn8_arm(const uint32_t *row0, uint32_t *d, int pitch)
@ raster-census: eight rows 1 KB apart (row0 = line l) turned like four g2d_turn2 calls (g2d.h; g2d_turn8_c is the
@ reference): the four words of LCD line x (lines l+7/l+6, l+5/l+4, l+3/l+2, l+1/l) go out with one STM, one
@ write-buffer entry of 4 words where g2d_turn2 makes 4 entries of 1, each in its own LCD line. The rows are read
@ column by column; their 8 lines of a column group stay in the D-cache (two sets, 4 ways each) until used up.
@ r0 rows 0-3 (offsets 0/1024/2048/3072), r1 rows 4-7, r2 d, r3 pitch, r4-r7 pixels, r8-r11 words, r12 0xF800
    .section .text.g2d_turn8_arm,"ax",%progbits
    .global g2d_turn8_arm
    .type g2d_turn8_arm, %function
    .balign 32
g2d_turn8_arm:
    push    {r4-r11, lr}
    mov     r3, r2
    mov     r2, r1
    add     r1, r0, #4096
    mov     r12, #0xF800
    mov     lr, #256
1:  ldr     r4, [r1, #3072]         @ line l + 7
    ldr     r5, [r1, #2048]         @ line l + 6
    ldr     r6, [r1, #1024]         @ line l + 5
    ldr     r7, [r1], #4            @ line l + 4
    and     r8, r12, r4, lsl #10    @ low half (r4): R
    and     r9, r4, #0xFC0
    orr     r8, r8, r9, lsr #1      @ G
    and     r9, r4, #0x3E000
    orr     r8, r8, r9, lsr #13     @ B
    and     r9, r5, #0x3E
    orr     r8, r8, r9, lsl #26     @ high half (r5): R
    and     r9, r5, #0xFC0
    orr     r8, r8, r9, lsl #15     @ G
    and     r9, r5, #0x3E000
    orr     r8, r8, r9, lsl #3      @ B
    and     r9, r12, r6, lsl #10    @ low half (r6): R
    and     r4, r6, #0xFC0
    orr     r9, r9, r4, lsr #1      @ G
    and     r4, r6, #0x3E000
    orr     r9, r9, r4, lsr #13     @ B
    and     r4, r7, #0x3E
    orr     r9, r9, r4, lsl #26     @ high half (r7): R
    and     r4, r7, #0xFC0
    orr     r9, r9, r4, lsl #15     @ G
    and     r4, r7, #0x3E000
    orr     r9, r9, r4, lsl #3      @ B
    ldr     r4, [r0, #3072]         @ line l + 3
    ldr     r5, [r0, #2048]         @ line l + 2
    ldr     r6, [r0, #1024]         @ line l + 1
    ldr     r7, [r0], #4            @ line l
    and     r10, r12, r4, lsl #10    @ low half (r4): R
    and     r11, r4, #0xFC0
    orr     r10, r10, r11, lsr #1      @ G
    and     r11, r4, #0x3E000
    orr     r10, r10, r11, lsr #13     @ B
    and     r11, r5, #0x3E
    orr     r10, r10, r11, lsl #26     @ high half (r5): R
    and     r11, r5, #0xFC0
    orr     r10, r10, r11, lsl #15     @ G
    and     r11, r5, #0x3E000
    orr     r10, r10, r11, lsl #3      @ B
    and     r11, r12, r6, lsl #10    @ low half (r6): R
    and     r4, r6, #0xFC0
    orr     r11, r11, r4, lsr #1      @ G
    and     r4, r6, #0x3E000
    orr     r11, r11, r4, lsr #13     @ B
    and     r4, r7, #0x3E
    orr     r11, r11, r4, lsl #26     @ high half (r7): R
    and     r4, r7, #0xFC0
    orr     r11, r11, r4, lsl #15     @ G
    and     r4, r7, #0x3E000
    orr     r11, r11, r4, lsl #3      @ B
    stmia   r2, {r8-r11}
    add     r2, r2, r3
    subs    lr, lr, #1
    bne     1b
    pop     {r4-r11, pc}
    .size g2d_turn8_arm, . - g2d_turn8_arm

@ Two portrait columns per iteration. A word holds indices in bits 0..9 and 16..25,
@ so shifting right 14 gives the high index in bytes (bits 14..15 are zero).
@ The pair of STM writes has the same pitch, order and extent as g2d_turn8_arm.
    .section .text.g2d_turn8_tokens,"ax",%progbits
    .global g2d_turn8_tokens
    .type g2d_turn8_tokens, %function
    .balign 32
g2d_turn8_tokens:
    add     r12, r0, #512
    push    {r4-r12, lr}
    .macro token_pair even, odd, offset
    ldr     \even, [r0, #(\offset + 512)]
    ldr     r12, [r0, #\offset]
    ldr     \odd, [r3, \even, lsr #14]
    ldr     lr, [r3, r12, lsr #14]
    mov     \even, \even, lsl #16
    mov     r12, r12, lsl #16
    ldr     \even, [r3, \even, lsr #14]
    ldr     r12, [r3, r12, lsr #14]
    orr     \odd, \odd, lr, lsl #16
    orr     \even, \even, r12, lsl #16
    .endm
1:  token_pair r4, r8, 3072
    token_pair r5, r9, 2048
    token_pair r6, r10, 1024
    token_pair r7, r11, 0
    ldr     lr, [sp, #32]
    stmia   r1, {r4-r7}
    add     r1, r1, r2
    add     r0, r0, #4
    stmia   r1, {r8-r11}
    add     r1, r1, r2
    cmp     r0, lr
    bne     1b
    pop     {r4-r12, pc}
    .size g2d_turn8_tokens, . - g2d_turn8_tokens

@ ===============================================================================================================
@ dec09-2dcache: 16-bit RGB565 tile-strip, 3D, OBJ and turn kernels (C references in g2d_fast.c).
@ ===============================================================================================================

@ Macro: convert 32-bit RGB6 word `in` (not clobbered) to 16-bit RGB565 in `out` (upper 16 bits 0).
    .macro g2d_px565 out, in, tmp, f800
    and     \out, \f800, \in, lsl #10
    and     \tmp, \in, #0xFC0
    orr     \out, \out, \tmp, lsr #1
    and     \tmp, \in, #0x3E000
    orr     \out, \out, \tmp, lsr #13
    .endm

@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_turn2_565_arm(const uint16_t *a, const uint16_t *b, uint32_t *d, int pitch)
@ Two RGB565 rows (a = line l, b = line l + 1; both 4-byte aligned) turned into a portrait LCD buffer:
@ d[x * pitch / 4] = b[x] | (a[x] << 16). 4 columns per iteration = 4.0 instructions per column, zero conversion.
    .section .text.g2d_turn2_565_arm,"ax",%progbits
    .global g2d_turn2_565_arm
    .type g2d_turn2_565_arm, %function
    .balign 32
g2d_turn2_565_arm:
    push    {r4-r10, lr}
    mov     r12, #0xFF000000
    orr     r12, r12, #0x00FF0000   @ 0xFFFF0000
    mov     r10, #64
1:  ldmia   r0!, {r4, r5}           @ a0|a1, a2|a3
    ldmia   r1!, {r6, r7}           @ b0|b1, b2|b3
    bic     r8, r6, r12             @ b0
    orr     r8, r8, r4, lsl #16     @ b0 | (a0 << 16)
    str     r8, [r2], r3
    and     r9, r4, r12             @ a1 << 16
    orr     r9, r9, r6, lsr #16     @ b1 | (a1 << 16)
    str     r9, [r2], r3
    bic     r8, r7, r12             @ b2
    orr     r8, r8, r5, lsl #16     @ b2 | (a2 << 16)
    str     r8, [r2], r3
    and     r9, r5, r12             @ a3 << 16
    orr     r9, r9, r7, lsr #16     @ b3 | (a3 << 16)
    str     r9, [r2], r3
    subs    r10, r10, #1
    bne     1b
    pop     {r4-r10, pc}
    .size g2d_turn2_565_arm, . - g2d_turn2_565_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_turn4_565_arm(const uint16_t *s0, const uint16_t *s1, const uint16_t *s2, const uint16_t *s3,
@                        uint32_t *d, int pitch)
@ Four RGB565 rows (s0=y, s1=y+1, s2=y+2, s3=y+3; all 4-byte aligned) turned into portrait LCD buffer at
@ d = out->turn_at - (y + 3): writes 2 adjacent words per column via STMIA ({s3|s2<<16, s1|s0<<16}) to halve
@ LCD row/TLB traversal and use SDRAM STM bursts. Zero load-use interlocks.
    .section .text.g2d_turn4_565_arm,"ax",%progbits
    .global g2d_turn4_565_arm
    .type g2d_turn4_565_arm, %function
    .balign 32
g2d_turn4_565_arm:
    push    {r4-r11, lr}
    @ 5th arg d at [sp, #36], 6th arg pitch at [sp, #40]
    ldr     r10, [sp, #36]          @ d
    ldr     r11, [sp, #40]          @ pitch
    mov     r12, #0xFF000000
    orr     r12, r12, #0x00FF0000   @ 0xFFFF0000
    mov     lr, #128
1:  ldr     r4, [r0], #4            @ s0: a0 | (a1 << 16)
    ldr     r5, [r1], #4            @ s1: b0 | (b1 << 16)
    ldr     r6, [r2], #4            @ s2: c0 | (c1 << 16)
    ldr     r7, [r3], #4            @ s3: d0 | (d1 << 16)
    bic     r9, r5, r12             @ b0 (r5 ready: 2 insns after ldr)
    orr     r9, r9, r4, lsl #16     @ b0 | (a0 << 16)
    bic     r8, r7, r12             @ d0 (r7 ready: 2 insns after ldr)
    orr     r8, r8, r6, lsl #16     @ d0 | (c0 << 16)
    stmia   r10, {r8, r9}
    add     r10, r10, r11
    and     r9, r4, r12             @ a1 << 16
    orr     r9, r9, r5, lsr #16     @ b1 | (a1 << 16)
    and     r8, r6, r12             @ c1 << 16
    orr     r8, r8, r7, lsr #16     @ d1 | (c1 << 16)
    stmia   r10, {r8, r9}
    add     r10, r10, r11
    subs    lr, lr, #1
    bne     1b
    pop     {r4-r11, pc}
    .size g2d_turn4_565_arm, . - g2d_turn4_565_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_strip8basef_565_arm(uint16_t *dst, const uint16_t *map, int n, const g2d_stripctx *c)
@ Backmost flat 8bpp BG strip into RGB565 (row stride 544 bytes = #544). Palette index 0 holds backdrop.
@ Uses tst r0, #2 directly (544 is 32-byte aligned, so dst&2 is invariant across rows) and hides ldrh latency.
@ Stack: [sp+0] brow, [sp+4] bflip, [sp+8] pal, [sp+12] palmask, [sp+16] nrows, [sp+20] tile_dst, [sp+24] ntiles
    .section .text.g2d_strip8basef_565_arm,"ax",%progbits
    .global g2d_strip8basef_565_arm
    .type g2d_strip8basef_565_arm, %function
    .balign 32
g2d_strip8basef_565_arm:
    cmp     r2, #0
    bxle    lr
    push    {r4-r11, lr}
    sub     sp, sp, #28
    ldmia   r3, {r4-r8}             @ r4 brow, r5 bflip, r6 pal, r7 palmask, r8 nrows
    stmia   sp, {r4-r8}
    str     r0, [sp, #20]           @ tile_dst
    str     r2, [sp, #24]           @ ntiles
    mov     r8, #0xFF
    mov     r8, r8, lsl #1          @ r8 = 0x1FE (byte * 2)
    ldrh    r6, [r1], #2            @ first map entry
.Ls8b_decode:
    mov     lr, r6, lsl #22
    tst     r6, #0x800
    ldreq   r2, [sp, #0]            @ brow
    ldrne   r2, [sp, #4]            @ bflip
    moveq   r7, #8
    mvnne   r7, #7                  @ -8
    add     r2, r2, lr, lsr #16     @ tile row 0 host ptr
    ldr     r4, [sp, #12]           @ palmask
    ldr     r9, [sp, #8]            @ pal
    and     r12, r4, r6, lsr #3     @ (t >> 3) & palmask
    add     r9, r9, r12             @ pal_tile
    ldr     r0, [sp, #20]           @ row_dst
    ldr     r5, [sp, #16]           @ nrows
    ldmia   r2, {r10, r11}          @ row 0: 8 texels
    add     r2, r2, r7
    cmp     r10, r11
    cmpeq   r10, r10, ror #8
    bne     .Ls8b_row_mixed
    @ Row 0 is uniform: look up its RGB565 pair once in r3
    and     r3, r8, r10, lsl #1
    ldrh    r3, [r9, r3]
    tst     r0, #2
    orr     r3, r3, r3, lsl #16     @ r3 = c | (c << 16)
    mov     r4, r3
    mov     r12, r3
    bne     .Ls8b_uni_unaligned
    mov     lr, r3
    stmia   r0, {r3, r4, r12, lr}
    add     r0, r0, #544
    subs    r5, r5, #1
    beq     .Ls8b_solid_done_a
.Ls8b_uni_loop_a:
    ldmia   r2, {r11, lr}
    add     r2, r2, r7
    cmp     r11, r10
    cmpeq   lr, r10
    bne     .Ls8b_uni_break
    mov     lr, r3
    stmia   r0, {r3, r4, r12, lr}
    add     r0, r0, #544
    subs    r5, r5, #1
    bne     .Ls8b_uni_loop_a
.Ls8b_solid_done_a:
    ldr     r0, [sp, #20]
    ldr     r11, [sp, #24]
    mov     lr, r3
.Ls8b_solid_next_a:
    add     r0, r0, #16
    subs    r11, r11, #1
    beq     .Ls8b_ret
    ldrh    r5, [r1], #2
    cmp     r5, r6
    bne     .Ls8b_solid_exit
    mov     r2, r0
    ldr     r5, [sp, #16]
1:  stmia   r2, {r3, r4, r12, lr}
    add     r2, r2, #544
    subs    r5, r5, #1
    bne     1b
    b       .Ls8b_solid_next_a

.Ls8b_uni_unaligned:
    strh    r3, [r0, #0]
    add     lr, r0, #2
    stmia   lr, {r3, r4, r12}
    strh    r3, [r0, #14]
    add     r0, r0, #544
    subs    r5, r5, #1
    beq     .Ls8b_solid_done_u
.Ls8b_uni_loop_u:
    ldmia   r2, {r11, lr}
    add     r2, r2, r7
    cmp     r11, r10
    cmpeq   lr, r10
    bne     .Ls8b_uni_break
    strh    r3, [r0, #0]
    add     lr, r0, #2
    stmia   lr, {r3, r4, r12}
    strh    r3, [r0, #14]
    add     r0, r0, #544
    subs    r5, r5, #1
    bne     .Ls8b_uni_loop_u
.Ls8b_solid_done_u:
    ldr     r0, [sp, #20]
    ldr     r11, [sp, #24]
.Ls8b_solid_next_u:
    add     r0, r0, #16
    subs    r11, r11, #1
    beq     .Ls8b_ret
    ldrh    r5, [r1], #2
    cmp     r5, r6
    bne     .Ls8b_solid_exit
    mov     r2, r0
    ldr     r5, [sp, #16]
1:  strh    r3, [r2, #0]
    add     lr, r2, #2
    stmia   lr, {r3, r4, r12}
    strh    r3, [r2, #14]
    add     r2, r2, #544
    subs    r5, r5, #1
    bne     1b
    b       .Ls8b_solid_next_u

.Ls8b_solid_exit:
    str     r0, [sp, #20]
    str     r11, [sp, #24]
    mov     r6, r5
    b       .Ls8b_decode

.Ls8b_uni_break:
    mov     r10, r11
    mov     r11, lr
.Ls8b_row_check:
    cmp     r10, r11
    cmpeq   r10, r10, ror #8
    bne     .Ls8b_row_mixed
    and     r3, r8, r10, lsl #1
    ldrh    r3, [r9, r3]
    tst     r0, #2
    orr     r3, r3, r3, lsl #16
    mov     r4, r3
    mov     r12, r3
    bne     1f
    mov     lr, r3
    stmia   r0, {r3, r4, r12, lr}
    b       .Ls8b_row_next
1:  strh    r3, [r0, #0]
    add     lr, r0, #2
    stmia   lr, {r3, r4, r12}
    strh    r3, [r0, #14]
    b       .Ls8b_row_next

.Ls8b_row_mixed:
    tst     r6, #0x400
    beq     .Ls8b_mixed_noflip
    eor     lr, r11, r11, ror #16
    bic     lr, lr, #0x00FF0000
    mov     r4, r11, ror #8
    eor     r4, r4, lr, lsr #8
    eor     lr, r10, r10, ror #16
    bic     lr, lr, #0x00FF0000
    mov     r11, r10, ror #8
    eor     r11, r11, lr, lsr #8
    mov     r10, r4
.Ls8b_mixed_noflip:
    tst     r0, #2
    bne     .Ls8b_mixed_u
    and     r3, r8, r10, lsl #1
    and     r4, r8, r10, lsr #7
    ldrh    r3, [r9, r3]
    ldrh    r4, [r9, r4]
    and     r12, r8, r10, lsr #15
    and     lr, r8, r10, lsr #23
    ldrh    r12, [r9, r12]
    ldrh    lr, [r9, lr]
    orr     r3, r3, r4, lsl #16     @ r3/r4 ready (2 insns after ldrh!)
    and     r10, r8, r11, lsl #1    @ hides lr latency before orr r4!
    and     r4, r8, r11, lsr #7
    orr     r12, r12, lr, lsl #16   @ r12 = px2 | (px3 << 16)
    ldrh    r10, [r9, r10]
    ldrh    r4, [r9, r4]
    and     lr, r8, r11, lsr #15
    and     r11, r8, r11, lsr #23
    ldrh    lr, [r9, lr]
    ldrh    r11, [r9, r11]
    orr     r10, r10, r4, lsl #16   @ r10 = px4 | (px5 << 16)
    mov     r4, r12                 @ r4 = px2 | (px3 << 16), hides r11 latency!
    orr     lr, lr, r11, lsl #16    @ lr = px6 | (px7 << 16)
    stmia   r0, {r3, r4, r10, lr}
    b       .Ls8b_row_next
.Ls8b_mixed_u:
    and     r3, r8, r10, lsl #1
    and     r4, r8, r10, lsr #7
    ldrh    r3, [r9, r3]
    ldrh    r4, [r9, r4]
    and     r12, r8, r10, lsr #15
    and     lr, r8, r10, lsr #23
    strh    r3, [r0, #0]
    strh    r4, [r0, #2]
    ldrh    r12, [r9, r12]
    ldrh    lr, [r9, lr]
    and     r3, r8, r11, lsl #1
    and     r4, r8, r11, lsr #7
    strh    r12, [r0, #4]
    strh    lr, [r0, #6]
    ldrh    r3, [r9, r3]
    ldrh    r4, [r9, r4]
    and     r12, r8, r11, lsr #15
    and     lr, r8, r11, lsr #23
    strh    r3, [r0, #8]
    strh    r4, [r0, #10]
    ldrh    r12, [r9, r12]
    ldrh    lr, [r9, lr]
    strh    r12, [r0, #12]
    strh    lr, [r0, #14]
.Ls8b_row_next:
    add     r0, r0, #544
    subs    r5, r5, #1
    beq     .Ls8b_tile_next
    ldmia   r2, {r10, r11}
    add     r2, r2, r7
    b       .Ls8b_row_check
.Ls8b_tile_next:
    ldr     r0, [sp, #20]
    ldr     r12, [sp, #24]
    add     r0, r0, #16
    subs    r12, r12, #1
    beq     .Ls8b_ret
    str     r0, [sp, #20]
    str     r12, [sp, #24]
    ldrh    r6, [r1], #2
    b       .Ls8b_decode
.Ls8b_ret:
    add     sp, sp, #28
    pop     {r4-r11, pc}
    .size g2d_strip8basef_565_arm, . - g2d_strip8basef_565_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_strip8f_565_arm(uint16_t *dst, const uint16_t *map, int n, const g2d_stripctx *c)
@ Overlay flat 8bpp BG strip into RGB565 (row stride 544 bytes). Index 0 is transparent.
@ Fast paths: all-empty tile runs, all-solid tile runs, half-row zero skip, SWAR all-4-opaque interlock-free path.
    .section .text.g2d_strip8f_565_arm,"ax",%progbits
    .global g2d_strip8f_565_arm
    .type g2d_strip8f_565_arm, %function
    .balign 32
g2d_strip8f_565_arm:
    cmp     r2, #0
    bxle    lr
    push    {r4-r11, lr}
    sub     sp, sp, #36
    ldmia   r3, {r4-r8}             @ r4 brow, r5 bflip, r6 pal, r7 palmask, r8 nrows
    stmia   sp, {r4-r8}
    str     r0, [sp, #20]
    str     r2, [sp, #24]
    mov     r4, #0x01
    orr     r4, r4, #0x00000100
    orr     r4, r4, r4, lsl #16     @ 0x01010101 for SWAR all-opaque quad test
    str     r4, [sp, #28]
    mov     r8, #0xFF
    mov     r8, r8, lsl #1          @ 0x1FE
    ldrh    r6, [r1], #2
.Ls8_decode:
    mov     lr, r6, lsl #22
    tst     r6, #0x800
    ldreq   r2, [sp, #0]
    ldrne   r2, [sp, #4]
    moveq   r7, #8
    mvnne   r7, #7                  @ -8
    add     r2, r2, lr, lsr #16
    ldr     r0, [sp, #20]
    ldr     r5, [sp, #16]           @ nrows
    ldmia   r2, {r10, r11}
    add     r2, r2, r7
    orrs    lr, r10, r11
    bne     .Ls8_nonempty0
    add     r0, r0, #544
    subs    r5, r5, #1
    beq     .Ls8_empty_run
1:  ldmia   r2, {r10, r11}
    add     r2, r2, r7
    orrs    lr, r10, r11
    bne     .Ls8_nonempty_late
    add     r0, r0, #544
    subs    r5, r5, #1
    bne     1b
.Ls8_empty_run:
    ldr     r0, [sp, #20]
    ldr     r12, [sp, #24]
2:  add     r0, r0, #16
    subs    r12, r12, #1
    beq     .Ls8_ret
    ldrh    r5, [r1], #2
    cmp     r5, r6
    beq     2b
    str     r0, [sp, #20]
    str     r12, [sp, #24]
    mov     r6, r5
    b       .Ls8_decode

.Ls8_nonempty_late:
    ldr     r4, [sp, #12]
    ldr     r9, [sp, #8]
    and     r12, r4, r6, lsr #3
    add     r9, r9, r12
    b       .Ls8_row_check

.Ls8_nonempty0:
    ldr     r4, [sp, #12]
    ldr     r9, [sp, #8]
    and     r12, r4, r6, lsr #3
    add     r9, r9, r12
    cmp     r10, r11
    cmpeq   r10, r10, ror #8
    bne     .Ls8_row_mixed
    and     r3, r8, r10, lsl #1
    ldrh    r3, [r9, r3]
    tst     r0, #2
    orr     r3, r3, r3, lsl #16
    mov     r4, r3
    mov     r12, r3
    bne     .Ls8_uni_u
    mov     lr, r3
    stmia   r0, {r3, r4, r12, lr}
    add     r0, r0, #544
    subs    r5, r5, #1
    beq     .Ls8_solid_done_a
1:  ldmia   r2, {r11, lr}
    add     r2, r2, r7
    cmp     r11, r10
    cmpeq   lr, r10
    bne     .Ls8_uni_break
    mov     lr, r3
    stmia   r0, {r3, r4, r12, lr}
    add     r0, r0, #544
    subs    r5, r5, #1
    bne     1b
.Ls8_solid_done_a:
    ldr     r0, [sp, #20]
    ldr     r11, [sp, #24]
    mov     lr, r3
2:  add     r0, r0, #16
    subs    r11, r11, #1
    beq     .Ls8_ret
    ldrh    r5, [r1], #2
    cmp     r5, r6
    bne     .Ls8_solid_exit
    mov     r2, r0
    ldr     r5, [sp, #16]
3:  stmia   r2, {r3, r4, r12, lr}
    add     r2, r2, #544
    subs    r5, r5, #1
    bne     3b
    b       2b

.Ls8_uni_u:
    strh    r3, [r0, #0]
    add     lr, r0, #2
    stmia   lr, {r3, r4, r12}
    strh    r3, [r0, #14]
    add     r0, r0, #544
    subs    r5, r5, #1
    beq     .Ls8_solid_done_u
1:  ldmia   r2, {r11, lr}
    add     r2, r2, r7
    cmp     r11, r10
    cmpeq   lr, r10
    bne     .Ls8_uni_break
    strh    r3, [r0, #0]
    add     lr, r0, #2
    stmia   lr, {r3, r4, r12}
    strh    r3, [r0, #14]
    add     r0, r0, #544
    subs    r5, r5, #1
    bne     1b
.Ls8_solid_done_u:
    ldr     r0, [sp, #20]
    ldr     r11, [sp, #24]
2:  add     r0, r0, #16
    subs    r11, r11, #1
    beq     .Ls8_ret
    ldrh    r5, [r1], #2
    cmp     r5, r6
    bne     .Ls8_solid_exit
    mov     r2, r0
    ldr     r5, [sp, #16]
3:  strh    r3, [r2, #0]
    add     lr, r2, #2
    stmia   lr, {r3, r4, r12}
    strh    r3, [r2, #14]
    add     r2, r2, #544
    subs    r5, r5, #1
    bne     3b
    b       2b

.Ls8_solid_exit:
    str     r0, [sp, #20]
    str     r11, [sp, #24]
    mov     r6, r5
    b       .Ls8_decode

.Ls8_uni_break:
    mov     r10, r11
    mov     r11, lr
.Ls8_row_check:
    orrs    lr, r10, r11
    beq     .Ls8_row_next
    cmp     r10, r11
    cmpeq   r10, r10, ror #8
    bne     .Ls8_row_mixed
    and     r3, r8, r10, lsl #1
    ldrh    r3, [r9, r3]
    tst     r0, #2
    orr     r3, r3, r3, lsl #16
    mov     r4, r3
    mov     r12, r3
    bne     1f
    mov     lr, r3
    stmia   r0, {r3, r4, r12, lr}
    b       .Ls8_row_next
1:  strh    r3, [r0, #0]
    add     lr, r0, #2
    stmia   lr, {r3, r4, r12}
    strh    r3, [r0, #14]
    b       .Ls8_row_next

.Ls8_row_mixed:
    tst     r6, #0x400
    beq     .Ls8_pix
    eor     lr, r11, r11, ror #16
    bic     lr, lr, #0x00FF0000
    mov     r4, r11, ror #8
    eor     r4, r4, lr, lsr #8
    eor     lr, r10, r10, ror #16
    bic     lr, lr, #0x00FF0000
    mov     r11, r10, ror #8
    eor     r11, r11, lr, lsr #8
    mov     r10, r4
.Ls8_pix:
    @ Combined SWAR check for all 8 texels opaque -> interlock-free 8-px convert + 4-word STMIA burst!
    ldr     r3, [sp, #28]           @ 0x01010101
    sub     r4, r10, r3
    bic     r4, r4, r10
    sub     lr, r11, r3
    bic     lr, lr, r11
    orr     r12, r4, lr
    tst     r12, r3, lsl #7         @ 0x80808080: Z=1 iff NO zero byte in r10 or r11
    bne     .Ls8_partial
    tst     r0, #2
    bne     .Ls8_opaque8_u
    and     r3, r8, r10, lsl #1
    and     r4, r8, r10, lsr #7
    ldrh    r3, [r9, r3]
    ldrh    r4, [r9, r4]
    and     r12, r8, r10, lsr #15
    and     lr, r8, r10, lsr #23
    ldrh    r12, [r9, r12]
    ldrh    lr, [r9, lr]
    orr     r3, r3, r4, lsl #16
    and     r10, r8, r11, lsl #1
    and     r4, r8, r11, lsr #7
    orr     r12, r12, lr, lsl #16
    ldrh    r10, [r9, r10]
    ldrh    r4, [r9, r4]
    and     lr, r8, r11, lsr #15
    and     r11, r8, r11, lsr #23
    ldrh    lr, [r9, lr]
    ldrh    r11, [r9, r11]
    orr     r10, r10, r4, lsl #16
    mov     r4, r12
    orr     lr, lr, r11, lsl #16
    stmia   r0, {r3, r4, r10, lr}
    b       .Ls8_row_next
.Ls8_opaque8_u:
    and     r3, r8, r10, lsl #1
    and     r4, r8, r10, lsr #7
    ldrh    r3, [r9, r3]
    ldrh    r4, [r9, r4]
    and     r12, r8, r10, lsr #15
    and     lr, r8, r10, lsr #23
    strh    r3, [r0, #0]
    strh    r4, [r0, #2]
    ldrh    r12, [r9, r12]
    ldrh    lr, [r9, lr]
    and     r3, r8, r11, lsl #1
    and     r4, r8, r11, lsr #7
    strh    r12, [r0, #4]
    strh    lr, [r0, #6]
    ldrh    r3, [r9, r3]
    ldrh    r4, [r9, r4]
    and     r12, r8, r11, lsr #15
    and     lr, r8, r11, lsr #23
    strh    r3, [r0, #8]
    strh    r4, [r0, #10]
    ldrh    r12, [r9, r12]
    ldrh    lr, [r9, lr]
    strh    r12, [r0, #12]
    strh    lr, [r0, #14]
    b       .Ls8_row_next
.Ls8_partial:
    @ At least 1 transparent byte: r3 = 0x01010101, r4 = has_zero(r10)
    teq     r10, #0
    beq     .Ls8_hi
    tst     r4, r3, lsl #7
    bne     .Ls8_lo_sparse
    and     r3, r8, r10, lsl #1
    and     r4, r8, r10, lsr #7
    ldrh    r3, [r9, r3]
    ldrh    r4, [r9, r4]
    and     r12, r8, r10, lsr #15
    and     lr, r8, r10, lsr #23
    ldrh    r12, [r9, r12]
    ldrh    lr, [r9, lr]
    tst     r0, #2
    bne     1f
    orr     r3, r3, r4, lsl #16
    orr     r12, r12, lr, lsl #16
    str     r3, [r0, #0]
    str     r12, [r0, #4]
    b       .Ls8_hi
1:  strh    r3, [r0, #0]
    strh    r4, [r0, #2]
    strh    r12, [r0, #4]
    strh    lr, [r0, #6]
    b       .Ls8_hi
.Ls8_lo_sparse:
    ands    lr, r8, r10, lsl #1
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #0]
    ands    lr, r8, r10, lsr #7
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #2]
    ands    lr, r8, r10, lsr #15
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #4]
    ands    lr, r8, r10, lsr #23
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #6]
.Ls8_hi:
    @ Right half (pixels 4..7 in r11)
    teq     r11, #0
    beq     .Ls8_row_next
    ldr     r3, [sp, #28]
    sub     lr, r11, r3
    bic     lr, lr, r11
    tst     lr, r3, lsl #7
    bne     .Ls8_hi_sparse
    and     r3, r8, r11, lsl #1
    and     r4, r8, r11, lsr #7
    ldrh    r3, [r9, r3]
    ldrh    r4, [r9, r4]
    and     r12, r8, r11, lsr #15
    and     lr, r8, r11, lsr #23
    ldrh    r12, [r9, r12]
    ldrh    lr, [r9, lr]
    tst     r0, #2
    bne     2f
    orr     r3, r3, r4, lsl #16
    orr     r12, r12, lr, lsl #16
    str     r3, [r0, #8]
    str     r12, [r0, #12]
    b       .Ls8_row_next
2:  strh    r3, [r0, #8]
    strh    r4, [r0, #10]
    strh    r12, [r0, #12]
    strh    lr, [r0, #14]
    b       .Ls8_row_next
.Ls8_hi_sparse:
    ands    lr, r8, r11, lsl #1
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #8]
    ands    lr, r8, r11, lsr #7
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #10]
    ands    lr, r8, r11, lsr #15
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #12]
    ands    lr, r8, r11, lsr #23
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #14]
.Ls8_row_next:
    add     r0, r0, #544
    subs    r5, r5, #1
    beq     .Ls8_tile_next
    ldmia   r2, {r10, r11}
    add     r2, r2, r7
    b       .Ls8_row_check
.Ls8_tile_next:
    ldr     r0, [sp, #20]
    ldr     r12, [sp, #24]
    add     r0, r0, #16
    subs    r12, r12, #1
    beq     .Ls8_ret
    str     r0, [sp, #20]
    str     r12, [sp, #24]
    ldrh    r6, [r1], #2
    b       .Ls8_decode
.Ls8_ret:
    add     sp, sp, #36
    pop     {r4-r11, pc}
    .size g2d_strip8f_565_arm, . - g2d_strip8f_565_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_strip4f_565_arm(uint16_t *dst, const uint16_t *map, int n, const g2d_stripctx *c)
@ Overlay flat 4bpp BG strip into RGB565 (row stride 544 bytes). Each 8x8 tile is 1 cache line (32 bytes).
    .section .text.g2d_strip4f_565_arm,"ax",%progbits
    .global g2d_strip4f_565_arm
    .type g2d_strip4f_565_arm, %function
    .balign 32
g2d_strip4f_565_arm:
    cmp     r2, #0
    bxle    lr
    push    {r4-r11, lr}
    sub     sp, sp, #28
    ldmia   r3, {r4-r8}             @ brow, bflip, pal, palmask (0x1E0), nrows
    stmia   sp, {r4-r8}
    str     r0, [sp, #20]
    str     r2, [sp, #24]
    mov     r8, #0x1E               @ nibble * 2
    ldrh    r6, [r1], #2
.Ls4_decode:
    mov     lr, r6, lsl #22
    tst     r6, #0x800
    ldreq   r2, [sp, #0]
    ldrne   r2, [sp, #4]
    moveq   r7, #4
    mvnne   r7, #3                  @ -4
    add     r2, r2, lr, lsr #17     @ + (t & 0x3FF) << 5
    ldr     r0, [sp, #20]
    ldr     r5, [sp, #16]
    ldr     r10, [r2]
    add     r2, r2, r7
    teq     r10, #0
    bne     .Ls4_nonempty
    add     r0, r0, #544
    subs    r5, r5, #1
    beq     .Ls4_empty_run
1:  ldr     r10, [r2]
    add     r2, r2, r7
    teq     r10, #0
    bne     .Ls4_nonempty
    add     r0, r0, #544
    subs    r5, r5, #1
    bne     1b
.Ls4_empty_run:
    ldr     r0, [sp, #20]
    ldr     r12, [sp, #24]
2:  add     r0, r0, #16
    subs    r12, r12, #1
    beq     .Ls4_ret
    ldrh    r5, [r1], #2
    cmp     r5, r6
    beq     2b
    str     r0, [sp, #20]
    str     r12, [sp, #24]
    mov     r6, r5
    b       .Ls4_decode

.Ls4_nonempty:
    ldr     r4, [sp, #12]           @ palmask (0x1E0)
    ldr     r9, [sp, #8]            @ pal
    and     r12, r4, r6, lsr #7
    add     r9, r9, r12
    tst     r6, #0x400
    bne     .Ls4_flip_loop
.Ls4_norm_loop:
    teq     r10, #0
    beq     1f
    ands    lr, r8, r10, lsl #1
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #0]
    ands    lr, r8, r10, lsr #3
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #2]
    ands    lr, r8, r10, lsr #7
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #4]
    ands    lr, r8, r10, lsr #11
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #6]
    ands    lr, r8, r10, lsr #15
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #8]
    ands    lr, r8, r10, lsr #19
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #10]
    ands    lr, r8, r10, lsr #23
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #12]
    ands    lr, r8, r10, lsr #27
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #14]
1:  add     r0, r0, #544
    subs    r5, r5, #1
    beq     .Ls4_tile_next
    ldr     r10, [r2]
    add     r2, r2, r7
    b       .Ls4_norm_loop

.Ls4_flip_loop:
    teq     r10, #0
    beq     1f
    ands    lr, r8, r10, lsl #1
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #14]
    ands    lr, r8, r10, lsr #3
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #12]
    ands    lr, r8, r10, lsr #7
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #10]
    ands    lr, r8, r10, lsr #11
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #8]
    ands    lr, r8, r10, lsr #15
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #6]
    ands    lr, r8, r10, lsr #19
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #4]
    ands    lr, r8, r10, lsr #23
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #2]
    ands    lr, r8, r10, lsr #27
    ldrhne  lr, [r9, lr]
    strhne  lr, [r0, #0]
1:  add     r0, r0, #544
    subs    r5, r5, #1
    beq     .Ls4_tile_next
    ldr     r10, [r2]
    add     r2, r2, r7
    b       .Ls4_flip_loop

.Ls4_tile_next:
    ldr     r0, [sp, #20]
    ldr     r12, [sp, #24]
    add     r0, r0, #16
    subs    r12, r12, #1
    beq     .Ls4_ret
    str     r0, [sp, #20]
    str     r12, [sp, #24]
    ldrh    r6, [r1], #2
    b       .Ls4_decode
.Ls4_ret:
    add     sp, sp, #28
    pop     {r4-r11, pc}
    .size g2d_strip4f_565_arm, . - g2d_strip4f_565_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_bg_3d_copy_565_arm(const uint32_t *src, uint16_t *dst, uint32_t backdrop565, int init_bd)
@ Convert opaque (alpha != 0) 3D pixels straight into 16-bit RGB565 row; if init_bd != 0, transparent pixels
@ receive backdrop565. dst is 4-byte aligned.
    .section .text.g2d_bg_3d_copy_565_arm,"ax",%progbits
    .global g2d_bg_3d_copy_565_arm
    .type g2d_bg_3d_copy_565_arm, %function
    .balign 32
g2d_bg_3d_copy_565_arm:
    push    {r4-r11, lr}
    mov     r11, #0xF800
    mov     r12, #64
    orr     r2, r2, r2, lsl #16     @ r2 = bd_pair (if init_bd)
1:  ldmia   r0!, {r4-r7}
    tst     r4, #0xFC0000
    tstne   r5, #0xFC0000
    tstne   r6, #0xFC0000
    tstne   r7, #0xFC0000
    beq     .Lc565_partial
    @ All 4 opaque: convert and pack 2 words
    g2d_px565 r8, r4, r10, r11
    g2d_px565 r9, r5, r10, r11
    orr     r8, r8, r9, lsl #16
    g2d_px565 r9, r6, r10, r11
    g2d_px565 lr, r7, r10, r11
    orr     r9, r9, lr, lsl #16
    stmia   r1!, {r8, r9}
    subs    r12, r12, #1
    bne     1b
    pop     {r4-r11, pc}

.Lc565_partial:
    orr     r8, r4, r5
    orr     r8, r8, r6
    orr     r8, r8, r7
    tst     r8, #0xFC0000
    bne     .Lc565_mix
    cmp     r3, #0
    movne   r8, r2
    movne   r9, r2
    stmiane r1!, {r8, r9}
    addeq   r1, r1, #8
    subs    r12, r12, #1
    bne     1b
    pop     {r4-r11, pc}

.Lc565_mix:
    tst     r4, #0xFC0000
    beq     10f
    g2d_px565 r8, r4, r10, r11
    strh    r8, [r1, #0]
    b       11f
10: cmp     r3, #0
    strhne  r2, [r1, #0]
11: tst     r5, #0xFC0000
    beq     12f
    g2d_px565 r8, r5, r10, r11
    strh    r8, [r1, #2]
    b       13f
12: cmp     r3, #0
    strhne  r2, [r1, #2]
13: tst     r6, #0xFC0000
    beq     14f
    g2d_px565 r8, r6, r10, r11
    strh    r8, [r1, #4]
    b       15f
14: cmp     r3, #0
    strhne  r2, [r1, #4]
15: tst     r7, #0xFC0000
    beq     16f
    g2d_px565 r8, r7, r10, r11
    strh    r8, [r1, #6]
    b       17f
16: cmp     r3, #0
    strhne  r2, [r1, #6]
17: add     r1, r1, #8
    subs    r12, r12, #1
    bne     1b
    pop     {r4-r11, pc}
    .size g2d_bg_3d_copy_565_arm, . - g2d_bg_3d_copy_565_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_bg_3d_win_565_arm(const uint32_t *src, uint16_t *dst, const uint8_t *wm, uint32_t bgbit,
@                            uint32_t backdrop565, int init_bd)
@ Single-pass window-masked 3D -> RGB565 (replaces g2d_fill + g2d_bg_3d_copy + g2d_paint_partial on MKDS).
@ Checks 4 window bytes at once: hidden quads skip loading src completely; shown opaque quads STMIA 2 words.
    .section .text.g2d_bg_3d_win_565_arm,"ax",%progbits
    .global g2d_bg_3d_win_565_arm
    .type g2d_bg_3d_win_565_arm, %function
    .balign 32
g2d_bg_3d_win_565_arm:
    push    {r4-r11, lr}
    @ 5th arg backdrop565 at [sp, #36], 6th arg init_bd at [sp, #40]
    ldr     r8, [sp, #36]           @ backdrop565
    ldr     r9, [sp, #40]           @ init_bd
    orr     r8, r8, r8, lsl #16     @ bd_pair
    orr     r3, r3, r3, lsl #8
    orr     r3, r3, r3, lsl #16     @ r3 = bgbit * 0x01010101
    sub     sp, sp, #12
    str     r8, [sp, #0]            @ bd_pair
    str     r9, [sp, #4]            @ init_bd
    mov     r11, #0xF800
    mov     r12, #64
1:  ldr     r8, [r2], #4            @ 4 window mask bytes
    ands    r8, r8, r3
    beq     .Lw565_hidden
    cmp     r8, r3
    bne     .Lw565_mix
    @ All 4 pixels shown by window
    ldmia   r0!, {r4-r7}
    tst     r4, #0xFC0000
    tstne   r5, #0xFC0000
    tstne   r6, #0xFC0000
    tstne   r7, #0xFC0000
    beq     .Lw565_mix_loaded
    g2d_px565 r8, r4, r10, r11
    g2d_px565 r9, r5, r10, r11
    orr     r8, r8, r9, lsl #16
    g2d_px565 r9, r6, r10, r11
    g2d_px565 lr, r7, r10, r11
    orr     r9, r9, lr, lsl #16
    stmia   r1!, {r8, r9}
    subs    r12, r12, #1
    bne     1b
    add     sp, sp, #12
    pop     {r4-r11, pc}

.Lw565_hidden:
    add     r0, r0, #16             @ skip reading d3!
    ldr     r9, [sp, #4]            @ init_bd
    cmp     r9, #0
    ldrne   r8, [sp, #0]
    movne   r9, r8
    stmiane r1!, {r8, r9}
    addeq   r1, r1, #8
    subs    r12, r12, #1
    bne     1b
    add     sp, sp, #12
    pop     {r4-r11, pc}

.Lw565_mix:
    ldmia   r0!, {r4-r7}
.Lw565_mix_loaded:
    ldr     r9, [sp, #4]            @ init_bd
    tst     r8, #0xFF
    tstne   r4, #0xFC0000
    beq     20f
    g2d_px565 r10, r4, lr, r11
    strh    r10, [r1, #0]
    b       21f
20: cmp     r9, #0
    ldrhne  lr, [sp, #0]
    strhne  lr, [r1, #0]
21: tst     r8, #0xFF00
    tstne   r5, #0xFC0000
    beq     22f
    g2d_px565 r10, r5, lr, r11
    strh    r10, [r1, #2]
    b       23f
22: cmp     r9, #0
    ldrhne  lr, [sp, #0]
    strhne  lr, [r1, #2]
23: tst     r8, #0xFF0000
    tstne   r6, #0xFC0000
    beq     24f
    g2d_px565 r10, r6, lr, r11
    strh    r10, [r1, #4]
    b       25f
24: cmp     r9, #0
    ldrhne  lr, [sp, #0]
    strhne  lr, [r1, #4]
25: tst     r8, #0xFF000000
    tstne   r7, #0xFC0000
    beq     26f
    g2d_px565 r10, r7, lr, r11
    strh    r10, [r1, #6]
    b       27f
26: cmp     r9, #0
    ldrhne  lr, [sp, #0]
    strhne  lr, [r1, #6]
27: add     r1, r1, #8
    subs    r12, r12, #1
    bne     1b
    add     sp, sp, #12
    pop     {r4-r11, pc}
    .size g2d_bg_3d_win_565_arm, . - g2d_bg_3d_win_565_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_bg_3d_over_565_arm(const uint32_t *src, uint16_t *dst)
@ Exact 3D special blend directly over 16-bit RGB565 row (for unblended 2D dst where R0/G0/B0 = 0).
    .section .text.g2d_bg_3d_over_565_arm,"ax",%progbits
    .global g2d_bg_3d_over_565_arm
    .type g2d_bg_3d_over_565_arm, %function
    .balign 32
g2d_bg_3d_over_565_arm:
    push    {r4-r11, lr}
    mov     r12, #64
1:  ldmia   r0!, {r2-r5}
    orr     r6, r2, r3
    orr     r6, r6, r4
    orr     r6, r6, r5
    tst     r6, #0xFC0000
    beq     8f

    ands    r7, r2, #0xFC0000
    beq     20f
    cmp     r7, #0xFC0000
    bne     10f
    mov     r8, #0xF800
    g2d_px565 r6, r2, r7, r8
    strh    r6, [r1, #0]
    b       20f
10: mov     r6, r2
    add     r7, r1, #0
    bl      .Lblend3d_565
20:
    ands    r7, r3, #0xFC0000
    beq     21f
    cmp     r7, #0xFC0000
    bne     11f
    mov     r8, #0xF800
    g2d_px565 r6, r3, r7, r8
    strh    r6, [r1, #2]
    b       21f
11: mov     r6, r3
    add     r7, r1, #2
    bl      .Lblend3d_565
21:
    ands    r7, r4, #0xFC0000
    beq     22f
    cmp     r7, #0xFC0000
    bne     12f
    mov     r8, #0xF800
    g2d_px565 r6, r4, r7, r8
    strh    r6, [r1, #4]
    b       22f
12: mov     r6, r4
    add     r7, r1, #4
    bl      .Lblend3d_565
22:
    ands    r7, r5, #0xFC0000
    beq     23f
    cmp     r7, #0xFC0000
    bne     13f
    mov     r8, #0xF800
    g2d_px565 r6, r5, r7, r8
    strh    r6, [r1, #6]
    b       23f
13: mov     r6, r5
    add     r7, r1, #6
    bl      .Lblend3d_565
23:
8:  add     r1, r1, #8
    subs    r12, r12, #1
    bne     1b
    pop     {r4-r11, pc}

@ r6 = 3D word (0 < alpha < 63), r7 = &dst halfword; clobbers r6, r8-r11
.Lblend3d_565:
    str     lr, [sp, #-4]!
    mov     r8, r6, lsr #18
    and     r8, r8, #0x3F
    add     r8, r8, #1              @ eva
    rsb     r9, r8, #64             @ evb
    ldrh    r10, [r7]               @ b565
    and     r11, r6, #0x3F          @ vr
    mul     r11, r8, r11
    mov     lr, r10, lsr #10
    and     lr, lr, #0x3E           @ br = (b565 >> 10) & 0x3E
    mla     r11, r9, lr, r11
    mov     r11, r11, lsr #6        @ r (0..63)
    bic     r11, r11, #1            @ r & 0x3E
    str     r11, [sp, #-4]!
    mov     r11, r6, lsr #6
    and     r11, r11, #0x3F         @ vg
    mul     r11, r8, r11
    mov     lr, r10, lsr #5
    and     lr, lr, #0x3F           @ bg = (b565 >> 5) & 0x3F
    mla     r11, r9, lr, r11
    mov     r11, r11, lsr #6        @ g (0..63)
    mov     r6, r6, lsr #12
    and     r6, r6, #0x3F           @ vb
    mul     r6, r8, r6
    mov     lr, r10, lsl #1
    and     lr, lr, #0x3E           @ bb = (b565 << 1) & 0x3E
    mla     r6, r9, lr, r6
    mov     r6, r6, lsr #7          @ b >> 1 (0..31)
    ldr     r10, [sp], #4
    orr     r6, r6, r11, lsl #5
    orr     r6, r6, r10, lsl #10
    strh    r6, [r7]
    ldr     pc, [sp], #4
    .size g2d_bg_3d_over_565_arm, . - g2d_bg_3d_over_565_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_obj4f_565_arm(uint16_t *dst, const uint8_t *row, int ntiles, const uint16_t *pal, int hflip)
    .section .text.g2d_obj4f_565_arm,"ax",%progbits
    .global g2d_obj4f_565_arm
    .type g2d_obj4f_565_arm, %function
    .balign 32
g2d_obj4f_565_arm:
    push    {r4-r6, lr}
    ldr     r4, [sp, #16]           @ hflip
    mov     r6, #0x1E
    cmp     r4, #0
    bne     .Lo4_flip
1:  ldr     r5, [r1], #32
    teq     r5, #0
    beq     2f
    ands    lr, r6, r5, lsl #1
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #0]
    ands    lr, r6, r5, lsr #3
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #2]
    ands    lr, r6, r5, lsr #7
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #4]
    ands    lr, r6, r5, lsr #11
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #6]
    ands    lr, r6, r5, lsr #15
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #8]
    ands    lr, r6, r5, lsr #19
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #10]
    ands    lr, r6, r5, lsr #23
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #12]
    ands    lr, r6, r5, lsr #27
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #14]
2:  add     r0, r0, #16
    subs    r2, r2, #1
    bne     1b
    pop     {r4-r6, pc}

.Lo4_flip:
    sub     r4, r2, #1
    add     r0, r0, r4, lsl #4      @ dst + (ntiles - 1) * 16 bytes
3:  ldr     r5, [r1], #32
    teq     r5, #0
    beq     4f
    ands    lr, r6, r5, lsl #1
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #14]
    ands    lr, r6, r5, lsr #3
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #12]
    ands    lr, r6, r5, lsr #7
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #10]
    ands    lr, r6, r5, lsr #11
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #8]
    ands    lr, r6, r5, lsr #15
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #6]
    ands    lr, r6, r5, lsr #19
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #4]
    ands    lr, r6, r5, lsr #23
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #2]
    ands    lr, r6, r5, lsr #27
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #0]
4:  sub     r0, r0, #16
    subs    r2, r2, #1
    bne     3b
    pop     {r4-r6, pc}
    .size g2d_obj4f_565_arm, . - g2d_obj4f_565_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_obj8f_565_arm(uint16_t *dst, const uint8_t *row, int ntiles, const uint16_t *pal, int hflip)
    .section .text.g2d_obj8f_565_arm,"ax",%progbits
    .global g2d_obj8f_565_arm
    .type g2d_obj8f_565_arm, %function
    .balign 32
g2d_obj8f_565_arm:
    push    {r4-r7, lr}
    ldr     r4, [sp, #20]           @ hflip
    mov     r7, #0xFF
    mov     r7, r7, lsl #1          @ 0x1FE
    cmp     r4, #0
    bne     .Lo8_flip
1:  ldmia   r1, {r5, r6}
    add     r1, r1, #64
    orrs    lr, r5, r6
    beq     2f
    ands    lr, r7, r5, lsl #1
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #0]
    ands    lr, r7, r5, lsr #7
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #2]
    ands    lr, r7, r5, lsr #15
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #4]
    ands    lr, r7, r5, lsr #23
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #6]
    ands    lr, r7, r6, lsl #1
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #8]
    ands    lr, r7, r6, lsr #7
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #10]
    ands    lr, r7, r6, lsr #15
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #12]
    ands    lr, r7, r6, lsr #23
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #14]
2:  add     r0, r0, #16
    subs    r2, r2, #1
    bne     1b
    pop     {r4-r7, pc}

.Lo8_flip:
    sub     r4, r2, #1
    add     r0, r0, r4, lsl #4
3:  ldmia   r1, {r5, r6}
    add     r1, r1, #64
    orrs    lr, r5, r6
    beq     4f
    ands    lr, r7, r5, lsl #1
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #14]
    ands    lr, r7, r5, lsr #7
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #12]
    ands    lr, r7, r5, lsr #15
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #10]
    ands    lr, r7, r5, lsr #23
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #8]
    ands    lr, r7, r6, lsl #1
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #6]
    ands    lr, r7, r6, lsr #7
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #4]
    ands    lr, r7, r6, lsr #15
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #2]
    ands    lr, r7, r6, lsr #23
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #0]
4:  sub     r0, r0, #16
    subs    r2, r2, #1
    bne     3b
    pop     {r4-r7, pc}
    .size g2d_obj8f_565_arm, . - g2d_obj8f_565_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_touch_lines_arm(const void *p, int nlines)
@ Pre-allocate nlines 32-byte cache lines into the ARM926 no-write-allocate D-cache so subsequent strip stores
@ hit write-back D-cache instead of stalling the write buffer and missing on g2d_turn2_565_arm read-back.
    .section .text.g2d_touch_lines_arm,"ax",%progbits
    .global g2d_touch_lines_arm
    .type g2d_touch_lines_arm, %function
    .balign 32
g2d_touch_lines_arm:
    cmp     r1, #0
    bxle    lr
1:  ldr     r2, [r0], #32
    subs    r1, r1, #1
    bne     1b
    bx      lr
    .size g2d_touch_lines_arm, . - g2d_touch_lines_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_obj4fw_565_arm(uint16_t *dst, const uint8_t *row, int ntiles, const uint16_t *pal,
@                         const uint8_t *wm, int hflip)
@ Window-masked flat 4bpp OBJ row into RGB565 (zero-branch 5-insn conditional predicate per texel).
    .section .text.g2d_obj4fw_565_arm,"ax",%progbits
    .global g2d_obj4fw_565_arm
    .type g2d_obj4fw_565_arm, %function
    .balign 32
g2d_obj4fw_565_arm:
    push    {r4-r8, lr}
    ldr     r4, [sp, #24]           @ wm
    ldr     r8, [sp, #28]           @ hflip
    mov     r6, #0x1E
    cmp     r8, #0
    bne     .Lo4w_flip
1:  ldr     r5, [r1], #32
    teq     r5, #0
    beq     2f
    ands    lr, r6, r5, lsl #1
    ldrbne  r7, [r4, #0]
    tstne   r7, #0x10
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #0]
    ands    lr, r6, r5, lsr #3
    ldrbne  r7, [r4, #1]
    tstne   r7, #0x10
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #2]
    ands    lr, r6, r5, lsr #7
    ldrbne  r7, [r4, #2]
    tstne   r7, #0x10
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #4]
    ands    lr, r6, r5, lsr #11
    ldrbne  r7, [r4, #3]
    tstne   r7, #0x10
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #6]
    ands    lr, r6, r5, lsr #15
    ldrbne  r7, [r4, #4]
    tstne   r7, #0x10
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #8]
    ands    lr, r6, r5, lsr #19
    ldrbne  r7, [r4, #5]
    tstne   r7, #0x10
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #10]
    ands    lr, r6, r5, lsr #23
    ldrbne  r7, [r4, #6]
    tstne   r7, #0x10
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #12]
    ands    lr, r6, r5, lsr #27
    ldrbne  r7, [r4, #7]
    tstne   r7, #0x10
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #14]
2:  add     r0, r0, #16
    add     r4, r4, #8
    subs    r2, r2, #1
    bne     1b
    pop     {r4-r8, pc}

.Lo4w_flip:
    sub     r8, r2, #1
    add     r0, r0, r8, lsl #4      @ dst + (ntiles - 1) * 16
    add     r4, r4, r8, lsl #3      @ wm  + (ntiles - 1) * 8
3:  ldr     r5, [r1], #32
    teq     r5, #0
    beq     4f
    ands    lr, r6, r5, lsl #1
    ldrbne  r7, [r4, #7]
    tstne   r7, #0x10
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #14]
    ands    lr, r6, r5, lsr #3
    ldrbne  r7, [r4, #6]
    tstne   r7, #0x10
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #12]
    ands    lr, r6, r5, lsr #7
    ldrbne  r7, [r4, #5]
    tstne   r7, #0x10
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #10]
    ands    lr, r6, r5, lsr #11
    ldrbne  r7, [r4, #4]
    tstne   r7, #0x10
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #8]
    ands    lr, r6, r5, lsr #15
    ldrbne  r7, [r4, #3]
    tstne   r7, #0x10
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #6]
    ands    lr, r6, r5, lsr #19
    ldrbne  r7, [r4, #2]
    tstne   r7, #0x10
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #4]
    ands    lr, r6, r5, lsr #23
    ldrbne  r7, [r4, #1]
    tstne   r7, #0x10
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #2]
    ands    lr, r6, r5, lsr #27
    ldrbne  r7, [r4, #0]
    tstne   r7, #0x10
    ldrhne  lr, [r3, lr]
    strhne  lr, [r0, #0]
4:  sub     r0, r0, #16
    sub     r4, r4, #8
    subs    r2, r2, #1
    bne     3b
    pop     {r4-r8, pc}
    .size g2d_obj4fw_565_arm, . - g2d_obj4fw_565_arm

@ ---------------------------------------------------------------------------------------------------------------
@ void g2d_obj4f_wmask_arm(uint8_t *wm, const uint8_t *row, int ntiles, uint32_t ow, int hflip)
@ Flat 4bpp OBJ-window sprite row into window mask byte buffer: 2 instructions per texel!
    .section .text.g2d_obj4f_wmask_arm,"ax",%progbits
    .global g2d_obj4f_wmask_arm
    .type g2d_obj4f_wmask_arm, %function
    .balign 32
g2d_obj4f_wmask_arm:
    push    {r4, r5, lr}
    ldr     r4, [sp, #12]           @ hflip
    cmp     r4, #0
    bne     .Low4_flip
1:  ldr     r5, [r1], #32
    teq     r5, #0
    beq     2f
    tst     r5, #0x0000000F
    strbne  r3, [r0, #0]
    tst     r5, #0x000000F0
    strbne  r3, [r0, #1]
    tst     r5, #0x00000F00
    strbne  r3, [r0, #2]
    tst     r5, #0x0000F000
    strbne  r3, [r0, #3]
    tst     r5, #0x000F0000
    strbne  r3, [r0, #4]
    tst     r5, #0x00F00000
    strbne  r3, [r0, #5]
    tst     r5, #0x0F000000
    strbne  r3, [r0, #6]
    tst     r5, #0xF0000000
    strbne  r3, [r0, #7]
2:  add     r0, r0, #8
    subs    r2, r2, #1
    bne     1b
    pop     {r4, r5, pc}

.Low4_flip:
    sub     r4, r2, #1
    add     r0, r0, r4, lsl #3      @ wm + (ntiles - 1) * 8
3:  ldr     r5, [r1], #32
    teq     r5, #0
    beq     4f
    tst     r5, #0x0000000F
    strbne  r3, [r0, #7]
    tst     r5, #0x000000F0
    strbne  r3, [r0, #6]
    tst     r5, #0x00000F00
    strbne  r3, [r0, #5]
    tst     r5, #0x0000F000
    strbne  r3, [r0, #4]
    tst     r5, #0x000F0000
    strbne  r3, [r0, #3]
    tst     r5, #0x00F00000
    strbne  r3, [r0, #2]
    tst     r5, #0x0F000000
    strbne  r3, [r0, #1]
    tst     r5, #0xF0000000
    strbne  r3, [r0, #0]
4:  sub     r0, r0, #8
    subs    r2, r2, #1
    bne     3b
    pop     {r4, r5, pc}
    .size g2d_obj4f_wmask_arm, . - g2d_obj4f_wmask_arm
