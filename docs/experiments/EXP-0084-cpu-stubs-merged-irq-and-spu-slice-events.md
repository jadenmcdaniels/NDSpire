---
id: EXP-0084
title: A merged IRQ return-and-entry stub (P5); SPU sample events at slice ends (P6)
status: dropped
area: jit
date: 2026-12-13
branch: perf/cpu-stubs
bar: -0.15 ms on the walk, sound key on and off, in a shape that fits the stubs' copy
result: P5 chain-only merge projects 0.07-0.08 ms (full leaf 0.15-0.2 ms but needs 60-120 B the copy lacks); P6 left ~4K cycles a frame on Platinum and is excluded where captures run; neither built
source: DEVNOTES "December 13. cpu-stubs P5 (a merged IRQ return and entry) and P6 (SPU sample events at slice ends): not built"; FINDINGS "cpu-stubs: the stub profile key on and off"
---

## P5: merging the HLE return's pending-interrupt path with the interrupt entry

When the HLE return stub finds an interrupt pending it calls the C fast-IRQ check, which calls the HLE entry leaf;
the scheduler's interrupt event calls the same. Counts (ARM9; ARM7 0-26):

| run | returns served | entries in place | at a return (chain) | at the event |
|---|---:|---:|---:|---:|
| short walk, key on | 73,425 | 73,412 | 40,154 (55%) | 31,305 |
| short walk, key off | 86,348 | 86,337 | 34,616 (40%) | 37,909 |
| NSMB, key on | 11,187 | 11,179 | 9,499 | 1,123 |
| MKDS, key on | 20,457 | 20,447 | 17 | 18,581 |

Cost a call on a drawing frame: entry leaf 130.8 instructions / 469.5 cycles (5.6 I-misses, 1.2 D-misses); fast
check 53.5 / 239.4; return stub 133.1 / 394.3. All IRQ functions: 0.54 ms over the walk key on, 0.78 key off;
NSMB 0.18, MKDS 0.60 ms a frame (its working set evicts the IRQ code every time).

Why not built:
1. Room. The stubs' copy is 7,792 B of 8,192. A leaf doing both callers' work (mode, event-time and halt tests,
   exception address, bank swap, DTCM/TLB write test, vector read, handler cache, dispatcher flags) is about
   115-130 instructions (460-520 B) even with the ARM7 and TLB cases left to C.
2. A chain-only merge in the return stub (~75 instructions, 300 B) keeps the dominant cost, the misses: it reads
   the same core state lines and runs ~10 new lines of stub code, ~400 cycles, saving ~300 a chain: 0.08 / 0.07 ms
   on the walk. MKDS has 17 chains in its whole window.

Next if room is made: the full leaf for both callers projects 0.2 / 0.15 ms and needs 60-120 B more than the copy has.

## P6: SPU sample events moved to slice ends

The earlier deferred-sample work (spu-late) already runs most sample events while the ARM7 is halted: Platinum
short walk key on 26.6 events a drawing frame remain (~4K cycles). NSMB and MKDS run 547 window samples a frame
(187 instructions each; NSMB ~250-300K cycles, MKDS 424K) because both use a capture unit, and a deferred sample
must store nothing: capture stores are guest memory the ARM7 reads, so moving them to slice ends changes their
timing. What is left on Platinum is not worth an event path. Not built.
