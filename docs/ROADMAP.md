# Roadmap: Platinum at 60, December 23, 2026

Goal: Pokémon Platinum at 60 with every frame drawn, 396 MHz, USB sound. Platinum comes first; the other games must stay
correct and may wait for speed. Time per kind of work is in [PERF-REPORT.md](PERF-REPORT.md). For the post-PR #41
([EXP-0110](experiments/EXP-0110-palette-trans-and-flip-arm.md)) status, diagnostics, Idea 7b (`dx, dy, dz`) deep dive,
and updated 396 MHz next-steps plan, see [PLATINUM-396MHZ-ROADMAP.md](PLATINUM-396MHZ-ROADMAP.md).

**The ideas below bring the two walks to about 53 and 54 frames a second, and the heaviest scene to about 40.** The house door
is there once loading is over. The heaviest scene, `platinum`, still needs about 8 ms that no known idea covers. Finding it
is a step of its own (step 5).

## What each scene would gain

Model ms a frame. Goals for step 1 come from a simulation on recorded walks; the others are judgements below a measured
ceiling. Gains are simply added, which is optimistic.

| | platinum | Short walk | plat-walk-long | plat-door |
|---|---:|---:|---:|---:|
| Now | 25.3 | 21.0 | 19.4 | 15.4 |
| 1. View cache | -0.4 | -2.5 | -1.6 | 0 |
| 2. On-chip memory ranked for Platinum | -0.5 | -0.5 | -0.5 | -0.3 |
| 3. 3D picture to the screen | -0.4 | -0.3 | -0.2 | -0.2 |
| 4. Palette band loop | -0.5 | -0.3 | -0.2 | -0.2 |
| **After** | **23.5** | **17.4** | **16.9** | **14.7** |
| Frames a second, with 1.63 ms for OS and screen | 40 | 53 | 54 | 60 |
| Still missing to 15.1 | 8.4 | 2.3 | 1.8 | - |

Translating code is a loading cost of about 300 ms in each outdoor run, whatever its length. In long play it fades: that is up
to 0.9 ms of `platinum`'s average and 0.7 of the short walk's. It is not counted as a gain above.

## The limit to know about

`platinum` with a perfect memory, where code and data never wait:

| | ms a frame |
|---|---:|
| Now | 25.3 |
| Code never waits | 21.3 |
| Data never waits | 19.0 |
| Neither waits | 15.2 |

**So better memory use alone cannot reach 15.1.** Work itself has to go: fewer pixels, fewer polygons, fewer emulated
instructions.

## Steps

Each step starts with a stage that builds nothing that ships. A step that misses its bar there stops, and gets an experiment entry.

### 1. View cache: store cheaply, recognise more, then never pause

EXP-0104 stopped because no single fix reached 2 ms. Together they might. Simulated change against today:

| | platinum | Short walk | plat-walk-long |
|---|---:|---:|---:|
| Never pause storing (simulated) | +0.5 | -1.0 | -0.7 |
| Never pause storing (measured, EXP-0104) | +0.6 | -0.8 | -0.6 |
| Also match views by their finished polygons | +0.5 | -2.2 | -1.3 |
| Also store at half the cost | -0.4 | -2.5 | -1.6 |
| Ceiling: storing free | -1.4 | -2.8 | -1.8 |

- **Stage 0:** find out whether storing can cost half. It is about 4.7 ms a view; `encode_span` is 1.8 to 2.5 ms of a heavy
  frame, half of that waiting for data.
- **Bar:** 2 ms on the short walk, and `platinum` no slower.
- **Risk:** half the cost is a goal, not a result. The cost of comparing finished polygons is not in the simulation.

### 2. On-chip memory ranked for Platinum

Waiting for code costs `platinum` 4.0 ms a frame. Two earlier rankings made the walks 0.4 to 0.8 ms faster and were dropped
because NSMB or Mario Kart lost 0.2 to 0.3 (EXP-0085, EXP-0087). Platinum first is the new reason to look again.

- **Stage 0:** rank again on today's profile-guided build; the old gains are from an older build and model.
- **Bar:** 0.4 ms on `platinum` and both walks, at two memory layouts.
- **Decision before shipping:** the loss for other games, or a list per game.

### 3. 3D picture to the screen in fewer passes

A heavy frame spends 2.1 ms in `g2d_f_emit_direct` and 0.5 in `g2d_copy_arm`, 1.1 ms of `platinum`'s average together.

- **Stage 0:** a what-if that writes the screen's layout directly from the packed picture. Streaming whole bands gave nothing
  (EXP-0086), so it has to be a different cut.
- **Bar:** 0.3 ms on `platinum`.

### 4. Palette band loop

`r3df_palette_band_arm` is 7.6 ms of a heavy frame, 3.2 of `platinum`'s average. About 2.4 of the 7.6 is waiting for data.

- **Stage 0:** count pixel visits by fate: drawn, hidden, transparent, drawn over later. No loop is written before that.
- **Bar:** 0.4 ms on `platinum`.
- **Not again as they were:** EXP-0064, 0083, 0094, 0095, 0096.

### 5. Find the missing 8 ms of the heaviest scene

In `platinum`, 120 of 127 views were never seen before, so the view cache cannot help much. What has to shrink:

| Part, ms of the average frame | Now | Known ideas |
|---|---:|---|
| 3D drawing | 8.0 | step 4 only |
| Game CPU | 7.1 | small ones; see below |
| Geometry | 3.6 | none left untried; 4.3 on light frames |

- **CPU, by part:** translated code 2.2, memory access 1.6, interrupts and halts 1.4, branches 0.9, run loop 0.6, I/O 0.4,
  other. Each was tried alone and gave little (EXP-0065, 0073, 0084, 0092, 0097, 0103).
- **Stage 0, counts only:** how many polygons and pixels of a new view equal the last view's; how much of geometry's 4.3 ms on
  light frames goes to polygons that end up hidden or off screen; which of Platinum's own routines take the most CPU time.
- **Outcome:** one or two ideas with a ceiling of 3 ms or more each, or a plain statement that none was found.

### 6. One long calculator run

Speed on the calculator is inferred from the model. File reads took 1.9 ms a frame in EXP-0099. Each scene touches only 0.5 to
1.5 MB of the game file (EXP-0100), so most of that is probably first loading. A few minutes of play on current `main`, with
reads and screen time logged, would settle it. It can be done at any time and needs the calculator.

## Order

Step 1 first: it has the largest gain with evidence. Step 5's counts can run beside it, and matter most for the goal.
Then 2, 3 and 4. After each step the scene table is measured again and this page updated.

## Rules for every step

- Pictures equal the PC build's; sound and save states equal with the change on and off.
- Two memory layouts, every module with its profile, the four Platinum scenes plus plat-bag.
- Held-out games get a total time only.
- Estimates are written down before building, and compared after.
