# Raw log: geometry and the command FIFO

Working notes kept during the audit (December 2026), in the order they were written. Later lines correct earlier ones; **where this log and [`../geometry.md`](../geometry.md) differ, the write-up is right.**
Base `ccf98d0` (main + PR #54). ms = model ms a frame at 396 MHz; s0 / s1 = link layouts 0 / 1. Names such as a2, a5, v1 to v3 are prototype versions; the files named here are not in the repository.

```text
MEASURED = prototype benched on ARM model; COUNTED = PC probe or profile. All prototype runs so far: all= and audio= hashes equal to base.
nopgo.txt stayed empty in every build so far (profile valid).

## F1 PORT ROUTE (NOT ADDRESSED; biggest). Commands written to 0x4000440-0x40005C8 by the CPU.
Path: JIT thunk -> stub_io_x -> jit_tk_w_gxport -> GX_WRITE -> Gpu3D::addEntry (gpu_3d.cpp:80, 3118) -> gxDrainIfNeed -> runCommands[Skip].
COUNTED port entries a frame: cvdos 11897 (all in skip mode), minecraftds 10501, delve 4926, nsmb-intro 710, nmap 605, zeldaph 575, nsmb-map 347,
 sm64ds 313, nsmb 120, traffic_escape 121, jamclown 87, mkds 33, platinum 5. cvdos cost ~184 host insns an entry (addEntry alone 78).
Prototype: thunk writes {value, port offset} to a 63-entry stage (like the GXFIFO word stage gxq); delivered in bulk into the recording or executed
 through replayDlRange. MEASURED base -> geomx=2 (x0 = same binary, switch off):
 cvdos 37.376 -> 25.621 (-11.755, -31%; x0 37.552) | minecraftds 28.991 -> 23.191 (-5.80; x0 29.305) | delve 76.629 -> 74.159 (-2.47; x0 76.692)
 nmap 16.587 -> 16.144 (-0.44; x0 16.827). Hashes equal. TODO: layout 1, whole scene list, savestates, shown=bottom cvdos.
## F2 GXFIFO-MODE DMA ARMED refuses lazyRun AND the display-list cache (NOT PROPERLY DONE). lazyFastOk() gpu_3d.cpp:5425 (!gxArmed()).
COUNTED mode-7 DMA words a frame: jamclown 25837, mkds 25864, zeldaph 22580, traffic_escape 19648: all refused (dlRefuseLazy).
Safe because with the FIFO empty and GXSTAT bit 25 set an armed channel is already scheduled or in transfer; all words go in one run in gxfast=2.
MEASURED geomx=1: zeldaph 109.797 -> 105.833 (-3.96) | traffic_escape 14.424 -> 12.279 (-2.15, -15%; x0 14.626)
 with geomlazy=2: mkds 76.554 -> 75.149 (-1.41) | jamclown 52.169 -> 50.135 (-2.03). (geomlazy=2 WITHOUT it: mkds +3.40, jamclown +4.02.) Hashes equal.
## F3 RECORDING POLICY is stale (NOT PROPERLY DONE). gpu_3d.h LAZY_MIN_CMDS/LAZY_RUN_CMDS, swapBuffers gpu_3d.cpp:2149: tuned before directFast/kernels.
MEASURED same binary geomlazy=0 vs shipped: nsmb-intro 76.924 -> 75.823 (-1.10) | nsmb-intro2 42.414 -> 41.829 (-0.59) | zeldaph 109.797 -> 103.887 (-5.91)
 right choice on: nsmb-map (+1.86 without), platinum (+3.76), acww (+3.59, frames skipped there).
 geomlazy=2: nsmb +0.64, delve +0.35, minecraftds +1.52, sm64ds +0.56, zeldaph +0.23.
Why: zeldaph reads RAM_COUNT once a frame (309 reads, 290 replays): each recording is built mid-frame. nsmb-intro: 30054 of 38934 DMA words fall back
 (lists with MTX_RESTORE/MTX_SCALE are not cacheable). Fallback share: intro 77%, intro2 72%, nsmb-boot 72%, acww 15%, nsmb-map 7%, platinum 0.
Rule to try: do not record when RAM_COUNT rebuilt the last stretch or most DMA words fell back.
NOTE lead corrected: zeldaph skipRun/runCommandsSkip is RECORDED geometry that is then built (skipped=0), not hidden frames.
 cvdos (301 of 309 swaps skipped) and traffic_escape (466 of 467) are hidden (3D on the other screen, shown=top).
## F4 WRITE WATCH is per 4 KB page (NOT PROPERLY DONE): any store in the page drops its lists, two losses in 8 frames retire it (invalidateDlPage 6208).
COUNTED (PC, geomlazy=2, armed allowed) cached words a frame, page watch -> watch of the lists' own bytes and changed values only:
 mkds 9105 -> 17970 of 25864; zeldaph 12185 -> 17726 of 22580 (7441 of them fall back). Stores left alone in 309 frames: mkds 5912, lost 16.
 MEASURED: runs p3 *-x17l2 pending below.
## F5 NORMAL with 2+ lights falls to C++ (NOT PROPERLY DONE): geom_arm.cpp:29 geomNormalSlow -> geom_c_normalCmd.
COUNTED jamclown: all 4659 normals a frame have 2 lights, 152.7 insns each, 3.18 + 0.39 ms. acww: all its lit normals >1 light. mkds/nsmb/zeldaph: 1.
Prototype written (geomx=4), not benched.
## F6 EMPTY DMA TRANSFERS (NOT ADDRESSED): a drain inside a GXFIFO DMA's own delivery triggers the channel again -> Dma::transfer with 0 words.
COUNTED a frame: jamclown 107 of 117, mkds 97.5 of 157, zeldaph 88 of 106, traffic_escape 82 of 88. With geomx=32: 1 / 16 / 0.2 / 1; PC hashes equal.
Not benched on ARM. Harmless otherwise (a second end-of-transfer IRQ at the same cycle).
## Smaller, not prototyped
nsmb-intro: 1334 MTX_RESTORE + 793 MTX_SCALE a frame -> clip matrix rebuilt; restore+scale+matmul+check ~3.6 ms; a per-slot memo ESTIMATED ~0.7 ms.
sm64ds: every DMA list rejected by the cache's allowlist (6504 words a frame).
## Checked, fine
Clip buffers: the ARM clipper's bufA holds 16 vertices; 160M searched quads gave at most 16. No margin, no overflow found.
Watch covers mirrors, both CPUs, DMA (host page based); blk_on_code_write is the only way in; no writer of main RAM found that bypasses it.
Held-out scenes (tools/speed/heldout.txt: cvdos, zeldaph...) must not be tuned for: if F1-F3 are taken up, swap them out of that list.
## Later results (quick runs: q.sh, first 60 frames of the window, same program, switches only)
F4 precise watch: NULL. mkds lazy2 83.716 (page watch) vs 83.647 (precise); platinum 27.606 -> 27.714; plat-walk-long 25.900 -> 26.038; zeldaph 115.675 -> 115.587.
 Twice the cached words, no gain: a cached list only pays where it is culled; the slow stores cost what is won. DROP. (full windows, other layout: p3.res)
zeldaph 60 frames: base 119.684 | geomx=1 115.675 (-4.0) | geomx=1 geomlazy=0 113.534 (-6.15): not recording is best there.
mkds 60 frames: base 84.569 | geomx=1 geomlazy=2 83.716 (-0.85). Full window -1.41.
p3 (watch build, whole windows, its .bss is 6 KB larger so the heap moved): cvdos geomx=19 25.085 (-12.29).
CAUTION: all= hashes only the dumped frames; per-frame proof needs hash=all runs (to do).
## Build a2 (geomx-all2.patch: port stage 2, armed DMA 1, two lights 4, empty transfers 32; no watch), 60 frames, one program
F5 two lights in C (GCC): jamclown 53.227 -> 52.776 (-0.45); only 15 insns a normal fewer (152 -> 137). An asm loop should reach ~95 (ESTIMATED -1.3 ms).
F6 empty transfers: mkds 84.549 -> 84.372 (-0.18), jamclown 53.227 -> 53.042 (-0.19).
F7 (NOT PROPERLY DONE, ESTIMATED) polygons beyond the NEAR/FAR plane: geom_poly (geom_arm.cpp .Lp_out/.Lp_oxl..) rejects in place only for X/Y planes and W >= 0;
 the rest is copied and sent to clipPolygonSlow + clipPolygon, whose outcode scan then rejects it. COUNTED mkds: 417 of 2824 polygons a frame "clipped to
 nothing" (15%), 78 really clipped; about 230 insns each. An in-place all-vertices z + w < -12 test: ESTIMATED -0.35 ms on mkds. nsmb-intro has none (0.1).
COUNTED fates: mkds 6898 vertices transformed, 2645 in a drawn polygon; culled 1245, outside X/Y 152. nsmb-intro 7398 / 3382; culled 2236 of 4432.
 Back faces need the transformed vertices, so nothing earlier is exact (as EXP-0074 says).
## EXACTNESS of F1 (second check: geomx=2 states 8 bytes shorter, one scheduled event fewer; geomx=1 states identical)
Hypothesis: the shipped port path leaves its entries PENDING (fifo.count, gxPending) until count >= pipe+192 or an observer drains; that drain's batchEnd sends the
 GXFIFO interrupt (GXSTAT mode 1) while the V-blank request is pending -> sendInterruptAct schedules a second ARM9_INTERRUPT. Prototype v1 ran everything
 at once and quietly, so nothing was pending at V-blank: one event fewer. v1 is NOT bit-identical in states. FIX (v2): the stage only holds entries; delivery
 appends/executes them but books count, pipe, GXSTAT, queues, gxPending exactly as addEntry (skip mode: as skipRun; drawing: executed entries stay counted by
 gxDone, as the direct loop), drains at the same entry (count 196), never early.
CONFIRMED: v1 (a2.elf) cvdos state DIFFERENT; v2 (a4.elf, geomx-all4.patch) geomx=0 vs 2, 60 frames + state at the end (id.sh, hash=all):
 cvdos, nsmb, mkds: hashes + sound same, state SAME (5528865 / 5535145 / 5993913 bytes). Cause as in the hypothesis (gpu.cpp:947 V-blank request, :954 shouldSwap drains).
 v1 numbers (cvdos 25.621 etc.) are NOT bit-identical; use v2's below.
v2 full windows, layout 0: cvdos 37.465 -> 27.948 (-9.52), minecraftds 29.292 -> 25.551 (-3.74), nmap 16.523 -> 16.059 (-0.46)
v3 (a5.elf, geomx-all5.patch): the drain booked in closed form, no command split. 60 frames: minecraftds 31.107 -> 25.467 (-5.64; v2 27.439), cvdos 28.746 (v2 28.941).
EXACT (id.sh, hash=all, sound, state at the end; a5.elf): geomx=0 vs 2: cvdos, cvdos shown=both, nsmb, mkds (69 frames), minecraftds (460): all same, states same.
 geomx=0 vs 39 (all four prototypes): delve 1060, nmap 160, zeldaph 69, platinum 70, nsmb-intro 69, jamclown 460, acww + sm64ds shown=both 69: all same, states same.
FINAL TIMINGS a5.elf, layout 0, WHOLE window, geomx=0 -> 39 (1 armed DMA + 2 port stage + 4 two lights + 32 empty transfers), one program:
 cvdos 37.466 -> 27.749 (-9.72) | minecraftds 29.244 -> 23.602 (-5.64) | zeldaph 110.256 -> 107.129 (-3.13) | traffic_escape 14.803 -> 12.307 (-2.50)
 nmap 16.523 -> 15.880 (-0.64) | jamclown 53.014 -> 51.839 (-1.17; shipped program 52.169: the switch itself costs it 51K insns) | delve x0 77.166, x39 in q.res
 (rest: q.res lines "L0"/"L1"; full.sh is the list)
 delve (layout 0, whole) 77.166 -> 74.902 (-2.26)
LAYOUT 1 (a5s1.elf), first 120 frames, geomx=0 -> 39: cvdos 37.991 -> 28.215 (-9.78) | minecraftds 30.698 -> 25.401 (-5.30) | zeldaph 116.405 -> 113.387 (-3.02)
 traffic_escape 14.788 -> 12.319 (-2.47) | delve 76.905 -> 74.574 (-2.33) | nmap 16.340 -> 15.721 (-0.62) | jamclown 54.685 -> 53.737 (-0.95)
Regression runs, 120 frames, geomx=0 -> 39: see q.res (L0 = layout 0, L1 = layout 1); mkds-menu, boots, plat-bag, plat-door etc. mostly not reached.
```
