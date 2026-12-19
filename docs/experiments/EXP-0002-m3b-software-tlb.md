---
id: EXP-0002
title: "CPU M3b: software TLB in the block interpreter"
status: partial
area: cpu
date: 2026-11-28
branch: m3/cpu2
result: "Interp bucket MKDS -7.9%, NSMB -10.1%, Platinum -4.5%; DTCM inline check and fewer batch ends measured and not kept"
source: FINDINGS Part 14 ("CPU M3b: the software TLB"); DEVNOTES "CPU track: M3b and M3c" (M3b)
---

## What was asked

Give the block interpreter the JIT's memory layout: one 32-bit TLB entry per 16 KB guest page, `(host - guest) |
flags` (bit0 read-slow, bit1 write-slow, bit2 ignore byte stores), `3` = unfilled, `7` = filled with no host range.
ARM9 2^18 entries (1 MB), ARM7 2^14 (64 KB) below 0x10000000. Exact with NooDS.

## How it was measured

`FUNCS=40 ENGINE=core JOBS=3 tools/speed/bench.sh LABEL mkds nsmb platinum` (qemu-arm -cpu arm926 + the ARM926
plugin, fill=118,write=6,word=6,writeback=60, 299 timed frames), tools/cpu/interp_table.py; counters from the PC
build's `cpustats=`.

## Design kept

- Filled lazily from NooDS's own maps (interp_glue.cpp `tlb_compute`): read-fast iff the four 4 KB read pointers are
  non-null and contiguous; write-fast likewise and only when the range is in a code-tracked array and holds no
  decoded code. Everything else (I/O, palette, OAM, overlapping VRAM, GBA slot, BIOS writes) is slow.
- Coherence hooks: updateMap9/7 -> `blk_on_tlb`; updateVramMaps -> `blk_on_vram_slot` (it writes maps without the
  updateMap hooks); code-page transitions clear the mapping entries; flush/state load clear both tables.
- Host arrays moved to the start of class Memory, each 4 KB aligned (before, ITCM code marked a page shared with
  shared WRAM and DTCM as code, sending their stores slow; found by the tlb suite).
- SMC test removed from the store fast path (write-fast pages have no code): 3-4 instructions per store saved.
- Records 32 bytes and 32-aligned (were 36 bytes from an 8-aligned calloc, every record on two lines); context
  `aligned(32)`.
- On the 64-bit PC build entries hold `(host - membase - guest) | flags` (IP_TLB_REL) so tables stay 4 bytes/entry;
  8-byte entries (2.2 MB) did not fit fe_sound's `--heap-kb 20000` bound.

## Results (interp bucket, host instructions per frame / model ms)

| version | MKDS | NSMB | Platinum | kept |
|---|---|---|---|---|
| baseline bd50072 | 12.61M / 213.3 | 8.25M / 111.2 | 11.89M / 222.2 | - |
| TLB, every slow access ends the batch (m3b-tlb) | 11.57M / 207.2 | 7.39M / 107.3 | 11.24M / 218.8 | yes |
| + batch ends only after a side effect (m3b-tlb2) | 12.14M | 7.70M | 11.85M | reverted |
| TLB + DTCM inline check first (m3b-dtcm, IP_DTCM_INLINE) | 11.99M / 210.5 | 7.61M / 107.8 | 11.67M / 218.1 | no |
| M3b final (TLB + 32-byte aligned records) | 11.61M / 194.4 | 7.42M / 100.1 | 11.35M / 213.3 | yes |

Final vs baseline: -7.9% / -10.1% / -4.5%.

| metric (MKDS / NSMB / Platinum) | baseline | M3b |
|---|---|---|
| bucket D-cache read misses/frame | 376K / 188K / 342K | 330K / 162K / 333K (m3b-tlb alone: 368K / 187K / 358K) |
| I-cache misses | 173K / 81K / 244K | 167K / 79K / 230K |
| host per guest (bucket) | 53.5 / 48.8 / 63.0 | 49.2 / 43.9 / 60.2 |
| ARM9 run loop per ARM9 instr | 44.9 / 41.5 / 52.1 | 38.9 / 36.1 / 46.1 |
| ARM7 per ARM7 instr | 56.2 / 52.5 / 58.9 | 51.4 / 47.2 / 53.8 |

Most of the D-miss cut came from aligning records to lines, not from the TLB.

## Not kept

- **Batch ends only after a side effect** (m3b-tlb2): interp_run_nds did not move (864K on MKDS both ways), so few
  slow accesses were side-effect free; interp_run9 grew 450K (GCC register allocation of the 48 KB computed-goto
  function) and classification cost 15 instructions a call. Reverted (comes back with slice mode, which needs it).
- **DTCM inline check before the TLB**: +0.42M / +0.22M / +0.43M instructions per frame, +1.6 to +2.6 per ARM9 guest
  instruction (the window test costs 4-5 on every access and saves 3 on DTCM hits, 34-51% of them); model ms +1.6% /
  +0.5% / -0.3%. Off in the interpreter; the DTCM window fields stay for the JIT, where the inline check saves a stub
  call.
- **Hash halved to 16K buckets**: cost Platinum 185K instructions a frame in interp_find_slow; ARM went back to 32K
  in M3c-1 (EXP-0003).

## Other numbers

- TLB working set (estimate, not measured): about 260 ARM9 entries = 33 lines of 32 bytes (1 KB of the 16 KB D-cache).
- NSMB from boot to 3700 frames: ARM9 764 fills, 60,139 range clears, 373 code-page scans; slow accesses 16.5M reads +
  19.5M writes; ARM7 107 fills, 367 code scans.
- Heap (ARM): +491,616 B net (TLB +1,114,112; records -491,456; hash -131,072; +32 alignment); PC +852,040 B. ARM
  high-water 16,769,408 B (18 MB limit).

## Pitfalls

- updateVramMaps writes the maps without updateMap9/7: any cache of the maps needs its own hook there.
- Map pointers outside the Memory object (cartridgeGba.getRom) cannot be 32-bit relative entries on PC: left slow.
