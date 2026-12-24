---
id: EXP-0107
title: "The missing ms of Twinleaf Town: counts under fixed-depth matching"
status: measured
area: host
date: 2026-12-23
branch: platinum-counts
bar: one or two ideas with a ceiling of 3 ms a frame or more each on platinum (bar retired in ROADMAP.md)
result: "Under the fixed-depth (dz == 0) check: shifted polygons 2.7 ms, hidden pixels ~0.7 ms, unseen geometry ~0.6 ms, no single guest routine above ~0.3 ms after MIi_CpuSend32. Fixed-depth check missed North/South dz != 0 scrolling (reopened as Idea 7b)"
---

Stage 0 of step 5 of the December 23 roadmap: counts only, on `main` at `79ac5e1`, model, shipped settings. The scene had 125
heavy and 174 light frames and took 25.3 ms a frame (`24.90 ms` after PR #41, `~24.48 ms` with `turn=1`); 60 a second allows
about 15.1.

## Is a new view the last one, moved?

| Against the view drawn just before | platinum | Short walk | plat-walk-long |
|---|---:|---:|---:|
| Pixels equal after one shift (stored views) | 90% | 92% | 87% |
| Polygons shifted exactly, same depth (`dz == 0`) | 40% | 67% | 23% |
| The same, by area of their boxes | 34% | 53% | 21% |

Under the strict `dz == 0` filter, only 34% of polygon box area matched on `platinum` (34% of 8.0 ms of drawing = **2.7 ms**,
before copying the old picture and mending edges and overlaps).

## Work for things nobody sees

- **Pixels:** 2.5 are drawn for each one on the screen (short walk 3.1, long walk 2.4).
- **Finished polygons:** at most 23% are fully hidden (27%, 22%). Texture holes and translucent polygons counted as solid, so this is
  an upper limit.
- **Submitted polygons, for each list built:** 286 kept; dropped are 109 outside the screen, 40 facing away, 27 clipped to
  nothing, and 97 by the quick quad test. Another 67 whole pieces of display lists are culled before that.

Estimates from these: never drawing a hidden pixel about **0.7 ms** a frame, from the cost of each instruction
([EXP-0108](EXP-0108-hidden-pixels.md)). A first estimate here said 2.5, by charging hidden pixels like shown ones. EXP-0064,
EXP-0094 and EXP-0108 tried this and lost to their own cost. Geometry of hidden and dropped polygons about **0.6 ms**.

## The game's own code

By guest block, everything the emulator did for it (`tools/cpu/cpu_ctx_run.sh`), 4,152 blocks:

| Blocks, busiest first | Share of the ARM9's cost |
|---|---:|
| 1 (the 3D word send, 0.78 ms, already native: EXP-0102) | 9% |
| 5 | 25% |
| 20 | 42% |
| 100 | 63% |
| 300 | 77% |

After the send no single block is above about 0.3 ms on average, so no single guest routine replaces multiple milliseconds by
itself.

## How far to trust it

- One town. The ceilings are shares of measured times, not what-if builds.
- Hidden polygons come from a simple depth buffer on the dumped lists, not from the renderer.
- Block costs include work the emulator happens to do after a block, such as part of the scheduler.

## Reassessment (2026-12-23)

The original conclusion ("no idea of 3 ms; 60 with every frame drawn is not realistic") had two flaws and is superseded by
[PERF-REPORT.md](../PERF-REPORT.md) and [ROADMAP.md](../ROADMAP.md):

1. **Broken `dz == 0` assumption:** Requiring identical vertex depth discarded nearly 100% of North/South scrolling polygons
   under Platinum's pitched ~45–55° camera (explaining why `plat-walk-long` dropped to 21% polygon area even though 87% of
   rendered pixels matched). Relaxing `dz` / screen-edge clipping matching reopens shifted-frame incremental 3D (**Idea 7b**,
   Wave 3.1 of [ROADMAP.md](../ROADMAP.md)).
2. **Silver-bullet 3 ms bar:** Demanding a single 3 ms cut ignores both additive stacking of exact `0.4–1.1 ms` wins across
   3D, JIT, 2D emit, geometry, and Level-3 SRAM (immediately demonstrated by PR #41 / [EXP-0110](EXP-0110-palette-trans-and-flip-arm.md),
   which shipped `-0.41 ms` avg / `-0.97 ms` heavy) and steady-state walking scenes (`plat-door` ~60 fps, `plat-walk-long`
   ~3.4 ms away once JIT warm-up fades).
