# Raw log: sound, DMA, events, card

Working notes kept during the audit (December 2026), in the order they were written. Later lines correct earlier ones; **where this log and [`../sound-dma-events.md`](../sound-dma-events.md) differ, the write-up is right.**
Base `ccf98d0` (main + PR #54). ms = model ms a frame at 396 MHz; s0 / s1 = link layouts 0 / 1. Names such as P1 to P6, v4 to v6 are prototype versions; the files named here are not in the repository.

```text
Base =  runs/audit-base (ccf98d0, LAYOUT_SEED 0). ms are model ms per frame.
MEASURED = benched, COUNTED = PC counter or profile, ESTIMATED = reasoned.

- The bench log's "audio=" hash covers only the UNTIMED frames before measure=N (headless_main.c:158, 804): the three boot
  scenes print the same f63fd075 over 399 samples. It proves nothing about the timed window. I compare whole PC runs
  without measure= (pcrun.sh, cmp.sh): every frame's picture, all PCM, and a save state after the last frame.
- "sndhle engaged=0" does not mean refused: `engaged` counts SND_Init engages only. why=3 (state trailer) = engaged.
- Inserting a line in a header (spu.h, memory.h) drops the PGO profile of up to 15 modules (line checksums): first bench
  of P1 was spoiled by it (platinum +0.6 ms). Header edits must keep line numbers.

## Counts per frame, base (PC counters, counters.patch + audcnt.h)
- SPU events: 547 in every capture game (nsmb*, mkds*), 546.5 of them with the ARM7 halted; 2-8 in Platinum (spu-late works).
- NSMB 1350 events: 547 SPU, 526 line, 192 H-blank DMA, 36 DMA3; 897 with both CPUs halted. MKDS 1324, 612 both halted.
  nsmb-map 1399, mkds-menu-L3 1129, plat-bag 554 (526 are line events, 231 of 263 lines both halted), platinum 476.
- Lines (of 263) with both CPUs halted: mkds 145, nsmb 175, nsmb-map 69, mkds-menu 231, plat-bag 231, platinum 10,
  nsmb-intro 89, spirits_ds 204, speedtrap 217, traffic_escape 215, jamclown 211, platinum-boot 229.
- Windows: 4.27 a frame of ~128 samples (NSMB, MKDS), 3.2 (Platinum); rewinds ~0.
- Capture games: SOUNDCNT output from channels 1 and 3 (sel 57), both units PCM16 looping, 512 words, TMR 0xFE00.
  platinum-boot: capture at TMR 64489, so captureLocked refused and channels 1/3 were mixed at every sample (496 a frame).
- Silent PCM channels (volume 0) ARE mixed: delve 4594 of 4594 channel-samples, spirits_ds all 4229, speedtrap 326;
  retail 1-3% (ADPCM).
- DMA word by word: RAM -> OAM 512 words a frame (nsmb*, mkds*), DMA3FILL -> RAM 337 words (mkds), RAM -> VRAM 2205 words
  (speedtrap), 309 (spirits_ds), 218 (plat-bag); halfwords RAM -> OAM 512-1024 (homebrew); DMA7 RAM -> WRAM 573 (delve).
- H-blank DMA to a scroll register: 192 a frame in nsmb, nsmb-intro, nsmb-intro2; the value changes on only 3-4 lines.
- Timers: overflow events 0.3-16 a frame, stale ones at most 7.8 (mkds-menu); nothing to gain.
- ADPCM steps in repeated loop laps: Platinum 76%, MKDS 72%, NSMB 12%.
- Card words read by the ARM9 CPU: plat-bag 600, traffic_escape 424, platinum-boot 379, mkds-boot 368, nsmb-boot 304, platinum 114.
- platinum-boot, ARM7 slow I/O: AUXSPICNT 451 reads, AUXSPIDATA 226 reads + 226 writes a frame (save read byte by byte),
  not in any JIO7 family, full C path.

## Prototypes (all switchable in the headless; switches off = old paths)
P1 spudefercap: samples deferred while a capture unit runs (spu_cap.cpp; ARM9 TLB entries of the capture pages unfilled as a
   guard, blk_spu_guard / Spu::capTouch), generalised captureLocked (equal timers at any rate).
P2 dmablock: Dma::blockRun (dma_block.cpp), RAM/WRAM/VRAM/OAM block copies and fills.
P3 spusilentch: PCM channels at volume 0 advanced by arithmetic (chanBatch).
P4 haltlines: quiet lines in one step while both CPUs are halted (gpu_halt.cpp); v2 also passes over H-blank DMAs that write
   the value the scroll register already holds, and runs H-blank DMAs without an event.
P6 AUXSPI thunks for the ARM7 (JIO7_AUX): written, compiled for PC, NOT benched.
Counters with P1: nsmb 1651 defers and 330 guard hits in 309 frames, 161855 of 169042 samples in the quick loop.
P4 lines passed over a frame: mkds 129, mkds-menu 207, plat-bag 215, nsmb 160 (v2), nsmb-intro2 137 (v2).

### MEASURED, run all-on (P1+P2+P3+P4v1; ALL-v3.patch), layout 0, against audit-base
NOT a like-for-like compare: dma gpu interp_glue spu were built WITHOUT their profile in the new build.
mkds 76.554 -> 75.184 (-1.370) | nsmb 22.303 -> 21.455 (-0.847) | nsmb-map 74.087 -> 72.978 (-1.110)
mkds-menu-L3 11.313 -> 10.076 (-1.237) | plat-bag 8.068 -> 7.561 (-0.507) | nsmb-intro 76.924 -> 76.612 (-0.311, in band)
nsmb-intro2 42.414 -> 42.130 (-0.284) | mkds-boot 16.751 -> 16.484 (-0.268, in band) | nsmb-boot 28.043 -> 27.493 (-0.551)
platinum-boot 12.978 -> 12.135 (-0.843) | spirits_ds 12.041 -> 10.753 (-1.288) | speedtrap 36.140 -> 34.537 (-1.603)
jamclown 52.169 -> 51.744 (-0.425, in band)
SLOWER: platinum +0.406, plat-walk-long +0.379, plat-door +0.363, delve +1.064, nmap +0.888, minecraftds +0.665,
traffic_escape +0.345. Instructions there are flat (platinum +0.1%). I SUSPECT the lost profile, not shown yet: needs the
same-binary run with the switches off, or a retrain.
First bench p1-on (15 modules unprofiled) is worthless; do not quote.

## Exactness checks done
- cmp.sh, switches off against on, 21 scenes (all but the 5 held-out): pictures of every frame, all PCM and the end state
  byte-identical, for P1+P2+P3+P4v1 and again with P4v2.
- SPU=check (NooDS's mixer beside it, no deferral in that build): 0 differing in ~6.8M samples over 15 scenes, with the
  generalised captureLocked and P3.
- line_quick extended to halted CPUs (line_quick_halted.test.diff, scratch copy, host only): 7809 runs over 105243 lines,
  296 scroll-table DMA scenarios, 722 comparisons, 0 differing.
- NOT run: spu_mix, ev_switch, gx_dma, snd_shadow_games, any ARM suite, layout 1, a calculator.
- The rework after that (event's own sample deferred too, page range guard, CAP_BACK 8) is NOT checked yet.

## Sound HLE
- Engaged in all retail scenes but two held-out ones: cvdos and sm64ds (why=5, no driver found).
- Why: sndDriverShapeOk wants 34 commands (cmp #0x21). cvdos's driver has 32 (no PREPARE_SEQ / START_PREPARED_SEQ: command
  n >= 2 is today's n + 2; 90 of 116 functions identical to NSMB's), sm64ds's has 30 with several handlers different.
- Cost there, COUNTED: jit7_code + stub7_* 2.1 ms (sm64ds), 1.6 ms (cvdos). Saving ESTIMATED 2-3 ms, not measured
  (would be: nsmb with sndhle=0 against 3).
- The silent HLE reads command 29 as SHARED_WORK without the shape check (hle_arm7.cpp scanList): in those drivers 29 is
  INVALIDATE_BANK / INVALIDATE_WAVE. The finishCommandTag test keeps it from engaging: lost speed, no corruption seen.

## Ideas sized, not built
- Decoded-loop cache for ADPCM: ESTIMATED below 0.1 ms on Platinum after the source compare. Not worth it.
- Line events while the ARM9 runs (88-194 a frame): scanline256 + 355 + schedule ESTIMATED 0.6-1 ms on mkds / nsmb-map; needs
  a sync at every DISPSTAT/VCOUNT read and 2D/3D register write.
- Card word loop in blocks: readRomDataIn 61 instructions a word, 1.62 ms of a 60 ms plat-bag loading frame (COUNTED).

## Checked, nothing to report
- stuck=1 in mkds-boot: transient (gone 10 frames later). Halted loop jumps straight to the next event. Timers. IPC.
- endAt[] is a byte: spubatch above 256 (headless only) would end one-shots at a wrong sample.

## v4 (ALL-v4.patch): rework + P6; checks
- Rework counters (309 frames, CAP_BACK 8): mkds quick loop 161148 of 169042 samples (157069 before), 965 guard hits;
  nsmb-map 163507, mkds-menu 163559; platinum-boot 576533 of 656324.
- v4, switches off against on, same PC binary: 21 of 21 scenes identical (pictures, PCM, end state).
- v4 against the UNTOUCHED baseline PC binary (build/pc): 21 of 21 scenes identical: every picture, all PCM,
  end state byte for byte (v4c.txt, v4d.txt).
## MEASURED, SAME BINARY (v4-np-s0.elf: dma gpu interp_glue spu unprofiled in both), switches off -> all on, first 60 frames
- nsmb 24.486 -> 21.815 (-2.671); platinum 27.612 -> 27.554 (-0.058). So the +0.4 ms on platinum in all-on was the lost
  profile, as suspected (shown for platinum only).
- Retrain of spu gpu dma interp_glue started about 17:42 in the worktree (retrain.log), fixtures linked from an older worktree.
- nsmb split, same binary and 60 frames: P1 alone -1.758, P2 alone -0.217, P4 alone -0.021, P1+P4 -2.445, all -2.671.
  P4 needs P1 in capture games: with an SPU event every 1024 cycles no line (2130) is ever free of other events.
- BUG IN MY P2 (found by reading, not by a test): blockRun took srcAddrCnt 3 ("prohibited") for counting up; Dma::transfer's loop
  leaves the source fixed for 2 and 3. Fix: fixed = srcAddrCnt >= 2. ALL-v4.patch still has it; fixed in v5.
- mkds-menu-L3, same binary, 60 frames: 12.585 -> 10.909 (-1.676)
- same binary, 60 frames: mkds 86.254 -> 82.534 (-3.720); nsmb-map 76.587 -> 72.866 (-3.721). The "off" side here is slower than
  the real baseline (its four modules have no profile), so these overstate the gain over audit-base. Quote only profiled builds.
- v4-np-s0 (four modules WITHOUT profile) against the real audit-base, same first 60 frames: nsmb 23.363 -> 21.815 (-1.548),
  mkds 84.334 -> 82.534 (-1.799), nsmb-map 74.415 -> 72.866 (-1.550), mkds-menu 12.128 -> 10.909 (-1.219),
  platinum 27.116 -> 27.554 (+0.438, all of it the lost profile: same-binary difference is -0.058).
- plat-bag same binary 9.272 -> 8.635 (-0.637).
## PROFILED BUILDS (retrain of spu gpu dma interp_glue ran clean, nopgo empty): v5-s0.elf, v5-s1.elf; clean tree at layout 1:
   base-s1.elf. Patches ALL-v5-source.patch, ALL-v5-with-pgo.patch (P2 mode-3 flaw fixed).
- first 60 frames against audit-base, layout 0: nsmb 23.363 -> 21.388 (-1.974); platinum 27.116 -> 27.353 (+0.237, OUTSIDE its
  0.086 band: must be explained before this is called free of regressions).
- whole window, layout 0, profiled: nsmb 22.303 -> 20.317 (-1.985); platinum 22.117 -> 22.325 (+0.208)
- platinum +0.208 split by function: instructions unchanged (deferRun/outputRun swap places), the ms are spread thin (jit9_code
  +0.065, jit_hle_irq_enter +0.024, ...). Reads as placement; my Spu members grew sizeof(Core), which moves the heap behind it.
  NOT proven: test = keep sizeof(Core), and layout 1.
- v6 (sizeof(Core) as the base's, state in padding; ALL-v6 patches): platinum 22.117 -> 22.335 (+0.218), nsmb -1.982: the Core's size was NOT the cause
- LAYOUT 1: platinum base-s1 22.165 -> v6-s1 22.379 (+0.214); base itself 22.117 / 22.165 at layouts 0 / 1. So the platinum loss is
  REAL and repeatable at both layouts (+0.218 / +0.214), not link-order noise and not sizeof(Core). Cause still open.
- LIKELY CAUSE of platinum +0.21 (moved.py base-s1 -> v6-s1): Spu::runSample shrank 1348 -> 120 bytes in the hot stretch (its per-sample
  code is no longer hot), so what follows slid 1.2 KB; 2107 of 2780 functions changed page offset. Same instructions, other cache sets.
  Test running next: pad runSample back to its old size and time again.
- MEASURED, pads that put the head of the stretch back (runSample +1228, scanline256 +32 bytes): platinum +0.128 (layout 0), +0.143
  (layout 1), was +0.218 / +0.214. So the slide explains about 40% of the loss; the rest is NOT explained yet (still over the band).
- MEASURED, whole stretch put back to within ~30 bytes (deferEvent out, pads): platinum +0.143 / +0.144. So the slide is only 0.07 of the 0.21; the other 0.14 comes
  from somewhere else
- Rest of platinum's +0.144 by function: haltLines called and refused 9.5 times a frame (+0.019; H-blank IRQ on: test it before the
  call), memo_batch_idle +0.013, scanline256 +0.012, deferRun net +0.009, deferEvent +0.007 = 0.06 explained; 0.08 is spread over
  functions whose instructions did not change. Not fixed.
- FINAL = v6pad2-s0/s1.elf = FINAL-all-with-pgo-and-order.patch (source, 4 retrained profiles, link order with pads and deferEvent
  out of the stretch); FINAL-source.patch = source only. Whole-window runs of it follow (full_f0.txt, full_f1.txt, full_b1.txt).
- FINAL, layout 0, whole window, against audit-base: nsmb 22.303 -> 20.293 (-2.009); mkds 76.554 -> 74.096 (-2.457); the rest in full_f0.txt
- FINAL source, PC build, against the untouched baseline binary: see verify.txt (21 scenes: pictures of every frame, PCM, end state).
- FINAL layout 0: mkds-menu-L3 11.313 -> 9.931 (-1.382); nsmb-map 74.087 -> 71.354 (-2.733).
- EXACTNESS OF THE FINAL SOURCE: 21 of 21 scenes identical to the untouched baseline binary (pictures, PCM, end state).
- FINAL layout 0: plat-bag 8.068 -> 7.495 (-0.573); plat-walk-long 16.470 -> 16.608 (+0.138, band 0.077: SLOWER, as platinum).
- SPU=check on the final source: 0 differing in 4.45M samples (platinum-boot, nsmb, mkds, delve, spirits_ds, speedtrap, platinum, mkds-menu).
- FINAL layout 0: plat-door 13.716 -> 13.836 (+0.120, band 0.074: SLOWER); nsmb-intro 76.924 -> 74.430 (-2.494).
- Suites, first try: spu_mix did not LINK (it compiles spu.cpp alone; capAhead / capRun live in spu_cap.cpp). My prototype's defect;
  stubs added at the end of spu.cpp under SPU_UNIT_CORE. Suites restarted.
- FINAL layout 0: nsmb-intro2 42.414 -> 40.320 (-2.094); platinum-boot 12.978 -> 9.759 (-3.219, P1+P4+P6 together: split pending).
- FINAL layout 0: nsmb-boot 28.043 -> 26.140 (-1.903); mkds-boot 16.751 -> 15.414 (-1.337).
- SUITES on the final source (host and arm): line_quick, gx_dma, snd_drv, dl_watch, tlb, jit_io7, irq_memo: 0 failed.
  ev_switch: 1 FAILED on both targets, ev_switch.cpp:107 (ok == 20, got 0): it asks that an H-blank DMA with start delay 0 runs as a
  DMA9_TRANSFER1 EVENT; hblankDma runs it with no event. The next check (the words moved) passes. The test's expectation must change
  if that part ships. spu_mix still running.
- spu_mix on the final source: 71096 checks, 0 failed (host and arm)
- FINAL layout 0: spirits_ds 12.041 -> 10.696 (-1.345); speedtrap 36.140 -> 33.923 (-2.217).
- P6 alone (same binary, whole window): platinum-boot jitio7=127 11.980 -> 255 9.759 (-2.221)
- ev_switch on the CLEAN tree (host): 1703 checks, 0 failed. So the failed check comes from my direct H-blank DMA.
- MEASURED, what the audible HLE saves: nsmb, baseline ELF, sndhle=0 (state handed to the real ARM7 driver, handoffs=1) against 3,
  first 120 frames: 28.514 against 22.771, 5.743 ms a frame. Includes the handoff and the driver's first translation: a warm
  measurement (SHIFT=120) is still to do before it is carried over to cvdos / sm64ds, where the HLE refuses.
- MEASURED warm (SHIFT=120, 60 frames): nsmb sndhle=0 27.234, sndhle=3 21.557: the audible HLE saves 5.677 ms a frame there.
- FINAL layout 0: delve 76.629 -> 76.936 (+0.308, inside its 0.367 band); minecraftds 28.991 -> 28.569 (-0.422).
- FINAL layout 0: traffic_escape 14.424 -> 14.570 (+0.146, band 0.053: SLOWER); nmap 16.587 -> 15.925 (-0.663, band 0.602);
  jamclown 52.169 -> 51.879 (-0.290, in band); platinum 22.117 -> 22.260 (+0.143, band 0.086: SLOWER).
  Slower past the band at layout 0: platinum, plat-walk-long, plat-door, traffic_escape.
- Splits, same binary, one switch off against all on, 60 frames: P2 speedtrap 34.760 -> 33.034 (-1.726); P3 spirits_ds 10.993 -> 10.564
  (-0.429).
- P4 split: plat-bag haltlines=0 8.953 -> 8.507 (-0.445, 60 frames).
- traffic_escape's +0.146 IS a flaw of P4: haltLines is called and refused on nearly every line (its 3D line cannot be passed over),
  26.4K instructions, +0.191 ms. Needs a cheap test before the call, or no second try in a frame after a refusal. Not fixed.
## Report order (draft): 1 capture deferral + halted lines, 2 save-chip thunks, 3 DMA blocks, 4 older sound drivers, 5 silent PCM, 6 awake
   line events (idea), 7 card words (small), bugs / tool traps, checked-nothing list, not done list.
- Layout 1: only the clean tree's half had run (8 scenes). The final build was timed at layout 1 on platinum ONLY (+0.144).
- delve, P3 off against on, same binary, 40 frames: 79.725 -> 79.240 (-0.484); eaten by the H-blank DMA and block paths there.
```
