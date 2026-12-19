---
id: EXP-0079
title: W-buffered lists on the packed scan path (for MKDS)
status: dropped
area: r3d
date: 2026-12-13
branch: perf/raster-w
bar: move MKDS batches onto the packed scan path (estimate about -18 ms a frame)
result: not built; W is one of six tests every one of MKDS's 309 batches fails, so W alone moves 0 batches
source: DEVNOTES "December 13. W-buffered lists on the packed scan path: not built, MKDS fails five other tests"; FINDINGS "MKDS's 3D batches against the packed scan path's tests"
---

## The idea

Admit W-buffered display lists to the packed scan path so MKDS, whose lists are all W-buffered, would take it.
The estimate was about -18 ms a frame if MKDS gained what Platinum gained (32%).

## Measured first: a census

A counting build (`R3DF_CENSUS=1`, PC and tests only) recorded which of the path's tests each MKDS batch fails.
Besides W, every one of MKDS's 309 batches also fails:

| test | MKDS |
|---|---|
| batch gate (edge marking on, fog etc.) | edge marking off in all 309 batches |
| at most 512 sorted polygons | 1,000 a batch, up to 1,259; jobs, spans and Gouraud rows do not fit the 192 KiB ring beside the band rows |
| 8-bit texel indices | 4x4 textures decode to 16-bit indices: 45.8% of pixel visits |
| no shadow volumes | 89 shadow polygons, 10.8% of visits a batch (no stencil in the packed word) |
| W <= 32,767 after the shift | 16.2% of visits exceed it (the packed perspective numerator and the division bound assume 15-bit W) |
| no `transNewDepth` on opaque polygons | 63.1% of visits (harmless, but rejected by the test) |

Admitting W, 16-bit indices and opaque new-depth together still leaves 26.0% of visits failing in every batch.
The path is all-or-nothing per batch, so 0 MKDS batches would move. NSMB fails the gate (edge marking off, fog on)
and wide W in every batch too, with only 992 pixel visits a batch.

## Why not built

Nothing moves until all of these exist, each about the size of a full ARM row-class step:
1. a batch gate without edge marking, and band-ordered storage for ~1,300 jobs and 6,000 spans;
2. W depth in the job rows (every W row must compute the perspective factor before the depth test; Z rows skip it
   for hidden pixels);
3. 16-bit index variants of the level, perspective, translucent and tile loops;
4. a stencil byte plane and mask/shadow rows;
5. W up to 65,535 with the division exact in 32 bits.

The payoff is unmeasurable until all five are done. Kept: the census in the counting builds.
