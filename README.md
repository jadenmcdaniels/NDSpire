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
  (`mk/tns.mk`); it logs the calculator's OS id word and was tested on 6.4.0.74.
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
| Touchscreen | Touchpad moves, click to tap |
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

- **Battery saves** (the game's own save) are kept in `znds4nspire_files/<game>.sav.tns` on the calculator. The save type comes from a built-in game database (`data/gamedb.bin`); for a game that is not in it, from how the game uses its save chip.
  A save from another emulator or a flash card can be put there under that name: padded files, DeSmuME's `.dsv` and files cut short work as they are. A file that is no save is left alone: the game then saves to `<game> (other 1).sav.tns` beside it and loads that one next time.
- **Save states:** five slots per game (S saves, L loads, ( and ) pick the slot), with a picture of each in the SAVES
  screen; `znds4nspire_files/<game>.st<N>.tns`.
- The settings are stored in the program file itself (`_NDSpire.tns`), so a new copy of the program starts with the
  defaults.

## Speed and known limitations

The calculator's ARM926 at 396 MHz is far slower than what DS emulators usually run on. Measured with the project's
speed model (qemu-arm with an ARM926 cache, memory and 8-entry micro-TLB model calibrated against a real CX II across
13 scenes of 8 games to 1.1% mean error, 396 MHz, default settings with the sound-driver fast path on, sound mixed to a
USB audio adapter), for `main` (`68eead6`, December 2026). Each scene runs from a point inside the game; every frame is
drawn (`render=1`), and 1.63 ms a frame is added for the OS and the screen (single-screen `turn=1` play on the
calculator saves an additional ~0.4 ms/frame on heavy 3D Platinum scenes):

| Scene | ms per DS frame (model) | DS frames per second (a DS runs 59.8) |
|---|---:|---:|
| Pokemon Platinum, house entry/exit (`plat-door`) | 15.3 (+1.6) | 59.1 |
| Pokemon Platinum, a long walk in town (1,184 frames) | 19.2 (+1.6) | 48.0 |
| Pokemon Platinum, standing / panning in town (heaviest) | 24.9 (+1.6) | 37.7 |
| New Super Mario Bros., World 1-1 | 25.6 (+1.6) | 36.7 |
| Mario Kart DS, a race | 100.5 (+1.6) | 9.8 |

These are model numbers without storage/ROM-read stalls (real calculator times depend on OS version, ROM cache hits, and
scene; `EXP-0099`–`EXP-0102` verified the calibrated model and the `MIi_CpuSend32` speedup on a real CX II, while the
latest 3D palette kernels from `EXP-0110` have been measured in the model and await their next calculator run). Other
known limitations:

- Mario Kart DS and other games with heavy 3D run at a fraction of full speed (9.8 DS frames per second in the table
  with every frame drawn).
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
make tns        # _NDSpire.tns (and build/tns/nds4nspire.elf), profile-guided from pgo/
make tns PGO=0  # the same without the profile (the walk in the table: about 38 frames per second)
make pc         # build/pc/nds4nspire (the frontend on the PC, scripted) and build/pc/nds4nspire-headless
make arm-qemu   # build/arm-qemu/nds4nspire.elf: the calculator's code for qemu-arm -cpu arm926
make clean
```

A changed flag (`make tns ARM_OPT=-O2`, or an edit in `Makefile` or `mk/`) and a source file added to or taken from the
program are noticed: what they touch is compiled and linked again, and a `make` with nothing changed does nothing
(`mk/stamps.mk`, checked by `tests/check_stamps.sh`).

`make tns` compiles the busiest modules with the GCC profile committed in `pgo/` (`-fprofile-use`, `mk/pgo.mk`)
and orders their code by `pgo/hot_tns.ld`. The profile was written by arm-none-eabi GCC 14.2 and matches the
committed sources exactly: with another GCC version, or after editing one of the files `pgo/profile.mk` names, GCC
refuses it (a missing-profile or coverage-mismatch error) and the build compiles that module without the profile, as
`PGO=0` would, with a warning; at the end `make tns` lists the modules built that way (`tools/pgo_cc.sh`). The link
order stays the profile's. `make tns RELEASE=1` stops at the error instead, so a release cannot ship a stale
profile. `VIEWCACHE=0` builds without the 3D view cache (into `build/nocache/`).

The profile is regenerated with `tools/calib/pgo.py --export`, from the root after sourcing the toolchain env: a
paired run (the calibration build and the calculator build) that writes the calculator's counters, link order and
`pgo/profile.mk` into `pgo/`. It requires the existing local fixtures `build/ndz-usb/{platinum,nsmb,mkds}.ndz` and
`build/ckpt/on-{p,n,m}.state`, which are not part of the tree; each run trains afresh under `build/` and publishes only
after the links it builds pass the layout checks. With module names after `--export` (`--export r3df_raster r3df_span`) only
those get new counters and the others keep theirs, which is what a change to a few files wants: a full run moves code all
over the program. `--export --changed memory core` goes one step further: in these modules too, a function whose control flow
did not change keeps its counters. One training scene, `jamclown`, is packed from its published ROM (`NDSPIRE_TESTROMS`); only the 3D
rasteriser's modules count it, in every kind of export. Without the fixtures, keep the warning (or build with `PGO=0`) and
leave the retraining to whoever makes the release.

### Tests

```
make test                 # the unit suites (host and ARM; the ARM ones under qemu-arm -cpu arm926)
make test SUITE=ndz       # one suite
make test-games           # suites that need your own game dumps
make test TARGETS=host    # only the PC's half (or TARGETS=arm)
make test BUILD=build/san SAN=1 TARGETS=host   # with the address and undefined-behaviour sanitizers, in their own folder
```

On a calculator (CX II): `make tns-autotest` builds `_NDSpire_autotest.tns`, the headless runner as a server that takes
jobs over USB, and `tools/calc_run.sh JOB [GOLDEN]` sends it and the job with nspire-link, waits while you start it
once, and reads and checks each result ([docs/CALC-AUTOTEST.md](docs/CALC-AUTOTEST.md) is the guide, for people
and agents). The server shows its state and
each job's progress on the screen, leaves the USB bus for the length of a job, and quits by itself after 5 minutes
without the PC. The ROM must already be in the calculator folder. The DS clock reads the same fixed date as on the
PC, so hashes can be compared. With `make calc-nn` built, results come whole up to 64 KB, else up to 1536 bytes.

`qemu-arm` (user mode) must be on `PATH` or named by `QEMU`. Test ROMs are not part of the tree; point the build at
them with environment variables:

| Variable | What | Without it |
|---|---|---|
| `NDSPIRE_TESTROMS` | folder of the freely published homebrew test ROMs (`rockwrestler.nds`, `delve.nds`, `jamclown.nds`, `spirits_ds.nds`, `traffic_escape.nds`, `nmap.nds`, `speedtrap.nds`, `minecraftds.nds`; sources in `docs/BASELINE.md` section 7.2) | the suites that need them are skipped, each with one line |
| `NDSPIRE_GAMES` | folder of your own dumps `mkds.nds`, `nsmb.nds`, `platinum.nds`, and for the held-out check (`tools/speed/heldout_check.sh`) `cvdos.nds`, `zeldaph.nds`, `mph.nds`, `sm64ds.nds`, `acww.nds` (`docs/BASELINE.md` section 7.1) | `make test-games` skips; the held-out check fails |
| `NDSPIRE_REF` | folder holding a clone of the NooDS reference tree (`nds-nspire`, the speed-baseline fork; not public) | `noods_memmap` is skipped |
| `NDSPIRE_GEOM_REF` | folder holding NooDS's geometry oracle (`geom_ref.cpp`, `geom_ref.h`) | `GEOM=check` and `tools/geombench` are unavailable; `geom` runs the kernel tests and skips the `GEOM_CHECK` oracle scenarios |
| `NDSPIRE_MELONDS` | folder holding the external melonDS ARM interpreter test oracle (`ARMInterpreter*.cpp/.h`, `ARM_InstrTable.h`, `shim/`, `mel_oracle.cpp/.h`) | `thumb2arm` is skipped (`analyze_records` still checks all 65,536 Thumb encodings via `words.py`'s GNU `as` digests); `block_interp` runs its NooDS lockstep tests and skips the melonDS sub-test |
| `QEMU_PLUGIN_DIR`, `PT_QEMU` | the build folder of a qemu 10.2.1 built with TCG plugins, and its `qemu-arm` (default `$QEMU_PLUGIN_DIR/qemu-arm`), for the ARM926 cache-model plugin (`make plugin`, `tools/calc_speed/arm926.c`) | `kernels`, `plugin_self` and `plugin_sram` are skipped |

The two references that are other projects' code are not in the tree. `tools/oracles.sh` fetches both from this
repository's history (commit `873e00b`, the last one that had them) and prints the settings, as CI does before its tests:

```
eval "$(tools/oracles.sh ~/ndspire-oracles)"      # sets NDSPIRE_GEOM_REF and NDSPIRE_MELONDS
make test SUITE=geom,thumb2arm,block_interp
```

The development tools under `tools/` (the speed model and bench, lockstep checks, screenshots) read the same
variables through `tools/romdir.sh`; the speed-model scripts take the plugin-enabled qemu-arm in `QEMU=`. Every script
that runs a test, the emulator or qemu re-runs itself under `tools/capmem.sh` (a systemd scope with a memory cap).

### Whose code is where

`make docs-check` runs `tools/cc0_audit.py check`: every tracked file has an origin in its list (kept in step with
[LICENSING.md](LICENSING.md)), and no file counted as ours carries another project's notice. `tools/cc0_audit.py inventory`
prints how much of the tree is ours. Before a change that replaces another project's code is merged, run its `compare` against
that project's sources, which stay outside the tree:

```
python3 tools/cc0_audit.py compare --fail-on-ours --ref noods=~/src/NooDS/src --ref melonds=~/src/melonDS/src
```

It fails on verbatim lines in our files beyond what `tools/cc0_allow.txt` lists with a reason. What it prints about lines of
the same shape under other names is a hint where to look, not a verdict (`tools/cc0_audit.py --help`).

### Continuous integration

`.github/workflows/ci.yml` runs `make tns`, `make pc`, `make test` and the host suites with the sanitizers on every push to `main` and every pull request,
in the toolchain image built from `ci/toolchain.Dockerfile` (Ubuntu 24.04, the Ndless SDK with its GCC 14.2, qemu-arm
10.2; published to GHCR by `toolchain-image.yml`). No ROMs are needed there: the suites that read them are skipped.
A pull request from a branch of this repository is also benched (`bench.yml`) on a self-hosted runner that holds the
bench ROMs: `tools/speed/bench.sh` on the base and on the head, the change posted as one comment by
`ci/bench_compare.py`. A fork's pull request is benched only when a maintainer starts `bench.yml` by hand with its number
and the head commit they read.

The design, measurements and roadmap are in `docs/` (`DESIGN.md` the architecture, `BASELINE.md` the NooDS starting
point, `BENCH.md` the historical speed log, `PERF-REPORT.md` the current breakdown, `ROADMAP.md` the optimization plan,
`perf-audit/` the speed audit of December 2026 with its raw data, `GOLDEN.md` the frame hashes, and
`experiments/INDEX.md` the full experiment log migrating earlier DEVNOTES/FINDINGS records).

## License

NDSpire as a whole is licensed under the **GNU General Public License, version 3 or (at your option) any later
version** ([LICENSE](LICENSE)). Files written solely by NDSpire's author—without third-party or NooDS passages—are in
addition dedicated to the public domain under **CC0 1.0 Universal** ([LICENSES/CC0-1.0.txt](LICENSES/CC0-1.0.txt));
third-party parts and NDSpire files that still contain NooDS passages remain under their existing licences (GPL for
now). [LICENSING.md](LICENSING.md) says which is which and credits every third-party part.
