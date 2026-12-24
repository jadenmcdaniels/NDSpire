---
id: EXP-0109
title: "On-chip memory ranked for Platinum alone (existing 35 pages)"
status: dropped
area: sram
date: 2026-12-23
branch: sram-platinum-order
bar: 0.4 ms on platinum and both walks, at two memory layouts; the loss of other games decided before shipping
predicted: "0.5 ms on platinum and both walks (roadmap); at most 0.32 / 0.29 / 0.26 from the choice of functions, after the first count"
result: "Hot code ranked for Platinum: -0.17 platinum, -0.20 short walk, -0.19 plat-walk-long, -0.19 plat-door; but Mario Kart +3.49 and NSMB +0.96 (its map +1.69). Reshuffling the existing 35 pages is not kept; adding Level-3 SRAM pages remains open"
---

Step 2 of the December 23 roadmap, on `main` at `79ac5e1`, model, shipped settings.

## The most there is to win within the existing 35 pages

All 35 on-chip pages priced again (`tools/speed/sram_price.py`), against a choice made with hindsight. ms a frame:

| | platinum | Short walk | plat-walk-long | plat-door |
|---|---:|---:|---:|---:|
| Best 35 whole pages | 0.22 | 0.15 | 0.15 | 0.06 |
| Best functions inside the hot stretch | 0.32 | 0.29 | 0.26 | 0.25 |

Both are chosen on the mean of the four scenes. The pages with the most misses are already on the chip. The best one outside is
the 2D renderer's state (0.11 on `platinum`).

## The trial

`17c140c` (local branch `sram-platinum-order`): `sram_hot.py` over the four Platinum scenes; 71 functions in, 25 out, the
others in their old order.

| Scene | `main` | Change, ms |
|---|---:|---:|
| platinum | 25.31 | -0.17 |
| Short walk | 20.99 | -0.20 |
| plat-walk-long | 19.38 | -0.19 |
| plat-door | 15.43 | -0.19 |
| plat-bag | 8.32 | -0.03 |
| mkds | 100.44 | +3.49 |
| mkds-menu-L3 | 11.40 | +0.21 |
| nsmb | 25.64 | +0.96 |
| nsmb-map | 95.06 | +1.69 |

About two thirds of the ceiling arrived. The page swaps were not built: with all of their ceiling the walks would only reach
0.35, at the cost of large regressions on Mario Kart and NSMB.

## Scope & what stays open

This experiment only closes **re-ranking the existing 35 Level-1/2 SRAM pages** (where Platinum gains ~0.2 ms only by evicting
hot MKDS/NSMB code). It does **not** close **Level-3 SRAM** ([EXP-0055](EXP-0055-sram-not-built-stack-zone-level3.md)): adding
up to 13 unused boot-loader pages (52 KB) strictly for hot **data** (`scan_mem`/`jobs[]`, core stack from
[EXP-0088](EXP-0088-core-stack-in-sram.md), and `g2d` state) adds `~0.8–1.2 ms` across Platinum, NSMB, and MKDS without
displacing any existing on-chip code. See [ROADMAP.md](../ROADMAP.md).

## How far to trust it

- One layout. The checked pictures (two a scene) equal the PC build's in all nine scenes.
