---
id: EXP-0026
title: geom2 - geometry that is never shown is not built; command path and matrix products
status: partial
area: geom
date: 2026-11-29
branch: m6/geom2
bar: exact (no observable difference); cut the geometry of NSMB's opening cutscene (6.44M instructions / 63 model ms a frame)
result: intro whole frame 228.4 -> 194.4 ms at 1 in 3 drawn (-14.9%), 188.4 -> 139.8 with none (-25.8%); geometry -33% / -49%; exact
source: FINDINGS Part 29; DEVNOTES "3D geometry, second pass"
---

## What was asked

The scene that mattered was NSMB's opening cutscene (nsmb-intro: about 4% speed on the calculator, model 3.9%),
where geometry alone was 6.44M instructions / 63 model ms a DS frame, drawn or not.

## How it was measured

- Reference configurations: `r3d=fast shown=top render=3 slices=1 jit=1` (1 frame in 3 drawn) and `render=100000`
  (nothing drawn) on nsmb-intro, mkds, nsmb, platinum (tools/geom/geom2-ref.txt: intro-3 / intro-n, mkds-3 /
  mkds-n, ...; `s` suffix = with geomskip).
- `FUNCS=60 SCENES=tools/geom/geom2-ref.txt ENGINE=core JOBS=3 tools/speed/bench.sh LABEL` from a copy of the tree;
  tools/geom/gsum.py for model ms, I/D misses, geom bucket + Matrix::operator*. qemu-arm -cpu arm926 + the ARM926
  plugin, fill=118, write=6, word=6, writeback=60.
- An instrumented PC build (per-swap stderr line, not kept) from boot through the bench windows; headless `geom`
  counters (noods_geom_stats); replay bench on dumps of 24 swaps per scene.

## What the games do (measurement)

- Swap periods: nsmb-intro 1,464 of 1,469 gaps 1 frame; MKDS 1,224 of 1,233; NSMB 3,443 of 3,455; Platinum 3,940 of
  3,951 gaps **2 frames** (30 Hz 3D).
- **RAM_COUNT reads: 0** in all four runs. Display captures: intro 1 frame, MKDS 122 (menus), NSMB 1, Platinum 0.
- Commands / FIFO entries a frame, mean (max): intro 12.8K / 17.7K (27.8K / 38.7K at boot), MKDS 13.3K / 15.9K, NSMB
  13.6K / 18.6K, Platinum 4.4K / 5.7K per swap. Intro's timed window: 26,971 commands a frame.
- **Picture-only share** (replay, instructions / model ms per swap; full -> all skipped -> 1 in 3 built): intro
  7.68M / 42.3 -> 4.87M / 24.8 (-37% / -41%) -> 5.81M / 30.7; MKDS 3.88M / 21.6 -> 2.42M / 11.6 -> 2.91M / 15.0;
  Platinum 4.40M / 23.3 -> 2.81M / 13.5; NSMB 0.83M / 4.7 -> 0.51M / 2.8. On the emulator: intro 7.14M -> 4.36M with
  nothing drawn (2.78M, 39%, picture-only), 5.29M at 1 in 3.

## Step 1: skip unshown geometry (kept; exact)

- What the game submits in frame N is drawn from line 215 of N and shown from N+1 until the next swap. A list is
  needed only if a frame showing it is drawn with the 3D screen shown, or the game captures the display.
- **Skip mode** (Gpu3D::runCommandsSkip): same FIFO, pipe, cycle charge and batch end; every command recorded (a
  byte + parameter words, read back from a local array). Left out: vertex transform, culling, clipping, lists,
  viewport, W shifts, the clip matrix (computed when read), lighting (lazy).
- **Replay** from a 5 KB snapshot when lists are needed after all: the rasteriser reads them, a state is saved,
  RAM_COUNT is read, the plan changes, the recording would overflow (40,960 commands / 49,152 words; max seen 38,671
  words, 0 overflows), or a strip parity is unsure. A wrong plan costs time, never a pixel.
- **Lazy lighting**; strip parity across a skipped swap settled by replay (never seen in a game; suite builds it).
- **The plan** (Gpu::planGeometry / Gpu3D::geomPlan) from the frontend's render-ahead mask (FE_API 6:
  `nds_core_set_render_ahead(mask)`, bit k = frame N+2+k drawn; NDS_RENDER_AHEAD_OFF default). Headless `geomskip=1`
  / `geomskip=2` (random plan, for tests). Memory 464 KB at first skip.
- State files saved after skipped frames may differ in dead values only; a loaded state continues identically.

Measured (BENCH "geom2", whole frame / geom bucket model ms, off -> on):

| scene | 1 in 3 drawn | nothing drawn |
|---|---|---|
| intro | 228.4 / 66.5 -> 200.4 / 48.0 | 188.5 / 66.1 -> 146.1 / 38.2 |
| MKDS | 147.5 / 35.1 -> 135.1 / 25.0 | 115.2 / 34.9 -> 96.7 / 19.8 |
| NSMB | 61.8 / 7.2 -> 58.9 / 5.3 | 48.7 / 7.2 -> 44.3 / 4.3 |
| Platinum | 138.6 / 18.4 -> 134.6 / 15.9 | 107.5 / 18.3 -> 95.2 / 10.7 |

Switch off costs +0.2% / +0.6% / +0.1% / +0.5% instructions.

Costs found on the way (replaced): the first recording (a call per command, arrays at a 446 KB offset) took 45
instructions a command, 1.23M a frame on the intro, plus 0.5M for a skip branch in runCommands' loop -> a separate
skip loop at ~4 instructions a command. Reading VTX_16 parameters back from the recording: a line fill each (54
cycles a vertex, 1.5 ms a swap) -> local array. Settling lazy lighting at every direction-matrix change: 0.26M a
frame on the intro -> only the normal transformed there (56K).

Tests: geom suite with 4 planted mutations each failing; 64 geomskip_cmp comparisons identical; dual run with a random
plan on 13 scenes 0 differences; make test 48 suites 1,966,777 checks; JIT lockstep 254,330,480 comparisons, 0
diverged.

## Step 2: the command path (kept; exact)

Before: writeGxFifoRun 15 instructions a parameter word + 14 a command; 5,627 writeGxFifoSlow calls a frame (89 each);
batch loop ~25 a command before the handler; ring reads a line fill every ~4 entries (29 cycles a command fetch, 17 a
parameter). Now: the run loop takes every word in registers (writeGxFifoOne for edge cases), a 256-entry runTab for
counts and queue bits, counted batch loops fetching the next command once.

Geom bucket instructions / model ms: intro-3s 4,853,879 / 48.0 -> 4,249,748 / 46.9; intro-ns 4,042,457 / 38.2 ->
3,430,283 / 37.2; mkds-3s 3,237,644 / 25.0 -> 2,858,741 / 23.8; mkds-ns 2,632,556 / 19.8 -> 2,244,731 / 17.8;
nsmb-ns 431,778 / 4.3 -> 366,703 / 4.0; plat-3s 1,798,478 / 15.9 -> 1,670,689 / 16.4; plat-ns 1,279,348 / 10.7 ->
1,141,113 / 10.3 (-12% to -15% instructions; model ms less: now memory-bound). Intermediate without runTab (g2-s2a):
intro-ns 3,578,155 / 37.9. After step 2 on intro-ns: runCommandsSkip 1.80M at CPI 3.30, writeGxFifoRun 0.91M at CPI
3.26; top misses the batch's command fetch (24,295 a frame, 29 cycles), parameters (17,683, 17 cycles), DMA source
(16 cycles a word).

**gxfast=1 on top** (not kept, left off): intro-3s 199.8 -> 201.2, intro-ns 147.6 -> 150.7, mkds-3s 133.9 -> 130.8,
nsmb-3s 58.9 -> 59.6, nsmb-ns 44.6 -> 45.4, plat-3s 135.7 -> 135.5, plat-ns 95.1 -> 96.1 whole-frame ms; whole frame
intro +0.7% / +2.1%, MKDS -2.3% / -1.2%, NSMB +1.2% / +1.8%, Platinum -0.1% / +1.1%. It keeps gx1's run loop and a
batch end per command.

## Step 3: matrix products (kept; exact)

MTX_SCALE / MTX_TRANS as their 12 nonzero products; the general product in ARM asm (192 instructions, no stack; gcc
was ~370). The intro issues 868 MTX_SCALE a swap and 1,364 clip-matrix recomputations: Matrix::operator* was 0.67M /
CPI 4.66 a frame -> geomMatMul 0.32M (drawn) / 0.06M (skipped).

Geometry model ms; whole frame: intro-3 73.8 -> 69.5, 224.9 -> 221.9; intro-3s 53.0 -> 47.5, 199.8 -> 194.4; intro-ns
42.2 -> 36.0, 147.6 -> 139.8; mkds-3 36.4 -> 34.9, 148.1 -> 145.6; mkds-ns 18.3 -> 17.8, 93.9 -> 93.2; nsmb-3s 5.5 ->
5.0; nsmb-ns 4.4 -> 3.9; plat-3s 16.4 -> 16.0; plat-ns 10.8 -> 10.2.

## Tried and not kept

- **FIFO ring as two arrays** (GxRingS: command bytes + parameter words; built, exact; g2-s3 vs g2-s3m): +2% to +3%
  geometry instructions, D-cache read misses up (intro-ns 91.5K -> 98.4K a frame), whole frame +1.6% intro-3s, +3.0%
  intro-ns, +0.9% mkds-ns, +3.5% plat-ns. Reverted.
- **Vertex lines preloaded in addVertex**: the fill moved from addPolygon to addVertex, -0.4% replay cycles. Not kept.
- **Lighting loop over enabled-light bits only**: -7K of 1.04M instructions. Not kept.
- **GeomDiv32::div forced inline**: -0.5% instructions, +0.3 to +1.3 ms on the replay bench. Not kept.
- **gxfast=1** (above): left off.
- Ring lines allocated before the DMA writes them: only moves the fills unless the batch reads them while cached.

## Where it stands (bench g2-s3m)

Lists shown (built in full): intro 6.21M / 69.5 ms (master 7.11M / 71.1), MKDS 4.10M / 34.9 (4.56M / 39.1). Never
shown: intro 3.51M / 36.0, MKDS 2.26M / 17.8, NSMB 0.37M / 3.9, Platinum 1.15M / 10.2.

Whole frame master -> final: intro 228.4 -> 194.4 (1 in 3, -14.9%), 188.4 -> 139.8 (none, -25.8%); MKDS 152.9 ->
132.2 (-13.5%), 120.2 -> 93.2 (-22.5%); NSMB 62.2 -> 58.3, 49.3 -> 43.4; Platinum 147.5 -> 133.8 (-9.3%), 116.4 ->
93.1 (-20.0%). Against master cd9a998 after merging the logger: whole frame -6.2% (nsmb-3) to -25.3% (intro-n),
geometry -25.6% (plat-3) to -51.3% (plat-n); the logger's GXFIFO hooks cost +0.4% to +0.8% instructions.

Left: MTX_RESTORE at CPI 14-20 (four line fills a restore); normalCmd 148 a lit normal, addPolygon 110, addVertex 95,
processVertices 70 (64-bit arithmetic: next an asm rewrite, ~3M instructions in a drawn intro frame).

## Frontend (FE_API 6)

app.c sets the render-ahead mask after every nds_core_set_render; always on, no setting (off changes no picture). The
pacer's 8-frame lookahead (pacer_draw_ahead) is checked over 2,000 frames in 8 pacer modes: every wrong bit has a
forced draw or an n change before it. NSMB with the FAST CPU to frame 1,500: 884 of 1,335 3D frames left unbuilt, 5
replays (169 commands), 1,504 frames identical to --no-geomskip; jamclown 317 of 483. The open needs 464 KB more (NSMB
19,922 KB vs 19,458); without room the skip turns off rather than costing the open.

Pitfall: fe_usb greps the memory line for "usb drive N;", so new fields go after a ';'.
