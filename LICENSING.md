# Licensing

## The program

NDSpire as a whole (the source tree and every binary built from it, such as `_NDSpire.tns`) is licensed under the
**GNU General Public License, version 3 or (at your option) any later version** (`LICENSE`). It has to be: its core
is NooDS (GPL-3.0-or-later), and a modified version of it stays under the GPL.

Parts of the tree come from other projects and keep their own licences, all compatible with GPL-3.0-or-later. The
files written for NDSpire itself are **in addition** dedicated to the public domain under **CC0 1.0 Universal**
(`LICENSES/CC0-1.0.txt`): you may use those files on their own under CC0, or as part of NDSpire under the GPL. The CC0
dedication covers only what NDSpire's author wrote; it never extends to a third-party part, even where such a part
sits inside an NDSpire file (each such case is named below).

Licence texts: `LICENSE` (GPL-3.0), `LICENSES/CC0-1.0.txt`, `LICENSES/GPL-2.0.txt`, `LICENSES/Unlicense.txt`,
`LICENSES/FatFs.txt`, `LICENSES/BSD-2-Clause-Spleen.txt`, `LICENSES/OFL-1.1-IBM-Plex-Mono.txt`.

## Third-party parts

| Part | Where | Author | Licence | Origin |
|---|---|---|---|---|
| NooDS emulation core | `src/noods/core/`: 26 files unchanged and 35 modified from upstream, each keeping its notice "Copyright 2019-2026 Hydr8gon"; `src/noods/LICENSE` | Hydr8gon (Sean Maas) and NooDS contributors | GPL-3.0-or-later | https://github.com/Hydr8gon/NooDS at 4cb1439, with build patches (`src/noods/PROVENANCE.md`). Its `hle/hle_bios.cpp` carries upstream's tables "taken from the open-source DraStic BIOS" and "the open-source Cult of GBA BIOS"; `src/noods/core/hle/snd_drv.cpp` repeats two of those tables. |
| melonDS ARM interpreter (test oracle only, not in the program) | `tests/oracle/melonds_arm/` (`ARMInterpreter*.cpp/.h`, `ARM_InstrTable.h`, `LICENSE`; the `shim/` headers are cut-down melonDS headers; `mel_oracle.*` drives them) | melonDS team | GPL-3.0-or-later | https://github.com/melonDS-emu/melonDS (`src/`), copied unchanged but for two marked one-line fixes (`ARM_InstrTable.h`, `ARMInterpreter_ALU.cpp`) |
| Game database | `data/gamedb.bin` (built by `tools/gamedb.py`, embedded in the program; also inside `tests/suites/ndz/small.ndz`) | melonDS team; SeedlessDS's additions | GPL-3.0-or-later | SeedlessDS's `game_database.xml`, generated from melonDS's game list (ROMList); only game codes, save types and sizes, and flash chip IDs are kept |
| gpSP, TI-Nspire port | `src/app/dev/nspire_os.c/.h`, `nspire_exit.c/.h`, `nspire_usbport.c/.h`, `nspire_audio_os.c`, `nspire_usbcycle.c`, `nspire_clock.c/.h`, `clock_switch_nspire.S`, `nspire_drive.c/.h`, `nspire_drive_os.c`; parts of `dev_quiet.c`, `dev_usbwatch.c`, `nspire_clock_glue.c`, `usbsound.c`, `uikit.c/.h`, `menu.c` (the keypad drawing), `keymap.c` (`keymap_drop_clashing_defaults`); `src/core/sram/sram.c`; the cache-maintenance sequence in `src/core/jit/jit.c` (`jit_write_code`, `jit_flush_caches`); the design of `src/rom/rom_cache.c` and `src/app/pacer.c` | gpSP by Exophase; the libretro gpSP and lr-gpsp-nspire contributors (andymcca); the Nspire frontend files by NDSpire's author | GPL-2.0-or-later | the Nspire port of gpSP (revision "r19"); details in `src/app/PROVENANCE.md` and `src/core/sram/PROVENANCE.md` |
| PocketSNES, TI-Nspire port: frontend | `src/app/rotate.c/.h`, `selfstore.c/.h`, `draw.c/.h`, `vfs.c/.h`, `usbdev.h`, parts of `platform.h`, `platform_nspire.c`, `platform_host.c`, `keymap.c` (key names), `dev/dev_compat.*`, `dev/dev_exit_wraps.c`, `dev/devices.c`, `dev/dev_log.c`, `dev/dev_host.c`, `dev/usbsound.c`; `src/platform/arm_qemu/newlib_shim.c`; `tools/calc_speed/arm926.c` (the qemu ARM926 cache-model plugin) | NDSpire's author | GPL-3.0-or-later here | the frontend of the same author's PocketSNES port (`frontend/`, revision f166d34). These files are the author's own code and contain no Snes9x code. |
| USB libraries | `third_party/nspire-usbaudio/`, `third_party/nspire-usbshim/`, `third_party/nspire-usbms/` (but `fatfs/`) | NDSpire's author | Unlicense (`LICENSES/Unlicense.txt`) | the author's nspire-usbaudio, nspire-usbshim and nspire-usbms libraries, vendored unchanged (`third_party/README.md`) |
| FatFs | `third_party/nspire-usbms/fatfs/` | ChaN | FatFs licence, BSD-style 1-clause (`fatfs/LICENSE.txt`, `LICENSES/FatFs.txt`) | http://elm-chan.org/fsw/ff/ |
| Spleen font (bitmaps) | `src/app/fonts.h` | Frederic Cambus | BSD-2-Clause (in the file; `LICENSES/BSD-2-Clause-Spleen.txt`) | https://github.com/fcambus/spleen |
| IBM Plex Mono (bitmaps) | `src/app/ui_font.h`; `docs/fonts/` | IBM Corp. | SIL Open Font License 1.1 (`docs/fonts/IBMPlexMono-OFL.txt`, `LICENSES/OFL-1.1-IBM-Plex-Mono.txt`); "Plex" is a Reserved Font Name: the bitmaps are the program's glyphs, not a font offered under that name | IBM Plex Mono 12 px Regular and Medium, as rendered for the gpSP Nspire port's menus |
| SeedlessDS-Core (a reconstruction of DraStic r2.6.0.4a) | `src/core/cpu/thumb2arm.c/.h` (a port of its `cpu/arm.c:485-800`, rewritten), `src/core/cpu/analyze.c/.h` (a rewrite from the rules of its `cpu/jit-arm64/analyze.c`) | SapphireRhodonite and the respective authors; DraStic-derived code retains the attribution to its original authors, including Exophase | GPL-3.0-or-later per SeedlessDS-Core's LICENSING.md, for its "original or authorized project code" | SeedlessDS-Core `src/`. Not covered by the CC0 dedication. |

Speed-model and test material that is not code: the bench input scripts (`tests/suites/noods_games/*.keys`,
`tools/speed/games/`), the frame and sound hashes (`docs/GOLDEN.md`, `tests/suites/*/ref_*.txt`) and the synthetic test
ROM inside `tests/suites/ndz/small.ndz` (generated by `tests/suites/ndz/gen_vectors.py`) are NDSpire's own. No game,
BIOS or firmware image, and nothing derived from a commercial game's data, is in the tree.

## NDSpire's own files (GPL-3.0-or-later and CC0 1.0)

Everything not listed above was written for NDSpire, and is offered under both licences:

- `src/core/` (the block interpreter, the JIT, the core's stack and on-chip memory plans), except
  `src/core/sram/sram.c`, the gpSP sequence in `src/core/jit/jit.c` and the SeedlessDS-Core files named above;
- `src/video/` (the 2D and 3D renderers, geometry), `src/rom/` (`.ndz`, inflate, ROM cache, banner, game database
  reader), `src/fe/`, `src/prof/`, `src/common/`, `src/core_stub/`, `src/platform/` (but `newlib_shim.c`);
- `src/app/`: every file and every part not named in the table (`src/app/PROVENANCE.md` lists the donor parts line by
  line);
- `src/noods/`: `noods_core.cpp`, `rtc_fixed.cpp`, `devices.h`, `nothreads.h`, and the new core files
  `core/gpu/exact_div.cpp/.h`, `core/gpu/gpu_2d_g2d.cpp`, `core/hle/snd_drv.cpp/.h` (but the two BIOS tables it
  repeats), `core/hle/snd_hle.cpp/.h`, `core/hle/snd_shadow.cpp`, `core/io/spu_arm.S`. They extend NooDS's classes; as
  part of the program they are GPL-3.0-or-later like the rest. NDSpire's changes inside NooDS's own files are offered
  under NooDS's licence (GPL-3.0-or-later) only;
- `tests/` (but `tests/oracle/melonds_arm/`), `tools/` (but `tools/calc_speed/arm926.c`), `mk/`, `Makefile`;
- `docs/` (but `docs/fonts/IBMPlexMono-OFL.txt`), `README.md`, this file.

## Not included

The development history and its working notes (DEVNOTES, FINDINGS, TESTING, the review notes) are not part of the
public tree. Games, the DS BIOS and firmware are never included; the program uses NooDS's HLE BIOS.
