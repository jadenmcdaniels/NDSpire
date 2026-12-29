# Raw log: the calculator app and platform layer

Working notes kept during the audit (December 2026), in the order they were written. Later lines correct earlier ones; **where this log and [`../app.md`](../app.md) differ, the write-up is right.**
Base `ccf98d0` (main + PR #54). ms = model ms a frame at 396 MHz; s0 / s1 = link layouts 0 / 1. Names such as newpath, fastsnd, inflate2 are prototype versions; the files named here are not in the repository.

```text
## FINDINGS
F1 TWO-SCREEN LAYOUTS (NOT PROPERLY DONE). app.c:1096-1111 (memcpy of both 96 KB pictures into pic[]), app.c:385-417 (gen forced 0 when two screens: never "same"),
  layout.c scale_5_8 (C), then platform_present turns the landscape buffer again. MEASURED (present/bench_present.c = real app.c/layout.c/rotate.c, base.elf), app
    cost a drawn frame after the core:
  single core-turned 0.00 | single app-turned 1.39 | main+inset 5.12 | side by side 8.61 | stacked 8.61 | single bottom with touch pointer 2.67 (every frame while
    the pointer shows, 120 frames after a touch)
  Paid on EVERY presented frame even if neither screen changed.
  Prototype present/newpath.h (C): straight from core picture into portrait buffer, no pic[] copy, no landscape pass, a screen only when this buffer lacks its
    generation (nds_core_frame_gen).
   both changed: inset 2.09, side/stacked 5.38; bottom unchanged: inset 1.39, side/stacked 2.69; neither: ~0. Same picture hashes in all modes (exact).
  COUNTED change rates (PC, shown=both, nds_core_frame_gen): top%/bottom%/neither%: platinum 42/0/58, plat-walk-long 47/0/53, plat-door 17/0/83, plat-bag 35/22/65,
    nsmb 100/8/0, nsmb-map 100/22/0,
   mkds 100/100/0, mkds-menu 100/4/0, cvdos 100/100, sm64ds 50/50 (alternating, neither 0), zeldaph 100/100, mph 100/100.
  => ESTIMATED (measured kernel x counted rate) side/stacked: platinum 8.6 -> ~1.1 ms/frame (-7.5), walk ~1.3, nsmb ~3.4 (-5.2), mkds 5.4 (-3.2). inset platinum 5.1
    -> 0.6.
  Core side of showing both screens is cheap: shown=both vs shown=top(turn=0): platinum +0.06, plat-walk 0.0, nsmb +0.5, plat-bag +2.3, mkds +9.2, mkds-menu +0.2.
  Never benched: bench and docs only have shown=top.
F2 TOUCHPAD I2C SCAN EVERY FRAME (NOT PROPERLY DONE). platform_nspire.c:459-463 touchpad_scan each poll; DESIGN.md 2.5 says "if the probe shows > 0.3 ms, scan every
  other frame". EXP-0099 first look: input bucket 0.49 ms on the calculator.
  In the default layout (single, top screen, touch peek off) app.c input() uses nothing of it (bottom_shown 0) => skip it there; else every 2nd frame when not
    touched. Gain up to ~0.45 ms/frame, ESTIMATED from the calculator's bucket. Menu needs the scan (arrows), first scan after entering a menu must not make a key
    edge.
F3 SOUND HAND-OVER after the mixer, not in the bench (audio=1 only drains the core ring). audio.c volume pass + resampler + pcm.c ring_put per sample; third_party
  pcm.c ring_get + pcm_write byte by byte in the USB callback.
  MEASURED 48 kHz: volume+resample+ring 0.288 + USB refill 0.167 = 0.455 ms/frame; prototype snd/fastsnd.c (gain inside the resampler, memcpy ring, memcpy packet)
    0.178 + 0.051 = 0.229 => -0.23 ms/frame, samples and packets identical (44.1/48/96 kHz).
  pcm.c is vendored "byte for byte": put the fast path in the wrapper src/app/dev/nspire_audio_os.c.
F4 BATTERY SAVE LOST WHEN THE CALCULATOR IS FULL (BUG, data loss). saves.c:669-686 flush_core: bj.retry = 0 then write; on failure retry is not set again, and the
  core's dirty flag was already cleared by bj_take (saves.c:576).
  REPRODUCED bugs/savelost.c (real saves.c, RLIMIT_FSIZE as full disk): one failed step job + one failed whole write => never written again though room came back;
    saves_flush_wait() returns 0 at menu and close; no message. Same if .part is written but the rename fails (noods_core.cpp:535 clears dirty after .part).
  Also menu_run/game_reset/run_game_body ignore saves_flush_wait()'s result: a calculator game never tells the player. Fix: bj.retry = r != 0 in flush_core + say it.
F5 IMPORTED SAVE OF ANOTHER SIZE (BUG). noods_core.cpp:539-558 / cartridge.cpp:98: the FILE's size picks the chip, over the game DB's type.
  REPRODUCED with NSMB (EEPROM 8 KB): its own save padded to 512 KB (flash-card style) => game stops at "Could not erase data. Turn the power off..."
    (bugs/nsmb_saves.png row 2). Same save with a DeSmuME footer (8314 B, .dsv): load -1, silently ignored, and the game's first save REPLACES the player's file (row
    3).
  saves.c:505-508 ignores the load result for calculator games (drive games switch saving off, drive_off). DESIGN 2.4 planned .dsv import. Fix: keep DB size, cut/pad
    0xFF, strip the footer; a file that does not load: do not overwrite, say it.
F6 COMMA KEY BINDING LOST (BUG). config.c:119 strtok(tmp, ",") and key name "," (keymap.c:38). REPRODUCED bugs/comma.c: "key.0=," reads back as no key; only that key
  of all bindable ones. The action then has no key at all after a restart.
F7 ROM PAGE FILLS: SMALL READS + DOUBLE SEEKS (NOT PROPERLY DONE). ndz.c:176, romsrc.c:95 fseek+fread on buffered FILE. Ndless _fstat = ENOSYS
  (libsyscalls/stdlib.cpp) => newlib buffer 1 KB and fseek never optimised.
  COUNTED with the toolchain's own newlib + Ndless-like stubs (rom/ndless_io.c): per page-fill call 31-44 OS freads of 1 KB (+ memcpy) and 2 OS fseeks (first one
    seeks back over the buffer's rest). noods_core.cpp:584 knows this for states only.
  Prototype app/rom-one-read.patch (unbuffered, position kept, no seek when sequential): nsmb trace 9132 freads/588 fseeks -> 639/180, same bytes. Time gain unknown:
    needs a calculator run (romf bucket). Repo's fit: 6.6 ms a call, +84.6 ms a non-sequential one (tools/rom_model.py); EXP-0099 platinum 1.93 ms/frame = 577 ms = 8
    fills, 5 seeks (my trace) => ~111 ms a seek, at offsets 9-46 MB; nsmb.ndz seeks at 0-12 MB cost 84.6 => not proportional to offset.
  tools/calc_probe/probe_core.c:86-88 starts the clock AFTER fseek => its random-read figure (9.5 ms, used by tools/speed/rom_miss.c) leaves the seek out: 10x too
    low (BUG, tool).
F8 INFLATE IS SLOW. src/rom/inflate.c. MEASURED per 32 KB page: platinum 4.61, nsmb 5.72, mkds 5.89 ms (56-71 cycles/byte; calculator log said 6.0). Prototype
  rom/inflate2.c (C): 2.48 / 3.14 / 3.29 ms (-45%), hashes equal; 14,944 real/cut/flipped streams + 60,000 random against zlib under ASan+UBSan: no difference,
  nothing wrongly accepted (shipped one clean too).
F9 ROM STALLS, SIMULATED (rom/sim.py, sim2.py, repo cost fit, traces of real sessions): nsmb 5,100 frames 19.5 s of stalls = 4.1 ms/frame avg, 115 frames > 50 ms;
  platinum 20,300 frames 13.2 s (0.65 ms/frame), 84 frames > 50 ms. Seeks are ~85% of it.
  Read-ahead on every miss (2,4,8 pages) does not help (seeks same). Cache cut to 2 / 1 MB (silent): platinum 13.2 -> 20.8 / 25.4 s, nsmb 19.5 -> 28.2 / 34.1 s.
    Keeping file bytes too (512 KB inflated + 1.5 MB packed) at 2 MB: platinum 20.8 -> 14.6 s, nsmb 28.2 -> 26.1..28.2; at 4 MB total no gain.
F10 AUTO FRAMESKIP DOES NOTHING FOR 30 Hz GAMES (NOT PROPERLY DONE). pacer.c:95 floor counts frames, default 1. MEASURED: platinum render=1 22.12, render=2 22.15,
  render=4 18.27, nothing drawn 12.11; plat-walk-long 16.47 / 16.45 / 14.12; nsmb (60 Hz) 22.30 / 20.01 / 18.46; mkds 76.55 / 54.09 / 42.41.
  Simulated pacer on those costs (+1.5 ms app): platinum shipped Auto 44.0 fps (73%), all 18.2 new pictures/s drawn; floor counted in NEW pictures 52.0 fps (87%),
    11.1 pictures/s; Off 41.5 (69%).
F11 USB DRIVE: EVERY TRANSFER SLEEPS A WHOLE OS TICK (10 ms) (third_party usbms_nspire.c:513 sleep_tick -> TCC_Sleep(1)); a READ(10) = 3 transfers => ~30 ms a ROM
  page of a drive game, whatever its size. The sound driver's irq_window (usbsound.c:155) serves completions without a sleep. No read-ahead for the drive either
  (romsrc.c:313); 64 KB a command would cut commands (nsmb trace 353 -> 241). ESTIMATED from code + the PC fake's own model.
F12 432 MHz AND USB SOUND EXCLUDE EACH OTHER (clockmode.c usb_why/allowed/clock_mode_frame). ROADMAP section 2's "432 MHz" column and PERF-REPORT say "USB sound on";
  README's CPU speed text does not say it either. (BUG, docs)
T1 make present-model DOES NOT LINK (undefined platform_ticks from diag.h DIAG_T0 in app.c present()), so tools/speed/present_speed.sh (BENCH.md) is dead since 1.0.
  One line in present_device.c fixes it. calib-model links.
T2 BENCH turn=1 TIMES ITS OWN CHECK: headless_main.c turn_frame copies the turned picture back in timed frames. MEASURED in fe_vblank: platinum 1.45, plat-door 0.66,
  plat-bag 1.21, plat-walk 1.58, nsmb 3.19, nsmb-map 3.19, mkds 3.18, mkds-menu 3.18 ms/frame. Patch harness-turn1.patch, pictures still match. True turn=1: platinum
  22.315 (was 23.658), door 13.798 (14.347), bag 8.120 (9.228), nsmb 22.461 (25.624), mkds 77.634 (80.791), mkds-menu 11.445 (14.611), nsmb-map 75.065 (78.230),
  plat-walk 16.529 (18.005). Every absolute turn=1 figure in EXP-0113/0116/0117/0118 has it.
   turn=0 (audit-base): platinum 22.117, door 13.716, bag 8.068, nsmb 22.303, mkds 76.554, menu 11.313, walk 16.470 => README's "turn=1 saves ~0.4 ms more" is no
     longer true (now +0.05..+1.1).

## CHECKED, NOTHING TO REPORT
- Shipped program vs benched (nm of a ccf98d0 tns ELF in PR #54's worktree): every hot function same size, same hot stretch; 0.12 of 34 ms in functions of another
  size (harness / OS shims). Flags the same.
- Settings text: 300,000 mutated texts under ASan/UBSan clean; longest 1,059 of 4,096 B; program-file area: 3,000 damaged footers clean.
- USB drive library uses FatFs fast seek (link map). LCD: three buffers, no wait before the frame. Log: one clock read a frame, a line each 2 s; nothing written in
  play. proflog rewrites up to 256 KB at EVERY menu open (small delay, flash wear).
- Per-command cartridge cost in the core small (<= 0.5 ms acww, 0.4 plat-bag), of which Dldi scan 0.05-0.09.

F13 MICRO TLB ceiling, MEASURED (tools/run.sh what-if, first 120 frames; mkds, plat-walk-long 60): no micro-TLB cost (utlb=0): platinum -0.74, nsmb -0.99, mkds
  -1.82, plat-walk-long -0.74 ms. 16 entries instead of 8: -0.58, -0.71, -1.45, -0.59. No TLB cost at all (tlb=0): -0.90, -1.22, -2.21, -0.91.
(ndz fuzz: 20,000 damaged small.ndz + 4,000 damaged .nds through romsrc/gamelist/ndz/cache under ASan+UBSan: clean.)
```
