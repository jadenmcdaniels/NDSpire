# NDSpire Roadmap

**Draft, 1 January 2027**, checked against `main` `b4d170b`. Part A is the one plan: it joins CC0 (#115), the open issues
(#108 had their order) and the speed waves that were this page. Part B keeps those waves as they were written on
23 December 2026, for their measurements and reasoning. Where the two differ, part A holds.

---

# Part A: The plan

**Goal:** all code our own (CC0), all 48 open issues settled, Platinum still heading for 60 fps.

**How they combine:** where the code lives decides when an issue is done.
- In our own files: do it now, as normal PRs.
- In our code inside NooDS files: move the code out first, then fix it there.
- In NooDS's own code: no patch. The issue becomes a requirement and a test for the replacement.

Deferring that last group costs the main games little. Its big gains are in Metroid, Animal Crossing and Zelda.

### Step 1: Finish what is open
- Merge #120 (closes #71), then #121, then #122. Conflicts to resolve: `LICENSING.md` and `tools/cc0_audit.py`.
- One calculator session: #122's smoke test before it merges, a long run with level-3 on-chip memory (Platinum was 0.93 ms faster), and the roadmap's 3-5 minute Platinum run.
- Make this page the only plan. Close #108 into it; #115 stays open as the CC0 checklist, without an order of its own. Fix the outdated docs (#106, #89).

### Step 2: Measurements we can trust
- Bench and tool faults: #103, #105. Calculator memory without resets: #51 (plan in #52).
- Replace the clock, then SPI. They are small, so they test the clean-room method, and they fix #95 and #98.
- #109: let Black 2 keep its own sound driver for now.
- Then #104 (loading, two-screen and new held-out scenes), then #100 (noise bands), then fill in the scoreboard.

### Step 3: Gains in our own code (alongside 4 and 5)
- **Platinum first:** #72 (44 to 52 fps, simulated), #73, #82, #81.
- **JIT:** #66 and #67 (Mario Kart loading, -19 ms a frame), #68, #69, then the roadmap's base-register guards for NSMB and Mario Kart.
- **2D:** #59, then #57 with its Super Mario 64 DS fix.
- **App:** #70, #74, #111, and #123 together with #85.
- The audit's prototypes for #66, #67, #74 and #81 still apply to `b4d170b`.

### Step 4: Separate our code from NooDS's
- **Geometry** out of `gpu_3d`, then #60, #61, #62, #63, #75, with one profile retrain for all.
- **Sound mixing** out of `spu`, then #83, part 1 of #64, and the end-of-sound item of #99. #64's Platinum loss must be solved first.
- Our parts of `gpu` and `hle_arm7`, moved without changes.
- Rewrite the NooDS passages in the 2D, 3D and geometry files, and replace the GPL save-type list.
- **Then the large Platinum item:** reuse the last 3D picture when the view only shifts (estimated 3-5 ms on heavy scrolling frames; opt-in if not exact). Also #88 and hidden spans on the NSMB map.

### Step 5: Replace the NooDS core, one module at a time
1. **Scheduler, interrupts, state format.** Old save states stop loading here, once; battery saves are unaffected.
2. **Memory map and video memory:** store hooks for #56 and #58, direct stores for #77, the prefetch item of #99. Count #87 first, and leave room for the guest-MMU idea.
3. **2D registers, display timing, capture:** #56, #58, #76, part 2 of #64, and the line and 2D leads of #90.
4. **CPU run loops, CP15, decode tables:** #86. NooDS's interpreter goes.
5. **DMA, timers, IPC, division:** #65, #84, part 3 of #64, the zero-count item of #99.
6. **Cartridge, Wi-Fi registers, input, BIOS, cheats, DLDI:** the card-read lead of #90.
7. **Rest of 3D, sound unit, ARM7 replacement, sound driver:** the real fix for #109, #80, the command-29 item of #99, optional half-rate sound.

### Step 6: Last
- Guest memory through the MMU (0.6 ms Platinum, 1.9 ms Mario Kart): only after module 2, with its own go-ahead because it can freeze the calculator.
- Two small roadmap leftovers: time the old fast switches again (`gxfast`, `dmanow`, `spuev`), and the JIT's unaligned-load cut (under 0.15 ms, so perhaps dropped).
- #78 (on-chip code per game), what is left of #90, a full profile retrain, new reference hashes, then the CC0 release.

### Rules for every step
- **Clean room, as in #120 and #121:** one session writes the specification and tests; another writes the code without seeing NooDS, the issue links or the audit patches.
- **Each new module** has a build switch and runs against the old one. First identical, then the bug fixes, then the speed-ups, in separate commits.
- **To ship:** same pictures, sound and states, no scene slower past its noise band, and a calculator run for each core module.
- Only one open PR at a time may change the link order or the trained profiles.

### Decided
- **Sound driver:** it stays and is written again, last. Dropping it would cost about 5.7 ms on NSMB.

### Still open (the plan assumes these)
- **Core:** module by module, so every step ships. The alternative, a whole new core beside the old one, ships nothing until the end.
- **Speed bar for replaced modules:** the average of five link layouts, not two single ones. In #119, 130 of 136 trial layouts made some scene slower, mostly by under 1%.
- **From #115:** keep `g2d*` and `interp*` once the copied passages are gone, ship a notice file with the `.tns`, and stay in this repository.

---

# Part B: The speed waves of December 2026 (reference)

**Baseline:** `68eead6` (PR #41 / [EXP-0110](experiments/EXP-0110-palette-trans-and-flip-arm.md)), Platinum 24.9 ms; it is 22.2 ms at `b4d170b`.  
**Performance report:** [PERF-REPORT.md](PERF-REPORT.md) | **Experiment log:** [INDEX.md](experiments/INDEX.md)

The 432 MHz column in section 2 does not go with USB sound: the program refuses a raised clock while a USB sound adapter is in use (#106).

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
    W2A["W2.1: Level-3 SRAM 13 unused pages for hot data (built, EXP-0116; passed on a CX II, -0.9 ms there)"]
    W2B["W2.2: Remaining SDK routines (done, EXP-0117, -0.6 ms) + W2.3: 3D inner loops (done, EXP-0118, -0.7 ms; MKDS -16.9, NSMB map -18)"]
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

#### W2.1 — Level-3 On-Chip SRAM (13 Unused Boot-Loader Pages = 52 KB) for Hot Data (Built: [EXP-0116](experiments/EXP-0116-sram-level3-hot-data.md); Passed on a CX II, Off by Default)
- **Status:** built and measured in the model, **off by default** (`SRAM_L3=0`). A calculator build uses a page only when it is
  named in `make tns SRAM_L3=MASK`, and the mask comes from the hardware probe `sram3_probe.tns` ([PROBE.md](PROBE.md),
  section 3). **On one CX II all 13 pages passed**, and Platinum is 0.93 ms
  a frame faster there (`turn=1`, 396 MHz). Off by default.
- **Measured, model, layouts 0 / 1:** platinum `-0.83 / -0.82 ms` (`turn=1`: `-0.92 / -0.92`), plat-walk-long `-0.62 / -0.63`
  (`turn=1`: `-0.64 / -0.66`), NSMB `-0.90 / -0.89`, MKDS `-3.04 / -3.15`; none of 28 scenes slower past its band; pictures,
  sound and save states exact.
- **What the estimate got wrong:** the three items as whole pages give far less than their miss counts say (`scan_mem` / `jobs[]`
  `-0.21 ms` on Platinum; `g2d` hot state `+0.13`), because a page in a new megabyte costs `0.13 ms` of table walks in every
  scene. The gain comes from picking the hottest **lines** of all static data and linking them behind the hot code.
- **The core stack's top page was already on-chip:** [EXP-0088](experiments/EXP-0088-core-stack-in-sram.md) came back before
  NDSpire 1.0. It gives `0.30 ms` on Platinum, `0.17` on the walk, `0.29` on NSMB and `1.7` on MKDS, and is in every baseline.

#### W2.2 — Remaining Native SDK Routines (Done: [EXP-0117](experiments/EXP-0117-native-sdk-routines.md))
- **Estimated `0.4–0.8 ms/frame` on Platinum, measured `-0.61 / -0.58 ms`.** Whole NitroSDK routines as templates in the translated code
  (`src/core/jit/jit_tpl_arm.S`, `sdkleaf=` bits 8 to 256): `OS_DisableInterrupts` / `OS_RestoreInterrupts`, `MI_DmaSetParams`,
  `MIi_CpuCopy16` to OAM, `OS_SetIrqFunction` / `OS_GetIrqFunction`, the interrupt handler and its return, and a compact ARM fast loop (`jit_tpl_gxsend_arm`) for the GXFIFO send loop without a stage.
- **Measured, model, layouts 0 / 1:** `platinum` `-0.61 / -0.58`, `plat-walk-long` `-0.63 / -0.60`, `plat-door` `-0.56 / -0.56`, `mkds` `-1.34 / -1.39`, `nsmb` `-0.17 / -0.18`, `nsmb-intro`
  `-1.07 / -1.08`; 13 of 28 scenes faster past their band at both layouts, none slower past its band; pictures, sound and save states exact.
- **No routine alone gives more than `0.15 ms` on Platinum.** Sized one by one they look too small; built together they are the estimate.
- **The OAM store thunk was already shipped** (`jit_tk_w_oam16`, since NDSpire 1.0): no OAM access reaches the C path.
- **What limits it is the instruction cache:** larger templates with fewer instructions were slower. `NNS_G3dGeBufferOP_N3`, and the handler and
  DMA set-up as other games have them, were built and taken out for that reason.

#### W2.3 — 3D Rasterizer Inner-Loop Polish (Done: [EXP-0118](experiments/EXP-0118-rasterizer-inner-loops.md))
- **Estimated `0.2–0.5 ms/frame` on Platinum, measured `-0.71 / -0.68 ms`** (`-0.61 / -0.62` with `turn=1`). The larger gain is in the games that do not take the packed
  path: the general one, which Platinum never runs, was 45–80% of the frame in most of their 3D scenes.
- **Measured, model, layouts 0 / 1:** `platinum` `-0.71 / -0.68`, `plat-walk-long` `-0.30 / -0.28`, `plat-door` `-0.31 / -0.30`, `mkds` `-16.87 / -16.84`, `nsmb` `-2.27 / -2.30`, `nsmb-map`
  `-18.16 / -18.07`, `nsmb-intro` `-20.03 / -20.01`, `zeldaph` `-26.13 / -25.85`, `sm64ds` `-50.25 / -52.87`, `jamclown` `-55.51 / -54.50`, `delve` `-12.16 / -12.35`, `minecraftds` `-7.05 / -6.90`; 16 of 28 scenes
  faster past their band at both layouts, none slower past its band; pictures, sound and save states exact. Not run on a calculator yet.
- **Packed path (Platinum):** `.Llvl` / `.Lpsp` in two passes with the edge pixels as runs of their own, [EXP-0094](experiments/EXP-0094-tile-depth-groups.md)'s groups of four, `r3df_scan_sides` and the
  depth profiles in assembler, a material run cache in `r3df_scan_frame`, and the pack and the write to the screen in one pass at both `turn=0` and `turn=1`.
- **The rest of [EXP-0095](experiments/EXP-0095-indexed-texture-rows.md) has no headroom left:** repeated rows, built again, save `0.02–0.03 ms`.
- **General path:** the W-buffered line loop and its set-up, the same for Z-buffered polygons (with direct white-span loop entry), NSMB's flat-on small polygons, the frame set-up, kernels for span classes that ran in generic C (linear
  spans, polygons and textures without a palette), lines drawn straight into the output, and a texture cache that emptied itself every frame (`sm64ds`, `-42.5 ms` alone).
- **Left:** a depth bound per line for hidden spans (about `0.4 ms` on `nsmb-map`). Sparse Z-buffered lazy row clearing was measured and dropped (regressed `nsmb-intro` by `+0.90 ms`).
- **For the next change here:** retrain only the modules it touches (`pgo.py --export MODULE…`) and run `tools/speed/moved.py` on both programs: a full retrain moved two thirds of the other functions.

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
- **Clean PGO retrain and SRAM re-rank: done ([EXP-0115](experiments/EXP-0115-pgo-retrain-sram-rerank.md)).** Paired PGO
  expanded from 21 to 31 modules (adding `r3df_raster`, `interp_glue`, `v35_codec`, `r3df_lcd`, `g2d_lcd`, `geom_arm`,
  `hle_arm7`, `cartridge`, `scan_join`) and trained on both `turn=0` and `turn=1` plus `plat-walk-long`. At layouts 0 / 1:
  `platinum` `-0.34 / -0.37 ms` (`turn=1` `-0.29 / -0.32`), `plat-walk-long` `-0.32 / -0.36` (`turn=1` `-0.26 / -0.30`),
  `mkds` `-0.85 / -1.05`, `nsmb` `-0.17 / -0.19`, `nsmb-map` `-0.84 / -0.99`, `nsmb-intro` `-2.13 / -2.33`; none of the 28
  scenes is slower beyond its band.
  - The byte pads are gone. Fixed page offsets in `src/core/sram/hot_sections.ld` replace them, so `tools/calib/pgo.py --export`
    now reproduces `pgo/hot_tns.ld` whole: edit `hot_sections.ld`, never the exported file.
  - `.palext` (24 KB) did not fit in the calculator's 60 KB cold block and now follows it; `nds_small_begin` is aligned to
    `0x9dc` on TNS too so `r3df_sp_vals` clears `r3df_side_make`, and the block's size check holds again.
  - Both stretches stay strictly within `0x10000` (`tns_link` enforces `<= 0x10000`): `PGO=0` holds `0xf98c` (1,652 B spare),
    `PGO=1` holds `0xfbe8` (1,048 B spare), and lenient `PGO=1` builds with stale profiles automatically fall back to a
    reduced ordering (`hot_stale.ld`, moving `jit_c_fallback` after `nds_hot_end`) so ordinary edits or another GCC version
    stay within `0x10000`. A function promoted still evicts another.
- **Populate `docs/bench/scoreboard.csv`:** run `tools/speed/scoreboard.sh` on a clean `main` checkout with the bench ROMs
  and commit the initial `calc-4` rows.

#### Execution Order
Replaced by part A. What was left here (W2.1 on the calculator, Wave 0) is in its step 1.

Done: **W1.2** ([EXP-0114](experiments/EXP-0114-geometry-kernels.md)), then the **clean PGO retrain and SRAM re-rank**
([EXP-0115](experiments/EXP-0115-pgo-retrain-sram-rerank.md)), **W2.2** ([EXP-0117](experiments/EXP-0117-native-sdk-routines.md)), and **W2.3**
([EXP-0118](experiments/EXP-0118-rasterizer-inner-loops.md)).

---

## 4. Complete Reopened Backlog Ledger (Previously Dismissed / Stopped Early)

| Experiment | Area | Measured / Sized Upside | Old Reason Stopped | Wave |
|---|---|---|---|---|
| [EXP-0013](experiments/EXP-0013-io-row-divsqrt.md) | jit/io | OAM family thunk: **already shipped** since NDSpire 1.0 (`jit_tk_w_oam16`) | Listed in error; already in `main` | Done |
| [EXP-0055](experiments/EXP-0055-sram-not-built-stack-zone-level3.md) | sram | 13 unused Level-3 SRAM pages: **built** in `EXP-0116`, off by default | Masked hardware probe passed all 13 pages on one CX II | W2.1 |
| [EXP-0062](experiments/EXP-0062-direct-memory-block-guards.md) | jit | Software per-block base guards: re-sized in `EXP-0111` to `0.09–0.20 ms` Plat mean, `0.31–0.68` NSMB, `0.61–1.16` MKDS (old unit costs) | `1.5 ms` bar | W1.1 (MKDS/NSMB) |
| [EXP-0067](experiments/EXP-0067-cached-display-list-runs.md) | geom | Cached DMA display-list runs + boxes — **already shipped** (`nds_dlcache`/`nds_dlcull` in `gpu_3d.cpp`, on since v1.0) | Listed in error; already in `main` | Done |
| [EXP-0070](experiments/EXP-0070-geom-replay-in-assembler.md) | geom | ARM geometry replay `-0.18 ms` Platinum / **`-2.75 ms` MKDS** | `0.8 ms` Platinum stop rule | W1.2 |
| [EXP-0073](experiments/EXP-0073-denser-block-format.md) | jit | Dead-flag checks & denser blocks (`EXP-0111`: `~0.06–0.08 ms`; block head already 4→2 words) | `2.5 ms` bar; closed by `EXP-0111` | Closed |
| [EXP-0074](experiments/EXP-0074-geom-lazy-lighting-early-culling.md) | geom | Lazy lighting `~0.23 ms` Platinum / **`0.96 ms` MKDS** | `1.5 ms` bar | W1.2 |
| [EXP-0086](experiments/EXP-0086-band-pipe.md) | r3d/g2d | Direct SRAM→screen emit: **shipped** in `EXP-0113` (`-0.62..-0.67 ms` Platinum at `turn=0`, `-0.18..-0.25` at `turn=1`) | Old full-band pipe failed; reframed | Done |
| [EXP-0088](experiments/EXP-0088-core-stack-in-sram.md) | sram | Core stack's top page in SRAM: **already shipped** since NDSpire 1.0 (`core_stack.h`) | Listed in error; already in `main` | Done |
| [EXP-0094](experiments/EXP-0094-tile-depth-groups.md) / [0095](experiments/EXP-0095-indexed-texture-rows.md) | r3d | Tile depth groups: **shipped** in `EXP-0118` (`-0.12 ms` Platinum). Indexed texture rows: built again and dropped (`-0.02..-0.03 ms`; its uniform rows were already in) | Link-shift guard before `.palext` | Done |
| [EXP-0102](experiments/EXP-0102-sdk-routines-first-count.md) | jit | Unbuilt SDK routines: **shipped** in `EXP-0117` (`-0.61 ms` Platinum, `-1.34` MKDS, `-0.17` NSMB) | `2.0 ms` bar | Done |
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
