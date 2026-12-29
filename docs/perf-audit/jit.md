# The JIT, the interpreter fallbacks, and what they cost

Base: `ccf98d0` (main + PR #54). All line numbers are from that commit. Times are from the ARM926 model at 396 MHz with
`tools/calib/measured_timings.txt`. Not covered here: stores beside code, 2D registers, palettes, capture (another report).

**How to read the numbers**
- **MEASURED**: a prototype was timed against the base, at **link layout 0** unless it says otherwise. J1 and J2 together were also run at layout 1 (section J2).
- **COUNTED**: from a profile or a counter.
- **ESTIMATED**: worked out from the other two; the sum is shown.
- **JIT warm or cold:** every timed window starts 10 frames after a save state is loaded (the boot scenes from power-on), so the arena starts
  empty and the first frames include translation. No warm-only run (`SHIFT=300`) was made.

| Section | Question | Verdict |
|---|---|---|
| J1 | Untranslated instructions | **Build first.** MKDS loading -26 to -30%, mkds-boot -12%, nmap -39%, delve -2.7% |
| J2 | Translation cost and arena flushes | **Build second.** Four constants. With the same RAM MKDS's worst race-start frame falls from 302 to 218 ms; with 160 KB more a long Platinum session flushes once, not five times |
| J3 | Idle loops | Not now. The designed skip was never built, but only mph and one homebrew test would gain |
| J4 | Indirect branches | Closed. A return stack was built and measured: no gain |
| J5 | Event turn and slices | Closed. The old ideas still hold and are worth 0.02 to 0.1 ms |
| J6 | Byte and halfword loads | Closed. Only mph cares, and the stub is near its floor |

J1 and J2 were built and timed; the code is not in the repository. Raw log: [`raw/jit.md`](raw/jit.md).

---

## J1. Instructions that still go through C (NOT PROPERLY DONE)

Issue: [#66] (1.11).

### 1. What is wrong today

`classify()` ([`src/core/jit/jit_emit.c:172`]) decides what is translated. Four kinds that real programs run often are not:

| Guest instruction | Where it is refused | Path it takes |
|---|---|---|
| `SWP`, `SWPB` | `default`, [`jit_emit.c:296`] | `emit_fallback` ([`jit_emit.c:849`]) → `stub_fallback` ([`jit_stubs.S:109`]) → `jit_c_fallback` ([`jit.c:1939`]) → `jit_sys` ([`jit.c:1839`]) → `jit_sys_mem` ([`jit.c:1767`]) |
| ARM7 `SWI 3` (WaitByLoop) | [`jit_emit.c:254`]; only the table SWIs and the halt are taken | the same to `jit_sys`, then `interp_g_swi` ([`interp_glue.cpp:1118`]) → `HleBios::execute` ([`hle_bios.cpp:72`]) → `swiWaitByLoop` ([`hle_bios.cpp:146`]) |
| `MSR cpsr_fc` (mask 9, what `msr cpsr, rN` assembles to) | [`jit_emit.c:265`]: only masks 8 and 1 are taken | the same to `jit_sys`, then `interp_set_cpsr` |
| `LDRD`, `STRD` (ARM9) | `default`, [`jit_emit.c:296`] | `jit_sys_handles` ([`jit.c:1738`]) refuses them too, so `interp_run9` starts the interpreter for one record: `op_LDRD` / `op_STRD` ([`interp_run.h:479`], [`interp_run.h:487`]) |

**SWPB is a loading cost, not a lock.** An LZ copy loop of six instructions stores every byte it produces with SWPB. In MKDS it is at `0x0214D4FC`. The
same six words are in the RAM of acww, mkds, mph, nsmb and zeldaph. I take it to be the SDK's `MI_UncompressLZ8`; that name is inferred.

COUNTED from power-on to the end of the bench window (PC build):

| Game (frames) | ARM9 SWPB | ARM9 SWP | ARM7 SWI (3 in MKDS) |
|---|---:|---:|---:|
| mkds (2,449) | 4,830K | 3K | 401K |
| zeldaph (1,789) | 779K | 43K | - |
| acww (1,289) | 257K | 11K | 10K |
| platinum (19,349) | 131K | 21K | - |
| nsmb (3,689) | 45K | - | - |
| mph (2,689) | 21K | 3K | 334K |
| cvdos (4,689) | - | - | 261K |

I confirmed the number 3 only for MKDS (its wrapper is at ARM7 `0x038011A4`). For the other games the profile hides it (see Bugs).

MKDS runs its SWPBs in nine bursts, for example 716,566 in frames 1688-1719, about 22,000 a frame.

COUNTED per frame in the bench windows: mkds-boot 772 SWPB and 568 ARM7 SWI; zeldaph 72 SWP; acww 18 SWPB and 8 SWP; delve 552 MSR and 18
LDRD/STRD; nmap 1,314 STRD and 10 LDRD; speedtrap 61, spirits_ds 51 and traffic_escape 30 MSR; minecraftds 12 MSR and 3 LDRD/STRD. Elsewhere at most 4 a frame of these four kinds.

### 2. Numbers

| Window | Frames | Base ms | New ms | Change | Contents |
|---|---|---:|---:|---:|---|
| MKDS course load | 1482-1580 (98) | 64.10 | 45.05 | **-19.06** | all four |
| MKDS race start | 1684-1790 (106) | 66.76 | 49.09 | **-17.67** | all four |
| mkds-boot | 1-699 | 16.75 | 14.68 | **-2.07** | all four |
| mkds-boot | 1-699 | 16.75 | 15.97 | -0.79 | SWP/SWPB alone |
| delve | 1000-1299 | 76.63 | 74.58 | **-2.05** | all four |
| nmap | 100-399 | 16.59 | 10.11 | **-6.48** | SWP and LDRD/STRD |
| minecraftds | 400-699 | 28.99 | 29.07 | +0.08 | SWP and LDRD/STRD (noise) |

All MEASURED, layout 0, JIT cold at the start. Picture and sound hashes equal the base's in every row. The course load, measured a second time: base 64.06, J1 45.02, J1 and J2 together 43.12 ms; worst frame 214, 221 and 156 ms.

- Noise bands (`tools/speed/noise.txt`, last column, in ms): mkds-boot 0.309, delve 0.367, nmap 0.602, minecraftds 0.109. Every gain in the table is past its
  band, SWP alone on mkds-boot too; by function that one is `jit_c_fallback` -0.50, `jit_sys_mem` -0.36, `stub_fallback` -0.10 ms.
- In the course load the gain is `jit_c_fallback` -10.18, `jit_sys_mem` -7.47, `stub_fallback` -2.12 ms, against +0.55 ms of translated code.
- That window holds 1.546M SWPBs, so each one saves about **478 cycles**. ESTIMATED from that: 5.8 s less from power-on to MKDS's race, 0.9 s for
  zeldaph, 0.3 s for acww.
- `SWI 3`: about 1 ms of mkds-boot's gain (ESTIMATED from the functions that shrank).

### 3. How to build it

**Common steps**
1. [`src/core/cpu/cpu_select.h:41`]: beside `JCUT_HALT` (1) add `JCUT_SWP` 2, `JCUT_MSRFC` 4, `JCUT_WAIT7` 8, and preferably one for LDRD/STRD, 16. Set them all in
   `nds_jit_cut` ([`jit_emit.c:147`]). Headless `jitcut=1` then gives the old behaviour in the same binary.
2. [`jit_emit.c:21-23`]: add classes `JC_SWP`, `JC_LDRD`, `JC_STRD`, `JC_MSRFC`, `JC_WAIT7` at the end of the enum.
3. [`jit_prof.h:49`]: raise `JIT_PROF_CLS` from 40 to 44. The last class is the block heads', and `JC_WAIT7` would land on it.
4. Put the new emitters in section `.coldend` and `noinline`, as `emit_rec` is. They run only when a block is compiled.
5. Emit everything **in line in the block**. Add nothing to `jit_stubs.S`: the stub block is copied in front of the hot zone, so growing it moves every hot block (EXP-0069).

Host registers in translated code: r11 = the CPU state, r12 = the cycle budget, r4-r9 = guest r0-r5, r10 = guest r14, r0-r3 and lr free. The host's NZCVQ are the
guest's, so any test must save and restore them. `src_reg()` returns the pinned register or loads into the scratch you name; `put_reg()` writes back.

#### A. SWP and SWPB
Take it when: condition AL, not an `OP_COND` record, Rd, Rm and Rn all below 15, `nds_jit_native & 4`, `JCUT_SWP` set. Both CPUs. Emit, in order:
1. If `e->pend` is not 0, `emit_sub12` it and set `e->pend = 0`. The C case needs an exact budget.
2. `a` = `src_reg(Rn, scratch r0)`, `v` = `src_reg(Rm, scratch r1)`.
3. `ldr r3, [r11, #tlb]`; `mov r2, a, lsr #14`.
4. ARM9: `ldr r2, [r3, r2, lsl #2]`; `mrs lr, cpsr`; then for a byte `tst r2, #7`, for a word `tst a, #3` and `tsteq r2, #3`.
   ARM7: `mrs lr, cpsr`; `tst a, #0xF0000000` (byte) or `#0xF0000003` (word); `ldreq r2, [r3, r2, lsl #2]`; `tsteq r2, #7` (byte) or `#3` (word).
5. `bne SLOW` (patched later).
6. Word only: `bic r2, r2, #7`.
7. `ldr{b} r3, [r2, a]`, then `str{b} v, [r2, a]`.
8. Only if `jit_log_stores` (test builds): push r2, r3, r12, lr; set r3 = v (`& 0xFF` for a byte), **then** r1 = a, r2 = size, r0 = r11; `blx` to `interp_g_log_store`; pop.
9. `msr cpsr_f, lr`; `put_reg(Rd, r3)`; `b DONE`.
10. SLOW: `msr cpsr_f, lr`; `emit_fallback(e, x)`; then add `jit_static_cycles(record)` back to r12.
11. DONE. The main loop's `e->pend += jit_static_cycles(...)` ([`jit_emit.c:1305`]) then charges the record once on both ways.

Words the fuzz has verified (`a`, `v` = host register numbers): `mov` E1A02720|a; `ldr r2` E7932102 (EQ 07932102); `mrs lr` E10FE000; `msr cpsr_f, lr` E128F00E; `tst a,#3` E3100003|a<<16; `tst a,#0xF0000000`
E310020F|a<<16; `tst a,#0xF0000003` E310023F|a<<16; `tst r2,#7` E3120007 (EQ 03120007); `tsteq r2,#3` 03120003; `bic` E3C22007; `ldrb` E7D23000|a; `ldr` E7923000|a; `strb` E7C20000|v<<12|a; `str` E7820000|v<<12|a.

What stays as it is:
- **Cycles:** the record's own (2 on the ARM9, 4 on the ARM7, then shifted by `arm7`), charged once.
- **Invalidation:** a page with cached code is write-slow in the TLB, so a store that could hit code always takes the C case.
- **Epochs, snapshots, slice end:** `jit_c_fallback` checks them as today. The fast way touches plain memory only and cannot change them.
- **Links and save states:** none involved; no new state.

#### B. ARM7 SWI 3
Copy `emit_swi7` ([`jit_emit.c:866`]), which already does this for the table SWIs.
1. New function beside `hle_bios_swi7_halt` ([`hle_bios.cpp:829`]), in `.coldend`: true if the ARM7's BIOS uses `swiTable7` and entry `min(num, 0x20)` is `swiWaitByLoop`.
2. A test function like `jit_halt_kind` ([`jit_emit.c:150`]): ARM7 only, AL, not `OP_COND`, not under lockstep. Decode the number as it does (both word forms).
3. In `classify()`, ask it after `jit_halt_kind` and before the table SWIs.
4. Emit: `emit_gcycles`; `mrs r3, cpsr`; `ldrb r1, [r11, #jit_iod]`; `cmp r1, #0`; `beq C`; `h` = guest r0; `cmp h, #0x10000`; `bhs C`; `msr cpsr_f, r3`; `sub r12, r12, h, lsl #(2 + arm7)`; guest r0 = 0;
   `emit_exit_code` with `pend + (3 << arm7)` cycles to the next instruction, `JE_CHECK` if the record is `OP_S_SWI`. At C: `msr cpsr_f, r3`, `emit_fallback`, `e->fallthrough = 1`.
5. Handle it where `JC_SWI7` is handled ([`jit_emit.c:1195`]), so that the main loop does not charge cycles again.

The time is right because `swiWaitByLoop` only clears r0 and returns 4·r0 + 3. `jit_iod` clear (GBA mode, or the test store log) and counts of 0x10000 and more stay in C.
What stays: the global time is written before the call as today (`emit_gcycles`); the flags are saved in r3; the exit is an ordinary direct exit, linked and undone like any other; the checked entry it leads to ends the slice when the budget is used up.

#### C. MSR cpsr_fc
Take it when: `x->rs == 9`, not the SPSR form, immediate or Rm below 15, `(nds_jit_native & 65) == 65`. Emit:
1. `cond_open`. `hv` = the value (r0 for an immediate).
2. The flag byte as in `emit_msr_flags` ([`jit_emit.c:475`]) but **without** its `emit_gcycles`: bits 26:24 into the state's `cpsr` word, then `msr cpsr_f` with the value masked by 0xF8000000 only.
3. r0 = the value, then exactly what `JC_MSRC` does ([`jit_emit.c:1262`]): r2 = `e->pend - 1`, `bl` `JS_MSRCF`, `add_site(e, i, JIT_TAIL_NONE)`. The stub writes the time itself.
4. `cond_close`.

The control byte must come last: it can enable an interrupt and leave the block, and the flags must be in place by then. `add_site` is defined further down, so declare it first.
What stays: cycles, the epoch check, the bank switch and the slice end are `stub_msrcf`'s and `jit_c_msr`'s, as for `cpsr_c`. Bit 24 must never reach the host's flags (it is the ARM926's J bit), hence the mask.

#### D. LDRD and STRD (ARM9)
Run them as a two-register LDM/STM through the existing block stubs.

Take it when: `nds_jit_native & 16`, ARM9, Rd at most 12, Rn below 15, a register offset below 15, and with writeback Rn is neither Rd nor Rd+1. Emit:
1. `cond_open`. Mode = `x->sub & 3` (0 offset, 1 pre, 2 post); bit 2 = register offset, `IPF_NEG` = subtract; otherwise `x->imm` is signed.
2. The new address goes to r0 (offset, pre) or r3 (post). Pre: write r0 to Rn. Post: r0 = the old base, write r3 to Rn.
3. `add r1, r0, #4` (the last word's address).
4. `bl` `JS_BLKR` for a load, `JS_BLKW` for a store, or `JS_BLK_SLOW` for a store when `jit_log_stores` is set. Then `add_site(e, i, 0)`.
5. The stub returns r0 = host address. For each word move `[r0, #4k]` to or from the guest register, through r2 if it is not pinned.
6. Set the site's `tail` to the number of words emitted in step 5. `cond_close`.

`jit_c_block` ([`jit.c:1666`]) must learn the record: for these two ops the list is `3 << Rd`, the count 2, never the user bank, and it must skip its late base writeback, which the emitted code has done. Replace its uses of `x->rs` as the
count, and give `jit_ioblk_try` ([`jit.c:1517`]) the list and count as arguments. That matters: nmap's STRDs go to the divider's 64-bit registers and get the block I/O thunk.
What stays: 2 cycles, charged by the main loop; the block stubs do not touch the flags; code pages, unaligned addresses and page crossings go to `jit_c_block`, which finishes both words before it checks the epoch, a snapshot or the end of the slice.

### 4. Traps and dead ends
- **Do not build SWP as a call to the load stub and one to the store stub.** A slow load can end the slice, which resumes after the record, and the store would be lost.
- **The ARM7's TLB covers only 256 MB** (2^14 entries). Without the top-nibble test the probe reads past the table. The ARM9's covers 4 GB.
- `emit_fallback`'s C case charges the record's cycles itself. Forgetting to give them back counts them twice.
- LDRD/STRD gives retail games nothing in these scenes. It is for homebrew built with GCC.
- `classify()` grew by 372 bytes and moved other functions: 67 for SWP alone, about 206 for all four (`tools/speed/moved.py`). I did not check each for heat. A second layout is needed.
- `jit.c` and `jit_emit.c` have no PGO profile, so editing them does not cost one.

**A follow-up, not built:** run the whole LZ copy loop as a native template (`jit_tpl.c`, `jit_tpl_arm.S`, as in EXP-0117), keyed on the loop's six words. ESTIMATED -2 ms a frame of the remaining 45 in the course load
(about 15,800 bytes a frame at about 60 cycles each now). Only after A, which removes most of the cost.

### 5. How to test it
- **Fuzz:** the generator in `tests/suites/block_interp/block_interp.c` has no SWP. Add a class: random Rn, Rd, Rm (equal ones included), byte and word, all alignments, now and then a code page and, on the ARM7, an address from 0x10000000.
  Call it beside `mult(cpu, 8000)`. The prototype passed: `swp` 19,926 cases, `ldrd_strd` 6,473, `msr` 7,322 (random masks, so mask 9 is in), `swi_hle` 2,499; 498,854 checks in `jit_fuzz`, 0 failed.
- The fuzz runs with the store log on, so STRD's fast store and `SWI 3`'s in-line way are **not** exercised by it.
- **SWI 3:** extend `tests/suites/jit_swi7/guest.S`: two `swi 3` an iteration (r0 = i & 63 in ARM state, i & 31 in Thumb) and one r0 = 0x10001 at i = 700. Regenerate with `bash tests/suites/jit_swi7/mkguest.sh` from the repository's root (`build/tmp`
  must exist). Run once more with `JCUT_WAIT7` clear, compare the states, and check on ARM that the C cases fall by two an iteration. Passed: 96 checks.
- **Suites:** also passed: `jit_halt`, `block_interp`, `jit_mem`, `tlb`, `irq_fast`, `jit_cpsr`, `code_invalidate`. Still to run: `jit_smc`, `jit_determinism`.
- **Loading windows:** no bench scene contains the course load. Save a state with the PC build and MKDS's bench arguments at frame 1472 (`savestate=1472:FILE`), then time it with `measure=1482`, last frame 1580. Race start: state 1674, `measure=1684`, last frame 1790.
- **Bit-identical:** every frame (`hash=all`), the sound, and a save state near the end, with `jitcut=1` against the default.

---

## J2. Translation cost and flushes (NOT PROPERLY DONE)

Issue: [#67] (1.12).

### 1. What is wrong today

Before each new block `interp_build_block` tests whether the ARM9's record table is full ([`src/core/cpu/interp.c:650`]). If so, `interp_flush` ([`interp.c:516`]) empties the interpreter's cache and, through `jit_on_flush` ([`jit.c:693`]) and
`jit_do_flush` ([`jit.c:310`]), the whole code arena. The table holds 61,440 records ([`src/core/cpu/interp_glue.cpp:1223`]).

**The table fills when the arena is only a third full.** A record needs 32 bytes, 5.5 bytes of site tables (`jit_meta_words`, [`jit.c:108`]) and 10 to 12.7 bytes of code. The arenas are 2,048 and 512 KB (`src/core/jit/jit_config.h`).

COUNTED from power-on (PC build). The number of flushes is exactly records compiled / 61,440, rounded down, in all eight games:

| Game (frames) | Different ARM9 blocks | Recompiled after a flush | Share of compiles | ARM9 arena peak | ARM7 arena peak |
|---|---:|---:|---:|---:|---:|
| platinum (19,360) | 17,672 | 29,680 | 63% | 688 KB | 98 KB |
| acww (1,300) | 20,603 | 27,539 | 57% | 681 KB | 145 KB |
| mkds (2,460) | 14,918 | 13,271 | 47% | 679 KB | 190 KB |
| nsmb (3,700) | 11,563 | 5,841 | 34% | 719 KB | 135 KB |
| cvdos (4,700) | 7,121 | 2,381 | 25% | 677 KB | 177 KB |
| zeldaph (1,800) | 10,997 | 1,642 | 13% | 706 KB | 128 KB |
| sm64ds (4,400) | 10,198 | 1,588 | 13% | 698 KB | 171 KB |
| mph (2,700) | 5,537 | 0 | 0% | 629 KB | 130 KB |

The peaks are the PC build's; on ARM the stubs and the hot zone add about 76 KB.

**Other reasons for compiling a block twice are small.** Killed or replaced code: 0 on the ARM9 everywhere, 371 blocks on MKDS's ARM7. Hot-zone promotions: 0.5 to 0.8 a frame in the three boot scenes, 0 in platinum, nsmb and acww.

**A one-off flush in bench windows.** platinum, plat-walk-long, nsmb-map, nsmb-intro, acww and zeldaph show one more ARM9 flush of the JIT than of the interpreter's cache. By the code that is `gxq_jit_flush` ([`interp_glue.cpp:2276`]), when the geometry engine first
records after a state load; I did not trace it. It happens once a session, so it is a bench artefact.

### 2. Numbers

**One compile** (COUNTED in the model, windows of the baseline, JIT cold):

| Scene | Compiles a frame | ms a frame | µs a block |
|---|---:|---:|---:|
| platinum | 8.5 | 0.70 | 82 |
| plat-bag | 4.9 | 0.46 | 94 |
| nsmb | 3.0 | 0.32 | 106 |
| mkds | 2.4 | 0.48 | 199 |
| acww | 4.4 | 0.51 | 115 |
| cvdos | 2.8 | 0.26 | 93 |
| platinum-boot | 5.8 | 0.48 | 83 |
| mkds-boot | 9.5 | 0.79 | 83 |
| nsmb-boot | 6.1 | 0.51 | 83 |

That is 3,600 to 5,500 cycles a guest record (4,000 to 4,800 in platinum and the boot scenes). No function dominates. **51 to 59% of the cycles wait for instruction fetches** and 13 to 19% for data reads (six scenes): each block runs scan, decode, classify and emit, which do not fit the 16 KB instruction cache together.

**The worst frames are mostly repeats** (COUNTED; ms ESTIMATED at 4,000 to 4,800 cycles a record):

| Frame | Blocks | Records | Of them repeats | Hitch |
|---|---:|---:|---:|---:|
| acww 537 | 3,567 | 29,071 | 28,904 | 290-350 ms |
| nsmb 3030 | 1,855 | 20,284 | 9,259 | 200-250 ms |
| mkds 1768 | 1,767 | 19,798 | 10,137 | 200-240 ms |
| platinum 17591 | 1,249 | 8,725 | 8,717 | 90-105 ms |

**The new split** (86,016 records, 14,336 blocks, arenas 1,152 and 320 KB), MEASURED, layout 0:
- MKDS course load 64.10 → 62.37 ms (-1.73). Race start 66.76 → 64.98 (-1.79). Hashes identical.
- At the race start the worst frame falls from **302 to 218 ms**, and a second spike of 144 ms drops below 100.
- The heap's high-water mark falls by 128 KB. **No function moves**, because only constants change.

**With 90,112 records and 15,360 blocks**, COUNTED on the PC build, hashes identical:

| Game | Flushes | Recompiled blocks |
|---|---|---|
| platinum | 5 → 1 | 29,680 → 4,696 |
| acww | 6 → 2 | 27,539 → 7,651 |
| mkds | 4 → 2 | 13,271 → 6,868 |
| nsmb | 2 → 1 | 5,841 → 2,594 |
| zeldaph | 1 → 1 | 1,642 → 2,682 (worse: its one flush comes later and drops more) |

**J1 and J2 together, ordinary scenes**, MEASURED, layout 0 (band in brackets): mkds +0.28 (0.363), acww +0.09 (0.359), platinum +0.07 (0.086), nsmb +0.04 (0.156), cvdos -0.02 (0.209), mph -0.27 (0.272), mkds-boot -2.06 (0.309). Hashes identical.
At layout 1, whole windows (a later run): mkds +0.12, acww +0.16, platinum 0.00, nsmb +0.02, all inside their bands; mkds-boot -1.99, delve -2.29, nmap -6.18. Hashes identical. mkds's loss more than halves with another link order, which points to code placement.
The other scenes at layout 0 (a later run, whole windows): nmap **-6.33**, delve **-2.10**, speedtrap **-0.51**, zeldaph -0.37, jamclown -0.21, spirits_ds **-0.17**, traffic_escape **-0.15**, nsmb-intro -0.04, plat-bag -0.03, mkds-menu-L3 and sm64ds +0.02, nsmb-boot +0.04, plat-door +0.06, plat-walk-long and platinum-boot +0.07, nsmb-map +0.08,
nsmb-intro2 +0.13 (band 0.19), minecraftds **+0.15** (band 0.11; the same instructions, so placement). Bold = past the band.

### 3. How to build it
1. [`interp_glue.cpp:1223`]: `blk_maxblocks_jit9` 12,288 → 14,336 and `blk_maxrecs_jit9` 61,440 → 86,016.
2. `jit_config.h`: `JIT_ARENA9_KB` 2048 → 1152 and `JIT_ARENA7_KB` 512 → 320.
3. Rewrite the comment above the constants in `interp_glue.cpp`. It explains the old size by the 4 MB ROM cache on the calculator, which is why the total must not grow.

Everything else follows by itself: the site tables from `jit_meta_words`, the frontend's memory check from the same macros ([`src/app/heapneed.c:37`]), the test in `jit_determinism` too.

Choosing other sizes:

| Records / blocks | ARM9 + ARM7 arena | Total against today |
|---|---|---:|
| 61,440 / 12,288 (today) | 2,048 + 512 KB | 0 (6,616 KB) |
| 86,016 / 14,336 (measured) | 1,152 + 320 KB | -56 KB |
| 90,112 / 15,360 (counted) | 1,152 + 320 KB | +160 KB |
| 131,072 / 20,480 (not run) | 1,536 + 320 KB | +2,374 KB |

Formula: 37.5 bytes a record (both CPUs; the ARM7 keeps 20,480) + 66 a block + the arenas.

What stays as it is: cycles, flags, links, epochs and invalidation are untouched; the tables are not in save states. The ARM9's code room becomes 12.8 bytes a record after the stubs and the zone; the highest seen is 12.7. If a game needs more, the
arena fills first, `jit_compile` returns 0 and `jit_step` flushes: the same flush as today, only earlier.

**A next step, not built:** cut the instruction-fetch share by compiling a block and its direct successors in phases (scan all, decode all, emit all). If it halved the fetch stalls, a compile would cost about a quarter less (ESTIMATED).

### 4. Traps and dead ends
- **Do not shrink the table.** The source comment records that 32,768 records flush every frame in MKDS's race.
- The order tables index blocks with 16 bits, so stay below 65,536 blocks.
- The ARM7 needs up to 12.2 bytes of code a record: 20,480 records and the stubs take about 290 KB. Do not go below 320.
- For the phased compile: a successor may never run, and decoding it marks its page as code, which turns stores to that page into slow ones. Check first whether that can change where a slice ends; if it can, the output is no longer identical.

### 5. How to test it
- Suites: `noods_sizes` (heap limit) and `fe_mem` passed with J1 and J2 together. Still to run: `jit_determinism`, `heap_probe`.
- Sessions from power-on (platinum, acww, mkds) with frame and sound hashes against the base. They must be identical; the flush count is in the `jit: ARM9 blocks ... flushes N` line at exit.
- The two loading windows of J1, comparing the worst frames as well as the mean.
- On a calculator: that the ROM cache still gets its size.

---

## J3. Idle loops (NOT ADDRESSED; low priority)

Issue: [#89] (2.15).

### 1. What is wrong today
`an_is_idle_loop` ([`src/core/cpu/analyze.c:262`]) finds loops that only poll, and `an_scan_block` stores the answer in `b->idle` ([`analyze.c:353`]). **Nothing reads it** except two test suites. [`docs/DESIGN.md:236-238`] describes the skip and a `tools/idle_rank.py`; neither exists.

### 2. Numbers
COUNTED on the PC build in 25 bench windows. A pass counts only if a block is entered again **in the same slice with the same registers and CPSR** and nothing was stored, no system instruction ran and nothing time-dependent was read since. So this is what an exact skip could save:

| Scene | ARM9 instructions that only repeat | What is polled |
|---|---:|---|
| rockwrestler (homebrew test) | 93.6% (106,000 passes a frame) | DISPSTAT, `020001A4` and `020001B4` |
| mph | 7.9% (about 1,950 passes) | bit 0 of a word in RAM, `02103834` + `02103884` |
| mkds-boot | 2.7% | memory, no I/O register; not examined further |
| cvdos | 1.2% (695 passes) | bits of a halfword in RAM, `02066820` |
| acww | 1.0% (865 passes) | a word in RAM, `0211CBD4` |
| nsmb-boot | 0.7% | not examined |
| the other 19 | 0 to 0.1% | |

- The ARM7 has almost none. jamclown is missing: its counting run recorded no ARM9 activity.
- **The static rule is not a measure.** It flags 16% of nmap's ARM9 instructions, but those loops leave at the first test: 0 real repeats.
- mph: ESTIMATED about 1 ms of 47.9 (1,950 passes at about 220 cycles).
- rockwrestler: a slice holds about 18 passes (COUNTED) of about 81 cycles (ESTIMATED), some 21 ms a frame, of which about 16 of its 127 ms could go. Its larger cost is elsewhere: the ARM7 writes IPCSYNC 17,500 times a frame and each write ends a slice. The functions on that path take up to 67 ms, about 1,500 cycles a write.

### 3. A design, if a popular game turns out to busy-wait (untested)
For a loop inside one block:
1. When a block is compiled, take it if a direct branch goes back to its own start, the static rule holds for the records up to it, none of them but that branch is conditional, and **none reads flags the loop has not written first**.
2. At the taken branch, after its cycles are charged, with p = one pass's cycles: if the budget r12 is at least 8p, save the registers and flags as `emit_halt` does and call a C helper.
3. The helper computes each load's address from the registers. It goes on only if every page is fast to read in the TLB, or the address is one whose value changes only in an event or by the other CPU: DISPSTAT, VCOUNT, KEYINPUT, IPCSYNC, IPCFIFOCNT, IE, IF, IME.
4. It sets the budget to `(r12 mod p) - p`, the first negative value the loop would reach, and goes to the block's checked entry, which ends the slice as today.

This is exact because nothing else runs inside a slice: the same reads give the same registers, and only whole passes are left out. mph's loop spans two blocks and needs a different mechanism (a proof made at run time); I have not worked that out.

### 4. Traps
- Never skip loops that read timers, GXSTAT, the RTC, SPI data, card data, the FIFO's receive register or Wi-Fi registers.
- EXP-0007 rejected skipping because it would change the interleave. Whole passes do not; a jump to the next event (`DESIGN.md`'s `mvn r12, #0`) would.
- Switch it off under lockstep and with the store log.

### 5. How to test it
`idle_loop` covers only the static rule. Add a guest that polls RAM, DISPSTAT and a timer (which must not be skipped) and compare with the slice interpreter. Scenes: rockwrestler, mph, acww, cvdos. Frames, sound and states identical.

---

## J4. Indirect branches (closed: nothing to build)

### Today
`stub_ind_arm_f0` ([`src/core/jit/jit_stubs.S:1645`]) probes a 128-pair front cache, then a table of 1,024 two-way sets. Misses go to `stub_ind_walk` ([`jit_stubs.S:281`]). **EXP-0069 says the front cache was dropped; it has shipped since commit `dfc68d7`.**

COUNTED per frame, baseline windows (calls / ms):

| Scene | ARM look-ups | Thumb look-ups | Walks |
|---|---:|---:|---:|
| platinum | 2,890 / 0.31 | 1,075 / 0.10 | 327 / 0.22 |
| nsmb | 3,594 / 0.64 | 5 / 0.00 | 209 / 0.15 |
| nsmb-map | 9,756 / 1.18 | 11 / 0.00 | 72 / 0.06 |
| mkds | 6,514 / 1.39 | 34 / 0.01 | 372 / 0.26 |
| acww | 5,189 / 1.00 | 2,640 / 0.32 | 596 / 0.52 |
| zeldaph | 7,353 / 1.05 | 13 / 0.00 | 191 / 0.14 |
| mph | 2,735 / 0.43 | 0 / 0.00 | 26 / 0.02 |

### Return stack: good hit rates, no gain

| Scene | Front cache alone (COUNTED) | 8-entry stack + front cache (COUNTED) | Change with the stack on (MEASURED) |
|---|---:|---:|---:|
| platinum | 84% | 99% | +0.08 ms |
| nsmb | 66% | 96% | 0.00 |
| mkds | 57% | 97% | -0.10 |
| nsmb-map | 78% | 98% | +0.48 |
| acww | 66% | 95% | +0.12 |
| zeldaph | 76% | 97% | +0.20 |
| cvdos / sm64ds | 80% / 72% | 99% / 97% | not run |

- The hit rates come from 40-frame traces. The timing is an A/B switch in one binary, layout 0, whole windows; it was not repeated.
- **Design tried:** every ARM BL calls a stub that pushes the guest return address and the host address of a linked exit to it (16 pairs). Returns compare the top entry first and fall back to the front cache.
- **Why it does not pay:** the push is a call to a 10-instruction stub, 16 to 18 cycles (ESTIMATED), on every BL, and each call site grows by two words. That uses up what the better prediction saves.

### Also checked
- **Thumb table (128 sets):** 327 (platinum) and 604 (acww) misses a frame in the traces. 21 other index hashes give 313-344 and 585-643: the table is too small, not badly indexed. 512 sets would save about 200 walks a frame, 0.1 to 0.2 ms before their own data misses (ESTIMATED); EXP-0069 measured a larger table as a loss.
- **Code behind everything else (`.palext`):** does not help here. Translated code calls the arena's copy of the stubs, and a stub outside it runs from SDRAM (EXP-0065 measured +0.92 ms for one).

---

## J5. The event turn and slices (closed: too small)

COUNTED, baseline windows, ms a frame:

| Scene | ARM9 slices | `stub_run` | `stub_hit` calls / ms | Interrupts | Entry + return ms |
|---|---:|---:|---:|---:|---:|
| platinum | 466 | 0.32 | 4,944 / 0.15 | 124 | 0.57 |
| nsmb | 432 | 0.55 | 7,621 / 0.24 | 36 | 0.13 |
| nsmb-intro | 1,408 | 1.14 | 11,726 / 0.44 | 343 | 0.80 |
| mkds | 665 | 0.78 | 7,790 / 0.32 | 63 | 0.39 |
| acww | 1,140 | 1.19 | 13,495 / 0.48 | 306 | 1.55 |
| delve | 898 | 1.45 | 16,555 / 0.55 | 280 | 1.33 |

`stub_run` ([`jit_stubs.S:1385`]) costs about 190 cycles a turn on nsmb, spread over seven or eight small data misses. There is no hot spot. `jit_resume_peek` ([`jit.c:2732`]) is 0.00 to 0.10 ms everywhere but rockwrestler (8.6).

The old ideas, priced on today's code. Each figure is the whole cost of the loads concerned, so an upper limit:

| Idea | Where | platinum | acww |
|---|---|---:|---:|
| EXP-0009: no pc-word read at a slice end | `stub_hit`, `ldr r0, [lr, #-8]` ([`jit_stubs.S:76`]) | 0.021 ms | 0.100 ms (nsmb 0.045) |
| EXP-0065: the dispatcher's flags on one line | `jit_hle_irq_enter` ([`jit.c:2785`]) | about 0.01 | about 0.06 |
| EXP-0065: a mirror of the vector word's address | the same; the word's own load is all I could see | about 0.005 | about 0.05 |

The last two rows match loads to C lines by my reading of the disassembly. All three together are at most 0.04 ms on platinum and 0.2 on acww. The first is the only one worth folding into other work on `stub_hit`.

---

## J6. Byte and halfword loads (closed: only mph, and the stub is near its floor)

Issue: [#90] (2.16).

COUNTED per frame, baseline windows (thousands of calls / ms), all variants of each stub (`READ9`, [`jit_stubs.S:382`]):

| Scene | Byte loads | Halfword loads, both kinds | Word loads |
|---|---:|---:|---:|
| **mph** | **128.0 / 5.83** (12% of the frame) | 2.6 / 0.23 | 26.0 / 1.16 |
| minecraftds | 18.8 / 0.92 | 1.2 / 0.06 | 10.1 / 0.59 |
| delve | 7.8 / 0.58 | 1.4 / 0.15 | 16.8 / 1.56 |
| acww | 5.0 / 0.38 | 8.3 / 0.97 | 20.2 / 2.43 |
| nsmb-map | 4.8 / 0.34 | 9.7 / 0.79 | 30.6 / 2.33 |
| nsmb | 2.1 / 0.19 | 8.6 / 0.54 | 9.3 / 0.82 |
| mkds | 0.8 / 0.10 | 7.0 / 0.79 | 24.6 / 2.37 |
| platinum | 0.6 / 0.06 | 1.2 / 0.13 | 6.8 / 0.61 |

mph's come from the game's own code in ITCM (`01FFxxxx`), which looks like a movie decoder.

**Where 17.3 cycles go in `stub9_ld8`:** TLB pointer 1.0, shift 1.0, entry 2.1, `and` 2.0 (it waits for the entry), `bic` 1.0, the flag-free branch `add pc, pc, r3, lsl #3` 4.0 (3, and 1 for crossing a cache line), the load 3.2, `bx lr` 3.0.
- Saving and testing the flags instead, as the word stub does, comes to the same: that stub takes 18.4 cycles.
- Loading in line would save about 6 cycles a load (the call and return) but adds about 8 words a site. Not tested. W1.1's base guards in the roadmap are the better way to the same cost.

**A small tidy-up, not built:** `sub pc, pc, r3, lsl #2` jumps to the next word when r3 is 1 and to the one after when it is 0, so the slow branch can stand where the `nop` is now (`READ9`, `WRITE9`, [`jit_stubs.S:382-434`]).
- Saved: one word in each of the 9 byte loads, two in each of the 9 halfword loads, two in `stub9_st32` and `stub9_st16`, one in `stub9_st32_4` to `_7` (their slow path also moves the value to r1). Together 35 words, 140 bytes, out of the block that sits in front of the hot zone.
- For the stores r3 is 0 or 2, so shift by 1, not 2. `stub9_st8` cannot use it: its flag value can be 2, 4 or 6.
- ESTIMATED under 0.3 ms on mph and not visible elsewhere. Every stub moves, so judge it with `jit_fuzz` and `jit_mem` and over all scenes.

---

## Bugs and wrong documents
I found **no emulation bug** in this area, but I made no dedicated search for one beyond the suites above.

1. **JITPROF prints every Thumb SWI as number 0.** [`jit.c:1846`] reads `w & 0xFF` for Thumb, but a Thumb record's word is in ARM form, `0xEFnn0000` ([`thumb2arm.c:125`]). Use `(w >> 16) & 0xFF` for both, as `jit_halt_kind` does.
2. **`nds_kspan_room` in profiles is really `jit_g_write`.** [`tools/calib/pgo.py:102`] puts a linker label at the function's address, and the reports pick the label. It hides 6.0 ms on rockwrestler and 0.7 ms on acww. Rename it, or make the reports prefer function symbols.
3. **EXP-0069 says "dropped"** for a front cache that ships. Add a line on when it came back.
4. **[`DESIGN.md:236-238`]** describes idle-loop skipping and `tools/idle_rank.py` as if they existed.

## What I did not get to
- **Any run with a warm JIT**, and layout 1 for the scenes not named in J2 and for the two loading windows.
- Checked in a later run, J1 and J2 together, layout 0: every picture, all sound and the save state at the end are identical to the base program's in 14 scenes: mkds, nsmb, platinum, acww, zeldaph, mph, cvdos, nsmb-intro and plat-door (69-70 frames),
  nmap (160), minecraftds (460), delve (1,060), spirits_ds (1,460), speedtrap (2,460).
- `jit_smc`, `jit_determinism`, `heap_probe`.
- rockwrestler with J1 and J2.
- Anything on a calculator.
- cvdos: 169 of its 271 interrupt returns a frame go through C (`interp_g_finish_hle_irq` 0.36 ms, `jit_c_fallback` 0.37 ms). I did not look into why `stub_hleret` declines them.
- A native template for the LZ loop, the phased compile, the idle skip and the shorter byte stubs are ideas only.

[#66]: https://github.com/jadenmcdaniels/NDSpire/issues/66
[#67]: https://github.com/jadenmcdaniels/NDSpire/issues/67
[#89]: https://github.com/jadenmcdaniels/NDSpire/issues/89
[#90]: https://github.com/jadenmcdaniels/NDSpire/issues/90
[`DESIGN.md:236-238`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/docs/DESIGN.md#L236-L238
[`analyze.c:353`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/analyze.c#L353
[`docs/DESIGN.md:236-238`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/docs/DESIGN.md#L236-L238
[`hle_bios.cpp:146`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/hle_bios.cpp#L146
[`hle_bios.cpp:72`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/hle_bios.cpp#L72
[`hle_bios.cpp:829`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/noods/core/hle/hle_bios.cpp#L829
[`interp.c:516`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp.c#L516
[`interp_glue.cpp:1118`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L1118
[`interp_glue.cpp:1223`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L1223
[`interp_glue.cpp:2276`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L2276
[`interp_run.h:479`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_run.h#L479
[`interp_run.h:487`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_run.h#L487
[`jit.c:108`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L108
[`jit.c:1517`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1517
[`jit.c:1666`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1666
[`jit.c:1738`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1738
[`jit.c:1767`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1767
[`jit.c:1839`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1839
[`jit.c:1846`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1846
[`jit.c:1939`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L1939
[`jit.c:2732`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L2732
[`jit.c:2785`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L2785
[`jit.c:310`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L310
[`jit.c:693`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit.c#L693
[`jit_emit.c:1195`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_emit.c#L1195
[`jit_emit.c:1262`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_emit.c#L1262
[`jit_emit.c:1305`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_emit.c#L1305
[`jit_emit.c:147`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_emit.c#L147
[`jit_emit.c:150`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_emit.c#L150
[`jit_emit.c:21-23`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_emit.c#L21-L23
[`jit_emit.c:254`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_emit.c#L254
[`jit_emit.c:265`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_emit.c#L265
[`jit_emit.c:296`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_emit.c#L296
[`jit_emit.c:475`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_emit.c#L475
[`jit_emit.c:849`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_emit.c#L849
[`jit_emit.c:866`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_emit.c#L866
[`jit_prof.h:49`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_prof.h#L49
[`jit_stubs.S:109`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_stubs.S#L109
[`jit_stubs.S:1385`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_stubs.S#L1385
[`jit_stubs.S:281`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_stubs.S#L281
[`jit_stubs.S:382-434`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_stubs.S#L382-L434
[`jit_stubs.S:382`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_stubs.S#L382
[`jit_stubs.S:76`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_stubs.S#L76
[`src/app/heapneed.c:37`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/app/heapneed.c#L37
[`src/core/cpu/analyze.c:262`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/analyze.c#L262
[`src/core/cpu/cpu_select.h:41`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/cpu_select.h#L41
[`src/core/cpu/interp.c:650`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp.c#L650
[`src/core/cpu/interp_glue.cpp:1223`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/interp_glue.cpp#L1223
[`src/core/jit/jit_emit.c:172`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_emit.c#L172
[`src/core/jit/jit_stubs.S:1645`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/jit/jit_stubs.S#L1645
[`thumb2arm.c:125`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/src/core/cpu/thumb2arm.c#L125
[`tools/calib/pgo.py:102`]: https://github.com/jadenmcdaniels/NDSpire/blob/ccf98d03c627cd5b4fe4819a53860c3c4857d66e/tools/calib/pgo.py#L102
