---
id: EXP-0067
title: Cached display-list runs and box-rejected runs
status: dropped
area: geom
date: 2026-12-05
branch: perf/dec05-geom3
bar: 2.5 ms a DS frame at Twinleaf for both ideas together
result: estimated ~1.9 ms (band 1.6-2.2; 2.57 with zero cost for the new code); not built
source: DEVNOTES "Cached display-list runs and their boxes: sized, not built"
---

## The ideas

1. A DMA run whose words did not change since its last delivery is not read again: a cache keyed by source and
   length, a write generation per guest page; delivery becomes a check plus a pointer.
2. A run whose object-space box lies beyond one X/Y clip plane (with the skim's rounding margins) is rejected
   whole.

## How it was sized

A probe build (`make pc GEOMPROBE=1`, `tools/geom/g3probe.sh`) with hooks in the GXFIFO DMA path, the FIFO
write, swaps, replay and skim, and an optional write watch through the code-page bits. Compiled out of every
other build (the model ELF stayed byte-identical).

## Estimate per DS frame at Twinleaf

- Idea 1: ~0.86 ms fast / ~0.88 default (gross 1.13 / 1.15, less ~0.27 for look-up, page generations,
  recording segments and the watch's slow stores).
- Idea 2: ~1.05 ms with the box cached by idea 1; ~0.9 alone with the box made in the delivery loop.
- Together ~1.9 ms (band 1.6-2.2; 2.57 if the new code were free). Bar 2.5 ms: stopped at stage 0.

## What the measurements say, for a later attempt

- DMA'd lists repeat word for word (99.1-99.7% of DMA words on all four scenes; no (source, length) ever came
  back with other words). On Pokemon their 4 KB pages are not written between swaps. On MKDS a generation per
  16 KB loses 45% of hits (4 KB: 13%), so 4 KB generations would be needed, finer than the code-page TLB grain:
  21-115 extra slow stores a swap.
- The CPU-written command buffer (matrices, materials) equals the previous swap's at the same place 95% of the
  time but entirely in only 28 of 155 swaps (Twinleaf), never on NSMB/MKDS: its ~1.4 ms of delivery is not
  cacheable as a stream.
- MKDS delivers by GXFIFO-mode DMA, where the lazy run path never runs; a cache would have to keep that DMA's
  pacing (295 runs a swap in the default timing).
- The skim takes nothing from 583.9 vertices a swap of box-rejectable runs at Twinleaf: it enters only after a
  dropped separate polygon and backs off after one that did not pay. That part of idea 2 (~0.3-0.4 ms) needs no
  cache and is the cheapest piece left (see EXP-0071 for the attempt).
- A memo of whole run results does not pay: 1,546 vertices a swap are in runs whose words and input state equal
  the swap before's, 1,035 of them box-rejectable anyway.

## Pitfalls

- A probe comparing a run's pages since its last delivery must mirror all 4 MB of main RAM; the 16 KB figure
  needs the region's four 4 KB pages, not the run's own.
- An empty `G3P_WATCH=` must mean off; `getenv` alone is not the test.
