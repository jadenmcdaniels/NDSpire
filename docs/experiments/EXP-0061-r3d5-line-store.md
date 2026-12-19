---
id: EXP-0061
title: The line store (r3d5) - 3D drawn line by line from span records
status: dropped
area: r3d
date: 2026-12-05
branch: perf/dec05-raster
bar: 25% of the fast rasteriser's cycles off, identical pictures
result: 9.5% slower on Twinleaf (7.74M -> 8.48M cycles of 3draster a frame, 16.64 -> 15.73 FPS); reverted
source: DEVNOTES "The line store (r3d5): drawn line by line from span records; measured, not kept"
---

## The idea

The fast rasteriser was 19.7 ms of a 59.9 ms average Twinleaf frame. Its cycles by cause: 49.4% pipeline,
40.6% data read misses, 5.7% code fetch, 4.2% write-buffer stalls; a third of all cycles were the 3 KB line
blocks being cold when the kernels, the edge marking, the copy and the clears reach them. The idea: record each
span as it is walked in polygon order, then replay a whole line at a time, so the line's three rows stay in the
8 KB data cache while every span of that line is drawn and finished.

## What was built (commit 3adbd36, removed in the next commit)

- The band walker unchanged; its seven kernel call sites reached through pointers. In line mode they are
  emitters: 32-byte records for the two direct single-pass kernels, 64 bytes for the table kernels of flat
  textured classes, the whole `r3df_kspan` (7 slots) for every other call.
- Records chained per line through a link to the *previous* record (a store only; replay reverses the chain).
  Constant fields in "materials" shared by consecutive polygons; the pre-modulated LUT choice made in band order.
- Tables in ring slots 2..63, no new memory but 2 KB of statics. A full table restarts the band over half the
  lines.
- Per line: replay into ring slot 0, edge marking against neighbours, fog, output, clear.

## Measured

Twinleaf, `gxfast=2 spusilent=2`, 3draster per average frame, one binary with `r3dlines=0|1`:

| path | instructions | cycles | pipeline | code fetch | data read (misses) | write buffer | FPS |
|---|---:|---:|---:|---:|---|---:|---:|
| band path | 2,642,253 | 7,744,302 | 3,856,300 | 355,824 | 3,204,062 (25,304) | 328,115 | 16.642 |
| line store | 3,120,785 | 8,477,786 | 4,462,599 | 634,357 | 3,368,284 (25,590) | 12,544 | 15.726 |
| first cut (no 64-byte records) | 3,439,842 | 9,902,461 | 4,925,570 | 1,175,587 | 3,742,679 (28,422) | 58,624 | 14.808 |

Only the two single-pass kernels' spans (`r3ddbg=1`): band path 6,657,729 cycles, line store 5,678,425 (data
misses 21,882 -> 12,724). The idea works for the simple spans and loses on the rest.

## Why it was dropped

9.5% slower on the scene it was made for; the estimate after every improvement in sight was 0-7% faster. The
premise is false on this cache: a Twinleaf line's 29 spans read about 6 KB of records, materials, texture rows
and LUT lines on top of the 3 KB of pixels, so the line block is evicted between drawing and finish (62 block
misses a line). And the per-polygon locality the band path has (a texture row reused by the polygon's next line,
its side values, its span struct) is lost. Misses on line blocks just became misses on records: 25,304 -> 25,590.

## Pitfalls for a deferred design

- A record that links forward needs a read-modify-write of the previous record: a read miss per span. Link
  backwards and reverse at replay.
- The single-slot pre-modulated LUT depends on the polygon drawn before; any other visiting order changes which
  kernel draws a polygon unless the choice is made in band order first.
- Kernels write their end state back into the span struct; a design reusing one struct must restore `flags`.
- `r3df_kspan` is 188 bytes; a full copy per span is 7 cache lines written and 7 read (the first cut's problem).
- The PC build has no direct kernels (`#if defined(__arm__)`): compact direct records run only under qemu-arm.
- `arm-none-eabi-nm` prints the qemu ELF's `.bss` objects as `t` (the JIT arenas make it executable).

## Kept, and not tried

Kept: the plugin's `causes=1` and `tools/speed/r3d_attr.py`. Not tried: 8-byte packed pixels (about 0.8 ms of a
drawing frame estimated); hidden-span removal from the records (EXP-0064, the span resolve r3d7, sized
that idea and stopped).
