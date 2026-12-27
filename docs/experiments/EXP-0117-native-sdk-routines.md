---
id: EXP-0117
title: "NitroSDK routines run whole: interrupts, DMA set-up, OAM copies and the GXFIFO sends"
status: kept
area: jit
date: 2026-12-26
branch: sdk-w22
bar: "past the scene's noise band at two layouts, no scene slower past its band, pictures, sound and save states exact"
predicted: "0.4 to 0.8 ms a frame on Platinum (ROADMAP W2.2)"
result: "layouts 0 / 1: platinum -0.61 / -0.58 ms (turn=1 -0.61 / -0.58), plat-walk-long -0.63 / -0.60 (turn=1 -0.63 / -0.60), plat-door -0.56 / -0.56, plat-bag -0.13 / -0.12, mkds -1.34 / -1.39, nsmb -0.17 / -0.18, nsmb-intro -1.07 / -1.08, nsmb-intro2 -0.33 / -0.33, nsmb-boot -0.15 / -0.13; 13 of 28 scenes faster past their band at both layouts, none slower past its band; pictures, sound and save states exact. OAM thunk already shipped; GeBufferOP and the other layouts of the handler and the DMA set-up built and dropped"
---

Roadmap step W2.2: the SDK routines that [EXP-0102](EXP-0102-sdk-routines-first-count.md) had counted and not built, and the
16-bit OAM store thunk of [EXP-0013](EXP-0013-io-row-divsqrt.md). The thunk was shipped already. The routines are worth what
the roadmap said, but only together: none of them alone gives more than 0.15 ms on Platinum.

## Results

Model ms a frame, shipped settings, `PGO=1`, `main` at `aa54757`, `LAYOUT_SEED` 0 / 1. Bold: past the scene's band
(`tools/speed/noise.txt`). `-t1` is the scene with `turn=1`.

| Scene | main | new | layout 0 | layout 1 | band |
|---|---:|---:|---:|---:|---:|
| mkds | 94.757 / 95.080 | 93.415 / 93.687 | **-1.342** | **-1.393** | 0.363 |
| nsmb | 24.759 / 24.830 | 24.586 / 24.655 | **-0.173** | **-0.175** | 0.156 |
| platinum | 23.405 / 23.374 | 22.792 / 22.795 | **-0.613** | **-0.579** | 0.086 |
| plat-walk-long | 17.383 / 17.382 | 16.756 / 16.778 | **-0.627** | **-0.604** | 0.077 |
| nsmb-map | 92.574 / 92.588 | 92.266 / 92.301 | **-0.308** | -0.287 | 0.301 |
| mkds-menu-L3 | 11.395 / 11.411 | 11.341 / 11.360 | **-0.054** | **-0.051** | 0.050 |
| plat-bag | 8.201 / 8.185 | 8.071 / 8.064 | **-0.130** | **-0.121** | 0.030 |
| plat-door | 14.574 / 14.592 | 14.011 / 14.035 | **-0.563** | **-0.557** | 0.074 |
| nsmb-intro | 98.091 / 98.076 | 97.024 / 96.994 | **-1.067** | **-1.082** | 0.512 |
| nsmb-intro2 | 50.602 / 50.755 | 50.273 / 50.430 | **-0.329** | **-0.325** | 0.190 |
| mkds-boot | 16.840 / 16.820 | 16.652 / 16.723 | -0.188 | -0.097 | 0.309 |
| nsmb-boot | 31.416 / 31.483 | 31.262 / 31.351 | **-0.154** | **-0.132** | 0.079 |
| platinum-boot | 13.045 / 13.122 | 12.909 / 13.030 | -0.136 | -0.092 | 0.428 |
| rockwrestler | 127.284 / 124.575 | 127.010 / 123.970 | -0.274 | -0.605 | 15.180 |
| jamclown | 107.412 / 106.567 | 107.398 / 106.560 | -0.014 | -0.007 | 0.431 |
| delve | 88.905 / 89.004 | 88.799 / 88.868 | -0.106 | -0.136 | 0.367 |
| spirits_ds | 12.064 / 12.054 | 12.053 / 12.046 | -0.011 | -0.008 | 0.050 |
| speedtrap | 36.173 / 35.976 | 36.170 / 35.993 | -0.003 | +0.017 | 0.325 |
| nmap | 16.550 / 16.497 | 16.543 / 16.441 | -0.007 | -0.056 | 0.602 |
| minecraftds | 35.929 / 35.743 | 36.029 / 35.829 | +0.100 | +0.086 | 0.109 |
| traffic_escape | 14.490 / 14.505 | 14.446 / 14.459 | -0.044 | -0.046 | 0.053 |
| cvdos | 37.483 / 37.665 | 37.375 / 37.390 | -0.108 | **-0.275** | 0.209 |
| zeldaph | 136.041 / 136.622 | 135.779 / 136.382 | -0.262 | -0.240 | 0.742 |
| mph | 47.886 / 48.226 | 47.799 / 48.098 | -0.087 | -0.128 | 0.272 |
| sm64ds | 89.286 / 92.222 | 89.210 / 92.198 | -0.076 | -0.024 | 2.943 |
| acww | 67.536 / 67.511 | 66.700 / 66.736 | **-0.836** | **-0.775** | 0.359 |
| platinum-t1 | 24.820 / 24.789 | 24.207 / 24.210 | **-0.613** | **-0.579** | 0.086 |
| plat-walk-long-t1 | 18.873 / 18.871 | 18.248 / 18.269 | **-0.625** | **-0.602** | 0.077 |

13 of the 28 scenes are faster past their band at both layouts, and every scene of a commercial game is faster at both. None is slower past its band.
The most any scene lost is 0.10 ms (`minecraftds`, band 0.109; see below).

### What each routine gives

One binary, layout 0, each bit of `sdkleaf=` switched off in turn: ms with it less ms without it. `-` = the game's build of the
library has another form of it, or none, and the bit does nothing there.

| Bit | platinum | plat-walk-long | plat-door | nsmb | mkds |
|---|---:|---:|---:|---:|---:|
| 8 `JSDK_CPSR` | -0.08 | -0.10 | -0.14 | -0.07 | -0.27 |
| 16 `JSDK_DMA` | -0.07 | -0.08 | -0.11 | - | - |
| 32 `JSDK_COPY` | -0.14 | -0.15 | -0.14 | - | - |
| 64 `JSDK_IRQFN` | -0.05 | -0.06 | -0.07 | - | - |
| 128 `JSDK_GXSEND` | - | - | - | -0.13 | -0.76 |
| 256 `JSDK_IRQH` | -0.10 | -0.12 | -0.12 | - | - |
| all of them | -0.49 | -0.53 | -0.47 | -0.12 | -1.03 |

The parts do not add up to the whole: they share the I-cache. The rest of the difference to `main` is the routines of bit 1, templates
as well now, and addresses (an argument more on the command line moves the heap: up to 0.05 ms).

## Stage 0: what the routines cost

Guest-context profiles (`tools/cpu/cpu_ctx_run.sh`), `PGO=1`, `tools/calib/measured_timings.txt`, ms a frame on the CPU's side.
The first two rows are at `133f737`. The others were counted with those two already built.

| Target | platinum | nsmb | mkds | Built |
|---|---:|---:|---:|---|
| D: `OS_DisableInterrupts` + `OS_RestoreInterrupts` | 0.294 | 0.133 | 0.594 | yes |
| calls of the two | 346 | 121 | 365 | |
| The interrupt handler and its return | 0.223 | not singled out | 0.245 | Platinum's layout |
| `MIi_CpuCopy16` to OAM (245 calls) | 0.214 | - | - | yes |
| B: GX command DMA (100 calls), `MI_DmaSetParams` in it | 0.161 | - | - | the DMA set-up |
| B: `OS_SetIrqFunction` + `OS_GetIrqFunction` | 0.131 | - | - | yes |
| E: `NNS_G3dGeBufferOP_N3` | 0.151 | 0.081 | 0.477 | no: built three times, dropped |
| `MIi_CpuSend32` with no stage open | - | 0.189 | 1.072 | yes |
| OAM stores on the C path (accesses a frame) | 0.00 | 0.00 | 0.00 | shipped already |
| `Memory::writeVramCnt` with `updateVramMaps` | 0.008 | - | - | gone |

- **OAM.** `jit_tk_w_oam16` (`interp_glue.cpp`) has been in since NDSpire 1.0. No OAM access reaches the C path in any of the
  scenes. The roadmap and EXP-0013 said otherwise and are corrected.
- **A first pass stopped at group D** (-0.15 ms on Platinum) and called the rest too small one by one. That was wrong: measured
  as a group they give another 0.45 ms.

## What was built

When every word of a known routine is at a block's start, the block begins with a template of the whole routine
(`src/core/jit/jit_tpl_arm.S`, copied by `jit_tpl.c`), and the ordinary translation follows it. The template first checks that everything
it will do is the ordinary case: its pages are fast, the registers are the known ones, no slice can end inside it. Until then it changes
nothing. Anything else goes on into the translation, so a template needs no slow path of its own.

| `sdkleaf=` bit | Routine | Host work saved |
|---|---|---|
| 1 `JSDK_IRQ` | `OS_EnableIrqMask` and its three relatives, two layouts | was built; now templates as well |
| 8 `JSDK_CPSR` | `OS_DisableInterrupts`, `OS_RestoreInterrupts` | three blocks to one |
| 16 `JSDK_DMA` | `MI_DmaSetParams` up to its call of `OS_RestoreInterrupts` | the leaf inlined, three register stores in one |
| 32 `JSDK_COPY` | `MIi_CpuCopy16` to OAM | the loop, a thunk call a halfword |
| 64 `JSDK_IRQFN` | `OS_SetIrqFunction`, `OS_GetIrqFunction` of the GXFIFO interrupt | the bit scan, 22 passes a call |
| 128 `JSDK_GXSEND` | `MIi_CpuSend32` where no stage is open | the per-word checks and common ring/command pushes (`jit_tpl_gxsend_arm`) |
| 256 `JSDK_IRQH` | `OS_IrqHandler` and its return | the bit loop, the table jump, the thread check |

- **Time.** The cycles are constants of the routine, NooDS's own. `Core::globalCycles` gets the time of the last I/O access, and a slice
  ends at the same instruction and cycle as before.
- **An interrupt let in.** When `OS_RestoreInterrupts` or an interrupt-mask routine makes a waiting request fireable, the interpreter's own check is called and
  the budget is derived again.
- **Code that changes.** All words of a routine are watched as folded literals are: any changed byte drops the block. A
  routine across a 4 KB page is not taken. The template of `MI_DmaSetParams` holds `OS_DisableInterrupts` too, which is in another page: a guard compares
  its words again whenever ARM9 code was dropped or the map changed.
- **When it steps aside:** ARM7, Thumb, GBA mode, the store log of lockstep, a map over the I/O registers or OAM, code in WRAM that
  the ARM7 can have.
- **The word sends.** `jit_tpl_gxsend_arm` (`.coldend`, ~12 hot cache lines) handles common ring pushes and non-draining command words in a register-resident ARM loop, deferring `gxStat`/`fifo.count`/`globalCycles` writes to loop exit while keeping per-word `jit_budget` accounting exact, and falls back to `jit_tpl_gxsend_slow` (calling `Gpu3D::writeGxFifo`) for draining, skipping, zero-parameter, `MTX_POP`, test, or near-full words. That triples the `JSDK_GXSEND` win over word-by-word `writeGxFifo` calls (`-0.25` to `-0.76 ms` on `mkds`, `-0.04` to `-0.13 ms` on `nsmb`, pushing `nsmb` past its noise band at both layouts).
- **Place.** All of it is in `.coldend`, behind the cold code. Every other symbol has `main`'s address in both links, or lies whole pages
  further on (but for five of the translator's own cold emitters and three small tables). `.bss` is unchanged, `.text` is 8 KB larger on the calculator and 12 KB in the model's link.
- **Record addresses from r11.** The call of the C path held a record's address as a constant. It now adds to r11: mostly two words instead of
  three, and the same code wherever the program ends.

## What did not help

- **Other layouts of the same routines.** `MI_DmaSetParams`, the handler and its return as most other games have them were built, tested and taken out: on New Super
  Mario Bros. and Mario Kart they gave nothing (-0.03 and -0.14 ms together, inside the bands), and cost 0.84 ms on `cvdos` and 0.20 on `mph`. They would have given
  `acww` 0.68. No rule tells the two apart.
- **`NNS_G3dGeBufferOP_N3`, in all three layouts.** Platinum's cost 0.06 to 0.14 ms on its scenes, where the engine is often skipping or the stage
  full, so the template is paid for and declines; New Super Mario Bros.' cost 0.12. Mario Kart's gave 0.4 ms at first, but cost `acww` 0.45, and nothing
  was left of the gain once the sends went word by word.
- **Sends as one run** (`writeGxFifoRun` in C++): 3 KB of code that is not in the cache. It cost `nsmb` 0.15 ms and gave Mario Kart 0.1 to 0.2. Packing only the common ring-push and command-word path into a ~12-cache-line ARM loop (`jit_tpl_gxsend_arm`) avoids the I-cache blow-up and gives `-0.76 ms` on `mkds` and `-0.13 ms` on `nsmb`.
- **Inlining `MI_DmaSetParams`'s epilogue** (`OS_RestoreInterrupts` + `ldmfd`): ~85% of Platinum's `MI_DmaSetParams` calls trigger immediate/GXFIFO DMA at `startDelay = 1` (`r12 < 42`), so the extra ~150 B in SRAM evicted hot blocks and cost +0.04..0.05 ms on Platinum. Dropped.
- **Making `ie_*`/`if_*`/`cpsr_res` fallback-free (`TF_ALL`) or shrinking `ie_andn_b`:** shifted promoted SRAM blocks and direct-mapped `scache` slots, costing +0.23 to +0.52 ms on `cvdos`, `acww`, and `nsmb-intro`. Dropped.
- **Larger templates that decline less** (while the engine skips, across a page, on a short budget): fewer host instructions and more time. See below.
- **The bit scans alone** (the first pass): an exact skip over the clear bits gave 0.02-0.03 ms. As a template of the whole routine it gives 0.06.
- **The GXFIFO callback and the GX send start** (0.06 and 0.13 ms on `platinum`) are register work with little to remove.
- **Interrupt entry and return in the emulator** (0.28 ms on `platinum`, 123 a frame) are engine code in the hand-ordered part, not a routine of the SDK. Not
  touched here.

## Checks

- **Pictures against the PC build:** 56 of 56 bench runs match (28 scenes, two layouts).
- **The templates off against on, from boot, no save state loaded:** 26 scenes, 121,378 frames, on the ARM program under `qemu-arm`. Every
  frame's hash (both screens), all of the PCM and two save states each are the same bytes. So are `platinum` and `plat-walk-long` with
  `turn=1`. `main`'s own program against this one, 12 scenes from boot: the same.
- **The templates are there from boot** in all 8 commercial games (block maps at the end of those runs).
- **Lockstep (`jitlock=1`):** 13 scenes in two passes, 0 diverged, 443 million comparisons. With the stores logged the templates step aside, so the plain program
  was run too: there each template is compared with the interpreter after its block.
- **New suite `jit_tpl`, 424 checks:** every template on NooDS's interpreter, on the JIT with it and on the JIT without it, about 33,500 runs. Random arguments, registers
  of every mode, IME / IE / IF, GXSTAT, FIFO and DMA states, each run stopped after every number of cycles from 1 to past its end. Compared: registers, memory below
  the stack pointer too, OAM and its change counts, DMA registers, `Core::globalCycles`, events. Each word of each routine changed before and after the match (336);
  the callee rewritten or moved away by a map; the registers and OAM under a map; the engine recording; sends across the end of main RAM and with
  the FIFO within a few words of stopping the CPU.
  **Thirteen deliberate faults** (a cycle off in four places, a request not let in, the guard ignored, a word not watched, a send past its page or budget and
  others) each fail it.
- **New suite `jit_cpsr`, 34 checks:** the two leaves in 8,064 states, 2,016 of them with an interrupt let in.
- **`make test`:** 77 suites, 6,161,411 checks, 0 failed. `noods_memmap` was skipped, it needs the NooDS reference tree.
- **`tns_link`:** 33 of 33 for `PGO=1` and for `PGO=0`, the latter from an empty folder. Stretch `0xfbe8` and `0xf98c`, as `main`'s; `nds_small_begin` at page offset `0x9dc`,
  `nds_cold_begin` at `0x26c`, `.bss` unchanged (1,850,180). `build/arm-pgo/nopgo.txt` is empty; no profiled source was edited (two of their
  headers got a `friend` line, on a line that was there).
- Not run on a calculator.

## Things to know

- **A template's size costs more than its instructions.** A miss is about 45 cycles, and most of these routines run 50 to 250
  times a frame, so their code is often out of the cache. Two larger templates with thousands fewer instructions a frame were slower.
- **The place of everything else is worth more than one routine.** Three functions that grew by 12 to 160 bytes and a 7-byte table in
  `.rodata` cost 0.3 to 0.7 ms on three scenes.
- **Even whole pages can matter, by accident.** Two controls, `main` with dead space in its cold tail and nothing else:
  with 12 KB `minecraftds` lost 0.20 / 0.21 ms, because the addresses of the interpreter's records took a third word in the translated code;
  with 8 KB `cvdos` lost 0.40 / 0.37, because some hot pages of the heap then shared a set of the TLB. This branch had the same losses in the same places.
  The records are addressed from r11 now, and the model's link keeps the tail at three pages. On the calculator the heap is where the OS puts it.
- **Even a larger `struct jit_cpu` moves the translated code,** as the heap after it moves. New per-block data went into room that was there.
- **`make tns PGO=0` after a profiled build compiles nothing again**: both use `build/tns`. Remove the folder first.
- **Two benches with different `LAYOUT_SEED` must not run in one tree at once**: they link the same file.
- `minecraftds` stays about 0.1 ms slower than `main`, just inside its band. `main` with 8 KB of dead space loses as
  much: 0.12 / 0.10.

## Reproduce

```
. "$NSPIRE_TOOLS"
make test SUITE=jit_tpl,jit_cpsr,jit_sdk,jit_send,jit_determinism,jit_fuzz
make tns PGO=1 RELEASE=1 && make test SUITE=tns_link PGO=1 RELEASE=1
rm -r build/tns && make tns PGO=0 RELEASE=1 && make test SUITE=tns_link PGO=0 RELEASE=1

# the table: in main's tree and in this one, one seed after the other. t1.txt: the lines platinum and plat-walk-long
# of games.txt as platinum-t1 and plat-walk-long-t1 with turn=1 at the end
ENGINE=core PGO=1 LAYOUT_SEED=0 JOBS=4 \
  SCENES="tools/speed/games.txt tools/speed/boot.txt tools/speed/scenes.txt tools/speed/heldout.txt t1.txt" \
  tools/speed/bench.sh w22-s0

# one routine off: a scene line with sdkleaf=511 less its bit at the end; sdkleaf=7 is what main has
# lockstep: the templates (plain program) and with the stores logged (make arm-qemu LOCKSTEP=1)
STATES=$PWD/build/speed-arm/runs/w22-s0 tools/cpu/jit_lockstep_all.sh PROGRAM LABEL
```
