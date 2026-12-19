---
id: EXP-0094
title: Four-sample tile depth groups in the packed scan
status: dropped
area: r3d
date: 2026-12-14
branch: perf/w5-surface
bar: 0.15 ms saved on the short walk (mean of two Core offsets)
result: 0.11734 ms saved (0.107 / 0.128 at the two offsets); band loop grew 0xda0 -> 0xf4c B and broke a link spacing guard; rejected (659733a)
source: DEVNOTES "Part 99. Wave 5 tile depth groups"; FINDINGS Part 99
---

## The idea

A census over 95 PC frames found that 3,515,248 of 3,800,500 grouped interior samples of opaque indexed tile rows
passed or failed the depth test together with their whole quartet. So test four depths with one load: hidden groups
skip all sampling, visible groups interleave four index and palette reads, mixed groups fall back to two scalar
pixels before testing again. The remaining count is packed into the high twelve bits of the row mask.

## Measured

One calibration ELF at 396 MHz, active mixing, every frame drawn; short walk, 192 timed frames, 368-frame
instruction means.

| corepad | off ms | on ms | off instructions | on instructions |
|---|---:|---:|---:|---:|
| 000 | 33.08490 | 32.97799 | 3,796,920 | 3,774,441 |
| 460 | 33.20867 | 33.08091 | 3,797,807 | 3,774,087 |

3draster 1,754,574 -> 1,729,418 instructions a frame. Pictures and the full WAV identical byte for byte.

## Why it was rejected

0.117 ms against a 0.15 ms gate. And the band loop grew from 0xda0 to 0xf4c bytes, which pushed two later hot
functions a page apart and failed the calculator link's 0x3400 spacing guard: the placement cost would have to be
paid elsewhere. Stopped before the sustained and control cells.
