---
id: EXP-0053
title: "On-chip SRAM level 1 probe on a CX II"
status: measured
area: sram
date: 2026-11-30
branch: m7/sram1
result: "every check passed; a cold code fetch from SRAM is 3.51x faster than from SDRAM (about 34 cycles a line, not the model's 29)"
source: "FINDINGS Part 28 (calculator section)"
---

`sram_probe.tns` (level 1 build) run on a CX II with OS 6.4. The first hardware facts of the SRAM track.

- `R ttb a4004000 sram_entry a4000c1a`: the first-level table where OS 6.4 keeps it, the SRAM a writable 1:1 section,
  the program's and heap's megabytes 1:1 sections in 0x100-0x13F, no leftover record of ours or gpSP's.
- `R cp15 control 0005107f domains 00000003 tlb_lockdown 00000000`: MMU, caches, write buffer on; **domain 0 is
  manager** (0b11, no access permission checked; an earlier note said client, corrected); no TLB lockdown. The mover
  copies the section's own AP bits into every subpage, so it is correct either way.
- W: all ten level 1 pages (0xA402B000, 0xA4030000-33000, 0xA4024000-26000, 0xA403D000, 0xA403E000) written, read
  back, put back: 0 words wrong.
- **X**: 256 cold calls of 1 KB: SRAM 8064 ticks, SDRAM 28323: a cold I-cache line fill from SRAM costs 1 / 3.51 of
  one from SDRAM. The model assumed 118 / 29 = 4.07; measured, a fill from SRAM is about 118 / 3.51 = **34 cycles**.
  Every SRAM figure from then on uses 34 (EXP-0054).
- **M**: a program page remapped by the mover fills as fast as SRAM itself (8067 against 8064 ticks; not moved 28338);
  a code word rewritten through the moved page's own address with `jit_write_code`'s sequence runs; the hot stretch
  put back unchanged.
- `restore: the 10 pages hold their bytes from before the run`, `status ok write ok code ok mover ok`.

Seen on screen: a black screen with the OS's pointer moving, the probe drawing nothing, and its file landing in the
documents' root. Both fixed in the level 2 probe (own text screen; file beside it).
