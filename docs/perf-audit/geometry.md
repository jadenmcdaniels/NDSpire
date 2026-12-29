# Geometry and the geometry command input: audit report

Tree: `ccf98d0` (main + PR #54). Line numbers are of that tree. No code was committed.
A bare number after a function's name is a line of `gpu_3d.cpp`.

**Prototype versions** named in the numbers (the code is not in the repository; raw log: [`raw/geometry.md`](raw/geometry.md)):
the port stage exists as v1 (not exact in save states), v2 (exact, slower) and v3 (the last one). The final program holds v3, the armed DMA, two lights and the empty transfers behind one headless switch, `geomx=MASK`:
1 armed DMA, 2 port stage, 4 lights, 32 empty transfers (39 = all).

Words used: MEASURED = prototype timed in the ARM model; COUNTED = from a PC probe or a profile; ESTIMATED = reasoned.
All times are model ms a frame with the bench's timings. "Shipped" = the untouched baseline program. "Off / on" = one prototype
program with the switch off and on, which leaves code placement out of the comparison.

## Summary

| # | Finding | Kind | Gain | State |
|---|---|---|---|---|
| 1 | Command ports go through the slow path one store at a time | NOT ADDRESSED | cvdos -9.7, minecraftds -5.6, delve -2.3, nmap -0.6; **sm64ds +0.8, nsmb +0.2, acww +0.3 until step 7 is built** | measured, two layouts, states identical |
| 2 | A GXFIFO-mode DMA turns off the fast delivery and the list cache | NOT PROPERLY DONE | traffic_escape -2.5, zeldaph -3.1 to -4.1 | measured |
| 3 | The rule that chooses recording is out of date | NOT PROPERLY DONE | zeldaph -5.9, nsmb-intro -1.1, nsmb-intro2 -0.6; with 2: jamclown -2.0, mkds -1.4 | measured with switches, rule not built |
| 4 | Normals with two or more lights run in C++ | NOT PROPERLY DONE | jamclown about -0.9 | measured in combination |
| 5 | GXFIFO DMAs are followed by empty transfers | NOT ADDRESSED | mkds -0.18, jamclown -0.19 | measured, one layout |
| 6 | Polygons beyond near / far go through the whole clipper call | NOT PROPERLY DONE | mkds about -0.35 | ESTIMATED |
| 7 | MTX_RESTORE + MTX_SCALE before every few vertices | NOT ADDRESSED | nsmb-intro about -0.7 | ESTIMATED, unsure |
| 8 | sm64ds: every list refused by the cache | NOT ADDRESSED | unknown, small | COUNTED |
| 9 | Precise write watch for cached lists | dead end | none | measured |

**Held-out scenes.** `cvdos`, `zeldaph`, `sm64ds`, `acww` and `mph` are in `tools/speed/heldout.txt`, whose header says never to profile them or
pick a change because it helps them. This audit profiled all five. Findings 1 to 5 also show on scenes that are not
held out (minecraftds, delve, nmap, traffic_escape, mkds, jamclown, nsmb-intro), so they can be justified without them. If a
change is tuned on cvdos or zeldaph, move that game to `games.txt` and hold out another.

---

## 1. The command ports (0x4000440-0x40005C8)

Issue: [#75] (2.1).

### 1.1 What is wrong today

A game can send geometry through the packed FIFO register (0x4000400) or through one port per command. The FIFO route has had
all the work (word stage, `lazyRun`, direct loop, list cache). A port store still takes this path, one store at a time:

1. The site's thunk, made by `jit_emit_fthunk` ([`src/core/jit/jit_emit.c:1589`]), chosen in [`jit.c:1446`] through `jit_io_family`
   ([`src/core/cpu/interp_glue.cpp:2242`], returns `jit_tk_w_gxport` at 2264): range test, then up to 7 tests for the holes between ports.
2. `stub_io_x` ([`src/core/jit/jit_stubs.S:627`]): saves the budget and flags, writes the time, calls, derives the budget again.
3. `jit_tk_w_gxport` ([`interp_glue.cpp:1902`]): a switch over the 37 ports.
4. `GX_WRITE` ([`src/noods/core/gpu/gpu_3d.cpp:80`]): closes the word stage, flushes a gathered command.
5. `Gpu3D::addEntry` ([`gpu_3d.cpp:3118`]): one FIFO entry with all its bookkeeping; in skip mode also the recording's.
6. `gxDrainIfNeed` ([`gpu_3d.cpp:129`]) and `gxNeedDrain` ([`gpu_3d.cpp:90`]): at 192 entries beyond the pipe, `gxDrain` ([`gpu_3d.cpp:119`]).
7. `runCommands` ([`gpu_3d.cpp:798`]) or `runCommandsSkip` ([`gpu_3d.cpp:4613`]), then `batchEnd` ([`gpu_3d.cpp:724`]).

COUNTED port entries a frame: cvdos 11,897; minecraftds 10,501; delve 4,926; nsmb-intro 710; nmap 605; zeldaph 575; nsmb-map 347;
sm64ds 313; nsmb 120; traffic_escape 121; jamclown 87; mkds 33; platinum 5.

An entry on cvdos costs about 184 host instructions before any geometry: `addEntry` 78, `jit_tk_w_gxport` 25, `stub_io_x` 25, the port's
`writeX` 21, `runCommandsSkip` 20, `gxDrainIfNeed` 16. On minecraftds it is about 170.

On cvdos nothing of this is even drawn: with `shown=top` the 3D is on the hidden screen, 301 of 309 swaps are skipped, and the frame
still spent about 13 ms recording it.

### 1.2 Numbers

Final version (v3), `geomx` 0 -> 39. On cvdos, minecraftds, delve and nmap only the port stage does anything: they have no
GXFIFO DMA and no normal with two lights.

| Scene | shipped | layout 0, whole window, off -> on | layout 1, first 120 frames, off -> on |
|---|---:|---|---|
| cvdos | 37.376 | 37.466 -> 27.749 (**-9.72**) | 37.991 -> 28.215 (**-9.78**) |
| minecraftds | 28.991 | 29.244 -> 23.602 (**-5.64**) | 30.698 -> 25.401 (**-5.30**) |
| delve | 76.629 | 77.166 -> 74.902 (**-2.26**) | 76.905 -> 74.574 (**-2.33**) |
| nmap | 16.587 | 16.523 -> 15.880 (**-0.64**) | 16.340 -> 15.721 (**-0.62**) |

**Every scene against the untouched program** (all four prototypes, layout 0, whole windows, a later run; bold = past the band). This counts what the switch and moved code cost too:

| platinum | plat-walk-long | plat-door | plat-bag | platinum-boot | nsmb | nsmb-map | nsmb-intro | nsmb-intro2 | nsmb-boot |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **+0.16** | **+0.13** | **+0.17** | -0.01 | +0.14 | **+0.24** | +0.23 | +0.13 | **+0.46** | **+0.21** |

| mkds | mkds-menu-L3 | mkds-boot | acww | sm64ds | mph | speedtrap | spirits_ds |
|---:|---:|---:|---:|---:|---:|---:|---:|
| -0.10 | +0.03 | +0.06 | **+0.78** | **+0.91** | +0.06 | +0.07 | -0.02 |

Two causes, by function. (1) The port stage in games with few port stores (step 7): sm64ds, all NSMB scenes and a third of acww's loss. In nsmb-intro2 it is `GeomPort::record` +0.10, `open` +0.06, `slow` +0.03. (2) **The detour through `gxqClose`**: the prototype wraps it with an alias so that the profile
stays valid, and every FIFO word stage now pays an extra call: platinum +0.03 (`geom_c_gxqClose` +0.08, `gxqClose` -0.05), plat-door +0.03, plat-walk-long +0.03, nsmb-map +0.13 (there with the port stage's own closings). Write the branch into `gxqClose` itself and retrain `gpu_3d`. The rest of Platinum's +0.16 lies in functions whose instructions
did not change (`r3df_palette_band_arm` +0.03, translated code +0.03): placement.

Regression runs, first 120 frames, `geomx` 0 -> 39 (all four prototypes together, one program, so without placement):

| Scene | layout 0 | layout 1 |
|---|---|---|
| nsmb | 22.770 -> 23.013 (**+0.24, past its 0.156 band**) | 22.854 -> 23.095 (**+0.24**) |
| plat-walk-long | 23.725 -> 23.841 (+0.12, band 0.077) | not run |
| platinum | 26.562 -> 26.612 (+0.05) | not run |
| nsmb-map | 74.248 -> 74.290 (+0.04) | 74.411 -> 74.542 (+0.13) |
| nsmb-intro | 81.037 -> 80.691 (-0.35) | stopped before its end |
| mkds | 81.257 -> 80.974 (-0.28) | 81.662 -> 81.408 (-0.25) |
| acww | 66.594 -> 66.851 (+0.26, band 0.359) | not run |
| sm64ds | 40.683 -> 41.463 (**+0.78, past today's band of 0.36**; the 2.94 in `noise.txt` is out of date, T1 in [`bugs.md`](bugs.md)) | not run |

- **nsmb loses 0.24 ms, sm64ds 0.78, acww 0.26. This has to be solved before shipping (1.3, step 7).** Separated in a later run, one program, one switch at a time, first 120 frames, layout 0: it is the
  port stage alone. The other three prototypes change these scenes by 0.00.

  | `geomx=2` against `0` | nsmb | sm64ds | acww | plat-walk-long |
  |---|---:|---:|---:|---:|
  | change, ms a frame | +0.243 | +0.780 | +0.257 | +0.052 |

  By function. nsmb: `GeomPort::execute` +0.083, `directCatch` +0.074, `open` +0.042, `geom_replay_hot` +0.042, `gxqClose` +0.026, against `runCommands` -0.038, `addEntry` -0.028, `jit_tk_w_gxport` -0.025.
  sm64ds: `execute` +0.195, `open` +0.165, `geom_replay_hot` +0.122, `gxqClose` +0.083, `slow` +0.081, `jit9_code` +0.050, `replayDlRange` +0.048, against `jit_tk_w_gxport` -0.045, `addEntry` -0.040.
  So the few port stores of these games (120, 313 a frame) come in bursts too short to pay for an open, a close and the set-up of a replay, all of it code that is out of the cache.
- acww also loses 0.52 ms in this program with every switch off (66.079 shipped, 66.594 off): code that moved. Run `tools/speed/moved.py` on the final build.
- Cost of the switch and the moved code (off against shipped): cvdos +0.09, minecraftds +0.25, delve +0.54, nmap -0.06.
- Earlier versions, layout 0, whole window. **v1, not exact in save states**: cvdos 25.621, minecraftds 23.191, delve 74.159, nmap 16.144. v2,
  exact, slower: cvdos 27.948, minecraftds 25.551, nmap 16.059.
- cvdos v3 is 2.1 ms behind v1 because `runCommandsSkip` (1.24 ms) and `skipCommand` (0.43 ms) run at the drains again. A skip-mode counterpart
  of `gxDone` could win that back.
- cvdos with its 3D on the shown screen was checked for exactness, not timed.

### 1.3 How to build it

The idea: the thunk writes the store into a small buffer (the port stage) and returns. The engine gets the whole buffer at once, and
its state afterwards is the one the single stores would have left. It is the FIFO word stage (`gxqOpen`, [`gpu_3d.h:220-240`]) for ports.

**Step 1, data.** One stage for the emulator's one engine:

| Field | Meaning |
|---|---|
| `raw[256]`, aligned to 1,024 bytes | the memory |
| `base = raw + 130` words | first entry, 0x208 past the boundary. 63 entries of 8 bytes end exactly at 0x400, so **bit 9 of the pointer is set while there is room** and clear when full or closed |
| entry `{value, offset}` | the word stored and the port's offset from 0x4000440. Command = 0x10 + offset / 4 |
| write pointer | in the ARM9's `interp_cpu_t`, reachable from r11. Closed = `base + 126` words (the full value); null reads as closed too |
| interrupt pointer | in the same struct: points to `{ie, -, irf}`. The ARM9's own (`jit_iep`) when GXSTAT bits 30-31 are not 0, else a constant `{0, 0, 0x200000}` |
| `ent[0x63]` | per port the entries its command takes, 1 for a command without parameters, 0 for an address that is no port |
| `pending` | `gxPending` as it was when the stage opened |
| `old` | `jit_tk_w_gxport`, for every store the stage does not take |

The prototype kept the two pointers in the first 8 bytes of `jit_cw` ([`interp.h:215`]), which only the ARM7's struct uses ([`interp.c:561-569`]). For the
real thing name them, but keep every other offset of the struct (a union with `jit_cw` does that).

**Step 2, the thunk** (new emitter beside `jit_emit_fthunk`; use it when the family is the ports, the CPU is the ARM9 and `gxFast == 2`):

```
mrs r3,cpsr ; sub r2,r0,#0x04000000 ; sub r2,r2,#0x440 ; cmp r2,#0x190 ; bhs miss ; tst r0,#3 ; bne miss
(mov r1,data)
ldr r0,[r11,#pointer] ; tst r0,#0x200 ; beq slow
stmia r0!,{r1,r2}                         @ the entry; the pointer is not moved yet
ldr r2,[r11,#irqptr] ; ldr r1,[r2,#8] ; ldr r2,[r2]
tst r1,#0x200000 ; beq slow2 ; tst r2,r1 ; bne slow2
str r0,[r11,#pointer] ; msr cpsr_f,r3 ; bx lr
slow2: ldmdb r0,{r1,r2}
slow:  r0 = r2 + 0x04000440 -> st->jit_arg ; r2 = pend-1 ; r0 = slow function ; b stub_io_x
miss:  msr cpsr_f,r3 ; b the site's memory stub
```

The test in the middle is the word stage's ([`jit_emit.c:1387`]): a store is held only when a drain at that moment would send no visible
interrupt: IF bit 21 already set and `IE & IF` zero. No time is written, because nothing in the delivery reads it.

**Step 3, opening.** After a slow store, open the stage only if all of this holds:

- `gxqOpen == 0`, `gxFifo == 0`, `gxFifoCount == 0`, `lazyPart == 0`, `dlOpenWords == 0`;
- the engine is not `GX_HALTED`, and no GXFIFO-mode DMA is armed;
- the interrupt test of step 2 passes now;
- while drawing (no `GF_SKIP`), direct mode holds between two commands: `fifo.count == gxDone`, no open skim, `testQueue` and `matrixQueue` zero, and
  the engine idle or `gxPending`. If not, call `directCatch` ([`gpu_3d.cpp:4122`]) and test again.

Then set the interrupt pointer, set the write pointer to `base`, save `pending = gxPending`, **set `gxPending = true`**, set `gxqOpen = 2`.

**Step 4, closing.** Every entry point of the engine already begins with `if (gxqOpen) gxqClose()`. Make `gxqClose` ([`gpu_3d.cpp:5620`]) branch on the value 2:
`gxqOpen = 0`, pointer closed, `gxPending = pending`, then deliver the entries between `Interpreter::quietBegin` and `quietEnd` ([`interpreter.h:74`]). It must not
drain by itself. The caller's own `if (gxPending) gxDrain()` does that, outside the quiet part, as today.

**Step 5, delivery.** The rule: after n entries the engine's state is the one `addEntry` would have left after the same n stores.
Shared bookkeeping (the end of `skipRun`, 5959-5991, and `directBook`, 4175, already do it):

- the first entries go into the pipe while the pipe is all the FIFO holds and has fewer than 4: `pipeSize++`, GXSTAT bit 27;
- the rest count in the FIFO: GXSTAT bits 16-24 = `count - pipe`, bit 26 cleared, bit 25 cleared from 128 on;
- MTX_PUSH / MTX_POP entries add to `matrixQueue` and set bit 14; BOX / POS / VEC_TEST entries add to `testQueue` and set bit 0;
- an idle engine whose first command is whole becomes `GX_RUNNING` with `gxPending = true`;
- **the drain comes at the entry that makes `count >= pipe + 192`**, which is a count of 196.

*In skip mode* append to the recording: a command byte at the first entry of a command, a word for every entry, `groupCmd` / `groupRem` as `addEntry` keeps them.
Move `recNC` / `recNW` only: `execC` / `execW` stay, since nothing has run. Take at most `196 - count` entries, book them, call `gxDrain()` if
the drain is due, go on. `runCommandsSkip` then runs the commands exactly where it did.

*While drawing* collect the whole commands into a local array of command bytes and one of words, add 8 zero bytes, and run them with
`replayDlRange(bytes, 0, n, words, n)` (7009), which uses the assembler loop. Leave the entries counted: `gxDone = fifo.count`, the mechanism the direct
loop uses, so the later drain passes over them (`directSkip`, 787). Add the commands to `stretchCmds`. If the count crosses 196 on
the way, do not stop there: write down what the drain would have left. That is `stretchRuns++`, bits 25 and 26 set, bit 27 clear, head and pipe 0, then book the entries that came after
the drain. If the drain falls inside a command of k entries, all k count as after it. If nothing is left: `gxPending = false`, engine idle. Stop after SWAP_BUFFERS.

**Step 6, the slow function** (`st->jit_arg` = the address):

- stage open, full, and the interrupt test passes: deliver; move a command that is only partly in (drawing only, at most 32 entries) to the start; append this store; stay open;
- stage open otherwise: close it, call `old`, try to open;
- stage closed: call `old`, try to open.

**Step 7, not built, needed for nsmb, sm64ds and acww.** Open only after several slow port stores in a row (8, say) with no FIFO word between them: a counter in `slow` that `writeGxFifoRun` and the word stage's opening set back to 0. cvdos, minecraftds,
delve and nmap send hundreds in a row and lose nothing. First count the lengths of the runs in nsmb, sm64ds and acww on the PC (one histogram in `slow` and `gxqClose`), and take the limit from that.

**Who may look, and what each must see.** Pending entries exist today too, so each observer must find the same pending state and drain it itself:

| Observer | Where | Must see |
|---|---|---|
| GXSTAT, POS_RESULT, VEC_RESULT | [`gpu_3d.h:369-371`] -> `readSettle` [`gpu_3d.cpp:6045`] | everything drained; count and busy bits of a partial command |
| GXSTAT write | 4274 | drained, then the interrupt level sent again |
| RAM_COUNT | 4298 | drained; a recording is built |
| CLIPMTX, VECMTX | 4313, 4341 | drained, matrices caught up |
| store to IE | [`interpreter.cpp:511`] | tests **only `gxPending`**: why it stays true while the stage is open |
| acknowledge in IF | [`interpreter.cpp:524`] -> `gxIrqLevel` [`gpu_3d.cpp:4262`] | drained, interrupt sent again |
| V-blank | [`gpu.cpp:947`] requests the interrupt, [`gpu.cpp:954`] calls `shouldSwap` ([`gpu_3d.h:342`]) | pending entries drained **here**, after the request |
| `swapBuffers` 2011, `geomPlan` 6010, `setSkip` 5277, `materialiseIn` 5232, `materialiseOutSlow` [`gpu_3d.cpp:5261`] | | stage empty |
| save / load state | 285 / 363 | drained, lists built |
| GXFIFO words, DMA runs, the list cache | 3295, 5674, 3544, 6644 | the port entries in front of them |
| DMACNT, DMA's own test | [`dma.cpp:254`], [`gpu_3d.h:376`] | stage closed before a GXFIFO DMA is armed |
| DISPSTAT | [`gpu.h:167`] | nothing: it returns a field and never reaches the engine |

**Left to the old path:** the engine halted; a GXFIFO DMA armed; IE bit 21 on with a GXSTAT interrupt mode, or any enabled interrupt waiting; a port store
inside a packed FIFO command or inside another port's command (NooDS's quirk, which mixes the entries); a recording without room; stores that are not aligned words;
the ARM7; `gxFast` other than 2; the PC build, which has no JIT.

### 1.4 Traps

1. **v1's save states were one event short.** v1 ran every entry at once, quietly, so nothing was pending at V-blank. Today the order is: V-blank is
   requested ([`gpu.cpp:947`]), then `shouldSwap` drains (954), and `batchEnd` sends the GXFIFO interrupt while V-blank is still waiting, so `sendInterruptAct` ([`interpreter.cpp:286`]) schedules a second `ARM9_INTERRUPT`. That
   event finds nothing to do, so every picture and sound matched, but it is in the saved event list: states were 8 bytes shorter (cvdos 5,528,857 against 5,528,865). v3 keeps the entries pending, and the states are identical.
2. **v2 split a command at every drain.** It pushed the half command into the ring and used `directCatch` to get back: exact, but 2 ms slower on minecraftds
   (27.439 against 25.467, first 60 frames). Writing down the drain's result (step 5) fixed it.
3. IF bit 21 is never set in a game that leaves GXSTAT's interrupt mode at 0 (libnds homebrew). Without the constant triple the stage never opens there.
4. Delivering through `old` overwrites `st->jit_arg`: save and restore it.
5. `quietEnd` restores `halted`, so a CPU halt made inside a delivery would be lost. It cannot happen while the stage holds at most 63 entries and never opens halted. Keep both.
6. The thunk has no spare register, so it writes the entry before it tests. That is harmless while the pointer has not moved.
7. Handlers were cold (6 to 16 cycles an instruction). A place in the SRAM stretch should help; not tried.
8. Tables in `.bss` move the heap. Two builds, one with 6 KB more of them, ran jamclown with the same instruction count and 1.2 ms apart. Compare off and on in one program.

### 1.5 How to test it

- Done: `geomx=0` against `2`, every frame's hash, the sound, and a save state 60 frames in: cvdos, cvdos with both screens shown, nsmb, mkds (69 frames each), minecraftds (460). Against `39`: delve
  (1,060), nmap (160), platinum (70), zeldaph, nsmb-intro (69), jamclown (460), acww and sm64ds with both screens shown (69). **All identical, states included.**
- States: run both with `hash=all` and `savestate=N:FILE`, compare the files. Without `hash=all` the harness skips `savestate=` inside the timed window ([`headless_main.c:816`]).
- `all=` on the harness's `done` line covers the dumped frames only (two in a bench run). It is no per-frame proof.
- To write: a suite like `gx_direct` with two engines, one behind a played thunk (as `dl_cache` plays the word stage). Random port stores, FIFO words, DMA runs and every
  observer of the table; compare the state file and the logged effects (`GEOM_FXLOG`) after each call. Include every split of a command over the 63rd entry and over the drain, SWAP_BUFFERS inside a stage, and a port store inside a packed command.
- `GEOM=check` runs without `gxFast`, so it never opens the stage. Run it for the handlers, not as proof of this.
- Not run on any prototype: the unit suites, `GEOM=check`, lockstep, `tns_link`, a calculator.

### 1.6 Order and profile

Independent of the others. `jit_emit.c` has no profile. In `gpu_3d.cpp` the prototype only made `gxqClose` a weak symbol with an alias, as EXP-0114 did for the kernels, so
`nopgo.txt` stayed empty. Writing the branch into `gxqClose` itself needs `gpu_3d` retrained. Earlier work: EXP-0068, 0082 and 0117 (the FIFO loop only), EXP-0114, "geom-eager" (`gxDone`).

---

## 2. A GXFIFO-mode DMA turns off the fast delivery and the list cache

Issue: [#60] (1.5).

### 2.1 What is wrong

`lazyFastOk` ([`gpu_3d.cpp:5425`]) returns false while a DMA channel is armed in GXFIFO mode. But such a channel is armed during its own transfer, so its words are always refused:
`Dma::transfer` ([`dma.cpp:130`]) -> `gxFifoFast` ([`dma.cpp:73`]) -> `gxFifoDl` ([`dma.cpp:56`]) -> `tryDlRef` ([`gpu_3d.cpp:6644`]) refuses -> `writeGxFifoRun` ([`gpu_3d.cpp:3544`]) -> `skipRun` ([`gpu_3d.cpp:5867`]), where `skipRunLazy` ([`gpu_3d.cpp:5852`]) refuses again -> passes of about 49 words and a drain every 192 entries by `runCommandsSkip`.
Games that send the same lists in immediate mode (Platinum, NSMB) get `lazyRun` and the cache.

COUNTED words a frame in GXFIFO mode: mkds 25,864; jamclown 25,837; zeldaph 22,580; traffic_escape 19,648. On traffic_escape (3D hidden, 466 of 467 swaps skipped)
`skipRun` + `runCommandsSkip` were 4.0 of 14.4 ms.

### 2.2 Numbers

| Scene | shipped | `geomx` 0 -> 1, layout 0, whole window | in the final program (0 -> 39) |
|---|---:|---|---|
| traffic_escape | 14.424 | 14.626 -> 12.279 (**-2.35**) | layout 0 whole: 14.803 -> 12.307 (-2.50); layout 1, 120 frames: 14.788 -> 12.319 (-2.47) |
| zeldaph | 109.797 | 109.894 -> 105.833 (**-4.06**) | layout 0 whole: 110.256 -> 107.129 (-3.13); layout 1, 120 frames: 116.405 -> 113.387 (-3.02) |

mkds and jamclown draw every frame without recording, so they gain only together with finding 3.
Cost of the switch in this program: traffic_escape +0.20, zeldaph +0.10, mkds +0.03, jamclown -0.02.

### 2.3 How to build it

In `lazyFastOk` drop the `gxArmed()` term, so it is `geomLazy && gxFast == 2`. **Keep** the armed test in `gxqMaybeOpen` (5665) and in the port stage's opening: a held word must not be overtaken by a DMA.

Why it is safe: the test was there because a drain's end can start the next DMA block (`batchEnd`, 737-740). That happens only when GXSTAT bit 25 goes from 0 to 1. `lazyClean` ([`gpu_3d.cpp:5436`]) and `tryDlRef`
need the FIFO empty and bit 25 set already, so `batchEnd` triggers nothing. With bit 25 set, an armed channel is always already scheduled (`writeDmaCnt`, [`dma.cpp:254`]) or in transfer. In the fast timing a transfer moves all its words in one call (the 112-word limit applies only with `gxFast == 0`).

### 2.4 Traps

- With the default timing (`gxFast == 0`) the rule must stay. `lazyFastOk` already asks for 2.
- Removing the term changes the function's branches, and with them the profile. The prototype kept the shape by masking the bit with the switch.

### 2.5 How to test it

States identical over 69 frames on zeldaph (with the other prototypes on). The identical states for `geomx=1` on cvdos and nsmb do not test this: neither game sends a word in GXFIFO mode. traffic_escape in the timed runs: two pictures and the sound only. mkds and jamclown with forced recording: the same.
Checked in a later run, final program: every picture, all sound and the save state identical on traffic_escape (560 frames), mkds (69) and jamclown (460) with recording forced on, zeldaph, nsmb-intro and nsmb-intro2 with recording off, sm64ds and acww (69).
Suites: `gx_dma`, `dl_cache`, `dl_watch`, `geom`; add a GXFIFO-mode case to `dl_cache`. The standalone build skips the test already (`lazyFastOk` returns true there), so the existing cache tests cover the delivery but not the DMA.

### 2.6 Order

First of all of them: one line, and 3 needs it. Retrain `gpu_3d`. EXP-0067 noted "MKDS delivers by GXFIFO-mode DMA, where the lazy run path never runs" and left it.

---

## 3. The rule that chooses recording

Issue: [#61] (1.6).

### 3.1 What is wrong

A drawn stretch is either executed as it comes, or recorded and built at the swap. `swapBuffers` ([`gpu_3d.cpp:2149-2159`]) records when a stretch has at least 8,000 commands in runs of fewer than 96 (`LAZY_MIN_CMDS`, `LAZY_RUN_CMDS`, [`gpu_3d.h:278`]).
Those numbers were measured before the direct loop, the assembler kernels and the list cache. What decides now is whether the cache can serve the words:

| Scene | DMA words | served by the cache | shipped rule | right choice |
|---|---:|---:|---|---|
| platinum | 10,961 | 92% | records | record |
| plat-walk-long / plat-door | 11,622 / 9,868 | 91% / 95% | records | record |
| nsmb-map | 16,428 | 80% | records | record |
| acww | 3,363 | 77% | 3D hidden: 100 of 103 swaps skipped | no choice to make |
| nsmb-intro | 38,934 | 12% | records | **execute** |
| nsmb-intro2 | 24,301 | 12% | records | **execute** |
| nsmb-boot | 10,294 | 12% | records | execute, not timed |
| zeldaph | 22,580 | 46% with finding 2 | records | **execute**: RAM_COUNT |
| jamclown | 25,837 | 100% with finding 2 | executes | **record** |
| mkds | 25,864 | 35% with finding 2 | executes | **record** |

On nsmb-intro 30,054 words a frame are tried, refused by `dlBuild`'s list of allowed commands (6343) and recorded the long way. zeldaph reads RAM_COUNT once a frame, and `readRamCount` ([`gpu_3d.cpp:4298`]) must build the
recording there: 290 of 309 reads did, so recording is pure loss.

**A lead corrected:** zeldaph's `skipRun` / `runCommandsSkip` time is not hidden geometry. No swap there is skipped (0 of 309). It is recorded and then built.

### 3.2 Numbers (layout 0, whole window, shipped program, only `geomlazy=` changed)

| Scene | shipped | never record (0) | always record (2) | always record + finding 2 |
|---|---:|---:|---:|---:|
| zeldaph | 109.797 | 103.887 (**-5.91**) | +0.23 | |
| nsmb-intro | 76.924 | 75.823 (**-1.10**) | | |
| nsmb-intro2 | 42.414 | 41.829 (**-0.59**) | | |
| nsmb-map | 74.087 | +1.86 | | |
| platinum | 22.117 | +3.76 | | |
| acww (3D hidden) | 66.319 | +3.59 | 0.00 | |
| mkds | 76.554 | | +3.40 | 75.149 (**-1.41**) |
| jamclown | 52.169 | | +4.02 | 50.135 (**-2.03**) |
| nsmb / sm64ds / delve / minecraftds | | 0.00 / -0.01 / - / - | +0.64 / +0.56 / +0.35 / +1.52 | |

First 60 frames, zeldaph: 119.684 shipped rule, 115.675 with finding 2, 113.534 not recording. Not recording stays best there.

### 3.3 How to build it

1. While a stretch is recorded count: DMA words offered (`tryDlRef`), words served by a hit (`dlCloseOpen`, 6601), and set a flag when `readRamCount` builds it.
2. At a recorded swap: if the flag is set, or served / offered is below about one third, set `lazyWant = false` and hold it for 64 swaps. The threshold lies between 12% and 35%, the two nearest measured points.
3. While executing: every 64 swaps, for a stretch of at least 8,000 commands that got at least 4,000 DMA words, record **two** stretches as a trial and decide by the share of the second. The first one fills the cache.
4. Drop `LAZY_RUN_CMDS`: it keeps mkds and jamclown from recording (older notes give mkds 133 commands a run), and both should.
5. Leave hidden frames alone: `geomPlan` decides those.

### 3.4 Traps

- An eager stretch gives no cache share, hence the trial.
- Change `lazyWant` only, never `geomLazy`. `geomlazy=0` also turns off `lazyRun` and the cache for hidden frames: that, not recording, is acww's +3.59.
- Do not count a page the write watch refused as "cannot be cached for good": those are 65% of mkds's words, and recording still wins there.
- The counters are no state. Reset them in `loadState`, or two runs from one state can differ in time (not in pictures).

### 3.5 How to test it

Recording and executing already give the same states by design (suite `geom`, `tools/geom/skimident.sh`), so any rule is exact. Test the choice: print it per scene and compare with the table. Then the full bench at two layouts.

### 3.6 Order

After finding 2. Changes `swapBuffers`: retrain `gpu_3d`.

---

## 4. Normals with two or more lights

Issue: [#62] (1.7).

### 4.1 What is wrong

The NORMAL kernel handles one light. For any other number `geomNormalSlow` ([`src/video/geom/geom_arm.cpp:28-33`]) goes to the C++ body, `Gpu3D::normalCmd` ([`gpu_3d.cpp:2752`]), with 64-bit products. COUNTED: jamclown lights all its 4,659 normals a frame with 2 lights,
153 instructions each in the C++ body (3.18 ms) and 11 more to get there (0.39 ms). In acww every lit normal has more than one light. mkds, the NSMB scenes, zeldaph and minecraftds use one; platinum has a few with more.

### 4.2 Numbers

- First version, plain C: jamclown 53.227 -> 52.776 (-0.45), layout 0, first 60 frames. GCC saved only 15 instructions a normal.
- Assembler loop: timed only with all four prototypes. jamclown 53.014 -> 51.839 (-1.17) at layout 0, whole window; 54.685 -> 53.737 (-0.95) at layout 1, 120 frames. Finding 5 is about 0.19 of that, so the lights are about -0.8 to -1.0.
- The switch itself costs jamclown 11 instructions a normal, so off is 53.014 against 52.169 shipped. A direct call has no such cost.

### 4.3 How to build it

A pack like the one-light kernel's (`GeomArmData`), 32 bytes a light: vector negated and "has specular", half vector negated, three diffuse products, three specular products, all 16-bit. Beside it: the emission plus every light's ambient product per channel (a sum), the number of lights,
the light mask it was made for, and "fits". Valid while `geom_arm_data.owner` points at this pack, because `GEOM_LIGHT_STALE()` clears that at every change.

For a normal: `n.m >> 9` for the three components with 16-bit products, once. Per light: level = `(4095 + l'.t) >> 12` with the negated vector l', nothing if not above 0, at most 4096; add `(product * level) >> 18` to each channel. At the end cap each channel at 63.
NooDS caps after each light. As nothing negative is ever added, one cap at the end gives the same.

Left to the C++ body: texture mode 2, light vectors outside +-21,840, direction entries outside [-8192, 8191]. Specular lights: the same loop in C, with the square, the table and the read of `viewport[0]` at a level of exactly 1.0.

### 4.4 Traps

- The shift by 18 is done per light, not on the sum: each light rounds down by itself.
- `updateLightTerms` marks the light data stale. Call it before the pack takes ownership.

### 4.5 Test, order

States identical on jamclown (460 frames) and acww with both screens shown (69), all prototypes on. Add 2 to 4 lights, with and without specular, to suite `geom` and `GEOM=check`. Independent. `geom_arm.cpp` keeps its profile if only the called function changes. Extends EXP-0114.

---

## 5. Empty DMA transfers

Issue: [#84] (2.10).

### 5.1 What is wrong

A drain inside a GXFIFO DMA's own delivery sees the FIFO fall below half and triggers GXFIFO DMAs (`batchEnd` 737-740 -> `Dma::trigger`, [`dma.h:37`]). The channel is still enabled, so it is scheduled again. When that event runs, `Dma::transfer` moves 0 words, "ends" the transfer again and requests its interrupt a second time.
COUNTED a frame, empty of all: jamclown 107 of 117, mkds 97.5 of 157, zeldaph 88 of 106, traffic_escape 82 of 88. It is harmless otherwise: in the fast timing the second request comes at the same cycle.

### 5.2 Numbers

Layout 0, first 60 frames, off -> on: mkds 84.549 -> 84.372 (**-0.18**), jamclown 53.227 -> 53.042 (**-0.19**). mkds is inside its 0.36 band; the instruction counts (-23K, -30K) are certain. Empty transfers left: mkds 16, the others 1 or fewer.

### 5.3 How to build it

Note in `Dma` which channel is being delivered (one byte beside `fastOff`, [`dma.h:55`], so no member moves): set it before `gxFifoFast`'s copy loop, clear it after. In `scheduleTransfer` ([`dma.cpp:238`]) return at once for that channel when `gxFast == 2`. Nothing is lost: if words remain, or the channel repeats, `Dma::transfer` schedules the next block itself.

### 5.4 Trap, test, order

Only for `gxFast == 2`: with 112-word blocks the trigger is needed. States identical with it on zeldaph and jamclown; mkds was compared on the PC only (last picture and sound). Suite `gx_dma`. Findings 2 + 3 remove most of these for games that record. Straight statements keep `dma`'s profile; a branch in `trigger` would cost `dma` and `gpu_3d` theirs.

---

## 6. Polygons beyond the near or far plane

Issue: [#63] (1.8).

**What is wrong.** `geom_poly` rejects a polygon in place only when all its vertices are beyond one X or Y plane and no W is negative ([`geom_arm.cpp:948`], 967-1045). One behind the camera or beyond the far plane goes to `clipPolygonSlow` ([`gpu_3d.cpp:4352`]), which copies its vertices and calls `clipPolygon`, whose first scan rejects it.
COUNTED on mkds: of 2,824 polygons a frame 417 are "clipped to nothing", 152 are caught by the X / Y test and only 78 are really clipped. nsmb-intro has 0.1.

**Numbers.** About 230 instructions for each. ESTIMATED about -0.35 ms on mkds, the size of its band. Not built.

**How to build it.** At `.Lp_doclip` ([`geom_arm.cpp:1045`]), before the call: if every vertex has `z + w < -12`, or every one `w - z < -12`, and every coordinate is below 0x3FFFFFFF in size, do what `.Lp_isout` does (0 into `savedPolygon.size`, then `.Lp_discard`). These are `clipOutcode`'s own conditions (529-553), so the result is the same.

**Trap.** Keep the -12 and the size limit: they cover what earlier planes' rounding can do. The discard also counts `skimArm` down as `clipPolygonSlow` does, or the skims start elsewhere (time only).

**Test, order.** `GEOM=check` compares every call. Independent. EXP-0114 built the X / Y half.

---

## 7. MTX_RESTORE + MTX_SCALE before every few vertices

Issue: [#90] (2.16).

**What is wrong.** NSMB's skinned models restore a joint's matrix and scale it before each small strip. COUNTED on nsmb-intro a frame: 1,334 MTX_RESTORE, 793 MTX_SCALE, 899 BEGIN_VTXS and about 6,000 vertices in its DMA lists, and 1,407 clip matrices made. In the shipped profile `mtxRestoreCmd` ([`gpu_3d.cpp:2464`]) is 0.99 ms at 7.3 cycles an instruction (it copies 128 bytes from a cold stack),
`geom_matmul_arm` 1.45, `mtxScaleCmd` ([`gpu_3d.cpp:2593`]) 0.42, `geom_clip_check` 0.30: 3.2 ms together. The same commands make the lists uncacheable (finding 3).

**Approach (ESTIMATED -0.7 ms, unsure; nothing built).** Only 31 slots exist, so the same slot, scale and projection come back about 40 times a frame. Keep per slot the finished position and clip matrix, with a key: a counter raised by every write to the slot, one raised by every change of the projection, and the three scale words. On a hit copy the clip matrix instead of multiplying and checking it (about 490 cycles).
Do MTX_RESTORE lazily: remember the slot, copy only when something else reads the matrix.

**Traps.** 31 slots of 128 bytes are half the data cache, which can eat the gain. Many handlers read `coordinate` directly, and so do the save state and the snapshots: each must settle a pending restore first. Measure the share of hits on the PC before writing anything.

**Splitting such lists at the matrix commands and caching the pieces does not pay**: a piece is about 6.7 vertices, and each reference costs a frustum set-up. Executing directly (finding 3) is the better answer.

**Test, order.** `GEOM=check`, suite `geom`. After finding 3. EXP-0026 listed the restores under "Left".

---

## 8. sm64ds: every list refused

Issue: [#90] (2.16).

COUNTED: with recording forced, all 6,504 DMA words a frame are refused by `dlBuild`'s allowed commands (0x20-0x2B, 0x30, 0x31, 0x40, 0x41; [`gpu_3d.cpp:6343`]). **Which command does it was not determined.** The shipped rule executes this game directly, so the refusals cost nothing today, and its geometry is only 5.4 of 39 ms.
First step: count the first refused command per list on the PC. If it is one matrix command at the start of each list, keep that command outside the entry and cache the rest. If they are spread through the list, finding 7 applies and nothing should be built.

---

## 9. Dead end: a precise write watch for cached lists

**The idea.** A store anywhere in a watched 4 KB page drops all lists there, and two losses in 8 frames retire the page (`invalidateDlPage`, 6208). mkds loses 65% of its words to that. The prototype kept, per page, the byte range the lists read, and ignored stores outside it and stores that change nothing.

**Result, MEASURED, one program, first 60 frames, page watch -> precise watch:** mkds (recorded) 83.716 -> 83.647; zeldaph 115.675 -> 115.587; platinum 27.606 -> 27.714; plat-walk-long 25.900 -> 26.038.
The cache served twice as many words on mkds (9,105 -> 17,970), and nothing was gained.

**Why.** A cached list is not cheaper to build than a freshly recorded one unless it is culled whole or in chunks, and mkds's extra lists were not (chunks culled a frame: 73 -> 75). Against that stands the slow path for every store to a page that stays watched (about 50 a frame on platinum). EXP-0098 ended the same way for comparing copies. Do not repeat it unless the replay of a cached list becomes cheaper.

---

## Bugs

- **No wrong picture, sound or crash was found in the geometry engine.**
- Finding 5: a second end-of-transfer interrupt request for GXFIFO DMAs in the fast timing. Harmless as far as I can see.
- Tools: the bench's "pictures match" compares two frames, and `all=` hashes only the dumped ones. `savestate=` in the timed window is silently ignored without `hash=all`.
- Documentation: [`gpu_3d.cpp:5405-5407`] gives the armed DMA as a reason not to merge delivery and drain. In the fast timing it is not one (2.3).

## Checked, nothing to report

- **Clip buffers:** the assembler clipper's spare buffer holds 16 vertices. In a PC copy of the algorithm 145 million random and hill-climbed quads, with large and small coordinates, never gave more than 16. It is exactly enough, with no margin: worth a comment.
- **Stale cached lists:** the watch works on host pages, so it covers mirrors, both CPUs and DMA ([`memory.h:271`], [`memory.cpp:2521`], [`interp_glue.cpp:619`]). `blk_on_code_write` is never inlined, and I found no writer of main RAM that goes round it. A store into a list still being collected closes it before the store lands (6214). By reading, not by a test.
- **GXSTAT and the test results:** every reader settles pending work first. By reading.
- **List limits (2,048 / 6,144):** kernels and quad replay test them before writing. By reading.
- **Late rejection:** mkds transforms 6,898 vertices a frame and 2,645 end in a drawn polygon. 1,245 of 2,824 polygons are back faces, which can only be known after the transform (as EXP-0074 says).
- **One-light normals:** no scene leaves the kernel for another reason than the number of lights.
- **`finishList` and the swap:** 0.04 ms on mkds, 0.06 on nsmb-intro.

## Not reached

- The final prototype on rockwrestler; layout 1 for nsmb-intro, platinum, plat-walk-long, sm64ds, acww and the scenes added in a later run.
- Step 7 of section 1.3, which should remove the losses of nsmb, sm64ds and acww.
- Unit suites, `GEOM=check`, lockstep and a calculator, for any prototype.
- EXP-0078's resume from a checkpoint, batch events computed instead of scheduled (EXP-0027), and the layout of vertex and polygon records against cache lines.

## Suggested order

2 (one line), 3 (needs 2), 1 (largest, independent; build step 7 with it), 5, 4, 6. Do 7 and 8 only after counting. Findings 2 and 3 both need `gpu_3d` retrained (`tools/calib/pgo.py --export gpu_3d`, then `tools/speed/moved.py`), so do them in one change.

[#60]: https://github.com/jadenmcdaniels/NDSpire/issues/60
[#61]: https://github.com/jadenmcdaniels/NDSpire/issues/61
[#62]: https://github.com/jadenmcdaniels/NDSpire/issues/62
[#63]: https://github.com/jadenmcdaniels/NDSpire/issues/63
[#75]: https://github.com/jadenmcdaniels/NDSpire/issues/75
[#84]: https://github.com/jadenmcdaniels/NDSpire/issues/84
[#90]: https://github.com/jadenmcdaniels/NDSpire/issues/90
[`dma.cpp:130`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/dma.cpp#L130
[`dma.cpp:238`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/dma.cpp#L238
[`dma.cpp:254`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/dma.cpp#L254
[`dma.cpp:56`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/dma.cpp#L56
[`dma.cpp:73`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/dma.cpp#L73
[`dma.h:37`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/dma.h#L37
[`dma.h:55`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/dma.h#L55
[`geom_arm.cpp:1045`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/video/geom/geom_arm.cpp#L1045
[`geom_arm.cpp:948`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/video/geom/geom_arm.cpp#L948
[`gpu.cpp:947`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu.cpp#L947
[`gpu.cpp:954`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu.cpp#L954
[`gpu.h:167`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu.h#L167
[`gpu_3d.cpp:119`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L119
[`gpu_3d.cpp:129`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L129
[`gpu_3d.cpp:2149-2159`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L2149-L2159
[`gpu_3d.cpp:2464`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L2464
[`gpu_3d.cpp:2593`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L2593
[`gpu_3d.cpp:2752`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L2752
[`gpu_3d.cpp:3118`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L3118
[`gpu_3d.cpp:3544`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L3544
[`gpu_3d.cpp:4122`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L4122
[`gpu_3d.cpp:4262`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L4262
[`gpu_3d.cpp:4298`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L4298
[`gpu_3d.cpp:4352`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L4352
[`gpu_3d.cpp:4613`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L4613
[`gpu_3d.cpp:5261`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L5261
[`gpu_3d.cpp:5405-5407`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L5405-L5407
[`gpu_3d.cpp:5425`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L5425
[`gpu_3d.cpp:5436`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L5436
[`gpu_3d.cpp:5620`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L5620
[`gpu_3d.cpp:5852`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L5852
[`gpu_3d.cpp:5867`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L5867
[`gpu_3d.cpp:6045`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L6045
[`gpu_3d.cpp:6343`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L6343
[`gpu_3d.cpp:6644`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L6644
[`gpu_3d.cpp:724`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L724
[`gpu_3d.cpp:798`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L798
[`gpu_3d.cpp:90`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L90
[`gpu_3d.h:220-240`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.h#L220-L240
[`gpu_3d.h:278`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.h#L278
[`gpu_3d.h:342`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.h#L342
[`gpu_3d.h:369-371`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.h#L369-L371
[`gpu_3d.h:376`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.h#L376
[`headless_main.c:816`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/fe/headless_main.c#L816
[`interp.c:561-569`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp.c#L561-L569
[`interp.h:215`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp.h#L215
[`interp_glue.cpp:1902`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L1902
[`interp_glue.cpp:619`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L619
[`interpreter.cpp:286`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/arm/interpreter.cpp#L286
[`interpreter.cpp:511`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/arm/interpreter.cpp#L511
[`interpreter.cpp:524`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/arm/interpreter.cpp#L524
[`interpreter.h:74`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/arm/interpreter.h#L74
[`jit.c:1446`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1446
[`jit_emit.c:1387`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_emit.c#L1387
[`memory.cpp:2521`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/memory.cpp#L2521
[`memory.h:271`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/memory/memory.h#L271
[`src/core/cpu/interp_glue.cpp:2242`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L2242
[`src/core/jit/jit_emit.c:1589`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_emit.c#L1589
[`src/core/jit/jit_stubs.S:627`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_stubs.S#L627
[`src/noods/core/gpu/gpu_3d.cpp:80`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/gpu/gpu_3d.cpp#L80
[`src/video/geom/geom_arm.cpp:28-33`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/video/geom/geom_arm.cpp#L28-L33
