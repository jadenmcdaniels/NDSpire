# CPU plan: M3b TLB, M3c slices, M4 ARMv5 JIT

Written at the end of M3a (branch m3/cpu, after merging master c64af8a) from what the block interpreter
(src/core/cpu/interp*.c, interp_glue.cpp) and its counters (docs/CPU-M3-REPORT.md) showed. Nothing in here is built
yet. Each stage ends at a gate; the block interpreter in lockstep with NooDS is the oracle for M3b/M3c-1, and the
slice-mode interpreter is the oracle for the JIT.

## 1. Guest state block (one per CPU, r11 points 4 KB above its start, DESIGN 2.1)
Today's interp_cpu_t (interp.h) already has the order the JIT wants; M4 turns it into a fixed-offset struct with
`_Static_assert`ed offsets and an asm include generated from it (never hand-written offsets, DEVNOTES 2.4):

| offset | field | notes |
|---|---|---|
| 0x00 | r[0..15] | current mode; pinned registers are spilled here only at switches and slow calls |
| 0x40 | r16 scratch, cpsr, next_pc | cpsr holds NZCVQ only while JIT code runs (host CPSR has the flags) |
| 0x4C | cycles_left (r12 spill), deadline, wake_flags, irq_pending | wake_flags: DMA, IRQ, halt, shorten-slice |
| 0x5C | resume (block, record index), refetch, snap words | snapshots only in exact mode |
| 0x80 | banks usr[8..14], fiq[7], svc/abt/irq/und[2], 5 SPSRs | swapped on mode change (interp_save_bank) |
| 0xF0 | rmap/wmap or TLB base, dtcm_base, dtcm_host, itcm_host | DTCM fast path (below) |
| 0x100.. | lookaside 256 x 12 B, then counters | within 4 KB of r11 for ldr/str immediates |
The TLB itself (1 MB ARM9, 1 MB/64 KB ARM7) sits at r11 + 0, the state block in the 4 KB below it.

## 2. M3b: software TLB (interpreter first, same entries the stubs use)
- Entry = (host - guest) | flags; bit0 read-slow, bit1 write-slow, bit2 ignore byte writes (unused until M3b').
  16 KB pages. Fill lazily from NooDS's maps: on a slow access the fill routine asks Memory's read/write maps for
  the 4 KB sub-pages and sets the entry fast only if all four map to one contiguous host range with no fallback;
  otherwise the entry stays slow (VRAM with overlapping banks, I/O, BIOS9 high, GBA slot).
- Code pages: write-slow is also set where the code bitmap has bits, so the SMC check moves out of the fast path
  (today's codepages test in WRX costs 3-4 instructions per store).
- DTCM: checked before the TLB in the ARM9 load/store fast path: `(a - dtcm_base) < 0x4000` then `ldr [dtcm_host, off]`
  (2 instructions + the access; 34-51% of ARM9 data accesses). ITCM is an ordinary TLB entry (it has code).
- Coherence: every caller of Memory::updateMap9/7 already reaches interp_map_begin/end; there the TLB clears the
  entries of the updated range (per 16 KB page, not the whole table). CP15 TCM writes, WRAMCNT, VRAMCNT, the per-slot
  VRAM remap on master, state load (clear all) all go through updateMap*. Clearing writes value 3 (unfilled).
- Gate: lockstep 0 divergences on the three games + 8 homebrew (same runs as M3a), goldens on PC and arm-qemu, a `tlb`
  suite (every region x size x alignment: fast hit == Memory::read/write, slow bits exactly where NooDS has fallbacks,
  remap coherence for each remap path), bench.

## 3. M3c-1: one driver for both CPUs (coroutine switch), still NooDS-exact
- Move BlkGlue::run_nds into interp.c as one function holding both CPUs' handler sets (interp_run.h included twice
  with a label prefix, IP_LBL(op_x) -> op9_x / op7_x). The switch saves {rec, c, cpsr, lim} of one CPU and loads the
  other's: about 10 instructions instead of the call, prologue, epilogue and driver iteration (today 0.5-1.0M per
  frame plus the batch entry/exit inside interp_run9/7; the ARM7 yields every 1.9-2.6 instructions).
- E (events[0].cycles), c9, c7 are read through pointers the glue sets once (EventQueue on master has a stable
  first-element accessor; re-read after every slow path, as today).
- Gate: lockstep 0 divergences, goldens identical, Platinum interp bucket <= 60 host per guest (today 62.7).

## 4. M3c-2: block slices (switch `slices=1`, default exact)
- The ARM9 runs to the head deadline (next event), checking cycles only at backward branches, calls, indirect
  branches, SWI and wake-flag writes (D4). The ARM7 then catches up over the same slice. IPC SYNC/FIFO, IE/IF/IME,
  WRAMCNT and HALTCNT writes set "shorten slice" so the other CPU runs before the writer continues.
- Sync quantum: start at 128 ARM9 cycles while the ARM7 is awake (DESIGN 2.1), measure 256/512 on the three games and
  the homebrew; keep the largest that reaches every checkpoint.
- Determinism suite (interpreter version of jit_determinism): same run twice; state save/load at random frames then
  300 frames; block cache 64 blocks vs 16K blocks; all identical. New goldens in docs/GOLDEN.md for slice mode only.

## 5. M4: ARMv5 JIT
(Built on branch m4/jit, 2026-11-28: section 9 below says what was built and where this section was wrong; struck
text is what changed.)
- Pinned host registers r4-r10 = guest {r0, r1, r2, r3, r4, r5, lr} (M3 histogram: lr outranks sp in ARM and Thumb;
  the top 7 are the same in both, so one map for both states). Re-check with slice-mode counters; Platinum's ARM9 has
  r12 4th: a per-game map is the fallback, not the default.
- ~~r11 TLB/state base~~ r11 = interp_cpu_t (the TLB pointer is loaded in the stubs, section 9), r12 cycles left,
  r0-r3/lr scratch, host CPSR = guest NZCV ~~(+Q bit in the state block)~~ and Q (`msr cpsr_f` carries bit 27).
- Block entry: `ldr` pinned regs from the state block are not needed per block (they stay in r4-r10 across linked
  blocks); the dispatcher loads them once per slice. Exit: `str` of next_pc, `sub r12` / `subs r12; blmi switch` at
  checked exits, return to the dispatcher with r0 = next pc. ~~`subs r12; blmi switch` at checked exits~~: the check is
  at the target block's checked entry and changes no flag (section 9).
- Stubs (shared, `bl`): ld32/ld16/ld8/lds16/lds8 (~~7-9~~ 9 instructions fast path on the ARM9, 11-13 on the ARM7),
  st32/st16/st8 (~~8-10~~ 9), ldm/stm (~~6 + n~~ 16 + n to 2n), ~~DTCM inline variant~~ (not built: the DTCM is a TLB
  entry and the stub is 9), lookaside probe for BX/POP pc/LDR pc/MOV pc (10 + 2 for the check), ~~switch (coroutine,
  ~12)~~ (not built: the slice loops are C, jit_run_nds), slow path (C call into jit_c_mem -> interp_g_read/write).
- Emission order: (1) ALU, MUL, CLZ, DSP, Q with condition kept, branches (B/BL/BX) behind `jit=1`, every other record
  runs through the interpreter one record per call (DESIGN 2.1 fallback); (2) loads/stores through the stubs;
  (3) LDM/STM; (4) linking + lookaside; (5) Thumb (same emitter, records from thumb_to_arm); (6) ARM7 v4T mode.
- Oracle: frames and per-block state bit-identical to the slice-mode interpreter on all scenes for 3000 frames;
  lockstep JIT vs interpreter per block exit (the existing lockstep stepper with the JIT as the "block" side);
  emitter fuzz on the block_interp case generator (it already makes every class with random states).

## 6. Risks seen in the code
- Unspecified argument order in NooDS (strdPr) means NooDS itself can differ between x86 and ARM builds.
- Pipeline staleness (snapshots) exists only in exact mode; slices and the JIT drop it (documented golden change).
- HLE IRQ return uses the 0xFF000000 word at 0xFFFF0000: an uncached record today; the JIT needs a stub for it.
- The block cache flushes when full (1-4 per game boot at 5.7 MB): the JIT's arena flush must stay in the dispatcher.
- noods_sizes' 18 MB arm heap limit already binds the interpreter's caches; the JIT arenas need the heap probe.

## 7. What M3b / M3c taught (branch m3/cpu2, 2026-11-28): corrections to the plan above
- **State block offsets** (section 1) are M3a's; interp_cpu_t has grown (tlb, tlb_n, dtcm_base/rlen/wlen/host, dl, ev,
  hit, shorten) and is `aligned(32)`. Generate the JIT's offsets from the struct (`_Static_assert` + asm include) as
  planned; do not copy the table. The TLB is a separate 1 MB interp_calloc today: for "TLB at r11 + 0, state in the 4
  KB below" allocate the state block and the ARM9 table as one block (4 KB + 1 MB; the ARM7 one 4 KB + 64 KB) and count
  it in blk_heap_bytes.
- **TLB as built** (interp.h, interp_glue.cpp tlb_compute): 32-bit entries `(host - guest) | flags`, 3 unfilled, 7 slow;
  ARM9 2^18 entries, ARM7 2^14 below 0x10000000 (above: slow, as NooDS) - so the ARM7 stub needs `movs r2, r0, lsr
  #28; bne slow` or the 1 MB table. On the PC build entries are relative to the Memory object (IP_TLB_REL). Coherence
  hooks: blk_on_tlb (updateMap9/7), blk_on_vram_slot (updateVramMaps), code_page (code bits 0 <-> nonzero), flush and
  state load clear all. The JIT's stubs read the same table; nothing to change there.
- **Write-slow on code pages is per 16 KB**: a store to data next to code takes Memory::write (NSMB: 19.5M slow stores
  in 3,700 frames from boot, I/O included). The JIT's st32 slow path should first test the 4 KB codepages byte and the
  32-byte granule mask (interp_code_write's filter) before calling into C.
- **DTCM inline check**: +1.6 to +2.6 instructions per ARM9 instruction in the interpreter (the test runs on every
  access); in the JIT it replaces a `bl` to a stub on DTCM hits, so measure it there (M6 A/B), do not assume.
- **Slice mode is the JIT's oracle** (M3c-2, `slices=1`): the check points are exactly the OP_S_* records
  (interp_branch.h): backward B (a B whose target <= its pc), BL, BLX (imm, reg), the Thumb BL/BLX suffixes, BX, LDR /
  LDM / ALU writing PC, SWI. A check point ends the slice when its end time is >= the slice deadline or >= the next
  event *read live* (a slow path that scheduled an event earlier is seen at the next check point); exception entries
  and HLE IRQ returns (CF_EXIT), CP15 writes and the stores to IPC/IE/IF/IME/WRAMCNT/HALTCNT also end it. Batches
  that a slow path ends otherwise (I/O, a TLB fill, a code store) continue the same CPU. So the JIT's budget register
  must be re-derived after every C call (`ldr r12, [r11, #deadline-or-event]`, not a constant), and the forward B
  exits only subtract (as DESIGN 2.1 says).
- **No guest instruction counter in the ARM build** (GCC spilled it in the merged driver; IP_COUNT_INSNS only on PC /
  STATS): guest counts for host/guest come from the STATS=1 PC build, as for the M3 report.
- **The merged C driver works only with few live locals**: GCC 14's allocator spilled cpsr/lim/the counter in a 100 KB
  computed-goto function. The JIT's interpreter fallback (one record per call) should call interp_drive(IPD_ONE9/7)
  with lim 0, never inline the interpreter into the dispatcher.
- **Stage 2 fix-up (branch m3/cpu3)**: the check-point list above is now what slice mode really decodes - until the
  fix-up the ARM cond-15 words (BLX label, the HLE IRQ return 0xFF000000, DLDI) and the Thumb BL / BLX suffixes, BLX
  reg and SWI were never check points (interp_decode_one returned before the mapping). A slow path that leaves its CPU
  halted (HLE IntrWait / Halt SWIs, the HLE IRQ return re-halting in IntrWait) ends the slice (st->shorten): the
  JIT's SWI and HLE-return stubs must return to the dispatcher there, never run on. Default quantum 512. The
  interpreter's dispatch base and condition table moved into interp_cpu_t (`tab`, `cond_tab`, 36 bytes after `ev`):
  take the JIT's offsets from the struct, as planned. DEVNOTES "CPU track: stage 2 fix-up".

## 8. Cache behaviour (added 2026-11-28; ARM926 model, 16 KB I + 16 KB D, 32-byte lines, 118-cycle fill)
- **Where the interpreter's time goes** (M3c-1, interp bucket): MKDS 11.39M instructions = 194.6 model ms (CPI 6.8),
  339K D-read misses and 162K I-misses a frame for 236K guest instructions: 1.4 D-misses and 0.7 I-misses per guest
  instruction. The D side is the records (32 bytes each, now one line, stream through the D-cache: the hot code of a
  frame is far more than 16 KB / 32 B = 512 records), the guest data, the register file; the I side is the 100 KB
  merged function whose hot handlers are spread over it.
- **Translated-code density target**: <= 16 host bytes per guest instruction on average (4 instructions: ALU 1, branch
  1-3, load/store call site 3-4 + the shared stub), so that the innermost loops fit the 16 KB I-cache (the per-frame
  working set of distinct guest instructions is not measured yet: the JIT's first counters should report it). Inline fast paths only for ALU, branches and the DTCM check; every other memory access is a `bl` to one
  of ~10 shared stubs kept contiguous (one 1-2 KB region; at M7 in the SRAM window with the dispatcher and the
  coroutine switch).
- **Arena placement**: blocks are appended in first-execution order, which keeps a loop's blocks together; link
  patches point inside the arena; nothing else is written into the arena's lines (no literal pools between hot
  blocks: per-block pools at the block's end, DESIGN 2.1). Flushes only in the dispatcher (unchanged).
- **What stays in the interpreter and how cold it must be**: the fallback records (complex MSR, LDM/STM ^, MCR,
  undefined, the HLE return word) run through interp_drive(IPD_ONE9/7); measured per frame they must stay under 1% of
  guest instructions (the M3 report's "other" class - SWI, MRS/MSR, MRC/MCR - is 0.5-2.7% of ARM9 instructions; SWI
  goes to the HLE C call directly, not the interpreter). The interpreter's 100 KB of code must never be on the per-instruction path.
- **Tables against the 16 KB D-cache**: guest state block hot part (r0-r15, cpsr, budget, deadline) in the first 3
  lines below r11; the TLB's working set is about 33 lines for the ARM9 (main RAM 256 entries + ITCM, DTCM, I/O, VRAM;
  an estimate) of the 1 MB table; the lookaside 256 x 12 B = 3 KB (96 lines) is the largest hot table: keep 256
  entries unless the measured hit rate says more; the block hash (128 KB) only on lookaside misses; block headers
  (44 B) and records are compile-time data, cold at run time.

## 9. What M4 built (branch m4/jit, 2026-11-28) and where sections 1, 5, 7 and 8 were wrong
Details and the measurements: DEVNOTES "CPU track: M4 JIT", docs/BENCH.md "CPU M4".
- **Section 1 (state block below the TLB) not done.** interp_cpu_t is embedded in interp_ctx_t with its 128 KB hash
  and another branch was changing it at the time; r11 points at the struct and the stubs load the TLB pointer (+1 instruction
  per access). The offsets are generated (src/core/jit/jit_offsets.c -> build/gen/jit_offsets.h), as planned.
- **"flags dead: subs r12; blmi" is not usable anywhere a slow path can follow.** A slice can end inside any store
  (IME, IPCSYNC, HALTCNT...) and an interrupt taken there saves the CPSR: flags that a later instruction would
  overwrite are still architectural state then, and the interrupted program's stack would differ from the oracle's.
  The JIT has no flag-clobbering glue at all: checks, the ARM9 memory stubs and the lookaside probe branch through
  the pc on a computed value; the ARM7 stubs save the flags (their 64 KB table needs a compare). No liveness
  analysis. Cost: one PC-writing ALU per check and per ARM9 access instead of a conditional instruction.
- **The check is at the target, not at the exit**: every block has a 3-word checked entry; check-point exits branch
  there, others to the body. Exits are 2 words whether or not they are check points.
- **Check points are what the interpreter's decoder made S records, not what DESIGN 2.1 lists**: Thumb BLX reg, a
  Thumb BL/BLX suffix and a Thumb SWI are not (interp_decode_one returns before the remap). The JIT asks the record.
- **Section 7 "budget re-derived after every C call"**: done as L = min(dl, *ev) kept in the state (`jit_lim`), r12 =
  L - 1 - c; a C path computes c from them and writes both back.
- **Call sites carry no cycle count and no pc** (section 8's 3-4 instruction call site is 2-3): the slow path finds
  both from the return address (blocks in code order + a per-block site table).
- **Section 8 "lookaside 256 x 12 B"**: 256 entries per source state missed 16-36% of the indirect branches of the
  three games (MKDS 2.5K misses a frame); see BENCH for the size kept.
- **Fallback share**: section 8 expected SWI + MRS/MSR + MRC/MCR at 0.5-2.7%; measured from boot 0.6-2.4% (ARM9) with
  MSR, SWPB (MKDS's lock), MCR (the wait-for-interrupt loop) and the SPSR/user-bank forms of the interrupt handlers
  on top; they are C cases of the JIT now (jit_sys), not interpreter calls.
- **One arena per CPU** instead of three for the ARM9; **no recursion in compile** (the dispatcher compiles one block
  per turn, so the 128 KB stack question of DESIGN 2.1 does not arise).

## 10. M4 stage 2 (branch m4/jit2, 2026-11-28): what changed against sections 5, 8 and 9
Details: DEVNOTES "CPU track: M4 JIT, stage 2", FINDINGS Part 20, docs/BENCH.md "CPU M4 stage 2".
- **Section 9's "4.0-5.7 host per guest for the translated code and its stubs" was a bucket error**: the memory stubs
  (stub9_*/stub7_*) were counted as "other". With them: 8.1 / 6.8 / 9.0 (MKDS / NSMB / Platinum) on the stage-1 code.
- **Arenas (section 5, 8, DESIGN 2.1 "Code arenas")**: no `.jit` section. Heap at attach (jit=1 only), each arena
  starting with a copy of the position-independent stubs (C reached through r11-relative pointers), so the "<= 32 MB
  from the stubs" question disappears; every branch encoding is range-checked (jit_b_reach). Two copies of the stubs
  (one an arena) instead of one shared region (section 8's "one 1-2 KB region").
- **Section 5's "switch (coroutine, ~12)"**: built as stub_run, the whole slice loop in assembler (both modes) entering
  translated code behind a stub_enter-like frame; a slice switch is about 60-70 instructions (stub_hit + stub_leave +
  the loop + the entry), not 12: the C side's loop state (globalCycles, the events' head, the two Interpreter::cycles,
  the quantum) lives in NooDS's objects, read through pointers, and every exit path pops the same 10-register frame.
- **Section 8's "I/O mirror" / DESIGN 2.4**: not built as a mirror. The hottest I/O registers are called directly from
  the JIT's slow path (no Memory layers); the time (Core::globalCycles) must still be written exactly as the
  interpreter's SYNC_OUT does on every slow access, and that needs the call site's pending cycles, i.e. the site
  table's D-cache line: a register read cannot be served in the stub without it.
- **msr cpsr_c** (section 9's "worth a stub"): a light C case behind stub_msrc (no fallback glue), not translated: the
  interrupt check after it is NooDS's schedule() and needs the exact time.
