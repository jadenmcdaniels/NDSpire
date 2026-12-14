# NDSpire

NDSpire is a Nintendo DS emulator for the **TI-Nspire CX II** graphing calculator. It runs as an Ndless program
(`_NDSpire.tns`): pick a game from its menu and play it on the calculator's screen and keypad, with sound through a
USB audio adapter, games from a USB flash drive, battery saves and save states.

Its emulation core is [NooDS](https://github.com/Hydr8gon/NooDS) by Hydr8gon, cut down to fit the calculator and
extended with a just-in-time ARM translator, faster 2D and 3D renderers, a sound-driver fast path and a calculator
frontend. NDSpire is free software under the GNU GPL, version 3 or later; see [License](#license).

NDSpire ships no games, BIOS or firmware. Play only games you own and dumped yourself.

## Requirements

- A **TI-Nspire CX II** (CX II, CX II-T or CX II CAS). The older CX and CX CAS are not supported: at start the program
  checks for a CX II (`is_cx2`) and a CPU clock of at least 250 MHz, and says so and quits otherwise
  (`src/fe/tns_main.c`). On USB power the calculator runs at 288 MHz at most; play on battery.
- **Ndless** installed for your OS version. The program is built with `--ndless-min 31 --ndless-rev-min 2001`
  (`mk/tns.mk`); the OS versions it recognises in its log are 5.2.0.771, 5.3.0.564, 6.2.0.333 and 6.4.0.74, and it was
  tested on 6.4.0.74.
- Free storage for the program (about 1.2 MB) and your games.
- Optional: a USB OTG adapter (micro-B) with a USB audio adapter for sound, or a USB flash drive for games, or a
  hub for both.

## Installing

Copy `_NDSpire.tns` to the calculator (TI-Nspire Computer Link, TiLP, or any other transfer tool), for example into
a folder `nds`. Start it from the documents list like any Ndless program. The program keeps its settings inside its
own file and its saves in the folder `znds4nspire_files` in My Documents (made at the first start).

## Preparing games

The program lists the games in **its own folder** (the folder `_NDSpire.tns` is in) and on a USB drive.

- **Raw dumps:** a `.nds` file works as it is. The calculator's transfer software only accepts files ending in `.tns`,
  so name it `Game.nds.tns`.
- **Packed (`.ndz`, recommended):** `tools/ndz.py` packs a dump page by page (smaller, and the save type and the
  banner are stored inside), with Python 3 on a computer:

  ```
  python3 tools/ndz.py -o out/ "My Game.nds"      # writes out/My Game.ndz
  python3 tools/ndz.py --verify "out/My Game.ndz" "My Game.nds"   # byte-exact check
  ```

  Rename the result to `My Game.ndz.tns` for the calculator. `--split MIB` writes parts (`Game.ndz`, `Game.ndz.1`, ...,
  each renamed with `.tns`) for storage with a file size limit; keep the parts together. On a USB drive use one file
  (`--split 0`, the default).
- **USB drive:** put `.nds` or `.ndz` files (no `.tns` needed) anywhere on a FAT or exFAT drive; the GAMES list
  browses its folders.

Dumps must have a decrypted secure area (an encrypted one would need the DS BIOS, which NDSpire does not use);
`ndz.py --strict` refuses any other.

## Controls (defaults)

| DS | Calculator |
|---|---|
| D-pad | 8 / 4 / 6 / 5 |
| A / B | del / var |
| X / Y | cat / frac |
| L / R | scratchpad / doc |
| Start / Select | shift / ctrl |
| Touchscreen | the touchpad moves a pointer; a click touches |
| Menu | menu or esc |
| Swap screens | tab |
| Next layout | = |
| Save / load state | S / L |
| State slot - / + | ( / ) |
| HUD (FPS counter) | H |
| Fast forward | F |

Every key can be rebound in SETTINGS > Keys (`src/app/keymap.c`). SETTINGS > More > How to play shows the current keys.

## Settings

SETTINGS holds: **Layout** (one screen, one with an inset of the other, side by side, stacked), **Swap** (which screen
comes first), **Frame skip** (Auto: every frame on time, at least one of N drawn when late; Off; or 1 of N),
**Sound** (Auto: plays when the game runs at 90% speed or more; On; Off), **Volume**, **FPS counter**, **Touch**
(Precise or Tap) and **Keys**. More: Touch peek, Sound device, Restart game, How to play, About, Speed test, and
**CPU speed** (Normal, 408, 420 or 432 MHz; a raised speed that freezes the calculator is put back to Normal at the
next start; too fast a speed can freeze it, and it then resets).

## Sound

The CX II has no speaker. NDSpire plays the game's sound through a **USB audio adapter** (USB Audio Class, plugged in
with an OTG adapter, alone or through a hub), the same driver the Nspire ports of gpSP and PocketSNES use. Without an
adapter the game runs silent, and a little faster: the sound is not mixed. SETTINGS > More > Sound device shows what
was found.

## USB flash drive

With a drive plugged in (OTG adapter, alone or through a hub), the GAMES list shows a USB DRIVE entry. Games
on the drive are read from it while they play; their battery saves and states are written to the folder
`zNDS4NSPIRE_files` on the drive. Pulling the drive during a game pauses it until the drive is back.

## Saves and states

- **Battery saves** (the game's own save) are kept in `znds4nspire_files/<game>.sav.tns` on the calculator. The save type comes from a built-in game database (`data/gamedb.bin`).
- **Save states:** five slots per game (S saves, L loads, ( and ) pick the slot), with a picture of each in the SAVES
  screen; `znds4nspire_files/<game>.st<N>.tns`.
- The settings are stored in the program file itself (`_NDSpire.tns`), so a new copy of the program starts with the
  defaults.

## Speed and known limitations

The calculator's ARM926 at 396 MHz is far slower than what DS emulators usually run on. Measured with the project's
speed model (qemu-arm with an ARM926 cache and memory model calibrated against the calculator, 396 MHz, the
default settings with the sound-driver fast path on), for this release's code:

| Scene | ms per DS frame | DS frames per second (a DS runs 59.8) |
|---|---:|---:|
| Pokemon Platinum, walking in town, from boot, sound mixed to an adapter | 39.7 | 25.2 |
| Pokemon Platinum, same walk, no audio adapter | 37.8 | 26.5 |
| New Super Mario Bros., World 1-1 | 33.0 (+1.6 OS and screen) | about 29 |
| Mario Kart DS, a race | 134.1 (+1.6 OS and screen) | about 7.4 |

These are model numbers; a calculator's own numbers depend on the OS, the storage and the game's scene. Other known
limitations:

- Mario Kart DS and other games with heavy 3D run at a fraction of full speed (7.4 DS frames per second in the table).
- A game below full speed runs slower than on a DS: every DS frame is emulated; Frame skip only leaves pictures
  undrawn.
- No wireless, no microphone, no GBA slot, no DSi mode, no cheats menu.
- An open game takes most of the calculator's free memory (about 23 MB with the 4 MB ROM cache; the cache shrinks to
  1 MB when less is free). Close other documents before starting NDSpire.
- The older CX and CX CAS (132 MHz) are not supported.

## Building from source

Toolchain: the [Ndless SDK](https://github.com/ndless-nspire/Ndless) (nspire-gcc, genzehn, make-prg) and
arm-none-eabi GCC (14.2 was used), on Linux, both on `PATH` (or set `NSPIRE_TOOLS` to a shell script that puts them
there; the scripts source it when `arm-none-eabi-gcc` is not found). The PC build needs gcc/g++ and zlib.

```
make tns        # _NDSpire.tns (and build/tns/nds4nspire.elf)
make pc         # build/pc/nds4nspire (the frontend on the PC, scripted) and build/pc/nds4nspire-headless
make arm-qemu   # build/arm-qemu/nds4nspire.elf: the calculator's code for qemu-arm -cpu arm926
make clean
```

### Tests

```
make test                 # the unit suites (host and ARM; the ARM ones under qemu-arm -cpu arm926)
make test SUITE=ndz       # one suite
make test-games           # suites that need your own game dumps
```

`qemu-arm` (user mode) must be on `PATH` or named by `QEMU`. Test ROMs are not part of the tree; point the build at
them with environment variables:

| Variable | What | Without it |
|---|---|---|
| `NDSPIRE_TESTROMS` | folder of the freely published homebrew test ROMs (`rockwrestler.nds`, `delve.nds`, `jamclown.nds`, `spirits_ds.nds`, `traffic_escape.nds`, `nmap.nds`, `speedtrap.nds`, `minecraftds.nds`; sources in `docs/BASELINE.md` section 7.2) | the suites that need them are skipped, each with one line |
| `NDSPIRE_GAMES` | folder of your own dumps `mkds.nds`, `nsmb.nds`, `platinum.nds` (`docs/BASELINE.md` section 7.1) | `make test-games` skips |
| `NDSPIRE_REF` | folder holding a clone of the NooDS reference tree (`nds-nspire`, the speed-baseline fork; not public) | `noods_memmap` is skipped |
| `QEMU_PLUGIN_DIR`, `PT_QEMU` | the build folder of a qemu 10.2.1 built with TCG plugins, and its `qemu-arm` (default `$QEMU_PLUGIN_DIR/qemu-arm`), for the ARM926 cache-model plugin (`make plugin`, `tools/calc_speed/arm926.c`) | `kernels`, `plugin_self` and `plugin_sram` are skipped |

The development tools under `tools/` (the speed model and bench, lockstep checks, screenshots) read the same
variables through `tools/romdir.sh`; the speed-model scripts take the plugin-enabled qemu-arm in `QEMU=`. Every script
that runs a test, the emulator or qemu re-runs itself under `tools/capmem.sh` (a systemd scope with a memory cap).

The design and its measurements are in `docs/` (`DESIGN.md` the plan, `BASELINE.md` the NooDS starting point,
`BENCH.md` the speed tables, `GOLDEN.md` the frame hashes). The development notes they cite (DEVNOTES, FINDINGS,
TESTING and the review notes) are not part of the public tree.

## Credits

- **NooDS** by Hydr8gon and its contributors: the emulation core (`src/noods/`), GPL-3.0-or-later.
- **melonDS** by the melonDS team: the ARM interpreter used as a test oracle (`tests/oracle/melonds_arm/`), and, through
  SeedlessDS's copy, the game database behind `data/gamedb.bin`; GPL-3.0-or-later.
- **gpSP** (Exophase and the libretro and Nspire port contributors): the Nspire port's device, clock, on-chip-memory
  and menu code (`src/app/dev/`, `src/core/sram/`, the menus' look), GPL-2.0-or-later.
- **FatFs** by ChaN (USB drive file system), **Spleen** by Frederic Cambus (BSD-2-Clause) and **IBM Plex Mono** by IBM
  (SIL OFL 1.1) for the fonts.
- The Nspire USB audio, USB host and mass-storage libraries in `third_party/` (Unlicense).
- The Ndless team for Ndless and its SDK.

[LICENSING.md](LICENSING.md) lists every part with its author, licence and origin.

## License

NDSpire as a whole is licensed under the **GNU General Public License, version 3 or (at your option) any later
version** ([LICENSE](LICENSE)). The files written for NDSpire itself are in addition dedicated to the public domain
under **CC0 1.0 Universal** ([LICENSES/CC0-1.0.txt](LICENSES/CC0-1.0.txt)); third-party parts keep their own licences.
[LICENSING.md](LICENSING.md) says which is which.
