---
id: EXP-0091
title: Paired ARM edge walk in the packed scan (both sides streamed to the next vertex)
status: dropped
area: r3d
date: 2026-12-14
branch: perf/w5-pipeline
bar: 0.15 ms saved on the short walk (mean of two Core offsets)
result: +0.149..+0.164 ms slower (32.87 -> 33.02 ms at pad 0) despite ~36K fewer instructions a frame; D-read misses 34,562 -> 35,172; rejected (trial 8d639d8)
source: DEVNOTES "December 14. Wave 5 paired ARM edges, rejected"; FINDINGS Part 95
---

## The idea

Walk a packed polygon's two sides together in ARM, streaming both to the next vertex, keeping the 28-byte span
records and the ordinary fallback. Switch `scanstream=7` (off) vs `15` (on), one calibration ELF.

## How it was measured

Short walk cell at 396 MHz, sound adapter on, every frame drawn. Times over the 192 moving frames, instruction means
over the 368-frame report; two Core offsets (`corepad` 0 and 0x460). All 410 picture marks matched at each pad; PCM
frame counts equal.

| pad | off ms | on ms | off instructions | on instructions |
|---|---:|---:|---:|---:|
| 0 | 32.8747 | 33.0233 | 3,799,896 | 3,763,213 |
| 0x460 | 32.9003 | 33.0640 | 3,799,896 | 3,763,922 |

At pad 0 the raster went from 10.37 to 10.49 ms and D-read misses from 34,562 to 35,172 a frame. Two loads account
for most of the new misses (170,974 and 37,778 over the run): the span width and a singleton W, both read back from
output the same loop had just written. Every other report bucket was unchanged (3draster 1,757,305 -> 1,718,258
instructions a frame).

## Why it was dropped

The same lesson as EXP-0061 and EXP-0076: the ARM926 does not allocate on stores, so reading back just-written
span fields misses. Fewer instructions do not help when the remaining ones wait on memory. The scalar walk stays; no
long-run or control cells were run after this screen.

Tests: the r3df suite passed (117,469 checks; 310,560 paired rows exercised, 106 of 120 convex scenes packed).
