@ Whole NitroSDK routines as templates (EXP-0117, sdkleaf). jit_tpl.c copies one into the block that starts at the
@ routine's first word when its words match the 128-bit hash here; the block's own translation follows it.
@ A template first makes sure that everything it is going to do is the ordinary case (the pages it touches are fast, the
@ registers are the ones it knows, no slice can end inside it) and changes nothing until then: anything else goes to
@ label 9, the flags back, and on into the translation, which does the routine as it always did. So a template needs no
@ slow path of its own. What it does then is what the routine's translation would have left: guest memory (the words
@ pushed too), registers, flags, the devices' fields, Core::globalCycles = the time of the last I/O access, and the budget
@ less the routine's cycles, which are constants here (NooDS's; tests/suites/jit_tpl compares every one).
@ In a template: r4-r9 guest r0-r5, r10 guest lr, r11 the CPU's state, r12 the budget; r0-r3 and lr are free, r3 mostly
@ holds the guest's flags. The marker words are in jit_tpl.h. The block is copied: nothing here may be reached by address.
#include "jit_offsets.h"
#include "jit_config.h"
#include "jit_tpl.h"
#define NZCVQ 0xF8000000

    .syntax unified
    .arch armv5te
    .arm
    .section .coldend, "ax", %progbits
    .balign 4

@ ---- fast ARM loop for MIi_CpuSend32 (jit_tpl_gxsend_arm) ----
@ uint32_t jit_tpl_gxsend_arm(interp_cpu_t *st, const uint32_t *p, uint32_t bytes, uint32_t guest)
@ Hot fast path is packed into ~12 contiguous 32-byte cache lines; cold gxPending and slow-word paths lie after .Lgx_ret.
@ Offsets of interp_cpu_t::core, Gpu3D fields, and Entry are verified by static_assert in jit_tpl_dev.cpp.
    .balign 32
    .global jit_tpl_gxsend_arm
    .type jit_tpl_gxsend_arm, %function
jit_tpl_gxsend_arm:
    push  {r4-r11, lr}
    mov   r3, r3, lsl #18
    mov   r3, r3, lsr #18          @ guest & 0x3FFF
    rsb   r3, r3, #0x4000          @ 0x4000 - (guest & 0x3FFF)
    add   r2, r2, #3
    mov   r2, r2, lsr #2           @ n = (bytes + 3) >> 2
    cmp   r2, r3, lsr #2           @ page = (0x4000 - (guest & 0x3FFF)) >> 2
    movhi r2, r3, lsr #2
    sub   sp, sp, #28              @ 36 (push) + 28 = 64 bytes (8-byte AAPCS aligned)
    ldr   r3, [r0, #140]           @ st->core (verified by static_assert)
    ldr   r9, .Lgx_gstate_off
    add   r5, r1, r2, lsl #2       @ end = p + n
    str   r0, [sp, #0]             @ st
    add   r9, r3, r9               @ g_state = &core->gpu3D.state
    str   r1, [sp, #4]             @ p
    str   r9, [sp, #8]             @ g_state
    mov   r4, r1                   @ q = p
    ldr   r6, [r0, #JO_BUDGET]     @ bud
.Lgx_top:
    cmp   r6, #0
    blt   .Lgx_slow
    ldr   r9, [sp, #8]             @ g_state
    ldrb  r0, [r9, #13]            @ geomFlags
    ldrb  r1, [r9, #-134]          @ gxqOpen
    tst   r0, #1
    cmpeq r1, #0
    bne   .Lgx_slow
    ldr   r0, .Lgx_prof
    ldr   r0, [r0]
    cmp   r0, #0
    bne   .Lgx_slow
    ldr   r0, [r9, #0]             @ state
    ldr   r7, [r9, #28]            @ fifo.count
    ldr   r8, [r9, #32]            @ pipeSize
    cmp   r0, #0
    beq   .Lgx_slow
    cmp   r7, r8
    bls   .Lgx_slow                @ fifo.count <= pipeSize
    ldrb  r0, [r9, #-135]          @ gxPending
    mov   r1, #256                 @ qlim + 1 = 256
    cmp   r0, #0
    bne   .Lgx_pending
.Lgx_setup:
    add   r8, r8, r1               @ slim = pipeSize + qlim + 1
    cmp   r8, #512
    movhs r8, #512
    ldr   r0, [r9, #24]            @ h = fifo.head
    ldr   r10, [r9, #16]           @ buf = fifo.buf
    ldr   r11, [r9, #20]           @ cap = fifo.cap
    add   r7, r0, r7               @ idx = h + count
    add   r8, r0, r8               @ ilim = h + slim
    sub   r11, r11, #1             @ capm = cap - 1
    str   r4, [sp, #12]            @ q0
    str   r7, [sp, #16]            @ idx0
    str   r0, [sp, #20]            @ h
    ldrb  r0, [r9, #12]            @ cnt = gxFifoCount
    ldr   r9, [r9, #4]             @ packed = gxFifo
    ldr   r3, .Lgx_pcounts
    and   r1, r9, #0xFF            @ cmd = packed & 0xFF
    cmp   r1, #0x12
    cmpne r1, #0x70
    movhs ip, #0
    ldrblo ip, [r3, r1]            @ pc = fastCounts[cmd]
    subs  r2, ip, r0               @ rem = pc - cnt
    movle r2, #0
.Lgx_loop:
    cmp   r4, r5                   @ q == end?
    beq   .Lgx_flush
    cmp   r6, #0                   @ bud < 0?
    blt   .Lgx_flush
    cmp   r7, r8                   @ idx >= ilim?
    bhs   .Lgx_flush
    ldr   r0, [r4]                 @ w = *q
    subs  r2, r2, #1               @ rem--
    ble   .Lgx_not_mid
    and   lr, r7, r11              @ idx & capm
    add   lr, r10, lr, lsl #3      @ &buf[idx & capm]
    strb  r1, [lr]                 @ e.command = cmd
    str   r0, [lr, #4]             @ e.param = w
    add   r7, r7, #1               @ idx++
    add   r4, r4, #4               @ q++
    sub   r6, r6, #7               @ bud -= 7
    b     .Lgx_loop
.Lgx_not_mid:
    bne   .Lgx_cmd                 @ rem was 0 (now -1)
    movs  r2, r9, lsr #8           @ next = packed >> 8
    beq   .Lgx_push_last
    and   lr, r2, #0xFF
    ldrb  lr, [r3, lr]             @ paramCounts[next & 0xFF]
    cmp   lr, #0
    moveq r2, #1                   @ restore rem = 1 before flush
    beq   .Lgx_flush
.Lgx_push_last:
    and   lr, r7, r11
    add   lr, r10, lr, lsl #3
    strb  r1, [lr]
    str   r0, [lr, #4]
    add   r7, r7, #1
    add   r4, r4, #4
    sub   r6, r6, #7
    mov   r9, r2                   @ packed = next
    and   r1, r9, #0xFF
    cmp   r1, #0x12
    cmpne r1, #0x70
    movhs r2, #0
    ldrblo r2, [r3, r1]
    mov   ip, r2                   @ pc = rem
    b     .Lgx_loop
.Lgx_cmd:
    mov   r2, #0                   @ restore rem = 0
    cmp   r9, #0                   @ packed == 0?
    bne   .Lgx_flush
    and   r1, r0, #0xFF            @ c0 = w & 0xFF
    ldrb  lr, [r3, r1]             @ p0 = paramCounts[c0]
    cmp   lr, #0
    beq   .Lgx_flush
    mov   r9, r0                   @ packed = w
    cmp   r1, #0x12
    cmpne r1, #0x70
    movhs r2, #0
    movlo r2, lr
    mov   ip, r2                   @ pc = rem
    add   r4, r4, #4
    sub   r6, r6, #7
    b     .Lgx_loop
.Lgx_flush:
    ldr   r0, [sp, #12]            @ q0
    cmp   r4, r0
    beq   .Lgx_slow
    ldr   r3, [sp, #8]             @ g_state
    sub   r0, ip, r2               @ gxFifoCount = pc - rem
    str   r9, [r3, #4]             @ g.gxFifo = packed
    strb  r0, [r3, #12]            @ g.gxFifoCount
    ldr   r0, [sp, #16]            @ idx0
    cmp   r7, r0
    beq   .Lgx_chk_done
    ldr   r0, [sp, #20]            @ h
    ldr   r1, [r3, #32]            @ pipeSize
    sub   r0, r7, r0               @ nsz = idx - h
    str   r0, [r3, #28]            @ g.fifo.count
    sub   r0, r0, r1               @ qd = nsz - pipeSize
    ldr   r1, [r3, #8]             @ stat = g.gxStat
    bic   r1, r1, #0x05F00000      @ clear bits 26, 24..20
    bic   r1, r1, #0x000F0000      @ clear bits 19..16
    orr   r1, r1, r0, lsl #16
    cmp   r0, #128
    bichs r1, r1, #0x02000000      @ clear BIT(25) if qd >= 128
    str   r1, [r3, #8]             @ g.gxStat
.Lgx_chk_done:
    cmp   r4, r5
    beq   .Lgx_fast_done
    cmp   r6, #0
    bge   .Lgx_slow
.Lgx_fast_done:
    ldr   r0, [sp, #0]             @ st
    ldr   r1, [r0, #JO_LIM]
    ldr   r2, [r0, #JO_GCYCLES]
    sub   r1, r1, r6               @ lim - bud
    sub   r1, r1, #5               @ lim - (bud + 7) + 3 - 1
    str   r1, [r2]
    str   r6, [r0, #JO_BUDGET]
.Lgx_ret:
    ldr   r1, [r4, #-4]            @ last word
    ldr   r2, [sp, #4]             @ p
    str   r1, [r0, #8]             @ st->r[2]
    sub   r0, r4, r2
    mov   r0, r0, lsr #2
    add   sp, sp, #28
    pop   {r4-r11, pc}
@ cold paths (after .Lgx_ret so hot path stays contiguous)
.Lgx_pending:
    ldrb  r0, [r9, #-136]          @ gxFast
    mov   r1, #191                 @ qlim + 1 = 191
    cmp   r0, #1
    beq   .Lgx_slow
    ldr   r0, [r9, #8]             @ gxStat
    tst   r0, #0xC0000000
    beq   .Lgx_setup
    ldr   r0, [sp, #0]             @ st
    ldr   r0, [r0, #JO_IEP]
    ldr   r0, [r0]                 @ readIe()
    tst   r0, #0x00200000          @ BIT(21)
    beq   .Lgx_setup
.Lgx_slow:
    ldr   r0, [sp, #0]             @ st
    ldr   r1, [r4], #4             @ w = *q++
    str   r6, [r0, #JO_BUDGET]
    bl    jit_tpl_gxsend_slow
    ldr   r0, [sp, #0]             @ st
    ldr   r6, [r0, #JO_BUDGET]
    cmp   r4, r5
    beq   .Lgx_ret
    cmp   r6, #0
    bge   .Lgx_top
    b     .Lgx_ret
.Lgx_gstate_off:
    .word 0x000F21A8
.Lgx_prof:
    .word prof_clock
.Lgx_pcounts:
    .word _ZN5Gpu3D11paramCountsE

@ an entry: {nguest, nwatch, nhost, JSDK_* bit, TF_*, dis_pos} as halfwords, {any_lo, any_hi} wildcard mask,
@           {h0, h1, h2, h3} 128-bit hash of non-wildcard guest words, then nhost host ARM words
.macro TPL name, nguest, nwatch, bit, flags, dis_pos, any_lo, any_hi, h0, h1, h2, h3
    .global jit_tplw_\name
    .type jit_tplw_\name, %object
jit_tplw_\name:
    .hword \nguest, \nwatch, (.L\name\()_e - .L\name\()_h) / 4, \bit, \flags, \dis_pos
    .word \any_lo, \any_hi, \h0, \h1, \h2, \h3
.L\name\()_h:
.endm
.macro ENDT name
.L\name\()_e:
.endm
.macro RET cycles                  @ bx r0 with the budget less the routine's cycles
    sub   r12, r12, #\cycles
    .word TH_IND, 0
.endm
.macro GTIME a, b, time            @ Core::globalCycles = the time of an access `time` + 1 cycles after the block's start
    ldr   \a, [r11, #JO_LIM]
    ldr   \b, [r11, #JO_GCYCLES]
    sub   \a, \a, r12
    add   \a, \a, #\time
    str   \a, [\b]
.endm
.macro DECLINE
9:  msr   cpsr_f, r3
.endm

@ sp - \bytes to sp - 4: whole words of one 16 KB page that is fast both ways (r0 = the lowest address, r1 = what to add to
@ it for its host address), else 9. r2, lr lost
.macro STACK bytes
    ldr   r2, [r11, #52]
    ldr   r1, [r11, #JO_TLB]
    sub   r0, r2, #\bytes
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
.endm

@ ---- the interrupt-mask leaves (JSDK_IRQ): OS_EnableIrqMask, OS_DisableIrqMask, OS_SetIrqMask, OS_ResetRequestIrqMask ----
@     old = IME; IME = 0; x = REG; REG = x | m, x & ~m or m; IME = old; return x
@ IME is 0 at the REG store, so that store can schedule nothing and the two IME stores leave IME as it was: what is left
@ is REG itself and the interrupt that the last IME store lets in. That one is rare (it needs IME on, I clear and a request
@ already waiting): the translation does it. IE keeps its bit 7 (writeIe's mask). GXFIFO's bit 21 is the devices' business:
@ enabling it settles batched commands and acknowledging it raises it again while GXSTAT's condition holds (writeIe,
@ writeIrf, gxIrqLevel). With nothing batched the first is nothing and the second is one test of GXSTAT; with something, the
@ two functions are called as the routine's stores call them (label 8).
@ -> ne: commands wait in a batch or in the open stage (its pointer is at 0x104 past a 512-byte boundary while it is empty)
.macro GXWAIT a, b, dir=f
    ldr   \b, 6\dir
    ldr   \a, 5\dir
    ldrb  \b, [\b]
    ldrb  \a, [\a]
    cmp   \b, #0
    ldrne \b, [r11, #JO_GXQ]
    movne \b, \b, lsl #23
    eorne \b, \b, #0x82000000
    orrs  \a, \a, \b
.endm
.macro MASKIE op, have=0           @ lr = the new IE, r1 = the old IME; r4 = x (have: r3 = the flags already)
  .if \have == 0
    mrs   r3, cpsr
  .endif
    ldrb  r0, [r11, #JO_IOD]
    ldr   r2, [r11, #JO_IEP]
    cmp   r0, #0
    ldr   r0, [r2]                 @ x
    beq   9f
  .ifc \op, or
    bic   lr, r4, #0x80
    orr   lr, lr, r0
  .endif
  .ifc \op, andn
    bic   lr, r4, #0x80
    bic   lr, r0, lr
  .endif
  .ifc \op, set
    eor   lr, r4, r0
    and   lr, lr, #0x80
    eor   lr, lr, r4
  .endif
    tst   lr, #0x200000
    ldrne r1, 5f
    ldrbne r1, [r1]
    cmpne r1, #0                   @ (bit 21 clear: Z is set already)
    bne   8f
    MASKEND 0
.endm
.macro MASKIF                      @ the acknowledge: GXFIFO's bit comes back at once while its condition holds
    mrs   r3, cpsr
    ldrb  r0, [r11, #JO_IOD]
    ldr   r2, [r11, #JO_IEP]
    cmp   r0, #0
    ldr   r0, [r2, #JIT_IEP_IF]    @ x
    beq   9f
    bic   lr, r0, r4
    tst   r4, #0x200000
    beq   3f
    GXWAIT r0, r1
    ldreq r0, 7f
    bne   8f
    ldr   r0, [r0]                 @ GXSTAT: bits 30-31 = when (1 under half full, bit 25; 2 empty, bit 26)
    cmp   r0, #0xC0000000
    and   r0, r0, r0, lsr #5
    bcs   9f
    tst   r0, #0x06000000
    orrne lr, lr, #0x200000
3:  MASKEND JIT_IEP_IF
.endm
.macro MASKEND reg                 @ the last IME store lets nothing in, or 9; then REG, r4 = x
    ldr   r1, [r11, #JO_IMEP]
    ldr   r0, [r2, #JIT_IEP_IF - \reg]   @ the other of IE and IF
    ldrb  r1, [r1]                 @ the old IME, 0 or 1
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
.macro MASKCALL op, reg, treg, time   @ label 8: REG's store and the last IME store through their functions
8:  ldr   r2, [r11, #JO_IMEP]
    ldr   r0, [r11, #JO_IEP]
    mov   r1, #0
    ldrb  r7, [r2]                 @ (guest r1 and r3: the routine writes both)
    strb  r1, [r2]
    ldr   r5, [r0, #\reg]          @ x
  .ifc \op, or
    orr   r1, r5, r4
  .endif
  .ifc \op, andn
    bic   r1, r5, r4
  .endif
  .ifc \op, set
    mov   r1, r4
  .endif
    mov   r2, #\treg
    ldr   r0, 10f
    .word TH_IOX
    mrs   r3, cpsr
    mov   r4, r5
    movs  r1, r7
    beq   4b
    mov   r2, #\time
    ldr   r0, 11f
    .word TH_IOX
    mrs   r3, cpsr
    mov   r1, r7
    b     4b
  .if \reg
10: .word TH_ADDR | TK_W_IF
  .else
10: .word TH_ADDR | TK_W_IE
  .endif
11: .word TH_ADDR | TK_W_IME
.endm
.macro MASKRET op, reg, treg, time, cycles   @ the times of REG's store and of the last IME store
    GTIME r0, r2, \time
    msr   cpsr_f, r3
    mov   r0, r10
    RET   \cycles
5:  .word TH_ADDR | TK_GXPENDING
  .if \reg
6:  .word TH_ADDR | TK_GXQOPEN
7:  .word TH_ADDR | TK_GXSTAT
  .endif
    MASKCALL \op, \reg, \treg, \time
    DECLINE
.endm
.macro IMEA r                      @ 0x04000208
    mov   \r, #0x04000000
    orr   \r, \r, #0x208
.endm

@ layout A (Pokemon Platinum's SDK): IE at [IME, #8], IF at [IME, #12]
    TPL   ie_or_a, 12, 12, 1, TF_DEV, TPL_DIS_NONE, 0x00000000, 0x00000000, 0x893261BC, 0xA3414945, 0xDFFD4F5F, 0xF6E63594
    MASKIE or
    mov   r5, r4
    mov   r6, r1
    IMEA  r7
    MASKRET or, 0, 5, 8, 13
    ENDT  ie_or_a
    TPL   ie_andn_a, 12, 12, 1, TF_DEV, TPL_DIS_NONE, 0x00000000, 0x00000000, 0x8282FE79, 0x914DF8DA, 0xC43C41B3, 0xB423891D
    MASKIE andn
    mov   r7, r1
    mov   r5, #0                   @ (IME read back while it was 0)
    IMEA  r0
    mov   r6, #0
    str   r0, [r11, #48]
    MASKRET andn, 0, 6, 8, 13
    ENDT  ie_andn_a
    TPL   ie_set_a, 11, 11, 1, TF_DEV, TPL_DIS_NONE, 0x00000000, 0x00000000, 0x334C1758, 0x88CE3342, 0xAC2998EE, 0xEA292C51
    MASKIE set
    mov   r5, r4
    mov   r6, r1
    IMEA  r7
    MASKRET set, 0, 4, 7, 12
    ENDT  ie_set_a
    TPL   if_ack_a, 11, 11, 1, TF_DEV, TPL_DIS_NONE, 0x00000000, 0x00000000, 0xC2FDBBEF, 0x6C6140A9, 0xF031DDDD, 0xDF4D2B23
    MASKIF
    mov   r5, r4
    mov   r6, r1
    IMEA  r7
    MASKRET set, JIT_IEP_IF, 4, 7, 12
    ENDT  if_ack_a
@ layout B (New Super Mario Bros., Mario Kart DS and four more): REG's address in a second literal
    TPL   ie_or_b, 14, 14, 1, TF_DEV, TPL_DIS_NONE, 0x00000000, 0x00000000, 0x295BF4CE, 0x1279EDD0, 0x20A0F6FA, 0x8FEFFEF3
    MASKIE or
    mov   r7, r1
    IMEA  r0
    mov   r5, r4
    str   r0, [r11, #48]
    add   r6, r0, #8
    MASKRET or, 0, 6, 9, 14
    ENDT  ie_or_b
    TPL   ie_set_b, 13, 13, 1, TF_DEV, TPL_DIS_NONE, 0x00000000, 0x00000000, 0xB387E708, 0xB04CE1F1, 0x0DA4A62A, 0xAD4AAC4F
    MASKIE set
    mov   r7, r1
    IMEA  r0
    mov   r5, r4
    str   r0, [r11, #48]
    add   r6, r0, #8
    MASKRET set, 0, 5, 8, 13
    ENDT  ie_set_b
    TPL   if_ack_b, 13, 13, 1, TF_DEV, TPL_DIS_NONE, 0x00000000, 0x00000000, 0x85E7C34F, 0xBF860A8A, 0xEF4A7440, 0x1B6AA537
    MASKIF
    mov   r7, r1
    IMEA  r0
    mov   r5, r4
    str   r0, [r11, #48]
    add   r6, r0, #12
    MASKRET set, JIT_IEP_IF, 5, 8, 13
    ENDT  if_ack_b
@ layout B's OS_DisableIrqMask saves lr, though it calls nothing: the word it pushes stays in memory below sp
    TPL   ie_andn_b, 18, 18, 1, TF_DEV, TPL_DIS_NONE, 0x00000000, 0x00000000, 0x2435E668, 0x28168E22, 0x2465821C, 0xFCB321AC
    mrs   r3, cpsr
    STACK 4
    MASKIE andn, 1
    str   r1, [r11, #48]           @ ip = the old IME
    ldr   r0, [r11, #52]
    ldr   r1, [r11, #JO_TLB]
    sub   r0, r0, #4
    mov   r2, r0, lsr #14
    ldr   r1, [r1, r2, lsl #2]
    mov   r5, #0                   @ (IME read back while it was 0)
    bic   r1, r1, #7
    IMEA  r6
    str   r10, [r1, r0]
    add   r6, r6, #8
    mov   r7, #0
    MASKRET andn, 0, 10, 12, 20
    ENDT  ie_andn_b

@ ---- OS_DisableInterrupts, OS_RestoreInterrupts (JSDK_CPSR) ----
@ An mrs and an msr each end a block, so either leaf runs as three blocks and a call of stub_msrcf without this. IME / IE /
@ IF are read where stub_msrcf reads them, so neither the I/O map nor GBA mode matters (no TF_DEV).
    TPL   cpsr_dis, 5, 5, 8, TF_ALL, TPL_DIS_NONE, 0x00000000, 0x00000000, 0x8AA67F73, 0xBC48FEAD, 0xDCD3074D, 0x62B4E86F
    ldr   r0, [r11, #JO_LIM]
    ldr   r1, [r11, #JO_CPSR]
    ldr   r2, [r11, #JO_GCYCLES]
    sub   r0, r0, r12
    add   r0, r0, #2               @ the msr's pending cycles - 1
    str   r0, [r2]
    mrs   r3, cpsr
    ldr   r2, [r11, #JO_NOODS_CPSR]
    and   r4, r1, #0x80            @ guest r0 = the old I
    and   r3, r3, #NZCVQ
    bic   r5, r1, #NZCVQ
    orr   r1, r1, #0x80
    orr   r5, r5, r3
    str   r1, [r11, #JO_CPSR]
    orr   r5, r5, #0x80            @ guest r1 = the CPSR with I
    mov   r0, r10
    str   r1, [r2]
    RET   8
    ENDT  cpsr_dis
    TPL   cpsr_res, 6, 6, 8, 0, TPL_DIS_NONE, 0x00000000, 0x00000000, 0xAA19D1F8, 0x6ED8084F, 0xB083B562, 0x04B47DDC
    mrs   r3, cpsr
    bics  r0, r4, #0x80
    bne   9f                       @ another value would change more than I: the leaf's translation
    ldr   r0, [r11, #JO_LIM]
    ldr   r1, [r11, #JO_CPSR]
    ldr   r2, [r11, #JO_GCYCLES]
    sub   r0, r0, r12
    add   r0, r0, #3               @ the msr's pending cycles - 1
    str   r0, [r2]
    ldr   r2, [r11, #JO_NOODS_CPSR]
    and   r0, r3, #NZCVQ
    bic   r5, r1, #NZCVQ
    bic   r1, r1, #0x80
    orr   r5, r5, r0               @ guest r1 = the old CPSR
    orr   r1, r1, r4
    bic   r6, r5, #0x80
    str   r1, [r11, #JO_CPSR]
    orr   r6, r6, r4               @ guest r2 = the new one
    str   r1, [r2]
    cmp   r4, #0
    and   r4, r5, #0x80            @ guest r0 = the old I
    bne   1f                       @ I still set: no interrupt can be due
    ldr   r0, [r11, #JO_IMEP]
    ldr   r1, [r11, #JO_IEP]
    ldrb  r0, [r0]
    cmp   r0, #0
    beq   1f                       @ IME off
    ldmia r1, {r0, r2}             @ ie, irf
    tst   r0, r2
    beq   1f
    ldr   r0, 2f                   @ an enabled request is waiting: NooDS schedules its interrupt here
    mov   r2, #3
    .word TH_IOX               @ the call, the budget derived again, the flags back from r3
    b     3f
2:  .word TH_ADDR | TK_IRQ_CHECK
1:  msr   cpsr_f, r3
3:  mov   r0, r10
    RET   9
    DECLINE
    ENDT  cpsr_res

@ ---- MI_DmaSetParams (JSDK_DMA) ----
@     OS_DisableInterrupts(); SAD, DAD, CNT of channel r0 = r1, r2, r3; OS_RestoreInterrupts(); return
@ up to the call of OS_RestoreInterrupts, where the template ends as the routine's bl does: the CNT store starts a transfer
@ in most calls, and its event ends the slice there or a cycle or two on. OS_DisableInterrupts lies in another page, which
@ the block does not watch: the guard compares its words again whenever ARM9 code has been dropped or the map has changed
@ since the last time (nds_memo_gen + the epoch). SAD and DAD are fields; CNT is Dma::writeDmaCnt, called as stub_io_x
@ calls a register's function.
.macro GUARD                       @ 9 when the direct I/O path is off; 8 when the guard has to look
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
7:
.endm
.macro GUARDEND word
8:  str   r3, [r11, #JO_HFLAGS]
    str   r12, [r11, #JO_BUDGET]
    adr   r1, 82f
    ldr   ip, 83f
    mov   r0, r11
    blx   ip                       @ 1 = the callee is the leaf still (and 82 = the sum it saw)
    ldr   r12, [r11, #JO_BUDGET]
    ldr   r3, [r11, #JO_HFLAGS]
    cmp   r0, #0
    bne   7b
    b     9f
81: .word TH_ADDR | TK_MEMO_GEN
82: .word TH_ZERO                  @ (written by jit_tpl_guard)
    .word TH_DEST | \word << 16
83: .word TH_ADDR | TK_GUARD
.endm
    TPL   dma_a, 15, 15, 16, TF_DEV, 5, 0x00004000, 0x00000000, 0x5890B72C, 0x91E0EEC5, 0x01D2062F, 0xCCF12D72
    mrs   r3, cpsr
    GUARD
    cmp   r12, #21                 @ the check points before the stores: the bl (13) and its return (21)
    blt   9f
    cmp   r4, #3
    bhi   9f
    STACK 24
    add   r2, r1, r0
    str   r0, [r11, #52]
    stmia r2!, {r7, r8, r9}        @ r3-r7, lr
    ldr   r0, [r11, #24]
    ldr   r1, [r11, #28]
    stmia r2, {r0, r1, r10}
    ldr   lr, [r11, #JO_CPSR]
    ldr   r1, [r11, #JO_NOODS_CPSR]
    str   r5, [r11, #24]           @ r6 = the source
    orr   r0, lr, #0x80            @ OS_DisableInterrupts
    str   r4, [r11, #28]           @ r7 = the channel
    str   r0, [r11, #JO_CPSR]
    str   r0, [r1]
    ldr   r2, 1f
    bic   r0, r5, #0xF0000000
    bic   r1, r6, #0xF0000000
    str   r0, [r2, r4, lsl #2]!    @ SAD
    mov   r9, r6                   @ r5 = the destination
    str   r1, [r2, #16]            @ DAD
    mov   r8, r7                   @ r4 = the control word
    mov   r1, r4
    and   r4, lr, #0x80            @ r0 = the old I
    add   r0, r1, r1, lsl #1
    mov   r6, r0, lsl #2
    ldr   r0, [r11, #JO_LIM]
    add   r6, r6, #0x04000000      @ r2
    ldr   r2, [r11, #JO_GCYCLES]
    add   r5, r6, #0xB0            @ r1
    sub   r0, r0, r12
    str   r3, [r11, #JO_HFLAGS]
    add   r0, r0, #28
    str   r12, [r11, #JO_BUDGET]
    str   r0, [r2]
    mvn   r2, #0
    mov   r3, r8
    ldr   ip, 3f
    ldr   r0, 2f
    blx   ip                       @ Dma::writeDmaCnt(channel, ~0, CNT)
    ldr   r0, [r11, #JO_EV]        @ it may have scheduled: the budget again from min(dl, *ev)
    ldr   r1, [r11, #JO_DL]
    ldr   r2, [r11, #JO_LIM]
    ldr   r0, [r0]
    ldr   r12, [r11, #JO_BUDGET]
    ldr   r3, [r11, #JO_HFLAGS]
    cmp   r1, r0
    movhi r1, r0
    str   r1, [r11, #JO_LIM]
    sub   r1, r1, r2
    add   r12, r12, r1
    ldr   r10, 4f
    msr   cpsr_f, r3
    sub   r12, r12, #33
    .word TH_CALL | 14 << 16
1:  .word TH_ADDR | TK_DMASAD
2:  .word TH_ADDR | TK_DMA
3:  .word TH_ADDR | TK_DMACNT
4:  .word TH_PC | 60
    GUARDEND 5
    DECLINE
    ENDT  dma_a

@ ---- MIi_CpuCopy16 to OAM (JSDK_COPY) ----
@     for (i = 0; i < size; i += 2) *(u16 *) (dst + i) = *(u16 *) (src + i)
@ with every instruction of the loop under a branch of its own (16 cycles a halfword). Platinum writes a sprite's four affine
@ parameters with it, two halfwords a call. Each store is what jit_tk_w_oam16 does with no 2D line due.
    TPL   copy16, 13, 13, 32, TF_DEV, TPL_DIS_NONE, 0x00000000, 0x00000000, 0x5AB36DCA, 0xC6AC6240, 0x89F42384, 0x50906E9C
    mrs   r3, cpsr
    ldr   r0, 1f
    ldrb  r1, [r11, #JO_IOD]
    sub   r2, r5, #0x07000000      @ the offset in OAM
    ldrb  r0, [r0]
    cmp   r1, #0
    beq   9f
    cmp   r0, #0
    bne   9f                       @ a 2D line is due: it is drawn first
    cmp   r6, #0
    ble   9f
    orr   r0, r4, r5
    orr   r0, r0, r6
    add   r1, r2, r6
    tst   r0, #1
    bne   9f
    sub   r1, r1, #1
    cmp   r2, #0x800
    eorlo r1, r1, r2
    cmplo r1, #0x400               @ all in one engine's half
    bhs   9f
    mov   r1, r6, lsl #3
    add   r1, r1, #1               @ the time of the last check point in the loop
    cmp   r12, r1
    blt   9f
    ldr   r0, [r11, #JO_TLB]
    mov   lr, r4, lsr #14
    ldr   lr, [r0, lr, lsl #2]
    add   r0, r4, r6
    sub   r0, r0, #1
    eor   r0, r0, r4
    movs  r0, r0, lsr #14
    tsteq lr, #1
    bne   9f
    bic   lr, lr, #7
    ldr   r0, [r11, #JO_LIM]
    add   lr, lr, r4               @ the source
    sub   r0, r0, r12
    sub   r12, r12, r1
    add   r0, r0, r1
    ldr   r1, [r11, #JO_GCYCLES]
    sub   r0, r0, #9
    str   r0, [r1]                 @ the last store's time
    ldr   r0, 2f
    str   r12, [r11, #JO_BUDGET]
    add   r0, r0, r2               @ the destination
    mov   r1, r6
    mov   ip, #0                   @ the halfwords that change
4:  ldrh  r7, [lr], #2             @ r3 = the halfword
    ldrh  r2, [r0], #2
    cmp   r2, r7
    strhne r7, [r0, #-2]
    addne ip, ip, #1
    subs  r1, r1, #2
    bne   4b
    cmp   ip, #0
    beq   5f
    ldr   r0, 3f                   @ the engine's count of changes (g2d's sprite lists)
    and   r2, r5, #0x400
    ldr   r1, [r0, r2, lsr #8]!
    add   r1, r1, ip
    str   r1, [r0]
5:  ldr   r12, [r11, #JO_BUDGET]
    str   r6, [r11, #48]           @ ip = the size
    msr   cpsr_f, r3
    cmp   r6, r6                   @ (its last cmp ip, r2)
    mov   r0, r10
    RET   17
1:  .word TH_ADDR | TK_G2DDUE
2:  .word TH_ADDR | TK_OAM
3:  .word TH_ADDR | TK_OAMGEN
    DECLINE
    ENDT  copy16

@ ---- OS_SetIrqFunction, OS_GetIrqFunction (JSDK_IRQFN) ----
@ Loops over the 22 interrupts of the table. The GX command sender asks for GXFIFO's alone (bit 21, the last one: every pass
@ of the loop), so the whole call is one word of the table; any other mask is the translation's.
.macro WORDPAGE addr, bits, tmp, page   @ \page = what to add to \addr for its host address; 9 when not fast (\bits) or aligned
    ldr   \page, [r11, #JO_TLB]
    mov   \tmp, \addr, lsr #14
    ldr   \page, [\page, \tmp, lsl #2]
    tst   \addr, #3
    tsteq \page, #\bits
    bne   9f
    bic   \page, \page, #7
.endm
    TPL   setirq, 34, 34, 64, 0, TPL_DIS_NONE, 0x00000000, 0x00000003, 0xC8134D68, 0xFC423D0C, 0xDA02B2C7, 0x681BBA8C
    mrs   r3, cpsr
    cmp   r4, #0x200000
    bne   9f
    cmp   r12, #226                @ the loop's last check point
    blt   9f
    STACK 32
    add   lr, r1, r0               @ the eight words the routine pushes: r3-r9, lr
    ldr   r1, 3f
    sub   r2, r1, r0
    add   r0, r1, #84              @ the table's word 21
    add   r2, r2, #84
    cmp   r2, #32
    blo   9f                       @ (never: the table inside them)
    WORDPAGE r0, 2, r2, r1
    str   r5, [r1, r0]
    stmia lr!, {r7, r8, r9}
    ldr   r0, [r11, #24]
    ldr   r1, [r11, #28]
    ldr   r2, [r11, #32]
    stmia lr!, {r0, r1, r2}
    ldr   r0, [r11, #36]
    mov   r1, #1
    str   r1, [r11, #48]           @ ip
    stmia lr, {r0, r10}
    msr   cpsr_f, r3
    mov   r0, r10
    mov   r4, #0
    mov   r6, #12
    mov   r10, #0
    cmp   r4, r4                   @ (its last cmp r8, #22, equal)
    RET   260
3:  .word TH_WORD | 32 << 16
    DECLINE
    ENDT  setirq
    TPL   getirq, 35, 35, 64, 0, TPL_DIS_NONE, 0x00000000, 0x00000006, 0xFD5AD208, 0x8E01D12F, 0xA7D93FEC, 0xAC3A3E0E
    mrs   r3, cpsr
    cmp   r4, #0x200000
    bne   9f
    cmp   r12, #233                @ the loop's last check point
    blt   9f
    ldr   r0, 3f
    add   r0, r0, #84
    WORDPAGE r0, 1, r2, r1
    mov   r5, #21
    ldr   r4, [r1, r0]
    mov   r6, r0
    msr   cpsr_f, r3
    cmp   r5, #6                   @ (its last cmp)
    mov   r0, r10
    RET   251
3:  .word TH_WORD | 33 << 16
    DECLINE
    ENDT  getirq

@ ---- the SDK's interrupt handler (JSDK_IRQH), OS_IrqHandler ----
@     push lr; if (IME && (p = IE & IF)) { i = p's lowest bit; IF = 1 << i; lr = the exit below; goto table[i]; } return
@ The loop that finds the lowest bit passes once for each request that waits, 6 cycles a pass, and may stop after each but
@ the last (18 cycles: the first pass's end, less a pass). I is set in the handler, so the acknowledge schedules nothing;
@ GXFIFO's as in MASKIF. As Platinum has it: the layout of most other games was built too and gave nothing on Mario Kart DS
@ and New Super Mario Bros., and cost 0.16 to 0.34 ms on two held-out games (EXP-0117). MI_DmaSetParams' likewise.
    TPL   irq_a, 26, 26, 256, TF_DEV, TPL_DIS_NONE, 0x03000000, 0x00000000, 0x2F6F0E44, 0x7706ED08, 0x1EA4565C, 0x9DE8AC08
    mrs   r3, cpsr
    ldrb  r0, [r11, #JO_IOD]
    str   r12, [r11, #JO_BUDGET]
    ldr   r1, [r11, #JO_IMEP]
    ldr   r2, [r11, #JO_CPSR]
    cmp   r0, #0
    ldrb  r1, [r1]
    beq   9f
    tst   r2, #0x80
    cmpne r1, #0
    beq   9f
    STACK 4
    add   r2, r1, r0
    str   r2, [r11, #JO_ARG]       @ host &(sp - 4)
    ldr   r2, [r11, #JO_IEP]
    ldr   r0, [r2]
    ldr   r1, [r2, #JIT_IEP_IF]
    ands  r0, r0, r1               @ the requests
    sub   r1, r0, #1
    beq   9f
    tst   r0, r1
    bne   20f                      @ more than one
21: mov   lr, r0                   @ lowest set bit (1 << i)
    clz   r0, r0
    ldr   r1, 3f
    rsb   r0, r0, #31
    add   r0, r1, r0, lsl #2       @ the handler's word
    WORDPAGE r0, 1, r2, r1
    add   r0, r1, r0               @ host &table[i]
    ldr   r1, [r11, #JO_ARG]       @ host &(sp - 4)
    cmp   r0, r1
    beq   9f                       @ (never: [sp - 4] aliases &table[i])
    ldr   r4, [r0]                 @ r0 = the handler (all checks passed; r4-r7 free)
    ldr   r0, [r11, #52]
    sub   r0, r0, #4
    str   r10, [r1]
    str   r0, [r11, #52]
    ldr   r2, [r11, #JO_IEP]
    mov   r0, lr                   @ the lowest bit
    ldr   r6, [r2, #JIT_IEP_IF]    @ r2 = IF as it was
    tst   r0, #0x200000
    bic   lr, r6, r0
    bne   8f
2:  str   lr, [r2, #JIT_IEP_IF]
    GTIME r1, r2, 23
4:  clz   r5, r0
    mov   r1, #0x04000000
    orr   r1, r1, #0x210
    mov   r7, #0x80000000          @ r3
    str   r1, [r11, #48]           @ ip
    msr   cpsr_f, r3
    rsbs  r5, r5, #31
    ldr   r5, 3f                   @ r1 = the table
    ldr   r10, 1f                  @ lr = the exit
    mov   r0, r4
    RET   32
1:  .word TH_WORD | 25 << 16
3:  .word TH_WORD | 24 << 16
5:  .word TH_ADDR | TK_GXPENDING
6:  .word TH_ADDR | TK_GXQOPEN
7:  .word TH_ADDR | TK_GXSTAT
8:  GXWAIT r5, r7, b                @ GXFIFO's: as in MASKIF
    ldreq r5, 7b
    bne   10f
    ldr   r5, [r5]
    cmp   r5, #0xC0000000
    and   r5, r5, r5, lsr #5
    bcs   10f
    tst   r5, #0x06000000
    orrne lr, lr, #0x200000
    b     2b
10: mov   r7, r0
    mov   r1, r0
    mov   r2, #23
    ldr   r0, 11f
    .word TH_IOX
    mrs   r3, cpsr
    mov   r0, r7
    b     4b
11: .word TH_ADDR | TK_W_IF
20: rsb   r2, r0, #0
    and   r2, r2, r0
22: ands  r0, r0, r1               @ without its lowest
    subne r12, r12, #6
    subne r1, r0, #1
    bne   22b
    mov   r0, r2
    cmp   r12, #18
    bge   21b
9:  ldr   r12, [r11, #JO_BUDGET]
    msr   cpsr_f, r3
    ENDT  irq_a
@ its exit: no thread waits for the interrupt (the queue's word is 0) and none is to be switched to (the halfword is 0):
@ back to the BIOS. The words between the two tests, the wake-up loop, do not run then and are only watched, up to the
@ two literals behind the thread switch
    TPL   irqend_a, 26, 93, 256, 0, TPL_DIS_NONE, 0x000FFFC0, 0x00000000, 0xB423BF07, 0x43625B59, 0x2CE8AD64, 0x9A6EDB48
    mrs   r3, cpsr
    ldr   lr, [r11, #JO_TLB]
    ldr   r0, 1f
    mov   r2, r0, lsr #14
    ldr   r1, [lr, r2, lsl #2]
    tst   r0, #3
    tsteq r1, #1
    bne   9f
    bic   r1, r1, #7
    ldr   r0, [r1, r0]
    cmp   r0, #0
    ldr   r0, 2f
    bne   9f
    mov   r2, r0, lsr #14
    ldr   r1, [lr, r2, lsl #2]
    tst   r0, #3
    tsteq r1, #1
    bne   9f
    bic   r1, r1, #7
    ldrh  r2, [r1, r0]
    ldr   r0, [r11, #52]
    cmp   r2, #0
    bne   9f
    mov   r2, r0, lsr #14
    ldr   r1, [lr, r2, lsl #2]
    tst   r0, #3
    tsteq r1, #1
    bne   9f
    bic   r1, r1, #7
    ldr   r1, [r1, r0]             @ the return address
    ldr   r2, 2f
    add   r0, r0, #4
    str   r0, [r11, #52]
    str   r2, [r11, #48]           @ ip
    GTIME r0, r2, 13
    mov   r5, #0
    mov   r6, #1
    mov   r7, #0
    msr   cpsr_f, r3
    cmp   r5, r5                   @ (its last cmp, 0 with 0)
    mov   r0, r1
    RET   19
1:  .word TH_WORD | 91 << 16
2:  .word TH_WORD | 92 << 16
    DECLINE
    ENDT  irqend_a

@ ---- MIi_CpuSend32's loop with the word stage closed (JSDK_GXSEND) ----
@     while (r0 < ip) { r2 = *r0++; *GXFIFO = r2; }
@ jit_emit.c jit_send_emit does it where the engine records (the stage: Platinum); a game that draws every frame has none
@ (Mario Kart DS, New Super Mario Bros.). jit_tpl_gxsend_arm handles common ring pushes and command words in a
@ register-resident ARM loop and falls back to jit_tpl_gxsend_slow on slow/draining/skipping words. The block is the loop's head: with the budget used
@ up the slice ends there, as at the loop's blt.
    TPL   gxsend, 5, 5, 128, TF_DEV, TPL_DIS_NONE, 0x00000000, 0x00000000, 0x0AF94245, 0x2C197E32, 0x87BB4C98, 0x7109DA80
    mrs   r3, cpsr
    sub   r0, r5, #0x04000000
    ldrb  r1, [r11, #JO_IOD]
    ldr   r2, 4f
    cmp   r0, #0x400
    ldrbeq r2, [r2]
    bne   9f
    cmp   r1, #0
    beq   9f
    cmp   r2, #0
    ldr   r2, [r11, #48]
    bne   9f                       @ the stage is open: the translation's thunk stores into it
    cmp   r4, r2
    bge   9f
    WORDPAGE r4, 1, r0, r1
    sub   r2, r2, r4               @ the bytes left
    add   r1, r1, r4
    str   r3, [r11, #JO_HFLAGS]
    str   r12, [r11, #JO_BUDGET]
    mov   r3, r4
    ldr   ip, 3f
    mov   r0, r11
    blx   ip                       @ -> the words taken, at least 1; the budget; the last word in the state's r[2]
    ldr   r12, [r11, #JO_BUDGET]
    ldr   r3, [r11, #JO_HFLAGS]
    ldr   r1, [r11, #48]
    add   r4, r4, r0, lsl #2
    ldr   r6, [r11, #8]
    cmp   r12, #0
    blt   2f
    cmp   r4, r1
    blt   2f
    msr   cpsr_f, r3
    cmp   r4, r1                   @ the last pass
    mov   r0, r10
    RET   7
2:  msr   cpsr_f, r3
    sub   r0, r4, #4
    cmp   r0, r1                   @ (the flags of the pass before)
    .word TH_SELF
3:  .word TH_ADDR | TK_GXSEND
4:  .word TH_ADDR | TK_GXQOPEN
    DECLINE
    ENDT  gxsend

@ ---- the table: the hash of each routine's first two words (code_hash.h code_hash_head) and its entry; tools/code_hash.py makes the numbers ----
.macro ROW name, fhash
    .word \fhash, jit_tplw_\name - jit_tpl_index
.endm
    .global jit_tpl_index
    .type jit_tpl_index, %object
jit_tpl_index:
    ROW   cpsr_dis, 0xE159C430
    ROW   cpsr_res, 0x181196A3
    ROW   gxsend, 0xC20B26BD
    ROW   copy16, 0x6CE0E11A
    ROW   getirq, 0xE8111D2D
    ROW   ie_set_a, 0x7FA434E9
    ROW   if_ack_a, 0x7FA434E9
    ROW   ie_or_a, 0xA820AD57
    ROW   ie_andn_a, 0x09DD0EAE
    ROW   ie_set_b, 0xEE897005
    ROW   if_ack_b, 0xEE897005
    ROW   ie_or_b, 0xA8522E2E
    ROW   irqend_a, 0xF01B6161
    ROW   ie_andn_b, 0x0ADE5408
    ROW   irq_a, 0x217C4195
    ROW   dma_a, 0x47B62575
    ROW   setirq, 0x963CFD63
    .global jit_tpl_zero           @ (also what gxPending, gxqOpen and GXSTAT are to a template without the fast FIFO timing)
jit_tpl_zero:
    .word 0, 0
