---
id: EXP-0009
title: "CPU M4 stage 4: IME/IE/IF slice rule, event turn in assembler, IRQ path, code density, lookaside size"
status: partial
area: jit
date: 2026-11-29
branch: m4/jit4
bar: "CPU side of NSMB 32.6 -> 24 model ms and the same proportion on MKDS/Platinum (targets 52.4 / 24 / 68.6; not reached)"
result: "CPU buckets MKDS 71.2 -> 62.6, NSMB 32.5 -> 29.6, Platinum 93.2 -> 73.6 ms; per-register load stubs, out-of-line conditional exits and smaller lookasides measured and dropped"
source: FINDINGS Part 25; DEVNOTES "CPU track: M4 JIT, stage 4"
---

## What was asked

Cut the CPU side of the calcjitskip frame (NSMB 32.6 -> 24 model ms, same proportion elsewhere), after the third
hardware review's findings, in order: IME/IE/IF slice rule, event turn in assembler, IRQ path, code density, indirect
branches.

## How it was measured

Bench calcjitskip (games.txt + ` r3d=fast slices=1 jit=1 render=100000`, `FUNCS=60 ENGINE=core JOBS=3`; qemu-arm -cpu
arm926 + ARM926 plugin fill=118,write=6,word=6,writeback=60) per step; tools/cpu/jit_table.py (CPU = jit9 + jit7 +
stubs + jitc + interp), tools/cpu/jit_prof.py; `make arm-qemu JITPROF=1` + `tools/cpu/jit_prof_run.sh`; per-instruction
counts of the arena's stub copy. From step 1 MKDS's window starts from another boot state (same race).

## Review fixes (kept)

jit_kill undoes thunks before patching the entries (test `kill_entries`); the self-test's C-path table is `jst_bad`
instead of 0 (JST_CPATH); no GXFIFO thunk under gx1's gxFast (test `io_gxfast`); comment fixes.

## All steps, kept and tried (CPU model ms (I / D misses), frame model ms)

| step (label) | MKDS CPU | frame | NSMB CPU | frame | Platinum CPU | frame | kept |
|---|---|---|---|---|---|---|---|
| master 0c56a76 (j4-base) | 71.2 (136K / 54K) | 134.0 | 32.5 (59K / 23K) | 53.1 | 93.2 (194K / 59K) | 136.8 | - |
| 1: IME/IE/IF keep the slice, rule alone (j4-s1r) | 66.8 (131K / 48K) | 125.6 | 31.1 (57K / 21K) | 51.4 | 87.8 (185K / 53K) | 130.5 | yes |
| 1: + their stores through thunks (j4-s1) | 65.7 (131K / 46K) | 124.4 | 30.9 (58K / 20K) | 51.2 | 82.7 (176K / 48K) | 125.3 | yes |
| 2: events and `running` in stub_run (j4-s2) | 63.4 (125K / 45K) | 119.9 | 30.4 (56K / 21K) | 50.0 | 82.4 (177K / 47K) | 123.9 | yes |
| 3: the IRQ path (j4-s3) | 63.1 (126K / 44K) | 119.7 | 29.9 (57K / 19K) | 49.5 | 77.3 (167K / 43K) | 119.1 | yes |
| 3 + jit_sys memory cases out of line (j4-s3b) | 63.4 (126K / 44K) | 120.5 | 30.0 (56K / 20K) | 49.8 | 77.4 (166K / 44K) | 119.1 | yes (noise; code size 5.3 -> 2.4 KB) |
| 4a: LDM/STM as host ldm/stm runs (j4-s4a) | 62.2 (123K / 44K) | 118.9 | 29.5 (55K / 20K) | 48.9 | 77.1 (165K / 44K) | 119.1 | yes |
| 3b: STM^ with writeback, final (j4-s3c) | 62.6 (123K / 45K) | 119.7 | 29.6 (55K / 20K) | 49.1 | 73.6 (157K / 42K) | 115.6 | **yes** |
| 4: a stub per pinned data register, 7 (j4-s4c) | 63.3 (127K / 43K) | 120.0 | 30.3 (58K / 19K) | 49.9 | 81.6 (181K / 43K) | 123.5 | **no** |
| 4: the same for guest r0, r1 only (j4-s4d) | 63.1 (124K / 45K) | 120.5 | 30.1 (57K / 20K) | 49.7 | 76.5 (164K / 43K) | 118.2 | **no** |
| 4: conditional leaving records out of line (j4-s4b / off j4-s4bx) | 62.5 / 62.5 | 119.4 / 119.4 | 29.4 / 29.4 | 48.8 / 48.8 | 76.8 / 76.7 | 118.4 / 118.3 | **no** |
| 5: lookaside 512 sets a state (j4-la512) | 63.8 (124K / 47K) | 120.0 | 30.8 (56K / 22K) | 49.6 | 77.6 (166K / 45K) | 119.1 | **no** |
| 5: lookaside 256 sets a state (j4-la256) | 65.3 (126K / 49K) | 121.6 | 31.9 (57K / 24K) | 50.8 | 77.0 (162K / 45K) | 118.8 | **no** |

Host instructions a frame (whole frame, MKDS / NSMB / Platinum): master 9,513,962 / 3,687,072 / 7,488,720; j4-s1r
8,949,575 / 3,615,724 / 7,255,082; j4-s1 8,857,269 / 3,567,263 / 7,101,430; j4-s2 8,781,746 / 3,546,324 / 7,045,816;
j4-s3 8,768,867 / 3,538,172 / 6,771,783; j4-s4a 8,749,973 / 3,524,085 / 6,761,294; final 8,742,601 / 3,521,304 / 6,663,440.

## Step 1: IME/IE/IF stores keep the slice

Rule `interp_store_ends_slice`: IPC, VRAMCNT/WRAMCNT, POSTFLG/HALTCNT still end it; IME, IE, IF no longer. Safe because
writeIme/writeIe only schedule the interrupt they enable and writeIrf only clears bits; the re-derived budget ends the
slice at the next check point, so the guest sees the interrupt a few instructions later. Slice goldens: only MKDS's two
frames moved (timer 0:01:147 at 2159 vs old 0:01:143 and exact 0:01:137; 7th place at 2459 as in exact mode, old rule
8th). ARM9 slice ends by a store or C case a frame: MKDS 474 -> 0, NSMB 186 -> 3, Platinum 1,055 -> 188 (WFI left).
Slices: NSMB 891 / 498 -> 751 / 375, Platinum ARM9 3,442 -> 2,691. Then thunks for IME/IE/IF stores.

## Step 2: the event turn in assembler

stub_run now handles the `running` byte and NooDS's event loop itself (EventQueue's private n/data found next to
headCycles by declaration order, checked once per attached core). Turn functions a frame: MKDS 576K instructions /
20.8K I / 10.2K D -> 500K / 15.3K / 9.4K; NSMB 202K / 8.4K / 4.1K -> 178K / 6.4K / 4.0K; Platinum 626K / 25.5K / 8.9K ->
556K / 21.5K / 8.0K. Per turn on MKDS (3,034 task rounds a frame): ~165 instructions, 5.0 I- and 3.1 D-misses (task
table line 494, cpu[1].insns 311, jit_resume 413, stub_hit's pc-word read 1,497). Not built: lazy next_pc at a hit.

## Step 3: the IRQ path

LDM^/STM^ without PC and writeback translated via the user-bank slot; ALU into PC with S (`subs pc, lr, #4`) via
stub_eret; IRQ entry and HLE return keep the driver's slice start (jit_jump_clean). Platinum jit_c_fallback 415K ->
194K instructions (16.9K -> 15.1K I-misses), jit_step 92K -> under 11K. 3b: Platinum's context save `stmib r0!,
{r2-r14}^` translated: Platinum CPU 77.2 -> 73.6, frame 119.3 -> 115.6; MKDS 62.2 -> 62.6, NSMB 29.5 -> 29.6 (layout
noise). Fuzz classes `eret`, `ubank_ldm`, `ubank_stm` (8,000 each).

## Step 4: code density

- 4a (kept): guest r0-r5, r14 in host r4-r10 in order, so runs are one host ldmia/stmia: `stmdb sp!, {r4-r11, lr}` 15 ->
  9 words. Bytes a compiled record (ARM9): MKDS 14.6 -> 14.2, NSMB 14.7 -> 14.4, Platinum 16.8 -> 16.3.
- **A stub per pinned data register** (no `mov rd, r0` after the call): all seven registers 14.2 -> 13.2 B/record on
  MKDS (13.4 NSMB, 15.7 Platinum), jit9 instructions -7%, but CPU ms rose 62.2 -> 63.3, 29.5 -> 30.3, 77.1 -> 81.6:
  jit9's I-misses fell 55.8K -> 52.6K while the stubs' rose 1.8K -> 7.4K (stub9_ld32_r4 alone 766 I-misses a frame,
  stub9_st32_r4 862). MKDS ld32 calls by destination a frame: r0 100K, r1 82K, r2 35K, r3 32K, r4 17K, r5 13K, lr 5K.
  r0/r1 only: 13.5 B/record, 63.1 / 30.1 / 76.5. Reverted.
- **Conditional always-leaving records out of line** behind one b<cond>: 62.5 / 62.5, 29.4 / 29.4, 76.8 / 76.7: nothing.
  Reverted.
- What remains (NSMB ARM9 words by class): loads/stores 14,160 records / 58.3K words (4.1 each), block heads + exits
  3,750 / 29.5K (7.9), ALU 19,961 / 29.0K (1.45), LDM 1,242 / 23.4K, BL 1,935 / 9.6K (5.0), STM 730 / 7.8K. The
  translated code touches 18.5K lines a frame (526 KB) and nearly every one misses once, so only fewer bytes on
  executed paths help.

## Step 5: indirect branches (measured, not changed)

Lookaside size now a parameter (JIT_LA_SETS, 1024 kept). 1024 / 512 / 256 sets: CPU MKDS 62.2 / 63.8 / 65.3, NSMB 29.5
/ 30.8 / 31.9, Platinum 77.1 / 77.6 / 77.0; stub_ind_arm D-misses MKDS 5,535 / 5,360 / 5,097 (the guest's data evicts
the table whatever its size); stub_ind_miss_0 25K / 55K / 86K instructions. A return stack filled at BL was not built
(MKDS 5.5K probe D-misses a frame = ~1.6 ms: worth measuring).

## Slice-ending rules kept only out of caution (counted, not changed: would move goldens)

- HLE IRQ return word ends the slice: ARM9 / ARM7 a frame Platinum 367 / 10, NSMB 40 / 14, MKDS ~15 / 0.
- Exception entry ends the slice also for HLE SWIs that do not halt: ARM7 SWI 75-80 a frame on Platinum and NSMB.
- WFI (186 a frame on Platinum) must end it.

## Final counters (JITPROF, before 3b, per frame, ARM9 / ARM7)

MKDS slices 2,533 / 703, hit ends 2,314 / 669, store/C ends 8 / 16, task rounds 2,841 / 174, C-path accesses 553 / 289,
C cases 109 / 116, thunk-served 4,619 / 1,628, working set 539 KB / 19.2K lines. NSMB slices 751 / 375, C-path 370 / 259,
C cases 52 / 108. Platinum slices 2,691 / 382, C cases 761 / 90 (HLE return 367, STM^ wb 188, WFI 186), C-path 1,005 / 279.

## Where it stands

| | MKDS | NSMB | Platinum |
|---|---|---|---|
| CPU buckets ms | 71.2 -> 62.6 (-12.1%; target 52.4) | 32.5 -> 29.6 (-8.9%; target 24) | 93.2 -> 73.6 (-21.0%; target 68.6) |
| whole frame ms | 134.0 -> 119.7 | 53.1 -> 49.1 | 136.8 -> 115.6 |
| calcjit (both screens) instr / ms | 23.17M / 251.6 -> 22.68M / 238.7 | 7.28M / 108.2 -> 7.11M / 104.3 | 13.61M / 204.1 -> 12.79M / 180.6 |

Remaining on NSMB: translated code I-misses jit9 19.2K + jit7 8.7K (~8.3 ms), stubs 9.9 ms, jitc 5.7 ms, interp 3.1 ms.
Next by expected gain: HLE IRQ return without ending the slice; density on executed paths; return stack; stub_hit's
pc-word D-miss.

Gates: identity (11 scenes, arm-qemu and PC); lockstep 254,330,480 block comparisons (store log) plus 10.7M / 7.5M /
14.1M (plain), 0 diverged; make test 46 suites 1,963,810 checks 0 failed; stale fetches 0.

## Pitfalls

- arm-none-eabi uses short enums: SchedTask is one byte.
- A conditional ALU-into-PC with S copied out of line would keep S: emit_eret clears bit 20.
- The user r14 is the pinned r10 in USR/SYS: LDM^/STM^ must spill/reload it.
- `pgrep -fc` counts the shell running it; `make test` after `git stash` builds the stashed tree's suites.
