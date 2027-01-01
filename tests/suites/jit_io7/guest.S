@ jit_io7: the synthetic guests (jit_io7.c has their words: guest_words.h, made by mkguest.sh from this file).
@ The ARM7 (at 0x02380000) does what the SDK's sound driver does with the sound registers: it starts one-shot channels
@ (PCM8, PCM16, ADPCM; 1 to 8 words at 1 to 4 samples a step) and a capture unit, polls every channel's busy bit with
@ one `ldrb r0, [r4, #3]` whose address moves over the 16 channels (the family thunk's case), reads the channels'
@ CNT as halfwords, words and bytes, SNDCAPxCNT and SOUNDCNT, and a write-only register (the C path), and waits for
@ a channel's busy bit to fall (so its control flow depends on when each busy bit falls). Every value and timer 0's
@ count go into a hash; the served-form reads are counted (jit_io7.c checks on ARM that as many C-path accesses went).
@ Timer 1 interrupts it about every 1009 cycles; the handler acknowledges, mixes where and when it was entered,
@ reprograms timer 1 (TM1CNT_L / _H stores) and reads a busy bit. Stages 2-5 (counted apart, a data word a family:
@ +28 sound stores, +32 timer stores, +36 SPI, +40 RCNT / EXTKEYIN / RTC, +44 DISPSTAT stores, +48 IPCFIFORECV reads):
@ a channel's volume through one moving strh, timer 2 reprogrammed by word, a touchscreen / firmware SPI exchange
@ (SPICNT, SPIDATA; the transfer IRQ now and then), RCNT and EXTKEYIN, a bit-banged RTC step, DISPSTAT's VCount
@ setting, the card's save chip (+64: a page read or written by turns, the control register polled between), and one
@ IPCFIFORECV pop an iteration. The ARM9 keeps 4 words in the IPC FIFO and halts until the ARM7's
@ pops empty it (the send-empty IRQ unhalts it: IME, IE, I set), or spins sending (OTHER_SPIN: both CPUs run).
@ dec05 io7t: LDM / STM runs over the lane's registers, ARM (IA / IB, with and without writeback) and Thumb: run thunks
@ (+52: their words) and runs that keep jit_c_block (+56); five IPCFIFORECV pops an iteration in all.
    .arm
    .text
    .equ  DATA, 0x02100400
    .equ  SAMP, 0x02200000
.ifdef OTHER
start_o:
.ifdef OTHER_SPIN
    mov   r4, #0x04000000
    add   r5, r4, #0x180
    ldr   r8, =DATA + 60
    ldr   r0, =0xC008
    strh  r0, [r5, #4]             @ IPCFIFOCNT: on, errors and the send FIFO cleared
    mov   r7, #0
1:  ldrh  r0, [r5, #4]
    tst   r0, #2                   @ the send FIFO full?
    streq r7, [r5, #8]             @ no: one more word (IPCFIFOSEND)
    addeq r7, r7, #1
    streq r7, [r8]                 @ (dec05 io7t: the words sent, where the ARM7 reads them: DATA + 60)
    b     1b
.else
    msr   cpsr_c, #0xDF            @ system mode, I and F set: a halt ends on IME & IE & IF, no interrupt is taken
    mov   r4, #0x04000000
    add   r5, r4, #0x180
    add   r6, r4, #0x200
    ldr   r0, =0xC00C
    strh  r0, [r5, #4]             @ IPCFIFOCNT: on, errors and the send FIFO cleared, the send-empty IRQ
    mov   r0, #0x20000
    str   r0, [r6, #0x10]          @ IE = IPC send FIFO empty (bit 17)
    mov   r0, #1
    str   r0, [r6, #8]             @ IME = 1
    mov   r7, #0
    ldr   r8, =DATA + 60
1:  mov   r0, #0x20000
    str   r0, [r6, #0x14]          @ IF: bit 17 acknowledged (before the words: the ARM7 may empty them before the halt)
    mov   r1, #4
2:  str   r7, [r5, #8]             @ 4 words (IPCFIFOSEND)
    add   r7, r7, #1
    subs  r1, r1, #1
    bne   2b
    mcr   p15, 0, r1, c7, c0, 4    @ halt until the ARM7 empties the FIFO
    ldr   r0, [r8]
    add   r0, r0, #1
    str   r0, [r8]                 @ (dec05 io7t: the wakes, where the ARM7 reads them: DATA + 60)
    b     1b
.endif
    .pool
.else
.macro MIX reg
    eor   r9, r9, \reg
    mul   r2, r9, r7
    mov   r9, r2
.endm
.macro COUNT off, n                @ data word +off += n (r1)
    ldr   r1, [r6, #\off]
    add   r1, r1, #\n
    str   r1, [r6, #\off]
.endm
start:
    ldr   r1, =0x0380FF00
    ldr   r2, =handler
    str   r2, [r1, #0xFC]          @ the HLE BIOS's vector (0x0380FFFC)
    msr   cpsr_c, #0xD2            @ IRQ mode
    ldr   sp, =0x0380FE00
    msr   cpsr_c, #0xD3            @ supervisor mode
    ldr   sp, =0x0380FC00
    msr   cpsr_c, #0xDF            @ system mode
    ldr   sp, =0x0380FA00
    ldr   r0, =SAMP                @ 4 KB of sample data (an LCG)
    ldr   r1, =1664525
    ldr   r2, =1013904223
    ldr   r4, =0x12345678
    mov   r3, #0x1000
1:  mla   r5, r4, r1, r2
    mov   r4, r5
    str   r4, [r0], #4
    subs  r3, r3, #4
    bne   1b
    mov   r3, #0x04000000
    add   r5, r3, #0x200           @ the interrupt registers
    add   r3, r3, #0x100           @ the timers
    ldr   r6, =DATA
    ldr   r4, =0x00800000
    str   r4, [r3]                 @ timer 0: free running, every cycle, no interrupt
    ldr   r4, =0x00C0FC0F
    str   r4, [r3, #4]             @ timer 1: 1009 ticks a round, interrupt
    mov   r4, #0x10
    str   r4, [r5, #0x10]          @ IE = timer 1
    mov   r4, #1
    str   r4, [r5, #8]             @ IME = 1
    add   r8, r5, #0x300           @ 0x04000500: SOUNDCNT
    ldr   r4, =0x807F
    strh  r4, [r8]                 @ SOUNDCNT: on, master volume
    ldr   r4, =0xC000
    strh  r4, [r3, #0x84]          @ IPCFIFOCNT: on, errors cleared (IPCFIFORECV pops)
    msr   cpsr_c, #0x1F            @ system mode, interrupts on
    ldr   r7, =16777619            @ FNV's prime
    ldr   r9, =2166136261          @ the hash
    mov   r10, #0                  @ the iteration
    mov   r11, #0                  @ the reads of served forms

loop:
    and   r0, r10, #15             @ channel i & 15: started again when idle
    sub   r4, r8, #0x100
    add   r4, r4, r0, lsl #4
    ldrb  r0, [r4, #3]
    add   r11, r11, #1
    tst   r0, #0x80
    bne   1f
    ldr   r0, =SAMP
    and   r1, r10, #0x3F
    add   r0, r0, r1, lsl #6
    str   r0, [r4, #4]             @ SAD
    mov   r0, #0xFE00
    and   r1, r10, #0x30
    sub   r0, r0, r1, lsl #5
    strh  r0, [r4, #8]             @ TMR: 1 .. 4 samples a step
    mov   r0, #0
    strh  r0, [r4, #10]            @ PNT
    and   r0, r10, #7
    add   r0, r0, #1
    str   r0, [r4, #12]            @ LEN: 1 .. 8 words
    mov   r0, #0x90000000          @ start, one-shot
    tst   r10, #4
    orrne r0, r0, #0x20000000      @ PCM16
    tst   r10, #0x40
    orrne r0, r0, #0x40000000      @ ADPCM
    bicne r0, r0, #0x20000000
    orr   r0, r0, #0x7F            @ volume
    orr   r0, r0, #0x400000        @ panning
    str   r0, [r4]                 @ CNT
    COUNT 28, 5                    @ (SAD, TMR, PNT, LEN, CNT)
1:
    sub   r4, r8, #0x100           @ every channel's busy bit: one site, the address moves
    mov   r12, #16
2:  ldrb  r0, [r4, #3]
    ldrh  r1, [r4, #2]
    eor   r0, r0, r1, lsl #8
    ldrh  r1, [r3]                 @ timer 0's counter: when
    eor   r0, r0, r1, lsl #16
    MIX   r0
    add   r4, r4, #16
    subs  r12, r12, #1
    bne   2b
    add   r11, r11, #32
    and   r0, r10, #15             @ the other forms
    sub   r4, r8, #0x100
    add   r4, r4, r0, lsl #4
    ldr   r0, [r4]                 @ SOUNDxCNT, word
    MIX   r0
    ldrh  r0, [r4]                 @ its low half
    MIX   r0
    ldrb  r0, [r4, #1]
    MIX   r0
    ldrb  r0, [r4, #2]
    MIX   r0
    ldrb  r0, [r8, #8]             @ SNDCAP0CNT
    MIX   r0
    ldrb  r0, [r8, #9]             @ SNDCAP1CNT
    MIX   r0
    ldrh  r0, [r8]                 @ SOUNDCNT
    MIX   r0
    ldr   r0, [r8]                 @ SOUNDCNT, word
    MIX   r0
    add   r11, r11, #8
    ldr   r0, [r4, #4]             @ SAD: write-only (the C path, 0)
    MIX   r0
    ldrh  r0, [r3, #0x36]          @ EXTKEYIN
    MIX   r0
    ldrh  r0, [r3, #0x34]          @ RCNT (no register: 0)
    MIX   r0
    and   r0, r10, #15             @ stage 2: channel i & 15's volume (SOUNDxCNT's low half, a moving strh)
    sub   r4, r8, #0x100
    add   r4, r4, r0, lsl #4
    and   r0, r10, #0x3F
    add   r0, r0, #0x40
    strh  r0, [r4]
    COUNT 28, 1
    and   r0, r10, #0xFF           @ stage 3: timer 2 by word (TM2CNT_L then _H): off and on in turn, f/1 or f/64
    tst   r10, #1
    orreq r0, r0, #0x00800000
    tst   r10, #2
    orrne r0, r0, #0x00010000
    str   r0, [r3, #8]
    ldrh  r1, [r3, #8]             @ (its count: direct before the lane)
    MIX   r1
    COUNT 32, 1
    tst   r10, #1                  @ stage 4: an SPI exchange, the touchscreen (X) or the firmware (read), held
    ldreq r0, =0x8A01
    ldrne r0, =0x8901
    strh  r0, [r3, #0xC0]          @ SPICNT: on, the device, hold
    moveq r0, #0xD0
    movne r0, #0x03
    strh  r0, [r3, #0xC2]          @ SPIDATA: the command
    ldrh  r0, [r3, #0xC0]          @ SPICNT
    MIX   r0
    mov   r0, #0
    strh  r0, [r3, #0xC2]          @ SPIDATA: the next byte
    ldrh  r0, [r3, #0xC2]
    MIX   r0
    ldr   r0, =0x8201
    tst   r10, #4
    orrne r0, r0, #0x4000          @ (now and then the transfer IRQ: IF bit 23, not enabled)
    strh  r0, [r3, #0xC0]          @ SPICNT: the touchscreen, the chip released after the next byte
    mov   r0, #0
    strb  r0, [r3, #0xC2]          @ SPIDATA (byte store)
    ldrb  r0, [r3, #0xC2]          @ (byte load)
    MIX   r0
    COUNT 36, 8
    ldr   r0, =0xA040              @ issue #79: the card's save chip, held
    strh  r0, [r3, #0xA0]          @ AUXSPICNT
    tst   r10, #1
    moveq r0, #0x03
    movne r0, #0x02
    strh  r0, [r3, #0xA2]          @ AUXSPIDATA: read or write
    ldrh  r0, [r3, #0xA0]          @ (the SDK polls the busy bit)
    MIX   r0
    mov   r0, #0
    strb  r0, [r3, #0xA2]          @ the address: a byte store, a halfword
    and   r0, r10, #0x3E
    strh  r0, [r3, #0xA2]
    strh  r10, [r3, #0xA2]         @ a data byte
    ldrh  r0, [r3, #0xA2]
    MIX   r0
    mov   r0, #0xA000
    strh  r0, [r3, #0xA0]          @ let go behind the next byte
    strb  r10, [r3, #0xA2]
    ldrb  r0, [r3, #0xA2]
    MIX   r0
    COUNT 64, 10
    strh  r10, [r3, #0x34]         @ stage 5: RCNT store (no register: nothing)
    ldrb  r0, [r3, #0x37]          @ EXTKEYIN's high byte
    MIX   r0
    and   r0, r10, #7              @ the RTC: CS / SCK / SIO from the iteration, all three driven
    orr   r0, r0, #0x70
    strb  r0, [r3, #0x38]
    ldrb  r0, [r3, #0x38]
    MIX   r0
    eor   r0, r10, r10, lsr #3
    and   r0, r0, #7
    orr   r0, r0, #0x70
    strh  r0, [r3, #0x38]          @ (halfword store: the byte)
    ldrh  r0, [r3, #0x38]
    MIX   r0
    COUNT 40, 8                    @ (+ the EXTKEYIN and RCNT loads above)
    sub   r4, r3, #0x100           @ DISPSTAT: the VCount setting from the iteration, its IRQ enable
    and   r0, r10, #0xFF
    mov   r0, r0, lsl #8
    orr   r0, r0, #0x20
    strh  r0, [r4, #4]
    ldrh  r0, [r4, #4]
    MIX   r0
    COUNT 44, 1
    add   r4, r4, #0x100000        @ IPCFIFORECV: one pop
    ldr   r0, [r4]
    MIX   r0
    COUNT 48, 1
    @ dec05 io7t (review2-dec05-E2 N1): LDM / STM runs over the lane's registers. A run whose every word has a lane
    @ function gets a run thunk (jit.c jit_ioblk_try, stub_ioblk); its words are counted at +52. A run that goes on to
    @ a word without one (0x04100004, 0x13C, 0x008, SOUNDBIAS) or over a sound channel's registers keeps jit_c_block
    @ (the lane's direct path a word at a time); its words are counted at +56.
    ldmia r4, {r0}                 @ IPCFIFORECV: three more pops (run thunks, class 1): with the ldr above, the C
    MIX   r0                       @ path's below and the Thumb one, six an iteration against the halted ARM9's four
    bl    wake                     @ a batch, so a pop empties the FIFO (IRQ 17 on the ARM9) and the next find it empty
    ldmia r4!, {r1}
    MIX   r1
    MIX   r4                       @ (the writeback: 0x04100004)
    bl    wake
    sub   r5, r4, #8
    ldmib r5, {r0}                 @ (IB from 0x040FFFFC)
    MIX   r0
    bl    wake
    sub   r4, r4, #4
    ldmia r4, {r0, r1}             @ IPCFIFORECV, 0x04100004 (no register: 0): jit_c_block
    MIX   r0
    MIX   r1
    add   r4, r3, #0x34            @ RCNT / EXTKEYIN, then the RTC
    mov   r0, r10                  @ (RCNT: nothing)
    eor   r1, r10, r10, lsr #2
    and   r1, r1, #7
    orr   r1, r1, #0x70            @ the RTC: CS / SCK / SIO from the iteration, all three driven
    stmia r4, {r0, r1}             @ RCNT, RTC (run thunk)
    ldmia r4, {r0, r1}             @ RCNT (0), RTC (run thunk)
    MIX   r0
    MIX   r1
    eor   r1, r1, #2               @ SCK the other way
    stmia r4!, {r0, r1}            @ with writeback (r4 = 0x0400013C)
    MIX   r4
    sub   r4, r4, #8
    ldmib r4, {r0}                 @ the RTC alone (IB from RCNT)
    MIX   r0
    eor   r1, r1, #4               @ CS the other way
    stmib r4, {r1}                 @ the RTC alone
    ldmia r4!, {r0, r1}            @ RCNT, RTC with writeback
    MIX   r0
    MIX   r1
    MIX   r4
    sub   r4, r4, #4               @ 0x04000138
    stmia r4, {r1, r5}             @ RTC, 0x13C (no register): jit_c_block
    ldmia r4, {r0, r1}             @ RTC, 0x13C (0): jit_c_block
    MIX   r0
    MIX   r1
    sub   r4, r4, #4
    ldmia r4, {r0, r1, r5}         @ RCNT, RTC, 0x13C: jit_c_block
    MIX   r0
    MIX   r1
    MIX   r5
    sub   r4, r3, #0x100           @ DISPSTAT: another VCount setting, the HBlank IRQ enable
    add   r0, r10, #0x80
    and   r0, r0, #0xFF
    mov   r0, r0, lsl #8
    orr   r0, r0, #0x10
    orr   r0, r0, r10, lsl #16     @ (VCOUNT's half: ignored)
    stmib r4, {r0}                 @ DISPSTAT (IB from 0x04000000: run thunk)
    ldrh  r1, [r4, #4]
    MIX   r1
    add   r4, r4, #4
    eor   r0, r0, #0x30            @ HBlank off, VCount on
    stmia r4!, {r0}                @ with writeback (run thunk; r4 = 0x04000008)
    MIX   r4
    ldrh  r1, [r4, #-4]
    MIX   r1
    sub   r4, r4, #4
    eor   r0, r0, #0x20
    stmia r4, {r0, r1}             @ DISPSTAT, 0x008 (none on the ARM7): jit_c_block
    and   r0, r10, #0x3F           @ SOUNDCNT: on, master volume 0x40-0x7F
    add   r0, r0, #0x40
    orr   r0, r0, #0x8000
    stmia r8, {r0}                 @ run thunk (class 1)
    ldmia r8, {r1}                 @ run thunk (the read)
    MIX   r1
    mov   r4, r8
    stmia r4!, {r0}                @ with writeback (r4 = 0x04000504)
    MIX   r4
    mov   r1, #0x200               @ SOUNDBIAS
    stmia r8, {r0, r1}             @ SOUNDCNT, SOUNDBIAS: jit_c_block
    ldmia r8, {r0, r1}             @ (the read: jit_c_block)
    MIX   r0
    MIX   r1
    ldr   r0, =thumb_runs + 1      @ Thumb LDMIA / STMIA (jit_c_block hands them to jit_ioblk_try too)
    mov   lr, pc
    bx    r0
    bl    wake                     @ (after the Thumb pop; wake keeps r0-r5)
    MIX   r2
    MIX   r0
    MIX   r1
    MIX   r4
    MIX   r5
    COUNT 52, 23                   @ (FIFO 3, RCNT / RTC 10, DISPSTAT 2, SOUNDCNT 3, Thumb 5)
    COUNT 56, 15                   @ (FIFO 2, RCNT / RTC 7, DISPSTAT 2, SOUNDCNT 4)
    add   r0, r10, #8              @ channel (i + 8) & 15, when idle: its registers by one STM (jit_c_block)
    and   r0, r0, #15
    sub   r4, r8, #0x100
    add   r4, r4, r0, lsl #4
    ldrb  r0, [r4, #3]
    add   r11, r11, #1
    tst   r0, #0x80
    bne   7f
    ldr   r1, =SAMP
    and   r0, r10, #0x3F
    add   r1, r1, r0, lsl #6       @ SAD
    ldr   r2, =0xFE00              @ TMR: 1 sample a step, PNT 0
    mov   r5, #4                   @ LEN: 4 words
    ldr   r0, =0x9040007F          @ CNT: start, one-shot, PCM8, panning, volume
    tst   r10, #0x100
    bne   8f
    stmib r4, {r1, r2, r5}         @ SAD, TMR / PNT, LEN (0x404-0x40F), then CNT
    str   r0, [r4]
    COUNT 56, 3
    b     7f
8:  stmia r4, {r0, r1, r2, r5}     @ CNT, SAD, TMR / PNT, LEN (0x400-0x40F)
    COUNT 56, 4
7:
    tst   r10, #31                 @ every 32nd iteration: capture unit 0, one-shot, when idle
    bne   3f
    ldrb  r0, [r8, #8]
    add   r11, r11, #1
    tst   r0, #0x80
    bne   3f
    ldr   r0, =0x02300000
    str   r0, [r8, #0x10]          @ SNDCAP0DAD
    mov   r0, #4
    strh  r0, [r8, #0x14]          @ SNDCAP0LEN
    mov   r0, #0x88
    strb  r0, [r8, #8]             @ SNDCAP0CNT: start, one-shot
    COUNT 28, 1
3:
    and   r0, r10, #15             @ wait for channel i & 15 (at most 512 polls)
    sub   r4, r8, #0x100
    add   r4, r4, r0, lsl #4
    mov   r12, #0
4:  ldrb  r0, [r4, #3]
    add   r12, r12, #1
    tst   r0, #0x80
    beq   5f
    cmp   r12, #512
    blo   4b
    b     6f
5:  ldr   r1, [r6, #24]
    add   r1, r1, #1
    str   r1, [r6, #24]            @ the waits that saw the busy bit fall
6:  add   r11, r11, r12
    ldrh  r1, [r3]
    MIX   r12
    MIX   r1
    add   r10, r10, #1
    str   r9, [r6]                 @ the hash
    str   r10, [r6, #4]            @ the iterations
    str   r11, [r6, #8]            @ the reads of served forms
    b     loop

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
    ldr   r0, [r1, #12]            @ timer 1 reprogrammed: reload 0xFC0F - (entries & 255), stopped and started
    and   r0, r0, #0xFF
    ldr   r2, =0xFC0F
    sub   r0, r2, r0
    strh  r0, [r3, #4]             @ TM1CNT_L
    mov   r0, #0
    strh  r0, [r3, #6]             @ TM1CNT_H: off
    mov   r0, #0xC0
    strh  r0, [r3, #6]             @ on again (the reload taken)
    ldr   r0, [r1, #32]
    add   r0, r0, #3
    str   r0, [r1, #32]            @ (stage 3: the three timer stores)
    ldrb  r0, [r3, #0x3F3]         @ SOUND15CNT's busy byte (a served form: one an entry)
    ldr   r2, [r1, #20]
    add   r2, r0, r2, ror #3
    str   r2, [r1, #20]
    bx    lr
    .pool

wake:                              @ dec05 io7t: the ARM9's wakes (DATA + 60, main RAM: no budget touched) into the
    ldr   r12, [r6, #60]           @ hash, in a block after a run thunk's pop: when the pop emptied the FIFO, the slice
    eor   r9, r9, r12              @ ended at the `bl` (the run's class carried: jit.c jit_ioblk re-derives the budget)
    mul   r12, r9, r7              @ and the ARM9 has woken, counted and sent again; a run thunk without its class
    mov   r9, r12                  @ would leave the ARM7 running on to its next event and read the count before
    bx    lr                       @ (MIX without r2)

    .thumb                         @ dec05 io7t: Thumb STMIA / LDMIA runs (r3 = 0x04000100 kept; r0-r2, r4, r5 out)
thumb_runs:
    mov   r4, r3
    add   r4, #0x34                @ RCNT
    mov   r0, r10                  @ (RCNT: nothing)
    mov   r1, #7
    and   r1, r0
    add   r1, #0x70                @ the RTC
    stmia r4!, {r0, r1}            @ RCNT, RTC (run thunk), r4 = 0x0400013C
    sub   r4, #8
    ldmia r4!, {r0, r1}            @ RCNT (0), RTC (run thunk)
    ldr   r5, =0x04100000
    ldmia r5!, {r2}                @ IPCFIFORECV: a pop (run thunk, class 1), r5 = 0x04100004
    bx    lr
    .align 2
    .pool
    .arm
.endif
