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

Licence texts: `LICENSE` (GPL-3.0), `LICENSES/CC0-1.0.txt`, `LICENSES/GPL-2.0.txt`, `LICENSES/FatFs.txt`,
`LICENSES/BSD-2-Clause-Spleen.txt`, `LICENSES/OFL-1.1-IBM-Plex-Mono.txt`.

## Third-party parts

| Part | Where | Author | Licence | Origin |
|---|---|---|---|---|
| NooDS emulation core | `src/noods/core/`: 26 files unchanged and 35 modified from upstream, each keeping its notice "Copyright 2019-2026 Hydr8gon"; `src/noods/LICENSE` | Hydr8gon (Sean Maas) and NooDS contributors | GPL-3.0-or-later | https://github.com/Hydr8gon/NooDS at 4cb1439, with build patches (`src/noods/PROVENANCE.md`). Its `hle/hle_bios.cpp` carries upstream's tables "taken from the open-source DraStic BIOS" and "the open-source Cult of GBA BIOS"; `src/noods/core/hle/snd_drv.cpp` repeats two of those tables. |
| NooDS passages inside NDSpire files (GPL-only until replaced; #115 part 2) | `src/video/geom/geom_ref.cpp/.h`, `src/video/geom/geom_kernels.h`, `src/video/geom/geom_v35_fast.cpp`; `src/video/r3d/r3d_raster.c`, `r3d_kernels.h`, `r3d_finish.c`, `r3df_tex.c`, `r3dx_setup.c`, `r3df_span.c`; `src/video/g2d_bg.c`; `src/core/cpu/interp_glue.cpp`, `noods_tables.h`; `tests/suites/divsqrt/`, `tests/suites/banner/`, `tests/suites/spu_mix/` | Hydr8gon (Sean Maas) and NooDS contributors; NDSpire's author | GPL-3.0-or-later | NooDS (`src/core/`): test references, generated decode tables, run loops, and renderer/geometry passages kept inside NDSpire files. Not covered by the CC0 dedication until replaced. |
| melonDS ARM interpreter (test oracle only, not in the program) | `tests/oracle/melonds_arm/` (`ARMInterpreter*.cpp/.h`, `ARM_InstrTable.h`, `LICENSE`; the `shim/` headers are cut-down melonDS headers; `mel_oracle.*` drives them) | melonDS team | GPL-3.0-or-later | https://github.com/melonDS-emu/melonDS (`src/`), copied unchanged but for two marked one-line fixes (`ARM_InstrTable.h`, `ARMInterpreter_ALU.cpp`) |
| Game database | `data/gamedb.bin` (built by `tools/gamedb.py`, embedded in the program; also inside `tests/suites/ndz/small.ndz`) | melonDS team; SeedlessDS's additions | GPL-3.0-or-later | SeedlessDS's `game_database.xml`, generated from melonDS's game list (ROMList); only game codes, save types and sizes, and flash chip IDs are kept |
| gpSP, TI-Nspire port (upstream parts only) | The cache-maintenance sequence in `src/core/jit/jit.c` (`jit_write_code`, `jit_flush_caches`); the key table and names in `src/app/platform.h` and `src/app/keymap.c` | gpSP by Exophase; the libretro gpSP and lr-gpsp-nspire contributors (andymcca) | GPL-2.0-or-later | the Nspire port of gpSP (revision "r19"); details in `src/app/PROVENANCE.md` |
| Ndless OS version ID table | The calculator OS ID lookup tables in `src/app/platform_nspire.c` and `src/app/dev/nspire_os.c` | Ndless contributors | MPL-1.1 | Ndless OS version ID list. Not covered by the CC0 dedication until replaced. |
| NitroSDK routine patterns | `src/core/jit/jit_tpl_arm.S` (guest instruction words used to match SDK routines) | Nintendo (routine instruction words) / NDSpire's author (host templates) | GPL-3.0-or-later | Not covered by the CC0 dedication until instruction words are replaced with hashes (#115). |
| Build fix from PR #18 | `tools/pgo_cc.sh`, `mk/pgo.mk`, `tools/calib/test_pgo.py` | yongha-h; NDSpire's author | GPL-3.0-or-later | PR #18 stale-PGO fallback; excluded from CC0 pending written confirmation on #18. |
| FatFs | `third_party/nspire-usbms/fatfs/` | ChaN | FatFs licence, BSD-style 1-clause (`fatfs/LICENSE.txt`, `LICENSES/FatFs.txt`) | http://elm-chan.org/fsw/ff/ |
| Spleen font (bitmaps) | `src/app/fonts.h` | Frederic Cambus | BSD-2-Clause (in the file; `LICENSES/BSD-2-Clause-Spleen.txt`) | https://github.com/fcambus/spleen |
| IBM Plex Mono (bitmaps) | `src/app/ui_font.h`; `docs/fonts/` | IBM Corp. | SIL Open Font License 1.1 (`docs/fonts/IBMPlexMono-OFL.txt`, `LICENSES/OFL-1.1-IBM-Plex-Mono.txt`); "Plex" is a Reserved Font Name: the bitmaps are the program's glyphs, not a font offered under that name | IBM Plex Mono 12 px Regular and Medium, as rendered for the gpSP Nspire port's menus |
| SeedlessDS-Core (a reconstruction of DraStic r2.6.0.4a) | `src/core/cpu/thumb2arm.c/.h` (a port of its `cpu/arm.c:485-800`, rewritten), `src/core/cpu/analyze.c/.h` (a rewrite from the rules of its `cpu/jit-arm64/analyze.c`) | SapphireRhodonite and the respective authors; DraStic-derived code retains the attribution to its original authors, including Exophase | GPL-3.0-or-later per SeedlessDS-Core's LICENSING.md, for its "original or authorized project code" | SeedlessDS-Core `src/`. Not covered by the CC0 dedication. |

Speed-model and test material that is not code: the bench input scripts (`tests/suites/noods_games/*.keys`,
`tools/speed/games/`), the frame and sound hashes (`docs/GOLDEN.md`, `tests/suites/*/ref_*.txt`) and the synthetic test
ROM inside `tests/suites/ndz/small.ndz` (generated by `tests/suites/ndz/gen_vectors.py`) are NDSpire's own. No game,
BIOS or firmware image, and nothing derived from a commercial game's data, is in the tree.

## NDSpire's own files (GPL-3.0-or-later and CC0 1.0)

Everything not listed in the table above was written by NDSpire's author—either directly for NDSpire or brought over
from the author's own TI-Nspire commits in the gpSP r19 and PocketSNES ports and the author's own USB libraries—and is
offered under both licences (GPL-3.0-or-later as part of NDSpire, and CC0 1.0 Universal on its own):

- `src/core/` (the block interpreter, the JIT, the core's stack, and the on-chip memory mover `src/core/sram/sram.c`),
  except the gpSP cache-maintenance sequence in `src/core/jit/jit.c`, the NitroSDK words in
  `src/core/jit/jit_tpl_arm.S`, the NooDS passages in `src/core/cpu/interp_glue.cpp` and `noods_tables.h`, and the
  SeedlessDS-Core files (`thumb2arm.*`, `analyze.*`) named above;
- `src/video/` (the 2D and 3D renderers, geometry), except the files containing NooDS passages named in the table above
  (`geom_ref.*`, `geom_kernels.h`, `geom_v35_fast.cpp`, `r3d_raster.c`, `r3d_kernels.h`, `r3d_finish.c`, `r3df_tex.c`,
  `r3dx_setup.c`, `r3df_span.c`, `g2d_bg.c`);
- `src/rom/` (`.ndz`, inflate, ROM cache, banner, game database reader), `src/fe/`, `src/prof/`, `src/common/`,
  `src/core_stub/`, `src/platform/` (including `src/platform/arm_qemu/newlib_shim.c`, written by NDSpire's author);
- `src/app/` (including the author's own frontend, UI kit, USB device layer, and clock-switch commits originally
  developed in the author's gpSP r19 and PocketSNES ports; see `src/app/PROVENANCE.md`), except `fonts.h` (Spleen),
  `ui_font.h` (IBM Plex Mono), the gpSP key table/names in `platform.h` and `keymap.c`, and the Ndless OS version ID
  tables in `platform_nspire.c` and `dev/nspire_os.c`;
- `third_party/nspire-usbaudio/`, `third_party/nspire-usbshim/`, `third_party/nspire-usbms/` (excluding `fatfs/`):
  NDSpire's author's own TI-Nspire USB libraries (also published separately under the Unlicense; dedicated here under
  CC0 1.0 as well; see `third_party/README.md`);
- `src/noods/`: `noods_core.cpp`, `rtc_fixed.cpp`, `devices.h`, `nothreads.h`, and the new core files
  `core/gpu/exact_div.cpp/.h`, `core/gpu/gpu_2d_g2d.cpp`, `core/hle/snd_drv.cpp/.h` (but the two BIOS tables it
  repeats), `core/hle/snd_hle.cpp/.h`, `core/hle/snd_shadow.cpp`, `core/io/spu_arm.S`. They extend NooDS's classes; as
  part of the program they are GPL-3.0-or-later like the rest. NDSpire's changes inside NooDS's own files are offered
  under NooDS's licence (GPL-3.0-or-later) only;
- `tests/` (except `tests/oracle/melonds_arm/` and the NooDS reference passages in `tests/suites/divsqrt/`,
  `tests/suites/banner/`, and `tests/suites/spu_mix/`), `tools/` (including `tools/calc_speed/arm926.c` and
  `tools/calc_nn.c`, except `tools/pgo_cc.sh` and `tools/calib/test_pgo.py` pending #18), `mk/` (except `mk/pgo.mk`
  pending #18), `Makefile`;
- `docs/` (except `docs/fonts/IBMPlexMono-OFL.txt`), `README.md`, this file.

Note on `tools/calc_nn.c`: the source file is NDSpire's author's own work (CC0 1.0), but building the optional host
utility (`make calc-nn LIBNSPIRE=DIR`) links against external `libnspire` (GPL-3.0). Compiled `calc_nn` binaries are
not shipped in releases.

## Not included

The development history and its working notes (DEVNOTES, FINDINGS, TESTING, the review notes) are not part of the
public tree. Games, the DS BIOS and firmware are never included; the program uses NooDS's HLE BIOS.
