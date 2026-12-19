---
id: EXP-0011
title: "CPU M4 stage 6: what the translated code's I-misses are, three code-size cuts, and the hot zone on the on-chip SRAM"
status: partial
area: jit
date: 2026-11-30
branch: m4/jit5
bar: "cutscene stream row ~35.6 -> 27 model ms, CPU 64.0 -> 55; other scenes not slower"
result: "Code -2.6% (ARM9); hot zone with level 2's arena pages: cutscene stream 30.9 -> 24.9 ms, CPU -4.4 ms, Platinum -5.8. Layout changes, r13 pinning, key-word drop considered and not done; counts with SRAM off measured and disabled"
source: FINDINGS Part 35; DEVNOTES "CPU track: M4 JIT, stage 6" (including "The hot zone")
---

## What was asked

(1) the translated code's own I-misses, (2) the ARM7's code lines, (3) the D-lines of interrupt entry and return,
(4) stub_run's turn. Calculator configuration: `r3d=fast shown=top render=3 slices=1 jit=1 geomskip=1 spusilent=1`
(build/bench/ref4c.txt). The merged tree (EXP-0010, bench j5-m) starts at CPU 54.2 and stream 31.0 on the cutscene; the
stream target read as the same -13% cut is 27.

## How it was measured

Bench as EXP-0010 (qemu-arm -cpu arm926 + ARM926 plugin fill=118,write=6,word=6,writeback=60), tools/cpu/jit_table.py
and jit_rows.py; headless `jitmap=FILE` (every live block, exits, sites, words at detach) joined with per-pc counts and
misses by tools/cpu/jit_map.py; tools/cpu/jit_zone_curve.py for the size curve.

## Step 1: what the I-misses are

- nsmb-intro ARM9 arena, 48.0K I-misses a frame: head 12.1%, body 79.2%, tail 8.7%. Of a fetched line's 8 words 6.18
  run (Platinum 5.85).
- **Layout cannot buy much** (not done): lines holding a word run >= once a frame: 5,823 now, 5,668 with every
  conditional exit out of line (-2.7%), 5,799 with heads out of line (-0.4%), 5,826 both. The arena is already in
  first-execution order; 8,349 lines of its 299 KB run in the window.
- By kind of fetched word: ALU into r0-r3 25.4%, other ALU 16.8%, state-block ldr/str 15.1% (guest r13 4,376 of 10,659
  words), bl 14.3%, heads 12.3%, `sub r12` 6.9%, b 5.9%, ldm/stm 2.9%.
- By guest page: 76% of ARM9 arena I-misses are in ITCM code blocks (interrupt handler, GXFIFO handler, other ITCM
  routines), run 130-420 times a frame and fetched again each time. Top: 0x01FFA4FC (332 bytes, 1,365 misses for 341
  entries), 0x01FF8F20 (921 for 423).
- Misses per byte: the best 4 KB of blocks hold 28.5% of the misses, 8 KB 41.2% (19.8K a frame), 16 KB 57.2%, 24 KB
  67.8% (ARM7: 8 KB = 41.1% of 9.3K).

### Three code-size cuts (kept)

| cut | code |
|---|---|
| JX6_LIT: pc-relative load address as one constant | -1.4% |
| JX6_STMDB: STMDB writeback to an unpinned base stores r0 directly | -0.5% |
| JX6_LDMPC: LDM's new pc loaded into r0 | -0.7% |

Code on the cutscene window ARM9 299,120 -> 291,444 B (-2.6%), ARM7 70,704 -> 69,492 (-1.7%). Bench (j6-x0 vs j6-x1,
one build) CPU / stream: nsmb-intro 54.4 / 31.4 -> 54.6 / 31.2, mkds 51.7 / 29.6 -> 51.3 / 29.2, nsmb 23.9 / 11.4 ->
23.6 / 11.2, platinum 55.7 / 27.4 -> 55.5 / 27.1; within noise, kept for the code size.

### Considered, not done

- Pinning guest r13 (4,376 state-block words; swapping with guest r5's host r9, 2,073 words): ~2% of code, rewrites
  every stub's pin map.
- Dropping the head's key word: packed lines 8,010 -> 7,796, but stub_hit reads the key to name the next pc.
- Per-register load stubs: worse (EXP-0009).
- LDM/STM through one generic stub (~15% of arena words) would run a loop on every transfer.
- I-cache lockdown way: hardware risk (the OS shares the cache).

## Steps 2-4 (measured, nothing changed)

- ARM7 code: 9.3K I-misses a frame on the cutscene, swept by the ARM9's code between slices.
- Interrupt D-lines: jit_hle_irq_enter 2.3 D-misses an entry; stub_hleret 4.0 a return; ~2.3K D-misses a frame (~0.7 ms),
  of which ~0.25 ms reachable by field moves.
- stub_run's turn: 4.9 ms, 538K instructions (~120 a round, 4.4K rounds), 4.8K I- / 4.6K D-misses (Core::tasks 0.9K,
  guest state's three lines 1.3K); its ~23 lines each miss 200-400 times a frame.

## The hot zone

Each arena's first pages (default ARM9 2, ARM7 1; headless `jitzone=N9,N7`) hold the stubs' copy and then the blocks
with the most dispatcher entries per byte, recompiled there; on the on-chip SRAM their lines fill at 29 cycles
instead of 118.

- **Heat = a one-frame count**: all links undone, no lookaside, no driver resume, no IRQ cache, C driver: every block
  entry goes through jit_step and is counted. Ranked by heat / bytes (best 512 considered), recompiled while they fit,
  old copies killed.
- **Ranking chosen from measurement** (share of ARM9 arena I-misses in the best 8 KB):

  | ranking | cutscene | Platinum |
  |---|---|---|
  | misses per byte (ideal) | 41.2% | 67.2% |
  | time per byte | 40.0% | 66.9% |
  | ITCM entries per byte | 37.2% | 42.6% |
  | instructions per byte | 34.0% | 61.3% |
  | entries | 33.3% | 45.4% |
  | entries per byte (chosen) | 30.5% | 50.7% |

  Time per byte is closer, but the only free time sample (slice end) is quantized; counted entries are exact and
  deterministic.
- **Cost of a count**: ~120-145 model ms once (count every 60 frames: CPU 54.4 -> 56.6 and 53.3 -> 55.2 ms a frame over
  300 frames, j6-z4). Schedule: first 2 frames after attach, then gaps 480, 960, 1920, then every 3840 frames.
- **SRAM off with counts on** (j6-z4 r2 vs r0): mkds +1.3, platinum +0.8, nsmb +0.1, cutscene +0.3 ms CPU for nothing:
  so counts run only when the zone's pages are on the SRAM (j6-z5 r2 = r0 within 0.4).
- stub_hleret reads `3 << st->arm7` instead of the data word after its bl (0.63 D-misses a return saved).

### Size curve (ms a frame given back for the first N pages on SRAM, plugin linear model 89 cycles a miss; zone part in brackets)

| ARM9 pages | 2 | 4 | 8 | 16 |
|---|---|---|---|---|
| nsmb-intro | 4.8 (1.0) | 7.5 (3.7) | 10.1 (6.3) | 12.4 (8.7) |
| mkds | 3.4 (0.4) | 5.1 (2.1) | 6.7 (3.8) | 8.8 (5.8) |
| nsmb | 1.3 (0.1) | 1.4 (0.2) | 1.9 (0.7) | 2.5 (1.3) |
| platinum | 6.5 (1.0) | 11.6 (6.1) | 11.7 (6.3) | 11.7 (6.3) |

ARM7 1 / 2 / 4 pages: nsmb-intro 0.8 / 1.1 / 1.8, mkds 0.9 / 1.3 / 2.0, nsmb 0.5 / 0.8 / 1.3, platinum 0.7 / 1.0 / 1.6.
Platinum's hot set ends at 14.9 KB; the stubs' copy is 6,688 B.

### Measured (j6-z5; CPU / frame model ms, stream row)

| run | nsmb-intro | mkds | nsmb | platinum |
|---|---|---|---|---|
| SRAM off, no counts (r0) | 55.3 / 137.4, 30.9 | 52.0 / 110.7, 29.3 | 24.3 / 46.0, 11.3 | 57.0 / 111.6, 26.7 |
| SRAM off, default (r2) | 55.3 / 137.5, 30.9 | 52.0 / 110.7, 29.3 | 24.4 / 46.1, 11.3 | 57.3 / 112.0, 26.8 |
| level 1 (sram=1), no counts (r3b) | 48.4 / 124.6, 29.4 | 46.6 / 101.7, 28.2 | 21.8 / 42.2, 10.8 | 46.3 / 96.1, 25.1 |
| level 1 (sram=1), default (r3) | 47.7 / 124.2, 28.9 | 47.4 / 102.7, 27.9 | 21.8 / 42.2, 10.8 | 45.8 / 95.6, 24.3 |
| level 2 arena pages (5 + 2), no counts (r4b) | 49.9 / 132.1, 29.4 | 47.6 / 106.3, 28.2 | 22.4 / 44.1, 10.8 | 50.5 / 105.3, 25.1 |
| level 2 arena pages (5 + 2), zone (r4) | 45.5 / 128.0, 24.9 | 45.5 / 104.4, 25.0 | 22.2 / 44.2, 10.4 | 44.7 / 99.7, 18.0 |

- With level 2's arena budget the cutscene stream row 30.9 -> 24.9 (target 27 reached); CPU -4.4 ms vs the same pages
  without promotions; Platinum -5.8, MKDS -2.1, NSMB -0.2.
- At level 1 the zone is only 1.5 KB beside the stubs: cutscene -0.7, Platinum -0.5, NSMB 0, **MKDS +0.8** (relinks and
  refills cost more than 1.5 KB gives).

## Review fixes

Counts are now decided per CPU (`sram_arena_page_on(va)`), so an ARM7 zone never counts into normal memory; the frame
counter is read only while a CPU may count, every 8th driver entry (it had cost Platinum ~0.35 ms with counts on).
Zone writes must go through jit_write_code / jit_patch so the SRAM copy-back sees clean lines.

## Gates

Lockstep 13 scenes 276,754,071 comparisons 0 diverged (with a 16 + 4 page zone and a count every 60 frames, and with
sram=1); identity PC and arm-qemu; JIT suites 837,181 checks 0 failed; stale fetches 0.

## Pitfalls

- jitmap= is written at detach: it shows the arena after the window's last flush.
- `make arm-qemu` during a calc_speed.sh run of the same tree replaces the ELF under qemu: bench from a snapshot.
- jit_exit_at, named by the SRAM hot-section list, got inlined after a change: noinline (any static function in that
  list can vanish this way).
