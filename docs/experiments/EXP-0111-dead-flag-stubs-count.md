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

- Fused self-loop checks have almost nothing to act on (only single-block self-loops are counted in that row; see caveats below).
- The stubs' copy has under 300 bytes left of 8 KB, too few for a variant of every load stub.
- EXP-0073's -0.62 ms bound included two words out of each block head. The head has since gone from four words to two.

### Caveats and ceilings

- **NZ-only liveness:** `fd_add` required all four of `NZCV` dead, whereas `tst`/`orrs` in `WORD9`, `READ9`, and `BLK9` only
  clobber `N` and `Z` (so instructions that write `NZ` or `NZC` without `V`, such as `MOVS`/`LSLS`/`ANDS`/`TST`, were not
  credited). Even at the 100%-dead ceiling (`all` rows above), scalar loads cap at `0.13 ms` drawing / `0.065 ms` mean on
  Platinum, `0.13 ms` on NSMB, and `0.23 ms` on MKDS—still below the bar.
- **Multi-block fused exit checks:** fusing an exact check at any direct exit whose target has dead flags (`mrs r3, cpsr; subs
  r12, r12, #n; bpl body`, with cold `msr cpsr_f, r3; b checked`) saves 8 cycles on the hot path by skipping `bl stub_hit` and
  `bx lr` rather than 1–3 cycles inside `stub_hit`. On the `store-safe` direct-check counts above that still caps at `0.16 ms`
  drawing / `0.08 ms` mean gross on Platinum (`0.05 ms` NSMB, `0.03 ms` MKDS) before the +3-word-per-exit I-cache cost.
- **`LDM` (`BLK9`):** `fd_report` counts `ldm` (where `orrs + bne` saves 4 cycles over `orr + clz + lsr + add pc`), omitted
  from the table above.
- **CP15 c1 A-bit ceiling:** dropping `tst r0, #3` in `WORD9` saves ~1–2 cycles per word load, or `0.02–0.04 ms` mean on
  Platinum (`0.02–0.05 ms` NSMB, `0.06–0.12 ms` MKDS) even if hardware supports it.

## The baseline for later cuts

`main` at `fdccb78`, model ms a frame at `LAYOUT_SEED` 0 / 1:

| platinum | plat-walk-long | plat-door | nsmb | mkds |
|---:|---:|---:|---:|---:|
| 24.862 / 24.898 | 19.194 / 19.220 | 15.273 / 15.297 | 25.644 / 25.669 | 100.483 / 100.457 |

One CX II, cable in (288 MHz), the `platinum` scene, `cache=2M`, three jobs: 10.647, 10.629 and 10.638 million cycles a frame,
ROM reads included. Picture and sound hashes equal the arm build's under qemu with the same arguments. A first job with
`cache=3M` and two runs is not counted (`no_memory_dlcache`, `sram_level2_partial`). Nothing was timed at 396 MHz.

## Where to go

The flag cuts are not worth building, even under looser NZ-only or multi-block fused-check ceilings. Base guards fall under
this experiment's Platinum-only `0.25 ms` bar, but under `ROADMAP.md` Rules 1 & 3 (`>= 0.5 ms` on NSMB/MKDS) they remain
open for MKDS (`0.61–1.16 ms`) and NSMB (`0.31–0.68 ms`) once their December unit costs are re-measured. The CP15 A-bit was
not tested on hardware (QEMU cannot test it), and its ceiling is too small to chase on its own.
