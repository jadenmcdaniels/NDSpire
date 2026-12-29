# Raw log: JIT, interpreter fallbacks, translation cost

Working notes kept during the audit (December 2026), in the order they were written. Later lines correct earlier ones; **where this log and [`../jit.md`](../jit.md) differ, the write-up is right.**
Base `ccf98d0` (main + PR #54). ms = model ms a frame at 396 MHz; s0 / s1 = link layouts 0 / 1. Names such as swp, sys4, split, all0 are prototype versions; the files named here are not in the repository.

```text
## Log
- Known limits from docs: copied stub block must not grow (16 spare bytes, EXP-0069); outside block = SDRAM on calc.
- Front cache HAS shipped since EXP-0069 (JIT_LA0_N=128, stub_ind_arm_f0, commit dfc68d7); tables now: la0 128 dm, LA 1024 ARM sets x2 + 128 Thumb sets x2, LA2 4096 dm.
- an earlier JITPROF per-frame counts (cpu/jp/*/out.err; ARM9/ARM7), read with cpu/jpsum.py:
  c-sys: mkds-boot 780/570, delve 551/10, cvdos 171/4, acww 39. c-fallback: nmap 1324, delve 18. c-block: cvdos 60/36, nsmb-intro 45.
  rockwrestler ARM7: 18147 slices/frame, 17682 ended by a store (slow-w, end-shorten, x-resume all 17682).
- Q2 COUNTED (cpu2/keys.py decodes JITPROF sys/fallback keys, per frame): mkds-boot ARM9 SWPB 772 (spinning on a lock) + ARM7 Thumb SWI 568 (number hidden: jit.c
  JPROF_KEY uses w&0xFF for Thumb but the record's word is ARM form 0xEFnn0000 -> always :00 = TOOL BUG);
  delve ARM9 MSR cpsr_fc (mask 9) r1 276 + r0 276; nmap ARM9 STRD 1314 + LDRD 10 (go to interp_run9 = ~900 cycles each); cvdos S_RESERVED 169 (HLE IRQ return); acww
    SWPB 18 + SWP 8; zeldaph SWP 72;
  speedtrap/spirits SWI + MSR ~20-60; other retail scenes < 10. MRC/MCR waits are already translated (0-9).
- Q3 KEY FACT: idle-loop detector (analyze.c an_is_idle_loop -> b->idle) has NO consumer (interp.h:71 says so; grep of src confirms: only tests read it).
  DESIGN.md:236 says idle loops skip to the next event -> never built. EXP-0007:100 noted MKDS ITCM loop 0x01ff9220 not skipped.
  Exactness idea: a loop whose iteration leaves all registers+flags unchanged and reads nothing time-dependent repeats until the slice ends: skip k whole iterations
    = exact.
- Q3 COUNTED (an earlier idle.err from tool-idle-counter.patch, all 23 scenes): strict idle single-block loops, % of guest instructions: rockwrestler ARM9 74.1
  (DISPSTAT polls at 020001a4/b4, 111K iterations/frame), nmap ARM9 16.3 (7.2K insns), platinum-boot ARM7 12.6 (1.3K insns), nsmb-boot ARM7 4.7 (129 insns),
  mkds-boot ARM9 1.6; all other retail scenes <= 1% (acww 0.8 = 0211cbd4, a flag poll 878 it/frame; cvdos 0.9 = 02066820 DMA busy poll 704 it/frame).
  rockwrestler ARM7 loop 0380022c: polls IPCSYNC, jump table, writes IPCSYNC each pass = 17.5K slices a frame (each store ends the slice).
- TOOL TRAP: profile symbol "nds_kspan_room" (linker label, tools/calib/pgo.py:102) is really jit_g_write: 6.0 ms rockwrestler, 0.73 ms acww shown under the wrong name.
- mkds-boot SWPB (772/frame) = the SDK's MI_UncompressLZ8 byte copy loop (at 0214d4fc; also 214d374.., RL and Huffman), NOT a lock. Same 6 words exist in RAM of
  acww, mkds, mph, nsmb, zeldaph (cpu2/swpscan.py) -> each decompressed byte costs ~490 cycles through stub_fallback/jit_c_fallback/jit_sys_mem (heavy frames of
  mkds-boot: 7.9 of 53.9 ms).
  mkds-boot ARM7 SWI = 0x03 WaitByLoop, 568/frame (at 038011a4).
  IDEA A: translate SWP/SWPB inline (TLB fast for both directions, else stub_fallback). Est. -0.8 ms avg mkds-boot, ~-6 ms on its heavy (loading) frames; helps every
    LZ load.
- Q6: mph byte loads come from the game's movie decoder in ITCM (01fff***); stub9_ld8 = 17.3 cycles a call (ann.py): TLB ptr 1, lsr 1, ldr 2.1, and 2 (load-use), bic
  1, add pc 4 (3 + next line), ldrb 3.2, bx 3. ld32 stub 18.4.
- mph multi-block idle loop 02103834+02103884 (ARM9): polls [r4]&1 with loads+ALU only, ~2000 passes/frame, ~20 guest insns each (~6% of its guest instructions);
  single-block rule cannot see it -> need dynamic state-repeat count.
- Q3 my own dynamic counter (PC JITPROF build, exact repeats of block-head state within a slice, no store/sys/volatile read; scratch rep/*.err, script rp.sh; patch
  to be saved as tool-repeat-counter.patch):
  rockwrestler ARM9 318K of 340K insns (106K passes/frame, DISPSTAT poll 04000004, ~18 passes per slice); mph 39.0K of 496K (3900 passes, 02103834); acww 2.6K of
    258K; mkds-boot 1.9K of 70K; nmap 0 (static count was wrong: the loops exit at first test).
- Q3 full: repeats 0 in platinum, plat-*, nsmb*, mkds, mkds-menu, sm64ds, zeldaph, delve, spirits, speedtrap, traffic, minecraftds, jamclown; cvdos 2.1K of 173K
  (1.2%), nsmb-boot 0.8K of 119K. => idle skip: real only for rockwrestler (homebrew, busy-waits VBlank) and mph (~1 ms est.); null for retail otherwise.
- Q4 COUNTED flushes from power-on (audit-base/*/state_run.txt, PC): platinum 19,050 frames: 5 ARM9 flushes, 46,782 blocks / 308,663 recs compiled; mkds 4 (259,911
  recs), acww 5 (326,159), nsmb 2 (161,455), zeldaph/sm64ds/cvdos 1, mph 0. Each = floor(recs / 61,440): cause = interp RECORD table full (interp.c:650,
  blk_maxrecs_jit9 = 61440, interp_glue.cpp:1230), NOT the arena: code at flush ~640 KB of 2048 KB arena. => rebalance (arena 1 MB, more records) = same RAM, ~1.6x
  fewer flushes.
  In bench windows a second flush = gxq_jit_flush (interp_glue.cpp:2282, first geometry recording after the state load): one-off, artefact of loading a state; makes
    35% (platinum) .. 47% (acww) of the window's compiles repeats.
- Q4 compile cost (model, calls counted from jit_compile's first PC): platinum 8.5 compiles/frame = 0.748 ms -> 88 us each; platinum-boot 5.8 = 0.687 -> 118 us; nsmb
  3.0 = 0.483 -> 161 us (~5-6.5K cycles a record). No dominant function (interp_find_slow, jit_emit_block, interp_decode_raw/arm, an_scan, emit_* each 5-10%; CPI
  5-13 = cold code).
- Q4 mkds from power-on (PC JITPROF, cpu2/sess): ARM9 14,918 unique + 13,271 recompiles of the same bytes after a flush (47%); ARENA PEAK 695,136 B of 2,097,152
  (ARM7 194,392 of 524,288); worst frames 1768/1769: 1767+1553 blocks (19.8K+15.4K recs) ~ 250 ms+ hitch.
- Q1 COUNTED hit rates (indsim.py on ind.bin traces, 8 scenes; share of ARM9 ARM-state indirect branches): current front cache dm128: platinum .84 nsmb .66 mkds .57
  nsmb-map .78 cvdos .80 sm64ds .72 acww .66 zeldaph .76; return stack 8 alone: .61-.81; RAS8 + dm128 together: .95-.99. Lookup cost now ~45 (platinum) .. 95 (mkds)
  cycles.
- Q4 sess (power-on): repeats after flush / all ARM9 compiles: mkds 47%, acww 57%, nsmb 34%, cvdos 25%, zeldaph 13%; arena peak 693-737 KB in ALL (2048 KB
  allocated); ARM7 peak 131-194 KB of 512. Worst single frames: acww 3567 blk/29K recs, nsmb 1855/20K, mkds 1767/20K.
- Q1 MEASURED NULL (an earlier in-binary A/B, cpu/w3 bench ras0 vs ras1, 6 scenes, layout 0, whole window): return stack (stub_call push 10 insns + linked return
  exit; stub_ret probe; code read by me, design is right): mkds -0.10, nsmb 0.00, platinum +0.08, nsmb-map +0.48, zeldaph +0.20, acww +0.12 ms. Push ~16-18 cycles on
  every call eats the saved probe misses. Closed.
- Q5: stub_run per turn ~190 cycles (nsmb 1122 turns/frame = 0.55 ms; acww 1513 = 1.19 ms), spread over ~7-8 D-misses (RUNP flag 12.6 cyc, event n 8.8, stack push
  12.3 ...): no hot spot; EXP-0065's mirrors would save ~20 cycles a turn = 0.05-0.1 ms. Low value.
- Q6: ld8 stub at its floor (17.3 cyc; flag-based form = same). Micro: `sub pc, pc, r3, lsl #2` lets the slow branch take the nop's place: -1 word per ld8/lds8 stub,
  -2 words per 16-bit and st32/st16 stub (~39 words = 156 B out of the copied stub block, and fewer line crossings). st8 (mask 6) cannot use it.
- *** Q2 COUNTED from power-on to the scene's end (cpu2/sess, PC JITPROF): ARM9 SWPB: mkds 4,830K (2449 frames), zeldaph 779K, acww 257K, platinum 131K, nsmb 45K,
  mph 21K; ARM7 SWI(3 WaitByLoop): mkds 401K, mph 334K, cvdos 261K. SWPB = SDK LZ decompressor's byte store -> loading time. ~490 cyc each est. => mkds ~6 s of
  calculator time before the race.
- *** PROTOTYPE A (cpu2/swp.patch; emit_swp in jit_emit.c .coldend, JCUT_SWP=2, fuzz class swp): MEASURED layout 0 whole window: mkds-boot 16.751 -> 15.965 (-0.786
  ms), platinum-boot -0.067 (noise); hashes (all=, audio=) identical; helpers 537,713 -> 5,594; jit_fuzz 498,854 checks 0 failed. 67 cold functions moved.
- *** PROTOTYPE C LDRD/STRD (an earlier design ldrd-strd.patch, reviewed + re-applied by me on ccf98d0+swp; swpdbl.elf): MEASURED layout 0: nmap 16.587 -> 10.108
  (-6.479 ms, -39%), minecraftds +0.080 (noise), hashes identical. Homebrew only (GCC/ARM946 STRD, divider 64-bit regs).
- PROTOTYPE B+E added: MSR cpsr_fc (emit_msr_fc, JCUT_MSRFC=4), ARM7 SWI 3 WaitByLoop (emit_wait7 + hle_bios_swi7_wait, JCUT_WAIT7=8). Suites: jit_swi7 (guest
  extended with swi 3, C-case count checked on ARM) + jit_halt 248 checks 0 failed; jit_fuzz 498,854 / 0 (swp 19,926 cases, ldrd_strd 6,473, msr 7,322). STRD in log
  builds now through JS_BLK_SLOW (fuzz3 running). Model runs delve+mkds-boot: r-sys4 (running).
- Q4 platinum session (19,360 frames): 17,672 unique blocks (116,581 recs) but 29,680 recompiles (195,752 recs) after flushes = 63% of all ARM9 compiles. Worst
  frames 1,249 blk / 8.7K rec.
- Memory today: 61,440 rec x 37.5 B + 12,288 blk x 66 B + arena 2048+512 KB = 6,616 KB. Same RAM would hold ~90K rec with arena9 1,088-1,184 KB, arena7 320 KB
  (peaks: 737 / 194 KB).
- *** MEASURED layout 0, whole window, sys4.elf (SWP + LDRD/STRD + MSR fc + SWI3; patch untranslated.patch): mkds-boot 16.751 -> 14.680 (-2.071 ms, -12.4%), delve
  76.629 -> 74.577 (-2.052), nmap 16.587 -> 10.108 (with SWP+dbl build), hashes identical. jit_fuzz after STRD change: 0 failed. TODO: layout 1, warm runs, other
  scenes, states, suites jit_mem/jit_smc/jit_determinism/irq_fast.
- Q4/D COUNTED (PC, power-on, patch AUD_RECS/BLKS; s-61k, s-90k): records 61,440 -> 90,112 (+blocks 15,360): mkds flushes 4 -> 2, recompiles 13,271 -> 6,868 blk;
  acww 6 -> 2, 27,539 -> 7,651; hashes identical; arena peak 990 KB (so arena9 ~1,152 KB + arena7 320 KB = same RAM as today). mkds flushes twice within 12 frames at
  the race start (1757, 1769).
- SWPB bursts (mkds): 716,566 in frames 1688-1719 (22K a frame), 829,556 in 1521-1553, 716,579 in 1484-1516, 622,679 in 995-1016 -> loading time doubled there.
- *** MEASURED mkds-load (own model window, state from the baseline PC build at 1472, frames 1482-1580, 98 frames, layout 0; scenes/mkds-load, run2.sh with
  BD=scenes): 64.103 -> 45.045 ms (-19.059 ms, -30%), hashes identical. 1.546M SWPBs in it -> 478 cycles saved each -> 4.83M from power-on to race = ~5.8 s.
- *** MEASURED mkds-start (state 1674, frames 1684-1790, 106 frames, layout 0): untranslated (sys4): 66.762 -> 49.094 (-17.668 ms), hashes identical.
- *** PROTOTYPE D table split (table-split.patch: records 61,440 -> 86,016, blocks 12,288 -> 14,336, arena9 2048 -> 1152 KB, arena7 512 -> 320 KB; heap highwater
  -131 KB; 0 functions moved): MEASURED mkds-load 64.103 -> 62.371 (-1.732), mkds-start 66.762 -> 64.977 (-1.785); worst frame 1767 302 -> 218 ms, f1759 144 -> <100;
  hashes identical.
- Q4 compile cost by cause (L-split/mkds-start, model.out.causes): translation path 6.3 ms/frame there = I-stall 3.79 (60%), D-stall 1.32, write buffer 0.13: scan ->
  an_decode -> interp_decode -> classify -> emit does not fit the I-cache; every block refetches it. Idea (not built): compile a block together with its direct
  successors in phases (batch).
- Built base1.elf / all1.elf (LAYOUT_SEED=1), all0.elf (untranslated + split; all.patch). Batch R0 (all0, 18 scenes, whole windows) running -> compare with audit-base.
- Q1 more: Thumb table (128x2 sets): platinum 327, acww 604 walks/frame at ~200 cycles; 11 other index hashes: all 313..344 / 585..643 = capacity, not conflicts. 512
  sets would save ~0.05-0.1 ms but EXP-0069 measured the bigger table as a loss. Null.
- Q5 pc-word read in stub_hit (ldr r0,[lr,#-8], 30-48 cycles): nsmb 0.045, platinum 0.021, acww 0.100 ms/frame = all a "lazy next_pc" could save. Budget checks: 7.6K
  (nsmb) .. 13.5K (acww) calls a frame x ~11 cycles.
- R0 (all0 whole windows, layout 0) so far: mkds-boot -2.063, nsmb +0.037, platinum +0.072 (band 0.33), hashes same.
- 90K records final (PC, power-on): flushes / recompiled blocks 61K -> 90K: platinum 5 -> 1 / 29,680 -> 4,696; mkds 4 -> 2 / 13,271 -> 6,868; acww 6 -> 2 / 27,539 ->
  7,651; nsmb 2 -> 1 / 5,841 -> 2,594; zeldaph 1 -> 1 / 1,642 -> 2,682 (worse). Hashes identical.
- Suites on all.patch: block_interp jit_mem tlb irq_fast jit_cpsr code_invalidate noods_sizes fe_mem 458,658 checks 0 failed; jit_fuzz 498,854 / 0; jit_swi7 +
  jit_halt 248 / 0. Not run: jit_smc, jit_determinism.
```
