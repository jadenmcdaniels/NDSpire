---
id: EXP-0069
title: Indirect branches - a front cache for the ARM probe and 512 Thumb sets
status: dropped
area: jit
date: 2026-12-05
branch: perf/dec05-ind
bar: -1.5 ms on a drawing Twinleaf frame
result: indirect column 3.07 -> 2.02 ms but the whole frame moved <0.15 ms (Platinum 16.738 -> 16.711 FPS) and MKDS got 2.06 ms slower; reverted (trial df1f660)
source: DEVNOTES "Indirect branches: a front cache for the ARM probe, 512 Thumb sets: trial, reverted"
---

## The idea

The ARM-state indirect-branch probe first checks a direct-mapped front cache of 256 {raw target, entry word}
pairs on the ARM9 state's first mapped page, indexed by target bits 2-9; on a miss it falls to the old two-way
sets, and a hit there is copied into the front cache. The Thumb sets grew from 128 to 512. Call sites unchanged.
Return prediction (the originally requested design) was sized and not built: a return stack would predict 57% of the
ARM9's indirect branches, but the measured cost was the look-up's D-misses in 16 KB of sets (265K of 456K stub
cycles a frame) and Thumb misses of a 256-pair table (226K), which a front table attacks for every branch kind.

## Variants measured

Twinleaf 19060-19359, fast mode; `stub_ind_*` = summed model cycles of the look-up stubs a frame:

| build | front pairs | Thumb sets | `stub_ind_*` cycles | cycles, 299 frames | FPS |
|---|---:|---:|---:|---:|---:|
| base 44ab54b | 0 | 128 | 807,078 | 7,073.8M | 16.738 |
| front probe, hit by a taken branch | 128 | 128 | 698,573 | 7,165.0M | 16.525 |
| same | 256 | 128 | 669,077 | 7,082.1M | 16.719 |
| same | 128 | 512 | 624,552 | 7,119.4M | 16.631 |
| same | 256 | 512 | 565,360 | 7,027.2M | 16.849 |
| hit falls through, sets out of line, both ARM stubs | 256 | 512 | 540,604 | 7,066.4M | 16.756 |
| sets' probe at the stubs' end, no stub moved (committed trial) | 256 | 512 | 550,310 | 7,085.4M | 16.711 |

Model ms a drawing frame (fast / default timing): whole 107.484 -> 107.343 / 108.543 -> 107.601;
indirect 3.074 -> 2.021 / 3.174 -> 2.058; 3D raster +0.74 / +0.33.

## Other games, and displacement controls

| | ARM look-ups | go on to the sets | `stub_ind_*` cycles base -> trial |
|---|---:|---:|---|
| Platinum | 8,401 | 6.2% | 807,078 -> 550,310 |
| NSMB 1-1 | 5,297 | 26.8% | 514,586 -> 542,283 |
| MKDS | 8,896 | 32.1% | 1,025,628 -> 1,015,277 |

No-op builds displaced like the trial: `pad2` (76 bytes behind the stub block), `pad` (76 bytes inside it),
`pad72` (`pad` + 72 bytes in `jit.c`). Ms an average frame vs base:

| build | Platinum | MKDS | NSMB |
|---|---|---|---|
| `pad2` | +0.53 | -0.02 | - |
| `pad` | +0.78 | +0.40 | +0.10 |
| `pad72` | +0.95 | +1.27 | +0.10 |
| trial | +0.10 | +2.06 | +0.17 |
| trial vs `pad72` | -0.85 | +0.79 | +0.07 |

## Why it was dropped

- 256 direct-mapped pairs are too few for the ARM-heavy games; a look-up that leaves the front cache then probes
  sets nothing keeps warm, wholly in SDRAM since the Thumb sets grew (MKDS: 116 cycles a probe on the key load).
- MKDS misses the D-cache on a look-up whatever the table: ~2,100 host instructions of rasteriser run between two
  look-ups and little of any table stays cached.
- The stub block grew by 76 bytes, taking 64 bytes from hot blocks in the ARM9 zone: that alone costs 0.25 ms on
  Twinleaf and 0.42 on MKDS. Against the base nothing was left on Platinum.
- With the front cache switched off the binary is not the base (every look-up runs the 7-instruction front
  probe): the switch was an identity switch, not a way back.

## What the next attempt has to respect

- The copied stub block must not grow (16 spare bytes). Bytes saved in the stubs may be worth as much; the two
  miss stubs are two copies of 76 instructions differing in one test and an offset.
- A table look-up cannot be made cheap for MKDS by shrinking the table; what stays in the D-cache is a return
  stack of a line or two on the mapped page, or a prediction that needs no data. That needs call-site code and
  invalidation (flush, zone count, kill of the landing block).
- A change in front of hot fields of the CPU state struct changes the hot C code's size and moves everything
  behind it.
- Judge a step against a build displaced the same way (no-op bytes where the step grows code): three of three
  no-op builds were 0.5-0.95 ms a frame slower than the base on Twinleaf.

## Pitfalls

- Raw target 0: empty set ways have key 0; a front cache with the same convention would "hit" target 0 forever.
  Empty front pairs get the key of the next index, which no probe of that pair can carry.
- A fall-through hit costs 35K cycles a frame less than a taken `beq hit`.
- A Thumb table over 73 sets beside a 2 KB front cache puts the ARM sets past a 12-bit load offset.
