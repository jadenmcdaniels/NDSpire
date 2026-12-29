# Raw log: slow stores and display capture

Working notes kept during the audit (December 2026), in the order they were written. Later lines correct earlier ones; **where this log and [`../stores-capture.md`](../stores-capture.md) differ, the write-up is right.**
Base `ccf98d0` (main + PR #54). ms = model ms a frame at 396 MHz; s0 / s1 = link layouts 0 / 1. Names such as p2, fin, f2, f3, mix are prototype versions; the files named here are not in the repository.

```text
## Facts
- applied-now.patch = capture+stores.patch + tool-pgo-keep.patch (pgo_cc.sh: unchanged functions keep their profile)
- base-s0.elf == audit-base's ELF and all-s0.elf == p2-s0's ELF (cmp): my trees reproduce both; seeds 1 built too (17:41)
## Reading (exactness)
- idea 4 FAULT A (read, not yet demonstrated): jit_tpl.c:90-92 (jit_tpl_emit, EXP-0117 templates) widens a block's watched bytes (lit_off/lit_len + gmask) at
  TRANSLATION, blocks_decoded unchanged -> a stored "no block" answer stays though the template now covers the bytes. Fix: a generation bumped there too.
- idea 4 FAULT B (said in its own comment): cs_tab is a static: outlives the context (second core / next game: same host address + equal counts = stale answer). Fix:
  in the context.
- idea 4 other changes of a block's range: interp.c:633/681 only at decode (691 counts it); valid=1 only at 678. OK.
- idea 3: palette family covers 16 MB of 0x05xxxxxx, epoch check only looks at the first address's 4 KB page (a DTCM/ITCM window mapped over another mirror page
  would be missed). Fix: n = 0x1000 (one page), like OAM's 0x800.
- idea 3: registers: st2dHalf == ioWrite9's DEF_IO16/32 table (memory.cpp:1580-1618, 1804-1839), incl. 0x4E/0x56/0x6E = nothing, 0x54 = byte; 32-bit first halfword
  always a known register, so ioWrite9's "unknown at i==0 drops all" never applies.
- idea 1: LCDC addresses do not bump vramWriteGen (memory.cpp:88: < 0x06800000 only), so runs need only the flush + the code-page check.
- idea 2 (cs9_arm.S) read against Memory::write (memory.h:256-281), tlb_compute (interp_glue.cpp:568-597), updateMap9: < 0x04000000 the write map only points into
  ram/wram/instrTcm/dataTcm (all in the object, 4 KB pages), the page's watch byte is read at every store -> dynamic, no stale state. Right by reading.
## p2-s0: the ORIGINAL prototype patch, layout 0, vs audit-base (full windows; finished 17:46; pictures match the PC in all; done hashes equal in all)
acww            299 frames: 66.319 -> 59.858  -6.461 ms
cvdos           299 frames: 37.376 -> 37.591  +0.215 ms
delve           299 frames: 76.629 -> 66.620  -10.009 ms
jamclown        299 frames: 52.169 -> 52.221  +0.052 ms
minecraftds     299 frames: 28.991 -> 29.071  +0.080 ms
mkds-boot       698 frames: 16.751 -> 16.783  +0.032 ms
mkds-menu-L3    299 frames: 11.313 -> 11.242  -0.071 ms
mkds            299 frames: 76.554 -> 76.465  -0.089 ms
mph             299 frames: 47.867 -> 47.710  -0.157 ms
nmap            299 frames: 16.587 -> 16.587  -0.000 ms
nsmb-boot       1198 frames: 28.043 -> 27.933  -0.111 ms
nsmb-intro      299 frames: 76.924 -> 75.134  -1.790 ms
nsmb-intro2     299 frames: 42.414 -> 42.201  -0.213 ms
nsmb-map        299 frames: 74.087 -> 72.490  -1.597 ms
nsmb            299 frames: 22.303 -> 22.196  -0.106 ms
plat-bag        299 frames: 8.068 -> 8.051  -0.017 ms
plat-door       499 frames: 13.716 -> 13.708  -0.008 ms
plat-walk-long  1184 frames: 16.470 -> 16.408  -0.062 ms
platinum-boot   1198 frames: 12.978 -> 13.011  +0.033 ms
platinum        299 frames: 22.117 -> 22.080  -0.037 ms
rockwrestler    99 frames: 127.280 -> 126.171  -1.108 ms
sm64ds          299 frames: 38.963 -> 38.916  -0.047 ms
speedtrap       299 frames: 36.140 -> 36.129  -0.011 ms
spirits_ds      299 frames: 12.041 -> 12.075  +0.033 ms
traffic_escape  299 frames: 14.424 -> 13.452  -0.972 ms
zeldaph         299 frames: 109.797 -> 94.061  -15.736 ms
- the prototype patch is incomplete for a product: `jitst9=` not wired in headless_main.c; .cpuext missing in cold_tail_tns.ld + pgo/hot_tns.ld (calculator link);
  jit_fuzz.mk lacks cs9_arm.o's dependency on jit_offsets.h; jit.c + gpu.cpp need their profile retrained (PGO_KEEP is an audit tool).
- variants of one ELF without moving an address: off.py (v0 = all ideas off, v1..v4 = only idea n), cpu/elf/v*.elf
- suites on t/fin: jit_tpl,jit_smc,code_invalidate,block_interp: 336855 checks, 0 failed
- new suite tests/suites/capture (in t/fin): captureLine vs scanline256Capture, 24000 random lines, host + ARM: 0 differ (17690 in runs: A 4703, B 4408, blended
  8579; 1168 on watched pages; 78 DTCM windows)
- FAULT A DEMONSTRATED: new test answers() in tests/suites/jit_tpl/jit_tpl.c: without jit_tpl.c's cs_gen++ the template is KEPT in 19 of 231 cases after a word of
  its routine changed (existing suites, incl. jit_tpl words(): pass, do not see it); with the fix: see next line.
  with the fix: kept 0 of 231 (jit_tpl 427 checks, 0 failed)
- new test io_st9() in block_interp.c (jit_mem): 2D regs/palettes/RAM beside code + DTCM moved over each: 0 differ; (served-ratio checks need tuning: the test's own
  code writes eat the 1024-slot thunk table)
- THUNK TABLE: ARM9 thunks at scene end base -> p2: nsmb-boot 410 -> 973 (limit JIT_THK_N 1024!), nsmb-intro 381 -> 583, nsmb-intro2 320 -> 495, acww 493 -> 649,
  delve 648 -> 744. A full table = no more thunks for ANY family (jit.c: nthk >= JIT_THK_N). To check on long runs; fix = cap for the new kinds or a bigger table.
- FAULT C DEMONSTRATED (idea 3): palette family of 16 MB: DTCM moved over 0x05004000 -> 586 of 18000 runs differ in io_st9; with one 4 KB page (fix): 0 differ. RAM
  thunks served 3484/3484, palettes 1393/1393; a 2D thunk serves the engine of its first address only.
- jit_mem on t/fin incl. io_st9: 129301 checks, 0 failed
- slow ARM9 stores by site (dbg2o, thunks off), sites / visits: nsmb-boot RAM beside code 419 sites, 246 of them <= 7 visits (439 of 183,657 visits); 2D regs 147
  sites, 138 <= 7; acww 2D regs 300 sites (30 sites = 734,224 visits), palettes 26 sites (10 = 325,184); delve "watched" RAM: 4 sites = 710,747 visits (idea 4). ->
  build a thunk only at a site's 8th slow store.
- slow ARM9 stores a frame, thunks off -> on (win.sh, bench windows): acww 2D regs 861 -> 0, palettes 386 -> 0, RAM beside code 92 -> 0; nsmb-map RAM 1215 -> 2; nsmb
  RAM 21 -> 0, 2D 9 -> 0; mkds 2D 12 -> 0; speedtrap 2D 12 -> 2; spirits_ds 2D 12 -> 0; delve watched RAM 550 (idea 4's), 2D 10 -> 4; traffic_escape watched RAM 21
  (idea 4's). Left "other io": acww 119, mkds 60, traffic_escape 39, nsmb 38.
- long sessions from power-on, base vs f2 (hashes all=/audio= equal): nsmb-map 5100 (with fin), acww 6000. (A 'Bus error' of acww fin-s0 was my cp over a mapped ELF;
  rerun fine. mk.sh now replaces atomically.)
- id2.sh (bench window from the saved state, every frame hash + sound + state file) base vs f2: acww both screens: 310 frames same, state same. All scenes x {both,
  top} chained behind longq -> cpu/id2.log
## Slow load/store path left with the patch in (p2-s0, ms a frame, slow.py)
scene            c_mem    g_rw Mem::rw  fallbk     io9     io7  jit_io    code c_block stub_io  jit_tk     rom   c_sys   total
zeldaph          0.060   0.053   0.002   0.012   0.052   0.000   0.014   0.000   0.459   0.312   0.533   0.000   0.090   1.586
delve            1.016   0.993   0.610   0.353   0.806   0.049   0.114   2.562   0.004   0.791   1.060   0.000   0.940   9.298
acww             0.468   0.485   0.040   0.138   0.360   0.001   0.051   0.000   0.078   0.537   0.400   0.384   0.172   3.114
nsmb-map         0.053   0.065   0.091   0.098   0.042   0.000   0.003   0.000   0.132   0.281   0.395   0.000   0.027   1.188
nsmb-intro       0.141   0.286   0.244   0.197   0.241   0.000   0.004   0.001   0.371   0.426   0.574   0.000   0.027   2.513
nsmb             0.107   0.134   0.162   0.161   0.164   0.000   0.009   0.000   0.079   0.097   0.133   0.000   0.027   1.073
mkds             0.114   0.122   0.215   0.137   0.193   0.000   0.025   0.000   0.012   0.243   0.305   0.000   0.064   1.430
platinum         0.057   0.064   0.018   0.015   0.049   0.000   0.010   0.005   0.024   0.066   0.074   0.052   0.013   0.447
traffic_escape   0.199   0.204   0.000   0.032   0.045   0.041   0.099   0.174   0.053   0.121   0.082   0.125   0.084   1.258
rockwrestler    18.942  13.512   0.000   1.607   0.003   5.172   7.869   0.000   0.024   7.680   5.731   0.000   0.000  60.539
nsmb-intro2      0.080   0.083   0.188   0.142   0.138   0.000   0.004   0.003   0.134   0.225   0.295   0.000   0.027   1.320
mkds-menu-L3     0.097   0.096   0.121   0.107   0.067   0.000   0.018   0.000   0.001   0.042   0.069   0.007   0.100   0.725
spirits_ds       0.143   0.121   0.292   0.204   0.020   0.047   0.129   0.155   0.000   0.035   0.024   0.000   0.160   1.330
speedtrap        0.170   0.146   0.730   0.208   0.027   0.054   0.126   0.012   0.002   0.040   0.035   0.000   0.218   1.767
cvdos            0.127   0.284   0.760   0.042   0.039   0.004   0.103   0.366   0.415   1.851   2.109   0.004   0.404   6.506
plat-walk-long   0.059   0.066   0.019   0.015   0.050   0.000   0.010   0.005   0.023   0.071   0.078   0.059   0.014   0.468
plat-bag         0.175   0.154   0.106   0.038   0.098   0.001   0.030   0.013   0.004   0.106   0.053   0.228   0.030   1.037
plat-door        0.029   0.040   0.019   0.009   0.032   0.000   0.006   0.004   0.023   0.046   0.062   0.006   0.007   0.283
nmap             0.069   1.278   0.000   0.504   0.849   0.018   0.024   0.078   0.000   0.683   0.640   0.000   1.017   5.160
minecraftds      0.110   0.097   0.091   0.103   0.015   0.014   0.021   0.064   0.003   1.182   1.480   0.000   0.035   3.215
mph              0.395   0.307   0.081   0.037   0.116   0.000   0.008   0.000   0.013   0.005   0.007   0.177   0.007   1.152
sm64ds           0.282   0.308   0.046   0.061   0.043   0.014   0.140   0.000   0.403   0.174   0.231   0.000   0.114   1.817
jamclown         0.047   0.050   0.000   0.012   0.018   0.015   0.016   0.010   0.033   0.028   0.047   0.000   0.044   0.321
mkds-boot        0.403   0.325   0.069   0.122   0.062   0.121   0.138   0.072   0.012   0.132   0.117   0.129   1.479   3.179
nsmb-boot        0.174   0.151   0.155   0.135   0.116   0.030   0.037   0.008   0.083   0.174   0.182   0.093   0.038   1.376
platinum-boot    0.801   0.622   0.025   0.176   0.042   0.320   0.345   0.048   0.014   0.072   0.038   0.170   0.009   2.682
- addresses behind the slow accesses left (iokeys.py on jp/, base program, a frame): rockwrestler ARM7 sth 0x4000180 (IPCSYNC) 17,683 (= the 60 ms); delve sth ITCM
  beside code 552 (idea 4's), traffic_escape 21; acww: palettes 387 + 2D 864 (covered), then ldw 4001000 43, ldh 40000d2 38, sth 40000d2 19, 4000204 ld 16 + st 16,
  card regs ~8 x 10; nsmb pal words 48 (covered), ldw 4000000 21, ldh 400000c 9; mkds TM1CNT 15+5, DISP3DCNT 5+5; cvdos ARM7 stw 03xxxxxx 115, OAM WORD stores 61
  (OAM family is halfword only). One slow access = ~1900 cycles (acww: 1339 stores = 6.46 ms).
- Memory::read/write + fallback in speedtrap/cvdos/nsmb/mkds/spirits_ds is mostly DMA (few slow CPU accesses there): see w4's dma_copy.cpp (earlier, unmeasured)
- 18:13:21 layout 1, first patch build (fin = fixes without the 8th-visit rule) vs base-s1: zeldaph -16.22, delve -9.81, acww -6.71, nsmb-map -1.66, nsmb-intro
  -1.89, nsmb -0.13, mkds -0.21; hashes same
- EXP-0005 (stage2-fixup.md:93-110) measured "filter stores to write-slow pages by the 4 KB byte + 32-byte granules" and DROPPED it: 21 a frame NSMB, 0
  MKDS/Platinum, "~100 host instructions a slow store". No longer holds: nsmb-map 1216, nsmb-intro 1188+30, nsmb-intro2 192, acww 86, plat-walk 58 a frame, and a
  slow store costs ~1900 cycles in the JIT build.
- 18:19:21 long sessions base vs f2 same hashes: nsmb-map 5100, acww 6000 (longq, second time)
- LEAD measured by count (dbg2): ARM7 stores to its own WRAM not served by stub7_cw thunks: sm64ds 84 single stores a frame, 99% because the store is one of its
  block's last two instructions (jit.c jit_cwthunk_try's `!(s->tk & 2)`), none in 256 bytes with code; cvdos 19 a frame same reason (+ STMs: c_block 0.40 ms sm64ds,
  0.42 cvdos). Fix idea: test the pipeline words' addresses instead of refusing.
- 18:21:03 DMA word loop cost today (Dma::transfer + Memory::write/fallback/onVideoWrite, ms a frame, audit-base; part of it is CPU's own): speedtrap 1.85, cvdos
  1.72, spirits_ds 0.84, nsmb-intro 0.82, mkds 0.70, nsmb 0.63, mkds-menu 0.37. Transfers a frame (PC count): RAM->OAM 512 words nsmb/mkds/menu, 1024 halfwords
  speedtrap/spirits_ds; RAM->VRAM 2220 words speedtrap, 1562 w + 2048 hw cvdos; DMAFILL->RAM 339 w mkds; HBlank 192 hw to BG1HOFS nsmb; card->RAM 207 x 1 word mph.
  EXP-0038 step 2 left this out as '< 1%'.
- 18:22:55 RE Deadly Silence boot (PC count, 3600 frames from power-on, not in the bench): a frame: RAM stores beside code 18, palettes 0.5, captures 1 in all,
  watched-page stores 0.1; DMA RAM->VRAM 1650 halfwords, ->OAM 442 words, card->RAM 154 single words
- FINDING mph (Metroid Prime Hunters film, frames 2400-2699): engine A in display mode 2 (shows LCDC bank 0/1), CPU writes the OTHER banks: 53,241 slow stw in 310
  frames (172 a frame), 26,255 of them (85 a frame) while 2D lines are due -> each flushes the late lines (memory.cpp:86 onVideoWrite, interp_glue.cpp:591
  tlb_compute g2dDue guard); 0 of them to the shown bank (t/cnt vrmode count). LCDC banks are only read by 2D in mode 2 (bank = DISPCNT bits 18-19).
- OVERLAP with 2d/p9.patch (the 2D prototype): it has its own Gpu::captureLine (r3dx_g2dl.cpp, source A only): zeldaph's capture gain is NOT additive. p9 replaces
  Memory::write's hook onVideoWrite by g2dVideoWrite(core, address, value, how) (per engine, same value, backdrop segments): idea 3's palette functions (stPalHalf)
  must call that instead of g2dFlushAll when both are in. Register thunks call the Gpu2D writers: fine. mph (mode 2 film) is theirs: -25.7 ms.
- 18:26:43 t/mix = final patch + 2d/p9.patch merged by hand (5 trivial conflicts: 3 linker scripts, gpu.cpp, gpu.h; p9's g2d_cap555 kernel in my captureLine,
  stPalHalf through g2dVideoWrite): builds; runs p9-s0 vs mix-s0 queued
- 18:29:06 id2 results so far with f2 (final patch before code_store.c's simplification): all 26 scenes with BOTH screens: every frame, sound and the 5.5 MB state
  file equal; top-only pass nearly done (id2.log)
- code_store.c simplified (f3): the pipeline test by page offsets (no map lookup, epoch, stored pcs): 448 B instead of 716. f3 = THE FINAL PROGRAM
  (cpu/elf/f3-s0/s1); w0..w4 = its variants; dma-s0/s1 = f3 + dma_copy; mix-s0 = f3 + 2d p9
- 18:30:48 id2 finished: all 26 scenes x {both, top}: every frame, sound, state file equal (base vs f2). New random test beside() in code_invalidate.c (jit_smc +
  code_invalidate): 1 (PC) / 2 (ARM) of 11,207 runs differ from NooDS, THE SAME with the original interp_code_write = a deviation of the BASE; looking
```
