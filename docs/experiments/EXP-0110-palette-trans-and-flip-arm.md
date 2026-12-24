---
id: EXP-0110
title: "ARM palette kernels for translucent tiles, general spans and clamped/mirrored spans, interleaved palette caches, and dropping the band sort"
status: kept
area: r3d
date: 2026-12-23
branch: r3d-pal-trans
predicted: "0.7 to 0.9 ms a frame on platinum (0.6-0.75 ms from ARM translucent/reciprocal kernels + 0.12 ms from disabling R3DF_CUT_ORDER)"
result: "Against main (79ac5e1): platinum -0.411 ms (-1.62%, -0.97 ms per heavy frame), plat-walk-long -0.186 ms (-0.96%), plat-door -0.135 ms (-0.88%), identical across two memory layouts; nsmb-intro -0.731 ms (-0.68%) and held-out acww -0.530 ms (-0.78%) faster; 0 of 26 scenes slower beyond their noise band"
---

On `main` (`79ac5e1`), `r3df_palette_band_arm` only ran opaque non-flipped jobs in ARM and sent translucent tiles,
translucent general spans, and clamped/mirrored (`SCAN_FLIP`) general spans into scalar C (`r3df_pal_quad`,
`r3df_pal_general`, and `r3df_udiv`). Together those C fallbacks burned 1.14 ms/frame average (~2.73 ms per heavy
drawing frame) on `platinum`, and the bounded insertion sort in `r3df_scan_insert` (`R3DF_CUT_ORDER`) cost a net
~0.08–0.12 ms/frame because Platinum's overworld scenes are already nearly sorted. See
[PERF-REPORT.md](../PERF-REPORT.md) and [ROADMAP.md](../ROADMAP.md) for the consolidated post-PR #41 performance report and
next-steps roadmap.

## What was built

1. **ARM palette kernels (`src/video/r3d/r3df_palette_arm.S`, section `.palext`):**
   - `r3df_pal_tquad_arm`: handles translucent tile jobs (`SCAN_TILE | SCAN_TRANS`, no `SCAN_GOUR`/`SCAN_MOD`),
     including `SCAN_COLUMN` tiles. Uniform translucent rows dispatch straight to `r3df_pal_uniform_arm`; non-uniform
     rows run inline against the palette caches; linear-W and wide-dS rows fall back to `r3df_pal_quad`.
   - `r3df_pal_tgen_arm`: handles translucent general spans (`SCAN_TRANS`, no `SCAN_TILE`/`SCAN_FLIP`/`SCAN_GOUR`/
     `SCAN_MOD`) with exact equal-W, mild-perspective, and reciprocal-divide (`r3d_recip_table` + 1 remainder
     correction) interpolation and inline blend/solid cache lookups; linear-W falls back to `r3df_pal_general`.
   - `r3df_pal_flip_arm`: handles opaque clamped/mirrored general spans (`SCAN_FLIP`, no `SCAN_TILE`/`PAL_SPECIAL`),
     evaluating `scan_coord` inline from mode bits packed in `limit | (mode << 16)` and skipping the unused `j->lut[ix]`
     fetch that C `scan_general_body` performed on every opaque pixel.
2. **Interleaved palette caches (`src/video/r3d/r3df_palette.h`):**
   - Paired `source`/`dest` into `palWork->mix[2048]` (`{source, dest}` per token) and `solid`/`result` into
     `palWork->solid[128]` (`{key, result}` per 6-bit hash slot) so every blend-cache hit (including
     `r3df_pal_uniform_arm`) and every solid-cache hit touches one 32-byte D-cache line instead of two, with zero
     stack push/pop on ARM solid-cache hits.
3. **Exact reciprocal quotient for remaining C palette general spans (`r3df_pal_persp_q`):**
   - Replaces `r3df_udiv` in `r3df_pal_general` (`SCAN_GOUR`, etc.) with `r3d_recip_table` + 1 exact remainder
     correction (`r3df_udiv` drops from 11,182 insns/frame to 0 on `platinum`).
4. **Disable `R3DF_CUT_ORDER` by default (`src/video/r3d/r3df_raster.c`):**
   - `r3df_cuts` defaults to `~R3DF_CUT_ORDER` (`r3dcuts=` still overrides it), avoiding the bounded insertion sort in
     `r3df_scan_insert`.
5. **Zero-shift link placement (`.palext`, `pgo/hot_tns.ld`, `src/core/sram/cold_tail_*.ld`, `mk/arm-pgo.mk`):**
   - An earlier link placed the new ARM kernels at `0x99000`, which shifted `interp_g_swi` and `HleBios::execute` by
     +2,792 bytes and regressed `mkds-boot` by +2.66% at -0.04% instructions.
   - Moving the new kernels and dispatch helpers (`r3df_pal_slow_ext`, `r3df_pal_solid_miss`, `r3df_pal_persp_q`,
     `r3df_pal_tquad_arm`, `r3df_pal_tgen_arm`, `r3df_pal_flip_arm`) into `.palext` right after `.jitcold` in the
     fixed cold tail — with `r3df_palette_slow` tail-calling `r3df_pal_slow_ext` and exact byte pads in `pgo/hot_tns.ld`
     for the two shrunk blocks — keeps every symbol outside the 40-byte palette sub-block at `main`'s exact address in
     both `arm-pgo` and `tns`, keeps `.rodata`/`.data`/`.bss` aligned to whole 4 KB pages, and restores `mkds-boot` to
     -0.06% vs `main`.

## Result

Model ms a frame (`ENGINE=core`, `PGO=1`, `tools/speed/shipped.txt`, `tools/calib/measured_timings.txt`, 396 MHz) against
`main` (`79ac5e1`), in the normal link order (`LAYOUT_SEED=0`) and a shuffled one (`LAYOUT_SEED=1`):

| Scene | main (s0) | Branch (s0) | Change (s0) | Change (s1) | Noise band |
|---|---:|---:|---:|---:|---:|
| platinum | 25.307 | 24.896 | **-1.62%** (-0.411 ms) | **-1.62%** (-0.410 ms) | 0.33% |
| plat-walk-long | 19.379 | 19.193 | **-0.96%** (-0.186 ms) | **-0.95%** (-0.185 ms) | 0.39% |
| plat-door | 15.427 | 15.292 | **-0.88%** (-0.135 ms) | **-0.88%** (-0.136 ms) | 0.47% |
| nsmb-intro | 106.755 | 106.024 | **-0.68%** (-0.731 ms) | | 0.48% |
| acww (held-out) | 67.826 | 67.296 | **-0.78%** (-0.530 ms) | | 0.53% |
| plat-bag | 8.319 | 8.312 | -0.08% | -0.05% | 0.36% |
| nsmb | 25.638 | 25.641 | +0.01% | +0.01% | 0.61% |
| nsmb-map | 95.058 | 94.989 | -0.07% | -0.07% | 0.31% |
| mkds | 100.444 | 100.487 | +0.04% | +0.02% | 0.36% |
| mkds-menu-L3 | 11.397 | 11.391 | -0.05% | -0.06% | 0.44% |
| mkds-boot | 17.251 | 17.241 | -0.06% | | 1.82% |

All 26 scenes (`games.txt`, `boot.txt`, `scenes.txt`, `heldout.txt`) pass with zero slowdowns beyond their noise bands
(largest positive delta is +0.07% on `minecraftds`, band 0.29%). On `platinum`:

- **Heavy drawing frames (top 125 of 299):** `46.918 -> 45.947 ms` (**-0.971 ms** per heavy frame; p95 `52.873 -> 51.898 ms`).
- **Ablation (`r3dcuts=-1`):** `24.973 ms` (`-0.334 ms` from the ARM palette kernels/caches + reciprocal alone; `-0.077 ms`
  from disabling `R3DF_CUT_ORDER`).
- **Per-function shift on `platinum`:** `r3df_pal_quad` `85,378 -> 8,209` insns/f (-90%), `r3df_pal_general`
  `122,133 -> 21,004` insns/f (-83%), `r3df_udiv` `11,182 -> 0` (-100%), `r3df_scan_insert` `39,138 -> 0` (-100%);
  replaced by `r3df_pal_tquad_arm` (55,325), `r3df_pal_tgen_arm` (45,346), and `r3df_pal_flip_arm` (20,200).
- **Predicted vs measured:** predicted `0.7–0.9 ms`, measured `0.41 ms` (ratio ~0.5). The gap vs the pre-build estimate
  is irreducible texture, LUT, and blend-cache D-cache miss latency inside the remaining passing pixels (8+ CPI per
  texture/LUT fetch in `r3df_pal_tgen_arm`), which ARM instruction-count reduction does not remove.

## Checks

- **Bit-identical pictures:** all 26 benchmark scenes match the PC build's pictures bit for bit (`LAYOUT_SEED=0` and `1`).
- **Bit-identical sound and save states:** `platinum` and `plat-door` produce identical picture hashes, audio PCM hashes,
  and binary save states across `main`, this branch, and `r3dcuts=-1`.
- **Unit and game tests:** `tns_link` (32/32), `out565` (798/798), `r3df_homebrew` (10/10), `r3df` host + ARM
  (117,592/117,592, including new `scan_palette_fast_paths()` testing all new ARM tile/general/flip paths against C and
  non-palette reference across 24 packed scenes), and `r3df_games` (14/14).
- **PGO and build variants:** `build/arm-pgo/nopgo.txt` is empty; `make tns`, `make tns RELEASE=1`, `make tns PGO=0`,
  `make tns VIEWCACHE=0`, `make arm-pgo`, `make arm-qemu`, `make pc`, and `make plugin` all build cleanly.
