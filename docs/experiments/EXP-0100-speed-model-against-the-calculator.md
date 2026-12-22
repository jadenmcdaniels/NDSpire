---
id: EXP-0100
title: The speed model's memory, measured on the calculator
status: measured
area: host
date: 2026-12-22
branch: calib-games
result: "A line fill costs 104 to 121 cycles, not 158 to 214. Over 7 scenes of 6 games the model goes from 11.6% too slow (3 to 20) to 5.2% too fast (0.3 to 12.5)"
---

Asked: why is the ARM926 model too slow against matched calculator runs (EXP-0099)? Its costs were partly fitted to
one log. Here they are measured, one kind of access at a time, and then checked on whole games.

## How

- `memprobe` (`src/fe/autotest_probe.c`): 90 small kernels, the same machine code on the calculator (396 MHz,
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

396 MHz, 299 frames, every frame drawn, the profiler off, without the calculator's file reads (the model has none).

| Scene | Calculator, ms | Model before | Model now |
|---|---:|---:|---:|
| platinum | 25.9 | 29.9 (+15.5%) | 25.0 (-3.7%) |
| mkds | 102.5 | 123.4 (+20.3%) | 98.5 (-4.0%) |
| mkds-menu-L3 | 11.1 | 12.3 (+10.9%) | 11.0 (-0.3%) |
| sm64ds (held out) | 92.2 | 95.2 (+3.3%) | 85.1 (-7.7%) |
| zeldaph (held out) | 143.7 | 167.3 (+16.4%) | 139.9 (-2.6%) |
| mph (held out) | 50.4 | 55.3 (+9.8%) | 47.5 (-5.7%) |
| cvdos (held out) | 40.0 | 42.0 (+5.2%) | 35.0 (-12.5%) |

The costs come from the kernels, not from these scenes. One was found through them: `mph` and `zeldaph` showed that the
line past a branch must be kept; a kernel then measured it. No emulator change was picked by a held-out scene.

## Still open

- The model is now a little too fast everywhere. `cvdos` is the worst: its `cpu` bucket is 27.1 against 31.7 ms.
- `dma` is about 20% too fast (0.1 to 0.6 ms a frame).
- `tools/speed/bench.sh` and `layout_sim.c` still use the old costs. Changing them moves every published figure.
