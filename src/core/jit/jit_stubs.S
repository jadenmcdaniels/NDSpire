@ M4 JIT: the shared stubs (ARM builds only). Translated code reaches these with bl/b; r11 is the CPU's interp_cpu_t
@ (offsets generated from the struct: jit_offsets.c -> jit_offsets.h), r12 the cycle budget, r4-r9 guest r0-r5, r10
@ guest lr, the host CPSR the guest's NZCVQ. Everything here is kept in one section so the hot stubs share a few
@ I-cache lines (DESIGN 2.1 "Memory stub", gpSP DEVNOTES.md:557-561).
@ The code is position-independent: jit_attach copies [stub_enter, stub_enter + jit_stubs_bytes) to the start of
@ each CPU's arena (heap memory, allocated only when the JIT is on) and translated code calls that copy, so every
@ branch between translated code and a stub stays inside one arena (at most 2 MB: always in bl reach, wherever the
@ heap puts it). Nothing here branches out of the copy: the C paths are called through st->jit_cfn[]
@ (review-jit-hw finding 2: no .jit section in the image any more).
#include "jit_offsets.h"
#include "jit_config.h"
#define JX_HIT 1
#define JX_DIRECT 2
#define JX_INDIRECT 3
#define JX_RESUME 4
#define JX_INVAL_C 5
#define JX_INVAL_U 6
#define NZCVQ 0xF8000000

    .syntax unified
    .arch armv5te
    .arm
    .section .text.stub_all, "ax", %progbits
    .balign 32

.macro FN name
    .global \name
    .type \name, %function
\name:
.endm

@ ---- entry: uint32_t stub_enter(interp_cpu_t *st, uint32_t code, int32_t budget) -> exit reason (JX_*) ----
@ Every msr cpsr_f here takes NZCVQ only (an mrs value, or the guest's word and 0xF8000000): the guest CPSR's bits
@ 26:24 are kept in the state block, never written to the host, where bit 24 is the ARM926EJ-S J bit (an MSR that
@ changes it is UNPREDICTABLE in a privileged mode: review-jit-hw finding 1). jit_fuzz checks every msr of the stubs.
@ The block is entered with lr = stub_ret0, which leaves through this frame: translated code never reads lr before it
@ writes it, but a stale `bx lr` at the start-up self-test's block entry returns to C instead of looping on the entry
@ (review-jit2-hw finding 1; jit_selftest_mask). dec12 block-head: a checked entry's bl stub_hit leaves lr = the
@ body, so the self-test's block reloads lr with stub_ret0 as its first body word (jit.c jit_selftest_mask).
FN stub_enter
    push  {r3-r11, lr}
    mov   r11, r0
    mov   r12, r2
    ldr   r0, [r11, #JO_CPSR]
    ldmia r11, {r4-r9}
    ldr   r10, [r11, #56]
    and   r0, r0, #NZCVQ
    msr   cpsr_f, r0
    adr   lr, stub_ret0
    bx    r1
FN stub_ret0
    mov   r0, #0xBB
    pop   {r3-r11, pc}

@ ---- leaving: r0 = reason; the pinned registers, the budget and the flags go back to the state block ----
FN stub_leave
    stmia r11, {r4-r9}
    str   r10, [r11, #56]
    str   r12, [r11, #JO_BUDGET]
    mrs   r1, cpsr
    ldr   r2, [r11, #JO_CPSR]
    and   r1, r1, #NZCVQ
    bic   r2, r2, #NZCVQ
    orr   r2, r2, r1
    str   r2, [r11, #JO_CPSR]
    pop   {r3-r11, pc}

@ dec12 block-head: every checked entry is `bl stub_hit` (jit_int.h): the budget test the four-word head had in line,
@ shared. r3 = r12's sign bit; a nonnegative budget returns to the body (bx lr), a negative one ends the slice.
@ No flag is written (the host flags are the guest's). jit.c jit_selftest_mask and tests/suites/jit_mem check both.
FN stub_hit                        @ from a checked entry: lr = the block's body, [lr, #-8] = its pc | T
    mov   r3, r12, lsr #31
    add   pc, pc, r3, lsl #2       @ (pc reads as this + 8: r3 = 0 the bx lr, r3 = 1 the ldr after it)
    nop
    bx    lr
    ldr   r0, [lr, #-8]
    str   lr, [r11, #JO_SITE]      @ (the next slice starts there)
    str   r0, [r11, #JO_ARG]
    stmia r11, {r4-r9}             @ (stage 5 step 3: stub_leave in line, the common slice end: one place, no branch)
    str   r10, [r11, #56]
    str   r12, [r11, #JO_BUDGET]
    mrs   r1, cpsr
    ldr   r2, [r11, #JO_CPSR]
    and   r1, r1, #NZCVQ
    bic   r2, r2, #NZCVQ
    orr   r2, r2, r1
    str   r2, [r11, #JO_CPSR]
    mov   r0, #JX_HIT
    pop   {r3-r11, pc}
FN stub_exit_direct                @ an unlinked direct exit: lr = the address after its bl
    str   lr, [r11, #JO_SITE]
    mov   r0, #JX_DIRECT
    b     stub_leave
FN stub_inval_c                    @ the checked entry of an invalidated block (lr = P + 8)
    ldr   r0, [lr, #-8]
    str   lr, [r11, #JO_SITE]
    str   r0, [r11, #JO_ARG]
    mov   r0, #JX_INVAL_C
    b     stub_leave
FN stub_inval_u                    @ its unchecked entry (lr = P + 12)
    ldr   r0, [lr, #-12]
    sub   lr, lr, #4
    str   lr, [r11, #JO_SITE]
    str   r0, [r11, #JO_ARG]
    mov   r0, #JX_INVAL_U
    b     stub_leave

@ ---- a record the emitter does not translate: r0 = the record, the budget exact; the interpreter runs it ----
FN stub_fallback
    stmia r11, {r4-r9}
    str   r10, [r11, #56]
    str   r12, [r11, #JO_BUDGET]
    str   lr,  [r11, #JO_SITE]
    mrs   r1, cpsr
    ldr   r2, [r11, #JO_CPSR]
    and   r1, r1, #NZCVQ
    bic   r2, r2, #NZCVQ
    orr   r2, r2, r1
    str   r2, [r11, #JO_CPSR]
    mov   r1, r0
    mov   r0, r11
    ldr   ip, [r11, #JO_CFN_FALLBACK]
    blx   ip                       @ jit_c_fallback(st, rec) -> 0 = go on in the block, else the exit reason
    cmp   r0, #0
    popne {r3-r11, pc}
    ldr   r0, [r11, #JO_CPSR]
    ldmia r11, {r4-r9}
    ldr   r10, [r11, #56]
    ldr   r12, [r11, #JO_BUDGET]
    and   r0, r0, #NZCVQ
    msr   cpsr_f, r0
    ldr   pc, [r11, #JO_SITE]

@ ---- indirect branches: r0 is the raw target, lr identifies the call site. Each
@ source state has a table of {key, checked entry, key, checked entry} sets. The
@ guest flags are live through the probe; r3 saves them across the comparisons.
.macro INDIRECT name, shl, table, skip, thumb, fused=0
FN \name
  .if \thumb
    eor   r1, r0, r0, lsr #8
    mov   r1, r1, lsl #(\shl - JO_LA_TBITS)
    mov   r1, r1, lsr #(32 - JO_LA_TBITS)
    add   r1, r11, r1, lsl #4
  .else
    mov   r1, r0, lsl #(\shl - JO_LA_ABITS)
    mov   r1, r1, lsr #(32 - JO_LA_ABITS)
    add   r1, r11, r1, lsl #4
    .if JO_LA_ARM_EXTRA
      add r1, r1, #JO_LA_ARM_EXTRA
    .endif
  .endif
    mrs   r3, cpsr
    ldr   r2, [r1, #\table]
    cmp   r2, r0
    ldreq r2, [r1, #\table + 4]
    beq   1f
    ldr   r2, [r1, #\table + 8]
    cmp   r2, r0
    bne   3f
    ldr   r2, [r1, #\table + 12]
1:  tst   r2, #2
    bne   2f
  .if \fused
    cmp   r12, #0                  @ dec06 jitfmt: the checked entry's budget test here, where the guest flags are in r3
    addge r2, r2, #4               @ (not used up: the body, as stub_hit's bx lr would go; used up: the entry, its hit)
  .endif
    msr   cpsr_f, r3
  .if \skip
    add   pc, r2, #4
  .else
    bx    r2
  .endif
@ Keep every restore before r3 is reused as the interworking target.
2:  msr   cpsr_f, r3
    mov   r3, r2
  .if \skip
    b     stub_ind_flip_nc
  .else
    b     stub_ind_flip
  .endif
@ cpu-stubs P4: a miss goes on with the guest's flags in r3 (not restored here) and the site's class in its bits 8-9,
@ as the kind word after the call site has it (jit_emit.c emit_indirect picks the probe by that class): 0 a check point
@ (also stub_eret's sites), JI_NOCHECK (0x100) the _nc probes, JI_FUSED (0x200) the _f probes. So the miss path never
@ reads the kind word as data (a D-miss each: it lies in translated code; jit-dense2: nor does jit.c, which takes the
@ class from jit_hflags, so jitfmt bit 16 leaves the word out). (After the flip path: jit_fuzz's msr check
@ takes the nearest earlier writer of an msr's register in the image, which must be the mrs or an `and` within NZCVQ.)
3:  and   r3, r3, #NZCVQ
  .if \skip
    orr   r3, r3, #0x100
  .elseif \fused
    orr   r3, r3, #0x200
  .endif
    b     stub_ind_miss_\thumb
.endm
INDIRECT stub_ind_arm, 30, JO_LA_ARM, 0, 0
INDIRECT stub_ind_thumb, 31, JO_LA_THUMB, 0, 1
@ the same for the indirect branches that are no check point in slice mode (the Thumb BLX reg and a BL suffix
@ without its prefix: interp_decode_one returns before it picks the _S handler): the target's unchecked entry
INDIRECT stub_ind_arm_nc, 30, JO_LA_ARM, 1, 0
INDIRECT stub_ind_thumb_nc, 31, JO_LA_THUMB, 1, 1
@ dec06 jitfmt (headless jitfmt bit 0, nds_jit_fmt): the check points' probes with the checked entry's test in the stub
@ (cmp r12, #0 between the probe and the flags' restore): a budget not used up enters the body, so the block's
@ bl stub_hit and its test (dec12 block-head; before it the head's in-line test) are not run and its head's word not
@ fetched; a budget used up enters the checked entry, which leaves through stub_hit as before. An empty entry's code
@ + 4 is stub_ind_miss (as for the _nc probes); a dead block's P + 8 is stub_inval_u, whose path equals stub_inval_c's when
@ the budget is not used up (jit_step_post: JX_INVAL_C's jit_check is then false); a forwarded one's goes to the new
@ body. stub_eret keeps the plain probes.
INDIRECT stub_ind_arm_f, 30, JO_LA_ARM, 0, 0, 1
INDIRECT stub_ind_thumb_f, 31, JO_LA_THUMB, 0, 1, 1
@ a lookaside hit that changes T (step 8; only BX / BLX reg, ldr pc and ldm pc on the ARM9 can: jit.c jit_step):
@ r3 = the target's checked entry | 2. T flipped in the state word and NooDS's mirror as jit_indirect flips it (the
@ word's NZCV are stale while translated code runs: the exits merge the host's), then on into the target.
FN stub_ind_flip
    ldr   r2, [r11, #JO_CPSR]
    eor   r2, r2, #0x20
    str   r2, [r11, #JO_CPSR]
    ldr   r1, [r11, #JO_NOODS_CPSR]
    str   r2, [r1]
    bic   r3, r3, #2
    bx    r3
FN stub_ind_flip_nc
    ldr   r2, [r11, #JO_CPSR]
    eor   r2, r2, #0x20
    str   r2, [r11, #JO_CPSR]
    ldr   r1, [r11, #JO_NOODS_CPSR]
    str   r2, [r1]
    bic   r3, r3, #2
    add   pc, r3, #4
@ jit-dense2 (JF_NOKIND): every miss leaves with its class in jit_hflags bits 8-9 (jit.c jit_step_post reads it there,
@ not in a kind word after the call site): the walk's misses (.Lind_out) as the probe's miss path stored it; an empty
@ entry entered at its code, a check point (the plain probes, a fused one whose budget is used up); at its code + 4,
@ stub_ind_miss, JI_NOCHECK (the _nc probes; a fused one whose budget is not used up, where jit_check is false anyway)
FN stub_ind_empty                  @ what an empty lookaside entry points at: a miss from either probe (its code + 4,
    b     .Lind_empty              @ the body offset JB_BODY - JB_CHECKED that _nc and _f probes add, is stub_ind_miss)
FN stub_ind_miss
    mov   r3, #0x100               @ JI_NOCHECK (r1-r3 are free here: the probe restored the flags from r3)
    str   r3, [r11, #JO_HFLAGS]
.Lind_class:                       @ jit_hflags = the class
    str   r0, [r11, #JO_ARG]
    str   lr, [r11, #JO_SITE]
    mov   r0, #JX_INDIRECT
    b     stub_leave
.Lind_empty:
    mov   r3, #0                   @ a check point
    str   r3, [r11, #JO_HFLAGS]
    b     .Lind_class

@ ---- step 7: a lookaside miss whose target is compiled, without the dispatcher (jit.c jit_step's lookup for the case
@ it would only enter): r0 = the raw target, r1 = the probed set, r3 = the guest's NZCVQ | the site's class (the
@ probe's: JI_NOCHECK, JI_FUSED or 0; the host flags are not the guest's here), lr = the site. Only when the target
@ keeps the source state, aligned (a T change or an odd target goes to C, which also makes flip entries), the record
@ is no check point or the budget is not used up (else the slice ends: jit_step_post's jit_check), the map epoch is the
@ one the JIT checked its blocks at, and either (cpu-stubs P4) the second-level lookaside holds the target (bit 1 of
@ jit_lafast: jit.c jit_la2_slot, made where the lookaside is made, emptied with it) or the interpreter's block for
@ the key is in its hash slot, valid, checked in this epoch (interp_find's fast case) with compiled, live code (then
@ the pair goes into the second level too). Then the lookaside entry as jit_step makes it and on into the target: its
@ checked entry (it passes: the budget is not negative) or, for no check point and the fused probes, its body.
@ Anything else: stub_ind_miss as before. The two states' heads differ only in the state test, the second level's
@ index and the lookaside table; stub_ind_walk is theirs in common (cpu-stubs P4: one copy; the stubs' copy
@ 7,984 -> 7,792 bytes with the second level). ----
.macro INDMISS thumb, table
FN stub_ind_miss_\thumb
    str   r3, [r11, #JO_HFLAGS]    @ (an `and` within NZCVQ | the class: every msr below takes NZCVQ only)
  .if \thumb
    tst   r0, #1
    beq   .Lind_out                @ to ARM: a T change
    mov   r2, r0, lsr #1           @ jit_la2_slot: ((raw >> 1) ^ (raw >> 13)) mod JIT_LA2_N (Thumb)
    eor   r2, r2, r0, lsr #13
  .else
    tst   r0, #3
    bne   .Lind_out                @ to Thumb (a T change) or unaligned
    mov   r2, r0, lsr #2           @ ((raw >> 2) ^ (raw >> 14)) mod JIT_LA2_N (ARM)
    eor   r2, r2, r0, lsr #14
  .endif
    add   r1, r1, #\table          @ the probed set's address
    b     stub_ind_walk
.endm
    INDMISS 0, JO_LA_ARM
    INDMISS 1, JO_LA_THUMB
@ r0 = the raw target, r1 = the set, r2 = the second level's index (not yet masked), jit_hflags = NZCVQ | the class
FN stub_ind_walk
    tst   r3, #0x100               @ JI_NOCHECK
    bne   1f
    cmp   r12, #0
    blt   .Lind_out                @ a check point and the budget is used up: the slice ends here
1:  ldrb  r3, [r11, #JO_LAFAST]
    tst   r3, #1
    beq   .Lind_out                @ lockstep, jitla=0, jitx, a count: the dispatcher
    push  {r4-r6}
    ldr   r5, [r11, #JO_EPOCHP]
    ldr   r4, [r11, #JO_ESEEN]
    ldr   r5, [r5]
    cmp   r5, r4
    bne   8f                       @ the map epoch moved: jit_epoch first
    tst   r3, #2
    beq   2f                       @ no second level (jitla2=0)
    ldr   r6, [r11, #JO_LA2]
    mov   r2, r2, lsl #(32 - JO_LA2_BITS)
    add   r6, r6, r2, lsr #(29 - JO_LA2_BITS)   @ &la2[index]: {raw target, checked entry}
    ldr   r4, [r6]
    cmp   r4, r0
    bne   2f
    ldr   r4, [r6, #4]             @ the checked entry (an empty pair's key 0 leads to stub_ind_empty: the miss path)
    ldr   r2, [r11, #JO_NLA2]
    add   r2, r2, #1
    str   r2, [r11, #JO_NLA2]
    b     6f
2:  mov   r3, r0, lsr #1           @ interp_hash_key: ((k >> 1) ^ (k >> 13) ^ (k >> 22)) & (IP_HASH - 1)
    eor   r3, r3, r0, lsr #13
    eor   r3, r3, r0, lsr #22
    mov   r3, r3, lsl #(32 - JO_HASH_BITS)
    mov   r3, r3, lsr #(32 - JO_HASH_BITS)
    add   r4, r11, #(JO_HTAB & 0xFF00)
    add   r4, r4, #(JO_HTAB & 0xFF)
    ldr   r3, [r4, r3, lsl #2]     @ b
    cmp   r3, #0
    beq   8f
    ldr   r4, [r3]                 @ b->key
    cmp   r4, r0
    bne   8f
    ldrb  r4, [r3, #JO_B_VALID]
    cmp   r4, #0
    beq   8f
    ldr   r4, [r3, #JO_B_EPOCH]
    cmp   r4, r5                   @ (r5 = *epoch)
    bne   8f
    ldr   r4, [r11, #JO_BLOCKS]
    sub   r3, r3, r4
    mov   r3, r3, lsr #2           @ (b - blocks) / 4: a multiple of 11
    mov   r4, #0xA3                @ 0xBA2E8BA3 = 11^-1 mod 2^32
    orr   r4, r4, #0x8B00
    orr   r4, r4, #0x2E0000
    orr   r4, r4, #0xBA000000
    mul   r5, r3, r4               @ the block index
    ldr   r4, [r11, #JO_JIT]
    ldr   r4, [r4, #JO_J_BLK]
    add   r4, r4, r5, lsl #4       @ &j->blk[i]
    ldrb  r5, [r4, #JO_JB_DEAD]
    ldr   r4, [r4]                 @ its code
    cmp   r5, #0
    bne   8f
    cmp   r4, #0
    beq   8f
    add   r4, r4, #4               @ the checked entry
    ldrb  r3, [r11, #JO_LAFAST]
    tst   r3, #2
    strne r0, [r6]                 @ into the second level (r6 = the probed pair)
    strne r4, [r6, #4]
6:  ldr   r2, [r1]                 @ the entry: way 0 to way 1, the target in way 0
    ldr   r3, [r1, #4]
    str   r2, [r1, #8]
    str   r3, [r1, #12]
    str   r0, [r1]
    str   r4, [r1, #4]
    ldr   r2, [r11, #JO_HFLAGS]
    tst   r2, #0x300               @ no check point, or JI_FUSED (its budget was tested above): the body
    addne r4, r4, #4
    ldr   r5, [r11, #JO_NLAFAST]
    mov   r3, r4
    add   r5, r5, #1
    str   r5, [r11, #JO_NLAFAST]
    pop   {r4-r6}
    msr   cpsr_f, r2
    bx    r3
8:  pop   {r4-r6}
.Lind_out:
    ldr   r3, [r11, #JO_HFLAGS]
    msr   cpsr_f, r3
    b     .Lind_class              @ (jit_hflags keeps NZCVQ | the class)

@ ---- memory: r0 = address, r1 = value (stores); loads return r0 or their pinned register. r2, r3 and (loads) r1 are scratch. The fast
@ path uses the 16 KB page's TLB entry (host - guest) | flags and naturally aligned host transfers (interp.h).
@ The C path jit_c_mem serves slow accesses as the interpreter's RDX/WRX do. No stub changes the flags: a slow
@ path can end the slice (a store to IME, IPCSYNC...), and the CPSR an interrupt then saves must be the guest's.
@ Test only the bits that inhibit this direction. Keep r0 intact for the C path.
.macro TLB9
    ldr   r3, [r11, #JO_TLB]
    mov   r2, r0, lsr #14
    ldr   r2, [r3, r2, lsl #2]
.endm

.macro READ9 name, kind, half, insn, data=r0
FN stub9_\name
    TLB9
    and   r3, r2, #1
    bic   r2, r2, #7
  .if \half
    add   pc, pc, r3, lsl #4
    nop
    bic   r0, r0, #1
    \insn \data, [r2, r0]
    bx    lr
    nop
  .else
    add   pc, pc, r3, lsl #3
    nop
    \insn \data, [r2, r0]
    bx    lr
  .endif
    b     .Lread\kind
.endm

.macro WRITE9 name, kind, mask, insn, data=r1
FN stub9_\name
    TLB9
  .if \mask
    and   r3, r2, #2
    bic   r2, r2, #7
    add   pc, pc, r3, lsl #3
    nop
    bic   r0, r0, #\mask
    \insn \data, [r2, r0]
    bx    lr
    nop
  .else
    and   r3, r2, #6
    bic   r2, r2, #7
    add   pc, pc, r3, lsl #2
    nop
    strb  r1, [r2, r0]
    bx    lr
    b     0f
    nop
    b     0f
    nop
  .endif
0:
  .ifnc \data,r1
    mov   r1, \data
  .endif
    b     .Lwrite\kind
.endm

@ Untag the bias even on readable code pages. A misaligned word or a protected read goes
@ through jit_c_mem with the original flags and bus address.
.macro WORD9 name, data
FN stub9_\name
    ldr   r3, [r11, #JO_TLB]
    mov   r2, r0, lsr #14
    mrs   r1, cpsr
    ldr   r2, [r3, r2, lsl #2]
    tst   r0, #3
    tsteq r2, #1
    bic   r2, r2, #7
    bne   .Lword9_slow
  .ifc \data,r0
    .global stub9_ld32_load
stub9_ld32_load:
  .endif
    ldr   \data, [r2, r0]
    msr   cpsr_f, r1
    bx    lr
.endm
    WORD9 ld32, r0
    .irp n,4,5,6,7,8,9,10
    mov   r0, r\n                @ alternate entry for ldr rN, [rN]
    WORD9 ld32_\n, r\n
    .endr
.Lword9_slow:
    msr   cpsr_f, r1
    mov   r2, #0
    b     stub_mem_slow
    .irp k,1,2,3,4
.Lread\k:
    mov   r2, #\k
    b     stub_mem_slow
    .endr
    .irp n,4,5,6,7,8,9,10
    READ9 ld16_\n, 1, 1, ldrh, r\n
    READ9 ld8_\n, 2, 0, ldrb, r\n
  @ The four most frequent store sources get a full path. Others share the generic store.
  .if \n < 8
    WRITE9 st32_\n, 5, 3, str, r\n
  .else
FN stub9_st32_\n
    mov   r1, r\n
    b     stub9_st32
  .endif
    .endr

@ jit_c_mem can redirect a normal continuation through one two-word slot.
FN stub9_ldret
    .irp n,4,5,6,7,8,9,10
    mov   r\n, r0
    ldr   pc, [r11, #JO_ARG]
    .endr

    READ9 ld16, 1, 1, ldrh
    READ9 ld8, 2, 0, ldrb
    READ9 lds16, 3, 1, ldrsh
    READ9 lds8, 4, 0, ldrsb
    WRITE9 st32, 5, 3, str
    WRITE9 st16, 6, 1, strh
    WRITE9 st8, 7, 0, strb
.macro TLBE7
    ldr   r3, [r11, #JO_TLB]
    mov   r2, r0, lsr #14
    cmp   r2, #0x4000
    ldrlo r2, [r3, r2, lsl #2]
    movhs r2, #7
.endm
@ Guard the ARM7 table's 256 MB range before the lookup. The same
@ predicate gates the access, including alignment for its loads.
.macro LOAD7 name, kind, amask, insn
FN stub7_\name
    ldr   r3, [r11, #JO_TLB]
    mov   r2, r0, lsr #14
    mrs   r1, cpsr
    tst   r0, #(0xf0000000 | \amask)
    ldreq r2, [r3, r2, lsl #2]
    tsteq r2, #1
    bic   r2, r2, #7
    bne   1f
    \insn r0, [r2, r0]
    msr   cpsr_f, r1
    bx    lr
1:  msr   cpsr_f, r1
    mov   r2, #\kind
    b     stub_mem_slow
.endm
.macro STORE7 name, kind, amask, slow, insn
FN stub7_\name
    mrs   r3, cpsr
    str   r3, [r11, #JO_HFLAGS]
    TLBE7
    tst   r2, #\slow
    bic   r2, r2, #7
    ldr   r3, [r11, #JO_HFLAGS]
    bne   1f
  .if \amask
    bic   r0, r0, #\amask
  .endif
    \insn r1, [r2, r0]
    msr   cpsr_f, r3
    bx    lr
1:  msr   cpsr_f, r3
    mov   r2, #\kind
    b     stub_mem_slow
.endm
    LOAD7  ld32, 0, 3, ldr
    LOAD7  ld16, 1, 1, ldrh
    LOAD7  ld8, 2, 0, ldrb
    LOAD7  lds16, 3, 1, ldrsh
    LOAD7  lds8, 4, 0, ldrsb
    STORE7 st32, 5, 3, 2, str
    STORE7 st16, 6, 1, 2, strh
    STORE7 st8, 7, 0, 6, strb
.macro MEMLOG name, kind
.Lwrite\kind:
FN stub_log_\name
    mov   r2, #\kind
    b     stub_mem_slow
.endm
    MEMLOG st32, 5
    MEMLOG st16, 6
    MEMLOG st8, 7

FN stub_mem_slow                   @ r0 = address, r1 = value, r2 = kind (JM_*), lr = the site
    mrs   r3, cpsr
    str   r12, [r11, #JO_BUDGET]
    str   lr,  [r11, #JO_SITE]
    str   r3,  [r11, #JO_HFLAGS]
    mov   r3, r2
    mov   r2, r1
    mov   r1, r0
    mov   r0, r11
    ldr   ip, [r11, #JO_CFN_MEM]
    blx   ip                       @ jit_c_mem(st, addr, value, kind) -> the value loaded; jit_site = stub_slow_exit to leave
    ldr   r3,  [r11, #JO_HFLAGS]
    ldr   r12, [r11, #JO_BUDGET]
    msr   cpsr_f, r3
    ldr   pc,  [r11, #JO_SITE]
FN stub_slow_exit                  @ the instruction is over and the block is left: r0 goes to guest register jit_tail
    mrs   r1, cpsr
    ldr   r2, [r11, #JO_CPSR]
    and   r1, r1, #NZCVQ
    bic   r2, r2, #NZCVQ
    orr   r2, r2, r1
    str   r2, [r11, #JO_CPSR]
    stmia r11, {r4-r9}
    str   r10, [r11, #56]
    ldr   r2, [r11, #JO_TAIL]
    cmp   r2, #16
    strlo r0, [r11, r2, lsl #2]
    mov   r0, #JX_RESUME
    pop   {r3-r11, pc}

@ ---- the I/O registers called directly (stage 3): a per-site thunk (jit.c jit_thunk_try; built at the site's first
@ slow access the direct I/O path served) checks that the address is the one it was built for, saves the flags in r3
@ (mrs) and branches here with r2 = the site's pending cycles - 1 and r0 = the register's function (st, value) ->
@ value (interp_glue.cpp jit_tk_*). Core::globalCycles = the access's start time (L - 1 - budget + pend, as jit_c_mem's
@ SYNC_OUT), then the call; the value read is returned in r0; stub_io_x re-derives the budget after the call (the
@ handler may schedule an event: L = min(dl, *ev), as jit_after_slow). None of these handlers can end the slice or
@ change a map, the code, the pipeline or the CPU state (DEVNOTES stage 3), so there is nothing to leave for. ----
.macro IOSTUB name, rederive
FN \name
    str   r3, [r11, #JO_HFLAGS]
    ldr   r3, [r11, #JO_LIM]
    str   r12, [r11, #JO_BUDGET]
    str   lr, [r11, #JO_SITE]
    sub   r3, r3, r12
    add   r3, r3, r2
    ldr   r2, [r11, #JO_GCYCLES]
    mov   ip, r0                   @ (r12 is the budget until here: the thunk passes the function in r0)
    mov   r0, r11
    str   r3, [r2]
    blx   ip
  .if \rederive
    ldr   r1, [r11, #JO_DL]
    ldr   r2, [r11, #JO_EV]
    ldr   r3, [r11, #JO_LIM]
    ldr   r2, [r2]
    ldr   r12, [r11, #JO_BUDGET]
    cmp   r1, r2
    movhi r1, r2
    str   r1, [r11, #JO_LIM]
    sub   r1, r1, r3
    add   r12, r12, r1
  .else
    ldr   r12, [r11, #JO_BUDGET]
  .endif
    ldr   r3, [r11, #JO_HFLAGS]
    msr   cpsr_f, r3
    ldr   pc, [r11, #JO_SITE]
.endm
    IOSTUB stub_io, 0
    IOSTUB stub_io_x, 1

@ ---- the ARM7's stores to its own WRAM pages that hold code and data (stage 3): the TLB page is write-slow because
@ of the code, so every store there used to take the C path. A per-site thunk (jit.c jit_thunk_try) branches here
@ with r2 = the site's pending cycles - 1 and r3 = the page's TLB entry when the thunk was made (read-fast,
@ write-slow, a host range in Memory::wram7, which no other CPU can map). If the entry is still that one and the
@ store's 256 bytes hold no decoded code of either CPU (st->jit_cw, kept by interp.c from the granule masks), the
@ store is what the C path would do there: the bytes (no block to invalidate; no pipeline word of this CPU there,
@ since the site's next two instructions are in its block, so their bytes are code) and Core::globalCycles = its
@ time, as SYNC_OUT. Anything else goes to the site's memory stub as before. ----
.macro CWST7 name, amask, insn, generic
FN \name
    push  {r4-r6}
    mrs   r5, cpsr
    str   r5, [r11, #JO_HFLAGS]    @ (reloaded before each msr: only an mrs value reaches it, as jit_fuzz's msr_j checks)
    mov   r4, r0, lsr #14
    cmp   r4, #0x4000
    bhs   1f
    ldr   r6, [r11, #JO_TLB]
    ldr   r4, [r6, r4, lsl #2]
    cmp   r4, r3
    bne   1f                       @ not the page's entry the thunk was made for
    bic   r4, r4, #7
  .if \amask
    bic   r3, r0, #\amask
    add   r4, r4, r3               @ the host bytes, aligned as Memory::write aligns them
  .else
    add   r4, r4, r0
  .endif
    ldr   r6, [r11, #JO_CWBASE]
    sub   r6, r4, r6
    add   r6, r11, r6, lsr #8
    ldrb  r3, [r6, #JO_CW]         @ decoded code in these 256 bytes?
    cmp   r3, #0
    bne   1f
    \insn r1, [r4]
    ldr   r3, [r11, #JO_LIM]
    ldr   r6, [r11, #JO_GCYCLES]
    sub   r3, r3, r12
    add   r3, r3, r2
    str   r3, [r6]
    ldr   r5, [r11, #JO_HFLAGS]
    msr   cpsr_f, r5
    pop   {r4-r6}
    bx    lr
1:  ldr   r5, [r11, #JO_HFLAGS]
    msr   cpsr_f, r5
    pop   {r4-r6}
    b     \generic
.endm
    CWST7 stub7_cw32, 3, str, stub7_st32
    CWST7 stub7_cw16, 1, strh, stub7_st16
    CWST7 stub7_cw8, 0, strb, stub7_st8
@ the same for an STM (stack pushes beside the code: jit.c jit_cwblk_try): r0 = the lowest address, r1 = the last
@ word's, r2 = pend - 1, r3 = the page's TLB entry when the thunk was made. Aligned, one page, the same entry and no
@ decoded code in the run's 256-byte granules (at most two: a run is at most 64 bytes): Core::globalCycles = the
@ record's start time (every word's SYNC_OUT has that time) and r0 = the host pointer, the block stores the words
@ as on a fast page. Else stub7_blkw with r0 and r1 as they came.
FN stub7_cwblk
    push  {r4, r5}
    mrs   r5, cpsr
    str   r5, [r11, #JO_HFLAGS]
    mov   r4, r0, lsr #14
    cmp   r4, #0x4000
    bhs   1f
    eor   r5, r0, r1
    mov   r5, r5, lsr #14
    orrs  r5, r5, r0, lsl #30      @ 0 = the run in one page, aligned
    bne   1f
    ldr   r5, [r11, #JO_TLB]
    ldr   r4, [r5, r4, lsl #2]
    cmp   r4, r3
    bne   1f                       @ not the page's entry the thunk was made for
    bic   r4, r4, #7
    ldr   r5, [r11, #JO_CWBASE]
    sub   r5, r4, r5               @ host - cwbase = r5 + guest address
    add   r3, r5, r0
    add   r5, r5, r1
    add   r3, r11, r3, lsr #8
    add   r5, r11, r5, lsr #8
    ldrb  r3, [r3, #JO_CW]
    ldrb  r5, [r5, #JO_CW]
    orrs  r3, r3, r5
    bne   1f                       @ decoded code in the run's granules
    ldr   r3, [r11, #JO_LIM]
    ldr   r5, [r11, #JO_GCYCLES]
    sub   r3, r3, r12
    add   r3, r3, r2
    str   r3, [r5]
    add   r0, r4, r0
    ldr   r5, [r11, #JO_HFLAGS]
    msr   cpsr_f, r5
    pop   {r4, r5}
    bx    lr
1:  ldr   r5, [r11, #JO_HFLAGS]
    msr   cpsr_f, r5
    pop   {r4, r5}
    b     stub7_blkw

@ ---- step 4: an LDM/STM run to I/O registers (jit.c jit_ioblk_try, a per-site thunk): r0 = the lowest address, r1 =
@ the last word's, r2 = the site's pending cycles - 1, r3 = the run's jit_ioblk_t {addr, generic, ...}, lr = the site.
@ The run the thunk was made for: the guest registers into the state block, Core::globalCycles = the record's start
@ time (once: every word's SYNC_OUT has that time), jit_ioblk(st, d) calls the register functions in list order,
@ re-derives the budget if one may schedule and moves jit_site past the block's transfer code; then the registers
@ back (an LDM wrote some) and on there. Any other address: the site's block stub with everything as it came. ----
FN stub_ioblk
    stmia r11, {r4-r9}
    str   r10, [r11, #56]
    mrs   r5, cpsr
    str   r5, [r11, #JO_HFLAGS]
    ldr   r4, [r3]                 @ d->addr
    cmp   r0, r4
    bne   1f
    str   r12, [r11, #JO_BUDGET]
    str   lr, [r11, #JO_SITE]
    ldr   r4, [r11, #JO_LIM]
    ldr   r5, [r11, #JO_GCYCLES]
    sub   r4, r4, r12
    add   r4, r4, r2
    str   r4, [r5]
    mov   r1, r3
    mov   r0, r11
    ldr   ip, [r11, #JO_CFN_IOBLK]
    blx   ip                       @ jit_ioblk(st, d)
    ldr   r3, [r11, #JO_HFLAGS]
    ldmia r11, {r4-r9}
    ldr   r10, [r11, #56]
    ldr   r12, [r11, #JO_BUDGET]
    msr   cpsr_f, r3
    ldr   pc, [r11, #JO_SITE]
1:  ldr   r5, [r11, #JO_HFLAGS]    @ (reloaded: jit_fuzz's msr_j reads the nearest writer of the msr's register)
    msr   cpsr_f, r5
    ldmia r11, {r4-r9}
    ldr   pc, [r3, #4]             @ d->generic, with r0, r1, lr, r10, r12 and the flags as they came

@ ---- LDM/STM: r0 = the lowest address, r1 = the last word's address. Fast (aligned, the words in one 16 KB page,
@ the page read- or write-fast): returns r0 = the host pointer of the first word and the block moves the words
@ itself. Else the C path does the whole transfer and execution goes on after the block's transfer code. ----
.macro BLK9 name, bit
FN stub9_\name
    ldr   r3, [r11, #JO_TLB]
    mov   r2, r0, lsr #14
    ldr   r2, [r3, r2, lsl #2]
    eor   r3, r0, r1
    mov   r3, r3, lsr #14          @ 0 = first and last word in the same page
    orr   r3, r3, r0, lsl #30      @ ... and aligned
    and   r1, r2, #\bit
    orr   r3, r3, r1               @ ... and fast
    clz   r3, r3
    mov   r3, r3, lsr #5           @ 1 = all of that
    bic   r2, r2, #7
    add   pc, pc, r3, lsl #2
    nop
    b     stub_blk_slow
    add   r0, r2, r0
    bx    lr
.endm
@ jit-dense (headless jitfmt bit 2, JF_SPBLK; jit_emit.c emit_block): an ARM9 LDMIA sp! (pop) / STMDB sp! (push) whose
@ base is the guest's r13 (the state block's r[13]) calls these with r1 = 4 * its register count, in place of the five
@ words emit_block writes in line (ldr r0, [r11, #52]; the address; the writeback's str; r1 = the last word; bl). The
@ same base writeback before the access and the same r0 / r1, then on into stub9_blkr / stub9_blkw below each with lr
@ (the site) untouched, so the slow path (stub_blk_slow, jit_c_block) and the site's tail are as before. Flag-free.
FN stub9_spia                      @ LDMIA sp!: r0 = sp; sp = sp + 4m; r1 = the last word, sp + 4m - 4
    ldr   r0, [r11, #52]
    add   r1, r0, r1
    str   r1, [r11, #52]
    sub   r1, r1, #4
    BLK9  blkr, 1
FN stub9_spdb                      @ STMDB sp!: r0 = sp = sp - 4m; r1 = the last word, the old sp - 4
    ldr   r2, [r11, #52]
    sub   r0, r2, r1
    str   r0, [r11, #52]
    sub   r1, r2, #4
    BLK9  blkw, 2
.macro BLK7 name, bit
FN stub7_\name
    mrs   r3, cpsr
    str   r3, [r11, #JO_HFLAGS]
    TLBE7
    eor   r3, r0, r1
    mov   r3, r3, lsr #14
    orr   r3, r3, r0, lsl #30
    tst   r2, #\bit
    cmpeq r3, #0
    ldr   r3, [r11, #JO_HFLAGS]
    bne   1f
    bic   r2, r2, #7
    add   r0, r2, r0
    msr   cpsr_f, r3
    bx    lr
1:  msr   cpsr_f, r3
    b     stub_blk_slow
.endm
    BLK7  blkr, 1
    BLK7  blkw, 2
@ ---- stage 4 step 3: LDM^ / STM^ without PC (the user bank; the IRQ handler's context switch). The same checks as
@ stub*_blkr / blkw, plus the bank: FIQ (r8-r12 banked too) goes to the C path. A fast run returns r0 = the host
@ pointer and r1 = the address of the user r13 (r14 at + 4): r[13] in USR / SYS, else usr[13] (NooDS's layout keeps
@ the user bank's r13 / r14 there while another bank is current: interp_ureg). The block moves r0-r12 as for a plain
@ LDM / STM (non-FIQ: the user r8-r12 are the current ones) and r13 / r14 through r1 (r14 spilled before, reloaded
@ after an LDM). ARM9: flag-free; ARM7: mrs / msr around its range compare as BLK7. ----
.macro UBANK_R1                    @ r1 = &user r13 (r2, r3 scratch, flag-free)
    ldrb  r2, [r11, #JO_BANK]
    add   r3, r2, #1
    and   r3, r3, #0xE             @ 0 = USR (0x10) or SYS (0x1F)
    clz   r3, r3
    mov   r3, r3, lsr #5           @ 1 = the user r13 / r14 are r[13] / r[14]
    sub   r3, r3, #1               @ 0, or -1: usr[]
    mov   r1, #(JO_USR & 0xFF00)
    orr   r1, r1, #(JO_USR & 0xFF)
    and   r1, r1, r3
    add   r1, r1, r11
    add   r1, r1, #52
.endm
.macro BLK9U name, bit
FN stub9_\name
    ldr   r3, [r11, #JO_TLB]
    mov   r2, r0, lsr #14
    ldr   r2, [r3, r2, lsl #2]
    eor   r3, r0, r1
    mov   r3, r3, lsr #14          @ 0 = first and last word in the same page
    orr   r3, r3, r0, lsl #30      @ ... and aligned
    and   r1, r2, #\bit
    orr   r3, r3, r1               @ ... and fast
    ldrb  r1, [r11, #JO_BANK]
    eor   r1, r1, #0x11
    clz   r1, r1
    orr   r3, r3, r1, lsr #5       @ ... and not FIQ
    clz   r3, r3
    mov   r3, r3, lsr #5           @ 1 = all of that
    bic   r2, r2, #7
    add   pc, pc, r3, lsl #2
    nop
    b     stub_blk_slow
    add   r0, r2, r0
    UBANK_R1
    bx    lr
.endm
    BLK9U blkru, 1
    BLK9U blkwu, 2
.macro BLK7U name, bit
FN stub7_\name
    mrs   r3, cpsr
    str   r3, [r11, #JO_HFLAGS]
    TLBE7
    eor   r3, r0, r1
    mov   r3, r3, lsr #14
    orr   r3, r3, r0, lsl #30
    tst   r2, #\bit
    cmpeq r3, #0
    bne   2f
    ldrb  r3, [r11, #JO_BANK]
    cmp   r3, #0x11
    beq   2f                       @ FIQ: the C path
    bic   r2, r2, #7
    add   r0, r2, r0
    UBANK_R1
    ldr   r3, [r11, #JO_HFLAGS]
    msr   cpsr_f, r3
    bx    lr
2:  ldr   r3, [r11, #JO_HFLAGS]
    msr   cpsr_f, r3
    b     stub_blk_slow
.endm
    BLK7U blkru, 1
    BLK7U blkwu, 2
FN stub_blk_slow                   @ r0 = the lowest address, lr = the site
    stmia r11, {r4-r9}
    str   r10, [r11, #56]
    str   r12, [r11, #JO_BUDGET]
    str   lr,  [r11, #JO_SITE]
    mrs   r1, cpsr
    str   r1, [r11, #JO_HFLAGS]
    mov   r1, r0
    mov   r0, r11
    ldr   ip, [r11, #JO_CFN_BLOCK]
    blx   ip                       @ jit_c_block(st, addr) -> 0 = go on after the transfer code (jit_site), else the exit reason
    cmp   r0, #0
    popne {r3-r11, pc}
    ldr   r3, [r11, #JO_HFLAGS]
    ldmia r11, {r4-r9}
    ldr   r10, [r11, #56]
    ldr   r12, [r11, #JO_BUDGET]
    ldr   r2, [r11, #JO_ARG]       @ LDM with PC: the value loaded for it (in r2 and, stage 6, in r0)
    mov   r0, r2
    msr   cpsr_f, r3
    ldr   pc, [r11, #JO_SITE]

@ ---- msr cpsr_c (stage 2): r0 = the value. The C case may change the mode, so every pinned register is spilled
@ and reloaded (as stub_fallback does), but none of the fallback's generic work is done: jit_c_msr ----
FN stub_msrc
    stmia r11, {r4-r9}
    str   r10, [r11, #56]
    str   r12, [r11, #JO_BUDGET]
    str   lr,  [r11, #JO_SITE]
    mrs   r1, cpsr
    str   r1, [r11, #JO_HFLAGS]
    mov   r1, r0
    mov   r0, r11
    ldr   ip, [r11, #JO_CFN_MSR]
    blx   ip                       @ jit_c_msr(st, value) -> 0 = on in the block, else JX_RESUME (the state block
    cmp   r0, #0                   @ has everything then, the flags included)
    popne {r3-r11, pc}
    ldr   r3, [r11, #JO_HFLAGS]
    ldmia r11, {r4-r9}
    ldr   r10, [r11, #56]
    ldr   r12, [r11, #JO_BUDGET]
    msr   cpsr_f, r3
    ldr   pc, [r11, #JO_SITE]

@ ---- msr cpsr_c in line when it can be (stage 3): r0 = the value, r2 = the site's pending cycles - 1, lr = the site.
@ jit_c_msr's work for the common cases: the SDK's interrupt disable / restore pairs and (step 5) the IRQ handler's mode
@ switches. The time is written (JSYNC); a change of T goes to stub_msrc (the C case) with r0 and lr as they came (the
@ time it writes again is the same), and so does a value that leaves I clear while an enabled interrupt is pending
@ (interp_set_cpsr -> irq_check would schedule it: ime && (ie & irf)), both decided before anything is written. A mode
@ change between two non-FIQ valid modes swaps the banks as interp_save_bank / interp_load_bank do (usr[8..12] =
@ r8-r12, the old mode's {r13, r14} saved, the new one's loaded: r14 is pinned in r10; FIQ and invalid modes: C).
@ User mode changes I, F and T only (interp_set_cpsr's mask). Nothing here schedules, so the budget stays. ----
FN stub_msrcf
    mrs   r3, cpsr
    str   r3, [r11, #JO_HFLAGS]
    ldr   r3, [r11, #JO_LIM]
    ldr   r1, [r11, #JO_GCYCLES]
    sub   r3, r3, r12
    add   r3, r3, r2
    str   r3, [r1]                 @ Core::globalCycles = the record's start time
    ldr   r1, [r11, #JO_CPSR]
    eor   r3, r0, r1               @ what the value would change
    and   r2, r1, #0x1F
    cmp   r2, #0x10
    andeq r3, r3, #0xE0            @ user mode: I, F and T only
    andne r3, r3, #0xFF
    tst   r3, #0x20
    bne   2f                       @ T: the C case
    eor   r1, r1, r3               @ the new CPSR
    tst   r1, #0x80
    bne   5f                       @ I set afterwards: nothing to check
    ldr   r2, [r11, #JO_IMEP]
    ldrb  r2, [r2]
    cmp   r2, #0
    beq   5f                       @ IME off: nothing pending
    ldr   r2, [r11, #JO_IEP]
    ldr   r3, [r2]
    ldr   r2, [r2, #8]
    tst   r3, r2                   @ ie & irf, low words
    bne   2f                       @ an enabled interrupt pending: the C case schedules it
    ldr   r2, [r11, #JO_IEP]
    ldr   r3, [r2, #4]
    ldr   r2, [r2, #12]
    tst   r3, r2                   @ high words
    bne   2f
5:  ldr   r2, [r11, #JO_CPSR]
    eor   r3, r2, r1               @ (what changes, again)
    tst   r3, #0x1F
    bne   4f                       @ the mode changes
1:  str   r1, [r11, #JO_CPSR]
    ldr   r2, [r11, #JO_NOODS_CPSR]
    ldr   r3, [r11, #JO_HFLAGS]
    str   r1, [r2]
    msr   cpsr_f, r3
    bx    lr
4:  push  {r4-r6}
    ldrb  r2, [r11, #JO_BANK]      @ the mode whose r8-r14 are in r[]
    and   r3, r1, #0x1F            @ the new mode
    adr   r4, .Lbank_hi
    and   r5, r3, #0xF
    ldrb  r5, [r4, r5]             @ the new mode's {r13, r14} at usr + r5 (0: FIQ or invalid)
    tst   r3, #0x10
    moveq r5, #0                   @ (modes below 0x10 are invalid)
    and   r6, r2, #0xF
    ldrb  r6, [r4, r6]             @ the old bank's (0: FIQ)
    cmp   r5, #0
    cmpne r6, #0
    beq   7f
    cmp   r2, r3
    beq   9f                       @ the bank is the new mode's already (interp_set_cpsr swaps only then)
    strb  r3, [r11, #JO_BANK]
    add   r4, r11, #(JO_USR & 0xFF00)
    add   r4, r4, #(JO_USR & 0xFF) @ &usr[0]
    add   r6, r4, r6
    add   r5, r4, r5
    ldr   r0, [r11, #52]
    str   r0, [r6]                 @ the old mode's r13
    str   r10, [r6, #4]            @ and r14
    ldr   r0, [r5]
    ldr   r10, [r5, #4]            @ the new mode's r14 (pinned)
    str   r0, [r11, #52]           @ and r13
9:  pop   {r4-r6}
    b     1b
7:  pop   {r4-r6}
2:  ldr   r3, [r11, #JO_HFLAGS]
    msr   cpsr_f, r3
    b     stub_msrc
.Lbank_hi:                         @ by mode & 0xF: the offset of the mode's {r13, r14} from usr[0] (0: none here)
    .byte 52, 0, JO_U_IRQ, JO_U_SVC, 0, 0, 0, JO_U_ABT, 0, 0, 0, JO_U_UND, 0, 0, 0, 52
.Lspsr_u:                          @ by the bank & 0xF: the offset of its SPSR from usr[0] (0: none)
    .byte 0, JO_U_SPSR_FIQ, JO_U_SPSR_IRQ, JO_U_SPSR_SVC, 0, 0, 0, JO_U_SPSR_ABT, 0, 0, 0, JO_U_SPSR_UND, 0, 0, 0, 0
    .balign 4

@ ---- step 5: mrs rd, spsr: r0 = rd's value, returned unchanged when the mode has no SPSR (op_MRS) ----
FN stub_mrs_spsr
    mrs   r3, cpsr
    ldrb  r1, [r11, #JO_BANK]
    adr   r2, .Lspsr_u
    and   r1, r1, #0xF
    ldrb  r1, [r2, r1]
    add   r2, r11, #(JO_USR & 0xFF00)
    add   r2, r2, #(JO_USR & 0xFF)
    cmp   r1, #0
    ldrne r0, [r2, r1]
    msr   cpsr_f, r3
    bx    lr
@ ---- step 5: msr spsr_<fields>: r0 = the value, r1 = the fields' byte mask (op_MSR; the time is the emitted code's) ----
FN stub_msr_spsr
    mrs   r3, cpsr
    str   r3, [r11, #JO_HFLAGS]
    ldrb  r2, [r11, #JO_BANK]
    adr   r3, .Lspsr_u
    and   r2, r2, #0xF
    ldrb  r2, [r3, r2]
    cmp   r2, #0
    beq   1f                       @ no SPSR in this mode: nothing
    add   r3, r11, #(JO_USR & 0xFF00)
    add   r3, r3, #(JO_USR & 0xFF)
    add   r2, r3, r2
    ldr   r3, [r2]
    and   r0, r0, r1
    bic   r3, r3, r1
    orr   r3, r3, r0
    str   r3, [r2]
1:  ldr   r3, [r11, #JO_HFLAGS]
    msr   cpsr_f, r3
    bx    lr

@ ---- stage 4 step 3: an ALU op into PC with S (subs pc, lr, #4 / movs pc, lr: the exception return; jit_emit.c
@ emit_eret). r0 = the ALU result, the record's cycles charged, lr = the site: [lr] = JI_KEEP | the record's cycles << 16,
@ [lr + 4] = the record. interp_branch.h op_ALU_PC: CPSR = the current bank's SPSR as interp_set_cpsr does it (the
@ banks swapped when the mode changes and the bank is not the new mode's: as stub_msrcf; the state word, NooDS's mirror
@ and the host's NZCVQ from the SPSR), then the jump with T from the new CPSR: the target probed in the new state's
@ lookaside as a JI_KEEP site (Thumb keys odd, ARM keys even), a check point (stub_ind_*'s hit enters the checked
@ entry; a miss leaves with lr = the kind word, jit_indirect takes T from the new CPSR). The record's C case
@ (stub_fallback: jit_sys, the cycles given back first) when the stub cannot: no SPSR in this mode (USR / SYS: the ALU's
@ flags stay), FIQ or an invalid mode on either side, or I clear afterwards with an enabled interrupt pending
@ (interp_set_cpsr's irq_check would schedule it). All decided before anything is written. ----
FN stub_eret
    mrs   r3, cpsr
    str   r3, [r11, #JO_HFLAGS]
    push  {r4-r9}
    ldrb  r2, [r11, #JO_BANK]
    adr   r4, .Lspsr_u
    and   r3, r2, #0xF
    ldrb  r3, [r4, r3]             @ the SPSR's offset from usr[0] (0: none)
    add   r5, r11, #(JO_USR & 0xFF00)
    add   r5, r5, #(JO_USR & 0xFF) @ &usr[0]
    cmp   r3, #0
    beq   7f                       @ no SPSR (USR / SYS): C
    ldr   r1, [r5, r3]             @ r1 = the SPSR = the new CPSR
    adr   r4, .Lbank_hi
    and   r3, r1, #0xF
    ldrb  r6, [r4, r3]             @ the new mode's {r13, r14} at usr + r6 (0: FIQ or invalid)
    tst   r1, #0x10
    moveq r6, #0                   @ (modes below 0x10 are invalid)
    and   r3, r2, #0xF
    ldrb  r7, [r4, r3]             @ the old bank's (0: FIQ)
    cmp   r6, #0
    cmpne r7, #0
    beq   7f
    tst   r1, #0x80
    bne   5f                       @ I set afterwards: nothing to check
    ldr   r3, [r11, #JO_IMEP]
    ldrb  r3, [r3]
    cmp   r3, #0
    beq   5f                       @ IME off
    ldr   r3, [r11, #JO_IEP]
    ldr   r8, [r3]
    ldr   r9, [r3, #8]
    tst   r8, r9                   @ ie & irf, low words
    bne   7f
    ldr   r8, [r3, #4]
    ldr   r9, [r3, #12]
    tst   r8, r9                   @ high words
    bne   7f
5:  ldr   r3, [r11, #JO_CPSR]
    eor   r3, r3, r1
    tst   r3, #0x1F
    beq   1f                       @ the mode stays
    and   r3, r1, #0x1F            @ the new mode
    cmp   r2, r3
    beq   1f                       @ the bank is the new mode's already
    strb  r3, [r11, #JO_BANK]
    add   r6, r5, r6               @ the new mode's {r13, r14}
    add   r7, r5, r7               @ the old bank's
    ldr   r3, [r11, #52]
    str   r3, [r7]                 @ the old mode's r13
    str   r10, [r7, #4]            @ and r14
    ldr   r3, [r6]
    ldr   r10, [r6, #4]            @ the new mode's r14 (pinned)
    str   r3, [r11, #52]           @ and r13
1:  str   r1, [r11, #JO_CPSR]
    ldr   r3, [r11, #JO_NOODS_CPSR]
    str   r1, [r3]
    pop   {r4-r9}
    and   r2, r1, #NZCVQ
    tst   r1, #0x20
    bne   8f
    bic   r0, r0, #1               @ ARM: an even key
    msr   cpsr_f, r2               @ the SPSR's NZCVQ
    b     stub_ind_arm
8:  orr   r0, r0, #1               @ Thumb: an odd key
    msr   cpsr_f, r2
    b     stub_ind_thumb
7:  pop   {r4-r9}
    ldr   r3, [r11, #JO_HFLAGS]
    msr   cpsr_f, r3
    ldr   r2, [lr]
    add   r12, r12, r2, lsr #16    @ the record's cycles back: stub_fallback's C case charges them
    ldr   r0, [lr, #4]             @ the record
    add   lr, lr, #8               @ (review-jit4-hw finding 1: stub_fallback's "go on in the block" return is then the
                                   @ word after the record, cond_close's label, never the two data words)
    b     stub_fallback

@ ---- stage 5 step 1: NooDS's HLE IRQ return word (0xFF000000 at the BIOS's 0xFFFF0000 / 0x00000000, where the handler
@ returns to; jit_emit.c JC_HLERET). lr = &{the record's cycles (3 << sh), the record}, r12 = the budget with the block's
@ cycles before the record charged. interp_g_finish_hle_irq for the common case: no IntrWait pending
@ (HleBios::shouldCheck), the current mode with an SPSR, neither side FIQ nor invalid, the six words of the IRQ stack
@ aligned in one 16 KB page that the TLB serves read-fast (interp_hle_r32's fast branch); all decided before anything of
@ the guest is written. Then, as the C case does: Core::globalCycles = the record's start time (JSYNC), ldmiaW r13!,
@ {r0-r3, r12, r14} (r13 written back first), next = r14 - 4, interp_set_cpsr(SPSR) (the banks swapped as stub_eret does,
@ the state word, NooDS's mirror; its irq_check in C, interp_g_irq_check, only when I is clear and an enabled interrupt is
@ pending: the back-to-back interrupt of a game that feeds the GXFIFO from its IRQ), the record's 3 cycles. The slice
@ ends there (op_RESERVED_S's CF_EXIT, the rule of slice mode): the target's body from the new state's lookaside (ARM
@ keys even, Thumb keys odd: never a flip entry), left as a hit at it (JX_HIT: the driver resumes there); a miss asks
@ jit_c_hle_la, which makes the entry; not compiled: JX_RESUME with hit set (the slice ends in C). Anything else: the
@ record's C case (stub_fallback; the cycles are not charged yet). r8 / r9 (guest r4 / r5) are scratch after their
@ spill; the host flags become the SPSR's NZCVQ (only an `and` within NZCVQ or a load of jit_hflags feeds an msr). ----
FN stub_hleret
    mrs   r3, cpsr
    str   r3, [r11, #JO_HFLAGS]
    str   lr, [r11, #JO_SITE]
    ldr   r3, [r11, #JO_LIM]
    ldr   r2, [r11, #JO_GCYCLES]
    sub   r3, r3, r12
    sub   r3, r3, #1
    str   r3, [r2]                 @ Core::globalCycles = the record's start time (the C case's JSYNC writes the same)
    ldr   r2, [r11, #JO_HLEWAIT]   @ &HleBios::waitFlags (0: no HLE BIOS)
    cmp   r2, #0
    beq   9f
    ldr   r2, [r2]
    cmp   r2, #0
    bne   9f                       @ an IntrWait is pending: checkWaitFlags (C)
    str   r12, [r11, #JO_BUDGET]
    str   r8, [r11, #16]           @ guest r4 / r5 into the state block: r8, r9 are scratch from here
    str   r9, [r11, #20]
    ldrb  r2, [r11, #JO_BANK]
    adr   r3, .Lspsr_u
    and   r0, r2, #0xF
    ldrb  r0, [r3, r0]             @ the SPSR's offset from usr[0] (0: none)
    cmp   r0, #0
    beq   8f                       @ no SPSR (USR / SYS): C
    add   r8, r11, #(JO_USR & 0xFF00)
    add   r8, r8, #(JO_USR & 0xFF) @ r8 = &usr[0]
    ldr   r1, [r8, r0]             @ r1 = the SPSR = the new CPSR
    adr   r3, .Lbank_hi
    and   r0, r1, #0xF
    ldrb  r9, [r3, r0]             @ the new mode's {r13, r14} at usr + r9 (0: FIQ or invalid)
    tst   r1, #0x10
    moveq r9, #0                   @ (modes below 0x10 are invalid)
    and   r0, r2, #0xF
    ldrb  r0, [r3, r0]             @ the old bank's (0: FIQ)
    cmp   r9, #0
    cmpne r0, #0
    beq   8f                       @ FIQ or an invalid mode: C
    ldr   r3, [r11, #52]           @ the current bank's r13
    tst   r3, #3
    bne   8f
    ldr   r12, [r11, #JO_DTCM_BASE]
    ldr   lr, [r11, #JO_DTCM_RLEN]
    sub   r12, r3, r12             @ doff = sp - dtcm_base
    cmp   lr, #24
    subhs lr, lr, #24
    cmphs lr, r12                  @ doff <= dtcm_rlen - 24?
    blo   .Lhle_tlb
    mov   lr, r12, lsl #18
    mov   r12, lr, lsr #18         @ doff & 0x3FFF
    add   lr, r12, #24
    cmp   lr, #0x4000
    bhi   .Lhle_tlb
    ldr   lr, [r11, #JO_DTCM_HOST]
    add   r12, lr, r12             @ DTCM host pointer (no SDRAM TLB probe!)
    b     .Lhle_pop
.Lhle_tlb:
    add   r12, r3, #20
    eor   r12, r12, r3
    movs  r12, r12, lsr #14
    bne   8f                       @ the six words cross a 16 KB page
    ldr   r12, [r11, #JO_TLBN]
    cmp   r12, r3, lsr #14
    bls   8f                       @ (the ARM7's table ends at 0x10000000)
    ldr   r12, [r11, #JO_TLB]
    mov   lr, r3, lsr #14
    ldr   r12, [r12, lr, lsl #2]
    tst   r12, #1
    bne   8f                       @ read-slow or not filled: C (interp_hle_r32's slow path fills it)
    bic   r12, r12, #7
    add   r12, r12, r3             @ the six words' host address
.Lhle_pop:
    add   r3, r3, #24
    str   r3, [r11, #52]           @ r13 += 24 (ldmiaW: the base is written back first)
    ldr   r3, [r12, #16]
    ldr   r10, [r12, #20]          @ the current bank's r14 (pinned)
    str   r3, [r11, #48]           @ guest r12
    ldmia r12, {r4-r7}             @ guest r0-r3
    sub   r3, r10, #4              @ next = r14 - 4, aligned for the new state
    tst   r1, #0x20
    bicne r3, r3, #1
    biceq r3, r3, #3
    str   r3, [r11, #JO_NEXT_PC]
    ldr   r3, [r11, #JO_CPSR]
    eor   r3, r3, r1
    tst   r3, #0x1F
    beq   1f                       @ the mode stays
    and   r3, r1, #0x1F
    cmp   r2, r3
    beq   1f                       @ the bank is the new mode's already (interp_set_cpsr swaps only then)
    strb  r3, [r11, #JO_BANK]
    add   r9, r8, r9               @ the new mode's {r13, r14}
    add   r0, r8, r0               @ the old bank's
    ldr   r2, [r11, #52]
    str   r2, [r0]                 @ the old mode's r13
    str   r10, [r0, #4]            @ and r14
    ldr   r2, [r9]
    ldr   r10, [r9, #4]            @ the new mode's r14 (pinned)
    str   r2, [r11, #52]           @ and r13
1:  str   r1, [r11, #JO_CPSR]
    ldr   r3, [r11, #JO_NOODS_CPSR]
    str   r1, [r3]
    ldr   r8, [r11, #16]           @ guest r4 / r5 back
    ldr   r9, [r11, #20]
    mov   r2, #0
    str   r2, [r11, #JO_IRESUME]   @ (st->resume = 0, jumped = 1: as interp_g_finish_hle_irq leaves them)
    mov   r2, #1
    strb  r2, [r11, #JO_JUMPED]
    ldr   r2, [r11, #JO_NHLE]
    add   r2, r2, #1
    str   r2, [r11, #JO_NHLE]      @ (counted: jit_stats' hle_fast)
    tst   r1, #0x80
    bne   2f                       @ I set: irq_check schedules nothing
    ldr   r3, [r11, #JO_IMEP]
    ldrb  r3, [r3]
    cmp   r3, #0
    beq   2f                       @ IME off
    ldr   r3, [r11, #JO_IEP]
    ldmia r3, {r0, r2, r12, lr}    @ ie (low, high), irf (low, high)
    and   r0, r0, r12
    and   r2, r2, lr
    orrs  r0, r0, r2
    beq   2f
    stmia r11, {r4-r7}             @ dec05 irq step 2: guest r0-r3 and r14 into the state block (the entry reads them
    str   r10, [r11, #56]          @ there; stub_leave stores the same again)
    mov   r0, r11
    mov   r1, #1
    ldr   ip, [r11, #JO_CFN_IRQ]
    blx   ip                       @ interp_g_irq_fast(st, 1): ARMx_INTERRUPT at Core::globalCycles + 1 (ARM7 + 2): 0; or
    ldr   r1, [r11, #JO_CPSR]      @ the interrupt entered in place (jit_hle_irq_enter, no event): 1
    cmp   r0, #0
    beq   2f
    ldr   r10, [r11, #56]          @ entered: the handler's r14 (pinned); r4-r7 are the handler's r0-r3 as they are
    ldr   r12, [r11, #JO_BUDGET]
    ldr   r2, [r11, #JO_ARM7]
    mov   r3, #3
    mov   r2, r3, lsl r2
    sub   r12, r12, r2             @ the return's 3 cycles (<< 1 on the ARM7)
    ldr   r0, [r11, #JO_NEXT_PC]   @ the handler (ARM state: its key is its address)
    ldr   r2, [r11, #JO_RESUME]    @ its body as the entry found it (the next slice starts there), 0 = the dispatcher's
    cmp   r2, #0
    bne   5f
    b     6f
2:  ldr   lr, [r11, #JO_SITE]
    ldr   r12, [r11, #JO_BUDGET]
    ldr   r2, [r11, #JO_ARM7]      @ (stage 6: not the data word after the bl, a D-miss on the block's line; arm7 is on
    mov   r3, #3                   @ the line of the bank, read above)
    mov   r2, r3, lsl r2
    sub   r12, r12, r2             @ the record's 3 cycles (<< 1 on the ARM7)
    ldr   r0, [r11, #JO_NEXT_PC]
    tst   r1, #0x20
    orrne r0, r0, #1               @ the key: pc | T
    eorne r3, r0, r0, lsr #8
    movne r3, r3, lsl #(31 - JO_LA_TBITS)
    moveq r3, r0, lsl #(30 - JO_LA_ABITS)
    movne r3, r3, lsr #(32 - JO_LA_TBITS)
    moveq r3, r3, lsr #(32 - JO_LA_ABITS)
    add   r3, r11, r3, lsl #4
    addeq r3, r3, #(16 << JO_LA_TBITS)  @ ARM follows Thumb
    cmp   r0, #0
    beq   4f                       @ (review-jit5-hw finding 1) key 0, ARM address 0, is an empty entry's key too: an
                                   @ empty entry's code + 4 is stub_ind_miss, no body; jit_c_hle_la looks it up
    ldr   r2, [r3, #JO_LA_THUMB]
    cmp   r2, r0
    ldreq r2, [r3, #JO_LA_THUMB + 4]
    beq   3f
    ldr   r2, [r3, #JO_LA_THUMB + 8]
    cmp   r2, r0
    ldreq r2, [r3, #JO_LA_THUMB + 12]
    bne   4f
3:  add   r2, r2, #4               @ the checked entry -> the body
5:  str   r2, [r11, #JO_SITE]      @ (the next slice starts there)
    str   r0, [r11, #JO_ARG]
    and   r2, r1, #NZCVQ
    msr   cpsr_f, r2               @ the SPSR's NZCVQ
    mov   r0, #JX_HIT
    b     stub_leave
4:  str   r12, [r11, #JO_BUDGET]
    mov   r0, r11
    ldr   ip, [r11, #JO_CFN_HLELA]
    blx   ip                       @ jit_c_hle_la(st): the target's body (its lookaside entry made), 0 = not compiled
    ldr   r1, [r11, #JO_CPSR]
    ldr   r12, [r11, #JO_BUDGET]
    movs  r2, r0
    ldr   r0, [r11, #JO_NEXT_PC]
    beq   6f
    tst   r1, #0x20
    orrne r0, r0, #1
    b     5b
6:  mov   r2, #1
    strb  r2, [r11, #JO_HIT]       @ the slice ends in C (jit_step_post's JX_RESUME: next_pc, c and hit are set)
    and   r2, r1, #NZCVQ
    msr   cpsr_f, r2
    mov   r0, #JX_RESUME
    b     stub_leave
8:  ldr   r8, [r11, #16]           @ (guest r4 / r5 back)
    ldr   r9, [r11, #20]
    ldr   r12, [r11, #JO_BUDGET]
9:  ldr   lr, [r11, #JO_SITE]
    ldr   r3, [r11, #JO_HFLAGS]
    msr   cpsr_f, r3
    ldr   r0, [lr, #4]             @ the record
    add   lr, lr, #8               @ (after the two data words: only the no-op case without an HLE BIOS falls through)
    b     stub_fallback

@ ---- ARM7 multiply timing (NooDS alu.cpp mul: m = 1-4 significant bytes of Rs): r0 = Rs, r12 -= 2 * m ----
FN stub_mul7
    eor   r0, r0, r0, asr #31
    clz   r0, r0
    sub   r0, r0, r0, lsr #5
    mov   r0, r0, lsr #3
    rsb   r0, r0, #4
    sub   r12, r12, r0, lsl #1
    bx    lr
@ ---- the slice loops in assembler (DESIGN 2.1 "Interleave"; stage 2): stub_run(ctx, mode) is jit_run_nds (mode 0)
@ or jit_run_single (mode 1 the ARM9 alone, 2 the ARM7 alone) of jit.c, statement for statement, with the common
@ slice start (the block the last slice stopped in front of, nothing intervening: st->jit_resume set, no refetch,
@ no snapshot, the map epoch unchanged) and the common slice end (a checked entry with the budget used up: JX_HIT)
@ done here. Everything else goes to C: jit_drv_slice_c (a slice from its start) and jit_drv_after_c (the rest of a
@ slice after another exit reason); the events (interp_g_tasks) and the running flag (interp_g_running) are NooDS's.
@ The translated code is entered behind a frame like stub_enter's (push {r3-r11, lr} with lr = .Lback), so every
@ exit (stub_leave, stub_slow_exit, the popne of stub_fallback and stub_blk_slow) comes back to .Lback with the
@ driver's r4-r11 and r0 = the reason. Driver registers: r8 = &ctx->cpu[0] (= ctx), r9 = &ctx->cpu[1], r10 = mode,
@ r6 = the CPU of the slice, r4 / r5 / r7 = the loop's g / e / c values, r11 = .Lslice's return.
FN stub_run
    push  {r3-r11, lr}
    mov   r8, r0
    ldr   r9, [r8, #JO_OTHER]
    mov   r10, r1
.Lrun:                                  @ while (interp_g_running(x)): Core::running.exchange(true)
    ldr   r1, [r8, #JO_RUNP]
    cmp   r1, #0
    beq   .Lrun_c
    ldrb  r0, [r1]                      @ (stage 4 step 2: the flag's byte, single-threaded)
    mov   r2, #1
    strb  r2, [r1]
.Lrun_got:
    cmp   r0, #0
    beq   .Lrun_chk
.Ldispatch:
    cmp   r10, #0
    beq   .Linner
    cmp   r10, #3
    beq   .Ltasks                       @ mode 3: both CPUs halted (runCoreNone)
    b     .Lsingle
.Lrun_chk:
    ldr   r1, [r8, #JO_EXITP]
    cmp   r1, #0
    beq   .Lrun_out
    ldrb  r0, [r1]
    cmp   r0, #0
    bne   .Lrun_out                     @ endFrame / stop / GBA / DSi: return to C
    ldr   r1, [r8, #JO_MODEP]
    ldrb  r10, [r1]
    cmp   r10, #4
    bhs   .Lrun_out
    b     .Ldispatch
.Linner:                                @ for (;;) of jit_run_nds
    ldr   r0, [r8, #JO_GP]
    ldr   r4, [r0]                      @ g = *x->g
    ldr   r1, [r8, #JO_EV]
    ldr   r5, [r1]                      @ e = *x->ev
    cmp   r5, r4
    bls   .Ltasks                       @ e <= g: the tasks, then the running flag again
    ldr   r1, [r8, #JO_QUANTUM]
    add   r1, r4, r1                    @ dd = g + quantum
    str   r4, [r8, #JO_SLG]             @ sl_g = g
    cmp   r5, r1
    movhs r5, r1                        @ cpu[0].dl = e < dd ? e : dd
    str   r5, [r8, #JO_DL]
    ldr   r0, [r8, #JO_CYCP]
    ldr   r0, [r0]                      @ c9 = *x->cyc[0]
    cmp   r0, r5
    bhs   1f                            @ if (c9 < dl) slice(0, c9 > g ? c9 : g)
    cmp   r0, r4
    movls r0, r4
    mov   r6, r8
    bl    .Lslice
1:  ldr   r0, [r8, #JO_CYCP]
    ldr   r4, [r0]                      @ c9 = *x->cyc[0]
    ldr   r1, [r8, #JO_EV]
    ldr   r5, [r1]                      @ e = *x->ev
    ldr   r0, [r9, #JO_CYCP]
    ldr   r7, [r0]                      @ c7 = *x->cyc[1]
    cmp   r4, r5
    movlo r5, r4                        @ t7 = c9 < e ? c9 : e
    str   r5, [r9, #JO_DL]
    cmp   r7, r5
    bhs   2f                            @ if (c7 < t7) { slice(1, c7 > sl_g ? c7 : sl_g); c7 = cpu[1].c; c9 = *cyc[0] }
    ldr   r0, [r8, #JO_SLG]
    cmp   r7, r0
    movhi r0, r7
    mov   r6, r9
    bl    .Lslice
    ldr   r7, [r9, #JO_C]
    ldr   r0, [r8, #JO_CYCP]
    ldr   r4, [r0]
2:  cmp   r4, r7
    movhi r4, r7                        @ *x->g = min(c9, c7)
    ldr   r0, [r8, #JO_GP]
    str   r4, [r0]
    b     .Linner
@ the due events (stage 4 step 2: BlkGlue::run_tasks in line; interp_glue.cpp interp_g_jit_drv set the pointers after
@ checking the queue's layout, 0 = through C). Core::globalCycles = the head's time; then while the head is due: its
@ task, then the head erased (n--, headCycles = the new head's time or ~0): the head runs before it is erased, so an
@ event the task schedules for the same time lands behind it (EventQueue::insertSorted's `<=`; DEVNOTES "Device
@ traffic and the scheduler"). The interpreter's instruction counters near overflow (ip_fold_all) go to C.
.Ltasks:
    ldr   r6, [r8, #JO_EVN]
    cmp   r6, #0
    beq   .Ltasks_c
  .if JO_COUNT_INSNS                    @ (stage 5 step 3: only where the interpreter counts instructions, the STATS builds:
    ldr   r0, [r8, #JO_INSNS]           @ elsewhere both counters stay 0, and the ARM7's line was a D-miss a round)
    ldr   r1, [r9, #JO_INSNS]
    orr   r0, r0, r1
    cmp   r0, #0x40000000
    bhs   .Ltasks_c
  .endif
    ldr   r5, [r8, #JO_EV]              @ &headCycles
    ldr   r4, [r8, #JO_GP]              @ &globalCycles
    ldr   r7, [r8, #JO_EVDATA]          @ &data
    ldr   r0, [r5]
    str   r0, [r4]                      @ globalCycles = the head's time
1:  ldr   r3, [r6]                      @ n
    ldr   r2, [r7]                      @ data (an insert may have moved it to the heap)
    ldr   r1, [r8, #JO_TASKS]
    add   r2, r2, r3, lsl #3
    ldrb  r0, [r2, #-8]                 @ the head's task
    ldr   r3, [r8, #JO_MEMO_EV]         @ dec05 memo (irq_memo.h): the events dispatched, the SPU's sample event apart
    cmp   r0, #JO_TASK_SPU
    addne r3, r3, #1
    str   r3, [r8, #JO_MEMO_EV]
    sub   r3, r0, #JO_TASK_IRQ9         @ (after the count: an interrupt event served below is a dispatched event too)
    cmp   r3, #1
    bls   .Ltask_irq                    @ dec05 irq step 3: ARM9_INTERRUPT / ARM7_INTERRUPT
.Ltask_fn:
    add   r0, r0, r0, lsl #1
    add   r0, r1, r0, lsl #2            @ &tasks[task]: {fn, obj, arg}
    ldr   ip, [r0]
    ldr   r1, [r0, #8]
    ldr   r0, [r0, #4]
    blx   ip                            @ fn(obj, arg)
.Ltask_done:
    ldr   r3, [r6]
    ldr   r2, [r7]
    subs  r3, r3, #1
    str   r3, [r6]                      @ erase the head
    mvneq r0, #0
    addne r2, r2, r3, lsl #3
    ldrne r0, [r2, #-4]
    str   r0, [r5]                      @ headCycles = the new head's time (~0: none)
    ldr   r1, [r4]
    cmp   r0, r1
    bls   1b                            @ while the head is due
    b     .Lrun
@ dec05 irq step 3: an interrupt event of the CPU r3 (0 the ARM9, 1 the ARM7). interp_g_irq_fast(st, 0) is the task's
@ function for a CPU that is running (not halted, not being recorded): BlkGlue::interrupt's conditions and its entry
@ leaf, without NooDS's lambda, Interpreter::interrupt and blk_on_interrupt; 0 = not served and nothing written: the
@ task's function as before (a halted CPU's interrupt always: the replay's hook is there).
.Ltask_irq:
    cmp   r3, #0
    moveq r0, r8
    movne r0, r9
    ldrb  r3, [r0, #JO_IRQOK]
    tst   r3, #4
    beq   .Ltask_fn0
    mov   r1, #0
    ldr   ip, [r0, #JO_CFN_IRQ]
    blx   ip                            @ interp_g_irq_fast(st, 0)
    cmp   r0, #0
    bne   .Ltask_done
.Ltask_fn0:                             @ the task's function after all: the head again
    ldr   r3, [r6]
    ldr   r2, [r7]
    ldr   r1, [r8, #JO_TASKS]
    add   r2, r2, r3, lsl #3
    ldrb  r0, [r2, #-8]
    b     .Ltask_fn
.Ltasks_c:
    mov   r0, r8
    ldr   ip, [r8, #JO_CFN_TASKS]
    blx   ip
    b     .Lrun
.Lrun_c:
    mov   r0, r8
    ldr   ip, [r8, #JO_CFN_RUNNING]
    blx   ip
    b     .Lrun_got
.Lsingle:                               @ jit_run_single: r10 = 1 + arm7
    cmp   r10, #1
    moveq r6, r8
    movne r6, r9
    ldr   r0, [r6, #JO_GP]
    ldr   r1, [r0]
    ldr   r2, [r6, #JO_CYCP]
    ldr   r3, [r2]
    cmp   r1, r3
    strlo r3, [r0]                      @ if (*x->g < *x->cyc[a]) *x->g = *x->cyc[a]
3:  ldr   r1, [r6, #JO_EV]
    ldr   r1, [r1]
    ldr   r2, [r6, #JO_CYCP]
    ldr   r3, [r2]
    cmp   r1, r3
    bls   .Ltasks                       @ while (*x->ev > *x->cyc[a])
    str   r1, [r6, #JO_DL]              @ cpu[a].dl = *x->ev
    ldr   r0, [r6, #JO_GP]
    ldr   r0, [r0]
    bl    .Lslice                       @ slice(a, *x->g)
    ldr   r0, [r6, #JO_C]
    ldr   r1, [r6, #JO_GP]
    str   r0, [r1]                      @ *x->g = cpu[a].c
    b     3b
.Lrun_out:
    pop   {r3-r11, pc}

@ one slice of the CPU r6 from time r0 (jit_drv_slice: then *x->cyc[k] = st->c, hit and shorten clear)
.Lslice:
    mov   r11, lr
    str   r0, [r6, #JO_C]
    ldr   r1, [r6, #JO_RESUME]
    ldrb  r2, [r6, #JO_REFETCH]
    ldrb  r3, [r6, #JO_SNAP_N]
    orrs  r2, r2, r3               @ (stage 3 step 7: no map epoch test here: an epoch change clears jit_resume)
    bne   .Lslow
    cmp   r1, #0
    beq   .Lslow
    ldr   r2, [r6, #JO_DL]              @ jit_rederive: L = min(dl, *ev), budget = L - 1 - c
    ldr   r3, [r6, #JO_EV]
    ldr   r3, [r3]
    cmp   r2, r3
    movhi r2, r3
    str   r2, [r6, #JO_LIM]
    sub   r2, r2, r0
    sub   r12, r2, #1
    mov   r2, #0
    str   r2, [r6, #JO_RESUME]          @ (used)
    ldr   r2, [r6, #JO_NENTER]
    add   r2, r2, #1
    str   r2, [r6, #JO_NENTER]
    adr   lr, .Lback
    push  {r3-r11, lr}                  @ stub_enter's frame
    mov   r11, r6
    ldr   r0, [r11, #JO_CPSR]
    ldmia r11, {r4-r9}
    ldr   r10, [r11, #56]
    and   r0, r0, #NZCVQ
    msr   cpsr_f, r0
    bx    r1
.Lback:                                 @ r0 = the reason, r4-r11 the driver's again
    cmp   r0, #JX_HIT
    bne   .Lafter
    ldr   r1, [r6, #JO_LIM]             @ JX_HIT as jit_step_post does it: c, next_pc, the block to resume at
    ldr   r2, [r6, #JO_BUDGET]
    sub   r1, r1, #1
    sub   r1, r1, r2
    str   r1, [r6, #JO_C]
    ldr   r2, [r6, #JO_ARG]
    bic   r2, r2, #1
    str   r2, [r6, #JO_NEXT_PC]
    ldr   r2, [r6, #JO_SITE]
    str   r2, [r6, #JO_RESUME]
    ldr   r2, [r6, #JO_NHIT]
    add   r2, r2, #1
    str   r2, [r6, #JO_NHIT]
    ldr   r2, [r6, #JO_CYCP]
    str   r1, [r2]                      @ *x->cyc[k] = st->c
    bx    r11
.Lafter:
    mov   r1, r0
    mov   r0, r6
    ldr   ip, [r6, #JO_CFN_AFTER]
    blx   ip                            @ jit_drv_after_c(st, reason)
    bx    r11
.Lslow:
    mov   r1, r0
    mov   r0, r6
    ldr   ip, [r6, #JO_CFN_SLICE]
    blx   ip                            @ jit_drv_slice_c(st, c)
    bx    r11

@ ARM9 fused ARM exits probe a direct-mapped front cache. Only a confirmed ARM-set hit
@ supplies a pair. Its full raw key, flip tag and checked entry have the same lifetime as
@ the pair in the sets. A miss leaves r1 pointing at the original set for stub_ind_miss_0.
@ An empty way matching raw zero copies stub_ind_empty, whose entries both lead to C as above.
FN stub_ind_arm_f0
    and   r1, r0, #((JO_LA0_N - 1) << 2)
    add   r1, r11, r1, lsl #1
    ldr   r2, [r1, #JO_LA0]
    mrs   r3, cpsr
    cmp   r2, r0
    ldreq r2, [r1, #JO_LA0 + 4]
    bne   2f
1:  tst   r2, #2
    bne   5f
    cmp   r12, #0
    addge r2, r2, #4
    msr   cpsr_f, r3
    bx    r2
5:  msr   cpsr_f, r3
    mov   r3, r2
    b     stub_ind_flip
2:  mov   r1, r0, lsl #(30 - JO_LA_ABITS)
    mov   r1, r1, lsr #(32 - JO_LA_ABITS)
    add   r1, r11, r1, lsl #4
  .if JO_LA_ARM_EXTRA
    add   r1, r1, #JO_LA_ARM_EXTRA
  .endif
    ldr   r2, [r1, #JO_LA_ARM]
    cmp   r2, r0
    ldreq r2, [r1, #JO_LA_ARM + 4]
    beq   3f
    ldr   r2, [r1, #JO_LA_ARM + 8]
    cmp   r2, r0
    bne   4f
    ldr   r2, [r1, #JO_LA_ARM + 12]
3:  and   r1, r0, #((JO_LA0_N - 1) << 2)
    add   r1, r11, r1, lsl #1
    str   r0, [r1, #JO_LA0]
    str   r2, [r1, #JO_LA0 + 4]
    b     1b
4:  and   r3, r3, #NZCVQ
    orr   r3, r3, #0x200
    b     stub_ind_miss_0

.Lstubs_end:
@ the stubs' extent from stub_enter (a constant: no relocation; no symbol in .text, which would take the profile's
@ samples of whatever the linker places next)
    .section .rodata.jit_stubs_bytes, "a", %progbits
    .balign 4
    .global jit_stubs_bytes
jit_stubs_bytes:
    .word .Lstubs_end - stub_enter
    .section .text.stub_all, "ax", %progbits

