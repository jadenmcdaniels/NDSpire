# NDSpire Performance Report

**Date:** December 23, 2026  
**Baseline:** `main` at `68eead6` (PR #41 / [EXP-0110](experiments/EXP-0110-palette-trans-and-flip-arm.md))  
**Configuration:** 396 MHz, `ENGINE=core`, `PGO=1`, `tools/speed/shipped.txt` (`shipped-3`), calibrated CX II timings (`tools/calib/measured_timings.txt`), USB sound on, every frame drawn (`render=1`).  
**Next steps & reopened optimization backlog:** [ROADMAP.md](ROADMAP.md) | **Experiment log:** [INDEX.md](experiments/INDEX.md)

---

## 1. Executive Summary

- **Interiors and menus already run at ~60 fps** at 396 MHz (`plat-bag`: `8.31 ms`, `plat-door`: `15.29 ms` model / `~15.1 ms` on real single-screen `turn=1` hardware).
- **Outdoor walking is 3.4–4.4 ms away from 60 fps** in steady play (`plat-walk-long`: `19.19 ms` model → `~18.5 ms` steady-state on `turn=1`; `plat-walk`: `~20.6 ms` → `~19.5 ms` steady-state). Stacked exact `0.4–1.5 ms` wins can close that gap at strict 396 MHz without frameskip.
- **Worst-case uncached Twinleaf Town (`platinum`) is ~8.4 ms away in steady play** (`24.90 ms` model → `~24.48 ms` on `turn=1` → `~23.5 ms` steady-state once the `0.95 ms` one-time JIT compile warm-up finishes).
- **Both execution work and cache stalls matter equally:** on `platinum`, `~14.8 ms` is pipeline/execution work and `~10.1 ms` is memory/cache wait (`~4.0 ms` I-cache + `~6.3 ms` D-cache, with small overlap). Memory placement alone cannot close an `8.4 ms` gap, and instruction-only cuts hit diminishing returns against 8+ CPI D-cache misses—so closing the gap requires combining **work reduction** (JIT stubs, DMA display-list caching, view-cache matching, shifted-frame 3D, SDK routines) with **data-stall reduction** (Level-3 SRAM for hot data, direct SRAM→screen emit).
- **At 432 MHz** (already selectable in NDSpire's CPU speed menu, `+9.1%` clock), every scene immediately gains `~1.4–2.1 ms` of headroom (`plat-walk-long` moves to `~54 fps` steady-state before any new optimizations).

---

## 2. Current Speed Scoreboard (`main` `68eead6`, `render=1`, USB Sound On)

60 fps = `16.67 ms` total frame time. Leaving `1.63 ms` for the OS and LCD screen leaves **`15.04 ms` (`~15.1 ms`)** for emulation.

### Primary & Platinum Scenes (396 MHz)

| Scene | Model `turn=0` (ms) | Est. `turn=1` calc* (ms) | Steady-state est.† (ms) | Whole frame (+1.63 ms) | FPS @ 396 MHz | Est. FPS @ 432 MHz‡ | Steady gap to 15.1 ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| **`plat-bag`** (2D menu) | 8.31 | ~8.31 | ~8.3 | ~9.9 ms | **60** | **60** | **0.0 ms** |
| **`plat-door`** (house entry/exit) | 15.29 | ~15.1 | ~14.8 | ~16.4–16.7 ms | **~60** | **60** | **0.0 ms** |
| **`plat-walk-long`** (1,184-frame walk) | 19.19 | ~18.8 | ~18.5 | ~20.1–20.4 ms | **49–50** | **~54** | **3.4 ms** |
| **`plat-walk`** (short walk) | ~20.6 | ~20.2 | ~19.5 | ~21.1–21.8 ms | **46–47** | **~51** | **4.4 ms** |
| **`platinum`** (Twinleaf, worst-case) | 24.90 | ~24.48 | ~23.5 | ~25.1–26.1 ms | **38–40** | **~43** | **8.4 ms** |
| **`nsmb`** (World 1-1) | 25.64 | — | — | 27.3 ms | **37** | **~40** | 10.5 ms |
| **`mkds`** (Figure-8 race) | 100.49 | — | — | 102.1 ms | **10** | **~11** | 85.4 ms |

*\*`turn=1` note: Real single-screen calculator play ([app.c](../src/app/app.c)) bypasses `g2d_f_emit_direct` + `g2d_copy_arm` via `g2d_turn8_tokens`, saving **`-0.42 ms/frame` avg (`-0.99 ms` heavy)** vs. headless `shipped.txt` (`turn=0`).*  
*†Steady-state removes one-time JIT compilation in short benchmark windows (`0.95 ms` on `platinum`, `0.74 ms` on `plat-walk`, `0.27 ms` on `plat-walk-long`, `0.28 ms` on `plat-door`; `~300 ms` fixed cost per run regardless of run length).*  
*‡432 MHz scaling is approximate (`× 396/432` on emulation; SDRAM latency scales slightly less than CPU clock).*

### Secondary & Held-Out Scenes (`68eead6`, `turn=0` Model, 396 MHz)

Held-out games are never used for tuning; they guard against overfitting to Platinum, NSMB, and MKDS.

| Scene | Type | Model (ms) | Whole frame (+1.63 ms) | FPS @ 396 MHz |
|---|---|---:|---:|---:|
| `mkds-menu-L3` | Secondary | 11.39 | 13.0 ms | 60 |
| `platinum-boot` | From boot | 13.10 | 14.7 ms | 60 |
| `mkds-boot` | From boot | 16.91 | 18.5 ms | 54 |
| `nsmb-boot` | From boot | 33.28 | 34.9 ms | 29 |
| `nsmb-intro2` | Secondary | 54.95 | 56.6 ms | 18 |
| `nsmb-map` | Secondary | 94.97 | 96.6 ms | 10 |
| `nsmb-intro` | Secondary | 105.94 | 107.6 ms | 9 |
| `cvdos` | Held-out | 38.57 | 40.2 ms | 25 |
| `mph` | Held-out | 48.14 | 49.8 ms | 20 |
| `acww` | Held-out | 67.30 | 68.9 ms | 15 |
| `sm64ds` | Held-out | 90.15 | 91.8 ms | 11 |
| `zeldaph` | Held-out | 141.35 | 143.0 ms | 7 |

---

## 3. Where `platinum`'s 24.90 ms Goes (Post-PR #41 Exact Breakdown)

On `platinum` (299 frames: **125 heavy 3D drawing frames at `45.95 ms`**, **174 light frames at `9.77 ms`**; p95 `51.90 ms`):

```mermaid
flowchart LR
    T["platinum: 24.90 ms avg (Heavy: 45.95 ms | Light: 9.77 ms)"]
    T --> R3D["3D Drawing: 7.62 ms (30.6%)"]
    T --> CPU["Game CPU: 7.07 ms (28.4%)"]
    T --> GEO["3D Geometry: 3.48 ms (14.0%)"]
    T --> VC["View Cache: 1.44 ms (5.8%)"]
    T --> G2D["2D Output: 1.23 ms (4.9%; 0.83 ms turn=1)"]
    T --> SYS["Sched/DMA/IO 1.03 + SPU 0.87 + libc/misc 1.21 = 3.11 ms (12.5%)"]
    T --> JIT["JIT Compile (load-only): 0.95 ms (3.8%)"]
```

| Subsystem | `platinum` avg (ms) | Share | Primary Hot Spots & Notes |
|---|---:|---:|---|
| **3D Drawing** | **7.62** | 30.6% | Down `-0.41 ms` in PR #41 (`18.21 ms` per heavy frame; breakdown below) |
| **Game CPU** | **7.07** | 28.4% | Translated code `2.2`, memory stubs `1.6`, IRQ/halts `1.4`, branches `0.9`, run loop `0.6`, I/O `0.4` |
| **3D Geometry** | **3.48** | 14.0% | **Heavier on light frames (`4.34 ms`) than heavy frames (`2.60 ms`)** — 44% of every light frame |
| **View Cache** | **1.44** | 5.8% | `3.02 ms` per heavy frame (`encode_span` `1.8–2.5 ms`) on a scene that only gets 3 hits |
| **2D Output** | **1.23** | 4.9% | `turn=0` headless; real single-screen `turn=1` drops this to `~0.83 ms` (`-0.42 ms` net) |
| **Memory copies + misc** | **1.21** | 4.9% | `libc` `memcpy`/`memset`, frontend/harness overhead, rest |
| **Scheduler, DMA, I/O** | **1.03** | 4.1% | Event queue, DMA, non-thunked I/O |
| **JIT Compile (load-only)** | **0.95** | 3.8% | One-time `~300 ms` per run; fades toward `0 ms` in continuous play |
| **Sound (SPU + HLE)** | **0.87** | 3.5% | Full-rate 32.768 kHz mixing to USB audio |
| **Total (`turn=0`)** | **24.90** | **100.0%** | **`~24.48 ms` on `turn=1` (`~23.5 ms` steady-state)** |

### 3.1 Heavy-Frame 3D Sub-Breakdown (`7.62 ms` avg / `18.21 ms` heavy)

| 3D Component | Avg (ms) | Heavy Frame (ms) | Notes |
|---|---:|---:|---|
| `r3df_palette_band_arm` (opaque tiles & general spans) | 3.26 | ~7.8 | Largest single function in the emulator (~2.4 ms heavy is data stalls) |
| `r3df_scan_sides` + `scan_frame` + `shapes` + `profile` | 1.66 | ~4.0 | Polygon edge/side setup; `r3df_scan_sides` alone is `0.70 ms` avg / `1.68 ms` heavy |
| `.palext` ARM kernels (`tquad`, `tgen`, `flip`, `uniform`) | 0.81 | ~1.94 | Added in PR #41; passing pixels run ~8+ CPI on texture/LUT D-cache misses |
| `r3df_pal_pack_arm` + `r3df_pal_edge_arm` | 0.74 | ~1.77 | Packs 96 KB tokens to SDRAM (immediately re-read by 2D!) + edge marking |
| Remaining C fallbacks (`r3df_pal_general`, `r3df_pal_quad`) | 0.19 | ~0.46 | Down 83–90% from `1.14 ms` avg before PR #41 (`r3df_udiv` now `0`) |
| Other 3D (`tex_get`, `source_hash`, `walk_line`, `pal_*`, `fill_words`) | 0.96 | ~2.3 | Texture cache lookup/validation, palette interning, clears |

### 3.2 Heavy vs. Light Frames & Multi-Scene Comparison

Measured with `tools/speed/where.py` (`fsplit=4750000`) at `79ac5e1` (before PR #41 cut 3D drawing by `-0.41 ms` on `platinum`, `-0.19 ms` on `plat-walk-long`, and `-0.14 ms` on `plat-door`):

| Work (ms/frame) | `platinum` heavy (125 f) | `platinum` light (174 f) | `plat-walk` heavy (96 f) | `plat-walk` light (303 f) | `plat-walk-long` avg | `plat-door` avg |
|---|---:|---:|---:|---:|---:|---:|
| 3D drawing | 19.18 *(18.21 post-#41)* | 0.02 | 19.60 | 0.12 | 3.60 *(~3.41 post-#41)* | 3.38 *(~3.24 post-#41)* |
| Game CPU | 13.21 | 2.67 | 13.70 | 4.90 | 7.08 | 6.14 |
| Translating code | 1.92 | 0.24 | 2.32 | 0.23 | 0.27 | 0.28 |
| 3D geometry | 2.60 | **4.34** | 3.02 | 2.74 | 2.53 | 2.54 |
| View cache | 3.02 | 0.31 | 3.62 | 0.80 | 1.68 | 0.09 |
| 2D (`turn=0`) | 2.94 | 0.04 | 2.94 | 0.68 | 1.38 | 0.53 |
| Sound + Sched/DMA/IO + misc | 4.05 | 2.15 | 4.17 | 2.52 | 2.84 | 2.47 |
| **Total (`79ac5e1`)** | **46.92** *(45.95 post-#41)* | **9.78** *(9.77)* | **49.37** | **11.99** | **19.38** *(19.19 post-#41)* | **15.43** *(15.29 post-#41)* |

**Key structural takeaways:**
1. **Game CPU (`~7.07 ms`) is flat across every outdoor Platinum scene**—every JIT/stub/SRAM improvement pays off across all scenes and all games.
2. **3D geometry dominates light frames (`4.34 ms` of `9.78 ms` on `platinum`)** because Platinum submits 3D command lists on frame `N` (light) and rasterizes on frame `N+1` (heavy). Cutting geometry speeds up light frames and narrows heavy/light pacing variance too.
3. **Heavy frames are ~4.7× slower than light frames** (`45.95 ms` vs. `9.77 ms`). Shrinking heavy-frame 3D (`18.21 ms`), heavy-frame CPU (`13.21 ms`), view-cache encode (`3.02 ms`), and 2D emit (`2.94 ms` `turn=0` / `~1.95 ms` `turn=1`) directly improves frame pacing as well as average FPS.

---

## 4. Execution Floor vs. Memory Stalls

Running `platinum` under zero-latency memory what-ifs (`ROADMAP.md` baseline at `25.31 ms`, adjusted `-0.41 ms` for PR #41):

| Hypothetical Memory | `platinum` (ms/frame) | Implied Stall Cost |
|---|---:|---:|
| Current (`68eead6`, real calibrated timings) | **24.9** | — |
| Zero I-cache / code wait | **~20.9** | `~4.0 ms` code stalls |
| Zero D-cache / data wait | **~18.6** | `~6.3 ms` data stalls |
| Zero code & data wait (pure execution/pipeline) | **~14.8** | `~10.1 ms` combined stalls |

**What this actually means (without defeatism):**
- Pure memory/cache tuning alone can get **`plat-walk-long` and `plat-walk` very close to 60 fps**, but cannot push `platinum` below `~14.8 ms`.
- That `~14.8 ms` is **not** a hardware floor for Pokémon Platinum—it is the instruction/pipeline cost of *current code doing current redundant work* (`0.95 ms` load-time JIT compile, `1.44 ms` view-cache encoding on uncached panning, `3.48 ms` re-processing 99%-identical DMA display lists, `7.62 ms` redrawing frames where 90% of pixels only shifted, flag-preserving JIT stubs, and full-rate SPU).
- Cutting redundant work drops the `14.8 ms` execution floor directly, while **Level-3 SRAM (52 KB of unused pages for hot data)** and **direct SRAM→screen emit** attack the `6.3 ms` data-stall pile at the same time.

---

## 5. Model Accuracy & Hardware Verification Status

- **Model vs. CX II calibration ([EXP-0100](experiments/EXP-0100-speed-model-against-the-calculator.md), [EXP-0101](experiments/EXP-0101-tlb-eight-entries.md)):** After measuring real SDRAM fill latencies (104–121 cycles), critical-word-first restart (90 cycles), random replacement, and the CX II's 8-entry I/D micro-TLBs on hardware, the speed model matches a real CX II at 396 MHz within **`-1.1%` mean error (`2.0%` mean absolute error)** across 13 scenes of 8 games (file reads excluded; e.g., `platinum` `25.9 ms` on CX II vs. `25.7 ms` in the model pre-PR-#37).
- **Layout stability:** Checking a second link/memory layout (`LAYOUT_SEED=1`) moves the Platinum scenes by `<= 0.03 ms`, and PR #41's `.palext` placement verified `-0.411 ms` (`s0`) vs. `-0.410 ms` (`s1`).
- **Confirmed hardware speedup ([EXP-0102](experiments/EXP-0102-sdk-routines-first-count.md)):** `MIi_CpuSend32` native run measured **`-0.50 ms/frame`** on a real CX II (`27.88 → 27.37 ms`, including initial ROM reads, no LCD present).
- **Two remaining hardware gaps to close (Wave 0 of [ROADMAP.md](ROADMAP.md)):**
  1. **Steady-state ROM reads:** [EXP-0099](experiments/EXP-0099-calculator-cpu-gap-first-look.md) saw `1.93 ms/frame` of ROM reads in the short 299-frame `platinum` window. Each short scene touches only `0.5–1.5 MB`, so most of that is likely initial page-cache warm-up—a 3–5 minute continuous CX II session is needed to confirm steady-state read overhead.
  2. **Post-PR #41 hardware run:** PR #41 (`EXP-0110`) + real `turn=1` LCD present have not yet been timed together on the CX II.

---

## 6. Experiment Audit: Real Dead Ends vs. Arbitrarily Dismissed Ideas

Before proposing work, distinguish **genuinely slower / disproven** changes from **valid wins stopped early by retired 0.5–3.0 ms silver-bullet bars or fixable prototype bottlenecks** (full index in [docs/experiments/INDEX.md](experiments/INDEX.md)):

- **Genuinely slower or dead as designed** *(do not repeat without a fundamentally different mechanism)*:
  - **3D:** line-by-line span store (`EXP-0061`), resolving/sorting hidden pixels per band (`EXP-0064`, `EXP-0108`), 8-line packed bands (`EXP-0083`), paired ARM edge walk (`EXP-0091`), 8-row history / ARM LTO (`EXP-0096`).
  - **Geometry:** uncached delivery-time run boxes (`EXP-0071`), whole-swap geometry reuse (`EXP-0078`).
  - **CPU / SPU / SRAM:** indirect branch front cache (`EXP-0069`), plain-page ADPCM runs (`EXP-0093`), zero-exit chained IRQ return + 2D turn8 strip pair (`EXP-0097`), reshuffling only the existing 35 SRAM code pages for Platinum (`EXP-0109`).
- **Dismissed or stopped early due to retired single-shot bars or unfixed prototype costs** *(explicitly reopened in [ROADMAP.md](ROADMAP.md))*:
  - `EXP-0013` (OAM family thunk; shipped since NDSpire 1.0, see `EXP-0117`), `EXP-0055` (Level-3 SRAM 13 unused pages), `EXP-0062` (per-block software memory guards), `EXP-0067` (cached DMA display-list runs + cached boxes), `EXP-0070` (ARM geometry replay), `EXP-0073` (denser JIT blocks / fused dead-flag checks), `EXP-0074` (lazy lighting), `EXP-0086` reframed (direct SRAM→screen emit), `EXP-0088` (core stack in SRAM), `EXP-0094`/`0095` (small 3D palette gains), `EXP-0102` (remaining SDK routines), `EXP-0103` (Guest MMU fastmem), `EXP-0105`/`0106` (cheaper view store + fast projected-polygon matching), and `EXP-0107` (shifted-frame 3D without the broken `dz == 0` filter).

---

## 7. Reproducibility

```sh
# Full calibrated benchmark on current main (ENGINE=core, PGO=1, shipped-3, measured_timings.txt)
ENGINE=core JOBS=3 tools/speed/bench.sh main-check

# Heavy/light subsystem breakdown (fsplit=4750000 splits heavy drawing frames from light frames)
TIMINGS="$(cat tools/calib/measured_timings.txt),fsplit=4750000" \
  ENGINE=core tools/speed/bench.sh main-split platinum plat-walk-long plat-door
python3 tools/speed/where.py build/arm-pgo/obj-block build/speed-arm/runs/main-split/{platinum,plat-walk-long,plat-door}
```

Short-walk scene line:
```
plat-walk games/platinum.nds 19460 19060 args=tools/speed/games/plat-walk.keys state=19049
```
