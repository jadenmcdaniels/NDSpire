---
id: EXP-0112
title: "Matching 3D views by finished polygons, fast DL-cached verification, and adaptive cold admission"
status: kept
area: r3d
date: 2026-12-24
branch: view-match2
bar: beats the noise band on walks at two layouts, zero regressions on heldout_check.sh, every frame and save state exact
predicted: "plat-walk -1.5, plat-walk-long -0.45, platinum ~0.00 (W1.4: view match + fast replay + decoupled witness/store admission)"
result: "Against main (fdccb78) at two layouts (0/1): plat-walk -1.59 ms (-7.7%), plat-walk-long -0.43 / -0.45 ms (band 0.08), platinum -0.01 / -0.04 ms (band 0.09); heldout_check.sh passes; 0 extra .bss bytes"
---

Completes Roadmap W1.4 on top of the view-matching mechanism from `EXP-0106`: a new 3D view whose finished polygons equal a
stored view's aliases that stored picture, verification uses the live display-list cache instead of raw command replay, and
lightweight geometry witness registration is decoupled from cold picture-store throttling. On by default; headless `viewmatch=0`
disables polygon matching.

## Design

- **Exact polygon matching with zero extra `.bss` (`v35_same.inc`, `v35_codec.c`, `v35_view.inc`):**
  - A hash over every 13th vertex narrows candidates. Matching checks only canonical stored owners (`v35_owner_of(i + 1) == i + 1 && v35_cached(i + 1)`) and tracks `tried[id - 1]` against `v35_stored_count()` so a view that failed an earlier admission can still match a twin stored later.
  - Accepted aliases store their target in `nodes[id].parent` when `nodes[id].depth == 0`, cold-admission state lives in unused `nodes[0]`, `Cursor::stored` counts stored pictures, `SameState` (`sample[256]`, `tried[256]`) is allocated from `v35_take()`, and `scanDelay[256]` bit 7 tracks unstored witness revisits. Total `.bss` size is unchanged from `main` (`0x1c1d73b8`).
- **Fast DL-cached prefix verification (`src/video/geom/geom_v35_fast.cpp`):**
  - Rebuilding a candidate via `replayPrefix35` bypassed `replayDlRef` and paid ~11 ms/match (leaving 13.4M-insn max-frame spikes on `plat-walk-long`).
  - `Gpu3D::replayPrefixFast35` maps `live35::mem->slots[]` back to live `dlEntries` whenever `dlReset()` has not occurred and dispatches through `replayDlRef` (reusing AABB frustum culling and fast quad chunks), eliminating the max-frame spike (`13.4M -> 10.8M` insns).
  - Kept in its own `.palext` translation unit compiled at `-Os -fno-jump-tables` without unwind tables so `gpu_3d.o`'s PGO `--param=inline-unit-growth=8` budget and every `Gpu3D::*` function size match `main` identically (`build/arm-pgo/nopgo.txt` is empty, `nds_cold_begin` stays at `0x001b9664`).
- **Decoupled geometry witnesses + adaptive cold picture-store admission (`v35_prefix.inc`, `v35_codec.c`, `v35_view.inc`):**
  - `firstBudget` is raised to `256` so lightweight geometry witnesses are always registered without a 32-view blackout hole.
  - Cold picture storing stores 1-in-1 for the first `52` unique views, then pauses picture stores for `40` views (`+128` budget after) while still registering witnesses. Any cached hit, polygon match (`v35_same`), or revisit of an unstored witness (`seen` bit set with `rawId != lastViewId`) immediately sets `viewWarm = 1` and resumes 1-in-1 storing.

## Speed

Model ms a frame, shipped settings (`core/shipped-3`), measured timings, `main` at `fdccb78`, `LAYOUT_SEED` 0 / 1:

| Scene | main (`0 / 1`) | initial view-match (`96377f0`) | final (`0 / 1`) | change vs main | band |
|---|---:|---:|---:|---:|---:|
| plat-walk | 20.705 / - | 20.638 / 20.652 | **19.113 / 19.113** | **-1.59 / -** | - |
| plat-walk-long | 19.194 / 19.220 | 18.886 / 18.870 | **18.760 / 18.769** | **-0.43 / -0.45** | 0.08 |
| platinum | 24.862 / 24.898 | 24.932 / 24.942 | **24.853 / 24.857** | **-0.01 / -0.04** | 0.09 |
| plat-door | 15.273 / 15.297 | 15.323 / 15.326 | 15.305 / 15.315 | +0.03 / +0.02 | 0.07 |
| plat-bag | 8.338 / - | 8.332 / 8.327 | 8.338 / 8.304 | 0.00 / - | 0.03 |
| nsmb | 25.644 / 25.669 | 25.647 / 25.677 | 25.678 / 25.689 | +0.03 / +0.02 | 0.16 |
| mkds | 100.483 / 100.457 | 100.554 / 100.479 | 100.578 / 100.470 | +0.10 / +0.01 | 0.36 |

- `tools/speed/heldout_check.sh fdccb78` (`heldout.txt` + `boot.txt`): **PASSED** (0 scenes slower than base by >1.00%: `cvdos +0.69%` at seed 0 / `+0.30%` at seed 1, `zeldaph +0.10%`, `mph -0.12%`, `sm64ds +0.14%`, `acww +0.76%` at seed 0 / `+0.34%` at seed 1, `mkds-boot +0.58%`, `nsmb-boot -0.06%`, `platinum-boot +0.15%`).
- `nsmb`, `mkds`, `nsmb-map`, and the five held-out scenes never trigger view matching (`+0.00%`..`+0.05%` host instructions).

## On the calculator

CX II at 288 MHz with the cable in, `plat-walk-long`, 1,184 timed frames, `cache=2M`, measured on the initial view-match revision (`96377f0`, before the fast-replay and adaptive-admission upgrade). Cycles a frame, in millions:

| On-chip memory | off | on | change |
|---|---:|---:|---:|
| all of it | 7.724 | 7.566, 7.563 | -0.16 (-2.1 %, 0.55 ms) |
| 4 KB left out (`sram_level2_partial`) | 7.857 | 7.715 | -0.14 (-1.8 %, 0.49 ms) |

- Only one off run got all of its memory; it had the arena at another address than the two on runs. Later jobs all lacked the
  same 4 KB, so the second pair was run in that state, at equal addresses.
- With every frame hashed, on and off gave the pictures and sound of the ARM build under qemu. Nothing was run at 396 MHz yet.

## Exactness

- Every frame hashed (`hash=all`) plus audio (`audio=hash`) across `platinum` (310), `plat-walk` (410), `plat-walk-long` (1,258), `plat-door` (509), and `plat-bag` (309): all **2,796 frames** match 100% (`ARM viewmatch=1 == ARM viewmatch=0 == main ARM == PC reference`).
- Binary save states match byte-for-byte between `viewmatch=1` and `viewmatch=0` on all 5 scenes, and between `viewmatch=1` and `main` on `platinum`, `plat-walk-long`, `plat-door`, and `plat-bag`. On `plat-walk`, frame-19450 save state differs from `main` only in stale unused vertices past `vertexCountIn` (because witnesses stay admitted past view 32); reloading that state on both `viewmatch=1` and `main` matches the uninterrupted run frame-for-frame.
- `tests/check_viewcache.sh` (PC + ARM + `V35_VERIFY` pixel-by-pixel oracle, including alias-owner, `v35_stored_count`, and 52-view cold pause + unstored-witness wakeup tests), `tests/check_gpu_deps.sh`, `tests/calc_run_test.sh`, `make tns`, `make tns-autotest`, and `make test` all pass.

## What was tested and reverted

- **Compressed prefix polygon/vertex snapshots:** A 1-pass sliding-window snapshot encoder added `+0.65 ms` on `platinum` and filled its 512 KB cap after ~50 views, leaving most `plat-walk-long` matches on the slow fallback (`19.082 ms`). Replaced by zero-RAM `replayPrefixFast35`.
- **Sticky `id == 0` palette + identity `encode_span` (`EXP-0105`):** Even though ~72% of `platinum` pixels fall in the identity palette range (`identEnd ≈ 225`), ARMv5 branch/range checks could not beat `main`'s hand-tuned repeat-pair `encode_span` loop (`3.5 insns/pix` on repeat runs; half of `encode_span`'s cycles are irreducible SDRAM read misses, and translucent/non-zero-id entries prevent skipping remap without risking the 1024-color cap). Cleanly reverted; W1.4 is complete.
