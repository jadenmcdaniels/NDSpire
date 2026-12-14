@ jit_halt: the synthetic guests (jit_halt.c has their words: guest_words.h, made by mkguest.sh from this file).
@ The ARM9 (at 0x02000000) halts by the wait for interrupt, the ARM7 (at 0x02380000) by the HLE BIOS's SWI 0x06, in a
@ loop that does a varying stretch of work between halts and sets the flags to a pattern before each halt. Four
@ forms by turns, each followed by an mrs and a read of timer 2 (free running: when it woke) mixed into a hash:
@   ARM9 0  mcr c7,c0,4, the mrs in the same block (the records after the halt)
@        1  mcr c7,c8,2
@        2  mcr c7,c0,4 with CPSR's I set: the request wakes it without an entry (IME and IE set), the entry is taken
@           at the msr that clears I
@        3  mcr c7,c0,4 as the last record before a branch
@   ARM7 0  swi 0x060000 in ARM state
@        1  swi 6 in a Thumb veneer (swi 6; bx lr)
@        2  swi 0x060000 with IME clear: the ARM7 wakes without IME (and without an entry), which is taken at the
@           store that sets IME again
@        3  swi 0x060000 with CPSR's I set: woken without an entry, entered at the msr
@ Timer 0 (ARM9) / timer 1 (ARM7) interrupts every 1009 ticks; the handler acknowledges it and mixes where (the saved
@ return address, the interrupted CPSR) and when (timer 2) it was entered. The other CPU, in the cases that need it,
@ halts for good (OTHER) or spins (OTHER_SPIN).
    .arm
    .text
.ifdef CPU7
    .equ  DATA, 0x02100400
.else
    .equ  DATA, 0x02100000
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
1:  swi   0x060000                 @ Halt: never woken
.else
1:  mcr   p15, 0, r1, c7, c0, 4    @ wait for interrupt: never woken
.endif
    b     1b
.endif
.else
start:
.ifdef CPU7
    ldr   r1, =0x0380FF00
    adr   r2, handler
    str   r2, [r1, #0xFC]          @ the HLE BIOS's vector (0x0380FFFC)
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
    msr   cpsr_c, #0xDF            @ system mode
    add   sp, r0, #0x3E00
.endif
    mov   r3, #0x04000000
    add   r5, r3, #0x200
    ldr   r6, =DATA
    ldr   r4, =0x0080FFF7
    str   r4, [r3, #0x108]         @ timer 2: free running, 9 ticks a round, no interrupt (when)
    ldr   r4, =0x00C0FC0F
.ifdef CPU7
    str   r4, [r3, #0x104]         @ timer 1: 1009 ticks a round, interrupt
    mov   r4, #0x10
.else
    str   r4, [r3, #0x100]         @ timer 0: 1009 ticks a round, interrupt
    mov   r4, #0x08
.endif
    str   r4, [r5, #0x10]          @ IE
    mov   r4, #1
    str   r4, [r5, #8]             @ IME = 1
    msr   cpsr_c, #0x1F            @ system mode, interrupts on
    ldr   r7, =16777619            @ FNV's prime
    ldr   r9, =2166136261          @ the hash
    mov   r10, #0                  @ the halts
hloop:
    and   r2, r10, #15
    add   r2, r2, #3               @ a stretch of 3..18 rounds of work
1:  ldr   r0, [r6, #0x80]
    add   r0, r0, #1
    str   r0, [r6, #0x80]
    subs  r2, r2, #1
    bne   1b
    mov   r1, r10, lsl #28
    eor   r1, r1, r10, lsl #26
    and   r2, r10, #3
    add   r10, r10, #1
    msr   cpsr_f, r1               @ NZCV from the count (kept across the halt)
    add   pc, pc, r2, lsl #2       @ (no flags)
    nop
    b     f0
    b     f1
    b     f2
    b     f3
.ifdef CPU7
f0: swi   0x060000                 @ Halt (ARM)
    b     after
f1: ldr   r12, =t_halt + 1
    mov   lr, pc
    bx    r12                      @ Halt from Thumb
    b     after
f2: mov   r4, #0
    str   r4, [r5, #8]             @ IME = 0 (the store keeps the flags)
    swi   0x060000                 @ woken by the request without IME
    mrs   r1, cpsr
    eor   r9, r9, r1, lsr #28
    mov   r4, #1
    str   r4, [r5, #8]             @ IME = 1: entered here
    b     after
f3: msr   cpsr_c, #0x9F            @ I set
    swi   0x060000                 @ woken without an entry
    mrs   r1, cpsr
    eor   r9, r9, r1, lsr #28
    msr   cpsr_c, #0x1F            @ I clear: entered here
    b     after
.else
f0: mcr   p15, 0, r0, c7, c0, 4    @ wait for interrupt
    mrs   r1, cpsr                 @ (the same block)
    eor   r9, r9, r1
    b     after
f1: mcr   p15, 0, r0, c7, c8, 2    @ wait for interrupt, the other encoding
    b     after
f2: msr   cpsr_c, #0x9F            @ I set
    mcr   p15, 0, r0, c7, c0, 4    @ woken without an entry
    mrs   r1, cpsr
    eor   r9, r9, r1, lsr #28
    msr   cpsr_c, #0x1F            @ I clear: entered here
    b     after
f3: mov   r4, r10
    mcr   p15, 0, r0, c7, c0, 4
    b     after
.endif
after:
    mrs   r1, cpsr
    eor   r9, r9, r1, lsr #28
    mul   r2, r9, r7
    mov   r0, #0x04000000
    add   r0, r0, #0x100
    ldrh  r1, [r0, #8]             @ timer 2's counter: when it woke
    eor   r9, r2, r1
    str   r9, [r6]                 @ the hash
    str   r10, [r6, #4]            @ the halts
    b     hloop

handler:                           @ from the HLE BIOS: IRQ mode, r0-r3, r12, lr saved, lr = its return word
    mov   r3, #0x04000000
    add   r12, r3, #0x200
    ldr   r1, =DATA
.ifdef CPU7
    mov   r0, #0x10
.else
    mov   r0, #0x08
.endif
    str   r0, [r12, #0x14]         @ IF: acknowledged
    ldr   r0, [r1, #12]
    add   r0, r0, #1
    str   r0, [r1, #12]            @ the entries
    mrs   r0, spsr
    ldr   r2, [sp, #20]            @ the saved lr: where the thread goes on, + 4
    ldr   r12, [r1, #16]
    eor   r12, r12, r0
    add   r12, r2, r12, ror #5
    add   r3, r3, #0x100
    ldrh  r2, [r3, #8]             @ timer 2's counter: when
    eor   r12, r12, r2, lsl #7
    str   r12, [r1, #16]           @ the history of the entries
    bx    lr
    .pool
.ifdef CPU7
    .thumb
    .thumb_func
t_halt:
    swi   6
    bx    lr
    .arm
.endif
.endif
