---
id: EXP-0103
title: "Guest RAM through the calculator's MMU: the gain counted again"
status: dropped
area: jit
date: 2026-12-23
branch: guest-mmu
bar: 1.5 ms a frame on average on platinum, or step 4 stops before any calculator work
predicted: "2.9 ms on a drawing Twinleaf frame, 1.8 ms on a light one (EXP-0063)"
result: "Model: 0.59 ms a frame on platinum (1.16 drawing, 0.23 light), 0.42 to 0.59 on the four Platinum scenes, NSMB 1.30, Mario Kart 1.87. All the stubs together take 1.37 ms on platinum, so no version reaches the bar. Stopped at stage 1"
---

Stage 1 of `docs/GUEST-MMU-PLAN.md` (step 4 of the plan "Platinum at 60 with no frameskip"): what would one host access
in place of a memory stub's call save today? Nothing was built in the emulator or run on the calculator.

## How it was measured

A what-if in the speed model (`tools/calc_speed/arm926.c`, `gmmu=`), not the `MEMSIM` count of EXP-0063: that one's
picture of the emitted code is out of date (loads now go straight to a pinned register, pushes and pops have a short form).

- The real program runs. Where the design would not call a stub, the stub is not charged and its data access is.
- Words and bytes: one access in the block. LDM / STM: the stub probes the first and last word, 3 instructions for 13.
  Halfwords and signed bytes, which have no `T` form: a byte probe, then the access.
- Only main RAM (0x02000000-0x023FFFFF) and DTCM. Anything else faults once (1,000 cycles), then keeps the stub.
- Guest RAM is looked up in 4 KB pages, through the 8 entries of EXP-0101, by the emulator's own accesses too.
- Shipped settings and measured timings, as `tools/speed/bench.sh`:
  `tools/cpu/gmmu_whatif.sh g "word:gmmu=1 wordblk:gmmu=3 all:gmmu=7 sram:gmmu=7,gmmupage=24"`

## Result

Model ms a frame saved:

| Scene | Base | Words, bytes | + LDM / STM | **All** | All, second layout | Best case | All stubs, today |
|---|---:|---:|---:|---:|---:|---:|---:|
| platinum | 25.307 | 0.25 | 0.42 | **0.59** | 0.58 | 0.82 | 1.37 |
| plat-walk-long | 19.379 | 0.24 | - | **0.59** | - | - | 1.38 |
| plat-door | 15.427 | 0.23 | 0.38 | **0.53** | 0.52 | 0.74 | 1.19 |
| plat-bag | 8.319 | 0.28 | 0.32 | **0.42** | 0.42 | 0.46 | 0.68 |
| nsmb | 25.638 | 0.44 | 0.68 | **1.30** | 1.25 | 1.54 | 2.46 |
| mkds | 100.444 | 0.55 | - | **1.87** | - | - | 5.04 |

- "Best case": 64 KB pages, 10 cycles a table walk, free faults. Not a design, a bound.
- "All stubs, today": every cycle in the ARM9's memory stubs, the guest's own data accesses included. No way of
  removing the stubs can save more than that in them. On `platinum` it is under the bar.
- Second-level tables in on-chip memory (`gmmupage=24`) give 0.74 on `platinum`.
- On `platinum`, 98% of the calls would go direct: what does not qualify is not the reason.

## Why less than EXP-0063

- A drawing frame saves 1.16 ms here, not 2.9. The memory costs were too high then (EXP-0100).
- The emitter has since taken part of the gain: stubs that load into the register, short pushes and pops.
- 4 KB page lookups and faults cost 0.23 ms of the 0.82 on `platinum`.

## How far to trust it

- It leans towards the design: keeping page permissions up to date, interrupts through the new vectors and the SRAM
  mover's part are not charged.
- Control: with the what-if hooked in and all its groups off, every scene's ms equal the plain run's. Pictures equal in
  every run.
- The model is 1.1% too fast over 13 scenes (EXP-0101). The shortfall here is a factor of 2.5.

## Where to go

Deferred behind lower-risk exact wins—not dismissed as useless. On `platinum` alone, `0.59–0.74 ms` carries real calculator
freeze/abort-handler complexity compared to safer exact cuts (JIT dead-flag stubs, direct SRAM→screen emit, Level-3 SRAM,
DMA display-list caching). However, it remains a strong multi-game option (**`1.30 ms` on NSMB, `1.87 ms` on MKDS**, plus
`0.59–0.74 ms` stacked on Platinum) once safer wins are harvested or when NSMB/MKDS speed is prioritized. See
[ROADMAP.md](../ROADMAP.md).
