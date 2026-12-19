---
id: EXP-0054
title: "On-chip SRAM level 2: 26 more pages ranked, budgeted and measured"
status: kept
area: sram
date: 2026-11-30
branch: m7/sram2
result: "On 2 (35 pages) model -19% / -20% / -28% / -26% against Off (MKDS / NSMB / Platinum / nsmb-intro) on master 339e327; measured gains within ~10% of the ranking's estimate"
source: "FINDINGS Part 38 (the ranking, the estimate and the stack's figure; the budget); DEVNOTES \"M7 on-chip SRAM, level 2\"; DEVNOTES \"M7 ... level 2\""
---

## Question
Level 2 = up to 27 more pages in **0xA4008000-0xA4022FFF**, holding the boot loader's code and data, byte for byte
the same in two dumps days apart. Usable only after level 1 mapped and verified in the same run; what goes in chosen
by a ranking re-measured in the calculator's configuration.

## How
qemu-arm -cpu arm926 + ARM926 plugin (fill=118, write=6, word=6, writeback=60), **model without TLB**. Four scenes in
the calculator's configuration (`r3d=fast shown=top render=3 slices=1 jit=1 geomskip=1`, `spusilent=1`): MKDS, NSMB,
Platinum (bench windows from their states) and nsmb-intro (frames 1300-1600); the first three also from boot.
Ranking: plugin `pages=1,dlines=1`, `memlog=1`, `tools/speed/sram_pages.py`, `sram_hot.py`, a page sum per heap
object. Each build measured from a `git archive` of its commit, scenes started 30 s apart (they race on
`build_id.h.new` otherwise). Since the re-rank: one command, `tools/speed/sram_rank.sh` then
`tools/speed/sram_budget.py`.

## First ranking (fill 29 cycles; ms back per page, mean of four scenes)
| unit | ms per page | taken |
|---|---|---|
| level 1: hot stretch chunks 1-7 | 3.45, 2.63, 1.70, 1.38, 1.68, 0.90, 1.60 | level 1 |
| level 1: ARM9 arena stubs' copy (2 pages) | 2.49, 2.50 | level 1 |
| hot stretch chunks 8-21 | 1.07, 0.82, 0.71, 0.54, 0.44, 0.40, 0.37, 0.54, 0.34, 0.29, 0.27, 0.24, 0.20, 0.09 | level 2 (14) |
| ARM7 arena's first 2 pages | 0.81, 0.28 | level 2 |
| ARM9 CPU hot lines, its lookaside's next pages | 0.79, 0.21, 0.2 | level 2 |
| ARM7 CPU hot lines | 0.46 | level 2 |
| 3D engine's first lines | 0.50 | level 2 |
| scheduler (Core's last lines) | 0.44 | level 2 |
| ARM9 arena pages 3-5 (from boot / from states) | 1.41 / 3.89 for the three | level 2 |
| SPU hot lines (sound device / silent) | 0.57 / 0.0 | level 2, last |
| the stack's 2 top pages | 1.14, 0.29 | **no** (EXP-0055) |
| ARM9 arena's 4 / 8 hottest pages as they lie, from boot | 4.06 / 5.99 for all | **no** (EXP-0055) |
| r3df texture cache's first pages; 2D line buffers and 3D tables | 0.2-0.5; 0.38 | **no** |

**Estimate for 36 pages** (ms back, MKDS / NSMB / Platinum / intro): level 1 14.0 / 6.1 / 25.1 / 28.1, level 2 10.0 /
5.4 / 15.9 / 17.1, in all 23.9 / 11.5 / 41.0 / 45.2.

Not taken: a fresh order of all 84 KB of the stretch cost the tile Off +1.8K to +7.6K I-misses a frame; with Off the
default, level 1's 28 KB kept its order (`sram_hot.py --keep`). The first level 2 build also slowed Off by putting the
interpreter context on a page start (its lines shared cache sets with the arenas': +1.5-6.5K D-misses a frame); the
context keeps its 32-byte alignment inside an allocation with a spare page before it.

## Measured, first build (model ms a frame, master 14395c3, no sound device, fill 29)
| run | MKDS | NSMB | Platinum | nsmb-intro |
|---|---|---|---|---|
| master | 119.3 | 50.0 | 130.6 | 171.4 |
| Off | 119.8 | 50.9 | 130.5 | 165.2 |
| On (9 pages) | 106.0 | 44.6 | 104.4 | 138.3 |
| **On 2 (35 pages)** | **95.6** | **39.4** | **87.4** | **121.4** |
| On 2 - Off measured / estimated | -24.2 / -23.9 | -11.5 / -11.5 | -43.1 / -41.0 | -43.8 / -45.2 |
| from boot, On / On 2 | 106.8 / 96.3 | 44.8 / 39.8 | 107.6 / 95.5 | - |
| with a sound device: master / Off / On / On 2 | 127.1 / 128.5 / 114.2 / 103.1 | 57.9 / 58.5 / 51.9 / 45.9 | 136.4 / 137.5 / 110.8 / 92.8 | 182.5 / 176.0 / 148.7 / 130.7 |
| the stack's 2 pages on top of On 2 (plugin `fast=`) | 94.0 (-1.6) | 39.0 (-0.4) | 85.6 (-1.8) | 119.2 (-2.2) |

Host instructions the same in every row (the mover changes no instruction); miss counts the same too. Before the
merge (master 863c637, SPU mixing): Off 134.0 / 58.3 / 132.5 / 194.0, On 117.7 / 50.6 / 105.5 / 160.2, On 2 105.4 /
44.0 / 89.2 / 138.9; filling the dynamic mapping's 14 pages (the Core's tail page, ARM9 arena pages 3-5) took On 2
from 106.4 / 45.0 / 96.3 / 141.5 to those figures.

## The budget at the measured fill (34 cycles, EXP-0053)
A miss moved to SRAM gives back 118 - 34 = 84 cycles, not 89: earlier gains are about 84/89 of what they say. With
the JIT's hot zone (each arena's first pages hold the stubs' copy and a zone the JIT fills with its hottest blocks;
counted and promoted only on a CPU whose zone page is moved), the ranking weighted to the test scenes (NSMB 0.4; MKDS,
Platinum, nsmb-intro 0.2):

| candidate | ms per page, in order |
|---|---|
| hot stretch chunks 1-7 (level 1) | 2.40, 1.33, 1.05, 0.86, 0.78, 0.63, 0.60 |
| hot stretch chunks 8-16 (level 2) | 0.51, 0.45, 0.40, 0.36, 0.33, 0.30, 0.31, 0.27, 0.24; then 0.18 and less |
| ARM9 stubs' copy and zone, pages 1-2 (level 1) | 1.42, 2.16 |
| ARM9 zone pages 3-10 (level 2) | 1.30, 0.70, 0.37, 0.22, 0.19, 0.24, 0.22, 0.23 |
| ARM7 zone pages 1-4 (level 2) | 0.72, 0.35, 0.35, 0.28 |
| data (level 2) | ARM9 CPU state 0.57, 3D engine first lines 0.32, scheduler 0.27, ARM7 CPU state 0.23, divider and DMA 0.23 |
| data, not taken | lookaside 0.14-0.18, TLB 0.14-0.18, SPU (silent) 0 |
| the stack's 2 pages | not mappable (EXP-0055) |

**The plan**: hot stretch 16 pages (`hot_sections.ld` 65,536 bytes), dynamic mapping 19 pages: ARM9 zone 10
(`sram_zone_pages_l2 = { 10, 4 }`), ARM7 zone 4, five data pages. Level 2's second table page is **0xA4022000** (it
holds the fewest bytes that matter, 2,709 of 4,096 zero, and is farthest from the OS's table at 0xA4004000).

## Measured at fill 34 (model ms a frame, no sound device, from states)

| master | run | MKDS | NSMB | Platinum | nsmb-intro |
|---|---|---|---|---|---|
| 3293c47 | master Off / On | 109.5 / 102.3 | 45.6 / 42.0 | 112.6 / 97.5 | 126.2 / 113.8 |
| 3293c47 | branch Off / On / **On 2** | 109.0 / 99.9 / **88.4** | 46.6 / 41.6 / **37.7** | 111.6 / 93.3 / **80.9** | 123.6 / 107.9 / **93.0** |
| e7e4a7b | master Off / On | 108.8 / 101.2 | 41.2 / 37.7 | 110.2 / 95.0 | 118.3 / 106.4 |
| e7e4a7b | branch Off / On / **On 2** | 109.1 / 99.1 / **88.0** | 41.7 / 37.3 / **33.3** | 110.1 / 91.6 / **78.3** | 122.8 / 105.1 / **88.1** |
| fbe1bc7 | master Off / On | 108.1 / 100.7 | 40.2 / 36.6 | 110.2 / 94.7 | 117.8 / 105.9 |
| fbe1bc7 | branch Off / On / **On 2** | 109.0 / 99.6 / **87.9** | 39.7 / 35.2 / **31.2** | 109.1 / 91.4 / **78.7** | 120.8 / 104.4 / **88.2** |
| 339e327 | master Off / On | 101.0 / 94.5 | 35.6 / 32.4 | 103.6 / 89.2 | 108.4 / 97.7 |
| 339e327 | branch Off / On / **On 2** | 100.6 / 91.9 / **81.9** | 35.5 / 31.6 / **28.3** | 99.7 / 82.8 / **71.6** | 111.9 / 95.2 / **83.1** |

NSMB from boot Off / On / On 2: 47.2 / 41.9 / 37.1 (3293c47), 42.3 / 37.6 / 32.8 (e7e4a7b), 39.6 / 35.3 / 31.1
(fbe1bc7), 35.8 / 31.7 / 28.0 (339e327).

Against the ranking: on 3293c47 level 1 against Off -9.1 / -5.0 / -18.3 / -15.7 (estimate 11.0 / 4.9 / 19.2 / 16.2),
level 2 against On -11.5 / -3.9 / -12.4 / -14.9 (estimate 11.7 / 4.6 / 12.8 / 16.1). On e7e4a7b level 1 -10.0 / -4.4 /
-18.5 / -17.7 (ranking 11.32 / 4.30 / 17.82 / 15.58), level 2 -11.1 / -4.0 / -13.3 / -17.0 (11.52 / 4.55 / 12.62 /
14.68). On fbe1bc7 level 1 -9.4 / -4.5 / -17.7 / -16.4, level 2 -11.7 / -4.0 / -12.7 / -16.2. On 339e327 level 1 -8.7
/ -3.9 / -16.9 / -16.7, level 2 -10.0 / -3.3 / -11.2 / -12.1. Off's host instructions match master's to 0.01-0.03%;
its model ms difference (up to +4.5 on the cutscene) is the layout. The zone's counts cost NSMB +1.8% host
instructions on e7e4a7b and +0.07% on fbe1bc7 (fewer arena flushes), included in the model ms.

## Re-rank after every merge: the plans stay
| tree | the code's plan, ms a weighted frame | best 26 pages | best at all |
|---|---|---|---|
| e7e4a7b | 9.58 (MKDS 11.52, NSMB 4.55, Platinum 12.62, intro 14.68) | 9.63 | 9.71 (a 19-page stretch) |
| fbe1bc7 | 9.57 | 9.65 | - |
| 339e327 | 8.44 (MKDS 10.66, NSMB 4.09, Platinum 10.17, intro 13.18) | 8.50 | - |

The weighted frame on e7e4a7b is 84.96 model ms; a better plan by under 1% of it is noise, so the plan in the code
stays. The stretch's contents move with each merge (level 1's 7 pages 8.03 -> 8.09 ms on e7e4a7b, 7.82 -> 7.92 on
fbe1bc7, 7.36 -> 7.93 on 339e327 against the previous order), so `sram_rank.sh` runs after every merge.

Pitfall found by the re-rank on 339e327: the heap put the ARM9 CPU state at 0x...fa0, its 704 hot bytes 96 in one page
and 608 in the next, and the mover took the first page (0.09 against 0.39 ms). `sram_region_page` now gives a one-page
region the page holding most of its lines.

## What level 2 adds to level 1's risks (EXP-0052)
1. **The boot loader's bytes**: whether anything reads them after boot (power-off, sleep, USB, warm reset) is not
   known. Against it: a CRC-32 gate (each page must match the dumps), the probe's L, H0, H and M2 (EXP-0056), put back
   at every quit, On 2 only after On passed, Off by default.
2. **A run that dies with level 2 on** leaves our bytes there until a reset (nothing holds a copy of the boot loader's
   bytes); level 2 is refused until then.
3. **Next to the OS's table**: 0xA4008000 is the page after 0xA4004000-0xA4007FFF. `sram_guard` refuses anything below
   0xA4008000; the table scan also refuses any first-level entry with a table in 0xA4008000-0xA4022FFF.
4. More coarse tables (up to 2 static + 5 dynamic megabytes): more TLB misses; On 2 - On on hardware is level 2's net.
5. Longer interrupt-off windows (21 pages at start, 14 at each game open, a take-down and remake at reset and around
   every state save/load: no OS call is ever handed an address inside a moved page, enforced by wrapped fwrite/fread
   that abort on a hit).
6. The dynamic mapping holds heap-object pages: close and reset take it down first.
7. Memory: +16 KB for everyone; with level 2 on, saved copies take 35 x 4 KB + 8 KB.

Gates (723901f): make test 55 suites 2,108,177 checks 0 failed; identity PC against arm-qemu in 25 runs; lockstep
BOTH sram=2 10,853,125 / 7,543,454 / 14,136,653 comparisons, 0 diverged; stale fetches 0.
