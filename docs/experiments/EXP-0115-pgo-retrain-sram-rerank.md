---
id: EXP-0115
title: "Profile expanded and retrained (31 paired modules) and on-chip code re-ranked on Platinum, NSMB and MKDS"
status: kept
area: sram
date: 2026-12-25
branch: pgo-sram-rerank
bar: no scene slower beyond its noise band at two layouts, every picture exact, no byte pads, empty nopgo.txt, both PGO=0 and PGO=1 stretches <= 0x10000
result: "layouts 0 / 1: platinum -0.34 / -0.37 ms (turn=1 -0.29 / -0.32), plat-walk-long -0.32 / -0.36 (turn=1 -0.26 / -0.30), mkds -0.85 / -1.05, nsmb -0.17 / -0.19, nsmb-map -0.84 / -0.99, nsmb-intro -2.13 / -2.33, delve -1.55 / -2.70, cvdos -1.34 / -1.13, jamclown -1.40 / -2.30; none of 28 scenes slower past its band; 31 paired PGO modules (adding r3df_raster, interp_glue, v35_codec, r3df_lcd, g2d_lcd, geom_arm, hle_arm7, cartridge, scan_join); PGO=0 0xf98c and PGO=1 0xfbe8 of 0x10000 (1,048 B spare, plus stale-profile fallback); all byte pads gone"
---

The roadmap's step between W1.2 and Wave 2. The paired PGO set is expanded from 21 to 31 modules (adding `r3df_raster`,
`interp_glue`, `v35_codec`, `r3df_lcd`, `g2d_lcd`, `geom_arm`, `hle_arm7`, `cartridge`, and `scan_join`) and trained on both
`turn=0` and `turn=1` plus `plat-walk-long`; the 64 KB hot stretch is re-ranked on three games and kept strictly within `0x10000`
for both `PGO=0` and `PGO=1`; and the hand-made byte pads are replaced by rules that survive the next export.

## Results

Model ms a frame, shipped settings, `PGO=1`, `main` at `0aaf89f`, `LAYOUT_SEED` 0 / 1. Bold: past the scene's band.

| Scene | main | new | layout 0 | layout 1 | band |
|---|---:|---:|---:|---:|---:|
| mkds | 95.725 / 96.148 | 94.880 / 95.102 | **-0.845** | **-1.046** | 0.363 |
| nsmb | 24.950 / 25.026 | 24.781 / 24.837 | **-0.169** | **-0.189** | 0.156 |
| platinum | 23.752 / 23.776 | 23.414 / 23.406 | **-0.338** | **-0.370** | 0.086 |
| plat-walk-long | 17.717 / 17.764 | 17.398 / 17.408 | **-0.319** | **-0.356** | 0.077 |
| nsmb-map | 93.197 / 93.555 | 92.356 / 92.567 | **-0.841** | **-0.988** | 0.301 |
| mkds-menu-L3 | 11.425 / 11.442 | 11.408 / 11.415 | -0.017 | -0.027 | 0.050 |
| plat-bag | 8.396 / 8.395 | 8.196 / 8.191 | **-0.200** | **-0.204** | 0.030 |
| plat-door | 14.762 / 14.826 | 14.598 / 14.612 | **-0.164** | **-0.214** | 0.074 |
| nsmb-intro | 100.097 / 100.435 | 97.965 / 98.101 | **-2.132** | **-2.334** | 0.512 |
| nsmb-intro2 | 51.634 / 51.805 | 50.622 / 50.776 | **-1.012** | **-1.029** | 0.190 |
| mkds-boot | 16.703 / 16.837 | 16.821 / 16.941 | +0.118 | +0.104 | 0.309 |
| nsmb-boot | 31.781 / 31.864 | 31.453 / 31.553 | **-0.328** | **-0.311** | 0.079 |
| platinum-boot | 13.041 / 13.160 | 13.149 / 13.194 | +0.108 | +0.034 | 0.428 |
| rockwrestler | 133.694 / 123.074 | 124.940 / 126.041 | -8.754 | +2.967 | 15.180 |
| jamclown | 108.160 / 108.737 | 106.765 / 106.433 | **-1.395** | **-2.304** | 0.431 |
| delve | 91.183 / 91.561 | 89.637 / 88.859 | **-1.546** | **-2.702** | 0.367 |
| spirits_ds | 12.169 / 12.178 | 12.066 / 12.055 | **-0.103** | **-0.123** | 0.050 |
| speedtrap | 36.450 / 36.648 | 36.518 / 36.095 | +0.068 | **-0.553** | 0.325 |
| nmap | 17.041 / 17.562 | 16.920 / 16.507 | -0.121 | **-1.055** | 0.602 |
| minecraftds | 36.366 / 36.996 | 35.642 / 35.699 | **-0.724** | **-1.297** | 0.109 |
| traffic_escape | 14.817 / 14.812 | 14.498 / 14.506 | **-0.319** | **-0.306** | 0.053 |
| cvdos | 38.797 / 38.598 | 37.454 / 37.465 | **-1.343** | **-1.133** | 0.209 |
| zeldaph | 137.167 / 137.750 | 136.470 / 136.624 | -0.697 | **-1.126** | 0.742 |
| mph | 48.241 / 47.842 | 48.154 / 47.772 | -0.087 | -0.070 | 0.272 |
| sm64ds | 89.637 / 92.719 | 89.350 / 92.263 | -0.287 | -0.456 | 2.943 |
| acww | 67.774 / 67.942 | 67.752 / 67.734 | -0.022 | -0.208 | 0.359 |
| platinum, `turn=1` | 25.119 / 25.141 | 24.830 / 24.821 | **-0.289** | **-0.320** | 0.086 |
| plat-walk-long, `turn=1` | 19.149 / 19.199 | 18.890 / 18.898 | **-0.259** | **-0.301** | 0.077 |

Nothing here has been timed on a calculator.

## What changed

- **Expanded paired PGO (21 -> 31 modules) and training scenes.** Added `r3df_raster`, `interp_glue`, `v35_codec`, `r3df_lcd`,
  `g2d_lcd`, `geom_arm`, `hle_arm7`, `cartridge`, and `scan_join` to `tools/calib/pgo.py` `PAIRED`. `r3df_raster.c` and
  `interp_glue.cpp` gain `-DNDS_TNS_PARITY` on the calibration and `arm-pgo` builds to exclude test-only hooks (`W3_C`,
  `r3df_test_small`, `blk_test_*`) and match the `_TINSPIRE` object code instruction-for-instruction (verified by
  `test_pgo.py` `Paired.test_pair`). `BlkGlue::page_ptr` and `BlkGlue::tracked` are marked `always_inline` so `LIMIT`'s
  inlining cap does not emit out-of-line calls inside `tlb_compute`. Training runs now cover `platinum` (`turn=1`),
  `plat-walk-long` (`turn=0`, view-cache hits), `nsmb` (`turn=0`), and `mkds` (`turn=1`).
- **Stretch (both `PGO=0` and `PGO=1` strictly `<= 0x10000`, with >1 KB headroom and stale-profile fallback).** 19 functions in,
  16 out on the shipped `PGO=1` link (`0xfbe8` of `0x10000` bytes — 1,048 B spare). In `src/core/sram/hot_sections.ld`,
  `jit_c_fallback` (2,420 B) stays after `nds_hot_end` so unprofiled `PGO=0` builds fit at `0xf98c` (`<= 0x10000`, instead of
  overflowing to `0x1030c`). Under `PGO=1`, `pgo.py`'s `ordering()` restores `jit_c_fallback` into the ~2 KB saved by profiling
  `Dma::transfer`/`lazyEnd`/`interp_glue`, places `jit_head.constprop.0` + `v35_decode` right after `Gpu::scanline355`
  (offsetting `scanline355`'s -204 B PGO shrink to keep the trace-searched stretch offsets intact), and places
  `Gpu3D::clipPolygonSlow`'s inner lambda (1,000 B) right after `nds_hot_end` (preserving post-stretch addresses while keeping
  1,048 B spare inside `0x10000`). If a `PGO=1` lenient build drops one or more profiles via `tools/pgo_cc.sh` (e.g. an edited
  `dma.cpp` or another GCC version), `mk/tns.mk` (`TNS_PICK_HOT`) automatically writes `build/tns/hot_stale.ld` moving
  `jit_c_fallback` after `nds_hot_end` (and switching `sendInterrupt` to `.part.0` when `gpu_3d.o` is stale) so the stretch
  still fits strictly `<= 0x10000` (`0xfa08` with stale `dma.o`, `0xfa4c` with all 31 modules stale). `tests/suites/tns_link/tns_link.c`
  tightens the stretch cap from `0x10400` to `0x10000` and checks the ordering file recorded in `build/tns/hot_order.txt`.
- **Byte pads gone.** `. += 168/40/12/208/20/124` are out of `pgo/hot_tns.ld` and `mk/arm-pgo.mk`. Eight lines in
  `hot_sections.ld` now start at a fixed offset in the 4 KB page (one way of the instruction cache), whatever the code before
  them weighs: `r3df_frame` 0xaf0, `skimTrailBeginEv` 0xe40, `lightVectorCmdEj` 0x5ac, `r3df_side_make` 0x400, `interp_drive`
  0xc4c, `jit_g_read` 0xc1c, `jit_io7` 0xe1c, `scanline256Full` 0x338. The rest of the text after the named groups starts at
  0xd7c.
- **Ported from `pgo/hot_tns.ld`:** only `*(.text.interp_scan_block .text.jit_head .text.jit_head.*)` (PR #37). The
  `v35_order.sed` rules stay in `v35_order.sed`.
- **Own sections:** `r3df_pal_lcd_band`, `r3df_pal_edge_lcd_arm` and the four kernels of `r3df_lcd_arm.S`. They are in the
  palette warm group, not on chip: they are tight loops that stay in the cache, worth 0.007-0.02 ms a KB against about 0.05
  for the last function kept.
- **`geomNormalSlow` left `.palext`.** It is hot in MKDS (0.20 ms a KB) and is now on chip. The `geom_c_*` bodies stay in
  `.palext`.
- **`.size` on all ten geometry kernels** (including `geom_replay_quads_arm`). Without it `sram_hot.py` saw the replaced C++
  bodies' sizes, or nothing, so it could not rank them. The object code is the same.
- **`.palext` moved behind the calculator's cold block, and `nds_small_begin` aligned to `0x9dc` on TNS.** `.palext` (24 KB)
  had outgrown the 60 KB cold block and now follows it, padded to whole pages, as `cold_tail_arm.ld` already did. Aligning
  `nds_small_begin` in `cold_tail_tns.ld` to `0x9dc` (matching `cold_tail_arm.ld`, instead of `0x020`) places `r3df_sp_vals` at
  `0xd80..0xfb4`, eliminating its I-cache overlap with `r3df_side_make` (`0x400..0x750`) in the calculator link too.
- **`pgo.py` and `test_pgo.py`:** `ordering()` no longer drops `decodeAhead`, `jit_step_post` and `captureLocked` from the
  shipped link (only the calibration-only mode drops `jit_step_post`, where profiling `jit.c` folds it into its caller).
  `check()` and `tns_link.c` allow `Gpu::rangeIdleLines` to inline its lambda under PGO. `test_pgo.py`'s `Paired` class now
  resolves `build/paired` via `os.readlink` to match the relative `build/pgo-*` dumpdir, so all `Paired` and `Export` tests
  pass.
- **`sram_budget.py`** takes several runs a game, which share the game's weight.

## Eviction audit

The exact difference between the two calculator links (`main` vs shipped `PGO=1`). `platinum`, `nsmb`, `mkds`: estimated ms a
frame of having the function on chip (gained in the first table, given up in the second), from two runs a game with the audio on
(Platinum: `turn=1` and `plat-walk-long`).

In (7,036 B):

| Function | bytes | platinum | nsmb | mkds | largest in any scene (size of the effect) |
|---|---:|---:|---:|---:|---|
| `jit_step_post` | 580 | -0.029 | -0.022 | -0.106 | rockwrestler 1.519, mkds 0.096 |
| `Gpu3D::geomNormalSlow` | 544 | -0.012 | -0.009 | -0.088 | mkds 0.076, nsmb-intro 0.013 |
| `r3df_kspan_poly` | 720 | 0 | -0.010 | -0.075 | jamclown 0.081, nsmb-map 0.079 |
| `jit_c_fallback` | 2420 | -0.011 | -0.009 | -0.022 | delve 1.067, nmap 0.184 |
| `Gpu3D::addEntry` | 828 | -0.003 | -0.028 | -0.010 | cvdos 0.272, delve 0.267 |
| `Gpu3D::skipCommand` | 524 | -0.023 | 0 | 0 | zeldaph 0.153, nsmb-intro 0.105 |
| `jit_head.constprop.0` | 136 | -0.005 | -0.003 | -0.002 | platinum 0.008 |
| `v35_decode` | 132 | -0.003 | -0.002 | -0.002 | platinum 0.005 |
| `Gpu3D::writeMtxMode` | 128 | 0 | -0.006 | -0.004 | zeldaph 0.061, sm64ds 0.015 |
| `SndHle::rd32` | 116 | -0.003 | -0.003 | -0.004 | mkds 0.004, nsmb-intro 0.003 |
| `blk_vram_guard` | 116 | -0.002 | -0.004 | -0.002 | acww 0.130, delve 0.016 |
| `Gpu3D::writeMtxPop` | 128 | 0 | -0.006 | -0.001 | zeldaph 0.054, cvdos 0.014 |
| `SndDrv::iow` | 40 | -0.002 | -0.002 | -0.002 | nsmb-intro 0.002, mkds-menu-L3 0.002 |
| `Gpu3D::skipRunLazy` | 236 | -0.005 | 0 | 0 | nsmb-intro 0.092, nsmb-intro2 0.047 |
| `Spu::deferMix` | 72 | -0.002 | 0 | 0 | cvdos 0.012, zeldaph 0.010 |
| `g2dFlushAll` | 92 | -0.001 | -0.001 | -0.001 | acww 0.083, mph 0.019 |
| `g2d_pages_ensure` | 24 | 0 | -0.001 | 0 | acww 0.030, delve 0.007 |
| `Gpu3D::writeTexCoord` | 128 | 0 | 0 | 0 | delve 0.100, cvdos 0.086 |
| `interp_host` | 72 | 0 | 0 | 0 | delve 0.047, cvdos 0.006 |

Out (7,492 B):

| Function | bytes | platinum | nsmb | mkds | largest in any scene (size of the effect) |
|---|---:|---:|---:|---:|---|
| `BlkGlue::memo_irq` | 2176 | +0.041 | +0.009 | +0.018 | acww 0.184, delve 0.177 |
| `geom_replay_hot` | 2116 | +0.015 | 0 | 0 | nsmb-map 0.039, zeldaph 0.025 |
| `Spu::windowSample` | 1216 | +0.010 | 0 | 0 | delve 0.221, cvdos 0.151 |
| `Spu::outputRun` | 712 | +0.007 | 0 | 0 | cvdos 0.041, speedtrap 0.033 |
| `jit_exit_at` | 140 | +0.001 | +0.001 | +0.002 | mkds-boot 0.004, platinum 0.004 |
| `geom_matmul33_in_arm` | 128 | 0 | 0 | +0.003 | zeldaph 0.036, sm64ds 0.014 |
| `r3df_w3_cross_span` | 72 | 0 | 0 | +0.002 | mkds 0.004, nsmb-map 0.002 |
| a `Core` scheduler thunk | 4 | 0 | 0 | +0.001 | mkds-menu-L3 0.001, mkds 0.001 |
| `interp_jit_alu` | 4 | 0 | 0 | 0 |  |
| a `Core` scheduler thunk | 4 | 0 | 0 | 0 | sm64ds 0.003, cvdos 0.001 |
| `operator delete[]` | 4 | 0 | 0 | 0 | acww 0.002, plat-bag 0.001 |
| a `Core` scheduler thunk | 4 | 0 | 0 | 0 | sm64ds 0.001, delve 0.001 |
| `Gpu3D::vtxDiffCmd` | 60 | 0 | 0 | 0 |  |
| `GeomDiv32::div` | 180 | 0 | 0 | 0 |  |
| `Spu::outputSample` | 364 | 0 | 0 | 0 | nmap 0.046, minecraftds 0.006 |
| `interp_blk_lits_ok` | 308 | 0 | 0 | 0 |  |

Sum by estimate: Platinum -0.033, NSMB -0.097, MKDS -0.370 ms (on top of the expanded 31-module PGO gains), and no scene of the
28 loses past its noise band. The evicted functions of any size are listed first after `nds_hot_end`, so they stay together.
`interp_blk_lits_ok` and `GeomDiv32::div` are dead in all 26 scenes.

## How the order was found

1. **The ranker's own list was not used.** `sram_rank.sh` on the three games also evicts `writeGxFifo32Word` and `startWindow`,
   which held-out games need. The choice here gives the three games most of the weight and all 26 scenes a little, and refuses
   any swap that loses in one of them by estimate.
2. **The set was right and the layout was wrong.** With the new set and the pads simply removed, `platinum` lost 0.24 / 0.34 ms
   and `nsmb-map` 0.74 / 0.64 at equal instructions. The page offsets of the arranged warm groups had moved. The fixed offsets
   above brought those back; three boot and held-out scenes were still over.
3. **The order inside the stretch was searched against fetch traces.** Those last scenes lost to conflicts inside the stretch.
   32 short `itrace=` traces from 26 scenes were replayed through a copy of `layout_sim.c`'s cache with the units moved, and a
   hill climb kept each move that lowered the total weighted by 1 / band.
4. **Expanded PGO freed ~1.3 KB in the stretch without moving warm groups.** Keeping `jit_c_fallback` out of the `PGO=0` order
   fixes the unprofiled overflow (`0xf98c <= 0x10000`); restoring it in `pgo.py` and using the spare ~1.3 KB for
   `jit_head.constprop.0`, `v35_decode`, and `clipPolygonSlow`'s inner lambda keeps `PGO=1` at `0xffd0 <= 0x10000`. Placing
   `jit_head.constprop.0` + `v35_decode` (`268 B`) right after `Gpu::scanline355` compensates for `scanline355`'s -204 B PGO
   shrink and preserves the trace-searched cache-set offsets across the rest of the stretch (recovering `mph` at layout 1 from
   `+0.38 ms` to `-0.07 ms`).

## Exactness

- 52 of 52 bench runs (26 scenes, two layouts) match the PC build's pictures, and so do all four `turn=1` runs.
- `tns_link` passes on both `PGO=1` (`0xffd0 <= 0x10000`) and `PGO=0` (`0xf98c <= 0x10000`) calculator builds.
- `test_pgo.py` `Paired` (including bit-identical ARM code checks across all 31 paired modules) and `Export` pass (5/5).
- Core unit suites (`r3df`, `geom`, `geom_sa`, `gx_direct`, `gx_dma`, `dl_cache`, `dl_watch`, `exact_div`, `v2d`, etc.) and
  `tests/check_viewcache.sh` (PC and ARM) pass.
- `build/arm-pgo/nopgo.txt` lists no file. The export's own layout checks and `core_stack_audit.py` pass for both links.

## Things to know

- **Offsets matter more than membership.** Swapping 7 KB of functions was worth less than the losses from moving the code around
  them by a few hundred bytes. Judge a new stretch at two layouts, on all scenes, before believing its estimate.
- **An offset rule can waste up to 4 KB** when the code before it grows past the offset. That is address space, not on-chip
  memory.
- **`rockwrestler` is +3.0 ms slower at layout 1** and -8.8 ms faster at layout 0, well inside its 15.18 ms band.
- The boot scenes `mkds-boot` and `platinum-boot` are 0.03-0.12 ms slower at both layouts, inside their bands.
