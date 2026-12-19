---
id: EXP-0024
title: 3D detail Full / Half / Low as a player setting, then removed (Full is the only 3D)
status: dropped
area: r3d
date: 2026-12-06
branch: perf/dec05-lores, perf/dec05-lowdup, perf/dec06-nodetail
bar: a visible FPS gain at Half/Low with Full unchanged
result: Low gave Twinleaf 20.30 -> 24.33 FPS, MKDS 7.02 -> 8.97, NSMB none; dropped on 2026-12-06 (3D is exact or not drawn); removal cost within layout noise
source: DEVNOTES "3D detail: Full / Half / Low"; DEVNOTES "3D detail removed"
---

## What was tried (lores, 2026-12-05)

Settings > More > **3D detail** (`r3d_detail` 0..2, `src/app/menu.c`): Full (exact, default), Half (half-line
mode, 256 x 96, each drawn line shown twice; built in EXP-0022 step 6), Low (128 x 96, every 3D pixel a 2 x 2
block). Core call `nds_core_set_3d_detail(level)`, refused (returns 0) without an open game or with the exact
rasteriser. Not in save states; the frontend re-applied it after every open, reset, state load and Restart.
Headless `detail=N`; `r3dscale=2` the raw switch.

### Design points

- **Low halves the frame's own vertices in place** and restores them before returning, from the bit each lost
  (`lowBits`, 2 bits a vertex, 1,536 bytes). Tried first and dropped: a scaled vertex copy (147,456 bytes) carved
  from the 640 KB texture arena; the smaller texture cache made MKDS and NSMB *slower* at Low (MKDS Half 8.71, Low
  8.44 FPS, `r3df_tex_get` 1.5M instructions a frame; NSMB Full 25.79, Low 21.87).
- **Low keeps sparse output** (EXP-0023): at first sparse was off for Low, and NSMB went from 76K to 202K store
  misses a frame. Now a source line with no drawn pixel is two uniform output rows.
- Pitfall: a re-render in a Low frame reached rows the 2D side had already read (a Low source band is 64 output
  rows); fixed by writing only from the first 192-line band on (found by the sparse suite: 23 lines, 118 late reads).
- **Code layout**: with Low's setup inline, `r3df_frame` was 28 bytes longer, shifting the raster warm group one
  cache line; MKDS at Full lost 1.1% (7.490 -> 7.406 FPS) at 3K *fewer* instructions (5.7K more I-misses). Moved to a
  cold helper: Full 7.523 MKDS / 20.605 Twinleaf fast.
- A display capture taken at Low stays in VRAM (and in a state saved then) until the game captures again.

### Numbers (one binary on c323735, 396 MHz cache model, every frame emulated and displayed)

| scene | FPS Full / Half / Low | mean frame ms | rasteriser ms | store misses a frame |
|---|---|---|---|---|
| Twinleaf, fast timing | 20.296 / 21.761 / 24.330 | 49.3 / 46.0 / 41.1 | 16.66 / 14.03 / 7.78 | 208K / 165K / 121K |
| Twinleaf, default timing | 19.367 / 20.680 / 23.010 | 51.6 / 48.4 / 43.5 | 16.67 / 14.11 / 7.79 | 207K / 163K / 120K |
| house route | 22.524 / 23.881 / 25.410 | 44.4 / 41.9 / 39.4 | 11.50 / 9.44 / 5.67 | 145K / 119K / 93K |
| MKDS | 7.019 / 8.529 / 8.970 | 142.5 / 117.2 / 111.5 | 76.12 / 50.05 / 40.39 | 621K / 423K / 320K |
| NSMB 1-1 | 26.004 / 26.907 / 26.620 | 38.5 / 37.2 / 37.6 | 5.92 / 4.62 / 4.58 | 76K / 74K / 73K |

Full cost nothing measurable: rasteriser instructions Twinleaf 2,223,016 -> 2,222,484, MKDS 11,086,572 ->
11,082,574; Full's pictures and hashes unchanged.

Tried and dropped: resetting the level at `nds_core_close` (noods_video_games sets `nds_r3d_half` once for several
opens).

### Low's second rows handed out, not copied (lowdup, 2026-12-06)

Row 2L + 1 handed out as row 2L by getLine (`r3df_out.dup`) instead of copied. Low +3.1% on Twinleaf fast (24.972 ->
25.736), +2.8% MKDS (9.591 -> 9.855), +0.7% NSMB. Text +224 bytes. Every frame hashed at Low from boot, switch on vs
off: MKDS 2,460 frames (122 with display capture), NSMB 3,700, Twinleaf 19,360: all equal.

## Why dropped (nodetail, 2026-12-06, on f5b7b8d)

Decision: no reduced-resolution 3D; the 3D is exact or it is not drawn. Everything went: the setting,
`nds_core_set_3d_detail`, headless `detail=`, `r3dhalf=`, `r3dscale=`, `r3ddup=` (now unknown arguments, exit 2),
the half-line runs, the 5/8 prototype, Low's halved vertices, the dup output path, the half-line goldens
(`ref_frames_half.txt`) and their tests. A saved `r3d_detail=N` line is an unknown key, ignored (fe_units
`test_detail_key_ignored`). r3df fast-frames golden now covers full-size frames only: PC 3E83F7A6, ARM B1F44755.

Code-shape pitfall on removal:
- `r3df_vwalk` became an out-of-line call from SDRAM: NSMB 27.119 -> 26.036 FPS, `r3df_band_poly` CPI 2.04 -> 2.85.
  Now `R3DF_INLINE`.
- With `l = l0 + i` GCC spilled pointer inductions. NSMB band-walker instructions / FPS: f5b7b8d 205,334 / 27.119;
  vwalk inline 218,540 / 26.692; an asm barrier on `l` 213,434 / 26.793; the dead `if (n <= 0)` guard kept
  220,179 / 27.044 (**kept**: `r3df_lin_run` and `r3df_side_x` 5,266 and 3,944 lower, CPI 2.03).

Removal numbers (396 MHz model, every frame drawn, SRAM 2):

| scene | FPS | ms a frame | host instructions a frame |
|---|---|---|---|
| Twinleaf fast | 20.838 -> 20.778 | 48.0 -> 48.1 | 5,433,199 -> 5,431,972 |
| Twinleaf default | 19.922 -> 19.838 | 50.2 -> 50.4 | 6,032,189 -> 6,030,667 |
| house route | 21.927 -> 21.907 | 45.6 -> 45.6 | 5,464,300 -> 5,464,638 |
| NSMB 1-1 | 27.119 -> 27.044 | 36.9 -> 37.0 | 4,186,170 -> 4,188,657 |
| MKDS | 7.593 -> 7.619 | 131.7 -> 131.2 | 18,075,420 -> 18,051,498 |

NSMB's 2D row 7.95 -> 8.15 ms at the same instructions (raster group code 284 bytes later; not traced, 0.1 ms net,
inside layout noise). Calculator ELF text 1,994,136 -> 1,988,968, BSS 1,707,220 -> 1,705,596; .tns 1,048,258 ->
1,044,487 bytes. Every frame of the five bench windows equal to f5b7b8d's on PC and qemu-arm.
