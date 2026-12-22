---
id: EXP-0099
title: "Platinum's CPU time, calculator against model: a first look"
status: measured
area: cpu
date: 2026-12-21
branch: step2-cpu-gap
result: "CPU and events 19.9 ms a frame on the calculator, about 15 on the model in the same buckets. Not a matched run: the cause is still open"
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

## What the matched run needs

Branch `autotest-timing` gives the autotest (`docs/CALC-AUTOTEST.md`, "Timed jobs") what it lacked: times by bucket in
CPU cycles, packed ROMs, a failure when the clock changes or the on-chip memory is refused, and the build's name in
every result. Its runner is also built for the model, so both sides time the same code round the same frames. It has
not run on a calculator yet.

**The run is made on battery.** With the cable in the CX II runs at 288 MHz, not 396 (EXP-0050). Cycles carry over for
the CPU and the memory, but not for timers, file reads and the LCD, so a cabled run converted to 396 is an estimate.
`clock=396` makes the calculator wait for the cable to be pulled and keep the result until it is back.

One job (`profruns=0,1,0`) from the bench's `boot.state`, on one clean commit, with the settings of
`tools/speed/shipped.txt`:

| Run | Setting | What it answers |
|---|---|---|
| 1 | `profclock=0` | the true time of a frame |
| 2 | `profclock=1` | which bucket holds the difference; less run 1, the profiler's cost |
| 3 | run 1 again | how much the calculator varies between runs (not measured yet) |

`tools/calib/step2.py` compares its buckets with the model's and says which are off by more than 10%. The same job with
the cable in then says how well cycles at 288 MHz stand for 396.

If the difference stays in `cpu`, repeat on both sides with `sram=0`, then with `audio=0` (which turns sound off only
from PR #32 on). A setting that changes the difference points to its cause.
