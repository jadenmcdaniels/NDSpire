---
id: EXP-0023
title: 3D drawing when little is drawn (r3d4) - pay only for drawn lines and polygons
status: partial
area: r3d
date: 2026-11-30
branch: m5/r3d4
bar: NSMB 3D raster 4.19 -> 1.5 model ms a game frame; pixel-identical to the fast mode of 7060cbb
result: NSMB 3D raster 4.19 -> 2.00 model ms a game frame (6.0 a drawn frame); target 1.5 not reached; pixel-identical
source: FINDINGS Part 36; DEVNOTES "3D drawing when little is drawn"; r3d4 step 3
---

## What was asked

A hardware run of NSMB World 1-1 (build 7060cbb, one screen, one frame in three drawn) put the fast 3D rasteriser at
5.4 ms a game frame, ~16 ms a drawn frame, for one small character and a few objects over a 2D level. Goal: a 3D
frame costs what it draws, pixel-identical to the fast mode of 7060cbb on every scene.

## How it was measured

- The calculator's configuration `r3d=fast shown=top render=3 slices=1 jit=1 geomskip=1 spusilent=1`; scene list
  `build/bench/r3d4-calc.txt` (nsmb-intro, nsmb, mkds, platinum); `FUNCS=250 SCENES=build/bench/r3d4-calc.txt
  ENGINE=core JOBS=1 tools/speed/bench.sh LABEL` from a copy of the tree; qemu-arm -cpu arm926 + the ARM926 plugin,
  fill=118, write=6, word=6, writeback=60.
- Counts from the PC build (`r3dstats=1`; new counters `lines_poly`, `lines_drawn`).
- Step 1's measurement build names the inline parts of r3df_frame (`r3df_frame_setup`, `r3df_clear_band`,
  `r3df_fog_line`, `r3df_edge_mark`, `r3df_copy_row` instead of memcpy). Same pictures as master; whole frame within
  layout noise (nsmb 45.3 -> 45.4, mkds 109.4 -> 108.6, platinum 111.6 -> 112.4, intro 127.2 -> 125.4 model ms).
- Model ms of a category = sum over its functions of instructions x model CPI / 396 MHz.

## Step 1: measure

Per drawn 3D frame:

| scene | polygons | polygon-lines | span pixels | lines in a polygon's range | lines with a drawn pixel |
|---|---|---|---|---|---|
| nsmb (World 1-1) | 233 | 457 | 700 | 26.5 | 26.5 |
| nsmb-intro | 1,693 | 3,526 | 16,714 | 141.4 | 141.3 |
| mkds | 1,080 | 7,121 | 103,714 | 192 | 192 |
| platinum | 342 | 5,478 | 124,623 | 192 | 192 |

Where the time goes before r3d4 (host instructions / model ms per game frame = a third of a drawn frame):

| category | scales with | nsmb | nsmb per drawn frame | nsmb-intro | mkds | platinum |
|---|---|---|---|---|---|---|
| kernels | pixels | 28.6K / 0.24 | 0.71 ms | 584K / 3.60 | 1,815K / 11.02 | 1,957K / 10.68 |
| polygon walk and span set-up | polygon-lines | 200K / 1.18 | 3.53 ms | 1,372K / 7.53 | 1,375K / 6.82 | 910K / 4.69 |
| frame set-up | polygons | 32.5K / 0.42 | 1.27 ms | 235K / 3.02 | 186K / 2.48 | 52.9K / 0.79 |
| clears of the line planes | 192 lines | 71.6K / 0.75 | 2.26 ms | 71.6K / 0.75 | 70.9K / 0.75 | 71.6K / 0.75 |
| band walk | bands, polygons | 8.4K / 0.18 | 0.53 ms | 59.9K / 1.11 | 39.8K / 0.64 | 15.0K / 0.34 |
| fog scan (nsmb: fog on, no fogged pixel) | 192 lines | 57.9K / 0.84 | 2.53 ms | - | - | - |
| edge marking | 192 lines | - | - | - | - | 152K / 1.53 |
| hand-over copy to the 3D layer | 192 lines | 26.7K / 0.84 | 2.51 ms | 26.7K / 0.85 | 26.4K / 0.84 | 26.7K / 0.82 |
| per-line glue | lines | 18.7K / 0.59 | 1.77 ms | 51.1K / 1.38 | 38.6K / 1.04 | 22.8K / 1.06 |
| **3D raster bucket** | | **446K / 5.08** | **15.2 ms** | 2,401K / 18.27 | 3,553K / 23.63 | 3,209K / 20.71 |
| 2D side reading the 3D line | 192 lines | 37.7K / 0.85 | 2.56 ms | 55.5K / 1.01 | 61.2K / 1.02 | 86.9K / 1.15 |

NSMB per drawn frame: 9.6 ms do not depend on what is drawn (clears 2.3, fog scan 2.5, copy 2.5, per-line calls
1.8, band walk 0.5; plus 2.6 ms of 2D reads of mostly-transparent lines); 4.8 ms scale with polygons (~1,300
instructions a polygon-line; polygons are 1.96 lines and 3 pixels each); 0.7 ms with pixels.

## Step 2: pay only for what is drawn (kept)

- Each ring slot keeps its dirty x range (rounded out to 4 pixels) and stencil-dirty flag; `r3df_prep_band` clears
  only lines inside some polygon's range, and only the dirty range.
- A line with no drawn pixel is uniform (the clear colour, fogged once per frame if needed): `r3df_out` holds the
  uniform row and a flag per line; getLine hands out that row, framebuffer[0] is not written.
- Drawn lines: edge marking and fog over the drawn range only; `r3df_out_drawn` writes only the drawn range plus
  restores where the row held drawn pixels last time.
- 2D side: `g2d_engine.d3uni` - a uniform line with alpha 0 paints nothing.
- Polygon line bounds made only when an exact line needs them; toon table converted only when used.
- `r3df_sparse = 0` keeps stage 3's path as the test reference.

Result (bench r3d4-s2): nsmb 3D raster 446K / 5.08 -> 287K / 2.44: clears 0.75 -> 0.015, fog 0.84 -> 0.015,
copy 0.84 -> 0.024, glue 0.59 -> 0.26; 2D reads 0.85 -> 0.13; whole frame 45.3 -> 41.9. nsmb-intro 18.0 -> 16.4
(frame 127.2 -> 121.7); mkds 23.9 -> 23.8, platinum 20.2 -> 20.2 (every line drawn; mkds +34K instructions, +0.4%, for
the drawn-range bookkeeping).

Checks: r3df `sparse_frame` (1,316 + 168 scenes and 1,200 sparse frames on two renderers): 515,328 lines, 188,321
uniform, 0 differ; fast-frame hash EFBD12B1 as on master. Mutations caught: old-range fill removed (4,353 lines
differ), stencil kept dirty (6,236), dirty range not rounded to 4 (a real bug found while writing the suite: fog on a
clear pixel survived into the next line of the slot), g2d skipping uniform lines of any alpha (v2d: 310,480 pixels).

## Step 3: what is left per polygon

Kept (each pixel-identical):
- **Linear spans straight from the side values** in r3df_band_poly (NSMB's spans are all linear): nsmb band_poly
  per line 47K -> 30K instructions a game frame.
- **No libgcc division in the side runs** (reciprocal rdiv, exact).
- **Frame polygon set-up in two passes instead of four**: nsmb 0.42 -> 0.30 ms, nsmb-intro 3.0 -> 2.0, mkds 2.5 ->
  1.8, platinum 0.79 -> 0.55.
- **Per-line call inline** (Gpu3DRenderer::drawScanline in the header) and getLine without getLine1's call for a
  finished line: per-line glue 0.26 -> 0.08 ms on nsmb.

Tried and reverted (bench r3d4-s3b / s3c; code in no commit):
- **Short segments (<= 2 lines) by the per-line reference walk** instead of the side runs: nsmb 180K -> 167K
  instructions in the walk but 1.07 -> 1.91 model ms; nsmb-intro 1.37M -> 1.17M but 7.8 -> 9.8 ms. Both walkers'
  code together do not fit the I-cache (I-misses 66.9K -> 71.3K a frame).
- **Spans of <= 2 pixels through the single-pass reference kernels**: nsmb kernels 28.6K -> 32K instructions, model
  0.24 -> 0.28 ms.

## Cost table after (bench r3d4-s3; host instructions / model ms a game frame)

| category | nsmb before -> after | nsmb-intro | mkds | platinum |
|---|---|---|---|---|
| kernels | 28.6K / 0.24 -> 28.8K / 0.29 | 3.60 -> 3.50 | 11.02 -> 11.14 | 10.68 -> 10.90 |
| polygon walk and span set-up | 200K / 1.18 -> 180K / 1.12 | 7.53 -> 6.72 | 6.82 -> 7.92 | 4.69 -> 5.25 |
| frame set-up | 32.5K / 0.42 -> 32.3K / 0.30 | 3.02 -> 2.01 | 2.48 -> 1.85 | 0.79 -> 0.55 |
| clears | 71.6K / 0.75 -> 1.5K / 0.015 | 0.75 -> 0.18 | 0.75 -> 0.77 | 0.75 -> 0.77 |
| band walk | 8.4K / 0.18 -> 10.5K / 0.15 | 1.11 -> 1.29 | 0.64 -> 0.82 | 0.34 -> 0.27 |
| finish (fog / edge) | 57.9K / 0.84 -> 1.1K / 0.015 | - | - | 1.53 -> 1.58 |
| hand-over copy | 26.7K / 0.84 -> 3.1K / 0.023 | 0.85 -> 0.05 | 0.84 -> 0.07 | 0.82 -> 0.15 |
| per-line glue | 18.7K / 0.59 -> 1.5K / 0.08 | 1.38 -> 0.16 | 1.04 -> 0.11 | 1.06 -> 0.19 |
| **3D raster bucket** | **446K / 5.08 -> 259K / 2.00** | 18.27 -> 13.92 | 23.63 -> 22.70 | 20.71 -> 19.71 |
| 2D reads of the 3D line | 37.7K / 0.85 -> 5.9K / 0.13 | 1.01 -> 0.75 | 1.02 -> 1.02 | 1.15 -> 1.13 |

(Master's own bucket: nsmb 4.19, intro 18.01, mkds 23.90, platinum 20.16 with the copy in libc memcpy.) mkds and
platinum walk rows are within layout noise; whole frames 109.4 -> 108.2 and 111.6 -> 111.8.

**Target**: NSMB 4.19 -> 2.00 model ms a game frame; 1.5 **not reached**. Left: 233 polygons of ~2 lines and 3
pixels cost ~1.42 ms in walk and set-up (~2,300 instructions, ~5,500 cycles a polygon: per-segment side runs ~850
instructions, `r3df_kspan_poly` at CPI 5-6). Next: a compact small-polygon walker, or kernel constants made in
r3df_frame_setup while the data is in cache.

## Notes

- A host/ARM difference predates r3d4: the r3df suite's fast frames hash EFBD12B1 on PC and 283E3108 on ARM, on
  master 7060cbb too (synthetic frames only; game pictures match). Not traced; the suite has one constant per target.
- Pitfall: the dirty range must cover what the finish touches (fog's 4-pixel groups), not only what kernels drew.
- Pitfall: testing "row holds the uniform word outside [lo, hi)" needs frames that keep the clear colour while drawn
  ranges move (scenes_sparse keeps registers for runs of 6 frames).
- Gates: make test 55 suites 2,015,028 checks 0 failed; make test-games 9 suites 5,285 checks 0 failed (fast and
  half-line goldens unchanged); r3dcmp 12 scenes MAE 0, 100.00% identical; headless hashes of the four bench runs
  equal master's. Tables: docs/BENCH.md "r3d4".
