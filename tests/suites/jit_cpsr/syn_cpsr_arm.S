@ Written for NDSpire (#115) from the ARMv5TE manual (ARM DDI 0100) and src/core/jit/jit_tpl.h.
@ Clean-room synthetic CPSR disable/restore leaves and host templates for tests/suites/jit_cpsr
@ (zero NitroSDK instruction words). Tests TF_ALL, TH_IOX + TK_IRQ_CHECK, JO_CPSR / JO_NOODS_CPSR,
@ decline path on non-I bits in r0, near misses, SMC (host + guest STR + ITCM + granule/page ends),
@ page-crossing / store-log / DTCM / ARM7 rejections, arena flush, and hot-zone copies.
#include "jit_offsets.h"
#include "jit_config.h"
#include "jit_tpl.h"
#define NZCVQ 0xF8000000

    .syntax unified
    .arch armv5te
    .arm
    .section .rodata, "a", %progbits
    .balign 4

@ ---- 0: syn_cpsr_dis (5 words, TF_ALL, JSDK_CPSR; first word 0xE10F5000 bloom=1) ----
    .global syn_cpsr_g0, syn_cpsr_g0_end
syn_cpsr_g0:
    mrs   r5, cpsr                 @ 0xE10F5000 (bloom=1)
    orr   r3, r5, #0x80
    msr   cpsr_c, r3
    and   r0, r5, #0x80
    bx    lr
syn_cpsr_g0_end:

    .global syn_cpsr_h0, syn_cpsr_h0_end
syn_cpsr_h0:
    ldr   r0, [r11, #JO_LIM]
    ldr   r1, [r11, #JO_CPSR]
    ldr   r2, [r11, #JO_GCYCLES]
    sub   r0, r0, r12
    add   r0, r0, #2               @ msr pending cycles - 1
    str   r0, [r2]
    mrs   r3, cpsr
    ldr   r2, [r11, #JO_NOODS_CPSR]
    and   r4, r1, #0x80            @ guest r0 = old I
    and   r3, r3, #NZCVQ
    bic   r9, r1, #NZCVQ
    orr   r1, r1, #0x80
    orr   r9, r9, r3               @ guest r5 = old CPSR (host r9)
    str   r1, [r11, #JO_CPSR]
    orr   r7, r9, #0x80            @ guest r3 = CPSR | 0x80 (host r7)
    mov   r0, r10
    str   r1, [r2]
    sub   r12, r12, #8
    .word TH_IND, 0
syn_cpsr_h0_end:

@ ---- 1: syn_cpsr_res (6 words, flags=0, JSDK_CPSR; first word 0xE10F7000 bloom=1) ----
    .global syn_cpsr_g1, syn_cpsr_g1_end
syn_cpsr_g1:
    mrs   r7, cpsr                 @ 0xE10F7000 (bloom=1)
    bic   r3, r7, #0x80
    orr   r3, r3, r0
    msr   cpsr_c, r3
    and   r0, r7, #0x80
    bx    lr
syn_cpsr_g1_end:

    .global syn_cpsr_h1, syn_cpsr_h1_end
syn_cpsr_h1:
    mrs   r3, cpsr
    bics  r0, r4, #0x80
    bne   9f                       @ non-I bits in r0: decline to translation
    ldr   r0, [r11, #JO_LIM]
    ldr   r1, [r11, #JO_CPSR]
    ldr   r2, [r11, #JO_GCYCLES]
    sub   r0, r0, r12
    add   r0, r0, #3               @ msr pending cycles - 1
    str   r0, [r2]
    ldr   r2, [r11, #JO_NOODS_CPSR]
    and   r0, r3, #NZCVQ
    bic   r7, r1, #NZCVQ
    bic   r1, r1, #0x80
    orr   r0, r7, r0               @ old CPSR with host NZCVQ
    str   r0, [r11, #28]           @ guest r7 = old CPSR
    orr   r1, r1, r4
    bic   r7, r0, #0x80
    str   r1, [r11, #JO_CPSR]
    orr   r7, r7, r4               @ guest r3 = new CPSR (host r7)
    str   r1, [r2]
    cmp   r4, #0
    and   r4, r0, #0x80            @ guest r0 = old I
    bne   1f
    ldr   r0, [r11, #JO_IMEP]
    ldr   r1, [r11, #JO_IEP]
    ldrb  r0, [r0]
    cmp   r0, #0
    beq   1f
    ldmia r1, {r0, r1, r2, lr}     @ ie lo, hi, irf lo, hi
    tst   r0, r2
    tsteq r1, lr
    beq   1f
    ldr   r0, 2f
    mov   r2, #3
    .word TH_IOX
    b     3f
2:  .word TH_ADDR | TK_IRQ_CHECK
1:  msr   cpsr_f, r3
3:  mov   r0, r10
    sub   r12, r12, #9
    .word TH_IND, 0
9:  msr   cpsr_f, r3
syn_cpsr_h1_end:
