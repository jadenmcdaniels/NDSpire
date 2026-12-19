---
id: EXP-0055
title: "On-chip SRAM: the stack, an arena hot zone by run-time profile, and a level 3 (not built)"
status: dropped
area: sram
date: 2026-11-30
branch: m7/sram2
result: "stack pages worth ~1.3% of a frame but not mappable safely; a profiled hot zone was superseded by the JIT's own zone; a level 3 of at most 13 pages worth about 1.8 ms a weighted frame"
source: "FINDINGS Part 38 (the stack's figure); DEVNOTES \"M7 on-chip SRAM, level 2\" (The stack; A JIT hot zone; A level 3?)"
---

Candidates the level 2 ranking (EXP-0054) priced and that were not built, with why.

## The stack
On the calculator the program stack is the OS's 64 KB-page mapping at 0x1800xxxx, not a 1:1 section: gpSP's mover
cannot take it. Under qemu its top two pages rank 1.14 + 0.29 ms; marked as SRAM on top of level 2 (plugin
`fast=407fe000-40800000`, no code change) they gave **-1.6 / -0.4 / -1.8 / -2.2 ms a frame** (MKDS / NSMB / Platinum /
nsmb-intro; 1.3% of On 2's frame on the mean), less the two level 2 pages they would displace (about 0.2 each).
To have it, the core would run on its own stack in a heap page the dynamic mapping takes. Risk: everything
`nds_core_run` calls (the frontend's vblank drawing, the logger's file writes, USB sound OS calls, ROM-cache file
reads) would run on it: 8 KB or more of heap with no guard, or a switch back to the OS stack around every callback;
an OS that checks its task's stack bounds would fault. **For about 1% of a frame: not built.**

## The ARM9 arena's hottest pages, by run-time profile
From boot, the arena's hottest pages as they lie: top 4 give 3.14 / 0.68 / 6.95 / 5.47 ms (about 1.0 ms a page), top
8 4.75 / 1.13 / 9.56 / 8.51; all of the arena beyond the stubs' pages 12.7 / 4.4 / 12.9 / 14.2 ms in 129-180 pages,
anywhere up to +800 KB. That beats anything left in level 2 per page (1.0 against 0.2-0.5), but only with a run-time
profile: a per-page counter bumped at each slice start, and every few seconds the dynamic mapping remade with the 4-8
hottest pages. Not built as a remap; the JIT's own hot zone (hottest blocks promoted into the arena's first, moved
pages) took its place and is in the level 2 plan.

## Level 3
Of the 64 SRAM pages, 8 are the OS's, level 1 has 10, level 2 27: 19 left. Of those 0xA402C000-0xA402F000 hold the
OS's small tables (pointers to its clock code), 0xA4035000 is gpSP's clock-switch page and 0xA403F000 may be a stack
top: **at most 13** (0xA4023000, 0xA4027000-2A000, 0xA4034000, 0xA4036000-38000, 0xA4038000-3C000), all boot-loader
leftovers with power-on noise in parts, so level 2's CRC check would not hold across power cycles (a masked check and
an H0-style watch first). All 7 coarse-table slots are used, so new pages would have to fall in megabytes that already
have a table. Value on master 339e327 (`sram_budget.py`'s curve): the next 8 pages about 1.1 ms a weighted frame (1.5%
of 77.8), the next 16 about 2.2 (2.8%), at 0.13-0.15 ms a page against level 2's 0.32; with 13 pages about 1.8 ms.
Not built.

## Also not taken
- A fresh order of the whole 84 KB stretch: +1.8K to +7.6K I-misses a frame with the tile Off.
- r3df's texture cache pages (0.2-0.5 ms), 2D line buffers and 3D tables (0.38 ms; 1.55 + 0.60 in the intro only,
  needing a third static megabyte), the lookaside and TLB pages (0.14-0.18).
- Holding the OS's auto power-down while mapped: no proven way.
