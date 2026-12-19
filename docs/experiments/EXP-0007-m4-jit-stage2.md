---
id: EXP-0007
title: "CPU M4 stage 2: where the JIT's CPU time went; slow-access glue and assembler slice loop"
status: partial
area: jit
date: 2026-11-28
branch: m4/jit2
bar: "<= 10 host per guest on NSMB/MKDS, <= 16 on Platinum; CPU buckets' model ms halved; I-misses -33% (not met)"
result: "Frame model ms MKDS 482.9 -> 477.2, NSMB 149.0 -> 144.0, Platinum 356.2 -> 339.0; host/guest 22.0/14.7/35.4. Code-page direct stores and folded lookaside index dropped"
source: FINDINGS Part 20; DEVNOTES "CPU track: M4 JIT, stage 2"
---

## What was asked

Get the JIT's CPU cost to the gate, measuring first, and fix the hardware review's findings on stage 1 (EXP-0006).

## How it was measured

Bench `j2-base` (`SCENES=` the games.txt lines + ` slices=1 jit=1`, `ENGINE=core JOBS=3 FUNCS=60`; qemu-arm -cpu arm926
+ ARM926 plugin fill=118,write=6,word=6,writeback=60) on master d83f25e; `python3 tools/cpu/jit_prof.py RUN` per function;
`make arm-qemu JITPROF=1` + `tools/cpu/jit_prof_run.sh j2-base base` for counters (plain qemu-arm from the same
boot.state, per-frame means).

## Finding: stage 1 undercounted the CPU

`stub9_*`/`stub7_*` matched no bucket and fell into "other". With them:

| | stage-1 tables | with stubs |
|---|---|---|
| MKDS CPU buckets | 4.70M / 93.5 ms | 5.54M / 105.7 ms |
| NSMB | 2.07M / 41.9 | 2.58M / 47.5 |
| Platinum | 6.56M / 137.7 | 7.20M / 147.2 |
| translated + stubs, host per guest | 4.5 / 3.9 / 5.6 | 8.1 / 6.8 / 9.0 |

Per function, MKDS (instr/frame, model cycles/instr, I/D misses): jit9_code 0.60M, 14.5, 61K / 2.6K; jit_step 0.71M,
7.2, 19.6K / 13.8K; stub9_ld32 0.34M, 6.3, 0.7K / 12.2K; interp_g_write 0.54M; jit_mem_access 0.45M; jit_c_mem 0.41M;
jit_c_fallback 0.29M; jit_run_single 0.22M; jit_site 0.17M; interp_g_tasks 0.16M; jit_run_nds 0.12M; stub_ind_arm 87K
at 11.7 cycles (6.6K D-misses). io bucket 1.94M / 19.0 ms.

## Counters (JITPROF, per frame, ARM9 / ARM7)

| | MKDS | NSMB | Platinum |
|---|---|---|---|
| slices | 4,079 / 900 | 1,257 / 523 | 3,461 / 490 |
| guest cycles a slice | 68 / 177 | 150 / 258 | 82 / 186 |
| ends: checked entry hit | 2,345 / 721 | 585 / 359 | 1,825 / 370 |
| ends: store or C case (shorten) | 1,461 / 138 | 554 / 137 | 1,074 / 93 |
| ends: check point in C | 200 / 39 | 77 / 25 | 193 / 25 |
| ends: interpreter | 69 / 0 | 40 / 0 | 366 / 0 |
| event runs | 2,971 / 165 | 768 / 208 | 2,583 / 102 |
| dispatcher turns | 5,119 / 1,091 | 1,858 / 718 | 4,829 / 639 |
| indirect branches / lookaside misses | 6,798 / 1,975; 1,137 / 206 | 3,628 / 1,588; 655 / 198 | 9,723 / 1,059; 1,263 / 156 |
| misses: conflict / T change / empty (ARM9) | 1,051 / 79 / 5 | 646 / 5 / 4 | 551 / 692 / 19 |
| slow loads / stores | 1,586 / 3,798; 380 / 2,818 | 750 / 1,257; 389 / 230 | 5,249 / 6,600; 275 / 1,770 |
| block transfers through C (I/O) | 73 (73) / 449 (14) | 101 (95) / 13 (13) | 1,886 (1,886) / 209 (10) |
| C cases (jit_sys) | 1,518 / 394 | 536 / 378 | 3,371 / 267 |
| block entries (records each) | 28,108 (10.1) / 7,531 (8.2) | 18,564 (12.4) / 6,081 (8.6) | 41,898 (6.3) / 4,283 (8.4) |
| working set: blocks, bytes, lines/frame | 2,712, 547 KB, 19.4K / 414, 64 KB, 2.4K | 2,380, 526 KB, 18.5K / 383, 59 KB, 2.2K | 1,065, 160 KB, 5.9K / 338, 50 KB, 1.8K |

- Busiest slow accesses: MKDS ARM7 WRAM stores 2,518 (write-slow 16 KB pages with code), GXFIFO 2,079, IME 528 + 142,
  IE/IF ~600, DIV/SQRT ~1,500, DMA ~400. Platinum GXFIFO 1,820 + 1,886 block transfers, ARM7 WRAM 1,232, OAM 496, IF 935,
  IE 433, DIV/SQRT ~5,000, IME 700, ROMCTRL 343.
- Busiest C cases: MKDS `mcr p15 c7,c14,1` and `c7,c10,4` 394 each (also end the slice), `msr cpsr_c` 420 + 218;
  Platinum `msr cpsr_c` 1,845, IRQ handler forms 188-377 each.
- Code words by class, MKDS ARM9: loads/stores 3.9 a record, ALU 1.5, block heads+exits 4 + 3.5, LDM 11.5, STM 10.4,
  BL 5.0.
- Halted CPU costs nothing; ARM9 slices covered 275K / 188K / 284K of a frame's 1.12M cycles.
- Order of cost (MKDS): slow accesses ~1.7M (8.6K, ~200 each), slice switches + dispatcher ~1.5M, C cases ~0.4M,
  lookaside misses ~0.25M, translated code I-misses 61K/frame.

## Review fixes (kept)

J bit masked from the host CPSR (jit_fuzz msr_j); no `.jit` section: arenas on the heap with a copy of the
position-independent stubs (calculator image 5,861,712 -> 3,240,552 bytes); new self-test `jit_selftest_mask()` with
guard words and a real block; "memory" clobbers on jit_write_code; devices.h API additions.

## Speed steps

| step | result | kept |
|---|---|---|
| Slow-access glue (75efdd1): jit_mem_access inlined, 512-entry site cache, hot I/O registers called directly | io bucket Platinum 1.81M -> 1.16M; CPU buckets moved little | yes |
| Slice loops in assembler alone (stub_run; `jitdrv=0` = C loops), j2-drv | MKDS -0.5%, Platinum +1.0% frame model ms: noise | as part of the set |
| + jit_resume_peek, msr cpsr_c light C case, counters on the hot line (j2-drv2, 8a80dd7) | MKDS -0.8%, NSMB -2.8%, Platinum -1.3% | yes |
| Code-page stores direct (ARM7 WRAM stores beside code, j2-cp vs j2-drv2) | MKDS -0.05M / -0.2%, NSMB +1.7%, Platinum +0.7%: noise | reverted |
| Lookaside index with bits 21:12 folded (`eor r1, r0, r0, lsr #10`) | MKDS conflict misses 1,051 -> 1,108: not aliasing, just more hot targets than slots | reverted |

## Where it stands (8a80dd7)

| | before | after |
|---|---|---|
| frame model ms MKDS / NSMB / Platinum | 482.9 / 149.0 / 356.2 | 477.2 / 144.0 / 339.0 |
| CPU buckets (stubs in) | 5.54M/105.7, 2.58M/47.5, 7.20M/147.2 | 5.14M/102.0, 2.48M/46.4, 6.69M/149.3 |
| host per guest | 23.7 / 15.3 / 38.1 | 22.0 / 14.7 / 35.4 |
| stage-1 accounting | 20.1 / 12.3 / 34.7 | 18.4 / 11.7 / 32.0 |

Gates not met. Remaining: slow accesses ~150 instructions of glue + 2-4 D-misses each (Platinum 13.7K/frame); 3-5K
slice switches (~70 instructions in stub_run + interp_g_tasks ~53 a call); 550 KB of translated code touched a frame
vs a 16 KB I-cache; C cases.

Idle loop not skipped: MKDS's hottest block `1: ldr r1, [r0]; cmp r1, #0; bne 1b` in ITCM (0x01ff9220) runs 2,772
iterations a frame (4.3% of ARM9 guest instructions, ~45K host). Skipping would change the interleave vs the oracle.

## Pitfalls

- getenv is NULL under qemu-arm (no environment from newlib's semihosting): env switches only on PC.
- Some suites run `make pc` themselves: editing during `make test` tests a half-edited tree (tools/cpu/snaptest.sh).
- Lockstep does not cover the assembler driver or the direct I/O path with the store log: covered by identity runs
  and jit_determinism.
- The plugin cannot see jit_flush_caches (1,920 false stale fetches in the self-test); qemu builds also pass the words
  to jit_write_code.
- 64-bit counters cost a D-miss per slow access (60-120 cycles): 32-bit on the hot line.

## Gates on the final tree

Identity on all 11 scenes (arm-qemu and PC), 9/9 state-load runs; lockstep 258,820,364 comparisons, 0 diverged (with
and without the store log); jit_fuzz 309,386, jit_mem 34,800, jit_smc 86, jit_determinism 237, blk_alloc 191: 0 failed;
make test 45 suites 1,869,604 checks 0 failed.
