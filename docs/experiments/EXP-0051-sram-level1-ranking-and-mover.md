---
id: EXP-0051
title: "On-chip SRAM level 1: cache misses by 4 KB page, and 9 pages remapped onto SRAM"
status: kept
area: sram
date: 2026-11-29
branch: m7/sram1
bar: NSMB 49 -> 40 model ms a frame (calcjitskip)
result: "level 1 (ARM9 arena 2 pages + hot stretch 7) model -17% / -18% / -27% (MKDS / NSMB / Platinum); the linear miss estimate held to 0.1 ms"
source: "FINDINGS Part 28; DEVNOTES \"M7 on-chip SRAM, level 1\"; DEVNOTES \"M7\"; DEVNOTES \"M7 on-chip SRAM\""
---

## Question
Where do the cache misses go, page by 4 KB page, and how much does moving the best pages onto the on-chip SRAM give
back? The unit is gpSP r19's mover (copied line for line into `src/core/sram/sram.c`, provenance in
`src/core/sram/PROVENANCE.md`): a second-level table per megabyte remaps 4 KB pages of the program onto SRAM pages,
so every byte keeps its address and no code changes. Level 1 = the 9 pages of 0xA4008000-0xA403FFFF that nothing had
written since power-on in two SRAM dumps of a CX II, plus one table page (0xA402B000: three 1 KB coarse tables and the
record at +0xC00).

Not built: a separate SRAM arena with veneers, NooDS's arrays turned into pointers, a fixed qemu mapping at
0xA4008000. The remap does the same with no code change.

## How
qemu-arm -cpu arm926 + the ARM926 plugin (fill=118, write=6, word=6, writeback=60), remapped lines fill in 29 cycles
(fill / 4, from the 1.8 vs 7.4 cycles/px reads, EXP-0050). Plugin `pages=1 dlines=1` (misses per 4 KB page and per
32-byte data line) with the runner's `memlog=1`, then `tools/speed/sram_pages.py`. "ms back" = misses a frame x
(118 - 29) cycles / 396 MHz. Runs: calcjitskip and calcjit on MKDS, NSMB, Platinum, master 3d3dca9 plus logging.

The linear estimate was checked by marking the best 9 pages as they lie (plugin `fastfile=`, no regrouping):
MKDS 118.0 -> 103.7 (estimate -14.21, measured -14.3), NSMB 48.8 -> 43.1 (-5.68 / -5.7), Platinum 115.2 -> 94.0
(-21.07 / -21.2).

## Where the misses are (misses a frame, calcjitskip / calcjit)
- NSMB: 83.2K I + 33.3K D (code 41%, jit 33%, heap 23%, static 1%, stack 1%) / 129.3K I + 107.1K D (code 40%, heap
  33%, jit 18%, static 8%, stack 2%). All of them from SRAM: 26.2 / 53.2 ms.
- MKDS: 192.4K I + 84.2K D (code 40%, jit 33%, heap 24%) / 252.1K I + 232.1K D (code 35%, heap 31%, jit 20%, static
  11%, stack 4%). All: 62.2 / 108.8 ms.
- Platinum: 225.6K I + 67.6K D (code 48%, jit 32%, heap 17%) / 279.1K I + 143.1K D (code 45%, jit 24%, heap 22%). All:
  65.9 / 94.9 ms.

Best pages as they lie (calcjitskip, ms back): the ARM9 arena's stubs' copy (two pages) leads everywhere (NSMB 0.88 +
0.79, MKDS 2.04 + 1.77, Platinum 4.11 + 3.46); then Gpu3D runCommands/addPolygon, jit_step / jit_c_mem, the SPU's
windowSample, jit_c_fallback, the jit_tk_* register functions; calcjit adds the stack (MKDS 2.58 + 1.39, NSMB 1.07).

## Estimates (model ms a frame given back, 9 / 36 pages)

| | NSMB | MKDS | Platinum |
|---|---|---|---|
| calcjitskip, pages as they lie | 5.7 / 13.1 | 14.2 / 31.4 | 21.1 / 43.5 |
| calcjitskip, code regrouped | 8.6 / 14.9 | 17.8 / 34.0 | 31.9 / 47.0 |
| calcjit, pages as they lie | 8.9 / 20.4 | 16.8 / 38.6 | 24.1 / 50.8 |
| calcjit, code regrouped | 12.1 / 22.2 | 22.4 / 43.5 | 36.6 / 56.6 |

"Regrouped" = image functions packed into 4 KB pages by misses per byte. That became the **hot stretch**:
`src/core/sram/hot_sections.ld` passed as `--section-ordering-file` (ld 2.43+), crt0 first, then 84 input sections
(105 functions) chosen by `tools/speed/sram_hot.py` (ranked by ms back per byte over six runs, packed to 28 KB): 29,320
B on the calculator build. The 4 KB chunks of that stretch ranked 4.77, 2.79, 2.01, 1.76, 1.50, 1.52, 0.95, 1.23, 0.73,
0.72, 0.52 ms (mean of six runs).

## What moves, and the mixes tried (calcjitskip, model ms a frame)

| run | MKDS | NSMB | Platinum |
|---|---|---|---|
| master 3d3dca9 | 119.9 | 49.2 | 116.2 |
| hot stretch in .text, sram=0 (layout only) | 118.3 | 48.2 | 113.6 |
| ARM9 arena's 2 pages only | 114.4 | 46.6 | 106.5 |
| hot stretch's 9 pages only | 102.8 | 41.8 | 91.8 |
| hot stretch 8 + the ARM7 arena's page | 101.8 | 41.3 | 91.0 |
| **level 1 = ARM9 arena 2 + hot stretch 7** | **99.0** (-17.4%) | **40.3** (-18.1%) | **84.8** (-27.0%) |

calcjit (both screens drawn): sram=0 236.5 / 103.3 / 179.6 -> sram=1 214.9 / 93.4 / 147.5. A build without the
sramplan knob gave 117.9 / 47.7 / 113.9 and 98.5 / 39.8 / 85.0: layout moves the frame by about 0.5 ms. NSMB's bar
(49 -> 40) is met within that noise, not by a margin. Misses a frame do not change with a remap; the SRAM makes the
same fills cheaper. Stale fetches 0 in every run.

After master e907a40 and the review (EXP-0052): calcjitskip master 119.1 / 49.8 / 116.0 -> sram=0 118.9 / 48.4 / 113.4
-> sram=1 99.1 / 40.2 / 84.4; calcjit sram=0 237.9 / 104.4 / 180.5 -> sram=1 216.0 / 94.2 / 148.0. After the second
pass: sram=0 118.3 / 48.5 / 115.1, sram=1 98.7 / 40.3 / 86.2.

## Kept
All of it, **off by default** (`nds_sram`, headless `sram=1`): with it 0 no SRAM byte is read or written and the only
change is the .text order. The PC build is 64-bit and refuses ("off (not a 32-bit build)"); under qemu the mover runs
on a simulated MMU and tells the plugin which lines fill from SRAM (`fastmark=`).

Gates: make test 49 suites 1,966,703 checks 0 failed; sram=1 JIT against the slice interpreter identical on MKDS 2,460
/ NSMB 3,700 / Platinum 19,360 frames from boot and the 8 homebrew scenes (also with `jitarena=64`); lockstep
10,746,915 / 7,543,454 / 14,136,653 comparisons, 0 diverged. `.tns` 861,745 -> 873,521 B.

## qemu against the calculator

| where | qemu / PC | calculator |
|---|---|---|
| the switch | fake first-level table, 256 KB buffer | CP15, real tables, copies through the mapping |
| fill from SRAM | 29 cycles a line, code and data | data reads measured; code first measured by the probe (EXP-0053: about 34 cycles) |
| TLB | not modelled | remapped megabytes use 64 KB and 4 KB entries: a cost the model cannot show |
| image base | page-aligned | malloc'd by Ndless, not page-aligned: 8 pages for 29 KB, the first 7 moved |

## Pitfalls
- 64-bit PC addresses were truncated by the mover and crashed it until `sram_core_on` refused there.
- A region that is not page-aligned shares its first page with neighbours: a static region must hold code only, or
  neighbours' writes are lost at undo and the checksum reports a change.
- `sram_hot.py` cannot place functions whose input section is not `.text.NAME` (newlib, libgcc, .S kernels).
- Several `calc_speed.sh` started at once race in `make`: start them seconds apart.

Safety, the review rounds and the frontend: EXP-0052. Level 2: EXP-0054.
