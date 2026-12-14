# Goldens

Per-scene frame and state hashes and checkpoint frames. Changed only deliberately: `tools/golden.sh update SCENE "reason"` (arrives with WI-3) writes the new hashes with the reason and commit. No goldens yet.

## Slice mode (`slices=1`, quantum 512), re-recorded 2026-11-28 (stage 2 fix-up)
Checked by `make test-games` (suite slice_games, PC build) against tests/suites/slice_games/slice_frames.txt; exact
mode's goldens stay tests/suites/noods_games/ref_frames.txt (noods_games, tools/noods/gate_arm.sh), unchanged. Slice
mode differs from NooDS's timing by design (DEVNOTES "M3c-2"). Re-recorded by the stage 2 fix-up (DEVNOTES "CPU track:
stage 2 fix-up") for two reasons: every check point now ends slices as designed (ARM BLX label, the HLE IRQ return,
the Thumb BL/BLX suffixes, BLX reg and SWI were not check points before), and the default quantum went from 128 to
512. spirits_ds and speedtrap now show their game screens (black before); all 8 homebrew end on exact mode's
picture, Platinum's frames equal exact mode's, MKDS and NSMB are in the same scenes with other timing (looked at:
build/d2/slice_goldens_q512.png when regenerated, see DEVNOTES).

Re-recorded again by M4 stage 3 step 6 (2026-11-29, DEVNOTES "CPU track: M4 JIT, stage 3", step 6): the CP15 c7 cache
operations no longer end a slice (wait for interrupt still does), a deliberate rule change. Only MKDS's
two frames moved (were top=7d1f0656 bottom=ad7a369d / top=00bcc564 bottom=57c6a1b6); the other 12 hashes are the same.
MKDS is in the same scene: the Figure-8 race, lap 1/3, timer 0:01:143 at frame 2159 (old rule 0:01:141, exact mode
0:01:137) and 0:06:146 at 2459 (old 0:06:138, exact 0:06:146), the AI karts placed differently
(build/d2/slice_goldens_step6_mkds.png: old rule, new rule, exact mode).

Re-recorded again by M4 stage 4 step 1 (2026-11-29, DEVNOTES "CPU track: M4 JIT, stage 4", step 1): stores to IME,
IE and IF no longer end a slice (interp.h interp_store_ends_slice; the interrupt they enable is an event already and
is taken at the next check point), a deliberate rule change. Again only MKDS's two frames moved (were
top=c78732ec bottom=ef3abeda / top=b505060d bottom=1d5023fb); the other 12 hashes are the same. MKDS is in the same
scene: the Figure-8 race, lap 1/3, timer 0:01:147 at frame 2159 (old rule 0:01:143, exact mode 0:01:137) and
0:06:143 at 2459 (old 0:06:146, exact 0:06:146), 7th place at 2459 as in exact mode (old rule 8th), the AI karts placed
differently (build/d4/slice_goldens_step1_mkds.png: old rule, new rule, exact mode).
```
mkds 2159 top=98ae0b0d bottom=bddd3c23
mkds 2459 top=6dd524bf bottom=0790743e
nsmb 3399 top=fb169e25 bottom=6e37a097
nsmb 3699 top=2c4794c5 bottom=78d63ced
platinum 19059 top=00e7a816 bottom=760f4d1d
platinum 19359 top=4b40b0a5 bottom=760f4d1d
rockwrestler 999 top=9f4a50a1 bottom=e9c59dc5
jamclown 999 top=5df375b7 bottom=6c8dae13
delve 1299 top=97f5801e bottom=84701714
spirits_ds 1699 top=f8619ba0 bottom=733f690c
speedtrap 2699 top=aadfb24e bottom=f24c009c
nmap 999 top=d4410423 bottom=ea1a2655
minecraftds 999 top=81ab21fb bottom=ac7fec6c
traffic_escape 999 top=470301f1 bottom=d4808ace
```
## Fast 3D rasteriser (r3d=fast, M5 stage 2, 2026-11-28)
- `tests/suites/noods_games/ref_frames_fast.txt`: the noods_games frames (MEASURE-1, FRAMES-1 of mkds, nsmb, platinum)
  drawn with `r3d=fast`, checked by the noods_games suite next to the exact-mode `ref_frames.txt` (which must not
  move). Made with the noods_games command line plus ` r3d=fast` (`build/pc/nds4nspire-headless ROM FRAMES
  args=tests/suites/noods_games/NAME.keys dump=A+B r3d=fast`, the `frame` lines with `frame` replaced by the name).
  The top screens differ from exact mode (no anti-aliasing); the bottom screens are the same. A fast-mode change
  that moves them updates this file deliberately, with the reason in DEVNOTES "3D rasteriser fast mode (r3df)".


## Half-line 3D (r3d=fast r3dhalf=1, M5 stage 3, 2026-11-28; removed 2026-12-06)
- `tests/suites/noods_games/ref_frames_half.txt` (the noods_games frames drawn with half-line 3D, the suite's third
  mode) went with the mode and the 3D detail setting on 2026-12-06 (change nodetail, DEVNOTES "3D detail removed").
  ref_frames.txt and ref_frames_fast.txt did not move. The r3df suite's fast-frames hash went from the hash over its
  full-size frames and the half-line / 5/8-scaled frames after them (PC EFBD12B1, ARM 283E3108) to the hash over the
  same full-size frames alone (PC 3E83F7A6, ARM B1F44755: master f5b7b8d's value at that point, printed there).

## SPU windows (spu2, slice mode, 2026-11-29)
No golden changed. Slice mode's frames (tests/suites/slice_games/slice_frames.txt), PCM and state files are
byte-identical to master e6e01cd with the default windows of 33 samples (and at 2, 8 and 547: PCM equal) on the three
games from boot through their bench windows (DEVNOTES "Sound mixed in batches"); exact mode never opens a window.

## The event diet (ev1, 2026-11-29)
No golden changed. Class E (the scanline and SPU sample tasks' quick paths, e160317) is identical to master 0c56a76
in exact and slice+JIT mode: every frame, the PCM and the state files of the three games from boot through their
bench windows (tools/gx/ident_games.sh), the 8 homebrew under jit_ident_all. The class S switches (headless
`spuev=N`, `dmanow=1`, slice mode only) are off by default; with them off the same identity holds (the event lists
in the state files included). With them on, slice mode's frames and PCM move (DEVNOTES "The event diet", the class S
table): turning one on means re-recording tests/suites/slice_games/slice_frames.txt.

## Literal folding (cpu4, slice mode, 2026-11-30)
No golden changed. Slice mode decodes a pc-relative word load as a constant (DEVNOTES "literal folding"), so a folded
load no longer touches the data TLB; exact mode never folds and its goldens (`ref_frames.txt` and the fast / half-line
files) are made without the rule. What was compared, the rule off (`litfold=0`) against on: the hash over every frame
from boot of nsmb (3,700 frames, the opening cutscene included), mkds (2,460) and platinum (19,360) in the calculator's
configuration and with both screens drawn every frame, and frames and PCM of the 8 homebrew scenes: all identical.
Slice mode's own goldens (tests/suites/slice_games/slice_frames.txt) pass unchanged. A later change of the rule that
moves slice mode's frames re-records that file deliberately, with the reason here.

## Slice mode with loose timing (`slices=1 loose=1`, dec11-cputime, 2026-12-11)
- tests/suites/slice_games/slice_frames.txt gains `NAME_loose` lines: the same scenes and frames with dec11's loose
  timing (core.cpp `nds_loose`, the calculator's default since dec11: gxFast 2, SPU silent mode 2 when silent, DMA
  starts at +0, the card's next word ready at once; DEVNOTES "dec11-cputime"). The suite runs every scene twice,
  `loose=0` (the old lines, not one moved) and `loose=1`. Recorded 2026-12-11 with SLICE_GOLDEN_WRITE=1; the 14
  loose pictures were looked at (build/stab/slice_loose_sheet.png when regenerated: MKDS Figure-8 race, NSMB 1-1,
  Twinleaf, the homebrew scenes, none black or frozen). The homebrew lines equal the loose=0 ones except spirits_ds,
  speedtrap and traffic_escape (other timing, same scenes).
