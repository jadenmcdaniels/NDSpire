---
id: EXP-0076
title: Packed-list preparation fused into the 3D frame set-up pass
status: dropped
area: r3d
date: 2026-12-13
branch: perf/raster-scan
bar: faster 3D on the short walk, one layout, identical pictures
result: D misses 899 -> 519 a frame but 3draster I misses 550 -> 1,556; 3D 14.48 -> 15.02 ms (raw 54.94 -> 55.47 ms); reverted
source: DEVNOTES "December 13. Both polygon sides in one walk; set-up fusion did not pay"; FINDINGS "Both polygon sides in one walk"
---

## Context

Step 3 of the packed-scan work kept a change that walks both polygon sides in one pass (3D 14.75 -> 14.55 ms on the
short walk), because the right-side pass was reading back spans the left pass had just stored, and ARM926 stores
do not allocate in the D-cache. This entry records the second half of that step, which was not kept.

## The idea

Prepare each polygon's packed-list entry inside the frame set-up's pass over the polygon list, right after its
texture lookup and classification, while its vertices are still in the D-cache. The full list stays complete and
every failure still precedes the first framebuffer write.

## Measured (short walk, one layout)

| | before | fused |
|---|---:|---:|
| D misses of the preparation, a frame | 899 | 519 |
| 3draster I misses, a frame | 550 | 1,556 |
| raw ms | 54.94 | 55.47 |
| 3D ms | 14.48 | 15.02 |

## Why it was dropped

The fused pass's code (set-up, texture get, classify, preparation, shapes, sides, insert) no longer fits the
16 KB I-cache; the fetch misses cost twice what the data misses saved. Fusing loops to save data misses only works
when the fused body still fits the I-cache.

Not tried: band-ordered job records instead of the fixed `rows[48][192]` table.

## Pitfall from the kept half

Designated initialisers on the two edge iterators made GCC zero-fill them through `memset` (+8.7K libc
instructions a frame, outside the r3df profile bucket); assigning fields one by one fixed it.
