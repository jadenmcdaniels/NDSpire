---
id: EXP-0113
title: "The 3D raster writes pure 3D pictures into the output itself"
status: kept
area: r3d
date: 2026-12-24
branch: sram-emit
bar: beats the noise band at two layouts, no scene slower beyond its band, every frame, sound and save state exact
predicted: "0.4-0.7 ms on platinum, 0.2-0.4 ms on walks (W1.3)"
result: "turn=0: platinum -0.67 / -0.62 ms, plat-walk -0.71 / -0.66, plat-walk-long -0.83 / -0.80, plat-door -0.27 / -0.23 (layouts 0 / 1). turn=1, as the calculator plays: platinum -0.25 / -0.18, plat-walk -0.29 / -0.24, plat-walk-long -0.36 / -0.33, plat-door -0.10 / -0.06"
---

Roadmap W1.3. The packed 3D raster finishes four rows at a time in on-chip memory and writes them to SDRAM as 96 KB of colour
tokens. The 2D batch later read all of them back to look up the colours and write the output. Now the raster writes the output
while it has the rows, and the 2D batch leaves those strips alone. On by default; headless `r3demit=0` turns it off.

## Design

- **The target is a guess (`gpu_emit.cpp`).** The raster runs at line 215, the 2D batch at line 192 of the next frame. The
  offer is made when engine A's screen is shown, `vCount` is not mid-frame (`0` or `>= 192`), and at least 96 lines of its last
  drawn picture were the 3D lines themselves. `Gpu::turnLatch` ends it at line 0 and `Gpu::loadState` clears it, so 3D drawn
  late or after a mid-frame state load never writes over finished lines.
- **A wrong guess costs time only.** The tokens are still written. The 2D batch skips a strip only when it is pure 3D and
  `r3df_lcd.sent` is the target it draws to (`g2d_lcd.c`); every other strip is drawn from the tokens as before.
- **2 KB RGB565 LUT in existing on-chip SRAM (`r3df_lcd.c`).** `scanRows` is an 8 KB SRAM block whose last 2 KB (`+6144`,
  `trans[4][256]` + tail) are unused by `r3df_pal_frame` and `v35_fetch`. Placing `r3df_lcd.lut` there (with a lazy heap
  fallback when `r3df_rows() == NULL`) eliminates 2 KB of `.bss` growth (`r3df_lcd` is 52 B) and replaces SDRAM LUT fills
  (`103` cyc) with SRAM fills (`19` cyc).
- **All three kinds of packed picture:**
  - Plain and recorded: each band goes out from `zr` via a software-pipelined 2-column ARM kernel (`r3df_lcd_rows_arm`,
    hiding ARM926's 3-cycle `LDRH` latency: CPI `1.69 -> 1.56`) before edge marking, which patches tokens and output
    (`r3df_pal_lcd_band`, `r3df_pal_edge_lcd_arm`). Cold C edge fallback (`r3df_pal_edges_lcd`) is split out of
    `r3df_pal_lcd_band` (shrinking it from 2,452 B to 944 B).
  - View-cache hits: `v35_fetch` sends each four-row block directly to `r3df_lcd_tokens_arm` / `r3df_lcd_tokens_flat_arm` as
    soon as it is decoded, while the 2 KB block (1 D-cache way) is hot in the data cache. Pixels painted later (characters,
    overlays in `v35_view.inc`) hoist the row target pointer and LUT outside the inner loops instead of calling out-of-line
    `r3df_lcd_put`.
- **Both outputs:** the turned LCD buffer (`turn=1`) and the linear RGB565 picture (`turn=0`).
- **The roadmap's `turn=0` fix**, the pre-touch of `g2d_strip`, went further: a strip that still needs drawing goes straight
  to the RGB565 picture without the strip buffer. The pre-touch remains for the turned path.
- **Profiles kept.** `g2d_fast.c`, `gpu.cpp` and `gpu_2d_g2d.cpp` keep their line numbers and branches, so `nopgo.txt` is
  empty and a strict `RELEASE=1` build passes. New code is out of line in `.palext`, at the end of the text.

## How often it applies

Drawn pictures in the measured window (ARM build, `turn=1`), all with 192 pure 3D lines on the outdoor scenes:

| Scene | pictures | plain | recorded | view-cache hits | recording or hit failed |
|---|---:|---:|---:|---:|---:|
| platinum | 129 | 63 | 61 | 3 | 2 |
| plat-walk | 168 | 1 | 49 | 112 | 6 |
| plat-walk-long | 585 | 57 (with failed) | 141 | 387 | - |
| plat-door | 92 | 89 | 0 | 0 | 3 |

`plat-bag`, NSMB, MKDS and the five held-out games never send a picture.

## Speed

Model ms a frame, shipped settings, `PGO=1`, `main` at `af9daaa`, `LAYOUT_SEED` 0 / 1:

| Scene | main, `turn=0` | new, `turn=0` | change | main, `turn=1` | new, `turn=1` | change | band |
|---|---:|---:|---:|---:|---:|---:|---:|
| platinum | 24.886 / 24.844 | 24.220 / 24.226 | **-0.67 / -0.62** | 25.838 / 25.793 | 25.592 / 25.609 | **-0.25 / -0.18** | 0.09 |
| plat-walk | 19.137 / 19.102 | 18.431 / 18.444 | **-0.71 / -0.66** | 20.042 / 20.005 | 19.748 / 19.766 | **-0.29 / -0.24** | - |
| plat-walk-long | 18.787 / 18.759 | 17.961 / 17.960 | **-0.83 / -0.80** | 19.759 / 19.731 | 19.399 / 19.401 | **-0.36 / -0.33** | 0.08 |
| plat-door | 15.320 / 15.307 | 15.052 / 15.074 | **-0.27 / -0.23** | 15.711 / 15.698 | 15.612 / 15.639 | **-0.10 / -0.06** | 0.07 |
| plat-bag | 8.349 / 8.332 | 8.342 / 8.322 | -0.01 / -0.01 | 9.471 / 9.454 | 9.463 / 9.443 | -0.01 / -0.01 | 0.03 |
| nsmb | 25.662 / 25.710 | 25.676 / 25.747 | +0.01 / +0.04 | 28.877 / 28.932 | 28.883 / 28.959 | +0.01 / +0.03 | 0.16 |
| mkds | 100.495 / 100.567 | 100.662 / 100.755 | +0.17 / +0.19 | 104.645 / 104.704 | 104.801 / 104.889 | +0.16 / +0.19 | 0.36 |

Bands are from `tools/speed/noise.txt`, measured at `turn=0`; `plat-walk` has none.

**Why `turn=1` gains less.** On `platinum` `g2d_turn8_tokens` cost 0.69 ms and is gone, while emitting directly from the raster
costs ~0.34 ms in `r3df_lcd_rows_arm` plus ~0.10 ms in `r3df_pal_lcd_band` (in `.palext` SDRAM, interleaved 48×/picture with
the rasterizer): only the SDRAM token read-back is saved. At `turn=0` the old path cost 1.11 ms (`g2d_f_emit_direct` + copy
through `g2d_strip`), so `turn=0` gains an extra ~0.43 ms from dropping the strip bounce buffer.

**What is left.** The tokens are still written (`r3df_pal_pack_arm` is 0.41 ms on `platinum` and 0.14 ms on `plat-walk-long`),
and `r3df_pal_lcd_band` / `r3df_pal_edge_lcd_arm` sit in `.palext` SDRAM while unused `r3df_pal_edge_arm` still occupies SRAM
in `pgo/hot_tns.ld` until the next PGO retrain. Skipping token writes on plain pictures (63 of 129 on `platinum`, 89 of 92 on
`plat-door`) would also need lazy token materialisation on wrong guesses, captures, state saves, and mid-frame texture writes;
left as a follow-up.

### Other games

Held-out and boot scenes at layouts `0 / 1` (with `r3df_lcd.lut` moved out of `.bss` into `scanRows` SRAM):
- `cvdos` `38.830 / 38.925` (`-0.03 / +0.21`, band `0.21`), `zeldaph` `140.729 / 141.461` (`-0.64 / +0.43`, band `0.74`),
  `mph` `47.919 / 48.088` (`-0.22 / -0.17`, band `0.27`), `acww` `67.685 / 67.464` (`-0.14 / -0.15`, band `0.36`),
  `sm64ds` `90.292 / 93.028` (bimodal layout spread `90.0..93.3`, band `2.94`), `mkds-boot` `16.876 / 16.940`
  (`-0.09 / -0.25` vs `main` `16.97 / 17.19`, band `0.31`), `nsmb-boot` `33.205 / 33.223` (`-0.05 / -0.09`),
  `platinum-boot` `13.123 / 13.127` (`-0.01 / +0.02`, band `0.43`). Moving the 2 KB LUT out of `.bss` removed the earlier
  `mkds-boot` layout-0/4 spike (`+0.28 / +0.72 ms`).

## Exactness

- Every frame and all sound identical between ARM `r3demit` 0 / 1 / 2, PC 0 / 1 / 2 and the `main` ARM build, on seven scenes at
  `turn` 0 and 1. Save states 20 frames before the end identical between ARM 0 / 1 / 2 and `main`.
- **Wrong guesses:** `r3demit=2` always makes the offer. Those seven scenes hardly exercise it, so a scripted run opens and
  closes the Platinum menu, a sub-screen and texts over the 3D view (about 600 frames): 24 pictures sent with the default and 49 with
  `r3demit=2`, partly covered, all frames and sound identical to `main`.
- `r3demit=2` from boot on eight games (1,300-2,500 frames, PC): identical, but none of them sent a picture.
- Tests added: `tests/v35_view.c` checks every sent picture against its tokens (plain, recorded, fetched, painted over, retried)
  and the ARM kernels against the C ones, with tokens at any halfword; `v2d` checks sent strips in both outputs, windows, a
  batch split at an odd line, a capture, and a picture sent to another target. No test forces a palette overflow with a target
  offered, or loads a state between the raster and the 2D batch.
- **On the calculator:** verified on a real TI-Nspire CX II at 396 MHz (`clock=set396`, `cache=2M`, `platinum.ndz.tns` 299
  frames): all four runs (`turn=1` `r3demit=0/1` and `turn=0` `r3demit=0/1`) passed with identical video and audio hashes
  (`top=647658ac`, `all=d7640b25`, `audio=29c6994f`, `r3demit pictures=128 strips=6144`).

## Tried on the way

- The first build put the new code inside `g2d_fast.c`, `gpu.cpp` and `gpu_2d_g2d.cpp`; all three lost their profile.
- The kernels' helpers inlined into the raster gave 0.00-0.07 ms more on the Platinum scenes, but moved the code behind them by
  up to 21 KB. They are out of line; most of that code now moves by a few hundred bytes.
- An 8-row 4-word-`STM` kernel with a 4 KB `uint32_t` LUT in `scanRows` SRAM for `v35_fetch` cut instructions by ~12K/frame on
  `plat-walk-long` but raised CPI (`1.60 -> 2.49`, `+0.06 ms` slower) because 4 KB of rows (`+2048` set aliasing across 2 ways)
  plus a 4 KB LUT filled all 4 ways of the 8 KB D-cache. Even 4-row `uint32_t` LUT raised CPI to `1.88`. Keeping the 2 KB
  `uint16_t` LUT in `scanRows + 6144` SRAM gave the best D-cache residency (`1.59` CPI on `r3df_lcd_tokens_arm`, `1.56` on
  pipelined `r3df_lcd_rows_arm`) and gained an extra `-0.06..-0.09 ms` at `turn=1` over the initial `.bss` version.
