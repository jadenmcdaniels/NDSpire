# Slow stores and display capture: seven findings, with everything needed to build them

Base: ccf98d0 (main + PR #54). All file:line references are to that commit. Times are the bench's cache model at 396 MHz, in ms a frame.

**Words used for evidence.** MEASURED = timed in the model. COUNTED = from a counter or a profile. ESTIMATED = reasoned.

| # | Finding | What it gives | State |
|---|---|---|---|
| 1 | Display capture writes each pixel through `Memory::write` | zeldaph -15.6 to -16.2 ms, MEASURED. The 2D prototype ([`2d.md`](2d.md), version p9) already has most of it | built, tested |
| 2 | ARM9 stores to the 2D registers and the palettes take the general C path | acww -6.5 to -6.7 ms, and still -5.8 on top of p9, MEASURED | built, tested |
| 3 | A variable beside code makes each store walk the page's block list | delve -11.2 ms (final version; -9.7 to -10.0 before), traffic_escape -1.0, MEASURED. Homebrew only, as far as seen | built, tested |
| 4 | RAM stores are slow because another 4 KB page of the same 16 KB is watched | nsmb-map -1.5 to -1.7, nsmb-intro -1.5 to -1.9, MEASURED | built, tested |
| 5 | DMA between memories goes word by word through `Memory::read` / `write` | speedtrap -1.66, cvdos -1.53, spirits_ds -0.75, mkds -0.45, nsmb -0.20 on top of the others, MEASURED | built, exact in 11 scenes |
| 6 | ARM7 stores to its own WRAM are refused a thunk at a block's end | 0.1 to 0.8 ms on sm64ds, ESTIMATED | not built |
| 7 | The thunk table has 1,024 places, and findings 2 and 4 can fill it | no gain of its own; without the rule in section 7, findings 2 and 4 can cost other games speed | built, partly tested |

Findings 1 to 4 and 7 were built as one change. Section 8.5 says what is **not** tested. The code is not in the repository; raw log: [`raw/stores-capture.md`](raw/stores-capture.md).

---

## 0. Background shared by findings 2, 3, 4, 6 and 7

### 0.1 The path of a slow ARM9 store today

1. Translated code calls the memory stub: `bl stub9_st32 / st16 / st8` ([`src/core/jit/jit_stubs.S:403`], macro WRITE9). It looks up the 16 KB page in `st->tlb`. Bit 1 of the entry set means "stores are slow".
2. `stub_mem_slow` ([`jit_stubs.S:558`]) saves the budget, the site and the flags, and calls C.
3. `jit_c_mem` ([`src/core/jit/jit.c:1624`]), `jit_sync_site` ([`jit.c:1252`]), `jit_mem_access` ([`jit.c:1209`]), `jit_sync_out` ([`jit.c:1200`]: writes `Core::globalCycles`, the CPSR and next_pc).
4. `jit_g_write` ([`src/core/cpu/interp_glue.cpp:1753`], body [`interp_glue.cpp:1732`]). For I/O it first tries `jit_io_write` ([`interp_glue.cpp:1461`]), a short list of registers. Otherwise `interp_g_write` ([`interp_glue.cpp:1063`]).
5. `Memory::write` ([`src/noods/core/memory/memory.h:256`]). For palettes, VRAM and OAM it calls `Memory::onVideoWrite` ([`memory.cpp:86`]). Then it uses the 4 KB write map, or `writeFallback` ([`memory.cpp:920`]), which goes to `ioWrite9` ([`memory.cpp:1571`]) for registers.
6. Back in `jit_c_mem`: `jit_after_slow` ([`jit.c:1286`]).

**What one costs** (whole-patch gain divided by the stores that left the path, so it is the difference to the served store):

| Kind | Scene | Host instructions | Cycles |
|---|---|---|---|
| RAM store in a loop, caches warm | nsmb-map | 221 | about 520 |
| RAM store | nsmb-intro | 210 | about 580 |
| Register or palette store, code cold | acww | 287 | about 1,900 |
| Store that walks a block list | delve | about 3,000 in the walk alone | about 7,200 |

### 0.2 What a thunk is

- A thunk is a few generated words for one call site. The site's `bl stub` is patched to `bl thunk`.
- A thunk checks the address, does the work or calls a C function through `stub_io` ([`jit_stubs.S:595`]), and otherwise jumps to the stub the site called before.
- `jit_thunk_try` ([`jit.c:1433`]) makes them. For the ARM9 it is only called when the direct I/O path served the access, so RAM, 2D registers and palettes never get one.
- A site tries once: bit 0 of `jit_sitec.tk` ([`jit_int.h:105`]).

### 0.3 Which program each number is from

| Name here | What it is | Timed |
|---|---|---|
| P | the first prototype | layout 0, all 26 scenes, whole windows |
| F1 | P with faults A, B, C fixed | layout 1, 7 scenes, whole windows |
| F2 | F1 + the 8th-store rule (section 7) | layout 0: zeldaph, delve, acww, nsmb-map; layout 1: zeldaph, delve, acww; whole windows |
| **F3** | F2 + a simpler pipeline test in finding 3: the final version | layout 0, 13 scenes, whole windows (a later run) |
| DMA | F3 + finding 5 | layout 0, 6 scenes, whole windows (the same) |

All were built with the audit switch `PGO_KEEP=1` (unchanged functions keep their profile). The bases were built the same way, and my layout-0 base is byte for byte the audit's. **No run with a single idea switched on was finished.** Where I say "this idea alone", I say why the scene shows only that idea.

---

## 1. Display capture in runs

Issue: [#76] (2.2).

### 1.1 What is wrong today
- `Gpu::scanline256Full` calls `Gpu::scanline256Capture` for every line of a capture ([`src/noods/core/gpu/gpu.cpp:638`], function at [`gpu.cpp:515`]).
- Each pixel is its own `Memory::write<uint16_t>` ([`gpu.cpp:532`] for source A; source B and blending also read each pixel with `Memory::read`).
- Each of those writes calls `onVideoWrite`, looks up the map, tests the page's watch byte and stores two bytes: 86 host instructions a pixel, COUNTED.
- zeldaph captures 192 lines of 256 pixels in every frame: 49,152 writes, 18.7 ms a frame.
- Other bench windows capture nothing (nsmb-boot: 80 lines once). It matters for games that show 3D on both screens.

### 1.2 Numbers (zeldaph, whole windows)

| Layout | Base | New | Change |
|---|---|---|---|
| 0, P | 109.797 | 94.061 | -15.736 |
| 0, F2 | 109.797 | 94.174 | -15.623 |
| 0, F3 | 109.797 | 94.234 | -15.563 |
| 1, F1 | 110.664 | 94.443 | -16.221 |
| 1, F2 | 110.664 | 94.728 | -15.935 |

- Whole patch, but in this scene it is this idea alone: -15.61 of P's -15.74 ms lies in the five capture functions.
- **Overlap with the 2D patch's capture kernel.** First 100 frames, layout 0: base 116.023, p9 alone 101.840, p9 + this patch 101.523. On top of p9 this idea is worth only **-0.32 ms**. Do not add the two gains.

### 1.3 How to build it
New method `Gpu::captureLine()` in a new file (`src/core/jit/gpu_capture.cpp`), declared beside `scanline256Capture` ([`gpu.h:242`]) and called at [`gpu.cpp:638`] in its place. Keep `scanline256Capture` as the old path.

1. Decode DISPCAPCNT. Size code = bits 20-21: 0 is 128 x 128, else 256 wide and 64 x code high. Mode = bits 29-30: 0 source A, 1 source B, 2 and 3 blended. Bank base = 0x06800000 + bits 16-17 x 0x20000.
2. Write offset = `(cnt & 0x000C0000) >> 3` + line x width x 2. Read offset = `(cnt & 0x0C000000) >> 11` + the same. Both wrap with `& 0x1FFFF`.
3. Offsets are multiples of the line's bytes (256 or 512), so a line never crosses a 4 KB page. One lookup in `writeMap9A` gives the destination; for modes 1 to 3 one in `readMap9A` gives source B.
4. **Leave to the old path** when any of these holds:
   - the store log is on (`blkLog`);
   - mode is not 0, and source B's page is unmapped or bit 25 (display FIFO) is set;
   - the destination page is watched (`blkCodePages` byte not 0);
   - the destination is unmapped, and mode is not 0 or `vramMapCount(base)` is not 0.
5. Destination unmapped, mode 0, no bank there: store nothing, go to step 9.
6. Take the source pointer (bit 24: `gpu3DRenderer.getLine(line)`, else `gpu2D[0].getRawLine()`) before drawing due lines, as the original does. Then, if `g2dDue` is set, call `onVideoWrite(0, base)` once. Once is enough: nothing makes a line due inside this loop.
7. Source A: colour = `(p & 0x3E) >> 1 | (p & 0xF80) >> 2 | (p & 0x3E000) >> 3 | 0x8000`. Store two pixels a word, the first in the low half.
8. Source B: copy halfwords upwards (source and destination may be the same line). Blended: eva = min(bits 0-4, 16), evb = min(bits 8-12, 16); each channel min((a x eva + b x evb) >> 4, 31); bit 15 set.
9. If line + 1 = height: `displayCapture = false`, clear bit 31.

`vramWriteGen` needs no change: it counts only addresses below 0x06800000 ([`memory.cpp:88`]).

Room left: my source A loop is C, 11 instructions a pixel. p9's `g2d_cap555_arm` is an assembler kernel for the same job; use that one.

### 1.4 Faults found
None.

### 1.5 Test
New suite `tests/suites/capture` (PC and ARM): 24,000 random lines. It runs both functions from the same state and compares all of VRAM, the DTCM, DISPCAPCNT and the end flag. It varies the mode, size, offsets, bank mappings, watched pages and a DTCM laid over a bank. Result: 17,690 lines in runs, 0 differ. Two deliberate mistakes were both caught.

### 1.6 With the 2D patch (p9)
Both patches define `Gpu::captureLine`. Keep one: my conditions and modes, p9's kernel for source A, and `g2dFlushWrite(core, false, base)` in place of `onVideoWrite`. That is how the merged prototype does it.

---

## 2. Stores to the 2D registers and the palettes

Issue: [#77] (2.3).

### 2.1 What is wrong today
- Path as in 0.1. `jit_io_write` does not know these registers, so they go through `ioWrite9`'s switch over all ARM9 registers (engine A [`memory.cpp:1580-1618`], engine B [`memory.cpp:1804-1839`]) to the `Gpu2D::write...` functions ([`gpu_2d.cpp:1163-1325`]).
- Palettes go to `writeFallback` ([`memory.cpp:932`]) and `palShadowUpdate` ([`memory.h:118`]).
- COUNTED stores a frame:

| Scene | 2D registers | Palettes |
|---|---|---|
| acww | 861 | 386 |
| mkds, speedtrap, spirits_ds | 12 each | 0 |
| delve | 10 | 0 |
| nsmb, nsmb-intro, nsmb-intro2, mkds-menu-L3 | 9 each | 0 |

nsmb also writes 48 palette words a frame. They do not show among its single stores, so I take them to be block stores (STM), which this idea does not cover.

### 2.2 Numbers (acww, whole windows)

| Layout | Base | New | Change |
|---|---|---|---|
| 0, P | 66.319 | 59.858 | -6.461 |
| 0, F2 | 66.319 | 59.720 | -6.599 |
| 0, F3 | 66.319 | 59.906 | -6.413 |
| 1, F1 | 66.751 | 60.038 | -6.713 |
| 1, F2 | 66.751 | 60.015 | -6.736 |

- Whole patch. 1,247 of the 1,339 stores a frame that left the slow path are this idea's; the other 92 are finding 4's.
- **Additive to the 2D patch.** First 150 frames, layout 0: base 66.022, p9 47.610, p9 + this patch 41.789: **-5.82 ms on top of p9**.
- The other scenes in the table above stay inside their noise bands.

### 2.3 How to build it

**a. Where thunks are tried.** In `jit_c_mem`, after `jit_mem_access`: if the site has not tried and the access is a store, call the old `jit_thunk_try` when the direct path served it or the CPU is the ARM7, else a new function `jit_st9_try(st, site, addr, kind)`. Keep it out of line in a cold section: `jit_c_mem` must keep its size (1,096 bytes), because the hot code after it is placed.

**b. `jit_st9_try`, in order:**
1. Count the site's visits; go on only at the 8th (section 7). Then set the "tried" bit.
2. Refuse when: not a plain store; `noexit`; `jit_iod` off; a flush is pending; the table is three quarters full.
3. Registers: top byte 4, word or halfword, aligned, offset (with bit 12 cleared) in 0x00-0x03, 0x08-0x57 or 0x6C-0x6F, and `jit_io_thunk_ok`.
4. Palettes: address 0x05000000-0x05000FFF, word or halfword, aligned, page unmapped in both maps.
5. The site's word must be the `bl` to the stub expected for it: `stub[JS_MEM + kind]`, or `stub[JS_STREG + n - 4]` when the value is in host register n (`tk >> 2`). Otherwise give up.
6. Reserve room, emit, patch the site, enter it in the table: type 0 for registers, a new type 2 for palettes.

**c. The two families**, made with the existing `jit_emit_fthunk` ([`jit_emit.c:1589`]), class 0 (`stub_io`: nothing here can schedule an event):

| | base | lo | n | mask | runs {start, bytes} |
|---|---|---|---|---|---|
| Registers | 0x04000000 | 0 or 0x1000 (the engine) | 0x70 | 3 word, 1 halfword | {0x00, 4} {0x08, 0x50} {0x6C, 4} |
| Palettes | 0x05000000 | 0 | **0x1000** | 3 word, 1 halfword | none |

`stub_io` writes `globalCycles` and keeps the flags and the budget. The address arrives in `st->jit_arg`.

**d. The register functions.** Engine = address bit 12. A halfword `v` at offset r calls the engine's own writer, with mask 0xFFFF unless noted:

| Offset | Writer |
|---|---|
| 0x00 / 0x02 | `writeDispCnt`; the high half with mask 0xFFFF0000 and v << 16 |
| 0x08-0x0E | `writeBgCnt(0-3)` |
| 0x10-0x1E | `writeBgHOfs(k)` / `writeBgVOfs(k)`, k = (r >> 2) & 3 |
| 0x20-0x26, 0x30-0x36 | `writeBgPA / PB / PC / PD(r >> 4)` |
| 0x28-0x2E, 0x38-0x3E | `writeBgX / writeBgY(r >> 4)`; high halves as for DISPCNT |
| 0x40, 0x42 / 0x44, 0x46 | `writeWinH(0, 1)` / `writeWinV(0, 1)` |
| 0x48 / 0x4A / 0x4C | `writeWinIn` / `writeWinOut` / `writeMosaic` |
| 0x50 / 0x52 / 0x54 | `writeBldCnt` / `writeBldAlpha` / `writeBldY` (low byte only) |
| 0x6C | `writeMasterBright` |
| 0x4E, 0x56, 0x6E | nothing |

A word is one call with a full mask at 0x00, 0x28, 0x2C, 0x38 and 0x3C (the BGX/BGY writers reload an internal register at each call). At 0x54 only the byte counts. Everywhere else: low half, then high half. The writers draw due lines themselves (`G2D_REG`, [`gpu_2d.cpp:27`]).

**e. The palette function**, a halfword at a time, offset = address & 0x7FE: the same value: return. Else draw the due lines (`g2dFlushAll(core, G2D_FL_PAL)` if `g2dDue`), store, `palShadowUpdate(offset)`.

**f. Keeping thunks valid.** In `jit_thunks_check` ([`jit.c:1360`]), type 2 stays only while the write map has nothing at the thunk's page.

**Left to the old path:** bytes, misaligned addresses, the offsets between the runs, the other engine than the site's first, palette mirrors from 0x05001000 up, block stores.

### 2.4 Fault C (fixed)
- The prototype's palette family covered all 16 MB of 0x05xxxxxx, while `jit_thunks_check` looks at one 4 KB page. A DTCM moved over a later palette mirror was not noticed, and stores went to the palette instead of the DTCM.
- Shown with `io_st9()`: DTCM at 0x05004000, 586 differences. With n = 0x1000: 0.

### 2.5 Test
See `io_st9()` in 8.1.

### 2.6 With the 2D patch (p9)
p9 replaces the hook in `Memory::write` by `g2dVideoWrite(core, address, value, how)`, which draws fewer lines. The palette function must then call `g2dVideoWrite(core, 0x05000000 + offset, v, 2)` instead of `g2dFlushAll`, or p9's backdrop case is lost for acww. The register functions need no change.

---

## 3. Remembering "no block lies here"

Issue: [#69] (1.14).

### 3.1 What is wrong today
- A store into a 4 KB page with decoded code goes from `Memory::write` ([`memory.h:271`]) to `blk_on_code_write` ([`interp_glue.cpp:911`]) and `interp_code_write` ([`src/core/cpu/interp.c:850`]).
- Code is watched in 32-byte pieces (`gmask`). If the piece is marked, `interp_invalidate_range` ([`interp.c:819`]) walks **every** block of the page and rebuilds the mask.
- A variable in the same 32 bytes as code causes that walk at each store that changes it, and the walk finds nothing.
- COUNTED: delve 560 such stores a frame, 20 blocks a walk in ITCM and 29 in shared WRAM, about 3,000 instructions each. traffic_escape 21 a frame, 21 blocks a walk.
- Both are homebrew, and the stores go to ITCM (delve: a few to shared WRAM). Of the 15 scenes I counted, no other one walked a list even once; nor did the boot of Resident Evil: Deadly Silence. So expect nothing from this in commercial games.

### 3.2 Numbers (whole windows)

| Scene, layout | Base | New | Change |
|---|---|---|---|
| delve 0, P | 76.629 | 66.620 | -10.009 |
| delve 0, F2 | 76.629 | 66.707 | -9.921 |
| **delve 0, F3** | 76.629 | 65.399 | **-11.230** |
| delve 1, F1 | 76.523 | 66.715 | -9.808 |
| delve 1, F2 | 76.523 | 66.774 | -9.749 |
| traffic_escape 0, P | 14.424 | 13.452 | -0.972 |
| traffic_escape 0, F3 | 14.424 | 13.416 | -1.008 |

- Whole patch, but practically this idea alone: `interp_code_write` falls by 10.2 ms in delve; the only other stores the patch serves there are about 10 register stores a frame.
- F3's simpler test removes `cs_pipe` and `interp_host` (0.74 ms in P's delve). Timed: another -1.31 ms on delve against F2.
- Left in delve for these 560 stores: about 4.5 ms a frame (P; `interp_code_store` 1.5, `jit_c_mem` 0.9, `interp_g_write` 0.7, the rest small). A check of the same table in assembler could take most of it; ESTIMATED, not tried.

### 3.3 How to build it
New function `interp_code_store(ctx, h, size, value)` (`src/core/jit/code_store.c`), called by `blk_on_code_write` instead of `interp_code_write`, which stays as the old path.

**The table.** 64 entries of 16 bytes, pointer `cs_tab` at the end of `interp_ctx_t`, allocated at the first answer, freed in `blk_detach` ([`interp_glue.cpp:2574`]). If allocation fails, everything still works.

- `at` = the store's offset in the `Memory` object (`h - membase`).
- Key = `at << 2 | size >> 1`. Index = `(at >> 1) & 63`.
- Two generations: ARM9 `blocks_decoded` + `ctx->cs_gen`, and ARM7 `blocks_decoded`.

**The steps:**
1. The bytes keep their value: return.
2. Key and both generations match, and the store is near neither CPU's pipeline: return. The answer holds.
3. Otherwise note both `invalidated_blocks` counters and call `interp_code_write`.
4. Remember the answer only if a walk was made (the piece's bit is still set in either CPU's `gmask`) and no block was dropped.

**"Near the pipeline".** NooDS runs the two words a CPU has already fetched even if memory changes, and `interp_maybe_snapshot` ([`interp.c:798`]) keeps them. The test for each CPU is `((next_pc - at + 7) & 0xFFF) < 11`. The pipeline has at most 8 bytes and the store at most 4, so they overlap only if next_pc - at is between -7 and 3. Comparing the place inside a 4 KB page is enough, because every map entry is one whole page of `Memory`. A "no" is exact; a false "maybe" (11 of 4,096 places) only takes the old path.

**When an answer ends.** Only when a block's bytes can grow:
- a decode by either CPU ([`interp.c:691`], the only place a block becomes valid, [`interp.c:678`]);
- a template (fault A below).

Dropping blocks, flushes, map changes and state loads cannot make "no block here" false: the key is a place in memory, not a guest address.

### 3.4 Faults A and B (both fixed)
- **A.** `jit_tpl_emit` ([`src/core/jit/jit_tpl.c:90-92`]) makes a block watch its whole SDK routine at *translation*, without a decode. An older answer then hid a store into that routine, and the native version went on running for changed code. Shown with `answers()`: the template stayed in 19 of 231 cases; the existing suites did not notice. Fix: `st->ctx->cs_gen++` there. Then 0 of 231.
- **B.** The table was a static variable, so it outlived its context. A second core or the next game could meet the same place with equal counters. Found by reading, not shown. Fix: the table belongs to the context.

### 3.5 Test
`answers()` and `beside()` in 8.1.

### 3.6 Dependencies
None on the other findings. It works in the interpreter too.

---

## 4. RAM stores beside code

Issue: [#68] (1.13).

### 4.1 What is wrong today
- A TLB entry covers 16 KB. `tlb_compute` ([`interp_glue.cpp:578`], test at [`interp_glue.cpp:590`]) makes it write-slow when **any** of its four 4 KB pages holds decoded code or a cached display list.
- Stores to the other three pages take the whole path of 0.1. At its end `Memory::write` finds the page unwatched and just stores.
- COUNTED a frame: nsmb-map 1,215; nsmb-intro 1,218; nsmb-intro2 196; acww 92; plat-walk-long 58; platinum 39; nsmb 21; the boot of Resident Evil: Deadly Silence 18.
- [`docs/experiments/EXP-0005-stage2-fixup.md:93-110`] measured such a filter and dropped it: 21 stores a frame on NSMB, 0 on MKDS and Platinum. Those windows did not include nsmb-map or nsmb-intro.

### 4.2 Numbers (whole windows)

| Scene, layout | Base | New | Change |
|---|---|---|---|
| nsmb-map 0, P | 74.087 | 72.490 | -1.597 |
| nsmb-map 0, F2 | 74.087 | 72.591 | -1.496 |
| nsmb-map 1, F1 | 74.218 | 72.560 | -1.658 |
| nsmb-map 0, F3 | 74.087 | 72.581 | -1.506 |
| nsmb-intro 0, P | 76.924 | 75.134 | -1.790 |
| nsmb-intro 1, F1 | 76.911 | 75.023 | -1.888 |
| nsmb-intro 0, F3 | 76.924 | 75.408 | -1.515 |
| nsmb-intro2 0, P | 42.414 | 42.201 | -0.213 (band 0.190) |
| nsmb 0, P / 1, F1 | 22.303 / 22.347 | 22.196 / 22.216 | -0.106 / -0.131 (band 0.156) |

Whole patch. nsmb-map has no other store the patch serves, so there it is this idea alone; nsmb-intro has 9 register stores a frame besides. Platinum is inside its band (P: -0.037, plat-walk-long -0.062; F3: +0.047, +0.024).

### 4.3 How to build it

**The thunk** (made by `jit_st9_try` of 2.3, top byte below 4). Make it when the TLB entry is read-fast and write-slow, and the store's own 4 KB page is mapped and unwatched. If this very store found the page write-fast, clear the "tried" bit and return. Its words:
1. `mov r1, rN` when the value is in a pinned register.
2. r2 = the site's pending cycles - 1 (`mvn r2, #0` for 0 pending; refuse more than 16 bits).
3. `ldr pc, [pc, #-4]` and the address of the shared routine for the width.

Enter it as type 1: it checks its page itself at every store, so a map change need not undo it.

**The shared routine** (`src/core/jit/cs9_arm.S`, one each for word, halfword, byte). In: r0 address, r1 value, r2 as above, r11 CPU state, r12 the slice's budget, lr the site. It must keep the flags, r4-r12 and lr, and r0 and r1 for the old path.
1. Push r4-r7, read the CPSR.
2. Address at or above 0x04000000: old path.
3. Load `tlb[address >> 14]`. Write-fast now (bit 1 clear): store at (entry & ~7) + the aligned address and return. This writes no time, just as a fast store in translated code.
4. Read-slow too (bit 0 set: unfilled, or no host range): old path, which fills it.
5. Load the write map's page for address >> 12; 0: old path.
6. Load the watch byte `codepages[(page - membase) >> 12]`; not 0: old path.
7. Store at page + (address & 0xFFF, aligned down to the width).
8. `*gcycles = jit_lim - r12 + r2`: the access's start time, as `jit_sync_out` writes it. r12 is **not** changed: the block charges the instruction's cycles itself.
9. Restore the flags and registers, return to lr.

Old path: load the CPU's own memory stub for the width, restore everything, jump there.

`jit_offsets.c` needs offsets for `wmap`, `membase`, `codepages` and the three stubs.

**Why it is exact.** Below 0x04000000 the write map points only into RAM, shared WRAM, ITCM and DTCM, all whole pages of `Memory` ([`memory.cpp:222`] on). The watch byte is read at every store, so pages watched later, remaps and DMA need nothing. For an unwatched page the C path makes no pipeline check either.

### 4.4 Faults found
None in the routine. This idea makes most of the new thunks; see section 7.

### 4.5 Test
`io_st9()`: 3,484 of 3,484 eligible stores served, 0 differences.

### 4.6 Dependencies
Shares `jit_st9_try` with finding 2 and needs section 7's rule.

---

## 5. DMA between memories, word by word

Issue: [#65] (1.10).

### 5.1 What is wrong today
- `Dma::transfer` ([`src/noods/core/memory/dma.cpp:130`]) moves each unit with one `Memory::read` and one `Memory::write` (loops at [`dma.cpp:143`] and [`dma.cpp:168`]). Only GXFIFO DMA has a fast path (`gxFifoFast`, [`dma.cpp:73`]).
- COUNTED cost of the functions involved (`Dma::transfer`, `Memory::write`, `writeFallback`, `onVideoWrite`), base, ms a frame. CPU stores use some of them too, so these are upper bounds:

| speedtrap | cvdos | nsmb-intro | spirits_ds | mkds | nsmb | nsmb-map | mkds-menu-L3 |
|---|---|---|---|---|---|---|---|
| 1.85 | 1.72 | 0.92 | 0.84 | 0.70 | 0.63 | 0.41 | about 0.4 |

- COUNTED units a frame: RAM to OAM 512 words (nsmb, mkds) or 1,024 halfwords (speedtrap, spirits_ds). RAM to VRAM 2,220 words (speedtrap), 1,562 words + 2,048 halfwords (cvdos). DMAFILL to RAM 339 words (mkds).
- `EXP-0038`, steps 2 and 3, left the RAM to OAM run out as below 1%.

### 5.2 Numbers
MEASURED, layout 0, whole windows, program DMA against F3:

| speedtrap | cvdos | spirits_ds | mkds | plat-bag | nsmb |
|---:|---:|---:|---:|---:|---:|
| 36.052 -> 34.391 (**-1.66**) | 37.566 -> 36.041 (**-1.53**) | 12.082 -> 11.332 (**-0.75**) | 76.464 -> 76.019 (**-0.45**) | 7.861 (-0.21 against the base) | 22.215 -> 22.014 (**-0.20**) |

Exact: every picture, all sound and the save state at the end are the base program's in 11 scenes (cvdos, mkds, nsmb, plat-bag, acww, platinum 69-70 frames; jamclown, minecraftds 460; delve 1,060; spirits_ds 1,460; speedtrap 2,460).

**A second version exists** in [`sound-dma-events.md`](sound-dma-events.md), section 5 (`Dma::blockRun`): the same idea, -1.73 on speedtrap. Build one of the two. Recommended: `blockRun`'s shape (it returns how many units it moved and the old loop finishes, which is the easier one to prove right) with this version's palette case.

### 5.3 How to build it
New `Dma::runFast(...)`, called where `transfer` calls `gxFifoFast` ([`dma.cpp:140`]). It hands destinations in 0x04xxxxxx on to `gxFifoFast`.

1. **Refuse** (the old loop runs): mode 7; destination not going up (control 0 or 3 only); source neither going up (0) nor fixed (2); misaligned; GBA or DSi mode; store log on; under 16 bytes; past the maps' end; destination not in 0x02, 0x03, 0x06, or for the ARM9 0x05 or 0x07.
2. Use the maps DMA uses: `readMap9B` / `writeMap9B`, or the ARM7's.
3. Go in pieces that stay inside one 4 KB page of both source and destination.
4. A fixed source is read once into a 64-byte pattern. It may be mapped memory or an ARM9 DMAFILL register.
5. For each piece:
   - **RAM, WRAM, VRAM:** copy if both sides are mapped, the destination page is unwatched and the two do not overlap. For VRAM call `onVideoWrite` once first.
   - **Palettes:** halfword by halfword, only the ones that change: due lines, store, `palShadowUpdate`.
   - **OAM:** at most one engine's 1 KB at a time. If anything differs: due lines, copy, `oamGen[engine]++`.
   - **Anything else:** word by word as today. A fixed source that the piece would overwrite goes word by word to the end.
6. Write the advanced addresses back and return true. The repeat, end and interrupt code after it stays as it is.

The maps cannot change inside a run, because no destination it takes is a register.

### 5.4 Faults
None known. The random suite of 5.5 is not written; the other version passed 21 scenes with a fault in it (source control 3), so scenes alone are not enough.

### 5.5 Test
- A new random suite against the old loop, two cores from the same state: every source and destination pair, fixed and rising, overlaps both ways, page edges, watched pages, unmapped pages, palettes with equal values, 2D lines due.
- Then suite `gx_dma`, and 8.2.

### 5.6 Dependencies
Independent of the others. `dma.cpp` has a profile: retrain it. With p9, call its per-engine rules once a piece: if the engine's lines wait or its last frame may be reused, compare the piece, and draw and count only if it differs. p9's hook costs more a store than `onVideoWrite`, so this finding is worth more with p9.

---

## 6. ARM7 stores to its own WRAM at a block's end

Issue: [#86] (2.12).

### 6.1 What is wrong today
- The ARM7 has a thunk for stores beside code in its own WRAM (`jit_cwthunk_try`, [`jit.c:1397`]; `stub7_cw*`, [`jit_stubs.S:637`]; block stores `jit_cwblk_try`, [`jit.c:1483`], and `stub7_cwblk`, [`jit_stubs.S:685`]).
- Both refuse a site whose next two instructions are not in its block: `!(s->tk & 2)` at [`jit.c:1401`] and [`jit.c:1488`]. That is every store among a block's last two instructions.
- The reason is the pipeline. A direct store skips the snapshot, and only decoded words are sure to be marked as code.
- COUNTED: sm64ds 84 refused single stores a frame, 99% for this reason, all in unwatched 4 KB pages. cvdos 19 a frame, nearly all in watched pages. None within 256 bytes of code.
- With block stores, the slow ARM7 WRAM stores are 194 a frame on sm64ds, 122 on cvdos, 42 on speedtrap, 21 on spirits_ds.

### 6.2 Numbers
Not built. ESTIMATED: 0.1 to 0.4 ms on sm64ds for single stores, perhaps 0.8 with block stores. sm64ds moves by 2.9 ms between layouts, so judge it by instructions.

### 6.3 How to build it
- **Unwatched 4 KB page (sm64ds):** use finding 4's routine with the ARM7's stubs. No pipeline test is needed, because the C path makes none for such a page. In `jit_c_mem`, send ARM7 stores without `tk` bit 1 to `jit_st9_try` too.
- **Watched page (cvdos):** drop the refusal and test the address. next_pc is the site's pc + 4 (ARM) or + 2 (Thumb), known when the thunk is made. Go to the old path if `((next_pc - address + 7) & 0xFFF) < 11`, for a block store `< bytes + 7`. Then test as today: same TLB entry, no code in the 256 bytes. r0 to r3 are taken, so pass next_pc in a state field such as `st->jit_arg` (first check that nothing needs it there).
- Keep `jit_tlb_in_wram7` for the watched case: it is why the ARM9's pipeline cannot be there.

### 6.4 to 6.6
No prototype, so no faults known. Test with `beside()` extended by ARM7 stores at a block's last two places, and `jit_mem`. It needs finding 4's routine.

---

## 7. The thunk table's limit of 1,024

Issues: [#68] (1.13), [#77] (2.3).

### 7.1 What is wrong
- `JIT_THK_N` is 1,024 places a CPU ([`jit_int.h:128`]). When they are used up, no site gets a thunk any more, of **any** kind: GXFIFO, IME, DMA ([`jit.c:1402`], [`jit.c:1441`], [`jit.c:1488`], [`jit.c:1524`]).
- Today's code stays below it. The prototype did not leave much room: in nsmb-boot (1,200 frames) 951 places were in use at once.
- Thunks made by the end of the scene, base and prototype: nsmb-boot 410 and 973; nsmb-intro 381 and 583; nsmb-intro2 320 and 495; acww 493 and 649; delve 648 and 744.

### 7.2 The 8th-store rule
Most sites with an eligible slow store run a few times and never again. COUNTED:

| Session from power-on | Eligible sites | With 8 or more stores | Stores at all the others |
|---|---|---|---|
| nsmb-boot, 1,200 frames | 571 | 185 | 614 of 193,044 |
| nsmb-intro, 1,600 frames | 575 | 227 | 445 of 668,905 |
| acww, 1,300 frames | 983 | 319 | 1,243 of 1,158,651 |

So a thunk at a site's 8th slow store loses almost nothing. nsmb-boot then makes 589 thunks instead of 978, with the same pictures and sound.

### 7.3 How to build it
- 256 byte counters at the end of `struct jit_cpu`, index = (site address >> 2) & 255. In `jit_st9_try`: add one; unless the count is a multiple of 8, return before setting the "tried" bit. Two sites sharing a counter only get their thunk earlier.
- The new kinds stop at three quarters of the table (768).
- If it is still too small, 2,048 places cost 16 KB more a CPU. The walk over the table at map changes ran 1 to 4 times in the ten scenes I looked at, so its length does not matter there.

### 7.4 What is not known
I saw no refusal for a full table in nsmb-boot, and no longer session was counted. I do not know how close the base comes in hours of play.

---

## 8. Tests, order, build

### 8.1 The tests written with the prototype

| Test | Where | What it does | Result |
|---|---|---|---|
| `capture` | `tests/suites/capture` | see 1.5 | 0 of 24,000 differ, PC and ARM |
| `answers()` | `tests/suites/jit_tpl/jit_tpl.c` | A word of an SDK routine is changed and restored (answers kept), translations dropped, the template made without a decode, the word changed again: the template must go | without the fix kept 19 of 231, with it 0 |
| `io_st9()` | `tests/suites/block_interp/block_interp.c`, run by `jit_mem` | 18,000 stores against NooDS's interpreter: one site for each width and kind, random address, holes, mirrors, misaligned, lines due; the DTCM moved over a palette mirror, the registers, the palettes, and back; at the end the memory and the state files | 0 differ |
| `beside()` | `tests/suites/code_invalidate/code_invalidate.c`, also `jit_smc` | 40,000 random steps in main RAM and shared WRAM while WRAMCNT moves it: stores by both CPUs next to small ARM and Thumb runs, runs, stores after a CPU has fetched | 0 of 11,205 runs differ; three deliberate mistakes caught (62, 7 and 30 differences) |

**`io_st9()` must be adapted.** It was last run before the 8th-store rule. It makes only the first address of each pass one the thunk can serve; now the first eight must be.

### 8.2 What must stay bit-identical
- Every frame's picture hash, the sound hash, and a save state at the end, in all scenes, with the top screen and with **both** screens drawn. The shipped setting draws only the top one, so engine B's registers are hardly tested by it.
- Sessions from power-on, thousands of frames.

### 8.3 What was checked

| Check | Program | Result |
|---|---|---|
| Every frame, sound, 5.5 MB save state; 26 scenes, both screens and top only | F2 | all 52 passes equal |
| Whole-session picture and sound hash: nsmb-map 5,100 and acww 6,000 frames | F2 | equal |
| platinum, 19,360 frames | F1 | equal |
| Pictures against the PC build, 26 scenes | P | match |
| Every picture, all sound, save state at the end (a second check): zeldaph, acww, nsmb-map, nsmb-intro, platinum, mkds (69-70 frames), traffic_escape (560), delve (1,060) | F3, rebuilt from its patch alone | equal |
| `jit_tpl`, `jit_smc`, `code_invalidate`, `block_interp`, incl. the new tests | F3 | 0 failed |
| `capture` | F1; its source is unchanged since | 0 failed |
| `jit_mem` | F1 | 129,301 checks, 0 failed |

### 8.4 Order and build
1. Finding 3 alone: small, independent.
2. Findings 2, 4 and 7 together (one function).
3. Finding 1, after deciding between it and p9.
4. Finding 5, then 6.

- **Sections.** All new code (5.6 KB) is in a section of its own, `.cpuext`, placed right after `.palextz` in [`src/core/sram/cold_tail_arm.ld:107`], [`cold_tail_tns.ld:91`] and [`pgo/hot_tns.ld:792`], so nothing hot moves.
- **Makefile.** C and C++ files into `JIT_TPL_SRCS` ([`Makefile:178`]), the assembler into `JIT_ARM_ASM` ([`Makefile:175`]) and `ARM_COLD_OBJS` ([`mk/arm-qemu.mk:63`]). C++ flags as for `jit_tpl_dev.o` ([`Makefile:258`]).
- **Generated header.** `cs9_arm.o` depends on `jit_offsets.h` in four places: [`mk/arm-qemu.mk:39`], [`mk/arm-pgo.mk:31`], [`mk/tns.mk:62`], and `tests/suites/jit_fuzz/jit_fuzz.mk`. The first prototype missed the last one.
- **Padding.** `jit_thunks_check` is inlined into `jit_epoch`; `JIT_PAD_EPOCH` goes from 0x90 to 0x6c to keep its size at 708 bytes.
- **Profile.** Of the files touched, `gpu.cpp`, `interp_glue.cpp` and (finding 5) `dma.cpp` have one. Retrain them with `tools/calib/pgo.py --export MODULE...`; `build/arm-pgo/nopgo.txt` must be empty without `PGO_KEEP`. `jit.c` and `jit_tpl.c` have none.
- **Test option.** `jitst9=MASK` (1 RAM, 2 registers, 4 palettes) makes the headless `main` 56 bytes longer and shifts code after it in the model's program. F1's and F2's numbers include that.
- **With p9.** Five small conflicts: the three linker files, `gpu.cpp`, `gpu.h`. See 1.6, 2.6 and 5.6.

### 8.5 Not tested, not done
- F3 has no layout 1 run, no two-screen comparison and no long session. It differs from F2 only in `code_store.c`.
- `jit_mem` since the 8th-store rule. `jit_io7`, `vramcnt`, `v2d`, `jit_fuzz` and `jit_determinism` were never run on any version.
- The calculator program was not built, so the `.cpuext` lines for it are untried.
- Shares of single ideas; layout 1 for the other 19 scenes.
- This change and all of [`2d.md`](2d.md) merged in one program was run later, layout 0, whole windows, against the untouched program: acww **-23.99** (2D alone -18.43, this patch alone -6.41), mph -25.80, speedtrap -21.61, zeldaph -14.48 (this patch alone gives more there, -15.56; see "Slower, and why" in [`2d.md`](2d.md)),
  delve **-12.61**, mkds-menu-L3 -3.49, platinum-boot -2.59, nsmb-intro -1.99, traffic_escape -1.86, nsmb-map -1.77, mkds-boot -1.60, cvdos -0.48, nsmb -0.42, platinum +0.05, plat-bag +0.05, mkds +0.07, spirits_ds +0.09 (band 0.05). Exact in 8 scenes, 69-70 frames each: acww, zeldaph, mph, nsmb, mkds, platinum, nsmb-map, mkds-menu-L3.

---

## 9. Other things found

**A deviation of the base from NooDS**, found by `beside()`, the same with the original `interp_code_write`, so not caused by the patch.
- *Known:* `Memory::write` tells the block cache about a store only if the 4 KB page holds decoded code ([`memory.h:271`]). If a CPU has already fetched two words from a page **without** decoded code, and a store changes one of them before the CPU runs, NooDS runs the old word and we run the new one. Seen once on the PC and twice on ARM in 11,207 runs of a test made to provoke it. It was gone when the page held a decoded block.
- *Not known:* whether any game does this. In the ARM case I think the page had lost its code to a full block cache, but I did not trace that.

**Documents that no longer hold**
- EXP-0005's reason for dropping the write filter (4.1).
- [`docs/ROADMAP.md:245`] says no OAM access reaches the C path. cvdos makes 61 slow OAM word stores a frame; the OAM thunk serves halfwords only.

**Still slow, with addresses (COUNTED, a frame)**
- rockwrestler: the ARM7 writes IPCSYNC (0x04000180) 17,683 times; the whole slow path costs 60 ms there. Each such store ends the slice by rule ([`interp.h:325`]), so a thunk alone does not help. See section J3 of [`jit.md`](jit.md).
- acww, about 215 I/O accesses: engine B's DISPCNT read 43 times, 0x040000D2 (DMA2CNT's high half) read 38 and written 19, EXMEMCNT 32, card registers about 80. mkds: timer 1's registers 20. nsmb: DISPCNT read 21.
- mph: 172 VRAM stores, all to LCDC banks not on screen. p9 has this.

**All 26 scenes, layout 0, P** (whole windows). Not listed above: mkds -0.089, mkds-menu-L3 -0.071, mph -0.157, nsmb-boot -0.111, sm64ds -0.047, plat-bag -0.017, speedtrap -0.011, plat-door -0.008, nmap 0.000, mkds-boot +0.032, platinum-boot +0.033, spirits_ds +0.033, jamclown +0.052, minecraftds +0.080: all inside their bands, except the small gains on mkds-menu-L3 (band 0.050) and nsmb-boot (0.079). rockwrestler -1.108 (band 15). **cvdos +0.215** is at its band's edge (0.209), with 1,192 more instructions a frame; not explained, and seen at one layout only (F3: +0.190; with finding 5 on top -1.335). mkds at layout 1 (F1): -0.211 (band 0.363).

**Checked and found fine**
- The register table in 2.3 against `ioWrite9`, entry by entry, including words over two registers.
- LCDC stores and captures cannot be missed by a texture cache: a bank is either LCDC or texture, and translated code already stores to LCDC without `Memory::write`.
- Blocks get valid and grow only at decode, and by templates.
- ARM9 write-map pages below 0x04000000 always lie inside `Memory`.

[#65]: https://github.com/jadenmcdaniels/NDSpire/issues/65
[#68]: https://github.com/jadenmcdaniels/NDSpire/issues/68
[#69]: https://github.com/jadenmcdaniels/NDSpire/issues/69
[#76]: https://github.com/jadenmcdaniels/NDSpire/issues/76
[#77]: https://github.com/jadenmcdaniels/NDSpire/issues/77
[#86]: https://github.com/jadenmcdaniels/NDSpire/issues/86
[`Makefile:175`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/Makefile#L175
[`Makefile:178`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/Makefile#L178
[`Makefile:258`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/Makefile#L258
[`cold_tail_tns.ld:91`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/sram/cold_tail_tns.ld#L91
[`dma.cpp:140`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/dma.cpp#L140
[`dma.cpp:143`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/dma.cpp#L143
[`dma.cpp:168`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/dma.cpp#L168
[`dma.cpp:73`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/dma.cpp#L73
[`docs/ROADMAP.md:245`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/docs/ROADMAP.md#L245
[`docs/experiments/EXP-0005-stage2-fixup.md:93-110`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/docs/experiments/EXP-0005-stage2-fixup.md#L93-L110
[`gpu.cpp:515`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu.cpp#L515
[`gpu.cpp:532`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu.cpp#L532
[`gpu.cpp:638`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu.cpp#L638
[`gpu.h:242`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu.h#L242
[`gpu_2d.cpp:1163-1325`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_2d.cpp#L1163-L1325
[`gpu_2d.cpp:27`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_2d.cpp#L27
[`interp.c:678`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp.c#L678
[`interp.c:691`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp.c#L691
[`interp.c:798`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp.c#L798
[`interp.c:819`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp.c#L819
[`interp.h:325`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp.h#L325
[`interp_glue.cpp:1063`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L1063
[`interp_glue.cpp:1461`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L1461
[`interp_glue.cpp:1732`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L1732
[`interp_glue.cpp:2574`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L2574
[`interp_glue.cpp:578`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L578
[`interp_glue.cpp:590`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L590
[`interp_glue.cpp:911`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L911
[`jit.c:1200`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1200
[`jit.c:1209`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1209
[`jit.c:1252`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1252
[`jit.c:1286`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1286
[`jit.c:1360`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1360
[`jit.c:1397`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1397
[`jit.c:1401`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1401
[`jit.c:1402`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1402
[`jit.c:1433`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1433
[`jit.c:1441`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1441
[`jit.c:1483`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1483
[`jit.c:1488`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1488
[`jit.c:1524`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1524
[`jit_emit.c:1589`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_emit.c#L1589
[`jit_int.h:105`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_int.h#L105
[`jit_int.h:128`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_int.h#L128
[`jit_stubs.S:558`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_stubs.S#L558
[`jit_stubs.S:595`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_stubs.S#L595
[`jit_stubs.S:637`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_stubs.S#L637
[`jit_stubs.S:685`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_stubs.S#L685
[`memory.cpp:1571`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/memory.cpp#L1571
[`memory.cpp:1580-1618`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/memory.cpp#L1580-L1618
[`memory.cpp:1804-1839`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/memory.cpp#L1804-L1839
[`memory.cpp:222`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/memory.cpp#L222
[`memory.cpp:86`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/memory.cpp#L86
[`memory.cpp:88`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/memory.cpp#L88
[`memory.cpp:920`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/memory.cpp#L920
[`memory.cpp:932`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/memory.cpp#L932
[`memory.h:118`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/memory.h#L118
[`memory.h:271`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/memory.h#L271
[`mk/arm-pgo.mk:31`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/mk/arm-pgo.mk#L31
[`mk/arm-qemu.mk:39`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/mk/arm-qemu.mk#L39
[`mk/arm-qemu.mk:63`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/mk/arm-qemu.mk#L63
[`mk/tns.mk:62`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/mk/tns.mk#L62
[`pgo/hot_tns.ld:792`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/pgo/hot_tns.ld#L792
[`src/core/cpu/interp.c:850`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp.c#L850
[`src/core/cpu/interp_glue.cpp:1753`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L1753
[`src/core/jit/jit.c:1624`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1624
[`src/core/jit/jit_stubs.S:403`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_stubs.S#L403
[`src/core/jit/jit_tpl.c:90-92`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_tpl.c#L90-L92
[`src/core/sram/cold_tail_arm.ld:107`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/sram/cold_tail_arm.ld#L107
[`src/noods/core/gpu/gpu.cpp:638`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu.cpp#L638
[`src/noods/core/memory/dma.cpp:130`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/dma.cpp#L130
[`src/noods/core/memory/memory.h:256`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/memory.h#L256
