---
id: EXP-0027
title: geom3 - a skipped frame's geometry costs input and recording only
status: partial
area: geom
date: 2026-11-29
branch: m6/geom3
bar: intro at 1 in 3 drawn under 185 ms a frame; a skipped intro frame's geometry under 12 ms; exact
result: intro-ns geometry 40.8 -> 22.3 ms (3.58M -> 2.11M instructions), whole frame 148.7 -> 117.6; 1 in 3 drawn 203.6 -> 180.5 ms; 12 ms target not reached
source: FINDINGS Part 32; DEVNOTES "3D geometry, third pass"
---

## What was asked

A hardware log of the opening cutscene (JIT on) showed 236.0 ms a game frame, geometry 88.7 ms where the model said
62.9. Goal: a frame whose lists will not be shown costs input and recording only.

## How it was measured

BENCH "geom3" with the geom2 configurations (EXP-0026; intro-3s / intro-6s / intro-ns etc.), qemu-arm -cpu arm926 +
the ARM926 plugin, fill=118, write=6, word=6, writeback=60; model misses by function; headless `geom` counters over
the bench windows.

## What the games observe in skipped frames (per skipped swap)

Intro reads CLIPMTX 320 times (20 matrices; 20 catch-ups of 63 matrix commands each, 1,258 of its 2,645), no test,
no VECMTX, no RAM_COUNT; NSMB 160 CLIPMTX (10 catch-ups of 28); Platinum 8 BOX_TESTs and 70 CLIPMTX a 30 Hz swap; MKDS
nothing. Every game writes GXSTAT bit 15 twice a frame. No state save, display capture or out-list replay in any
window. Compaction runs 130 (intro), 60 (MKDS), 93 (NSMB), 47 (Platinum) commands a swap of 26,349 / 14,962 / 2,887 /
17,158; minecraftds 806. None needed the full state replay.

## Step 1: a skipped command does only what the game sees at once (kept; ceb7c15; exact)

Exact per command: FIFO, pipe, 2 cycles, batch end; MTX_MODE; stack commands' GXSTAT level / error / busy bits
without the matrix copies; SWAP_BUFFERS halt; test result and busy bits. Everything else lags and is logged (matrix
log, state log). **Catch-up** applies logged matrix commands before a test or CLIPMTX/VECMTX read. **Compaction** at a
skipped swap: backward liveness over 32 atoms + 32 stack slots, then a forward run of the needed commands (~140 of
26,349 on the intro); fallback a full state replay.

GXSTAT bit 15 while skipping clears the projection stack pointer: recorded and replayed. This was a **latent bug in
geom2's replay** (a materialiseIn after a bit-15 write between two projection PUSHes replayed the second as an
overflow); the new geom case failed on m6/geom2. geom2's lazy lighting is gone.

Tests: 15 compaction cases, bit-15 cases, 4 more skip seeds; 13 planted mutations of the liveness rules
(M1-M13): every one that changes a result fails the suite (four change none).

Intro-ns geometry 40.8 ms (3.58M) -> 26.2 (3.12M); whole frame 148.7 -> 124.5.

## Step 2: the FIFO is the recording (kept; 36d8af1; exact)

No ring in skip mode: entries appended to the recording as they come; input (skipRun for DMA, skipOne for CPU
stores) per word in registers, 0-2 parameter commands in an asm loop (SKIPRUN_ASM); batches walk command bytes and a
256-word table in asm. Compaction counts strip count/parity instead of running it: minecraftds 1,813 -> 806 needed
commands a swap. Memory 456 KB (geom2: 464 KB).

Intro-ns 26.2 ms (3.12M) -> 25.6 (2.42M); whole frame 124.5 -> 122.3.

### Tried, measured, changed

1. **Byte table for the batch loop** (count-1 and kind in 8 bits, 8 cache lines): +6% instructions and cycles on the
   replay bench (one more instruction a command). Reverted.
2. **One-pass path for runs starting at a command boundary**: only 76 of 3,393 skipRun calls a frame did; intro-ns
   geometry 2.48M -> 2.55M. Replaced by a general pass taking a parameterless packed word straight into the asm loop
   and re-reading fields at the end (the C pass spilled 20 values).
3. **Step 2b** (381392e, kept): ~3,000 of the 3,393 calls were single CPU stores skipOne could not take (FIFO empty,
   word into the pipe, engine idle); now both fast paths and the idle start: intro-ns 2.42M / 25.6 ms -> 2.11M /
   22.3 ms.
4. A 528 KB memory first try failed heap_probe's JIT case (newlib placed the block above the arena's high-water: 344 KB
   short); 456 KB kept.

The replay bench is not the game here: it merges GXFIFO writes into 112-word calls and has no CPU sharing its
caches, so the same tree measures 9.58 ms (1.81M) for a skipped intro frame there vs 25.6 ms (2.42M) in the game.

## Results per step (model ms a DS frame, whole frame / geometry; base = geom2)

| config | base | step 1 | step 2 | step 2b |
|---|---|---|---|---|
| intro-3s | 203.6 / 52.2 | 186.0 / 41.0 | 183.8 / 41.1 | 180.5 / 38.8 |
| intro-6s | 176.1 / 46.5 | 155.3 / 33.6 | 153.1 / 33.3 | 149.1 / 30.6 |
| intro-ns | 148.7 / 40.8 | 124.5 / 26.2 | 122.3 / 25.6 | 117.6 / 22.3 |
| mkds-3s | 135.4 / 24.7 | | | 126.3 / 18.4 |
| mkds-ns | 95.5 / 19.0 | | | 83.4 / 9.7 |
| nsmb-ns | 44.5 / 4.5 | | | 42.4 / 3.2 |
| plat-6s | 117.3 / 13.7 | | | 112.7 / 10.7 |
| plat-ns | 97.6 / 11.1 | | | 90.2 / 6.6 |

Targets: intro at 1 in 3 under 185 ms: **180.5, met**. Skipped intro frame under 12 ms: **22.3, not reached**.

## Where a skipped intro frame goes (after step 2, 25.6 ms)

34.5K I-cache misses in geometry functions (~10 ms at 118 cycles), 15.3K D-cache read misses (4.5 ms: DMA sources,
5.2K lines for 41.8K words), 2.42M instructions. The I-misses come from how often the code runs: 2,738 batch events,
377 GXFIFO DMA runs, ~5,700 CPU GXFIFO stores a frame, interleaved with JIT code. Per batch: sendInterrupt 2,691 a
frame (the game asks for the half-empty IRQ and NooDS sends it every batch end), unhalt 2,738, schedule. Per-command
work ~11 instructions on input, 10 in a batch: near the floor.

## The calculator's geometry ratio (1.41x the model)

Same build (master cd9a998, intro-3), model ms total / geometry: as benched 238.4 / 67.9; calculator code layout
238.5 / 71.1 (+4.7% geometry); plus random replacement 231.2 / 68.9; write-buffer store 12 cycles: 231.7 / 64.0;
line fill 180 cycles: 310.1 / 82.9 (geometry x1.31, whole frame x1.36: every bucket miss-bound alike). What is
specific to geometry on the calculator is what the logger charges to it: the GPU3D_COMMANDS task with its batch-end
calls (~1.5-2 ms the model files elsewhere) and ~19K logger switches a frame (~5 ms at a 0.25 us estimate, half of it
charged to geometry). The rest is likely SDRAM behaviour under the input streams, which the model cannot test.
Proposed checks: the speed test's geometry with the header's switch cost, or a build without PROF_SCOPE in
writeGxFifo/writeGxFifoRun.

## Also fixed on the way

- The speed logger's `spd%` and "S total ... speed" were ten times too small (a log said 1.1% where the frame time gave
  11.5%); fixed in src/app/proflog.c.
- Stream-form state save now calls `spu.syncLate()` first (as SaveStates::saveState does); with spuev=16 in slice
  mode the bytes differed without it.

## Next (not done)

Batch events in skip mode computed instead of scheduled (2,545 events a frame); the skip path's code in one section;
stack-command parameters logged at input (a line fill for most of the intro's 1,364 MTX_RESTOREs).

Gates (381392e): make test 53 suites 1,967,926 checks 0 failed; make test-games 9 suites 5,285 checks 0 failed; dual
run with geomskip 0/1/2 0 differences; geomskip_cmp 14 scenes x 4 configurations identical; JIT identity 11 games;
lockstep 254,330,480 comparisons, 0 diverged.

Pitfalls: a `//` comment at the end of a multi-line macro line swallows the next line; in the check build a fallback
inside a checked body must call the body, not the wrapper; a command word of 0 is no command.
