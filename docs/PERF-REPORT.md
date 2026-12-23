# Where NDSpire's frame time goes, December 23, 2026

Platinum's heaviest scene takes 25.3 ms of emulation a frame, and 60 frames a second allows about 15.1. **Faster 3D drawing
alone cannot close that gap:** with drawing free, the scene would still take 17.3 ms.

Code: `main` at `69e9b54`. Goal: Pokémon Platinum at 60 with every frame drawn, at 396 MHz with USB sound. This replaces the
time table of the December 21 plan. What to do about it is in [ROADMAP.md](ROADMAP.md).

## Speed now

Speed model, every frame drawn, sound on. "Whole frame" adds 1.63 ms for the OS and the screen.

| Scene | Emulation, ms | Whole frame, ms | Frames a second | To cut for 60, ms |
|---|---:|---:|---:|---:|
| platinum (Twinleaf Town, heaviest) | 25.31 | 26.9 | 37 | 10.2 |
| Platinum, short walk | 20.99 | 22.6 | 44 | 5.9 |
| plat-walk-long | 19.38 | 21.0 | 48 | 4.3 |
| plat-door | 15.43 | 17.1 | 59 | 0.3 |
| plat-bag | 8.32 | 9.9 | 60 | - |
| nsmb | 25.64 | 27.3 | 37 | 10.5 |
| mkds | 100.44 | 102.1 | 10 | 85.3 |

The five held-out games, total speed only (they are never profiled):

| Scene | Emulation, ms | Frames a second |
|---|---:|---:|
| cvdos | 38.57 | 25 |
| mph | 48.14 | 20 |
| acww | 67.83 | 14 |
| sm64ds | 90.15 | 11 |
| zeldaph | 141.35 | 7 |

These are averages. Platinum's heavy and light frames differ by a factor of 4 to 5, so a scene can average 60 and still be
uneven.

## Where Platinum's time goes

Ms a frame, averaged over all frames of the scene:

| Work | platinum | Short walk | plat-walk-long | plat-door |
|---|---:|---:|---:|---:|
| 3D drawing | 8.03 | 4.81 | 3.60 | 3.38 |
| Game CPU: translated code, memory access, interrupts | 7.07 | 7.02 | 7.08 | 6.14 |
| Translating code | 0.95 | 0.74 | 0.27 | 0.28 |
| 3D geometry | 3.62 | 2.81 | 2.53 | 2.54 |
| View cache | 1.44 | 1.48 | 1.68 | 0.09 |
| 2D | 1.25 | 1.23 | 1.38 | 0.53 |
| Sound | 1.08 | 1.09 | 0.97 | 0.89 |
| Scheduler, DMA, I/O | 1.02 | 1.02 | 1.06 | 0.87 |
| Memory copies | 0.45 | 0.38 | 0.34 | 0.29 |
| Rest | 0.39 | 0.43 | 0.47 | 0.42 |
| **Total** | **25.31** | **20.99** | **19.38** | **15.43** |

**Do not read this against the December 21 table as progress.** That one had the short walk at 33.0 ms, with older memory
timings that were too slow and without the profile-guided build. Steps 3 to 5 gave about 0.4 ms of the difference.

### Heavy and light frames

A heavy frame draws the whole 3D scene. A light one draws none, or takes the background from the view cache.

| Work, ms | platinum, heavy | platinum, light | Short walk, heavy | Short walk, light |
|---|---:|---:|---:|---:|
| 3D drawing | 19.18 | 0.02 | 19.60 | 0.12 |
| Game CPU | 13.21 | 2.67 | 13.70 | 4.90 |
| Translating code | 1.92 | 0.24 | 2.32 | 0.23 |
| 3D geometry | 2.60 | 4.34 | 3.02 | 2.74 |
| View cache | 3.02 | 0.31 | 3.62 | 0.80 |
| 2D | 2.94 | 0.04 | 2.94 | 0.68 |
| Everything else | 4.05 | 2.15 | 4.17 | 2.52 |
| **Total** | **46.92** | **9.78** | **49.37** | **11.99** |
| Frames | 125 | 174 | 96 | 303 |

## What the numbers say

1. **No single area is enough outdoors.** With 3D drawing free, `platinum` would take 17.3 ms, the short walk 16.2 and the long
   walk 15.8, all over 15.1. The CPU, geometry or view cache must give too.
2. **The heavy frame is the problem.** With light frames as they are, `platinum`'s heavy frames must go from 46.9 ms to
   about 22.5.
3. **Drawing and the game CPU are the two large parts**, 60% of `platinum` together. The CPU part is nearly the same in all
   three outdoor scenes, so a gain there counts everywhere.
4. **One function is 40% of the drawing:** `r3df_palette_band_arm`, 7.6 of 19.2 ms in a heavy frame. The next is
   `r3df_scan_sides`, 1.7 ms.
5. **Storing views costs more than expected.** The view cache takes 3.0 ms of a heavy `platinum` frame, 1.8 of it packing
   pictures (`encode_span`), in a scene that almost never reuses one.
6. **Translating code is a loading cost.** It takes about 300 ms in each outdoor run, whether that has 299 or 1,184 frames, so
   it fades in long play. In `platinum` it is 1.9 ms of a heavy frame.
7. **2D takes 2.9 ms of every heavy frame**, 2.1 of it putting the 3D picture on the screen (`g2d_f_emit_direct`).

## How far to trust it

- **The model:** 1.1% too fast on average over 13 scenes against the calculator (EXP-0101). A second memory layout moves the
  five Platinum scenes by at most 0.03 ms.
- **ROM reads are not in it.** In EXP-0099 the calculator spent 1.93 ms a frame reading the ROM file in the `platinum` scene.
  With that, the scene is nearer 28.9 ms and 35 frames a second. Each scene touches only 0.5 to 1.5 MB of the
  game file (EXP-0100), so most of it is probably first loading. A longer run has to confirm that.
- **No new calculator run was made.** The last matched one (27.9 ms, no screen, reads included) is from before EXP-0102.
- NSMB and Mario Kart count here with their totals. Their split needs a report of their own.

## What the last plan's steps gave

| Step | Expected | Result |
|---|---|---|
| 1. Bench what ships | - | Done: shipped settings, profile-guided build, measured timings |
| 2. Calculator's CPU gap | about 7 ms unexplained | No gap: the model's memory costs were too high (EXP-0099 to 0101) |
| 3. SDK routines run natively | a 2 ms bar; 0.4 ms from the copy loops | 0.34 to 0.40 ms, shipped (EXP-0102) |
| 4. Guest memory through the MMU | 2.9 ms heavy, 1.8 light | 0.59 ms at most, stopped (EXP-0103) |
| 5. Fewer view cache misses | a 2 ms bar | 0.84 ms on the short walk, but `platinum` 0.64 slower; stopped (EXP-0104, branch `view-misses`) |

Steps 4 and 5 came in far under what was hoped for. The roadmap should size each idea on today's code first.

## Already tried

Dropped or stopped, so not to be proposed again without a new reason. The full list is in
[the experiment index](experiments/INDEX.md).

- **3D drawing:** line by line (EXP-0061), resolving hidden pixels first (0064), eight-line bands (0083), paired edge walk (0091),
  tile depth groups (0094), indexed texture rows (0095), reusing 8-row strips (0096).
- **Geometry:** cached display-list runs (0067), off-screen boxes (0071), lazy lighting and earlier culling (0074), reusing an
  unchanged build (0078).
- **CPU:** direct memory under guards (0062), denser translated code (0073), one-word entry keys (0092), merged interrupt
  return (0084, 0097).

## How it was measured

`make arm-pgo`, every module with its profile, and the settings of `tools/speed/shipped.txt`. The scenes are those of
`tools/speed/games.txt` and `heldout.txt`, plus the short walk:

```
plat-walk games/platinum.nds 19460 19060 args=tools/speed/games/plat-walk.keys state=19049
```

The Platinum 3D scenes ran with `TIMINGS="$(cat tools/calib/measured_timings.txt),fsplit=4750000"`: frames over 4.75 million
instructions are heavy. The closest frames are in the long walk, at 4.07 and 4.81 million. `tools/speed/where.py` then
prints the tables above. The checked
pictures of all 17 runs equal the PC build's.
