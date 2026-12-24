---
id: EXP-0111
title: "How often translated code could skip saving the flags (roadmap W1.1, first count)"
status: measured
area: jit
date: 2026-12-23
branch: jit-dead-flags
bar: at least 0.25 ms a frame on platinum from what can be kept exact, or nothing is built
predicted: "0.6 to 1.3 ms a frame in every game (ROADMAP W1.1)"
result: "Estimated from counts, not built: platinum about 0.06 ms for loads and block checks together, 0.09 to 0.20 for base guards; NSMB and MKDS about 0.08 for loads and checks. Under the bar"
---

The first step of W1.1: count before building. No shipped code changed.

## How it was counted

- `make pc MEMSIM=1`: the sizing build of EXP-0062, with new `deadflags:` lines (`src/core/jit/jit_emit.c`, compiled only there).
- Shipped settings, the bench's own frames. Half of the frames of both Platinum scenes draw; the figures are for those.
- A record's flags are dead when every later path in its block writes N, Z, C and V before something can see them. *Naive* is
  the roadmap's rule. *Store-safe* also lets a store see them: its slow path can end the slice, and an interrupt then saves the
  guest's CPSR.

## Counts, ARM9, a drawing frame

| | platinum: all / naive / store-safe | NSMB: all / store-safe | MKDS: all / store-safe |
|---|---:|---:|---:|
| Word loads | 14,009 / 7,666 / 6,999 | 9,276 / 3,147 | 24,598 / 7,189 |
| Byte and halfword loads | 4,619 / 1,908 / 1,737 | 10,866 / 7,301 | 7,903 / 3,689 |
| Direct block checks | 14,353 / 8,985 / 7,803 | 5,829 / 2,243 | 6,951 / 1,238 |
| of them a block to itself | 9 / 3 / 2 | 30 / 22 | 40 / 36 |

`plat-walk-long` is within 4% of `platinum` on these rows.

- **Loads would be exact.** No slow load left its block in any run. The code allows it (`jit_leave_slow`), so a build would have
  to check it.
- **Stores and checks would not be.** Stores end about 4 slices a drawing frame on Platinum, and a used-up budget ends one at a check.

## What it is worth

At the model's costs (`mrs` 2 cycles, `msr cpsr_f` 1, a write to pc 3) a word load saves 3 cycles, a smaller one 2, a check at
most 3 (1 when the flags are kept in a register for the exit).

| ms a frame | platinum, drawing | platinum, mean | NSMB | MKDS |
|---|---:|---:|---:|---:|
| Loads | 0.06 | 0.03 | 0.06 | 0.07 |
| Checks, at most | 0.06 | 0.03 | 0.02 | 0.01 |
| Base guards (EXP-0062's estimate, its unit costs of early December) | 0.17 to 0.40 | 0.09 to 0.20 | 0.31 to 0.68 | 0.61 to 1.16 |

- Fused loop checks have almost nothing to act on.
- The stubs' copy has under 300 bytes left of 8 KB, too few for a variant of every load stub.
- EXP-0073's -0.62 ms bound included two words out of each block head. The head has since gone from four words to two.

## The baseline for later cuts

`main` at `fdccb78`, model ms a frame at `LAYOUT_SEED` 0 / 1:

| platinum | plat-walk-long | plat-door | nsmb | mkds |
|---:|---:|---:|---:|---:|
| 24.862 / 24.898 | 19.194 / 19.220 | 15.273 / 15.297 | 25.644 / 25.669 | 100.483 / 100.457 |

One CX II, cable in (288 MHz), the `platinum` scene, `cache=2M`, three jobs: 10.647, 10.629 and 10.638 million cycles a frame,
ROM reads included. Picture and sound hashes equal the arm build's under qemu with the same arguments. A first job with
`cache=3M` and two runs is not counted (`no_memory_dlcache`, `sram_level2_partial`). Nothing was timed at 396 MHz.

## Where to go

The flag cuts are not worth building. Base guards are left as an idea for MKDS and NSMB; their unit costs must be measured
again first. The CP15 A-bit was not looked at: qemu cannot test it.
