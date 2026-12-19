---
id: EXP-0095
title: Indexed texture rows - per-row descriptors for uniform and repeated rows
status: dropped
area: r3d
date: 2026-12-14
branch: perf/w6-row
bar: 0.15 ms saved on the short walk (mean of two Core offsets)
result: 0.12105 ms saved (0.128 / 0.114 at the two offsets); rejected (16cde9f)
source: DEVNOTES "Part 104. Wave 6 indexed texture rows"; FINDINGS Part 104
---

## The idea

At texture decode, build one descriptor byte per texture row, using unused palette slots for marked colours: a
uniform row names its colour; other rows name the first identical decoded row and classify opacity. For unmodulated
2/4-bit indexed opaque jobs the band loop can then skip alpha and mark work and step the high nibble directly on fixed
16-wide textures. A positive power-of-two delta 256..4096 and an integer starting texel keep the fractional quotient
exact to the final shift. Tests cover palette and source replacement, ARM depth ties and widths 1..256.

## Measured

Same ARM ELF per pair, short walk with `scanstream=7` vs `15`; both modes pay the descriptor build at decode.

| corepad | raw model ms off -> on | host instructions a frame off -> on |
|---|---|---|
| 000 | 32.8299 -> 32.7014 | 3,752,203 -> 3,721,011 |
| 460 | 32.9163 -> 32.8027 | 3,751,317 -> 3,720,569 |

3draster 1,761,074 -> 1,728,270 instructions a frame. Pictures identical.

## Why it was rejected

0.121 ms against a 0.15 ms gate. Like EXP-0094, a real but small raster gain: the remaining per-pixel work in these
rows is no longer the dominant cost of the walk. Stopped before sustained and control cells.
