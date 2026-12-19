---
id: EXP-0066
title: Geometry stretch variants - build on read, a small pending buffer, hashed run bounds
status: dropped
area: geom
date: 2026-12-05
branch: perf/dec05-geom2
bar: faster than the eager engine, identical state files
result: building on read cost 11.61 vs 8.76 model ms of geometry a DS frame and changed dead state bytes; the other two not built
source: DEVNOTES "One geometry run a display list: the lazy path" (Tried, not kept or not built)
---

Three alternatives considered while building the lazy geometry path (which was kept); none of them was.

## Leaving the stretch unbuilt at its swap, built when the rasteriser reads it

Forced with `geomskip=3`. NSMB's and MKDS's final states differed in 23 and 54 bytes of dead values (the clip
matrix while dirty, the saved polygon's size, first vertex and orientation), and it cost more: 1,781,942
instructions and 11.61 model ms of geometry a DS frame at Twinleaf (fast timing) against 1,012,026 and 8.76 ms
eager. Dropped.

## A small reused pending buffer (words still cached when executed)

Not built. Executing from it is the eager engine with more words a run, and GXSTAT's 230 reads a swap force a run
per block anyway. The recording's cold read measures only 0.50 ms a DS frame (stream 0.29 + replay 0.21 ms of
data stalls), which is the ceiling.

## A bounding value per run of vertices, cached from the swap before and verified by a hash

Not built. The hash must read every word (the same cold read) at 3-4 instructions a word, against 13 a word for
the assembler skim it would skip. See also EXP-0067 for the generation-based version of this idea.

## Context: what the kept lazy path costs by instruction count

Twinleaf's whole frame went from 6,451,453 to 6,588,275 instructions (fast, +2.1%) and 6,940,703 to 7,239,497
(default, +4.3%), while the model frame went 60.8 -> 59.0 ms and 64.0 -> 61.9 ms: instructions are a poor guide
when a change mostly changes what gets evicted.
