---
id: EXP-0022
title: 3D fast mode stage 3 - band walker, asm pass 2, half-line and scaled 3D prototypes
status: partial
area: r3d
date: 2026-11-28
branch: m5/r3d3
bar: MKDS <= 8M / 45 ms, Platinum <= 3M / 18 ms 3D raster per DS frame; half-line MKDS <= 4.5M; bit-identical to the oracle
result: 3D raster MKDS 15.12M / 85.4 ms -> 10.57M / 71.0 ms (-30% / -17%), Platinum 6.20M / 35.2 -> 4.78M / 30.3 ms; targets not reached; bit-identical
source: FINDINGS Part 19; DEVNOTES "3D rasteriser fast mode, stage 3"
---

## What was asked

Make the fast 3D mode (EXP-0021) cheaper without changing a pixel. Every kept step is bit-identical to the
oracle on the 12 scenes (`tools/r3dcmp.sh`: MAE 0, 100.00% identical) and to the fast goldens.

## How it was measured

- Baseline: master ba5e353, fast mode (`SCENES=build/scenes-fast.txt`: games.txt + ` r3d=fast`), bench `s3-base`:
  3D raster MKDS 15.12M / 85.4 ms, NSMB 1.12M / 12.8 ms, Platinum 6.20M / 35.2 ms per DS frame.
- Replay: `tools/r3dbench/r3dbench.sh fast` on three dumped 3D frames (warm frame; `reps=` for per-function
  counts): MKDS 15.81M instructions / 35.6M cycles, Platinum 13.62M / 29.3M, NSMB 1.27M / 5.2M.
- Host stats builds for pixel and polygon-line counts; bench rows in docs/BENCH.md "M5 stage 3".

## Result

Replay, one warm 3D frame (instructions / model cycles):

| | MKDS | Platinum | NSMB |
|---|---|---|---|
| full resolution, stage 2 -> 3 | 15.81M / 35.6M -> 10.94M / 28.0M | 13.62M / 29.3M -> 10.88M / 25.8M | 1.27M / 5.2M -> 1.40M / 5.4M |
| half-line 3D | 6.75M / 18.8M | 6.03M / 15.6M | 0.91M / 3.5M |
| layout-scaled (160x120) | 7.22M / 20.8M | 5.90M / 15.1M | 1.19M / 4.4M |
| polygon-lines per frame | 7,262 | 5,674 | 461 |
| pixels per frame | texflat 74.2K, texgour 12.8K, mask 7.9K, shadow 7.9K | texflat 129.6K, trans 19.3K | 1.2K |

Bench, 3D raster per DS frame (instructions / model ms):

| step | MKDS | Platinum | NSMB |
|---|---|---|---|
| s3-base | 15.12M / 85.4 | 6.20M / 35.2 | 1.12M / 12.8 |
| s3-step1 (band walker) | 13.70M / 78.4 | 5.40M / 30.9 | 1.24M / 12.5 |
| s3-step2 (pass 1 fix, asm pass 2) | 11.23M / 73.6 | 4.84M / 30.0 | 1.25M / 13.0 |
| s3-step5 (edge marking) | 11.30M / 75.8 | 4.77M / 30.3 | 1.25M / 13.4 |
| final (after step 2b) | 10.57M / 71.0 | 4.78M / 30.3 | 1.26M / 12.9 |
| half-line, final | 6.40M / 47.5 | 2.66M / 18.6 | 0.81M / 9.2 |

NSMB +12% instructions: its constant-W spans take the general path (under 1% of its frame).

Where a warm MKDS frame goes (10.94M): set-up 4.85M (~670 per polygon-line); pass 1 2.16M (~23 per pixel, was ~42);
pass 2 white 0.90M, flip/clamp + modulate + Gouraud 1.21M, shadow masks 0.20M, shadows 0.09M; texture validation
0.17M; output copy 0.14M. Platinum (10.88M): pass 1 3.20M; white 1.64M + wrapper 0.50M; translucent 1.00M (~50 per
drawn pixel, was ~65 in C); set-up ~3.0M (~530 per polygon-line); edge marking 0.44M (was 0.60M).

Pass 2 per item (MKDS / Platinum): white fused 17.4-18.9 / 16.8; part a plain 15.6-19.5 / 16.6, flip/clamp
36.7-44.7 / 37.1; part b white 7.3, modulate 24.5 / 24.9, Gouraud 35.9, translucent 70.7; shadow mask 27.5; pass 1
W 21.7-24.3, Z 21.7. Asm parts a + b vs C two-pass (R3DF_NO_P2AB): MKDS 12.12M -> 11.48M instr, 29.95M -> 29.56M
cycles; Platinum 11.24M -> 10.94M, 26.15M -> 26.13M.

## Step 1: band walker (kept)

**Bands of 32 lines** (ring of 64 = 192 KB of line blocks instead of 24 KB). Replay MKDS instructions / cycles by
band height: 4 (old walker): 15.81M / 35.6M; 8 (old walker): 15.92M / 34.0M; 8: 15.00M / 33.4M; 16: 14.57M /
32.4M; **32: 14.36M / 31.7M**; 64: 14.27M / 33.2M. A ring of 34 lines (BAND + 2, modulo) measured 14.39M / 32.5M:
power of two kept (+182 KB BSS).

Side-major walk: per polygon and band, segments with one pair of sides; X bounds and the 9-bit edge factor stepped
exactly; crossed lines fall back to the per-line reference walk. Set-up compiled at -O2: at -O3 unrolled loops cost
more I-cache misses (replay MKDS cycles 36.5M -> 34.9M at -O2). Proven equal to the per-line walk: 24.2M lines of
random batches, 0 differ; `make pc R3D=walkcheck` on the bench windows `walk_diff=0`.

Whole frame MKDS 44.45M -> 43.08M, Platinum 27.29M -> 26.54M, NSMB 13.90M -> 14.03M. Set-up stayed ~720 per
polygon-line (target 200): ~760 per segment, ~330 per line in the register-starved merge loop.

Tried and dropped:
- Walk state kept per polygon across bands in a 256-slot pool (128 KB): MKDS 15.29M instructions but 40.6M
  cycles (5 cache lines per side miss every polygon-band); without the pool 16.06M / 34.9M.
- Walker instantiated per (W-buffer, textured, Gouraud): 8 copies of 5-7 KB, +2M cycles of I-cache misses.
- Exact first factor increment per span (a division) instead of 256 / width: 14.36M -> 14.95M.

## Step 2: pass 1 without the extra step, asm pass 2 for every class (kept)

- **The factor's cost was the step after the last pixel**: for 1-pixel spans the guess (256/width = 0) walked q
  from 0 to 256 one correction at a time; MKDS replay counted 626K correction iterations per 2 frames vs 80K for
  the drawn pixels. Removed: replay MKDS 14.36M -> 12.06M, Platinum 12.03M -> 11.38M.
- **Pass 2 in two asm parts** (r3df_arm.S P2A/p2b): part a fetches texels (and writes opaque depth), part b
  colours white/modulate/Gouraud/translucent. Proven equal on 3,600 random spans on ARM. Pitfalls: MLA's Rd must
  differ from Rm on ARMv5 (assembler only warns); a new `.equ K_R` silently redefined an offset.
- **Wide-span approximation removed**: spans with max W x width >= 2^22 had W pre-shifted; now the bound is m <= 256,
  den < 2^23 (proven), spans >= 2^23 divide per pixel (MKDS 10 spans per 2 replay frames). Last differing MKDS
  pixel gone.
- **Synthetic frames traced** (`R3DF_TRACE=1`): 107 of 1,316 frames over the per-frame limits; 99 had vertices
  outside the screen (needs a viewport larger than the screen), 8 were the wide-span shift. After the fix 27 over,
  all with off-screen vertices. `R3DF_TRACE=2`: all 400 remaining non-identical on-screen frames start at a
  constant-W polygon (linear spans' 12-bit fraction steps). Making those exact needs 16 fraction bits, which breaks
  the asm's T-scaled texel address trick for textures > 4096 texels: not done.
- Whole frame MKDS 43.08M -> 40.61M (model 425.9 -> 430.6 ms: I-misses 315K -> 346K outside the raster, layout),
  Platinum 26.54M -> 25.98M.

Tried for the factor guess (correction iterations per 2 frames, MKDS / Platinum): last increment 80K / 113K (kept),
second-order 150K / 223K, mean of last two 75K / 94K, EMA 1/4 71K / 81K. The EMA needs two registers pass 1 does not
have: not done.

## Step 2b: translucent spans in one call, asm shadow masks (kept)

- One kernel call over a whole translucent span (hidden-edge pixels draw the same when alpha < 31 with blending, or
  for shadow masks): MKDS replay 11.64M -> 11.09M, 30.76M -> 28.55M cycles.
- Shadow mask in asm (MASKW) and the shadow class in two passes: MKDS 11.09M -> 10.94M, 28.55M -> 27.95M cycles.
- Tried, under 1%, not kept: side runs' 32-bit divisions via the reciprocal routine instead of libgcc (Platinum
  replay -0.5%, MKDS -0.8%).

## Step 3: overdraw (measured, not implemented)

Pass 2 is the only per-pixel work an occluder saves. Opaque writes per 3D frame: Platinum 83.5K on the 49K screen
(55K no-alpha-0 textures, 28.5K alpha-tested) + 19.3K translucent; MKDS 78.1K. Pass-2 pixels vs screen: Platinum
2.1x (target 1.3x), MKDS 1.6x. Front-to-back reordering is not invisible (depth ties, alpha-0 texels change the
winner). Deferred shading estimate: saves <= 0.58M (Platinum), costs scan ~0.15M + span records ~0.1M + resolve
~0.15M: net ~0.2M (2% of a Platinum replay frame). Not built.

## Step 4: the perspective factor (measured)

Found the after-the-last-pixel step (2.3M of MKDS's 15.8M replay). Exact factor is now ~11 instructions + ~0.45
correction iterations per pixel. Only the EMA guess cuts corrections (-11% MKDS, -28% Platinum) and it lacks
registers; a constant guess with stepped products also needs two more. Nothing changed.

## Step 5: edge marking (kept, small)

Edge colours as RGBA6 once per frame, missing rows read from a clear-plane row: Platinum finish 597K -> 441K per
3D frame. Under 1% of the frame overall.

Tried and dropped:
- Scanning 8 attribute words per test in C: 561K (GCC's code).
- Asm scan returning a mask of edge pixels: 360K + 142K (the per-edge-pixel neighbour tests dominate, ~45
  instructions for ~7.8K edge pixels).
- Clearing line blocks with 8-word STMs (asm): -0.19M instructions, +0.4M model cycles (store-miss bursts stall the
  write buffer).

## Step 6: fewer pixels (Nspire extras, default off; later removed, see EXP-0024)

- **Half-line 3D** (`r3dhalf=1`): draw even lines, copy to the odd line. Bench s3-half: MKDS 6.76M / 50.3 ms,
  Platinum 2.66M / 18.7, NSMB 0.80M / 9.5 (full fast: 11.30M / 75.8, 4.77M / 30.3, 1.25M / 13.4). Whole frame MKDS
  36.17M, Platinum 23.82M, NSMB 13.58M. Vs oracle (MAE / within +-2): MKDS 0.90 / 87.2%, Platinum 0.70 / 88.5%,
  NSMB 2.23 / 65.1%, nsmb-map 0.84 / 82.4%, plat-door 0.76 / 86.6%, jamclown 0.31 / 97.8%, delve 0.17 / 97.1%, nmap
  0.15 / 99.0%, minecraftds 0.25 / 95.4%, traffic_escape 0.89 / 92.0%. Visible: stair-steps on MKDS, Platinum
  billboards lose every other row, edge-mark outlines dashed.
- **Layout-scaled 3D prototype** (`r3dscale=1`): rasterise at 160x120 from vertices scaled 5/8 (147 KB copy), then
  stretch. Bench s3-scale: MKDS 7.04M / 52.8 ms, Platinum 2.70M / 19.4, NSMB 1.19M / 12.7 (stretch ~0.15M). r3dcmp:
  MKDS 1.42 / 80.1%, Platinum 0.97 / 83.4%, NSMB 3.06 / 52.1%.

## FE_API 3 in the frontend (kept)

Every open passes NDS_OPT_R3D_FAST (resets and reopens too); the log says "3d: FAST" ("FAST (NO ARENA: EXACT)"
if the 640 KB arena could not be had). The memory check counts the arena (heapneed.c via r3df_arena_bytes());
CORE_EXTRA lowered to 450,000; figure 21,019,316 for a 4 MB cache, 0.77-1.16 MB over measured high-water.
heap_probe asserts the fast mode and arena are in use. fe_games compares against fast goldens
(ref_frames_fast.txt). NSMB and MKDS looked at through the PC frontend: correct, 59.8 fps 100% in NSMB's HUD.

## Heap

+184 KB BSS (64-line ring 192 KB + stencil 16 KB, was 24 KB + 2 KB; edge-mark rows 2 KB); the scaled prototype
allocates 147 KB only when on.

## Left at the end

Set-up 4.85M (~670 per polygon-line) on MKDS, pass 1 2.16M, pass 2 2.0M, binning/clears/copies 0.9M (clear and
staging copy ~1.1M cycles of store misses). Next by gain: merge loop and span set-up in asm (MKDS ~1.8M, Platinum
~1.2M); colour straight to output lines (-0.14M instr, ~-1M cycles); deferred shading (~0.2M); exact linear spans
with 16 fraction bits; copy-free half-line odd lines; a per-polygon bounding box from geometry for binning.
