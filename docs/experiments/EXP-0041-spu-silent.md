---
id: EXP-0041
title: No sound device, no mixing: the SPU's silent mode
status: partial
area: spu
date: 2026-11-29
branch: m6/spu3
result: silent mode 1 (exact but for capture buffers) kept as NDS_OPT_SPU_SILENT (FE_API 7): SPU bucket 4.9-9.5 -> 0.5-0.9 model ms, whole frame -6.6 to -14.5 ms; mode 2 (one event at the next observable sample) kept only as a test switch
source: FINDINGS Part 30; DEVNOTES "No sound device: no mixing"
---

## What was asked

On the calculator the SPU took 6.3 ms of a 64 ms NSMB World 1-1 frame (JIT on) with no sound device attached. Stop
mixing when nothing can play the sound, without changing anything the game can observe.

## Design

- **What the game can read does not depend on any sample value**: busy bits fall when a one-shot channel's or
  capture unit's position reaches its end; positions move by timers alone. So silent mode reads, decodes, mixes and
  stores nothing; each channel keeps its state at an anchor sample and is brought up to date by arithmetic (timer
  steps 1 + (512 m - d) / r over m samples, positions in bytes or ADPCM nibbles, one-shot end samples planned).
- **ADPCM decoders and noise generators** are kept behind and brought up to date exactly only when needed (state
  save, switch back to mixing, layout changes); the noise LFSR has period 32,767. So switching back to mixing is exact.
- **Capture units store nothing**; their positions, timers and bit 7 stay exact.
- **Mode 1**: the event every sample stays (same events, same slices). **Mode 2** (slice mode only): one
  NDS_SPU_SAMPLE event at the next sample where something is due, or 2^17 samples on; needs `Core::unschedule`.
- A sound ring (`tapEnable`) switches silent mode off. State format unchanged; a save flushes first.

## The capture question

The ARM9 code reading the capture buffers (NSMB pc 0x20609e4, MKDS 0x212f498) is the SDK capture-effect callback
(sound mode 1, a surround filter: L' = clamp(L + (L[-2] - R[-2])), R' = clamp(R - (L[-2] - R[-2]))), which writes
every sample back to the same buffer, carries two pairs in a state block and flushes the buffers from its data cache.
No other code reads them. Over the whole key scripts (tools/spu/silent_cmp.sh, PC, slice + JIT + r3d=fast) with
`spusilent=1`: frames identical on nsmb (3,700), nsmb-map (5,100), nsmb-intro (1,600), nsmb-intro2 (1,100),
mkds-menu-L3 (1,700), platinum (19,360), plat-bag (19,500), plat-door (20,050); states differ only in the capture
buffers, the effect's carries and 3-24 bytes of its DTCM stack. **MKDS's race differs** from frame 2091 (369 of 2,460
frames: race timer 0:00.999 vs 0:00.990 at 2150, same race, karts slightly elsewhere). Cause measured: a throwaway build
mixing as always but dropping the capture stores (SPU_NOCAP, not kept) diverges at the same frame; the first
difference in the device event log is an ARM9 IPC read 147 cycles earlier at frame 86. The effect's instruction count
depends on the data (`bmi`, the clamps). Decision: skip the stores (they are sound data); an exact cheap capture is
impossible since its values are the mix. Platinum also captures, outside the bench window (SNDCAP0/1DAD 0x21BDAD8 /
0x21BE2D8, off by frame 19,359).

## How it was measured

`FUNCS=60 ENGINE=core` calc_speed runs of mkds, nsmb, platinum and nsmb-intro in the calculator's configuration
(`r3d=fast shown=top render=3 slices=1 jit=1`, build/bench/spu3.txt; + ` spusilent=1` / `=2`), qemu-arm -cpu arm926 +
the ARM926 plugin (fill=118, write=6, word=6, writeback=60); one build (be88a97) for off / 1 / 2, master cd9a998 for
the baseline; events from `make pc EVPROBE=1` with EVSTAT.

## Steps (insns / model ms [/ I / D-read misses]; spu bucket insns / ms)

| step | MKDS | NSMB | Platinum | nsmb-intro |
|---|---|---|---|---|
| master cd9a998 | 12,797,023 / 151.7 / 207,540 / 126,169; spu 758,404 / 8.17 | 4,338,034 / 63.1 / 96,706 / 52,811; spu 696,609 / 6.26 | 10,253,327 / 148.2 / 249,594 / 104,148; spu 439,416 / 4.75 | 17,396,334 / 238.7 / 381,816 / 176,535; spu 912,627 / 9.67 |
| mode 1, loop values decoded at each restart (96848f2, s1, superseded) | 12,286,124 / 143.3; spu 58,655 / 0.85 | 3,710,142 / 54.2; spu 81,654 / 0.69 | 9,846,667 / 139.1; spu 39,404 / 0.97 | 16,568,083 / 219.8; spu 99,233 / 1.19 |
| be88a97, switch off | 12,797,384 / 150.1 / 212,069 / 117,877; spu 759,677 / 8.04 | 4,338,793 / 62.2 / 97,253 / 50,002; spu 698,066 / 6.15 | 10,261,053 / 146.9 / 249,370 / 100,939; spu 440,753 / 4.86 | 17,400,977 / 232.0 / 374,631 / 163,666; spu 914,048 / 9.49 |
| be88a97, spusilent=1 | 12,240,575 / 141.8 / 196,810 / 111,424; spu 14,983 / 0.64 | 3,648,503 / 53.9 / 85,075 / 42,696; spu 19,853 / 0.46 | 9,831,862 / 140.3 / 239,684 / 93,995; spu 15,907 / 0.79 | 16,493,467 / 217.5 / 348,981 / 151,708; spu 17,703 / 0.86 |
| be88a97, spusilent=2 | 12,367,008 / 144.6 / 203,286 / 112,905; spu 3,658 / 0.13 (race differs) | 3,556,438 / 52.8 / 83,560 / 41,963; spu 8,844 / 0.17 | 9,734,628 / 138.4 / 236,717 / 92,224; spu 4,737 / 0.15 | 16,378,294 / 218.0 / 352,996 / 151,112; spu 6,494 / 0.20 |
| off -> mode 1 | -556,809 (-4.4%) / -8.3 ms | -690,290 (-15.9%) / -8.3 ms | -429,191 (-4.2%) / -6.6 ms | -907,510 (-5.2%) / -14.5 ms |
| mode 1 -> mode 2 | +126,433 / +2.8 (another race) | -92,065 / -1.1 | -97,234 / -1.9 | -115,173 / +0.5 |

- **Restarts, first version dropped**: decoding the old decoder's loop values at every ADPCM restart cost 62K insns a
  frame on NSMB. Kept (be88a97): keep the old decoder and decode it only if a save or switch-back comes before the new
  play reaches its loop position: NSMB spu bucket 81,654 -> 19,853.
- Mode 1's remaining spu bucket is the per-sample event's own code (~27 insns a sample, cold); sched stays 178,449
  insns on NSMB in mode 1, 145,601 in mode 2.

## Mode 2 measured apart

| scene | events off (SPU) | spusilent=1 | spusilent=2 |
|---|---|---|---|
| mkds | 3,448 (547.1; GX 1,966) | 3,526 (GX 2,033: race differs) | 3,070 (0.2; GX 2,111) |
| nsmb | 1,703 | 1,703 | 1,156 (0.3) |
| platinum | 3,445 | 3,445 | 2,898 (0.1) |
| nsmb-intro | 4,758 | 4,758 | 4,210 (0.3) |

Frames with mode 2: identical on mkds-menu-L3, platinum, plat-bag, plat-door; NSMB differs from frame 15 (1,869 of
3,700; MAE 0.03, Mario a pixel off), nsmb-map 3,112 of 5,100 (MAE 1.9 / 1.3), nsmb-intro 743 of 1,600 (MAE 0.12),
nsmb-intro2 243 of 1,100 (MAE 0.13); mkds from frame 1662 (701 of 2,460, MAE 32 / 37). The 547 events' slice and queue
part is worth 1.1 ms on NSMB and 1.9 ms on Platinum.

**Kept vs not**: mode 1 is the product (nearly all of the gain, changes no frame but MKDS's race start). **Mode 2 not
made the default**: it adds 1.1 / 1.9 ms but moves slice timing on every game; worth it only together with the other
class S switches (EXP-0040) and new slice goldens. It remains a test switch (`spusilent=2`).

## After merging master 863c637 (FE_API 7)

| scene | off | silent | change |
|---|---|---|---|
| mkds | 12,465,199 / 145.7; spu 759,677 / 7.88 | 11,893,803 / 138.5; spu 14,983 / 0.68 | -4.6% / -7.2 ms |
| nsmb | 4,266,275 / 60.9; spu 698,066 / 5.90 | 3,576,625 / 53.2; spu 19,853 / 0.45 | -16.2% / -7.7 ms |
| platinum | 10,148,352 / 140.2; spu 440,753 / 4.86 | 9,719,161 / 133.2; spu 15,907 / 0.82 | -4.2% / -7.0 ms |
| nsmb-intro | 16,495,343 / 218.8; spu 914,048 / 8.94 | 15,585,079 / 205.8; spu 17,703 / 0.82 | -5.5% / -13.0 ms |

PC frontend (delve.nds, 600 frames): spu bucket 0.08 ms a frame mixing, 0.01 silent. Sizes: nds4nspire.tns 961,168 ->
969,383 bytes; sizeof(Core) +1,224.

Contract: `NDS_OPT_SPU_SILENT = 1u << 6` and `int nds_core_spu_silent(int mode)` (src/fe/fe_api.h); the frontend
(src/app/app.c) opens silent unless Sound is On/Auto and something can play it, and switches when a device appears.
Rule: the core's mode follows "can anything play it", never the speed (silencing under Auto's low-speed mute would
loop).

## Gates

`make test` 53-54 suites (1,976,439 / 1,977,413 checks), `make test-games` 9 suites, 0 failed; spu_mix: mode 1 vs
NooDS with capture stores dropped on both (2.47M samples), modes switched at random (2.85M samples), 12 mutations each
fail it; switch off identical to master (frames, PCM, states); states saved in modes 0/1/2 load in every mode; JIT vs
slice interpreter identical with both modes; jit_lockstep 254,436,200 (mode 1) and 254,644,402 (mode 2) comparisons, 0
diverged.

## Pitfalls

- Headless `spusilent=N` must open without NDS_OPT_AUDIO, or the ring switches silent mode off on one core of a
  lockstep pair.
- The Spu is constructed before `Core::events`: mode 2's constructor must not touch the queue.
- The run loops erase an event after its task: never unschedule the SPU's event from inside its own task.
- A re-anchoring event of its own in mode 2 made a run from a state differ from the run that saved it.
