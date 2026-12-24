---
id: EXP-0105
title: "Can storing a 3D view cost a third less, and what else reaches step 1's bar"
status: measured
area: r3d
date: 2026-12-23
branch: view-store
bar: storing a view a third cheaper than its 4.7 ms, or step 1 of the roadmap stops as planned
result: "Not shown: the best encoder found on paper saves about 30 to 34% only if two invasive changes both work in full. Simulated, matching by picture plus storing one new view in 3 after the first 64 gives -2.0 ms on the short walk and about 0 on platinum at today's storing cost"
---

Stage 0 of step 1 of the December 23 roadmap. Nothing was built that ships, and nothing ran on the calculator.

## How it was measured

- `main` at `79ac5e1`, shipped settings, measured timings, profile-guided build. The baseline gives the report's numbers:
  25.31 (platinum), 20.99 (short walk), 19.38 (plat-walk-long), 15.43 (plat-door), 8.32 (plat-bag).
- Function times of "never pause" are from EXP-0104's runs, which have the same emulator code.
- A temporary build without the pause wrote every stored picture to a file: 101, 70 and 181 views. plat-door stored none.
- Storing policies were simulated on EXP-0104's traces of the three outdoor scenes.

## Where a store's 4.7 ms goes

Never pausing adds 191 ms to the whole `platinum` run. `encode_span` is 108 of them, the recording around moving characters
(`v35_try`, `evalTrans`) 41, `admit` 16, the rest small.

- `encode_span` is about 2.7 ms a view. About half is waiting for some 5,500 data cache misses: half for the new picture, half for
  the copy it is compared with. The ARM926 ignores prefetch hints, so fetching ahead is not possible.
- Little changes between two stored views: 8 to 13% of the pixels after a shift of 2 pixels or 2 rows, 4.7 to 6.7 KB a view.
- Coding each view alone would avoid the second read, but takes about 17 KB a view.

What could be saved, **estimated and not built**:

| Change | ms a view | Needs |
|---|---:|---|
| Compare 16 pixels at once, without translating colour numbers | 0.7 | numbers that stay the same between views; today 86 to 92% of pixels |
| Encode each band while it is drawn | 0.5 to 0.8 | the shift known before the picture is complete, undo on failure |
| Interning colours less often | up to 0.2 | the same stable numbers |

All of it together is 30 to 34%, with nothing lost. Earlier estimates of this kind came in at 0.3 to 0.8 of the prediction.

## Storing fewer views instead

Simulated change against today, ms a frame. "1 in N after K": store the first K views, then one new view in N until a view returns.
Matching by picture is charged with 0.1 ms for a hash on each miss, and 3.5 ms on each match to rebuild the stored view's
polygons and compare them all. Those two costs are guesses.

| Storing at today's 4.7 ms | platinum | Short walk | plat-walk-long |
|---|---:|---:|---:|
| Pause as today, match by picture | +0.04 | -0.34 | -0.55 |
| Never pause, match by picture | +0.54 | -2.01 | -1.11 |
| 1 in 2 after 64, match by picture | +0.10 | -2.01 | -0.37 |
| **1 in 3 after 64, match by picture** | **-0.04** | **-2.01** | **-0.12** |
| The same, storing at 4.0 ms | -0.23 | -2.10 | -0.19 |
| 1 in 3 after 32, commands only, matching free | -0.41 | -0.33 | +0.86 |

## How far to trust it

- The simulator is a little kind: for "never pause" it says +0.50 and -1.00, measured were +0.64 and -0.84.
- The short walk has 48 different views. Any K of 48 or more keeps them all, so K=48 was not chosen although it looks best.
- Three routes in one town. The policy's two numbers are fitted to them.
- 20 of the short walk's hits, and most of the gain over EXP-0104, come from matching by picture.

## Reassessment (2026-12-23)

The 30–34% encoding reduction (`~1.4–1.6 ms` per stored view) and picture-matching policies were gated against a single-shot
50% / 2 ms bar that has since been retired (see [ROADMAP.md](../ROADMAP.md)). Even a partial encoder win (e.g., comparing
tokens without colour-number translation, `~0.7 ms/view`) plus a fast projected-polygon fingerprint (avoiding the 5 ms
command-replay rebuild of [EXP-0106](EXP-0106-view-picture-match.md)) remains reopened as a cumulative win.
