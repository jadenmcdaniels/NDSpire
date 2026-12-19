---
id: EXP-0006
title: "CPU M4: the JIT (stage 1), translating the slice interpreter's blocks"
status: kept
area: jit
date: 2026-11-28
branch: m4/jit
bar: "M4 gate <= 8 host instructions per guest instruction (not met)"
result: "CPU buckets MKDS 9.65M -> 4.68M, NSMB 6.00M -> 2.09M, Platinum 10.44M -> 6.56M; 20.0/12.4/34.7 host per guest all in, 4.5/3.9/5.6 for the translated code; identical to the slice interpreter"
source: FINDINGS Part 18 ("CPU M4: the JIT"); DEVNOTES "CPU track: M4 JIT" (including "Left")
---

## What was asked

An ARM JIT (`src/core/jit/`: jit.c, jit_emit.c, jit_stubs.S, jit_offsets.c) behind `jit=1` (needs `slices=1`),
whose oracle is the slice-mode interpreter: frames, PCM and state files byte-identical.

## How it was measured

`ENGINE=core JOBS=3 FUNCS=40 tools/speed/bench.sh` on the three games with `slices=1` / `slices=1 jit=1` (qemu-arm -cpu
arm926 + ARM926 plugin, fill=118,write=6,word=6,writeback=60), `tools/cpu/jit_table.py`; counters from the run's
`jit:` lines over the 300-frame window; coverage from the PC build. Identity: tools/cpu/jit_ident_all.sh. Lockstep:
`jitlock=1` (LOCKSTEP=1 program). Fuzz: jit_fuzz.

## Design decisions kept

- Translates the interpreter's blocks (`interp_jit_find`), same records and cycle charges; untranslated records go
  through `stub_fallback` -> interpreter for one record.
- r11 = interp_cpu_t (not the TLB base; +1 instruction per access to load the TLB pointer).
- No stub or emitted glue changes host flags (an interrupt taken in a slow path saves CPSR, so clobbering would
  change the guest stack). Cycle check `mov r3, r12, asr #31; add pc, pc, r3, lsl #2; bl stub_hit`; ARM9 memory
  stubs pick fast/slow/unaligned with `add pc, pc, r3, ror #n` over 8-byte slots (9 instructions fast path; with
  tst/cmp it would be 8 and 2 but change flags); ARM7 stubs save/restore flags with mrs/msr.
- Check at the target's entry, not the exit: block = `[pc|T word][checked entry: 3 words][body]`; exits are
  `sub r12; b`.
- Budget r12 = L - 1 - c; call sites carry nothing (slow path finds pc/cycles from the return address via binary
  search + per-block site table + 64-entry cache).
- Linking only in the dispatcher; invalidation patches both entries, recompiles forward old links; map epoch change
  re-checks hosts.
- One arena per CPU (ARM9 2 MB, ARM7 512 KB).
- PC build runs the same dispatcher/compiler/linker with the interpreter executing a block (`jit_pc_exec`).

## Results (merged tree, master 21b61bd + m4/jit; bench m4-jit-e vs m4-base2)

| scene | CPU buckets/frame slice interp -> JIT | model ms | host/guest all in (interp) | translated code + stubs |
|---|---|---|---|---|
| MKDS | 9.65M -> 4.68M | 180.6 -> 92.6 | 20.0 (41.3) | 4.5 |
| NSMB | 6.00M -> 2.09M | 90.2 -> 41.7 | 12.4 (35.6) | 3.9 |
| Platinum | 10.44M -> 6.56M | 204.8 -> 141.1 | 34.7 (55.2) | 5.6 |

First run (before the merge): 23.9 / 14.5 / 35.1 all in; translated-only 4.7 / 4.0 / 5.7. The M4 gate (<= 8 all in)
was not met: the surroundings, not the translated code, are the cost.

- Density: 14.7-16.8 host bytes per guest instruction (MKDS 580 KB for 39,212 records, Platinum 483 KB for 28,656);
  99.5-99.9% of records translated.
- Surroundings, MKDS per frame ARM9 + ARM7: 5.4K + 3.1K slow accesses (115 instructions each before the device
  handler), 5.4K + 1.3K dispatcher entries (2.6K + 1.0K slice ends at quantum 128, 1.2K + 0.2K lookaside misses, 1.5K
  + 0.15K exits through C), 1.55K + 0.4K system records in C.
- Lookaside misses of indirect branches: 256 slots vs 1024 slots: MKDS 2.5K (36%) -> 1.2K (17%) of ~6.9K; NSMB 1.2K
  -> 0.6K of 3.6K; Platinum 1.7K -> 1.3K of 10.7K, 713 of them T changes (interworking returns never hit).
- Records run by the interpreter, first run: ARM9 2.42% / 0.62% / 2.32%, ARM7 1.07-1.33% (MSR 1.0M / 1.7M / 16.2M,
  SWPB 4.8M MKDS, MCR 2.1M / 1.8M / 3.0M, LDM/STM ^ 2.9M + 1.4M Platinum, MRS SPSR 1.4M, S-bit ALU to PC 1.5M, SWI).
  With those as C cases (jit_sys): after the merge, translated 97.6% / 99.5% / 97.8% (ARM9), 98.7-98.9% (ARM7);
  jit_sys 2.40% / 0.54% / 2.17%; interpreter 0.02% / 0.08% / 0.15% (all outside blocks).
- Identity: all 11 scenes identical on arm-qemu and PC, also with a 64 KB arena, lookaside off, links off, and from
  states loaded at 500/1000/2000. Lockstep 258.8M block comparisons, 0 diverged. jit_fuzz 305,345 cases, 0
  mismatches (90-92% translated). Stale fetches under the plugin: 0 everywhere.
- NooDS's ARM build differs from its x86-64 build in 29 of 305,345 fuzz cases (strdPr with Rd == Rn, LDM with the
  base listed): the JIT's oracle is therefore the same build's interpreter.
- Memory (stage 1): `.jit` 2,621,440 B in the image (moved to heap in EXP-0007), heap 846,496 B when jit=1, 32,768 B of
  lookasides inside interp_cpu_t in every block build. Used after the windows: at most 667 KB ARM9, 77 KB ARM7 arena.
- Stack: jit_compile ~2.0 KB below top, emitter frame ~2.4 KB; no recursion.

## Tried and changed

- **globalCycles rule** (found by lockstep): the first JIT wrote the time on every C path and never in translated
  `ldr pc`; Platinum's context restore put the interrupt event at 2081533698 instead of 2081533695. Now
  `jit_sync_out` only where the interpreter's slow branch runs, and translated `ldr pc` / `msr cpsr_f` store the
  time (emit_gcycles, 5 instructions). **Alternative measured and not kept**: every MSR as a C case: jitc bucket
  0.14M / 0.03M / 0.26M a frame larger (bench m4-jit-d).
- Thumb BLX reg / BL/BLX suffixes / SWI were not check points in the old decoder: the JIT asks the record
  (`rec_op(x) > OP_S_FIRST`).

## Pitfalls

- qemu builds keep a 448 MB heap in .bss: a nobits `.jit` landed out of `bl` reach (fixed by heap arenas in stage 2).
- GCC cloned `jit_write_code` (`.constprop.0`) so the plugin's `inval=` missed it: `noinline, noclone, noipa`.
- Block search by return address must use "last P below the address".
- `%.1f` in a counters line pulled in soft-float.
- A function-pointer table in .rodata of the .S needs load-time relocation on the calculator: addresses taken in C.

## Left (where the next step starts)

1. The surroundings are the cost, in order: I/O accesses (5-12K a frame ARM9, 3K ARM7; the path stub ->
   stub_mem_slow -> jit_c_mem -> jit_sync_site -> interp_g_* -> Memory fallback; hot ones want own paths: GX FIFO,
   SPU channel registers 2.8K stores/frame on MKDS ARM7, IME/IF); slice ends (no assembler coroutine switch);
   lookaside misses (0.6-1.3K/frame; T flips and conflicts); system records (1.5-3.5K/frame; MSR cpsr_c imm worth a
   stub).
2. Not built: PC-relative literal folding, inline DTCM check (by count 9 inline vs stub's 10 executed, not measured),
   ITCM variants, idle-loop skipping, LDRD/STRD, RSCS, unfused BLX suffix.
3. The JIT copies the slice loops and jit_sys handlers: a change to interp_drive must be mirrored.
4. Nothing had run on the calculator: cache maintenance (sequences from gpSP's nspire port), code execution from the
   arenas, the self-test (replaced in stage 2) all unproven.
