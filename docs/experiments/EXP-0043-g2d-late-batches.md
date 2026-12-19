---
id: EXP-0043
title: 2D lines drawn late, in batches
status: partial
area: g2d
date: 2026-11-30
branch: m5/v2d3
bar: pixel-, state- and golden-identical; 2D targets NSMB 2.5 ms, cutscene 3.5 ms, NSMB both screens 13 ms
result: exact; after merging r3d4, 2D model ms nsmb 3.94 -> 2.25, nsmb-intro 6.05 -> 2.99, platinum 4.27 -> 1.66, whole frame -2.4 to -6.1 ms; composing in a cached buffer then copying reverted
source: FINDINGS Part 37; DEVNOTES "2D lines drawn late, in batches"
---

## What was asked

A paint line cost 26-40K model cycles for 2.8-5.6K instructions because g2d's code and data are evicted by the CPUs
between two lines (EXP-0042). A line's pixels depend only on video state, so draw lines later, in one batch, before
anything they read changes and at the frame's end.

## First measurement: warm against cold

`FUNCS=80 SCENES=build/bench/v2d2-calc.txt ENGINE=core JOBS=1 tools/speed/bench.sh`, calculator's configuration
(`r3d=fast shown=top render=3 slices=1 jit=1 geomskip=1 spusilent=1`), qemu-arm -cpu arm926 + the ARM926 plugin
(fill=118, write=6, word=6, writeback=60). Three builds of master 3293c47: as is (base); a measurement hack drawing
the frame's 192 lines back to back at VCOUNT 191 (not exact, not committed); the same drawing them twice (second pass
fully warm). 2D bucket model ms / insns a game frame; whole frame model ms:

| scene | interleaved | back to back | ratio | fully warm | ratio | whole frame base -> hack |
|---|---|---|---|---|---|---|
| nsmb | 4.68 / 340,497 | 3.20 / 340,508 | 1.46x | 2.64 / 313,327 | 1.77x | 45.7 -> 42.3 (-3.4) |
| nsmb-intro2 | 4.83 / 325,980 | 3.03 / 326,451 | 1.59x | 2.58 / 304,252 | 1.87x | 75.8 -> 71.5 (-4.3) |
| mkds | 4.18 / 282,381 | 2.12 / 250,218 | 1.97x | 2.08 / 246,703 | 2.01x | 109.5 -> 105.6 (-3.9) |
| platinum | 4.16 / 177,033 | 1.53 / 177,033 | 2.72x | - | - | 112.6 -> 105.9 (-6.7) |
| nsmb-intro | 6.44 / 356,177 | 5.34 / 429,656 (inexact) | 1.21x | - | - | 126.8 -> 122.8 (-4.0) |

The whole frame falls 2-3 times further than the 2D bucket: the CPUs' own code and data are no longer evicted by g2d
at every line.

## The deferral (src/noods/core/gpu/gpu_2d_g2d.cpp `lineDue`, `flushDue`, `flushOwn`, `g2dFlushAll`)

A drawn line's moment counts it due and latches its window Y flags; `Memory::g2dDue` is set while any line is due.
Flush points (each a load and a not-taken branch when nothing is due):
- a 2D register of the engine whose value changes (same-value writes do not flush); BGX/BGY always (the write reloads
  the internal counter); `reloadRegisters`;
- palette, VRAM, OAM through `Memory::write`; ARM9 stores to VRAM from the slice interpreter or JIT (VRAM TLB entries
  write-slow while lines are due);
- VRAMCNT and map updates; state load/save; POWCNT1, DISPCAPCNT; the frame's end (VBlank, line 192); a skipped line; a
  display capture line (drawn at its moment after the due lines); a gap.
- WINV needs none: the window flags are latched per line.

The 3D line for a due line is the same any time between its moment and VCOUNT 215.

**Proof**: `make pc V2D=defer` draws every due line also at its moment into copies and compares row, raw line,
fbFlag24 and internal registers; over 17 scenes from boot and the five timed windows: 0 differences. V2D=check 17 scenes
0; goldens unchanged; state files byte-identical with master; JIT identical on 11 scenes; v2d `defer_frame` test (16
write kinds, each checked to fail without its flush).

## Flushes per drawn frame

| scene | calculator's configuration | both screens every frame |
|---|---|---|
| nsmb-intro | 1 frame end + 2.0 register (BG scroll mid-frame): 64 lines a batch | 1 + 2.0, 128 lines a batch |
| nsmb-intro2 | 1 + 2.0 | 1 + 2.0 |
| mkds | 1: 192 lines | 1: 384 lines |
| nsmb | 1 + 3.47: 43 lines a batch | 1 + 3.49 |
| platinum | 1: 192 lines | 1: 384 lines |

No VRAM/palette/OAM write lands in active display in the timed frames. From boot over 17 scenes' key scripts the most
flushes a frame: speedtrap 65 (raster effects), delve 16, nsmb 1.9 + 1.3 VRAM. **The value compare matters**: NSMB's
H-blank DMA rewrites BG1HOFS every line; without the compare register flushes were nsmb 192 -> 3.47, nsmb-intro 192 ->
2.0 per drawn frame (one line a batch); from boot over NSMB's script 521,876 -> 6,828.

## Steps (2D model ms / whole frame model ms a game frame)

| step | nsmb-intro | nsmb-intro2 | mkds | nsmb | platinum |
|---|---|---|---|---|---|
| master 3293c47 | 6.44 / 126.8 | 4.83 / 75.8 | 4.18 / 109.5 | 4.68 / 45.7 | 4.16 / 112.6 |
| step 1: lines drawn late (s1) | 3.78 / 120.3 | 3.24 / 73.5 | 2.36 / 108.2 | 3.41 / 43.0 | 1.65 / 108.2 |
| + composed in the cached line buffer, copied to the row (s2, **reverted**) | 3.82 / 118.2 | 3.52 / 72.6 | 2.51 / 106.9 | 3.73 / 43.2 | 2.01 / 107.5 |
| **step 2: the batch syncs the registers once (s3, kept)** | **3.68 / 117.3** | **3.16 / 71.7** | **2.30 / 106.4** | **3.34 / 42.6** | **1.64 / 106.6** |

- **Step 2** (kept): a batch calls g2dSync once; per line only the latched window flags and BIT(24) state; affine
  registers advanced by g2d and written back at the batch's end.
- **Reverted: composing in a cached line buffer and copying to the row** (s2). The row is cold (write-back, no
  write-allocate) and back-to-front painting stores pixels several times, so a copy looked cheaper; but the 256-word
  copy's stores come in one burst and stall on the 4-entry write buffer (g2d_copy_arm 8.4K insns a frame at CPI 20.7 on
  nsmb, 174K model cycles). 2D model ms: nsmb 3.41 -> 3.73, intro2 3.24 -> 3.52, mkds 2.36 -> 2.51, platinum 1.65 ->
  2.01.

Where a warm batch's cycles go (nsmb, step 1, model cycles a game frame): g2d_run8f_arm 517K (tile-row loads 180K:
one D-miss per tile line per 4 lines, the minimum in line order; ~6 a texel for stores to the cold row);
g2d_bg_3d_over_arm 305K (~243K the 3D line's D-misses, mostly transparent lines); g2d_draw_line 145K for 50K insns;
g2d_fill_arm 89K.

Both screens every frame, master -> step 2 (2D / whole frame model ms): nsmb-intro 33.39 / 250.5 -> 16.28 / 221.5;
nsmb-intro2 28.47 / 157.1 -> 14.75 / 133.7; mkds 27.60 / 222.7 -> 14.59 / 200.2; nsmb 26.00 / 98.8 -> 14.67 / 78.8;
platinum 16.06 / 158.9 -> 6.91 / 138.7 (I-misses a frame nsmb 121.8K -> 80.3K).

## After merging master e7e4a7b (r3d4's uniform 3D lines)

A due line's 3D row read at the flush is the same words as at its moment (flush by VCOUNT 192, next 3D at 215, a
re-render at V starts at band (V + 47) / 32 * 32 > V). r3df's `sparse_frame` re-read check: 2,684 frames (240 with a
re-render), 515,328 lines, 0 differ; 12,008 lines uniform at their moment and materialised later. Defer check with
r3d=fast, r3dhalf=1 and the calculator's configuration: 0 differences.

| scene | calculator's configuration master -> v2d3 | both screens master -> v2d3 |
|---|---|---|
| nsmb-intro | 6.05 / 118.1 -> 2.99 / 114.0 | 32.59 / 232.2 -> 14.47 / 205.1 |
| nsmb-intro2 | 4.25 / 71.0 -> 2.23 / 68.4 | 26.64 / 144.2 -> 12.20 / 123.8 |
| mkds | 4.28 / 108.8 -> 2.28 / 106.9 | 29.52 / 218.5 -> 13.97 / 199.9 |
| nsmb | 3.94 / 41.2 -> 2.25 / 38.8 | 24.28 / 86.8 -> 11.27 / 66.9 |
| platinum | 4.27 / 110.1 -> 1.66 / 104.0 | 16.79 / 156.5 -> 7.06 / 136.4 |

Targets met: NSMB 2D 2.25 (target 2.5), the cutscene 2.99 (3.5), both screens NSMB 11.27 (13); no scene slower.

## Gates

`make test` 55 suites 2,108,046 checks, `make test-games` 9 suites 5,285 checks, 0 failed (a first run during two
benches had 3 failures a rerun did not repeat); V2D=defer and V2D=check 0; JIT identity 11 scenes; state files
byte-identical with master.

## Pitfalls

- A same-value register write must not flush (NSMB's H-blank DMA), but BGX/BGY always must.
- The `defer_frame` test must start both runs from the same window flags and rows (updateWindows keeps flags across
  frames; display mode 3 and stale BIT(24) rows carry over).
- gpu.cpp must not call noteDrawn at the moment for a late line (the line would read its own flag).

## Left

Tile-row fetches (one D-miss per tile line per 4 lines); stores to the cold row; the window byte mask on object-window
lines (mkds); the layered compose in C; a drawn line still needs its event for the window Y flags (recomputable at the
flush if WINV writes became flush points); raster effects like speedtrap's degrade to small batches by design.
