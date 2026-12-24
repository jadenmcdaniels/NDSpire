---
id: EXP-0106
title: "Matching 3D views by their finished polygons, and storing fewer of them"
status: dropped
area: r3d
date: 2026-12-23
branch: view-match
bar: 2 ms a frame on the short walk with platinum no slower
predicted: "1 in 3 after 64: platinum -0.04, short walk -2.01, plat-walk-long -0.12 (simulation, EXP-0105)"
result: "1 in 3 after 64: platinum +0.23, short walk -1.44, plat-walk-long +0.10; measured / predicted 0.72 on the short walk. Dropped under the old 2 ms bar (reopened in ROADMAP.md without raw-command rebuilds)"
---

The route EXP-0105 left open for step 1 of the December 23 roadmap. Built and timed on the model; nothing ran on the
calculator. The prototype code is preserved on local branch `view-match`, not on `main`.

## What was built

- A new view whose picture is not stored is compared with the stored ones: a hash over every 13th vertex, then the
  stored view's polygons are rebuilt from its commands in the scan ring and compared whole. On a match the new view uses the
  stored picture, and its own commands hit directly from then on.
- The storing rule was tried in three forms.
- New functions sit at the end of `gpu_3d.cpp`, marked `no_profile_instrument_function`, and the pause keeps its branches. So
  every module kept its profile, without retraining.

## Results

Model ms a frame, change against `main` at `79ac5e1`, shipped settings, one memory layout:

| Matching, with | platinum | Short walk | plat-walk-long | plat-door |
|---|---:|---:|---:|---:|
| `main` | 25.31 | 20.99 | 19.38 | 15.43 |
| `main`'s pause | +0.04 | -0.12 | -0.37 | +0.03 |
| Never pause | +0.69 | -1.44 | -1.07 | +0.03 |
| 1 in 3 after 64 views | +0.23 | -1.44 | +0.10 | +0.03 |

- The matching is right: in a build that never pauses, 21 and 40 matches on the walks, all exact, no false candidate. The two
  checked pictures of every run equal the PC build's.
- The short walk went from 71 to 112 hits, near the simulation.

## Why the prototype fell short of the old 2 ms bar

- An exact match cost about 5 ms, not 3.5, because the prototype rebuilt the stored view's polygons from raw commands on every
  match: 21 matches added ~0.26 ms/frame on the short walk.
- `main` stores 68 views on `platinum`, not the simulated 87, because the simulation left out draws that are refused. The
  `1 in 3 after 64` rule stored 75, costing `+0.23 ms` on `platinum`.

## How far to trust it

- One layout, and only the Platinum scenes. The other games and save states were not checked, since nothing shipped.
- "`main`'s pause" already gave `-0.37 ms` on `plat-walk-long` with `+0.04 ms` (noise) on `platinum`.

## Reassessment (2026-12-23)

This branch was dropped prematurely under the retired `2 ms` single-shot bar. `-1.44 ms` on `plat-walk` is nearly a third of
the walk's remaining gap to 60 fps, and even the zero-regression "`main`'s pause" variant won `-0.37 ms` on `plat-walk-long`.
The `5 ms` per-match overhead is an artifact of rebuilding polygons from raw commands instead of storing a compact canonical
projected-polygon signature/digest alongside each view. Reopened in [ROADMAP.md](../ROADMAP.md).
