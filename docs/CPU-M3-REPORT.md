# CPU M3 report: the block interpreter's measurements and the JIT projection

> **Status: the JIT cost projection is superseded.** M4 measured 8.1 / 6.8 / 9.0 host instructions per guest
> instruction (MKDS / NSMB / Platinum), 25-42% above this report's projection; see [Outcome](#outcome-what-m4-measured).
> The guest profile (instruction counts, mix, registers, blocks, memory regions) is still current for the three
> windows, with the limits given in [Scope](#scope-what-the-windows-do-not-see).

Measured with the M3a block interpreter (src/core/cpu) on the three bench windows: the STATS=1 PC build loads each
scene's state (MKDS 2150, NSMB 3390, Platinum 19049) and runs to the window's end (309-310 frames, the bench windows
plus about 10 frames), `cpustats=` writes the counters, `python3 tools/cpu/m3_report.py` makes the tables. Guest
instruction counts are exact (deterministic runs; they match NooDS's split-build counts in docs/BENCH.md within 0.4%).
Host instruction counts come from the arm-qemu bench `m3a-block2` (docs/BENCH.md). The JIT projection uses the
emission costs of DESIGN.md 2.1. Every number here is an instruction count: the report has no cache misses or model ms
(see [Scope](#scope-what-the-windows-do-not-see)). How to reproduce it: [Reproducing](#reproducing-this-report).

## Headline numbers

- Guest instructions per frame: MKDS 192.7K ARM9 + 43.2K ARM7, NSMB 133.3K + 35.6K, Platinum 164.7K + 23.9K.
- Halted share: ARM9 50.5% (MKDS), 66.5% (NSMB), 49.5% (Platinum); ARM7 71-84%.
- Thumb: under 1% of executed instructions except Platinum's ARM9 (19.3%).
- Mix (ARM9): ALU 37-50%, loads 17-25%, stores 7-10%, LDM/STM 4-10%, B 9.6-17.9%, BL 2-3%, BX/indirect 1.4-4.4%;
  6-9% of instructions fail their condition (ARM7 11-13%).
- Registers: r0, r1, r2, r4, r14, r3, r5 are the top 7 in ARM code (64.3% of register references, PC excluded from the
  pinned set); in Thumb r0, r1, r5, r14, r2, r4, r3 (71.5%). sp (r13) is 8th-10th. The design's initial set
  {r0-r5, sp} covers r0-r5 but not lr; lr is referenced more than r3/r5 in Thumb and than sp in both.
- Blocks: 4.0-7.2 instructions run per block entry (ARM9), 5.7-6.0 (ARM7); static blocks average 6.3-12.5 records;
  72-80% of block entries come through a cached direct link; 0.15-1.5% of ARM9 entries hit the 64-instruction cap.
- Memory: ARM9 loads 34-63K and stores 19-35K per frame; DTCM takes 34-51% of them, main RAM 42-50%, ITCM 2.5-3.4%,
  I/O 3.6-12.9% (Platinum 11.3K I/O accesses per frame). The ARM7 works in its WRAM (93-95% of its accesses).
- Indirect branches: ARM9 3.6K (NSMB) to 10.7K (Platinum) per frame, ARM7 1.1-2.0K.
- Self-modifying code: 0 blocks invalidated in the three windows, because the windows were chosen to skip the overlay
  loads; this says nothing about boot or level loads (from boot, CPU-M4-PLAN.md found block-cache flushes and many
  slow stores: see [Scope](#scope-what-the-windows-do-not-see)). 13-22 ARM9 and about 3 ARM7 blocks decoded per frame
  (new entry points after IRQ returns and flushes).
- Interleave: the ARM7 runs 1.9-2.6 instructions per batch while both CPUs are awake, the ARM9 6.5-8.8. The driver
  loops that start the batches (`interp_run_nds` + `interp_run_single`) cost 0.53-1.00M host instructions per frame,
  part of the interpreter's 48.6-62.7 host per guest.
- Interpreter gate "<= 60 host per guest" (docs/BENCH.md, M3a): **MKDS 53.2 pass, NSMB 48.6 pass, Platinum 62.7
  fail**. Platinum's interp bucket includes the slow-path glue for its 11.3K I/O accesses per frame, the HLE BIOS
  functions and the drivers.
- JIT projection with DESIGN 2.1's fast-path costs: 5.5-6.6 host per guest on the ARM9 and 5.2-5.3 on the ARM7 with 7
  pinned registers (table below). Against the M4 target of 8: **pass** on all six CPUs. Against the M6 target of 5.7:
  **ARM9 fails on MKDS (6.64) and Platinum (6.51)**, passes on NSMB (5.50); the ARM7 passes on all three (5.19-5.33).
  (Superseded: M4 measured more, see [Outcome](#outcome-what-m4-measured).)

## Glossary

- **record**: one decoded guest instruction in the block interpreter (32 bytes, one cache line); every Thumb halfword
  is one record.
- **block**: the records from an entry point to the next branch, at most 64 and never crossing a 4 KB page.
- **block entry**: each time execution starts a block, through a link or a lookup (`blocks_entered`).
- **linked**: the share of block entries that followed the previous block's cached direct link instead of a hash
  lookup (`links_followed / blocks_entered`).
- **batch**: one run of one CPU between two returns to the driver loop that interleaves the CPUs (as NooDS's
  `runCoreNds` does); any slow path ends a batch. "insns/batch" is guest instructions per batch.
- **halted**: the share of the frame's **cycles** (560,190 ARM9 cycles per frame) in which the CPU ran no instruction
  (`1 - cycles_run / frame cycles`), not a share of instructions.
- **host per guest**: host (ARM926) instructions executed per guest instruction, from the arm-qemu bench.

## Tables

| game | CPU | guest insns/frame | Thumb | batches/frame | insns/batch | halted | blocks entered/frame | insns/block entry | linked | decoded blocks/frame | invalidated blocks/frame |
|---|---|---|---|---|---|---|---|---|---|---|---|
| mkds | ARM9 | 192679 | 0.9% | 28321 | 6.8 | 50.5% | 27945 | 6.9 | 75% | 13.5 | 0.00 |
| mkds | ARM7 | 43160 | 0.4% | 21581 | 2.0 | 71.4% | 7490 | 5.8 | 73% | 3.1 | 0.00 |
| nsmb | ARM9 | 133298 | 0.0% | 15082 | 8.8 | 66.5% | 18394 | 7.2 | 80% | 12.7 | 0.00 |
| nsmb | ARM7 | 35607 | 0.4% | 13691 | 2.6 | 75.9% | 5977 | 6.0 | 73% | 2.9 | 0.00 |
| platinum | ARM9 | 164743 | 19.3% | 25164 | 6.5 | 49.5% | 41069 | 4.0 | 72% | 21.6 | 0.00 |
| platinum | ARM7 | 23909 | 0.6% | 12626 | 1.9 | 83.7% | 4201 | 5.7 | 73% | 2.7 | 0.00 |

Instruction mix (share of executed guest instructions; cond-failed counted in their class and apart):

| game | CPU | ALU | MUL | LDR | STR | LDM | STM | B | BL | BX/BLX | other | cond failed |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| mkds | ARM9 | 39.1 | 2.6 | 24.6 | 10.3 | 3.8 | 2.3 | 9.6 | 2.6 | 4.0 | 1.0 | 6.9% |
| mkds | ARM7 | 52.2 | 1.4 | 17.0 | 3.7 | 1.7 | 1.6 | 11.1 | 4.0 | 5.9 | 1.4 | 12.8% |
| nsmb | ARM9 | 49.5 | 1.4 | 20.6 | 8.6 | 2.5 | 1.8 | 11.6 | 2.1 | 1.4 | 0.5 | 9.2% |
| nsmb | ARM7 | 51.1 | 1.5 | 17.9 | 4.5 | 1.9 | 1.8 | 10.8 | 3.8 | 5.1 | 1.6 | 11.2% |
| platinum | ARM9 | 37.2 | 0.3 | 17.4 | 7.2 | 5.5 | 4.2 | 17.9 | 3.1 | 4.4 | 2.7 | 5.6% |
| platinum | ARM7 | 50.8 | 1.9 | 17.7 | 4.7 | 1.6 | 1.6 | 11.8 | 3.6 | 4.7 | 1.6 | 11.1% |

Execution-weighted register references (an instruction reading or writing a register counts once for it), share of all references, both CPUs of the three windows summed, per instruction set:

- ARM: r0 18.3%, r15 13.5%, r1 13.0%, r2 8.6%, r4 6.7%, r14 6.6%, r3 5.7%, r5 5.4%, r13 4.9%, r12 4.5%; top 7 (excluding pc) cover 64.3%
- THUMB: r0 17.5%, r15 16.6%, r1 11.9%, r5 9.4%, r14 8.8%, r2 8.4%, r4 8.0%, r3 7.4%, r6 5.5%, r13 5.3%; top 7 (excluding pc) cover 71.5%

Per game, ARM9 ARM-state top 8: mkds: r0, r1, r2, r4, r14, r13, r5, r3; nsmb: r0, r2, r1, r3, r4, r5, r14, r13; platinum: r0, r1, r2, r12, r3, r14, r4, r13

Block lengths (static records of the blocks entered, weighted by entries):

| game | CPU | mean | p50 | p90 | share of entries at the 64 cap |
|---|---|---|---|---|---|
| mkds | ARM9 | 10.2 | 5 | 25 | 1.54% |
| mkds | ARM7 | 8.2 | 6 | 17 | 0.00% |
| nsmb | ARM9 | 12.5 | 8 | 26 | 1.12% |
| nsmb | ARM7 | 8.7 | 6 | 19 | 0.00% |
| platinum | ARM9 | 6.3 | 4 | 15 | 0.15% |
| platinum | ARM7 | 8.5 | 5 | 19 | 0.00% |

Loads and stores per frame by region (address top byte; DTCM by host address). Top byte 0x00 (ARM9 ITCM low mirror,
ARM7 BIOS) had no accesses in any window and is left out: the games use ITCM at 0x01xxxxxx and the BIOS is HLE.

| game | CPU | loads | stores | ITCM | main RAM | DTCM | WRAM | I/O | palette | VRAM | OAM | BIOS9/high | indirect branches |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| mkds | ARM9 | 63076 | 33594 | 3198 | 41335 | 46714 | 0 | 5421 | 0 | 0 | 0 | 0 | 6873 |
| mkds | ARM7 | 9808 | 4548 | 0 | 138 | 0 | 13621 | 596 | 0 | 0 | 0 | 0 | 2006 |
| nsmb | ARM9 | 34126 | 18942 | 1830 | 22253 | 26875 | 0 | 1934 | 48 | 126 | 0 | 0 | 3633 |
| nsmb | ARM7 | 8789 | 4127 | 0 | 88 | 0 | 12209 | 619 | 0 | 0 | 0 | 0 | 1601 |
| platinum | ARM9 | 52924 | 34975 | 2211 | 44337 | 29554 | 0 | 11304 | 0 | 0 | 494 | 0 | 10700 |
| platinum | ARM7 | 5675 | 2594 | 0 | 46 | 0 | 7790 | 433 | 0 | 0 | 0 | 0 | 1064 |

JIT projection with DESIGN.md 2.1's fast-path emission costs (host instructions per guest instruction):

| game | CPU | class costs | + operands outside 7 pinned registers | + 2 per live-flag check and slow call | total |
|---|---|---|---|---|---|
| mkds | ARM9 | 5.96 | 0.41 | 0.27 | 6.64 |
| mkds | ARM7 | 4.58 | 0.29 | 0.32 | 5.19 |
| nsmb | ARM9 | 4.77 | 0.49 | 0.24 | 5.50 |
| nsmb | ARM7 | 4.71 | 0.30 | 0.31 | 5.33 |
| platinum | ARM9 | 5.75 | 0.28 | 0.48 | 6.51 |
| platinum | ARM7 | 4.66 | 0.29 | 0.32 | 5.27 |

Projection notes: class costs are DESIGN 2.1's fast paths (ALU/multiply/DSP 1, LDR 10, STR 11, LDRD/STRD 12, LDM/STM
6 + 4 registers, B/BL 3, BX/indirect 14, MRC 2, MSR/SWI 40, MCR 60); every literal load is costed as a RAM load (10),
so PC-relative folding (1-2) would lower the load share; "+operands" adds one LDR or STR per reference to a register
outside the 7 most-used of that game/CPU; "+2" adds the flag-live check cost to half of the B, every BL, every
indirect branch, every SWI, and the slow call of every I/O access. Cycle checks, the lookaside probe (12-16 inside
the indirect cost) and the I/O C calls themselves (40-80 each) are what the M4 measurements must confirm.

## The interpreter's own cost (arm-qemu bench m3a-block2, host instructions per frame)

| scene | interp bucket | host per guest | gate <= 60 | interp_run9 / ARM9 insn | interp_run7 / ARM7 insn | driver loops (interp_run_nds + interp_run_single) |
|---|---|---|---|---|---|---|
| mkds | 12.54M (NooDS 23.81M) | 53.2 (NooDS 101.2) | pass | 44.9 | 56.2 | 1.00M |
| nsmb | 8.20M (NooDS 16.48M) | 48.6 (NooDS 97.7) | pass | 41.5 | 52.5 | 0.53M |
| platinum | 11.83M (NooDS 20.89M) | 62.7 (NooDS 110.5) | **fail** | 52.2 | 59.0 | 0.73M |

Platinum misses the gate because its interp bucket also holds the slow-path glue for 11.3K I/O accesses per frame,
the HLE BIOS functions and the driver loops (docs/BENCH.md, M3a).

## What this means for the JIT (M4)

- Keep: one ARM path with Thumb re-encoded (19% of Platinum's ARM9 code is Thumb; every Thumb halfword maps to one
  record), blocks that never cross a 4 KB page, page + 32-byte-granule invalidation (0 false re-decodes in the windows;
  not tested on overlay loads, and from boot write-slow on code pages works per 16 KB: see Scope),
  block links (72-80% of entries), NooDS-exact records as the JIT's oracle.
- Change the pinned set to {r0, r1, r2, r3, r4, r5, lr} (or r12 for Platinum's ARM9), sp in memory: lr outranks sp in
  both instruction sets, and r12 ranks 4th in Platinum's ARM9 code. Per-mode maps are not worth it: the ARM and Thumb
  top 7 are the same registers.
- The coroutine switch matters more than expected: with NooDS's per-instruction interleave the ARM7 yields every 2
  instructions; at the M3c block slices (DraStic timing) this goes away, so M3c should come before M4's speed gate.
- DTCM is a third of the ARM9's data traffic: the TLB entries for DTCM (DESIGN 2.2) and the DTCM LDM/STM fast path
  (M6) are worth doing early.
- I/O is 11.3K accesses per frame on Platinum: the wake_flags slow path (DESIGN 2.1) needs its cost measured at M4.

## Scope: what the windows do not see

- **Boot and overlay loads.** The three ~300-frame windows were chosen to skip overlay loads, so they see no
  invalidated blocks and no block-cache flushes. Measured from boot (docs/CPU-M4-PLAN.md): 1-4 block-cache flushes
  per game boot (section 6), and on NSMB 19.5M slow stores in 3,700 frames, because write-slow on code pages works
  per 16 KB and a store to data next to code takes the slow path (section 7). The SMC conclusion above holds for
  steady play only. A rerun should add a from-boot run per game beside the windows for SMC, flushes and slow stores.
- **Caches.** Every number in this report is an instruction count. docs/CPU-M4-PLAN.md section 8 found that the
  ARM926's 16 KB I- and D-caches dominate: on MKDS the interpreter ran at CPI 6.8, with 1.4 D-cache and 0.7 I-cache
  misses per guest instruction. The later CPU sections of docs/BENCH.md report model ms and misses, so they are not
  directly comparable with this report. A rerun should add the cache model's D/I misses and model ms per frame beside
  the instruction counts (the qemu plugin settings of BENCH.md: fill=118, write=6, word=6, writeback=60).

## Outcome: what M4 measured

The projection above was 25-42% low. M4's translated code plus its memory stubs, stage-1 code (docs/CPU-M4-PLAN.md
section 10):

| game | M3 projection (ARM9 + ARM7, weighted by guest instructions) | M4 measured | gap |
|---|---|---|---|
| MKDS | 6.37 | 8.1 | +27% |
| NSMB | 5.46 | 6.8 | +25% |
| Platinum | 6.35 | 9.0 | +42% |

Why (docs/CPU-M4-PLAN.md sections 9-10):

- the "flags dead: `subs r12; blmi`" check could not be used, because a slice can end inside any store; so there is
  one PC-writing ALU instruction per check and per ARM9 memory access;
- the state block was not placed below the TLB, so the stubs load the TLB pointer (+1 instruction per access);
- a slice switch costs about 60-70 instructions, not about 12;
- a 256-entry lookaside missed 16-36% of the indirect branches.

This projection used DESIGN.md 2.1's per-class costs, which predate these measurements. That table now has a column
of measured costs ("as built"), and docs/BENCH.md "Predicted and measured" sets the rule for projections that
follow. Measurements: docs/BENCH.md "CPU M4" and "CPU M4 stage 2".

## Reproducing this report

The measurements were taken on a development branch (`m3/cpu`) whose history is not in this repository; `main` starts
at the v1.0 release (`fb6963b`). The M3a interpreter and its counters are still in the tree (`CPU=block`, the
default, and `STATS=1`), so the commands below run on `main`, but later CPU work changes the numbers somewhat.

Inputs (none are in the repository):

- the three ROMs, your own dumps, named as in tools/speed/games.txt: Mario Kart DS (`mkds`), New Super Mario Bros.
  (`nsmb`), Pokemon Platinum (`platinum`);
- the save states at frames 2150 / 3390 / 19049, made by the PC build from tools/speed/games/NAME.keys
  (tools/speed/games.txt describes how);
- for the host-instruction columns: the Ndless toolchain and qemu-arm 10.2.1 built with plugins, with the ARM926
  model plugin (`make -f tools/speed/Makefile plugin`).

Commands (ROM paths as in tools/speed/games.txt, under `$ROMS`, default build/roms):

```
make pc CPU=block STATS=1
H=build/pc/nds4nspire-headless K=tools/speed/games
# the states (from boot; frame numbers are absolute)
$H $ROMS/games/mkds.nds     2151  args=$K/mkds.keys     savestate=2150:mkds.state
$H $ROMS/games/nsmb.nds     3391  args=$K/nsmb.keys     savestate=3390:nsmb.state
$H $ROMS/games/platinum.nds 19050 args=$K/platinum.keys savestate=19049:platinum.state
# the windows
$H $ROMS/games/mkds.nds     2460  args=$K/mkds.keys     loadstate=mkds.state     cpustats=mkds.stats
$H $ROMS/games/nsmb.nds     3700  args=$K/nsmb.keys     loadstate=nsmb.state     cpustats=nsmb.stats
$H $ROMS/games/platinum.nds 19360 args=$K/platinum.keys loadstate=platinum.state cpustats=platinum.stats
python3 tools/cpu/m3_report.py mkds=mkds.stats nsmb=nsmb.stats platinum=platinum.stats
# host instructions (the interpreter's own cost table)
CPU=block ENGINE=core JOBS=3 tools/speed/bench.sh m3a-block2 mkds nsmb platinum
```
