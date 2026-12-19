---
id: EXP-0071
title: Off-screen display-list runs rejected by a box made at delivery
status: dropped
area: geom
date: 2026-12-06
branch: perf/dec05-gbox
bar: -0.6 ms of geometry a DS frame at Twinleaf
result: +0.79 ms of geometry a DS frame at Twinleaf (slower); text +11,952 B, heap +2,224 B; not kept
source: DEVNOTES "Tried, not kept: off-screen display-list runs rejected by a box made at delivery"; FINDINGS "A box per display-list run, made at delivery"
---

## The idea

Idea 2 of EXP-0067 without the cache: while delivering a display list, record a bounding box for each run of
vertex-data commands (0x20-0x27) with 16 or more vertices (an assembler routine, 184 entries of 12 bytes). At the
swap, skip any region whose box lies beyond the skim's X or Y clip plane, leaving through the skim's own exit.
Switch `geombox=0|1`.

## Exactness

The box holds every coordinate the region writes, rounded outward. The skim's test is a linear form, largest at
the box corner taking the high end of each positive coefficient; that corner fits 16 bits and the clip matrix is
tame, so the 64-bit sum is exact. Below 0 there, every vertex passes the skim's own test, and the exit replays from
the same marks.

## Gates passed

geom / gx_dma / tns_link 5,564 checks; test-games 5,285; the skim comparison tool in three modes on four scenes;
8 of 8 identity runs from power-on; 0 differences.

## Result and why it was dropped

Geometry got 0.79 ms slower a DS frame at Twinleaf instead of the 0.6 ms faster the stop rule required. Building
a box for every qualifying run at delivery costs on all runs, while rejectable runs are few; and the code size
(+11,952 bytes of text) competes with the hot stretch. The sizing in EXP-0067 had already shown that the skim
itself takes nothing from these runs (~0.3-0.4 ms available); a cheaper way to reach that share remains open.
