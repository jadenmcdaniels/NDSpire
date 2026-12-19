---
id: EXP-0060
title: Early attempts - NooDS as the measured baseline core, and the lost study benches
status: partial
area: cpu
date: 2026-11-08
branch: speed-baseline
bar: none (a baseline, then the M3 oracle)
result: NooDS under the ARM926 model is 17-46x too slow (NSMB 50.1M, Platinum 71.3M, MKDS 117.3M host instructions per DS frame); kept only as baseline and oracle
source: DEVNOTES "3. What was tried"; FINDINGS Part 3
---

## What was asked

Before any design of our own: how far is an unmodified open-source DS emulator (NooDS) from running on the
calculator, measured on the ARM926 model? And what do the kernel benches of the design studies say?

## How it was measured

- NooDS core with four build patches that do not change emulation (an opcode hook for the speed model,
  `NO_THREADS` guards in the GPU and the 3D renderer, explicit fallback read/write instantiations).
- Harness: ARM9 bracket, scene list, bench; all options passed in an `args=FILE` because the semihosting
  command line is limited to 255 bytes. Save states (`savestate=` / `loadstate=`) and repeating key scripts
  so each scene starts from a fixed point. A 448 MB arena shim, because Platinum's 128 MB ROM plus the
  49.5 MB core exceed qemu's 128 MB semihosting heap.
- Pitfalls found on the way: bash reads an edited script by offset (wrap scripts in `{ ... }`); a frame
  dump was counted inside the timing window (the end mark now precedes the last frame's hash and dump).

## Result

| scene | host instructions per DS frame |
|---|---:|
| NSMB | 50.1M |
| Platinum | 71.3M (30.4M / 112.3M alternating) |
| MKDS | 117.3M |
| homebrew | 24.3M - 86.8M |

That is 17-46x too slow. After the import and shrink (WI-2) the same core measured NSMB 48.61M, MKDS 115.59M,
Platinum 69.17M host instructions per frame under the model (within 0.8-2.5% of the model's estimate);
`sizeof(Core)` 9,233,152 bytes on ARM.

Also checked in the design round: qemu-arm returns 0x55443322 for an unaligned LDR with `-cpu any` and
`-cpu arm926` (no rotation; the calculator rotates). Platinum's shown frames repeat on 173 of 300 frames,
NSMB's and MKDS's on 0.

## What was kept and what was dropped

- Kept: NooDS as the M1 baseline and as the oracle the M3 CPU work is compared against (frame hashes in
  `tests/suites/noods_games`).
- Dropped: running NooDS's own interpreter and renderer as the calculator core; the speed gap is a factor,
  not percent, and the later milestones replace the CPU, 3D and 2D paths.
- Lost: the design studies' kernel benches (bg4, compose, blends, spans, xform) were measured in throwaway
  directories and are not on disk. Their figures in `docs/DESIGN.md` are marked "study-measured, code lost";
  WI-3 rebuilt and re-measured them. Lesson: keep bench code in the tree, even for a study.
