# CPU M3 report: the block interpreter's measurements and the JIT projection

Measured with the M3a block interpreter (src/core/cpu, branch m3/cpu) on the three bench windows: the STATS=1 PC build
loads each scene's state (MKDS 2150, NSMB 3390, Platinum 19049) and runs to the window's end (309-310 frames, the bench
windows plus about 10 frames), `cpustats=` writes the counters, `python3 tools/cpu/m3_report.py` makes the tables.
Guest instruction counts are exact (deterministic runs; they match NooDS's split-build counts in docs/BENCH.md within
0.4%). Host instruction counts come from the arm-qemu bench `m3a-block2` (docs/BENCH.md). The JIT projection uses the
emission costs of DESIGN.md 2.1.

## Headline numbers

- Guest instructions per frame: MKDS 192.7K ARM9 + 43.2K ARM7, NSMB 133.3K + 35.6K, Platinum 164.7K + 23.9K.
- Halted share: ARM9 50.5% (MKDS), 66.5% (NSMB), 49.5% (Platinum); ARM7 71-84%.
- Thumb: under 1% of executed instructions except Platinum's ARM9 (19.3%).
- Mix (ARM9): ALU 37-50%, loads 17-25%, stores 7-10%, LDM/STM 4-10%, B 10-18%, BL 2-3%, BX/indirect 1.4-4.4%;
  6-9% of instructions fail their condition (ARM7 11-13%).
- Registers: r0, r1, r2, r4, r14, r3, r5 are the top 7 in ARM code (64.3% of register references, PC excluded from the
  pinned set); in Thumb r0, r1, r5, r14, r2, r4, r3 (71.5%). sp (r13) is 8th-10th. The design's initial set
  {r0-r5, sp} covers r0-r5 but not lr; lr is referenced more than r3/r5 in Thumb and than sp in both.
- Blocks: 4.0-7.2 instructions run per block entry (ARM9), 5.7-6.0 (ARM7); static blocks average 6.3-12.5 records;
  72-80% of block entries come through a cached direct link; 0.15-1.5% of ARM9 entries hit the 64-instruction cap.
- Memory: ARM9 loads 34-63K and stores 19-35K per frame; DTCM takes 34-51% of them, main RAM 42-50%, ITCM 2-3%, I/O
  4-13% (Platinum 11.3K I/O accesses per frame). The ARM7 works in its WRAM (93-95% of its accesses).
- Indirect branches: ARM9 3.6K (NSMB) to 10.7K (Platinum) per frame, ARM7 1.1-2.0K.
- Self-modifying code: 0 blocks invalidated in the three windows (the overlay loads are outside them); 13-22 ARM9 and
  about 3 ARM7 blocks decoded per frame (new entry points after IRQ returns and flushes).
- Interleave: the ARM7 runs 1.9-2.6 instructions per call while both CPUs are awake, the ARM9 6.5-8.8. The batch entry/
  exit and the run-loop copy (0.5-1.0M host instructions per frame) are what keeps the interpreter at 49-63 host per guest.
- JIT projection with DESIGN 2.1's fast-path costs: 5.5-6.6 host per guest on the ARM9 and 5.2-5.3 on the ARM7 with 7
  pinned registers (table below), against the M4 target of 8 and the M6 target of 5.7.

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

Loads and stores per frame by region (address top byte; DTCM by host address):

| game | CPU | loads | stores | ITCM/BIOS7 | ITCM | main RAM | DTCM | WRAM | I/O | palette | VRAM | OAM | BIOS9/high | indirect branches |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| mkds | ARM9 | 63076 | 33594 | 0 | 3198 | 41335 | 46714 | 0 | 5421 | 0 | 0 | 0 | 0 | 6873 |
| mkds | ARM7 | 9808 | 4548 | 0 | 0 | 138 | 0 | 13621 | 596 | 0 | 0 | 0 | 0 | 2006 |
| nsmb | ARM9 | 34126 | 18942 | 0 | 1830 | 22253 | 26875 | 0 | 1934 | 48 | 126 | 0 | 0 | 3633 |
| nsmb | ARM7 | 8789 | 4127 | 0 | 0 | 88 | 0 | 12209 | 619 | 0 | 0 | 0 | 0 | 1601 |
| platinum | ARM9 | 52924 | 34975 | 0 | 2211 | 44337 | 29554 | 0 | 11304 | 0 | 0 | 494 | 0 | 10700 |
| platinum | ARM7 | 5675 | 2594 | 0 | 0 | 46 | 0 | 7790 | 433 | 0 | 0 | 0 | 0 | 1064 |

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

| scene | interp bucket | host per guest | interp_run9 / ARM9 insn | interp_run7 / ARM7 insn | drivers |
|---|---|---|---|---|---|
| mkds | 12.54M (NooDS 23.81M) | 53.2 (NooDS 101.2) | 44.9 | 56.2 | 1.00M |
| nsmb | 8.20M (NooDS 16.48M) | 48.6 (NooDS 97.7) | 41.5 | 52.5 | 0.53M |
| platinum | 11.83M (NooDS 20.89M) | 62.7 (NooDS 110.5) | 52.2 | 59.0 | 0.73M |

## What this means for the JIT (M4)

- Keep: one ARM path with Thumb re-encoded (19% of Platinum's ARM9 code is Thumb; every Thumb halfword maps to one
  record), blocks that never cross a 4 KB page, page + 32-byte-granule invalidation (0 false re-decodes in the windows),
  block links (72-80% of entries), NooDS-exact records as the JIT's oracle.
- Change the pinned set to {r0, r1, r2, r3, r4, r5, lr} (or r12 for Platinum's ARM9), sp in memory: lr outranks sp in
  both instruction sets, and r12 ranks 4th in Platinum's ARM9 code. Per-mode maps are not worth it: the ARM and Thumb
  top 7 are the same registers.
- The coroutine switch matters more than expected: with NooDS's per-instruction interleave the ARM7 yields every 2
  instructions; at the M3c block slices (DraStic timing) this goes away, so M3c should come before M4's speed gate.
- DTCM is a third of the ARM9's data traffic: the TLB entries for DTCM (DESIGN 2.2) and the DTCM LDM/STM fast path
  (M6) are worth doing early.
- I/O is 11.3K accesses per frame on Platinum: the wake_flags slow path (DESIGN 2.1) needs its cost measured at M4.
