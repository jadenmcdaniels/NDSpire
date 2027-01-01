# Speed audit, December 2026: where speed was left on the table

Everything found, in three groups: [1. Not properly done](#1-not-properly-done), [2. Not addressed](#2-not-addressed), [3. Bugs](#3-bugs).
Each row links to its issue, a summary, and to its section here with everything: what is wrong (file and line), the numbers, how to build it step by step, the traps, the tests, what it depends on.
The raw data is in [`raw/`](raw/).

- **Base:** `ccf98d0` (main `6aa0cfc` + PR #54). While the audit ran, PR #54 got one more commit (`fd90fde`). It changes only the 3D rasterizer; I compared it: every finding still
  stands, one cited line moved ([`r3df_scan.h:963`] is now 965), and no base time moved by more than 0.3 ms.
- **Left out:** everything PR #54 or [`ROADMAP.md`](../ROADMAP.md) covers.
- **State:** none of this is in the program. Most findings were prototyped, measured and taken out again; the approach is described, the prototype code is not in the repository.
- **Nothing was run on a calculator.** All times are the bench's ARM926 model at 396 MHz.

## How to read the numbers

- ms a frame, a minus is faster. "a / b" are link layouts 0 / 1 (`LAYOUT_SEED`). A change counts only past the scene's noise band.
- **MEASURED:** a prototype was timed. **COUNTED:** from a counter or profile. **ESTIMATED:** worked out, nothing was run. **SIMULATED:** calculated from measured costs.
- **Built** means a prototype exists and was timed. None of them is finished code.
- "Exact": every picture, all sound and the save state at the end are the same as the base program's.
- **The gains of different rows do not simply add up.** See [Overlaps](#overlaps-and-order).
- cvdos, zeldaph, mph, sm64ds and acww are held-out scenes (`tools/speed/heldout.txt`): the project's rule is never to tune for them. This audit profiled them. Rows marked (H) rest on such a
  scene alone: before building one, move that game to `games.txt` and hold out another.

## The short version

1. **Platinum's normal play has little left outside the roadmap:** about 0.3 ms (2.4, 2.7), another 0.7 ms in parts of the app the bench does not run (1.18, 2.8; the larger half is an estimate), and a ceiling of 0.7 ms with no plan yet (2.13).
   Its boot, hitches and frame skip have more (1.2, 1.9, 1.12, 1.17, 2.5). Three of the prototype groups (2D, geometry, sound) still make it 0.05 to 0.17 ms *slower*, mostly because code moved; that must be fixed before they ship.
2. **Other games have a lot left.** The largest: Metroid Prime Hunters' video -26 ms of 48, the homebrew racer Speedtrap -22 of 36, Animal Crossing -18 (2D) and another -6 (stores), Zelda PH -16 (capture), Mario Kart's loading -19 of 64,
   Castlevania -10 of 37.
3. **Two bugs lose saves** (B1, B2). They should come before any speed work.
4. **Loading screens and two-screen layouts are in no bench scene.** That is why the slow instruction behind Mario Kart's loading (1.11) and the 8.6 ms of the two-screen layouts (1.15) went unseen.

---

## 1. Not properly done

Work that exists, with speed left in it.

| # | What is wrong today | Gain, ms a frame | State | Write-up | Issue |
|---|---|---|---|---|---|
| 1.1 | **2D lines drawn one at a time, or for nothing.** Lines whose display mode shows no layers are composed anyway; any store to video memory draws every waiting line of both engines; any register or backdrop write draws the engine's waiting lines | mph -25.8 / -25.7; acww about -14 of its -18.4 / -19.0; rockwrestler -9.6 (band 15 in the file, 4.5 today); cvdos -0.7 / -1.0; nsmb -0.3 / -0.3 | built, exact. The three parts must ship together: two of them alone make acww 1.5 slower | [2D 1, 2, 3](2d.md#1-lines-that-show-no-layers-are-composed-anyway) | [#56] |
| 1.2 | **The fast 2D path refuses a whole batch for one blended layer** (also for master brightness, affine and bitmap layers) | speedtrap -21.6 / -21.2; platinum-boot -2.2 and mkds-boot -1.2 of their -2.6 and -1.7; acww about -4. **Slower until one test is added:** sm64ds +0.4 | built, exact, 16,000 random states | [2D 4](2d.md#4-the-strip-path-declines-a-whole-batch-for-one-blended-layer) | [#57] |
| 1.3 | **Unchanged 2D frames are drawn again,** because stores are counted, not changes | mkds-menu -3.4 / -3.4 | built, exact; needs 1.1's store hook | [2D 5](2d.md#5-an-unchanged-frame-is-drawn-again-because-stores-are-counted-not-changes) | [#58] |
| 1.4 | **Tile sets near the end of a VRAM bank are drawn a pixel at a time,** though no map entry uses the missing tiles | traffic_escape -0.8 / -0.8; a share of delve's -1.5 | built, exact; can ship alone | [2D 7](2d.md#7-tile-sets-near-the-end-of-a-bank-go-a-pixel-at-a-time) | [#59] |
| 1.5 | **A DMA in GXFIFO mode switches off the fast geometry delivery and the list cache** | zeldaph -4.1 (-3.1 / -3.0 in the last version), traffic_escape -2.4 / -2.5 | built, one line, exact | [Geometry 2](geometry.md#2-a-gxfifo-mode-dma-turns-off-the-fast-delivery-and-the-list-cache) | [#60] |
| 1.6 | **The rule that decides when geometry is recorded is out of date** (it predates the direct loop, the kernels and the list cache) | zeldaph -5.9, nsmb-intro -1.1, nsmb-intro2 -0.6; with 1.5: jamclown -2.0, mkds -1.4 | each choice was forced and timed (layout 0); the new rule is designed, not built | [Geometry 3](geometry.md#3-the-rule-that-chooses-recording) | [#61] |
| 1.7 | **Lighting with two or more lights runs in C++** | jamclown about -0.9 | built, exact | [Geometry 4](geometry.md#4-normals-with-two-or-more-lights) | [#62] |
| 1.8 | **Polygons wholly behind the camera or beyond the far plane go through the full clipper** | mkds about -0.35 | ESTIMATED, not built | [Geometry 6](geometry.md#6-polygons-beyond-the-near-or-far-plane) | [#63] |
| 1.9 | **Sound samples, quiet lines and H-blank DMAs each cost an event for nothing.** Samples are never deferred while a capture unit runs (every NSMB and Mario Kart frame); lines with both CPUs asleep still cost two events; scroll DMAs write the value that is already there on 188 of 192 lines | with 1.10, 2.5 and 2.9 in one build: platinum-boot -3.2, nsmb-map -2.7, nsmb-intro -2.5, mkds -2.5, nsmb-intro2 -2.1, nsmb -2.0, nsmb-boot -1.9, mkds-menu -1.4, mkds-boot -1.3, plat-bag -0.6; acww -2.4, cvdos -1.5 (H). **Slower:** sm64ds +1.2 (cause and fix known); platinum, plat-walk-long, plat-door, traffic_escape by 0.12 to 0.15 | built, exact in 26 scenes. The loss on Platinum is only partly explained: not ready to ship | [Sound 1, 2, 3](sound-dma-events.md#1-sound-samples-are-never-deferred-while-a-capture-unit-runs), [10](sound-dma-events.md#10-why-platinum-got-slower-and-what-shipping-needs) | [#64] |
| 1.10 | **DMA moves memory word by word** through the general read and write | speedtrap -1.7, cvdos -1.5, spirits_ds -0.75, mkds -0.45, nsmb -0.2 | built twice, both exact; build one | [Stores 5](stores-capture.md#5-dma-between-memories-word-by-word), [Sound 5](sound-dma-events.md#5-dma-moves-everything-word-by-word) | [#65] |
| 1.11 | **Four common instructions are still not translated by the JIT:** SWP/SWPB, the ARM7's `SWI 3`, `MSR cpsr_fc`, LDRD/STRD. The games' unpacking loop stores every byte with SWPB | **MKDS course load 64.1 to 45.1, race start 66.8 to 49.1**; about 5.8 s less to the race (ESTIMATED); with 1.12: mkds-boot -2.1 / -2.0, delve -2.1 / -2.3, nmap -6.5 / -6.2 | built, exact in 14 scenes, timed at two layouts | [JIT J1](jit.md#j1-instructions-that-still-go-through-c-not-properly-done) | [#66] |
| 1.12 | **The JIT's record table fills when its code memory is a third full,** so everything is thrown away and translated again. 63% of Platinum's translations are repeats | worst frame at MKDS's race start 302 to 218 ms; Platinum's flushes 5 to 1 with a slightly larger table (+160 KB) | four constants; the first result needs no extra RAM; exact | [JIT J2](jit.md#j2-translation-cost-and-flushes-not-properly-done) | [#67] |
| 1.13 | **RAM stores are slow because a *neighbouring* 4 KB page holds code.** EXP-0005 saw 21 such stores a frame and dropped it; nsmb-map makes 1,215 | nsmb-map -1.5 / -1.7, nsmb-intro -1.5 / -1.9 | built, exact in 26 scenes | [Stores 4, 7](stores-capture.md#4-ram-stores-beside-code) | [#68] |
| 1.14 | **A store next to code searches the page's whole list of blocks,** 3,000 instructions each time, and finds nothing | delve -11.2 / -9.7, traffic_escape -1.0 | built, exact; only homebrew does it, as far as seen | [Stores 3](stores-capture.md#3-remembering-no-block-lies-here) | [#69] |
| 1.15 | **Two-screen layouts copy, scale and turn both pictures every frame,** changed or not | side by side / stacked 8.6 to 5.4 a drawn frame, inset 5.1 to 2.1, about 0 when nothing changed (Platinum: 58% of frames) | the kernels were built and timed; the path is designed | [App A1](app.md#a1-two-screen-layouts) | [#70] |
| 1.16 | **Unpacking a page of an `.ndz` file is slow** | 4.70–5.68 to 1.70–2.00 ms a page (64% less) | **done**: two-level tables + ARMv5 fast loop; platinum 1.70, nsmb 1.93, mkds 2.00 ms | [App A2](app.md#a2-inflate) | [#71] |
| 1.17 | **Automatic frame skip does nothing for 30 Hz games** such as Platinum: it leaves out frames that were free | Platinum's game speed 44 to 52 fps | SIMULATED with measured costs; designed | [App A3](app.md#a3-automatic-frame-skip-and-30-hz-games) | [#72] |
| 1.18 | **The touchpad is read over I2C every frame** though the default layout does not use it. DESIGN.md's own rule (every second frame if it costs over 0.3 ms) was never applied | about 0.45 | ESTIMATED from a calculator log | [App A4](app.md#a4-touchpad-scan) | [#73] |
| 1.19 | **ROM pages are read in 1 KB pieces with needless seeks:** 31 to 44 OS reads and 2 seeks a page | one read a page; the time is unknown | patch exists; needs the calculator | [App A6](app.md#a6-rom-page-reads) | [#74] |

## 2. Not addressed

Nobody has worked on these, and the roadmap does not list them.

| # | What costs time | Gain, ms a frame | State | Write-up | Issue |
|---|---|---|---|---|---|
| 2.1 | **Geometry commands written to the command ports** (not the FIFO) take the slow path one store at a time | cvdos -9.7 / -9.8, minecraftds -5.6 / -5.3, delve -2.3 / -2.3, nmap -0.6 / -0.6. **Slower until one more rule is built:** sm64ds +0.8, acww +0.3, the NSMB scenes +0.1 to +0.3 | built, exact; the missing rule is step 7 | [Geometry 1](geometry.md#1-the-command-ports-0x4000440-0x40005c8) | [#75] |
| 2.2 | **Display capture stores a pixel at a time** (H: zeldaph) | zeldaph -15.6 / -15.9 | built twice, exact; build one | [Stores 1](stores-capture.md#1-display-capture-in-runs), [2D 6](2d.md#6-display-capture) | [#76] |
| 2.3 | **CPU stores to 2D registers and palettes take the slowest path there is,** 1,900 cycles each (H: acww) | acww -6.4 / -6.7, and still -5.8 on top of 1.1 and 1.2 | built, exact in 26 scenes | [Stores 2, 7](stores-capture.md#2-stores-to-the-2d-registers-and-the-palettes) | [#77] |
| 2.4 | **The fast on-chip memory holds the same code for every game.** One program can map other pages for each game | acww -6.6, zeldaph -2.5, mph -1.1, nsmb-map -0.5, platinum about -0.2 warm; mkds +0.4 untuned (-0.9 with a program of its own) | built, exact in 6 games; measure again after the 2D work | [On-chip M1](onchip-and-libc.md#m1-choose-the-on-chip-code-for-the-game-that-runs-not-addressed) | [#78] |
| 2.5 | **The ARM7 reads the save chip through the slowest path:** about 900 accesses a frame on average in Platinum's boot | platinum-boot -2.2 | **done**: `JIO7_AUX`, platinum-boot 13.0 to 11.0, mkds-boot 16.8 to 16.2 | [Sound 6](sound-dma-events.md#6-the-arm7-reads-the-save-chip-through-the-slowest-path) | [#79] |
| 2.6 | **The fast sound driver refuses games with an older SDK** (H: cvdos, sm64ds) | 2 to 5 (it saves 5.7 on NSMB) | ESTIMATED; the command tables are matched | [Sound 4](sound-dma-events.md#4-the-sound-hle-refuses-older-sdk-drivers-cvdos-sm64ds) | [#80] |
| 2.7 | **`memcpy`, `memset`, `memcmp` are the C library's generic versions** | platinum -0.12 / -0.10, mkds -0.15 / -0.24, delve -0.11, plat-door -0.08, nsmb-map -0.07, nsmb -0.04, plat-bag -0.02 | built, exact, 26,880 unit cases | [Libc M2](onchip-and-libc.md#m2-memcpy-memset-memcmp-not-addressed) | [#81] |
| 2.8 | **Sound goes to the USB driver sample by sample** | 0.46 to 0.23 (the app only, not in the bench) | built, same samples at three rates | [App A5](app.md#a5-sound-hand-over) | [#82] |
| 2.9 | **Channels at volume 0 are mixed in full** | spirits_ds -0.43 | built, exact | [Sound 7](sound-dma-events.md#7-pcm-channels-at-volume-0-are-mixed-in-full) | [#83] |
| 2.10 | **An empty transfer follows nearly every GXFIFO DMA** | mkds -0.18, jamclown -0.19 (inside their bands) | built, exact | [Geometry 5](geometry.md#5-empty-dma-transfers) | [#84] |
| 2.11 | **Each transfer of a USB drive sleeps a whole 10 ms tick,** three a read | about 30 ms a ROM page | ESTIMATED; needs the calculator | [App A7](app.md#a7-usb-drive-transfers) | [#85] |
| 2.12 | **ARM7 stores to its own WRAM are refused the fast way at a block's end** (H: sm64ds) | sm64ds 0.1 to 0.8 | ESTIMATED; needs 1.13's routine | [Stores 6](stores-capture.md#6-arm7-stores-to-its-own-wram-at-a-blocks-end) | [#86] |
| 2.13 | **The CPU looks addresses up in only 8 entries,** and a frame touches more megabytes than that | ceiling: platinum -0.7, nsmb -1.0, mkds -1.8 | ceiling MEASURED; first steps written, no plan | [App A8](app.md#a8-the-micro-tlb) | [#87] |
| 2.14 | **3D frames off Platinum's path are written in 18-bit colour and read back** to be converted | ceiling 0.3 to 1.4 | COUNTED, approach written | [2D, sized only](2d.md#sized-only-not-built) | [#88] |
| 2.15 | **Idle loops are not skipped,** though DESIGN.md says so | mph about 1; the other games almost nothing | ESTIMATED; low priority | [JIT J3](jit.md#j3-idle-loops-not-addressed-low-priority) | [#89] |
| 2.16 | **Smaller leads, sized but not built** (one collective issue): see the list below | | | | [#90] |

**2.16, the smaller leads**

| Lead | Size | Where |
|---|---|---|
| Line events while only the ARM9 runs | mkds, nsmb-map 0.6 to 1, ESTIMATED | [Sound 8](sound-dma-events.md#8-line-events-while-the-arm9-runs-design-only) |
| Card data one word at a time | about 1 of a 60 ms loading frame, ESTIMATED | [Sound 9](sound-dma-events.md#9-card-data-one-word-at-a-time-design-only) |
| The unpacking loop as one native routine (after 1.11) | another 2 of MKDS's 45 ms loading frame, ESTIMATED | [JIT J1, end of "Traps"](jit.md#4-traps-and-dead-ends) |
| Translating a block and its successors in phases | about a quarter of a translation, ESTIMATED | [JIT J2, end of "How to build it"](jit.md#j2-translation-cost-and-flushes-not-properly-done) |
| The slow H-blank function behind every one-line batch (after 1.1) | acww up to 1.65, COUNTED | [2D 3, "Traps"](2d.md#3-a-register-or-backdrop-write-draws-the-waiting-lines-at-once) |
| Palette rebuilt whole for one backdrop colour (after 1.1) | acww 0.32, COUNTED | [2D 3, "Interactions"](2d.md#3-a-register-or-backdrop-write-draws-the-waiting-lines-at-once) |
| Matrix restore and scale before every few vertices | nsmb-intro 0.7, ESTIMATED, unsure | [Geometry 7](geometry.md#7-mtx_restore--mtx_scale-before-every-few-vertices) |
| Every sm64ds list refused by the list cache | unknown, small | [Geometry 8](geometry.md#8-sm64ds-every-list-refused) |
| Rotated sprites whose matrix is the identity | plat-bag 0.35, ESTIMATED | [2D, sized only](2d.md#sized-only-not-built) |
| The two line functions test the same conditions 263 times a frame | mkds 0.87, nsmb-map 0.90 in all, COUNTED | [2D, sized only](2d.md#sized-only-not-built) |
| 140 bytes less in the JIT's load and store stubs | under 0.3 on mph, ESTIMATED | [JIT J6](jit.md#j6-byte-and-halfword-loads-closed-only-mph-and-the-stub-is-near-its-floor) |

## 3. Bugs

Details, reproductions, fixes and tests for all: [`bugs.md`](bugs.md).

**The program**

| # | Bug | Effect | How sure | Issue |
|---|---|---|---|---|
| B1 | **A battery save is lost when the calculator is full:** the retry flag is cleared before the write | the player's save is gone, no message | reproduced | [#91] |
| B2 | **An imported save of another size** changes the save chip, or is refused silently and then written over | NSMB stops with "Could not erase data"; a `.dsv` file is replaced by the game's next save | reproduced with NSMB | [#92] |
| B3 | **A polygon of 11 or more corners** overruns a list of 10 in the general fast rasterizer and in the exact one (Platinum's own path is safe) | crash | reproduced through the renderer; the clipper can make up to 16; none above 6 in 12 game scenes. Still there in `fd90fde` | [#93] |
| B4 | **The scan for homebrew disk drivers runs past its buffer** | heap overwritten when a ROM is opened | reproduced with a made-up file | [#94] |
| B5 | **The clock:** the "time only" command returns garbage, every day is a Sunday, the PM flag is never set in 12-hour mode | wrong time in games; Mario Kart reads it at boot | reproduced | [#95] |
| B6 | **The comma key cannot be bound** | the action has no key after a restart | reproduced | [#96] |
| B7 | **Palette address past 96 KB, or a texture past the last slot,** in the exact 3D renderer | wild pointer | reproduced with made-up addresses; no game seen to do it | [#97] |
| B8 | **Microphone:** division by zero, one read past the buffer | stops debug builds (Zelda PH) | reproduced | [#98] |
| B9 | **Four small deviations:** DMA with count 0 moves nothing; the silent sound driver misreads command 29 of older drivers; a sound's end is kept in a byte; a store into words already fetched | none seen in a game | read in the code, or 1 to 2 of 11,207 random runs | [#99] |

**The measuring tools and tests**

| # | Fault | Why it matters | Issue |
|---|---|---|---|
| T1 | The noise bands are of 22 December. sm64ds says 2.94 ms, today it is 0.36 | a loss of 2 ms there passes as noise | [#100] |
| T2 | `SAN=1` does not link 20 of 33 unit suites, and CI never uses it | B4, B5 and B8 would have shown up | [#101] |
| T3 | `make` keeps the old program when a file leaves a list or a flag changes | silently wrong A/B measurements (it happened twice here) | [#102] |
| T4 | Shares in the bench tables count work after the last frame: 12.6% of plat-bag; the label `nds_kspan_room` hides `jit_g_write` | wrong targets | [#103] |
| T5 | The harness scans its key script every frame: 0.10 ms on Platinum | more than Platinum's noise band | [#103] |
| T6 | The sound hash covers only frames *before* the timed window, and save states are skipped inside it | "sound exact" proved less than it seemed | [#103] |
| T7 | `turn=1` times its own check: 1.5 ms on platinum, 3.2 on nsmb | every absolute `turn=1` number is too high | [#103] |
| T8 | `make present-model` does not link | the display path cannot be timed | [#105] |
| T9 | The calculator probe leaves the seek out of its ROM read time | the ROM miss model is too kind | [#105] |
| T10 | No bench scene shows two screens | hid 1.15 and the second engine's slow paths | [#104] |
| T11 | The JIT profile prints every Thumb SWI as number 0 | | [#105] |
| T12 | The boot scenes hash almost no sound (from T6) | | [#103] |
| T13 | No check compares the shipped 2D strip path with NooDS | needed before 1.1 to 1.3 | [#101] |
| T14 | Two runs started together make `romdir.sh` print errors | harmless | [#105] |
| T15 | No bench scene covers loading, and the worst frame is not printed | hid 1.11 and 1.12 | [#104] |

**The documents**

| # | What is wrong | Issue |
|---|---|---|
| D1 | EXP-0087 and EXP-0069 are listed as dropped; both ship | [#106] |
| D2 | The roadmap's 432 MHz column assumes USB sound, which switches 432 MHz off | [#106] |
| D3 | README's speed table and PERF-REPORT are ten merges old | [#106] |
| D4 | DESIGN.md describes idle-loop skipping, `tools/idle_rank.py`, a 2D register queue and a change-driven 2D skip that do not exist | [#106] |
| D5 | ROADMAP.md says no OAM access takes the C path; cvdos makes 61 a frame | [#106] |
| D6 | The reasons in EXP-0005 (stores beside code) and EXP-0035 (layered 2D path) no longer hold | [#106] |
| D7 | A comment in `gpu_3d.cpp` gives a reason against the fast delivery that does not apply (1.5) | [#106] |

---

## Every scene against every group

What each group's prototype does to each scene as it stands today, against the untouched program: ms a frame, layout 0, whole windows. **Bold** = past the noise band. A plus is slower. Empty = not run.
Do not add the columns: capture is in both the 2D and the store column, and all groups in one program were never timed.

| Scene | Base ms | Band | 2D (1.1-1.4, 2.2) | Geometry (1.5, 1.7, 2.1, 2.10) | Sound, DMA (1.9, 1.10, 2.5, 2.9) | Stores (1.13, 1.14, 2.2, 2.3) | JIT (1.11, 1.12) | 2D + stores in one program |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| platinum | 22.1 | 0.09 | **+0.10** | **+0.16** | **+0.14** | +0.05 | +0.07 | +0.05 |
| plat-walk-long | 16.5 | 0.08 | +0.08 | **+0.13** | **+0.14** | +0.02 | +0.07 |  |
| plat-door | 13.7 | 0.07 | +0.07 | **+0.17** | **+0.12** | -0.01 | +0.06 |  |
| plat-bag | 8.1 | 0.03 | **+0.05** | -0.01 | **-0.57** | -0.02 | **-0.03** | **+0.05** |
| platinum-boot | 13.0 | 0.43 | **-2.63** | +0.14 | **-3.22** | +0.03 | +0.07 | **-2.59** |
| nsmb | 22.3 | 0.16 | **-0.33** | **+0.24** | **-2.01** | -0.09 | +0.04 | **-0.42** |
| nsmb-map | 74.1 | 0.30 | -0.14 | +0.23 | **-2.73** | **-1.51** | +0.08 | **-1.77** |
| nsmb-intro | 76.9 | 0.51 | -0.17 | +0.13 | **-2.49** | **-1.52** | -0.04 | **-1.99** |
| nsmb-intro2 | 42.4 | 0.19 | 0.00 | **+0.46** | **-2.09** | **-0.21** | +0.13 |  |
| nsmb-boot | 28.0 | 0.08 | **-0.36** | **+0.21** | **-1.90** | **-0.11** | +0.04 |  |
| mkds | 76.6 | 0.36 | +0.02 | -0.10 | **-2.46** | -0.09 | +0.28 | +0.07 |
| mkds-menu-L3 | 11.3 | 0.05 | **-3.42** | +0.03 | **-1.38** | **-0.07** | +0.02 | **-3.49** |
| mkds-boot | 16.8 | 0.31 | **-1.66** | +0.06 | **-1.34** | +0.03 | **-2.06** | **-1.60** |
| acww | 66.3 | 0.36 | **-18.43** | **+0.78** | **-2.44** | **-6.41** | +0.09 | **-23.99** |
| zeldaph | 109.8 | 0.74 | **-14.17** | **-2.67** | -0.08 | **-15.56** | -0.37 | **-14.48** |
| mph | 47.9 | 0.27 | **-25.76** | +0.06 | 0.00 | -0.16 | **-0.27** | **-25.80** |
| cvdos | 37.4 | 0.21 | **-0.66** | **-9.63** | **-1.50** | +0.19 | -0.02 | **-0.48** |
| sm64ds | 39.0 | 0.36 | **+0.41** | **+0.91** | **+1.22** | -0.05 | +0.02 |  |
| speedtrap | 36.1 | 0.33 | **-21.57** | +0.07 | **-2.22** | -0.09 | **-0.51** | **-21.61** |
| delve | 76.6 | 0.37 | **-1.45** | **-1.73** | +0.31 | **-11.23** | **-2.10** | **-12.61** |
| traffic_escape | 14.4 | 0.05 | **-0.79** | **-2.12** | **+0.15** | **-1.01** | **-0.15** | **-1.86** |
| jamclown | 52.2 | 0.43 | +0.06 | -0.33 | -0.29 | +0.05 | -0.21 |  |
| minecraftds | 29.0 | 0.11 | **+0.12** | **-5.39** | **-0.42** | +0.08 | **+0.15** |  |
| spirits_ds | 12.0 | 0.05 | +0.02 | -0.02 | **-1.35** | +0.04 | **-0.17** | **+0.09** |
| nmap | 16.6 | 0.60 | **+0.71** | **-0.71** | **-0.66** | 0.00 | **-6.33** |  |
| rockwrestler | 127.3 | 4.50 | **-9.62** |  |  | -1.11 |  |  |

The first 13 scenes are the retail games the project tunes for, the next five are the held-out ones (H), the rest is homebrew. The bands of sm64ds and rockwrestler are today's (T1), not the file's.

**What still gets slower, and why.** Each has its fix in the group's report.

| Where | Cause | Fix |
|---|---|---|
| Geometry: sm64ds +0.91, nsmb +0.24, nsmb-boot +0.21, most of nsmb-intro2's +0.46 | few port stores in short bursts do not pay for opening and closing the new stage | step 7: open it only after several port stores in a row (2.1) |
| Geometry: Platinum's scenes +0.13 to +0.17 | an extra call at every FIFO word stage (0.03), a few port stores (0.05), the rest moved code | put the branch into `gxqClose`, retrain, `moved.py` |
| Geometry: acww +0.78 | 0.26 the port stage as above, 0.52 moved code | both of the above |
| Sound: sm64ds +1.22 | the new loop refuses this game's output setting after its whole set-up, 357 times a frame | add that setting to the loop; test it first; do not ask again after a refusal (1.9) |
| Sound: Platinum's scenes and traffic_escape +0.12 to +0.15 | refused attempts (0.06 on Platinum), and about 0.08 unexplained | cheap tests first; keep the freed fast memory in use (1.9) |
| 2D: sm64ds +0.41 | strips with only the 3D picture are converted, then copied | give those strips to the old path (1.2) |
| 2D: nmap +0.71 | stores through the general C path pay for the longer store function | goes away with 1.11; keep the hook a tail call (1.1) |
| 2D: platinum +0.10, plat-bag +0.05, minecraftds +0.12 | moved code; plat-bag: the hook lies in slow memory | put the hook where `onVideoWrite` is now, retrain |
| JIT: minecraftds +0.15 | same instructions: moved code | `moved.py` |

## Overlaps and order

**Do not add these up**

- 2.2 (capture) is in both the 2D and the store patch. On top of the 2D patch the store version adds 0.3 ms.
- 1.10 (DMA) is in both the sound and the store patch.
- 2.4 (on-chip code per game) gets part of its gain in acww and zeldaph from 2D code that 1.1 to 1.3 stop running. Measure it again after them.
- 1.5 and 1.6 share most of their gain on zeldaph: 119.7 today, 115.7 with 1.5, 113.5 without recording (first 60 frames).

**A sensible order**

1. B1 and B2 (lost saves), then B3 to B6.
2. T1, T3, T6, T13 and T15: without them the next measurements can mislead.
3. Small, safe, independent: 1.12, 1.5, 1.10, 1.4, 2.7, 1.14.
4. 1.11 (JIT instructions). 2.5 (save chip).
5. The 2D block: 1.1 with 1.3, then 1.2, then 2.2. After it 2.3 with 1.13.
6. 1.6 (needs 1.5), then 2.1 with its missing rule.
7. 1.9, once Platinum's loss is explained.
8. The app: 1.17, 1.18, 2.8, 1.15, 1.16. With a calculator at hand: 1.19, 2.11.
9. 2.4 last: every change above moves code and changes the choice.

**For every one of them:** any change of control flow drops a module's trained profile, so retrain just those modules (`tools/calib/pgo.py --export MODULE...`), read `nopgo.txt` (it must be empty), run
`tools/speed/moved.py`, and time Platinum's scenes at both layouts. The 2D, geometry and sound groups each lost 0.05 to 0.17 ms there, mostly from moved code.

## Tried, and not worth doing

So that nobody repeats them.

| Idea | Result |
|---|---|
| Trained profile (PGO) for the JIT's own C | its own code gains nothing, mkds +0.41, mkds-boot +0.34 |
| `-O2` for everything | +0.15 to +0.67 |
| Return stack for indirect branches | hit rate 57-84% to 95-99%, time -0.10 to +0.48 |
| Precise write watch for cached display lists | twice the hits on mkds, no gain |
| Another place for the Core on the heap | 0.13 ms of spread, no winner |
| One better *shared* choice of on-chip code | helps acww and delve, costs mkds and nsmb-map more than their bands |
| Cheaper forms of the view cache's encoder | both already tried in EXP-0112 |
| Event turn, slices (EXP-0009, EXP-0065) | the old ideas hold, worth at most 0.04 on platinum, 0.2 on acww |
| Byte and halfword load stubs | only mph loads that many bytes, and the stub is near its floor |
| Reading the ROM ahead; a smaller page cache | no gain; clearly worse (SIMULATED) |
| Caching decoded sound loops | under 0.1 (ESTIMATED) |

## What was checked, and what was not

- **Baseline:** 26 scenes, all pictures match the PC build, times equal to PR #54's published table.
- **The final 2D, geometry, sound and store prototypes were built a second time from their patches alone** and timed again. All gains came out the same.
- **Every group's final program was compared with the base program: every picture, all sound, a save state at the end.** Equal in every scene tried: 2D 11 scenes (pictures and sound in all 26 on the PC), geometry 14, sound 26 (21 of them on the PC), stores 26, JIT 14, the DMA of 1.10 11, 2D and stores together 8. The first version of 2.1 failed this check and was corrected.
- **Sanitizers:** 24 game scenes, with two screens and turned too: only B5, B8 and harmless reports. 33 unit suites: only B4 and one fault in a test; a later run also stopped in `jit_swi7` ([#107]).
- **Not done:** a calculator; `make test` as a whole, `GEOM=check`, `jit_determinism` and `make tns` with any prototype; layout 1 for many scenes (each report says which); all groups in one program.

## What is in this folder

| File | Findings |
|---|---|
| [`2d.md`](2d.md) | 1.1 to 1.4, 2.2, 2.14 |
| [`geometry.md`](geometry.md) | 1.5 to 1.8, 2.1, 2.10 |
| [`sound-dma-events.md`](sound-dma-events.md) | 1.9, 1.10, 2.5, 2.6, 2.9 |
| [`jit.md`](jit.md) | 1.11, 1.12, 2.15 |
| [`stores-capture.md`](stores-capture.md) | 1.10, 1.13, 1.14, 2.2, 2.3, 2.12 |
| [`app.md`](app.md) | 1.15 to 1.19, 2.8, 2.11, 2.13 |
| [`onchip-and-libc.md`](onchip-and-libc.md) | 2.4, 2.7 |
| [`bugs.md`](bugs.md) | B1 to B9, T1 to T15, D1 to D7 |

| Raw data | |
|---|---|
| [`raw/profiles.txt`](raw/profiles.txt) | what every function costs today: the 45 dearest in each of the 26 scenes (ms, heavy and light frames, instructions, cycles an instruction) |
| [`raw/scene-table.txt`](raw/scene-table.txt) | every scene against every group of prototypes |
| [`raw/function-changes.txt`](raw/function-changes.txt) | which functions got dearer or cheaper, for 24 comparisons |
| [`raw/baseline.txt`](raw/baseline.txt) | the baseline bench run |
| [`raw/2d.md`](raw/2d.md), [`raw/geometry.md`](raw/geometry.md), [`raw/sound-dma-events.md`](raw/sound-dma-events.md), [`raw/jit.md`](raw/jit.md), [`raw/stores-capture.md`](raw/stores-capture.md), [`raw/app.md`](raw/app.md), [`raw/checks.md`](raw/checks.md) | the logs kept while working: every run, count and dead end, in order |

[#100]: https://github.com/jadenmcdaniels/NDSpire/issues/100
[#101]: https://github.com/jadenmcdaniels/NDSpire/issues/101
[#102]: https://github.com/jadenmcdaniels/NDSpire/issues/102
[#103]: https://github.com/jadenmcdaniels/NDSpire/issues/103
[#104]: https://github.com/jadenmcdaniels/NDSpire/issues/104
[#105]: https://github.com/jadenmcdaniels/NDSpire/issues/105
[#106]: https://github.com/jadenmcdaniels/NDSpire/issues/106
[#107]: https://github.com/jadenmcdaniels/NDSpire/issues/107
[#56]: https://github.com/jadenmcdaniels/NDSpire/issues/56
[#57]: https://github.com/jadenmcdaniels/NDSpire/issues/57
[#58]: https://github.com/jadenmcdaniels/NDSpire/issues/58
[#59]: https://github.com/jadenmcdaniels/NDSpire/issues/59
[#60]: https://github.com/jadenmcdaniels/NDSpire/issues/60
[#61]: https://github.com/jadenmcdaniels/NDSpire/issues/61
[#62]: https://github.com/jadenmcdaniels/NDSpire/issues/62
[#63]: https://github.com/jadenmcdaniels/NDSpire/issues/63
[#64]: https://github.com/jadenmcdaniels/NDSpire/issues/64
[#65]: https://github.com/jadenmcdaniels/NDSpire/issues/65
[#66]: https://github.com/jadenmcdaniels/NDSpire/issues/66
[#67]: https://github.com/jadenmcdaniels/NDSpire/issues/67
[#68]: https://github.com/jadenmcdaniels/NDSpire/issues/68
[#69]: https://github.com/jadenmcdaniels/NDSpire/issues/69
[#70]: https://github.com/jadenmcdaniels/NDSpire/issues/70
[#71]: https://github.com/jadenmcdaniels/NDSpire/issues/71
[#72]: https://github.com/jadenmcdaniels/NDSpire/issues/72
[#73]: https://github.com/jadenmcdaniels/NDSpire/issues/73
[#74]: https://github.com/jadenmcdaniels/NDSpire/issues/74
[#75]: https://github.com/jadenmcdaniels/NDSpire/issues/75
[#76]: https://github.com/jadenmcdaniels/NDSpire/issues/76
[#77]: https://github.com/jadenmcdaniels/NDSpire/issues/77
[#78]: https://github.com/jadenmcdaniels/NDSpire/issues/78
[#79]: https://github.com/jadenmcdaniels/NDSpire/issues/79
[#80]: https://github.com/jadenmcdaniels/NDSpire/issues/80
[#81]: https://github.com/jadenmcdaniels/NDSpire/issues/81
[#82]: https://github.com/jadenmcdaniels/NDSpire/issues/82
[#83]: https://github.com/jadenmcdaniels/NDSpire/issues/83
[#84]: https://github.com/jadenmcdaniels/NDSpire/issues/84
[#85]: https://github.com/jadenmcdaniels/NDSpire/issues/85
[#86]: https://github.com/jadenmcdaniels/NDSpire/issues/86
[#87]: https://github.com/jadenmcdaniels/NDSpire/issues/87
[#88]: https://github.com/jadenmcdaniels/NDSpire/issues/88
[#89]: https://github.com/jadenmcdaniels/NDSpire/issues/89
[#90]: https://github.com/jadenmcdaniels/NDSpire/issues/90
[#91]: https://github.com/jadenmcdaniels/NDSpire/issues/91
[#92]: https://github.com/jadenmcdaniels/NDSpire/issues/92
[#93]: https://github.com/jadenmcdaniels/NDSpire/issues/93
[#94]: https://github.com/jadenmcdaniels/NDSpire/issues/94
[#95]: https://github.com/jadenmcdaniels/NDSpire/issues/95
[#96]: https://github.com/jadenmcdaniels/NDSpire/issues/96
[#97]: https://github.com/jadenmcdaniels/NDSpire/issues/97
[#98]: https://github.com/jadenmcdaniels/NDSpire/issues/98
[#99]: https://github.com/jadenmcdaniels/NDSpire/issues/99
[`r3df_scan.h:963`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/video/r3d/r3df_scan.h#L963
