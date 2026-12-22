---
id: EXP-0099
title: "Platinum's CPU time, calculator against model: a first look"
status: measured
area: cpu
date: 2026-12-21
branch: step2-cpu-gap
result: "CPU and events 19.9 ms a frame on the calculator, about 14 on the model; 3D, geometry and 2D within 0.4 ms. Not a matched run: the cause is still open"
---

Step 2 of the plan "Platinum at 60 with no frameskip": explain the calculator's CPU time. It is done when one save
state, run on the model and on the calculator with the same build and settings, agrees within 10% in every subsystem,
or the cause of the difference is known. **It is not done.** This is what the runs we already have say, and what the
matched run needs.

Report: [targeting performance improvements with autotesting](https://claude.ai/artifact/C52eaghHiopeWXdKgxcSBS).

## What was compared

| | Calculator | Model |
|---|---|---|
| Source | speed test log of 2026-12-16 | `tools/speed/bench.sh`, the standing scene (`platinum`) of PR #32, before its final commit |
| Clock | 396 MHz, on battery | 396 MHz |
| Build | `5a3ac9b` | PR #32's branch |
| Frames | 18426-19025 | 19060-19359 |
| Screens drawn | both | top |
| Sound | silent | on |

Build, frames, screens and sound all differ, so a difference between the columns is a lead, not a result.

## Numbers

Platinum, every frame drawn, ms a frame:

| Subsystem | Calculator | Model | Difference |
|---|---:|---:|---:|
| CPU and events (`cpu` 16.79, `evt` 1.61, `vline` 1.54) | 19.9 | about 14 | about 6 |
| 3D drawing with the view cache | 10.1 | about 9.9 | 0.2 |
| Geometry | 4.6 | 4.2 | 0.4 |
| 2D | 1.4 | 1.5 | -0.1 |
| DMA | 0.7 | 0.2 | 0.5 |

The calculator's whole frame was 41.06 ms, with 3.67 ms of it presenting the picture and 0.49 ms input; the model's was
30.0 ms and has neither.

## What it says

- **The difference is in CPU and events.** 3D, geometry and 2D already agree closely.
- **It is about 6 ms, not the 7.2 that 16.8 against 9.6 suggests.** The calculator's `cpu` bucket also holds work the
  model's table lists under other names. The figures above group the two alike.
- **The profiler explains at most about 0.6 ms of it:** 1,273 bucket switches a frame at 488 ns each. Its small extra
  cost per scheduler task is not counted.
- **It looks general, not tied to the view.** `cpu` stayed between 16.1 and 18.6 ms while 3D drawing moved between 0.5
  and 21.6 ms.

## What the matched run needs

The autotest (`docs/CALC-AUTOTEST.md`) replays key presses from a save state, which the built-in speed test cannot. It
lacks:

1. **Frame times.** The bucket profiler (`profclock=`) is compiled only into the PC's present-model build. On the
   calculator it has to use the calculator's timer and print the mean, the 95th percentile and the buckets as `note`
   lines, which `tools/calc_run.sh` leaves out of a golden compare.
2. **Packed ROMs.** `src/fe/rom_flat.c` opens a plain `.nds` only. Platinum's is 128 MB, more than the calculator's
   storage; packed it is 54 MB. The app's reader (`src/app/romsrc.c`) has to be linked in.
3. **Times in cycles.** The autotest runs with the cable in, and the CX II then runs at 288 MHz, not the 396 it has on
   battery (EXP-0050). The goal, 60 fps, is at 396. Memory speeds up with the CPU clock (`src/app/dev/nspire_clock.c`),
   so a job has to print its clock and its times in cycles, which compare with the model's: ms at 396 = ms at 288 x
   288 / 396. A job whose clock is neither 288 nor 396, or changed on the way, has to fail.

Then three jobs from the bench's `boot.state`, on one clean commit, with the settings of `tools/speed/shipped.txt`
(PR #32), `rom=stream` among them:

| Job | Setting | What it answers |
|---|---|---|
| 1 | `profclock=0` | the true time of a frame |
| 2 | `profclock=1` | which bucket holds the difference; less job 1, the profiler's cost |
| 3 | job 1 again | how much the calculator varies between runs (not measured yet) |

The conversion is itself to be checked: one speed test on battery, at 396 MHz, of a scene the autotest also timed. What
does not follow the CPU clock (timers, flash reads, the LCD) would show there.

If the difference stays in `cpu`, repeat on both sides with `sram=0`, then with `audio=0` (which turns sound off only
from PR #32 on). A setting that changes the difference points to its cause.
