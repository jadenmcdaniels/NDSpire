---
id: EXP-0104
title: "Why 3D views miss the view cache, and what a fix would give"
status: dropped
area: r3d
date: 2026-12-23
branch: view-misses
bar: 2 ms a frame on the short walk from the largest fixable cause, or step 5 stops before building
result: "Model: never pausing the storing saves 0.84 ms a frame on the short walk and 0.64 on the long one, but costs platinum 0.64. No other single cause can give more than about 1 ms on the short walk. Stopped at stage 2"
---

The first two stages, recording the causes and the what-if, of step 5 of the old plan "Platinum at 60 with no frameskip". Nothing was shipped and
nothing ran on the calculator.

## How it was measured

- Shipped settings, measured timings, profile-guided build, on `b56ff12` (the code of `main` at `69e9b54`).
- Short walk: `tools/speed/games/plat-walk.keys`, state 19049, frames 19060 to 19459. It ends standing still.
- A trace build named the cause of every 3D draw and kept an unlimited record of the exact inputs: the commands the cache
  compares, and the finished background polygons, vertices and registers. It only labels draws.
- Times are from separate builds with one constant changed (`firstBudget`), which kept every module's profile.
- The two checked pictures of each timed run equal the PC build's.

## Storing views without a pause

Model ms a frame. Today storing pauses at 32 and at 128 views, unless an earlier view has come back.

| Scene | Today | Never pause | Change | Change, second layout | Pause at 64 | Pause at 96 |
|---|---:|---:|---:|---:|---:|---:|
| Short walk | 20.99 | 20.15 | **-0.84** | -0.83 | 20.15 | 20.15 |
| plat-walk-long | 19.38 | 18.74 | **-0.64** | -0.64 | 20.06 | 20.45 |
| platinum | 25.31 | 25.95 | **+0.64** | +0.66 | 25.32 | 26.08 |
| plat-door | 15.43 | 15.43 | 0 | - | - | - |

- A miss turned into a hit saves about 19 ms of drawing and 5 ms of geometry. Storing a view costs about 5 ms.
- `platinum` almost never returns to a view, so it only pays. The pause is there for such routes.
- Moving the pause does not help: at 64 or 96 views the long walk is slower than today.

## Causes

3D draws in the timed frames, today's build:

| Draws | Short walk | plat-walk-long | platinum | plat-door |
|---|---:|---:|---:|---:|
| Hit | 71 | 351 | 3 | 0 |
| Never seen before | 48 | 117 | 120 | 44 |
| Same picture, other commands | 21 | 44 | 0 | 5 |
| Same commands, not stored before | 20 | 32 | 0 | 0 |
| Same commands, stored or on hold, refused | 6 (`paint`) | 9 (`retry`) | 4 (`cooldown`, `finish`) | 38 (32 `key`, 6 `cooldown`) |
| All | 166 | 553 | 127 | 87 |

Most a fix could give on the short walk, before its own costs: not stored 1.2 ms (0.84 measured), other commands 1.0 ms,
`paint` 0.4 ms. All three together might just reach 2 ms.

- **Same picture, other commands** was not in the plan. Of the short walk's 21, 13 have command lists of another length or
  order, 6 differ only in material colours, and 2 showed no difference in the dump. A match on the finished polygons
  would save the drawing but not the geometry.
- **plat-door:** the 32 `key` misses are known views whose polygons after the stored part fail the check (`checktail`). The
  ceiling is 1.5 ms with outdoor drawing costs, probably too high for the house. Why the check fails was not looked into.
- **`key` in the trace is several causes:** the pause, the 256-view limit, other full tables, a failed check. A view stored
  for the first time is logged `ok` though it cost a full drawing.

## How far to trust it

- Model only. The ceilings multiply counts by one average cost, taken from the short walk; the pause table is measured.
- One town, one route each way. A route that doubles back gains, one that does not loses.

## Where to go

"Never pause" alone slows `platinum` (`+0.64 ms`), so it is not shipped by itself. However, the retired `2 ms` single-shot
bar no longer closes view-cache work: see [EXP-0105](EXP-0105-view-store-cost.md), [EXP-0106](EXP-0106-view-picture-match.md)
(which already measured `-1.44 ms` on `plat-walk`), and [ROADMAP.md](../ROADMAP.md) for the reopened fast-fingerprint and
cheaper-store plan.
