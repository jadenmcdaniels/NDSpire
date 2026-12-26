---
id: EXP-0115
title: "Profile retrained and the on-chip code re-ranked on Platinum, NSMB and MKDS"
status: kept
area: sram
date: 2026-12-25
branch: pgo-sram-rerank
bar: no scene slower beyond its noise band at two layouts, every picture exact, no byte pads, empty nopgo.txt
result: "layouts 0 / 1: platinum -0.15 / -0.07 ms, plat-walk-long -0.15 / -0.11, mkds -0.32 / -0.32, nsmb +0.01 / -0.03, nsmb-intro -1.10 / -1.51, minecraftds -0.11 / -0.70, delve -1.75 / -1.28; none of 26 scenes slower past its band; 17 functions into the stretch, 16 out; all byte pads gone"
---

The roadmap's step between W1.2 and Wave 2. The PGO counters are trained again on the code Wave 1 left, the 64 KB hot stretch
is ranked on three games instead of one, and the hand-made byte pads are replaced by rules that survive the next export.

## Results

Model ms a frame, shipped settings, `PGO=1`, `main` at `0aaf89f`, `LAYOUT_SEED` 0 / 1. Bold: past the scene's band.

| Scene | main | new | layout 0 | layout 1 | band |
|---|---:|---:|---:|---:|---:|
| mkds | 95.725 / 96.148 | 95.404 / 95.824 | -0.321 | -0.324 | 0.363 |
| nsmb | 24.950 / 25.026 | 24.955 / 24.999 | +0.005 | -0.027 | 0.156 |
| platinum | 23.752 / 23.776 | 23.603 / 23.711 | **-0.149** | -0.065 | 0.086 |
| plat-walk-long | 17.717 / 17.764 | 17.568 / 17.657 | **-0.148** | **-0.107** | 0.077 |
| nsmb-map | 93.197 / 93.555 | 92.819 / 93.147 | **-0.378** | **-0.407** | 0.301 |
| mkds-menu-L3 | 11.425 / 11.442 | 11.399 / 11.433 | -0.026 | -0.009 | 0.050 |
| plat-bag | 8.396 / 8.395 | 8.358 / 8.350 | **-0.039** | **-0.045** | 0.030 |
| plat-door | 14.762 / 14.826 | 14.660 / 14.733 | **-0.101** | **-0.092** | 0.074 |
| nsmb-intro | 100.097 / 100.435 | 98.993 / 98.924 | **-1.104** | **-1.511** | 0.512 |
| nsmb-intro2 | 51.634 / 51.805 | 51.128 / 51.217 | **-0.506** | **-0.588** | 0.190 |
| mkds-boot | 16.703 / 16.837 | 16.841 / 16.907 | +0.138 | +0.070 | 0.309 |
| nsmb-boot | 31.781 / 31.864 | 31.751 / 31.720 | -0.031 | **-0.144** | 0.079 |
| platinum-boot | 13.041 / 13.160 | 13.135 / 13.279 | +0.094 | +0.119 | 0.428 |
| rockwrestler | 133.694 / 123.074 | 132.328 / 129.715 | -1.366 | +6.641 | 15.180 |
| jamclown | 108.160 / 108.737 | 107.844 / 108.478 | -0.315 | -0.259 | 0.431 |
| delve | 91.183 / 91.561 | 89.433 / 90.280 | **-1.750** | **-1.281** | 0.367 |
| spirits_ds | 12.169 / 12.178 | 12.030 / 12.025 | **-0.138** | **-0.152** | 0.050 |
| speedtrap | 36.450 / 36.648 | 36.659 / 36.404 | +0.209 | -0.244 | 0.325 |
| nmap | 17.041 / 17.562 | 16.198 / 16.461 | **-0.843** | **-1.101** | 0.602 |
| minecraftds | 36.366 / 36.996 | 36.254 / 36.299 | **-0.113** | **-0.697** | 0.109 |
| traffic_escape | 14.817 / 14.812 | 14.572 / 14.608 | **-0.245** | **-0.204** | 0.053 |
| cvdos | 38.797 / 38.598 | 38.352 / 38.160 | **-0.445** | **-0.438** | 0.209 |
| zeldaph | 137.167 / 137.750 | 136.665 / 136.921 | -0.502 | **-0.829** | 0.742 |
| mph | 48.241 / 47.842 | 47.825 / 47.916 | **-0.416** | +0.075 | 0.272 |
| sm64ds | 89.637 / 92.719 | 88.965 / 92.058 | -0.672 | -0.662 | 2.943 |
| acww | 67.774 / 67.942 | 67.992 / 67.962 | +0.218 | +0.020 | 0.359 |
| platinum, `turn=1` | 25.119 / 25.141 | 24.970 / 25.072 | **-0.149** | -0.069 | 0.086 |
| plat-walk-long, `turn=1` | 19.149 / 19.199 | 19.005 / 19.091 | **-0.144** | **-0.108** | 0.077 |

Nothing here has been timed on a calculator.

## What changed

- **Stretch.** 17 functions in, 16 out, and the order inside it searched again (below). `[nds_hot_begin, nds_hot_end)` is
  `0xfe1c` bytes of `0x10000` in both links.
- **Byte pads gone.** `. += 168/40/12/208/20/124` are out of `pgo/hot_tns.ld` and `mk/arm-pgo.mk`. Each corrected the weight of
  whatever stood before it, so each was wrong after the next change. Eight lines in `hot_sections.ld` now start at a fixed offset in
  the 4 KB page (one way of the instruction cache), whatever the code before them weighs: `r3df_frame` 0xaf0,
  `skimTrailBeginEv` 0xe40, `lightVectorCmdEj` 0x5ac, `r3df_side_make` 0x400, `interp_drive` 0xc4c, `jit_g_read` 0xc1c, `jit_io7`
  0xe1c, `scanline256Full` 0x338. The rest of the text after the named groups starts at 0xd7c. These are `main`'s own offsets.
- **Ported from `pgo/hot_tns.ld`:** only `*(.text.interp_scan_block .text.jit_head .text.jit_head.*)` (PR #37). The `v35_order.sed`
  rules stay in `v35_order.sed`.
- **Own sections:** `r3df_pal_lcd_band`, `r3df_pal_edge_lcd_arm` and the four kernels of `r3df_lcd_arm.S`. They are in the
  palette warm group, not on chip: they are tight loops that stay in the cache, worth 0.007-0.02 ms a KB against about 0.05
  for the last function kept.
- **`geomNormalSlow` left `.palext`.** It is hot in MKDS (0.20 ms a KB) and is now on chip. The `geom_c_*` bodies stay in `.palext`.
- **`.size` on nine geometry kernels.** Without it `sram_hot.py` saw the replaced C++ bodies' sizes, or nothing, so it could not
  rank them. The object code is the same.
- **`.palext` moved behind the calculator's cold block.** It was meant to stay within the fixed 60 KB block, but it is 24 KB and the
  block has 6.8 KB to spare. On `main` it had already pushed the block to 0x16000 bytes, and `pgo.py`'s "Cold tail moved" check
  refused every export. It now follows the block, padded to whole pages, as `cold_tail_arm.ld` already did.
- **`pgo.py`:** `ordering()` no longer drops `decodeAhead`, `jit_step_post` and `captureLocked` from the shipped link. The
  calibration-only mode profiles `jit.c` too, where GCC folds `jit_step_post` into its caller, so only that mode still drops it.
- **`sram_budget.py`** takes several runs a game, which share the game's weight.

`r3df_side_make` (0x400-0x737) does not share sets with `r3df_sp_ilin` (0x9dc) or `r3df_sp_vals` (0xd7c) in the bench link, as on
`main`. In the calculator's link `r3df_sp_vals` is at 0x3c0 and does overlap it. `main` has the same offsets there; the bench does
not measure that link.

## Eviction audit

The exact difference between the two calculator links. `platinum`, `nsmb`, `mkds`: estimated ms a frame of having the function on
chip (gained in the first table, given up in the second), from two runs a game with the audio on (Platinum: `turn=1` and
`plat-walk-long`).

In (6,768 B):

| Function | bytes | platinum | nsmb | mkds | largest in any scene (size of the effect) |
|---|---:|---:|---:|---:|---|
| `jit_step_post` | 580 | -0.029 | -0.022 | -0.106 | rockwrestler 1.519, mkds 0.096 |
| `Gpu3D::geomNormalSlow` | 544 | -0.012 | -0.009 | -0.088 | mkds 0.076, nsmb-intro 0.013 |
| `r3df_kspan_poly` | 720 | 0 | -0.010 | -0.075 | jamclown 0.081, nsmb-map 0.079 |
| `jit_c_fallback` | 2420 | -0.011 | -0.009 | -0.022 | delve 1.067, nmap 0.184 |
| `Gpu3D::addEntry` | 828 | -0.003 | -0.028 | -0.010 | cvdos 0.272, delve 0.267 |
| `Gpu3D::skipCommand` | 524 | -0.023 | 0 | 0 | zeldaph 0.153, nsmb-intro 0.105 |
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

Sum by estimate: Platinum -0.018, NSMB -0.092, MKDS -0.288 ms, and no scene of the 26 loses. The evicted functions of any size are
listed first after `nds_hot_end`, so they stay together. `interp_blk_lits_ok` and `GeomDiv32::div` are dead in all 26 scenes.
`memo_irq` is the one costly eviction; its 2,176 B pay for `jit_step_post`, `geomNormalSlow` and `r3df_kspan_poly`.

## How the order was found

1. **The ranker's own list was not used.** `sram_rank.sh` on the three games also evicts
   `writeGxFifo32Word` and `startWindow`, which held-out games need. The choice here gives the three games most of the
   weight and all 26 scenes a little, and refuses any swap that loses in one of them by estimate.
2. **The set was right and the layout was wrong.** With the new set and the pads simply removed, `platinum` lost 0.24 / 0.34 ms
   and `nsmb-map` 0.74 / 0.64 at equal instructions. The page offsets of the arranged warm groups had moved. The fixed offsets
   above brought those back; three boot and held-out scenes were still over.
3. **The order inside the stretch was searched against fetch traces.** Those last scenes lost to conflicts inside the stretch.
   32 short `itrace=` traces from 26 scenes were replayed through a copy of `layout_sim.c`'s cache with the units moved, and a
   hill climb kept each move that lowered the total weighted by 1 / band. It takes under a minute. The replay reads up to 35 % above
   the plugin's misses (round-robin against random), so it chose the order and the bench judged it.

## Exactness

- 52 of 52 bench runs (26 scenes, two layouts) match the PC build's pictures, and so do the four `turn=1` runs.
- `tns_link`, `geom`, `geom_sa`, `gx_direct`, `gx_dma`, `dl_cache`, `dl_watch`, `exact_div`, `v2d`: 3,376,020 checks, 0 failures.
- `v35_view` is not a `make test` suite. `tests/check_viewcache.sh` runs it, on the PC and on ARM: both pass.
- `build/arm-pgo/nopgo.txt` lists no file. The export's own layout checks pass for both links.
- `test_pgo.py` (its default class, on a fresh calibration build) passes.
- `test_pgo.py`'s `Paired` class, which is not in the default run, fails two of its three tests: `test_pair` and `test_drift` look
  for `build/paired`, but the export's log and objects name the temporary folder it was built in. Those tests and that part of
  `pgo.py` are unchanged here; the export runs the same calculator checks itself and they pass.

## Things to know

- **Offsets matter more than membership.** Swapping 7 KB of functions was worth less than the losses from moving the code around
  them by a few hundred bytes. Judge a new stretch at two layouts, on all scenes, before believing its estimate.
- **An offset rule can waste up to 4 KB** when the code before it grows past the offset. That is address space, not on-chip memory.
- **`rockwrestler` is 6.6 ms slower at layout 1** and 1.4 ms faster at layout 0, inside its 15.18 ms band. It jumps like this on any
  layout change (EXP-0114 has the same at layout 0).
- The boot scenes `mkds-boot` and `platinum-boot` are 0.07-0.14 ms slower at both layouts, inside their bands.
