---
id: EXP-0012
title: "cpu4: where the translated code goes by instruction set and address source; site/exit tables that outlast the record cache; literal folding; scalar memory stubs"
status: partial
area: jit
date: 2026-11-30
branch: m4/cpu4
result: "Table fix: nsmb 41.1 -> 40.0 ms, flushes 9 -> 2 from boot; literal folding: nsmb 39.6 -> 38.3, nsmb-intro 117.2 -> 114.3, mkds 108.1 -> 104.2, platinum 108.8 -> 106.4. Host-Thumb back end, native ARM9 and a larger quantum measured and not built"
source: FINDINGS Part 39; DEVNOTES "CPU track: cpu4"
---

## What was asked

Look for large core speed-ups: a host-Thumb back end, native execution of the ARM9, the ARM7, the slice structure.
Measure before code.

## How it was measured

`FUNCS=60 SCENES=build/bench/c4-map.txt ENGINE=core JOBS=1 tools/speed/bench.sh c4-base` (four scenes in the calculator
configuration `r3d=fast shown=top render=3 slices=1 jit=1 geomskip=1 spusilent=1`, each with `jitmap=`; qemu-arm -cpu
arm926 + ARM926 plugin fill=118,write=6,word=6,writeback=60), then new scripts `tools/cpu/jit_share.py RUN MAP` and
`tools/cpu/jit_memsites.py RUN MAP`. c4-base = master e7e4a7b: nsmb 2,981,184 instructions / 41.1 model ms a frame,
nsmb-intro 118.4 ms, mkds 9,376,052 / 108.4, platinum 8,652,952 / 109.8.

## Measured, not built: a host-Thumb back end

| scene | ARM blocks: host insns / I-misses / ms | Thumb blocks | Thumb share of ms |
|---|---|---|---|
| nsmb | 3,330: 382,679 / 16,884 / 6.80 | 4: 204 / 22 / 0.01 | 0.1% |
| nsmb-intro | 1,897: 776,686 / 44,979 / 17.17 | 3: 615 / 94 / 0.03 | 0.2% |
| mkds | 2,896: 598,537 / 52,886 / 18.98 | 89: 3,671 / 359 / 0.13 | 0.7% |
| platinum | 1,195: 443,168 / 40,690 / 14.58 | 3,189: 95,946 / 7,405 / 2.71 | 15.7% |

Platinum's game code is Thumb but its time is in ARM code (main RAM 10.87 ms, ITCM 3.62). ARM7 arena: Thumb 0.02-0.03
of 2.3-3.5 ms. Ceiling 0.01 / 0.03 / 0.13 / 2.71 ms a frame: not built.

## Measured, not built: native execution of the ARM9

| scene | frame | stream | slices | irq | io | arm7 | rest | free ARM9 stream | and free ARM7 |
|---|---|---|---|---|---|---|---|---|---|
| nsmb | 41.1 | 11.2 | 3.3 | 1.4 | 3.5 | 4.7 | 1.1 | 29.9 (1.37x) | 25.2 (1.63x) |
| nsmb-intro | 118.4 | 29.6 | 7.9 | 3.5 | 6.4 | 5.7 | 1.4 | 88.8 (1.33x) | 83.1 (1.42x) |
| mkds | 108.4 | 29.5 | 7.4 | 2.7 | 5.6 | 6.7 | 1.9 | 78.9 (1.37x) | 72.2 (1.50x) |
| platinum | 109.8 | 27.4 | 8.7 | 6.5 | 8.9 | 4.5 | 4.3 | 82.4 (1.33x) | 77.9 (1.41x) |

A free ARM9 is 1.33-1.37x; a realistic native stream (4 B a guest instruction instead of 14.1 leaves ~1/3.5 of the
I-misses: ~3 / 9 / 10 / 9 ms) about 1.2x, before every slice, IRQ and I/O access becomes a host exception. A hardware
probe read `cp15 control 0005107f domains 00000003`: domain 0 is in manager mode, so isolating a user-mode guest means
changing the domain register and the permissions of the OS's 85 mapped entries. Verdict: not worth it now; direct
memory would be the useful part and needs an MMU design first.

## Memory-stub calls by address source (ARM9, executed a frame)

| scene | calls | host words (share of arena instructions) | sp | literal | pinned base | other unpinned |
|---|---|---|---|---|---|---|
| nsmb | 40,890 | 133,610 (34%) | 7,132 | 6,528 | 20,130 | 7,101 |
| nsmb-intro | 79,323 | 250,350 (28%) | 15,259 | 11,350 | 37,789 | 14,925 |
| mkds | 62,016 | 191,927 (31%) | 11,454 | 7,988 | 37,178 | 5,396 |
| platinum | 47,133 | 143,870 (23%) | 9,522 | 7,233 | 25,153 | 5,225 |

Loads a frame 26,793 / 49,565 / 40,021 / 26,504, of which pc-relative literals 24.4% / 22.9% / 20.0% / 27.3% (5.0 host
words each), sp-relative 4.1% / 6.7% / 8.0% / 2.0%. Stores sp-relative 7-20%; LDM/STM on sp 58-93%. An assumed "45% of
load/store records are sp-relative or literal" is 33% of calls by count (nsmb: sp 17.4%, literal 16.0%).

## Built (kept): site/exit tables outlast the record cache

The tables were sized 3/4 word a cached record, but games take 1.18-1.23 words a compiled ARM9 record (1.24-1.30 ARM7),
so they filled at ~40,000 records and jit_compile's "no room" flushed the whole arena: 9 flushes in NSMB's 3,700 frames,
10 in MKDS's 2,460, 12 in Platinum's 19,360; 2 in NSMB's bench window's last 100 frames (worst frame 13,210,653
instructions). Fix: `jit_meta_words(recs)` = 11/8 word a record.

Sweep (ARM9 records compiled / arena flushes from boot; every `all=` hash the same: 55fdb701 / f197f990):

| ARM9 records (ARM7) | heap records + tables | nsmb 3,700 frames | mkds 2,460 frames |
|---|---|---|---|
| 65,536 (24,576) at 3/4 (before) | 3,153,920 B | 372,827 / 9 | 386,886 / 10 |
| 49,152 (16,384) | 2,457,600 B | 257,802 / 5 | 265,896 / 5 (+1 ARM7) |
| 53,248 (20,480) | 2,764,800 B | 190,836 / 3 | 284,638 / 5 |
| 57,344 (24,576) | 3,072,000 B | 200,474 / 3 | 251,316 / 4 |
| **61,440 (20,480): kept** | **3,072,000 B** | **165,227 / 2** | **266,131 / 4** |
| 65,536 (24,576) | 3,379,200 B | 168,600 / 2 | 279,240 / 4 |
| 81,920 (24,576) | 3,993,600 B | 134,974 / 1 | 191,862 / 2 |

Platinum to 19,360: 45,713 blocks / 300,885 records, 5 flushes (master 62,514 / 416,421 in 12). A compiled record costs
~435 host instructions and 4.4 model us all told. Bench c4-base -> c4-s1: nsmb 2,981,184 / 41.1 -> 2,873,522 / 40.0
(worst frame 13,210,653 -> 5,362,939), mkds 108.4 -> 107.8, nsmb-intro 118.4 -> 118.0 (layout), platinum 109.8 -> 109.8.

## Built (kept): literal folding (slice mode only)

Rule (interp.c interp_fold_literals): `ldr rd, [pc, #+imm]` (word, aligned, rd not pc, ARM and Thumb) becomes
`mov rd, #value` when the literal lies at or after the block's start in its linear mapping and on a host page the
block is listed in (first/last instruction's page, or the next page). The literal's bytes are watched like code
(granules marked, invalidation on change, epoch check of the literal mapping). Exact mode never folds; `litfold=0`
switches it off.

Where literals lie (executed literal loads, nsmb / nsmb-intro / mkds / platinum): on the block's start page 94.3% /
85.6% / 93.9% / 99.7%, the page after 5.7% / 14.4% / 6.0% / 0.3%, before the block 2 sites in mkds, further away none.

| scene (litfold 0 -> 1) | instr / model ms a frame | I / D-read misses | stream row | arena bytes a record |
|---|---|---|---|---|
| nsmb | 2,873,732 / 39.6 -> 2,795,754 / 38.3 | 63.5K / 28.7K -> 62.4K / 26.6K | 11.1 -> 10.3 | 14.1 -> 13.5 |
| nsmb-intro | 9,979,621 / 117.2 -> 9,831,794 / 114.3 | 173.5K / 84.0K -> 171.9K / 78.4K | 29.8 -> 27.9 | 14.4 -> 14.0 |
| mkds | 9,325,501 / 108.1 -> 9,203,196 / 104.2 | 148.2K / 86.0K -> 143.3K / 79.7K | 29.4 -> 26.9 | 14.0 -> 13.5 |
| platinum | 8,653,154 / 108.8 -> 8,560,956 / 106.4 | 175.4K / 71.4K -> 174.1K / 66.3K | 27.1 -> 25.4 | 16.0 -> 15.7 |

Bar was 1 ms on nsmb: met (-1.3). Most of it is the D side (each literal's pool line was a D-miss). Frames and PCM
identical with and without folding on the three games from boot (both configurations) and 8 homebrew, so no golden
changed. Against master e7e4a7b with the table fix: nsmb 41.1 -> 38.3, nsmb-intro 118.4 -> 114.3, mkds 108.4 -> 104.2,
platinum 109.8 -> 106.4. Tests: code_invalidate `lit_cases` (221 checks), block_interp/jit_fuzz `lit` (6,000 loads a
CPU); mutations caught.

A register write that keeps the value (HBlank DMAs rewriting a scroll register every line) no longer flushes: NSMB 141
register flushes a frame (521,876 from boot) -> 1.9.

## Measured, not changed: the interleave quantum

JITPROF over nsmb's window: ARM9 750 slices, 698 ended by the budget, 30 indirect, 18 direct; ARM7 375 slices, 357 by
budget; 767 tasks. Quantum 1024, 2048, 4096 give one identical run (beyond 1024 it never binds). 512 -> 1024+: nsmb
2,873,522 / 40.0 -> 2,866,817 / 39.9 (another frame hash), platinum 109.8 -> 109.9 (same hash), mkds 107.8 -> 105.0 but a
different race (AI kart places), so not a cost comparison. Nothing to take: the deadlines are the events.

## Scalar ARM9 and ARM7 memory stubs (2026-12-02, kept)

World 1-1 called the stubs 34,534 times a frame; of 9,287 ARM9 word loads 9,064 used an ordinary read/write TLB entry.
Dispatch on the full three-bit tag so that entry supplies its bias directly; ARM9 rotates unaligned word reads after
an aligned host load; ARM7 checks the upper nibble and alignment together.

| scene | host instructions/frame before | after |
|---|---:|---:|
| NSMB World 1-1 | 2,884,173 | 2,849,483 |
| NSMB opening | 9,909,390 | 9,859,784 |
| Mario Kart DS | 9,278,824 | 9,233,188 |
| Platinum | 8,463,763 | 8,450,977 |

Whole-core model ms a frame at 396 MHz (fastfill 34; JIT, slices, fast 3D, geometry skip, silent SPU, top RGB565, one
draw every three frames; final and interval hashes agreed):

| scene | before | scalar stubs |
|---|---:|---:|
| NSMB World 1-1, SRAM off | 35.2368 | 34.7289 |
| NSMB opening, SRAM off | 110.7338 | 109.1080 |
| Mario Kart DS, SRAM off | 99.8770 | 99.0671 |
| Platinum, SRAM off | 95.0187 | 93.6302 |
| NSMB World 1-1, every frame drawn, SRAM level 2 | 39.7257 | 39.3180 |

Not kept: a smaller two-word dispatch, which gained only 0.18 model ms in World 1-1. The stub copy grows 6,688 -> 7,744
bytes, leaving 448 bytes for promoted blocks in a two-page ARM9 zone (EXP-0011). The `jitarena=` cap must leave room for
one worst-case block (12 KiB) beyond stubs and zone (>= 20 KiB with the default zone); attach now checks both CPUs first.

## Gates

Identity (PC and arm-qemu, 11 scenes, calculator configuration), lockstep 12 scenes 267,434,054 (table fix) and
267,434,440 (folding) comparisons 0 diverged; make test 55 suites 2,162,218 checks 0 failed; make test-games 9 suites
5,285 checks 0 failed; stale fetches 0.

## Pitfalls

- Two flush counters: the record cache's (`cpu:` line) and the arena's (`jit:` line); a full table shows only in the second.
- jitmap-based scripts read the arena at detach: after a flush the same host addresses held other blocks.
- Two bench.sh scenes at once in one tree collide in build_id.h: JOBS=1 or a snapshot.
- sizeof(interp_blk_t) is 44 by contract with stub_ind_miss_* (they divide by 44).
- Decode must not touch the TLB (the JIT decodes a few blocks the oracle does not).
