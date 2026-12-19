---
id: EXP-0008
title: "CPU M4 stage 3: shorter excursions out of translated code (I/O thunks, WRAM7 stores, msr, c7 MCR, IRQ forms, lookaside)"
status: partial
area: jit
date: 2026-11-29
branch: m4/jit3
bar: "CPU buckets 60 / 28 / 90 model ms (MKDS/NSMB/Platinum), misses -33% (not reached)"
result: "CPU buckets 95.5 -> 71.7, 43.3 -> 32.6, 145.3 -> 98.8 ms; frame 181.9 -> 156.5, 70.6 -> 58.0, 213.9 -> 160.2 ms. Hot-section grouping and plain 2-way lookaside dropped"
source: FINDINGS Part 22; DEVNOTES "CPU track: M4 JIT, stage 3"
---

## What was asked

The JIT's CPU cost (EXP-0007) is mostly cache-miss penalty from leaving translated code: slow accesses, slice ends,
C cases. Make the excursions short. Fix the second hardware review's findings first.

## How it was measured

Bench calcjitskip (games.txt + ` r3d=fast slices=1 jit=1 render=100000`, `ENGINE=core JOBS=3 FUNCS=60`; qemu-arm -cpu
arm926 + ARM926 plugin fill=118,write=6,word=6,writeback=60) per step; tools/cpu/jit_table.py (CPU buckets with stubs),
tools/cpu/jit_prof.py; `make arm-qemu JITPROF=1` + `tools/cpu/jit_prof_run.sh j3-base LABEL` (same boot states for
every step); per-instruction counts of the arena's stub copy from model.out. A/B switch `jitx=MASK` (1 I/O thunks,
2 code-page thunks, 4 msr cpsr_c in stubs; default 7).

## Review fixes (kept)

1. Self-test hardened (guard pairs in stub area and window, 256 KB eviction read, part 3 skipped when rounds A/B fail,
   lr = stub_ret0). jit_determinism sweeps all 210 half lines left stale: returns every time (stage 2's version hung).
   Remaining hardware-only risks listed: dirty lines surviving the eviction read, I-cache lines from an earlier arena,
   malloc failure skipping the read, write buffer.
2. jit_write_code was inlined on the calculator build: `noinline, noclone` (~20 calls a frame); tns_link checks the
   per-line I-invalidate exists only inside it.
3. JC_Q copied guest bits 11:8 (SBZ) into host QADD/QSUB: zeroed; jit_fuzz class `q_sbz` (2,000 cases).

## Steps

| step | what | kept |
|---|---|---|
| 1 | per-site I/O thunks (jit_thunk_try / stub_io / stub_io_x) for IME/IE/IF, ROMCTRL, DISPSTAT, VCOUNT, KEYINPUT, IPC reads, GXSTAT, DIV/SQRT, timers, GXFIFO | yes |
| 2 | ARM7 stores (single and STM) into WRAM pages holding code, via a 256-byte code map `jit_cw` | yes (ARM7 only) |
| 3 | msr cpsr_c without mode/T change in the stubs (stub_msrcf) | yes |
| 4 | LDM/STM runs to I/O registers (stub_ioblk), incl. GXFIFO mirrors 0x4000404-0x400043C | yes |
| 5 | IRQ handler forms: mode switches in stub_msrcf, mrs/msr spsr stubs; HLE IRQ return word cached; C-case LDM/STM via host pointer; HLE IRQ frame through the TLB | yes |
| 6 | c7 cache MCRs (except WFI) no longer end the slice (rule change, MKDS slice goldens moved) | yes |
| 7 | lookaside misses with a compiled target served in assembler; slice-driver fields regrouped | yes |
| 8 | lookaside: 1,024 sets x 2 ways per state, flip entries for T changes | yes |
| 9 | hot excursion C functions grouped in one section | reverted |

### Step 1: per-site I/O thunks

Per served access: thunk 7-8 + stub_io 16.6 (stub_io_x 23.9) + jit_tk_* 9 = 33-41 instructions in 4-5 I-cache lines,
against stage 2's 80-100 instructions in 10+ lines. ARM9 C-path accesses a frame: MKDS 5,202 -> 1,032, NSMB 1,681 ->
552, Platinum 6,543 -> 1,872. Every thunk writes Core::globalCycles (5 instructions), even for registers that do not
read it: a later schedule without SYNC_OUT takes its time from it. No GXFIFO thunk when gx1's `gxFast` is set.
Size bug found: in a JITPROF build a thunk is 18 words > JIT_THK_WORDS 16, so every ARM9 thunk failed to emit there
(23 served a frame instead of 4,180); limit 16 -> 24, JIT_THK_N 256 -> 1024.

### Step 2: ARM7 WRAM stores beside code

2,247 of the ARM7's 2,518 slow WRAM7 word stores a frame on MKDS were STM words (449 stack pushes), not single stores.
Not done for the ARM9: only 14 such stores a frame (NSMB), and the other CPU's pipeline could be in the page.

### Steps 1-3 measured (one build da20ba2, jitx switch; CPU ms (I / D misses), frame ms)

| jitx | MKDS CPU | frame | NSMB CPU | frame | Platinum CPU | frame |
|---|---|---|---|---|---|---|
| 0 (stage 2's paths) | 94.6 (165K / 76K) | 181.7 | 42.8 (74K / 33K) | 70.7 | 140.2 (276K / 97K) | 210.0 |
| 1 step 1 | 87.9 (159K / 69K) | 174.0 | 39.9 (70K / 30K) | 67.3 | 136.5 (273K / 98K) | 205.5 |
| 3 + step 2 | 83.7 (155K / 65K) | 169.4 | 39.9 | 67.3 | 133.4 (269K / 94K) | 202.1 |
| 7 + step 3 | 82.4 (152K / 64K) | 168.0 | 39.3 (69K / 30K) | 66.6 | 130.6 (267K / 89K) | 199.0 |

OS_DisableInterrupts / RestoreInterrupts pairs: MKDS 638 a frame, Platinum 1,845.

### Step 4

Platinum ARM9 C-path block transfers to I/O 1,886 -> 10 a frame (left: LDM of the clip matrix), MKDS 73 -> 0. Platinum
CPU instructions 5.58M -> 5.05M a frame but model ms only 127.2 -> 127.0: I-misses rose 261K -> 267K in untouched
functions (interp_set_cpsr 5.0K -> 9.0K, jit_step_post 6.5K -> 10.9K): layout noise (up to +-2 ms per scene).

### Step 5

C cases per guest IRQ ~13 -> ~4 (left on Platinum a frame: LDM^ 377, `subs pc, lr, #4` 189, STM^ 187, WFI 186).
HLE IRQ return word at 0xFFFF0000 cached (interp_host maps above MAP_BYTES as readHigh9): dispatcher steps through the
interpreter 366 -> 0; Platinum CPU buckets 113.9 -> 102.7 ms (I-misses 240K -> 213K, D 74K -> 66K), frame 181.1 -> 164.7
(j3-s7b -> j3-s5b). Exact and slice goldens unchanged.

### Step 6: c7 MCRs keep the slice

MKDS ARM9 ran ~985 c7 MCRs a frame (c7,c14,1 and c7,c10,4 393 each, c7,c10,2 128, c7,c6,1 71); slices 4,079 -> 3,097,
shorten ends 1,461 -> 474, C cases 1,134 -> 147. NSMB slices 1,257 -> 891; Platinum (mostly WFI) 3,461 -> 3,442. Only
MKDS's two slice-golden frames moved (timer 0:01:143 vs old 0:01:141 vs exact 0:01:137 at 2159).

Other slice-ending store rules, measured (ARM9 / ARM7 a frame) and **left unchanged** (needs a golden change):

| rule | MKDS | NSMB | Platinum | proposal |
|---|---|---|---|---|
| IME stores | 264 / 71 | 95 / 71 | 333 / 49 | keep the slice; re-derived budget ends it at the next check point |
| IE stores | 132 / 36 | 13 / 36 | 66 / 25 | same |
| IF stores | 70 / 15 | 74 / 14 | 467 / 10 | keep the slice: only clears bits |
| IPC stores | 0 / 5 | 0 | 0 | keep ending |
| VRAMCNT/WRAMCNT, POSTFLG/HALTCNT | 0 | 0 | 0 | keep |
| WFI | 7 | 4 | 186 | keep |

IME/IE/IF = 466 / 182 / 866 ARM9 slice ends a frame (taken up in EXP-0009).

### Steps 7 and 8: lookaside

- Lookaside was one entry a state in 16-byte {ARM, Thumb} slots, so MKDS's ARM-code ARM9 used half the table.
- **Tried and replaced**: 2 ways with the same 1,024 entries a state: MKDS conflicts 1,051 -> 876 (capacity, not
  aliasing). Kept: 2,048 entries a state (1,024 sets x 2 ways) -> 435; flip entries cut Platinum T-flip misses 692 -> 3.
- Indirect misses left to C (ARM9 / ARM7): MKDS 1,137 / 208 -> 482 / 0, NSMB 655 / 198 -> 261 / 0, Platinum 1,263 /
  156 -> 431 / 0. Probes still miss the D-cache 87% of the time (MKDS 5.9K D-misses for 6.8K probes).
- Misses served in assembler (310 frames): MKDS 96,789 vs 53,316 to C; NSMB 51,632 / 30,146; Platinum 10,511 / 123,374
  (before the HLE return was cached).
- Slice driver fields regrouped, stub_run no longer reads ctx->epoch: stub_run 347K -> 328K instructions, D-misses
  4,442 -> 3,477 a frame (MKDS).
- **Not done**: the common slice turn as one short assembler path. Cost now (MKDS ARM9, model cycles a frame): stub_hit
  245K (its pc-word load misses 57%: 167K), stub_leave 139K, stub_run 1.6M, interp_g_tasks 0.8M.

### Step 9: grouping hot C functions (reverted)

`.text.hot.*` (21.6 KB grouped): MKDS 75.0 -> 75.4, NSMB 34.3 -> 35.4, Platinum 115.1 -> 114.7 model ms (I-misses +4K /
+5K / +2K a frame): translated code evicts them between excursions whatever their order.

## Counters, stage 2 -> final (JITPROF, per frame, ARM9 / ARM7)

| counter | MKDS | NSMB | Platinum |
|---|---|---|---|
| slices | 4,079 / 900 -> 3,097 / 839 | 1,257 / 523 -> 891 / 498 | 3,461 / 490 -> 3,442 / 490 |
| end-shorten | 1,461 / 138 -> 474 / 138 | 554 / 137 -> 186 / 137 | 1,074 / 93 -> 1,055 / 93 |
| end-interp | 69 -> 0 | 40 -> 0 | 366 -> 0 |
| steps | 5,119 / 1,091 -> 3,155 / 845 | 1,858 / 718 -> 915 / 504 | 4,829 / 639 -> 3,641 / 494 |
| x-indirect (left to C) | 1,137 / 206 -> 98 / 0 | 655 / 198 -> 53 / 0 | 1,263 / 156 -> 30 / 0 |
| la-conflict | 1,051 / 41 -> 68 / 0 | 646 / 38 -> 45 / 0 | 551 / 6 -> 6 / 0 |
| la-tflip | 79 / 163 -> 14 / 0 | 5 / 159 -> 0 | 692 / 149 -> 3 / 0 |
| slow-r | 1,586 / 380 -> 270 / 133 | 750 / 389 -> 224 / 149 | 5,249 / 275 -> 176 / 113 |
| slow-w | 3,798 / 2,818 -> 762 / 361 | 1,257 / 230 -> 536 / 230 | 6,600 / 1,770 -> 1,731 / 312 |
| c-mem | 5,225 / 959 -> 1,032 / 403 | 1,703 / 592 -> 552 / 380 | 6,555 / 1,055 -> 1,872 / 363 |
| c-block | 73 / 449 -> 0 / 0 | 101 / 13 -> 56 / 0 | 1,886 / 209 -> 10 / 0 |
| c-sys | 1,518 / 394 -> 137 / 125 | 536 / 378 -> 56 / 122 | 3,371 / 267 -> 1,326 / 104 |
| thunk-served | 0 -> 4,253 / 1,456 | 0 -> 1,191 / 225 | 0 -> 6,532 / 941 |
| ws-bytes (unchanged) | 547K / 64K | 526K / 59K | 160K / 49K |

## Where it stands (final 6905c44)

| model ms a frame | MKDS | NSMB | Platinum |
|---|---|---|---|
| CPU buckets with stubs | 95.5 -> 71.7 | 43.3 -> 32.6 | 145.3 -> 98.8 |
| I+D misses | 245K -> 191K | 109K -> 82K | 391K -> 270K |
| whole frame | 181.9 -> 156.5 | 70.6 -> 58.0 | 213.9 -> 160.2 |

Breakdown (j3-s5d, model ms): jit9 21.8 / 7.9 / 21.1 (I-misses 60.4K / 20.2K / 59.3K), jit7 4.2 / 3.2 / 2.8, stubs 21.9
/ 9.7 / 22.9, jitc 14.7 / 7.5 / 32.8, interp 9.1 / 4.2 / 19.2. Biggest item left: the translated code's own I-misses
(MKDS 25.9 ms; 14.8 / 15.3 bytes a compiled record unchanged). Next, by expected gain: code density, the remaining IRQ
forms, the IME/IE/IF slice rule, the event loop's turn in assembler.

Gates: identity on 11 scenes (arm-qemu and PC); lockstep 0 diverged on the three windows after every step; make test
45 suites 1,902,329 checks 0 failed; stale fetches 0.

## Pitfalls

- tools/cpu/jit_ident_all.sh with two arguments runs nothing and passes: give the third (`""`).
- jit_fuzz's msr_j reads stubs linearly: an msr's operand writer must be visible on every path.
- interp_cpu_t field moves can misalign the lookaside (jit_cfn[8] put it at 612): jit_offsets.c asserts alignment.
- Lockstep does not fill the lookaside: covered by identity runs only.
