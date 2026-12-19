---
id: EXP-0096
title: Trials after the paired-profile build - shared interpolation, 8-row history, ARM LTO, in-picture sharing
status: dropped
area: r3d
date: 2026-12-14
bar: faster than stock on the long and short walks at both Core offsets
result: none qualified - shared interpolation short 30.77/30.85 vs 30.61/30.67; 8-row history short -1.01 ms worse, standing -2.69 ms worse, +10.1 MB; LTO walk 1.78 ms worse; in-picture sharing failed its trace screens
source: DEVNOTES "Wave 7 experiments after the paired profile build"
---

All timings are raw ARM926 model ms per DS frame at 396 MHz, mixer active, sound HLE 3, every frame drawn, at
Core offsets 000 / 460. Stock: long walk 30.4018 / 30.4603, short walk 30.6142 / 30.6736.

| trial | result at offsets 000 / 460 | why rejected |
|---|---|---|
| shared vertical interpolation and a proved step for small perspective changes | short 30.7678 / 30.8479 | fewer instructions, more misses |
| exact 8-row history with early omission of covered shapes (c0ab62e) | long 29.4893 / 29.3714 | short walk lost 1.0119 ms and standing 2.6949 ms on average; 10,137,136 extra bytes |
| ARM cross-module link-time optimisation with fresh profiles | long 32.1996 / 32.2224; NSMB 32.3365, MKDS 131.6731 at 000 | walk lost 1.78 ms on average |

## The 8-row history (reuse of repeated picture regions)

An earlier census had counted a 58% recurrence of projected bands between pictures, but it counted some unequal
pictures. A live probe found 847 mismatches even after including the adjoining lines needed for edge marking. Keying on
texture contents and the register image as well gave 6,390 exact hits in 12,672 eight-row regions; a two-million-byte
pixel pool kept 5,481 of them. Without a return visit the encoder still runs: at offset 000 it cost 319,469
instructions a frame standing and 84,673 on the sustained route. The long walk gained, the short walk and standing
lost more.

## Sharing work within one picture

Avoids a cold history, but the data does not repeat: 528 drawings held 189,200 polygons but only 1,101 distinct shapes
before clipping (after subtracting the first vertex's X, Y, Z, W); after projection, even ignoring X, 2,024 of 2,035
general rows per drawing were different, and full endpoint matches covered only 8.7% of general edge rows. Reusing
the idle depth rows as staging for job records and geometry also failed its read-trace screen.

## LTO

Cross-module link-time optimisation with fresh profiles inlined and moved code across the carefully placed hot
stretch and cold block; the layout loss outweighed any code gain on every scene measured.

## Lesson

On this cache a recurrence census must compare exact inputs (textures, registers, adjoining lines), not projected
geometry; and any cache of picture regions must pay for its encoder on frames that never come back.
