---
id: EXP-0081
title: Steadier hot-zone contents - longer heat count, decayed sum, I-cache lines per byte
status: dropped
area: jit
date: 2026-12-13
branch: perf/zone14
bar: win on the walk by >0.15 ms at all three count positions, lose <=0.15 ms on NSMB and MKDS, sound key on and off
result: longer counts +0.28..+6.06 ms (worse); decayed sum +0.012..+0.213 ms; lines-per-byte faster in 18 of 18 cells but only -0.06 ms in one; none kept
source: DEVNOTES "December 13. zone14 2: steadier zone contents -- longer count, decayed sum, I-cache lines per byte: not kept"; FINDINGS Part 57
---

## The idea

Change only how the JIT's heat count picks the blocks copied into the fast on-chip zone (pages and zone unchanged):
(i) a longer sample (4 or 8 frames instead of 2) or a decayed sum across counts, so the zone's contents are
steadier; (ii) rank by entries x I-cache lines / byte instead of entries / byte.

## How it was measured

One calibration ELF with three knobs, defaults equal to the base code: `jitheatlen=N` (count length, default 2),
`jitheatdecay=S` (heat >>= S at a new count instead of clearing), `jitheatlines=1` (score
`((heat x lines) << 6) / len`, lines = 32-byte lines the block's copy spans). Count positions `jitheat=64`, `70`,
`76` frames after the checkpoint, so each count lands inside the measured window. Raw ms against the default in
the same ELF, walk / NSMB / MKDS, sound key on and off.

## Results

- 4-frame count: +0.28..+1.66 ms everywhere; 8 frames: +0.84..+6.06 ms, worst frame up to 390.9 ms (from 281.4).
  The frames after the count are unchanged (38.842 -> 38.848 ms); the count's own C-driver frames cost +303 ms in
  total. The sample does not get better, only longer.
- Decayed sum (S = 1, measured with a count every 60 frames since the default schedule never holds a second count
  in a window): +0.012..+0.213 ms, key on and off.
- Lines per byte: faster in all 18 cells, by more than 0.15 ms in 15:

| | walk | NSMB | MKDS |
|---|---|---|---|
| key off (count 64 / 70 / 76) | -0.42 / -0.44 / -0.41 | -0.41 / -0.18 / -0.22 | -0.29 / -0.24 / -0.26 |
| key on | -0.58 / -0.31 / -0.06 | -0.27 / -0.05 / -0.26 | -0.55 / -0.23 / -0.13 |

  It fails the rule at the key-on walk with the count at 76 (-0.06 ms). It promotes fewer blocks (walk key on
  491 / 484 / 481 vs 606 / 575 / 561), and its worst NSMB key-on frame is +3.4..+3.8 ms (the count's end).
- Pictures and audio identical in every cell (placement only).

## Verdict

None kept. If the rule is revisited, lines per byte is the candidate: a three-line change (the score function,
the ranking line, a knob), with a test of exact scores for a block on one line and across two, and the largest
block at the most entries.
