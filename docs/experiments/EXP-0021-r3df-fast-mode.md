---
id: EXP-0021
title: 3D rasteriser fast mode r3df (whole-frame batch, bands, texture cache, no AA)
status: partial
area: r3d
date: 2026-11-28
branch: m5/r3d2
bar: within +-2 per channel on >= 99% of pixels against the oracle (exact with AA masked)
result: 3D raster MKDS 27.38M -> 15.12M (-44.8%, model 220.9 -> 85.3 ms), Platinum 13.02M -> 6.20M (-52.4%); pixel-identical to the oracle on 12 scenes; made the calculator default (FE_API 3)
source: FINDINGS Part 17b; DEVNOTES "3D rasteriser fast mode (r3df)"; DEVNOTES "FE_API 3"
---

## What was asked

A second rasteriser behind a run-time switch (`nds_r3d_mode`, src/video/r3d/r3df.h; headless
`r3d=exact|fast|oracle`) that renders the whole frame in one batch and drops anti-aliasing. The exact
rasteriser (EXP-0020) stays the oracle: `r3d=oracle` is exact with DISP3DCNT bit 4 (AA) masked.

## How it was measured

- Bench rows docs/BENCH.md (r3d2-exact, r3d2-fast2); per-class pixels from the PC build with `r3d=fast
  r3dstats=1` over the bench windows.
- Per function: `tools/r3dbench/r3dbench.sh fast` replays of one dumped 3D frame each, warm cache.
- Image difference: `tools/r3dcmp.sh` (every 3rd frame of each window) against the oracle.

## Result

| per DS frame | mkds | nsmb | platinum |
|---|---|---|---|
| 3D raster, exact -> fast | 27.38M -> 15.12M (-44.8%) | 1.78M -> 1.12M | 13.02M -> 6.20M (-52.4%) |
| 3D raster model ms | 220.9 -> 85.3 (-61%) | 22.4 -> 12.7 | 83.6 -> 35.4 (-58%) |
| whole frame | 56.84M -> 44.45M | 14.43M -> 13.90M | 34.06M -> 27.29M |
| polygon-lines per 3D frame | 6,888 | 456 | 5,475 |
| pixel entries per 3D frame | ~104K | ~700 | ~124K |

Per pixel (replay annotation): pass 1 (exact factor + depth, asm) ~20 (11 of them the factor); pass 2 white class
(asm) ~17 per drawn pixel; C two-pass mod/gour/trans ~25-35. Setup ~550-800 per polygon-line (walk_line ~400,
draw_span ~200, span_state ~70).

Image difference, fast vs oracle, and the AA-only difference (exact vs oracle) for scale:

| scene | MAE | within +-2 | identical | AA-only MAE | AA-only within +-2 |
|---|---|---|---|---|---|
| mkds | 0.0000 | 100.000% | 100.00% | 0.2312 | 96.029% |
| nsmb | 0.0000 | 100.000% | 100.00% | 1.1266 | 74.088% |
| platinum | 0.0000 | 100.000% | 100.00% | 0.1767 | 96.404% |
| nsmb-map | 0.0000 | 100.000% | 100.00% | 0.0935 | 98.134% |
| mkds-menu-L3 | 0.0000 | 100.000% | 100.00% | 0.0000 | 100.000% |
| plat-bag | 0.0000 | 100.000% | 100.00% | 0.0000 | 100.000% |
| plat-door | 0.0000 | 100.000% | 100.00% | 0.2030 | 95.507% |
| jamclown | 0.0000 | 100.000% | 100.00% | 0.1991 | 97.432% |
| delve | 0.0000 | 100.000% | 100.00% | 0.0215 | 99.054% |
| nmap | 0.0000 | 100.000% | 100.00% | 0.0037 | 99.951% |
| minecraftds | 0.0000 | 100.000% | 100.00% | 0.0183 | 99.759% |
| traffic_escape | 0.0000 | 100.000% | 100.00% | 0.7346 | 92.521% |

Dropping AA alone already fails the +-2 limit on NSMB, MKDS and Platinum: the cost of "anti-aliasing is not emulated".

Texture cache over the bench windows (`r3dwatch=1`): MKDS 307,594 lookups, 99.98% hits, 60 decodes, 0 mismatches,
arena peak 536 KB of 640 KB, 129 KB hashed per frame; Platinum 53,332 lookups, 52 decodes, 10 mismatches, peak
119 KB; NSMB 13 decodes, peak 23 KB; plat-door 11 mismatches, peak 154 KB. Textures changed after the batch: 0
frames in every window. Re-renders for register changes after the batch: MKDS 0, plat-door 2.

## Design (kept)

- **Batch** at the frame's first 3D line (VCOUNT 215), lines 0-191 into framebuffer[0]; later lines only check
  four register-generation counters (DISP3DCNT/clear, toon, fog, edge colours) and re-render from the previous
  line's band when a group the frame actually reads changed. MKDS rewrites its toon table every frame with no toon
  polygon: grouping took it from 117 re-renders per 310 frames to 0.
- Polygons classified once per frame, counting-sorted into **bands of 4 lines**, walker state kept per polygon
  inside a band, edge-pair invariants cached. Edge bounds exactly NooDS's (coverage identical).
- **Span factor exact at every pixel** tracked incrementally (q, remainder) with one udiv per span.
- Two-pass kernels (pass 1 factor + depth test into a list; pass 2 texel/blend/write) because one loop needs ~20
  live values. ARM asm (r3df_arm.S) for pass 1 W/Z and pass 2 white class.
- **Texture cache** (r3df_tex.c): palette formats as 8-bit indices, 4x4 as palette sets; first use per frame
  re-hashes the source bytes and re-decodes on mismatch, so the picture is a function of VRAM at the batch.
  One 640 KB arena (R3DF_ARENA_DEFAULT); on overflow the arena empties and the frame resolves again.
- Remaining differences by construction: edge-factor numerator shifted when >= 2^23; wide spans pre-shift W;
  linear spans floor within k*2^-12; Z stepped with 8 fraction bits; per-line stencil cleared each frame; texture
  VRAM written after the batch is not seen.

## Steps (replay, host instructions per 3D frame)

| step | MKDS | Platinum | NSMB | note |
|---|---|---|---|---|
| first version: single-pass C kernels, per-line setup, 384 KB arena | 40.0M | 24.6M | 1.33M | MKDS 4x4 textures overflowed the arena every frame |
| exact factor tracked by +1 steps | | | | ~256 iterations per span: narrow spans paid 8 per pixel (replaced) |
| increment guessed from the last one (jump + correction) | 20.9M | 19.2M | 1.32M | |
| walker kept per polygon within a band, cached edge reciprocals | 20.9M | 17.5M | 1.24M | |
| 4x4 decoded by palette sets | arena peak 555 -> 501 KB | | | |
| register groups | 117 -> 0 re-renders / 310 frames | | | |
| flip/clamp kernels (MKDS flip textures were generic, 31K px/frame) | | | | |
| two-pass kernels (C) | 16.3M | 16.3M | 1.29M | single-pass C spilled ~12 values |
| one kernel call per span, counters compiled out on ARM | 16.6M | 15.9M | 1.27M | |
| ARM asm pass 1 and pass 2 (white) | 15.7M | 13.6M | 1.26M | |

## Tried and not kept

- **The design's factor rule** (exact factor every N pixels, linear between; build R3DF_FBLK): MKDS within +-2
  95.9% at N=8 (fails the 99% bar), 98.8% at 4, 99.8% at 2; Platinum 99.2% at 8. The exact incremental factor
  costs about as much as a division every 2 pixels and is exact, so it stayed.
- **Factor by +1 steps**: up to 256 iterations per span; replaced by the last-increment guess.
- **384 KB arena**: MKDS overflowed it every frame (2 resets, 379 lookups per frame read from VRAM); 640 KB kept.

## Memory (heap probe on master ba5e353, 120 frames)

| part | bytes |
|---|---|
| Core | 9,438,128 |
| block interpreter | 6,281,524 |
| fast-mode texture arena | 655,360 |
| core allocations after construction | <= 339,140 measured (450,000 counted) |
| ROM page cache | 4,194,304 |
| static (.data + .bss) | 1,535,428 |
| measured high-water of an open | NSMB/MKDS 19,923,976; Platinum 19,933,192; traffic_escape 20,253,096 |
| the memory check's figure | 21,019,316 with the 4 MB cache |

The arena does not raise the arm-qemu high-water (newlib reuses a freed >= 640 KB block) but is counted anyway.
.tns 783,423 B.

## FE_API 3: NDS_OPT_R3D_FAST

`src/fe/fe_api.h` version 3 adds the option flag `NDS_OPT_R3D_FAST`; `nds_core_open` sets
`nds_r3d_mode = R3D_MODE_FAST` when present. Decision: the calculator frontend passes it (cache model MKDS
584.8 -> 436.2 ms and Platinum 409.6 -> 356.2 ms per frame; the only picture difference is missing AA on polygon
edges); headless, benches and goldens keep exact as default. The frontend wiring and memory-check accounting are
in EXP-0022.

## Open issues at the end of this stage

- Targets not reached. Platinum draws 124K pixel entries on a 49K screen (overdraw 2.5x, 81% pass depth test).
- Setup ~550-800 per polygon-line; mod/gour/trans kernels and the generic kernel still C.
- Synthetic suite scenes: 48 of 1,196 frames over the per-frame colour limits (traced in EXP-0022).
- Deferred shading for opaque polygons proposed (estimated in EXP-0022, not built).
