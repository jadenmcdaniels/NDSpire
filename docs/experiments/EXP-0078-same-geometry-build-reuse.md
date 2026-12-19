---
id: EXP-0078
title: Reuse the previous geometry build when the swap's input is unchanged
status: dropped
area: geom
date: 2026-12-13
branch: perf/geom-same
bar: about -4 ms a standing Platinum frame
result: standing +0.569 ms (slower), walking +0.011 ms, Platinum control -0.316 ms; 2 reuses of 589 swaps on the long walk; not kept (code on perf/geom-same-impl a4a67a5)
source: DEVNOTES "December 13. The same geometry build again: not kept"; FINDINGS "The same geometry build again"
---

## The idea

When the player stands, the game submits its scene every swap, and the lazy build replays it only for the swap's
list compare to find the lists unchanged. Compare the build's *input* instead and skip the build.

## What was built

- The input of a lazy swap's build: the recorded stretch's state snapshot (every field the commands read), its
  executed commands and words (display-list references by cache index), its GXSTAT bit-15 clears and CLIPMTX reads
  by position, and the display-list cache epoch. Compared with the previous swap's: counts and positions first,
  then words and command bytes four words a step, then the snapshot field by field.
- Only stretches recorded from their swap on are compared. A build is reused only when the last two swaps built the
  same input (`sameRun >= 2`), so both list buffers (written whole into state files, stale entries included)
  already hold what the build would write.
- Headless `geomsame=0|1`. A test suite with two engines (one building every swap) over 22 segments each changing
  one input; removing any one comparison, or reusing after a single equal swap, fails it.

## Measured (one binary, `geomsame=0` vs `1`)

| window | ms a frame | reuses / compared swaps |
|---|---:|---|
| walking, long walk | +0.011 | 2 / 589 |
| walking, short walk | +0.01 | 2 / 191 |
| standing (long walk 20212-20307) | +0.569 | - |
| standing (short walk's pond) | +0.54 | - |
| Platinum control | -0.316 | 15 / 145 |
| NSMB, MKDS | 0 | no recorded stretch |

Pictures, audio frames and the PC referee matched the switch off and master in every run.

## Why it does not pay

In the standing window every swap's stream differs from the previous one in two or three words at word 11,040 of
11,545 (95.6% in): one MTX_SCALE parameter stepping by 0x40 each swap (an animated object). The built lists are
still equal in 35 of 48 swaps, because the scale moves no vertex by a screen unit; that is what the earlier profile saw.
The snapshot differs too (the previous swap ends with that object's matrices). So the comparison reads 95.6% of both
recordings cold (22K word loads) before finding the difference: +27.8K instructions and +0.61 ms of geometry a
standing frame. Walking stops within 100 words in 477 of 479 swaps (the camera matrix comes first). Where the whole
stream does repeat (the Platinum control's last 50 frames), a reuse saves about 6.3 ms of build (2.5M cycles).

## What would reach the target (not done)

Resume the build from a checkpoint taken just before the first difference (a 95.6% prefix here). Needs: (a) the
snapshot difference shown dead over the prefix (a liveness walk); (b) the list buffer entries restored exactly,
including stale ones the state file writes; (c) a comparison that does not read the whole prefix cold on every
miss (compare while recording, or back off after deep misses). Bound: standing geometry is 7.11 ms a frame; the
replay part a reuse removes is about 3.1 ms a frame.

## Pitfall

The standalone display-list cache test engines have no page watch, so a list changed in place at a cached address
replays the cached words; such a test must empty the cache first.
