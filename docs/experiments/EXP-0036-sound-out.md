---
id: EXP-0036
title: Sound out: sample count, cost of the audio ring, output level
status: measured
area: spu
date: 2026-11-28
result: exact sample count (547.06 a frame); the ring costs +0.037% of an NSMB frame (33.7 insns a sample); runSample itself 1.42M insns/frame
source: FINDINGS Part 8
---

## What was asked

How many samples a DS frame produces, what handing them to the frontend costs, and whether the output level and
sound are right.

## Measurements

- **Sample count**: the SPU event fires every 1024 cycles of the 33,513,982 Hz clock (32,728.5 Hz). A frame is
  263 x 355 x 6 = 560,190 cycles = 547.06 samples (547 or 548). The core hands over a picture at line 192, so frame N
  (0-based) has floor((N x 560190 + 408,960) / 1024) samples mixed (600 frames: 328,088, exact on all test ROMs).
- **Cost**, NSMB, 299 frames from state 3390 (`ENGINE=core tools/speed/calc_speed.sh`):

| build | host ARM insns/frame | change |
|---|---|---|
| baseline | 48,608,281 | |
| audio off after the change | 48,610,573 | +0.005% (a load and branch per sample) |
| audio on | 48,626,732 | +0.037% (33.7 insns a sample incl. the 4-byte drain copy) |

  `Spu::runSample` itself costs 1,423,619 insns/frame (~2,600 a sample) with no audio (see EXP-0037).
- **Output level**: MKDS and Platinum reach full scale (599 and 3,012 clipped samples in 20 s / 50 s, NooDS's own
  16-bit clip at the mixer output); NSMB in-game 19 per 10 s.
- **By ear**: an NSMB in-game WAV (frames 3400-4000) played on the PC: no obvious problems (pitch and channel order
  judged by ear). The calculator's USB path was not yet proven at that point.
