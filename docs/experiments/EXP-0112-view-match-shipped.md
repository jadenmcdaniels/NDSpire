---
id: EXP-0112
title: "Matching 3D views by their finished polygons, with the storing rule left alone"
status: kept
area: r3d
date: 2026-12-23
branch: view-match2
bar: beats the noise band on a walk at two layouts, no scene slower beyond its band, every frame and save state the same
predicted: "plat-walk-long -0.37, plat-walk -0.12, platinum +0.04 (EXP-0106, main's pause)"
result: "Against main at two layouts: plat-walk-long -0.31 / -0.35 ms a frame, platinum +0.07 / +0.04 (band 0.09). On against off in one program: plat-walk-long -0.37 / -0.37, measured / predicted 1.0"
---

The part of EXP-0106 that costs nothing elsewhere: a new 3D view whose finished polygons equal a stored view's takes that view's
picture. The rule for which views are stored is `main`'s. On by default; headless `viewmatch=0` turns it off.

## How a match is made

- A hash over every 13th vertex only narrows the search. The stored view's polygons are rebuilt from its commands and compared
  whole, with the tail that is not part of the stored commands, before its picture is used.
- The new view then stands for the stored one, and its own commands hit directly from then on.
- The new functions are at the end of `gpu_3d.cpp` and kept out of the profile: every module kept its counters.

## Speed

Model ms a frame, shipped settings, measured timings, `main` at `fdccb78`, `LAYOUT_SEED` 0 / 1:

| Scene | main | this | change | band |
|---|---:|---:|---:|---:|
| plat-walk-long | 19.194 / 19.220 | 18.886 / 18.870 | **-0.31 / -0.35** | 0.08 |
| plat-walk | 20.705 / - | 20.638 / 20.652 | -0.07 / - | - |
| platinum | 24.862 / 24.898 | 24.932 / 24.942 | +0.07 / +0.04 | 0.09 |
| plat-door | 15.273 / 15.297 | 15.323 / 15.326 | +0.05 / +0.03 | 0.07 |
| plat-bag | 8.338 / - | 8.332 / 8.327 | -0.01 / - | 0.03 |
| nsmb | 25.644 / 25.669 | 25.647 / 25.677 | 0.00 / +0.01 | 0.16 |
| mkds | 100.483 / 100.457 | 100.554 / 100.479 | +0.07 / +0.02 | 0.36 |

- One program, on against off (before three sizing counters were taken out): plat-walk-long -0.37 / -0.37, plat-walk
  -0.12 / -0.13, platinum +0.02 / +0.01, plat-door 0.00 / 0.00. The rest of the difference to `main` is where the code lies.
- Matches in the runs: 40 on plat-walk-long, 7 or 8 on plat-walk, none on the others. No hash ever led to a wrong candidate.
- nsmb, mkds, nsmb-map and the five held-out scenes run the same number of instructions on and off: it never starts there.

## On the calculator

CX II at 288 MHz with the cable in, plat-walk-long, 1,184 timed frames, `cache=2M`, one server build, the switch per job. Cycles
a frame, in millions:

| On-chip memory | off | on | change |
|---|---:|---:|---:|
| all of it | 7.724 | 7.566, 7.563 | -0.16 (-2.1 %, 0.55 ms) |
| 4 KB left out (`sram_level2_partial`) | 7.857 | 7.715 | -0.14 (-1.8 %, 0.49 ms) |

- Only one off run got all of its memory; it had the arena at another address than the two on runs. Later jobs all lacked the
  same 4 KB, so the second pair was run in that state, at equal addresses. Its times are not those of the full mapping.
- With every frame hashed, on and off give the pictures and sound of the ARM build under qemu.
- The server was built before the three sizing counters were taken out. Nothing was run at 396 MHz.

## Exactness

On against off on the ARM build under qemu, every frame hashed (`hash=all`; with `measure=` alone the timed frames are not):

- platinum, plat-walk, plat-walk-long, plat-door, plat-bag: 2,796 frames, all pictures and the sound equal.
- 28 save states taken on the way are byte-identical. Two of them, loaded and played on for 817 and 367 frames, give the
  frames of the run that did not stop. (Before the counters were taken out; plat-walk and plat-walk-long were run again after.)
- `tests/v35_view.c` has a test of the stand-in views, with every hit compared pixel by pixel with a new drawing.

## Why the rebuild stays

The roadmap asked for a stored digest or stored polygons in its place. A digest alone is not exact. A view has 41 KB of vertices
and polygons on average (188 views on plat-walk-long, 50 KB at most), so copies of the stored views would take megabytes. At
EXP-0106's 5 ms a match the rebuilds are at most about 0.17 ms a frame on plat-walk-long.

## Left

EXP-0106's other storing rule gave -1.44 ms on plat-walk but +0.23 on platinum. A rule that gets the first without the second,
and a cheaper `encode_span` (EXP-0105), are still open.
