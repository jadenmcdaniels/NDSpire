---
id: EXP-0102
title: "Common Nintendo SDK routines run natively: the count, and the one loop that was worth building"
status: partial
area: jit
date: 2026-12-22
branch: sdk-count
bar: 2 ms a frame to gain, or step 3 is not built as a whole
predicted: "0.4 ms a frame on Platinum from the copy loops (a goal set from the first count, not a what-if)"
result: "0.39 to 0.43 ms on three of four Platinum scenes at two memory layouts, ratio 1.0; plat-bag, NSMB and Mario Kart gain nothing. All of it is the word-send loop. Under the 2 ms bar: step 3 stops here"
---

Step 3 of the plan "Platinum at 60 with no frameskip": recognise SDK routines that many games share and run native
code in place of their translation. The plan says to count first and to build only for 2 ms a frame or more. The first
count, from an existing profile, put the likely gain at 1.0 to 1.3 ms. The copy loops were built anyway, to see.

## What was built

| Target | Outcome |
|---|---|
| `MIi_CpuSend32`, words to the 3D engine | **Kept: about 0.4 ms a frame** |
| A branch around one instruction, joined into its block (any game) | Kept: no gain alone (+0.9 to -0.03%). The send run also takes the loop in this form |
| `MIi_CpuCopy16` to sprite memory | Built and removed: no gain. Platinum copies about 2 halfwords a call |
| Setup of the 3D send; interrupts off / on | Not built (goals 0.3 and 0.1 ms) |

- **The send run** (`src/core/jit/jit_emit.c` `jit_send_match`, `jit_send_emit`). At the loop's head, whole iterations go
  at once: as many as the words left, the source page, the 3D word stage and the time slice allow. It matches the
  loop's exact instructions, with Platinum's branches or with conditional instructions.
- **Switches**: `join=0|1`, and bit 2 of `sdkleaf=` for the send run. Both are on by default.
- EXP-0082's cap of 0.48 ms on sending 3D words in bulk no longer holds as it was reasoned: the words now go to a stage
  in memory first. The gain is still close to it.

## Result

Model ms a frame, the same program with both parts off and on, in the normal link order and a shuffled one
(`LAYOUT_SEED=1`):

| Scene | Off | On | Gain | Gain, second layout |
|---|---:|---:|---:|---:|
| platinum | 25.842 | 25.453 | **0.39** | **0.41** |
| plat-walk-long | 19.859 | 19.447 | **0.41** | **0.43** |
| plat-door | 15.905 | 15.516 | **0.39** | **0.38** |
| plat-bag | 8.347 | 8.362 | -0.02 | -0.01 |
| nsmb | 25.697 | 25.686 | 0.01 | 0.02 |
| mkds | 100.770 | 100.842 | -0.07 | -0.06 |

Predicted / measured: 0.4 / 0.39 to 0.43 ms, ratio 1.0, on the three Platinum scenes that draw 3D.

**Against `main` the branch gains less, and two scenes are slower:**

| Scene | main | Branch | Change | Noise band |
|---|---:|---:|---:|---:|
| platinum | 25.648 | 25.453 | -0.76% | 0.33% |
| plat-walk-long | 19.768 | 19.447 | -1.62% | 0.39% |
| plat-door | 15.787 | 15.516 | -1.72% | 0.47% |
| plat-bag | 8.305 | 8.362 | **+0.69%** | 0.36% |
| nsmb | 25.616 | 25.686 | +0.27% | 0.61% |
| mkds | 100.421 | 100.842 | **+0.42%** | 0.36% |

- **Mario Kart: the lost profile.** `analyze` and `interp` changed, so their GCC profile no longer matches and they are
  built without it. With no profile on either side Mario Kart is level (+0.05%).
- **plat-bag: code placement.** It stays slower without a profile (+1.24%), yet runs 0.2% fewer instructions. Most of the
  extra time is in functions that execute exactly as many instructions as on `main` (`sram_io_check`,
  `Dma::transfer`). What moved them was not looked for.
- The two comparisons without a profile were made just before the last change to the run's on / off switch.

## Checks

- **Same output, off against on:** pictures, sound and two save states each on all six scenes.
- **Lockstep:** 11 scenes, 0 diverged. Its programs log every store, and the send run steps aside for that log, so
  this covers the join. The send run rests on the identity runs above and on the suite `jit_send`.
- **Unit tests:** 74 suites, 0 failed (`noods_memmap` skipped, it needs the reference tree). New suite `jit_send`.
- **Independent review: three rounds, two timing defects found and fixed.** Both let the run start before the loop's own
  store had its direct path. That skipped a write of the emulated time, which can move an ARM7 interrupt. The run is now
  switched on only while that store has it (`jit_send_gate`). The last round found nothing.
- **Not covered:** no test promotes a block to on-chip memory with the run on; the review found it safe by reading.
  Nothing has run on the calculator yet.

## The first count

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

## The second count

On current `main` with `tools/calib/measured_timings.txt`, `platinum` (300 frames) and `plat-walk-long` (256 frames). The
profiler accepts the timings, and its instructions and cycles equal the plain run's exactly. On a drawing frame of
`platinum`:

| Loop | Work | Cost each | Time |
|---|---:|---:|---:|
| `MIi_CpuSend32` | 3,391 words | 98 cycles | 0.84 ms |
| `MIi_CpuCopy16` to sprite memory | 988 halfwords | 150 cycles | 0.37 ms |

The other groups were not sized again, and plat-door, plat-bag, NSMB and Mario Kart were not counted.

## Where to go

1. **Stop step 3 here.** The two parts not built had goals of 0.3 and 0.1 ms. With them the total would be about 0.8 ms.
2. **Guest memory through the memory unit (plan step 4)** is next: estimated at 2.9 ms on a drawing frame and 1.8 on a
   light one (EXP-0063), for every game.
3. **Before a release:** retrain the profile (`tools/calib/pgo.py --export`), then bench plat-bag and Mario Kart again.

Not worth another try as they were: interrupt entry and return (EXP-0065, EXP-0084, EXP-0097).
