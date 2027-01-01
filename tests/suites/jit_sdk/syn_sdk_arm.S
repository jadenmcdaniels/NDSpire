@ Written for NDSpire (#115) from the ARMv5TE manual (ARM DDI 0100) and src/core/jit/jit_tpl.h.
@ Clean-room synthetic interrupt-mask leaf routines and host templates for tests/suites/jit_sdk
@ (zero NitroSDK instruction words). Tests TH_IOX / TK_W_IE / TK_W_IF / TK_W_IME timing, interrupt
@ scheduling points, near-miss rejection, SMC on code and literals, jit_iod decline, DTCM I/O map
@ epoch kills, JIT_SDK_N=32 slot exhaustion, and zone14 lent-zone promotion/invalidation.
#include "jit_offsets.h"
#include "jit_config.h"
#include "jit_tpl.h"

    .syntax unified
    .arch armv5te
    .arm
    .section .rodata, "a", %progbits
    .balign 4

.macro SYN_GTIME a, b, time
    ldr   \a, [r11, #JO_LIM]
    ldr   \b, [r11, #JO_GCYCLES]
    sub   \a, \a, r12
    add   \a, \a, #\time
    str   \a, [\b]
.endm

@ Shared fast-path end for IE (reg=0) or IF (reg=JIT_IEP_IF): declines to 9f if restoring IME lets an IRQ in;
@ otherwise writes [r2, #reg] = lr, puts old reg in r4, old IME in r1.
.macro SYN_MASKEND reg
    ldr   r1, [r11, #JO_IMEP]
    ldr   r0, [r2, #JIT_IEP_IF - \reg]   @ the other of IE and IF
    ldrb  r1, [r1]                 @ old IME
    tst   r0, lr
    beq   1f
    cmp   r1, #0
    ldrne r0, [r11, #JO_CPSR]
    beq   1f
    tst   r0, #0x80
    beq   9f
1:  ldr   r4, [r2, #\reg]
    str   lr, [r2, #\reg]
4:
.endm

@ ---- 0: syn_ie_set (9 code + 1 lit = 10 words, first word 0xE59F301C bloom=1) ----
    .global syn_sdk_g0, syn_sdk_g0_end
syn_sdk_g0:
    ldr   r3, .Lg0_ime             @ 0: 0xE59F301C (bloom=1)
    ldrh  r2, [r3]                 @ 1: old IME
    mov   r1, #0                   @ 2
    strh  r1, [r3]                 @ 3: IME = 0
    ldr   r1, [r3, #8]             @ 4: old IE
    str   r0, [r3, #8]             @ 5: IE = r0
    strh  r2, [r3]                 @ 6: IME = old IME
    mov   r0, r1                   @ 7: return old IE
    bx    lr                       @ 8
.Lg0_ime:
    .word 0x04000208               @ 9: literal
syn_sdk_g0_end:

    .global syn_sdk_h0, syn_sdk_h0_end
syn_sdk_h0:
    mrs   r3, cpsr
    ldrb  r0, [r11, #JO_IOD]
    ldr   r2, [r11, #JO_IEP]
    cmp   r0, #0
    ldr   r0, [r2]                 @ old IE
    beq   9f
    eor   lr, r4, r0
    and   lr, lr, #0x80            @ keep ARM9 IE bit 7
    eor   lr, lr, r4
    tst   lr, #0x200000            @ GXFIFO bit -> go through TH_IOX so writeIe runs at exact globalCycles
    bne   8f
    SYN_MASKEND 0
    mov   r5, r4                   @ guest r1 = old IE
    mov   r6, r1                   @ guest r2 = old IME
    mov   r7, #0x04000000
    orr   r7, r7, #0x208           @ guest r3 = 0x04000208
    SYN_GTIME r0, r2, 5
    msr   cpsr_f, r3
    mov   r0, r10
    sub   r12, r12, #11
    .word TH_IND, 0
8:  ldr   r2, [r11, #JO_IMEP]
    ldr   r0, [r11, #JO_IEP]
    mov   r1, #0
    ldrb  r6, [r2]                 @ guest r2 = old IME
    strb  r1, [r2]
    ldr   r5, [r0]                 @ guest r1 = old IE
    mov   r1, r4
    mov   r2, #4                   @ str r0, [r3, #8] is at +4 (5th cycle - 1)
    ldr   r0, 10f
    .word TH_IOX
    mrs   r3, cpsr
    mov   r4, r5
    mov   r1, r6
    mov   r7, #0x04000000
    orr   r7, r7, #0x208
    cmp   r1, #0
    beq   2f
    mov   r2, #5                   @ strh r2, [r3] is at +5 (6th cycle - 1)
    ldr   r0, 11f
    .word TH_IOX
    mrs   r3, cpsr
    b     3f
2:  SYN_GTIME r0, r2, 5
3:  msr   cpsr_f, r3
    mov   r0, r10
    sub   r12, r12, #11
    .word TH_IND, 0
10: .word TH_ADDR | TK_W_IE
11: .word TH_ADDR | TK_W_IME
9:  msr   cpsr_f, r3
syn_sdk_h0_end:

@ ---- 1: syn_if_ack (9 code + 1 lit = 10 words, shares first word 0xE59F301C with syn_ie_set!) ----
    .global syn_sdk_g1, syn_sdk_g1_end
syn_sdk_g1:
    ldr   r3, .Lg1_ime             @ 0: 0xE59F301C (same head_hash as syn_ie_set!)
    ldrh  r2, [r3]                 @ 1: old IME
    mov   r1, #0                   @ 2
    strh  r1, [r3]                 @ 3: IME = 0
    ldr   r1, [r3, #12]            @ 4: old IF
    str   r0, [r3, #12]            @ 5: IF = r0 (ack bits)
    strh  r2, [r3]                 @ 6: IME = old IME
    mov   r0, r1                   @ 7: return old IF
    bx    lr                       @ 8
.Lg1_ime:
    .word 0x04000208               @ 9: literal
syn_sdk_g1_end:

    .global syn_sdk_h1, syn_sdk_h1_end
syn_sdk_h1:
    mrs   r3, cpsr
    ldrb  r0, [r11, #JO_IOD]
    ldr   r2, [r11, #JO_IEP]
    cmp   r0, #0
    ldr   r0, [r2, #JIT_IEP_IF]    @ old IF
    beq   9f
    tst   r4, #0x200000            @ GXFIFO ack -> go through TH_IOX (writeIrf re-raises if condition holds)
    bne   8f
    bic   lr, r0, r4
    SYN_MASKEND JIT_IEP_IF
    mov   r5, r4
    mov   r6, r1
    mov   r7, #0x04000000
    orr   r7, r7, #0x208
    SYN_GTIME r0, r2, 5
    msr   cpsr_f, r3
    mov   r0, r10
    sub   r12, r12, #11
    .word TH_IND, 0
8:  ldr   r2, [r11, #JO_IMEP]
    ldr   r0, [r11, #JO_IEP]
    mov   r1, #0
    ldrb  r6, [r2]
    strb  r1, [r2]
    ldr   r5, [r0, #JIT_IEP_IF]
    mov   r1, r4
    mov   r2, #4
    ldr   r0, 10f
    .word TH_IOX
    mrs   r3, cpsr
    mov   r4, r5
    mov   r1, r6
    mov   r7, #0x04000000
    orr   r7, r7, #0x208
    cmp   r1, #0
    beq   2f
    mov   r2, #5
    ldr   r0, 11f
    .word TH_IOX
    mrs   r3, cpsr
    b     3f
2:  SYN_GTIME r0, r2, 5
3:  msr   cpsr_f, r3
    mov   r0, r10
    sub   r12, r12, #11
    .word TH_IND, 0
10: .word TH_ADDR | TK_W_IF
11: .word TH_ADDR | TK_W_IME
9:  msr   cpsr_f, r3
syn_sdk_h1_end:

@ ---- 2: syn_ie_or_stk (13 code + 2 lits = 15 words, pushes stack word + two literals; first word 0xE92D4070 bloom=1) ----
    .global syn_sdk_g2, syn_sdk_g2_end
syn_sdk_g2:
    stmfd sp!, {r4, r5, r6, lr}    @ 0: 0xE92D4070 (bloom=1)
    ldr   r4, .Lg2_ime             @ 1: r4 = 0x04000208
    ldr   r5, .Lg2_ie              @ 2: r5 = 0x04000210
    ldrh  r6, [r4]                 @ 3: r6 = old IME
    mov   r1, #0                   @ 4
    strh  r1, [r4]                 @ 5: IME = 0
    ldr   r1, [r5]                 @ 6: r1 = old IE
    orr   r2, r1, r0               @ 7: r2 = old IE | mask
    str   r2, [r5]                 @ 8: IE = r2
    strh  r6, [r4]                 @ 9: IME = old IME
    mov   r0, r1                   @ 10: return old IE
    ldmfd sp!, {r4, r5, r6, lr}    @ 11
    bx    lr                       @ 12
.Lg2_ime:
    .word 0x04000208               @ 13: lit 0
.Lg2_ie:
    .word 0x04000210               @ 14: lit 1
syn_sdk_g2_end:

    .global syn_sdk_h2, syn_sdk_h2_end
syn_sdk_h2:
    mrs   r3, cpsr
    @ check [sp-16, sp-4] in one fast page
    ldr   r2, [r11, #52]
    ldr   r1, [r11, #JO_TLB]
    sub   r0, r2, #16
    mov   lr, r0, lsr #14
    sub   r2, r2, #4
    ldr   r1, [r1, lr, lsl #2]
    eor   r2, r2, r0
    mov   r2, r2, lsr #14
    orr   r2, r2, r0, lsl #30
    orr   r2, r2, r1, lsl #30
    cmp   r2, #0
    bne   9f
    ldrb  r0, [r11, #JO_IOD]
    ldr   r2, [r11, #JO_IEP]
    cmp   r0, #0
    ldr   r0, [r2]                 @ old IE
    beq   9f
    bic   lr, r4, #0x80
    orr   lr, lr, r0
    tst   lr, #0x200000
    bne   8f
    ldr   r1, [r11, #JO_IMEP]
    ldr   r0, [r2, #JIT_IEP_IF]    @ IF
    ldrb  r1, [r1]                 @ old IME
    tst   r0, lr
    beq   1f
    cmp   r1, #0
    ldrne r0, [r11, #JO_CPSR]
    beq   1f
    tst   r0, #0x80
    beq   9f
1:  ldr   r5, [r2]                 @ guest r1 = old IE
    orr   r6, r5, r4               @ guest r2 = old IE | mask
    mov   r4, r5                   @ guest r0 = old IE
    str   lr, [r2]                 @ write IE
    @ write pushed {r4, r5, r6, lr} below sp (guest memory below sp stays written)
    ldr   r0, [r11, #52]
    ldr   r2, [r11, #JO_TLB]
    sub   r0, r0, #16
    mov   lr, r0, lsr #14
    ldr   r2, [r2, lr, lsl #2]
    bic   r2, r2, #7
    add   r2, r2, r0
    ldr   r0, [r11, #24]
    stmia r2!, {r8, r9}
    stmia r2, {r0, r10}
    SYN_GTIME r0, r2, 11
    msr   cpsr_f, r3
    mov   r0, r10
    sub   r12, r12, #21            @ exact cycles (verified against A & C)
    .word TH_IND, 0
8:  ldr   r0, [r11, #52]
    ldr   r2, [r11, #JO_TLB]
    sub   r0, r0, #16
    mov   lr, r0, lsr #14
    ldr   r2, [r2, lr, lsl #2]
    bic   r2, r2, #7
    add   r2, r2, r0
    ldr   r0, [r11, #24]
    stmia r2!, {r8, r9}
    stmia r2, {r0, r10}
    ldr   r2, [r11, #JO_IMEP]
    ldr   r0, [r11, #JO_IEP]
    mov   r1, #0
    ldrb  r5, [r2]                 @ old IME
    strb  r1, [r2]
    ldr   r0, [r0]                 @ old IE
    orr   r6, r0, r4               @ guest r2 = old IE | mask
    mov   r4, r0                   @ guest r0 = old IE
    str   r5, [r11, #JO_ARG]       @ stash old IME in JO_ARG (scratch)
    mov   r5, r0                   @ guest r1 = old IE
    mov   r1, r6                   @ new IE value
    mov   r2, #10                  @ str r2, [r5] time (+11)
    ldr   r0, 10f
    .word TH_IOX
    mrs   r3, cpsr
    ldr   r1, [r11, #JO_ARG]       @ old IME
    cmp   r1, #0
    beq   2f
    mov   r2, #11                  @ strh r6, [r4] time (+12)
    ldr   r0, 11f
    .word TH_IOX
    mrs   r3, cpsr
    b     3f
2:  SYN_GTIME r0, r2, 11
3:  msr   cpsr_f, r3
    mov   r0, r10
    sub   r12, r12, #21
    .word TH_IND, 0
10: .word TH_ADDR | TK_W_IE
11: .word TH_ADDR | TK_W_IME
9:  msr   cpsr_f, r3
syn_sdk_h2_end:
