---
id: EXP-0083
title: Eight-line bands in the packed 3D scan
status: dropped
area: r3d
date: 2026-12-13
branch: perf/raster-mem
bar: walk gain >0.2 ms and data misses per band visit -30%
result: +0.831 ms a frame slower (47.255 -> 48.086 raw ms) despite -21,849 instructions; band-loop D misses +18.7%; not kept
source: DEVNOTES "December 13. Eight-line bands in the packed scan: slower, not kept"
---

## The idea

Double the packed scan's band height from 4 to 8 lines, halving the per-band job set-up. The ARM band loop takes the
row slot as `y & (BAND_LINES-1)`, so only constants changed. Depth then needs 10 ring rows (10,560 B) and
translucency 8 (2,048 B): 12,608 B, more than the 8 KB on-chip block, so it was measured with the rows in the line
ring against the same tree's 4-line bands (`r3drows=0 sramdata=0x1f`), two builds with the hot stretch unchanged.

## Measured (short walk, key off, per frame of 368)

| | 4-line bands | 8-line bands |
|---|---:|---:|
| raw ms | 47.255 | 48.086 (+0.831) |
| instructions | 4,716,631 | 4,694,782 (-21,849) |
| band loop cycles | 2,761,943 | 3,007,164 (+245,221) |
| band loop D-read misses | 8,434 | 10,015 (+18.7%) |
| reduce pass cycles / misses | 242,579 / 1,084 | 392,779 / 2,021 |
| ring read misses | 8,035 | 10,762 (+34%) |
| 3D raster cycles | 5,000,460 | 5,360,970 |

## Why it was dropped

The bands save only job set-up (21,849 instructions); the working set grows past the 16 KB D-cache: 10 depth rows +
8 colour rows (1 KB each) + 2 KB of IDs = 20.6 KB against 11.3 KB with 4-line bands. The loss is on the data side
(D-read stall +254,092 cycles of the +245,221 in the band loop; fetch only +633), so the 4-byte code shift between
builds does not explain it. Identity held (packed-plane trace SHA-256 equal over 167 batches; frames, WAV, states
equal). Not started: reordering span records.
