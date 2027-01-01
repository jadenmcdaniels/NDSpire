# The calculator app and platform layer: findings and how to build them

Base: `ccf98d0` (main `6aa0cfc` + PR #54). Times are the ARM926 model at 396 MHz with `tools/calib/measured_timings.txt`, unless
they are marked ESTIMATED or SIMULATED. The normal bench never runs any of this code: it stops at the core's finished picture.
"Checked again" means it was run or read a second time. Prototype code is not in the repository; raw log: [`raw/app.md`](raw/app.md).

| # | Finding | Gain | Kind |
|---|---|---|---|
| A1 | Two-screen layouts copy, scale and turn both pictures every frame | 3 to 8 ms a drawn frame in those layouts | not properly done |
| A2 | Unpacking a ROM page is slow | 3.0 to 3.7 ms of every 4.7 to 5.7 ms page | DONE |
| A3 | Automatic frame skip does nothing for games that draw at 30 Hz | game speed 44 to 52 fps on Platinum (SIMULATED) | not properly done |
| A4 | The touchpad is read over I2C every frame for nothing | about 0.45 ms a frame (ESTIMATED) | not properly done |
| A5 | Sound hand-over after the mixer | 0.23 ms a frame | not addressed |
| A6 | ROM pages are read in 1 KB pieces with extra seeks | unknown until timed on hardware | not properly done |
| A7 | USB drive transfers each sleep a whole OS tick | about 30 ms a page of a drive game (ESTIMATED) | not addressed |
| A8 | Address lookups: 8 entries are not enough for the megabytes a frame touches | ceiling 0.7 to 1.8 ms | not addressed |

Bugs of this area (lost saves, save import, comma key) are in [`bugs.md`](bugs.md).

---

## A1. Two-screen layouts

Issue: [#70] (1.15).

**Today.** `fe_vblank` ([`src/app/app.c:1096-1111`]) sees more than one screen shown, so `single_rgb565` stays NULL and each
picture is copied whole into `pic[i]` (`memcpy`, 96 KB each). `present()` ([`app.c:383-417`]) then needs a generation to know
that a screen did not change, but `gen` is only read when `single_rgb565` is set; with two screens it is 0, `same` is never
true, and both screens are drawn every time: `layout_draw_screen` (`layout.c`, `scale_5_8` in C for side by side and stacked,
`scale_quarter` for the inset) into the landscape buffer `screen`, then `platform_present` ([`platform_nspire.c:279`]) turns those
rectangles into the portrait buffer, together with the rectangles of the two presents before.

**Cost of a drawn frame in the app, after the core** (checked again):

| Layout | Today | Straight to the portrait buffer, both changed | One changed | Neither |
|---|---:|---:|---:|---:|
| one screen (default) | 0.0 | - | - | - |
| main + inset | 5.12 | 2.09 | 1.39 | ~0 |
| side by side, stacked | 8.61 | 5.38 | 2.69 | ~0 |
| one screen with the touch pointer showing | 2.67 | not built | | |

How often a screen really changes (counted, top / bottom / neither, % of frames): platinum 42 / 0 / 58, plat-walk-long 47 / 0 / 53,
plat-bag 35 / 22 / 65, nsmb 100 / 8 / 0, nsmb-map 100 / 22 / 0, mkds 100 / 100 / 0, mkds-menu 100 / 4 / 0. So the generation test is
worth more than the faster scaler: side by side on Platinum should go from 8.6 to about 1.1 ms a frame (ESTIMATED: kernel times
x change rates).

**How to build it.**
1. Keep, per portrait buffer, the generation of the picture each screen has there: `port_gen[PORTRAITS][2]`, and one
   `shown_gen[2]` for what the LCD shows. The core already gives the number: `nds_core_frame_gen(screen)` ([`noods_core.cpp:448`]).
2. Add a path at the top of `present()` for "two screens, nothing special": no `layout_dirty`, no message on screen (`osd_on`),
   no pointer now or in the last present (`cursor_show`, `last_cursor_show`), and the current portrait buffer whole
   (`portrait_gen[current] == full_gen` and `portrait_extra[current] == present_extra`). Anything else goes the old way.
3. If neither generation changed and the HUD did not either: return, nothing to show.
4. Else, for each screen whose `port_gen[current][i]` is not its generation, write it into the portrait buffer directly from the
   core's `f->rgb565[i]`: 1:1 places with `rotate_block(src, 256, x, y, 256, 192, dst)`; 5:8 and quarter places with turned
   versions of the scalers. Set `port_gen[current][i]`.
5. The turned scalers are today's arithmetic with another destination order. Landscape pixel (x, y) is portrait element
   `x * SCREEN_H + (SCREEN_H - 1 - y)`. For 5:8 take 8 x 8 source tiles as now, filter horizontally then vertically with the same
   weights and the same rounding (`>> 3 & SPMASK` between the passes), and write each of the five output columns as five
   neighbouring halfwords (the lines run downwards), as one halfword and two words by the address's bit 1.
6. The HUD still goes through the landscape buffer: draw it there, then turn its rectangle and those of the last two presents,
   as `platform_present` does with `hist[]`.
7. Do the LCD wait (`LCD_CURRENT` inside the buffer), the write buffer drain, `LCD_BASE`, `flip_note` and the step to the next buffer
   exactly as `platform_present_direct`. Put this next to it in `platform_nspire.c`, and give `platform_host.c` the same call.
8. `pic[]` is no longer filled in such frames, but the menu, messages, thumbnails and the pointer read it. Use the existing
   deferral: `pic_deferred[i] = 2`, `pic_def_src[i] = f->rgb565[i]`, `pic_def_rect[i] = place`. Whoever needs `pic[i]` fetches it.
9. The pointer over the bottom screen: restore the pointer's old rectangle from the core's picture and draw the pointer at its new
   place, in place of drawing the whole screen again for 120 frames after each touch.

**Traps.** Forget `port_gen` whenever a buffer is redrawn whole (menu, layout change, message gone, state load, another game).
Three buffers rotate: a screen that changed once must reach all three, which the per-buffer generation does by itself.
A state load can bring back an old picture under a new generation: that is fine, the number only has to differ.

**Test.** Hash the landscape-equivalent of the portrait buffer in every layout, old path against new, with moving pictures, with one
still screen, with the HUD on, a message coming and going, the pointer, and a layout change in between. `fe_ui`, `platform_abi`,
`rotate_block`. Then add a two-screen scene to the bench (T-list in [`bugs.md`](bugs.md)), so that it stays measured.

---

## A2. Inflate

Issue: [#71] (1.16).

Kind: DONE after the audit (replaced clean-room from RFC 1951 for [#115] with two-level canonical tables, folded short
length/distance extra bits, halfword bit-buffer refills, and an ARMv5 interior decoder): 24-page `.ndz` model averages
at 396 MHz drop from 4.70 / 5.39 / 5.68 ms (57–69 cycles/byte) to **1.70 / 1.93 / 2.00 ms** (20.5–24.2 cycles/byte) on
platinum / nsmb / mkds (**64% less**, 2.76–2.84x faster). Verified by `inflate` (including 6,000 random/damaged streams
against zlib under ASan+UBSan) and `rom_cache`.

**Today (at audit time).** `src/rom/inflate.c` (157 lines) decodes `.ndz` pages of 32 KB in 4.6 to 5.9 ms each (56 to 71 cycles a byte):
platinum 4.61, nsmb 5.72, mkds 5.89. The work happens inside the frame that misses the page.

**Measured with a second decoder** (nsmb checked again, same bytes out): 2.48 / 3.14 / 3.29 ms, 45% less.

**How to build it.** Same contract as `rom_inflate` (exactly `dlen` bytes and 0, else -1), different inner loop:
1. One 32-bit table entry a symbol: bits 0-7 = bits to drop, 8-15 = what it is, 16-31 = value. Kinds: literal; length or
   distance (with its count of extra bits); end of block; link to a second-level table (with its size); invalid.
2. First-level tables of 9 bits (literal / length) and 7 bits (distance), second-level tables behind them in the same array
   (512 + 852 and 128 + 592 entries are enough for any legal set). Build them from the code lengths in canonical order. Refuse an
   over-subscribed set; mark the unused codes of an incomplete one invalid.
3. Fill the bit buffer a halfword at a time whenever fewer than 16 bits are left. This is what makes it fast on ARMv5, where
   an unaligned word cannot be loaded.
4. Two loops. The fast one runs while at least 12 input bytes and 260 output bytes remain and checks nothing per byte. The careful
   one does one symbol at a time near both ends, with every bound checked; it also handles an odd input address.
5. Copies: distance 1 and more than 8 bytes with `memset`; same alignment and distance of 4 or more by words; else three bytes a turn.

**Traps.** Check the distance against the bytes already written in both loops. The careful loop may leave up to 24 bits in the
buffer, so the fast loop's fill must only add below 16. Count bytes read past the input and fail if they were really used.

**Test.** Against zlib on the PC under ASan and UBSan: real pages of several games, every page cut short at random, bits flipped,
random input (the prototype went through 75,000 such streams: no difference, nothing wrongly accepted). Suites `ndz`, `rom_cache`.

---

## A3. Automatic frame skip and 30 Hz games

Issue: [#72] (1.17).

**Today.** [`pacer.c:95`] lets automatic mode leave out at most `floor_of()` frames in a row, default 1 ([`config.c:19`],
`PACER_FLOOR_DEFAULT`). Platinum, and many other DS games, make a new 3D picture only every second frame; the frame between costs
almost nothing. Leaving out every second frame saves nothing there.

**Measured** (checked again, first 120 frames): against `render=1`, `render=2` changes platinum by +0.04 ms and plat-walk-long by
-0.02; `render=4` gives -6.18 and -5.04. For NSMB (60 Hz) `render=2` does give 2.3 ms. SIMULATED with the shipped pacer and these
costs: Platinum runs at 44.0 fps of game speed in Auto today, 52.0 if the floor counted new pictures (11 new pictures a second
in place of 18), 41.5 with skipping off.

**How to build it.**
1. Count *new* pictures, not frames. The frame a game repeats its picture in is known after the fact (`nds_core_frame_gen` did not
   change); keep a short history (say 16 frames) of "new or repeated" for drawn frames, and of the cost of each.
2. When the history shows a steady pattern of one new picture in N, let the floor be `skip_max` *new pictures*: at most
   `skip_max * N + (N - 1)` frames in a row, and place the drawn frame on the frame that has the new picture.
3. A skipped frame gives no generation. Keep the pattern through skips by the frame count, and draw one full period now and then
   to check it (a game changes from 30 to 60 Hz at a scene change). When in doubt fall back to today's rule.
4. The render plan has to know eight frames ahead (`pacer_draw_ahead`, `nds_core_set_render_ahead`), because the core skips the geometry
   of frames that will not be shown. Any new rule must keep that promise: every frame announced as skipped must be skipped.
5. Say in the menu text ([`menu.c:722`]) what the number now counts.

**Traps.** Do not judge by cost alone: a light frame also happens in 60 Hz games. Mode "Off with sound" shares `floor_of()`.
**Test.** The pacer's own simulation test (2,000 frames in 8 modes, EXP-0026) with 30 Hz, 20 Hz and mixed patterns; `check-pacer`.

---

## A4. Touchpad scan

Issue: [#73] (1.18).

**Today.** `platform_poll()` ([`platform_nspire.c:459-463`]) runs `touchpad_scan()`, an I2C transfer, every frame. DESIGN.md 2.5 says:
"If the probe shows `touchpad_scan` costs more than 0.3 ms, scan every other frame." EXP-0099 measured the input bucket at 0.49 ms
on the calculator; the rest of that bucket is small. The rule was never applied.

**How to build it.** Skip the scan when nothing can use its result. All of these must hold: in a game (not in a menu), one screen shown
and it is the top one, "Touch peek" off, no pointer showing, and *no action bound to an arrow key or the pad's click* (keys 113 to
120 and "click"): the arrows are read through the pad on this model, and any key can be rebound in Settings. Work the last one out when the key
map changes, not every frame. Otherwise scan every second frame while the pad is not touched, and every frame while it is.

**Traps.** `pad_report` must be cleared when scanning stops, or the last arrow stays pressed. The first scan after entering a
menu must not make a key edge: scan once and copy the result into `keys_old` as well.
**Test.** The scripted front end tests with a pad script; on the calculator the logger's `pad_t` / `pad_n` counters give the time before and after.

---

## A5. Sound hand-over

Issue: [#82] (2.8).

**Today.** After the mixer, `audio_pump` ([`audio.c:106`]) applies the volume in one pass (`audio_apply_volume`), resamples from 32,728 Hz to the
device's rate (`resampler_run`), and puts the samples into the ring one by one (`ring_put`, [`third_party/nspire-usbaudio/src/pcm.c:44`]). The USB
callback takes them out one by one (`ring_get`, [`pcm.c:60`]) and writes the packet byte by byte (`pcm_write`, [`pcm.c:193`]).

**Measured** at 48 kHz: 0.288 + 0.167 = 0.455 ms a frame; with the approach below 0.178 + 0.051 = 0.229. Samples and packets are identical at
44.1, 48 and 96 kHz (checked again).

**How to build it.**
1. Put the gain into the resampler: multiply each *input* sample by the gain (`>> 12`) as it becomes `cur`, then interpolate. This is the same
   arithmetic in the same order as volume first, resample after, so the output is bit-identical. Keep the first-call rule (`primed`).
2. Store the output pair as one word.
3. `ring_put` / `ring_get`: the ring is a power of two, so a block is at most two pieces: `memcpy` each, then a compiler barrier, then
   the index. The writer changes only `wr`, the reader only `rd`.
4. For the usual device (16-bit, stereo, full volume) copy straight from the ring into the packet, and fill the rest with zeros when it runs dry.
   Every other format keeps `pcm_write`.
5. `pcm.c` is vendored byte for byte. Put the new functions in our own wrapper (`src/app/dev/usbsound.c` or the audio OS file) and choose them there.

**Test.** `fe_sound`, plus old against new for each rate, each volume step and packet lengths that cross the ring's end.

---

## A6. ROM page reads

Issue: [#74] (1.19).

**Today.** A page fill is `fseek` + `fread` ([`romsrc.c:95`], [`ndz.c:176`]) on a buffered `FILE`. Ndless's `_fstat` returns ENOSYS (`libsyscalls/stdlib.cpp:326`), so
newlib falls back to a 1 KB buffer and cannot skip needless seeks. COUNTED with the toolchain's own newlib and Ndless-like stubs: 31 to 44 OS reads
of 1 KB and 2 OS seeks for each page; the first seek goes back over what was left in the buffer. For one NSMB session: 9,132 reads and 588
seeks today, 639 and 180 with the approach below, same bytes.

**How to build it.** `setvbuf(f, NULL, _IONBF, 0)` right after each `fopen` of the ROM or `.ndz` part: newlib then reads straight into the target with one OS
call. Remember where the file stands (one `uint32_t` a file, `~0` after any error) and seek only when the next read is somewhere else. Reset the
remembered position after `file_size()` and when a new part is opened. [`noods_core.cpp:584`] already does this for save states.

**What is not known.** The time. The repo's own fit says 6.6 ms a call and about 85 ms a far seek; [`tools/calc_probe/probe_core.c:86-88`] starts its clock *after* the
`fseek`, so its "random read 9.5 ms" (used by `tools/speed/rom_miss.c`) leaves the seek out. Move the clock before the seek first, run the probe, then time a
session. This goes well with the roadmap's Wave 0 run. SIMULATED with today's fit: NSMB from boot stalls 4.1 ms a frame on average with 115 frames over 50 ms, 85% of it seeks.
Reading ahead did not help in the simulation; a smaller page cache made it clearly worse (platinum 13.2 s of stalls at 4 MB, 20.8 at 2 MB, 25.4 at 1 MB).

---

## A7. USB drive transfers

Issue: [#85] (2.11).

**Today.** [`third_party/nspire-usbms/usbms_nspire.c:513`] waits for a transfer with `sleep_tick()`, which gives the CPU to the OS for a whole 10 ms tick. A SCSI read is three
transfers (command, data, status), so about 30 ms a ROM page whatever its size (ESTIMATED from the code).

**How to build it.** Wait the way the sound driver does: `irq_window()` ([`usbsound.c:155`]) opens the interrupts for a bounded spin and returns as soon as the completion has run; sleep a tick
only when nothing came within, say, 1 ms. The file is vendored: pass the wait function in, as `ua_stop(void (*sleep_tick)(void))` already does. Then read more per command: 64 KB in place
of 32 cut a recorded NSMB session from 353 commands to 241.
**Trap.** The comments in `usbsound.c` list which interrupts must stay off (the keypad line, R6). Follow them. Needs a calculator.

---

## A8. The micro-TLB

Issue: [#87] (2.13).

**Today.** The CPU looks addresses up in 8 entries for code and 8 for data before the main table (EXP-0101); a miss costs 10 to 12 cycles. EXP-0101 ends with "An emulator that keeps what a
frame uses in fewer megabytes would miss less. Not tried."

**Ceiling, measured in the model** (checked again for two scenes): with no micro-TLB cost at all platinum -0.73 ms, plat-walk-long -0.74, nsmb -0.99, mkds -1.82. With 16 entries in place of 8 still -0.58 / -0.59 / -0.71 / -1.45.

**Where to start.** This is a ceiling, not a plan. First count, for one frame, the distinct 1 MB sections and 4 KB pages of code and data in the order they are used (the plugin has `pages=1` and
the TLB counters). The likely levers: allocate the Core, the JIT arenas, the texture cache and the page cache next to each other in as few megabytes as possible (one 16 to 20 MB block taken at start and carved up);
keep what is remapped to on-chip memory in one megabyte, because a remapped megabyte uses one entry per 4 KB page; and give the hot stretch one 64 KB entry, which level 3 already does.

[#70]: https://github.com/jadenmcdaniels/NDSpire/issues/70
[#71]: https://github.com/jadenmcdaniels/NDSpire/issues/71
[#72]: https://github.com/jadenmcdaniels/NDSpire/issues/72
[#73]: https://github.com/jadenmcdaniels/NDSpire/issues/73
[#74]: https://github.com/jadenmcdaniels/NDSpire/issues/74
[#82]: https://github.com/jadenmcdaniels/NDSpire/issues/82
[#85]: https://github.com/jadenmcdaniels/NDSpire/issues/85
[#87]: https://github.com/jadenmcdaniels/NDSpire/issues/87
[#115]: https://github.com/jadenmcdaniels/NDSpire/issues/115
[`app.c:383-417`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/app/app.c#L383-L417
[`audio.c:106`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/app/audio.c#L106
[`config.c:19`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/app/config.c#L19
[`menu.c:722`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/app/menu.c#L722
[`ndz.c:176`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/rom/ndz.c#L176
[`noods_core.cpp:448`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/noods_core.cpp#L448
[`noods_core.cpp:584`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/noods_core.cpp#L584
[`pacer.c:95`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/app/pacer.c#L95
[`pcm.c:193`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/third_party/nspire-usbaudio/src/pcm.c#L193
[`pcm.c:60`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/third_party/nspire-usbaudio/src/pcm.c#L60
[`platform_nspire.c:279`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/app/platform_nspire.c#L279
[`platform_nspire.c:459-463`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/app/platform_nspire.c#L459-L463
[`romsrc.c:95`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/app/romsrc.c#L95
[`src/app/app.c:1096-1111`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/app/app.c#L1096-L1111
[`third_party/nspire-usbaudio/src/pcm.c:44`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/third_party/nspire-usbaudio/src/pcm.c#L44
[`third_party/nspire-usbms/usbms_nspire.c:513`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/third_party/nspire-usbms/usbms_nspire.c#L513
[`tools/calc_probe/probe_core.c:86-88`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/tools/calc_probe/probe_core.c#L86-L88
[`usbsound.c:155`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/app/dev/usbsound.c#L155
