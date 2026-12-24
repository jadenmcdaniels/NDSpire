---
id: EXP-0108
title: "Not drawing hidden pixels: a finer front-to-back order in the packed bands"
status: dropped
area: r3d
date: 2026-12-23
branch: hidden-order
bar: faster than main on the four outdoor Platinum scenes
result: "slower on all four, +0.12 to +0.24 ms, with 31-52% fewer overwritten pixels; a hidden pixel costs about 8 cycles, so hiding all of them for nothing would save about 0.7 ms on platinum; disabling main's own band order saved 0.01-0.12 ms (shipped in EXP-0110)"
---

## What happens to each pixel visit

A counting build of the packed palette renderer, means for each drawn view:

| | platinum | Short walk | plat-walk-long | plat-door |
|---|---:|---:|---:|---:|
| Visits | 115,327 | 139,387 | 115,218 | 148,316 |
| Fail the depth test | 35,725 | 55,955 | 34,179 | 60,611 |
| Drawn over something already drawn | 14,752 | 11,447 | 17,673 | 16,218 |

## The change

`main` moved an opaque job before the ones queued ahead of it when its whole depth range was nearer. The trial (`ca61642`,
local branch `hidden-order`) compared the ranges inside each four-line band, exact for tiles from their depth curve. That
separates sloping ground from what stands on it.

| Change against `main` | platinum | Short walk | plat-walk-long | plat-door |
|---|---:|---:|---:|---:|
| Pixels drawn over | -40% | -31% | -46% | -52% |
| Finer order, ms a frame | +0.24 | +0.14 | +0.12 | +0.14 |
| `main`'s order off (`r3dcuts=-9`, same binary), ms a frame | -0.12 | -0.01 | -0.04 | -0.04 |

## Why it does not pay

On `platinum` the pixel loop won 0.019 ms and the ordering cost 0.206. A pair of pixels that fails the depth test costs about
16 cycles in `r3df_palette_band_arm`, a shown pair about 30, from the model's cost of each instruction. Turning a shown pixel
into a hidden one therefore saves little.

Never touching a hidden pixel at all, on `platinum`, a frame: failed tests about 0.3 ms, overwritten pixels about 0.25, set-up
of rows that show nothing about 0.1. That is **about 0.7 ms with a free oracle**. EXP-0064 and EXP-0094 found the same from
other sides.

## Follow-up

The negative result on finer depth sorting is genuine (it ran slower). The useful positive finding—disabling `main`'s existing
band insertion sort (`R3DF_CUT_ORDER`)—was verified across all 26 scenes and shipped in PR #41
([EXP-0110](EXP-0110-palette-trans-and-flip-arm.md), contributing `-0.08 ms` on `platinum` with zero regressions).

## How far to trust it

- Model, one layout for the finer order. The ordering's own cost is ten times what it won, so a second layout was not run.
- The checked pictures (two a scene) equal the PC build's in every run.
