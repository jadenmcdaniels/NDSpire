# Bugs: the program, the tools, the documents

Base: `ccf98d0` (main `6aa0cfc` + PR #54). Every one was reproduced, or shown in the code, except where it says otherwise. Bugs that belong to one subsystem and were found on the way
are in that subsystem's report too.

**Corrected on 28 December 2026** after a check against main `03be469`: B1 (the fix), B4 (what is patched today), B5 (the PM flag), B7 (textures too, and higher slots), T2 (other stops). Found since, and not part of this audit: [#107] (BIOS tables), [#109] (Pokémon Black 2).
The order of all open issues is in [#108].

| # | Bug | Effect | Seen in a game? |
|---|---|---|---|
| B1 | A save is lost when the calculator is full | **data loss**, no message | reproduced with the real `saves.c` |
| B2 | An imported save of another size | **data loss** or the game stops | reproduced with NSMB |
| B3 | A polygon of 11 or more corners | crash (memory overwritten) | possible, not seen in 12 game scenes |
| B4 | The scan for homebrew disk drivers runs past its buffer | heap overwritten when a ROM is opened | reproduced with a made-up file |
| B5 | The clock: "time only", the weekday, the PM flag | games read a wrong time; always Sunday | Mario Kart reads it at boot |
| B6 | The comma key cannot be bound | the action has no key after a restart | reproduced |
| B7 | Palette address past 96 KB, or a texture past the last slot, in the exact 3D renderer | wild pointer | not seen |
| B8 | Microphone sample | division by zero in unoptimised builds | Zelda PH samples the microphone |
| B9 | Small deviations found by reading or by random tests (a to d) | none seen in a game | a DMA with count 0 comes up once in each boot scene, without effect |
| T1-T15 | The measuring tools and tests | wrong or missing numbers, untested code | see below |
| D1-D7 | The documents | wrong records | see below |

---

## B1. A battery save is lost when the calculator is full

Issue: [#91] (B1).

**Where.** `src/app/saves.c`. `bj_take()` (line 569) copies the save memory through `nds_core_backup_flush_fp`, which clears the core's dirty flag ([`noods_core.cpp:772`]). If a later step fails, `bj_step()` sets `bj.retry = 1` (line 640). `flush_core()` then
sets `bj.retry = 0` *before* it writes (line 673) and does not set it again when the write fails. Now neither flag is set: `saves_tick` (719) and `saves_flush_wait` ([`saves.c:741`]) see nothing to do, for ever. The same happens when `.part` was written but the rename fails.
For a game on the calculator nothing is shown either: `say_once` is only called for a drive game (line 694), and `menu_run`, `game_reset` and the game's end (`app.c:837, 731, 1479`) ignore the result.

**Shown.** Real `saves.c`, a file size limit as the full disk: the player saves, both writes fail, room comes back, 6,000 more frames, the menu, the game's end: the file still holds the old save, `saves_flush_wait` returned 0.

**Fix.** `flush_core`: `bj.retry = r != 0` after the write, and `bj.retry = 0` in `saves_open`: the flag is not tied to a game, so without the second half a game closed while the calculator is full makes the *next* game write over its own file, though it never saved. (Possible today too, when a game dies between a failed step job and its retry: `saves_drop` leaves the flag set.) Keep retrying at the 60-frame rule with a growing pause (a full disk does not empty itself in a second). Tell the player once: "Calculator full: the save is not written", in `saves_flush()` for both kinds of game, and before leaving the game if the last try failed, with a choice to go back.
**Test.** Turn the reproduction above into a case of `usb_saves` or `fe_units`: step job fails and whole write fails; whole write succeeds and rename fails; room comes back; game closed while still full (message, no silent exit); another game opened after each failure, its file unchanged. The fake `nds_core_backup_flush` of `fe_units` ignores a failed `fclose`: correct that first.

## B2. An imported save of another size

Issue: [#92] (B2).

**Where.** `nds_core_backup_load` ([`noods_core.cpp:539`]) accepts any size that is a valid chip size and `Cartridge::loadSaveData` ([`cartridge.cpp:98`]) then *becomes* that chip: `saveSize` picks the protocol ([`cartridge.cpp:550`], `switch (saveSize)`), over the type the game database gave. A size that is no chip size returns -1, and `saves_open` ([`saves.c:505-508`]) only logs it.

**Shown with NSMB** (EEPROM, 8 KB).
- Its own save padded to 512 KB, as flash cards write it: the game answers like a flash chip was asked and stops with "Could not erase data. Turn the power off and reinsert the Game Card."
- The same save with a DeSmuME footer (`.dsv`, 8,314 bytes): the load returns -1, the game starts without a save, and its first save **replaces the player's file**.

**Fix.**
1. In the load: when the database knows the type, keep its size. A longer file is cut (first check that what is cut is all 0x00 or 0xFF; if not, refuse), a shorter one is padded with 0xFF.
2. Recognise the DeSmuME footer (the text `|-DESMUME SAVE-|` in the last 16 bytes; 122 bytes in all) and strip it. DESIGN.md 2.4 planned this import.
3. When a file is there and cannot be used: do not write over it. Tell the player, switch saving off for this session or save under another name, as `open_drive_save` already does for drive games (`drive_off`).
**Trap.** Some games really have another chip than the database says. If the file has a valid other size and is not padding, ask or keep today's behaviour, but never for a file that is only padded.
**Test.** 8 KB save as is, padded to 64 KB / 512 KB with 0x00 and 0xFF, with footer, cut short, empty; database type unknown; after each: the game's own next save, and the file's bytes.

## B3. A polygon of 11 or more corners crashes the rasteriser

Issue: [#93] (B3).

**Where.** `r3df_walk_init` ([`r3df_raster.c:202-208`]) copies `polygon->size` pointers into `vt[10]` (line 172); the field behind it is `size` itself, so the walk goes on with a pointer as its count. The exact renderer has the same array ([`r3d_raster.c:311`], [`gpu_3d_renderer.cpp:939`]). The geometry engine was given room for 64 corners after a
sanitizer found that a self-intersecting quad can leave more than 10 ([`gpu_3d.h:39`]); the rasterisers were not. The packed path is safe ([`r3df_scan.h:963`] refuses more than 10 and hands the batch to the walker that is not).

**Shown.** Through the real renderer under ASan: 8 and 10 corners fine; 11 and 13 end in a wild read ([`r3df_raster.c:580`]) or a stack overflow ([`r3d_raster.c:313`]). 20 million random quads through the same clipping: 660 had more than 10 corners, at most 13; a second search over 145 million found 16. In 12 game scenes no polygon had more than 6.

**Fix.** Make the three arrays `GEOM_CLIP_MAX` long (64 pointers, 216 bytes more stack in each of the few functions that hold an `ewalk`; it lives on the core's 12 KB stack, so check the depth line in the log), or build the walk without a copy: [`r3df_walk3.h:557-560`] already indexes the vertices in place and handles the crossed quad with an XOR. The second way is the better one.
**Test.** The suites never go above 8 corners. Add 11 to 16 corners to `convex()` in `tests/suites/r3d/r3d_test.c` (its own arrays hold 10 and 16 too) and run it with the sanitizers. Then one bow-tie quad at the camera through the geometry engine.

## B4. The DLDI scan runs past its buffer

Issue: [#94] (B4).

**Where.** `Dldi::patchRom` ([`dldi.cpp:29`]), called for every section loaded ([`cartridge.cpp:95`]). It looks for a driver header at every word up to `size` and then reads and writes up to 0x97 bytes behind it without asking whether they are there. The app streams its ROMs, so the buffers are the first 0x5000 bytes of the file and then the whole ARM9 and ARM7 programs (`cartridge.cpp:305`): a header in the last 0x98 of any of them writes into the heap behind. With a file whose size is no multiple of 4 the scan itself reads up to 3 bytes too far.
**Shown.** ASan with a made-up 32 KB file, nothing in it but a header at 0x4FE0, and `rom=stream`.
**Fix.** Loop while `i + 0x98 <= size`. Because a header may lie across the end, a streamed ROM's scan should also overlap the next section, or be done on the ARM9 binary after it is loaded into main RAM; only such a header is missed today: a driver behind 0x5000 is patched when the ARM9 program is loaded.
**Test.** Headers at 0x4F68 (last that fits), 0x4F6C, 0x4FFC; a file of odd size. It also unblocks 12 unit suites under the sanitizers (T2).

## B5. The real-time clock

Issue: [#95] (B5).

**Where.** `src/noods/core/io/rtc.cpp`.
1. Command 3, "time only", sends hour, minute, second. Line 171 reads `dateTime[(writeCount / 8) - 5]`, that is index -4 to -2: the fields in front of the array. It must be `+ 3` (elements 4 to 6). The GBA branch has the same line.
2. The weekday, `dateTime[3]`, is never set (line 113: "most things don't care"): every day is a Sunday. Set it from `tm_wday`. Games with weekday events will see a change (not checked in a game).
3. In 12-hour mode the hour is reduced (`tm_hour %= 12`) *before* the test for the PM flag (`tm_hour >= 12`), so the flag is never set in that mode (in 24-hour mode it is right). Take the flag first. In GBA mode it is never set at all: `BIT(6 << gbaMode)` is bit 12, which a byte does not hold; the GBA's flag is bit 7.
**Shown.** Reading the clock as the ARM7 does: command 2 gives 26-01-01 and the time, command 3 gives 01:10:67.
**Trap.** The PC builds use a fixed date (`rtc_fixed.cpp`), so frame hashes stay comparable, but a game that reads command 3 (Mario Kart does at boot, probably for its random seed) will get other values: its reference hashes have to be made again.
**Test.** The clock read as the ARM7 reads it, as a unit test: both commands agree, 12 and 24 hours, before and after noon, all weekdays.

## B6. The comma key

Issue: [#96] (B6).

[`config.c:76`] writes a binding as `key.N=name,name`; [`config.c:119`] splits it with `strtok(",")`; one key's name is `,` ([`keymap.c:38`]). It reads back as nothing, and the action has no key left. **Fix:** give that key the name `comma` in the settings text (accept `,` alone when reading old files) and keep "," only for the display. **Test:** every bindable key in both slots, written and read back.

## B7. Palette slot in the exact 3D renderer

Issue: [#97] (B7).

`Gpu3DRenderer::getPalette` ([`gpu_3d_renderer.cpp:692`]) and `get_pal` ([`r3d_raster.c:161`]) index `pal3D[address >> 14]`; the array has 6 entries, a palette base can reach index 7, and a compressed texture's own offset index 11. `getTexture` and `get_tex` have the same fault: `tex3D[address >> 17]` has 4 entries, and a large texture near the end reaches index 19. The fast renderer checks ([`r3df_tex.c:94`]). The exact one runs in the app when the fast one gets no memory. **Fix:** treat palette slots of 6 and more and texture slots of 4 and more as not mapped, as the fast one does. **Test:** in `r3d`, a palette base of 0x18000 and more, a compressed texture whose palette offset goes past the last slot, and a texture that runs past slot 3.

## B8. Microphone sample

Issue: [#98] (B8).

[`spi.cpp:279`] divides by `micStep`, which stays 0 because nothing calls `sendMicData`. Optimised builds happen to drop the division; a debug or sanitizer build stops there (Zelda PH). Also `min(index, micBufSize)` may read one sample behind the buffer. **Fix:** return the silent value (0x800, or today's 0) when there is no buffer, before any arithmetic; clamp to `micBufSize - 1`.

## B9. Small deviations, no effect seen in a game

Issue: [#99] (B9).

One issue for all four is enough. None of them was reproduced with a game.

- **a. A DMA with count 0 moves nothing.** `Dma::writeDmaCnt` and `Dma::transfer` (`dma.cpp:207, 279`) take the count field as it is. On the DS's ARM9 a count of 0 means 0x200000 units ([GBATEK, "DS DMA Transfers"](https://problemkaputt.de/gbatek-ds-dma-transfers.htm)); for the
  ARM7 that page refers to the GBA's rules (at most 0x4000, channel 3 0x10000; on the GBA 0 means that maximum). NooDS has the same fault. COUNTED: once in each boot scene, with source and destination 0 too. **Fix:** `n ? n : maximum` in both places. **Trap:** the pictures of the reference (NooDS) stay the bar, so look at every
  game whose hash changes, and check first what a transfer of 8 MB from address 0 to address 0 does in those three boots (time, and stores to ITCM).
- **b. The silent sound driver replacement takes command 29 for SHARED_WORK without looking at the driver's version** (`scanList`, [`hle_arm7.cpp:631`]). In the older drivers of cvdos and sm64ds 29 is an "invalidate" command, whose address would then be used as the work area. The comparison of the command
  tag should keep it from starting. Read in the code, not reproduced. Belongs to section 4 of [`sound-dma-events.md`](sound-dma-events.md).
- **c. `Spu::endAt[]` is a byte** ([`spu.h:340`]), a window can be longer than 256 samples only with the command line's `spubatch` above 256; then a one-shot sound would end at a wrong sample. **Fix:** cap the option at 256. Read, not reproduced.
- **d. A store into the two words a CPU has already fetched.** NooDS still runs the old words. We keep them only when the 4 KB page holds decoded code ([`memory.h:271`]); in a page without any, the new word runs. Found by a random test built to provoke it: 1 to 2 of 11,207 runs. Gone as soon as the page holds one block.
  Not known whether any game does it. Details: section 9 of [`stores-capture.md`](stores-capture.md).

---

## Tools

Issues: T1 [#100]; T2, T13 [#101]; T3 [#102]; T4 to T7, T12 [#103]; T10, T15 [#104]; T8, T9, T11, T14 [#105].

**T1. The noise bands are old.** `tools/speed/noise.txt` was measured on 22 December at `4899092`, before the on-chip re-rank, the geometry kernels, the new profile and PR #54. Five layouts today: sm64ds 0.36 ms (file: 2.94), rockwrestler 4.5 (file: 15.2), platinum 0.07 (0.086, still right). A loss of 2.9 ms on sm64ds would be called noise. The file's own header asks for a new measurement after such changes. **Do:** `tools/speed/noise_band.sh`, and note the commit range it is valid for.

**T2. `SAN=1` does not link most unit suites,** and CI never uses it. The host suite rule compiles and links with `HOST_TEST_CFLAGS` ([`Makefile:366`]), which lacks `$(PC_SAN)`. Adding it is one word (build with `BUILD=build/san SAN=1`). With that and B4 bounded, 33 host suites ran: 0 failures. (How many suites link depends on which test ROMs are set.) A later run also stopped in `jit_swi7` ([#107]). The only other stop here was the `v2d` test reading 8 words past its own `src[256]` (`v2d.c:40, 95`). **Do:** fix both, add a CI job for the short suites.

**T3. `make` keeps an old program when a source file leaves a list or a flag changes.** Shown: add a source, build, remove it, build: same program. `ARM_OPT=-O2` on a built tree changes nothing. This silently spoils A/B measurements (it did so twice in this audit). **Do:** write the link's object list and the flags to a file that is only touched when they change, as `layout.txt` does for the seed, and make the objects and the link depend on it.

**T4. Shares in the bench table count work after the last frame.** `speed_report.py` divides by all instructions, including the exit and the last picture dump: 170,250 a frame. That is 12.6% of plat-bag, 8.7% of spirits_ds, 5.2% of platinum. **Do:** use the counts between the marks (`fsplit` has them) or leave out the functions of the dump. In the same reports the label `nds_kspan_room` hides `jit_g_write` (same address; [`tools/calib/pgo.py:102`]), 6.0 ms on rockwrestler: skip symbols that are only markers.

**T5. The harness costs 0.10 ms a frame on the Platinum scenes** (0.02 on Mario Kart), more than their noise band: `latch_input` ([`headless_main.c:743`]) goes through all key ranges every frame, and `@` repeats in the key scripts expand to hundreds. **Do:** sort the ranges by start and keep a window of active ones.

**T6. The sound hash proves less than it seems.** `audio=` in the "done" line covers only the frames before the timed window ([`headless_main.c:804`]), and `savestate=` is skipped in timed frames unless `hash=all` is given (line 816). To compare two programs, run without `measure=` and with `hash=all savestate=LAST:FILE`, then compare the frame lines, the sound hash and the state file.

**T7. `turn=1` times its own check.** `turn_frame` ([`headless_main.c:592`]) copies the turned picture back out of the screen buffer in every timed frame: 1.48 ms on platinum, 3.16 on nsmb. All absolute `turn=1` numbers in EXP-0113, 0116, 0117, 0118 carry this; differences between two programs do not. True values: platinum 22.3 ms in place of 23.7, nsmb 22.5 in place of 25.6. **Do:** copy only in frames that are hashed or dumped.

**T8. `make present-model` does not link** (`platform_ticks`, used by `DIAG_T0` in `app.c`), so `tools/speed/present_speed.sh`, which BENCH.md describes, cannot run. One function in `present_device.c` is missing. Add the target to CI, so that it stays alive.

**T9. The calculator probe leaves the seek out of its random read time** ([`tools/calc_probe/probe_core.c:86-88`] starts the clock after `fseek`). `tools/speed/rom_miss.c` counts 9.5 ms a page because of it.

**T10. No scene shows two screens,** so A1 in [`app.md`](app.md) and the second engine's slow paths went unnoticed. Add at least platinum, nsmb and mkds with `shown=both`.

**T11. `JITPROF` prints every Thumb SWI as number 0.** [`jit.c:1846`] reads `w & 0xFF` for Thumb, but [`thumb2arm.c:125`] has already made the word `0xEFnn0000`. **Do:** `(w >> 16) & 0xFF` for both, as `jit_halt_kind` does (checked in the code).

**T12. Boot scenes hash almost no sound** (399 samples: a consequence of T6).

**T13. No check ever compares the 2D strip path that ships with NooDS.** `V2D=check` and `V2D=defer` compile it out ([`gpu_2d_g2d.cpp:409-442`]), and the suite's batch test ([`v2d_oracle.cpp:821`]) uses engine A, BG modes 0 and 5, no rotated, bitmap, window or semi-transparent sprites and no mosaic. The audit's fuzzer found no
error in it (1,310 batches), but nothing in the repository would. **Do:** bring the audit's fuzzer in as a test (section 4 of [`2d.md`](2d.md) says how it works); needed before any of the 2D work.

**T14. Two runs started together make [`tools/romdir.sh:11`] print "Already exists" errors.** Harmless: `ln -sfn` removes and makes the link in two steps. **Do:** make a link only when it is missing or points elsewhere.

**T15. No bench scene covers loading.** MKDS's course load runs at 64 ms a frame for 98 frames and its race start at 67, with single frames of 214 and 302 ms, and no scene shows either; that is why the slow SWPB (J1 in [`jit.md`](jit.md)) went unseen. **Do:** add both windows as scenes (section "How to test it" of J1 has the frame numbers),
and print the worst frame of each scene beside the mean.

## Documents

Issue: [#106].

**D1.** EXP-0087 (Core packing) and EXP-0069 (front cache for indirect branches) are listed as "dropped" and "reverted"; both are in the program ([`noods_core.cpp:130`], [`jit_stubs.S:1641`]). EXP-0088, 0013 and 0067 had the same fault and carry a note now. **Do:** add the notes; have `exp_index.py` show a "shipped since" field.
**D2.** The roadmap's section 2 table assumes USB sound on and has a column for 432 MHz. The program refuses a raised clock while a USB sound adapter is in use ([`clockmode.c:160`], "USB SOUND IN"). README does not say so either.
**D3.** README's speed table and PERF-REPORT are of `68eead6`, ten merges ago (Platinum 24.9 ms there, 22.1 now), and README's "`turn=1` saves about 0.4 ms" is no longer true (T7).
**D4.** [`DESIGN.md:234-238`] describes the skipping of idle loops and `tools/idle_rank.py` as existing. Neither was built (J3 in [`jit.md`](jit.md)). `DESIGN.md:368-` describes a 2D skip "driven by changes, not writes" and a register queue; what ships counts writes and flushes (findings 3 and 5 of [`2d.md`](2d.md)).
**D5.** [`ROADMAP.md:245`]: "no OAM access reaches the C path". cvdos makes 61 slow OAM word stores a frame (COUNTED); the thunk serves halfwords only.
**D6.** Reasons that no longer hold: EXP-0005's "21 stores a frame, not worth it" for stores beside code (1,215 on nsmb-map, finding 4 of [`stores-capture.md`](stores-capture.md)); EXP-0035's "no timed frame takes the layered path" (speedtrap, acww, both boots do).
**D7.** [`gpu_3d.cpp:5403-5407`] gives a DMA armed in GXFIFO mode as a reason against the fast delivery. In the fast timing it is none (finding 2 of [`geometry.md`](geometry.md)).

[#100]: https://github.com/jadenmcdaniels/NDSpire/issues/100
[#101]: https://github.com/jadenmcdaniels/NDSpire/issues/101
[#102]: https://github.com/jadenmcdaniels/NDSpire/issues/102
[#103]: https://github.com/jadenmcdaniels/NDSpire/issues/103
[#104]: https://github.com/jadenmcdaniels/NDSpire/issues/104
[#105]: https://github.com/jadenmcdaniels/NDSpire/issues/105
[#106]: https://github.com/jadenmcdaniels/NDSpire/issues/106
[#107]: https://github.com/jadenmcdaniels/NDSpire/issues/107
[#108]: https://github.com/jadenmcdaniels/NDSpire/issues/108
[#109]: https://github.com/jadenmcdaniels/NDSpire/issues/109
[#91]: https://github.com/jadenmcdaniels/NDSpire/issues/91
[#92]: https://github.com/jadenmcdaniels/NDSpire/issues/92
[#93]: https://github.com/jadenmcdaniels/NDSpire/issues/93
[#94]: https://github.com/jadenmcdaniels/NDSpire/issues/94
[#95]: https://github.com/jadenmcdaniels/NDSpire/issues/95
[#96]: https://github.com/jadenmcdaniels/NDSpire/issues/96
[#97]: https://github.com/jadenmcdaniels/NDSpire/issues/97
[#98]: https://github.com/jadenmcdaniels/NDSpire/issues/98
[#99]: https://github.com/jadenmcdaniels/NDSpire/issues/99
[`DESIGN.md:234-238`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/docs/DESIGN.md#L234-L238
[`Makefile:366`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/Makefile#L366
[`ROADMAP.md:245`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/docs/ROADMAP.md#L245
[`cartridge.cpp:550`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/cartridge.cpp#L550
[`cartridge.cpp:95`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/cartridge.cpp#L95
[`cartridge.cpp:98`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/cartridge.cpp#L98
[`clockmode.c:160`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/app/clockmode.c#L160
[`config.c:119`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/app/config.c#L119
[`config.c:76`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/app/config.c#L76
[`dldi.cpp:29`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/dldi.cpp#L29
[`gpu_2d_g2d.cpp:409-442`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_2d_g2d.cpp#L409-L442
[`gpu_3d.cpp:5403-5407`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L5403-L5407
[`gpu_3d.h:39`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.h#L39
[`gpu_3d_renderer.cpp:692`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d_renderer.cpp#L692
[`gpu_3d_renderer.cpp:939`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d_renderer.cpp#L939
[`headless_main.c:592`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/fe/headless_main.c#L592
[`headless_main.c:743`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/fe/headless_main.c#L743
[`headless_main.c:804`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/fe/headless_main.c#L804
[`hle_arm7.cpp:631`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/hle_arm7.cpp#L631
[`jit.c:1846`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1846
[`jit_stubs.S:1641`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_stubs.S#L1641
[`keymap.c:38`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/app/keymap.c#L38
[`memory.h:271`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/memory.h#L271
[`noods_core.cpp:130`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/noods_core.cpp#L130
[`noods_core.cpp:539`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/noods_core.cpp#L539
[`noods_core.cpp:772`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/noods_core.cpp#L772
[`r3d_raster.c:161`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/video/r3d/r3d_raster.c#L161
[`r3d_raster.c:311`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/video/r3d/r3d_raster.c#L311
[`r3d_raster.c:313`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/video/r3d/r3d_raster.c#L313
[`r3df_raster.c:202-208`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/video/r3d/r3df_raster.c#L202-L208
[`r3df_raster.c:580`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/video/r3d/r3df_raster.c#L580
[`r3df_scan.h:963`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/video/r3d/r3df_scan.h#L963
[`r3df_tex.c:94`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/video/r3d/r3df_tex.c#L94
[`r3df_walk3.h:557-560`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/video/r3d/r3df_walk3.h#L557-L560
[`saves.c:505-508`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/app/saves.c#L505-L508
[`saves.c:741`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/app/saves.c#L741
[`spi.cpp:279`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spi.cpp#L279
[`spu.h:340`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/io/spu.h#L340
[`thumb2arm.c:125`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/thumb2arm.c#L125
[`tools/calc_probe/probe_core.c:86-88`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/tools/calc_probe/probe_core.c#L86-L88
[`tools/calib/pgo.py:102`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/tools/calib/pgo.py#L102
[`tools/romdir.sh:11`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/tools/romdir.sh#L11
[`v2d_oracle.cpp:821`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/tests/suites/v2d/v2d_oracle.cpp#L821
