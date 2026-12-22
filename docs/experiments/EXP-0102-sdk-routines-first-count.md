---
id: EXP-0102
title: "Common Nintendo SDK routines run natively: a first count, and where to go next"
status: measured
area: jit
date: 2026-12-22
branch: sdk-count
bar: 2 ms a frame to gain, or step 3 is not built as a whole
result: "About 2.5 ms a frame is spent in the candidate routines on Platinum's long walk; an estimated 1.0 to 1.3 ms of it can go, under the bar. Next: a fresh count, then the copy loops as a general JIT change"
---

Step 3 of the plan "Platinum at 60 with no frameskip": recognise SDK routines that many games share and run native
code in place of their translation. The plan says to count first and to build only for 2 ms a frame or more. This is a
first count from an existing profile. Nothing was built.

## The count

Model ms a frame, CPU side only (translated code, stubs, C helpers); 3D engine, sound and other device work is left out.
It is the time spent in the routines, **not the saving**.

| Group | Drawing frame | Light frame | Average | Average x 0.79 |
|---|---:|---:|---:|---:|
| A. Copies, fills, word sends (`MIi_Cpu*`) | 2.13 | 0.00 | 1.07 | 0.84 |
| B. Background 3D send (`MI_SendGXCommandAsync`) and its interrupt setup | 1.65 | 0.00 | 0.83 | 0.65 |
| C. Interrupt dispatch and return | 1.09 | 0.23 | 0.66 | 0.52 |
| D. `OS_DisableInterrupts`, `OS_RestoreInterrupts` | 0.69 | 0.01 | 0.35 | 0.28 |
| E. 3D command buffer (`NNS_G3dGeBufferOP_N3`) | 0.54 | 0.00 | 0.27 | 0.21 |
| **A to E** | **6.10** | **0.24** | **3.17** | **2.51** |
| All ARM9 code | 15.86 | 1.28 | 8.57 | 6.77 |

- **Reaching 2 ms means removing 80% of A to E.** Much of that time is work a native version still does. The estimate is
  40 to 50% removed, 1.0 to 1.3 ms. It is a judgement, not a what-if run.
- **Two loops stand out.** `MIi_CpuSend32` and `MIi_CpuCopy16` make 36% of a drawing frame's block entries. Platinum's
  versions branch around single instructions, so one word goes through up to 6 tiny blocks.
- **Few exact matches across games.** The save states of 7 other games (NSMB, Mario Kart, Animal Crossing, Castlevania,
  Hunters, Mario 64 DS, Phantom Hourglass) were searched for Platinum's code words. All 7 have D. None has Platinum's
  copy routines, 3D send or command buffer: each SDK version would need its own entry.
- The interrupt-mask routines already run natively (`sdkleaf`, `src/core/jit/jit_emit.c`). Their remaining time is in B.

## How far to trust it

- One scene: Platinum's long walk, 256 frames from 19123, half of them drawing frames.
- The profile is from 2026-12-14, on an older build with the old memory costs. 0.79 is the model's whole `cpu` bucket
  after and before the measured costs (10.55 / 13.35, EXP-0099); single routines can scale differently.
- Routines were named by reading the code in a save state. Totals come from `tools/cpu/cpu_ctx.py` data, grouped by the
  block that owns the time. They add up to the model's frame. A second profile of the same run did not (64.3 against
  54.7 ms) and was not used.

## Where to go

1. **Count again on current `main`.** Four Platinum scenes, NSMB and Mario Kart, with `tools/calib/measured_timings.txt`.
   Check first that the profiler accepts those timings and that its totals match the model. Size each target below with
   a what-if.
2. **Copy loops, as a general JIT change (goal 0.4 ms).** Join a branch around one instruction into its block. No SDK
   signature is needed, so any game with that shape gains.
3. **Setup of the 3D send (goal 0.3 ms).** `OS_SetIrqFunction`, `OS_GetIrqFunction` and the send's bookkeeping. One entry
   per SDK version.
4. **D as an SDK routine (goal 0.1 ms).** Small, but the same code is in all 8 games.
5. **Then guest memory through the memory unit (plan step 4).** Estimated at 2.9 ms on a drawing frame and 1.8 on a light one
   (EXP-0063), for every game. Go there directly if the new count stays under 2 ms, after item 2 at most.

Not worth another try as they were: interrupt entry and return (EXP-0065, EXP-0084, EXP-0097), and 3D words sent in bulk
(EXP-0068 was slower, EXP-0082 was capped at 0.48 ms).

Any build keeps pictures, sound, save states and guest timing identical, has a runtime switch, and must beat the noise
band at two memory layouts with NSMB and Mario Kart no slower. JIT output changes get an independent review before they
run on the calculator.

## Open decision

If the new count stays under 2 ms: stop step 3, or still build the copy loops? Recommended: build the copy loops only,
then go to step 4.
