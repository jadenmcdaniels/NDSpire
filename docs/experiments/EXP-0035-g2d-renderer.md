---
id: EXP-0035
title: g2d, a 2D line renderer in place of NooDS's per-pixel Gpu2D
status: partial
area: g2d
date: 2026-11-28
branch: m5/v2d
result: 2D bucket NSMB 22.85M -> 2.00M, MKDS 17.11M -> 2.87M, Platinum 8.99M -> 1.03M host insns/frame (11.4x / 5.96x / 8.75x); one step (edge tiles through the run kernel) reverted
source: FINDINGS Part 13; DEVNOTES "2D renderer (g2d)"
---

## What was asked

Replace NooDS's per-pixel `Gpu2D::drawScanline` (47.0% of an NSMB frame) with a line renderer, `src/video/`
(C + ARM, symbols `g2d_*`), pixel-exact against NooDS. NooDS's renderer stays as `Gpu2D::drawScanlineNoods`:
the oracle of `V2D=check` and the fallback for lines g2d declines (overlapping VRAM banks; never seen in 15 scenes).

Design in short: per line the mode's BG list in NooDS's order, the 3D line, the OBJ window pass, the OBJ scan, the
window X mask, then one of two compose paths:
- **paint path** (no blending possible): backdrop, then priority 3..0 BGs and OBJ painted straight into the row;
  windows painted directly / skipped / merged through a scratch line; uniform brightness from a brightened palette
  shadow; the 3D layer with its special blend when BLDCNT's second targets cover everything under BG0.
- **layered path** (everything else): each BG into its own line, first two opaque layers per pixel, NooDS's blend.
- palette shadows keyed on `palGen`, extended-palette shadows and 4 KB page tables keyed on `Memory::mapGen`,
  per-line sprite sets keyed on `oamGen`/MOSAIC; ARM kernels `g2d_run4[f]_arm` / `g2d_run8[f]_arm` (3 instructions
  per opaque texel), `g2d_bg_3d_arm`, `g2d_bg_3d_over_arm`, fill/copy.

## How it was measured

`ENGINE=core JOBS=3 tools/speed/bench.sh`, 299 timed frames, both engines drawn, qemu-arm -cpu arm926 + the ARM926
plugin (fill=118, write=6, word=6, writeback=60). The `2d` bucket = `g2d_*` + `Gpu2D::`. Kernel bench:
`tools/bench/g2d_bench.sh`, 49,152 px per item on synthetic VRAM (a quarter of rows empty, 1 texel in 8 transparent).
Path mix from `G2D_TRACE` on the PC check build.

## Steps (2D bucket, host instructions per frame)

| step (commit) | NSMB | MKDS | Platinum |
|---|---|---|---|
| NooDS Gpu2D (44f12d8; 47.0 / 14.8 / 13.0% of the frame) | 22.85M | 17.11M | 8.99M |
| g2d in C: layered compose for every effect, RGB6 conversion pass (4221e6b) | 11.51M | 9.56M | 3.87M |
| palette shadows, paint into the row, windowed paint, uniform BLDY (aa47492) | 5.21M | 5.58M | 2.28M |
| ARM run kernels, 3D layer, fill/copy (e38e78a) | 3.66M | 5.27M | 1.38M |
| 3D-over paint, PA=0 / PC=0 walks, brightened BG palette, per-level OBJ ranges (11e8fc3) | 2.40M | 3.35M | 1.39M |
| flat tile-data runs, brightened OBJ colours (9604db8) | 2.17M | 3.31M | 1.33M |
| OBJ painted per level, no objbuf (a687ac4) | 2.06M | 3.19M | 1.33M |
| raw line = row, decoded sprites reused (56b0d81) | 2.01M | 3.16M | 1.31M |
| copy-only 3D kernel, 3D dispatch out of line (19939ef) | **1,999,375** | **2,872,977** | **1,027,796** |
| cut | 11.4x | 5.96x | 8.75x |

Whole frame (host insns): NSMB 48,608,281 -> 27,373,703, MKDS 115,590,583 -> 101,092,847, Platinum 69,169,396 ->
60,889,836; model ms 276.4 -> 196.9, 656.7 -> 600.3, 458.6 -> 417.4 (model ms move with layout).

## In-game instructions per pixel

| kernel, scene | insns / pixels | per pixel |
|---|---|---|
| `g2d_run4f_arm`, NSMB bottom, three 4 bpp text BGs | 480,332 / 147,456 | 3.26 |
| `g2d_run8f_arm`, NSMB top, 8 bpp text + identity ext-tile | 479,650 / 147,456 | 3.25 |
| `g2d_bg_3d_over_arm`, NSMB top 3D with special blend | 113,477 / 49,152 | 2.31 |
| `g2d_bg_ext` (C), MKDS bottom, two ext-tile BGs rotated 90 deg (PA 0, PB -131, PC 130) | 1,269,355 / 98,304 | 12.9 |
| `g2d_run4f_arm`, Platinum, four 4 bpp text BGs | 469,232 / 196,608 | 2.39 |
| `g2d_bg_3d_copy_arm`, MKDS/Platinum top | 184,896 / 49,152 | 3.76 (flag-computing kernel was 9.27) |

## Kernel bench (49,152 px per item)

| item | instructions | model cycles | per pixel |
|---|---|---|---|
| run4 (4 bpp through the page table) | 222,151 | 302,009 | 4.52 |
| run8 | 264,967 | 422,137 | 5.39 |
| run4f (contiguous tile data) | 197,575 | 278,065 | 4.02 |
| run8f | 234,247 | 394,364 | 4.77 |
| 3d (translucency flag, 30% opaque) | 255,175 | 378,562 | 5.19 |
| 3dover | 384,391 | 597,136 | 7.82 |
| 3dcopy | 242,311 | 341,142 | 4.93 |
| fill (backdrop) | 21,319 | 80,022 | 0.43 |
| whole line: 4 text BGs, 4 bpp (paint) | 1,126,460 | 2,909,835 | 22.92 |
| whole line: mode 5, 2 identity ext-tile + 1 text 8 bpp | 632,967 | 1,582,427 | 12.88 |
| whole line: 4 text BGs with BLDCNT alpha (layered) | 7,344,995 | 15,731,428 | 149.43 |
| whole line: 2 ext-tile BGs, PA = 0 (MKDS's map) | 2,621,261 | 4,400,884 | 53.33 |

Against DESIGN 2.3's kernel table: text BG "~7" -> 4.0 dense, 2.4-3.3 in games; identity ext-tile "~8" -> 4.8 dense,
3.3 in NSMB; packed compose 16.9 -> the paint path has none; the layered compose (150) is the weak spot.

## Other measurements

- **Overdraw** (PC, NSMB boot to frame 3,700, tile rows seen by the run kernels): engine A BG1 16.2M rows full,
  0.03M empty; BG2 12.3M empty / 0.38M partial / 3.2M full; BG3 12.4M / 0.62M / 3.6M; engine B BG3 7.3M full /
  0.81M empty; BG2 15.8M / 0.37M / 6.5M; BG1 7.7M / 0.29M / 0.09M.
- **Per-line costs left** (NSMB): `g2d_draw_line` 234K a frame (610 a line), OBJ painting 224K, the text driver 139K
  (two clipped edge tiles per scrolled BG), register copies in `Gpu2D::drawScanline` ~40K.
- **Path mix**: NSMB top paint + 3D-over (BLDCNT 0x3F40), bottom paint with uniform brightness (0x00FF, BLDY 1); MKDS
  top windowed paint (WIN0, WIN1, OBJ window), bottom mode 5 PA=0 paint; Platinum plain paint. No timed frame takes
  the layered path.
- **VRAM remaps**: `Memory::mapGen` constant over three frames in each window: shadows and page tables are rebuilt
  only at scene changes.

## Kept / dropped

- Kept: every step in the table.
- **Reverted**: routing the identity extended-tile BG's partly visible edge tiles through the run kernel (as for
  text BGs): +50K on NSMB (two kernel calls for 8 visible pixels per BG-line against ~100 instructions of C).
- The first C version (layered compose for every effect, RGB6 conversion pass, 8 insns/pixel) reached only 11.5M
  on NSMB: NSMB's bottom screen (BLDY 1 over every layer) sent every line to the layered path. Superseded by palette
  shadows + uniform brightness (5.2M).
- **Not done**: a full-row STM fast path for rows without transparent texels (the zero-texel test costs about what the
  conditional stores save); front-to-back coverage skipping (overdraw too low, see above).

## NooDS behaviour matched (differs from melonDS / hardware)

1. Mode 6 draws only BG2 (large), no BG0/3D (melonDS draws it).
2. No horizontal mosaic; vertical mosaic only for text BGs and OBJ.
3. Bitmap OBJ ignore their alpha (drawn opaque).
4. Forced blank ignored; mode 7 draws nothing; POWCNT's per-engine enables ignored.
5. Display mode 0 writes 0xFFFFFFFF (BIT(24) set); display mode 3 leaves the row stale and re-applies master brightness.
6. Unmapped extended palette: text 8 bpp falls back to the standard palette, ext-tile BG draws nothing, 8 bpp OBJ skipped.
7. Semi-transparent OBJ alpha ignores BLDCNT's mode and the window blend enable (melonDS the same).
8. Engine B's large BG wraps Y at a quarter.
9. 3D line stride assumes `highRes3D` 0.
10. Layer enables, BG mode and window changes take effect on the next line (no 2-line delay).

Per-line state a skipped line must keep: the affine internal registers (`Gpu2D::skipScanline` = `g2d_skip_line`
advances exactly as drawing does; NooDS's own frameskip does not advance them), window Y flags (independent of
drawing), the row's BIT(24), engine A's raw line for capture.

## Left

- The layered compose is C at ~150 insns/pixel; next step a two-layer kernel.
- Rare paths are plain C per pixel (generic affine 8-bit-map BGs, rotated bitmap/large BGs, affine and bitmap OBJ).
- Both engines were drawn here; the shown-screen skip halves the numbers.
