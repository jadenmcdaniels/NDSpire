# NDSpire Optimization Roadmap: Stacked Wins Toward 60 FPS

**Date:** December 23, 2026  
**Baseline:** `main` at `68eead6` (PR #41 / [EXP-0110](experiments/EXP-0110-palette-trans-and-flip-arm.md))  
**Performance report:** [PERF-REPORT.md](PERF-REPORT.md) | **Experiment log:** [INDEX.md](experiments/INDEX.md)

---

## 1. Philosophy: Stack Real Wins, Retire Silver-Bullet Gates

NDSpire has already sped up Pokémon Platinum ~19× (`482 ms → 24.9 ms`) across more than 100 experiments. At this stage of
an emulator's life, **waiting for a single magical 2–3 ms cut is a trap**:
- Setting arbitrary `1.5–3.0 ms` per-idea kill bars (`EXP-0062`, `0067`, `0073`, `0074`, `0088`, `0102`, `0103`, `0106`,
  `0107`) caused real `0.3–1.9 ms` wins—and even `-2.46 to -2.75 ms` MKDS wins—to be discarded or reverted.
- PR #41 ([EXP-0110](experiments/EXP-0110-palette-trans-and-flip-arm.md)) showed what happens when you drop that gate:
  targeting a `1.14 ms` C-fallback bucket shipped a clean **`-0.41 ms` avg (`-0.97 ms` heavy)** with zero regressions
  across all 26 scenes.

### Rules Going Forward
1. **No single-shot 2–3 ms kill bars.** Any exact, bit-identical change that **beats the scene's noise band**
   (`tools/speed/noise.txt`, e.g. `>= 0.25 ms` on Platinum or `>= 0.5 ms` on NSMB/MKDS) at **two memory layouts**, with
   **zero regressions beyond noise bands** and manageable complexity/safety, **ships**.
2. **Stage 0 finds bottlenecks—it does not bury ideas off a naive first try.** If a first prototype spends 5 ms rebuilding
   polygons from raw commands ([EXP-0106](experiments/EXP-0106-view-picture-match.md)) or assumes `dz == 0` under a pitched
   camera ([EXP-0107](experiments/EXP-0107-twinleaf-missing-ms.md)), fix the flaw instead of declaring the category dead.
3. **Judge both steady-state walks AND worst-case uncached Twinleaf—and value multi-game wins.** Never discard a clean
   exact speedup that helps `plat-walk`, NSMB, or MKDS just because it doesn't single-handedly fix `platinum`'s worst-case
   299-frame panning window.
4. **Track 396 MHz exact and opt-in speedups separately and honestly.** Exact bit-identical 396 MHz performance comes first;
   optional player-facing levers (`432 MHz`, half-rate SPU, fast switches, opt-in near-exact 3D) are documented cleanly
   without pretending strict 396 MHz bit-exactness is the only way people play.

---

## 2. How Stacked Wins Close the Gap (396 MHz, `render=1`, USB Sound On)

Budget for 60 fps = **`15.1 ms` emulation** (`16.67 ms` total minus `1.63 ms` OS + LCD present).

| Scene | Current (`68eead6`, steady `turn=1`)* | After Wave 1 + Wave 2 Exact (`~3.2–4.8 ms` stacked)† | After Wave 3 Algorithmic (`+2.5–5.0 ms` on scrolling) | With Opt-In 432 MHz (`+9%`) |
|---|---:|---:|---:|---:|
| **`plat-bag`** | `~8.3 ms` (**60 fps**) | **60 fps** | **60 fps** | **60 fps** |
| **`plat-door`** | `~14.8 ms` (**60 fps**) | **60 fps** | **60 fps** | **60 fps** |
| **`plat-walk-long`** | `~18.5 ms` (`50 fps`) | **`~13.7–15.3 ms` (59–60 fps exact)** | **60 fps** | **60 fps** |
| **`plat-walk`** | `~19.5 ms` (`47 fps`) | **`~14.7–16.3 ms` (56–60 fps exact)** | **60 fps** | **60 fps** |
| **`platinum`** (worst-case Twinleaf) | `~23.5 ms` (`40 fps`) | **`~18.7–20.3 ms` (46–49 fps exact)** | **`~14.0–17.0 ms` (54–60 fps)** | **~58–60 fps** |

*\*Steady `turn=1` reflects real single-screen calculator play (`-0.42 ms` vs. headless `turn=0`) after one-time JIT compilation warm-up (`0.95 / 0.74 / 0.27 ms`) fades.*  
*†Wave 1 + Wave 2 backlog sums to `~5.5–8.5 ms` gross upside across independent subsystems; the table assumes a conservative 55–60% realization after diminishing returns and overlap.*

---

## 3. Execution Waves

```mermaid
flowchart TD
    W0["Wave 0 (CX II, parallel): Steady-state ROM read + PR #41 hardware run"]
    W1A["W1.1: JIT dead-flag stubs (dropped) & software base guards (MKDS/NSMB only; EXP-0111)"]
    W1B["W1.2: 3D geometry ARM replay, lazy lighting & light-frame audit (re-size; dlcache already on)"]
    W1C["W1.3: Direct SRAM-to-screen 3D emit (done, EXP-0113)"]
    W1D["W1.4: View-cache fast polygon digest & cheaper store (1.0-2.0 ms walks)"]
    W2A["W2.1: Level-3 SRAM 13 unused pages for hot data + core stack (0.8-1.2 ms; MKDS +2.5 ms)"]
    W2B["W2.2: Remaining SDK routines + OAM thunk + 3D inner-loop polish (0.5-1.1 ms)"]
    W3A["W3.1: Shifted-frame incremental 3D - Idea 7b (2.5-5.0+ ms heavy scrolling)"]
    W3B["W3.2: Guest MMU fastmem (0.6-0.7 ms Plat; 1.3 ms NSMB; 1.9 ms MKDS)"]

    W0 --> W2A
    W1A --> W2A
    W1B --> W2B
    W1C --> W2B
    W1D --> W3A
    W2A --> W3A
    W2B --> W3B
```

### Wave 0 — Real CX II Hardware Reality Check (Run Anytime, Non-Blocking)
- **What:** Run a 3–5 minute continuous Platinum session on a real CX II at 396 MHz on current `main` (`68eead6`, PR #41),
  logging steady-state ROM read ms, `turn=1` LCD present ms, and real frame times.
- **Why:** Settles whether [EXP-0099](experiments/EXP-0099-calculator-cpu-gap-first-look.md)'s `1.93 ms/frame` of ROM reads
  disappears once the ROM page cache warms up, and verifies PR #41 (`EXP-0110`) on silicon. Does not block PC/QEMU work in
  Wave 1.

---

### Wave 1 — High-ROI Exact Wins (Low Risk, Ship Each Clean Win Individually)

#### W1.1 — JIT Flag-Liveness Stubs, Fused Loop Checks & Software Base-Register Guards
- **Revives:** [EXP-0073](experiments/EXP-0073-denser-block-format.md) (`-0.62..-1.16 ms` closer bound / `-1.97 ms` ceiling,
  dropped solely for a `2.5 ms` bar) + [EXP-0062](experiments/EXP-0062-direct-memory-block-guards.md) (`0.3–0.6 ms` / up to
  `0.75 ms`, zero MMU risk, dropped solely for a `1.5 ms` bar) + CP15 c1 A-bit ([DESIGN.md §2.1](DESIGN.md)).
- **Target subsystem:** `Game CPU` (`7.07 ms` on *every* outdoor Platinum scene; also speeds up NSMB, MKDS, and all 5
  held-out games).
- **Files:** `src/core/jit/jit_stubs.S`, `src/core/jit/jit_emit.c`, `src/core/cpu/analyze.c`.
- **Concrete cuts:**
  1. **Intra-block flag-dead memory & check stubs:** When a later instruction in the same basic block unconditionally
     overwrites `NZ` (or `NZCV`) before any conditional op or exit that can expose flags to an IRQ, call flag-clobbering
     variants of `WORD9`, `READ9`, `WRITE9`, and `stub_hit`—eliminating `mrs`/`msr` (3 cycles on every 32-bit load) and
     `add pc, pc, ...` (2 cycles saved on every 8/16-bit access and block check).
  2. **Fused loop back-edge checks (`EXP-0073`):** On flag-dead back-edges, emit `subs r12, r12, #n; bpl body` inline (2
     words) instead of calling `stub_hit`.
  3. **Intra-block software base-register TLB reuse (`EXP-0062`):** Reuse the validated `JO_TLB` entry across consecutive
     `[sp, #off]` / struct loads & stores off the same base register inside a block.
  4. **CP15 c1 A-bit (hardware-only, guarded by calculator self-test):** Native ARM926 unaligned `LDR` rotation drops
     `tst r0, #3` in `WORD9`.
- **First step:** Dynamic counter pass on `platinum` and `plat-walk-long` measuring dead-flag share on `WORD9`/`READ9`/
  `WRITE9`/`stub_hit` and consecutive same-base accesses.
- **Counted ([EXP-0111](experiments/EXP-0111-dead-flag-stubs-count.md)):** cuts 1 and 2 are worth about `0.06 ms` on `platinum`
  and `0.08 ms` on NSMB and MKDS (even at 100%-dead load ceilings or with multi-block fused exit checks, still well below the
  bar), and are not built. Cut 3 is estimated at `0.09–0.20 ms` mean on `platinum`, `0.31–0.68 ms` on NSMB and `0.61–1.16 ms`
  on MKDS at old unit costs—too small for Platinum, but still open for MKDS/NSMB under Rules 1 & 3 once unit costs are
  re-measured. Cut 4 (CP15 A-bit) caps at `~0.02–0.04 ms` mean on `platinum` (`0.06–0.12 ms` MKDS). (The original estimate
  here was `0.6–1.3 ms` in every game.)

#### W1.2 — 3D Geometry: Shared ARM Vertex/Polygon/DirectFast Kernels, Light-Frame Delivery Audit & Lazy Lighting *(Done)*
- **Correction (2026-12-23):** [EXP-0067](experiments/EXP-0067-cached-display-list-runs.md)'s DMA display-list run cache and
  run bounding boxes are **already built and on by default since v1.0** in `gpu_3d.cpp` (`nds_dlcache`, `nds_dlcull`). The
  `3.48 ms` avg / `4.34 ms` light-frame geometry time already includes them, so `EXP-0067`'s `~1.9 ms` is not available.
- **Live calibrated breakdown (`PGO=1`, `LAYOUT_SEED=0`, `Gpu3D::*` model ms/frame):**
  - **`platinum` (`3.57 ms` total; `plat-walk-long` `2.71 ms`):**
    - *Transform / polygon / clip (`1.18 ms`):* `processVertices` (`0.315`), `addPolygon` (`0.300`), `addVertex` (`0.277`),
      `clipPolygon` + `intersectionPlane` + `clipPolygonSlow` (`0.307`), `wsAdd` (`0.049`).
    - *Replay & DL-cache (`0.78 ms`):* `replay` (`0.239`), `replayDlRef` (`0.139`), `replayQuads` (`0.128`), `replayDlRange`
      (`0.116`), replay flush lambda (`0.081`), `execCommandSlow` (`0.073`).
    - *Delivery & DL-cache bookkeeping (`0.72 ms`):* `lazyRun` (`0.308`, CPI `3.49`), `tryDlRef` (`0.121`, CPI `3.92`),
      `dlCloseOpen` (`0.081`, **CPI `17.81`** for only `1,804` insns!), `gxqClose` + `gxqMaybeOpen` (`0.114`),
      `writeGxFifo32Word` (`0.052`), `gxIrqLevel` (`0.041`).
    - *Lighting (`0.15 ms`):* `lightOfSpec` (`0.085`), `normalCmd` (`0.061`).
  - **`mkds` (`18.36 ms` total):** **MKDS no longer runs `Gpu3D::replay()`** — it runs **`Gpu3D::directFast` (`5.416 ms`,
    1.14M insns)** + `addVertex` (`3.204 ms`) + `addPolygon` (`2.793 ms`) + `processVertices` (`1.769 ms`) + `clipPolygon`/
    `intersectionPlane`/`clipPolygonSlow` (`1.568 ms`) + `writeGxFifo` (`1.040 ms`). Reviving `EXP-0070`'s old `replay()`-only
    assembler design would miss MKDS completely; ARM kernels must target the shared `addVertex`/`addPolygon`/`processVertices`
    and `directFast` hot path. *(Note: `EXP-0070`'s old commit `cb2be59` is not in current git history, so ARM kernels are
    written fresh against today's `Gpu3D` struct layout.)*
- **Target subsystem:** `3D Geometry` (`3.57 ms` avg / `4.34 ms` light-frame on `platinum`; `2.71 ms` on `plat-walk-long`;
  `18.36 ms` on `mkds`).
- **Files:** `src/noods/core/gpu/gpu_3d.cpp`, `src/noods/core/gpu/gpu_3d.h`, `src/video/geom/geom_core_arm.S`,
  `src/video/geom/geom_kernels.h`, `src/video/geom/geom_s0probe.cpp` + `tools/geom/s0cat.py` (Step 1), and new out-of-line
  `.palext` helper TU(s) for added code (rewritten functions in `gpu_3d.cpp` need a retrain: Step 5).
- **Concrete execution order:**
  1. **Stage 0 light-frame & MKDS audit:** Split `platinum` geometry by heavy vs. light frames (confirm why light frames hit
     `4.34 ms`), inspect why `dlCloseOpen` (`CPI 17.8`), `tryDlRef` (`CPI 3.9`), and `lazyRun` (`CPI 3.5`) stall so hard on
     data/instruction misses, and size lazy lighting (`EXP-0074`) on today's code. The `GEOMS0=1` probe needs fixing first:
     it closes a build and divides its tables only at `Gpu3D::replay()`, so with no replays (`mkds`) it prints whole-run
     totals as one build. Close eager builds at each swap (event `0x202`) and fall back to dividing by swaps only when
     `T.replays == 0` (keeping `T.replays` on lazy/skipped scenes so skipped swaps do not dilute per-build counts); add
     `directFast` (plus the other eager/DL-cache helpers like `directRun`/`directPass`/`tryDlRef`/`dlCloseOpen`/`gxqClose`/
     `gxqMaybeOpen`) to kinds in `tools/geom/s0cat.py` (today they fall into "other"). The probe counts events, not time:
     estimate the ms as the unused share of lit normals (`(lit - used) / lit`) times the model ms of `normalCmd` +
     `lightOfSpec` in the same scene.
  2. **Shared ARM geometry kernels (reframed `EXP-0070`):** Move the hottest shared integer transform/cull/viewport routines
     (`addVertex`, `addPolygon` fast-inside/cull path, `processVertices`, and/or `directFast` inner command dispatch for MKDS)
     into ARMv5 assembly. Kernels that touch `Gpu3D` members must derive offsets from `offsetof` (with `static_assert`s),
     because `GEOM=check` inserts `#ifdef GEOM_CHECK` fields into `Gpu3D` and shifts offsets: standalone `geom_core_arm.S`
     cannot evaluate `offsetof` directly unless fed a generated header (as `src/core/jit/jit_offsets.c` ->
     `build/gen/jit_offsets.h`, keyed on `GEOM_DEFS`); otherwise keep them in a C++ TU ensuring `.equ` definitions precede
     any pass-1 assembler expressions (GCC emits bare top-level `asm` before function bodies under `-O2`), and keep
     `geom_core_arm.S` for pointer-only kernels. Give each kernel its own `.text.<name>` section, or `.palext` until the
     retrain below (watching `pgo.py`'s 60 KB cold-tail cap).
  3. **Platinum delivery & DL-cache hot-path cuts:** Fix the cold-miss / high-CPI hotspots found in Step 1 (`dlCloseOpen`,
     `tryDlRef`, `lazyRun`, `replayDlRef`/`replayQuads`) without bloating `gpu_3d.o`. Changing their branches invalidates
     `pgo/gpu_3d.gcda`: see Step 5.
  4. **Lazy lighting (`EXP-0074`):** Ship if Step 1 confirms real wins on `mkds` (target `~0.6–1.0 ms`) and zero regressions
     on Platinum/NSMB/held-out.
  5. **Guardrails:** Keep `.bss` delta ~0 and check `build/arm-pgo/nopgo.txt` after every step. New C++ helpers follow PR
     #44's `.palext` TU pattern, which leaves the profile valid. If a rewrite in Steps 2–4 puts `gpu_3d` in `nopgo.txt`, the
     whole module is built without its profile and the bench is not valid: retrain in the same PR (`tools/calib/pgo.py
     --export`, then restore the committed `pgo/hot_tns.ld`, which the export overwrites, and run `tns_link`—adjusting if
     retrained `gpu_3d` sizes trip its warm-group/stretch checks, and keeping `.palext` within the 60 KB cold-tail cap
     `pgo.py` enforces), and compare with a base retrained the same way. `nopgo.txt` must be empty before shipping. Verify
     bit-exactness with `GEOM=check` + `make test SUITE=geom,gx_direct,gx_dma,dl_cache,dl_watch`, and bench as section 5
     requires (`games.txt`, `boot.txt`, `scenes.txt`, and `heldout.txt` at `LAYOUT_SEED=0` & `1`).
- **Estimated upside:** **`~0.4–0.8 ms/frame`** on Platinum (`platinum` & `plat-walk-long`) and **`~2.5–4.5+ ms/frame`** on
  MKDS.
- **Done ([EXP-0114](experiments/EXP-0114-geometry-kernels.md)):** `mkds` gains `4.61–4.94 ms`, `nsmb-intro` `6.23–6.72 ms`,
  `zeldaph` `3.56–3.71 ms`, `nsmb` `0.72–0.73 ms`, `platinum` `0.45–0.47 ms` (`0.84 ms` on light frames), `plat-walk-long`
  `0.20–0.24 ms`, and `minecraftds` `0.16–0.46 ms` (matching or beating both targets with no 3D/homebrew regressions). The
  audit found no single hotspot in `lazyRun`, `tryDlRef` or `dlCloseOpen`; they are unchanged. Lazy lighting was sized at
  `0.52 ms` at most on `mkds` and not built.

#### W1.3 — Direct SRAM-to-Screen 3D Emit (Eliminate the 192 KB SDRAM Token Round-Trip)
- **Reframes:** [EXP-0086](experiments/EXP-0086-band-pipe.md) + PR #40 Step 3.
- **Target subsystem:** `r3df_pal_pack_arm` (`0.40 ms` avg / `0.96 ms` heavy) + `g2d_turn8_tokens` (`0.69 ms` avg on `turn=1`)
  / `g2d_f_emit_direct` + `g2d_copy_arm` (`1.11 ms` avg on `turn=0`).
- **Files:** `src/video/r3d/r3df_pal_band.h`, `src/video/r3d/r3df_palette_arm.S`, `src/video/g2d_fast.c`.
- **Concrete cuts:**
  1. When 2D is pure-3D and the view cache is not recording, convert finalized SRAM rows (`pr[1], zr[0..2]`) straight through
     the 2 KB RGB565 palette into `out->turn_at` (or `out->fb565`), skipping writing 96 KB of tokens to SDRAM and immediately
     reading all 96 KB back.
  2. Quick `turn=0` fix: pre-touch `g2d_strip` before `g2d_f_emit_direct` in `src/video/g2d_fast.c` to eliminate `g2d_copy_arm`'s
     `16.79 CPI` cold misses in headless benchmarks.
- **First step:** Measure pure-3D non-recording heavy-frame share on Platinum and benchmark direct emit cleanly on `turn=1`.
- **Estimated upside:** **`0.4–0.7 ms/frame`** on `platinum` (`0.2–0.4 ms` on walks).
- **Done ([EXP-0113](experiments/EXP-0113-raster-to-screen.md)):** headless `turn=0` gains `0.62–0.67 ms` on `platinum`,
  `0.66–0.83 ms` on the walks and `0.23–0.27 ms` on `plat-door`. Single-screen calculator play (`turn=1`) gains
  `0.18–0.25 ms` on `platinum`, `0.24–0.36 ms` on the walks and `0.06–0.10 ms` on `plat-door`. It covers recorded pictures
  and view-cache hits too, with the 2 KB RGB565 LUT in the unused 2 KB of `scanRows` SRAM (zero `.bss` growth). The tokens are
  still written, because the raster runs before the 2D is known; only the read-back is gone.

#### W1.4 — View Cache: Fast Projected-Polygon Fingerprints, Cheaper Encode & Smarter Admission
- **Revives:** [EXP-0105](experiments/EXP-0105-view-store-cost.md) (`~30–34%` cheaper encode on paper) +
  [EXP-0106](experiments/EXP-0106-view-picture-match.md) (**`-1.44 ms` measured on `plat-walk`** and **`-0.37 ms` zero-regression
  on `plat-walk-long`**, dropped solely for a `2 ms` bar; prototype preserved on local branch `view-match`).
- **Target subsystem:** `View Cache` (`1.44 ms` avg / `3.02 ms` heavy on `platinum`; `1.48–1.68 ms` on walks).
- **Files:** `src/noods/core/gpu/gpu_3d.cpp`, `src/video/r3d/r3df_v35*`.
- **Fixing `EXP-0106`'s prototype flaw:** `EXP-0106` spent `~5 ms` per match because it *rebuilt the stored view's polygons
  from raw commands* to verify equality. Storing a compact canonical projected-polygon digest/signature (or comparing compact
  projected vertex records directly) removes that 5 ms rebuild tax. Pair with:
  1. Comparing 16 packed tokens at once without color-number translation (`EXP-0105`: `~0.7 ms/view`), and
  2. Adaptive admission / faster bailout on routes with zero revisits so `platinum` stops burning `1.44 ms/frame` encoding
     views that almost never hit (only 3 hits in 299 frames).
- **Completed ([EXP-0112](experiments/EXP-0112-view-match-shipped.md)):** exact polygon matching (`v35_same`), fast DL-cached
  prefix verification (`Gpu3D::replayPrefixFast35` in its own `.palext` TU), and decoupled witness registration + 52/40 adaptive
  cold picture-store admission with zero extra `.bss`. Measured vs `main` (`fdccb78`) at two layouts (`0 / 1`): **`-1.59 ms`**
  on `plat-walk`, **`-0.43 / -0.45 ms`** on `plat-walk-long`, and **`-0.01 / -0.04 ms`** on `platinum`; `heldout_check.sh`
  passes. Compressed prefix snapshots and sticky-palette `encode_span` (`EXP-0105`) were also prototyped and closed as
  non-winning on ARMv5.
- **Estimated upside:** **`1.0–2.0 ms/frame`** on `plat-walk` / `plat-walk-long`, and **`0.3–1.0 ms/frame`** reduced miss
  overhead on `platinum` *(achieved `-1.59 ms` on `plat-walk`, `-0.43..-0.45 ms` on `plat-walk-long`, and eliminated the
  `+0.23 ms` cold-admission overhead on `platinum`)*.

---

### Wave 2 — Hardware-Probed SRAM Expansion & Clean Incremental Stackers

#### W2.1 — Level-3 On-Chip SRAM (13 Unused Boot-Loader Pages = 52 KB) for Hot Data
- **Revives:** [EXP-0055](experiments/EXP-0055-sram-not-built-stack-zone-level3.md) (13 unused SRAM pages) +
  [EXP-0088](experiments/EXP-0088-core-stack-in-sram.md) (core stack in SRAM: **actually built and measured `-0.35 ms`
  Platinum walk, `-0.97 ms` NSMB, `-2.46 ms` MKDS, zero regressions**, reverted solely for a `0.5 ms` walk bar!).
- **Why `EXP-0109` does NOT close this:** [EXP-0109](experiments/EXP-0109-sram-ranked-for-platinum.md) only reshuffled the
  existing 35 code pages (evicting MKDS/NSMB code). Adding up to **13 new pages strictly for hot data** evicts zero code:
  - 3D `scan_mem` / `jobs[]` ring (`~0.6–0.7 ms` calibrated, from `EXP-0086`),
  - Core stack top page (`~0.25–0.35 ms` Platinum, `~0.97 ms` NSMB, `~1.7–2.5 ms` MKDS, from `EXP-0088`),
  - `g2d` hot state (`~0.11 ms`, from `EXP-0109`).
- **Prerequisite:** CX II hardware safety probe (like [EXP-0056](experiments/EXP-0056-sram-level2-probe-hardware.md)) using a
  masked watch across file I/O, sleep, and USB audio (since boot-loader pages have power-on noise where whole-page CRC doesn't
  hold).
- **Estimated upside:** **`0.8–1.2 ms/frame`** on Platinum (`~1.0–2.5 ms` on NSMB and MKDS).

#### W2.2 — Remaining Native SDK Routines & OAM Family Thunk
- **Revives:** [EXP-0102](experiments/EXP-0102-sdk-routines-first-count.md) (stopped after `MIi_CpuSend32` won `-0.50 ms` on
  real CX II due to the old `2 ms` bar) + [EXP-0013](experiments/EXP-0013-io-row-divsqrt.md) (OAM family thunk estimated
  `~1 ms` on Platinum under older timings for 496 16-bit OAM C-path stores/frame).
- **Targets:** `MI_SendGXCommandAsync` setup (`~0.3 ms`), interrupt-mask glue (`~0.1 ms`), `NNS_G3dGeBufferOP_N3` (`~0.2 ms`),
  and re-sizing `EXP-0013`'s 16-bit OAM store thunk on today's calibrated build.
- **Estimated upside:** **`0.4–0.8 ms/frame`** on Platinum.

#### W2.3 — 3D Rasterizer Inner-Loop Polish
- **Follow-up to:** [EXP-0110](experiments/EXP-0110-palette-trans-and-flip-arm.md), [EXP-0094](experiments/EXP-0094-tile-depth-groups.md),
  [EXP-0095](experiments/EXP-0095-indexed-texture-rows.md).
- **Targets:** Peel left/right edge checks out of `.Llvl` / `.Lpsp` in `src/video/r3d/r3df_palette_arm.S`, route constant-S
  `TILE_PAIRS` rows (`r7 == 0`) into `.Luniform`, profile `r3df_scan_sides` (`0.70 ms` avg / `1.68 ms` heavy), and check
  whether `EXP-0094`/`0095` (`-0.12 ms` each) fit cleanly now that `.palext` solves link-shift regressions.
- **Estimated upside:** **`0.2–0.5 ms/frame`**.

---

### Wave 3 — High-Ceiling Algorithmic & Hardware-MMU Cuts

#### W3.1 — Shifted-Frame Incremental 3D Rendering (Idea 7b)
- **Revives:** [EXP-0107](experiments/EXP-0107-twinleaf-missing-ms.md) without its broken `dz == 0` assumption.
- **The observation:** Across consecutive newly drawn `platinum` 3D frames, **90% of screen pixels** (`92%` on `plat-walk`,
  `87%` on `plat-walk-long`) are identical after a single `(dx, dy)` shift. `EXP-0107` got only `34%` (`21%` on
  `plat-walk-long`) in polygon space because it required `dz == 0`—which threw away North/South walking terrain under
  Platinum's ~45°–55° pitched camera, where ground tiles shift vertically (`dy`), change depth (`dz != 0`, small `Δw`), and
  get newly clipped corners at the top/bottom screen edges every frame.
- **Two variants:**
  - **7b-Exact (bit-identical):** Only reuses polygons with exact `(dx, dy)`, uniform `dz`, and identical `w` / perspective
    interpolation (mainly pure East/West pans; North/South walking changes `w` slightly on every polygon).
  - **7b-NearExact (opt-in incremental scrolling / "Turbo" mode):** Matches polygons within `±1 px` / `1 texel`—including
    screen-edge-clipped polygons matched by sampled texture position rather than clipped corners—shifts the previous packed
    `(Z, token)` rows straight into the 4-row SRAM band buffer with a `dz` depth bias, and redraws only the newly exposed
    border strip, moving actors/NPCs, disoccluded actor boxes, and mismatched polygons, with a clean full-frame refresh
    every `N` frames (e.g., 4–8 frames or on stop) to prevent drift.
- **Five engineering constraints to handle cleanly:**
  1. *SDRAM bandwidth (`~0.8–1.4 ms`):* stream shifted `(Z, token)` directly into SRAM bands instead of a separate full-frame
     copy.
  2. *Palette token remapping:* keep the previous frame's `scanPalette` mapping (appending new materials until full) or remap
     via a 1 KB LUT during band load.
  3. *Sub-pixel / perspective drift:* periodic clean full frames prevent ±1 px / ±1 texel error accumulation.
  4. *Actor disocclusion:* mark both old and new bounding boxes of moving/disappeared polygons dirty.
  5. *View-cache synergy:* walks already hit the view cache on ~75% of frames; Idea 7b accelerates the remaining heavy miss
     frames and uncached `platinum` panning.
- **Estimated upside:** **`~3.0–5.0+ ms/frame`** on heavy scrolling `platinum` frames (strictly opt-in if non-bit-identical).

#### W3.2 — Guest RAM via Hardware MMU ([GUEST-MMU-PLAN.md](GUEST-MMU-PLAN.md))
- **Status:** Deferred behind Wave 1–2 safer exact cuts due to CX II freeze/abort-handler risk, **not** discarded.
- **Measured upside ([EXP-0103](experiments/EXP-0103-guest-mmu-count.md)):** **`0.59–0.74 ms`** on Platinum, **`1.30 ms` on
  NSMB**, and **`1.87 ms` on Mario Kart DS**. High value once Wave 1–2 are banked or when prioritizing NSMB and MKDS.

---

### Wave 4 — Opt-In Player Speed Settings & Repo/PGO Hygiene

#### Opt-In Player-Facing Levers (Clearly Documented Toggles)
- **432 MHz CPU speed** *(already in Settings)*: `+9.1%` clock = `~1.4–2.1 ms` headroom across all scenes.
- **Half-rate SPU mixing (16.384 kHz):** `~0.45–0.50 ms` across every scene.
- **Existing fast switches (`gxfast=1`, `dmanow`, `spuev=16` from `EXP-0038`/`0040`):** re-measure on current Platinum.
- **Opt-in 7b-NearExact** incremental scrolling 3D (Wave 3.1).

#### Repo & Build Hygiene
- **Clean PGO retrain and SRAM re-rank (immediately after W1.2 lands, before Wave 2):** `tools/calib/pgo.py --export` alone
  only refreshes the counters. It does not rank anything: it writes `pgo/hot_tns.ld` from `src/core/sram/hot_sections.ld`
  (filtered through `src/video/r3d/v35_order.sed` when `VIEWCACHE=1`) plus the fixed edits in `pgo.py`'s `ordering()`, and
  `.palext` code stays in the cold tail, in SDRAM. In order:
  1. **Port the hand-made placement** that exists only in `pgo/hot_tns.ld` to `hot_sections.ld` (or `ordering()`), or the export
     drops it: only `*(.text.interp_scan_block .text.jit_head .text.jit_head.*)` (PR #37). Do **not** port
     `r3df_palette_slow`, `r3df_p1_z_eqw_arm`, `r3df_pal_blend`/`r3df_p1_z_arm` before `r3df_pal_uniform_arm`, or the `0x6c0`
     page offset before `r3df_w3_lines_arm` into `hot_sections.ld`: `Makefile` already applies those via `VIEW_ORDER`
     (`src/video/r3d/v35_order.sed`), and adding them to `hot_sections.ld` without retiring `v35_order.sed` corrupts the
     generated script with duplicate entries. The byte pads (`. += 168;`, `. += 40;`, `. += 12;`, `. += 208;`, `. += 20;`)
     are not ported: this is where they retire.
  2. **Give the candidates their own sections:** move `r3df_pal_lcd_band`, `r3df_pal_edge_lcd_arm`, and each kernel in
     `src/video/r3d/r3df_lcd_arm.S` (`r3df_lcd_rows_arm`, `r3df_lcd_tokens_arm`, `r3df_lcd_rows_flat_arm`,
     `r3df_lcd_tokens_flat_arm` currently share one `.section .palext` directive) plus the hot W1.2 kernels from `.palext` to
     individual `.text.<name>` sections, so `sram_hot.py` (which excludes symbols at/after `nds_cold_begin`) and the linker
     can place each one.
  3. **Re-rank** with `tools/speed/sram_rank.sh` using `RUNS=...` over multi-game `tools/calib/run.sh` runs with `AUDIO=1`
     (`PROFCLOCK=0 AUDIO=1 XT=,pages=1,dlines=1` across Platinum, NSMB, and MKDS—not Platinum alone, which cost MKDS
     `+3.49 ms` in [EXP-0109](experiments/EXP-0109-sram-ranked-for-platinum.md), and **not** `sram_scenes.txt`'s defaults,
     which run `spusilent=1` / `turn=0` and would evict SPU code and never execute `r3df_lcd_rows_arm`; include `turn=1` /
     walk runs if ranking W1.3 LCD kernels). `sram_rank.sh` rewrites `hot_sections.ld` without the warm groups and the
     idle-line helpers before the stretch: put them back (with Step 1's `interp_scan_block`/`jit_head` placement and keeping
     the anchor lines `v35_order.sed` matches), and update `ordering()` where its expected lines changed.
  4. **Budget:** the hot stretch is full at 64 KB (`0x10000`, checked by `pgo.py`), so each function promoted evicts another.
     `r3df_pal_edge_arm` frees nothing: it is in a warm group after `nds_hot_end`, in normal memory. List the functions
     evicted (old stretch against the new one) and their cost per game in the PR before keeping the new order.
  5. **Export, check and bench:** `tools/calib/pgo.py --export`, then `tns_link` and the full bench of section 5.
- **Populate `docs/bench/scoreboard.csv`:** run `tools/speed/scoreboard.sh` on a clean `main` checkout with the bench ROMs
  and commit the initial `calc-4` rows.

#### Execution Order From Here
1. **W1.2** — 3D geometry ARM shared kernels (`addVertex`/`addPolygon`/`processVertices`/`directFast`) + Platinum light-frame
   delivery/DL-cache cuts + MKDS lazy lighting (`~0.4–0.8 ms` Plat, `~2.5–4.5+ ms` MKDS).
2. **Clean PGO retrain and SRAM re-rank** — port the hand-made placement, give hot `.palext` kernels their own sections,
   re-rank `hot_sections.ld` within the full 64 KB stretch, then export (steps under "Repo & Build Hygiene"; retires the byte
   pads).
3. **W2.1** — Level-3 SRAM masked hardware safety probe on CX II (`EXP-0055`/`0056`), then place `scan_mem`/`jobs[]`, core
   stack top page (`EXP-0088`), and `g2d` hot state in the 13 free pages (`0.8–1.2 ms` Plat, `1.0–2.5 ms` NSMB/MKDS).
4. **W2.2 & W2.3** — Remaining native SDK routines + OAM store thunk (`0.4–0.8 ms`), then 3D rasterizer inner-loop polish
   (`0.2–0.5 ms`).
5. **Wave 0** *(parallel, anytime on CX II)* — 3–5 min continuous Platinum hardware run to check steady-state ROM read ms and
   real 396 MHz frame times.

---

## 4. Complete Reopened Backlog Ledger (Previously Dismissed / Stopped Early)

| Experiment | Area | Measured / Sized Upside | Old Reason Stopped | Wave |
|---|---|---|---|---|
| [EXP-0013](experiments/EXP-0013-io-row-divsqrt.md) | jit/io | OAM family thunk `~1 ms` (older timings; re-size) | Skipped as Platinum-only | W2.2 |
| [EXP-0055](experiments/EXP-0055-sram-not-built-stack-zone-level3.md) | sram | 13 unused Level-3 SRAM pages (`~0.8–1.2 ms` data) | Masked hardware probe deferred | W2.1 |
| [EXP-0062](experiments/EXP-0062-direct-memory-block-guards.md) | jit | Software per-block base guards: re-sized in `EXP-0111` to `0.09–0.20 ms` Plat mean, `0.31–0.68` NSMB, `0.61–1.16` MKDS (old unit costs) | `1.5 ms` bar | W1.1 (MKDS/NSMB) |
| [EXP-0067](experiments/EXP-0067-cached-display-list-runs.md) | geom | Cached DMA display-list runs + boxes — **already shipped** (`nds_dlcache`/`nds_dlcull` in `gpu_3d.cpp`, on since v1.0) | Listed in error; already in `main` | Done |
| [EXP-0070](experiments/EXP-0070-geom-replay-in-assembler.md) | geom | ARM geometry replay `-0.18 ms` Platinum / **`-2.75 ms` MKDS** | `0.8 ms` Platinum stop rule | W1.2 |
| [EXP-0073](experiments/EXP-0073-denser-block-format.md) | jit | Dead-flag checks & denser blocks (`EXP-0111`: `~0.06–0.08 ms`; block head already 4→2 words) | `2.5 ms` bar; closed by `EXP-0111` | Closed |
| [EXP-0074](experiments/EXP-0074-geom-lazy-lighting-early-culling.md) | geom | Lazy lighting `~0.23 ms` Platinum / **`0.96 ms` MKDS** | `1.5 ms` bar | W1.2 |
| [EXP-0086](experiments/EXP-0086-band-pipe.md) | r3d/g2d | Direct SRAM→screen emit: **shipped** in `EXP-0113` (`-0.62..-0.67 ms` Platinum at `turn=0`, `-0.18..-0.25` at `turn=1`) | Old full-band pipe failed; reframed | Done |
| [EXP-0088](experiments/EXP-0088-core-stack-in-sram.md) | sram | Core stack in SRAM `-0.35 ms` walk, `-0.97` NSMB, **`-2.46` MKDS** | `0.5 ms` walk bar (reverted) | W2.1 |
| [EXP-0094](experiments/EXP-0094-tile-depth-groups.md) / [0095](experiments/EXP-0095-indexed-texture-rows.md) | r3d | Tile depth groups / indexed texture rows (`~0.12 ms` each) | Link-shift guard before `.palext` | W2.3 |
| [EXP-0102](experiments/EXP-0102-sdk-routines-first-count.md) | jit | Unbuilt SDK routines (`MI_SendGXCommandAsync`, etc. `~0.4–0.6 ms`) | `2.0 ms` bar | W2.2 |
| [EXP-0103](experiments/EXP-0103-guest-mmu-count.md) | jit | Guest MMU `0.59–0.74 ms` Plat, **`1.30` NSMB, `1.87` MKDS** | `1.5 ms` bar + freeze risk | W3.2 |
| [EXP-0105](experiments/EXP-0105-view-store-cost.md) / [0106](experiments/EXP-0106-view-picture-match.md) | r3d | **`-1.44 ms`** walk polygon match + `~30–34%` cheaper encode | `2.0 ms` bar + 5 ms raw rebuild | W1.4 |
| [EXP-0107](experiments/EXP-0107-twinleaf-missing-ms.md) | r3d | Shifted-frame 3D (`Idea 7b`, `~3–5+ ms` ceiling scrolling) | `3.0 ms` bar + broken `dz == 0` check | W3.1 |

---

## 5. Verification Bar for Every Shipped PR

- **Exactness:** Bit-identical pictures vs. the PC reference, plus identical audio PCM and binary save states with the change
  on and off (unless explicitly placed behind an opt-in non-exact player toggle).
- **Multi-layout & full-suite bench:** Measured at `LAYOUT_SEED=0` and `1` with `PGO=1` (no unexpected stale-profile modules),
  across `games.txt`, `boot.txt`, `scenes.txt`, and `heldout.txt`.
- **Zero regressions:** No scene slower beyond its `tools/speed/noise.txt` noise band.
- **Traceability:** Record predicted vs. measured gain in `docs/experiments/EXP-NNNN-*.md` and rebuild
  `docs/experiments/INDEX.md` (`python3 tools/exp_index.py`; verified by `make docs-check`).
