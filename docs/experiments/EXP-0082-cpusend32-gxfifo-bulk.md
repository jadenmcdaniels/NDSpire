---
id: EXP-0082
title: MIi_CpuSend32 to the GXFIFO as one bulk intake
status: dropped
area: jit
date: 2026-12-13
branch: perf/sdk-leaf
bar: 0.4 ms on the walk
result: upper bound 0.48 ms a walk frame before the helper's own cost; exact version spans six blocks and must stop mid-loop (9.9% of calls take an interrupt inside); not built
source: DEVNOTES "December 13. MIi_CpuSend32 to GXFIFO as one bulk intake: not built"; FINDINGS "MIi_CpuSend32 to GXFIFO: what a bulk intake could save"
---

## The idea

Recognise the NitroSDK copy routine `MIi_CpuSend32` when it targets the GXFIFO and hand its words to the geometry
engine in bulk, as an intrinsic, instead of running the translated per-word loop.

## Sizing

- Removable: the per-word JIT path of the loop (translated loop, I/O stub, GXFIFO thunk, block read stub, arena
  thunk), about 128 model cycles a word. At 1,487 words a walk frame: at most 190,000 cycles, 0.48 ms, before the
  helper's own per-call and per-word cost.
- Not removable: the FIFO write itself (140 cycles a word, 1.321 ms a drawing frame) and the geometry.
- A run write measured earlier (EXP-0068) costs 110 cycles a word plus ~750 fixed on short runs, and 73% of the
  calls send 6 words or fewer, where that fixed cost eats the gain.

## Why not built

The bound sits at the bar before any cost is charged, and an exact version is not one block:
- it must reproduce the loop's state at every iteration where translation can stop (budget used up at a check
  point, or a GXFIFO store that schedules an event), the global cycle count at each word's store, and registers and
  flags of that iteration; 9.9% of calls take an interrupt inside the loop, so stopping is the common case;
- the routine is six blocks, so the intrinsic's code watch must cover all six.

## If taken up

Match the whole routine, bulk only for calls of 13 words or more (80% of the words), and stop at each slice check
point exactly as the translated loop does.
