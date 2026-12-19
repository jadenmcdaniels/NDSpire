---
id: EXP-0042
title: 2D on the scenes players see: paint path for the cutscene, window runs, covering 3D lines
status: partial
area: g2d
date: 2026-11-30
branch: m5/v2d2
result: cutscene 2D 16.53 -> 6.37 model ms a game frame (2.6x), intro2 14.64 -> 4.80, mkds 4.83 -> 4.18, nsmb 4.92 -> 4.59, platinum 4.81 -> 4.22; paint-order byte array and -Os on BG/OBJ set-up reverted
source: FINDINGS Part 34; DEVNOTES "2D on the scenes ... sees" (v2d2, branch m5/v2d2)
---

## What was asked

Which 2D path draws the lines of the scenes players actually see in the calculator's configuration, why, and make
them cheaper. Target for the opening cutscene: 2D at 7 model ms or less.

## How it was measured

- Paths: `tools/v2d_paths.sh build/bench/v2d2-calc.txt` (PC check build with `G2D_STATS=1`) over each scene's timed
  frames in the calculator's configuration (`r3d=fast shown=top render=3 slices=1 jit=1 geomskip=1 spusilent=1`: 100
  drawn frames x 192 = 19,200 lines, 64 a game frame) and `build/bench/v2d2-both.txt` (`r3d=fast slices=1 jit=1`, both
  screens every frame: 115,200 lines). Every line: 0 differing pixels against NooDS, 0 fallback lines.
- Costs: `FUNCS=60 SCENES=build/bench/v2d2-calc.txt ENGINE=core JOBS=1 ANNOTATE=g2d_draw_line tools/speed/bench.sh
  LABEL`, qemu-arm -cpu arm926 + the ARM926 plugin (fill=118, write=6, word=6, writeback=60); 299 timed frames.

## Paths before (lines of 19,200; engine A shown)

| scene | path | lines | DISPCNT | BLDCNT | BLDALPHA / BLDY |
|---|---|---|---|---|---|
| nsmb-intro | layered | 19,200 (792 with sprites) | C0013F0D (mode 5, BG0 = 3D, WIN0, ext palettes) | 3E41 | 1010 / 1 |
| nsmb-intro2 | layered | 19,200 | C0011F0D | 3E41 | 1010 / 1 |
| mkds | paint / paint + window merge | 15,400 / 3,800 | 0001F108 (WIN0/1 + OBJ window) | 0000 | - |
| nsmb | paint (3D-over) | 19,200 | C0011F0D | 3F40 | 050B / 16 |
| platinum | paint | 19,200 | 00011F08 | 0000 | - |

**Why the cutscene was layered**: g2d sent every line with BLDCNT alpha, a first target and a second target to the
layered compose. The cutscene's only first target is BG0 = the 3D layer, and a 3D pixel never takes BLDALPHA (NooDS
applies the special 3D blend or nothing). So no pixel is alpha-blended, and the case equals the paint path's 3D-over.

**What its 92 instructions a pixel were** (16,384 px a game frame): the layered compose loop 1,347K = 82 a pixel (51
fixed per pixel, ~31 walking layer lines until two opaque pixels); only 1,071 pixels a game frame (6.5%) did blend
arithmetic. The rest of g2d_draw_line 162K (2,500 a line). The compose reads four 1 KB layer lines + objbuf and writes
the row: 6 KB a line through the 8 KB D-cache; layer-line loads 13-18 model cycles each.

| scene (path) | 2D insns / game frame | per line | model ms | model cycles per line |
|---|---|---|---|---|
| nsmb-intro (layered) | 1,825,683 | 28,526 | 16.53 | 102,280 |
| nsmb-intro2 (layered) | 1,751,478 | 27,367 | 14.64 | 90,585 |
| mkds (paint, 20% window merge) | 368,250 | 5,754 | 4.83 | 29,886 |
| nsmb (paint, 3D-over) | 331,212 | 5,175 | 4.92 | 30,443 |
| platinum (paint) | 220,570 | 3,446 | 4.81 | 29,762 |

A paint line costs ~30K model cycles for 3.5-5.8K instructions (CPI 5-9): mostly cache misses; g2d's code is cold
again at each line since the CPUs run between lines.

## Changes (src/video/g2d.c, g2d_obj.c, g2d_bg.c, g2d_arm.S)

- **3D layer as the only first target in alpha mode -> paint with 3D-over** (`need2` ignores the 3D layer as a first
  target).
- **3D-over with windows** (the special blend ignores the window blend enable).
- **Windows as runs** (`g2d_segs`): WIN0/WIN1-only masks as at most 12 runs; partly shown layers painted straight in
  with the hidden runs saved and restored. The byte mask only for object-window lines and the layered path.
- **Object window straight into the mask** when the row holds no stale BIT(24) and is rewritten whole: mkds no longer
  reads 256 words of a cold row per line (98K insns, ~350K model cycles a frame).
- **A 3D line that covers every pixel** (`g2d_3d_full_arm`): nothing under it is drawn. Platinum 19,200 of 19,200
  lines: saves 50K insns of g2d_run4f_arm + 16K of g2d_bg_text; the test takes the 3D line's D-misses (copy kernel
  CPI 6.9 -> 2.2).
- **Paint order as a mask** (`__builtin_ctz` walk) instead of the nested loop.
- **g2d_draw_line compiled -Os** (8.6 KB -> 3.6 KB): at -O2 the paint path touched 94 distinct 32-byte lines of it per
  line (80 on master).
- **g2dSync without memcpy** (three memcpy calls a line were 5.6K insns a frame).

## Steps (2D insns a game frame / 2D model ms; whole frame model ms)

| step | nsmb-intro | nsmb-intro2 | mkds | nsmb | platinum |
|---|---|---|---|---|---|
| master 5d251a8 | 1,825,683 / 16.53; 137.4 | 1,751,478 / 14.64; 87.0 | 368,250 / 4.83; 110.5 | 331,212 / 4.92; 46.0 | 220,570 / 4.81; 113.4 |
| 3D-only first target -> paint, 3D-over with windows (s2a) | 387,262 / 7.06; 126.4 | 317,138 / 5.39; 76.7 | - | - | - |
| + window runs, object window into the mask, word fill8 (s2b) | 350,684 / 6.65; 127.9 | 321,571 / 5.11; 77.6 | 271,582 / 4.10; 109.8 | 336,084 / 5.00; 46.2 | 225,257 / 4.97; 113.5 |
| + covering 3D line, paint order **byte array** (s2c) | 355,063 / 7.03; 127.8 | 326,109 / 5.41; 77.5 | 288,735 / 4.19; 110.3 | 340,647 / 5.23; 46.4 | 171,959 / 4.57; 113.3 |
| paint order as a mask, coverage only over a BG, fbflag24 handed back (s2d) | 346,257 / 6.95; 127.6 | 317,165 / 5.35; 77.5 | 269,024 / 4.37; 110.4 | 331,679 / 5.16; 46.5 | 167,978 / 4.54; 114.0 |
| + edge pretest, layered out of line, g2dSync without memcpy (s2e) | 345,686 / 7.00; 129.1 | 316,183 / 5.37; 78.1 | 269,113 / 4.26; 110.2 | 330,716 / 5.28; 47.0 | 168,492 / 4.49; 113.6 |
| **+ g2d_draw_line at -Os (s2os: kept)** | **356,177 / 6.37; 127.2** | **325,980 / 4.80; 76.3** | **282,381 / 4.18; 109.4** | **340,497 / 4.59; 45.4** | **177,033 / 4.22; 111.5** |
| + -Os also on g2d_bg_text, g2d_bg_ext, g2d_obj_scan (s2os2) | 363,112 / 6.54; 126.5 | 332,976 / 5.10; 76.4 | 284,788 / 4.21; 110.3 | 348,122 / 4.97; 45.9 | 179,666 / 4.41; 113.0 |

## Tried and reverted

| try | measured | why |
|---|---|---|
| paint order as a byte array built per priority (s2c) | 120 more per-line insns than the loop (GCC unrolled the build); nsmb 2D +0.23 ms | replaced by the mask (s2d) |
| -Os on g2d_bg_text, g2d_bg_ext, g2d_obj_scan (s2os2) | worse on 4 of 5 scenes: nsmb 4.59 -> 4.97, platinum 4.22 -> 4.41, intro 6.37 -> 6.54 | reverted |

Layout noise: builds with nearly the same 2D instructions differ by up to ~0.35 model ms (nsmb 330.7K / 5.28 ms vs
331.7K / 5.16 vs master 331.2K / 4.92; whole-frame I-misses 68.4K / 70.4K / 71.6K): compare 2D model ms only beyond
~0.4 ms. The -Os step costs +9.8K insns a frame on nsmb and gives back 0.69 ms.

## Paths after

| scene | paint | paint + window runs / merge | layered | covering 3D lines |
|---|---|---|---|---|
| nsmb-intro | 16,000 | 3,200 (WIN0 runs) | 0 | 0 |
| nsmb-intro2 | 19,200 | 0 | 0 | 0 |
| mkds | 15,400 | 3,800 (object window: byte mask) | 0 | not tested |
| nsmb | 19,200 | 0 | 0 | 0 |
| platinum | 19,200 | 0 | 0 | 19,200 |

## Before and after (2D insns / ms; whole frame insns / ms; misses I / D / store a frame)

Calculator's configuration:

| scene | 2D | whole frame | misses |
|---|---|---|---|
| nsmb-intro | 1,825,683 / 16.53 -> 356,177 / 6.37 | 11,785,166 / 137.4 -> 10,310,160 / 127.2 | 188.6K / 109.4K / 312.2K -> 187.9K / 96.8K / 268.9K |
| nsmb-intro2 | 1,751,478 / 14.64 -> 325,980 / 4.80 | 7,616,702 / 87.0 -> 6,185,588 / 76.3 | 115.3K / 70.0K / 237.0K -> 111.0K / 57.7K / 206.1K |
| mkds | 368,250 / 4.83 -> 282,381 / 4.18 | 9,482,822 / 110.5 -> 9,392,566 / 109.4 | 147.1K / 93.0K / 262.1K -> 148.5K / 89.1K / 293.8K |
| nsmb | 331,212 / 4.92 -> 340,497 / 4.59 | 3,231,609 / 46.0 -> 3,236,463 / 45.4 | 68.4K / 38.6K / 157.4K -> 66.3K / 38.6K / 157.2K |
| platinum | 220,570 / 4.81 -> 177,033 / 4.22 | 8,742,500 / 113.4 -> 8,694,532 / 111.5 | 181.3K / 76.9K / 261.6K -> 180.1K / 73.9K / 242.9K |

Both screens every frame:

| scene | 2D | whole frame |
|---|---|---|
| nsmb-intro | 6,902,624 / 66.44 -> 2,524,306 / 33.02 | 25,674,123 / 287.1 -> 21,265,903 / 251.5 |
| nsmb-intro2 | 6,676,797 / 60.90 -> 2,428,241 / 27.66 | 17,129,374 / 192.7 -> 12,850,787 / 156.4 |
| mkds | 2,859,125 / 30.65 -> 2,615,015 / 27.57 | 22,209,429 / 225.5 -> 21,939,015 / 221.5 |
| nsmb | 1,999,475 / 27.09 -> 2,046,053 / 25.58 | 6,978,098 / 99.8 -> 6,998,373 / 98.2 |
| platinum | 1,027,936 / 18.10 -> 906,593 / 16.46 | 12,287,448 / 160.3 -> 12,139,801 / 157.5 |

mkds's store misses rose (262K -> 294K) because the row is no longer read first (write-back, no write-allocate); the
2D bucket still fell 0.65 ms.

## Costs outside composing (per game frame, calculator's configuration)

| work | nsmb | platinum | nsmb-intro |
|---|---|---|---|
| glue: g2dSync's ~60 register copies + call (Gpu2D::drawScanline) | 6,999 insns, CPI 13.2: 0.23 ms | 7,001, CPI 26.0: 0.46 ms | 6,999, CPI 21.1: 0.37 ms |
| sprite line build (g2d_obj_scan) | 8,680, CPI 5.0: 0.11 ms | 4,045, CPI 17.0: 0.17 ms | 5,155, CPI 10.3: 0.13 ms |
| VBlank copy of the shown screen, 18 bits masked (gpu.cpp copyMasked) | 25,143, CPI 15.4: 0.98 ms | 0.98 ms | 0.98 ms |
| frontend 18-bit -> RGB565 conversion (10.5 insns a pixel) | 3.3 ms a drawn frame on the calculator = 1.1 ms a game frame | same | same |

Not done: a dirty flag for g2dSync (~0.08 ms a game frame for a flag in every writer); RGB565 handed out by g2d
(estimated ~2 ms a drawn frame saved; needs gpu.cpp's screen mapping, out of this change's scope).

## Gates

`make test` 55 suites 2,014,898 checks, `make test-games` 9 suites 5,285 checks, 0 failed; V2D=check 17 scenes
0 differing pixels, 0 fallback lines; ARM kernels on the five scenes 0 / 0; v2d suite 49 named cases (+3), checked
to fail with each new rule broken.

## Pitfalls

- `goto layered` from the paint path: the byte window mask must exist before the row is painted when the object
  window reads BIT(24).
- A `break` instead of `continue` in the coverage skip painted nothing on a covered line (209,266 differing pixels
  caught by the v2d case).
- Host-only stats must be under `#if !defined(__arm__)`.
- `Gpu2D::noteDrawn` became inline: its name had to leave src/core/sram/hot_sections.ld.

## Left

A paint line still costs 26-40K model cycles for 2.8-5.6K instructions: cold code and once-per-line data. Next: the
frontend's RGB565 conversion and VBlank copy (~2 ms a game frame); g2d's per-line code in the on-chip SRAM; the layered
compose is still C at ~82 insns a pixel; object-window lines still take the byte mask. Drawing lines late in batches:
EXP-0043.
