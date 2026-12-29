# Raw log: second checks, C library, on-chip code, bugs, tools

Working notes kept during the audit (December 2026), in the order they were written. Later lines correct earlier ones; **where this log and [`../README.md`](../README.md) differ, the write-up is right.**
Base `ccf98d0` (main + PR #54). ms = model ms a frame at 396 MHz; s0 / s1 = link layouts 0 / 1. Names such as P1, geomx=3 are prototype versions; the files named here are not in the repository.
**The numbers B1 to B5, T1 to T6, A1 to A15, M1 and M2 in this log are its own,** not those of the write-ups.

```text
Baseline: build/speed-arm/runs/audit-base, 26 scenes, equal to PR #54's published numbers; 26/26 pictures match the PC.

## Performance, measured
M1 libc memcpy/memset/memcmp in ARM (patches/memops.patch), same addresses, hashes same:
   L0 whole window: platinum -0.115, mkds -0.154, nsmb-map -0.071, plat-door -0.078, nsmb -0.035, plat-bag -0.022, delve -0.111
   L1 first 100 frames: platinum -0.103, mkds -0.238. Unit test: 26,880 cases, 0 bad. bands .086/.363/.301/.074/.156/.030/.367
   newlib: memcpy two LDRD per 16 B, byte by byte when misaligned; memset single STR. Calls a frame: platinum 523 memcpy 52.9 KB
   (30 KB r3df_pal_frame, 6.8 KB writeVramCnt), 109 memset 21.6 KB; mkds 285 memset 74 KB (r3df_w3_lines_arm, r3df_prep_rows), startWindow 13 KB
M2 on-chip code chosen per game. The 64 KB stretch is one fixed set, ranked on Platinum/NSMB/MKDS (EXP-0115), before #54's kernels.
   own ELF ranked for the game (first 40-60 frames): acww -8.59, zeldaph -4.54, mkds -0.94, nsmb-map -0.46; wrong set: mkds's costs nsmb-map +1.28, platinum +0.89
   ONE ELF, hot code grouped by game, 16 of its pages mapped per game at start (patches/sram-pageset-prototype.patch, cluster.py), layout untuned:
   acww -6.59, zeldaph -2.46, mph -1.05, platinum -0.50 (40 frames, partly warm-up), nsmb-map -0.49, nsmb -0.13, sm64ds +0.11, mkds +0.38 (band .363)
   Platinum alone, JIT warm: whole pages ceiling 0.16 ms (as EXP-0109). A shared re-rank is no win: helps held-out games, costs mkds/nsmb-map past their bands.

## Nulls
PGO for jit.c / jit_emit.c: platinum +0.026, nsmb +0.005, mkds +0.414, mkds-boot +0.344 (its own code: -0.007 / +0.052 / +0.196). -O2 for all, both unprofiled: +0.23
  / +0.15 / +0.67.
Core heap offset (corepad): 0.13 ms spread on platinum. View-cache encoder: both cheaper forms already tried (EXP-0112). prof hooks off: one load and branch.

## Bugs
B1 polygon of >= 11 vertices: vt[10] r3df_raster.c:172/207 (shipped), vertices[10] r3d_raster.c:311, gpu_3d_renderer.cpp:939. ASan: SEGV / stack overflow at 11 and
  13; 8 and 10 fine.
   Clipping a bow-tie quad gives up to 13 (20M random quads: 660 over 10). 12 game scenes: never above 6. On main too. Suites use <= 8.
B2 Dldi::patchRom (dldi.cpp:29): no bound; header within 0x98 of the buffer's end -> heap read/write past it; app streams, buffer = first 0x5000 bytes. ASan repro:
  synthetic 32 KB file. patches/dldi-bound.patch
B3 RTC (rtc.cpp:171): time-only command reads dateTime[-4..-2]: 01:10:67 instead of the time (mkds reads it at boot). Weekday (index 3) never set: always Sunday.
  12-hour mode: PM flag never set (hour %= 12 before the test).
B4 exact renderer getPalette: pal3D[address >> 14] with 6 slots, index up to 7 (gpu_3d_renderer.cpp:692, r3d_raster.c:161); fast one checks.
B5 mic sample: division by micStep = 0 (spi.cpp:279), zeldaph; optimised builds drop the division; also micBuffer[micBufSize] one past the end.
## Tools
T1 noise.txt from 2026-12-22 (4899092): sm64ds band 2.943 ms, today 0.355 (5 layouts); rockwrestler 15.18, today 4.5; platinum still right.
T2 SAN=1 cannot link 20 of 33 host suites (Makefile:366 has no PC_SAN); CI never runs it. patches/san-suites.patch. With it and B2 bounded: 33 suites, 0 failures.
T3 make: a source removed from the lists, or ARM_OPT changed, does not relink / rebuild (md5 proof).
T4 speed_report shares count the exit and last dump: 170,250 insns a frame: 12.6% of plat-bag, 5.2% platinum. nds_kspan_room hides jit_g_write's name.
T5 harness rescans its key ranges each frame: 0.10 ms on Platinum scenes, 0.02 mkds.
T6 EXP-0087 says reverted, shipped since (noods_core.cpp:130).

## App and platform ("ok" = run or read a second time)
A1 ok  two-screen layouts: app cost per drawn frame 8.6 ms side by side / stacked, 5.1 main + inset, 2.7 single bottom with the pointer; 0 for the default.
  app.c:1096-1111 copies both pictures, app.c:385 gen forced 0 so "same" never holds; prototype (direct to the portrait buffer): 5.38 / 2.09 both changed, 2.69 one
  changed, ~0 none. Bench never runs a two-screen layout.
A2 ok  touchpad I2C scan every frame though the default layout uses nothing of it (platform_nspire.c:459; DESIGN 2.5 says every other frame if > 0.3 ms). EXP-0099:
  input bucket 0.49 ms on the calculator. Gain ~0.45 ESTIMATED.
A3 ok  sound hand-over (volume, resample, ring, USB refill) 0.455 -> 0.229 ms a frame with a prototype, samples identical; not in the bench.
A4 ok  BUG battery save lost when the calculator is full: saves.c:672-686 clears bj.retry before the write, core's dirty flag already cleared. Reproduced.
A5 ok  BUG imported save of another size: the file's size picks the chip (noods_core.cpp:539, cartridge.cpp:550 switch (saveSize)): padded save -> game stops with
  "Could not erase data"; .dsv (footer) -> load -1, only logged (saves.c:505), then the game's first save replaces the player's file. Reproduced with NSMB.
A6 ok  BUG comma key binding lost after a restart: config.c:119 strtok(","). Reproduced.
A7 ok(code) ROM page fill: fseek + fread through newlib's 1 KB buffer (Ndless _fstat = ENOSYS): 31-44 OS reads and 2 seeks a page (COUNTED); prototype one read. Time
  on hardware unknown.
A8 ok  inflate: 5.72 -> 3.14 ms per 32 KB page (nsmb), same hash; fuzzed against zlib (75,000 streams).
A9      ROM stalls simulated (nsmb 4.1 ms/frame average, 115 frames > 50 ms): cost model from few calculator samples; seeks dominate. Not verified.
A10 ok auto frameskip never skips two in a row (pacer.c:41 floor 1): platinum render=2 +0.04 ms, plat-walk-long -0.02 (nothing), render=4 -6.18 / -5.04. Simulated:
  44 -> 52 fps game speed at 11 instead of 18 new pictures a second.
A11     USB drive: each transfer sleeps an OS tick (10 ms), three a read.
A12 ok(code) 432 MHz is refused while USB sound is in use (clockmode.c:160): ROADMAP section 2's 432 MHz column assumes "USB sound on".
A13 ok micro-TLB ceiling (utlb=0): platinum -0.73, mkds -1.82 (60 frames); also nsmb -0.99, walk -0.74.
A14 ok present-model does not link (platform_ticks), so tools/speed/present_speed.sh is dead.
A15 ok bench at turn=1 times its own read-back (headless_main.c:592 turn_frame before the timed-frame exit): platinum 1.48, nsmb 3.16 ms a frame. All absolute turn=1
  figures are too high; README's "turn=1 saves ~0.4 ms" no longer holds.

## Second checks of the 2D and geometry prototypes (rebuilt from their patches in a clean worktree)
2D P1 (2d/p1.patch): mph 48.194 -> 22.256 (-25.94, 60 frames), cvdos -1.43, platinum +0.07; frames, sound, states same (mph, cvdos, platinum, acww).
   why: display mode 2 (VRAM display) composes all layers of engine A for nothing (raw line, read by nobody); any VRAM write flushes due lines.
Geometry geomx=3 (geom/geomx-p1p2.patch): cvdos 36.619 -> 24.886 (-11.73, 40 frames), zeldaph (geomx=1) -3.72, platinum +0.18; frames + sound same on 6 games.
   save states: geomx=1 identical; geomx=2 (port stage) 8 bytes shorter, one scheduler event fewer (cvdos, nsmb, mkds): NOT exact yet (corrected in v3).
CHECK METHOD: the harness's audio= hash covers only frames before measure= (headless_main.c:804; found during the sound work). exact.sh now runs without measure=:
  every picture, all PCM, a state at the end.
```
