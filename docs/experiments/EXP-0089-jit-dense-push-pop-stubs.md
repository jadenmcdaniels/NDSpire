---
id: EXP-0089
title: jit-dense - push / pop through two stub entries, no dead Thumb BL-prefix constant
status: partial
area: jit
date: 2026-12-14
branch: perf/jit-dense
bar: walk key on -1.0 ms on/off, no cell losing more than 0.1 ms
result: every cell faster, walk key on -0.420 ms, MKDS key off -0.839 ms; under the bar, left off by default; turned on by default later in jit-dense2 (EXP-0090)
source: DEVNOTES "December 14. jit-dense: the emitted code's bytes, ranked; push / pop through two stub entries and no dead BL-prefix constant"; FINDINGS Part 76
---

## What the translated code is made of (walk key on)

ARM blocks: 2.71 host words a guest instruction (10.46 B); Thumb 2.48 (9.76 B). Of fetched words (I-miss weighted):
the guest operation's own 35% (ARM) / 45% (Thumb), state block loads/stores 14.5 / 11%, register moves 12.7 / 9.4%
(mostly a load's result out of r0), budget `sub r12` 8.5 / 8.3%, memory stub calls 7.7 / 6.1%, block heads 10-11%.
The 20 hottest blocks are in the zone (0.61 ms together); the walk's cost is the arena's long tail (3,822 I-misses a
frame at 208 cycles). Push and pop are the densest: Thumb `push {r4-r6, lr}` 9 words, `pop {r4-r6, pc}` 12. A Thumb
BL pair is 9.9 words, 3.3 of them the prefix's lr constant, which the suffix overwrites.

## Ranking (estimated ms on the walk key on, from the words' share of their lines' misses)

| item | ms |
|---|---:|
| key word out of the block head | 0.32 (a slice end then needs a host-address lookup) |
| push / pop through stubs | 0.28 |
| a load's result straight into its register | 0.26 |
| kind word after indirect-branch calls | 0.15 |
| dead BL-prefix constant | 0.08 |
| sp-relative single loads | 0.00 (MKDS 0.06) |

Not exact or not possible: fewer `sub r12` (each exit's amount differs), lazy flags (guest NZCV already lives in the
host CPSR), cross-block register allocation (no free register).

## What was built (headless `jitfmt=MASK`)

- Bit 4: an ARM9 `LDMIA sp!` / `STMDB sp!` with guest r13 in the state block becomes `mov r1, #4m; bl stub9_spia /
  spdb` instead of five words (load r13, compute, write back, address, call). The two new stub entries do the
  writeback and fall into the existing block read/write stubs, so slow paths and thunk tests are unchanged.
- Bit 8: a Thumb BL/BLX prefix whose suffix is translated in the same block writes nothing.

## Result (one binary, `jitfmt=03` vs `15`, ten cells)

Every cell faster: walk key on -0.420 ms (key off -0.400), long walk -0.347 / -0.403, control -0.408 / -0.399, NSMB
-0.119 / -0.210, MKDS -0.451 / -0.839. ARM9 code 4.277 -> 3.870 ms, I-misses -1,704 a frame, the zone holds 570
blocks instead of 513. Estimates were 0.92-1.18x the measured gains. Bit 4 adds one executed instruction per push/pop
(NSMB +5,113 instructions a frame) but still wins on misses.

## Verdict

Not kept at the time: 0.42 ms against a 1.0 ms bar. The code stayed, off by default; the follow-up (EXP-0090) set
both bits on by default under a lower per-item bar. Exactness: fuzz, memory, SMC and determinism suites, lockstep
(203.9M comparisons, 0 diverged), identity against master on all scenes.

## Pitfalls

- The new stub entries fall into the block stub macro's first instruction: nothing may go between them.
- Each bit alone on MKDS key on moved -0.47 (bit 4) and +0.18 ms (bit 8, layout): judge them together.
- A Thumb block after a BL return starts at the return address, so its push and pop can land in different blocks;
  tests must cover one-record blocks.
