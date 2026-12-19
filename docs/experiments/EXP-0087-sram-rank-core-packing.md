---
id: EXP-0087
title: sram-rank - every on-chip SRAM page priced; the Core packing for a freed page
status: dropped
area: sram
date: 2026-12-14
branch: perf/sram-rank
bar: walk key on -0.5 ms, no cell more than 0.1 ms slower
result: packing walk key on -0.770 ms but MKDS key off +0.246 ms, traced to a Core heap-offset shift; reverted (code a67b2a9); the pricing tools kept
source: DEVNOTES "December 14. sram-rank: every on-chip SRAM use priced; the Core packing built and measured, not kept"; FINDINGS Part 73
---

## The question

Which allocation of the SRAM mover's pages gains the most on the Platinum walk with no other cell (five scenes,
sound HLE key on/off) slower by more than 0.1 ms?

## Pricing every page

A new plugin option `wpages=1` and `tools/speed/sram_price.py`: a page in SRAM is priced by what taking it away costs
(misses x (slow fill - fast fill)); a page in SDRAM by what moving it gives (its stall - misses x fast fill). Master's
priced runs reproduce master's cells to the digit. Findings:
1. Every SRAM page in use except the rows block's first costs MKDS at least 0.25 ms if taken away (cheapest: stretch
   page 15, 0.249 / 0.267).
2. Best candidates: the rows block's second page (walk key on 0.518, MKDS and NSMB 0) and the stack's top page (walk
   0.460, MKDS 2.51 / 2.37).
3. The stack top page is the OS-given stack, whose buffers go to OS calls, which the SRAM safety rules forbid on a
   moved page. Marked fast in the model only: walk -0.61 / -0.55, MKDS -2.47 / -2.64. (Followed up in EXP-0088.)

## What-ifs (one binary)

| what | walk on | walk off | NSMB off / on | MKDS off / on |
|---|---|---|---|---|
| B: rows page 2 instead of stretch page 16 | -0.52 | -0.49 | +0.07 / +0.06 | **+0.43 / +0.41** |
| T: B with the span list in the rows block | -0.47 | -0.60 | +0.03 / +0.03 | **+0.35 / +0.37** |
| C, D: two or four stretch pages to the ARM9 JIT zone | +0.20, +0.67 | +0.15, +0.78 | | +0.50, +1.49 on |
| G: SPU head + scheduler lines packed as one page, rows page 2 in the freed page | -0.63 | -0.63 | +0.04 / +0.02 | +0.08 / +0.05 |

Every one-page swap fails on MKDS; G passes every cell, so it was built.

## The packing (F, commit a67b2a9)

Reordered Core members so one 4 KB page holds the scheduler's events, tasks, global cycles, block state, run flags,
timers and the SPU's first 0xb68 bytes; the Core allocation 4 KB longer and aligned so `events` starts a page; the
rows block's second page as its own SRAM region; the span scratch list moved into the rows block.

Ten cells (raw ms vs master M; H = F without the span list move; X = master with only the Core shifted by the same
offset as F):

| cell | M | F | H | X | F - X |
|---|---:|---:|---:|---:|---:|
| walk off | 46.700 | -0.250 | -0.310 | +0.100 | -0.350 |
| walk on | 38.880 | **-0.770** | -0.840 | -0.250 | -0.520 |
| long walk off | 47.553 | -0.134 | -0.170 | +0.130 | -0.264 |
| long walk on | 39.956 | -0.679 | -0.707 | -0.257 | -0.422 |
| control off | 44.920 | -0.143 | -0.167 | +0.040 | -0.183 |
| control on | 37.058 | -0.656 | -0.705 | -0.263 | -0.393 |
| NSMB off | 42.018 | -0.423 | -0.277 | -0.475 | +0.052 |
| NSMB on | 34.728 | -0.522 | -0.456 | -0.593 | +0.071 |
| MKDS off | 143.104 | **+0.246** | +0.258 | +0.351 | -0.105 |
| MKDS on | 140.807 | -0.097 | -0.089 | +0.025 | -0.122 |

## Why it was dropped

MKDS key off is 0.246 ms slower; the rule allows 0.1. Column X shows the cause: shifting the Core alone costs MKDS
key off +0.351 (and gives NSMB -0.48 / -0.59). Against X, the packing itself does what G predicted. Priced runs of
MKDS key off: F's fetch stall +0.36 ms in plain `.text` (the span list change resized raster kernels by -24..+56 B);
H's data stall +0.06 from cache conflicts that moved with the Core.

The shift was not tuned away: with `events` page-aligned, the Core's page offset is fixed on every machine, while
master's is wherever malloc puts it (0x018 in the model, unknown on the calculator). Padding members to land at 0x018
again would tune to the model's heap, not the calculator's.

All tests passed and untimed identity held. After the revert the model ELFs are byte-identical to master's.

## For the next attempt

Compare at several Core offsets and use means (the approach EXP-0088 took), or align master's Core the same way
first as its own baseline. Kept: `wpages=1` and the pricing scripts.

## Pitfall

The calibration cells' args file is read into a heap block before the Core: different argument lengths move the
Core. Give every build arguments of equal length.
