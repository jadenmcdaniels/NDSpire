# ndspire (formerly nds4nspire) design

A Nintendo DS emulator for the TI-Nspire CX II, built as a DraStic clone for ARMv5.

Before this document was committed, the repository held only a handoff note and an empty `docs/` (commit 5137df1).

This document is the plan of record; `docs/BASELINE.md` holds the measured starting point. Every number in it is either measured (with where it was measured) or a target (with its basis). The budget arithmetic is in `tools/budget.py`; `python3 tools/budget.py` prints every fps figure in §1.3 and §5.

---

## 0. How this design was put together

Three designs were judged: port-seedless, drastic-plus-nspire and drastic-staged. Combined scores were:

| Design | Perf judge | Delivery judge | Total |
|---|---|---|---|
| drastic-staged | 7.0 | 8.0 | 15.0 |
| drastic-plus-nspire | 7.5 | 4.0 | 11.5 |
| port-seedless | 6.0 | 5.5 | 11.5 |

drastic-staged is the base. It starts from the only code measured to boot all three bench games: NooDS 4cb1439 under the speed-baseline harness 1ee2cbf (`docs/BASELINE.md`). From there it replaces subsystems with DraStic's design one at a time, and each replacement is checked against an oracle.

The following ideas from the other two designs are grafted on:
- From drastic-plus-nspire: the SRAM window with an SDRAM fallback; a 2D dirty skip; a 3D rate/quality governor; lazy ARM7; SMC invalidation per 32-byte granule; SWI HLE called from the JIT; a 2-frame pacer; an idle-PC ranking tool. (Its output fused with the rotation is kept only as an M5 experiment: PocketSNES measured band drawing slower, §2.3.)
- From port-seedless: a full 32-bit ARM9 TLB; a byte-exact SRAM table with a guard; a free-space check before every compile; P64 layout preservation with a layout-diff test; the calculator probe build; exhaustive Thumb and ALU tests; the gpSP C frontend and its look specification.

A second review found 38 defects in the first synthesis. All 38 fixes are applied below (two partially, with reasons); Appendix A lists each decision. The largest effects:
- The fps expectations dropped. The output turn costs 1.71 ms per shown frame, not 0.75 ms. NSMB's background layers are extended rotscale backgrounds, not text backgrounds. The memory stubs need one more instruction to strip flag bits and one more to mask unaligned loads. Platinum's edge marking has to be paid for.
- Cycle checks moved from block entries to branch sites, so event timing no longer depends on the state of the code cache.
- qemu-arm is not an ARM926: unaligned loads and the CP15 alignment trick cannot be tested there, so they ship only after a calculator self-test.

The judges' first-round findings and their fixes:

| Judge finding (against the base or a graft) | Fix in this design |
|---|---|
| The turn stays separate from rendering | Kept separate on purpose: PocketSNES measured 8-line bands turned straight into the portrait buffer slower than whole frames (12.0 vs 9.0 ms drawing, PocketSNES notes 325-345, EXP-0057). A fused band is an M5 A/B experiment; SRAM placement of the band or frame is M7 |
| SMC range invalidation only "if flushes > 2%" | Invalidation per 32 B granule from M4 on, with the old==new filter (§2.1) |
| No lazy ARM7, no 2D dirty skip, no 3D governor | Added at M6, M5 and M6 |
| NSMB geometry 0.27M is inconsistent | Recomputed as 0.13M from a stated basis (§5) |
| M8 assumes a ×0.9 CPI placement gain | Removed. Fps numbers count only instruction cuts; placement gains are reported once measured |
| The path is long and M1 renderer work gets thrown away | M2 changes are either permanent (SPU, DIV, VRAM slots, output) or small and exact. The video track starts at M2 on captured snapshots |
| The TLB index aliases 0x1xxxxxxx-0xExxxxxxx onto RAM | ARM9 uses a full 1 MB direct table. ARM7 aliases only in the lean profiles, where a debug build asserts it never happens (§2.2) |
| Host instructions per guest instruction is an unmeasured projection | M3 measures the instruction mix and register histogram and re-derives it; the gates are ≤ 8 at M4 and ≤ 5.7 at M6 |
| M2 is one big swap with a weak oracle | Split into M3a/M3b/M3c. Two of the three steps must be hash-identical; the last is a set of small flagged timing changes |
| Playable too late | The cheap NooDS fixes move to M2. Video is developed in parallel and merged at M5 with 3D included, so NSMB runs at about 28 fps at M5 |
| The end state is a C++/C hybrid | The NooDS pieces that stay are fenced behind one C header, built `-fno-exceptions -fno-rtti`, with no STL in hot paths |
| sizeof(Core) ≤ 10 MB is too tight | The M1 gate is ≤ 12 MB (expected 10.5 MB), with every cut listed |
| The frontend is from PocketSNES C++ | Built on gpSP's C UI modules, decoupled from the GBA core at M1 (WI-7). PocketSNES supplies only the platform kernels |
| drastic-plus-nspire leaves out the 0.63 ms fixed cost, charges geometry only on rendered frames, and has optimistic 2D/output | All budgets include 0.63 ms fixed, the measured 1.71 ms turn and geometry on every frame that submits it. Asm targets and measured C rates are given side by side |
| port-seedless: heap ~23 MB, whole-region SMC flush, free-BIOS SWIs until M8 | Lean profile 16.4 MB (extra-lean 13.9 MB), granule SMC, NooDS HLE BIOS from day one |
| P64 padding buys no speed and grows the cache footprint (perf) / is needed for raw offsets (delivery) | P64 only on cold structs ported verbatim; the hot structs are new and compact (§2.1) |

---

## 1. Goal and honest expectations

### 1.1 Goal

Real DS games boot and play on a **TI-Nspire CX II** at DraStic-class speed, look polished, and have DraStic's useful features. The older CX (132 MHz) is out of scope. At startup the program requires `is_cx2` (`nl_hwsubtype() == 2`, Ndless libndls.h:149) **and** a measured clock of at least 250 MHz (CX II: 396 MHz on battery, 288 MHz on USB; CX: 132 MHz). The LCD layout alone is not enough, because the HW-W CX is portrait too (pocketsnes `frontend/platform_nspire.cpp:445-448`). On anything else it shows one message and exits.

### 1.2 What the host allows (measured)

| Quantity | Value | Source |
|---|---|---|
| Cycles per DS frame | 396 MHz × 16.715 ms = 6.62M | 560,190 / 33,513,982 s per DS frame |
| Host instructions per frame | 2.1-2.9M at CPI 2.3-3.2 | an earlier feasibility study (not public) |
| Model conversion | 1M instructions = 6.515 ms at CPI 2.58 | pocketsnes `tests/calc_speed.sh:18-20` |
| Fixed frontend/IRQ cost | 0.63 ms per frame | pocketsnes `tests/calc_speed.sh:19-20` |
| Showing a frame | 2.0 ms per 256×224 shown frame (fitted); 1.7 ms measured at 432 MHz | calc_speed.sh:20; PocketSNES notes 367-369 , EXP-0057|
| Showing a 256×192 frame | **1.71 ms** (2.0 × 49,152 / 57,344 px) | derived from the line above |
| Same with the frame or band in on-chip SRAM | 0.86 ms target (M7, not counted until measured) | reads 1.8 vs 7.4 cycles/px, PocketSNES notes 224-230 , EXP-0057|
| Emulation time left at 60 fps | 16.715 − 0.63 − 1.71 = 14.38 ms = **2.21M instructions** at CPI 2.58 | |

The starting point is unmodified NooDS on the ARM926 model (1ee2cbf): NSMB 50.1M, Platinum 71.3M (frames alternate 30.4M / 112.3M) and MKDS 117.3M host instructions per DS frame. That is 17-46× too slow. Every figure below is that measured breakdown with each planned replacement applied. Measured kernel costs are used where they exist and stated targets where they don't. Every milestone re-measures them.

### 1.3 Expected speed (CX II, 396 MHz, on battery, layout L1, CPI 2.58)

From `python3 tools/budget.py`. "Speed" is emulated speed (100% = 60 DS frames per second); "shown" is frames drawn per second.

| Game (bench scene) | Release 1.0 (M6) | Tuned (M7: fastmem) | M6 at CPI 2.3-3.2 |
|---|---|---|---|
| NSMB, World 1-1 (2D layers + 3D Mario) | 46 fps with no skip (77% speed). Auto frameskip: 100% speed at ~31 shown fps; fs1: 100% at 30 shown | 50 fps with no skip (84%); 55 fps (91%) at 432 MHz; auto 100% at ~41 shown (50 at 432 MHz) | 38-51 fps with no skip |
| Platinum, Twinleaf Town (3D at 30 Hz) | 78% speed (3D at ~23 of the game's 30 fps); 90% with half-line 3D | 86%; 93% at 432 MHz; 100% with half-line 3D | 64-86% |
| MKDS, Figure-8 lap 1 (3D at 60 Hz) | Full detail: 25.6 fps (43%). Half-line 3D + geometry-lite: fs2 85% speed at 17 shown fps, fs3 91% at 14 shown | Half-line: fs2 97% at 19 shown, fs3 100% at 15 shown; fs2 100% at 20 shown at 432 MHz | Full detail 21-28.5 fps |
| Static menus and text screens | ≈ cost of the CPUs only (the 2D dirty skip suppresses redraw and flip) | same | |

Half-line 3D (the "with half-line" figures here and in §5's MKDS options) was built (M5 stage 3) and removed on
2026-12-06 with the player's 3D detail setting (EXP-0024; decision: exact 3D only). Those cells
are the plan's history; `tools/budget.py` no longer prints them.

What will not happen:
- MKDS-class games (3D at 60 Hz, 4-6K vertices and 60-75K pixel writes per frame) will **never** reach 60 shown fps on a CX II.
- At M6, MKDS spends 2.71M instructions per frame on CPU, geometry and system work before drawing anything: 18.3 ms. Even skipping every frame caps it at 91% speed until geometry-lite or the M7 levers apply.
- On USB power the calculator runs at 288 MHz, so everything is about 27% slower (PocketSNES notes 67-78, EXP-0057): NSMB 34 fps, Platinum 57%.

Not in these numbers: any CPI gain from code placement or the SRAM window, and the 0.85 ms per shown frame the SRAM output would save. They are reported once measured on the calculator.

---

## 2. Architecture: DraStic r2.6.0.4a rebuilt for the ARM926EJ-S

The end state has DraStic's structure throughout:
- a JIT that runs both CPUs as coroutines;
- a 16-slot delta-list scheduler;
- a lazily filled software TLB;
- lazy devices;
- 2D batched at VBlank;
- 3D in bands, rasterized only when dirty;
- frameskip that keeps emulated state exact.

The build-up is staged. At M1 and M2 the core is NooDS, shrunk to fit. From M3 on, NooDS parts are replaced one at a time. What is left of NooDS at the end:
- `cartridge.cpp`: cart protocol, KEY1, AUXSPI saves;
- `hle_bios.cpp` (with the `sqrt()` at hle_bios.cpp:218 replaced by an integer square root);
- direct boot (`core.cpp:266-293`);
- firmware synthesis (`spi.cpp:62-198`);
- `rtc.cpp`;
- `action_replay.cpp`;
- `src/ui/nds_icon.cpp`.

These stay as C++ behind one C header (`src/noods/devices.h`), built with `-fno-exceptions -fno-rtti` and no STL containers on hot paths. The NooDS interpreter, Gpu2D and Gpu3DRenderer stay too, but only in the PC build, as test oracles.

SeedlessDS-Core code is ported freely. Sixteen of its files use NEON or AArch64 intrinsics, among them depth_effects.c, span.c, compose.c, neon_helpers.c, texture.c, interp.c, blend.c, line.c, bg_affine.c, mixer.c, bg_text.c, geometry.c and matrix.c (counted with grep for vld1/vst1/vmlal/q-register types). Those files are **rewrites from their logic**, not ports; §6 marks each one.

### 2.1 CPU

**Shape.** Both CPUs run JIT-only on the calculator. Rare instructions (complex MSR, LDM/STM with `^`, undefined, CP15 writes) fall back to the C block interpreter, one record per call, the same way melonDS does (ARMJIT.cpp:397-468). The block interpreter itself is new C. It executes the analyzer's records, so it uses the same block boundaries, cycle charges and check points as the JIT. That makes it a bit-exact oracle for the JIT, and it is also the CPU of the x86-64 PC build.

**Front end** (`src/core/cpu/thumb2arm.*`, `analyze.*`; written from the ARM Architecture Reference Manual, ARM DDI 0100I, since #115; the first versions were ports of SeedlessDS-Core's):
- Thumb is re-encoded as ARM, so there is one ARM emitter. The two halves of a BL stay two records; the second one carries the whole target.
- The analyzer makes one record an instruction (kind, registers and flags read and written) and cuts the code into blocks:
  - static record buffers of the caller's, no heap;
  - at most 64 guest instructions, inside one 4 KB page;
  - a block ends at an unconditional branch, at a system or undefined instruction, and before the head of a loop inside it;
  - block contents depend only on the entry PC, the CPU kind and the guest code, never on IRQ state.
- Liveness and the idle-loop flag (`an_analyze`) have no user in the program yet; the tests hold them.
- Records are checked against instructions built from the manual's diagrams (`analyze_records`), the Thumb words against GNU as and an independent interpreter (`thumb2arm`).

**Ported struct layouts.** The hot structs are new, natively 32-bit and compact: CPU state, TLB, scheduler, block headers. Cold SeedlessDS code is converted to named fields as it is ported. Where a file has to stay close to verbatim, two things apply:
- it keeps its raw `rd*`/`wr*` constant offsets and its struct uses P64 pointer slots;
- the `layout` unit test diffs `offsetof` dumps between x86-64 (LP64) and arm-none-eabi.

This is needed because `rd_ptr`/`wr_ptr` copy 8 bytes (`mem_access.h:15-16, 23, 35`; 397 call sites), which would overrun on ILP32.

**Host registers (ARMv5, same layout for both CPUs; each CPU has its own state block):**

| Host | Use |
|---|---|
| r4-r10 | 7 pinned guest registers. AAPCS makes them callee-saved, so slow C calls preserve them for free. DraStic spills 7 registers per slow call (memhooks.S:28-33). |
| r11 | Base of the running CPU's TLB. The guest register file, CPSR/SPSR, cycle_mark, wake_flags, irq_pending, DTCM base and the lookaside pointer sit in the 4 KB just below it ([r11,#-k]), as in DraStic's arm.h:76-97 |
| r12 | Down-counting cycle budget. AAPCS makes r12 caller-saved, so every slow path pushes it with lr before a C call (+2 per slow call; DraStic does the same, memhooks.S:282, 420-427) |
| r0-r3, lr | Temporaries and stub arguments (r0 = address, r1 = value, r0 = result) |
| CPSR | Guest NZCV and, on the ARM9, Q. gpSP's masks widen from 0xF0000000 to 0xF8000000 (arm_stub.S:141-143, arm_emit.h:1218-1221) |

The initial pinned set is {r0, r1, r2, r3, r4, r5, sp} in both ARM and Thumb, so interworking needs no register reshuffle. M3 replaces it with the set from an execution-weighted register histogram of the three games. Per-mode maps, as in gpSP (arm_emit.h:170-243), are used only if the histogram gains more than interworking costs. For reference, gpSP's GBA data has r0-r7 at 95.4% of Thumb register references (arm_emit.h:127-166).

**Emission costs** (fast paths, executed host instructions per guest instruction). "Design" is the estimate this
plan was written with, and the CPU-M3-REPORT projection used it. "As built" is what M4 emitted, measured: the
translated words per record come from `tools/cpu/jit_dense.py` and its stage-1 counters (EXP-0007 MKDS, EXP-0009
NSMB, ARM9 code), and the stub fast paths are counted from `src/core/jit/jit_stubs.S`. qemu counts a conditional
instruction whose condition fails, so the counts include those. Start a projection from the "as built" column and
add the I-misses: they decided every M4 stage (docs/BENCH.md, "Predicted and measured"). After a JIT change that
moves a class, update its row with the new measurement.

| Class | Design | As built (M4, measured) | Notes |
|---|---|---|---|
| ALU, MUL/MLA/long multiply, CLZ, QADD/QSUB/QDADD/QDSUB, SMULxy/SMLAxy/SMULWy/SMLAWy/SMLALxy (DSP ops ARM9 only) | 1, condition field kept | 1.45-1.5 words a record (unpinned guest registers through the state block included) | +1 LDR per memory-resident source, +1 STR per memory-resident destination; a PC operand becomes a 1-2 instruction constant (gpSP arm_disect_imm_32bit, arm_emit.h:247-339). DraStic's AArch64 overheads all disappear: the b.cond skip (emit_alu_imm.c:41-56), carry merges (121-133) and shift helpers (memhooks.S:3328-3416) |
| PC-relative literal load | 1-2 | Since cpu4's literal folding (BENCH "cpu4: literal folding"): emit_const's MOV/ORR sequence, +1 STR when rd is not pinned. Before that, a stub9_ld32 call like any load | Folded to MOV/MVN/MOV+ORR or a per-block host literal pool (emit.c:951-982, 1485-1545). The literal's granule is marked as code; `main_ram_written_words` stops folding words that are written as data |
| LDR/STR/LDRH/LDRB/LDRSx to RAM | ~10 load, ~11 store | Call site 3.9-4.1 words, plus the stub. ARM9 stub: LDRB/LDRSB 8, LDRH/LDRSH 9, LDR 11 (it tests alignment with `tst`, so it saves and restores the flags), STR/STRH 9 (11 from a pinned source above guest r3), STRB 8. ARM7 stub: loads 11, stores 14-15 (flags saved, 256 MB range guard). About 12-15 in all on the ARM9 and 15-19 on the ARM7 | Every stub loads the TLB pointer (+1, CPU-M4-PLAN 9: the state block is not below the TLB). The ARM9 byte and halfword stubs branch through the pc on the flag bit, so they change no flags (CPU-M4-PLAN 9) |
| LDRD/STRD (ARM9) | ~12 | not measured separately | Split into two word accesses through one stub (memhooks.S:174-190); host LDRD needs 8-byte alignment |
| LDM/STM | 6 + n | LDM 11.5 words in the block (MKDS; NSMB 18.8), STM 10.4 (NSMB 10.7), plus 14 in stub9_blkr/blkw's page check; ARM9 push/pop through stub9_spia/spdb +4 (EXP-0089/0090). About 25 an LDM on MKDS (11.5 + 14) | Translated once, checking both the first and the last word's page (DraStic checks only the first, memhooks.S:1357-1369). DTCM transfers skip the SMC check, because the ARM9 never fetches code from DTCM |
| B/BL direct | 1-3 forward; +2 (flags dead) or +4 (flags live) when the exit carries a cycle check | Exit 2 words, check point or not; the check is the target's 3-word checked entry. BL 5.0 words. Block head + exits 7.5-7.9 words a block (MKDS 4 + 3.5) | Flags-dead `subs r12; blmi` is not used anywhere (CPU-M4-PLAN 9). Linked, 24-bit B, ±32 MB |
| BX, POP {pc}, LDR pc, MOV pc | ~12-16 on a hit, check included | ARM probe 12-13 on a first-way hit, 16-17 on the second way (Thumb +1), plus the call site. 1024 sets, 2 ways since stage 3 (EXP-0008). Hit rate 84-87% on the one-way 1024-slot table of stage 2, not remeasured on the two-way table | 256 entries missed 16-36% (CPU-M4-PLAN 9). Originally: a 256-entry lookaside per CPU (3 KB) probed flag-free with CLZ, a miss going to a 16K-bucket C hash. gpSP's 256 KB hash missed the 8 KB D-cache on nearly every lookup (gpSP notes 625-629, EXP-0058) |
| MRC p15 | 1-2 | C case (jit_sys) | Loads from the state block |
| MCR p15 | C call (~40-80, rare) | C case (jit_sys); c7 MCRs keep the slice since M4 stage 3 | TCM base/size rewrite TLB entries; c7,c0,4 and c7,c8,2 halt; c7,c5,x is used as an SMC hint |
| SWI | Direct C call into NooDS HLE | as designed | LZ77/Huff/RLE/BitUnPack/Diff/CpuSet/CpuFastSet/Div/Sqrt/CRC16 (hle_bios.cpp:111-806). Decompressors write through the page-chunked `bus_write_block()` (§2.2). IntrWait/VBlankIntrWait/Halt halt the CPU |
| Not in the design: slow (I/O) access | - | ~115-200 before the device's handler (M4 stage 1; per-site I/O thunks since stage 3) | MKDS 8.6K a frame at stage 1, the largest cost outside the translated code (EXP-0007) |
| Not in the design: slice switch | ~12 (coroutine) | 60-70 (stub_hit + stub_leave + stub_run's loop + the entry) | CPU-M4-PLAN 10 |
| Weighted target | ≤ 8 at M4, ≤ 5.7 at M6, ~4.1 with fastmem (M7) | M4 stage 1, translated code + stubs: 8.1 / 6.8 / 9.0 (MKDS / NSMB / Platinum; projected 6.37 / 5.46 / 6.35). All CPU buckets, memory stubs counted (BENCH stage 2, accounting B): 23.7 / 15.3 / 38.1 at stage 1, 22.0 / 14.7 / 35.4 at stage 2. Later stages were measured in model ms | NooDS measured 91.8-120.1 (ARM9) and 90.9-91.7 (ARM7) host instructions per guest instruction on the three games. 5.7 = the first synthesis's 5.3 + 0.4 for the flag-strip and alignment instructions in the stubs (review items 1, 2) |

**Memory stub** (shared, reached by `bl`). gpSP measured that shared stubs win on the 16 KB I-cache: translated code went from 488 to 315 KB and game time from 5.8 to 5.2 ms (gpSP notes 557-561, EXP-0058). A TLB entry is `(host − guest) | flags` with bit0 = read-slow, bit1 = write-slow, bit2 = ignore byte writes. The flag bits are stripped before the bias is used (DraStic shifts them out, memhooks.S:20-22). The word-load fast path:
```
ld32:  mov   r2, r0, lsr #14          @ 16 KB page index
       ldr   r2, [r11, r2, lsl #2]    @ entry = (host - guest) | flags
       tst   r0, #3                   @ unaligned: slow path rotates (no A-bit trick under qemu)
       tsteq r2, #1                   @ bit0 = read-slow
       bic   r2, r2, #7               @ strip the flag bits
       ldreq r0, [r2, r0]
       bxeq  lr
       b     ld32_slow                @ recomputes the entry from r0
```
- Word stores: `bic r0,r0,#3` (the ARM946 aligns STR), `tst r2,#2`, `bic r2,r2,#7`, `streq`. Halfword loads and stores clear bit 0 of the address (memhooks.S:269) and test #1 or #2. Byte loads test #1.
- Byte stores test `#6` (write-slow or ignore-byte), so ARM9 STRB to VRAM goes to the slow path, which drops it (melonDS NDS.cpp:2179-2182), while STRH and STR to VRAM stay fast.
- The slow path serves ARM9 I/O reads at 0x04000000-0x040000FF from the I/O mirror (DraStic memhooks.S:265-306).
- GX FIFO/command port writes (0x04000400-0x040005FF) go straight to the FIFO push (memhooks.S:640-660).
- Any other I/O write is a C call followed by `ldr; cmp; bne` on wake_flags (memhooks.S:426-439).
- **Unaligned word loads.** qemu-arm returns the ARMv6 value for an unaligned LDR with any `-cpu`, including arm926 and arm946 (0x55443322 instead of the rotated 0x11443322 for bytes 11 22 33 44 55..., measured with qemu-arm 10.2.1). So the shipped stub tests alignment and rotates in C. Clearing the CP15 c1 A bit would let the ARM926 rotate natively and save the `tst r0,#3` (−1 instruction per word load). It is enabled only after `calc_selftest.tns`, which runs jit_mem and jit_smc on the calculator, passes on real hardware (§8).
- M6 runs an A/B in the model per site class: a 7-instruction inline path against the shared stub.

**Cycles and checks.**
- Timing follows DraStic: the ARM9 is charged 1 cycle per instruction plus extras for loads, LDM registers and load-use interlocks (SeedlessDS-Core's analyze.c:165, 686-699, 824-827), plus a per-game ARM9 `extra_cycles` (emit.c:360-370). The ARM7 is charged ×2, in 67 MHz units. Each instruction's charge depends only on that instruction and the one before it in memory, never on where a block starts.
- Costs are summed at compile time. Every exit subtracts the cycles since block entry with one `sub r12,r12,#n`, or two SUBs when n > 255 or is not an ARM immediate.
- Each block has **one entry**. The deadline check sits at the exits of backward direct branches, calls (BL/BLX), indirect branches (BX, POP/LDM {pc}, LDR pc, MOV pc), SWI, and I/O writes that set wake_flags. There the subtraction becomes the check:
  - flags dead: `subs r12,r12,#n; blmi switch` (2 instructions);
  - flags live: `mrs r3,cpsr; subs r12,r12,#n; blmi switch; msr cpsr_f,r3` (4 instructions, no PC write).
- Forward direct exits only subtract. Every loop contains a backward or indirect edge, so every loop is checked.
- Because the checks belong to guest instructions, where an event fires depends only on the guest code. It does not depend on block boundaries, link state, the recursion limit, arena flushes, lookaside hits or where a save state was loaded. The `jit_determinism` suite (§9) proves it with a 64 KB arena, the lookaside off and state loads at random frames.

**Linking and invalidation.**
- Direct exits are linked by patching `((dest-(src+8))>>2) & 0xffffff`.
- **Every code write goes through `jit_write_code(addr, len)`**: new blocks, link patches, invalidation stubs and literal pools. It cleans the D-cache by line (`MCR c7,c10,1`), drains the write buffer (`c7,c10,4`) and invalidates the I-cache by line (`c7,c5,1`), as in gpSP nspire/nspire.c:507-561. A full flush uses the test-and-clean loop plus `c7,c5,0`. The MCR ops are compiled out under qemu, which cannot execute them, so the arm926 plugin counts instruction fetches from lines written since their last invalidate. That count must be 0 in the jit_* suites and every bench scene.
- Self-modifying code (SMC) handling:
  - Pages holding code carry the write-slow bit.
  - A store to such a page compares the old and new values first and returns if they are equal (memhooks.S:465-470).
  - It then tests a **code bitmap with 1 bit per 32 B granule** (16 KB per CPU for 4 MB of main RAM).
  - On a hit, only the blocks overlapping that granule are invalidated: their entry becomes `bl reenter; .word guest_pc`. Stale links and lookaside hits then fall into the lookup.
- DraStic instead flushes the whole main-RAM region (cache.c:1296-1319). gpSP measured about 30 ms to retranslate after such a flush (gpSP notes 479, EXP-0058), which would hitch Platinum on every overlay load.
- A block that invalidates itself resumes mid-block. The guest PC is found by binary search over the sorted block starts plus the block's resume table; this replaces the AArch64 prologue-marker scan (cache.c:1371-1390).
- ITCM code keeps up to 16 variants per address (cache.c:57-122).
- DMA writes, cheat writes and HLE BIOS writes run the same check.
- The ARM7 code bitmap is written by ARM9 and DMA stores too, because all three games load ARM7 code at 0x02380000 (ROM headers).

**Code arenas.** ~~They live in a nobits `.jit` section of the program image, so `bl` from translated code reaches the stubs (gpSP arm_stub.S:1041-1046).~~ (M4 stage 2: heap memory allocated when the JIT is switched on, each arena starting with a copy of the position-independent stubs, so `bl` reach never depends on placement and a program without the JIT carries no arena; EXP-0007.)

| Arena | Standard | Lean | Extra-lean |
|---|---|---|---|
| ARM9 main RAM | 2.5 MB | 2 MB | 1.25 MB |
| ARM9 other (WRAM, BIOS, VRAM) | 256 KB | 256 KB | 256 KB |
| ARM9 ITCM | 32 KB (moves into the SRAM window at M7) | 32 KB | 32 KB |
| ARM7 | 512 KB | 512 KB | 384 KB |

- Each arena is a bump allocator, and **every compile first checks free space against the worst-case block**. The reconstruction has no such check (emit.c:275-547).
- **Flushes happen only in the top-level dispatcher.** A compile reached from translated code (lazy linking, recursive target compilation) never flushes: when space is short it leaves the exit unlinked, sets `flush_pending` and returns to the dispatcher, which has no translated frame on the stack. The dispatcher flushes **all arenas of that CPU together** (so cross-arena links cannot go stale), clears that CPU's lookaside and hash, and then compiles.

**Idle and halt.**
- An idle loop gets `mvn r12,#0` before its back-edge check (emit.c:559-573), so the CPU skips to the next event.
- HALTCNT (io7.c:534-552), CP15 WFI and the HLE wait SWIs halt the CPU, and a halted CPU's slice is skipped (script.c:986-1000).
- `tools/idle_rank.py`, run on the PC build, ranks the hot backward loops in each game with their read/write sets. Loops whose only stores are benign go into a per-game idle-PC whitelist in the game DB, like gpSP's `gba_over.h`.

**Interleave.**
- The ARM9 runs to the head deadline; then a coroutine switch runs the ARM7 over the same slice: `stmdb r11,{r4-r10}`, mrs flags, store r12, swap r11, `ldmdb`. That is about 12 instructions and 25-30 cycles, against about 35 AArch64 instructions in DraStic (script.c:962-1000).
- The 128-cycle sync tick exists only while the ARM7 is awake (sched.h:14, sched.c:291-333). Per game it can be raised to 256/512/1024. Raising it breaks IPC-heavy games, and an ARM9 halt does not remove it (arm.c:198-204), so it is a per-game setting only.
- **Lazy ARM7** is a per-game option: no tick at all, and the ARM7 catches up only at events or when the ARM9 writes IPCSYNC, IPCFIFO, IE/IF or WRAMCNT. Those writes set the "shorten slice" wake flag.

**ARM7 (ARMv4T mode).**
- CLZ, BLX, BKPT, QADD, SMULxy and LDRD decode as undefined (ARM DDI 0100I: ARMv5T and ARMv5TE added them).
- LDR to PC and LDM with PC do not interwork; the mode is forced (DraStic emit.c around 1325-1360).
- MULS leaves C undefined (the ARMv5 ARM9 leaves it unchanged).

### 2.2 Memory

**Software TLB.** This replaces DraStic's 64-bit entries over 2 KB pages, which need 16 MB per CPU (bus.h:69-73).
- Pages are 16 KB, the smallest DS remap unit (VRAM F/G/I, DTCM, shared-WRAM halves).
- An entry is `(host − guest)`, which is 16 KB-aligned, OR'd with flags: bit0 read-slow, bit1 write-slow, bit2 ignore byte writes. Every fast path strips them with `bic r2,r2,#7` (§2.1). One table per CPU instead of separate read and write tables costs that one instruction per access (about 0.04M per frame on NSMB) and saves 1-2 MB of heap.
- The table is initialised to the "unfilled" value **3** (read-slow and write-slow, so the first load or store fills it; 1 MB, about 2 ms once at start). Read-only pages (BIOS) are `bias|2`, I/O, palette and OAM `3`, ARM9 VRAM `bias|4`.
- Filling is lazy, and a remap clears only the affected entries, using DraStic's group/page bits (pagetable.c:12-100). NooDS walks every page of 0x06000000-0x07000000 on each VRAM remap (memory.cpp:423, 691-692), which cost Platinum 0.96M instructions per frame.
- **ARM9:** full 32-bit index, 2^18 entries = 1 MB, so nothing aliases (0xFFFF0000 BIOS has its own entries).
- **ARM7:** 1 MB in the standard profile. The lean profiles use 64 KB with the index `(a<<4)>>18`, which takes 2 instructions (`mov r2,r0,lsl #4; mov r2,r2,lsr #18`), +1 per ARM7 access. ARM7 code never touches addresses at or above 0x10000000; the debug build uses the 1 MB table and asserts this.
- Behind the TLB sit DraStic's region descriptors (direct / translated / handled / ignored, `bus.c:98-480`) and the VRAM slot callbacks (`bus.c:1509-1567, 1737-1814`).
- **Bulk writes** by HLE decompressors, DMA and cheats go through `bus_write_block(cpu, addr, src, len)`. It splits at 16 KB slot boundaries, writes through the slot pointers, marks SMC granules and sets the 2D dirty bits, so no raw-pointer write bypasses SMC or dirty tracking.

**ARM9 map:**
- ITCM 32 KB, mirrored from 0.
- Main RAM 4 MB at 0x02000000, mirrored ×4 through repeated entries, so mirrors cost nothing.
- DTCM 16 KB, overriding the entries under its CP15 base.
- 0x03: shared WRAM per WRAMCNT.
- 0x04: I/O.
- 0x05 palette and 0x07 OAM: always slow (2 KB mirrors; display-time writes are queued anyway).
- 0x06: VRAM through DraStic's 1024 × 16 KB slot table (vram.c:412-415, 586-1000). Overlapping banks go through a slow handler that ORs reads and writes all banks (melonDS GPU.cpp:575-584); DraStic lets the last mapping win (vram.c:675-685), which is not what hardware does. Unmapped slots read as zero (DeSmuME MMU.h:622-631).
- 0x08-0x0A: GBA slot, empty. Hardware returns open-bus values; NooDS returns 0xFFFFFFFF (memory.cpp:728-729). Until the flagged switch after M3b the TLB copies NooDS.
- 0xFFFF0000: HLE BIOS page, with the cart logo plus CRC at BIOS+0x20 because Platinum's Pal Park check reads it (DeSmuME NDSSystem.cpp:2391-2393).

**ARM7 map:** BIOS (HLE), main RAM, shared WRAM / ARM7 WRAM mirror, ARM7 WRAM 64 KB at 0x03800000, I/O, Wi-Fi as plain RAM (io7.c:716-719), and VRAM C/D when mapped.

**On-chip SRAM window** (from M7). One fixed virtual range, 64 KB-aligned inside the program image, all in one 1 MB section. PocketSNES's mover remaps its 4 KB pages onto SRAM through an L2 table at 0xA4008000 (platform_nspire.cpp:1302-1576); that mover has never run on hardware (PocketSNES notes 629-638, EXP-0057). If a crash marker exists, or the user turns it off, the same virtual pages stay in SDRAM, so no code differs.
- SRAM is write-through and about 4× faster on read misses: 1.8 against 7.4 cycles per pixel for 32-bit reads (PocketSNES notes 224-230, EXP-0057).
- **0xA4000000-0xA4007FFF is never touched**: the exception vectors, the OS interrupt entry, its sleep and clock code (0xA4001000) and the MMU L1 table at 0xA4004000-0xA4007FFF (PocketSNES notes 207-220, 286-295, EXP-0057). The debug build traps any pointer into it. Virtual address 0 maps the vectors, so a NULL write corrupts them silently; the debug build also traps writes below 0x1000.
- 0xA4035000 is left free for the clock switch.

| Window offset | Physical page | Size | Contents |
|---|---|---|---|
| +0x00000 | 0xA4009000 | 16 KB | Guest DTCM (16 KB-aligned for the TLB) |
| +0x04000 | 0xA400D000 | 32 KB | Guest ITCM |
| +0x0C000 | 0xA4015000 | 32 KB | Shared WRAM |
| +0x14000 | 0xA401D000 | 4 KB | Palette 2 KB + OAM 2 KB |
| +0x15000 | 0xA401E000 | 8 KB | Two lookasides (2 × 3 KB) + scheduler nodes and sched_t (~0.4 KB) + IPC rings |
| +0x17000 | 0xA4020000 | 16 KB | Hot code: memory stubs, dispatcher, coroutine switch, sched_advance, IRQ check |
| +0x1B000 | 0xA4024000 | 32 KB | ARM9 ITCM translation arena |
| +0x23000 | 0xA402C000 | 16 KB | 3D band: 8 lines × 256 px × 8 B (u16 colour, u8 alpha, u8 flags, u32 depth) |
| +0x27000 | 0xA4030000 | 4 KB | 2D output band: 8 lines × 256 × RGB565 (only if the M5 band A/B wins) |
| +0x28000 | 0xA4031000 | 4 KB | RGB565 palette shadows (2 engines × BG + OBJ) |
| +0x29000 | 0xA4032000 | 8 KB | Hot renderer kernels (tile rows, compose, spans) + 3D band polygon-ID plane (8 × 256 B = 2 KB) |
| (spare) | 0xA4036000-0xA403FFFF | 40 KB | Filled from measured `.misses` (ARM7 WRAM half, texture LUTs, more hot pages) |

That is 172 KB mapped, ending at 0xA4034000, plus 40 KB spare after the clock-switch page. All SRAM touched is saved at start and restored at exit (platform_nspire.cpp:335-399).

The CPU state block stays in SDRAM directly below its TLB so that r11 can reach both. It is D-cache resident in practice.

**SDRAM heap.** Probed at start with descending 1 MB mallocs (PocketSNES overclock.cpp:135-145); malloc returns NULL silently when short. The largest blocks are allocated first, all 16 KB-aligned. The probe picks the profile.

| Item | Standard | Lean | Extra-lean |
|---|---|---|---|
| Main RAM, VRAM 656 KB, WRAMs (SDRAM copy before M7), firmware 256 KB, BIOS images, I/O mirrors 2 × 4 KB (DraStic's are 32 KB, nds_state.h:25) | 5.0 MB | 5.0 MB | 5.0 MB |
| TLBs (ARM9 1 MB + ARM7 1 MB / 64 KB) + state | 2.0 MB | 1.1 MB | 1.1 MB |
| JIT arenas (in `.jit`) + block headers, hash, resume tables, SMC bitmaps | 3.9 MB | 3.3 MB | 2.4 MB |
| 2D: deferred queues 2 × 0x2000 × 12 B (with an overflow fallback), per-line OAM lists 2 × 120 KB (extra-lean: rebuilt per line), masks | 0.45 MB | 0.45 MB | 0.21 MB |
| 3D: double-buffered poly/vertex RAM 0.45 MB, texture cache 1.0 / 0.75 / 0.5 MB, 3D frame 144 KB | 1.6 MB | 1.35 MB | 1.1 MB |
| 3 portrait LCD buffers | 0.45 MB | 0.45 MB | 0.45 MB |
| Save memory (≤ 512 KB for the three games), state streaming, thumbnails | 0.75 MB | 0.75 MB | 0.6 MB |
| Program image (code + data) + libc | 2.0 MB | 2.0 MB | 2.0 MB |
| **Subtotal** | **16.2 MB** | **14.4 MB** | **12.9 MB** |
| ROM page cache | 8 MB | 2 MB | 1 MB |
| **Total** | **24.2 MB** | **16.4 MB** | **13.9 MB** |

For comparison, NooDS's Core is 49.5 MB and DraStic's `nds_t` is 59.2 MiB (core/nds_state.h:23); gpSP's ~11-12 MB runs on the calculator. The probe picks standard at ≥ 24.2 MB, lean at ≥ 16.4 MB, extra-lean at ≥ 13.9 MB. Between profiles the ROM cache takes the slack. Below 13.9 MB the program shows the probed size and exits.

**ROM streaming.**
- Card command 0xB7 becomes a memcpy from an LRU cache of 32 KB pages in 1 MB blocks with sticky pages (gpSP gba_memory.c:2333-2428).
- Cart DMA copies a whole 512 B block in one call (dma.c:584-605). Reads below 0x8000 are redirected (cart.c:804-818).
- A miss stalls emulated time and prefetches the next page in spare frame time.
- File formats: trimmed `.nds` or `.ndz`. The `.ndz` format is gpSP's `.gbz` idea (nspire_gbz.c, tools/gbz.py) with a DS header block (game code, banner, save type), and each 32 KB page stored as zlib-9 or raw. Sizes measured from the bench game dumps:

| Game | Used size (header 0x80) | .ndz |
|---|---|---|
| MKDS | 24.38 MiB | 18.76 MiB |
| NSMB | 19.65 MiB | 14.03 MiB |
| Platinum | 99.76 MiB | 51.82 MiB |

- Platinum fits the ~90 MB of flash only as `.ndz`. All three packed come to 84.6 MiB, so in practice one or two big games at a time; a USB drive through nspire-usbms holds more.
- Estimated miss cost: about 7.6 ms read plus 1.9 ms inflate at 17.5 MB/s; about 15 ms for a raw page. The bench measures misses (§8) instead of assuming none.
- All three dumps have decrypted secure areas (0xE7FFDEFF at 0x4000), so direct boot needs no KEY1 table. An encrypted dump would need the real BIOS7 KEY1 table (cart.c:456-460, 863-871); `tools/ndz.py` refuses it.

### 2.3 Video

**Frame flow** (DraStic):
- Display-register, palette and OAM writes during lines 0-191 are stamped with VCOUNT and queued (deferred.c:5-17, io9.c:298-316, vram.c:31-58).
- All lines are drawn in one batch at line 192 (gpu.c:309 → line.c:26-127), with the queue replayed between lines.
- The renderer then stays resident in the I-cache instead of evicting the JIT 192 times per frame; gpSP got the same benefit on this CPU (gpSP notes 600-612, EXP-0058).
- Catch-up is forced earlier in these cases: HBlank DMA into VRAM, display modes 2-3 (gpu.c:62-73), the per-game `force_line_finish` flag (gamedb.c:70), a gpSP-style per-game "draw on VRAM write" store hook (nspire_lines.c), and **queue overflow**. DraStic's queue has no bounds check (deferred.c:8-16).
- The replay artefact at line.c:1068-1072 is reimplemented by intent, not copied.
- 3D is rasterized whole at line 214 (sched.c:215-226), and only when `render_dirty` is set (workers.c:60-66). Texture VRAM is read as it is at that moment; hardware finishes by line 144 and some games modify texture VRAM afterwards (melonDS GPU.cpp:1283-1288), which the per-game "snapshot textures at swap" flag covers.

**2D** (DraStic structure, ARMv5 kernels; M5):
- Palettes are converted to RGB565 shadows on write. Palette bit 15 becomes RGB565's sixth green bit for BG/OBJ but not for VRAM-display or FIFO modes (melonDS GPU2D.cpp:30-43), and redundant writes are dropped (vram.c:31-105).
- Text BGs are decoded per tile row: one map read plus one 4bpp or two 8bpp words, 8 pixels unrolled, aligned loads only. All-zero rows skip their stores.
- **Identity extended-tile BGs** (rotscale BGs in 16-bit-entry tile mode with PA = 0x100, PB = PC = 0, PD = 0x100) take a text-style walk over 16-bit map entries with a wrap mask and the extended palettes. NSMB's shown engine is mode 5 with BG2/BG3 of this kind (DISPCNT 0xC8211F3D, BGCNT 0xB001 and 0xB40A, PA 256, decoded from the bench state); NooDS's drawExtended is NSMB's largest 2D cost at 7.9M per frame. DraStic's identity shortcut covers only bitmap BGs (bg_affine.c:257, inside `gpu2d_bg_affine_sample_bitmap_affine_line`).

| Kernel | Instructions per pixel | Status |
|---|---|---|
| Text BG, C port of bg_text.c:22-208 | 10.1-10.5 | measured in the study; code lost, re-measured in WI-3 |
| Text BG with mem_access.h's byte loads | 44.8 | same |
| Text BG, ARM asm | ~7 | target |
| Identity ext-tile BG, ARM asm | ~8 | target (WI-3 builds and benches it) |
| Generic affine BG | ~13 | estimate (review) |
| Packed 32-pixel-group compose, worst-case masks | 16.9 | study-measured, re-measured in WI-3 |
| DraStic's planar compose | 82 (not used) | study-measured |
| SWAR blend | 28.5 per blended pixel | study-measured |
| Planar blend | 51 (not used) | study-measured |

- Lines with no effect paint back to front straight into the RGB565 line. Lines with effects (BLDCNT, semi-transparent or bitmap OBJ, 3D alpha) use DraStic's layer order (compose.c:1832-1868), 256-bit coverage masks (2292-2425) and the packed compose, with SWAR blending only on blended pixels.
- Windows use cached X masks (planes.c:745-905). Window Y activation is evaluated every line even when windows are off (melonDS GPU2D.cpp:658-669).
- OBJ uses per-line, per-priority lists rebuilt on OAM change (obj.c:353-650).
- Affine BGs compute their visible span per line (line.c:972-1041); identity direct-colour BGs are zero-copy (bg_text.c:916-957). Affine reference points advance only while the layer is enabled, reload at line 262 and on register writes (melonDS GPU2D.cpp:638-655).
- Layer enable is delayed 2 lines; disable and forced blank apply immediately (melonDS GPU2D.cpp:566-573).
- VRAM is read through 16 KB slot pointers, about +0.3 instructions per pixel; DraStic used mmap aliasing (gpu2d/line.c:31-68), which Ndless does not have.
- The ext-palette path clears its mask; DraStic leaves stale bits (bg_text.c:183-184).
- **Hidden engine:** the engine whose screen is not shown gets a NULL framebuffer (gpu.c:161-207) and only replays its queue. It still renders when display capture needs it, but capture counts only if DISPCAPCNT is enabled **and** its destination bank is LCDC-mapped. MKDS issues captures to a non-LCDC bank during the course intro and black transitions (DeSmuME GPU.cpp:3474-3480), which would otherwise disable skipping. The bench counts effective captures per frame.
- **2D dirty skip** (from drastic-plus-nspire), driven by changes, not writes:
  - At frame open, the shown engine's VRAM, palette and OAM pages are armed write-slow.
  - A CPU or DMA write to an armed page compares old and new values; only a changed value marks the engine dirty and disarms the page. SDK games re-DMA palette and OAM every VBlank, so write-based marking would never skip.
  - Also dirty: 2D register writes that change a value, VRAMCNT and extended-palette mapping changes, master brightness, 3D texture or texture-palette writes and fog/toon/edge/clear register changes between swaps (when 3D is shown), a 3D swap with new geometry, cheats and state loads.
  - If the shown engine and 3D are both clean, nothing is drawn or flipped.
  - What it can reach, measured from per-frame hashes of the NooDS bench runs: Platinum's shown output repeats on 173 of 300 frames (an exact alternation), NSMB and MKDS on 0 of 300.
  - Test: every shown frame identical with the skip on and off, on all bench scenes.

**Output** (M2 plain, M5 tuned):
- The shown screen is drawn whole into a 256×192 RGB565 frame in SDRAM, then turned into the back portrait buffer in 8-line strips with PocketSNES's method, one 4-register STM per column (rotate.cpp:79-154, `rotate_block`). Budget **1.71 ms** per shown frame, from the measured 2.0 ms per 256×224 shown frame (calc_speed.sh:20).
- PocketSNES tried drawing in 8-line bands and turning each band straight into the portrait buffer; it was slower (12.0 ms drawing against 9.0 ms for whole frames, PocketSNES notes 325-345, EXP-0057). The fused band is therefore an **M5 A/B experiment**, kept only if it measures faster.
- M7 moves the frame strip (or the band) into the SRAM window: modelled at 1.8 (SRAM reads) + 3.0 (32-bit stores to the portrait buffer) + 2.1 (transpose: 8 LDRH + 4 ORR + 1 STM + 4 overhead per 8 px, rotate.cpp:91-97) = 6.9 cycles per pixel = 0.86 ms. Counted only after the calculator measures it.
- Master brightness is applied in the turn through 32-entry per-EVY channel tables, only on frames where it is non-zero.
- Flips are triple-buffered and tear-free, with an LCD_CURRENT poll (platform_nspire.cpp:763-853). The LCD refreshes at about 60 Hz against the DS's 59.826 Hz, so a frame repeats now and then. Borders are drawn once per buffer.

**Screen layouts on 320×240** (L1 and swap at M2; all at M5):

| Layout | Geometry | Rendered px | Notes |
|---|---|---|---|
| L1 Single 1:1 (default) | 256×192 at (32,24) | 49,152 | Swap key; "follow 3D screen" from POWCNT1 bit 15 (gpu.c:150-152); optional touch-peek (bottom screen shown while the pad is touched, back 0.5 s after release) |
| L2 Main + inset | 256×192 at (0,24) + 64×48 at (256,24) | +~1/16 | Inset drawn from every 4th line every 4th frame |
| L3 Side by side | 2 × 160×120 at y=60 | 2 × 120 sampled lines | ~1.25× L1 2D cost; 3D can render natively at 160×120 ("layout-scaled 3D", 19,200 px) |
| L4 Book | Calculator held sideways, 2 × 213×160 stacked | 68,160 | Written in the panel's own portrait scan order: no turn; keys rotated. The new "GP IPS" panel has a different MADCTL (Ndless lcd_compat.c:326-335): on it L4 falls back to the turned path |
| L5 Book single | 240×180 | | |

**3D geometry** (M6; developed from M2):
- Untimed, batched GX FIFO as a fixed ring (gxfifo.c:1309-1520), with SWAP_BUFFERS stopping execution (968-974).
- GXSTAT never reports busy (io3d.c:20). The CAM/YAJ halt-after-SWAP hack is kept (gamedb.c:46, ~61).
- GX FIFO DMA is decoded in place (dma.c:160-162, 344-575).
- **Semantics and oracle: melonDS GPU3D.cpp**: matrix stack, `CalculateLighting` bit-exact (1438-1529), Box/Pos/VecTest (1532-1663), the viewport transform with the 32-bit divider that halves its operands when W > 0xFFFF (1090-1121), W normalisation (1252-1316), and the stable sort (2413-2451). NooDS divides in full int64 (gpu_3d.cpp:391-393), so after M6 geometry is compared with melonDS, not NooDS. Compared fields: screen X/Y, 24-bit Z or W, vertex colour, texture coordinates, polygon attributes, polygon list order, clip output, test results and RAM_COUNT.
- Batching comes from DraStic, rewritten from NEON to ARMv5 (§6):
  - lazy clip matrix (matrix.c:263-331);
  - 64-vertex batched transform with clip codes (geometry.c:1832-1925; the scalar rewrite measured 69.7 instructions per vertex in the study, code lost, re-measured in WI-3);
  - trivial reject and a 64-bit cull, with only straddling polygons clipped, using indices (poly.c:210-420).
- One reciprocal per vertex (CLZ + 256-entry table + Newton, about 15 instructions) is shared by X, Y and Z, followed by a correction step per quotient (about +8 instructions each) so the result equals the truncating divide exactly; melonDS uses up to 5 divides.
- Limits of 2048 polygons and 6144 vertices, enforced by truncation (geometry.c:1320-1363), with DISP3DCNT bit 13 set (melonDS GPU3D.cpp:1077-1082).
- **Geometry-lite**, a per-game flag. Geometry submitted during frame N becomes the image rasterized at line 214 of frame N (sched.c:210-219). So the skip decision for that image is committed at line 192 of frame N−1, about 1.1 frames ahead, and lite (matrix commands and tests only) applies only to geometry that feeds an image already marked skipped. Lite is off for a frame when the game reads RAM_COUNT or test results, and when no SWAP_BUFFERS happened in the previous frame (a game building one image over two frames). Test: shown-frame hashes identical with lite on and off under fs1, fs2 and auto.

**3D raster** (M5):
- Counting sort over 2048 indices in hardware order, then binning into 8-line bands (bands.c:1158-1302).
- Polygon classes: flat / constant-W / constant-Z / axis-aligned 1:1 blit (bands.c:1186-1250, poly.c:35-113).
- Reciprocal-table edge walk with 32-bit Z where its range allows (bands.c:40-205).
- Fused ARM asm span loops, specialised per flag set, with the depth test first. DraStic's float/NEON span.c, interp.c and neon_helpers.c are rewritten in integer math; their "non-NEON" fallbacks contain AArch64 `frecpe` (interp.c:113-131).

| Span kernel (fused) | Instructions per pixel | Status |
|---|---|---|
| Flat | 7.07 | study-measured, code lost, re-measured in WI-3 |
| Flat-colour textured | 18.1 | same |
| Gouraud textured | 38.1 | same |
| Depth-failed pixel | 13.1 | same |
| DraStic staged pipeline | 75.2 (not used) | study-measured |

- Perspective uses the hardware's 9-bit factor exactly every 8 px with linear steps between; melonDS GPU3D_Soft.h:84-140 is the oracle.
- Texture cache: 8-bit index plus 16-bit LUT for opaque formats, 4×4 → palette of at most 256 colours (texture.c:1443-1588), two-phase invalidation on bank remap (1972-2032), capped at 1 MB.
- **Anti-aliasing is not emulated.** All three games enable it (DISP3DCNT 0x001D MKDS, 0x0699 NSMB, 0x0039 Platinum: bit 4 set in each). The oracle runs with bit 4 masked off; AA-only differences are reported separately.
- Effects, done per band:
  - shadow volumes, which MKDS needs (DeSmuME rasterize.cpp:29-36);
  - **post-passes only over flagged pixels.** The span loops set a per-line coverage mask of pixels that carry the fog flag or an opaque polygon edge. Fog (NSMB: DISP3DCNT bit 7) runs a per-frame 128-step LUT over the masked spans only, about 8 instructions per pixel against melonDS's 68; clear-plane pixels have one depth, so their fogged colour is computed once per frame. Edge marking (Platinum: DISP3DCNT bit 5) compares a separate polygon-ID byte plane 4 pixels per word against the lines above and below, about 2 instructions per pixel over the 3D area plus ~15 per edge pixel. DraStic runs both over all 256 pixels of every line in NEON (depth_effects.c:201, 236, 420, 524, 628), about 0.39M (NSMB fog) and 0.59M (Platinum edge) per rendered frame in scalar code;
  - toon/highlight via LUT;
  - clear-image as a slow path.

**3D rate and quality governor** (M6):
- Rate: every frame, every 2nd or every 3rd, while 2D updates on every shown frame.
- Quality: Full; Fast (16-bit depth, no fog or edge marking); Half-line (alternate lines rasterized, about half the pixel and row cost; MKDS raster 2.55M → 1.28M). Half-line, the layout-scaled prototype and the player's Full / Half / Low setting were removed on 2026-12-06: Full (exact) is the only 3D.
- Auto mode picks the cheapest step that keeps the running average at or below 16.7 ms, with 1 s of hysteresis.

**Frameskip and pacing:**
- DraStic modes (pacer.c:38-185): none, manual 1-9, auto with cap 1-4 (default 2; 3 for MKDS-class games from the DB), and safe, which never skips while capture is effective and alternates frames in auto mode (pacer.c:135-150).
- The skip pattern is committed one frame ahead (needed by geometry-lite).
- On a skipped frame the queue is still replayed, geometry still runs (lite where flagged and allowed), and OAM scan, 2D drawing and 3D raster are skipped.
- Fast-forward renders 1 frame in 7 (pacer.c:60-69).
- Pacing runs on the 32768 Hz SP804 timer at 547.72 ticks per DS frame (560,190 / 33,513,982 s). The timer at 0x900C0000 is reprogrammed and restored on exit; the second one (0x900D0000) belongs to the OS (platform_nspire.cpp:556-562, 1015-1031).
- The pacer averages over a 2-frame window, which absorbs Platinum's alternating ~11 ms / ~32 ms frames, and skips only when more than one frame behind. There is no audio to sync to.

### 2.4 System

**Scheduler** (M3c):
- SeedlessDS core/sched.c's 16-slot delta list (sched.h:7-37; insert/remove 33-91; advance 362-390), with u32 frame-relative wrap-safe times in 67 MHz ARM9 cycles. The nodes and sched_t live in the SRAM window from M7.
- A line is 4,260 cycles: 0xC00 (sched.h:14, SCHED_SCANLINE_CYCLES) + 0x4A4 (gpu.c:30, DELAY). A frame is 263 lines. Line hooks:
  - 192: VBlank IRQ, 2D batch, `fe_vblank()`, save tick, cheats;
  - 214: pacer and 3D raster;
  - 261: VBlank flag clear;
  - 262: frame open and display-start DMA (sched.c:158-227).
- VCOUNT match is evaluated once at line start (sched.c:229-248).
- Slices are driven by events only. melonDS's 64-cycle cap costs 2.15M instructions per frame on this CPU even with both CPUs idle (NDS.cpp:52, measured in the study).
- During M3c-M5 the NooDS devices are re-hosted on the delta list through a 32-slot adapter that **keeps duplicate tasks and first-in-first-out order among equal times**, as NooDS's sorted vector does (`std::upper_bound` insert, core.cpp:370-374). ARM9_INTERRUPT alone is queued from 4 places (interpreter.cpp:267, 396, 470, 480). DraStic's devices replace them at M6, each under device unit tests and checkpoint screenshots.

**IRQs and I/O:**
- `irq_pending = IE & IF & -IME` is cached (sched.c:124-140).
- I/O side effects are reported through wake_flags (DMA, IRQ, earlier deadline, halt; memhooks.S:426-439, 1101-1170) instead of ending the block.
- 4 KB I/O mirror per CPU.
- Timers are computed on read (io9.c:96-115, timers.c:33-116).
- DIV/SQRT is computed on the first result read (io9.c:52-93), with a 32/32 fast path and an exact integer sqrt. NooDS divides on every write and uses double `sqrtl` (div_sqrt.cpp:47-160), which is 64-bit on ARM and wrong above 2^53.
- IPC SYNC/FIFO are fixed rings; a write ends the writer's slice.

**DMA:**
- Instant and split per region (dma.c:106-339), with 8-word LDM/STM loops, through `bus_write_block()`. Copies are bound by line fills: about 0.93 ms per 96 KB.
- TCM sources read 0 (DeSmuME MMU.h:711-716).
- The cost model is on only for flagged games (gamedb.c:16-29).
- Main-memory display uses a per-line pointer (dma.c:682-757).

**ARM7-side devices:**
- SPI completes instantly.
- Firmware is synthesized (NooDS spi.cpp:62-163) with the user's nickname, language, colour and birthday. The touch ADC conversion always matches the firmware calibration in use: with NooDS's synthesized firmware it is NooDS's (spi.cpp:188-193, which gives ADC = (x+1)·16); if DraStic's touchscreen code is ported, its calibration (touchscreen.c:7-10, firmware.c:113-120) comes with it in the same change.
- RTC: the Nspire RTC seconds register 0x90090000 plus localtime (gpSP nspire.c:564-620), or frame-derived for tests.
- Mic channel 6: LFSR noise while the blow key is held.
- Lid: EXTKEYIN bit 7 plus an IRQ on open.
- No ARM7 HLE. NooDS's hle_arm7.cpp:22-97 answers only touch and echoes everything else.

**Sound policy:**
- The CX II has no audio output, so nothing is mixed.
- SOUNDxCNT busy bits are emulated, because the SDK driver frees voices by them (mixer.c:117-122). One sound-timer tick is 2 ARM7 cycles = 4 ARM9 cycles (NooDS schedules a sample every 512 × 2 ARM7 cycles and adds 512 timer ticks per sample, spu.cpp:428, 467-470). For a one-shot channel, start records `end_cycle = now + 4 × (0x10000 − TMR) × samples`, with samples = (PNT + LEN) words × 4 for PCM8, × 2 for PCM16, and (PNT + LEN − 1) × 8 for IMA-ADPCM (the first word is the header). Busy reads as `now < end_cycle`. Looping and manual channels and PSG/noise channels stay busy until stopped.
- ARM7 timer-1 overflow drives an extra SPU mix in DraStic (timers.c:42-49); with no mixing there is nothing to drive, but capture-to-RAM games that depend on mix timing are listed as untested.
- NooDS's `emulateAudio=0` cannot be used: it stops channels from starting (spu.cpp:879) and still runs 547 sample events per frame (spu.cpp:428).
- This saves the measured 1.3-2.8% of host instructions in NooDS's SPU.

**BIOS and boot:**
- NooDS HLE BIOS is the default, including its 0xFF000000 IRQ-return trick (memory.cpp:156-197, interpreter.cpp:394-445). Its swiSquareRoot uses `sqrt()` (hle_bios.cpp:218) and becomes an integer square root.
- Exophase's BSD-2 free BIOS (melonDS/freebios; prebuilt `nds_bios_arm{7,9}_replacement.bin` in SeedlessDS assets) is the fallback. Real dumps are optional in `bios/`.
- Direct boot follows NooDS core.cpp:266-293.

**Saves:**
- The save type comes from game_database.xml (SeedlessDS assets; GPL-3.0, generated from melonDS's database), converted to a binary table of 8-byte entries: game code (4 B), type and log2 size (1 B), flash chip ID for RDID (3 B). 6,775 entries, 54,200 B. Verified: AMCE FLASH 0x40000 id 204013 (game_database.xml:4523-4526), A2DE EEPROM 0x2000 (:4637-4640), CPUE FLASH 0x80000 (:10475-10478).
- 50 of the 6,775 cartridges have no `<save>` element: they get type "none". 130 entries are NAND saves: unsupported in 1.0 (the game runs, the list shows "no save", and nothing is written).
- EEPROM address width follows the size, with DeSmuME's per-code exceptions (mc.cpp:623-630).
- NooDS's own detection guessed 512 KB FLASH for MKDS and 64 KB EEPROM for NSMB, which would corrupt both saves. Games not in the DB: the core finds the chip from the game's own accesses (`cartridge.cpp`, issue #92). The length of its reads gives the address bytes (Nintendo's library begins with a read of one byte at address 0: 3 bytes sent with an 8 to 64 KB EEPROM, 4 with FLASH), the first write the kind, and later writes let it grow (8, 32, 64 KB; 256, 512 KB). Checked with eight games run as if they were not in the DB: every one that saved got its chip. Limit: an unlisted 0.5 KB or FLASH game with a padded, cut-short or nearly empty file that skips that initial 1-byte probe can misread its first read (no such game was seen).
- The M1 hash runs keep the DB hook off, because the bench states were made with NooDS's guesses (runs/nsmb/boot.state.txt: 65,536 B). M2 regenerates the bench states with DB types under new goldens.
- The save is a RAM image with 512 B dirty bits, written 60 frames after the last write (spi/memory.c:89-96) and on menu, exit and the power-off hotkey.
- Writes go to a whole temp file followed by a rename (512 KB in about 0.3 s), because appended files have come back garbled (PocketSNES notes 363-366, EXP-0057). In-place sector writes are used only after the probe validates them.
- Formats: raw `.sav`, plus DeSmuME `.dsv` import (spi/memory.c:258-289; the 122-byte footer is taken off). A file longer than the chip is cut when the rest is 0x00 or 0xFF (flash cards pad to 512 KB), a shorter or empty one is filled up with 0xFF; real data behind the chip's end and the size of another chip: the file's chip is used. All of it without asking. Above 512 KB on an unlisted game, only an exact chip size is accepted. A file that is refused stays untouched: the game's saves go to `<game> (other N).sav.tns`, and the newest of those that loads is used next time (issue #92). Limit: because raw `.sav` files have no header or checksum, allowing truncation at any byte `< chip` (or `<= 512 KB` unlisted) means an arbitrary smaller non-save file cannot be distinguished from a cut-short save.
- A save that can not be written (the calculator is full) is tried again with growing pauses (1 to 32 s), said once, and asked about before the game is left (issue #91).

**Game DB:**
- DraStic's 16-code timing table (gamedb.c:13-82), e.g. CLJ: extra_cycles 2, DMA cost 4/2 (gamedb.c:58-63); YPT: extra_cycles 2 (:43); B2F: force_line_finish (:70); VAA: VCOUNT 192 (:80).
- Nspire fields added in a separate table: ARM7 quantum, lazy ARM7, idle PCs, geometry-lite, default layout, 3D rate/quality, texture snapshot.
- AMC, A2D and CPU are not in DraStic's table, so all three run on the default fast timing.

**Cheats:** Action Replay through NooDS action_replay.cpp at line 192 (DraStic's hook point, sched.c:190-195). Code writes go through `bus_write_block()`, so they invalidate through the SMC path and mark 2D dirty.

### 2.5 Frontend

- **Base:** the author's own TI-Nspire frontend modules originally developed in gpSP-Nspire (relabeled under CC0 1.0 in NDSpire, see `LICENSING.md` and `src/app/PROVENANCE.md`):
  - UI: nspire_ui.c, nspire_ui_screens.c (replaced by clean-room `ui_font.h` generated by `tools/gen_fonts.py`);
  - game list, states, config, keys, input: nspire_game_list.c, nspire_states.c, nspire_config.c, nspire_keys.c, nspire_input.c;
  - pacing: nspire_frameskip.c, nspire_tickrate.c;
  - files and saves: nspire_paths.c, nspire_save_manager.c, nspire_selfstore.c, nspire_loading.c;
  - system: nspire_clock.c, nspire_brightness.c, nspire_os.c (TCC_Sleep yield, which nspire-usbms needs; OS tasks starve otherwise), nspire_turn.c;
  - nspire/nspire.c:341-620 (flip, LCD; cache ops rewritten clean-room from ARM DDI 0198E in `src/core/jit/jit_cache.c`).
- **These modules are tied to the gpSP core** and are decoupled first (WI-7, "F0", at M1): nspire_input.c includes gba_memory.h and serial.h (lines 5-14), nspire_frameskip.c includes cpu.h and main.h (9-15), nspire_states.c and nspire_config.c include common.h, and most include nspire.h. WI-7 builds them against a stub DS frontend header and lists every GBA-specific 240×160 and input assumption it removes.
- **From PocketSNES (the author's own frontend files, relabeled under CC0 1.0 here):** rotate strips (rotate.cpp:79-154), scale_arm.S, DMA output (platform_nspire.cpp:177-333), SRAM mover (1302-1576), clock switch (872-1046), diagnostics probes (1595-2120); the Spleen bitmap fonts were later replaced by clean-room generated fonts (`tools/gen_fonts.py`).
- **PC host:** a C port of the platform_host.cpp idea, with an SDL window or headless scripted runs in virtual time, and the mouse as the touchpad.
- **Core-UI contract:** one C API from M1 on (`src/fe/fe_api.h`, owned by WI-1).
  - The core calls `fe_vblank(const nds_frame_t*)` at line 192 to latch keys and touch, present, handle hotkeys and pace.
  - The menu is a nested loop inside that call, and quit longjmps out (DraStic's never-returning JIT does the same, nds.c:187-198).
  - During the NooDS phase a wrapper loop calls `fe_vblank` after each frame, so the frontend never changes. NooDS's runCore() also returns on every halt or unhalt (core.cpp:355), so the wrapper loops until a frame is complete.
  - Other API calls: touch(x, y, down), lid, rom_read(off, dst, len), backup dirty/flush, state save/load by path, an options struct.
- **Input defaults** (gpSP nspire_keys.c:99-105):
  - D-pad 8/4/6/5; A del; B var; L scratch; R doc; Start shift; Select ctrl. X on cat (the book key) and Y on frac (the template key), the two keys right above × and ÷ (2026-11-28).
  - Hotkeys: menu; F fast-forward (hold/toggle); S/L state; ( ) slot; Q save and exit; +/- brightness; tab swap; = cycle layout (2026-11-28: cat is X now; turbo gets another key when it comes); flag lid; ?! blow.
  - Everything is remappable globally or per game, with two bindings per action, combos, and turbo per button. Clashes are dropped by `keys_drop_clashing_defaults` (nspire_keys.c:115-127).
- **Touchpad as the touchscreen:**
  - Read with libndls `touchpad_scan()` once per frame; the pad's size comes from `touchpad_getinfo()` (libndls.h:96-97; the struct holds width and height, libndls.h:46-49). `touchpad_getinfo` switches the pad's I2C page with IRQs off, so it is called once at start. Firebird models the pad as 0..0x918 × 0..0x69B (tools/firebird/core/keypad.h:75-76), but the two real pad models (Synaptics, Captivate) may differ, so nothing is hardcoded.
  - Absolute mapping: DS x = tx × 256 / width and DS y = 191 − ty × 192 / height (y grows upward on the pad, Ndless touchpad.c:59-63). 2% edge dead zone and a 2-sample average.
  - Modes: **precise** (default: contact moves a hover cursor, pad click = pen down), **tap** (contact = pen down), **relative** (gain 1.5), **d-pad cursor**.
  - The pad's arrow function is used in menus only.
  - If the probe shows `touchpad_scan` costs more than 0.3 ms, scan every other frame.
  - Test: a touch at each corner and the centre round-trips through the firmware calibration to the same pixel in a homebrew test ROM.
- **Transitions need both screens.** In L1 the hidden engine is never drawn. For a swap or layout animation the hidden engine is drawn once at the next VBlank from its end-of-frame state, then both stills are animated. If that frame cannot be drawn (capture in use), the transition is a 6-frame fade.
- **Files.** Only `.tns` files transfer, and files are written whole. Everything lives under `My Documents/nds4nspire/`:
  - `roms/*.ndz.tns` (split into parts if the largest-file limit requires; that limit is unmeasured, and nspire-link was tested with files of 478 to 40,000 bytes, PocketSNES notes 414-416, EXP-0057);
  - `saves/<code>.sav.tns`;
  - `states/<code>_<0-9|q|a>.dst.tns`;
  - `cheats/<code>.cht.tns`;
  - `config/global.cfg.tns`, `config/<code>.cfg.tns`;
  - `cache/banners.bin.tns`;
  - `speed.txt.tns`.
  `ndless.cfg.tns` is written directly, as PocketSNES romtypes.cpp does; `cfg_register_fileext` walks all of My Documents (PocketSNES notes 279-336, EXP-0057).
- **PC tools:** `tools/ndz.py` (trim, verify the secure area, pack, embed banner and save type), `tools/gamedb.py`, `tools/cheats.py` (usrcheat.dat, 42,983,604 B, AGPL-3.0 per its bundled licence note, converted on the PC and never committed), `tools/idle_rank.py`. They write only to paths given on their command line.

---

## 3. DraStic feature parity

Settings are from SeedlessDS `DsSettings.kt:8-100`. F0-F4 are frontend merges at M1, M2, M4, M5 and M6.

| Feature (DraStic) | Status | Nspire form | Milestone |
|---|---|---|---|
| Save states with screenshots (state.c, state_format.h) | Kept | 10 slots + quick + auto. Sectioned, fixed-width, versioned, no enums of compiler-dependent size. Streamed with zlib-1 (3.8 MB/s measured: ~1.4 s save; load ~1.2 s = 0.3 s inflate + ~2 MB read at 2.2 MB/s), 128×96 RGB565 thumbnail, progress bar. Format frozen at 1.0 | M4 (F2) |
| Battery saves (spi/memory.c) | Kept | DB type, dirty sectors, deferred flush + flush on menu/exit, temp + rename, .sav/.dsv | M2 (F1) |
| Backup inside states (DsSettings.kt:39) | Kept | | M6 |
| Cheats, AR + usrcheat.dat (engine.c:30-405) | Adapted | 41 MB DB → per-game .cht on the PC; folders + multi-select; JIT invalidation | M6 (F4) |
| Fast-forward, hold/toggle, cap (DsSettings.kt:11, 64-65) | Kept | 1 frame in 7 rendered; ">>" indicator | M4 |
| Frameskip none/manual/auto/safe (DsSettings.kt:8-10) | Kept | NooDS-level at M2, DraStic pacer at M5, plus the Nspire 3D governor | M2 / M5 / M6 |
| Screen layouts: landscape 1:1, X:1, vertical, integer, single (DsSettings.kt:48-53) | Adapted | L1 single, L2 main + inset (X:1), L3 side by side, L4 book (vertical), L5 book single | M2 L1, M5 all |
| Swap screens, keep main screen fixed (DsSettings.kt:17, 48) | Kept | Swap key, follow-3D | M2 / M5 |
| Touch / analog touch (DsSettings.kt:69) | Adapted | Touchpad: precise/tap/relative/d-pad cursor, drawn cursor | M2, modes M4 |
| Button remapping, turbo (DsSettings.kt:35) | Kept | gpSP 2-slot bindings, combos, turbo per button | M2 / M5 |
| Per-game settings (DsSettings.kt:186-200) | Kept | Including core flags (quantum, extra_cycles, 3D rate/quality, geometry-lite) | M5 |
| FPS display (DsSettings.kt:32) | Kept | Pill in the side margin | M2 |
| Disable edge marking (DsSettings.kt:16) | Kept | Inside 3D quality (Fast) | M6 |
| Firmware profile (DsSettings.kt:25-29) | Kept | | M6 |
| RTC system time (DsSettings.kt:31) | Kept | Nspire RTC | M6 |
| Autosave every 5/15/30 min (DsSettings.kt:34) | Adapted | On menu open and exit only, so play never hitches | M6 |
| Load/overwrite confirmations (DsSettings.kt:73-74) | Kept | | M5 |
| Microphone (DsSettings.kt:23-24) | Adapted | Blow hotkey → LFSR noise on TSC ch6 | M6 |
| Lid (input.c:114) | Adapted | Hotkey | M6 |
| Interframe blend (DsSettings.kt:19) | Adapted | Optional, ~0.2M instructions per frame | M7 |
| Game database (cart.c:474-484, gamedb.c) | Kept | 54 KB binary | M1 |
| Zip/7z/rar, auto-trim, gamecard limit (archive.c; DsSettings.kt:40-42) | Adapted | .ndz and trimming by the PC tool; gamecard limit as an advanced option (cart.c:409-414) | M1 / M6 |
| Custom clock / per-game timing | Adapted | Per-game extra_cycles and quantum; 432 MHz overclock with a replay check (432 works, 456 sometimes, 480 freezes: PocketSNES notes 131-140, EXP-0057) | M6 / M7 |
| Benchmark passes, input record/replay (benchmark.c:10-120, input_record.c) | Kept (developer) | Harness modes + built-in calculator speed test | M1 / M3 |
| Screenshot | Adapted | Key → BMP of the shown screens | M6 |
| Sound, volume, latency (DsSettings.kt:20-22) | Dropped | No audio hardware; busy bits still emulated | – |
| Hi-res 3D, filters, shaders, GL, dynamic res (DsSettings.kt:12-15, 43) | Dropped | Replaced by 3D quality modes | – |
| Threaded 3D (DsSettings.kt:18) | Dropped | Single core | – |
| Lua (DsSettings.kt:37) | Dropped | ~200-300 KB plus VM time | – |
| Slot-2 GBA, rumble, motion (DsSettings.kt:30, 66) | Dropped | No hardware; slot 2 reads as empty | – |
| External display, haptics, controller overlay (DsSettings.kt:44-47, 76-80) | Dropped | N/A | – |
| Rewind | Dropped | Not in r2.6.0.4a; ~5 MB per snapshot | – |
| Nspire extras | Added | Brightness keys, touch-peek, 432 MHz, book layout (half-line and layout-scaled 3D: built, removed 2026-12-06) | M5-M7 |

---

## 4. Look and UI

**Style.**
- gpSP-Nspire's visual language: dark slate (background #161A21, cards #232934, text #E6E9EF, secondary #8A93A3), anti-aliased kerned fonts from nspire_ui_font.h (title 15 px, body/bold 12, small 11, caps 9, numbers 10), rounded translucent cards (`ui_rrect_alpha`, nspire_ui.c:138), and footer key hints (397-436).
- Each game gets an **accent colour**: the most saturated colour in its banner icon's palette, lightened if too dark. That game's list highlight and menus use it.

**Game list (320×240):**
- 20 px header: "nds4nspire", folder, game count, battery, clock.
- Left 208 px: 5 rows of 40 px. Each row has:
  - the 32×32 banner icon at 1:1 (4bpp tiles plus palette at banner+0x20/+0x220, colour 0 transparent; NooDS nds_icon.cpp:36-69);
  - the English title (banner+0x340, UTF-16 folded to Latin-1, ellipsized by `ui_fit`);
  - a grey second line with the publisher and badges (save present, number of states, .ndz, "no save" for NAND games).
- The selection is an accent pill (radius 6, 70% alpha) that slides between rows over 4 frames with ease-out. A thumb on the right shows the scroll position.
- Right 112 px detail panel: the icon at 64×64 (2× nearest), game code, save type, play time, and the newest state's thumbnail with "Continue".
- 18 px footer: `enter Play · shift Fresh start · tab Options · del Delete`.
- Titles and icons come from `banners.bin`, built in one 0x840-byte read per ROM on the first scan, so the list opens instantly.

**In-game:**
- L1 leaves 32 px side margins and 24 px bands, which hold the HUD so that nothing covers the game:
  - left margin: a small-caps "59.8 fps · 100%" pill, updated every 30 frames, and an icon for which screen is shown;
  - right margin: ">>" while fast-forwarding, the slot number, the touch-mode icon, and a low-battery dot.
- In L3, L4 and fullscreen-type layouts the HUD sits at 50% alpha in a corner.
- Swap slides the screens over 6 frames. A layout change animates the screens from their old rectangles to the new ones, using `ui_scale` on stills of both screens (the hidden one drawn once for this, §2.5).

**Touch cursor:**
- Drawn in the output pass on the shown bottom screen, never into guest VRAM, for about 100 instructions.
- A 9×9 ring (white with a 1 px dark outline, 60% alpha) while hovering; a filled 5×5 dot while pressed; hidden after 2 s idle.
- In L2 the cursor also shows on the inset.

**Overlay (menu key):**
- The game freezes and is darkened into a backdrop (`ui_backdrop_make`, nspire_ui.c:603). A 288×200 card with radius 10 slides up over 8 frames.
- Tabs:
  - Game: resume, reset, save/load state, quit.
  - Display: layout with a live preview, swap, follow-3D, FPS, frameskip, 3D rate/quality, interframe blend.
  - Controls: a keypad picture with the bound DS buttons, remap, turbo, touch mode.
  - Cheats.
  - System: firmware profile, RTC, save type, ARM7 quantum, extra_cycles, ROM cache, overclock.
  - About/diagnostics.
- The States tab is a 3×2 grid of 88×66 thumbnails with slot number and time, with the selected slot outlined in the accent colour.
- Save and load show a toast that slides in from the top for 1.5 s with a mini thumbnail. Loading cross-fades into the game over 4 frames.
- UI frames are budgeted at 8 ms or less in the model, so menus run at 60 fps.

**Fonts:** clean-room generated fonts (`tools/gen_fonts.py`): 4-bit antialiased 12 px UI font (`src/app/ui_font.h`, Regular and Bold) and 6×12/8×16/12×24 bitmap fonts (`src/app/fonts.h`) for diagnostics and speed screens (originally IBM Plex Mono and Spleen until #115). Characters outside Latin-1 fall back to the English banner title or '?'.

**First run:** one help page drawn from the keypad picture: d-pad, A/B/X/Y, touchpad = touchscreen, menu key.

---

## 5. Per-frame budget

Units are millions of host instructions per DS frame on the ARM926 model. `tools/budget.py` holds these rows and prints every derived figure.
- ms = M × 6.515 (CPI 2.58), plus 1.71 ms output when a frame is shown, plus 0.63 ms fixed on every frame.
- CPU = measured NooDS guest instructions per frame × host instructions per guest instruction. Guest counts (ARM9 / ARM7): MKDS 192,385 / 42,883; NSMB 133,217 / 35,484; Platinum 164,996 / 24,009.
- These guest counts are an assumption under DraStic's faster ARM9 timing: idle loops and HLE halts must absorb any extra polling. M3 re-measures them.

| Subsystem | NSMB NooDS | NSMB M6 | MKDS NooDS | MKDS M6 (rendered) | Platinum NooDS (mean) | Platinum M6 3D frame / other frame | Basis |
|---|---|---|---|---|---|---|---|
| ARM9 + ARM7 code | 16.7 | 0.96 | 24.3 | 1.34 | 20.9 | 1.08 / 1.08 | guest × 5.7 |
| Scheduler + switches | 0.13 | 0.11 | 0.27 | 0.11 | 0.27 | 0.11 / 0.11 | 526 line events + ~550-670 awake ticks × ~100 |
| 2D, shown engine | 22.1 (both) | 1.11 | 16.8 (both) | 0.40 | 8.8 (both) | 0.30 / 0 (dirty skip) | NSMB: BG1 text 49,152 px × (0.7 × 7 + 0.3 × 1.25) = 0.26 + BG2/BG3 identity ext-tile 2 × 49,152 × (0.7 × 8 + 0.3 × 1.25) = 0.59 + OBJ 0.06 + 3D merge 0.10 + effects 0.10. The 30% all-zero-row share is assumed and measured at M3. Without it the row is 1.31; with a generic affine kernel (13/px) 1.80; at the C text rate of 10.3 the text part alone is 0.42 |
| 3D raster | 2.4 | 0.19 | 43.9 | 2.55 | 21.5 | 1.80 / 0 | MKDS: 75K fragments × 25 (mix: 50% flat-colour textured at 18.1, 35% Gouraud textured at 38.1, 15% depth-failed at 13.1, plus 5% translucent at +10) + ~1,500 setups 0.5 + clear 0.15. NSMB: ~2.75K px × 30 + setup 0.05 + clear 0.06. Mix assumed, measured at M5 |
| 3D post-passes | – | 0.03 (fog) | – | 0 | – | 0.15 (edge) / 0 | Flagged pixels only (§2.3). MKDS enables neither (DISP3DCNT 0x001D). Scalar full-screen passes would be 0.39 (NSMB) and 0.59 (Platinum) |
| 3D geometry (every frame that submits it) | 1.4 | 0.13 | 8.7 | 0.80 | 3.5 | 0.60 / 0 | NSMB ~600 vertices × 120 + ~300 polygons × 150; MKDS 4-6K vertices × ~150-200; Platinum 7.0M per 3D frame / 11 (it submits geometry every other frame) |
| Division + soft-float | 0.55 | 0.02 | 11.2 | 0.04 | 6.4 | 0.04 / 0.04 | reciprocals, integer sqrt |
| SPU | 1.4 | 0.02 | 1.5 | 0.02 | 1.07 | 0.02 / 0.02 | lazy busy bits |
| getFrame / output conversion | 2.85 | 0 | 2.85 | 0 | 2.85 | 0 / 0 | RGB565 written directly; the turn is time, below |
| libc | 1.85 | 0.15 | 4.46 | 0.15 | 3.07 | 0.15 / 0.15 | no frame-queue copies |
| Memory bus / I/O | 0.4 | 0.10 | 1.8 | 0.10 | 2.2 | 0.10 / 0.10 | TLB, I/O mirror, slot remap |
| DMA | 0.25 | 0.05 | 1.4 | 0.05 | 0.5 | 0.05 / 0.05 | in-place GX DMA |
| Other | 0.1 | 0.10 | 0.12 | 0.10 | 0.14 | 0.10 / 0.10 | |
| **Total** | **50.1** | **2.97** | **117.3** | **5.66** | **71.3** | **4.50 / 1.65** | |
| ms (+ output + fixed) | 327 | 19.36 + 2.34 = 21.7 | 764 | 36.88 + 2.34 = 39.2 | 465 | 31.6 / 11.4 (no flip) | |
| Result | 3.1 fps | 46.2 fps (77%) | 1.3 fps | 25.6 fps (43%) | 2.2 fps | 78% speed (43.0 ms per 2 frames) | |

**Frameskip arithmetic at M6:**
- NSMB: 1.64M fixed (11.3 ms per skipped frame) and 1.33M + 1.71 ms per render. Auto frameskip holds 100% speed while rendering 52% of frames (31 shown fps); fs1 averages 16.5 ms (100% speed, 30 shown).
- MKDS: 2.71M fixed (18.3 ms; 2.06M = 14.1 ms with geometry-lite) and 2.95M + 1.71 ms per render.

| MKDS option (M6) | Rendered frame | Skipped frame | Result |
|---|---|---|---|
| fs1, full detail, geometry-lite | 39.2 ms | 14.1 ms | 26.6 ms average → 63% speed (37.6 game fps), 18.8 shown |
| Half-line + geometry-lite | 4.39M → 30.9 ms | 2.06M → 14.1 ms | fs1 74% (44.6 game fps) / 22.3 shown; fs2 85% (51.0) / 17.0; fs3 91% (54.9) / 13.7 |

**M7 deltas** (counted from instruction cuts only):
- Fastmem takes the CPU from 5.7 to 4.1 host per guest: NSMB −0.27M, MKDS −0.38M, Platinum −0.30M per frame.
  - NSMB → 2.70M → 19.9 ms → 50.3 fps (84%); 54.7 fps (91%) at 432 MHz.
  - MKDS half-line: rendered 4.01M (28.5 ms), skipped with lite 1.68M (11.6 ms). fs1 83% / 25 shown; fs2 97% / 19.4 shown; fs3 100% / 15 shown; at 432 MHz fs2 100% / 20 shown.
  - Platinum: 39.1 ms per 2 frames → 86%; 93% at 432 MHz; 100% with half-line 3D.
- The SRAM window and code placement are **not** in these numbers. The SRAM output alone would save 0.85 ms per shown frame. They are reported once measured.

**Sensitivity:**
- At CPI 2.3: NSMB 51.2 fps, MKDS 28.5 fps, Platinum 86%. At CPI 3.2: 38.1 fps, 20.9 fps, 64%.
- On USB power (288 MHz): NSMB 33.9 fps, MKDS 18.7 fps, Platinum 57%.
- If the JIT lands at 7.0 instead of 5.7 host per guest: NSMB 43.4 fps (+0.22M), MKDS 24.3 fps (+0.31M) (`python3 tools/budget.py --cpu 7.0`).
- If Platinum's edge pass costs the scalar 0.59M: 73% instead of 78%.

---

## 6. What we reuse from where

Code from SeedlessDS-Core is ported freely. Its decompiler artefacts (goto code, wrong names such as span.c:1508, half-recovered paths such as line.c:1068-1072) mean every ported piece gets a unit test against melonDS or NooDS before it is used. **R** marks files that use NEON/AArch64 and are rewritten from their logic, not ported.

| Subsystem | SeedlessDS-Core (its `src/`) | gpSP (the Nspire port) | NooDS (the speed-baseline fork, upstream 4cb1439 plus build patches) | melonDS (`src/`) / DeSmuME | New |
|---|---|---|---|---|---|
| CPU state, exceptions, Thumb→ARM | cpu/arm.c:36-304 | | | ARMInterpreter*.cpp (oracle) | block interpreter, Thumb→ARM re-encoder (clean-room ARM DDI 0100I, #115) |
| Analyzer, SMC, lookup | cache.c:17-1137, 1191-1339 | | | ARMJIT.cpp:703-728 (literals) | instruction analyzer & idle-loop check (clean-room ARM DDI 0100I, #115), 32 B granule invalidation, bounded recursion, free-space check, dispatcher-only flush |
| JIT backend | design only: memhooks.S, script.c:907-1128, emit*.c | libretro-gpsp/arm/arm_codegen.h (MIT); arm_emit.h:247-339, 401-466, 733-737, 1527-1660; arm_stub.S:158-162, 167-174, 183-200, 273-284; cpu_threaded.c:269-279, 2665-2694 | | | emit_v5_*.c, stubs_v5.S, asm-offsets generator, branch-site checks, `jit_write_code()` |
| CP15, TCM | cpu/cp15.c | | | CP15.cpp (semantics) | |
| Memory / TLB / VRAM | bus.c:98-480, 1509-1567, 1737-1814; memory/vram.c:31-105, 412-415, 586-1000 | | memory.cpp:423-694 (VramMapping oracle) | GPU.cpp:575-1045 (MapVRAM oracle); DeSmuME MMU.h:617-634 | 32-bit TLB, SRAM window, `bus_write_block()` |
| Scheduler, pacer, game DB | core/sched.c; core/pacer.c; core/gamedb.c:13-82 | nspire_frameskip.c | | | 32-slot NooDS adapter (M3-M5) |
| Timers, DMA, IPC, DIV/SQRT, I/O | timers.c, dma.c, ipc.c, io9.c, io7.c, io_common.c | | timers.cpp, dma.cpp (until M6) | DMA.cpp, NDS.cpp:1871-1921 (oracles) | lazy SPU busy bits, integer sqrt |
| Cart, KEY1, saves | spi/memory.c (write-back logic) | gba_memory.c:2333-2428 (ROM cache), nspire_gbz.c, tools/gbz.py | cartridge.cpp (kept), core.cpp:266-293 | SPI.cpp, NDSCart.cpp (oracles); DeSmuME mc.cpp:623-630 | .ndz, rom_read, gamedb.bin |
| BIOS, firmware, RTC, cheats | | | hle/hle_bios.cpp, spi.cpp:62-198, rtc.cpp, hle/action_replay.cpp (kept) | freebios (BSD-2, prebuilt in SeedlessDS assets) | |
| 2D | gpu2d deferred.c, obj.c:353-650, planes.c:745-905 (9 NEON uses: small, rewritten inline), gpu.c:137-207; **R**: line.c:26-127/972-1075 (intent), compose.c:1832-1868/2292-2425, blend.c, bg_text.c:916-957, bg_affine.c | libretro-gpsp/video.cc:356-630 (ARMv5 BG model), nspire_lines.c, nspire/video_blend.S, scanline_fill16.S | Gpu2D (PC oracle) | GPU2D.cpp:189-669, GPU_ColorOp.h:27-78, GPU_Soft.cpp:252-426 (oracle); DeSmuME GPU.cpp:3474-3480 (capture rule) | tile-row asm, identity ext-tile kernel, packed compose, SWAR blend, dirty skip |
| 3D | gxfifo.c:1309-1520, poly.c:35-113/210-420, bands.c:40-205/1158-1302; **R**: geometry.c:927-967/1832-1925, matrix.c:263-331, texture.c:1443-1588/1972-2032, span.c, interp.c, neon_helpers.c, depth_effects.c | | Gpu3D/Gpu3DRenderer (PC oracles until M5) | GPU3D.cpp (lighting, tests, W, sort; geometry oracle from M6), GPU3D_Soft.h:84-140, GPU3D_Soft.cpp (rules, oracle), GPU3D_Texcache.cpp:78-260 | integer fused spans, persp9, flagged post-passes, governor, geometry-lite |
| Output, platform | | nspire/nspire.c:341-620, nspire_turn.c, nspire_os.c | | | strip turn, band A/B, book writer |
| Frontend | nds_api_rom.c:281-322 (banner reference) | nspire_ui*.c, nspire_states.c, nspire_config.c, nspire_keys.c, nspire_input.c, nspire_game_list.c, nspire_paths.c, nspire_save_manager.c, nspire_selfstore.c, nspire_loading.c, nspire_clock.c, nspire_brightness.c, nspire_tickrate.c (decoupled by WI-7) | src/ui/nds_icon.cpp:36-69, screen_layout.cpp (math reference) | | banner list, layouts, touch, DS overlay tabs |
| Speed model, tests | benchmark.c:10-120 (pass design) | tools/calc_speed/arm926.c:560-597 (JIT re-decode fork), tests/calc_checks.py, tests/arm/dynarec_test.c + rom/ram_code.S | speed/ harness (1ee2cbf): headless.cpp, calc_speed.sh, bench.sh, speed_report.py, arena_shim.c, games/*.keys | | plugin SRAM data region, stale-fetch counter, unit suites |

The SPU mixer (mixer.c, NEON) is not used at all.

PocketSNES (the Nspire port) supplies:
- frontend/rotate.cpp:79-154, 156-165 (strips plus the reference);
- scale_arm.S;
- platform_nspire.cpp:177-333 (DMA), 335-399 (SRAM save/restore), 872-1046 (clock), 1302-1576 (mover), 1595-2120 (probes);
- fonts.h;
- romtypes.cpp;
- tools/calc_speed/{calibrate.py, imap.py, hot_sections.py, sram_imap.py};
- tests/asm/newlib_shim.c.

---

## 7. Milestones and exit criteria

Every milestone ends the same way:
- `make test` is green on the PC and on arm-qemu;
- `tools/speed/bench.sh` runs the game scenes plus the 8 homebrew scenes, and the table goes into `docs/BENCH.md`;
- the experiment log (`docs/experiments/`) has an entry for every change tried, kept or not;
- a calculator build is produced and tried on hardware by hand (nothing deploys automatically).

Model targets are mean host instructions per DS frame. A subsystem more than 5% over its row fails the gate. Model fps use CPI 2.58, 1.71 ms output and 0.63 ms fixed.

There are three tracks:
- **CPU/system:** M3, M4, M6.
- **Video:** started at M2 on GPU-state snapshots captured from the three games, measured on its own, and merged at M5 (2D + raster) and M6 (geometry).
- **Frontend:** F0-F4.

| Milestone | Work | Exit criteria (numeric) | Model NSMB / MKDS / Plat | Model fps |
|---|---|---|---|---|
| **M1 Foundations and first boot** | WI-1 to WI-7 (§13): repo, three builds, test runner, dev notes, `fe_api.h` and headless runner. NooDS imported and shrunk: maps 24 → 1.5 MB, RAM 16 → 4 MB, NWRAM, DSi and GBA paths out, 3D buffers at native size with both AA layers (4.93 → 1.23 MB), ghost static out, exceptions → return codes. rom_read + page cache + .ndz, gamedb.bin, RGB565 output of the shown screen, speed harness + plugin fork, calc_probe.tns, gpSP frontend decoupled (F0) | (a) The game scenes reach their checkpoints on PC and qemu-arm with the DB save-type hook off, with the internal RGB6 framebuffers hash-identical to unmodified NooDS on the same args. (b) sizeof(Core) ≤ 12 MB on arm (expected 10.5). (c) Unmodified-NooDS baseline reproduced within ±0.1% (50.14 / 117.28 / 71.31M). (d) calc_probe.tns and sram_probe.tns build and their host builds pass; they are run by hand on a calculator | ≤ 47.5 / 114.6 / 68.7 | 3.2 / 1.3 / 2.2 |
| **M2 Free wins + F1** | Entry: heap high-water ≤ 18 MB with Platinum + 4 MB ROM cache (measured with the shim) and calc_probe results from a calculator in the experiment log. Work: hidden-engine skip with the LCDC capture rule; lazy SPU busy bits; DIV/SQRT on read; integer sqrt (div_sqrt.cpp, hle_bios.cpp:218); per-slot VRAM remap; word bus accesses; frame-queue copies removed; GX FIFO ring + stack params; one reciprocal per vertex with exact correction; exact reciprocal division in interpolateLinear (gpu_3d_renderer.cpp:367-386); NooDS frameskip + pacer; DB save types on, bench states regenerated (new goldens); GPU-state snapshot capture for the video track. F1: banner list, menu, remap, battery saves, L1 + swap, FPS, touch | Each change saves within ±25% of its prediction (SPU 1.4M on NSMB; updateMap 0.96M on Platinum). Shown screen hash-identical to M1 wherever timing is unchanged (both reciprocal changes are exact; tested exhaustively over their operand ranges). Battery saves: a PC-made `.sav` loaded, changed by a homebrew test ROM and written back byte-exact on PC and arm-qemu; on the calculator, a state taken just before an in-game save is loaded, the game saves, and the save is there after a reboot | ≤ 35 / 94 / 56.5 | 4.4 / 1.6 / 2.7 |
| **M3 DraStic timing skeleton** | **M3a:** Thumb→ARM + analyzer + block interpreter stepped by the NooDS loop with NooDS cycle costs, with page-level invalidation of cached records on every write path (CPU, DMA, card DMA, HLE). **M3b:** TLB replaces the NooDS maps reproducing NooDS exactly (ARM9 byte writes to VRAM/palette/OAM land, memory.cpp:808-845; GBA slot reads 0xFFFFFFFF, memory.cpp:728-729). **M3b′:** hardware behaviour (ignored byte writes, open bus) as separate flagged changes with new goldens. **M3c:** delta-list scheduler + slices + DraStic cycle model + idle loops + HLE halts, each a separate switch: (c1) delta list with per-instruction stepping, (c2) block slices, (c3) DraStic costs | M3a and M3b hash-identical to M2 on all bench scenes. M3c-1 hash-identical (the adapter keeps NooDS's duplicate tasks and FIFO ties). M3b′ and M3c-2/3 reach every checkpoint with re-timed key scripts; new goldens go in docs/GOLDEN.md. Interpreter ≤ 60 host per guest. Per-game report: instruction mix, register histogram, block lengths, guest counts, re-derived JIT projection (including +2 per live-flag check and per slow call) | ≤ 28.5 / 83 / 46.5 | 5.3 / 1.8 / 3.3 |
| **M4 ARMv5 JIT (both CPUs, correct) + F2** | emit_v5 + stubs_v5, TLB stubs with flag strip and alignment test, linking, lookaside, granule SMC, branch-site checks, dispatcher-only flush, `jit_write_code()`, coroutine switch, ARM7 v4T mode. F2: states with thumbnails, FF, touch modes. calc_selftest.tns built | Frame and state hashes bit-identical to the M3c block interpreter on all bench scenes for 3,000 frames. The same with a 64 KB arena, the lookaside off and state loads at frames 500/1000/2000 (jit_determinism). Lockstep shadow mode shows 0 divergences. Emitter fuzz 0 mismatches. Plugin stale-fetch count 0. ≤ 8 host per guest measured (plugin region split) | ≤ 19.7 / 71 / 36.6 | 7.7 / 2.2 / 4.2 |
| **M5 DraStic video merge + F3** | 2D (queue, tile-row asm, identity ext-tile kernel, packed compose, SWAR blend, windows, OBJ lists, capture, value-driven dirty skip), strip-turned output and the fused-band A/B, layouts L1-L5, DraStic pacer; 3D raster (bands, classes, fused spans, texture cache, persp9, shadows, flagged fog/edge passes, toon). F3: all layouts, overlay, transitions, per-game settings, turbo | 2D dual-render vs NooDS Gpu2D: 100% equal in RGB555 over 900 frames except listed mid-line cases; blends within ±1 level; ≥ 40 synthetic scenes exact vs melonDS GPU2D_Soft. Dirty skip: every shown frame identical with it on and off. 3D vs melonDS SoftRenderer3D with DISP3DCNT bit 4 masked: mean absolute error ≤ 0.5 per 5-bit channel, ≥ 99% of pixels within ±2, coverage difference ≤ 0.3%, AA-only differences reported separately. Output ≤ 1.71 ms in the model. Rows: 2D NSMB ≤ 1.11, raster MKDS ≤ 2.55, Platinum edge pass ≤ 0.15 | ≤ 5.1 / 17.9 / 9.9 | 28 / 8.4 / 15 |
| **M6 Speed completion + F4 = Release 1.0** | Literal folding, idle loops + idle_rank whitelist, flag-liveness stubs, histogram register map, DTCM LDM/STM, ITCM variants, SWI HLE from the JIT, lazy ARM7 + per-game quantum; DraStic DMA/timers/IPC/IO; geometry (melonDS semantics, DraStic batching), GX ring/DMA in place; 3D governor, half-line, layout-scaled 3D, geometry-lite. F4: cheats, firmware profile, RTC, lid, mic, autosave, screenshots | ≤ 5.7 host per guest averaged over the three windows. DraStic device swaps: device unit tests green plus checkpoint screenshots on all scenes (new goldens; not bit-exact). Geometry vs melonDS GPU3D on recorded GX streams: listed fields equal. Geometry-lite: shown frames identical on and off under fs1/fs2/auto. Stubs + dispatcher ≤ 4 KB and their I-misses ≤ the M4 value (calc_checks.py + plugin region). Lookaside hit rate ≥ 95%. ≤ 1 region flush per 300 frames on plat-door. Save-state round trip: 600 frames hash-identical. Hands-on checklist per game: launch with icon, play 30 min with no crash, save/load state, battery save persists | ≤ 2.97 / 5.66 rendered / 3.07 mean | 46 (auto: 100% at 31 shown) / 25.6 (half-line fs2: 85%) / 78% |
| **M7 Host tuning** | SRAM window (with crash-marker fallback; sram_probe first), .misses placement (hot_sections.py), MMU fastmem experiment (abort handler + backpatch), A-bit after calc_selftest, 432 MHz option with replay check, interframe blend, book-layout polish | Each item kept only if it gains ≥ 3% with 0 test regressions and passes a 30-minute calculator soak. calibrate.py fit vs a calculator speed.txt within 6%. Debug guard proves no access to 0xA4000000-0xA4007FFF | ≤ 2.70 / 4.01 rendered half-line / 2.77 mean | 50 (55 at 432 MHz) / fs2 97% at 19 shown / 86% |

---

## 8. Test and measurement strategy

**Three builds from one tree:**
1. `pc`: x86-64 gcc, block interpreter, SDL window or headless scripted runs in virtual time. Used with ASan/UBSan for UI and golden tests. Same layout as LP64 for any P64-ported struct.
2. `arm-qemu`: arm-none-eabi GCC 14.2 with the calculator's flags (`-marm -march=armv5te -mtune=arm926ej-s -O3 -fomit-frame-pointer -fno-strict-aliasing -ffunction-sections -fdata-sections`), newlib `rdimon.specs`, `newlib_shim.c` (`-fno-builtin`), and `arena_shim.c` (448 MB, because qemu's semihosting heap is at most 128 MB). The JIT's arenas are heap memory (M4 stage 2) and the MCR cache ops are compiled out.
   - Correctness runs use plain `qemu-arm` (`$QEMU`), **always with `-cpu arm926`**. Without it qemu runs the `any` CPU (ARMv8 AArch32), where halfwords 0xE800-0xFFFF decode as Thumb-2 and CBZ/IT/REV/SXTB execute instead of being undefined.
   - Speed runs use qemu-arm 10.2.1 built with plugin support (`$QEMU_PLUGIN_DIR/qemu-arm -cpu arm926`) with the plugin at fill=118, write=6, word=6, writeback=60.
   - **What qemu-arm cannot show.** Unaligned LDR returns the ARMv6 value with every `-cpu` (§2.1); `mrc p15` raises SIGILL in user mode; qemu stores PC+8 for STMFD {PC} where the ARM926 stores PC+12 (PocketSNES notes 470-471, EXP-0057); it keeps its own translations coherent, so a missing cache flush never shows. Hence: loads, stores and STM-with-PC classes are checked against the melonDS interpreter, not native execution; cache maintenance is checked by the plugin's stale-fetch counter; and the A-bit path ships only after calc_selftest.tns.
3. `tns`: Ndless. Run only on a calculator, by hand.

**Calculator-only checks** (built here, run by hand on a calculator): `calc_probe.tns` (M1, measurements), `sram_probe.tns` (M1, opt-in, the SRAM mover with the crash marker), `calc_selftest.tns` (M4: jit_mem and jit_smc with the A bit cleared, and the cache-maintenance path), and the built-in speed test.

**Scripted runs:**
- The harness follows the NooDS speed-baseline fork's `speed/headless.cpp` (1ee2cbf): ROM, frames, `args=FILE` (newlib keeps at most 255 bytes of command line, libgloss/arm/crt0.S:635-638), `keys=FROM-TO:KEY@P/L`, `savestate=N:FILE` / `loadstate=FILE`, `dump=`, `measure=`, plus DraStic benchmark flags 4/8/0x10/0x20 to switch off 2D, raster, geometry and output (benchmark.c:10-120).
- The RTC is frame-derived, so runs are deterministic.
- Input record/replay stores 10 B per change (input_record.c).

**Bench scenes:**
- From `speed/games.txt` (1ee2cbf): nsmb-1-1 (frames 3400-3699, state 3390), mkds-fig8 (2160-2459, state 2150), plat-town (19060-19359, state 19049).
- Added in WI-3, each made on the PC build with a new key script:
  - nsmb-map (3D world map), plat-battle, plat-bag (2D touch);
  - **plat-door**: entering a building and back out in Twinleaf Town, which loads overlays and map data. Run with `rom=stream` (no romInRam) through `rom_read()` with 2 MB and 8 MB caches; each miss is charged 9.5 ms in the report;
  - **mkds-menu-L3**: the course menu with both engines drawn (layout L3);
  - an effective-capture counter on every scene (DISPCAPCNT on and destination LCDC).
- The 8 homebrew scenes: rockwrestler, delve, jamclown, spirits_ds, speedtrap, nmap, minecraftds, traffic_escape.
- Reported per scene:
  - mean and 95th-percentile frame, skipping the first 10;
  - subsystem regions: jit9, jit7, stubs, interp, sched, 2d, 3draster, 3dpost, geom, gxfifo, dma, io, frontend;
  - host per guest per CPU from split counters;
  - lookaside hit rate, flushes per second, ROM misses, effective captures, stale fetches, I/D misses;
  - ms at CPI 2.58 plus model CPI.
- Instruction counts are the regression metric; a change under 1% is noise. Cache-model ms depend on layout, so they are compared only within one build: rockwrestler moved from 286.5 to 334.5 ms on a 0.05% instruction change.

**Oracles:**
1. Bit-exact frame and state hashes (registers plus a RAM CRC at VBlank) for CPU, memory and scheduler swaps: M3a, M3b, M3c-1 and M4.
   - A divergence is bisected by frame, then by a trace of (block PC, registers, CPSR) every N blocks.
   - Lockstep shadow mode runs the interpreter on a shadow machine and compares at every block exit, dumping the guest block, the host code and the last 64 blocks.
2. Dual-render diffs for renderer swaps: the PC build renders each emulated frame with the new renderer and with NooDS Gpu2D/Gpu3DRenderer or melonDS soft renderers. External test oracles (`melonDS` ARM interpreter, `geom_ref`) are fetched outside the tree via `tools/oracles.sh` (`NDSPIRE_MELONDS`, `NDSPIRE_GEOM_REF`) and compiled by our Makefile, never through their build system. Diff PNGs are saved.
3. Device unit tests plus checkpoint screenshots for timing-model and device changes that cannot be bit-exact: M3b′, M3c-2/3, the M6 DraStic device swaps and the M6 geometry switch to melonDS semantics.

**Screenshots:** PNGs at fixed frames per scene go into `build/shots/` with a contact sheet. They are compared by hash against the previous milestone, and new ones are looked at by eye against the NooDS PNGs from the baseline fork's `build/speed-arm/runs/*`. A passing test is not proof the picture is right.

**Test ROMs:**
- rockwrestler (no licence: local use only).
- The 7 freely licensed homebrew ROMs (sources and licences in `$NDSPIRE_TESTROMS/SOURCES.txt` and `docs/BASELINE.md`).
- Our own `tests/roms/*.S`, assembled with arm-none-eabi-as into tiny `.nds` images: ARMv5/v4T edge cases, interworking, SMC by CPU, DMA and LZ77, TCM moves, IPC handshakes, timers, DMA modes, every VRAMCNT bank, 2D modes, 3D primitives, a save-memory exerciser and a touch round-trip.
- Public suites (armwrestler-nds and others) are fetched only after explicit approval.
- The bench games (your own dumps) are read in place and never copied, uploaded or shipped.

**Calculator loop:** A built-in "Speed test" menu item loads a bench state, replays input for 300 frames per benchmark pass, and writes `nds4nspire/speed.txt.tns`. It records ms per subsystem, MHz, the heap probe, ROM miss times and touchpad cost. It is run on battery, and `calibrate.py` refits CPI and memory timings (pocketsnes TESTING.md:208-221).

**Static checks** (`tools/calc_checks.py` style):
- memory stubs + dispatcher + coroutine switch ≤ 4 KB contiguous (gpSP's per-interrupt hot code is about 8 KB, gpSP notes 616, EXP-0058; the whole I-cache is 16 KB, PocketSNES notes 200, EXP-0057), and the whole hot section ≤ 12 KB;
- no unaligned STM;
- no MCR in qemu builds;
- no float or soft-float symbols in core objects (`sqrt`, `sqrtl`, `__aeabi_d*`, `__aeabi_f*`);
- no `__aeabi_ldivmod` in per-pixel or per-vertex code;
- nothing linked or stored into 0xA4000000-0xA4007FFF.

**Plugin extensions (WI-3):**
- Start from gpSP's arm926.c fork, which re-decodes JIT code keyed by (pc, word) (arm926.c:560-597); PocketSNES's caches by PC only (arm926.c:564-584), so rewritten JIT code would keep stale timing.
- Add PocketSNES's imap/ibase/fastlo/fasthi and `.misses` output.
- New: a data fast region with write-through for the SRAM window, MCR costs, and a **stale-fetch counter** (fetches from lines written since their last I-invalidate).
- Done when it reproduces the 1.8 vs 7.4 cycles **per pixel** for 32-bit reads from SRAM and SDRAM.

---

## 9. Unit tests

**One command:** `make test` builds the host suites (gcc) and the ARM suites (arm-none-eabi-gcc, run under plain qemu-arm `-cpu arm926`), runs `tests/run_all.sh`, and prints one line per suite plus a total, then exits non-zero on any failure:
```
thumb2arm       1179648 checks, 0 failed
emit_alu        1000000 checks, 0 failed
...
nds4nspire tests: 25 suites, 4,943,417 checks, 0 failed (6m12s)
```
- `make test SUITE=name` runs one suite.
- `make test-games` runs the long suites that need the bench game dumps in `$NDSPIRE_GAMES` (600-frame hash suites, JIT == interpreter, arm-qemu == pc, determinism); they skip when the ROMs are absent.
- `tools/ptest.sh` runs everything with counts only, as PocketSNES's `tools/perf/ptest.sh` does.
- Target: under 10 minutes on 12 cores.
- Harness: `tests/harness/check.h` (CHECK / CHECK_EQ with counters, first-failure dump).
- Each suite registers through `tests/suites/<name>/<name>.mk`, so independent work items can add suites without touching the runner.

| Suite | Checks | Reference |
|---|---|---|
| layout | `offsetof` dumps of every P64-ported struct: x86-64 vs arm-none-eabi, 0 differences; rd_ptr/wr_ptr touch exactly one slot | generated |
| mem_access | aligned/unaligned helpers; objdump check that rd32 is one LDR (byte loads cost 44.8 vs 10.5 instructions per pixel) | — |
| thumb2arm | all 65,536 halfwords × (16 random + 2 edge-value) register/flag states. Data-processing, shift and branch-free classes run natively (original Thumb vs re-encoded ARM) under `-cpu arm926`, with base registers clamped into the 64 KB sandbox. Loads/stores (including unaligned), PC-relative forms and branches are compared on computed values against the melonDS interpreter. **SWI (0xDFxx), BKPT (0xBExx) and undefined classes are never executed** (in qemu-user an SVC is a real host syscall and `svc 0xAB` a semihosting call): their re-encoding is compared structurally and their semantics against melonDS. BL pair fusion | native + melonDS |
| analyze_records | every ARMv5TE/ARMv4T encoding class and undefined opcode space, all 65,536 Thumb halfwords against GNU `as` digests (`words.py`), hand-made and 60k random blocks (block ends, BL/BLX fusion, loop-head cut, join callback, liveness, idle loops) | ARM DDI 0100I + GNU `as` |
| interp_v5, interp_v4 | 2M random encodings per ISA by class: data processing (imm, reg, reg-shift by 0/1/31/32/33/255), MUL/long MUL, DSP ops with sticky Q (ARM9 only), CLZ, LDR/STR every mode including the unaligned rotate, LDRH/LDRSB/LDRSH, LDRD/STRD, LDM/STM including base-in-list and `^`, SWP, MRS/MSR, B/BL/BLX/BX. ARMv4: LDR pc does not interwork, CLZ/BLX/QADD undefined, MULS C behaviour | melonDS ARMInterpreter*.cpp, NooDS interpreter |
| emit_alu (ARM) | 1M random ALU/MUL/DSP encodings, all conditions, pinned and memory register maps, one-instruction blocks vs native execution of the original word, Q included (ALU only: no memory classes) | native |
| jit_equiv (ARM) | random 1-64-instruction blocks plus blocks harvested at M3: registers, NZCVQ, memory-write log, cycles, exit PC vs the block interpreter | block interpreter |
| jit_mem (ARM) | every width × every region (ITCM mirror, 4 main-RAM mirrors, DTCM overlay, WRAMCNT 0-3, every VRAM bank, palette/OAM, I/O, GBA slot, 0xFFFF0000) vs a flat bus; flag bits never reach an address; unfilled pages fill on both a load and a store; ARM9 byte stores to VRAM/palette/OAM ignored while halfword stores land; unaligned LDR rotates; LDM/STM across a page edge | flat bus |
| jit_flow (ARM) | linking/unlinking, lookaside hit/miss/invalidate, interworking, IRQ at a checked exit, SWI → HLE, CP15 halt, coroutine switch preserves both CPUs, r12 survives slow calls, cycle counts > 255 split, free-space flush requested inside lazy linking happens in the dispatcher with no stale cross-arena link | — |
| jit_determinism (ARM) | the same synthetic IRQ-driven programs with arena 64 KB vs 2 MB, lookaside on vs off, recursion depth 0 vs 4, state save/load at random points: identical cycle counts at every event and identical IRQ entry PCs (the game version is in `make test-games`) | default config |
| jit_smc (ARM) | re-execution after STR/STRH/STRB/STM, DMA, LZ77 SWI and cheat writes into code; old==new causes no flush; only overlapping blocks invalidated; folded literal overwritten; ITCM variants after ≥ 9 hits; mid-block resume (pattern from gpSP tests/arm/dynarec_test.c); plugin stale-fetch count 0 | — |
| idle_loop | VCOUNT/IPC polling loops flagged; loops with stores, system ops, inner branches, or loop-carried registers (including conditional writes) rejected | ARM DDI 0100I (`analyze.h`) |
| memmap / vramcnt | about 2,000 bank × MST × OFS configurations: slot pointers and overlap flags; WRAMCNT; CP15 TCM base/size rewrite exactly the expected entries; NooDS-compatible mode (byte writes, 0xFFFFFFFF slot) vs hardware mode | NooDS memory.cpp:423-694, melonDS GPU.cpp:586-1045 |
| sched | 10^6 random insert/remove/advance operations vs a sorted reference, including u32 wrap; equal-time ties in insertion order and duplicate tasks (adapter vs NooDS's vector); cycle sums | brute force, NooDS core.cpp:370-374 |
| timers / divsqrt | all prescalers, cascade, reload vs a cycle-stepped model; 10^6 DIV cases including /0 and INT_MIN/−1; exact integer sqrt (32 and 64 bit); reciprocal + correction equals the truncating divide over every operand range used (vertex W, interpolation spans) | __int128, melonDS NDS.cpp:1871-1921 |
| dma / ipc / spu_busy | every mode and address control, TCM source reads 0; GX DMA in place == FIFO path; FIFO flags/IRQs; busy end_cycle (×4 per timer tick; PCM8/PCM16/ADPCM sample counts with PNT; loop/PSG/noise busy until stopped) vs a mixer-stepped reference | melonDS DMA.cpp, NooDS spu.cpp |
| cart | header parse; KEY1 round trip; chip ID; 10^5 random 512 B reads through the LRU and through .ndz vs the raw file; ndz round trip byte-exact | NooDS cartridge.cpp |
| saves | EEPROM 0.5/8/64/128 KB, FLASH, FRAM command sequences; dirty-sector write-back; .sav/.dsv round trip; gamedb.bin gives AMCE FLASH 256 KB id 204013, A2DE EEPROM 8 KB, CPUE FLASH 512 KB; 50 entries "none", 130 NAND | melonDS SPI.cpp |
| gpu2d | ≥ 40 scenes: text 4/8bpp, ext palettes, identity ext-tile, every hofs mod 8, affine, ext bitmap, large, direct, mosaic, OBJ normal/affine/bitmap/semi-transparent/window, all blend modes, brightness, capture; queue write at L takes effect at L+1; overflow fallback; dirty skip == full render, including palette re-DMA of equal values | melonDS GPU2D_Soft (exact), NooDS Gpu2D |
| gpu3d_geometry | matrix stack and modes (including the wrap), vertex formats, lighting, box/pos/vec tests, clip, the W > 0xFFFF divider, 2048/6144 limits; listed fields equal | melonDS GPU3D.cpp |
| gpu3d_raster | 25 scenes: flat, gouraud, every format, translucent sort, shadows, edge marking, fog, toon/highlight, 1-dot polygons, w-buffer; AA off on both sides; ≥ 99% of pixels within ±2 and mean absolute error ≤ 0.5; exact depth/ID for flat polygons; axis-rect blit exact; flagged post-passes == full-screen passes | melonDS SoftRenderer3D |
| texcache | all 7 formats including 4×4, exact; invalidation on remap | GPU3D_Texcache.cpp:78-260 |
| output / frontend | strip turn and every layout writer vs `rotate_frame_reference` (rotate.cpp:156-165); touch mapping corners/centre with the pad size from a fake `touchpad_getinfo`, y flip, and ADC round trip through the firmware calibration; banner decode vs NooDS nds_icon.cpp; config, key-binding and clash round trips; pacer/frameskip state machine vs pacer.c semantics; skip pattern committed one frame ahead; font renders "Pokémon" | PocketSNES, NooDS |
| state | save at frame N, load, 600 frames hash-identical to an uninterrupted run; format version checks; fixed-width fields only | — |
| cheats | AR code types on a synthetic RAM; JIT invalidation and 2D dirty after a code write | NooDS action_replay.cpp |

---

## 10. Dev notes

Measurements and experiments, kept or dropped, are recorded in [the experiment log](experiments/README.md), one entry
per experiment with a stable ID (`EXP-NNNN`), and listed in [experiments/INDEX.md](experiments/INDEX.md). Older text
cites the private notes it was migrated from (`FINDINGS Part N`, `DEVNOTES "Section"`); each entry's `source:` field
names the section it replaces.

- **TESTING.md**: how to run every test, bench and oracle, the golden procedure, the calculator procedures, and the wanted test ROMs and games.

---

## 11. Risks

| # | Risk | Mitigation |
|---|---|---|
| 1 | MKDS-class 60 Hz 3D cannot reach full speed with every frame shown (2.71M of CPU and geometry per frame at M6) | Said up front. Geometry-lite, frameskip 2-3, 432 MHz, M7 fastmem (half-line 3D was one of them until its removal on 2026-12-06: exact 3D only). Default from the DB: auto frameskip cap 3 |
| 2 | Heap size unknown (largest malloc never measured) | Probe in M1. Three profiles down to 13.9 MB, picked by the probe (§2.2) |
| 3 | JIT misses 5.7 host per guest (the mix is assumed; DS working sets overflow the 16 KB I-cache; placement alone moved gpSP's game time between 6.4 and 9.9 ms, gpSP notes 674, EXP-0058) | M3 measures the real mix and re-derives the target. Shared stubs ≤ 4 KB, 64-instruction cap tuned against misses, SRAM placement at M7. Per-class costs gated by plugin regions |
| 4 | JIT bugs and timing divergence | Bit-exact JIT vs block interpreter, branch-site checks with the determinism suite, lockstep shadow mode, 2M-instruction fuzzers per ISA. Per-game interpreter escape hatch (slow but correct) |
| 5 | qemu-arm is not an ARM926 (unaligned loads, CP15, STM PC+8, self-coherent translations) | `-cpu arm926` always; melonDS as the oracle for memory classes; plugin stale-fetch counter; A-bit only after calc_selftest.tns on the calculator |
| 6 | The M3c timing switch breaks games | Split into c1/c2/c3 switches, each reversible. Checkpoint scenes on all ROMs. The DraStic hack table plus per-game extra_cycles and quantum |
| 7 | SRAM or MMU edits freeze the calculator (PocketSNES froze twice, PocketSNES notes 286-295, EXP-0057; its mover has never run on hardware) | The window falls back to SDRAM at the same addresses. Crash marker, save/restore, debug guard. sram_probe.tns first (opt-in); the window itself only at M7 |
| 8 | SMC storms on overlay loads (Platinum) | 32 B granule invalidation, old==new filter, ITCM variants, flush counters on plat-door |
| 9 | Mid-frame VRAM changes under VBlank batching | HBlank-DMA catch-up, per-game "draw on VRAM write", queue overflow fallback, counters for display-time VRAM writes |
| 10 | Capture misdetection disables skipping | LCDC destination rule (DeSmuME GPU.cpp:3474-3480), tested; effective-capture counter in the bench |
| 11 | Flash space (three .ndz = 84.6 MiB of ~90 MB) and ROM miss hitches (~9.5 ms) | One or two games at a time, nspire-usbms (throughput unmeasured: run its calc/usbms_demo.c), 8 MB cache with sticky pages, prefetch, plat-door scene measures misses |
| 12 | Speed-model gaps (SRAM data, write-through, DMA contention, MCR cost, free file I/O) | Plugin extended in WI-3. Calculator speed test at M2, M4, M5, M6 and M7, refit with calibrate.py |
| 13 | Decompiler artefacts and NEON in ported SeedlessDS code | Named-field conversion while porting; NEON files rewritten (§6); every piece unit-tested against melonDS or NooDS first |
| 14 | Save corruption from a wrong type or a partial write | gamedb.bin + override, "none"/NAND types, temp + rename, flush on menu/exit/power-off hotkey |
| 15 | Input ergonomics: one touch surface, numpad d-pad | Four touch modes, touch-peek layout, remapping. Hands-on review of X/Y placement at M2 |
| 16 | A-bit clearing upsets OS calls | Masking stub is the default; A=0 only after calc_selftest; set again around every syscall |
| 17 | New "GP IPS" CX II panel has a different MADCTL (Ndless lcd_compat.c:326-335); the book layout is untested on it | Detect the panel; book layout falls back to the turned path |
| 18 | The 2D or 3D target kernels miss their per-pixel targets (all are targets or lost study measurements) | WI-3 rebuilds and benches them at M1 and §5 is re-derived from the new counts before M5 starts |

---

## 12. Test games wanted

These are commercial games beyond MKDS, NSMB and Platinum, ranked by value. They would be your own dumps, never shipped or uploaded. Game codes are confirmed from each dump's header; save types are from game_database.xml.

| Rank | Game | What it tests | Why our three don't cover it |
|---|---|---|---|
| 1 | Mario & Luigi: Bowser's Inside Story (CLJ*, EEPROM 8 KB) | The per-game timing machinery: DraStic gives it extra_cycles 2 plus a DMA cost model (gamedb.c:58-63) | None of AMC/A2D/CPU is in DraStic's hack table, so the ARM9 underclock and DMA-cost paths would ship untested |
| 2 | The Legend of Zelda: Phantom Hourglass (AZE*, FLASH 512 KB) | Engine/display association changed mid-frame when the map moves (DeSmuME GPU.cpp:829-834, GPU.h:1724-1726) under VBlank batching; follow-3D; stylus-only movement, so drag ("tap" mode) and touch-peek | None of the three swaps engines mid-frame or is played by dragging |
| 3 | The World Ends with You (code from the header) | Both screens in play at once (bottom touch combat, top d-pad combat), so L3/L4 are the only playable layouts; heavy touch and both engines drawn every frame | All three can be played on one screen; nothing exercises the both-screens cost row |
| 4 | Pokémon HeartGold / SoulSilver (IPK*/IPG*, FLASH 512 KB) | Timing headroom: DeSmuME gives these games 2 extra scanlines of CPU time (NDSSystem.cpp:3546, 1612-1621) | Platinum shares the engine but is not timing-flagged. HG/SS checks that DraStic's fast timing plus our slice choices are not too slow |
| 5 | Super Mario 64 DS (ASM*, EEPROM 8 KB; Korean 512 B) | EEPROM address width chosen by game code (DeSmuME mc.cpp:623-624); W-buffer depth for skybox/windows/water (rasterize.cpp:950); shadow volumes (rasterize.cpp:30); touch minigames | NSMB's EEPROM has no address-width quirk; none of the three uses the W-buffer |
| 6 | Advance Wars: Days of Ruin / Dual Strike | BG0/3D enabled at line 46 (GPU.cpp:5500-5510), which tests the per-line 3D check under batching; stable polygon sort (gfx3d.cpp:3238); highlight shading (rasterize.cpp:620-622); Z precision (rasterize.cpp:957) | Our three enable 3D for the whole frame and don't depend on sort stability |
| 7 | Mega Man Zero Collection | Per-line master brightness (GPU.cpp:2655-2663) and the line-262 HBlank DMA it conflicts with NSMB over (NDSSystem.cpp:1436-1455) | Regression partner for NSMB's raster effects; tests the HBlank-DMA catch-up and per-line brightness in the turn pass |
| 8 | Sonic Rush | Edge marking at 60 fps on fast-scrolling 3D bosses (rasterize.cpp:2381-2384); the deferred index buffer reset per layer (GPU.cpp:2849-2856) | Platinum uses edge marking only at 30 fps on a slow overworld, so the flagged edge pass's worst case and the Fast-quality toggle are untested; NSMB scrolls more slowly |
| 9 | Metroid Prime Hunters (AMH*, FLASH 256 KB) | A second 60 Hz first-person 3D load with continuous stylus aiming ("relative" touch mode); rumble pak absent (DeSmuME slot2.cpp:255) | MKDS uses no touch; tests relative touch and that a missing slot-2 device degrades gracefully |
| 10 | Animal Crossing: Wild World (ADM*, FLASH 256 KB) | RTC from the Nspire clock, including the day-of-week convention (DeSmuME rtc.cpp:160-167); long sessions with frequent saves | Our three don't depend on real time; this exercises the RTC option and deferred save write-back |

---

## 13. Milestone 1 work items

Directory contract, so the items can proceed in parallel:
- each item owns its directories;
- tests go in `tests/suites/<name>/` with a `<name>.mk` fragment defining `SUITE_<name>_SRCS`, a target (`host` or `arm`) and any data;
- until WI-1 lands, an item may run its suite with a local rule.

Layout:
- root `Makefile`, `mk/`, `tests/harness/`, `tests/run_all.sh`, `src/fe/fe_api.h`, `src/fe/headless_main.c` (WI-1);
- `src/noods/` (WI-2), `tools/speed/`, `tools/calc_speed/`, `tools/bench/` (WI-3), `tools/calc_probe/`, `tools/sram_probe/` (WI-4), `src/rom/` and `tools/{ndz,gamedb}.py` (WI-5), `src/core/cpu/` (WI-6), `src/ui/` (WI-7).

Order: WI-1's `fe_api.h` and headless runner land first (a day's work); WI-2 to WI-7 then run in parallel. WI-2's verification uses WI-1's runner, not WI-3's harness.

Nothing here deploys to a calculator, copies the game dumps, or modifies a reference tree.

### WI-1: Repo skeleton, the three builds, the unit-test runner, the core-UI API and the dev notes

- **Goal:** `make test` exists from day one and prints counts; `fe_api.h` and a minimal headless runner exist so WI-2 and WI-3 do not wait on each other; the dev notes stay current.
- **Files:**
  - `Makefile`, `mk/host.mk`, `mk/arm-qemu.mk`, `mk/tns.mk`;
  - `tests/harness/check.h`, `tests/harness/main.c`, `tests/run_all.sh`, `tools/ptest.sh`;
  - `src/fe/fe_api.h` (`fe_vblank`, `rom_read`, touch, lid, backup, state, options), `src/fe/headless_main.c` (ROM, frames, `args=FILE`, `keys=`, `dump=`, frame hashes);
  - `tests/suites/selftest/`, `tests/suites/platform_abi/`;
  - `docs/BENCH.md`, `docs/GOLDEN.md`, `.gitignore` (build/, *.nds, *.ndz, *.sav, *.dst).
- **Steps:**
  1. Write the arm-qemu flags exactly as in the NooDS speed-baseline fork's `speed/Makefile`, including `-U__INT32_TYPE__ -D__INT32_TYPE__=int` and the unsigned version for NooDS. Link with rdimon.specs, newlib_shim.c and arena_shim.c (copied from the fork's `speed/`).
  2. The `tns` target uses the Ndless SDK (nspire-gcc) and produces a stub `nds4nspire.tns` that runs the CX II check (`is_cx2` + clock) and exits.
  3. `check.h`: CHECK, CHECK_EQ_U32 and CHECK_MEM macros, a per-suite counter, and a summary line in the form `"<suite> N checks, F failed"`.
  4. `run_all.sh`:
     - discovers `tests/suites/*/*.mk`;
     - builds the host suites with gcc and the arm suites with arm-none-eabi-gcc;
     - runs the arm suites under `qemu-arm -cpu arm926` (never the default CPU);
     - prints one line per suite and a total, exit 1 on failure;
     - `make test SUITE=x` filters.
- **Unit tests added:**
  - `selftest`: the harness counts, failure exit code, mem compare;
  - `platform_abi`: on both host and arm, sizeof/alignment of the fixed-width types, little-endian, `uint32_t` type identity, the unaligned-load helper compiling to one LDR (objdump check on the ARM object), and a check that run_all.sh's qemu rejects a Thumb-2 halfword (proves `-cpu arm926`).
- **Verify:** `make test` on a clean checkout prints 2 suites and the total. Flipping one CHECK makes it print `1 failed` and exit 1. `make tns` produces a .tns. `git status` is clean.
- **Expected result:** about 45 checks, 0 failed, under 30 s; `nds4nspire.tns` under 100 KB.

### WI-2: Import NooDS and make it fit the CX II heap

- **Goal:** the three bench games run from boot to their bench scenes in the PC and arm-qemu builds of a NooDS core small enough for the calculator. This is the M1 core.
- **Files:**
  - `src/noods/`: core from the NooDS speed-baseline fork at upstream 4cb1439 plus the fa9ed2e build patches (SPEED_OPCODE_HOOK, NO_THREADS guards at gpu.cpp:310/567 and gpu_3d_renderer.cpp:143, explicit readFallback/writeFallback instantiations), copied with `git show`, never edited in place;
  - `src/noods/PROVENANCE.md`;
  - `src/noods/devices.h` (C API).
- **Steps:**
  1. Memory maps (memory.h:38-44): 0x100000 → 0x10000 entries, with 0xFFFF0000 in the fallback.
  2. Main RAM (memory.h:103): 16 → 4 MB. Drop NWRAM, DSi and GBA paths.
  3. Gpu3DRenderer buffers (gpu_3d_renderer.h:57-60): native size (256×192, no `×4` hi-res), **keeping both `[2]` layers**: the back layer exists for anti-aliasing (gpu_3d_renderer.cpp:300, 346-347) and all three games enable it.
  4. Remove the 1.5 MB ghosting static (gpu.cpp:202).
  5. Exceptions (core.cpp:40-42, 102, 249, 261; cartridge.cpp:228-233) become return codes.
  6. ROM data comes through `rom_read()`; at this stage a flat-file backend, with WI-5's cache plugged in later.
  7. Save type comes from a DB hook (stubbed until WI-5) that is **off by default**: the hash runs must match NooDS's own detection.
  8. Output: the shown screen as RGB565 plus a debug dump of the internal RGB6 frame.
  9. A `fe_vblank` wrapper loop over runCore() that loops until the frame is complete (runCore also returns on halt/unhalt, core.cpp:355).
  10. Fix the two short-enum state fields (cartridge.h:31,96; gpu_3d.h:30) with fixed-width types.
  11. Override settings defaults threaded2D, threaded3D, fpsLimiter (settings.cpp:23-37); never call Spu::getSamples (spu.cpp:679-688).
- **Unit tests added:**
  - `noods_memmap`: 10^5 random addresses per CPU through the shrunk maps vs the original map logic compiled side by side;
  - `noods_sizes`: sizeof(Core) ≤ 12 MB on arm;
  - `noods_state`: save/load round trip hash-identical over 300 frames on rockwrestler, for the state layouts before and after version 13 (issue #115 took the DSi's fields out: `src/noods/core/save_states.cpp`).
- **Verify:** WI-1's headless runner on the `speed/games.txt` scenes (key scripts `speed/games/{mkds,nsmb,platinum}.keys`). The internal RGB6 frames at MEASURE-1 and FRAMES-1 must be byte-identical to unmodified NooDS's `pc_f*.ppm` frames in the baseline fork's `build/speed-arm/runs/{mkds,nsmb,platinum}/`, compared via the RGB6 dump of a reference build. The heap high-water mark is logged by the shim (an M2 entry condition, ≤ 18 MB with Platinum and a 4 MB cache).
- **Expected result:**
  - sizeof(Core) about 10.5 MB on ARM (49.49 − 22.5 maps − 12 RAM − 0.75 NWRAM − 3.70 3D buffers);
  - model 47.4 / 114.6 / 68.6M instructions per frame (getFrame's 2.85M replaced by ~0.15M of RGB565 conversion);
  - frames identical.

### WI-3: Speed harness, the extended ARM926 plugin and the kernel benches

- **Goal:** one command benches all scenes and produces the table every milestone is gated on; the per-pixel kernel costs that §5 assumes are measured again from committed code.
- **Files:**
  - `tools/speed/` (headless main adapted to `fe_api.h`, calc_speed.sh, bench.sh, speed_report.py, games.txt, scenes.txt, games/*.keys, ported from the baseline fork's speed/ at 1ee2cbf);
  - `tools/calc_speed/arm926.c`: gpSP's fork (`tools/calc_speed/arm926.c` in the gpSP Nspire port) plus PocketSNES's imap/ibase/fastlo/fasthi/.misses from its `tools/calc_speed/arm926.c`;
  - `tools/calc_speed/calibrate.py`;
  - `tools/bench/` (video kernels: text bg4, identity ext-tile, compose, blends, spans flat/textured/Gouraud/depth-fail, xform, fog and edge post-passes);
  - `docs/BENCH.md`.
- **Steps:**
  1. Port the harness. Keep the `{ … }` script wrapping, the 255-byte `args=` rule and `-cpu arm926`.
  2. Add a plugin data fast region with a write-through option (`dfastlo=`, `dfasthi=`, `dfill=`), an MCR cost parameter, and the stale-fetch counter.
  3. Add region bucketing by symbol prefix for jit9, jit7, stubs and the other regions (§8).
  4. Write the kernels (the study's code is not on disk) and commit them with their measured counts. The study's figures (bg4 497,741-518,050; compp 829,030; blends 699,908; tex 1,871,855; xform 445,864 per 6,400 vertices) are context, not targets.
  5. Make the added scenes (nsmb-map, plat-battle, plat-bag, plat-door, mkds-menu-L3) on the PC build with new key scripts; add the ROM-miss and effective-capture counters.
  6. Run the baseline on unmodified NooDS, then on the WI-2 core once it exists. Re-derive §5 with `tools/budget.py` from the new kernel counts.
- **Unit tests added:**
  - `plugin_self`: known straight-line kernels give exact instruction counts, a strided-load kernel gives the expected misses, a write-then-fetch kernel gives the expected stale fetches;
  - `plugin_sram`: the SRAM data region reproduces the 1.8 vs 7.4 cycles per pixel for 32-bit reads within ±5%;
  - `kernels`: each kernel's output equals its C reference, and its count is within ±2% of the count committed with it.
- **Verify:** `tools/speed/bench.sh baseline` reproduces 50.14 / 117.28 / 71.31M (±0.1%) and the 8 homebrew rows of the baseline fork's `build/speed-arm/table.txt`.
- **Expected result:** the table is committed to docs/BENCH.md. One bench of the 11 original scenes takes about 30 minutes on 12 cores (6 min for the games, ~25 min for the homebrew, measured).

### WI-4: calc_probe.tns and sram_probe.tns, the calculator measurement builds

- **Goal:** measure the unknowns that block design decisions before anything depends on them, without any risky hardware edit in the default probe.
- **Files:**
  - `tools/calc_probe/probe.c`, `probe_host.c` (fake platform), `Makefile`;
  - `tools/sram_probe/` (separate, opt-in);
  - platform bits from PocketSNES `frontend/platform_nspire.cpp:64-128, 1595-2120` (timer, cache helpers, diagnostics);
  - `docs/PROBE.md` (result format).
- **calc_probe steps.** Measure and write each of these to `nds4nspire_probe.txt.tns`:
  1. Largest single malloc and total heap (descending 1 MB, pattern from overclock.cpp:135-145), freed after; the profile it would pick.
  2. touchpad_scan time: 1,000 calls timed on the SP804 at 32768 Hz; `touchpad_getinfo()` width and height.
  3. Sequential read MB/s on a 32 MB user-supplied file, and 100 random 32 KB reads (ms each).
  4. Whole-file write MB/s, and the largest file that can be written.
  5. In-place 512 B sector rewrite, then reopen and compare.
  6. 320×240 and 256×192 strip-turn ms; DMA output ms.
  7. Measured MHz, `is_cx2`, LCD panel type.
- **sram_probe** (opt-in, separate binary, run only deliberately): SRAM data read/write cycles in one window page via the mover at 0xA4009000-0xA4009FFF, with save/restore and a crash marker written before and cleared after. The default probe does not touch SRAM or page tables.
- Both assert they never touch 0xA4000000-0xA4007FFF.
- **Unit tests added:** `probe_format` runs the host build against a fake platform with known values and checks the results-file parser and formatter; `probe_math` checks the timer and MB/s arithmetic.
- **Verify:** the host builds write well-formed files; the Ndless builds link and their sizes are recorded. Run by hand on a calculator; nothing deploys automatically. The result files go into an experiment log entry.
- **Expected result:** a ~25-line results file. Expected ranges from the measurements so far: heap ≥ 12 MB (gpSP's ~11-12 MB runs), turn 2.33 ms full / ~1.7 ms for 256×192, read ~2.2 MB/s.

### WI-5: ROM pipeline: .ndz, gamedb.bin and the page cache

- **Goal:** Platinum fits in flash, every ROM read goes through a tested LRU cache, and the save type is right from the first boot.
- **Files:**
  - `tools/ndz.py`: trim to header 0x80; verify the 0xE7FFDEFF secure-area marker at 0x4000 (refuse encrypted dumps); per-32 KB-page zlib-9 with an offset table; a header block with code, banner and save type; optional split into parts;
  - `tools/gamedb.py`: SeedlessDS `app/src/main/assets/game_database.xml` → `gamedb.bin`;
  - `src/rom/rom_cache.c/.h` (from gpSP gba_memory.c:2333-2428: 32 KB pages in 1 MB blocks, LRU with sticky pages, prefetch hook);
  - `src/rom/ndz.c` (reader using the inflate gpSP's nspire_gbz.c uses);
  - `src/rom/gamedb.c`.
- **Steps:**
  1. Write the format spec in the experiment log.
  2. Python packer and C reader with shared test vectors.
  3. Binary DB of 8 B entries (code 4 B; type 3 bits + log2 size 5 bits; chip ID 3 B) sorted by game code with a binary-search lookup. Types: none, EEPROM, FLASH, FRAM, NAND.
  4. Banner extraction for the list cache.
  - Outputs go only to `build/ndz/` or a path the user gives.
- **Unit tests added:**
  - `rom_cache`: 10^5 random 512 B reads at 2, 4 and 16 MB cache sizes vs the flat file, including page-crossing reads;
  - `ndz`: byte-exact round trip on the 8 homebrew ROMs (and, in `make test-games`, the three bench games);
  - `gamedb`: 6,775 entries load; AMCE → FLASH 0x40000 id 204013, A2DE → EEPROM 0x2000, CPUE → FLASH 0x80000; 50 → none; 130 → NAND; unknown → not found;
  - `banner`: icon RGB565 CRC vs clean-room GBATEK banner decode (originally NooDS `nds_icon.cpp` until #115).
- **Verify:** `make test SUITE=rom_cache`, plus `tools/ndz.py` on the bench game dumps writing to `build/ndz/` only.
- **Expected result:** .ndz sizes 18.76 / 14.03 / 51.82 MiB (used 24.38 / 19.65 / 99.76 MiB); gamedb.bin = 54,200 B; 0 mismatches.

### WI-6: Thumb→ARM re-encoder and analyzer, with safe exhaustive tests (done; rewritten clean-room from ARM DDI 0100I in #115)

- **Goal:** start the CPU track. One ARM-only semantic path, proven against native execution where qemu is faithful and against the melonDS interpreter where it is not, ready for the M3 block interpreter.
- **Files:**
  - `src/core/cpu/thumb2arm.c/.h`: clean-room Thumb→ARMv5TE re-encoder written from ARM DDI 0100I chapter A6/A7 (#115; originally ported from SeedlessDS);
  - `src/core/cpu/analyze.c/.h`: clean-room ARMv5TE/ARMv4T instruction decoder, block scanner, liveness pass, and idle-loop check written from ARM DDI 0100I chapter A3–A5/A7 (#115; originally ported from SeedlessDS), with static record buffers, 32-byte record layout, 4 KB page bound, and 64-instruction cap (`AN_MAX_INSNS`);
  - `src/core/cpu/scan_join.c/.h`: optional block-join callback (`an_scan_block_join`) for SDK `Bcc +0; B +0; X` triples (EXP-0102);
  - `tests/suites/thumb2arm/` with a sandbox runner in ARM asm and `words.py` (GNU `as` reference digest generator for all 65,536 halfwords);
  - `tests/suites/analyze_records/` and `tests/suites/idle_loop/`;
  - the melonDS interpreter as an optional external test oracle (ARMInterpreter*.cpp, built by our Makefile). It was in `tests/oracle/melonds_arm/`; since #115 it lies outside the tree: `tools/oracles.sh` fetches it, `NDSPIRE_MELONDS` names its folder.
- **Steps:**
  1. Implement the re-encoder from ARM DDI 0100I, including the S-bit rules, the PC-alignment flag (`pc_aligned`), and BL/BLX prefix/suffix markers and fusion.
  2. Write the sandbox: map a 64 KB RAM window; load registers and CPSR; execute one Thumb instruction natively (BX into Thumb, then back); capture the state. Do the same for the re-encoded ARM word. Base registers of memory forms are clamped into the window.
  3. Classify every halfword first (`thumb_class`). Never execute SWI (0xDFxx), BKPT (0xBExx) or undefined classes natively; compare them structurally and against melonDS. Run loads/stores, PC-relative forms and branches against melonDS on computed values; run the rest natively.
  4. Implement record decoding, block scanning, backward liveness, and idle-loop detection from ARM DDI 0100I, and test them against independent forward definitions and GNU `as` encodings.
- **Unit tests added:**
  - `thumb2arm`: all 65,536 halfwords × 18 states (16 random + 2 edge sets: 0/1/0x7FFFFFFF/0x80000000/0xFFFFFFFF and shift amounts 0/1/31/32/33) = 1,179,648 cases;
  - `analyze_records`: all ARMv5TE/ARMv4T encoding classes and undefined opcode space, all 65,536 Thumb halfwords against `words.py` GNU `as` digests, hand-made blocks and 60,000 random blocks checking block ends, BL/BLX fusion, loop-head cuts, `an_scan_block_join`, liveness, and idle loops;
  - `idle_loop`: VCOUNT/IPC polling loops, stores, counters, system instructions, inner branches, and conditional-write cases.
- **Verify:** `make test SUITE=analyze_records,idle_loop` (always runs) and `make test SUITE=thumb2arm` with `NDSPIRE_MELONDS` set under plain qemu-arm `-cpu arm926`. Mismatches are listed by encoding class; a grep of the sandbox log shows no SVC or BKPT executed.
- **Expected result:** 1,179,648 `thumb2arm` checks, 0 failed (undefined encodings counted separately); runtime under 2 minutes; `analyze_records` and `idle_loop` pass on host and ARM.

### WI-7 (F0): gpSP frontend modules decoupled from the GBA core

- **Goal:** the gpSP-Nspire UI, list, config, keys, states and pacing modules build against a DS stub header, so F1 is integration, not surgery.
- **Files:** `src/ui/` (copies of the modules listed in §2.5, taken from the gpSP Nspire port), `src/ui/ds_frontend.h` (the stub that replaces gpSP's common.h, cpu.h, main.h, gba_memory.h, serial.h and nspire.h), `src/ui/PROVENANCE.md`, `tests/suites/ui_build/`.
- **Steps:**
  1. Copy the modules; replace each GBA include (nspire_input.c:5-14, nspire_frameskip.c:9-15, nspire_states.c:3-9, nspire_config.c:47-59) with the stub.
  2. List every 240×160, GBA key and GBA save assumption in `src/ui/PROVENANCE.md` and remove or parameterise it.
  3. Build them for pc and tns; the PC build draws the game list with fake banners to a PNG.
- **Unit tests added:** `ui_build` (all modules compile for both targets with no GBA symbol referenced: `nm` check), `keys_roundtrip` (bindings, clashes via `keys_drop_clashing_defaults`), `config_roundtrip`.
- **Verify:** `make test SUITE=ui_build`; the list PNG is looked at by eye.
- **Expected result:** 0 GBA symbols; the PNG shows the 5-row list layout of §4.

---

## Appendix A. Review decisions

The second review raised 38 findings against the first synthesis. Each was checked against the sources; 36 are accepted in full and 2 in part.

| # | Finding | Decision | Where |
|---|---|---|---|
| 1 | Memory stub uses the flagged entry as the bias; STRH to VRAM goes slow | Accepted. One table, `bic r2,r2,#7` in every fast path (cheaper in heap than split tables), unfilled value 3, STRB tests #6, STR/STRH #2; lean ARM7 index costs 2 instructions | §2.1, §2.2 |
| 2 | qemu-arm is not an ARM926 (unaligned LDR, mrc SIGILL, `-cpu any`) | Accepted; re-measured here (0x55443322 with `any` and `arm926`). `-cpu arm926` always, melonDS oracle for memory classes, masking stub default, calc_selftest.tns | §2.1, §8, §9 |
| 3 | thumb2arm would execute SWI/BKPT natively under qemu-user | Accepted. Never executed; base clamping; edge-value states | §9, WI-6 |
| 4 | Single 3D layer breaks M1 hash identity (AA on in all three games) | Accepted; checked (gpu_3d_renderer.cpp:300). Both layers kept, sizeof(Core) ~10.5 MB | WI-2 |
| 5 | Geometry-lite applied to the wrong frame | Accepted. Skip committed ~1.1 frames ahead, lite only for skipped images and never without a swap; on/off hash test | §2.3, §9 |
| 6 | NSMB's BG2/BG3 are extended rotscale BGs; DraStic's identity shortcut is bitmap-only | Accepted; checked (bg_affine.c:257 is in the bitmap sampler). Identity ext-tile kernel; NSMB 2D row 1.11M (1.31M without empty-row skips) | §2.3, §5 |
| 7 | Fog and edge passes missing; §12 wrong about edge marking | Accepted. Flagged-pixel post-passes with budget rows; Sonic Rush row rewritten | §2.3, §5, §12 |
| 8 | 0.75 ms fused output unachievable; the measured figures are per pixel | Accepted; per-pixel misreading confirmed (PocketSNES notes 224-230, EXP-0057). Further, PocketSNES measured bands slower (PocketSNES notes 325-345, EXP-0057), so the plain strip turn at the measured 1.71 ms is the plan and the fused band an M5 A/B; 0.86 ms only at M7 when measured | §1.2, §2.3, §5 |
| 9 | Event timing depends on link state | Accepted, fixed more strongly than proposed: checks moved to branch sites with one block entry, so placement depends only on guest code; determinism suite | §2.1, §9 |
| 10 | Arena flushes can free running code; cross-arena links go stale | Accepted. Dispatcher-only flush of all arenas of a CPU, lookaside and hash cleared; tiny-arena stress | §2.1, §9 |
| 11 | Cache maintenance missing for patches; untestable under qemu | Accepted. `jit_write_code()` for every code write; plugin stale-fetch counter must read 0 | §2.1, §8 |
| 12 | Checked/unchecked entry layout does not work; double charge; n > 255; r12 caller-saved | Accepted in part: the fixes are applied (4-instruction live-flag check, one charge per exit, split SUBs, r12 pushed on slow calls), and the dual entries are gone (#9). Rejected detail: the example "ARM7 ×2 × (1 + 2 extra_cycles) = 384" mixes ARM9-only extra_cycles into the ARM7, and 384 is an encodable ARM immediate (0x06 ror 26) | §2.1 |
| 13 | M3a block interpreter has no SMC invalidation | Accepted. Page-level invalidation on every write path from M3a | §7 |
| 14 | M3b cannot be hash-identical (NooDS byte writes, 0xFFFFFFFF slot) | Accepted; checked (memory.cpp:808-845, 728-729). M3b copies NooDS; M3b′ switches to hardware behaviour with new goldens | §2.2, §7 |
| 15 | M6 device swaps cannot be bit-exact | Accepted. Device tests + checkpoint screenshots | §7, §8 |
| 16 | Geometry oracles contradict each other | Accepted. melonDS GPU3D is the oracle from M6, with the compared fields listed | §2.3, §7 |
| 17 | One reciprocal per vertex breaks the M2 hash gate | Accepted. Correction step per quotient (+8), exhaustive range test | §2.3, §9 |
| 18 | melonDS oracle applies AA; thresholds disagree | Accepted. Bit 4 masked, AA differences reported separately; ±2 / ≥ 99% everywhere | §7, §9 |
| 19 | SPU busy time half of what it should be | Accepted; checked (spu.cpp:428, 467-470). ×4, per-format sample counts with PNT, loop/PSG/noise busy until stopped | §2.4 |
| 20 | HLE decompressors with raw pointers bypass SMC and dirty tracking | Accepted. `bus_write_block()`; jit_smc LZ77 case | §2.2, §9 |
| 21 | 2D dirty skip needs change-based marking and more triggers | Accepted; re-measured here (Platinum 173 of 300 frames repeat, NSMB and MKDS 0). Value compare, trigger list, on/off test | §2.3 |
| 22 | M1 work items not independent; two gates not verifiable without a calculator; SRAM mover at M1 | Accepted. WI-1 owns `fe_api.h` and the runner; heap and probe results are M2 entry conditions; sram_probe.tns separate and opt-in | §7, §13 |
| 23 | WI-3 kernel test circular | Accepted. Kernels committed with their own counts; old figures labelled as lost study measurements | §2.3, WI-3 |
| 24 | DB save types change the cartridge vs the NooDS bench states | Accepted. Hook off for M1 hash runs; states regenerated at M2 | §2.4, WI-2 |
| 25 | "Battery save survives a reboot" impractical at M2 speed | Accepted. PC-made .sav + homebrew exerciser; on the calculator, a state taken just before an in-game save | §7 |
| 26 | Bench scenes don't exercise misses, overlays, both engines or capture | Accepted. plat-door with streamed ROM and 2/8 MB caches, mkds-menu-L3, capture counter | §8, WI-3 |
| 27 | CX II detection by LCD layout accepts the HW-W CX | Accepted; checked (platform_nspire.cpp:445-448, libndls.h:149). `is_cx2` + clock ≥ 250 MHz | §1.1 |
| 28 | No plan below the lean profile | Accepted. Extra-lean 13.9 MB (12.9 MB + 1 MB ROM cache), probe picks the profile, refuse below | §2.2 |
| 29 | Hot section ≤ 16 KB equals the I-cache | Accepted. Stubs + dispatcher ≤ 4 KB, hot section ≤ 12 KB, I-miss gate | §8 |
| 30 | NEON far more widespread in the port sources | Accepted; counted here (16 files). NEON files marked as rewrites | §2, §6 |
| 31 | gpSP frontend modules tied to the gpSP core | Accepted; checked (include lists). WI-7 (F0) at M1 | §2.5, §13 |
| 32 | Swap/layout animations need the hidden screen | Accepted. Hidden engine drawn once for the transition, fade if capture is in use | §2.5, §4 |
| 33 | Touch: no `touchpad_read`, pad range from firebird "not on disk", ADC formula mismatch | Accepted in part: `touchpad_scan`/`touchpad_getinfo` and the firmware-consistent ADC are applied. Rejected detail: firebird is on disk (tools/firebird/core/keypad.h:75-76); the range is still read from `touchpad_getinfo()` because the real pads differ | §2.4, §2.5 |
| 34 | hle_bios.cpp:218 uses double sqrt | Accepted; checked. Integer sqrt | §2, §2.4 |
| 35 | The 32-slot adapter may not reproduce NooDS's scheduler | Accepted; checked (core.cpp:370-374 upper_bound). Duplicates and FIFO ties kept | §2.4, §9 |
| 36 | gamedb gaps: no-save entries, NAND, chip IDs | Accepted; checked (6,775 cartridges, 6,725 saves, 130 NAND). "none" and NAND types, chip ID in the 8 B entry | §2.4, WI-5 |
| 37 | Arithmetic errors | Accepted. All figures recomputed by `tools/budget.py`; MKDS vertex count unified at 4-6K; raster mix stated; state load 1.2 s | §1.3, §3, §5 |
| 38 | Citation drift | Accepted; checked. Line = sched.h:14 + gpu.c:30; gpSP notes 557-561, 625-629, 674, 479 (EXP-0058); PocketSNES notes 363-366  (EXP-0057)| throughout |
