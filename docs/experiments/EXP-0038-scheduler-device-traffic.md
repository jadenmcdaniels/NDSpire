---
id: EXP-0038
title: Device traffic and the scheduler (GXFIFO DMA, lazy DIV/SQRT, event queue, gxfast)
status: partial
area: sched
date: 2026-11-29
branch: m6/gx1
result: exact phase 1 -27.9% / -15.4% / -19.6% host insns (MKDS / NSMB / Platinum), model ms -13.1% / -6.9% / -11.4%; steps 2-3 not done (under noise); gxfast=1 left off by default (not exact)
source: FINDINGS Part 21; DEVNOTES "Device traffic and the scheduler"
---

## What was asked

Make the path that carries 3D commands and other device traffic into the core cheaper, and the scheduler. Phase 1
must be bit-identical to master 2a2cefa (frame hashes, PCM hashes, state files of the three games from boot through
their bench windows, exact interpreter and slice mode + JIT; `tools/gx/ident_games.sh`, the GEOM=check dual run,
`make test`, `make test-games`).

## How it was measured

Configuration calcjitskip: `FUNCS=60 SCENES=build/bench/games_calcjitskip.txt ENGINE=core JOBS=3 tools/speed/bench.sh
LABEL mkds nsmb platinum`, qemu-arm -cpu arm926 + the ARM926 plugin (fill=118, write=6, word=6, writeback=60); host
instructions / model ms / I-cache misses / D-cache read misses per DS frame.

Event counts: a PC headless build with temporary counters (not kept): every `Core::schedule` by task and caller
(`__builtin_return_address` + `addr2line -i`), queue length at each insert, generic DMA words by region, ARM9 I/O
reads/writes by address; each game in slice mode with the JIT (`r3d=fast slices=1 jit=1 render=100000`) over the 300
bench frames.

## Events per DS frame (before)

| task | MKDS | NSMB | Platinum | scheduled by (delay) | lazy / batched? |
|---|---|---|---|---|---|
| GPU3D_COMMANDS | 2,069 | 298 | 1,364 | batch itself +32: 1,184 / 149 / 504; start from idle +2: 885 / 149 / 860 | yes (gxfast), exact only if GXSTAT and FIFO IRQ were derived from cycles |
| NDS_SPU_SAMPLE | 547 | 547 | 547 | runSample +1024 | yes, exact needs SPU/capture catch-up (see EXP-0039, EXP-0040) |
| NDS_SCANLINE256 / 355 | 263 + 263 | 263 + 263 | 263 + 263 | +2130 | no: VCOUNT, DISPSTAT, H/VBlank DMA and IRQs |
| DMA9_TRANSFER* | 275 | 228 | 100 | trigger +1: 167 (GXFIFO half) / 192 (HBlank) / 0; DMACNT +1: 62 / 36 / 100; GXFIFO DMA next run: 46 / 0 / 0 | partly |
| ARM9_INTERRUPT | 70 | 40 | 380 | +1 from several places (Platinum: HBlank IRQ 246) | no |
| UPDATE_RUN | 38 | 30 | 388 | halt/unhalt pairs | could switch in place |
| CART9_WORD_READY | 0 | 0 | 113 | +20 | a block per event |
| TIMER*, ARM7_INTERRUPT | 44 | 33 | 27 | | no |
| all | 3,568 | 1,702 | 3,446 | | |

Queue length at an insert: mean 9.0 / 8.4 / 9.6, max 14 / 12 / 14. After step 5 the sched bucket is 192,744 / 126,648
/ 194,233 insns a frame = 54 / 74 / 56 per event; Core::schedule 40 / 47 / 39 per insert; the dispatch 38 / 25 / 34.

Device traffic left after step 1, per frame: generic DMA loop 512 words RAM -> OAM + 343 words DMA3FILL -> RAM (MKDS),
512 words RAM -> OAM + 192 HBlank half-words into BG1HOFS (NSMB), 43 words RAM -> VRAM (Platinum). ARM9 I/O writes:
MKDS 3,788 (2,073 GXFIFO by the CPU, 263 IME, 140 each DIV word), NSMB 1,377 (389 GXFIFO, 193 BG1HOFS), Platinum
6,084 (1,814 GXFIFO, ~380 each DIV/SQRT); reads MKDS 1,925, NSMB 748, Platinum 5,232.

## Steps (calcjitskip; insns / model ms / I-misses / D-read misses)

| step | MKDS | NSMB | Platinum |
|---|---|---|---|
| master 2a2cefa | 15,689,482 / 181.9 / 257,033 / 136,365 | 5,231,448 / 70.6 / 107,141 / 57,770 | 12,585,600 / 213.9 / 396,534 / 146,287 |
| 1: GXFIFO DMA from host memory (7774f24) | 11,960,610 / 166.0 / 261,056 / 132,020 | 4,675,537 / 69.1 / 113,335 / 54,765 | 11,015,692 / 207.2 / 399,019 / 143,417 |
| 4: lazy DIV/SQRT (d566e0a) | 11,783,535 / 165.0 / 257,175 / 134,135 | 4,600,956 / 69.7 / 114,218 / 56,372 | 10,597,368 / 199.5 / 373,632 / 147,558 |
| 5: scheduler (1cf352c) | 11,317,136 / 158.0 / 248,818 / 124,673 | 4,424,148 / 65.7 / 109,428 / 49,963 | 10,123,947 / 189.5 / 361,250 / 131,622 |
| total | -27.9% / -13.1% | -15.4% / -6.9% | -19.6% / -11.4% |

- **Step 1** (kept): `Dma::gxFifoFast` hands word DMAs to the GXFIFO as host-pointer runs within one 4 KB block to
  `Gpu3D::writeGxFifoRun`. MKDS Dma::transfer 1.97M -> 0.08M; writeGxFifo 1.35M -> writeGxFifoRun 0.87M + 0.05M.
- **Step 4** (kept): DIV/SQRT computed lazily at the first read (state files byte-identical; 64-bit modes in 32 bits
  when operands fit). Platinum DivSqrt::squareRoot 337K gone.
- **Step 5** (kept): `EventQueue` in descending order (next event last, take = `n--`, insert walks back only over
  sooner events), 64 events inline; plain function-pointer task table instead of `std::function` over `std::bind`.
  Core::schedule 551,788 -> 143,848 insns/frame on MKDS, 562,502 -> 135,249 on Platinum.
- **Steps 2 and 3 not done** (measured, under the 1% noise line): a host-pointer RAM -> OAM run would save perhaps
  half of Dma::transfer's 75.8K (0.7%) / 62.0K (1.4%) / <33K; an early dispatch for the 3D ports at most ~0.4% /
  0.5% / 0.2%.

## A bug found on the way (event queue tie order)

The WIP of step 5 compared `d[i - 1].cycles < c` when inserting: a new event went *before* events already due at the
same time. The run loops run the head's task before erasing the head, so a task scheduling for its own time had the
new event erased and ran again. In gx_dma's "RAM end into WRAM" scenario that produced two GPU3D_COMMANDS at one time,
the FIFO count underflowed to 0xFFFFFFF0, and the next state save wrote 2^32 entries (a 34 GB state file). Fix: `<=`.
Guards: gx_dma bounds the queue (64), FIFO (1,024), tasks per event time (4,096), frame loops (10,000 runCore calls),
never saves past a bound; `Gpu3D::saveState` writes at most the ring's capacity. Lesson: bound any count read from
emulated state by its container's capacity before looping on it.

## Phase 2: `gxfast=1` (geometry commands run when written; slice mode only; not exact; default off)

Where NooDS schedules the next geometry batch, a pending flag is set instead and every entry point that adds FIFO
entries drains it before returning; the GXFIFO DMA moves its whole count in one transfer; the FIFO IRQ is modeled as a
level (re-raised on GXSTAT IRQ-mode writes and on IF bit 21 acknowledge; without that MKDS hung at character select,
frame 1167).

Events per frame: MKDS 3,568 -> 1,286 (GPU3D_COMMANDS 2,069 -> 0, DMA9_TRANSFER3 275 -> 62), NSMB 1,702 -> 1,404,
Platinum 3,446 -> 2,068.

| scene | gxfast=0 | gxfast=1 | change |
|---|---|---|---|
| mkds | 11,372,420 / 160.3 / 253,762 / 126,236 | 10,946,723 / 145.2 / 224,666 / 112,218 | -3.7% / -9.4% |
| nsmb | 4,433,021 / 66.3 / 110,201 / 50,927 | 4,401,050 / 64.3 / 105,594 / 49,427 | -0.7% / -3.0% |
| platinum | 10,185,615 / 194.9 / 374,197 / 135,010 | 9,969,708 / 187.8 / 358,973 / 130,060 | -2.1% / -3.6% |

MKDS: sched 205K -> 113K, the task dispatch 141K -> 37K; writeGxFifoSlow +104K (batch epilogue per command instead of
per 16) and writeGxFifoRun +23K eat part of it. With the switch off it costs +0.5% / +0.2% / +0.6% insns against
phase 1 (model ms +1.5% / +0.9% / +2.9%, mostly layout).

Pictures (`tools/gx/gxfast_cmp.sh`: 7 game scenes + 5 3D homebrew): every frame hash identical. Sound not: MKDS's PCM
differs from DS frame 1,584 (26.1% of samples, no constant lag within +-1,200 samples), Platinum in 1 sample at frame
16,731, NSMB not at all.

**Why left off**: risk for other games: timing work by GXSTAT fill level or busy bit, using the FIFO-full halt as a
throttle, a FIFO IRQ handler that never disables the IRQ (an IRQ storm under the level model), test results arriving
at once. No oracle covers these.
