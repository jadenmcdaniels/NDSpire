---
id: EXP-0118
title: "3D rasterizer inner loops: the packed scan, the walkers, small polygons and textures"
status: kept
area: r3d
date: 2026-12-28
branch: raster-w23
bar: "past the scene's noise band at two layouts, no scene slower past its band, pictures, sound and save states exact"
predicted: "0.2 to 0.5 ms a frame on Platinum (ROADMAP W2.3)"
result: "layouts 0 / 1: platinum -0.71 / -0.68, with turn=1 -0.61 / -0.62, plat-walk-long -0.30 / -0.28, plat-door -0.31 / -0.30, mkds -16.87 / -16.84, nsmb -2.27 / -2.30, nsmb-map -18.16 / -18.07, nsmb-intro -20.03 / -20.01, zeldaph -26.13 / -25.85, sm64ds -50.25 / -52.87, jamclown -55.51 / -54.50, delve -12.16 / -12.35, minecraftds -7.05 / -6.90; 16 of 28 scenes faster past their band at both layouts, none slower past its band; pictures, sound and save states exact. EXP-0094 built and kept; of EXP-0095 only its uniform rows, shipped before, pay"
---

Roadmap step W2.3, after [EXP-0110](EXP-0110-palette-trans-and-flip-arm.md). On Platinum it gives what the roadmap said, at the upper end.
The larger part is outside Platinum: most of the other 3D scenes spent 45 to 80% of their frame in the general path, code that Platinum
never runs.

## Results

Model ms a frame, shipped settings, `PGO=1`, `main` at `6aa0cfc`, `LAYOUT_SEED` 0 / 1. Bold: past the scene's band
(`tools/speed/noise.txt`). `-t1` is the scene with `turn=1`.

| Scene | main | new | layout 0 | layout 1 | band |
|---|---:|---:|---:|---:|---:|
| mkds | 93.412 / 93.690 | 76.544 / 76.846 | **-16.868** | **-16.844** | 0.363 |
| nsmb | 24.587 / 24.653 | 22.313 / 22.357 | **-2.274** | **-2.296** | 0.156 |
| platinum | 22.792 / 22.795 | 22.079 / 22.117 | **-0.713** | **-0.678** | 0.086 |
| plat-walk-long | 16.756 / 16.778 | 16.456 / 16.495 | **-0.300** | **-0.283** | 0.077 |
| nsmb-map | 92.266 / 92.301 | 74.102 / 74.236 | **-18.164** | **-18.065** | 0.301 |
| mkds-menu-L3 | 11.341 / 11.360 | 11.312 / 11.339 | -0.029 | -0.021 | 0.050 |
| plat-bag | 8.071 / 8.064 | 8.067 / 8.073 | -0.004 | +0.009 | 0.030 |
| plat-door | 14.011 / 14.035 | 13.697 / 13.731 | **-0.314** | **-0.304** | 0.074 |
| nsmb-intro | 97.024 / 96.994 | 76.994 / 76.989 | **-20.030** | **-20.005** | 0.512 |
| nsmb-intro2 | 50.273 / 50.430 | 42.450 / 42.477 | **-7.823** | **-7.953** | 0.190 |
| mkds-boot | 16.652 / 16.723 | 16.748 / 16.755 | +0.096 | +0.032 | 0.309 |
| nsmb-boot | 31.262 / 31.351 | 28.059 / 28.112 | **-3.203** | **-3.239** | 0.079 |
| platinum-boot | 12.909 / 13.030 | 12.978 / 13.092 | +0.069 | +0.062 | 0.428 |
| rockwrestler | 127.010 / 123.970 | 127.286 / 125.087 | +0.276 | +1.117 | 15.180 |
| jamclown | 107.398 / 106.560 | 51.886 / 52.058 | **-55.512** | **-54.502** | 0.431 |
| delve | 88.799 / 88.868 | 76.643 / 76.523 | **-12.156** | **-12.345** | 0.367 |
| spirits_ds | 12.053 / 12.046 | 12.037 / 12.038 | -0.016 | -0.008 | 0.050 |
| speedtrap | 36.170 / 35.993 | 36.139 / 35.857 | -0.031 | -0.136 | 0.325 |
| nmap | 16.543 / 16.441 | 16.586 / 16.435 | +0.043 | -0.006 | 0.602 |
| minecraftds | 36.029 / 35.829 | 28.983 / 28.934 | **-7.046** | **-6.895** | 0.109 |
| traffic_escape | 14.446 / 14.459 | 14.420 / 14.421 | -0.026 | -0.038 | 0.053 |
| cvdos | 37.375 / 37.390 | 37.364 / 37.200 | -0.011 | -0.190 | 0.209 |
| zeldaph | 135.779 / 136.382 | 109.650 / 110.534 | **-26.129** | **-25.848** | 0.742 |
| mph | 47.799 / 48.098 | 47.900 / 47.777 | +0.101 | **-0.321** | 0.272 |
| sm64ds | 89.210 / 92.198 | 38.958 / 39.327 | **-50.252** | **-52.871** | 2.943 |
| acww | 66.700 / 66.736 | 66.312 / 66.762 | **-0.388** | +0.026 | 0.359 |
| platinum-t1 | 24.207 / 24.210 | 23.599 / 23.595 | **-0.608** | **-0.615** | 0.086 |
| plat-walk-long-t1 | 18.248 / 18.269 | 17.981 / 18.003 | **-0.267** | **-0.266** | 0.077 |

16 of the 28 scenes are faster past their band at both layouts, none is slower past its band. `rockwrestler` is 0.3 and 1.1 ms slower, far inside
its band of 15 ms: same instructions, same cache misses, more TLB misses (see "Things to know").

The rasterizer's own time (`3draster`, layout 0):

| Scene | main | new |
|---|---:|---:|
| platinum | 7.95 | 7.24 |
| plat-walk-long | 3.23 | 2.93 |
| plat-door | 3.39 | 3.11 |
| mkds | 51.78 | 34.90 |
| nsmb | 4.67 | 2.39 |
| nsmb-map | 52.94 | 34.95 |
| nsmb-intro | 39.38 | 19.16 |
| zeldaph | 62.28 | 35.84 |
| sm64ds | 64.99 | 15.46 |
| delve | 33.49 | 21.62 |
| jamclown | 86.56 | 31.05 |
| minecraftds | 12.82 | 5.72 |

Platinum draws 126 new 3D pictures in the 299 frames. The rasterizer's time in a frame that draws one: 18.9 ms before, 17.7 after.

### What each step gives

ms a frame, layout 0 / 1, each step against the commit before it. `-` = not measured, because the step does not touch that scene's path.
The steps after the first share the I-cache and do not add up exactly; the scenes outside 3D were measured only at the end (see "Things to know").

**The general walker's games:**

| Step | mkds | nsmb-map | nsmb-intro | zeldaph | sm64ds |
|---|---:|---:|---:|---:|---:|
| Texture cache no longer emptied, mirrored spans (1, 2) | -1.34 / -1.48 | -1.37 / -1.15 | +0.18 / 0.00 | -7.87 / -8.29 | -42.75 / -45.83 |
| Band lists carry the line range (3) | -1.57 / -1.49 | -0.70 / -0.74 | -3.03 / -2.85 | -0.28 / -0.34 | -0.19 / -0.07 |
| Frames drawn straight into the output (4) | -0.01 / -0.10 | -0.12 / -0.39 | +0.03 / -0.01 | -1.75 / -1.79 | -1.12 / -1.17 |
| Line walker rewritten (5) | -4.04 / -4.09 | -3.41 / -3.41 | -0.18 / +0.05 | -1.61 / -1.68 | -1.26 / -1.25 |
| Half the factor's corrections (6) | -0.88 / -0.86 | -1.24 / -1.24 | -0.10 / -0.09 | -1.00 / -0.91 | -0.67 / -0.68 |
| The same over a clear plane with holes (4) | -1.10 / -1.18 | -2.24 / -2.10 | -0.13 / -0.29 | -0.07 / +0.26 | 0.00 / +0.02 |
| Hidden ends of a span (7) | +0.20 / +0.49 | -0.88 / -0.88 | +0.24 / +0.28 | -0.13 / -0.22 | -0.40 / -0.38 |
| its check moved out of the hot kernels (7) | -0.20 / -0.23 | -0.33 / -0.18 | -0.25 / -0.27 | -0.07 / -0.05 | +0.17 / +0.02 |
| Blend in four multiplications (8) | -0.05 / -0.05 | -0.78 / -0.76 | -0.51 / -0.64 | -1.37 / -1.57 | -0.03 / +0.05 |
| Kernels for Gouraud-translucent and toon spans (9) | +0.04 / +0.05 | -0.01 / +0.06 | +0.07 / +0.55 | -2.61 / -2.77 | -0.01 / +0.18 |
| Attributes a run at a time (10) | -0.35 / -0.57 | +0.04 / -0.16 | 0.00 / 0.00 | -0.44 / -0.43 | -0.19 / -0.23 |
| Flat-on small polygons (11) | +0.11 / +0.23 | +0.27 / +0.03 | -11.72 / -11.95 | +0.20 / +0.53 | -0.05 / -0.17 |
| Walker's polygon set-up (12) | -0.82 / -1.20 | -0.79 / -0.71 | - | -0.60 / -0.57 | -0.14 / +0.19 |
| Depth shift 12 (13) | -0.03 / 0.00 | -0.03 / +0.01 | - | -1.10 / -1.12 | -0.06 / 0.00 |
| Gouraud colour pass (14) | -0.18 / -0.13 | -0.12 / -0.09 | - | -0.20 / -0.16 | -0.43 / -0.33 |
| Depth and texels in one loop (15) | -0.49 / -0.09 | -0.64 / -0.49 | - | -1.31 / -0.73 | +0.11 / -0.50 |
| Textures hashed when their VRAM may have changed (16) | -1.07 / -1.41 | -0.60 / -0.77 | - | -0.49 / -0.95 | -0.64 / -0.36 |
| Fog pass only where a polygon has fog (17) | -0.01 / +0.06 | +0.07 / +0.04 | +0.15 / +0.10 | -0.29 / -0.47 | 0.00 / -0.02 |
| Colour tables in assembler (18) | -0.09 / +0.31 | -0.09 / +0.29 | -0.13 / -0.06 | -0.09 / -0.88 | -0.06 / +0.21 |
| Lines proved opaque with fog (19) | -0.01 / +0.07 | -1.02 / -0.89 | -0.06 / -0.03 | -0.02 / +0.09 | -0.01 / +0.03 |
| White spans over the clear plane (20) | -0.47 / -0.89 | -0.40 / -0.39 | -0.04 / -0.04 | -0.04 / +0.13 | -0.43 / -0.66 |
| Coverage read only for unproved lines (19) | 0.00 / -0.02 | -0.46 / -0.51 | -0.01 / +0.04 | +0.01 / +0.01 | +0.01 / -0.01 |
| Rows cleared as they are drawn on, mirrored spans (20, 21) | -1.44 / -1.54 | +0.14 / -0.41 | -0.07 / -0.12 | -1.15 / -0.23 | +0.19 / +0.16 |
| Frame set-up in one pass (22) | +0.15 / -0.06 | -0.02 / 0.00 | -0.76 / -0.84 | +0.31 / -0.43 | +0.23 / -0.02 |
| Depth and colour in different SDRAM banks (23) | -0.61 / -0.91 | -0.30 / -0.32 | +0.05 / -0.01 | -0.40 / -0.82 | -0.62 / -0.52 |
| Mirror / clamp loops without memory reads (24) | -0.31 / -0.17 | -0.60 / -0.79 | -0.73 / -0.83 | -0.46 / -0.50 | +0.03 / -0.15 |
| Edge pass on marked units only (25) | -0.46 / +0.18 | -0.46 / +0.23 | -0.10 / +0.21 | -0.34 / -0.32 | -0.14 / +0.07 |
| Grey Gouraud spans (14) | -0.28 / -0.35 | +0.10 / -0.03 | +0.03 / 0.00 | -0.29 / -0.57 | 0.00 / -0.01 |
| Runs of one material (22) | -0.36 / -0.26 | -0.41 / -0.18 | -0.81 / -0.72 | -0.44 / -0.21 | -0.18 / -0.05 |
| Span fields in assembler (22) | -0.03 / -0.14 | -0.01 / -0.17 | -0.19 / -0.20 | -0.06 / -0.07 | 0.00 / -0.03 |
| Polygon loop in assembler (22) | -0.27 / +0.16 | -0.14 / +0.07 | -0.42 / -0.44 | -0.09 / +0.09 | +0.07 / -0.02 |
| One-point sides (12) | -0.49 / -0.56 | -0.03 / -0.05 | - | -0.09 / -0.10 | -0.01 / -0.02 |
| Wide spans stepped, not divided (6) | -0.31 / -0.28 | -0.11 / -0.08 | - | -0.04 / -0.03 | -1.10 / -1.09 |
| Translucent spans with hidden edge pixels (12) | -0.12 / +0.08 | -1.33 / -1.39 | +0.07 / +0.01 | +0.02 / +0.21 | -0.44 / -0.41 |
| White spans' hidden starts (7) | 0.00 / -0.01 | 0.00 / +0.04 | -0.08 / -0.02 | -0.31 / -0.42 | +0.02 / +0.03 |
| Texel tested before the depth (15) | 0.00 / 0.00 | -0.07 / -0.07 | 0.00 / 0.00 | -0.53 / -0.53 | +0.02 / +0.02 |
| Fogged lines in assembler (17) | +0.24 / -0.11 | +0.12 / 0.00 | +0.01 / -0.01 | -0.19 / +0.14 | -0.06 / 0.00 |

- **Step 1 alone:** `sm64ds` 89.21 to 46.69 ms at layout 0, every other scene unchanged.
- **Four steps that lost on one layout were kept: fogged lines (17), colour tables (18), marked units (25), the polygon loop (22).** In each the new kernel is cheaper than what it replaces at both layouts, and
  the loss at layout 1 is spread over many functions that run exactly the instructions they ran before: I-cache placement. For fogged lines, the least clear one, `zeldaph` was
  benched at six layouts: -0.19, +0.14, -0.28, -0.46, -0.60, -0.38, mean -0.29 ms.
- `nsmb` was benched with the steps that touch its path: band lists -0.23 / -0.22 ms. Nearly all of its -2.1 ms is flat-on small polygons and the
  frame set-up; its rasterizer time went from 4.67 to 2.76 ms with the former.

**Platinum's packed path:**

| Step | platinum | plat-walk-long | plat-door |
|---|---:|---:|---:|
| General rows in two passes (`.Llvl`, `.Lpsp`) (26) | -0.183 / -0.194 | - | - |
| Tile rows four pixels at a time (EXP-0094) (27) | -0.117 / -0.121 | -0.041 / -0.039 | -0.040 / -0.038 |
| Sides in assembler, up to 16 rows of a side at once (28) | -0.035 / -0.016 | -0.020 / +0.008 | -0.010 / +0.005 |
| Depth profiles in assembler (28) | -0.001 / -0.114 | +0.004 / -0.047 | -0.024 / -0.045 |
| Cheaper pack of the rows (29) | -0.066 / -0.064 | -0.017 / -0.016 | -0.030 / -0.028 |

**The second round**, on the scenes each step touches, each against the state before it:

| Step | ms, layouts 0 / 1 |
|---|---|
| Pack and screen write in one pass, stepped side factors (30) | platinum -0.14 / -0.10, plat-walk-long -0.05 / -0.05, plat-door -0.04 / -0.05; its full retrain: mkds +0.54 / +0.65, speedtrap +0.29 / +0.58 |
| The rest of the program back in its place, no test switch in the kernels (see "Place") | mkds -0.83 / -0.89, nsmb-map -0.34 / -0.52, speedtrap -0.32 / -0.85, platinum -0.09 / -0.04 |
| Textures without a palette indexed (31) | jamclown -31.9, minecraftds -4.2 (layout 0) |
| Kernels for linear spans and polygons without a texture (32) | delve -3.51 / -3.44 |
| Spans of one to four pixels (33) | nsmb-intro -0.67 / -0.82, nsmb-intro2 -0.31 / -0.35, nsmb-boot -0.11 / -0.13, nsmb -0.09 / -0.09 |
| Z-buffered spans in one loop, the clear plane's shortcut for them and the linear ones (34, 37) | jamclown -3.92 / -4.05, delve -1.14 / -1.10, minecraftds -0.67 / -0.61 |
| The walker for Z-buffered polygons, groups proved opaque (35, 36) | jamclown -12.28 / -12.18, delve -0.63 / -0.56, minecraftds -0.21 / -0.33 |
| Pack and screen write in one pass for `turn=1`, packed scan material run cache, Z-buffered white spans straight into their loops, and stale `k->over` fix (38–40) | jamclown -0.28 / -0.29, zeldaph -0.15 / -0.13, platinum-t1 -0.06 / -0.10, platinum -0.04 / -0.05, plat-walk-long-t1 -0.02 / -0.04, plat-door -0.02 / -0.02; nsmb-intro +0.07 / +0.08 (fix) |

## Stage 0: where the time was

`main` at `6aa0cfc`, `PGO=1`, `ENGINE=core`, `tools/calib/measured_timings.txt`, layout 0. The tables by function are at the end ("Stage 0 by function"). They answer four questions.

1. **`r3df_scan_sides` is bound by multiplications, not by the cache.** 250,000 of its 269,000 cycles a frame on Platinum are the instructions themselves; it
   misses the I-cache 97 times and the D-cache 89 times. Four exact divisions by reciprocal a row, two of them for depths that only step, and the
   spills between them: 370 cycles a row. `r3df_side_make` is 0.01 ms on the packed path, but 1.95 ms on `nsmb-intro`, and its W-buffered twin is 2.53 ms on `mkds`.
   `r3df_scan_frame` (0.44 ms) spends 0.18 ms and `r3df_scan_shapes` (0.26) 0.07 ms in D-cache misses on the polygon and vertex records.
2. **What was left in the palette kernel:** `.Lpsp` 0.70 ms at 85 cycles a drawn pixel, `.Llvl` 0.05, the pair loops 0.58 (solid) and 0.39 (cutout), row
   set-up 0.44 and 0.26, job dispatch 0.23. Rows with a constant S: one or two of 990 a frame. C fallbacks: `r3df_pal_general` 0.12 ms, `r3df_pal_quad` 0.04,
   `r3df_pal_slow_ext` 0.02. The finish kernels: pack 0.40, edge marks 0.37, the write to the screen 0.32.
3. **EXP-0094 still had its 0.12 ms; EXP-0095 had not.** Its uniform rows have been in the kernel since before EXP-0110. What is left, a repeated row read
   from its first copy, saves texel misses, and the tile loops have 0.2 ms of those in all.
4. **Outside the palette:** a texture cache that emptied itself every frame (`sm64ds`, 34 ms), the generic C kernel for whole span classes (`zeldaph` 5.3 ms, `sm64ds` 13.3), 590 cycles
   for a line before its first pixel (`mkds` 8.8 ms), 3,800 cycles for a polygon of one or two lines (`nsmb-intro`), a copy of every line from the ring
   to the output, and per-pixel corrections of a guess that never settled.

## What was built

Numbers as in the tables above. All of it is exact: the C kernels stay as the reference, and the tests hold the two together.

**Textures**
- **1. A 4x4 texture may set a palette in every block.** `r3df_decode` gave up above 1,536 sets, `r3df_tex_get` took that for a full arena and emptied the whole
  cache, on every frame that used the texture. That was half of `sm64ds`'s frame.
- **16. A texture is hashed again only when its VRAM can have changed** (`r3dx_texgen.c`, `r3dx_vram.cpp`). A bank that is a texture or palette slot is in no CPU's memory map,
  so its bytes change only after a write of `VRAMCNT`. `Memory` counts those by bank; a texture none of whose slots changed keeps its hash.

**Spans**
- **2. Mirrored or clamped spans that cross no edge** use the plain kernels, with rewritten S and T constants (`r3dx_unflip.c`).
- **6. The perspective factor** is stepped by a guess and corrected by one. The guess followed every correction, so increments that alternate cost one at
  every change. It now changes only when the next pixel needs the same correction again. Spans of `W * width` past 2^23 divided at every pixel, 213
  cycles each; the stepped remainder stays inside 32 bits for every 16-bit W, so they step too.
- **7. Hidden runs** at the ends of a span lose their pixels to a loop that only compares depths (64% of the two-pass pixels in `nsmb-map` are hidden).
- **8. The blend's two roundings are one division**, `(v1 (63 - a) + v2 a) / 63`, with the quotient `(N + (N >> 6) + 1) >> 6`: checked for every `v1`, `v2` and `a`.
- **9, 13, 14, 15. Kernels** for Gouraud-translucent and toon spans and for depth shift 12; a colour pass without stalls, and a cheaper one where red, green and blue
  are equal along the span; one loop for depth and texel in the coloured classes (`r3dx_spl_arm.S`), which tests the texel first.
- **10. Attribute words** are one value for a whole segment, so a run of drawn pixels gets them in stores of four words when it ends.
- **20. Spans over the untouched clear plane** do not read the old depth, a D-cache miss every eight pixels.
- **24. Mirror and clamp** in registers for all three modes: 27 cycles a pixel for 75.

**Lines and polygons**
- **5. The line loop** (`r3df_w3_lines_arm`) does what is the polygon's once, makes both sides' values with one `SMLAWB` / `SMLAWT` each and puts a white span straight into its
  loop's registers: about 300 cycles a line for 590.
- **12. Its set-up** in assembler (`r3dx_w3_set_arm.S`): 1,000 cycles a polygon-band and 370 a side before. What is rare goes back to C from that line on.
- **11. Flat-on polygons** (`r3dx_small.c`, `r3dx_small_arm.S`): NSMB's screens are polygons facing the screen, 1.5 lines each. With one W at every vertex everything is linear,
  and what is asked of a line is known at the start.
- **3, 22. The frame's set-up** reads a polygon's record and vertices once, not in four passes; a run of polygons of one material is looked up once; the loop is in
  assembler (`r3dx_setup.c`, `r3dx_bands.c`).

**Lines of the screen**
- **4. Drawn straight into the output** where every pixel ends opaque, or its coverage is known otherwise: no copy from the ring, no scan.
- **19. A line is proved opaque** by the walker: spans without holes nearer than the clear plane grow a covered part from each end. Only the other lines are read.
- **17, 25. The fog and edge passes** read only the rows, or units of eight pixels, that hold fog or an edge word. Fogged lines are an assembler kernel.
- **21. Rows are cleared as their drawn range grows**, not before, and not under a span that writes all of its pixels.
- **23. A pixel's depth and colour are never in one SDRAM bank**: each write waited for the other's row (the row-gap rule of [EXP-0100](EXP-0100-speed-model-against-the-calculator.md)).
- **18.** Modulated colour tables in assembler, 20 cycles a word for 38.

**The packed path (Platinum)**
- **26. General rows in two passes.** `.Llvl` and `.Lpsp` made the factor from nothing at every pixel and reloaded their constants. One pass now steps a row's factors into a
  byte list (`r3df_pal_q`), the next samples with everything in registers. Edge pixels are runs of their own, so no pixel tests for them: that is the
  peeling the roadmap asked for. Rows at equal W on a multiple of 128 went to C and no longer do. Translucent and mirrored rows take their factors from the same pass.
- **27. EXP-0094 on today's kernel**: one chained compare for four depths.
- **28. Sides** (`r3dx_sides.c`): up to 16 rows of one side at once, positions and depths stepped with quotient and remainder, then factors, then S, T and W; a second kernel
  merges the sides into spans. The depth profile of a tile the same way.
- **29. The pack** tests for untouched depths only the groups whose OR says there may be one.

**The second round (after the review)**
- **30. The pack writes the screen** where the picture is not turned (`turn=0`): one pass over the row instead of two (`r3df_pal_pack_lcd_flat_arm`). The factors along a side and of a depth profile are stepped
  like the spans', not divided.
- **31. Textures without a palette get one.** Direct colour, and textures across two VRAM slots, were kept as RGBA words, and only the generic C kernel reads those: 240 cycles a pixel, 54 of `jamclown`'s 103 ms. But drawn textures
  have few colours, 17 to 423 in the games and homebrew looked at. `r3df_index_colours` makes 8-bit indices of up to 256 colours and 16-bit ones of up to 2,048; every kernel takes them, and 8-bit texels need a quarter of the memory.
- **32. Linear spans** (`r3dx_lin_arm.S`, `r3dx_lin.c`): depth and texel in one loop, as (15) for the perspective ones. Polygons without a texture had the generic kernel: one translucent colour over the whole screen, which is how games fade, cost
  186 cycles a pixel, 23 ms a frame.
- **33. Spans of one to four pixels** are drawn pixel by pixel, without a list. Three of four linear spans of NSMB are a single pixel, and the passes' ways in and out cost 250 cycles for it.
- **34. Z-buffered perspective spans in one loop** (`r3df_s_*p`). Only the W-buffered ones had (15) and its older white twin. They are the same macros, assembled with the depth stepped by itself.
- **35. The general walker for Z-buffered polygons** (`r3dx_wz_arm.S`). A Z-buffered polygon that neither the packed path, (11) nor the older walker for flat textured ones takes had the C walkers: 18 ms of `jamclown`. It is the W-buffered walker's source (5, 12) assembled a second time
  with a depth on each side; the W-buffered instance is the same bytes as before.
- **36. Groups of eight pixels proved opaque** (`r3df_full`). (19) grows a covered part from each end of a line, and `delve` draws one line in 130 in that order. In the Z-buffered frames a span proves the groups it covers whole, in any order: a quarter of the reads
  on `delve`, a sixteenth on `jamclown`.
- **37. The clear plane's shortcut (20)** for the linear and the Z-buffered spans.
- **38. Pack and screen write in one pass for `turn=1`** (`r3df_pal_pack_lcd_turn_arm` in `.palextz`): reads all four SRAM depth rows once instead of twice, unrolls four column-pairs per group, writes transposed RGB565 directly into the rotated screen buffer, and skips edge-flag stack traffic on non-edge groups.
- **39. Packed scan material run cache** (`r3df_scan_frame`): caches the last material key across consecutive polygons to skip redundant `r3df_tex_get` lookups, checks period-0 mirrored axes directly as repeat, and folds the clamped-axis test in `r3df_classify` into bitwise checks.
- **40. Z-buffered white spans straight into their loops** (`r3df_w3z_lines_arm`, `r3df_spz0_loops`, `r3df_spz1_loops`): mirrors (5)'s direct loop entry for Z-buffered white spans (`R3DF_CUT_WPASS` enabled in `CUTS_PFZ`), avoiding the wrapper call and stack spills. Also fixed a stale `k->over` bug in `r3df_small_lines_arm` where narrow 1–4 pixel lines kept `k->over` from an earlier wide line of the same polygon, which could make `r3df_l_oflat` skip depth tests on narrowing flat-on untextured single-colour polygons.

**What still runs in C on Platinum:** `r3df_pal_general` (0.116 ms), `r3df_pal_quad` (0.04), `r3df_pal_slow_ext` (0.02). The first draws 42 rows a frame, every one of them
Gouraud-shaded, half opaque and half translucent, 3 pixels a row. Of its 45,800 cycles about 18,000 are misses on the texel, the colour table, the row's record and the
interning table, which a kernel would have too. One would save at most 0.04 ms, half of the scene's band, so none was built.

### Place

A first full bench of the finished kernels was past the band on six scenes that draw little or no 3D (`acww` +0.44 / +0.43 ms, `speedtrap` +0.79, `mkds-boot` +0.50, `mph` +0.39,
`traffic_escape` +0.08, `spirits_ds` +0.05), though they ran the same instructions. Two commits at the end (`01c93f3`, `bf0cdc8`) put everything outside the rasterizer back where `main` has it:

- **New code is in files of its own**, `src/video/r3d/r3dx_*`, linked last and outside `LAYOUT_SEED`'s shuffle. New parts of profiled files are in the section `.palextx`, behind `.palext` and
  `.coldend`. Their data lies behind all other data.
- **Rooms and pins, not padding.** The first version filled files that had shrunk up to their old size. Now the linker scripts say where things begin: in the hot stretch 25 groups have `main`'s size as their room
  (`hot_sections.ld`, `pgo/hot_tns.ld`: `. = MAX(., nds_rasN + size)`), and behind the rasterizer's files the next ones begin at `main`'s offset in a 4 KB page (`cold_tail_*.ld`). An offset in the page is all the I-cache sees.
- **`tools/speed/moved.py OLD.elf NEW.elf`** lists every function outside the rasterizer whose offset changed. Run it on both programs after a change here. Against `main`, 4,381 functions of the calculator's program keep theirs and 43 do not:
  `jit_g_write`, which has the on-chip room of `r3df_kspan_poly`, the 29 behind `Memory::writeVramCnt` in its file, and `.jitcold`.
- **The rasterizer's own cold code is pinned too**, at the same offsets in the model's and the calculator's link, and what the second round added lies behind it in `.palextz`: `r3df_w3_poly_arm` alone took 0.09 ms more on `mkds` in another place, at the same instructions.
- **Only the changed modules are trained again** (`tools/calib/pgo.py --export r3df_raster r3df_span r3df_tex`). A full training run gave every module new counters and moved 2,325 of 3,277 functions to other sets;
  `speedtrap`, which draws no 3D, lost 0.29 / 0.58 ms by it.
- **The model's data and heap lie exactly 2 MB further on** (`cold_tail_arm.ld`): see "Things to know". This is the model's program only. On the calculator the data follow the
  code, 17 pages further on than `main`'s, and the OS places the heap.

## What did not help

| Dropped | Measured, layouts 0 / 1 |
|---|---|
| EXP-0095's repeated rows | platinum -0.03 / -0.02, plat-walk-long -0.01 / 0.00, plat-door 0.00 / 0.00 |
| Attribute words cleared only where something reads them | mkds -0.10 / -0.06, nsmb-intro +0.18 / +0.18 |
| Colour tables only for polygons with the area to pay for them | mkds +0.04 / +0.42, nsmb-map +0.03 / +0.47 |
| Choosing the plain texel loop for mirrored spans on one side of the edge | mkds -0.30 / +0.39, nsmb-map +0.26 / +0.17 |
| Mirrored texel lists in pieces between the edges | mkds -0.50 / +0.18, nsmb-map +0.10 / +0.32 |
| A loop of its own for hidden runs of white spans, hot loops on cache lines | mkds +0.21 / -0.08, nsmb-map +0.07 / -0.11; 1.2 KB of code |
| Shadow masks with the factor and depth stepped | mkds +0.13 / -0.01, nsmb-map +0.21 / -0.03; 1 KB of code |
| The span rewrite (2) for linear spans too | nsmb-intro +0.6 to +1.2 |
| 8-byte entries for the lines' ranges | zeldaph +0.65 |
| Depth profiles on cache lines | plat-walk-long +0.17 |
| The walker's per-line factor by a reciprocal table | mkds +0.20, nsmb-map +0.11 (layout 0): 28,600 instructions a frame less, but the table's line is out of the cache at every other use |
| Groups proved opaque (36) in the W-buffered walker as well | mkds +0.22 / +0.30, with the move of its set-up: the ends prove 85 of 100 lines there, and nearly every line has a group with a seam |
| 32-pixel Hi-Z array (`r3df_hiz`) in the W-buffered walker | mkds +0.41, nsmb-map +0.66 (layout 0): spans rarely cover whole 32-pixel blocks tightly enough to trim |
| Routing mirrored-axis polygons out of `r3df_setup_loop_arm` to detect even periods | mkds +0.4 to +0.9, nsmb-intro +0.4+ (layout 0): set-up overhead outweighed the texel-loop saving (only the free period-0 check in `r3df_scan_frame` was kept) |
| Whole-row occlusion pre-check in `r3df_palette_arm.S` | platinum break-even (-0.008 ms in `r3df_pal_q`, +0.001 ms in `r3df_palette_band_arm`) |
| Rows cleared only where drawn on (21) in Z-buffered frames (`R3DF_CUT_ROWS` on sparse Z frames) | jamclown -0.14, delve -0.17, nsmb-intro +0.90, nsmb +0.16 (layout 0): per-span overhead on tiny 1–4 px flat-on spans outweighed the clear saving |
| Constant-RGB fast path out of `r3df_p2b_gour_arm` in `.palextz` | nsmb-map -0.03, sm64ds -0.03, delve +0.07, jamclown +0.67 (layout 0): I-cache conflicts jumping into `.palextz` on coloured Gouraud spans |

- **"Slow operand order" of `MLA` is a myth on this core.** The ARM926EJ-S multiplies 32 x 32 bits in two cycles whatever the operands hold ([TRM](https://documentation-service.arm.com/static/5e8e476f88295d1e18d3aecb),
  8.1 and 8.10): there is no early end, so swapping them gives nothing. The model has the same timing.

- **Constant-S rows** (one or two of 990 a frame) are not worth a branch: they run as any other tile row.
- **Sized and not built:** an order of the code in `.palext` chosen for the cache (at most 0.05 to 0.11 ms), hot polygon fields packed apart (+8 KB `.bss`), `scan_span` made smaller (0.02 ms).
- **Left for later:** a depth bound per line for hidden spans (`nsmb-map`, about 0.4 ms).

### Where it stops

Second profile, after the last step. What is left at the top is loops at their instruction count and texel, depth and output misses:

| Scene | Largest functions (ms; of it load and store stalls) |
|---|---|
| mkds | line loop 6.31 (0.62), white spans over the clear plane 4.31 (0.31), set-up 3.75 (1.03), white spans 3.17 (1.28), translucent loop 3.06 (1.28) |
| nsmb-map | white spans 5.91 (1.49), line loop 5.69, clear-plane spans 2.47, translucent loop 2.44, hidden ends 2.04 (1.52) |
| zeldaph | white spans 5.12, translucent loop 4.99, line loop 4.08, clear-plane spans 3.07, blend 2.97 |
| nsmb-intro | flat-on polygons 6.19 (0.94), polygon loop 2.06, translucent C kernel 1.37 |
| platinum | palette band loop 2.80: 580,000 instructions and 412,000 cycles of load misses a frame |

The last four steps that were tried on this list gave between -0.53 and +0.24 ms a scene, and two of them were dropped.

The second round began where the first had not looked: scenes whose rasterizer time was in C that no assembler covered (`r3df_k_generic` and the band walker on `jamclown`, the linear spans' depth pass on `delve`). After it:

| Scene | Largest functions (ms) |
|---|---|
| jamclown | Z-buffered line loop 6.94, white Z spans 6.88, coloured Z spans 4.13, its set-up 2.44, Gouraud colours 1.98, cleared rows 1.11 |
| delve | Gouraud colours 5.09, flat-on polygons 4.98, linear Gouraud spans 2.84, the same over the clear plane 1.93, linear white spans 1.79, cleared rows 1.27 |
| minecraftds | fogged lines 2.41, white Z spans 1.10, Z-buffered line loop 0.38, cleared rows 0.25, its set-up 0.21 |
| nsmb-intro | flat-on polygons 6.19, polygon loop 2.08, span fields 1.31, spans of 1 to 4 pixels 1.25, blend 1.16, mirrored translucent texels 1.03 |

## Checks

- **Pictures against the PC build:** 56 of 56 bench runs match (28 scenes, two layouts).
- **Every frame, shown screen, all 28 scenes at both layouts:** hashes and audio of the ARM program as `main`'s; the PC program's run as `main`'s.
- **Both screens:** `platinum`, `plat-walk-long` (each with `turn=1` too), `plat-door`, `mkds`, `nsmb`, `nsmb-intro`, `nsmb-map`, `zeldaph`, `sm64ds`, `acww`, both layouts, 11,616 frames against `main`'s ARM
  program: every frame's two hashes, all of the PCM and two save states a run are the same bytes.
- **From boot, no save state loaded:** `platinum` (19,360 frames), `mkds`, `nsmb`, `nsmb-map`, `zeldaph`, `sm64ds`, `acww`, `minecraftds`, `delve`, `jamclown`: 40,820 frames, both screens, audio and the
  last frame's save state the same.
- **PC program, every frame** of `mkds`, `nsmb-map`, `zeldaph`, `sm64ds`, `nsmb-intro`, `platinum`: the same.
- **Unit tests (`r3df`), new:** every new kernel against the C reference or the division it replaces. Factors of 9,000 spans of every width; ten kinds of palette rows at twenty widths and three
  places, behind strips that hide part of a group of four; 6,802 polygons' sides (156,394 rows); 23,074 flat-on polygons (232,857 lines); 163,197 polygon-bands of the walker's
  set-up (1,683,002 kernel calls); 24,000 Gouraud-translucent and toon spans; 800 frames drawn straight into the output, with holes, fog and clear planes; edge marking by units at both ends
  of the lines; ties, constant S, one-pixel and whole-line rows; what each kernel hands back to C.
- **The second round, every frame against `main`'s ARM program,** both screens and all of the sound: 21 scenes, 38,646 frames (from boot; Platinum's from their saved states), `platinum` from boot (19,360), and ten of them with `turn=1`
  (15,737): 73,743 frames, all the same. So are the save states of `mkds`, `nsmb-map`, `zeldaph`, `minecraftds`, `delve` and `jamclown`.
- **Its unit tests:** 40,000 Z-buffered spans of every textured class, 6,950 of them over the clear plane; 24,000 opaque spans without a texture or over the clear plane, 40,000 linear ones, half of them of one to four pixels; 700 textures made
  into indices, 4.5 million texels; 2.5 million lines of the Z-buffered walker, call by call against the band walker; 40,000 lines' coverage; what a walker proves opaque, and where it says that nothing is drawn yet; 600 randomized bands of `r3df_pal_pack_lcd_turn_arm` against `4x r3df_pal_pack_arm + r3df_lcd_rows_arm`; `small_rec` checking `k->over` at all widths plus an end-to-end narrowing flat-on untextured triangle behind a nearer polygon; `switch_tests` toggling `R3DF_CUT_WPASS` across all 900 randomized frames. For a kernel without a depth
  test the tests also check that it has none: it must draw over the nearest depth.
- **Two faults found by review and tests:** a flat-on polygon (11) with a vertex just in front of the near plane, whose depth is then below 0, got another depth step than the reference (24 of 23,095 random polygons); and `r3df_small_lines_arm` left `k->over` stale on lines of 1–4 pixels, which could let `r3df_l_oflat` paint over a nearer polygon on a narrowing flat-on untextured single-colour triangle (1,204 wrong spans in `small_rec` once checked at all widths). Both fixed.
- **Three further issues found in PR #54 review:** (1) `src/core/sram/l3_block.ld` and `tests/suites/tns_link/tns_link.c` still referenced the old names `k2list`, `modLut`, `lnR` (and shifted static suffixes), leaving the tables in SDRAM on `SRAM_L3=1fff` builds; updated to `r3df_k2list`, `r3df_ml`, `r3df_lnR` (plus `r3df_lnR` added to `tns_link`, 49/49 checks on both `PGO=1` and `PGO=0`, and `SRAM_L3=1fff` `sram=5` benched on `platinum` -0.78 ms, `plat-walk-long` -0.58, `nsmb` -0.54, `mkds` -0.92 with exact pictures). (2) `tools/calib/pgo.py --export MODULE...` trained directly in the live `PGO_DUMPDIR`; now stages in a temporary folder using `-fprofile-dir` and `-fprofile-prefix-path` and atomically publishes counters only after all checks pass (`test_pgo.py` `Partial` suite added). (3) `r3df_prep_rows` left `R3DF_CUT_LAZY` set after a W-buffered frame, causing `v35_try_inner` (`v35_view.inc`) to miss stored Z-buffered views; masked `R3DF_CUT_SOLID | R3DF_CUT_FAR | R3DF_CUT_LAZY` out of `V35Regs.cuts`, cleared `R3DF_CUT_LAZY` in `r3df_frame_open`, and added a W-buffered-to-Z-buffered regression test in `tests/v35_view.c`. All 26 bench scenes re-verified at `LAYOUT_SEED=0` and `1` (`nopgo.txt` empty, 0 non-rasterizer functions moved in `moved.py`, all scenes within noise, 52/52 pictures exact).
- **One failure found on the way, in a test:** the first run of all parts in one process failed the walker's comparison, though each part alone passed. The test draws without a frame open and took over what
  the last frame of an earlier part had noted about its clear plane (`R3DF_CUT_FAR`, `SOLID`, `LAZY`); each of the three set by hand gives the failure. A real frame sets all three before it draws
  (`r3df_frame_open`, and `r3df_prep_rows` for every band). The test clears them now.
- **Deliberate faults:** about 85 one-line faults in the new code. The tests catch all but those that change no pixel (a wider margin, a speed-only choice, a case never reached) and one: a
  translucent row with a very wide S step drawn by the kernel and not by C. It is reached, and no pixel of the tests differs. 40 more in the second round: 37 caught, two change only the speed, one is in a guard that no polygon on
  the screen reaches (`tests/suites/r3df` got three tests for four that had come through at first).
- **`make test PGO=1 RELEASE=1`:** 77 suites, 6,181,500 checks, 0 failed (`r3df` re-run after review fixes: 137,682 checks, `r3df_homebrew` 10, `out565` 798, `vramcnt` 2,502, `tns_link` 33, all 0 failed). `noods_memmap` was skipped, it needs the NooDS reference tree. `make test-games`: 13 suites, 4,342 checks, 0 failed (`r3df_games` re-run: 14 of 14). `tests/check_viewcache.sh` and `tools/calib/test_pgo.py` pass.
- **`block_interp CPU=noods`**, linked afresh: 329,841 checks, 0 failed.
- **`tns_link`:** 33 of 33 for `PGO=1` and for `PGO=0`, and 49 of 49 for `SRAM_L3=1fff` (`PGO=1` and `PGO=0`), each from an empty folder. Hot stretch `0xfbe8` and `0xf98c`, as `main`'s; `nds_small_begin` at page offset `0x9dc`, `nds_cold_begin` at `0x26c`.
- **Variants:** `make tns VIEWCACHE=0 RELEASE=1`, `make pc`, and the ARM and PC programs with `GEOM=check` (which defines `GEOM_CHECK=1`) build with no new warnings. The ARM programs with `VIEWCACHE=0` and `GEOM=check` draw `platinum` (310 frames), `mkds`, `nsmb-intro` (900 each) and more as the shipped one does; the geometry check finds 0 differences in 8 million calls.
- **Size of the calculator's program against `main`:** `.text` 2,342,384 for 2,249,324 (+93,060), `.data` unchanged, `.bss` 1,858,372 for 1,850,180 (+8,192).
- **Stack:** a `qemu` plugin checked SP at every `ldrd` / `strd` and call in seven scenes and the unit tests: no pair at a misaligned address. The calls made with SP off by four all go to assembler
  functions that call nothing further, or to libgcc's division helpers; none to C.
- **Offsets** of every structure field used in the `.S` files are `_Static_assert`ed in C.
- `build/arm-pgo/nopgo.txt` is empty at both layouts.
- **Not run on a calculator yet.**

## Things to know

- **Held-out scenes.** `heldout.txt` says not to tune against its games. The task named `zeldaph`, `sm64ds` and `acww`, so the first two were profiled and tuned for (`acww` spends no time in the
  rasterizer). `mph` and `cvdos` were not looked at and stay a check: -0.03 to 0.00 ms.
- **Bench every scene now and then, not only the ones the step touches.** Each step was measured on the 3D scenes. The losses in the others showed only in the full run, and undoing them took as
  long as several of the steps.
- **A data shift of whole 4 KB or 64 KB pages is not neutral.** The main TLB has 32 sets of two ways, chosen by the page number, the 64 KB page number or the megabyte, depending on how the address is
  mapped. A megabyte that holds an on-chip page is mapped in small pages. With the data 128 KB further on, hot parts of the heap fell into such a megabyte: `mkds-boot` had 5.8 million data
  misses of the TLB for 1.3 million, and lost 0.55 ms with the same instructions and cache misses. 2 MB further on every relation among the data is as before. What is left are the sets of the program's
  text against the data: `rockwrestler` (+2.2 ms, band 15.2), `nmap` (+0.08), `mkds-boot` (+0.06).
- **What loses a function's profile:** its start line moved (a line added above it, in a header too), a call added or changed in order, a volatile `asm`, a `static` function made extern. What does not: a constant, an
  expression without a branch, a renamed call, a section attribute, a statement added on a line that was there, an `asm` whose output is used. In the first round `r3df_raster.c` was changed only in these ways; the second
  trained the three modules it changed again.
- **`r3d_ctx` is a member of `Core`.** Two more pointers in it cost Platinum 0.1 ms. New state is in globals.
- **`make tns PGO=0` after a profiled build** needs `build/tns` removed first.
- **Run the `r3df` suite whole before a merge.** Its parts can run at once, which is faster, but only the whole run shows state that one part leaves to the next.
- `make arm-qemu CPU=noods` does not compile on `main` either (`spu.cpp`, `nds_cpu_slices`). The interpreter-only tests do.
- `tools/speed/raster_census.py` knows the palette kernel's new regions.

## Stage 0 by function

Per DS frame, before this branch. "I" / "D" = cache misses, "stall" = ms spent in them. `acww` spends no time in the rasterizer.

**platinum**

| Function | ms | k insns | CPI | I misses | D misses | I stall ms | D stall ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| `r3df_palette_band_arm` | 3.25 | 656 | 1.96 | 49 | 4,809 | 0.01 | 0.98 |
| `r3df_scan_sides` | 0.68 | 182 | 1.48 | 97 | 89 | 0.02 | 0.02 |
| `r3df_scan_frame` | 0.44 | 70 | 2.48 | 52 | 712 | 0.01 | 0.18 |
| `r3df_pal_pack_arm` | 0.40 | 98 | 1.63 | 3 | 831 | 0.00 | 0.04 |
| `r3df_pal_edge_lcd_arm` | 0.37 | 63 | 2.34 | 13 | 548 | 0.00 | 0.11 |
| `r3df_lcd_rows_flat_arm` | 0.32 | 61 | 2.06 | 3 | 478 | 0.00 | 0.06 |
| `r3df_pal_tquad_arm` | 0.30 | 55 | 2.12 | 21 | 415 | 0.01 | 0.08 |
| `r3df_scan_shapes` | 0.26 | 40 | 2.59 | 105 | 304 | 0.03 | 0.07 |
| `r3df_pal_tgen_arm` | 0.26 | 45 | 2.26 | 14 | 386 | 0.00 | 0.08 |
| `r3df_scan_profile` | 0.23 | 50 | 1.83 | 23 | 110 | 0.01 | 0.03 |
| `r3df_pal_uniform_arm` | 0.15 | 32 | 1.83 | 1 | 254 | 0.00 | 0.02 |
| `r3df_pal_general` | 0.12 | 20 | 2.47 | 31 | 197 | 0.01 | 0.05 |
| `r3df_source_hash` | 0.12 | 7 | 6.41 | 47 | 326 | 0.01 | 0.08 |
| `r3df_pal_build` | 0.11 | 8 | 5.16 | 8 | 245 | 0.00 | 0.07 |
| `r3df_pal_flip_arm` | 0.10 | 20 | 1.99 | 15 | 83 | 0.00 | 0.02 |
| `r3df_pal_lcd_band` | 0.10 | 9 | 4.27 | 14 | 235 | 0.00 | 0.06 |
| `r3df_walk_line` | 0.09 | 20 | 1.83 | 69 | 9 | 0.02 | 0.00 |
| `r3df_scan_edge` | 0.09 | 18 | 1.97 | 54 | 43 | 0.01 | 0.01 |
| the others | 0.56 | 65 | 3.36 | 180 | 732 | 0.05 | 0.18 |
| **all** | 7.95 | 1522 | 2.07 | 826 | 10,833 | 0.22 | 2.14 |

**plat-walk-long**

| Function | ms | k insns | CPI | I misses | D misses | I stall ms | D stall ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| `r3df_palette_band_arm` | 1.19 | 235 | 2.00 | 16 | 1,821 | 0.00 | 0.38 |
| `r3df_scan_sides` | 0.29 | 78 | 1.47 | 36 | 38 | 0.01 | 0.01 |
| `r3df_lcd_tokens_flat_arm` | 0.22 | 48 | 1.84 | 1 | 170 | 0.00 | 0.04 |
| `r3df_scan_frame` | 0.17 | 27 | 2.49 | 18 | 267 | 0.00 | 0.07 |
| `r3df_pal_edge_lcd_arm` | 0.15 | 25 | 2.32 | 4 | 215 | 0.00 | 0.04 |
| `r3df_pal_pack_arm` | 0.14 | 34 | 1.65 | 1 | 308 | 0.00 | 0.02 |
| `r3df_source_hash` | 0.11 | 8 | 5.86 | 23 | 325 | 0.01 | 0.08 |
| `r3df_lcd_rows_flat_arm` | 0.11 | 21 | 2.07 | 1 | 172 | 0.00 | 0.02 |
| `r3df_scan_shapes` | 0.10 | 15 | 2.77 | 53 | 121 | 0.01 | 0.03 |
| the others | 0.74 | 118 | 2.51 | 178 | 972 | 0.05 | 0.22 |
| **all** | 3.23 | 607 | 2.11 | 360 | 4,437 | 0.09 | 0.90 |

**plat-door**

| Function | ms | k insns | CPI | I misses | D misses | I stall ms | D stall ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| `r3df_palette_band_arm` | 1.64 | 331 | 1.96 | 19 | 2,413 | 0.01 | 0.48 |
| `r3df_scan_sides` | 0.18 | 46 | 1.50 | 33 | 24 | 0.01 | 0.01 |
| `r3df_pal_pack_arm` | 0.17 | 41 | 1.64 | 1 | 369 | 0.00 | 0.02 |
| `r3df_scan_frame` | 0.17 | 28 | 2.42 | 20 | 273 | 0.01 | 0.07 |
| `r3df_pal_edge_lcd_arm` | 0.15 | 24 | 2.41 | 5 | 231 | 0.00 | 0.04 |
| `r3df_lcd_rows_flat_arm` | 0.14 | 26 | 2.10 | 1 | 211 | 0.00 | 0.03 |
| `r3df_scan_profile` | 0.12 | 28 | 1.77 | 8 | 53 | 0.00 | 0.01 |
| `r3df_scan_shapes` | 0.10 | 17 | 2.37 | 33 | 106 | 0.01 | 0.02 |
| the others | 0.73 | 104 | 2.75 | 161 | 1,105 | 0.05 | 0.25 |
| **all** | 3.39 | 645 | 2.08 | 306 | 4,806 | 0.08 | 0.94 |

**mkds**

| Function | ms | k insns | CPI | I misses | D misses | I stall ms | D stall ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| `r3df_w3_lines_arm` | 8.84 | 1869 | 1.87 | 490 | 4,552 | 0.12 | 0.85 |
| `r3df_spw_white8_arm` | 5.96 | 1210 | 1.95 | 213 | 7,425 | 0.05 | 1.78 |
| `r3df_spw_white16_arm` | 4.29 | 751 | 2.27 | 151 | 6,605 | 0.04 | 1.67 |
| `r3df_w3_band_arm` | 2.80 | 513 | 2.16 | 806 | 3,657 | 0.20 | 0.83 |
| `r3df_w3_side_make_w` | 2.53 | 574 | 1.74 | 573 | 1,506 | 0.14 | 0.34 |
| `r3df_copy_cov_arm` | 2.38 | 100 | 9.43 | 18 | 6,198 | 0.01 | 1.79 |
| `r3df_frame` | 2.19 | 162 | 5.35 | 324 | 6,004 | 0.08 | 1.51 |
| `r3df_p1_w4_arm` | 2.02 | 369 | 2.17 | 56 | 2,532 | 0.01 | 0.60 |
| `r3df_frame_setup` | 1.96 | 172 | 4.52 | 35 | 5,367 | 0.01 | 1.36 |
| `r3df_p2a_o16f_arm` | 1.84 | 366 | 2.00 | 35 | 1,095 | 0.01 | 0.27 |
| `r3df_p2a_o16_arm` | 1.70 | 172 | 3.90 | 14 | 3,166 | 0.00 | 0.82 |
| `r3df_p2b_gour_arm` | 1.63 | 398 | 1.62 | 109 | 141 | 0.03 | 0.02 |
| `r3df_source_hash` | 1.47 | 147 | 3.96 | 28 | 3,810 | 0.01 | 0.90 |
| `r3df_p1_w0_arm` | 1.42 | 251 | 2.25 | 58 | 1,623 | 0.02 | 0.40 |
| `r3df_fill_words_arm` | 1.38 | 63 | 8.64 | 13 | 5 | 0.00 | 0.00 |
| `r3df_kspan_poly` | 1.16 | 131 | 3.51 | 290 | 2,321 | 0.02 | 0.61 |
| `r3df_p1_w8_arm` | 1.06 | 206 | 2.02 | 29 | 1,252 | 0.01 | 0.29 |
| `r3df_mask_w0_arm` | 0.95 | 147 | 2.57 | 20 | 1,308 | 0.01 | 0.34 |
| `r3df_p2a_o8f_arm` | 0.87 | 146 | 2.37 | 112 | 766 | 0.03 | 0.19 |
| `r3df_classify` | 0.79 | 146 | 2.13 | 31 | 917 | 0.01 | 0.23 |
| the others | 4.52 | 696 | 2.57 | 2,476 | 4,353 | 0.64 | 1.00 |
| **all** | 51.78 | 8589 | 2.39 | 5,928 | 64,644 | 1.45 | 15.81 |

**nsmb-map**

| Function | ms | k insns | CPI | I misses | D misses | I stall ms | D stall ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| `r3df_spw_white8_arm` | 10.09 | 2066 | 1.93 | 356 | 11,360 | 0.09 | 2.73 |
| `r3df_p1_w8_arm` | 7.83 | 1411 | 2.20 | 136 | 11,088 | 0.04 | 2.55 |
| `r3df_w3_lines_arm` | 7.24 | 1572 | 1.83 | 559 | 3,462 | 0.14 | 0.60 |
| `r3df_p2b_trans_arm` | 2.88 | 468 | 2.44 | 136 | 3,349 | 0.04 | 0.83 |
| `r3df_copy_cov_arm` | 2.38 | 100 | 9.42 | 25 | 6,245 | 0.01 | 1.78 |
| `r3df_fog_line` | 2.10 | 160 | 5.20 | 56 | 6,243 | 0.01 | 1.45 |
| `r3df_p2a_o8f_arm` | 2.03 | 395 | 2.03 | 82 | 1,191 | 0.02 | 0.29 |
| `r3df_w3_band_arm` | 1.71 | 299 | 2.26 | 684 | 2,477 | 0.17 | 0.54 |
| `r3df_w3_side_make_w` | 1.67 | 365 | 1.81 | 593 | 1,016 | 0.15 | 0.23 |
| `r3df_p2a_t8f_arm` | 1.41 | 262 | 2.14 | 83 | 1,041 | 0.02 | 0.25 |
| `r3df_frame` | 1.41 | 103 | 5.44 | 388 | 3,725 | 0.10 | 0.94 |
| `r3df_fill_words_arm` | 1.38 | 63 | 8.65 | 14 | 4 | 0.00 | 0.00 |
| `r3df_p2a_o16f_arm` | 1.04 | 205 | 2.00 | 11 | 647 | 0.00 | 0.16 |
| `r3df_frame_setup` | 1.03 | 93 | 4.39 | 34 | 2,745 | 0.01 | 0.70 |
| `r3df_p2b_gour_arm` | 1.00 | 243 | 1.63 | 86 | 57 | 0.02 | 0.01 |
| `r3df_kspan_poly` | 0.80 | 84 | 3.78 | 308 | 1,678 | 0.02 | 0.43 |
| `r3df_p2a_o8_arm` | 0.78 | 101 | 3.05 | 72 | 912 | 0.02 | 0.23 |
| `r3df_build_mod_lut` | 0.72 | 132 | 2.18 | 75 | 863 | 0.02 | 0.21 |
| the others | 5.41 | 771 | 2.78 | 2,481 | 6,704 | 0.65 | 1.54 |
| **all** | 52.94 | 8892 | 2.36 | 6,215 | 64,839 | 1.54 | 15.48 |

**nsmb-intro**

| Function | ms | k insns | CPI | I misses | D misses | I stall ms | D stall ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| `r3df_small_poly` | 5.84 | 1523 | 1.52 | 907 | 1,354 | 0.23 | 0.24 |
| `r3df_frame` | 3.13 | 206 | 6.00 | 226 | 9,253 | 0.06 | 2.32 |
| `r3df_frame_setup` | 3.08 | 291 | 4.19 | 34 | 8,099 | 0.01 | 2.07 |
| `r3df_sp_vals` | 2.92 | 744 | 1.55 | 41 | 709 | 0.01 | 0.17 |
| `r3df_sp_ilin` | 2.02 | 391 | 2.05 | 153 | 91 | 0.04 | 0.00 |
| `r3df_side_make` | 1.95 | 451 | 1.71 | 522 | 802 | 0.13 | 0.18 |
| `r3df_p2a_t8f_arm` | 1.72 | 300 | 2.27 | 29 | 1,600 | 0.01 | 0.40 |
| `r3df_p2b_trans_arm` | 1.66 | 266 | 2.47 | 102 | 1,928 | 0.03 | 0.49 |
| `r3df_kspan_poly` | 1.61 | 199 | 3.22 | 480 | 3,012 | 0.03 | 0.77 |
| `r3df_k_trans_8l_f` | 1.56 | 288 | 2.15 | 364 | 1,849 | 0.09 | 0.43 |
| `r3df_band_poly` | 1.20 | 203 | 2.34 | 1,235 | 1,748 | 0.31 | 0.20 |
| `r3df_classify` | 1.04 | 239 | 1.72 | 34 | 539 | 0.01 | 0.14 |
| `r3df_walk_init` | 1.02 | 91 | 4.46 | 425 | 2,123 | 0.12 | 0.54 |
| `r3df_build_mod_lut` | 1.02 | 210 | 1.93 | 42 | 915 | 0.01 | 0.23 |
| `r3df_tex_get` | 0.96 | 112 | 3.42 | 19 | 2,012 | 0.00 | 0.49 |
| `r3df_k_gour_16l_f` | 0.95 | 189 | 1.99 | 159 | 721 | 0.04 | 0.18 |
| the others | 7.69 | 1033 | 2.95 | 2,989 | 9,527 | 0.78 | 2.38 |
| **all** | 39.38 | 6734 | 2.32 | 7,789 | 46,311 | 1.91 | 11.23 |

**nsmb**

| Function | ms | k insns | CPI | I misses | D misses | I stall ms | D stall ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| `r3df_small_poly` | 0.92 | 239 | 1.53 | 165 | 214 | 0.04 | 0.04 |
| `r3df_sp_vals` | 0.49 | 124 | 1.55 | 15 | 105 | 0.00 | 0.03 |
| `r3df_frame_setup` | 0.43 | 40 | 4.24 | 32 | 1,082 | 0.01 | 0.28 |
| `r3df_sp_ilin` | 0.40 | 80 | 1.96 | 20 | 16 | 0.01 | 0.00 |
| `r3df_frame` | 0.39 | 34 | 4.49 | 119 | 910 | 0.03 | 0.23 |
| `r3df_side_make` | 0.31 | 74 | 1.64 | 58 | 105 | 0.01 | 0.03 |
| `r3df_kspan_poly` | 0.22 | 28 | 3.16 | 63 | 418 | 0.00 | 0.11 |
| `r3df_sp_x` | 0.17 | 35 | 1.95 | 24 | 10 | 0.01 | 0.00 |
| `r3df_k_gour_8l` | 0.16 | 30 | 2.10 | 43 | 136 | 0.01 | 0.03 |
| `r3df_classify` | 0.14 | 32 | 1.77 | 19 | 68 | 0.00 | 0.02 |
| `r3df_walk_init` | 0.14 | 12 | 4.56 | 51 | 295 | 0.01 | 0.08 |
| the others | 0.90 | 94 | 3.78 | 477 | 1,448 | 0.13 | 0.36 |
| **all** | 4.67 | 823 | 2.25 | 1,109 | 4,832 | 0.28 | 1.20 |

**zeldaph**

| Function | ms | k insns | CPI | I misses | D misses | I stall ms | D stall ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| `r3df_p2a_o16f_arm` | 10.70 | 2124 | 2.00 | 68 | 6,345 | 0.02 | 1.57 |
| `r3df_p1_w4_arm` | 8.78 | 1735 | 2.00 | 53 | 10,923 | 0.01 | 2.50 |
| `r3df_k_generic` | 5.34 | 1354 | 1.56 | 300 | 1,207 | 0.08 | 0.28 |
| `r3df_w3_lines_arm` | 5.13 | 1060 | 1.92 | 359 | 3,400 | 0.09 | 0.54 |
| `r3df_p2b_trans_arm` | 4.65 | 798 | 2.31 | 57 | 4,717 | 0.02 | 1.18 |
| `r3df_spw_white16_arm` | 3.17 | 561 | 2.24 | 96 | 4,845 | 0.02 | 1.19 |
| `r3df_edge_mark_arm` | 2.49 | 232 | 4.24 | 45 | 6,554 | 0.01 | 1.59 |
| `r3df_p2a_t8f_arm` | 2.44 | 491 | 1.97 | 32 | 1,222 | 0.01 | 0.30 |
| `r3df_k_gour_16w_f` | 2.23 | 491 | 1.80 | 111 | 1,788 | 0.03 | 0.42 |
| `r3df_copy_cov_arm` | 2.21 | 100 | 8.76 | 39 | 5,636 | 0.01 | 1.61 |
| `r3df_fog_line` | 1.83 | 386 | 1.88 | 87 | 1,536 | 0.02 | 0.37 |
| `r3df_p2b_gour_arm` | 1.61 | 402 | 1.59 | 30 | 118 | 0.01 | 0.02 |
| `r3df_p2b_white_arm` | 1.48 | 329 | 1.78 | 11 | 217 | 0.00 | 0.05 |
| `r3df_fill_words_arm` | 1.38 | 63 | 8.65 | 16 | 2 | 0.00 | 0.00 |
| `r3df_p2a_t8_arm` | 1.13 | 140 | 3.20 | 12 | 1,286 | 0.00 | 0.33 |
| the others | 7.69 | 1016 | 3.00 | 2,946 | 12,785 | 0.75 | 3.08 |
| **all** | 62.28 | 11282 | 2.19 | 4,294 | 62,615 | 1.09 | 15.04 |

**sm64ds**

| Function | ms | k insns | CPI | I misses | D misses | I stall ms | D stall ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| `r3df_tex_get` | 13.70 | 2149 | 2.53 | 74 | 18,537 | 0.02 | 5.20 |
| `r3df_k_generic` | 13.33 | 3134 | 1.68 | 156 | 3,818 | 0.04 | 0.83 |
| `r3df_tex_read_vram` | 11.59 | 2392 | 1.92 | 75 | 851 | 0.02 | 0.23 |
| `r3df_block_colors` | 8.93 | 2238 | 1.58 | 55 | 576 | 0.01 | 0.15 |
| `r3df_p1_w4_arm` | 3.28 | 639 | 2.03 | 11 | 4,043 | 0.00 | 0.95 |
| `r3df_p2b_gour_arm` | 2.89 | 736 | 1.56 | 27 | 131 | 0.01 | 0.02 |
| `r3df_w3_lines_arm` | 2.49 | 497 | 1.99 | 196 | 1,979 | 0.05 | 0.37 |
| `r3df_p2a_o8_arm` | 1.34 | 207 | 2.56 | 23 | 988 | 0.01 | 0.25 |
| `r3df_p2a_o8f_arm` | 1.26 | 243 | 2.05 | 14 | 811 | 0.00 | 0.20 |
| `r3df_copy_cov_arm` | 1.20 | 50 | 9.44 | 8 | 3,110 | 0.00 | 0.90 |
| `r3df_fill_words_arm` | 0.69 | 32 | 8.64 | 5 | 1 | 0.00 | 0.00 |
| the others | 4.28 | 617 | 2.75 | 1,272 | 6,192 | 0.32 | 1.50 |
| **all** | 64.99 | 12934 | 1.99 | 1,954 | 41,068 | 0.50 | 10.60 |

## Reproduce

```
. "$NSPIRE_TOOLS"
make test SUITE=r3df,r3df_homebrew,out565 PGO=1 RELEASE=1
make test-games SUITE=r3df_games PGO=1 RELEASE=1
make tns PGO=1 RELEASE=1 && make test SUITE=tns_link PGO=1 RELEASE=1
rm -r build/tns && make tns PGO=0 RELEASE=1 && make test SUITE=tns_link PGO=0 RELEASE=1

# the table: in main's tree and in this one, one seed after the other. t1.txt: the lines platinum and plat-walk-long
# of games.txt as platinum-t1 and plat-walk-long-t1 with turn=1 at the end
ENGINE=core PGO=1 LAYOUT_SEED=0 JOBS=4 \
  SCENES="tools/speed/games.txt tools/speed/boot.txt tools/speed/scenes.txt tools/speed/heldout.txt t1.txt" \
  tools/speed/bench.sh w23-s0

# a step alone: the same bench on its commit and on the one before
# exactness: each run folder's game_test under qemu-arm with its args.guest, shown=both hash=565 savestate=N:FILE wav=FILE
```
