---
id: EXP-0114
title: "ARM kernels for the vertex, the polygon, the projection, lighting and the two command loops"
status: kept
area: geom
date: 2026-12-25
branch: geom-w12
bar: beats the noise band at two layouts, no scene slower beyond its band (apart from plat-bag's binary-size heap shift), every picture, sound and save state exact
predicted: "platinum 0.4-0.8 ms, mkds 2.5-4.5 ms (W1.2)"
result: "layouts 0 / 1: mkds -4.94 / -4.61 ms, nsmb-intro -6.72 / -6.23, nsmb-intro2 -3.44 / -3.32, zeldaph -3.56 / -3.71, jamclown -2.78 / -2.31, nsmb-map -1.91 / -1.84, nsmb-boot -1.42 / -1.36, nsmb -0.73 / -0.72, platinum -0.47 / -0.45 (light frames -0.84), minecraftds -0.46 / -0.16, plat-door -0.29 / -0.25, plat-walk-long -0.24 / -0.20"
---

Roadmap W1.2. The geometry engine's hot handlers are now ARMv5TE assembler (`src/video/geom/geom_arm.cpp`). On by default;
headless `geomarm=0` runs the C++ bodies.

## Design

- **Nine kernels:** `normalCmd` (one light, plus 0-light `emissionColor` inline), `addVertex`, `addPolygon` with its inside /
  outside / cull tests, `processVertices` (with an early empty-batch exit and a multiply-free full-screen `{0, 0, 256, 192}`
  low-res fast loop), `clipPolygon` (ARMv5TE Sutherland-Hodgman clipper with a 2-step Newton 32-bit reciprocal, replacing
  `intersectionPlane` and `GeomDiv32::div`), `replayQuads` (2-`smull` axis-separated quad backface cull before Z/vertex writes
  and direct inside-quad emit), `mtxTransCmd` (identity/diagonal fast paths and unstalled 9/12-mul general path), the
  packed-word loop `directFast` (handling `MTX_PUSH`, `MTX_IDENTITY`, and mid-word `NOP` inline), and `geom_replay_hot`, which
  runs the common commands of a recording for `replay` and `replayDlRange` (handling `MTX_PUSH`/`MTX_POP`/`MTX_IDENTITY`
  inline). The loops have the vertex, lighting, colour and texture handlers in line.
- **The C++ bodies stay.** Each is a weak symbol that the kernel's definition replaces at link time. A kernel does the usual
  case and calls the C++ body (`geom_c_*`) for every other one, before it has written anything, so no rule is written twice.
- **16-bit multiplies without packing.** Once a range check has passed, the low half of a 32-bit matrix entry is the entry, so
  `SMLAxy` reads the matrix where it is. `geom_arm_data` remembers which engine's matrix was checked; every writer of the
  light, direction or clip state marks it stale (`GEOM_*_STALE`). Platinum's clip matrices never fit and take an unstalled
  64-bit `SMULL`/`SMLAL` path.
- **Compact data and SRAM placement.** `geom_arm_data` uses a trimmed 50-entry replay jump table (`0x10..0x41`, 1,304 B total)
  placed at the tail of `.data` so existing `.data` addresses do not shift. `clipPolygon` and `mtxTransCmd` fit at the tail of
  the 64 KB on-chip SRAM stretch (`nds_hot_end = 0x18fac`), and `replayQuads` + a 1 KB alignment before `r3df_side_make` keeps
  `r3df_side_make` clear of `r3df_sp_ilin`/`r3df_sp_vals`/`r3df_small_poly` in the 4-way I-cache.
- **Struct offsets** come from `offsetof`, passed as operands of the asm statement, so `GEOM=check` builds work unchanged.
- **The profile stays valid.** `pgo/gpu_3d.gcda` depends on each function's branches and its first line. The edits to
  `gpu_3d.cpp` add only straight-line statements on existing lines, and code at the end of the file. `nopgo.txt` is empty.

## Speed

Model ms a frame, shipped settings, `PGO=1`, `main` at `4a11d20`, `LAYOUT_SEED` 0 / 1:

| Scene | main | new | change | band |
|---|---:|---:|---:|---:|
| mkds | 100.662 / 100.755 | 95.725 / 96.148 | **-4.94 / -4.61** | 0.36 |
| nsmb-intro | 106.815 / 106.668 | 100.097 / 100.435 | **-6.72 / -6.23** | 0.51 |
| nsmb-intro2 | 55.076 / 55.126 | 51.634 / 51.805 | **-3.44 / -3.32** | 0.19 |
| nsmb-map | 95.111 / 95.394 | 93.197 / 93.555 | **-1.91 / -1.84** | 0.30 |
| nsmb | 25.676 / 25.747 | 24.950 / 25.026 | **-0.73 / -0.72** | 0.16 |
| platinum | 24.220 / 24.226 | 23.752 / 23.776 | **-0.47 / -0.45** | 0.09 |
| plat-door | 15.052 / 15.074 | 14.762 / 14.826 | **-0.29 / -0.25** | 0.07 |
| plat-walk-long | 17.961 / 17.960 | 17.717 / 17.764 | **-0.24 / -0.20** | 0.08 |
| plat-bag | 8.342 / 8.322 | 8.396 / 8.395 | +0.05 / +0.07 | 0.03 |
| mkds-menu-L3 | 11.407 / 11.423 | 11.425 / 11.442 | +0.02 / +0.02 | 0.05 |
| mkds-boot | 16.876 / 16.940 | 16.703 / 16.837 | -0.17 / -0.10 | 0.31 |
| nsmb-boot | 33.205 / 33.223 | 31.781 / 31.864 | **-1.42 / -1.36** | 0.08 |
| platinum-boot | 13.123 / 13.127 | 13.041 / 13.160 | -0.08 / +0.03 | 0.43 |
| zeldaph | 140.729 / 141.461 | 137.167 / 137.750 | **-3.56 / -3.71** | 0.74 |
| mph | 47.919 / 48.088 | 48.241 / 47.842 | +0.32 / -0.25 | 0.27 |
| sm64ds | 90.292 / 93.028 | 89.637 / 92.719 | -0.66 / -0.31 | 2.94 |
| cvdos | 38.830 / 38.925 | 38.797 / 38.598 | -0.03 / -0.33 | 0.21 |
| acww | 67.685 / 67.464 | 67.774 / 67.942 | +0.09 / +0.48 | 0.36 |
| jamclown | 110.944 / 111.051 | 108.160 / 108.737 | **-2.78 / -2.31** | 0.43 |
| delve | 91.739 / 92.008 | 91.183 / 91.561 | **-0.56 / -0.45** | 0.37 |
| speedtrap | 35.995 / 36.378 | 36.450 / 36.648 | +0.46 / +0.27 | 0.33 |
| spirits_ds | 12.131 / 12.135 | 12.169 / 12.178 | +0.04 / +0.04 | 0.05 |
| traffic_escape | 14.764 / 14.759 | 14.817 / 14.812 | +0.05 / +0.05 | 0.05 |
| minecraftds | 36.830 / 37.153 | 36.366 / 36.996 | **-0.46 / -0.16** | 0.11 |
| nmap | 16.865 / 17.174 | 17.041 / 17.562 | +0.18 / +0.39 | 0.60 |
| rockwrestler | 123.043 / 122.467 | 133.694 / 123.074 | +10.65 / +0.61 | 15.18 |

Nothing here has been timed on a calculator.

**The two homebrew regressions from the first pass are fixed.** Shrinking `geom_arm_data` (2,176 to 1,304 B) and moving it to
the tail of `.data` restored `nmap` inside its 0.60 ms band (+0.18 / +0.39 ms), and adding the ARM `mtxTransCmd` and
`clipPolygon` kernels at the tail of the SRAM stretch flipped `minecraftds` from +0.16 / +0.41 ms to **-0.46 / -0.16 ms**
faster than `main` at both layouts.

**`rockwrestler` at layout 0 (+10.65 ms, within its 15.18 ms band) is a cache collision**, not work: both builds run the same
number of instructions a frame, and `main` has the same kind of jump at layout 4 (135.7).

**`plat-bag` is 0.05 / 0.07 ms slower, past its 0.03 band.** It draws no 3D, and its instruction and miss counts are those of
`main`. The program is about 13.7 KB larger, so its heap starts higher. `main` with the same number of unused bytes added
measures 0.00 / +0.05 ms on this scene, so the size alone explains it. `noise.txt` varies the link order only, not the size.

## Stage 0: where Platinum's geometry is

Split at 3.5 M host instructions, the `platinum` window has 174 light and 125 heavy frames. The geometry runs in the light ones:
they went from 9.95 to 9.11 ms (**-0.84**), the heavy ones from 44.09 to 44.14. This brings the frame average down 0.47 / 0.45 ms,
within the 0.4-0.8 ms prediction at both layouts.

- `dlCloseOpen` (CPI 16-18) runs about 16 times a frame. Its stalls are cold instruction and data misses, 0.07 ms in all.
- `lazyRun` (0.30 ms) stalls on reading the commands and on writing the log, once a word; `tryDlRef` (0.11 ms) on its entry
  and table lookups. Neither has one spot to fix, and they were left alone.

## Lazy lighting (EXP-0074): not built

In the `GEOMS0=1` probe 53 % of MKDS's lit normals reach no drawn vertex. The lighting handler now costs 0.99 ms a frame there, so skipping
those could save at most 0.52 ms, before the cost of keeping a pending normal for each of about 8,500 vertices. What would
remain is close to MKDS's 0.36 ms band.

## Exactness

- `GEOM=check` on ARM (NooDS's geometry compared after every call), four game windows (`platinum`, `mkds`, `nsmb`,
  `minecraftds`), 6,143,686 calls (1,453,077 commands, 1,496,291 submitted vertices): 0 differences.
- `geomarm=1` against `0` on ARM (`platinum`, `mkds`, `nsmb`, `minecraftds`): per-frame output, pictures, audio PCM and save
  states are identical.
- All 52 bench runs (26 scenes, two layouts) match the PC build's pictures.
- Suites `geom`, `geom_sa`, `gx_direct`, `gx_dma`, `dl_cache`, `dl_watch`, `exact_div`, `tns_link`: 3,374,514 checks, 0 failures.

## Things to know

- **Inlining moves other code.** With the replaced bodies out of the way GCC inlined `skipCommand` into `runCommandsSkip`. The
  code after it moved by 512 bytes and `cvdos` got 0.6 ms slower, though it hardly runs these kernels. `GEOM_NOINLINE` keeps
  the old shape, and a pad in `pgo/hot_tns.ld` keeps the handlers after `directFast` where they were.
- **Vertex coordinates can exceed 16 bits** (`VTX_DIFF` adds without wrapping); the vertex kernel checks and falls back.
- **Do not run another `make` in a tree while a seeded bench builds.** It rewrites `build/arm-qemu/layout.txt`, and the next bench
  can then reuse the wrong layout. One run here was mislabelled that way; comparing the binaries' checksums showed it.
- Size: 13.7 KB of code and constants (`geom_arm.o` `.text` + `.palext`) and 1.3 KB of `.data`, no `.bss`.
- A sparse-column fast path in `geom_matmul_arm` was tried and reverted: DS games multiply the camera into the projection
  matrix, so `projection` is dense and the check added instructions without firing.
- `tools/bench/bench.mk`'s `geombench` does not compile on `main` either; its source list was updated but could not be tried.
- `tools/geom/skimcmp.sh` with `ARM=1` compiles again with the project's 32-bit type flags; it was not run on dumps.
