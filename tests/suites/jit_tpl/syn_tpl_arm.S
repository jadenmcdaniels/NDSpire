@ Written for NDSpire (#115) from the ARMv5TE manual (ARM DDI 0100) and src/core/jit/jit_tpl.h.
@ Clean-room synthetic guest routines and host templates for tests/suites/jit_tpl (unit layer, no commercial ROMs,
@ zero NitroSDK instruction words). Exercises every jit_tpl.c feature: 128-bit hashing, any_lo/any_hi wildcards,
@ nwatch > nguest, dis_pos + tpl_callee + jit_tpl_guard, TF_ALL, TF_DEV, TH_IOX, TH_IND, TH_SELF, TH_ADDR, TH_CALL,
@ TH_PC, TH_WORD, TH_DEST, TH_ZERO.
#include "jit_offsets.h"
#include "jit_config.h"
#include "jit_tpl.h"

    .syntax unified
    .arch armv5te
    .arm
    .section .rodata, "a", %progbits
    .balign 4

@ ---- Guest 0: syn_callee (4 words, nguest=4, nwatch=4, TF_ALL, JSDK_CPSR) ----
    .global syn_guest_callee, syn_guest_callee_end
syn_guest_callee:
    add   r1, r0, #0x18            @ 0xE2801018 (passes JIT_TPL_HASH bloom filter)
    eor   r0, r1, #0x55
    add   r0, r0, #7
    bx    lr
syn_guest_callee_end:

    .global syn_host_callee, syn_host_callee_end
syn_host_callee:
    sub   r12, r12, #6
    add   r5, r4, #0x18
    eor   r4, r5, #0x55
    add   r4, r4, #7
    mov   r0, r10
    .word TH_IND, 0
syn_host_callee_end:

@ ---- Guest 1: syn_wide (40 words: nguest=36, nwatch=40, any_lo=(1<<5)|(1<<17), any_hi=(1<<2) [bit 34]) ----
    .global syn_guest_wide, syn_guest_wide_end
syn_guest_wide:
    cmp   r0, #0x42                @ word 0: 0xE3500042 (bloom=1)
    bne   .Lwide_slow              @ word 1
    add   r1, r0, #1               @ word 2
    add   r1, r1, #2               @ word 3
    b     .Lwide_w6                @ word 4: skip wildcard word 5
    .word 0x11223344               @ word 5: wildcard (any_lo bit 5)
.Lwide_w6:
    add   r1, r1, #3               @ word 6
    add   r1, r1, #1               @ word 7
    add   r1, r1, #1               @ word 8
    add   r1, r1, #1               @ word 9
    add   r1, r1, #1               @ word 10
    add   r1, r1, #1               @ word 11
    add   r1, r1, #1               @ word 12
    add   r1, r1, #1               @ word 13
    add   r1, r1, #1               @ word 14
    add   r1, r1, #1               @ word 15
    b     .Lwide_w18               @ word 16: skip wildcard word 17
    .word 0x55667788               @ word 17: wildcard (any_lo bit 17)
.Lwide_w18:
    add   r1, r1, #1               @ word 18
    add   r1, r1, #1               @ word 19
    add   r1, r1, #1               @ word 20
    add   r1, r1, #1               @ word 21
    add   r1, r1, #1               @ word 22
    add   r1, r1, #1               @ word 23
    add   r1, r1, #1               @ word 24
    add   r1, r1, #1               @ word 25
    add   r1, r1, #1               @ word 26
    add   r1, r1, #1               @ word 27
    add   r1, r1, #1               @ word 28
    add   r1, r1, #1               @ word 29
    adr   r3, .Lwide_lit           @ word 30: r3 = pc + 38*4 (tests TH_PC)
    ldr   r2, .Lwide_lit           @ word 31: r2 = word 38 (tests TH_WORD)
    add   r0, r1, r2               @ word 32: r0 = r1 + lit
    b     .Lwide_w35               @ word 33: skip wildcard word 34
    .word 0x99AABBCC               @ word 34: wildcard (any_hi bit 2 = index 34!)
.Lwide_w35:
    bx    lr                       @ word 35: end of nguest (36 words)
.Lwide_slow:
    add   r0, r0, #0x10            @ word 36 (watched beyond nguest)
    bx    lr                       @ word 37
.Lwide_lit:
    .word 0x00001234               @ word 38 (literal read by TH_WORD | 38<<16)
    .word 0xCAFEBABE               @ word 39 (extra watched sentinel word)
syn_guest_wide_end:

    .global syn_host_wide, syn_host_wide_end
syn_host_wide:
    mrs   r3, cpsr
    cmp   r4, #0x42
    bne   9f
    add   r5, r4, #27              @ 1 + 2 + 3 + 10*1 + 11*1 = 27
    ldr   r6, 1f                   @ literal from word 38
    ldr   r7, 2f                   @ address of word 38 (pc + 152)
    add   r4, r5, r6
    msr   cpsr_f, r3
    cmp   r4, r4                   @ Z=1, C=1, N=0, V=0 matching guest cmp r0, #0x42 (equal)
    mov   r0, r10
    sub   r12, r12, #41            @ exact ARM9 cycles (verified against A & C)
    .word TH_IND, 0
1:  .word TH_WORD | (38 << 16)
2:  .word TH_PC | (38 * 4)
9:  msr   cpsr_f, r3
syn_host_wide_end:

@ ---- Guest 2: syn_loop (4 words, nguest=4, nwatch=4, JSDK_GXSEND; tests TH_SELF) ----
    .global syn_guest_loop, syn_guest_loop_end
syn_guest_loop:
    subs  r0, r0, #1               @ 0xE2500001 (bloom=1)
    addgt r1, r1, #3
    bgt   syn_guest_loop           @ check point: 5 cycles per taken iteration
    bx    lr
syn_guest_loop_end:

    .global syn_host_loop, syn_host_loop_end
syn_host_loop:
    mrs   r3, cpsr
    cmp   r4, #2                   @ need at least 2 iterations to run fast; r0 <= 1 declines
    blt   9f
    cmp   r12, #5                  @ need budget for at least 1 taken iteration
    blt   9f
    sub   r0, r4, #1               @ max taken iterations = r0 - 1 (last one leaves r0=1 -> subs->0, not taken)
    mov   r1, #0                   @ count taken iterations while budget >= 0
1:  add   r1, r1, #1
    sub   r12, r12, #5
    cmp   r12, #0
    blt   2f                       @ budget went negative at check point: stop and TH_SELF
    cmp   r1, r0
    blt   1b
2:  sub   r4, r4, r1
    add   r2, r1, r1, lsl #1       @ r1 * 3
    add   r5, r5, r2
    cmp   r4, #1
    ble   3f                       @ reached r4 == 1; let TH_SELF run final pass or stop at check point
    msr   cpsr_f, r3
    cmp   r4, #0                   @ GT flags matching last subs
    .word TH_SELF
3:  msr   cpsr_f, r3
    cmp   r4, #0                   @ GT flags (r4 == 1 > 0)
    .word TH_SELF
9:  msr   cpsr_f, r3
syn_host_loop_end:

@ ---- Guest 3: syn_guard (8 words, nguest=8, nwatch=8, dis_pos=2, any_lo=(1<<5), TF_DEV, JSDK_DMA) ----
    .global syn_guest_guard, syn_guest_guard_end
syn_guest_guard:
    stmfd sp!, {r4, r5, r6, lr}    @ word 0: 0xE92D4070 (bloom=1)
    mov   r4, r0                   @ word 1
    bl    syn_guest_guard          @ word 2: placeholder patched in guest RAM to bl syn_callee (dis_pos=2)
    add   r0, r0, r4               @ word 3
    mov   r5, r1                   @ word 4
    bl    syn_guest_guard          @ word 5: placeholder patched in guest RAM to bl syn_tail (any_lo bit 5)
    ldmfd sp!, {r4, r5, r6, pc}    @ word 6
    mov   r0, r0                   @ word 7: extra watched word
syn_guest_guard_end:

    .global syn_host_guard, syn_host_guard_end
syn_host_guard:
    mrs   r3, cpsr
    @ GUARD (same mechanism as jit_tpl_arm.S dma_a)
    ldr   r1, 81f
    ldr   r2, [r11, #JO_ESEEN]
    ldrb  r0, [r11, #JO_IOD]
    ldr   r1, [r1]
    ldr   lr, 82f
    cmp   r0, #0
    add   r1, r1, r2
    beq   9f
    cmp   r1, lr
    bne   8f
7:  cmp   r12, #16                 @ check points at bl syn_callee and its bx lr
    blt   9f
    @ STACK 16: check [sp-16, sp-4] in one fast page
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
    bic   r1, r1, #7
    add   r2, r1, r0
    str   r0, [r11, #52]           @ sp -= 16
    ldr   r0, [r11, #24]           @ guest r6
    stmia r2!, {r8, r9}            @ push guest r4, r5
    stmia r2, {r0, r10}            @ push guest r6, lr
    mov   r8, r4                   @ guest r4 = old r0
    add   r5, r4, #0x18            @ syn_callee: r1 = r0 + 0x18
    eor   r4, r5, #0x55
    add   r4, r4, #7               @ syn_callee: r0 = (r1 ^ 0x55) + 7
    add   r4, r4, r8               @ r0 += r4
    mov   r9, r5                   @ guest r5 = r1
    ldr   r10, 4f                  @ lr = pc + 24 (word 6)
    msr   cpsr_f, r3
    sub   r12, r12, #19            @ exact cycles through bl syn_tail
    .word TH_CALL | (5 << 16)
4:  .word TH_PC | 24
8:  str   r3, [r11, #JO_HFLAGS]
    str   r12, [r11, #JO_BUDGET]
    adr   r1, 82f
    ldr   ip, 83f
    mov   r0, r11
    blx   ip
    ldr   r12, [r11, #JO_BUDGET]
    ldr   r3, [r11, #JO_HFLAGS]
    cmp   r0, #0
    bne   7b
    b     9f
81: .word TH_ADDR | TK_MEMO_GEN
82: .word TH_ZERO
    .word TH_DEST | (2 << 16)
83: .word TH_ADDR | TK_GUARD
9:  msr   cpsr_f, r3
syn_host_guard_end:

@ ---- Guest 4: syn_iox (10 words: 9 code + 1 lit, TF_DEV, JSDK_IRQ; tests TH_IOX + TK_W_IE + TK_W_IME) ----
    .global syn_guest_iox, syn_guest_iox_end
syn_guest_iox:
    ldr   r3, .Liox_ime            @ word 0: 0xE59F301C (bloom=1)
    ldrh  r2, [r3]                 @ word 1: old IME
    mov   r1, #0                   @ word 2
    strh  r1, [r3]                 @ word 3: IME = 0
    ldr   r1, [r3, #8]             @ word 4: old IE
    str   r0, [r3, #8]             @ word 5: IE = r0
    strh  r2, [r3]                 @ word 6: IME = old IME
    mov   r0, r1                   @ word 7: return old IE
    bx    lr                       @ word 8
.Liox_ime:
    .word 0x04000208               @ word 9: literal
syn_guest_iox_end:

    .global syn_host_iox, syn_host_iox_end
syn_host_iox:
    mrs   r3, cpsr
    ldrb  r0, [r11, #JO_IOD]
    cmp   r0, #0
    beq   9f
    ldr   r2, [r11, #JO_IMEP]
    ldr   r0, [r11, #JO_IEP]
    mov   r1, #0
    ldrb  r6, [r2]                 @ guest r2 = old IME
    strb  r1, [r2]                 @ IME = 0
    ldr   r5, [r0]                 @ guest r1 = old IE
    mov   r1, r4                   @ new IE value
    mov   r2, #4                   @ pending cycles - 1 at str r0, [r3, #8]
    ldr   r0, 10f
    .word TH_IOX
    mrs   r3, cpsr
    mov   r4, r5                   @ guest r0 = old IE
    mov   r7, #0x04000000
    orr   r7, r7, #0x208           @ guest r3 = 0x04000208
    mov   r1, r6
    mov   r2, #5                   @ pending cycles - 1 at strh r2, [r3]
    ldr   r0, 11f
    .word TH_IOX
    mov   r0, r10
    sub   r12, r12, #11            @ exact cycles (verified against A & C)
    .word TH_IND, 0
10: .word TH_ADDR | TK_W_IE
11: .word TH_ADDR | TK_W_IME
9:  msr   cpsr_f, r3
syn_host_iox_end:
