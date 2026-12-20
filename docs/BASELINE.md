# nds4nspire baseline: unmodified NooDS on the ARM926 speed model

This is the starting point every milestone is measured against: NooDS 4cb1439, unmodified except for four build-only patches, run headless under qemu-arm with the ARM926 cache plugin. All numbers below are measured. Nothing in nds4nspire was built yet when they were taken.

- Repo: the NooDS speed-baseline fork (`nds-nspire`: upstream NooDS 4cb1439 plus the build patches below; not public), branch `speed-baseline`, working tree clean.
- Commits: fa9ed2e (core build patches + first harness), f63b2f0 (harness finished and verified; the 8 homebrew scenes), 1ee2cbf (save states, key scripts, the three bench games).
- Tables as written by the harness: `build/speed-arm/table.txt` (homebrew) and `build/speed-arm/games_bench.txt` (games). Per-scene detail in `build/speed-arm/runs/NAME/report.txt` (40 busiest functions), `model.out(.misses)`, `split7.out`, `split9.out`, frame dumps and copies of the exact binaries measured.

## 1. How it was measured

**Harness** (`nds-nspire/speed/`):
- `headless.cpp`: loads a ROM with directBoot=1 and no BIOS/firmware files, so NooDS uses its HLE BIOS and generated firmware. One thread, no fps limiter or frameskip, romInRam=1, fixed RTC time. A frame is `runCore()` until `Gpu::getFrame`. Options: `keys=FROM-TO:KEY+KEY,...` (touch/X/Y), `keys=FROM-TO:KEY@P/L` (press for L frames every P), `measure=`, `dump=`, `bracket=7|9`, `args=FILE` (nestable), `savestate=N:FILE`, `loadstate=FILE`, `statelayout=FILE`.
- `calc_speed.sh` (one scene), `bench.sh` + `scenes.txt` / `games.txt` (all scenes, `SCENES=FILE`), `speed_report.py` (one run or `--table`), `speed_hooks.h` (per-CPU guest counters and brackets, split builds only), `nothreads.h`, `atomic_shim.c`, `newlib_shim.c`, `arena_shim.c` (448 MB .bss heap via `-Wl,--wrap=_sbrk`; qemu's semihosting heap is at most 128 MB).
- ARM flags are the calculator build's: `-marm -march=armv5te -mtune=arm926ej-s -O3 -fomit-frame-pointer -fno-strict-aliasing -ffunction-sections -fdata-sections`, newlib `-specs=rdimon.specs`, plus `-U__INT32_TYPE__ -D__INT32_TYPE__=int` (and the unsigned form) because this newlib makes `uint32_t` `unsigned long` and 23 NooDS `std::min/max` calls mix the two.
- The plugin is built from the untouched `tools/calc_speed/arm926.c` of PocketSNES (the Nspire port) into `build/speed-arm/arm926.so` and run as `qemu-arm -cpu arm926` (calc_speed.sh:73) with the fitted timings fill=118, write=6, word=6, writeback=60 (pocketsnes TESTING.md:208-210).
- Each scene runs 3 qemu-arm processes: `game_test` (the plain NooDS loop; **all numbers come from this one**), and `game_split bracket=7` / `bracket=9` (guest instruction counts and the share of host instructions inside each CPU's opcodes). Then the PC build reruns the scene and its frame hashes must match the ARM build's.
- Frames before MEASURE are not timed. Only frames MEASURE-1 and FRAMES-1 are dumped, so dumps stay outside the timed frames. Each window starts with cold caches.
- For the games, the PC build boots to frame `state=S` with the key script and saves a NooDS state; the ARM runs load it and run frames S+1..FRAMES-1. The PC check still runs from boot.

**NooDS core patches** (fa9ed2e, 4 files, about 22 lines; none changes emulation):
1. `src/core/arm/interpreter.cpp`: a `SPEED_OPCODE_HOOK` at the top of runOpcode, empty unless the split builds force-include `speed/speed_hooks.h`.
2. `src/core/gpu/gpu.cpp:310,567` and `src/core/gpu/gpu_3d_renderer.cpp:143`: `#ifdef NO_THREADS` around `std::thread` creation (the Ndless toolchain's libstdc++ uses the single thread model).
3. `src/core/memory/memory.cpp`: explicit instantiations of readFallback/writeFallback<u8/u16/u32>. Unmodified memory.cpp at -O3 with GCC 14 emits no out-of-line `writeFallback<uint8_t>`, but interpreter_transfer.o references it, so the link fails.

## 2. Rerun (exact commands)

```
# in the NooDS speed-baseline fork, with the Ndless toolchain on PATH
. $NSPIRE_TOOLS
make -f speed/Makefile pc arm plugin    # build/speed-pc/headless(_split), build/speed-arm/game_test, game_split, arm926.so

# the three bench games (your own dumps), about 6 min on 12 cores
JOBS=3 FUNCS=40 SCENES=speed/games.txt speed/bench.sh
speed/calc_speed.sh mkds $NDSPIRE_GAMES/mkds.nds 2460 2160 args=speed/games/mkds.keys state=2150
python3 speed/speed_report.py --table build/speed-arm/runs/{mkds,nsmb,platinum}

# the 8 homebrew scenes, about 25 min on 12 cores
JOBS=4 FUNCS=40 speed/bench.sh
JOBS=2 speed/bench.sh nmap delve                      # a subset
speed/calc_speed.sh NAME ROM FRAMES MEASURE [keys=...]   # one scene; ANNOTATE='mangled_sym' for per-instruction counts
python3 speed/speed_report.py --table build/speed-arm/runs/*/

# PC only, PPM dumps
build/speed-pc/headless $NDSPIRE_GAMES/nsmb.nds 3700 args=speed/games/nsmb.keys quiet=1 base=/tmp/x dump=3399+3699 out=/tmp/x/f
build/speed-pc/headless ROM 600 dump=100+599 out=/tmp/x keys=200-205:start
```

These commands run inside the NooDS tree, which is a reference tree for nds4nspire: nds4nspire reruns the baseline through nds4nspire's own port of the harness (`tools/speed/bench.sh baseline`, WI-3), which must reproduce these numbers within ±0.1%. PC boot times to the game windows: 9 s (mkds, 2460 frames), 15 s (nsmb, 3700), 35 s (platinum, 19360).

## 3. Scenes

| Scene | ROM | Frames (timed) | Input |
|---|---|---|---|
| mkds | games/mkds.nds | 2460 (2160-2459), state 2150 | speed/games/mkds.keys: Grand Prix 50cc, Figure-8 Circuit, from just after START through the first ~5 s of lap 1, A held |
| nsmb | games/nsmb.nds | 3700 (3400-3699), state 3390 | speed/games/nsmb.keys: World 1-1 from a new game, running right with B held and jumping |
| platinum | games/platinum.nds | 19360 (19060-19359), state 19049 | speed/games/platinum.keys: new game (intro, name entry, rival scene), then walking left/up/right around Twinleaf Town |
| rockwrestler | rockwrestler.nds | 200 (100-199) | none: menu idle |
| jamclown | jamclown.nds | 700 (400-699) | a button touched every 40 frames |
| delve | delve.nds | 1300 (1000-1299) | start, then walking around the camp |
| spirits_ds | spirits_ds.nds | 1700 (1400-1699) | menus via A, then walking right |
| speedtrap | speedtrap.nds | 2700 (2400-2699) | menus via A, then the first race accelerating |
| nmap | nmap.nds | 400 (100-399) | none: static normal-mapped floor |
| minecraftds | minecraftds.nds | 700 (400-699) | turn right, then walk |
| traffic_escape | traffic_escape.nds | 800 (500-799) | touch level 1, board shown |

## 4. Results

`host/frame`: mean host ARM instructions per DS frame. `ms@CPI`: × 2.58 cycles / 396 MHz. `msModel`: the ARM926 cache model's cycles. `guest9/7`: guest instructions per frame. `h/g`: host per guest instruction over the whole frame. `ARM9/ARM7`: share of host instructions inside that CPU's opcodes (split builds). Then shares by function. Neither ms column includes the LCD output.

| scene | frms | host/frame | ms@CPI | msModel | guest9 | guest7 | h/g | ARM9 | ARM7 | interp | mem | 2D | 3Dgeo | 3Dras | out | div | libc | DMA | SPU | other |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| mkds | 300 | 117,283,687 | 764.1 | 676.1 | 192,385 | 42,883 | 499 | 17% | 3% | 20.7% | 1.5% | 14.3% | 7.5% | 37.4% | 2.4% | 9.3% | 3.8% | 1.2% | 1.3% | 0.5% |
| nsmb | 300 | 50,138,449 | 326.7 | 279.1 | 133,217 | 35,484 | 297 | 24% | 6% | 33.3% | 0.8% | 44.1% | 2.8% | 4.8% | 5.7% | 1.1% | 3.7% | 0.5% | 2.8% | 0.5% |
| platinum | 300 | 71,310,967 | 464.6 | 484.2 | 164,996 | 24,009 | 377 | 28% | 3% | 29.3% | 3.1% | 12.4% | 4.9% | 30.1% | 4.0% | 8.1% | 4.3% | 0.7% | 1.5% | 1.6% |
| rockwrestler | 100 | 67,339,934 | 438.7 | 286.5 | 336,647 | 122,542 | 147 | 53% | 22% | 74.5% | 13.4% | 5.5% | 0.0% | 0.0% | 4.2% | 0.0% | 1.4% | 0.0% | 0.1% | 0.9% |
| jamclown | 300 | 86,763,900 | 565.3 | 440.9 | 93,330 | 1,342 | 916 | 9% | 0% | 9.4% | 2.0% | 9.2% | 9.9% | 44.9% | 3.3% | 15.5% | 3.7% | 1.5% | 0.1% | 0.3% |
| delve | 300 | 82,617,070 | 538.3 | 518.0 | 248,398 | 50,492 | 276 | 24% | 5% | 30.4% | 0.7% | 13.9% | 1.7% | 29.3% | 3.5% | 15.1% | 3.1% | 0.1% | 1.6% | 0.5% |
| spirits_ds | 300 | 29,770,212 | 194.0 | 142.6 | 62,412 | 15,441 | 382 | 15% | 4% | 21.3% | 0.3% | 61.1% | 0.0% | 0.0% | 9.6% | 0.0% | 3.8% | 0.2% | 3.3% | 0.4% |
| speedtrap | 300 | 24,284,475 | 158.2 | 120.8 | 47,470 | 10,418 | 420 | 15% | 4% | 19.7% | 0.4% | 59.7% | 0.0% | 0.0% | 11.7% | 0.0% | 4.7% | 0.7% | 2.4% | 0.6% |
| nmap | 300 | 68,372,587 | 445.5 | 335.4 | 43,204 | 144,357 | 365 | 8% | 16% | 23.0% | 1.2% | 6.7% | 0.3% | 47.6% | 4.2% | 13.5% | 1.8% | 0.0% | 0.1% | 1.5% |
| minecraftds | 300 | 46,087,340 | 300.3 | 303.1 | 264,303 | 1,242 | 174 | 44% | 0% | 45.6% | 1.4% | 19.2% | 6.6% | 10.1% | 6.2% | 3.2% | 6.3% | 0.1% | 0.2% | 1.0% |
| traffic_escape | 300 | 53,868,566 | 351.0 | 334.5 | 73,921 | 8,123 | 657 | 12% | 1% | 13.3% | 2.8% | 18.3% | 11.3% | 28.8% | 5.3% | 11.3% | 5.9% | 1.9% | 0.5% | 0.5% |

The homebrew msModel column was taken with the old (semihosting) heap; the games' with the arena heap. Instruction counts are comparable across them; model ms are not (§6).

### 4.1 The bench games in detail

**mkds** (117.3M per frame; min 111.4M, 95th percentile 135.2M, max 136.8M: the first ~25 frames, START boost smoke, are about 135M, later frames about 114M)
- By CPU: inside ARM9 opcodes 16.7% (19.5M; 101.5 host per guest), inside ARM7 opcodes 3.3% (3.9M; 91.1), outside both 80.0% (93.8M).
- By function: 3D rasterizer 37.4% (43.9M = 892 per top-screen pixel; drawPolygon 31.3M, readTexture 8.0M, drawScanline1 2.1M); interpreters + run loop 20.7% (24.3M); 2D 14.3% (16.8M; drawExtended 5.5M, drawBgPixel 3.9M, drawObjects 3.9M); libgcc division 9.3% (11.0M: __udivsi3 6.6M from drawPolygon/interpolateColor, __udivmoddi4 3.1M from 3D clipping and the DivSqrt unit); 3D geometry 7.5% (8.7M); libc 3.8%; getFrame 2.4%; memory bus 1.5% (1.8M; ioWrite9<u32> 1.1M); SPU 1.3%; DMA 1.2%; scheduler 0.2% (0.27M); soft-float 0.2%; other 0.1%.
- 764.1 ms at CPI 2.58 (95th percentile 881.2 ms); cache model 676.1 ms (CPI 2.28; 394K I-cache and 483K D-cache read misses per frame): 45.8× / 40.6× the 16.7 ms frame.
- Picture: `build/speed-arm/runs/mkds/arm_f2459.png` (also arm_f2159.png): Mario in 7th place on Figure-8 Circuit, 3D track, stands and karts on top; bottom screen the 2D course map, the 8-racer list and time 0:06:146. Hash-identical to the PC build's `pc_f2459.ppm` run from boot.

**nsmb** (50.1M per frame; min 48.1M, 95th percentile 51.7M, max 53.6M: steady)
- By CPU: ARM9 opcodes 24.4% (12.2M; 91.8 per guest), ARM7 opcodes 6.4% (3.2M; 90.9), outside 69.2% (34.7M).
- By function: 2D 44.1% (22.1M = 225 per output pixel over both screens; drawExtended 7.9M, drawScanline 4.4M, drawText 4.3M, drawBgPixel 3.9M, drawObjects 1.5M); interpreters + run loop 33.3% (16.7M); getFrame 5.7% (2.85M); 3D rasterizer 4.8% (2.4M; the Mario model); libc 3.7%; SPU 2.8% (1.4M); 3D geometry 2.8% (1.4M); libgcc division 1.1%; memory bus 0.8%; DMA 0.5%; scheduler 0.3% (0.13M); other 0.2%.
- 326.7 ms at CPI 2.58 (95th percentile 337.0 ms); cache model 279.1 ms (CPI 2.20; 131K I-cache and 216K D-cache read misses per frame): 19.6× / 16.7×.
- Picture: `runs/nsmb/arm_f3699.png` (also arm_f3399.png): Mario in World 1-1 with coins, a Goomba and the hills, 6 coins and timer 387 on top; bottom screen W1-1, lives ×5, the level progress bar and score 00000600. Hash-identical to the PC build's dump.

**platinum** (71.3M per frame mean; even frames average 30.4M and odd frames 112.3M exactly alternating, because the overworld renders 3D at 30 fps; min 29.3M, 95th percentile 122.0M, max 133.8M)
- By CPU: ARM9 opcodes 27.8% (19.8M; 120.1 per guest), ARM7 opcodes 3.1% (2.2M; 91.7), outside 69.1% (49.3M).
- By function (means per DS frame): 3D rasterizer 30.1% (21.5M; drawPolygon 16.4M, readTexture 3.6M; 873 per pixel on rendered frames); interpreters + run loop 29.3% (20.9M); 2D 12.4% (8.8M); libgcc division 8.1% (5.8M; __udivsi3 3.7M, __udivmoddi4 1.5M); 3D geometry 4.9% (3.5M); libc 4.3%; getFrame 4.0%; memory bus 3.1% (2.2M, including about 0.96M of Memory::updateMap9/7: every VRAM bank change remaps all of 0x6000000-0x7000000, memory.cpp:423, 691-692); SPU 1.5%; soft-float 0.9% (__ieee754_sqrt 0.55M); DMA 0.7%; scheduler 0.4% (0.27M); other I/O 0.2%.
- 464.6 ms at CPI 2.58 mean (95th percentile 795.2 ms; even frames about 198 ms, odd about 732 ms, about 929 ms per 30 fps game frame); cache model 484.2 ms (CPI 2.69; 412K I-cache and 358K D-cache read misses per frame): 27.9× / 29.1×.
- Picture: `runs/platinum/arm_f19359.png` (also arm_f19059.png): the player in Twinleaf Town between the houses, with an NPC, trees and a pond; the bottom screen is the static Poké Ball background. Hash-identical to the PC build's dump from boot.

### 4.2 Homebrew in detail

- **rockwrestler**: interpreter + run loop 74.5%, memory bus 13.4%, 2D 5.5%, getFrame 4.2%, libc 1.4%, other I/O 0.7%. Both CPUs poll I/O in tight loops (ldrhOfip → ioRead9<u16>). Model CPI 1.68; 2,255 I-miss and 170,614 D-miss per frame. 26.3×.
- **jamclown**: 3D rasterizer 44.9%, software division 15.5%, 3D geometry 9.9%, interpreter 9.4%, 2D 9.2%. CPI 2.01. 33.9×.
- **delve**: interpreter 30.4%, 3D rasterizer 29.3%, division 15.1%, 2D 13.9%. CPI 2.48; 441,136 I-cache misses per frame. 32.3×.
- **spirits_ds**: 2D 61.1% (drawText 8.2M, drawBgPixel 5.9M, drawScanline 2.6M, drawObjects 1.3M; about 185 host instructions per output pixel), interpreter 21.3%, getFrame 9.6%. No 3D. 11.6×.
- **speedtrap**: 2D 59.7% (drawText 6.0M, drawScanline 3.8M, drawBgPixel 3.3M), interpreter 19.7%, getFrame 11.7%. No 3D. 9.5×.
- **nmap**: 3D rasterizer 47.6% (drawPolygon 22.5M, readTexture 6.0M, interpolateColor 3.2M), interpreter 23.0%, division 13.5% (__udivsi3 8.3M), soft-float 1.1% (__ieee754_sqrt). 26.7×.
- **minecraftds**: interpreter 45.6% (runCoreSingle 11.1M, ARM9 alone), 2D 19.2%, 3D rasterizer 10.1%. Frames range from 24.8M to 69.6M. 18.0×.
- **traffic_escape**: 3D rasterizer 28.8% (drawPolygon 11.2M), 2D 18.3%, interpreter 13.3%, 3D geometry 11.3%, division 11.3%. 21.1×.

All 8 ARM dumps are byte-identical to the PC build's.

## 5. Top functions and guest rates

**Games** (mean 79.6M per frame; host instructions per frame, share, model CPI, then mkds / nsmb / platinum):
1. Gpu3DRenderer::drawPolygon: 16.07M, 20.2%, CPI 1.94 (31.26 / 0.54 / 16.40M)
2. Interpreter::runCoreSingle<false,0> (ARM9 alone while the ARM7 is halted, core.cpp:354): 6.49M, 8.2% (7.33 / 5.12 / 7.02)
3. Gpu2D::drawExtended: 4.48M, 5.6%, CPI 1.46 (5.53 / 7.91 / 0.00)
4. Gpu3DRenderer::readTexture: 3.89M, 4.9% (8.03 / 0.05 / 3.58)
5. Gpu2D::drawBgPixel: 3.49M, 4.4% (3.94 / 3.87 / 2.65)
6. __udivsi3: 3.47M, 4.4% (6.56 / 0.13 / 3.72)
7. Interpreter::runCoreNds (both CPUs running): 3.27M, 4.1% (4.52 / 2.89 / 2.41)
8. Gpu2D::drawScanline: 2.90M, 3.6%
9. Gpu::getFrame: 2.85M, 3.6%, the same in every game (RGB6 to RGB8, about 29 per pixel)
10. Gpu2D::drawText<false>: 2.65M, 3.3% (0.69 / 4.27 / 2.98)
11. Gpu2D::drawObjects<false>: 2.20M, 2.8%
12. __udivmoddi4: 1.61M, 2.0%
13. Spu::runSample: 1.33M, 1.7%, CPI 4.30
14. memcpy: 1.28M, 1.6%, CPI 4.56
15. Interpreter::flushPipeline: 1.26M
16. Interpreter::ldrOfip: 1.19M
17. Interpreter::ldmiaW: 1.07M
18. Gpu3DRenderer::drawScanline1: 1.06M, CPI 5.73
19. runCoreSingle<true,1> (ARM7 alone while the ARM9 is halted): 0.97M
20. memmove: 0.97M
21. Gpu3D::addEntry: 0.92M
22. Gpu3D::runCommands: 0.91M

Where the division comes from (call sites counted in the ARM binary with objdump): `__udivsi3` has 68 call sites inlined into drawPolygon and 6 in interpolateColor, from interpolateLinear/LinRev, one divide per call (gpu_3d_renderer.cpp:367-386); interpolateColor calls it 3 times (:397-403). 64-bit `__aeabi_ldivmod/uldivmod` comes from Gpu3D::intersection (9 sites, clipping, gpu_3d.cpp:196), Gpu3D::processVertices (3, :375), DivSqrt::write* and drawPolygon (3). Soft-float `__ieee754_sqrt` comes from the SQRT unit (div_sqrt.cpp:104, 108) and the HLE BIOS (hle_bios.cpp:218).

**Homebrew** (mean 57.4M): drawPolygon 10.99M (19.1%, CPI 1.85); runCoreNds 4.76M (8.3%; about 60 host instructions per guest opcode before the handler: loop and scheduler compares, fetch/pipeline, a condition table and a pointer-to-member blx, interpreter.cpp:142-163, 194-221); __udivsi3 4.12M; runCoreSingle<false,0> 3.72M; drawText 3.41M; getFrame 2.85M; drawBgPixel 2.75M; drawScanline 2.57M; readTexture 1.88M; flushPipeline 1.36M.

**Host instructions per guest instruction inside the CPUs' own opcodes** (fetch, decode, execute plus their memory and I/O accesses), ARM9 / ARM7: mkds 101.5 / 91.1; nsmb 91.8 / 90.9; platinum 120.1 / 91.7. Homebrew: 73-130 (ARM9) and 76-118 (ARM7). These are shares from the split builds (which run 3.7-6.1% more instructions for their counters) applied to the plain build's total; the split builds' own in-bracket counts are an upper bound (105.3/93.6, 97.4/95.2 and 126.1/95.0).

All three games spend part of every frame in runCoreSingle<true,1>, the ARM7-only loop NooDS uses while the ARM9 is halted (core.cpp:350-354). Under NooDS's timing the ARM9 runs 133-193K instructions against about 1.12M ARM9 cycles per frame, so it is not CPU-bound in these scenes.

## 6. Checks and caveats

- ARM and PC frame dumps are byte-identical in all 11 scenes.
- Instruction counts are deterministic: the same scene in two builds with identical NooDS code differed by 60 instructions per frame (0.0001%, rockwrestler) and 4,088 (0.008%, traffic_escape).
- Cache-model ms depend on memory layout. Rebuilding rockwrestler with the arena heap moved its instructions by 0.05% (67.34M → 67.30M) but its model time from 286.5 to 334.5 ms (D-cache read misses 171K → 334K per frame). Compare model ms only within one build.
- CPI 2.58 was fitted to PocketSNES on a CX II; the model gives CPI 1.68-2.69 here. Expect real times between the two columns.
- No figure includes the LCD output (about 1.71 ms per shown 256×192 frame, docs/DESIGN.md §1.2). getFrame's RGB8 conversion (2.85M) is frontend work an Nspire frontend replaces.
- Memory: sizeof(Core) is 49.5 MB on ARM (74.7 MB on the 64-bit PC: Memory 68.9 MB, Gpu3DRenderer 4.93 MB), with the ROM on top (romInRam: 32 / 32 / 128 MB). NooDS as built cannot fit the calculator's heap. Save states are 5.5-6.0 MB.
- Audio is on (SPU 1.3-2.8%). romInRam=1 and saved states mean ROM-read stalls were never measured.
- NooDS save-type detection triggers only on a write command (cartridge.cpp:494-516). It chose 512 KB FLASH for MKDS and 64 KB EEPROM for NSMB (the database says 256 KB FLASH and 8 KB EEPROM); Platinum had only read its save chip by frame 19049, so its save size is -1 (none).
- Save states are not portable as-is: CartridgeNds::cmdMode (cartridge.h:31,96) and Gpu3D::state (gpu_3d.h:30) are enums written with sizeof, 4 bytes on x86-64 and 1 byte under arm-none-eabi's short enums. The loader converts them.
- The scenes come from fixed input scripts. To get other scenes, edit speed/games/*.keys and the frame numbers in speed/games.txt.

## 7. ROMs

### 7.1 The bench games (your own dumps, referenced by path only)

These are your own dumps of retail cartridges, read from `$NDSPIRE_GAMES`. They are never shipped, copied, uploaded, converted outside paths you pick, or committed.

| Path | Game | Header code | Size | Notes |
|---|---|---|---|---|
| `$NDSPIRE_GAMES/mkds.nds` | Mario Kart DS (USA, Australia) | AMCE | 32 MB (used 24.38 MiB) | DB save FLASH 256 KB (game_database.xml:4523-4526); secure area decrypted; ARM7 code at 0x02380000 |
| `$NDSPIRE_GAMES/nsmb.nds` | New Super Mario Bros. (USA, Australia) | A2DE | 32 MB (used 19.65 MiB) | DB save EEPROM 8 KB (:4637-4640); same |
| `$NDSPIRE_GAMES/platinum.nds` | Pokémon Platinum (USA) Rev 1 | CPUE | 128 MB (used 99.76 MiB) | DB save FLASH 512 KB (:10475-10478); same |

The held-out games (issue #14; `tools/speed/heldout.txt`), in the same folder. No speed change is chosen against them:
`tools/speed/heldout_check.sh` benches them, with the from-boot runs of `tools/speed/boot.txt`, before a speed change
is merged.

| Path | Game | Header code | Size | sha256 (first 16) |
|---|---|---|---|---|
| `$NDSPIRE_GAMES/cvdos.nds` | Castlevania: Dawn of Sorrow (USA) | ACVE | 64 MB | 3ddc8b0eac841b60 |
| `$NDSPIRE_GAMES/zeldaph.nds` | The Legend of Zelda: Phantom Hourglass (USA) | AZEE | 64 MB | 2dd43288c1b7b428 |
| `$NDSPIRE_GAMES/mph.nds` | Metroid Prime Hunters (USA) Rev 1 | AMHE | 64 MB | bcd9c2d408825589 |
| `$NDSPIRE_GAMES/sm64ds.nds` | Super Mario 64 DS (USA, Australia) Rev 1 | ASME | 16 MB | 14aa4cd7b7a63a1b |
| `$NDSPIRE_GAMES/acww.nds` | Animal Crossing: Wild World (USA) Rev 1 | ADME | 32 MB | b2b7031f1d08dd05 |

No save files were written next to the ROMs: saves would go to `base/saves`, and the harness exits with `_exit(0)`, skipping NooDS's save writing.

### 7.2 Freely published homebrew (`$NDSPIRE_TESTROMS/`)

Fetched 2026-11-07/08. Each download is unpacked in its own directory under `_dl/`; the top-level copies are byte-identical. Nothing from `_dl/` was run on the PC except inside the emulator. Full sha256 and notes: `$NDSPIRE_TESTROMS/SOURCES.txt`.

| File | sha256 (first 16) | Licence | Source | Exercises |
|---|---|---|---|---|
| rockwrestler.nds | f905e16510b00500 | none stated: treated as all rights reserved, local use only | https://raw.githubusercontent.com/RockPolish/rockwrestler/HEAD/rockwrestler.nds (repo HEAD b0067a06) | CPU, IPC, I/O polling; LCDC bitmap display |
| delve.nds | 4957cf1c4094c66f | MIT (code); CC0/PD music | https://github.com/pandymic/delve-nds/releases/download/v2.5.1/delve-v2.5.1.nds | isometric 3D world, 2D menus and sprites |
| jamclown.nds | 21c020cb71997de4 | MIT | https://github.com/lorenzolanglois/JamClown/releases/download/v1.0/jamclown.nds | touch game: 3D top, 2D bottom |
| spirits_ds.nds | 279e7d4888ca307c | CC BY-NC (repo 4.0, archive text 3.0 Unported) | https://github.com/knightfox75/spirits_ds/releases/download/20130716/Spirits_DS_20130716.7z | 2D platformer, no 3D |
| speedtrap.nds | 6519d2f9b847dd96 | CC BY-NC (same) | https://github.com/knightfox75/speed_trap/releases/download/20110213/speed_trap_20110213.7z | top-down 2D racer, NitroFS, no 3D |
| nmap.nds | b21f588910e3b8fb | CC0-1.0 | https://raw.githubusercontent.com/rmn20/NormalmappingDS/6fb2d425f505a546094576433a2ed24844ae7fb8/dist/nmap.nds | one mesh in 3 alpha-blended passes |
| minecraftds.nds | a8e0caa8f5536294 | GPL-3.0 | https://github.com/EMIX028/MinecraftDS/releases/download/v1.2.1-alpha/MinecraftDSv1.2.1a.nds | 3D voxel terrain |
| traffic_escape.nds | 3eea9b2aed4a689b | Apache-2.0 | https://github.com/Warioware64/Traffic-Escape-DS/releases/download/v1.2/Traffic_Escape_DS.nds | 3D textured cars + 2D UI |

Not used: devkitPro nds-examples v20181226 (https://github.com/devkitPro/nds-examples/releases/download/v20181226/nds-examples-20181226.tar.bz2; GitHub reports no licence). It is source only, and building it would mean running its Makefiles. Unpacked for reference in `_dl/nds-examples-20181226/x`. No commercial ROMs were fetched.

### 7.3 Other data files the plan uses

| File | Licence | Use |
|---|---|---|
| SeedlessDS `app/src/main/assets/game_database.xml` (1,344,907 B; 6,775 cartridges) | GPL-3.0, generated from melonDS's database (assets/licenses/melonDS-game-database.txt) | converted to gamedb.bin by `tools/gamedb.py` |
| SeedlessDS `app/src/main/assets/usrcheat.dat` (42,983,604 B) | AGPL-3.0 per assets/licenses/DeadSkullzJr-cheats.txt | converted to per-game .cht on the PC; never committed |
| SeedlessDS `nds_bios_arm7_replacement.bin` (16,384 B), `nds_bios_arm9_replacement.bin` (4,096 B) | BSD-2 (Exophase free BIOS, melonDS/freebios) | fallback BIOS |
