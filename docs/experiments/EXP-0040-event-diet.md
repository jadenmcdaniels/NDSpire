---
id: EXP-0040
title: The event diet: what a scheduler event costs, cheaper line/sample tasks, event-removal switches
status: partial
area: sched
date: 2026-11-29
branch: m6/ev1
result: an event costs 1,500-5,300 model cycles, 55-80% of it the task's own cold code; exact class E step kept (task cycles -29% / -26% / -17%); class S switches spuev / dmanow kept but default off (not exact); spuev=16 + dmanow + gxfast cut MKDS 132.4 -> 108.9 model ms
source: FINDINGS Part 24; DEVNOTES "The event diet"
---

## What was asked

Fewer scheduler events, most valuable first. The working assumption was ~3,000-4,000 cycles per event. Measured
first, then re-planned: **class E** = same events, cheaper tasks (exact); **class S** = event removals as slice-mode
switches, default off.

## How it was measured

Configuration calcjitskip (`FUNCS=60 SCENES=build/bench/games_calcjitskip.txt ENGINE=core JOBS=3
tools/speed/bench.sh`), qemu-arm -cpu arm926 + the ARM926 plugin (fill=118, write=6, word=6, writeback=60), per DS
frame.
- **No-op probes** in one build (`make EVPROBE=1`, headless `evprobe=N` as a run-time switch, labels ev-p0..ev-p3):
  `evprobe=1` one event a line 777 cycles after line start (263 a frame at new times); `=2` two a line; `=3` one a line
  scheduled from NDS_SCANLINE256 for the same cycle (no new deadline: only the queue's own cost).
- **Slices by deadline**: a temporary PC patch counting slice starts by the queue head's task. ARM9 slices a frame
  MKDS 3,149 / NSMB 888 / Platinum 3,431, of which the quantum set 160 / 80 / 129.
- Events by task and how many come while both CPUs are halted: `make pc EVPROBE=1`, `EVSTAT=FROM,TO`.

## Per-event cost

| scene | probe 0 (insns / model cycles / I-misses) | +263 at new times (1) | +526 at new times (2) | +263 at the HBlank's time (3) |
|---|---|---|---|---|
| MKDS | 9,516,854 / 52,870,115 / 225,231 | (window changed) | (window changed) | +18,176 / +109,513 / +378 = **416 cycles an event** |
| NSMB | 3,686,588 / 20,868,882 / 90,989 | +43,343 / +181,924 / +525 = **692** | +94,709 / +373,972 / +1,275 = 711 | +18,160 / +83,194 / +195 = **316** |
| Platinum | 7,491,164 / 54,901,121 / 280,857 | +39,849 / +234,112 / +1,405 = **890** | +110,173 / +935,895 / +5,134 | +18,172 / +66,158 / +457 = **252** |

The queue's part is 250-420 cycles; an event at a new time 700-900 with an empty task. Only 128 / 105 of the 263 probe
events came while a CPU was awake: **771 / 1,600 cycles per event that ends a slice** (NSMB / Platinum).

Per task (n = events a frame (of them both CPUs halted); queue, slice and handler in model cycles a frame):

| game | task | n | queue | slice | handler (per event) | all told ms (per event) |
|---|---|---|---|---|---|---|
| NSMB | NDS_SPU_SAMPLE | 547 (282) | 173K | 204K | 1,206K (2,204) | 4.00 (2,893) |
| NSMB | NDS_SCANLINE256 | 263 (137) | 83K | 97K | 417K (1,584) | 1.51 (2,270) |
| NSMB | NDS_SCANLINE355 | 263 (137) | 83K | 97K | 225K (855) | 1.02 (1,540) |
| NSMB | DMA9_TRANSFER2 (HBlank) | 228 (137) | 72K | 70K | 328K (1,437) | 1.19 (2,061) |
| NSMB | GPU3D_COMMANDS | 298 (0) | 94K | 229K | (work) | 0.82 + work |
| NSMB | ARM9_INTERRUPT / UPDATE_RUN | 40 / 30 | 13K / 9K | 30K / 18K | 80K / 91K | 0.31 / 0.30 |
| MKDS | NDS_SPU_SAMPLE | 547 (201) | 228K | 416K | 2,152K (3,933) | 7.06 (5,109) |
| MKDS | NDS_SCANLINE256 | 263 (97) | 109K | 199K | 798K (3,035) | 2.79 (4,207) |
| MKDS | NDS_SCANLINE355 | 263 (98) | 109K | 198K | 346K (1,315) | 1.65 (2,485) |
| MKDS | DMA9_TRANSFER3 | 282 (0) | 117K | 339K | 562K (1,989) | 2.57 (3,605) |
| MKDS | GPU3D_COMMANDS | 2,111 (0) | 878K | 2,534K | (work) | 8.62 + work |
| Platinum | NDS_SPU_SAMPLE | 547 (230) | 138K | 508K | 1,089K (1,991) | 4.38 (3,172) |
| Platinum | NDS_SCANLINE256 (HBlank IRQ) | 263 (158) | 66K | 168K | 1,164K (4,426) | 3.53 (5,318) |
| Platinum | NDS_SCANLINE355 | 263 (0) | 66K | 421K | 567K (2,156) | 2.66 (4,008) |
| Platinum | UPDATE_RUN | 388 (161) | 98K | 363K | 769K (1,981) | 3.10 (3,168) |
| Platinum | ARM9_INTERRUPT | 380 (158) | 96K | 355K | 514K (1,355) | 2.44 (2,542) |
| Platinum | GPU3D_COMMANDS | 1,364 (0) | 344K | 2,183K | (work) | 6.38 + work |

(MKDS slice cost assumed 1,200 cycles, between NSMB's and Platinum's.) Conclusions:
- 3,000-4,000 cycles holds in total, but 55-80% is the task's own code running cold (6-23 I-misses per HBlank event,
  20 a sample in MKDS's SPU path); 42% of NSMB's events (17% MKDS, 21% Platinum) come while both CPUs are halted.
- **No event can be removed exactly in slice mode while a CPU runs**: its time is a slice deadline; removing it
  changes interleaving and state. Exact removal only in the exact interpreter or while both CPUs are halted.
- The 8 ms NSMB target (53.1 -> 45 ms) is out of reach for class E: all line and sample tasks together are 1.6 + 3.0 ms.
- NSMB's and MKDS's ARM9 read the capture buffers ~2,200 half-words a frame (a temporary PC patch counting reads in
  the buffers' 16 KB TLB page; nothing else in that page is read).
- UPDATE_RUN's handler is the way out of the slice driver and back: 2.3 ms a frame on Platinum.

## Class E step 1 (exact, kept; commit e160317)

- **SPU per-sample path**: captureFast was 197 insns a sample in 30 cache lines (both units unrolled, Memory::write
  inlined twice), 11.5 I-misses a sample on MKDS. Now the usual PCM16 store is inline, the rest out of line,
  `#pragma GCC unroll 1`.
- **Scanline events**: a quick path for the usual lines; anything else to NooDS's unchanged `scanline256Full` /
  `scanline355Full`. Two masks keep it short: `Dma::armed` and `Gpu2D::skipPlan`. scanline256 239 -> 128 insns a call.
- Test: tests/suites/line_quick (two cores, 120 random register settings; quick path taken 28,748 times; mutations
  caught).

## Steps (calcjitskip; insns / model ms / I-misses / D-read misses; tasks' own model cycles)

| step | MKDS | NSMB | Platinum |
|---|---|---|---|
| master bbe9a41 | 9,513,962 / 134.0 / 219,964 / 98,228 | 3,687,072 / 53.1 / 90,577 / 37,339 | 7,488,720 / 136.9 / 271,437 / 82,819 |
| step 0 (probe switch at 0, ev-p0); tasks | 9,516,854 / 133.5 / 225,231 / 91,730; 3.30M | 3,686,588 / 52.7 / 90,989 / 35,794; 1.85M | 7,491,164 / 138.6 / 280,857 / 79,622; 2.82M |
| class E step 1, first layout (ev-e12) | 9,466,663 / 130.8 / 217,631 / 91,214 | 3,641,073 / 51.4 / 89,018 / 34,237 | 7,470,505 / 133.6 / 269,358 / 74,883 |
| class E step 1 with the masks (e160317); tasks | 9,465,855 / 133.7 / 223,447 / 94,959; 2.34M | 3,638,262 / 52.8 / 91,410 / 36,466; 1.37M | 7,467,000 / 137.3 / 275,125 / 81,300; 2.33M |
| + class S code, switches off (ev-s-base); tasks | 9,520,325 / 132.4 / 220,444 / 92,772; 2.27M | 3,651,463 / 52.1 / 90,726 / 34,559; 1.33M | 7,487,891 / 135.5 / 273,439 / 76,933; 2.33M |

Tasks' own cycles fell 2.4 / 1.2 / 1.25 ms a frame (-29% / -26% / -17%). The whole frame moved -2.7 / -1.3 / -5.0 ms in
one build and +0.2 / +0.1 / -1.3 in the next with identical task code: layout. One cause besides I-cache conflicts: the
JIT's address-hashed site cache: ev-e12b -> ev-s-base (identical emulation) jit_site_fill 4,915 -> 33,667 insns a frame
on MKDS (+530K model cycles), jit_thunk_try 248 -> 8,731. Compare model ms only within one build. Exact-mode bench
381.4 / 185.4 / 318.9 -> 374.2 / 178.2 / 315.2 ms; drawn (calcjit) 251.6 / 108.2 / 204.1 -> 252.5 / 107.2 / 202.3.

## Class S switches (slice mode only, default off)

- `spuev=N`: one SPU event every N samples; every SPU register access, state save and cycle reset first mixes the
  samples due. Not exact: slices end at other times; capture stores up to N - 1 samples late (the ARM9 reads them);
  sample data read up to N - 1 samples late.
- `dmanow=1`: DMA starts at +0 instead of +1 (GXFIFO DMA reruns keep +1).

One build (ev-s-*), against ev-s-base; pictures and sound from tools/ev/switch_cmp.sh over 7 game scenes:

| switch | events a frame MKDS / NSMB / Platinum (off: 3,620 / 1,702 / 3,445) | model ms MKDS | NSMB | Platinum | frames | PCM |
|---|---|---|---|---|---|---|
| spuev=16 | 2,972 / 1,189 / 2,933 | 132.4 -> 119.7 (-12.7; race differs: GPU3D_COMMANDS 2,112 -> 1,998, geom -3.6; spu 7.56 -> 4.73) | 52.1 -> 49.1 (-3.0) | 135.5 -> 131.8 (-3.7) | identical on 4; NSMB MAE <= 0.07; nsmb-map MAE ~2 (Mario one node further); MKDS race karts placed differently (MAE 2-38) | differs on all 7: from DS frame 34 / 87 / 192 |
| spuev=32 | 2,955 / 1,172 / 2,916 | -13.2 | -3.3 | -4.1 | as 16 | as 16 |
| dmanow=1 | unchanged | -0.17 | -0.06 | -0.06 | identical on all 7 | identical but MKDS (2.1% of frames, from 1632) |
| gxfast=1 (EXP-0038) | 1,289 / 1,404 / 2,068 | -15.2 | -1.7 | -4.8 | identical | MKDS differs |
| quantum=1024 | 3,550 / 1,702 / 3,446 | -6.2 (race) | -0.15 | -0.06 | - | - |
| spuev=16 dmanow=1 | | -13.0 | -3.0 | -3.8 | | |
| spuev=16 dmanow=1 gxfast=1 | 770 / 891 / 1,555 | 132.4 -> 108.9 (-23.5) | 52.1 -> 47.4 (-4.7) | 135.5 -> 126.9 (-8.7) | as spuev=16 | as spuev=16 |

Verdict: spuev=16 or 32 is worth turning on together with re-recorded slice goldens if PCM that is not the per-sample
model's is accepted (capture readers see data up to N - 1 samples old; a read hook would cost ~2,200 C-path loads a
frame, roughly 1-2 ms, half or more of the gain). **dmanow=1: not worth it** (no event goes; under the noise).
gxfast=1 stays the largest single switch on MKDS and Platinum.

Gates: `make test` 48 suites 1,941,921 checks, `make test-games` 8 suites 5,121, 0 failed; PC identity with master
0c56a76 with switches off; JIT vs slice interpreter identical, also with spuev=16 dmanow=1; jit_lockstep 258,833,879
comparisons 0 diverged (off), 258,705,116 (on); SPU=check 0 differing on 11 ROMs.

## Not done, and why

- **Line events on lines where nothing happens**: class S only, and the JIT reads DISPSTAT/VCOUNT without syncing the
  time (direct I/O path and per-site thunks), so a time-derived flag would only change at slice boundaries. Removable
  a frame: MKDS ~520, NSMB ~330, Platinum ~260.
- **Line events while both CPUs are halted** (exact there): would need re-queuing in FIFO order on wake; ~200 a frame
  on MKDS/NSMB, ~0.3-0.7 ms.
- **UPDATE_RUN switching the run function in place**: 2.3 ms a frame on Platinum, 0.5 / 0.3 on MKDS / NSMB; belongs in
  the JIT's driver.
- A longer quantum while the ARM7 is halted: the single-CPU loop already has none.
- gxfast made cheaper per command: not done (writeGxFifoSlow +104K on MKDS).
- After class E step 1 the same tasks cost 2.34M / 1.37M / 2.33M model cycles a frame (were 3.30M / 1.85M / 2.82M);
  the SPU per-sample path 254 insns a sample (was 335), 13.4 I-misses a sample on MKDS (was 20.5).

## Pitfalls

- Events run in two loops (a CPU awake / both halted: 42% of NSMB's); count at Core::schedule and in runCoreNone.
- Any new writer of DMACNT or DISPCNT must call updateArmed / updateSkipPlan.
- spuev: samples due must be mixed before the whole state save (capture stores land in RAM).
- dmanow: GXFIFO DMA reruns stay at +1 or they loop in one task loop.
