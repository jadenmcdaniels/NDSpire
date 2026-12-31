# src/app provenance

The frontend (DEVNOTES.md "Frontend F1"). Donor: the frontend of the same author's PocketSNES port for these
calculators (its `frontend/` directory, revision f166d34; the frontend files are the author's own code and contain no
Snes9x code). The gpSP Nspire port (revision "r19", 70e9ce2) was read for the look and the files layout; no file was
copied from it in F1. Licences: LICENSING.md.

| File | From | Changes |
|---|---|---|
| fonts.h | frontend/fonts.h | none (Spleen 6x12, 8x16, 12x24, BSD-2 licence text kept in the file) |
| rotate.c, rotate.h | frontend/rotate.cpp, rotate.h | built as C; no code change |
| selfstore.c | frontend/selfstore.cpp | built as C; magic "PSNESCFG" -> "NDS4NCFG"; one comment (no copy in a files folder) |
| selfstore.h | frontend/selfstore.h | SELFSTORE_SIZE 8192 -> 4096; comment |
| draw.c | frontend/draw.cpp lines 1-211 | built as C; draw_icon and the gpSP ui_* glue (draw.cpp:212-274) left out |
| draw.h | frontend/draw.h | rewritten: DESIGN.md section 4 colours (gpSP dark slate), no icons |
| platform.h | frontend/platform.h | rewritten and cut down: key numbers kept (subset), one persistent screen + present with dirty rectangles and a full generation, touchpad state, paths, script hooks |
| platform_nspire.c | frontend/platform_nspire.cpp | new file using its pieces: lcd_is_portrait (459-475), flush_dcache (129-136), the flip present (784-833, 878-942: LCD_CURRENT wait, LCD_BASE flip, 3 portrait buffers), platform_poll_keys (2414-2454); the timer is a simplified form of timer_nspire.cpp's CX II own/borrowed modes (R12, QUIT6), see DEVNOTES |
| platform_host.c | frontend/platform_host.cpp | new file after its idea and script language (header comment 1-60: wait, press, shot, cost, drawcost, screen, select); PNG writer after write_png (227-285); no SDL |
| keymap.c | frontend/keys.cpp key_names (9-20) | key names kept; the table and defaults are DESIGN.md 2.5's |

Everything else in this directory (app.c, audio.c, config.c, gamelist.c, layout.c, pacer.c, romsrc.c, saves.c,
ui.c, platform_common.c and their headers) is new.

## Frontend F2: the USB device layer (src/app/dev, SOUND=1)

Donors: the author's own frontend commits in the gpSP Nspire port r19 (70e9ce2) and the PocketSNES port's frontend
(f166d34; `frontend/`, `frontend/dev/`), relabeled under CC0 1.0 here (GPL-3.0-or-later as part of NDSpire; the Ndless
OS version ID table in `dev/nspire_os.c` remains excluded).
The libraries: third_party/README.md.

| File | From | Changes |
|---|---|---|
| dev/nspire_os.c, .h | gpSP r19 nspire_os.c, .h | none |
| dev/nspire_exit.c, .h | gpSP r19 nspire_exit.c, .h | none (its nspire_usbquiet.h is compat/nspire_usbquiet.h -> dev_quiet.h) |
| dev/nspire_usbport.c, .h | gpSP r19 nspire_usbport.c, .h | none |
| dev/nspire_audio_os.c | gpSP r19 nspire_audio_os.c (= PocketSNES's) | none |
| dev/compat/*.h | PocketSNES frontend/dev/compat (idea) | new one-liners including dev_compat.h |
| dev/dev_compat.h, .c | PocketSNES frontend/dev/dev_compat.h (names and signatures) | cut to what the four files use; ours |
| dev/dev_exit_wraps.c | PocketSNES frontend/dev/dev_exit_wraps.c:66-85 | the backstop wrap only (the abort wrap is platform_nspire.c's) |
| dev/usbsound.c, .h | PocketSNES frontend/dev/nspire_audio.c (gpSP r18 7baa00e + PocketSNES's changes) | the functions named a:N in the file taken; rate control, Bluetooth, bank, per-second log left out; the idle/prime switch ours |
| dev/devices.c | PocketSNES frontend/devices_nspire.c devices_start/quit/abort | the sound's steps only; ours otherwise |
| dev/dev_quiet.c, .h | gpSP r19 nspire_usbquiet.c/.h (the rule, act_core, wait) | the tree's words ours (no pad glue, no Bluetooth) |
| dev/dev_log.c | PocketSNES frontend/dev/dev_log.c (idea) | new: a 96-line RAM ring, one file |
| dev/dev_host.c | PocketSNES frontend/devices_host_audio.c (the fake adapter) and devices_host.c (the OS's sleeps) | adapted: resource counts, set-up time, stuck callback, raw capture, exit fakes |
| usbdev.h, devices_none.c | PocketSNES frontend/devices.h (its places in the frame loop) | new, sound only |
| ptimer.c, .h | gpSP r19 R12 / PocketSNES timer_nspire.cpp:12-20 (the borrow rule) | new code |

## Frontend F3: the r19 look (src/app, 2026-11-28)

Donor: the author's own frontend commits in the gpSP Nspire port r19 (70e9ce2; relabeled under CC0 1.0 here, except the
IBM Plex Mono bitmaps in `ui_font.h` and `docs/fonts/`); its docs/ui/r19.txt is the specification followed.

| File | From | Changes |
|---|---|---|
| ui_font.h | nspire_ui_font.h lines 1982-2451 (ui_font_small, ui_font_small_strong: IBM Plex Mono, OFL 1.1) | data unchanged; names ui_ -> uk_ (src/app/dev has ui_* symbols of its own), ui_font_small -> uk_font, ui_font_small_strong -> uk_font_bold; a header comment |
| docs/fonts/IBMPlexMono-OFL.txt | docs/fonts/IBMPlexMono-OFL.txt | none (the font's licence) |
| uikit.c, uikit.h | nspire_ui.c: blend (70-78), the text layout and glyph drawing (267-385), ui_fit (795-841, without its prefix table), the wrap (853-915, simplified), ui_nav (1041-1076), ui_path (985-1024), the band's legends and ui_band/ui_footer/ui_footer_status (1102-1196), ui_scrollbar (1227-1239), ui_blit, ui_scale with spans/spans32 (1241-1402, its 1-3 tap special cases folded into the general loop), ui_picture_fit's grey print (1405-1439), ui_when (1574-1619), ui_scroll_after and ui_line_text (1639-1677); nspire_ui_screens.c: tile_name (126-148), tile/tile_w/tile_x (521-664) | C99 and uk_* names; the colours as constants (r19's plain theme: white, black, the one grey #545454); the picked block takes the game's accent (new: uk_accent_of, uk_ink_on); pictures 96x72 (r19: 96x64); é drawn as E; the battery left out (no platform call for it); uk_icon_2x and uk_frame new |
| menu.c (keypad drawing) | nspire_ui_screens.c kp_keys, kp_letters, kp_letter_caps, kp_draw_key, kp_draw, keys_line (1040-1217) | the key numbers are the same (platform.h = gpSP's); the rows are this program's actions; the touchpad drawn as the touchscreen (no arrows) |
| keymap.c keymap_drop_clashing_defaults | nspire_keys.c keys_drop_clashing_defaults (192-202) | over "an action the settings did not name" rather than gpSP's action-index cut |

New in F3, no donor code: menu.c (the screens and their keys, after r19.txt's rules and gui.c's behaviour),
thumbs.c/.h (the states' pictures file), platform_nspire_ui.c (platform_time), the PC script commands select (the
snake walk), nav and expect (platform_host.c), tests/suites/fe_ui, tools/ui_shots.

## The USB drive (branch fe/usbdrive, 2026-11-29)

Donors: the PocketSNES port's frontend (f166d34), the gpSP Nspire port r19 (70e9ce2, read), nspire-usbms 3dc1de2
(third_party/README.md).

| File | From | Changes |
|---|---|---|
| dev/nspire_drive.c, .h | PocketSNES frontend/dev/nspire_drive.c, .h (gpSP 40b8f5f + PocketSNES's marked lines) | none |
| dev/nspire_drive_os.c | PocketSNES frontend/dev/nspire_drive_os.c (gpSP c6e5d49 = r18 7baa00e) | none |
| vfs.c, vfs.h | PocketSNES frontend/vfs.c, vfs.h | marked "nds4nspire:": usbdev.h for devices.h, devices_call_begin/end for devices_save_call_begin/end, .nds/.ndz names |
| dev/devices.c (the drive's parts, the bracket) | PocketSNES frontend/devices_nspire.c devices_start :204-210, devices_menu_tick :993-1015, devices_quit :1129-1146, devices_abort :1533-1544, devices_save_call_begin/end :905-971, devices_drive_* :1588-1790; dev_link_stub.c dev_link_driver_registered | rewritten in C, the drive's and the sound's parts only |
| dev/usbsound.c usbsound_os_call_begin/_end, serve_ahead | PocketSNES frontend/dev/nspire_audio.c a:585-676 (gpSP final/pace6) | over this file's ring and states; no fade-in, no work-peak measure |
| dev/dev_host.c (the drive's part) | PocketSNES frontend/devices_host.c :572-690 (drive_image_of, plug, pull) | an OS sleep per transfer (the transport wrapped), late offers, the faults' script lines |
| gamelist.c, menu.c (the drive's items) | gpSP r19 nspire_ui_screens.c folder_name / grid_cell, nspire_drive_page.c (its words), docs/ui/r19.txt 1-2 | in this program's GAMES grid |
| dev/nspire_usbcycle.c | gpSP r19 70e9ce2 nspire_usbcycle.c (`git show`; = PocketSNES frontend/dev/nspire_usbcycle.c) | none (review-usbdrive 9) |
| dev/dev_usbwatch.c, .h | PocketSNES frontend/dev/nspire_usbpad_glue.c watch_awake / awake_end :1977-2005, watch_phy :2012-2093, hub_watch :2934-3060, hub_poll :3431-3612, the hub's tick :4110-4151, nspire_usbpad_tree :4036-4055 (gpSP r19's) | without the pad driver; review-usbdrive2: the donors' parts exactly; ours: the bus learnt once, a dead hub said and nothing else (no power restart, no probe, no wedge watch, no come-up restart, no burst) |
| dev/nspire_drive_os.c, dev/nspire_audio_os.c nspire_*_os_device | ours (one word each, for dev_usbwatch.c) | added at the end of gpSP's wrappers |
| dev/dev_host.c (TI's suspend, `--sleepy`) | the model of gpSP's host_usbpad.c "pad sleepy on" (gpSP DEVNOTES "Hub 2") | ours, in this file's fake OS |

New, no donor: usbfile.c/.h, romsrc.c's drive part, menu.c menu_drive_lost, app.c drive_lost and the list's folders,
saves.c's drive part (HELD, STAGE; its MARK reconcile and `.id` guard are gpSP's rules, DEVNOTES:8343-8354 and nspire_states.c
ZIP-6, written anew), app.c's drive state page, thumbs.c through vfs.h, heapneed.c heap_need_add_drive, tools/usbdrive/measure.sh,
tests/suites/fe_usb, usb_saves, usbms_lib, fe_usb_games, fe_api5.

## CPU speed (branch fe/clock1, 2026-11-29)

Donor: the author's own commits in the gpSP Nspire port r19 (70e9ce2; the three files last changed in 474e6f9; relabeled
under CC0 1.0 here), itself from the PocketSNES port (its frontend/clock_switch_nspire.S: the same file but one comment
line).

| File | From | Changes |
|---|---|---|
| dev/nspire_clock.c | gpSP nspire_clock.c (md5 b8544500...) | the marker's two names only (lines 65-66, "nds4nspire:"): nds4nspire_clock.run / .tns |
| dev/nspire_clock.h | gpSP nspire_clock.h | none |
| dev/clock_switch_nspire.S | gpSP nspire/clock_switch_nspire.S | none |
| dev/nspire_clock_glue.c (switch_clock, cx_switch_clock under NSPIRE_CLOCK_FAKE_HW) | gpSP tests/host/frontend_tests.c:4204-4265 (the fakes and the fake registers) | the stuck step, the freeze, the refusals' kinds, the timer re-timing call added; the rest of the file ours |

New, no donor: dev/nspire_clock_compat.h, the rest of dev/nspire_clock_glue.c, clockmode.c/.h, the write hook in dev/dev_quiet.c, the lines in saves.c, app.c,
menu.c, config.c/h, proflog.c/h, platform_nspire.c (the re-timing after a switch follows gpSP's nspire_timer_recheck /
nspire_cx2_timer_hz idea), platform_host.c; the tests in fe_units, fe_ui, fe_e2e.
