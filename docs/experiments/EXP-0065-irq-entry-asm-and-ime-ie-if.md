---
id: EXP-0065
title: Interrupt entry in assembler; IME / IE / IF accesses without thunks
status: dropped
area: jit
date: 2026-12-05
branch: perf/dec05-irq2
bar: 0.8 ms a drawing frame for the two items together (0.3 ms for item 2 alone)
result: asm entry saved 0.17-0.21 ms of irq but block growth ate it (plain FPS 19.287 -> 19.343 at best, 19.409 -> 19.197 outside the block); IME/IE/IF upper bound 0.5-0.6 ms; neither kept
source: DEVNOTES "Interrupts and hand-offs in translated code, second step" (items 1 and 2); "Interrupts and hand-offs in translated code" (what did not pay)
---

## Item 1: the interrupt entry in assembler (built in e835375, removed in the next commit)

The fast interrupt entry and its leaf rewritten in assembler with the same conditions, order and writes as the C
(unit suite `irq_fast` 1414 checks, frames, PCM, data, states and counts equal). Three placements, each measured
switch off vs on in one binary (Twinleaf 19060..19359, fast timing, model ms a drawing frame):

| placement | block bytes | irq off -> on | dispatch off -> on | plain FPS off -> on |
|---|---:|---|---|---|
| in the copied stub block, among the stubs | +1,056 | 1.937 -> 1.725 | 2.731 -> 2.758 | 19.287 -> 19.343 |
| in the block, last | +1,056 | 1.963 -> 1.796 | 2.612 -> 2.703 | 19.339 -> 19.347 |
| outside the block (program text) | 0 | 1.919 -> 2.836 | 2.568 -> 2.651 | 19.409 -> 19.197 |

Why it does not pay: the entry is bound by data lines, not instructions. The assembler entry is 135 host
instructions and 862 model cycles a call (364 calls a drawing frame); its costly loads are the same lines the C
reads (cp15 exception/DTCM address 95 cycles a call, dispatcher flags two lines 116, the vector word 68, map epoch
40, BIOS pointer 29). The C it replaces already runs from the hot stretch at a similar instruction count. In the
block it saves 0.17-0.21 ms, less than the block's growth costs (64 bytes less for hot blocks in the ARM9 zone
cost 0.25 ms on Twinleaf, see EXP-0069). Outside the block it runs from SDRAM at about 12 cycles an instruction
and costs 0.92 ms more.

What would pay instead (measured in the C path, not built): a mirror of "the vector word's address, or none"
next to the JIT state, written wherever exception/DTCM addresses or HLE BIOS pointers change (saves ~0.1 ms);
the six dispatcher flags the leaf reads moved onto one cache line (one miss an entry, ~0.1 ms).

## Item 2: IME / IE / IF accesses (measured, not built)

On a fast-timing drawing frame the ARM9's 22 thunks for these registers run 3,149 times (of 3,877 accesses) for
0.692 ms of thunk code, plus 0.32 ms of IF/IE stores that go to C under `gxfast`: 1.01 ms. Default timing
0.875 ms; ARM7 0.064 ms. The cost is fetch misses, not work: an IME thunk call is 15 instructions, 102 cycles,
1.14 fetch misses (the handlers run once an interrupt and the rendering evicts their lines in between). Moving
the work elsewhere saves only misses, and either grows the zone's blocks or needs a per-site part in the stub
block, which has 16 spare bytes. Upper bound about 0.5-0.6 ms; with item 1 at zero the 0.8 ms stop rule held.

## Earlier step: what did not pay

Removing three C callers of the entry was worth 0.14 ms a drawing frame (70 of 280 instructions). The entry leaf
(143 instructions, 690 cycles) and the HLE return stub (139, 670) were then most of the 2.0 ms `irq` column, both
miss-bound (about 50 cycles a cache line, 25 lines an interrupt).

## Pitfalls

- A stub outside the copied block is called at its link address (from SDRAM on the calculator), and the context
  profile's marker for it is `nm`'s address, not the arena copy's.
- Every byte the copied stub block grows moves every block of the ARM9 zone.
