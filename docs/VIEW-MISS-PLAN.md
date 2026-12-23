# Draw less 3D on each 3D frame: preliminary plan

**Stopped at stage 2 on December 23: no single cause reaches 2 ms.** The largest, the pause in storing, gives 0.84 ms on the
short walk and costs `platinum` 0.64 ms. Report: [EXP-0104](experiments/EXP-0104-view-cache-miss-causes.md). The plan below
is as it was before measuring.

Step 5 of the plan "Platinum at 60 with no frameskip".

## Goal

Save at least 2 ms a frame of 3D drawing on Platinum's short walk. Pictures, sound and save states stay identical.

3D drawing (`3draster`) in the speed model, shipped settings and measured timings, on the build of PR #37, averaged over all
frames of the scene:

| Scene | Whole frame, ms | 3D drawing, ms |
|---|---:|---:|
| platinum | 25.3 | 8.0 |
| plat-walk-long | 19.4 | 3.6 |
| plat-door | 15.4 | 3.4 |

The short walk is not in this table: it has no line in `tools/speed/games.txt`. The main plan's older figure for it is
10.5 ms, with a target of 4.0.

## How the view cache works

The view cache (`src/video/r3d/v35_*`, `src/noods/core/gpu/v35_*`) keeps finished pictures of the 3D background. When the game
submits the same background again, the picture is unpacked and only the moving figures are drawn on top. Otherwise the whole
scene is drawn, and the result may be stored.

A picture is reused only on an exact match. A 3D frame can miss because:

| Kind | Cause | In the trace today |
|---|---|---|
| Not usable | the scene does not have the shape the cache handles | `suffix`, `key` |
| New | this background was never submitted before | not told apart |
| Seen, not stored | storing was paused (`sample35`), on hold after a failure, or out of room | `cooldown`, `retry`, `full`; the pause is not |
| Seen and stored, refused | registers, textures, space or figures failed a check | `regs`, `texChanged`, `space`, `active`, `paint`, ... |
| Lost | the memory was taken back and the views with it | `noLease`, `revoked` |

Two limits stand out from reading the code, not from a measurement: at most 256 views, and a pause in storing at 32 and at
128 views, unless an earlier view has already come back.

## Stages

| Stage | Work | Stop if |
|---|---|---|
| 1. Record (PC) | Add the short walk (`tools/speed/games/plat-walk.keys`) as a bench scene. Build with `V35_TRACE`, log the causes it lacks, and join each 3D frame's cause to its model ms | - |
| 2. What-if (PC) | For each cause: how many frames, and what they would save if they had hit, less the cost of a hit. Tell "seen before" from "never seen" with an unlimited record of the exact inputs | the largest fixable cause gives under 2 ms a frame on the short walk |
| 3. Build | One fix, for the largest cause, behind a switch | a picture differs, or the model gain is under the bar |
| 4. Proof | Checks below, then on / off runs on the calculator | the calculator does not confirm the gain |

Candidates for stage 3, to be chosen by stage 2: when storing pauses; more views, or replacing old ones; a check that refuses
a view whose picture would be the same.

**If most misses are views never seen before, no exact cache can help, and step 5 stops with a report.**

## Not to be repeated

- Reusing 8-row strips of earlier pictures: the short walk 1.0 ms slower, standing 2.7 ms slower
  ([EXP-0096](experiments/EXP-0096-raster-reuse-lto-trials.md)). Its lesson holds for stage 2: compare exact inputs
  (textures, registers), not projected shapes.
- Skipping the geometry build when the input is the same: 2 reuses in 589 swaps on the long walk
  ([EXP-0078](experiments/EXP-0078-same-geometry-build-reuse.md)).
- Skipping hidden pixels: at most 28.7% of visits, stopped at the count
  ([EXP-0064](experiments/EXP-0064-r3d7-span-resolve.md)).

## Checks

- `tests/check_viewcache.sh`, which compares every pixel with a full drawing, and the unit suites.
- Equal picture, sound and save-state hashes with the switch on and off.
- Model ms at two memory layouts. The four Platinum bench scenes, NSMB and Mario Kart no slower beyond their noise bands.

## Risks

| Risk | Answer |
|---|---|
| Storing costs time: storing more can slow a walk that never returns | Judge on the long walk too, not only the short one |
| Memory is short on the calculator | Write down the bytes a view takes before raising a limit |
| A relaxed check shows a wrong picture | The compare-every-pixel build over every scene, and an independent review |
| The trace build is not the shipped one | It only labels frames; times come from the shipped build |

## Open questions

1. Is 2 ms on the short walk the right bar? It is the main plan's.
2. If nothing reaches it, is a cheap fix worth 0.5 to 2 ms still wanted? Suggested: yes, if it only changes when views
   are stored.
