---
id: EXP-0073
title: A denser translated-block format (no heads, no budget subs, cached guest registers)
status: dropped
area: jit
date: 2026-12-06
branch: perf/dec06-dense
bar: -2.5 ms a mean Twinleaf fast frame
result: what-if ceiling -1.97 ms a mean frame (-3.19 drawing / -1.07 light), closer bound -0.62 to -1.16; not built
source: DEVNOTES "Measured, not built: a denser block format"; FINDINGS "A denser block format, sized by a what-if"
---

## The idea

Profiling suggested translated blocks spend many words on bookkeeping: each block's head (check point, key word,
hit stub call), the budget's `sub r12` per block, and loads/stores of guest registers that have no host register
(r6, r7, r8, r12, r13). A denser format would drop or move these.

## How it was sized

Not with throw-away builds: without the budget subs translated code has no time and without the heads no slice
ends (a polling loop never returns), and no host register is free for more guest registers (r0-r3 scratch, r4-r10
guest r0-r5 and lr, r11 state, r12 budget). Instead the model plugin's what-if `wi=`: the same binary and
emulation, with chosen words of translated code left out of the model (no fetch, no cycles, no data access) and
the arenas compacted for the I-cache. An upper bound with identical pictures.

## Result (Twinleaf fast, against `wi=0`)

| what is left out | drawing frame | light frame | mean frame |
|---|---:|---:|---:|
| heads + budget subs | -2.69 ms | -0.87 | - |
| five guest registers | -0.49 | -0.23 | - |
| both | -3.19 | -1.07 | -1.97 |
| all of r6-r13 too | -3.30 | -1.12 | -2.04 |
| default timing, both | -2.74 | -0.99 | -1.73 |
| closer bound: head's two never-run words out of line, r13 pinned free | -1.02 | -0.33 | -0.62 |
| the same plus every executed head check free | -1.83 | -0.64 | -1.16 |

## Why it stopped

The ceiling itself (-1.97 ms) is below the -2.5 ms bar. An exact format must still charge time on every block
transition and test the budget at every check point (backward B, BL, BX / loads to pc, SWI), which the ceiling
gets for nothing. Register state traffic was half what the earlier profile counted (34.7K words a drawing frame,
not 73.9K).

## Ideas left, sized above

- A fused budget test at a check point's exit (`subs r12, r12, #n; bpl body`) when the target block writes NZCV
  before reading it: 2 words instead of 4.
- The key word and the hit-stub call out of line.
- Guest r13 in host sp (every stub that reaches C or pushes would switch stacks). EXP-0089 and EXP-0090 are a later
  byte-level attempt.
