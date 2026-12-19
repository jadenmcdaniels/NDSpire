---
id: EXP-0085
title: Re-ranking the on-chip hot stretch after the cpu-stubs merge
status: dropped
area: sram
date: 2026-12-13
branch: perf/cpu-stubs
bar: no scene more than 0.15 ms slower, sound key on and off
result: walks -0.38..-0.58 ms but NSMB key on +0.324 ms and MKDS key off +0.233 ms; not kept (master's hot section list kept)
source: DEVNOTES "December 13. cpu-stubs on master 40aca64: the final verdict; the stretch re-rank not kept"; FINDINGS Part 60
---

## The idea

After the cpu-stubs branch (a second-level lookaside behind the indirect-miss walk, kept) merged master, re-run the
code layout procedure: rank functions by measured heat over ten runs, rebuild the list of what goes into the 64 KB
on-chip hot stretch, order plain `.text` by call order.

## Measured

The procedure moved 13 functions out of the stretch and 8 in (out: several raster row kernels, the interpreter's
slow paths, the block lookup; in: deferred sound mixing, the slow polygon clipper, the IRQ memo, the interpreter's
ALU path), and 21 / 18 in the call-order group. Link check 25 checks, 0 failed. Raw ms against the merged tree with
master's list, key off / on:

| scene | key off | key on |
|---|---:|---:|
| short walk | -0.570 | -0.390 |
| long walk | -0.501 | -0.380 |
| Platinum control | -0.584 | -0.412 |
| NSMB | +0.029 | **+0.324** |
| MKDS | **+0.233** | -0.087 |

## Why it was dropped

Two cells are more than 0.15 ms slower. A stretch ranked by the Platinum-heavy run set evicts what NSMB (key on)
and MKDS (key off) need. The tree kept master's hot section list.

## For reference: the branch's kept result against master 40aca64

With master's layout, the branch was faster in all ten cells (raw ms): short walk -0.580 / -0.530, long walk
-0.584 / -0.475, NSMB -0.753 / -0.915, MKDS -0.850 / -0.866, Platinum control -0.595 / -0.519. A one-ELF control
(`jitla2=0` vs `1`) agreed within about 0.05 ms, so the gain is the lookaside, not layout. From boot (streamed
Platinum, sustained walk): 40.119 -> 39.511 raw ms, 23.953 -> 24.307 FPS inclusive; pictures, PCM and LCD deliveries
equal master in every cell.

Lesson: a layout re-rank must be judged on every game and both sound modes; the walk alone always looks good
because it is what the ranking was made from.
