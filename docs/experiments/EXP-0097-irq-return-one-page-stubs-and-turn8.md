---
id: EXP-0097
title: Zero-exit chained IRQ return with one-page hot stubs; a 2D turn of two 4-line strips
status: dropped
area: jit
date: 2026-12-15
branch: ebe093b (IRQ return), 61a0de4 worktree patch (2D turn)
bar: faster in the keep cells (l1 walk, p1 standing, n1 NSMB, m1 MKDS) at both Core offsets, all suites passing
result: IRQ return/one-page stubs l1 -0.031/-0.171, n1 +0.178/-0.042, m1 +0.139/+0.007 and three failing suites; 2D turn n1 +0.463, m1 +1.931 ms; neither kept
source: DEVNOTES "December 15. Push-60 Wave A: view cache and paired PGO by default, 39.17 modeled fps"; FINDINGS Part 108
---

Two items from the round that made the view cache and the profile-guided build the default; the other items of that
round (SPU windows bounded by the sound HLE's next event, and the view cache's admission work) were kept.

## Zero-exit chained IRQ return and one-page hot stubs (ebe093b)

What it changed: the HLE return stub chains straight into a pending interrupt without leaving translated code (the P5
idea of EXP-0084); only the hot ARM9 stubs stay in the one-page copy, cold stubs go to SDRAM; a 4 KB larger ARM9 zone;
110 cold I/O thunks moved out of the hot I/O section.

Cells against base (raw ms, offsets 000 / 460):

| cell | delta |
|---|---|
| l1 (walk) | -0.031 / -0.171 |
| p1 (standing) | +0.019 / -0.109 |
| n1 (NSMB) | +0.178 / -0.042 |
| m1 (MKDS) | +0.139 / +0.007 |

Its 4 KB of extra `.text` moves the qemu model's heap (0x4ef000 -> 0x4f0000) and with it every heap page's TLB set
(l1 at 000: TLB stall 105.6M -> 160.6M cycles a run). Against a base with only that heap shift the change is l1
-0.130 / -0.129: within layout noise. Its tree also failed jit_mem (1 check), jit_determinism (8: the core fails to
open with a 24 KB arena because the cold stub copy at arena + 40,960 does not fit) and the link test (the hot I/O
section held 25 thunks, under its 50 minimum). Zone recounts (`jitheat=`) cost +5.8 to +15.0 ms on l1 because each
drops the view cache; a whole-run oracle bounds a perfect zone repack at ~0.36 ms on l1.

## The 2D turn of two 4-line strips per turn

Turning the picture into the rotated LCD buffer two 4-line strips at a time measured n1 +0.463 and m1 +1.931 ms. Not
kept.

## Pitfalls recorded

- In the qemu model any `.text` growth across a 4 KB boundary moves the heap and every heap page's TLB set; `corepad`
  moves only the Core. Expect +-0.1-0.4 ms a cell from 4 KB of code.
- The headless runner reads `corepad` as decimal: `corepad=460` and `corepad=0x460` are different layouts.
