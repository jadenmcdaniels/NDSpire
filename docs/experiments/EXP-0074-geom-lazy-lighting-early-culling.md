---
id: EXP-0074
title: Lazy lighting, a lazy clip matrix, earlier culling
status: dropped
area: geom
date: 2026-12-06
branch: perf/dec06-geom
bar: -1.5 ms a mean Twinleaf fast frame
result: every candidate under the bar at stage 0 (lazy lighting <=0.11 ms, 0.23 with lazy light terms, 0.96 on MKDS; dead matrix commands 0.02 ms); nothing built
source: DEVNOTES "Not built: lazy lighting, a lazy clip matrix, earlier culling"; FINDINGS "Where the geometry build's work goes, by command and by fate"
---

## The ideas

Skip geometry work whose result is never read: light a vertex only if it ends up in a drawn polygon, rebuild the
clip matrix only when read, cull before transforming, drop dead matrix commands.

## How it was measured

A stage-0 probe (`GEOMS0=1`, compiled out of every product build) attributing each geometry command's work to the
fate of its result (drawn, culled, clipped away, never read), with `tools/geom/s0cat.py` to tabulate.

## Results

| candidate | best case per mean Twinleaf fast frame |
|---|---|
| lazy lighting | at most 0.11 ms (0.23 with lazy light terms; 0.96 ms on MKDS) |
| lazy clip matrix | 0: already rebuilt only where read (the `clipDirty` test in `addVertex` and four other readers) |
| earlier culling | impossible: culling tests the transformed vertices |
| dead matrix commands | 0.02 ms |

The largest block of unread work is the vertices in no drawn polygon (2.15 ms including the skim's 0.83). The only
exact way known to reject them reads and tests each one; at the skim's cost the gain is about 0.7 ms.

## Why dropped

All candidates below the 1.5 ms bar on the target scene. Lazy lighting is the only one with real weight, and only on
MKDS (0.96 ms); worth revisiting if MKDS becomes the target scene. Kept: the probe and its tool.
