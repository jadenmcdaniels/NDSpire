---
id: EXP-0086
title: band-pipe - the packed 3D raster's bands streamed straight into the LCD buffer
status: dropped
area: r3d
date: 2026-12-13
branch: perf/band-pipe
bar: walk key on -1.0 ms (or -2.5% instructions+misses), no cell losing >0.1 ms
result: -0.01 ms on the walk key on in one binary (38.53 -> 38.52), +0.75% instructions; per-band job records not built; not kept (code on perf/band-pipe dd82dee, off by default)
source: DEVNOTES "December 13. band-pipe: the packed 3D raster's bands streamed into the LCD buffer; not kept"
---

## The idea

(1) When the 3D screen is the only one shown, write each finished 4-line band of the packed raster straight into
the frontend's rotated LCD buffer, instead of rendering the whole 3D layer and turning it afterwards; (2) per-band
job records. The existing path is the referee.

## Design of (1)

Only on the packed path and only when the core names a target (RGB565 output, the 3D engine's screen the only one
shown). A band's colour rows go to a 4 KB reused buffer; after the band's finish pass an output routine (C reference
and ARM) turns the 4 rows into the LCD buffer (one 2-word STM per DS column) and copies the 4 KB to the 3D layer
(still needed for compose and hashes). Edge marking of the previous band's last row patches a halfword in the LCD
too. The 2D batch then skips turning pure 3D strips already streamed. Same pictures by construction. Switch
`bandpipe=1`.

## Band size against the D-cache

A band of B lines needs B KB of colour, B x 1,056 B of depth and B x 256 B of IDs resident from band start to output:
9,344 B at B = 4 on an 8 KB cache, before jobs, spans, textures and LUTs. The band loop's own traffic between write
and read is 12.7 KB a band at B = 4 (7.6 KB at B = 2): 93% of the band buffer's lines (87% at B = 2) are refilled
before output.

## Measured (calibration model, raw ms, walk key on)

| build | pipe off | pipe on | step |
|---|---:|---:|---:|
| final branch binary | 38.53 | 38.52 | -0.01 |
| + one read of each band-buffer line first | | 38.47 | -0.06 |
| census build, 8 KB D-cache | 38.60 | 38.56 | -0.04 |
| what-if: 16 KB D-cache | 35.32 | 34.33 | **-0.99** |
| 2-line bands | 39.05 | 39.23 | +0.18 |
| what-if: band buffer filled from on-chip SRAM | | 37.38 | -1.18 vs census on |
| what-if: whole job ring in SRAM, pipe off | 37.37 | | -1.23 vs census off |

Cycles a picture (walk key on, 8 KB): 3D raster + turn = 12,290,032 off vs 12,313,927 on. The band output costs
1.62M cycles (1.05M read stalls, 189,779 waiting for LCD stores in the write buffer), about what the 1.84M turn it
replaces cost; the band loop pays +178,693 cycles because its colour stores now miss into the band buffer, which
displaces depth and job lines. With 2-line bands job dispatch rose 326K -> 522K cycles and binning 238K -> 409K a
picture. Instructions +0.75% a frame.

Ten cells against master (raw ms, B = pipe on, O = off): B - O between -0.06 and +0.019 everywhere; B - M was
-0.38..-0.48 on Platinum, +0.16..+0.18 on NSMB, +1.40 on MKDS, but O - M moved the same way: layout of the branch
binary, not the pipe. NSMB and MKDS never stream.

## Why it was dropped, and (2)

The pipe pays about 1 ms only when its buffer survives the band (16 KB D-cache, or the buffer's page in SRAM); the
cache shape is the chip's and the SRAM page budget was full. (2) was not built: the band's job records would be
written before the band and read during it, in the same cache as the loop's 12.7 KB of fills, where the band buffer
kept only 7% of its lines; its ceiling (whole ring in SRAM) is -1.23 ms. Not measured: locking a D-cache way for the
band buffer (the model plugin has no lockdown model).

## Pitfall

The MKDS key-on PC referee from boot gave a different frame 2160 than the ARM run from a state, with master's
binaries too; the pictures had to be compared against an earlier census run instead.
