---
id: EXP-0114
title: "ARM kernels for the vertex, the polygon, the projection, lighting and the two command loops"
status: kept
area: geom
date: 2026-12-25
branch: geom-w12
bar: beats the noise band at two layouts, no scene slower beyond its band (missed on minecraftds), every picture, sound and save state exact
predicted: "platinum 0.4-0.8 ms, mkds 2.5-4.5 ms (W1.2)"
result: "layouts 0 / 1: mkds -3.98 / -3.63 ms, nsmb-intro -7.09 / -6.31, nsmb-intro2 -3.53 / -3.27, nsmb-map -1.59 / -1.35, nsmb -0.71 / -0.70, platinum -0.34 / -0.29 (light frames -0.55, below the prediction), plat-door -0.26 / -0.21, plat-walk-long -0.22 / -0.16"
---

Roadmap W1.2. The geometry engine's hot handlers are now ARMv5TE assembler (`src/video/geom/geom_arm.cpp`). On by default;
headless `geomarm=0` runs the C++ bodies.

## Design

- **Six kernels:** `normalCmd` (one light), `addVertex`, `addPolygon` with its inside / outside / cull tests,
  `processVertices`, the packed-word loop `directFast` (what MKDS runs), and `geom_replay_hot`, which runs the common commands
  of a recording for `replay` and `replayDlRange`. The loops have the vertex, lighting, colour and texture handlers in line.
- **The C++ bodies stay.** Each is a weak symbol that the kernel's definition replaces at link time. A kernel does the usual
  case and calls the C++ body (`geom_c_*`) for every other one, before it has written anything, so no rule is written twice.
- **16-bit multiplies without packing.** Once a range check has passed, the low half of a 32-bit matrix entry is the entry, so
  `SMLAxy` reads the matrix where it is. `geom_arm_data` remembers which engine's matrix was checked; every writer of the
  light, direction or clip state marks it stale (`GEOM_*_STALE`). Platinum's clip matrices never fit and take the `SMLAL` path.
- **Struct offsets** come from `offsetof`, passed as operands of the asm statement, so `GEOM=check` builds work unchanged.
- **The profile stays valid.** `pgo/gpu_3d.gcda` depends on each function's branches and its first line. The edits to
  `gpu_3d.cpp` add only straight-line statements on existing lines, and code at the end of the file. `nopgo.txt` is empty.

## Speed

Model ms a frame, shipped settings, `PGO=1`, `main` at `4a11d20`, `LAYOUT_SEED` 0 / 1:

| Scene | main | new | change | band |
|---|---:|---:|---:|---:|
| mkds | 100.662 / 100.755 | 96.679 / 97.125 | **-3.98 / -3.63** | 0.36 |
| nsmb-intro | 106.815 / 106.668 | 99.729 / 100.362 | **-7.09 / -6.31** | 0.51 |
| nsmb-intro2 | 55.076 / 55.126 | 51.542 / 51.858 | **-3.53 / -3.27** | 0.19 |
| nsmb-map | 95.111 / 95.394 | 93.517 / 94.048 | **-1.59 / -1.35** | 0.30 |
| nsmb | 25.676 / 25.747 | 24.968 / 25.049 | **-0.71 / -0.70** | 0.16 |
| platinum | 24.220 / 24.226 | 23.881 / 23.937 | **-0.34 / -0.29** | 0.09 |
| plat-door | 15.052 / 15.074 | 14.792 / 14.860 | **-0.26 / -0.21** | 0.07 |
| plat-walk-long | 17.961 / 17.960 | 17.744 / 17.799 | **-0.22 / -0.16** | 0.08 |
| plat-bag | 8.342 / 8.322 | 8.367 / 8.366 | +0.03 / +0.04 | 0.03 |
| mkds-menu-L3 | 11.407 / 11.423 | 11.395 / 11.417 | -0.01 / -0.01 | 0.05 |
| mkds-boot | 16.876 / 16.940 | 17.073 / 16.763 | +0.20 / -0.18 | 0.31 |
| nsmb-boot | 33.205 / 33.223 | 31.762 / 31.901 | **-1.44 / -1.32** | 0.08 |
| platinum-boot | 13.123 / 13.127 | 13.204 / 13.174 | +0.08 / +0.05 | 0.43 |
| zeldaph | 140.729 / 141.461 | 137.431 / 138.762 | **-3.30 / -2.70** | 0.74 |
| mph | 47.919 / 48.088 | 48.061 / 47.733 | +0.14 / -0.36 | 0.27 |
| sm64ds | 90.292 / 93.028 | 90.101 / 93.070 | -0.19 / +0.04 | 2.94 |
| cvdos | 38.830 / 38.925 | 38.694 / 38.688 | -0.14 / -0.24 | 0.21 |
| acww | 67.685 / 67.464 | 67.418 / 67.612 | -0.27 / +0.15 | 0.36 |
| jamclown | 110.944 / 111.051 | 108.365 / 109.048 | -2.58 / -2.00 | 0.43 |
| delve | 91.739 / 92.008 | 90.987 / 91.799 | -0.75 / -0.21 | 0.37 |
| speedtrap | 35.995 / 36.378 | 36.298 / 36.386 | +0.30 / +0.01 | 0.33 |
| spirits_ds | 12.131 / 12.135 | 12.121 / 12.158 | -0.01 / +0.02 | 0.05 |
| traffic_escape | 14.764 / 14.759 | 14.760 / 14.809 | -0.00 / +0.05 | 0.05 |
| minecraftds | 36.830 / 37.153 | 36.989 / 37.568 | +0.16 / +0.41 | 0.11 |
| nmap | 16.865 / 17.174 | 17.250 / 17.875 | +0.39 / +0.70 | 0.60 |
| rockwrestler | 123.043 / 122.467 | 148.275 / 122.042 | +25.23 / -0.42 | 15.18 |

Nothing here has been timed on a calculator.

**Two homebrew scenes are slower.** Over five layouts (`LAYOUT_SEED` 0-4) `minecraftds` goes from a mean of 37.07 to 37.42 ms (+0.34, 0.9 %,
band 0.11) and `nmap` from 17.13 to 17.68 (+0.55, 3.2 %, band 0.60), each at every layout. The geometry itself is a little
faster in both; the rest of the program misses the caches more. In `minecraftds` part of it is `mtxPopCmd` (787 calls a frame),
whose matrix stacks now share the data cache with the kernels' tables. A second arrangement of the hot stretch, which kept
`main`'s addresses, gave `nmap` 0.1-0.4 ms back, `minecraftds` nothing, and cost `platinum` 0.12-0.17 ms: not kept.

**`rockwrestler` at layout 0 (+25 ms) is a cache collision**, not work: both builds run the same number of instructions a frame, the
five-layout medians are 123.0 and 122.3, and `main` has the same kind of jump at layout 4 (135.7).

**`plat-bag` is 0.03 / 0.04 ms slower, at or just past its 0.03 band.** It draws no 3D, and its instruction and miss counts are
those of `main`. The program is about 10 KB larger, so its heap starts 12 KB higher. `main` with the same number of unused
bytes added measures 0.00 / +0.05 ms on this scene, so the size alone explains it. `noise.txt` varies the link order only, not
the size.

## Stage 0: where Platinum's geometry is

Split at 3.5 M host instructions, the `platinum` window has 174 light and 125 heavy frames. The geometry runs in the light ones:
they went from 9.95 to 9.40 ms (**-0.55**), the heavy ones from 44.09 to 44.04. This is why the frame average moves only 0.3 ms.

- `dlCloseOpen` (CPI 16-18) runs about 16 times a frame. Its stalls are cold instruction and data misses, 0.07 ms in all.
- `lazyRun` (0.30 ms) stalls on reading the commands and on writing the log, once a word; `tryDlRef` (0.11 ms) on its entry
  and table lookups. Neither has one spot to fix, and they were left alone.

## Lazy lighting (EXP-0074): not built

In the `GEOMS0=1` probe 53 % of MKDS's lit normals reach no drawn vertex. The lighting handler now costs 0.99 ms a frame there, so skipping
those could save at most 0.52 ms, before the cost of keeping a pending normal for each of about 8,500 vertices. What would
remain is close to MKDS's 0.36 ms band.

## Exactness

- `GEOM=check` on ARM (NooDS's geometry compared after every call), six game windows, about 7.7 million calls: 0 differences.
- `geomarm=1` against `0`, six game windows: frame output, pictures, sound and two save states each are identical.
- All 52 bench runs (26 scenes, two layouts) match the PC build's pictures.
- Suites `geom`, `geom_sa`, `gx_direct`, `gx_dma`, `dl_cache`, `dl_watch`, `exact_div`, `tns_link`: 0 failures.

## Things to know

- **Inlining moves other code.** With the replaced bodies out of the way GCC inlined `skipCommand` into `runCommandsSkip`. The
  code after it moved by 512 bytes and `cvdos` got 0.6 ms slower, though it hardly runs these kernels. `GEOM_NOINLINE` keeps
  the old shape, and a pad in `pgo/hot_tns.ld` keeps the handlers after `directFast` where they were.
- **Vertex coordinates can exceed 16 bits** (`VTX_DIFF` adds without wrapping); the vertex kernel checks and falls back.
- **Do not run another `make` in a tree while a seeded bench builds.** It rewrites `build/arm-qemu/layout.txt`, and the next bench
  can then reuse the wrong layout. One run here was mislabelled that way; comparing the binaries' checksums showed it.
- Size: about 8 KB of code and constants and 2.2 KB of data (two 256-entry jump tables), no `.bss`.
- `tools/bench/bench.mk`'s `geombench` does not compile on `main` either; its source list was updated but could not be tried.
- `tools/geom/skimcmp.sh` with `ARM=1` compiles again with the project's 32-bit type flags; it was not run on dumps.
