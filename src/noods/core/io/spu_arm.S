/* The fast SPU mixer's channel loop for the ARM builds (ARMv5TE), called by Spu::runSampleFast (spu.cpp) once a
 * sample: void spu_mix_channels_arm(SpuMixCtx *ctx). The same arithmetic as the C loop there, for the cases that
 * are most of a game's sound: an ADPCM or PCM8/PCM16 channel whose timer does not overflow in the sample, or
 * overflows once without reaching the end of the data, the loop position, or an unmapped page. Every other case
 * (PSG, noise, format 3 on 0-7, several steps a sample, the loop position, the end of the data, a read that is not
 * from a mapped 4 KB page) calls spu_arm_chan (Spu::chanSample) before changing anything, which does the channel's
 * whole sample in C; an ADPCM channel steps inline as long as each step is the plain case and hands the rest of
 * the sample's steps to spu_arm_adpcm (Spu::stepAdpcm) at the first that is not. spu_mix (arm) compares this with NooDS's mixer sample by sample.
 * SpuMixCtx: 0 hot, 4 readMap7, 8 spu, 12 enabled, 16 bypass (bit 0 channel 1, bit 1 channel 3), 20 mixL, 24 mixR,
 * 28 ch1 L, 32 ch1 R, 36 ch3 L, 40 ch3 R. Spu::Hot (32 bytes): 0 cur, 4 end, 8 loopPos, 12 value, 16 volL (s16),
 * 18 volR, 20 timer (u16), 22 tmr, 24 rnd (u8), 25 shift, 26 kind (0 PCM8, 1 PCM16, 2 ADPCM), 27 index, 28 toggle.
 * Registers: r0 ctx, r1 channels left, r2 channel, r3 its Hot, r4/r5 mixer L/R, r6 data, r7 timer + 512. */
#if defined(__arm__) && !defined(SPU_NO_ASM)
    .syntax unified
    .arm
    @ perf/layout: one section per function (each carries its own words), so the hot stretch's ordering file can name
    @ spu_batch_arm (src/core/sram/hot_sections.ld; tools/speed/sram_hot.py ranks it like a C function)
    .section .text.spu_mix_channels_arm,"ax",%progbits
    .align 2
    .global spu_mix_channels_arm
    .type spu_mix_channels_arm, %function
spu_mix_channels_arm:
    push    {r4-r11, lr}
    sub     sp, sp, #4                  @ 8-byte aligned at the calls
    ldr     r1, [r0, #12]
    mov     r4, #0
    mov     r5, #0
    cmp     r1, #0
    beq     .Ldone
.Lchan:
    rsb     r8, r1, #0
    and     r8, r8, r1                  @ the lowest channel left (NooDS's order)
    bic     r1, r1, r8
    clz     r8, r8
    rsb     r2, r8, #31
    ldr     r3, [r0, #0]
    add     r3, r3, r2, lsl #5
    ldrh    r7, [r3, #20]
    ldrb    r8, [r3, #26]
    add     r7, r7, #512                @ the timer for the length of a sample
    cmp     r8, #2
    beq     .Ladpcm
    bhi     .Lslow

    @ PCM8 / PCM16: read the sample at cur (memory.read's mapped-page case), then at most one step
    ldr     r10, [r3, #0]
    cmp     r10, #0x10000000            @ Memory::MAP_BYTES
    bhs     .Lslow
    ldr     r9, [r0, #4]
    lsr     r11, r10, #12
    ldr     r9, [r9, r11, lsl #2]
    cmp     r9, #0
    beq     .Lslow
    lsl     r11, r10, #20
    lsr     r11, r11, #20
    cmp     r8, #0
    ldrsbeq r6, [r9, r11]
    lsleq   r6, r6, #8
    bicne   r11, r11, #1
    ldrshne r6, [r9, r11]
    cmp     r7, #0x10000
    strhlo  r7, [r3, #20]
    blo     .Lmix
    ldrh    r9, [r3, #22]
    sub     r11, r7, #0x10000
    add     r11, r11, r9                @ the timer after one reload
    cmp     r11, #0x10000
    bhs     .Lslow                      @ overflows again: several steps
    add     r10, r10, #1
    add     r10, r10, r8                @ cur + 1 (PCM8) or 2 (PCM16)
    ldr     r12, [r3, #4]
    cmp     r10, r12
    bhs     .Lslow                      @ the end of the data
    str     r10, [r3, #0]
    strh    r11, [r3, #20]
    b       .Lmix

    @ ADPCM: the data is the decoder's value before this sample's steps. Each step inline while it is not at the
    @ loop position, not the end of the data and in a mapped page; else the rest of the sample's steps in C
    @ (spu_arm_adpcm = Spu::stepAdpcm, from the timer value that has just overflowed, r7)
.Ladpcm:
    ldr     r6, [r3, #12]
    cmp     r7, #0x10000
    strhlo  r7, [r3, #20]
    blo     .Lmix
    sub     r7, r7, #0x10000            @ the 16-bit timer that overflowed
.Ladpcm_step:
    ldrh    r8, [r3, #22]
    ldr     r10, [r3, #0]               @ cur
    add     r9, r7, r8                  @ the timer after the reload (above 0xFFFF: another step)
    ldr     r8, [r3, #8]
    cmp     r10, r8
    beq     .Ladpcm_c                   @ the loop position (its values are saved there)
    cmp     r10, #0x10000000
    bhs     .Ladpcm_c
    ldr     r8, [r0, #4]
    lsr     r11, r10, #12
    ldr     r8, [r8, r11, lsl #2]
    cmp     r8, #0
    beq     .Ladpcm_c                   @ not a mapped page
    ldrb    r11, [r3, #28]              @ toggle
    ldr     r12, [r3, #4]
    add     lr, r10, r11                @ cur after the step
    cmp     lr, r12
    bhs     .Ladpcm_c                   @ the end of the data
    lsl     r12, r10, #20
    ldrb    r12, [r8, r12, lsr #20]
    cmp     r11, #0
    lsrne   r12, r12, #4
    and     r12, r12, #15               @ the nibble
    str     lr, [r3, #0]
    eor     r11, r11, #1
    strb    r11, [r3, #28]
    ldrb    r11, [r3, #27]              @ index
    ldr     r8, .Ladpcm_table
    lsl     r10, r11, #1
    ldrsh   r8, [r8, r10]               @ adpcmTable[index] (positive)
    mov     r10, r8, asr #3
    tst     r12, #1
    addne   r10, r10, r8, asr #2
    tst     r12, #2
    addne   r10, r10, r8, asr #1
    tst     r12, #4
    addne   r10, r10, r8
    ldr     r8, [r3, #12]               @ value
    tst     r12, #8
    beq     1f
    add     r8, r8, r10
    ldr     r10, .Lmax
    cmp     r8, r10
    movgt   r8, r10
    b       2f
1:  sub     r8, r8, r10
    ldr     r10, .Lmax
    cmn     r8, r10
    rsblt   r8, r10, #0
2:  str     r8, [r3, #12]
    and     r12, r12, #7
    ldr     r8, .Lindex_table
    ldr     r12, [r8, r12, lsl #2]
    adds    r11, r11, r12
    movmi   r11, #0
    cmp     r11, #88
    movgt   r11, #88
    strb    r11, [r3, #27]
    cmp     r9, #0x10000
    strhlo  r9, [r3, #20]
    blo     .Lmix
    sub     r7, r9, #0x10000            @ overflowed again: the next step
    b       .Ladpcm_step
.Ladpcm_c:
    add     r7, r7, #0x10000            @ the overflowed timer, as stepAdpcm takes it
    push    {r0-r3}
    ldr     r0, [r0, #8]
    mov     r1, r2
    mov     r2, r7
    bl      spu_arm_adpcm
    pop     {r0-r3}
    b       .Lmix

    @ anything else: the channel's whole sample in C, data = spu_arm_chan(spu, channel, timer + 512)
.Lslow:
    push    {r0-r3}
    ldr     r0, [r0, #8]
    mov     r1, r2
    mov     r2, r7
    bl      spu_arm_chan
    mov     r6, r0
    pop     {r0-r3}

    @ volume, divider, pan: (v + ((v >> 31) & rnd)) >> shift, v = data * volL / volR (spu.cpp: Spu::spuVol)
.Lmix:
    ldr     r8, [r3, #16]
    ldrb    r9, [r3, #24]
    ldrb    r10, [r3, #25]
    smulbb  r11, r6, r8
    smulbt  r12, r6, r8
    and     lr, r9, r11, asr #31
    add     r11, r11, lr
    mov     r11, r11, asr r10
    and     lr, r9, r12, asr #31
    add     r12, r12, lr
    mov     r12, r12, asr r10
    bic     lr, r2, #2
    cmp     lr, #1
    beq     .Lch13
.Lacc:
    add     r4, r4, r11
    add     r5, r5, r12
.Lnext:
    cmp     r1, #0
    bne     .Lchan
.Ldone:
    str     r4, [r0, #20]
    str     r5, [r0, #24]
    add     sp, sp, #4
    pop     {r4-r11, pc}

    @ channels 1 and 3: kept for the output selection and capture; not mixed when bypassed (SOUNDCNT bit 12/13)
.Lch13:
    lsr     lr, r2, #1
    add     r8, r0, lr, lsl #3
    str     r11, [r8, #28]
    str     r12, [r8, #32]
    ldr     r8, [r0, #16]
    lsr     r8, r8, lr
    tst     r8, #1
    beq     .Lacc
    b       .Lnext

    .align 2
.Ladpcm_table:
    .word   _ZN3Spu10adpcmTableE
.Lindex_table:
    .word   _ZN3Spu10indexTableE
.Lmax:
    .word   0x7FFF
    .size spu_mix_channels_arm, .-spu_mix_channels_arm

/* spu2 (DEVNOTES "Sound mixed in batches"): one channel over a run of samples, for Spu::chanBatch (spu.cpp).
 * int32_t *spu_batch_arm(SpuBatchCtx *c); SpuBatchCtx: 0 Hot *h, 4 out, 8 outEnd, 12 readMap7, 16 Spu *spu,
 * 20 channel, 24 uint16_t *enabled. out: per sample the left and right sums (int32 pairs); each sample adds the
 * channel's (v + c) >> shift, v = data * volL / volR, c = rnd when data < 0 (Spu::spuVol: v < 0 exactly when data < 0,
 * or v = 0, where rnd >> shift = 0 too). PCM8 / PCM16 / ADPCM (h->kind 0-2) only.
 * A budget (r0) counts the steps that stay plain from the position: inside the 4 KB page whose pointer is held (r2,
 * less the page's address, so the byte at a position is [r2, position]), below the end of the data and, for ADPCM,
 * before the loop position. A step with the budget spent takes the long way: the checks one by one, the next page.
 * PCM: the sample at cur (a mapped page; else it stops before the sample and returns its out pointer: chanBatch does
 * it in C), the mix, then no step, one step or several (n = 1 + floor(v0 / r), Spu::stepPcm's arithmetic) inside the
 * budget, else Spu::stepPcm (spu_arm_pcm) for the sample's steps.
 * ADPCM: the mix of the decoder's value, then each step inline while it is plain; at the loop position, the end of
 * the data or an unmapped page the rest of the sample's steps go to Spu::stepAdpcm (spu_arm_adpcm), as in the
 * per-sample kernel above. After a C step it stops when the channel ended (one-shot), returning the out pointer
 * after that sample; after the last sample it returns outEnd. The position, timer and decoder go back into the Hot
 * record. Registers: r0 budget, r1 out, r2 page pointer - page address, r4 cur (ADPCM: the nibble position
 * 2 * cur + toggle), r5 timer, r6 data / ADPCM value, r7 PCM: SOUNDTMR, ADPCM: 2 * index, r8 outEnd, r9 volL | volR << 16,
 * r10 rnd, r11 shift; r3, r12, lr scratch. Stack: the frame below. */
#define BS_H    0
#define BS_MAP  4
#define BS_END  12
#define BS_LOOP 16
#define BS_SPU  20
#define BS_CH   24
#define BS_EN   28
#define BS_OUT  32
#define BS_SIZE 36
    .section .text.spu_batch_arm,"ax",%progbits
    .align 2
    .global spu_batch_arm
    .type spu_batch_arm, %function
spu_batch_arm:
    push    {r4-r11, lr}
    sub     sp, sp, #BS_SIZE + 8            @ (36 + 44: 8-byte aligned at the calls)
    ldm     r0, {r0-r6}                     @ h, out, outEnd, map, spu, channel, enabled
    mov     r8, r2
    stm     sp, {r0, r3}
    add     r2, sp, #BS_SPU
    stm     r2, {r4-r6}
    ldrh    r12, [r0, #22]
    ldr     r3, [r0, #4]
    str     r3, [sp, #BS_END]
    ldr     r3, [r0, #8]
    str     r3, [sp, #BS_LOOP]
    ldr     r4, [r0, #0]
    ldrh    r5, [r0, #20]
    ldr     r9, [r0, #16]
    ldrb    r10, [r0, #24]
    ldrb    r11, [r0, #25]
    ldrb    r3, [r0, #26]
    cmp     r3, #1
    beq     .Lb16
    bhi     .Lbadpcm

    @ the mix of r6 into the next out pair (r3, r12, lr scratch; the loads placed away from their use)
    .macro BMIX
    ldr     r3, [r1]
    and     r12, r10, r6, asr #31
    smlabt  lr, r6, r9, r12
    smlabb  r12, r6, r9, r12
    add     r3, r3, r12, asr r11
    ldr     r12, [r1, #4]
    str     r3, [r1], #8
    add     r12, r12, lr, asr r11
    str     r12, [r1, #-4]
    .endm

    @ ---- PCM8 / PCM16 ----
    .macro BPCM size, lbl
\lbl\()_start:
    ldr     r0, [sp, #BS_H]
    ldrh    r7, [r0, #22]                   @ SOUNDTMR
\lbl\()_page:                               @ the page of cur and the budget: steps inside it and below the end
    cmp     r4, #0x10000000                 @ Memory::MAP_BYTES
    bhs     .Lbpcm_out
    ldr     r3, [sp, #BS_MAP]
    mov     r12, r4, lsr #12
    ldr     r2, [r3, r12, lsl #2]
    cmp     r2, #0
    beq     .Lbpcm_out                      @ not a mapped page: C does this sample
    sub     r2, r2, r12, lsl #12
    mov     r12, r4, lsl #20
    rsb     r0, r12, #0xFF000000
    add     r0, r0, #0x00F00000
    mov     r0, r0, lsr #20                 @ 0xFFF - (cur & 0xFFF)
    ldr     r3, [sp, #BS_END]
    sub     r3, r3, r4
    sub     r3, r3, #1                      @ end - cur - 1 (signed)
    .if \size == 2
    mov     r0, r0, lsr #1
    mov     r3, r3, asr #1
    .endif
    cmp     r3, r0
    movlt   r0, r3
    cmp     r0, #0
    movlt   r0, #0
\lbl\()_loop:
    cmp     r1, r8
    bhs     .Lbpcm_out
    .if \size == 1
    ldrsb   r6, [r2, r4]
    mov     r6, r6, lsl #8
    .else
    bic     r3, r4, #1
    ldrsh   r6, [r2, r3]
    .endif
    BMIX
    add     r5, r5, #512
    cmp     r5, #0x10000
    blo     \lbl\()_loop
    sub     r12, r5, #0x10000
    add     lr, r12, r7                     @ the timer after one reload
    cmp     lr, #0x10000
    bhs     \lbl\()_multi                   @ overflows again: several steps
    subs    r0, r0, #1
    bmi     \lbl\()_last                    @ the step leaves the page or reaches the end
    add     r4, r4, #\size
    mov     r5, lr
    b       \lbl\()_loop
\lbl\()_last:                               @ one step: below the end? then a new page and budget
    mov     r0, #0
    ldr     r3, [sp, #BS_END]
    add     r12, r4, #\size
    cmp     r12, r3
    bhs     \lbl\()_c
    mov     r4, r12
    mov     r5, lr
    b       \lbl\()_page
\lbl\()_multi:                              @ r12 = v0 = timer + 512 - 0x10000: n = 1 + floor(v0 / r)
    rsb     lr, r7, #0x10000                @ r = 0x10000 - SOUNDTMR
    mov     r3, #1
1:  cmp     r12, lr
    subhs   r12, r12, lr
    addhs   r3, r3, #1
    bhs     1b
    cmp     r3, r0
    bgt     \lbl\()_c                       @ past the budget: stepPcm (the end, a new page)
    sub     r0, r0, r3
    add     r4, r4, r3, lsl #(\size - 1)
    add     r5, r7, r12                     @ SOUNDTMR + v0 mod r
    b       \lbl\()_loop
\lbl\()_c:                                  @ Spu::stepPcm(channel, timer + 512), the sample's steps
    ldr     r0, [sp, #BS_H]
    str     r4, [r0, #0]
    ldr     r0, [sp, #BS_SPU]
    mov     r2, r5
    str     r1, [sp, #BS_OUT]
    ldr     r1, [sp, #BS_CH]
    bl      spu_arm_pcm
    ldr     r1, [sp, #BS_OUT]
    ldr     r0, [sp, #BS_H]
    ldr     r4, [r0, #0]
    ldrh    r5, [r0, #20]
    ldr     r3, [sp, #BS_EN]
    ldrh    r3, [r3]
    ldr     r12, [sp, #BS_CH]
    mov     r3, r3, lsr r12
    tst     r3, #1
    beq     .Lbpcm_end                      @ ended (one-shot): stop after this sample
    b       \lbl\()_start
    .endm

    BPCM    1, .Lb8
.Lb16:
    BPCM    2, .Lb16x
.Lbpcm_out:
    ldr     r0, [sp, #BS_H]
    str     r4, [r0, #0]
    strh    r5, [r0, #20]
.Lbpcm_end:
    mov     r0, r1
    add     sp, sp, #BS_SIZE + 8
    pop     {r4-r11, pc}

    @ ---- ADPCM ----
.Lbadpcm:
    @ r5 = timer - 65536. Register shifts use only the low byte of r11,
    @ leaving room above it for the reload period (1..65536).
    rsb     r12, r12, #0x10000
    orr     r11, r11, r12, lsl #8
    sub     r5, r5, #0x10000
    ldrb    r3, [r0, #28]
    ldrb    r7, [r0, #27]
    add     r4, r3, r4, lsl #1
    ldr     r6, [r0, #12]
    lsl     r7, r7, #1                      @ byte offset in adpcmTable
    mov     r0, #0
.Lba_loop:
    cmp     r1, r8
    bhs     .Lba_out
    ldr     r3, [r1]
    and     r12, r10, r6, asr #31
    smlabt  lr, r6, r9, r12
    smlabb  r12, r6, r9, r12
    add     r3, r3, r12, asr r11
    ldr     r12, [r1, #4]
    adds    r5, r5, #512
    add     r12, r12, lr, asr r11
    stm     r1!, {r3, r12}
    bmi     .Lba_loop
.Lba_step:
    subs    r0, r0, #1
    bmi     .Lba_look
.Lba_have:
    ldr     r3, .Lb_adpcm_table
    ldrb    r12, [r2, r4, lsr #1]
    tst     r4, #1
    ldrh    r3, [r3, r7]
    movne   r12, r12, lsr #4
    add     r4, r4, #1
    lsls    lr, r12, #31                    @ N = bit 0, C = bit 1
    mov     lr, r3, lsr #3
    addmi   lr, lr, r3, lsr #2
    addcs   lr, lr, r3, lsr #1
    lsls    r12, r12, #29                   @ N = bit 2, C = sign
    addmi   lr, lr, r3
    rsbcc   lr, lr, #0
    add     r6, r6, lr
    @ Twice the index delta: -2 for 0..3, 4*magnitude - 12 for 4..7.
    addmi   r7, r7, r12, lsr #27
    submi   r7, r7, #12
    subpl   r7, r7, #2
    @ C still selects addition. Test -65536..-1 after subtracting
    @ 32768 (add) or 32769 (subtract). A zero positive step preserves
    @ a -32768 header, while a zero negative step clips to -32767.
    sbc     r3, r6, #0x8000
    cmn     r3, #0x10000
    bcc     .Lba_clip
.Lba_index:
    cmp     r7, #176
    bhi     .Lba_bound
.Lba_reload:
    subs    r5, r5, r11, lsr #8
    bmi     .Lba_loop
    b       .Lba_step
.Lba_clip:
    cmp     r6, #0
    ldr     r6, .Lb_max
    rsbmi   r6, r6, #0
    b       .Lba_index
.Lba_bound:
    movmi   r7, #0
    movpl   r7, #176
    b       .Lba_reload
.Lba_look:                                  @ the budget is spent: the loop position, the end, the page
    ldr     r3, [sp, #BS_LOOP]
    cmp     r3, r4, lsr #1
    beq     .Lba_c                          @ the loop position (its values are saved there)
    mov     r0, r3, lsl #1
    subs    r0, r0, r4                      @ steps before it (when it is ahead)
    mvnls   r0, #0x80000000                 @ (behind: no limit)
    ldr     r3, [sp, #BS_END]
    mov     r3, r3, lsl #1
    sub     r3, r3, #1                      @ 2 * end - 1: the first position whose step reaches the end
    subs    r3, r3, r4
    bls     .Lba_c                          @ this step reaches the end
    cmp     r3, r0
    movlo   r0, r3
    mov     lr, r4, lsr #1
    cmp     lr, #0x10000000                 @ Memory::MAP_BYTES
    bhs     .Lba_c
    ldr     r3, [sp, #BS_MAP]
    mov     r12, lr, lsr #12
    ldr     r2, [r3, r12, lsl #2]
    cmp     r2, #0
    beq     .Lba_c                          @ not a mapped page
    sub     r2, r2, r12, lsl #12
    orr     r3, r4, #0x1F00
    orr     r3, r3, #0xFF
    add     r3, r3, #1
    sub     r3, r3, r4                      @ steps inside the page
    cmp     r3, r0
    movlo   r0, r3
    sub     r0, r0, #1                      @ this step
    b       .Lba_have
.Lba_c:                                     @ Spu::stepAdpcm(channel, timer): this step and the rest of the sample's
    ldr     r0, [sp, #BS_H]
    and     r3, r4, #1
    strb    r3, [r0, #28]
    mov     r3, r4, lsr #1
    str     r3, [r0, #0]
    str     r6, [r0, #12]
    lsr     r7, r7, #1
    strb    r7, [r0, #27]
    ldr     r0, [sp, #BS_SPU]
    add     r2, r5, #0x10000
    str     r1, [sp, #BS_OUT]
    ldr     r1, [sp, #BS_CH]
    bl      spu_arm_adpcm
    ldr     r1, [sp, #BS_OUT]
    ldr     r0, [sp, #BS_H]
    ldrb    r3, [r0, #28]
    ldr     r4, [r0, #0]
    add     r4, r3, r4, lsl #1
    ldr     r6, [r0, #12]
    ldrb    r7, [r0, #27]
    lsl     r7, r7, #1
    ldrh    r5, [r0, #20]
    sub     r5, r5, #0x10000
    ldr     r3, [sp, #BS_EN]
    ldrh    r3, [r3]
    ldr     r12, [sp, #BS_CH]
    mov     r3, r3, lsr r12
    mov     r0, #0
    tst     r3, #1
    bne     .Lba_loop
    b       .Lba_end                        @ ended (one-shot): stop after this sample
.Lba_out:
    ldr     r0, [sp, #BS_H]
    and     r3, r4, #1
    strb    r3, [r0, #28]
    mov     r3, r4, lsr #1
    str     r3, [r0, #0]
    str     r6, [r0, #12]
    lsr     r7, r7, #1
    strb    r7, [r0, #27]
    strh    r5, [r0, #20]
.Lba_end:
    mov     r0, r1
    add     sp, sp, #BS_SIZE + 8
    pop     {r4-r11, pc}
    .align 2
.Lb_adpcm_table:
    .word   _ZN3Spu10adpcmTableE
.Lb_max:
    .word   0x7FFF
    .size spu_batch_arm, .-spu_batch_arm
    .section .note.GNU-stack,"",%progbits
#endif
