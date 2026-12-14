@ irq_fast: the synthetic guests (irq_fast.c has their words: guest_words.h, made by mkguest.sh from this file).
@ The CPU under test (ARM9 at 0x02000000, or the ARM7 at 0x02380000 with CPU7) runs a thread that does not halt
@ (cases 1-5; case 6 halts by turns) while interrupts arrive; its handler, called by the HLE BIOS, acknowledges one
@ request an entry (the lowest), so a second request pending at the return is taken at once, and mixes where and when
@ it was entered into the data words: the interrupted CPSR, the return address, timer 2's counter, the count of the
@ thread's loop. The other CPU halts for good, or spins (OTHER_SPIN).
@   1 arm      an ARM loop in system mode; H-blank, timer 0 and timer 1 (the two overflow 4 cycles apart)
@   2 thumb    a Thumb loop in supervisor mode; the same sources
@   3 enable   the loop turns IME, IE's timer bit and CPSR's I off and on around stretches of work and writes IF
@   4 dma      the loop starts an immediate DMA with an interrupt at its end (the store, then the block's exit with
@              the transfer's event due); H-blank and timer 0 besides
@   5 modes    the loop goes through user, FIQ, IRQ, supervisor, abort, undefined and system mode, I clear in each
@   6 halt     the loop spins 40 times, then halts by the wait for interrupt (the ARM7: SWI Halt), by turns
@   7 frame    case 1 with the IRQ stack in main RAM (a DMA does not see the DTCM) and an H-blank DMA that writes the
@              entry count over the saved r12 of the interrupt frame; the handler mixes the saved r12 into its
@              history. It acknowledges a request only at every 4th entry, so entries follow returns back to
@              back, and leaves through a sled that moves the return's time by a cycle from entry to entry. Now
@              and then a transfer's event is queued and due by a return's end: it runs before the entry the
@              return's request causes, whose push then overwrites its word. An event that does not commute
@              with the entry: the entry may not be made at the return then
@   8 stacks   (dec05 irq2) case 1 with the IRQ stack moved by the handler from entry to entry (it copies its frame
@              and returns from the copy): a frame across two 16 KB pages of main RAM, one in main RAM, one in the
@              DTCM, one on the page of the code (a TLB page slow for stores): the entry leaf takes the second and
@              third, declines the first and the fourth (the general entry then)
    .arch armv5te
    .arm
    .text
.ifdef CPU7
    .equ  DATA, 0x02100400
.else
    .equ  DATA, 0x02100000             @ (not on a 16 KB page with code)
.endif
.ifdef OTHER
start_o:
.ifdef OTHER_SPIN
1:  add   r0, r0, #1
    b     1b
.else
    mov   r0, #0x04000000
    add   r0, r0, #0x200
    mov   r1, #0
    str   r1, [r0, #8]             @ IME = 0 (IE is 0 after the direct boot)
.ifdef OTHER7
1:  swi   0x060000                 @ Halt
.else
1:  mcr   p15, 0, r1, c7, c0, 4    @ wait for interrupt: never
.endif
    b     1b
.endif
.else
start:
.ifdef CPU7
    ldr   r1, =0x0380FF00
    adr   r2, handler
    str   r2, [r1, #0xFC]          @ the HLE BIOS's vector: 0x03FFFFFC (a mirror of 0x0380FFFC)
    msr   cpsr_c, #0xD2            @ IRQ mode
    ldr   sp, =0x0380FE00
    msr   cpsr_c, #0xD3            @ supervisor mode
    ldr   sp, =0x0380FC00
    msr   cpsr_c, #0xDF            @ system mode
    ldr   sp, =0x0380FA00
.else
    mov   r0, #0x03000000          @ the DTCM (direct boot: 16 KB at 0x03000000)
    add   r1, r0, #0x3F00
    adr   r2, handler
    str   r2, [r1, #0xFC]          @ the HLE BIOS's vector: DTCM + 0x3FFC
    msr   cpsr_c, #0xD2            @ IRQ mode
    add   sp, r0, #0x3F00
    add   sp, sp, #0x80
    msr   cpsr_c, #0xD3            @ supervisor mode
    add   sp, r0, #0x3D00
    msr   cpsr_c, #0xD1            @ FIQ mode
    add   sp, r0, #0x3C00
    msr   cpsr_c, #0xD7            @ abort mode
    add   sp, r0, #0x3B00
    msr   cpsr_c, #0xDB            @ undefined mode
    add   sp, r0, #0x3A00
    msr   cpsr_c, #0xDF            @ system mode
    add   sp, r0, #0x3E00
.endif
    mov   r3, #0x04000000
    add   r5, r3, #0x200
    ldr   r6, =DATA
    mov   r7, #0
    mov   r8, #0
    ldr   r4, =0x0080FFF7
    str   r4, [r3, #0x108]         @ timer 2: free running, 9 ticks a round, no interrupt (the handler reads it)
    ldr   r4, =0x00C0FC0F
    str   r4, [r3, #0x100]         @ timer 0: 1009 ticks a round, interrupt
.if CASE != 4
    str   r4, [r3, #0x104]         @ timer 1: the same, started one store later
.endif
.ifndef CPU7
    mov   r4, #0x10
    strh  r4, [r3, #4]             @ DISPSTAT: the H-blank interrupt
.endif
.if CASE == 7
    msr   cpsr_c, #0xD2            @ IRQ mode: its stack in main RAM, the frame at 0x0217FFE8
    ldr   sp, =0x02180000
    msr   cpsr_c, #0xDF
    add   r4, r6, #0xC8
    str   r4, [r3, #0xB0]          @ DMA0SAD: the entry count
    ldr   r4, =0x0217FFF8
    str   r4, [r3, #0xB4]          @ DMA0DAD: the frame's r12
    ldr   r4, =0x97400001          @ on, at H-blank, 32-bit, repeat, both addresses fixed, 1 word
    str   r4, [r3, #0xB8]
.endif
.if CASE == 4
    ldr   r4, =0x080A              @ IE = H-blank, timer 0, DMA 3
.else
    mov   r4, #0x1A                @ IE = H-blank, timer 0, timer 1
.endif
.ifdef CPU7
    bic   r4, r4, #2               @ (the ARM7: no H-blank request without its DISPSTAT bit)
.endif
    str   r4, [r5, #0x10]
    mov   r4, #1
    str   r4, [r5, #8]             @ IME = 1
.if CASE == 2
    msr   cpsr_c, #0x13            @ supervisor mode, interrupts on
    add   r4, r6, #0x80
    adr   r0, tloop + 1
    bx    r0
    .thumb
tloop:
    ldr   r0, [r4]
    add   r0, #1
    str   r0, [r4]
    add   r7, r7, r0
    lsl   r1, r0, #28
    bne   tloop                    @ 15 rounds of 16 in one block's loop, then a second block
    add   r7, #3
    b     tloop
    .arm
.elseif CASE == 3
    msr   cpsr_c, #0x1F
eloop:
    mov   r0, #0
    str   r0, [r5, #8]             @ IME = 0
    bl    work
    mov   r0, #1
    str   r0, [r5, #8]             @ IME = 1: a request made meanwhile is taken here
    add   r7, r7, #1
    ldr   r0, [r5, #0x10]
    bic   r1, r0, #8
    str   r1, [r5, #0x10]          @ IE without timer 0
    bl    work
    str   r0, [r5, #0x10]          @ IE with it again: here
    add   r7, r7, #2
    msr   cpsr_c, #0x9F            @ I set
    bl    work
    msr   cpsr_c, #0x1F            @ I clear: here
    add   r7, r7, #3
    tst   r7, #0x30
    moveq r0, #0x10
    streq r0, [r5, #0x14]          @ now and then the thread acknowledges timer 1 itself
    mov   r0, #0
    str   r0, [r5, #8]
    mov   r0, #1
    str   r0, [r5, #8]             @ IME off and on in one block
    ldr   r0, [r6, #0x80]
    add   r0, r0, #1
    str   r0, [r6, #0x80]
    b     eloop
work:
    mov   r2, #37
1:  subs  r2, r2, #1
    add   r7, r7, r2
    bne   1b
    bx    lr
.elseif CASE == 4
    msr   cpsr_c, #0x1F
dloop:
    add   r0, r6, #0x100
    str   r0, [r3, #0xD4]          @ DMA3SAD
    add   r0, r6, #0x200
    str   r0, [r3, #0xD8]          @ DMA3DAD
    ldr   r0, =0xC4000008          @ on, interrupt at the end, 32-bit, immediately, 8 words
    str   r7, [r6, #0x100]
    str   r0, [r3, #0xDC]          @ DMA3CNT: the transfer's event at + 1
    add   r7, r7, #1
    ldr   r0, [r6, #0x80]
    add   r0, r0, #1
    str   r0, [r6, #0x80]
    tst   r0, #7
    bne   dloop
    mov   r2, #50
1:  subs  r2, r2, #1
    bne   1b
    b     dloop
.elseif CASE == 5
mloop:
    msr   cpsr_c, #0x10            @ user mode (the last mode change the thread can make; so only once)
    bl    mwork
    swi   0x030000                 @ (a BIOS call from user mode: Sleep is not it; 0x03 = WaitByLoop, r0 loops)
    bl    mwork
uloop:
    ldr   r0, [r6, #0x80]
    add   r0, r0, #1
    str   r0, [r6, #0x80]
    add   r7, r7, r0, ror #3
    b     uloop
mwork:
    mov   r0, #20
    mov   r2, #29
1:  subs  r2, r2, #1
    add   r7, r7, r2
    bne   1b
    bx    lr
.elseif CASE == 6
    msr   cpsr_c, #0x1F
hloop:
    mov   r2, #40
1:  ldr   r0, [r6, #0x80]
    add   r0, r0, #1
    str   r0, [r6, #0x80]
    subs  r2, r2, #1
    bne   1b
.ifdef CPU7
    swi   0x060000                 @ Halt
.else
    mov   r0, #0
    mcr   p15, 0, r0, c7, c0, 4    @ wait for interrupt
.endif
    add   r7, r7, #1
    b     hloop
.else
    msr   cpsr_c, #0x1F            @ system mode, interrupts on
.ifdef PRIV                        @ (case 1 in each privileged mode: PRIV = the CPSR's low byte)
    msr   cpsr_c, #PRIV
.endif
spin:
    ldr   r0, [r6, #0x80]
    add   r0, r0, #1
    str   r0, [r6, #0x80]
    add   r7, r7, r0, ror #3
    tst   r0, #3
    bne   spin
    add   r8, r8, r7
    b     spin
.endif

handler:                           @ from the HLE BIOS: IRQ mode, r0-r3, r12, lr saved, lr = its return word
    mov   r3, #0x04000000
    add   r12, r3, #0x200
    ldr   r1, =DATA
    ldr   r0, [r12, #0x14]         @ IF
    ldr   r2, [r12, #0x10]         @ IE
    and   r0, r0, r2
    rsb   r2, r0, #0
    ands  r0, r0, r2               @ the lowest request pending
.if CASE == 7
    ldr   r2, [r1, #0xC8]
    add   r2, r2, #1
    str   r2, [r1, #0xC8]          @ the entries
    tst   r2, #3
    streq r0, [r12, #0x14]         @ acknowledged at every 4th entry only: taken again at the return
.else
    str   r0, [r12, #0x14]         @ acknowledged, alone: another one pending is taken at the return
.endif
    mov   r2, #0
1:  movs  r0, r0, lsr #1
    addne r2, r2, #1
    bne   1b
    add   r2, r1, r2, lsl #2
    ldr   r0, [r2, #0x40]
    add   r0, r0, #1
    str   r0, [r2, #0x40]          @ counted by source
    mrs   r0, spsr
    ldr   r2, [sp, #20]            @ the saved lr: where the thread goes on, + 4
    ldr   r3, [r1, #0x3C]
    eor   r3, r3, r0
    add   r3, r2, r3, ror #5
    mov   r0, #0x04000000
    add   r0, r0, #0x100
    ldrh  r2, [r0, #8]             @ timer 2's counter: when
    eor   r3, r3, r2, lsl #7
    ldr   r2, [r1, #0x80]          @ the thread's count
    add   r3, r3, r2, ror #11
.if CASE == 7
    ldr   r2, [sp, #16]            @ the saved r12: the thread's, or a transfer's word
    add   r3, r3, r2, ror #7
    str   r2, [r1, #0xC4]
.endif
    str   r3, [r1, #0x3C]          @ the history of the entries
.if CASE == 8
    ldr   r2, [r1, #0xC8]
    add   r2, r2, #1
    str   r2, [r1, #0xC8]          @ the entries
    and   r2, r2, #3
    adr   r0, stacks
    ldr   r0, [r0, r2, lsl #2]     @ the next frame (the IRQ bank's r13 after the return: + 24)
    ldmia sp!, {r1-r3, r12}
    stmia r0!, {r1-r3, r12}
    ldmia sp, {r1, r2}
    stmia r0, {r1, r2}             @ this frame copied there
    sub   sp, r0, #16              @ and the return pops the copy
.endif
.if CASE == 7
    ldr   r2, [r1, #0xC8]
    and   r2, r2, #7
    add   pc, pc, r2, lsl #2       @ into the sled at 0..7
    nop
    nop
    nop
    nop
    nop
    nop
    nop
    nop
    nop
.endif
    bx    lr
.if CASE == 8
stacks:
    .word 0x02183FF0               @ across 0x02184000: declined
    .word 0x0217FFE8               @ main RAM (the TLB)
    .word 0x03003F00               @ the DTCM (below the IRQ stack's start, above the system stack)
    .word 0x02003F00               @ the code's page: slow for stores, declined
.endif
    .ltorg
.endif
