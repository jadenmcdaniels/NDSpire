---
id: EXP-0001
title: "CPU M3a: block interpreter with NooDS decode tables, and the WI-6 Thumb re-encoder acceptance"
status: kept
area: cpu
date: 2026-11-28
branch: m3/cpu
result: "Lockstep 0 divergences on 3 games + 8 homebrew; host instr/frame MKDS -10.3%, NSMB -18.1%, Platinum -13.6% vs the NooDS interpreter"
source: FINDINGS Part 11; DEVNOTES "CPU track: WI-6 and M3a"
---

## What was asked

Replace NooDS's per-instruction interpreter with a block interpreter (decoded records, cached by block) that is
bit-exact with NooDS, and first get the paused WI-6 suite (Thumb -> ARM re-encoder, analyzer) to pass.

## How it was measured

- Lockstep: `build/pc/nds4nspire-headless ROM FRAMES args=KEYS cpu=block lockstep=1` (CPU=block PC build; NooDS's
  interpreter on a shadow core, every guest instruction compared).
- Bench: `CPU=block ENGINE=core JOBS=3 tools/speed/bench.sh m3a-block2 mkds nsmb platinum` (qemu-arm -cpu arm926 +
  the ARM926 plugin).
- Guest counts: STATS=1 PC build with `cpustats=` (tools/cpu/m3_report.py, docs/CPU-M3-REPORT.md).

## WI-6 acceptance

`make test` first stopped with SIGILL in thumb2arm (exit 132) at halfword 0x2900. Fixed (1,179,648 cases; 73,928
failed after the first fix, 0 at the end):

- qemu-arm -cpu arm926 rejects SBZ fields: Thumb CMP Rd,#imm8 was re-encoded with Rd in bits 15:12 (`0xE3511000`).
  The re-encoder now writes Rd = 0 (src/core/cpu/thumb2arm.c case 1); deviations are listed in thumb2arm.h.
- 0xBFxx is undefined on ARMv5TE (NooDS unkThumb, melonDS T_UNK) but was re-encoded as POP {..,PC}: now THUMB_UNDEF
  (4,608 cases).
- Thumb LDMIA Rb!,{..Rb..} re-encoded with W=0 (13,986 cases).
- Thumb MUL is MULS Rd,Rs,Rd (Rd == Rm is UNPREDICTABLE; NooDS times MUL on Rd).
- Oracle bug: melonDS ROR_REG_S computed C with `1<<(s-1)` for shifts above 32; fixed in the test copy
  (tests/oracle/melonds_arm/ARMInterpreter_ALU.cpp:148), 482 cases.
- Result: 1,179,648 checks, 0 failed, 28 s under qemu-arm; native Thumb 366,966 and ARM 366,966 executions; the guard
  refused 156,672 (SWI 9,216, BKPT 4,608, undefined 142,848).
- Analyzer (src/core/cpu/analyze.c): 32-byte records one-to-one with guest instructions, blocks never cross a 4 KB
  page, BL halves fused, idle-loop detection following melonDS IsIdleLoop rules; analyze_records 262 checks,
  idle_loop 32 checks, 0 failed. A conditional-group rewrite (NOP/unconditional in the shadow of a forward
  conditional branch) was left out to keep records one-to-one.

## Design kept (M3a)

- Decode with NooDS's own tables (tools/cpu/gen_noods_tables.py -> src/core/cpu/noods_tables.h); block_interp checks
  all 4,096 + 1,024 entries against NooDS's member-function pointers.
- One ARM semantic path: Thumb is re-encoded and decoded as ARM, plus NooDS's Thumb differences (register shifts 1
  cycle, NEG clears V, odd BLX suffixes, unkThumb no-ops).
- Flat current-mode register file r[0..15] + r[16] scratch, banks swapped only on mode change; block state owns
  registers/CPSR/PC, NooDS keeps cycles/halted/ime/ie.
- NooDS's interleave of ARM9/ARM7 (runCoreNds), every slow path ends the batch.
- Invalidation by 32-byte granules per 4 KB page by host address, identical rewrites filtered; blocks keyed by
  (pc, Thumb) and validated by host address + map epoch; NooDS's two-word pipeline snapshotted on stores into it
  (0 snapshots in the bench windows).
- Writes to r15 without a flush (OP_WEIRD) are logged no-ops; none seen.

## Results

Lockstep, 0 divergences: MKDS 434,522,322 instructions (to frame 2460), NSMB 774,414,129 (to 3700), Platinum
1,701,459,796 (to 19360); homebrew rockwrestler 459.1M, jamclown 94.8M, delve 345.8M, spirits_ds 231.8M, speedtrap
347.0M, nmap 188.0M, minecraftds 258.4M, traffic_escape 64.1M.

| Scene | host instr/frame (baseline) | M3a | change | interp bucket base -> M3a | host per guest (M3a / NooDS) |
|---|---|---|---|---|---|
| MKDS | 115,590,583 | 103,667,556 | -10.3% | 23.81M -> 12.54M | 53.2 / 101.2 |
| NSMB | 48,608,281 | 39,820,831 | -18.1% | 16.48M -> 8.20M | 48.6 / 97.7 |
| Platinum | 69,169,396 | 59,762,145 | -13.6% | 20.89M -> 11.83M | 62.7 / 110.5 |

Guest instructions per frame (ARM9 + ARM7): MKDS 192,679 + 43,160, NSMB 133,298 + 35,607, Platinum 164,743 + 23,909;
ARM9 halted 50.5% / 66.5% / 49.5%, ARM7 71.4% / 75.9% / 83.7%. The PC build runs about as fast as NooDS (MKDS 8.0 s vs
8.8 s); lockstep is about 4x slower (Platinum to 19360: 133 s).

## Tried along the way (NSMB, host instructions per frame)

| Version | NSMB total | interp bucket | blocks decoded ARM9/ARM7 | kept |
|---|---|---|---|---|
| baseline NooDS | 48,608,281 | 16.48M | - | - |
| page-level invalidation, direct-mapped 16K hash | 44,229,556 | 11.32M + 0.46M driver | 832,673 / 507,355 (140 flushes) | no |
| 32-byte granules, chained 32K hash, links, map epoch, refetch only on block change | 40,043,683 | 7.81M + 0.46M | 13,205 / 2,691 (0 flushes) | yes |
| caches cut to 5.7 MB for an 18 MB ARM heap | see docs/BENCH.md M3a | | 16,565 / 2,691 (1 flush) | yes |

Dropped and why:
- Direct-mapped block hash: thrashed (16x the decodes).
- Setting refetch on every memory-map update: started blocks at arbitrary PCs and filled the cache. Both cost ~3M
  host instructions per NSMB frame in decoding.
- `__builtin_popcount` is a libgcc call on ARMv5 (225K per Platinum frame in LDM/STM): replaced by a precomputed count.

## Pitfalls

- Macro locals shadowing caller names compiled to stores of garbage; now uniquely named.
- melonDS's ARM_InstrTable.h:42 (upstream too) decodes EORS Rd,Rn,Rm,LSR #odd as ROR (4 of 29,603 register-only
  cases); fixed in the oracle copy.
- STATS=1 has its own object directory (build/pc/obj-block-stats).
- ARM7 batches are short (1.9-2.6 instructions per call): batch entry/exit is a large share of the remaining cost.
