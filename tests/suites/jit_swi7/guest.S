@ jit_swi7: the synthetic guests (jit_swi7.c has their words: guest_words.h, made by mkguest.sh from this file).
@ The ARM7 (at 0x02380000) calls SWI 0x1B (GetPitchTable) and 0x1C (GetVolumeTable) of the HLE BIOS in ARM state and
@ from Thumb functions, with r0 on and around the tables' ends (0x2D4 and 0x300 entries), far past them and sweeping
@ them, and the flags set to a different pattern before each call. It mixes every result, the flags after the call
@ (the in-line form keeps the guest's flags in the host CPSR across its compare) and timer 0's counter (the cycles
@ the call charged) into a hash, and counts the calls whose r0 is inside the table. Timer 1 interrupts it about every
@ 1009 cycles; the handler mixes where it was entered and when, so interrupt entries and slice ends fall around the
@ calls (each call is a check point). The ARM9 halts for good, or spins (OTHER_SPIN: both CPUs run, short slices).
    .arm
    .text
    .equ  DATA, 0x02100400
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
1:  mcr   p15, 0, r1, c7, c0, 4    @ wait for interrupt: never
    b     1b
.endif
.else
start:
    ldr   r1, =0x0380FF00
    adr   r2, handler
    str   r2, [r1, #0xFC]          @ the HLE BIOS's vector (0x0380FFFC)
    msr   cpsr_c, #0xD2            @ IRQ mode
    ldr   sp, =0x0380FE00
    msr   cpsr_c, #0xD3            @ supervisor mode
    ldr   sp, =0x0380FC00
    msr   cpsr_c, #0xDF            @ system mode
    ldr   sp, =0x0380FA00
    mov   r3, #0x04000000
    add   r5, r3, #0x200
    add   r3, r3, #0x100           @ (the timers)
    ldr   r6, =DATA
    ldr   r4, =0x00800000
    str   r4, [r3]                 @ timer 0: free running, every cycle, no interrupt (read after each call)
    ldr   r4, =0x00C0FC0F
    str   r4, [r3, #4]             @ timer 1: 1009 ticks a round, interrupt
    mov   r4, #0x10
    str   r4, [r5, #0x10]          @ IE = timer 1
    mov   r4, #1
    str   r4, [r5, #8]             @ IME = 1
    msr   cpsr_c, #0x1F            @ system mode, interrupts on
    ldr   r7, =16777619            @ FNV's prime
    ldr   r9, =2166136261          @ the hash
    mov   r10, #0                  @ the iteration
    mov   r11, #0                  @ calls with r0 inside the table

@ one call: r0 is the argument; n the table's entries; t = 1: through the Thumb function f
.macro CALL num, n, t, f
    cmp   r0, #\n
    addlo r11, r11, #1
    mov   r1, r10, lsl #28
    eor   r1, r1, r10, lsl #24
    msr   cpsr_f, r1               @ NZCV from the iteration
  .if \t
    ldr   r12, =\f + 1
    mov   lr, pc
    bx    r12
  .else
    swi   \num << 16
  .endif
    mrs   r1, cpsr
    eor   r9, r9, r0
    mul   r2, r9, r7
    eor   r9, r2, r1, lsr #28
    ldrh  r1, [r3]                 @ timer 0's counter: when
    mul   r2, r9, r7
    eor   r9, r2, r1
.endm

loop:
    and   r4, r10, #15
    adr   r8, vals
    ldr   r0, [r8, r4, lsl #2]
    CALL  0x1B, 0x300, 0, 0
    mov   r4, r10, lsr #4
    and   r4, r4, #15
    ldr   r0, [r8, r4, lsl #2]
    CALL  0x1C, 0x2D4, 0, 0
    add   r0, r10, r10, lsl #3     @ 9i: sweeps 0 .. 0x3FF
    bic   r0, r0, #0xFC00
    bic   r0, r0, #0xFF0000
    bic   r0, r0, #0xFF000000
    CALL  0x1B, 0x300, 1, t_pitch
    add   r0, r10, r10, lsl #2     @ 5i + 3
    add   r0, r0, #3
    bic   r0, r0, #0xFC00
    bic   r0, r0, #0xFF0000
    bic   r0, r0, #0xFF000000
    CALL  0x1C, 0x2D4, 1, t_volume
    add   r10, r10, #1
    str   r9, [r6]                 @ the hash
    str   r10, [r6, #4]            @ the iterations
    str   r11, [r6, #8]            @ the calls inside a table
    b     loop

vals:
    .word 0, 1, 0x2D3, 0x2D4, 0x2D5, 0x2FF, 0x300, 0x301
    .word 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0x12345, 0x100, 0x200, 0x2D0, 0x2FE

handler:                           @ from the HLE BIOS: IRQ mode, r0-r3, r12, lr saved, lr = its return word
    mov   r3, #0x04000000
    add   r12, r3, #0x200
    add   r3, r3, #0x100
    mov   r0, #0x10
    str   r0, [r12, #0x14]         @ IF: timer 1 acknowledged
    ldr   r1, =DATA
    ldr   r0, [r1, #12]
    add   r0, r0, #1
    str   r0, [r1, #12]            @ the entries
    ldr   r2, [sp, #20]            @ the saved lr: where the thread goes on, + 4
    ldrh  r0, [r3]                 @ timer 0's counter: when
    ldr   r12, [r1, #16]
    eor   r12, r12, r2
    add   r12, r0, r12, ror #5
    str   r12, [r1, #16]           @ the history of the entries
    bx    lr
    .pool

    .thumb
    .thumb_func
t_pitch:
    swi   0x1B
    bx    lr
    .thumb_func
t_volume:
    swi   0x1C
    bx    lr
    .arm
.endif
