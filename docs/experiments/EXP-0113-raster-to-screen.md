---
id: EXP-0113
title: "The 3D raster writes pure 3D pictures into the output itself"
status: kept
area: r3d
date: 2026-12-24
branch: sram-emit
bar: beats the noise band at two layouts, no scene slower beyond its band, every frame, sound and save state exact
predicted: "0.4-0.7 ms on platinum, 0.2-0.4 ms on walks (W1.3)"
result: "turn=0: platinum -0.61 / -0.57 ms, plat-walk -0.63 / -0.58, plat-walk-long -0.77 / -0.74, plat-door -0.26 / -0.21 (layouts 0 / 1). turn=1, as the calculator plays: platinum only -0.15 / -0.12, plat-walk -0.21 / -0.16, plat-walk-long -0.29 / -0.26, plat-door -0.07 / -0.03 (inside its band)"
---

Roadmap W1.3. The packed 3D raster finishes four rows at a time in on-chip memory and writes them to SDRAM as 96 KB of colour
tokens. The 2D batch later read all of them back to look up the colours and write the output. Now the raster writes the output
while it has the rows, and the 2D batch leaves those strips alone. On by default; headless `r3demit=0` turns it off.

## Design

- **The target is a guess (`gpu_emit.cpp`).** The raster runs at line 215, the 2D batch at line 192 of the next frame. The
  offer is made when engine A's screen is shown and at least 96 lines of its last drawn picture were the 3D lines themselves.
  `Gpu::turnLatch` ends it at line 0, so 3D drawn late never writes over finished lines.
- **A wrong guess costs time only.** The tokens are still written. The 2D batch skips a strip only when it is pure 3D and
  `r3df_lcd.sent` is the target it draws to (`g2d_lcd.c`); every other strip is drawn from the tokens as before.
- **All three kinds of packed picture:**
  - Plain and recorded: each band goes out from `zr` before its edge marking, which then patches tokens and output
    (`r3df_pal_lcd_band`, `r3df_pal_edge_lcd_arm`).
  - View-cache hits: `v35_fetch` sends each four-row block as soon as it is decoded, while it is in the data cache. Pixels
    painted later (characters, overlays) go to both places (`r3df_lcd_put`).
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
| platinum | 24.886 / 24.844 | 24.280 / 24.273 | **-0.61 / -0.57** | 25.838 / 25.793 | 25.684 / 25.676 | **-0.15 / -0.12** | 0.09 |
| plat-walk | 19.137 / 19.102 | 18.504 / 18.518 | **-0.63 / -0.58** | 20.042 / 20.005 | 19.831 / 19.844 | **-0.21 / -0.16** | - |
| plat-walk-long | 18.787 / 18.759 | 18.013 / 18.023 | **-0.77 / -0.74** | 19.759 / 19.731 | 19.465 / 19.470 | **-0.29 / -0.26** | 0.08 |
| plat-door | 15.320 / 15.307 | 15.065 / 15.094 | **-0.26 / -0.21** | 15.711 / 15.698 | 15.641 / 15.670 | -0.07 / -0.03 | 0.07 |
| plat-bag | 8.349 / 8.332 | 8.356 / 8.330 | +0.01 / 0.00 | 9.471 / 9.454 | 9.477 / 9.453 | +0.01 / 0.00 | 0.03 |
| nsmb | 25.662 / 25.710 | 25.680 / 25.723 | +0.02 / +0.01 | 28.877 / 28.932 | 28.896 / 28.939 | +0.02 / +0.01 | 0.16 |
| mkds | 100.495 / 100.567 | 100.687 / 100.658 | +0.19 / +0.09 | 104.645 / 104.704 | 104.831 / 104.794 | +0.19 / +0.09 | 0.36 |

Bands are from `tools/speed/noise.txt`, measured at `turn=0`; `plat-walk` has none.

**Why `turn=1` gains less.** On `platinum` (layout 1) `g2d_turn8_tokens` cost 0.69 ms and is gone, but writing the LCD words
from the raster costs 0.37 ms: only the read-back and lookup from SDRAM were saved. At `turn=0` the old path cost 0.85 ms in
`g2d_f_emit_direct` alone, plus a copy, against 0.32 ms now. The forecast's 0.4-0.7 ms holds for `turn=0` only.

**What is left.** The tokens are still written. `r3df_pal_pack_arm` is 0.40 ms on `platinum` and 0.14 ms on `plat-walk-long`,
which also finds the edge and coverage masks. Only plain pictures could go without the tokens (63 of 129 on `platinum`), and a
wrong guess, a capture or a state load would then have nothing exact to read. Not tried.

### Other games

Held-out and boot scenes, change in ms at layouts 0 / 1: cvdos +0.10 / -0.01, zeldaph -0.60 / +0.33, mph -0.28 / -0.05,
acww -0.17 / -0.09, nsmb-boot -0.04 / -0.09, all inside their bands. Three scenes moved more than 1 % in some layout, so they
were run at five. Both sides vary with the layout alone:

| Scene | main, layouts 0-4 | new, layouts 0-4 | median change |
|---|---|---|---:|
| sm64ds | 90.31 90.04 90.27 93.30 93.26 | 90.20 93.00 90.28 93.32 90.29 | -0.02 |
| mkds-boot | 16.97 17.19 17.08 17.11 17.21 | 17.25 16.80 16.77 17.24 17.92 | +0.14 |
| platinum-boot | 13.13 13.11 13.10 13.40 13.16 | 13.04 13.18 13.04 13.10 13.12 | -0.03 |

`mkds-boot` at layout 4 is the one result outside its band (+0.72 ms, band 0.31); it sends no pictures, and its mean over the
five is +0.09 ms. `heldout_check.sh` compares one layout against a 1 % limit and would report `mkds-boot` at layout 0
(+1.66 %, inside the scene's 1.82 % band). The scenes were run through `bench.sh` directly, not by that script.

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
- Not run on a calculator. The LCD buffer the raster writes is the frontend's next one, handed over after the LCD has left it.

## Tried on the way

- The first build put the new code inside `g2d_fast.c`, `gpu.cpp` and `gpu_2d_g2d.cpp`; all three lost their profile.
- The kernels' helpers inlined into the raster gave 0.00-0.07 ms more on the Platinum scenes, but moved the code behind them by
  up to 21 KB. They are out of line; most of that code now moves by a few hundred bytes.
