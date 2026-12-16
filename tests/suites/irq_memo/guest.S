@ irq_memo: the synthetic guest (irq_memo.c has its words: guest_words.h, made by mkguest.sh from this file).
@ ARM9 at 0x02000000: sets the HLE BIOS's interrupt vector, enables the H-blank interrupt and sits in an idle loop
@ that halts by CP15's wait for interrupt; the handler's body is one of the cases. ARM7 at 0x02380000: halts for
@ good (SWI Halt with IE = 0), or spins (ARM7_SPIN); with ARM7_SND = an address it first starts sound channel 0 on
@ the 8 bytes of PCM8 there, in a loop, one byte a sample.
    .arch armv5te
    .arm
    .text
    .equ  DATA, 0x02100000             @ (not on a 16 KB page with code: stores there take the slow path)
    .equ  TABLE, 0x02110000
.ifdef ARM7
start7:
.ifdef ARM7_SPIN
    b     start7
.else
.ifdef ARM7_SND
    mov   r0, #0x04000000
    add   r1, r0, #0x300
    mov   r2, #1
    strh  r2, [r1, #4]             @ POWCNT2: the speakers
    add   r1, r0, #0x500
    ldr   r2, =0x807F
    strh  r2, [r1]                 @ SOUNDCNT: on, full volume
    mov   r2, #0x200
    strh  r2, [r1, #4]             @ SOUNDBIAS
    add   r1, r0, #0x400
    ldr   r2, =ARM7_SND
    str   r2, [r1, #4]             @ SOUND0SAD
    ldr   r2, =0xFE00
    strh  r2, [r1, #8]             @ SOUND0TMR: one byte a sample
    mov   r2, #0
    strh  r2, [r1, #0xA]           @ SOUND0PNT
    mov   r2, #2
    str   r2, [r1, #0xC]           @ SOUND0LEN: two words
    ldr   r2, =0x8840007F
    str   r2, [r1]                 @ SOUND0CNT: start, loop, PCM8, the centre, full volume
.endif
.ifdef ARM7_CAP                    @ and capture unit 0 stores the left mixer's samples to the word at ARM7_CAP, in a loop
    mov   r0, #0x04000000
    add   r1, r0, #0x500
    ldr   r2, =ARM7_CAP
    str   r2, [r1, #0x10]          @ SNDCAP0DAD
    mov   r2, #1
    strh  r2, [r1, #0x14]          @ SNDCAP0LEN: one word
    add   r3, r0, #0x400
    ldr   r2, =0xFE00
    strh  r2, [r3, #0x18]          @ SOUND1TMR: the unit's timer, one sample a sample
    mov   r2, #0x80
    strb  r2, [r1, #8]             @ SNDCAP0CNT: start, the left mixer, PCM16, in a loop
.endif
    mov   r0, #0x04000000
    add   r0, r0, #0x200
    mov   r1, #0
    str   r1, [r0, #8]             @ IME = 0 (IE is 0 after the direct boot)
1:  swi   0x060000                 @ Halt
    b     1b
    .ltorg
.endif
.else
start:
    mov   r0, #0x03000000          @ the DTCM (direct boot: 16 KB at 0x03000000)
    add   r1, r0, #0x3F00
    adr   r2, handler
    str   r2, [r1, #0xFC]          @ the HLE BIOS's vector: DTCM + 0x3FFC
    msr   cpsr_c, #0xD2            @ IRQ mode
    add   sp, r0, #0x3F00
    add   sp, sp, #0x80
    msr   cpsr_c, #0xDF            @ system mode
    add   sp, r0, #0x3E00
    mov   r3, #0x04000000
.if CASE == 4                      @ timer 0: 16 ticks a round, no interrupt: an event inside every response's time
    ldr   r4, =0x0080FFF0
    str   r4, [r3, #0x100]
.endif
.if CASE >= 15                     @ the bytes the ARM7's channel plays: on a page of their own, and on the handler's
    ldr   r4, =0x02120000
    ldr   r5, =0x40C020E0
    str   r5, [r4]
    str   r5, [r4, #4]
    ldr   r4, =DATA
    str   r5, [r4, #0x100]
    str   r5, [r4, #0x104]
.endif
.if CASE == 7 || CASE == 14
    mov   r4, #7
    str   r4, [r3, #0x298]         @ DIV_DENOM
    mov   r4, #0x3E8
    str   r4, [r3, #0x290]         @ DIV_NUMER
.endif
.if CASE == 9                      @ a DMA at every H-blank of a drawn line copies the next word of a table to DATA + 0x3C:
    ldr   r4, =TABLE               @ the same value every time but for 50 lines in the middle of the fifth frame
    mov   r5, #0
    ldr   r7, =818
1:  sub   r6, r5, r7
    cmp   r6, #50
    ldrlo r6, =0xBBBB0000
    ldrhs r6, =0xAAAA0000
    str   r6, [r4, r5, lsl #2]
    add   r5, r5, #1
    cmp   r5, #2048
    blo   1b
    str   r4, [r3, #0xB0]          @ DMA0SAD
    ldr   r4, =DATA + 0x3C
    str   r4, [r3, #0xB4]          @ DMA0DAD
    ldr   r4, =0x96400001          @ enabled, at H-blank, repeating, 32-bit, the destination fixed, one word
    str   r4, [r3, #0xB8]
.endif
.if CASE == 19                     @ a DMA at every H-blank of a drawn line writes the next word of a table over an
    ldr   r4, =TABLE               @ instruction of the handler: mov r1, r1 and mov r0, r0 by turns (an identical
    ldr   r6, =0xE1A01001          @ rewrite invalidates nothing), so the decoded block and every record die before
    ldr   r7, =0xE1A00000          @ the next interrupt (review dec05-A D1)
    mov   r5, #0
1:  str   r6, [r4, r5, lsl #2]
    add   r5, r5, #1
    str   r7, [r4, r5, lsl #2]
    add   r5, r5, #1
    cmp   r5, #2048
    blo   1b
    str   r4, [r3, #0xB0]          @ DMA0SAD
    ldr   r4, =patch19
    str   r4, [r3, #0xB4]          @ DMA0DAD
    ldr   r4, =0x96400001          @ enabled, at H-blank, repeating, 32-bit, the destination fixed, one word
    str   r4, [r3, #0xB8]
.endif
.if CASE == 10                     @ the V-count interrupt too, at line 100
    ldr   r4, =0x6430
    strh  r4, [r3, #4]
    add   r5, r3, #0x200
    mov   r4, #6
    str   r4, [r5, #0x10]
.elseif CASE == 13                 @ timer 0's interrupt too, every 7 lines and 6 cycles: it moves through the line's
    ldr   r4, =0x00C0E2DE          @ time, and for some rounds it falls inside the H-blank response's
    str   r4, [r3, #0x100]
    mov   r4, #0x10
    strh  r4, [r3, #4]
    add   r5, r3, #0x200
    mov   r4, #0xA
    str   r4, [r5, #0x10]
.else
    mov   r4, #0x10
    strh  r4, [r3, #4]             @ DISPSTAT: the H-blank interrupt
    add   r5, r3, #0x200
    mov   r4, #2
    str   r4, [r5, #0x10]          @ IE = H-blank
.endif
    mov   r4, #1
    str   r4, [r5, #8]             @ IME = 1
    mov   r8, #0
    msr   cpsr_c, #0x1F            @ system mode, interrupts on
idle:
.if CASE >= 20
    @ Keep changing both volatile and preserved registers across the IRQs.
    adds  r0, r0, #1
    adc   r1, r1, r4
    eor   r5, r1, r0
    add   r4, r4, r0
    mov   r12, r5
    tst   r4, #1
    b     idle
.endif
    mov   r0, #0
    mcr   p15, 0, r0, c7, c0, 4    @ wait for interrupt
    b     idle

handler:                           @ from the HLE BIOS: IRQ mode, r0-r3, r12, lr saved, lr = its return word
    mov   r3, #0x04000000
    add   r12, r3, #0x200
    ldr   r1, =DATA
.if CASE >= 20
.if CASE == 21
    mov   r2, r4                  @ interrupted register used before definition
.elseif CASE == 22
    beq   1f                      @ branch on interrupted flags
    mov   r2, #42
1:
.elseif CASE == 23
    ldr   r2, [sp]                @ symbolic word read as data
.elseif CASE == 24
    mov   r4, #42                 @ unpreserved register
.endif
    push  {r4, r5, lr}
    ldr   r4, [r1]                @ poke the key from the frontend
    cmp   r4, #0
    beq   1f
    add   r4, r4, #1
1:
patch20:
    mov   r2, #5
    push  {r2, r4}                @ values derived from code and data
    pop   {r2, r4}
    mov   r5, r2
    mov   r0, #2
    str   r0, [r12, #0x14]
    pop   {r4, r5, pc}
.endif
.if CASE == 3                      @ interrupted by a second interrupt: the request is not acknowledged before I clears
    ldr   r2, [r1, #0x24]
    cmp   r2, #0
    bne   inner
    mov   r2, #1
    str   r2, [r1, #0x24]
    mrs   r2, spsr
    push  {r2, lr}
    msr   cpsr_c, #0x12            @ interrupts on in the handler: taken again
    nop
    nop
    msr   cpsr_c, #0x92
    pop   {r2, lr}
    msr   spsr_cxsf, r2
    bx    lr
inner:
    mov   r2, #0
    str   r2, [r1, #0x24]
.endif
    @ the common body: the same every time once it has run once
    ldr   r2, [r1]                 @ a word loaded ...
    str   r2, [r1, #4]             @ ... and stored beside it
    ldrh  r2, [r1, #8]             @ part of a word loaded
    strb  r2, [r1, #13]            @ part of a word stored
    ldr   r2, [r12, #0x10]         @ IE
    str   r2, [r1, #16]
    push  {r4, r5}
    pop   {r4, r5}
.if CASE == 2                      @ a value that changes every time
    ldr   r2, [r1, #0x20]
    add   r2, r2, #1
    str   r2, [r1, #0x20]
.endif
.if CASE == 5                      @ a register outside the allowed ones
    mov   r2, #5
    strh  r2, [r3, #0x10]          @ BG0HOFS
.endif
.if CASE == 6                      @ code the test rewrites between two responses
    .global patch
patch:
    mov   r2, #0x11
    str   r2, [r1, #0x30]
.endif
.if CASE == 7                      @ two states by turns: a divider operand, a register of the idle loop, a word
    ldr   r2, [r3, #0x290]
    eor   r2, r2, #0xFF
    str   r2, [r3, #0x290]
    eor   r8, r8, #1
    ldr   r2, [r1, #0x34]
    eor   r2, r2, #3
    str   r2, [r1, #0x34]
.endif
.if CASE == 8                      @ an allowed I/O register read: the test changes it between two responses
    ldr   r2, [r3, #0x290]         @ DIV_NUMER
    str   r2, [r1, #0x38]
.endif
.if CASE == 9                      @ the word the DMA wrote: kept, and its changes counted
    ldr   r2, [r1, #0x3C]
    ldr   r0, [r1, #0x40]
    cmp   r0, r2
    ldrne r0, [r1, #0x48]
    addne r0, r0, #1
    strne r0, [r1, #0x48]
    str   r2, [r1, #0x40]
.endif
.if CASE == 19                     @ the instruction the DMA rewrites (either way it does nothing)
    .global patch19
patch19:
    mov   r0, r0
    mov   r2, #0x19
    str   r2, [r1, #0x50]
.endif
.if CASE == 11                     @ two states by turns: a word of memory only
    ldr   r2, [r1, #0x34]
    eor   r2, r2, #3
    str   r2, [r1, #0x34]
.endif
.if CASE == 12                     @ two states by turns: a register of the idle loop only
    eor   r8, r8, #1
.endif
.if CASE == 14                     @ two states by turns: a divider operand only
    ldr   r2, [r3, #0x290]
    eor   r2, r2, #0xFF
    str   r2, [r3, #0x290]
.endif
.if CASE == 15 || CASE == 16 || CASE == 17   @ longer than a sample's time (1,024 cycles): an SPU event falls inside every response
    mov   r2, #280
1:  subs  r2, r2, #1
    bne   1b
.endif
.if CASE == 16                     @ and at its end a store to the bytes the channel plays: two states by turns
    ldr   r2, [r1, #0x100]
    mvn   r2, r2
    str   r2, [r1, #0x100]
.endif
.if CASE == 17 || CASE == 18       @ the word the ARM7's capture unit stores to, kept (17: at the end of a long response)
    ldr   r2, [r1, #0x200]
    str   r2, [r1, #0x4C]
.endif
.if CASE == 10 || CASE == 13       @ which interrupt: the V-count's or the timer's counted; whatever is requested acknowledged
    ldr   r0, [r12, #0x14]
    tst   r0, #0xC
    ldrne r2, [r1, #0x44]
    addne r2, r2, #1
    strne r2, [r1, #0x44]
    str   r0, [r12, #0x14]
    bx    lr
.endif
    mov   r0, #2
    str   r0, [r12, #0x14]         @ IF: acknowledge
    bx    lr
    .ltorg
.endif
