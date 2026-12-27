---
id: EXP-0102
title: "Common Nintendo SDK routines run natively: the count, and the one loop that was worth building"
status: partial
area: jit
date: 2026-12-22
branch: sdk-count
bar: 2 ms a frame to gain, or step 3 is not built as a whole
predicted: "0.4 ms a frame on Platinum from the copy loops (a goal set from the first count, not a what-if)"
result: "Against main 0.34 to 0.40 ms on three of four Platinum scenes at two memory layouts, ratio 0.9 to 1.0; no scene of 21 slower beyond its noise band. All of it is the word-send loop. Under the 2 ms bar: step 3 stops here"
---

Step 3 of the plan "Platinum at 60 with no frameskip": recognise SDK routines that many games share and run native
code in place of their translation. The plan says to count first and to build only for 2 ms a frame or more. The first
count, from an existing profile, put the likely gain at 1.0 to 1.3 ms. The copy loops were built anyway, to see.

## What was built

| Target | Outcome |
|---|---|
| `MIi_CpuSend32`, words to the 3D engine | **Kept: about 0.4 ms a frame** |
| A branch around one instruction, joined into its block (any game) | Kept: joining only the send loop cost plat-door 0.1 ms of its gain. The send run also takes the loop in this form |
| `MIi_CpuCopy16` to sprite memory | Built and removed: no gain. Platinum copies about 2 halfwords a call |
| Setup of the 3D send; interrupts off / on | Not built (goals 0.3 and 0.1 ms) |

- **The send run** (`src/core/jit/jit_emit.c` `jit_send_match`, `jit_send_emit`). At the loop's head, whole iterations go
  at once: as many as the words left, the source page, the 3D word stage and the time slice allow. It matches the
  loop's exact instructions, with Platinum's branches or with conditional instructions.
- **Switches**: `sdkleaf=`, bit 2 for the send run and bit 4 for the join. Both are on by default.
- EXP-0082's cap of 0.48 ms on sending 3D words in bulk no longer holds as it was reasoned: the words now go to a stage
  in memory first. The gain is still close to it.

## Result

Model ms a frame against `main` (44a0018), in the normal link order and a shuffled one (`LAYOUT_SEED=1`):

| Scene | main | Branch | Change | Change, second layout | Noise band |
|---|---:|---:|---:|---:|---:|
| platinum | 25.648 | 25.307 | **-1.33%** | **-1.36%** | 0.33% |
| plat-walk-long | 19.768 | 19.379 | **-1.97%** | **-2.04%** | 0.39% |
| plat-door | 15.787 | 15.427 | **-2.28%** | **-2.45%** | 0.47% |
| nsmb-map | 95.783 | 95.058 | **-0.76%** | | 0.31% |
| nsmb-intro2 | 55.258 | 55.037 | **-0.40%** | | 0.34% |
| plat-bag | 8.305 | 8.319 | +0.17% | -0.20% | 0.36% |
| nsmb | 25.616 | 25.638 | +0.08% | -0.33% | 0.61% |
| mkds | 100.421 | 100.444 | +0.02% | -0.18% | 0.36% |
| nmap | 16.756 | 16.745 | -0.07% | -0.28% | 3.51% |
| minecraftds | 37.030 | 36.987 | -0.12% | +0.26% | 0.29% |

The other 11 of the PR bench's 21 scenes are inside their bands, the most +0.82% on mkds-boot (band 1.82%).
Predicted / measured: 0.4 / 0.34 to 0.40 ms, ratio 0.9 to 1.0, on the three Platinum scenes that draw 3D.

## The loss of the first versions, and its cause

Before the last change nmap was 4.7% slower, and NSMB and Mario Kart 0.1 to 0.2% at every link order, with the same
instruction counts. With both parts switched off nearly all of the NSMB and Mario Kart loss stayed: it was the added code, not what it does.

1. **It moved the hand-ordered code.** `an_scan` and `jit_emit_block` grew inside it, and `interp_drive` lay 1.1 KB further
   on: 180,000 to 238,000 cycles a frame on nmap. **`LAYOUT_SEED` does not shuffle that code**, so five link orders
   that agree are not five samples of it.
2. **`analyze.c` and `interp.c` had changed**, so the profile had to be made again, and the 3D code was compiled differently.

Now `analyze.c` is `main`'s and `interp.c` calls another function, so `main`'s profile holds and is not retrained. The new
code is in the fixed cold block's spare room (`NDS_COLD_FN`, `src/core/cpu/scan_join.h`). No function before the hot code grew;
what a few lost in size is padded in `pgo/hot_tns.ld`. `interp_drive` and nearly all other code have `main`'s addresses, in the
calculator's link too. **The paddings are sizes of this source:** when `pgo.py --export` writes `hot_tns.ld` again they and
the placement of `interp_scan_block`, `jit_head` and `.jitcold` need another look (`tools/speed/symdiff.py`).

A call into the cold block for each translated block cost plat-bag 0.3%: one word is tested beside the hot code first.
The send run is built only once the 3D engine has recorded (`jit_gxq_seen`): Mario Kart has the loop but never opens
the word stage.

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
- **Not covered:** no test promotes a block to on-chip memory with the run on. By reading it is safe: the block is translated
  again with the run off, and the old copy loses its thunks before its entries are closed.

## On the calculator

One CX II, build 7b87c8d, the `platinum` scene (299 frames from 19061) at 396 MHz (`clock=set396`), `cache=1M`. Three jobs each way,
two runs a job, the server started again before each job. Off is the same build with `sdkleaf=1`, not `main`.

| | Job 1 | Job 2 | Job 3 | Mean |
|---|---:|---:|---:|---:|
| On (`sdkleaf=7`) | 27.36 ms | 27.36 ms | 27.40 ms | **27.37 ms** |
| Off (`sdkleaf=1`) | 27.91 ms | 27.77 ms | 27.94 ms | **27.88 ms** |

**0.50 ms a frame faster (1.8%)**; the slowest run with it on is faster than the fastest with it off. The final picture and
sound hashes are equal on and off. Jobs that did not get all of their memory (`sram_level2_partial`, `no_memory_dlcache` with
`cache=3M`) are not counted. No other scene or game was run there.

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

1. **Remaining SDK routines remain open (2026-12-23 update):** The original 2 ms single-shot bar has been retired
   ([ROADMAP.md](../ROADMAP.md)). The unbuilt pieces (`MI_SendGXCommandAsync` setup ~0.3 ms, interrupt-mask glue ~0.1 ms,
   and `NNS_G3dGeBufferOP_N3` ~0.2 ms) are small exact wins worth revisiting as cumulative gains. **Done in
   [EXP-0117](EXP-0117-native-sdk-routines.md):** built together they give 0.6 ms on Platinum.
2. **Guest memory through the memory unit** was sized in [EXP-0103](EXP-0103-guest-mmu-count.md) (`0.59–0.74 ms` on
   Platinum, `1.30 ms` on NSMB, `1.87 ms` on MKDS) and deferred behind lower-risk exact cuts.

Not worth another try as they were: interrupt entry and return (EXP-0065, EXP-0084, EXP-0097).
