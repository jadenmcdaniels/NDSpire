# Pokémon Platinum at 60 FPS (396 MHz): Consolidated Report & Next-Steps Roadmap

**Date:** December 23, 2026  
**Baseline:** `main` (`79ac5e1`, PR #40) + **PR #41** ([EXP-0110](experiments/EXP-0110-palette-trans-and-flip-arm.md))  
**Target constraint:** Strict **396 MHz**, USB sound on, every frame drawn (`render=1`), exact bit-identical output unless explicitly opted out behind a player setting.  
**60 FPS budget:** `16.67 ms` total → **`~15.1 ms` emulation** (leaving `~1.6 ms` for OS + LCD present).  
**Related docs:** [PERF-REPORT.md](PERF-REPORT.md) | [ROADMAP.md](ROADMAP.md) | [EXP-0110](experiments/EXP-0110-palette-trans-and-flip-arm.md) | [Experiment Index](experiments/INDEX.md)

---

## 1. Executive Summary: Where We Stand Now

Between [PR #40's baseline](PERF-REPORT.md) (`79ac5e1`), follow-up local experiments (`EXP-0105`–`EXP-0109`), our Step 1–2 diagnostics, and **PR #41** ([EXP-0110](experiments/EXP-0110-palette-trans-and-flip-arm.md)), we have both shipped a concrete exact 3D win and ruled out several dead ends at Stage 0 before spending implementation effort on them.

### Current Model Speed (396 MHz, `ENGINE=core`, `PGO=1`, Calibrated Timings)

| Scene | `main` (`79ac5e1`) | After PR #41 (`EXP-0110`) | Real `turn=1` Est.* | Whole Frame (+1.63 ms) | FPS | Still Over 15.1 ms |
|---|---:|---:|---:|---:|---:|---:|
| **`platinum`** (Twinleaf, heaviest) | 25.31 ms | **24.90 ms** (`-0.41 ms`) | **~24.48 ms** | ~26.1 ms | ~38 fps | **+9.4 ms** |
| **`plat-walk`** (short walk) | 20.99 ms | **~20.6 ms** | **~20.2 ms** | ~21.8 ms | ~46 fps | **+5.1 ms** |
| **`plat-walk-long`** | 19.38 ms | **19.19 ms** (`-0.19 ms`) | **~18.8 ms** | ~20.4 ms | ~49 fps | **+3.7 ms** |
| **`plat-door`** (house entry/exit) | 15.43 ms | **15.29 ms** (`-0.14 ms`) | **~15.1 ms** | ~16.7 ms | **~60 fps** | **~0.0 ms** |
| **`plat-bag`** (2D menu) | 8.32 ms | **8.31 ms** | ~8.3 ms | ~9.9 ms | **60 fps** | — |

*\*`turn=1` note: Real single-screen calculator play ([app.c](../src/app/app.c)) already bypasses `g2d_f_emit_direct` + `g2d_copy_arm` via `g2d_turn8_tokens`, saving **`-0.42 ms/frame` avg (`-0.99 ms` heavy)** relative to headless `tools/speed/shipped.txt` (`turn=0`). Note also that ~`0.9 ms` of `platinum`'s 299-frame average is one-time JIT compilation loading cost that fades in continuous play.*

> **The Physics Wall ([ROADMAP.md](ROADMAP.md)):** On `platinum`, even with **zero code stalls and zero data stalls** (a hypothetical zero-latency memory), emulation still takes **`15.2 ms`** vs. the **`15.1 ms`** budget (now `~14.8 ms` after PR #41). Memory/cache/SRAM tuning alone can bring the walks very close to 60 fps, but reaching 60 fps in heavy scrolling Twinleaf Town requires **eliminating actual algorithmic work** (fewer rasterized pixels, fewer transformed polygons, or fewer emulated guest instructions).

---

## 2. Scorecard of PR #40's 6 Steps + Our Diagnostics & PR #41

*(Note: `EXP-0105`–`EXP-0109` were run on local unmerged experiment branches off `79ac5e1` and are summarized here alongside our diagnostics and PR #41.)*

| PR #40 Step | Original Goal | What Happened (Evidence) | Status |
|---|---|---|---|
| **Step 1: View cache** (cheaper store + polygon match + never pause) | `-0.4` to `-2.5 ms` | `EXP-0105` showed encoding can save at most ~30–34% on paper (not 50%). `EXP-0106` built polygon-match + `1-in-3 after 64` → `-1.44 ms` short walk, `+0.23 ms` slower on `platinum` (missed bar). Our Stage-0 simulation of **revisit-triggered / 2nd-sight admission** on [EXP-0104](experiments/EXP-0104-view-cache-miss-causes.md) traces saved `-1.14 ms` on `platinum` (`-1.01 ms` for non-consecutive repeat wake), but regressed walks by `+1.55` to `+2.71 ms` because out-and-back walks visit most views only twice. | **Closed** (exact admission/store policies exhausted) |
| **Step 2: SRAM ranked for Platinum** | `-0.5 ms` | `EXP-0109` re-ranked all 35 existing SRAM pages on PGO + calibrated timings → only `-0.17` to `-0.20 ms` on Platinum, while regressing MKDS `+3.49 ms` and NSMB `+0.96 ms`. Hot code pages are already on-chip. | **Closed** for existing 35 pages (re-opens only via **Level 3** adding *new* pages) |
| **Step 3: 3D picture to screen** (`g2d_f_emit_direct` + `g2d_copy_arm`) | `-0.4 ms` | **Key discovery:** Single-screen calculator play (`turn=1`) *already skips* both functions and runs `g2d_turn8_tokens` (`-0.42 ms` avg / `-0.99 ms` heavy already live on hardware). Linear `turn=0` only paid `16.79 CPI` in `g2d_copy_arm` because `g2d_strip` wasn't pre-touched before `g2d_f_emit_direct` ([g2d_fast.c](../src/video/g2d_fast.c)). The real remaining target is skipping the 96 KB SDRAM round-trip (`r3df_pal_pack_arm` + `g2d_turn8_tokens`). | **Reframed** → Direct SRAM-to-`turn_at` emit (Track 2B) |
| **Step 4: Palette band loop** (`r3df_palette_band_arm` + hidden pixels) | `-0.5 ms` | `EXP-0108` proved finer front-to-back sorting loses (`+0.12..+0.24 ms`) because a hidden pair costs ~16 cyc vs. ~30 shown (free-oracle ceiling only `0.7 ms`). **However**, our heavy-frame breakdown uncovered **2.73 ms/heavy** (`1.14 ms` avg) hiding in C fallbacks (`r3df_pal_quad`, `r3df_pal_general`, `r3df_udiv`) plus `r3df_scan_insert` overhead (`0.12 ms`) — **shipped in PR #41 ([EXP-0110](experiments/EXP-0110-palette-trans-and-flip-arm.md)) for `-0.411 ms` avg / `-0.971 ms` heavy on `platinum`**, zero regressions across all 26 scenes. | **Partly harvested (PR #41)**; only minor inner-loop polish left |
| **Step 5: Missing 8 ms in Twinleaf** | Find `>= 3 ms` ceiling | `EXP-0107` found no single exact `>= 3 ms` ceiling under fixed-depth matching (`34%` polygon area = `2.7 ms`, hidden pixels `0.7 ms`, unseen geometry `0.6 ms`, no guest routine > `0.3 ms` after `MIi_CpuSend32`). **One untested gap remains:** `EXP-0107` required *identical depth* (`dz == 0`), discarding North/South scrolling polygons → **Idea 7b**. | **Open via Idea 7b Stage-0 count** |
| **Step 6: Long calculator run** | Confirm ROM reads + LCD | Not run yet. Still **critical**: [EXP-0099](experiments/EXP-0099-calculator-cpu-gap-first-look.md) saw `1.93 ms/frame` of ROM reads on `platinum`; whether steady-state play drops that near `0 ms` or keeps paying `1–2 ms` changes the real hardware gap dramatically. | **Move to top priority (Track 1)** |

---

## 3. Where `platinum`'s 24.90 ms Goes Now (Post-PR #41)

On `platinum` (299 frames: **125 heavy drawing frames at 45.95 ms**, **174 light frames at 9.77 ms**):

```mermaid
flowchart LR
    T["Total: 24.90 ms avg (Heavy: 45.95 ms | Light: 9.77 ms)"]
    T --> R3D["3D Drawing: 7.62 ms (-0.41 ms in PR #41)"]
    T --> CPU["Game CPU + JIT compile: 8.02 ms (CPU 7.07 + load JIT 0.95)"]
    T --> GEO["3D Geometry: 3.48 ms (4.3 ms on light frames)"]
    T --> VC["View Cache: 1.44 ms (encode_span + v35_try on misses)"]
    T --> G2D["2D Output: 1.23 ms (0.83 ms with turn=1 on calc)"]
    T --> SYS["SPU 0.87 + Sched/DMA/IO 1.03 + libc/FE/misc 1.21 = 3.11 ms"]
```

### Updated Heavy-Frame 3D Breakdown (Post-PR #41)
- `r3df_palette_band_arm` (opaque tiles & general spans): **3.26 ms avg** (`~7.8 ms` heavy)
- `r3df_scan_sides` + `r3df_scan_frame` + `shapes` + `profile`: **1.66 ms avg** (`~4.0 ms` heavy)
- `r3df_pal_pack_arm` + `r3df_pal_edge_arm`: **0.74 ms avg** (`~1.77 ms` heavy)
- New `.palext` ARM kernels (`tquad_arm` + `tgen_arm` + `flip_arm` + `uniform_arm`): **0.81 ms avg** (`~1.94 ms` heavy)
- Remaining C fallbacks (`r3df_pal_general` Gouraud/linW + `r3df_pal_quad` linW): **0.19 ms avg** (down from **`1.14 ms` avg** — 83% eliminated)
- Everything else (`tex_get`, `source_hash`, `walk_line`, `scan_edge`, `pal_frame`, `pal_build`, `pal_blend`, `pal_intern`, `fill_words`): **0.96 ms avg**

> **Key lesson from PR #41 ([EXP-0110](experiments/EXP-0110-palette-trans-and-flip-arm.md)):** Cutting 83–90% of C fallback instructions yielded `-0.41 ms` instead of the pre-build `0.7–0.9 ms` estimate because passing pixels inside `r3df_pal_tgen_arm` spend **8+ CPI on texture and LUT D-cache misses**. Reducing instruction count on the same pixels hits diminishing returns fast — big wins from here must reduce **cache misses on hot data (SRAM / direct emit)**, **CPU stub overhead (every scene)**, or **the number of pixels/polygons drawn (Idea 7b)**.

---

## 4. Deep Dive: Idea 7b — Shifted-Frame Incremental 3D Rendering with `(dx, dy, dz)`

### 4.1 The Mystery in `EXP-0107` (90% Equal Pixels vs. 34% Matching Polygons)

In `EXP-0107`, a probe compared each newly drawn `platinum` 3D frame against the frame drawn right before it:
- **90% of final screen pixels** (`92%` on `plat-walk`, `87%` on `plat-walk-long`) were **identical** after shifting the previous image by a single `(dx, dy)` offset.
- Yet when `EXP-0107` checked how many **polygons** shifted cleanly with the **exact same vertex depth `z`**, only **34% by area** matched (`21%` on `plat-walk-long`).

**Why did 56% of the matching screen area disappear between pixel space and polygon space?**

Pokémon Platinum's overworld camera pitches downward at roughly **~45°–55°** looking at a flat ground grid with trees, houses, fences, and grass:
1. **Walking East or West (pure X camera translation):**
   - World points move parallel to the camera image plane.
   - Screen `x` shifts by a uniform `dx`, screen `y` stays constant, and **camera-space depth `z` stays identical (`dz == 0`)**.
   - `EXP-0107`'s exact-depth check caught these (`53%` on `plat-walk`, which includes horizontal movement).
2. **Walking North or South (Z camera translation under a pitched camera):**
   - Moving forward/backward along the ground plane shifts world points **both vertically on screen (`dy`) AND closer/farther from the camera (`dz != 0`, and `w` changes slightly)**.
   - Even when the ground tile's rendered RGB pixels are **identical** (just shifted up/down by `dy` pixels), every vertex's `z` changed by `dz` — so `EXP-0107`'s `z_new == z_old` test discarded **nearly 100% of North/South scrolling terrain**.
   - In `plat-walk-long` (Twinleaf pond → north junction, mostly North/South walking), `EXP-0107`'s `dz == 0` check dropped to **21% polygon area**, even though **87% of the pixels were still identical**.

### 4.2 Two Distinct Variants of Idea 7b (Exact vs. Near-Exact)

#### Variant 7b-Exact (Strict Bit-Identical, Perspective-Safe)
- **Under constant-`w` horizontal pan (`dy == 0, dz == 0, dw == 0`)**: shifting `(color, depth)` horizontally by integer `dx` produces bit-identical texel sampling and Z interpolation for every polygon whose vertices satisfy `(x', y', z', w', s', t', color') == (x + dx, y, z, w, s, t, color)`.
- **Under North/South scrolling (`dy != 0, dz != 0`)**:
  - Platinum uses a **narrow-FOV perspective projection** (which is why 87–90% of pixels still match after a pure `(dx, dy)` shift).
  - For *strict bit-identicalness*: if a polygon's vertices shift by exact integer `(dx, dy)` **and** exact uniform `dz` **and** identical `w` (or equal `w` ratio so edge stepping `xl/xr` and perspective factors `q` match identically), it is **provably bit-identical**. If `w` changed enough to grow a polygon by even 1 pixel, **7b-Exact rejects that polygon and re-rasterizes it**.
- **How dirty-region rasterization works:**
  1. Keep the previous frame's static background `(Z, token)` state (`256 × 192`).
  2. After `Gpu3D` projects the new frame's ~286 polygons (`2.6 ms` — unchanged), match polygons against the previous frame by `(tex, pal, s, t)` to find the dominant integer `(dx, dy)` and median `dz`.
  3. Partition polygons into **matched static** vs. **dirty** (newly entered border polygons, moving actors/NPCs/shadows, animated textures, or any polygon whose screen footprint or `w` changed).
  4. Build a dirty mask covering: (a) the newly exposed 2–8 px screen border strip, (b) bounding boxes of every dirty polygon, and (c) **old** bounding boxes of disappeared/moved polygons (to repair disoccluded terrain behind moving characters).
  5. Shift the previous packed `(Z, token)` rows by `(dx, dy)` with a `dz << 11` depth bias straight into SRAM bands, clear only dirty pixels, rasterize only polygons overlapping dirty regions, and re-run `r3df_pal_edge_arm` along dirty boundaries and the screen border.

#### Variant 7b-NearExact (Screen-Space Reprojection / Optional "Turbo" Setting)
- If Stage 0 finds that Platinum's narrow perspective changes `w` on North/South walks just enough that strict vertex equality rejects most North/South polygons, a relaxed opt-in variant can accept polygons shifted within `±0.5–1 px` with a uniform `dz` bias, refreshing a clean full frame every `N` frames (e.g., every 4–8 frames or whenever the player stops) to prevent any drift.
- **Tradeoff:** Cuts heavy 3D rasterization by **50–70% (`~3–5 ms/frame` avg)** with near-invisible differences in motion, **but is NOT bit-identical to the PC reference** (would live strictly behind an opt-in player setting).

### 4.3 Five Real Engineering Traps to Size in Stage 0

1. **Buffer size & SDRAM bandwidth (`~0.8–1.4 ms` tax):** Storing/reading a full 192 KB `(Z, token)` buffer costs SDRAM bandwidth. Doing the shifted read directly into the 4-row SRAM band buffer avoids a separate copy pass, keeping only one read + one write.
2. **Palette token remapping across frames:** Dynamic palette indices (`0..1023`) shift when a new material enters the screen. Reusing the previous frame's `scanPalette` mapping (appending new materials until full) or remapping via a 1 KB LUT during the SRAM band load solves this.
3. **Sub-pixel camera steps:** Fractional camera speeds (`1, 2, 1, 2 px/frame`) can cause `±1 px` rounding jitter between adjacent polygons. Stage 0 measures exact integer vs. `±1 px` match rates directly.
4. **Disocclusion behind moving actors:** The 2-pixel strip exposed behind a walking NPC must be marked dirty so underlying static ground polygons redraw into it (`v35` already identifies these small moving-actor boxes).
5. **Synergy with the existing view cache:** On `plat-walk` and `plat-walk-long`, ~75% of frames are already view-cache hits (`0 ms` rasterization). Idea 7b accelerates the remaining **view-cache misses** (heavy scrolling frames in `platinum` and outbound walks).

### 4.4 Zero-Risk Stage-0 Probe for Idea 7b (30-Minute PC Count)

Before writing any production code, instrument consecutive drawn 3D frames `(F_{t-1}, F_t)` on `platinum`, `plat-walk`, and `plat-walk-long`:
- Find dominant integer `(dx, dy)` and median `dz` across material-matched polygons.
- Measure screen-area share in four buckets:
  - **Bucket 1:** Exact `(dx, dy)`, `dz == 0`, identical `w` (`EXP-0107` baseline: `34%` / `53%` / `21%`).
  - **Bucket 2:** Exact `(dx, dy)`, uniform `dz`, identical screen size & `w` (**7b-Exact**).
  - **Bucket 3:** Exact `(dx, dy)` screen box + uniform `dz`, small `Δw`.
  - **Bucket 4:** Near-exact `±1 px` screen shift + uniform `dz` (**7b-NearExact**).
- Compute total **dirty screen area %** (exposed border + dirty polygon boxes + old boxes of disappeared/moved polygons).
- **Gate:**
  - Bucket 2 `>= 70%` and dirty area `< 30%` → **7b-Exact** has a real **2.5–4.0 ms** exact ceiling; worth prototyping.
  - Bucket 2 `< 50%` but Bucket 3/4 `>= 80%` → viable **only as an opt-in non-exact setting**.
  - Dirty area `> 50%` even in Bucket 4 → drop cleanly at Stage 0.

---

## 5. Prioritized Roadmap: What to Do Next (Strict 396 MHz)

```mermaid
flowchart TD
    S0["Track 1: Long Calculator Run (PR #40 Step 6 + PR #41 on CX II)"]
    S0 --> T2A["Track 2A: JIT Dead-Flag Stubs and Fused Loop Check (0.5-1.0 ms all scenes)"]
    S0 --> T2B["Track 2B: Direct SRAM to turn_at / fb565 Emit (0.4-0.7 ms platinum)"]
    S0 --> T2C["Track 2C: Level 3 SRAM 13 Unused Pages for Hot Data (0.8-1.1 ms)"]
    S0 --> T3["Track 3 Stage 0: Idea 7b (dx, dy, dz) Polygon Count (30-min PC probe)"]
    T2A --> D{"Re-measure Total Gap to 15.1 ms on CX II"}
    T2B --> D
    T2C --> D
    T3 --> D
```

### Track 1 — Real Hardware Reality Check (Do First or in Parallel)
- **What:** Run a 3–5 minute continuous play session on a TI-Nspire CX II at 396 MHz with PR #41 ([EXP-0110](experiments/EXP-0110-palette-trans-and-flip-arm.md)), logging steady-state ROM read ms, `turn=1` + LCD present ms, and frame times.
- **Why:** Settles whether [EXP-0099](experiments/EXP-0099-calculator-cpu-gap-first-look.md)'s `1.93 ms/frame` ROM reads disappear after initial loading and establishes the true hardware baseline with `turn=1` + PR #41 combined. Does not block PC/QEMU Stage-0 work in Tracks 2–3.

### Track 2 — Remaining Exact, Bit-Identical 396 MHz Wins

Ranked by **gain × breadth across all scenes**:

#### 2A. JIT Flag-Liveness & Stub Tightening (`Game CPU`: 7.07 ms/frame on *every* scene)
- **Why #1 in code:** Every Platinum scene (`platinum` 7.07 ms, `plat-walk` 7.02 ms, `plat-walk-long` 7.08 ms, `plat-door` 6.14 ms) pays the same Game CPU cost, and NSMB/MKDS/held-out games win too.
- **Targets in [jit_stubs.S](../src/core/jit/jit_stubs.S) & [jit_emit.c](../src/core/jit/jit_emit.c):**
  1. **Intra-block flag-dead stubs:** When a later instruction in the same basic block unconditionally overwrites `NZCV` before any conditional op, call flag-clobbering variants of `WORD9`, `READ9`, `WRITE9`, and `stub_hit` — removing `mrs`/`msr` (5 cycles on every 32-bit load) and `add pc, pc, ...` (2-cycle pipeline flush on every 8/16-bit load/store and block check).
  2. **Fused loop check ([EXP-0073](experiments/EXP-0073-denser-block-format.md) unbuilt piece):** On flag-dead back-edges, emit `subs r12, r12, #n; bpl body` inline instead of `bl stub_hit` + `add pc`.
  3. **Intra-block base-register TLB reuse:** Reuse the `JO_TLB` lookup across consecutive `[sp, #off]` / struct loads/stores off the same base register in a block.
  4. **CP15 c1 A-bit (hardware-only, [DESIGN.md §2.1](DESIGN.md)):** Native ARM926 unaligned `LDR` rotation drops `tst r0, #3` in `WORD9`.
- **Stage 0:** Count dynamic share of `WORD9`/`READ9`/`WRITE9`/`stub_hit` calls with dead guest flags and consecutive same-base accesses on `platinum` and `plat-walk-long`.
- **Bar:** `>= 0.5 ms` on `platinum` and both walks, zero regressions on NSMB/MKDS/held-out. **Upside:** **`0.5–1.0 ms/frame`** everywhere.

#### 2B. Direct SRAM-to-Screen 3D Emit (`r3df_pal_pack_arm` + `g2d_turn8_tokens` / `g2d_f_emit_direct`)
- **Why #2:** On every non-recording heavy 3D frame, 3D renders into SRAM (`zr[0..3]`), packs 96 KB of 16-bit tokens to SDRAM (`r3df_pal_pack_arm`: `0.40 ms` avg / `0.96 ms` heavy), and 2D immediately reads all 96 KB back from SDRAM (`g2d_turn8_tokens`: `0.69 ms` avg on `turn=1`, or `g2d_f_emit_direct` + `g2d_copy_arm`: `1.11 ms` avg on `turn=0`).
- **Targets:**
  1. Convert finalized SRAM rows (`pr[1], zr[0..2]` in [r3df_pal_band.h](../src/video/r3d/r3df_pal_band.h)) straight through a 2 KB RGB565 palette into `out->turn_at` (or `out->fb565`) when 2D is pure-3D and the view cache is not recording — eliminating the 192 KB SDRAM token round-trip.
  2. Quick linear-mode fix: pre-touch `g2d_strip` before `g2d_f_emit_direct` ([g2d_fast.c](../src/video/g2d_fast.c)) to eliminate `g2d_copy_arm`'s `16.79 CPI` cold misses on `turn=0`.
- **Stage 0:** Verify pure-3D + non-recording share on Platinum heavy frames and measure direct-emit ceiling cleanly on `turn=1` (excluding `headless_main.c`'s portrait un-rotate harness tax).
- **Bar:** `>= 0.3 ms` on `platinum`. **Upside:** **`0.4–0.7 ms/frame`** on `platinum` (`0.2–0.4 ms` on walks).

#### 2C. Level 3 On-Chip SRAM (13 Unused Boot-Loader Pages = 52 KB, [EXP-0055](experiments/EXP-0055-sram-not-built-stack-zone-level3.md)) for Hot Data
- **Why #3:** Data stalls cost **`6.3 ms/frame` on `platinum`** (vs. `4.0 ms` code). Adding up to 13 new SRAM pages exclusively for hot data avoids displacing any NSMB/MKDS hot code:
  - 3D `scan_mem` / `jobs[]` ring (`~0.6–0.7 ms` calibrated, from [EXP-0086](experiments/EXP-0086-band-pipe.md))
  - Core stack (`~0.25–0.35 ms` Platinum walks, `-1.7..-2.5 ms` MKDS, from [EXP-0088](experiments/EXP-0088-core-stack-in-sram.md))
  - `g2d` state (`~0.11 ms` from `EXP-0109`)
- **Prerequisite:** CX II hardware safety probe (like [EXP-0056](experiments/EXP-0056-sram-level2-probe-hardware.md)) using a masked check instead of whole-page CRC across file I/O and USB audio.
- **Upside:** **`0.8–1.1 ms/frame`** across Platinum, MKDS, and NSMB.

#### 2D. Minor 3D Inner-Loop Polish (Lower Priority)
- Peel left/right edge checks out of `.Llvl` / `.Lpsp` in [r3df_palette_arm.S](../src/video/r3d/r3df_palette_arm.S), route constant-S `TILE_PAIRS` rows (`r7 == 0`) into `.Luniform`, and investigate `r3df_scan_sides` (`0.70 ms` avg / `1.68 ms` heavy). **Upside:** **`~0.2–0.4 ms/frame`**.

---

### Track 3 — Crossing the Remaining Gap to 60 FPS Outdoors (At 396 MHz)

Combining all Track 2 exact 396 MHz wins (`~1.7–2.8 ms` realistic net gain):

| Scene | Post-PR #41 (`turn=1` est.) | After Track 2 Exact Wins | Whole Frame (+1.63 ms) | Projected FPS | Remaining Gap to 60 |
|---|---:|---:|---:|---:|---:|
| **`platinum`** | ~24.5 ms | **~22.0–22.8 ms** | ~23.6–24.4 ms | **~41–42 fps** | **~7–8 ms** |
| **`plat-walk`** | ~20.2 ms | **~17.8–18.6 ms** | ~19.4–20.2 ms | **~50–52 fps** | **~2.7–3.5 ms** |
| **`plat-walk-long`** | ~18.8 ms | **~16.5–17.3 ms** | ~18.1–18.9 ms | **~53–55 fps** | **~1.4–2.2 ms** |
| **`plat-door`** | ~15.1 ms | **~13.2–14.0 ms** | ~14.8–15.6 ms | **60 fps** | **0 ms** |

*(In continuous play after the ~0.7–0.9 ms JIT warm-up cost fades, `plat-walk-long` reaches **~56–59 fps** and `plat-walk` **~52–55 fps** strictly exact at 396 MHz.)*

To close the remaining **~7–8 ms in Twinleaf Town** at strict **396 MHz**:
1. **Idea 7b Stage-0 Probe (§4.4):** The only algorithmic path with a `3–5+ ms` ceiling (exact if Bucket 2 `>= 70%`, opt-in fast mode if Bucket 3/4 `>= 80%`).
2. **Optional Non-Exact Speed Settings (strict 396 MHz, behind player toggles):**
   - **Half-rate SPU mixing (16.384 kHz):** `~0.45–0.50 ms` across every scene.
   - **Re-measure existing fast switches (`gxfast=1`, `dmanow`, `spuev=16`):** Check savings on today's Platinum build in geometry (`3.48 ms`) and scheduler/DMA (`1.03 ms`).
   - **Adaptive 3D cadence (30 Hz 3D / 60 Hz 2D & input on heavy frames):** Only if relaxing the "every 3D frame drawn" constraint is ever acceptable.

---

## 6. Immediate Next Steps

1. **Run two fast PC/QEMU Stage-0 probes (no calculator needed):**
   - **Probe A (Track 3 — Idea 7b):** 30-minute `(dx, dy, dz)` polygon-reuse & dirty-area count on `platinum`, `plat-walk`, and `plat-walk-long`.
   - **Probe B (Track 2A — JIT Dead-Flag Stubs):** Count dynamic dead-flag share on `WORD9`/`READ9`/`WRITE9`/`stub_hit` + consecutive same-base accesses.
2. **Build the top exact 396 MHz PR:** Implement whichever of **Track 2A (JIT dead-flag stubs)** or **Track 2B (Direct SRAM → `turn_at`/`fb565` emit)** clears its Stage-0 bar cleanly.
3. **Next CX II hardware session (Track 1 + Track 2C):** Run the **long steady-state calculator run** (ROM reads + `turn=1` + PR #41 real ms) and the **Level 3 SRAM 13-page safety probe**.
