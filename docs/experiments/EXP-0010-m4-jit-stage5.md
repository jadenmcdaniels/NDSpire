---
id: EXP-0010
title: "CPU M4 stage 5: the cutscene's GXFIFO interrupt, register traffic, slices"
status: partial
area: jit
date: 2026-11-29
branch: m4/jit5
bar: "rows on the cutscene: irq 3 ms, slices 9 ms, io 12 ms (only io reached)"
result: "CPU nsmb-intro 94.8 -> 64.0, mkds 63.1 -> 55.2, nsmb 30.3 -> 25.6, platinum 78.9 -> 59.0 model ms; jit_sys out of line, assembler IRQ entry and lean sys C case tried and dropped"
source: FINDINGS Part 33; DEVNOTES "CPU track: M4 JIT, stage 5"
---

## What was asked

The CPU side of the heavy scenes in the configuration the calculator runs: first the guest interrupt, then the
register traffic, then the slices.

## How it was measured

Bench `build/bench/ref4.txt` (nsmb-intro, mkds, nsmb, platinum with `r3d=fast shown=top render=3 slices=1 jit=1`;
`FUNCS=60 SCENES=build/bench/ref4.txt ENGINE=core JOBS=3`; qemu-arm -cpu arm926 + ARM926 plugin
fill=118,write=6,word=6,writeback=60). tools/cpu/jit_table.py (CPU = jit9 + jit7 + stubs + jitc + interp) and
tools/cpu/jit_rows.py, which puts every CPU-bucket and io function into one row: stream (jit9_code, ARM9 arena stubs),
slices (stub_run, stub_hit, stub_leave, dispatcher), irq (entry, HLE return, C cases), io (C path, thunks, register
functions, io bucket), arm7, rest. Counters from `make arm-qemu JITPROF=1`; events from `make pc EVPROBE=1` with
`EVSTAT=1299,1599`; interrupt sources from the PC build's `evlog=FILE`.

## What the cutscene's interrupt is

Not a line interrupt: 680 of 707 ARM9 interrupts over two frames are IF bit 21 (GXFIFO less than half full; 42 with
bit 11 DMA3 end, 14 bit 11 alone, 11 IPC, 2 VBlank). The handler (SDK OS_IrqHandler at 0x01FFD5E4, ITCM) starts DMA3
into GXFIFO (118 words) each time. 603 of 707 HLE returns are followed by the next entry 1 cycle later (the level IRQ is
re-sent at every geometry batch end). ~100 guest instructions in 19 blocks, ~150 ARM9 cycles. Before this stage one
interrupt cost 18.4K model cycles in the irq row (16.2 ms / 349), ~85 I- and ~30 D-misses.

Events a frame in the cutscene (frames 1299-1599): GPU3D_COMMANDS 2,739, SPU 547, ARM9_INTERRUPT 350, DMA9_TRANSFER3 343,
scanlines 263 + 263, DMA9_TRANSFER1 192, UPDATE_RUN 28, TIMER7 18, ARM7_INTERRUPT 14: 4,757.

## Steps

| step | CPU / frame ms: nsmb-intro | mkds | nsmb | platinum | kept |
|---|---|---|---|---|---|
| master 3ee1b1f (j5-base) | 94.8 / 238.4 | 63.1 / 151.3 | 30.3 / 62.9 | 78.9 / 148.0 | - |
| 1: HLE return in assembler (stub_hleret), HLE entry as one C leaf, sendInterrupt/unhalt inline (j5-s1) | 77.4 / 217.4 | 58.6 / 146.6 | 28.0 / 60.3 | 66.8 / 135.0 | yes |
| 2: register traffic: DMA and geometry-port family thunks, IME/IE/IF inline in thunks, IE/IF LDM (j5-s2) | 65.4 / 200.4 | 55.6 / 142.5 | 25.8 / 57.7 | 60.4 / 126.0 | yes |
| 3: stub_run fold test only where counted, stub_leave inline, driver check once per core (j5-s3) | 64.0 / 197.9 | 55.2 / 142.4 | 25.6 / 57.3 | 59.0 / 124.3 | yes |
| 3 variant: jit_sys out of line (j5-s3a) | Platinum C cases 1.61 -> 1.87 ms | | | | **no** |
| after 3: assembler IRQ entry + lean sys C case (j5-s4) | 64.1 / 198.0 | 55.7 / 143.7 | 25.2 / 56.9 | 59.1 / 125.9 | **no** |

### Step 1: the interrupt

irq row base -> step 1: nsmb-intro 16.2 -> 6.6, mkds 5.1 -> 3.0, nsmb 3.1 -> 1.9, platinum 15.4 -> 8.2. One interrupt
18.4K -> ~7.5K cycles (later ~4.9K). stub_hleret ~147 instructions, 12.7 I- and 6.6 D-misses a return (every line
misses: geometry batches evict it); jit_hle_irq_enter 143 instructions, ~14 I-misses. Tests jit_mem `irq_hle` and
`irq_ret`; mutations caught (bank r14 not saved, SPSR not saved, irq_check skipped). Lockstep 276,648,346 comparisons
over 13 scenes, 0 diverged.

### Step 2: register traffic

Before (nsmb-intro ARM9 a frame): C path 1,941 (DMA3SAD/DAD/CNT 344.5 each, geometry ports ~830, CLIPMTX LDMs 100),
thunk-served 8,633. A C-path access cost ~2.5K model cycles (13.9 ms for 2,192 accesses); a thunk-served one ~450-550.
DMA register sites are channel-generic (SDK set-up function), so a single-register thunk missed on the next channel:
hence family thunks over [0xB0, 0xE0) and [0x440, 0x5D0). After: C-path 1,941 -> 178, thunk-served 10,492. io row
22.0 -> 7.4 (intro), 13.9 -> 8.1 (platinum), 10.0 -> 5.7 (mkds), 6.7 -> 4.1 (nsmb).

### Step 3: slices

nsmb-intro ARM9 3,845 slices = end-hit 3,541, end-indirect 166, end-direct 135, end-shorten 2. **No rule cut is
possible**: every event is a slice deadline; the only caution-only rules left (HLE return word, HLE SWI entry) would
keep ~50 of 348 HLE returns and ~75 ARM7 SWIs in their slice and change goldens: not done. A turn costs ~1.0K cycles
outside the task (stub_run ~640 cycles a round, 9.4K I- / 6.9K D-misses a frame; each stub_run line misses about once
in eight executions). slices row 12.1 -> 11.7 (intro).

- **jit_sys out of line** (jit_c_fallback 2.4 KB -> 0.4 KB + jit_sys 2.0 KB): Platinum's C cases 1.61 -> 1.87 ms.
  Reverted.

### After step 3: two cuts tried and reverted (j5-s4)

- **HLE IRQ entry leaf in assembler** (stub_irqent in the arena): 127 instructions but 14.4 I-misses an entry (5,054 a
  frame) against the C leaf's 143 instructions and 7.5 I-misses (2,633): every line of the arena copy misses, the C
  leaf in .text keeps half its lines. Entry cost nsmb-intro 1.44 -> 2.47 ms, Platinum 2.04 -> 2.36. Lesson: placement
  matters as much as length.
- **Unconditional slice-ending MCR and SWI through a lean C case** (jit_c_sys2 / stub_sys2): Platinum C cases 1.61 ->
  1.59 ms, nsmb-intro 0.50 -> 0.39.
- Together vs step 3: 64.0 -> 64.1, 55.2 -> 55.7, 25.6 -> 25.2, 59.0 -> 59.1 CPU ms: not kept. Kept from it: a stronger
  irq_hle test (runs two interrupted instructions before the entry; catches a missing `hi[1] = R[14]`).

## Rows (model ms a frame, base -> step 1 -> 2 -> 3)

| scene | stream | slices | irq | io | arm7 | rest | CPU + io |
|---|---|---|---|---|---|---|---|
| nsmb-intro | 37.1 -> 34.9 -> 36.1 -> 35.6 | 15.3 -> 12.3 -> 12.1 -> 11.7 | 16.2 -> 6.6 -> 4.5 -> 4.3 | 24.4 -> 22.0 -> 7.4 -> 7.3 | 5.7 -> 6.0 -> 6.1 -> 6.0 | 1.6 -> 1.4 -> 1.5 -> 1.3 | 100.3 -> 66.3 |
| mkds | 31.0 -> 30.6 -> 31.0 -> 30.9 | 11.5 -> 9.4 -> 9.6 -> 9.3 | 5.1 -> 3.0 -> 2.9 -> 2.9 | 10.1 -> 10.0 -> 5.7 -> 5.7 | 7.0 -> 7.3 -> 7.2 -> 7.2 | 1.0 -> 1.1 | 65.8 -> 57.1 |
| nsmb | 12.3 -> 12.1 -> 12.1 -> 12.0 | 4.6 -> 3.9 -> 3.9 -> 3.7 | 3.1 -> 1.9 -> 1.6 -> 1.6 | 6.8 -> 6.7 -> 4.1 -> 4.1 | 4.9 -> 5.0 -> 5.1 -> 5.1 | 0.6 | 32.3 -> 27.2 |
| platinum | 30.5 -> 29.0 -> 28.3 -> 28.0 | 13.6 -> 11.0 -> 10.5 -> 10.0 | 15.4 -> 8.2 -> 7.6 -> 7.4 | 14.9 -> 13.9 -> 8.1 -> 8.0 | 4.5 -> 4.8 -> 4.5 -> 4.5 | 3.3 -> 3.4 | 82.3 -> 61.3 |

- stream is now the largest row (cutscene 35.6 of 66.3): jit9_code 25.0 ms, 921K instructions, 68K I-misses a frame; the
  cutscene touches 9,592 distinct ARM9 arena lines a frame (ARM7 2,196) against the I-cache's 512.
- slices 11.7 (target 9, not reached): the count is the events' (2,739 geometry batches of >= GPU3D_BATCH = 32 command
  cycles); 9 ms needs ~1,800 fewer turns or ~250 cycles less a turn.
- irq 4.3 (target 3, not reached): ~22 misses an interrupt left in the leaves.
- io 7.3 (target 12): reached.
- Next by size: arena hot/cold layout (~20 ms of I-misses), the geometry batch period (up to ~2.7K turns = ~7 ms, a
  timing change outside the JIT), ARM7 code lines, the irq leaves' D-lines.

## Review fix after the stage

stub_hleret treated a lookaside hit for ARM address 0 as valid: an empty entry is {key 0, stub_ind_empty}, so a return
to 0 ran stub_ind_miss as a body and the guest went on with its flags as a pc. Key 0 now goes to C. Also the
command-port family thunk no longer serves the holes between ports (32 of 33 holes were served before).

## Merged with master d63b7a5 (bench j5-m, calculator configuration with `geomskip=1 spusilent=1`)

| scene | CPU / frame ms | stream / slices / irq / io / arm7 / rest |
|---|---|---|
| nsmb-intro | 54.2 / 136.8 | 31.0 / 8.6 / 3.8 / 6.6 / 5.5 / 0.9 |
| mkds | 51.5 / 111.2 | 29.6 / 7.7 / 2.7 / 5.4 / 6.7 / 1.2 |
| nsmb | 24.0 / 45.8 | 11.4 / 3.4 / 1.5 / 3.7 / 4.8 / 0.8 |
| platinum | 56.9 / 111.9 | 27.6 / 9.1 / 6.5 / 8.7 / 4.4 / 3.3 |

Gates: lockstep 13 scenes 276,754,071 comparisons 0 diverged; identity PC and arm-qemu (11 scenes + cutscene); make test
55 suites 2,014,639 checks 0 failed; make test-games 9 suites 5,285 checks; stale fetches 0. The SRAM hot-section list
named two functions stage 5 made inline (`unhalt`, `sendInterrupt`): renamed to `unhaltAct` / `sendInterruptAct`.

## Pitfalls

- blk_test_get syncs the bank into its slots: a test reading state between the interrupted code and the entry hides a
  missing bank save.
- `adr` to tables in stub_hleret reaches only an ALU immediate ("invalid constant after fixup": use adrl).
- Bench under JOBS=3 sometimes fails a scene on the build-id race (mk/app.mk:66-70): rerun with JOBS=1.
- A lookaside entry's key 0 is not "no entry" for a consumer that uses the entry's code as a body.
