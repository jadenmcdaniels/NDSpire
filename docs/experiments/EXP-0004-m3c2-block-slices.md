---
id: EXP-0004
title: "CPU M3c-2: block slices (slices=1) instead of NooDS's exact interleave"
status: partial
area: cpu
date: 2026-11-28
branch: m3/cpu2
result: "Slice mode interp bucket -18/-16/-9% vs exact; kept behind slices=1, not default (spirits_ds and speedtrap go black)"
source: DEVNOTES "CPU track: M3b and M3c" (M3c-2)
---

## What was asked

Run each CPU in slices up to a deadline instead of NooDS's instruction-exact interleave, checking the time only at
check points (DESIGN 2.1 "Cycles and checks", "Interleave").

## Design

- Check points are separate ops (OP_S_*: backward B, BL, BLX, Thumb BL/BLX suffixes, BX, LDR/LDM/ALU to PC, SWI),
  decoded only in slice mode; they end the batch when time >= slice deadline or >= the next event (read live).
  Exact mode decodes none (lockstep still 0 divergences).
- A slice ends only at a hit, exception entry / HLE IRQ return, a CP15 write, or a store to IPCSYNC / IPCFIFOCNT /
  IPCFIFOSEND / IME / IE / IF / WRAMCNT / HALTCNT. Other batch ends re-enter the same CPU with the same deadline.
- ARM9 runs to D = min(next event, g + quantum); the ARM7 catches up to min(ARM9 time, next event); then events.
  Quantum default 128 (`quantum=`).

Rejected variants (found by slice_det):
- Letting a slow-path batch end close the slice once past the deadline: delve depended on the block cache size (a
  64-block cache changed frame 3).
- Letting the CPU run on after a CP15 wait-for-interrupt: delve's ARM9 stayed halted for good.

## Results

- Determinism (slice_det): rockwrestler 600, spirits_ds 900, delve 1000 frames identical twice, after state loads
  and with a 64-block cache.
- Checkpoints: MKDS Figure-8 lap 1/3 with timer within 2-12 ms of exact (AI karts placed differently); NSMB 1-1 every
  frame hashes like exact at Q=128; Platinum Twinleaf last frame identical at Q=128, 256, 512; jamclown, delve, nmap,
  minecraftds, traffic_escape, rockwrestler identical at their last frame (Q=128).
- **Failures**: spirits_ds and speedtrap do not reach their checkpoints: both screens black after the loading screen
  (spirits_ds from about frame 1300 at Q=16-512, correct at Q=8; speedtrap black at Q=8, 16 and 128). Cause not found
  (suspects: card/DMA polling during loading, or an IPC protocol the shorten list misses). Hence slice mode is not
  the default, and the quantum stays 128.
- minecraftds is not state-deterministic even with NooDS's own interpreter; left out of slice_det.

| interp bucket (instr/frame) / model ms | MKDS | NSMB | Platinum |
|---|---|---|---|
| exact mode | 11.48M / 213.0 | 7.20M / 110.8 | 11.39M / 214.7 |
| slice mode | 9.43M / 192.8 | 6.03M / 103.3 | 10.38M / 212.6 |
| change | -18% | -16% | -9% |

Exact mode lost against M3c-1 (+0.8 / +0.7 / +1.2% instructions, +9.5 / +8.1 / +2.5% model ms, Platinum 60.4 host per
guest): the 13 OP_S_* handler copies sit in the middle of the exact handlers. Proposed fix: place the copies after
the exact handlers or compile them only in slice builds (taken up in EXP-0005).
