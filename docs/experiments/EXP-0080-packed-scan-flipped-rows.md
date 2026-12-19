---
id: EXP-0080
title: Flipped opaque rows (and other minor row classes) in the packed ARM band loop
status: dropped
area: r3d
date: 2026-12-13
branch: perf/raster-w
bar: worth its bytes in the band loop
result: -1,346 instructions and -0.022 ms a frame for 464 bytes of band code; not kept (translucent perspective rows in the same step were kept: -0.23 ms raw)
source: DEVNOTES "December 13. Translucent perspective rows in the packed ARM band loop; flipped rows not worth their bytes"; FINDINGS "Translucent perspective rows in the packed ARM band loop"
---

## Context

The packed band loop handed six general row classes to C one row at a time. Census on the Platinum short walk, per
batch: translucent perspective 423 rows / 2,172 pixel visits, flipped 110 / 1,985, Gouraud 131 / 380, linear W
6 / 147, translucent equal W with slope 4 / 60, dividing 14 / 36, modulated 0. Translucent perspective rows without
a division were moved to ARM and kept (walking -47,812 instructions, raw -0.23 ms, 3D -0.26 ms; band loop
2,352 -> 2,628 bytes).

## Tried, not kept: flipped opaque rows in ARM

A per-axis flip bit and clamp from the polygon fields, then the masks; only alpha 63 writes. Short route: -1,346
instructions a frame, -0.022 ms, for 464 bytes of band code. The C row loop costs about what the ARM loop does per
pixel, so only the per-row call was saved.

Not built: Gouraud (380 visits a batch), linear W (147), dividing (36) and modulated rows, all smaller than flipped.

## What is left (largest C share)

Tile rows that go back to C (translucent or linear non-uniform quad rows): 128 rows, 3,592 visits a batch, about
155,831 instructions / 308,807 cycles a batch; and the remaining software division (106,958 instructions a batch).

## Pitfall

The opaque C paths disagree on texels with alpha 1..62 (some write any nonzero alpha, others only 63). Production
LUTs of opaque polygons only hold 0 and 63, but random tests do not: an ARM row class must copy exactly the C path
it replaces.
