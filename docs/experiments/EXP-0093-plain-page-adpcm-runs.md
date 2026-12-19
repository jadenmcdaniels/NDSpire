---
id: EXP-0093
title: Plain-page ADPCM runs - packed ADPCM transitions without per-step budgeting
status: dropped
area: spu
date: 2026-12-14
bar: 0.15 ms saved on the short walk (mean of two Core offsets)
result: +0.0494 ms slower despite -64K instructions a frame (spu bucket 347,608 -> 275,346); kernel CPI 1.45 -> 2.03; rejected
source: DEVNOTES "Part 103. Plain-page ADPCM runs, rejected"; FINDINGS Part 103
---

## The idea

The short walk's channel samples are all ADPCM (2,719,452 channel samples, about 2,212,090 decode steps). A channel
with period >= 256 advances at most two nibbles per output sample, so in a window clear of the loop point, the end and
a page boundary, the decoder can skip budgeting each step. A 2,848-byte table packs the unsigned delta and next index;
the ARM loop keeps the sign separate (for the -32768 header and signed zero). A directed test covers all 89 indices and
16 first nibbles, including a write during a window. Switch `spufast=0|1`.

## Measured

One calibration ELF, 396 MHz, sound HLE 3, active mixing, full drawing; 192 timed frames, 368-frame report counts.

| corepad | ms off / on | instructions off / on | D-read misses off / on |
|---|---|---|---|
| 000 | 32.75324 / 32.79589 | 3,742,869 / 3,678,536 | 34,234 / 35,071 |
| 460 | 32.70409 / 32.76023 | 3,742,869 / 3,678,270 | 34,391 / 35,215 |

Mean +0.0494 ms. The new kernel ran at 2.03 cycles an instruction against 1.45 for the batch kernel it replaced;
the 2,848-byte table adds about 840 D-read misses a frame. Pictures, all 224,295 stereo WAV frames and the end state
matched byte for byte.

## Why it was rejected

Instructions fell 1.7% but the table's misses ate the gain: a lookup table that does not stay in the 8 KB D-cache next
to the raster's working set is not free. Also, the calculator link failed one placement-spacing guard (two hot
functions 0x3c00 apart against a 0x3400 limit). Stopped before the sustained and control cells.
