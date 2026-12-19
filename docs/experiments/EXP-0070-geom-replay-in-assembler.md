---
id: EXP-0070
title: The geometry replay's commands in assembler (W shifts at polygon add kept)
status: partial
area: geom
date: 2026-12-05
branch: perf/dec05-gasm
bar: 0.8 ms a Twinleaf DS frame and 2 ms a MKDS frame
result: assembler -0.18 ms Twinleaf / -2.75 ms MKDS, reverted by the stop rule (code in cb2be59); the recorded W shifts (-0.24 / -1.24 ms) kept
source: DEVNOTES "The replay's commands in assembler: built, measured, reverted by the stop rule; finishList's W shifts made when the polygons are added, kept"
---

## Stage 0: where geometry time goes

Present model, 396 MHz, SRAM 2, 299 frames; Twinleaf 19060..19359 fast, MKDS 2160..2459 default timing.
Per DS frame, instructions / ms / data misses:

| function | Twinleaf fast | MKDS default |
|---|---|---|
| geometry, all | 1,172,462 / 8.43 / 7,364 | 4,438,615 / 24.42 / 19,619 |
| `lazyRun` (delivery) | 226,188 / 1.97 / 2,079 | - |
| `replay` | 155,607 / 0.76 / 673 | 886,823 / 4.30 / 3,810 |
| skim stream | 79,459 / 0.68 / 931 | - |
| `addVertex` | 135,120 / 0.67 / 94 | 631,208 / 3.06 / 286 |
| `addPolygon` | 71,866 / 0.48 / 636 | 459,772 / 2.88 / 3,328 |
| `normalCmd` | - | 458,579 / 1.90 / 120 |
| `processVertices` | 76,120 / 0.34 / 170 | 354,247 / 1.40 / 529 |
| `finishList` | 8,783 / 0.25 / 674 | 50,982 / 1.28 / 3,383 |

## What was built (64426df, c3ee3c2, cb2be59; not in the tip)

A top-level ARM assembler routine called by `replay` for each run between skims: a jump-table command loop
(matrix commands 0x20-0x28, COLOR, TEXCOORD, NORMAL with up to four diffuse lights), the six vertex commands with
the 4x4 transform (twelve SMULL/SMLAL, 64-bit accumulate, >> 12) and their bookkeeping, `addPolygon` up to the
cull decision and the wholly-inside case. Everything else fell back to C++. Struct offsets came from `offsetof` as
`.equ` symbols with static_asserts. A vertex shadow on the stack let the polygon stage skip reading back just-stored
vertices. The geom suite ran it against NooDS's original with every list and state compared.

## Measured (one binary, `geomasm` bit 0 = assembler, bit 1 = recorded W shifts)

| switch | Twinleaf fast | MKDS default |
|---|---|---|
| 0 | 8.37 ms, 19.944 FPS | 24.94 ms, 7.132 FPS |
| 1 (assembler) | 8.19 (-0.18), 20.019 | 22.19 (-2.75), 7.269 |
| 2 (W shifts) | 8.13 (-0.24), 20.044 | 23.70 (-1.24), 7.193 |
| 3 (both) | 7.94 (-0.43), 20.113 | 20.95 (-3.99), 7.332 |

## Why the assembler was reverted

MKDS passes its bar (2.75 ms), Twinleaf does not (0.18). Twinleaf's build at the swap is small (2,442 vertices an
idle frame, none in drawing frames, against 7,335 a MKDS drawing frame with lighting); its geometry time is mostly
delivery (3.0 ms, the display list read cold) and skim. The assembler cut instructions by 33% (372K -> 281K) but
cycles by only 16% (733K -> 617K): what remains is memory and multiplies. The recording is read with 988 misses an
idle frame because the ARM926 does not allocate on stores, so data written in one phase is cold in the next. The
vertex shadow moved misses instead of removing them (Twinleaf -42K cycles in the routine, +24K in
`processVertices`; MKDS -171K / +142K). The MKDS-only gain is preserved in cb2be59 if a later effort wants it.

Not built: specular lighting in assembler (~0.1 ms average on Twinleaf), the viewport transform at the vertex
(would save `processVertices`' read misses, not its division), the clipper and a threaded skip dispatch.

## What was kept: W shifts recorded when polygons are added

`finishList` computed each polygon's W shift at the swap, when neither the polygon records nor their vertices are
cached (MKDS 3,383 data misses, 1.12 ms). Now the shift is recorded while the vertices are in the cache (switch
`geomws=0|1`, default 1). Per DS frame vs base: MKDS -0.94 ms, Twinleaf -0.21 / -0.19, NSMB -0.16, house route
-0.14; instructions +0.1%, MKDS data misses 19,619 -> 16,378.

## Pitfalls

- ARM immediates: `#0x442` does not encode; split into `#(X & ~0xFF)` and `#(X & 0xFF)`. LDRH/STRH take 8-bit
  offsets only.
- The check build reorders members, so offsets differ between builds: take `.equ` symbols from `offsetof` in the
  same translation unit, never literal numbers.
- A shadow of just-stored data only helps if nothing reads the stored copy later.
- The SRAM hot stretch has no room: inlining the recording into two functions pushed the hot end past 64 KB.
- A test scene at one depth gives every polygon the same W shift, so taking it from the wrong polygon passes;
  use a depth per polygon group.
