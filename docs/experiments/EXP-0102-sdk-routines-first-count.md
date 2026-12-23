---
id: EXP-0102
title: "Common Nintendo SDK routines run natively: the count, and the one loop that was worth building"
status: partial
area: jit
date: 2026-12-22
branch: sdk-count
bar: 2 ms a frame to gain, or step 3 is not built as a whole
predicted: "0.4 ms a frame on Platinum from the copy loops (a goal set from the first count, not a what-if)"
result: "Against main 0.25 to 0.43 ms on three of four Platinum scenes at two memory layouts, ratio 0.6 to 1.1; plat-bag, NSMB and Mario Kart within the noise band. All of it is the word-send loop. Under the 2 ms bar: step 3 stops here"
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

Model ms a frame against `main`, both with a profile that matches their source, in the normal link order and a shuffled
one (`LAYOUT_SEED=1`):

| Scene | main | Branch | Change | Gain, ms | Gain, second layout | Noise band |
|---|---:|---:|---:|---:|---:|---:|
| platinum | 25.648 | 25.293 | -1.38% | **0.36** | **0.25** | 0.33% |
| plat-walk-long | 19.768 | 19.339 | -2.17% | **0.43** | **0.36** | 0.39% |
| plat-door | 15.787 | 15.413 | -2.37% | **0.37** | **0.35** | 0.47% |
| plat-bag | 8.305 | 8.328 | +0.28% | -0.02 | -0.01 | 0.36% |
| nsmb | 25.616 | 25.664 | +0.19% | -0.05 | -0.04 | 0.61% |
| mkds | 100.421 | 100.606 | +0.18% | -0.19 | -0.10 | 0.36% |

Predicted / measured: 0.4 / 0.25 to 0.43 ms, ratio 0.6 to 1.1, on the three Platinum scenes that draw 3D. The low one is
`platinum` in the second layout. With the parts off and on in one program (before the changes below) it was 0.38 to
0.43 ms on all three: the rest is placement.

NSMB and Mario Kart at five link orders, change against `main` in each:

| Scene | 0 | 1 | 2 | 3 | 4 | Mean |
|---|---:|---:|---:|---:|---:|---:|
| nsmb | +0.19% | +0.14% | +0.10% | +0.08% | +0.21% | +0.14% |
| mkds | +0.18% | +0.10% | +0.11% | +0.16% | +0.08% | +0.13% |

Each is inside its band, but all are above zero: about 0.1% is probably real, and its cause was not found.

## Three slowdowns found on the way

The first version was slower than `main` on plat-bag (+0.69%) and Mario Kart (+0.42%).

1. **The profile.** `interp.c` had changed, so GCC compiled it without its profile, and `interp_drive`, not touched
   here, grew by 30 KB. That moved the code and data after it: TLB misses were over half of the extra time on both scenes.
   The profile is retrained in this change. That alone brought plat-bag level.
2. **`an_scan` grew by 360 bytes** inside the hand-ordered warm code, and moved `Gpu3D::writeGxFifoRun` 344 bytes: 16,000 to
   26,000 cycles a frame more on NSMB and Mario Kart for the same instructions. The join check is now a function of
   its own, outside that code. **`LAYOUT_SEED` cannot show this:** it does not shuffle the ordered code.
3. **The send run on Mario Kart.** The game has the same loop, but its engine never records, so the word stage never opens and
   the run declined every time. Its code also moved the blocks after it, and the misses of the JIT's call-site cache went
   from 409 to 1,635. The run is now built only once the engine has recorded (`jit_gxq_seen`).

Tried and ruled out: the program being larger. `main` with 4 to 16 KB of unused bytes linked in was 0.05 to 0.11 ms slower on
Mario Kart, of 0.32.

## Checks

- **Same output:** pictures, sound and two save states each, off against on, on all six scenes. Pictures equal `main`'s.
- **Lockstep:** 11 scenes, 0 diverged. Its programs log every store, and the send run steps aside for that log, so
  this covers the join. The send run rests on the identity runs above and on the suite `jit_send`.
- **Unit tests:** 74 suites, 0 failed (`noods_memmap` skipped, it needs the reference tree). New suite `jit_send`.
- **From boot:** Platinum's run of 19,360 frames with no save state builds 6 blocks with the send run (39 native blocks, 33 with
  it off), so the gain does not depend on loading a state.
- **Independent review: two timing defects found and fixed, none in the last version.** Both let the run start before the
  loop's own store had its direct path. That skipped a write of the emulated time, which can move an ARM7 interrupt. The
  run is now switched on only while that store has it (`jit_send_gate`).
- **Known limit:** if a store site attaches the word stage before the engine's next plan, code translated earlier is not
  made again, and a loop in it stays without the run. That costs speed only.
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

Not worth another try as they were: interrupt entry and return (EXP-0065, EXP-0084, EXP-0097).
