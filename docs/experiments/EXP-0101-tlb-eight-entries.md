---
id: EXP-0101
title: The calculator looks up addresses in 8 entries, not 64
status: measured
area: host
date: 2026-12-22
branch: model-gap
result: "Code and data each have 8 entries before the main TLB; a miss costs 10 to 12 cycles. With them the model is 1.1% too fast over 13 scenes, not 5.2%, and cvdos 1.1%, not 12.5%"
---

Asked: what cost was still missing in EXP-0100, whose model was too fast on 12 of 13 scenes by 2.5 to 12.5%?

## How it was found

The error of the 13 scenes was compared with the model's counts. Store misses did not explain it. Instructions and TLB
misses together did best (6.0% left as it was, 2.0% with both), but acww did not fit. So the TLB was measured
(`memprobe 1`, the `tlb_*` kernels, 396 MHz; they only run on the calculator).

## What the calculator does

Loads from N places in turn, each in another megabyte, all in the data cache:

| Places | 4 | 5 | 6 | 7 | 8 | 12 | 16 | 32 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Cycles a load and its pointer | 4.3 | 4.1 | 3.9 | 3.8 | 14.9 | 15.9 | 15.7 | 16.0 |

- **7 places fit, with 8 every one misses.** The kernel's own table is one more: 8 entries. The offset in the megabyte
  does not matter, so any entry takes any page. 4 KB pages: the same, between 6 and 8.
- **Code has 8 of its own**: 7 megabytes of branches (and the loop's) cost what one megabyte's do, 8 cost 10 cycles more
  each. 4 of code with 6 of data cost no more than one of code with 6.
- **A miss costs 10 cycles for a section, 12 for a 4 KB page.** The step at 8 is 9/8 of that: the table misses too, so
  the entries are replaced in turn, not by age.
- After a flush of the TLB: a section 10, a page of a split megabyte 24 (the model had 20).

The plugin: `utlb=8,utlbsec=10,utlbpage=12`, in `tools/calib/measured_timings.txt`. Without `utlb=` it gives what it gave
(`make plugin-check`).

## On games

As EXP-0100, the same calculator runs. No number was fitted to them.

| Scene | EXP-0100 | Now |
|---|---:|---:|
| platinum | -3.7% | -0.7% |
| plat-walk-long | -5.2% | -1.4% |
| plat-bag | -7.3% | -2.0% |
| nsmb | -6.1% | -1.8% |
| nsmb-map | -4.3% | -1.8% |
| nsmb-intro2 | -5.9% | -2.6% |
| mkds | -4.0% | -1.7% |
| mkds-menu-L3 | -0.3% | +4.4% |
| acww (held out) | -2.5% | +1.1% |
| zeldaph (held out) | -2.6% | -1.4% |
| mph (held out) | -5.7% | -4.0% |
| sm64ds (held out) | -7.7% | -2.1% |
| cvdos (held out) | -12.5% | -1.1% |
| **mean** | **-5.2%** | **-1.1%** |
| **mean size** | **5.2%** | **2.0%** |

## Still open

- `mkds-menu-L3` is now the worst, 4.4% too slow (it was the best). `spu` is 7% too slow over all scenes.
- Whether a section's miss is served by a main TLB or is a walk each time was not told apart: both would cost 10.
- An emulator that keeps what a frame uses in fewer megabytes would miss less. Not tried.
