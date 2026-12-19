---
id: EXP-0072
title: Small exact CPU cuts reverted - MSR in line, native divider/sqrt context save and restore
status: dropped
area: jit
date: 2026-12-06
branch: perf/dec06-cpucuts
bar: exact and faster in model cycles on fast and default timing, within the hot stretch's byte allowance
result: MSR in line -0.005 to -0.042 ms but +64 B in the hot stretch; div/sqrt context +0.146/+0.189 ms on Twinleaf fast (layout) despite -9,000 instructions; both reverted
source: DEVNOTES "dec06 cpucuts: every exact CPU cut, however small" (items 2 and 3)
---

Each cut was built behind one bit of `nds_jit_cut` (headless `jitcut=MASK`) and measured in one binary against
the bit clear on five scenes (Twinleaf fast / default, house route, NSMB 1-1, MKDS; 396 MHz model, SRAM 2).

## Item 2: the MSR fallback with the same-mode case in line (reverted)

After halts went into translated code, the C fallback cases left on Twinleaf fast a frame were: `jit_c_msr` 17.9
(ARM9) + 0.24 (ARM7), from an `msr cpsr_c` in `OS_RestoreInterrupts` that enables a pending interrupt; SWP 1.24;
an exception return with S 1.12 + 1.01; an `mrc c9` 0.07. About 4,000 model cycles each for the generic fallback,
1,900 for the MSR path. Inlining the same-mode case of `interp_set_cpsr` into `jit_c_msr`:

| scene | FPS off -> on | ms |
|---|---|---:|
| Twinleaf fast | 21.136 -> 21.155 | -0.042 |
| Twinleaf default | 20.123 -> 20.138 | -0.038 |
| house route | 22.376 -> 22.384 | -0.017 |
| NSMB | 27.059 -> 27.063 | -0.005 |
| MKDS | 7.520 -> 7.522 | -0.033 |

Exact, but `jit_c_msr` is a listed hot-stretch function and grew 64 bytes (36 with the switch moved), moving the
stretch's end by 64 bytes against an allowance of 24. Not worth half the stretch's room for 0.04 ms. Cheaper
routes left: handle the case in the MSR stub in assembler, or free a listed function. SWP, the exception returns
and `mrc c9` (about 0.03 ms together) were not done.

## Item 3: the SDK's divider / square-root context save and restore, natively (reverted; patch kept)

A block whose words match Platinum's context save (15 words) or restore (14 words) of the DIV/SQRT registers is
translated with its eight I/O records as direct loads and stores of the emulator's divider fields (operand runs as
ldm/stm, DIVCNT/SQRTCNT via the busy-bit arithmetic). Two variants of time accounting: at each access (A) or once
at the last (B). Only Platinum has the routine.

| scene | A: FPS off -> on | A: ms | A: insns | B: FPS off -> on | B: ms | B: insns |
|---|---|---:|---:|---|---:|---:|
| Twinleaf fast | 21.197 -> 21.112 | +0.189 | -8,378 | 21.223 -> 21.157 | +0.146 | -9,932 |
| Twinleaf default | 20.167 -> 20.178 | -0.027 | -8,164 | 20.168 -> 20.186 | -0.044 | -10,261 |
| house route | 22.205 -> 22.244 | -0.080 | -9,480 | 22.245 -> 22.303 | -0.118 | -12,141 |
| NSMB | 27.217 -> 27.214 | +0.004 | +64 | 27.223 -> 27.221 | +0.003 | +64 |
| MKDS | 7.631 -> 7.631 | +0.004 | +65 | 7.620 -> 7.620 | +0.003 | +64 |

Why reverted: Twinleaf fast is slower in both variants despite ~9,000 fewer instructions a frame. The loss is
I-cache layout: the geometry row +0.11 ms with no instruction change; I-misses rose in the JIT arena (+392,732),
`lazyRun` (+65,747), the GXFIFO DMA path, the scheduler; they fell in the four DIVCNT/SQRTCNT thunks (-64,200).
Every block after the routine moves when its code shrinks, so a cut this size (~0.04 ms of work) is below the
A/B's layout noise on fast timing (+-0.15-0.19 ms). Profiling had estimated -0.77 ms assuming the C path, but
thunks already served these accesses at ~25-35 cycles each.

## Lessons

- An identity run found a bug the pictures did not: the first version gave the restore's records the wrong roles;
  310 frames matched but saved states differed at frame 19051. Always compare states, not only frames.
- `-O3` unswitched the emitter's record loop on the per-block match flag (a second loop copy, +11 KB text): make
  the matcher an unconditional noinline call that returns at once.
- Cuts below about 0.15 ms cannot be judged on Twinleaf fast against a base build; see EXP-0069 on displaced
  controls.
