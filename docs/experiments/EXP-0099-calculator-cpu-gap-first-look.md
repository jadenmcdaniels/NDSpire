---
id: EXP-0099
title: "Platinum's CPU time, calculator against model: a first look"
status: measured
area: cpu
date: 2026-12-21
branch: step2-cpu-gap
result: "No CPU gap. Matched runs at 396 MHz: a Platinum frame takes 27.9 ms on the calculator, 30.1 on the model; its cpu bucket 10.6 against 13.4. The model was too slow: its memory costs were about double the calculator's (PR 35)"
---

Step 2 of the plan "Platinum at 60 with no frameskip": explain the calculator's CPU time. It is done when one save
state, run on the model and on the calculator with the same build and settings, agrees within 10% in every subsystem,
or the cause of the difference is known. **The matched runs are made (next section): the calculator is not slower than
the model.** **The cause is known: the model charged too much for memory** (EXP-0100 and EXP-0101, PR #35). The sections after the next
one are the first look, from runs that did not match; their 5 to 6 ms gap is not real.

Report: [targeting performance improvements with autotesting](https://claude.ai/artifact/C52eaghHiopeWXdKgxcSBS).

## The matched runs (2026-12-22)

One save state, the settings of `tools/speed/shipped.txt` with a 3 MB ROM cache, 299 frames from 19061, 396 MHz, the
same runner on both sides (branch `autotest-timing`). Every calculator run drew the model's pictures and sound (the same
hashes).

| ms a frame | Calculator | Model |
|---|---:|---:|
| Profiler off, on battery | 27.94, 28.05 | 30.06 |
| Profiler off, cable in, the autotest's own 396 MHz | 27.92 | 30.06 |
| Profiler on (`profclock=1`), cable in | 29.27, 29.24 | 32.04 |

| Bucket (`profclock=1`) | Calculator | Model | Model against calculator |
|---|---:|---:|---:|
| `cpu` | 10.57 | 13.35 | +26% |
| `evt` | 0.41 | 0.60 | +46% |
| `vline` | 0.74 | 1.01 | +36% |
| `3d` | 9.89 | 10.62 | +7% |
| `geom` | 3.05 | 3.46 | +13% |
| `2d` | 1.24 | 1.43 | +15% |
| `spu` | 0.69 | 0.73 | +6% |
| `dma` | 0.46 | 0.55 | +20% |
| `romf` (file reads) | 1.93 | 0.01 | not in the model |

- **CPU and events take 11.7 ms on the calculator and 15.0 on the model.** The model is the slow side.
- **The whole frames look closer than they are**: the model has no file reads. Without them it is about 15% too slow.
- **It is not a problem of one bucket**: all of them are too slow on the model, `cpu` the most. The cause is below.
- The calculator repeats itself within 0.5%, and 396 MHz set by the autotest gives the battery's times.
- These frames hold no LCD time.

### Why the model was too slow

Its memory costs were fitted, not measured. Timing tests on the calculator (EXP-0100, PR #35) give 104 to 115 cycles
for a line of code from normal memory where the model had 214, and 104 to 121 for a line of data where it had 158. It
also held 64 recent addresses where the calculator has 8 for code and 8 for data (EXP-0101). With the measured costs and the same scene (2 MB ROM cache, file reads left out):

| Bucket | Calculator | Model, measured costs | Model against calculator |
|---|---:|---:|---:|
| Whole frame, profiler off | 25.90 | 25.73 | -1% |
| `cpu` | 10.56 | 10.55 | 0% |
| `evt` | 0.41 | 0.40 | -2% |
| `vline` | 0.70 | 0.76 | +9% |
| `3d` | 9.90 | 9.62 | -3% |
| `geom` | 3.04 | 2.92 | -4% |
| `2d` | 1.24 | 1.20 | -3% |
| `spu` | 0.69 | 0.77 | +12% |
| `dma` | 0.43 | 0.46 | +7% |

Only `spu` is off by more than 10%, by less than 0.1 ms.

### Two ways to lose speed without a word

Found because runs that should have been equal were not. The pictures stay the same in both.

| | A frame, profiler off | Why |
|---|---:|---|
| As it should be | 27.9 ms | |
| Level 2 on-chip memory refused for the arena | 32.0 ms | the arena's heap block fell in the megabyte at 0x13E00000, which the OS maps with small pages: 8 KB go on-chip, not 76 |
| No room for the 3D engine's display-list cache (443 KB) | 37.1 against 35.2 ms, both without on-chip memory | one failed `malloc`, not tried again |

The refusal came in 2 of 7 runs that asked for on-chip memory. The app uses the same code, and its memory check did not
count the display-list cache. PR #36 mends both; on the calculator the same scene then takes 26.8 ms, not 30.4 (1 MB ROM
cache).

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
- **The profiler's switches explain about 0.6 ms of it** (its whole cost is higher, see the next section): 1,273 bucket switches a frame at 488 ns each. Its small extra
  cost per scheduler task is not counted.
- **It looks general, not tied to the view.** `cpu` stayed between 16.1 and 18.6 ms while 3D drawing moved between 0.5
  and 21.6 ms.

## The model again, in the calculator's own buckets (2026-12-21)

The model's column above is sorted by function name, with the profiler off; the calculator's is the profiler's own
buckets, with it on. The same scene on the model with the profiler on (`profclock=1`, 299 frames from 19061):

| Bucket | Calculator | Model, as measured | Model, less its switches |
|---|---:|---:|---:|
| `cpu` | 16.79 | 13.36 | 13.22 |
| `evt` | 1.61 | 0.60 | 0.60 |
| `vline` | 1.54 | 1.06 | 0.98 |
| **CPU and events** | **19.9** | **15.0** | **14.8** |

- **The gap is about 5 ms, not 6.** Sorting alike and running the profiler on both sides takes about 1 ms off it.
- **The profiler costs more than its switches.** On the model a frame takes 29.89 ms without it and 32.18 with it:
  2.3 ms, of which its 704 switches are 0.3. So the 0.6 ms under "What it says" is too low an estimate, and the
  calculator's 41.06 ms frame is not its true speed: only a `profclock=0` run says that.
- Build, frames, screens and sound still differ from the calculator's run: this is still a lead, not a result.

## Still open

- Nothing of step 2. How often the app lost the on-chip memory or the display-list cache in real games was not counted.
