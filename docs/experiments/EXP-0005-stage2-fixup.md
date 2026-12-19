---
id: EXP-0005
title: "CPU stage 2 fix-up: exact-mode D-side cost, slice-mode black screens, quantum 512"
status: partial
area: cpu
date: 2026-11-28
branch: m3/cpu3
result: "Literal-pool D-misses 25.1K/14.6K/30.7K -> 3.4K/2.0K/2.7K a frame, interp model ms -2..-6%; missing slice check points fixed; quantum 512. hot/cold labels, range test and store filter not kept"
source: FINDINGS Part 17; DEVNOTES "CPU track: stage 2 fix-up" (c3heat, c3fix1, c3fix2, c3fix3)
---

## What was asked

Two defects kept stage 2 (EXP-0002, EXP-0003, EXP-0004) off master: exact mode got slower when slice mode was added,
and slice mode left spirits_ds and speedtrap on a black screen. Also: measure whether a per-granule filter on
write-slow pages is worth it.

## How it was measured

Master 33bca11 merged first. `FUNCS=40 ENGINE=core JOBS=3 tools/speed/bench.sh LABEL mkds nsmb platinum` (qemu-arm
-cpu arm926 + ARM926 plugin fill=118,write=6,word=6,writeback=60, 299 timed frames), tools/cpu/interp_table.py, and
per-PC counts of model.out / model.out.misses against `arm-none-eabi-objdump -d` of the benched ELF.

## Defect 1: exact mode slower (cause: D-cache, not I-cache)

The suspected cause (13 OP_S_* copies spreading hot handlers in the I-cache) was not confirmed: bucket I-misses did
not rise (MKDS 179K -> 172K, NSMB 81K -> 81K, Platinum 249K -> 243K) but D-read misses did (333K -> 362K, 164K -> 177K)
and instructions +0.6 / +0.7 / +0.9%.

- `switch (x->phase)` in drv_after grew to 7 cases and GCC 14 made it a byte jump table whose base lived in a stack
  slot refilled from a literal pool at every entry: one literal load per batch. MKDS literal-pool loads 366,664 ->
  401,637 a frame (+34,943), literal D-misses 20.8K -> 37.3K.
- GCC 14 does not lay out a computed-goto function in source order: moving the include of the OP_S_* copies to the
  end changed nothing.
- DISPATCH loaded the table address from a literal pool next to each handler: 234K (ARM9) + 51K (ARM7) literal loads a
  frame on MKDS plus 46K for the condition table, 21-37K D-misses a frame.

| exact mode, interp bucket: instr / model ms; I-miss / D-read miss; host per guest | MKDS | NSMB | Platinum | kept |
|---|---|---|---|---|
| M3c-1 on master 8bd7681 (the gate) | 11.39M / 194.6 | 7.15M / 102.5 | 11.25M / 209.4; 59.6 | - |
| M3c-1 code on this merge (c3m3c1) | 11.41M / 198.4; 179K / 333K | 7.15M / 100.8; 81K / 164K | 11.29M / 211.9; 249K / 312K; 59.8 | - |
| M3c-2 merged, start (c3base) | 11.48M / 206.3; 172K / 362K | 7.20M / 105.1; 81K / 177K | 11.39M / 209.2; 243K / 307K; 60.4 | - |
| hot/cold label attributes (c3heat) | 11.66M / 202.4; 179K / 343K | 7.30M / 105.7; 82K / 177K | 11.53M / 212.5; 236K / 323K; 61.1 | reverted |
| range test before a 3-case switch (c3fix1) | 11.51M / 200.0; 179K / 338K | 7.21M / 106.2; 86K / 177K | 11.36M / 205.4; 235K / 303K; 60.2 | no |
| 3-case switch, slice phases in default (c3fix2) | 11.41M / 198.2; 175K / 336K | 7.15M / 103.9; 84K / 172K | 11.30M / 216.1; 240K / 334K; 59.9 | yes |
| + dispatch / condition tables in the CPU state (c3fix3) | 11.37M / 193.6; 179K / 319K | 7.12M / 102.1; 87K / 163K | 11.26M / 203.9; 243K / 293K; 59.7 | **yes** |

- **c3heat** (`__attribute__((hot/cold))` on every handler label from measured entry counts, tools/cpu/interp_heat.py:
  69 hot handlers = 95% of entries): 90% of executed instructions in 22 KB instead of 35 KB, but I-misses did not fall
  (NSMB 68.0K a frame both ways; the CPU code is evicted by the devices between batches anyway) and instructions rose
  1.2-1.6%. Reverted.
- **c3fix1** (`if (phase < PH_S9) switch ...`): removed the table but cost a cmp+branch per batch (+56K instructions a
  frame on NSMB). Not kept.
- **c3fix3**: tables at interp_drive scope, stored in `st->tab`, DISPATCH = `goto *st->tab[rec->op]`, op_COND reads
  `st->cond_tab`. Literal-pool loads MKDS 366,693 -> 15,453, NSMB 258,298 -> 16,053, Platinum 312,318 -> 8,609;
  literal D-misses 25.1K / 14.6K / 30.7K -> 3.4K / 2.0K / 2.7K; interp model ms -2.3 / -1.7 / -5.6% at -0.3 to -0.4%
  instructions.
- Layout noise: the same interpreter code moves by -2.5 to +2.0% in model ms when only the rest of the program changes
  (194.6 -> 198.4, 102.5 -> 100.8, 209.4 -> 211.9 ms).

## Defect 2: black screens in slice mode (cause: missing check points; a halted CPU ran on)

interp_decode_one mapped check points to OP_S_* only at its end, and five decode paths returned earlier (ARM cond-15
words: BLX label, the HLE IRQ return word 0xFF000000, DLDI; Thumb BL suffix, BLX suffix, BLX reg, SWI). The HLE IRQ
return could halt the CPU without ending the slice; the halted ARM9 ran on, and in spirits_ds (frame 1295) executed
`REG_IME = 0`, after which it stayed halted forever (IE 0x60001, IF 0xC0001, PC 0x2022372).

Evidence (headless `evlog=FILE`, tools/cpu/evlog_diff.py, a halt checker): spirits_ds to frame 1320, exact mode 5,288
ARM9 / 6,748 ARM7 halts, 0 runs past a halt; slice mode before the fix 6 ARM9 runs past a halt; after the fix 5,274 /
6,731 halts, 0 runs past. In the Platinum slice bench the exact handlers BL_SUFFIX 804, BLX_SUFFIX 161,
BLX_IMM/RESERVED 366, ARM7 SWI 75 entries a frame ran in slice mode, their OP_S_* copies 0. The earlier suspects
(card/DMA polling, IPC) were not involved; the `slicedbg=`/`slicelo=`/`slicehi=` debug knobs were built but not needed.
melonDS likewise breaks out of ARMv5::Execute after an instruction that halts (ARM.cpp:702-708).

Fix: every decoded record goes through interp_slice_op; in slice mode a slow path that leaves its CPU halted (HLE
SWI IntrWait/VBlankIntrWait/Halt, or HLE IRQ return) sets st->shorten. Regression: slice_det gained 22 check-point
decode forms and full spirits_ds (1700 frames) and speedtrap (2700) runs; without the fix it fails 12 of 116 checks.

## Quantum: default 128 -> 512

All scenes at 128, 256, 512, 1024 on the PC build, each twice (`slices=1 quantum=Q audio=1`): the 8 homebrew ROMs end
on exact mode's picture at every quantum; the three games reach their checkpoints; frames and PCM deterministic.
512 chosen (1024 passes too but stays a per-game setting).

| slice mode, interp bucket instr / model ms | Q=128 | Q=512 |
|---|---|---|
| MKDS | 9.77M / 186.7 | 9.62M / 184.2 |
| NSMB | 6.02M / 95.3 | 5.99M / 92.1 |
| Platinum | 10.41M / 207.1 | 10.39M / 204.9 |

MKDS slice mode at Q=128 rose 9.42M -> 9.77M against M3c-2: the check points that were missing now end slices.

## Per-16 KB write-slow filter: measured, not changed

Proposal: filter stores to write-slow pages through the 4 KB code-page byte and 32-byte granule mask before leaving the
fast path. Counted on the PC build, exact mode, bench windows:

| game (window) | ARM9 slow stores to main RAM | to a write-slow (code) page | to a granule without code |
|---|---|---|---|
| NSMB (3400-3699) | 78,544 (262/frame) | 6,184 | 6,184 (21/frame) |
| MKDS (2160-2459) | 125,796 (419/frame) | 0 | 0 |
| Platinum (19060-19359) | 658,342 (2,194/frame) | 0 | 0 |

NSMB boot to 3,700 frames: 3.70M slow main-RAM stores and 15.79M I/O/palette/OAM (the "19.5M slow stores" of M3b are
81% I/O); stores next to code 54,911 (0.3%). At ~100 host instructions a slow store the filter would save ~2K
instructions a frame on NSMB, nothing elsewhere: not worth it, in the interpreter or the JIT's st32 stub.

## Interfaces changed (for the JIT)

interp_cpu_t gained `tab` and `cond_tab[16]` (fields after them moved 36 bytes); drv_after's switch holds the three
exact phases only; `st->shorten` also means "this CPU halted in a slow path"; nds_cpu_quantum defaults to 512.
