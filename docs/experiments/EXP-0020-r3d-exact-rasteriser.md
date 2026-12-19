---
id: EXP-0020
title: 3D rasteriser r3d, exact port of NooDS's raster with specialised span kernels
status: partial
area: r3d
date: 2026-11-28
branch: m5/r3d
bar: bit-exact with NooDS's drawPolygon; fewer host instructions per DS frame
result: 3D raster MKDS 44.79M -> 27.39M (-38.9%), Platinum 23.32M -> 13.03M (-44.1%), NSMB 2.17M -> 1.78M; whole frame MKDS -20.0%, Platinum -19.5%
source: FINDINGS Part 16; DEVNOTES "3D rasteriser (r3d)"
---

## What was asked

Replace NooDS's per-pixel 3D raster (Gpu3DRenderer::drawPolygon) with C code that produces the same pixels
for far fewer instructions. NooDS's raster stays in the build as the reference (`noodsRaster`; `R3D_CHECK`
builds draw both and compare each line).

## How it was measured

- Bench: `ENGINE=core JOBS=3 FUNCS=40 tools/speed/bench.sh LABEL mkds nsmb platinum` (299 timed frames, host
  instructions per DS frame, ARM926 cache model, same plugin timings). Baseline `r3d-base` = master c64af8a,
  CPU=block.
- Pixel counts: `make pc R3D=stats` over the same windows (`R3D_STATS_FROM=MEASURE`).
- Per-instruction detail: `tools/r3dbench` replays of dumped 3D frames.

## Result

| per DS frame | mkds | nsmb | platinum |
|---|---|---|---|
| total, NooDS raster (r3d-base) | 92,092,662 | 38,161,492 | 54,431,002 |
| total, r3d (r3d-pad) | 73,628,644 (-20.0%) | 37,731,183 (-1.1%) | 43,818,530 (-19.5%) |
| 3D raster instructions | 44.79M -> 27.39M (-38.9%) | 2.17M -> 1.78M (-18.1%) | 23.32M -> 13.03M (-44.1%) |
| 3D raster model ms | 224.67 -> 212.62 | 19.37 -> 22.24 | 113.59 -> 83.34 |
| total model ms | 670.9 -> 658.3 | 291.7 -> 297.1 | 502.5 -> 471.4 |
| span pixels per frame (fast + generic) | 95.5k + 15.7k | 1.0k | 61.8k (3D every 2nd frame) |
| polygon-line setups per frame | ~6.9k | ~0.5k | ~2.75k |

Per class (kernel instructions per span pixel, setup excluded):

| class | game | pixels | kernel | insns/px |
|---|---|---|---|---|
| 4x4, W, perspective, flat, AA, opaque, modulate | MKDS | 75.9k | r3d_span_015011_0 13.07M | 172 |
| 4x4, same, Gouraud | MKDS | 11.6k | r3d_span_015111_0 3.04M | 262 |
| 16-colour, W, perspective, flat / Gouraud | MKDS | 2.8k / 2.7k | 0.50M / 0.66M | 179 / 246 |
| A3I5 translucent, W, perspective | MKDS | 2.4k | 0.29M + put_trans 0.24M | 221 |
| shadow masks + shadows | MKDS | 15.7k | r3d_mask_011 0.40M | ~40 (mask) |
| 16-colour, Z, perspective, flat, opaque | Platinum | 49.0k | r3d_span_003011_0 7.00M | 143 |
| 4-colour, Z, perspective, flat, opaque | Platinum | 5.3k | 0.80M | 152 |
| A3I5 / 4-colour translucent, Z | Platinum | 3.7k / 3.3k | 0.55M / 0.26M (+put_trans 0.35M) | 150 / 80 |
| setup per polygon-line | MKDS / Platinum | | 7.56M / 2.98M | ~1,100 / ~1,080 per line |
| finish pass (edge mark, fog, AA) | MKDS / NSMB / Plat | 49,152 | 0.57M / 0.67M / 0.58M | 11.6 / 13.7 / 11.7 per screen px |
| NooDS drawPolygon + readTexture + interpolateColor | MKDS | 111k | 43.4M | ~390 incl. setup |

r3d costs 247 instructions per MKDS pixel including setup against NooDS's ~400. A 4x4 pixel: pass 1 (factor via
udivVar ~12, depth, test, store) ~37; pass 2 ~19; texel fetch ~45 on 68% of pixels; blend ~33 on 33%; writes ~20;
AA edge push ~55 on edge pixels. NSMB's raster model time is 2.9 ms above NooDS's (the finish pass reads both
layers' attributes every line; NSMB has fog and AA on with no fogged pixel).

## Design (kept)

- `src/video/r3d/`: r3d_raster.c (edge walk exactly as NooDS), r3d_kernels.h (span kernels + dispatch),
  r3d_finish.c (edge mark, fog, AA), r3d_tables.c (udivVar reciprocal table). Hooked in
  Gpu3DRenderer::drawScanline1; draws into the renderer's own arrays, so save states, catch-up and skip rules
  are untouched.
- Kernel classes: perspective (four passes: factor+depth+test; S/T or colour; texel only when S/T change, blend
  only when the texel changes; writes), linear (NooDS's "factor -1" fallback as quotient+remainder DDA),
  13 compile-time specialised instances for the bench games' classes, 8 any-format kernels at -O2, shadow
  mask/shadow kernels, and a generic kernel for wireframe, depth-equal and any span whose guards fail (32-bit
  wrap, colour > 9 bits, factor > 256, S/T > 16 bits).
- Setup skips what no kernel reads; one texture data pointer per span; 4x4 block palette decoded once per block;
  RGB555 -> RGB666 via tables. Finish pass memoises fog density and skips 4 pixels at a time.
- All of NooDS's edge-walk, W-shift, depth-equal, texture and translucency quirks reproduced exactly. Known
  NooDS-vs-hardware differences (no alpha test, 4x4 blend on 6-bit values, 4x4 in slot 1, fog density
  indexing, stale AA back layer) were matched deliberately and flagged for a later golden change (melonDS's
  GPU3D_Soft.cpp is the hardware reference).

## Steps (3D raster host instructions per DS frame)

| step | mkds | platinum | nsmb | note |
|---|---|---|---|---|
| NooDS (r3d-base) | 44.76M | 23.30M | 2.18M | |
| exact port + fast kernels, runtime texture switch (r3d-v1) | 32.4M | 16.2M | 2.13M | |
| per-format fetch, 16 any-kernels (r3d-v2) | 30.01M | 14.48M | 2.23M | |
| setup skips, pal table, texel blend cache (r3d-v3) | 30.34M | 14.21M | 2.28M | no gain: register spills, not arithmetic |
| two-pass then four-pass perspective (replay 31.07 -> 28.85M) | | | | spills gone from the pixel loop |
| back layer out of line, 4x4 block cache, AA reciprocals (r3d-final) | 27.80M | 13.17M | 2.27M | |
| finish pass 4-pixel skips (r3d-final2) | 27.66M | 13.08M | 1.78M | |
| perspective pass arrays static, not on the stack (r3d-static) | 27.38M | 13.02M | 1.78M | model mkds 229.9 -> 225.2 ms |
| pixel arrays padded off the 4 KB way (r3d-pad) | **27.39M** | **13.03M** | **1.78M** | model 225.2 -> 212.6 (mkds), 85.2 -> 83.3 (plat) |

**Data cache fix (kept).** framebuffer/depthBuffer/attribBuffer [2][256*192] put a pixel's six words 196,608
bytes apart = 48 x the D-cache's 4 KB way, so all six landed in one 4-way set. Each layer now has R3D_PAD
(168 words = 672 bytes) after it (gpu_3d_renderer.h): MKDS raster model 225.17 -> 212.62 ms, Platinum
85.20 -> 83.34, instructions unchanged. Static pass arrays: 27.66M -> 27.39M and 229.94 -> 225.17 ms.

## Tried and not kept

- **Perspective passes over 64-pixel chunks** (stack arrays 768 B instead of 4 KB): +0.79M instructions on MKDS
  (74.77M vs 73.98M) but model 660.6 ms vs 679.3 ms (draw_polygon CPI 4.32 -> 3.94). Reverted because
  instructions were the metric then; worth redoing in asm kernels where the arrays can be smaller.
- **`#pragma GCC optimize("no-ivopts")`**: replay 31.07 -> 29.79M before the pass split (GCC kept six spilled
  pointer induction variables); superseded by the four-pass split.
- **64 any-format kernels at -O3**: .tns 760 KB; 8 at -O2 plus 13 specialised gave 683 KB (master 602 KB).
- **r3d-v3** (setup skips, palette table, texel blend cache): no gain (30.01M -> 30.34M on MKDS) because the
  cost was register spills; the pieces stayed but the gain came from the pass split.

## What was left

- Setup ~1,100 instructions per polygon-line (edge walk ~350 recomputed every line, edge values ~450,
  dispatch + texture descriptor ~250): a per-polygon edge walker across lines would remove most of it.
- Next by gain: asm for the four perspective passes; per-polygon edge walker; a decoded-texture cache (needs
  VRAM/palette write tracking). These became the fast mode, EXP-0021.
