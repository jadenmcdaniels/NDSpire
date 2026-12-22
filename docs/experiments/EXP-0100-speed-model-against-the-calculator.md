---
id: EXP-0100
title: The speed model's memory, measured on the calculator
status: measured
area: host
date: 2026-12-22
branch: calib-games
result: "A line fill costs 104 to 121 cycles, not 158 to 214. Over 13 scenes of 8 games the model goes from 15.0% too slow (3 to 44) to 5.2% too fast (0.3 to 12.5)"
---

Asked: why is the ARM926 model too slow against matched calculator runs (EXP-0099)? Its costs were partly fitted to
one log. Here they are measured, one kind of access at a time, and then checked on whole games.

## How

- `memprobe` (`src/fe/autotest_probe.c`): 113 small kernels, the same machine code on the calculator (396 MHz,
  `clock=set396`) and under the model (`tools/calib/memprobe.sh`). `tools/calib/memprobe.py` compares them. At 288 MHz
  they take the same cycles within a few percent.
- `tools/calib/slice.py` cuts a bench scene to the ROM pages it reads: 0.5 to 1.5 MB. All 15 play as the whole game does,
  every picture and the sound. `slices_on_calc.sh` runs them on the calculator, `model_scenes.sh` on the model,
  `scenes.py` compares.

## What the calculator does

| Cycles | Calculator | Model before |
|---|---:|---:|
| Code line from SDRAM, straight on / after a jump | 104 / 115 | 214 |
| Data line from SDRAM, same row / another row | 104 / 121 | 158 |
| Store, next line / another row of the same bank | 6 / 31 | 6 / 33 |
| Stores 64 to 1,056 bytes apart | 6 | 33 |
| Data line from on-chip memory | 20 | 26 |

- **A load waits for its word, not for the line**: about 90 cycles, then work goes on while the rest comes in.
- **A taken branch in the last two words of a line fetches the next line too**, at a full line's cost. The line is kept.
- MRS takes 2 cycles, MSR of the control bits 3, a load or store with a shifted offset 2, a multiply's result one
  more when used at once. Going on into the next cached line of code costs 1.

`tools/calib/measured_timings.txt` has the costs (`first=` turns the new memory on). `repl=random` is from the
calculator's control register, not from a kernel. Without `first=` the plugin gives what it gave.

## On games

396 MHz, 299 frames (`plat-walk-long`: 1,184), every frame drawn, the profiler off, without the calculator's file reads (the model has none).

| Scene | Calculator, ms a frame | Model before | Model now |
|---|---:|---:|---:|
| platinum | 25.9 | +15.5% | -3.7% |
| plat-walk-long * | 20.1 | +15.1% | -5.2% |
| plat-bag * | 8.5 | +15.2% | -7.3% |
| nsmb * | 26.3 | +14.6% | -6.1% |
| nsmb-map * | 98.0 | +15.9% | -4.3% |
| nsmb-intro2 * | 57.0 | +9.3% | -5.9% |
| mkds | 102.5 | +20.3% | -4.0% |
| mkds-menu-L3 | 11.1 | +10.9% | -0.3% |
| acww * (held out) | 67.7 | +43.9% | -2.5% |
| zeldaph (held out) | 143.7 | +16.4% | -2.6% |
| mph (held out) | 50.4 | +9.8% | -5.7% |
| sm64ds (held out) | 92.2 | +3.3% | -7.7% |
| cvdos (held out) | 40.0 | +5.2% | -12.5% |
| **mean** | | **+15.0%** | **-5.2%** |

`*`: measured on the calculator after the model was finished. `plat-door` and `nsmb-intro` are not in the table: no run of
them had the whole on-chip memory and the display-list cache in both of its passes.

The costs come from the kernels, not from these scenes. One was found through them: `mph` and `zeldaph` showed that the
line past a branch must be kept; a kernel then measured it. No emulator change was picked by a held-out scene.

## Still open

- **The model is a little too fast on every scene**, so a small cost is still missing (found: EXP-0101). By bucket: `cpu` -8%, `geom` -6%,
  `3d` -4%, `2d` -1%. `cvdos` is the worst: its `cpu` bucket is 27.1 against 31.7 ms.
- **The autotest often loses speed it should have**: level 2 on-chip memory was refused when the arena landed in the
  megabyte at 0x13E00000 (4 of the 7 scenes that ran in one pass), and the display-list cache found no room. `plat-door` took 19.0 ms
  so, and 17.5 with it although the profiler was on. The app had the same faults: PR #36.
- `dma` is about 20% too fast (0.1 to 0.6 ms a frame).
- `tools/speed/bench.sh` and `layout_sim.c` still use the old costs. Changing them moves every published figure.
