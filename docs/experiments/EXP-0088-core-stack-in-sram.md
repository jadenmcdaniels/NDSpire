---
id: EXP-0088
title: core-stack - the emulator core on its own stack, its top page in on-chip SRAM
status: dropped
area: sram
date: 2026-12-14
branch: perf/core-stack
bar: walk key on -0.5 ms (mean over four Core offsets), no cell more than 0.1 ms slower
result: walk key on -0.267 ms (A) / -0.352 ms (B, with the Core packing); MKDS -1.67..-2.46 ms, nothing slower; below the walk bar and the link grew 2,192 B against 520 B of room; reverted (code 37ec662)
source: DEVNOTES "core-stack: the core on its own stack, its top page in the on-chip SRAM: not kept"; FINDINGS Part 74
---

> **Later (EXP-0116):** this came back. The core stack (`src/core/sram/core_stack.h`, `cs_run`) with its top page on-chip has been
> in the program since NDSpire 1.0. In the model of 2026-12-26, taking the page out costs platinum 0.30 ms, plat-walk-long 0.17,
> nsmb 0.29 and mkds 1.68. The text below is the state at the time.

## The idea

EXP-0087 priced the stack's hottest page at walk -0.61 / -0.55 ms and MKDS -2.47 / -2.64 if it were in SRAM, but that
page is the OS's stack, which the SRAM rules keep out (no OS call may run on or be handed a moved page). So: give the
core its own stack in a page the mover places in SRAM, and switch back to the OS's stack for every OS call or
frontend callback made from inside the core.

## What was built (37ec662)

- Each frame's scheduler loop runs through `cs_run`: save the OS sp, set sp to the top of a 16 KB core stack in the
  core allocation's tail, call, restore. The JIT's translated code runs there too; the frontend's vblank stays on the
  OS stack.
- A gate (`cs_gate`, ARM): when sp is on the core stack, the called function runs on the saved OS sp (8-byte
  aligned), else it is a tail call. Up to four word arguments.
- Every libc function that reaches the OS is wrapped with `-Wl,--wrap=NAME` (malloc family, stdio, mkdir, printf
  family through their va_list forms). `abort` first leaves the core stack for good.
- A 1 KB painted guard at the stack's bottom, checked after every frame.
- An audit tool following every direct call from the 1,011 address-taken core functions and the frame entry:
  2,193 functions reached, 0 of the program's 42 svc-holding functions. Places that did reach the OS (ROM reads with
  USB transfers and IRQs unmasked, logging, RTC via localtime -> tzset -> malloc, allocation, save files) got the gate.

Depth from boot: about 4,750 B on all three games (deepest frames: thunk emission 4,224 B, line list build 4,096 B,
band polygon 3,072 B). The top 4 KB page holds all but 660 B of it and takes 1,724 of the stack's 1,768 data misses a
frame.

## How it was measured

Two page choices: A gives up the scheduler's SRAM page; B uses EXP-0087's Core packing to free one. Each measured at
four Core offsets (`corepad=0x000 / 0x460 / 0x8C0 / 0xD20`, 1,120 B apart, spread over a 4 KB page and different
modulo 2 KB), because one offset alone moved the walk 0.28 ms on master and B - master ranged -0.095 to -0.499.

Means of four pads (raw ms; MP = master + the pad knob):

| cell | MP | A - MP | B - MP |
|---|---|---|---|
| walk off / on | 46.878 / 38.795 | -0.277 / -0.267 | -0.131 / -0.352 |
| long walk off / on | 47.704 / 40.064 | -0.272 / -0.292 | -0.075 / -0.328 |
| control off / on | 45.046 / 37.042 | -0.238 / -0.237 | -0.090 / -0.308 |
| NSMB off / on | 42.321 / 34.991 | -0.149 / -0.120 | -0.974 / -0.970 |
| MKDS off / on | 143.383 / 140.959 | -1.673 / -1.726 | -1.892 / -2.458 |

Why the walk gains less than the price: the stack's misses did move to the fast page, but the code is 2 KB longer and
the JIT arena 5 pages further on (slow instruction fills +197 a frame), data misses +430 in all, and the switch adds
1,000-2,200 instructions a frame. Net in a priced run: -0.430 ms.

## Why it was dropped

The walk key on gains 0.267 / 0.352 ms against a 0.5 ms bar, though MKDS gains up to 2.46 ms and no cell is slower.
Also: the calculator's link grew 2,192 B against 520 B of room, so its cold block would start one page later; a
similar one-page move earlier cost +0.30 / +0.12 ms on the walk, which the calibration model does not reproduce.
Identity held in every frame, PCM and state.

## If picked up again

Revert the revert, set the default page list, rerun the gates. A hardware safety review should check: sp changes only
by `mov sp` in SVC mode (IRQs masked; the program unmasks only in frontend code, which now runs only on the OS stack);
no svc is reachable from the core stack; the abort path leaves the core stack before undoing the SRAM mapping; no new
SRAM addresses are written.

## Pitfalls

- GCC treats malloc/free as not writing program globals: a counter read around them stays in a register (read it
  through a volatile pointer with a barrier).
- `pgrep -f "bench.sh X"` in a wait loop matches the loop's own shell; use `[b]ench.sh` or wait on a PID.
- Outside the calculator build the guard check reads 32 lines a frame (about 36 data misses in the model) that the
  calculator's 5-word check does not have.
