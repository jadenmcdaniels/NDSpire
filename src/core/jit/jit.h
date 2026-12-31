/* M4: the ARMv5 JIT (DESIGN 2.1, docs/CPU-M4-PLAN.md). It translates the block interpreter's blocks (interp.h:
 * same analyzer, same records, same cycle charges and check points as slice mode, which is its oracle) into host ARM
 * code in a per-CPU arena, and runs the slices of `slices=1` with it when `jit=1`.
 *
 *  - jit.c        arenas, block table, dispatcher, the slice loops, slow paths, invalidation,
 *                 lockstep, counters, the start-up self-test
 *  - jit_cache.c  ARM926EJ-S cache maintenance (jit_write_code, jit_flush_caches)
 *  - jit_emit.c   records -> ARM words (runs on every build; on the PC build the words are never executed)
 *  - jit_stubs.S  entry/exit, memory stubs, the lookaside probe (copied into each arena at attach); ARM builds only
 *
 * Host registers in translated code: r4-r9 = guest r0-r5, r10 = guest lr, r11 = interp_cpu_t * (guest registers at
 * [r11, #4*n], the JIT's hot fields and the lookasides within 4 KB of it), r12 = cycle budget L - 1 - c (+ the cycles
 * of the block not yet subtracted), r0-r3 and lr scratch, host CPSR = guest NZCVQ.
 * On the PC build (x86-64) jit=1 runs everything but the translated code: blocks are found, compiled, linked,
 * invalidated and flushed the same way, and each block is executed by the interpreter, one record per call. */
#ifndef NDS4_JIT_H
#define NDS4_JIT_H
#include <stdint.h>
#include "../cpu/interp.h"

#ifdef __cplusplus
extern "C" {
#endif

/* exit reasons (jit_enter's return value; jit_stubs.S uses the numbers) */
#define JX_HIT       1   /* a checked entry found the budget used up: jit_arg = pc | T of the block not entered */
#define JX_DIRECT    2   /* an unlinked direct exit: jit_site = the address after its bl */
#define JX_INDIRECT  3   /* lookaside miss or a T change: jit_arg = the raw target value, jit_site = the call site, jit_hflags
                            * bit 8 = JI_NOCHECK (jit-dense2: the class, from the probe) */
#define JX_RESUME    4   /* a C helper left the block: next_pc, c (through jit_budget) and the flags are set */
#define JX_INVAL_C   5   /* the checked entry of an invalidated block: jit_arg = pc | T, jit_site = the block */
#define JX_INVAL_U   6   /* its unchecked entry */

/* kinds of an indirect branch (how the raw value becomes pc and T; interp_branch.h) */
#define JI_BX        0   /* BX, BLX reg: T = bit 0 */
#define JI_LOAD9     1   /* ARM9 LDR/LDM/POP into PC: T |= bit 0 ... as BX on the ARM9 */
#define JI_KEEP      2   /* T unchanged: ARM7 loads into PC, ALU into PC, Thumb BL suffix */
#define JI_NOCHECK   0x100 /* + this: not a check point (the record's op is not an OP_S_* one) */
#define JI_FUSED     0x200 /* dec06 jitfmt: + this: a check point whose probe tests the budget (stub_ind_*_f) */
/* dec06 jitfmt (headless jitfmt=MASK, default JF_ICHK | JF_FWD | JF_SPBLK | JF_BLPFX = 15 since jit-dense2): the block
 * format's cuts, each exact on its own */
#define JF_ICHK      1     /* an indirect branch's lookaside probe tests the target's budget itself and enters its body */
#define JF_FWD       2     /* a conditional forward B exits in line as a backward one does (JX_DENSE_EXIT) */
#define JF_SPBLK     4     /* jit-dense: an ARM9 LDMIA sp! / STMDB sp! (push, pop) through stub9_spia / stub9_spdb, which
                            * do the base's writeback: `mov r1, #4m; bl` in place of five words (jit_emit.c emit_block) */
#define JF_BLPFX     8     /* jit-dense: no lr constant for a Thumb BL / BLX prefix whose suffix follows it in the block
                            * (the suffix sets lr itself and takes its target from the prefix's record) */
#define JF_NOKIND    16    /* jit-dense2: no kind word after `bl stub_ind_*` (jit_emit.c emit_indirect). A lookaside miss
                            * takes its class from the probe (jit_stubs.S stub_ind_miss: jit_hflags) and its kind is
                            * JI_BX's rule whatever the format (jit.c jit_step_post JX_INDIRECT) */
#define JF_ALL       31

/* memory stub kinds (r2 of the slow path): size and what happens to the value */
#define JM_LD32  0
#define JM_LD16  1
#define JM_LD8   2
#define JM_LDS16 3
#define JM_LDS8  4
#define JM_ST32  5
#define JM_ST16  6
#define JM_ST8   7

#define JIT_LA_N     (2 * JIT_LA_TOT) /* total entries across both states */
#define JIT_TAIL_NONE 16

/* run-time switches (read at attach; the headless runner sets them from jit=, jitarena=, jitla=, jitlink=,
 * jitmax=, jitlock=) */
extern int nds_cpu_jit;                 /* 1 = the JIT runs the slices (needs slices=1) */
extern uint32_t nds_jit_arena_kb;       /* cap on each CPU's arena in KB (0 = the built size); tests use 64 */
extern int nds_jit_lookaside;           /* 0 = every indirect branch goes through the dispatcher */
extern int nds_jit_la0;                 /* ARM9 fused ARM front cache, read at compile */
extern int nds_jit_la2;                 /* cpu-stubs P4: 0 = no second-level lookaside (jitla2=; read at every driver entry) */
extern int nds_jit_link;                /* 0 = no direct exit is ever linked */
extern uint32_t nds_jit_max_recs;       /* blocks are cut after this many records for the emitter (0 = all; the
                                         * emitter fuzz uses 1) */
extern int nds_jit_native;              /* 0 = every record through the interpreter (the skeleton) */
extern int nds_jit_lockstep;            /* 1 = a shadow core runs the slice interpreter; compared after every block */
extern int nds_jit_drv;                 /* 1 = the slice loops in assembler (jit_stubs.S stub_run), 0 = in C (jitdrv=) */
/* Scalar memory and register transfers. Select before compiling blocks. */
#define JMR_WORD  1  /* pinned word loads */
#define JMR_STORE 2  /* pinned word stores */
#define JMR_SMALL 4  /* pinned unsigned byte and halfword loads */
#define JMR_POST  8  /* pinned post-index writeback */
#define JMR_TEMP 16  /* reuse an unpinned result in host r0 */
#define JMR_MOV  32  /* direct register moves to/from the state block */
#define JMR_ALL  63
extern int nds_jit_memreg;
extern int nds_jit_fmt;                 /* dec06 jitfmt (jitfmt=MASK, default JF_ICHK | JF_FWD): the block format's cuts, JF_* */
extern int nds_jit_sdk;                 /* sdk-leaf (sdkleaf=MASK, default JSDK_ALL): known NitroSDK leaf routines done whole
                                         * when their every word matches (jit_tpl.c, jit_emit.c jit_send) */
#define JSDK_IRQ  1u                    /* the interrupt-mask leaves (OS_EnableIrqMask & co.); this and the rest but SEND and JOIN: jit_tpl_arm.S */
#define JSDK_SEND_HEAD 0xE150000Cu      /* its first instruction: cmp r0, ip */
#define JSDK_SEND 2u                    /* a word-send loop to the GXFIFO moves runs into the stage (jit_emit.c jit_send_emit) */
#define JSDK_JOIN 4u                    /* blocks go on through a branch around one instruction (cpu/scan_join.h); every block, not
                                         * only that loop: joining it alone cost plat-door 0.1 ms */
#define JSDK_CPSR 8u                    /* OS_DisableInterrupts / OS_RestoreInterrupts in one block */
#define JSDK_DMA 16u                    /* MI_DmaSetParams up to its call of OS_RestoreInterrupts */
#define JSDK_COPY 32u                   /* MIi_CpuCopy16 to OAM */
#define JSDK_IRQFN 64u                  /* OS_SetIrqFunction / OS_GetIrqFunction of the GXFIFO interrupt */
#define JSDK_GXSEND 128u                /* the word-send loop where no stage is open (JSDK_SEND's loop) */
#define JSDK_IRQH 256u                  /* the interrupt handler: its entry and its return */
#define JSDK_ALL  511
extern int nds_jit_x;                   /* stage 3 (jitx=MASK, default all): 1 per-site I/O thunks, 2 the ARM7's stores to
                                         * its WRAM pages with code (code-page thunks, single and block), 4 msr cpsr_c in the
                                         * stubs (stub_msrcf; with mode changes since step 5), 8 LDM/STM runs to I/O
                                         * (stub_ioblk), 16 the SPSR forms of MRS/MSR, 32 lookaside entries that
                                         * change T, 64 lookaside misses served in assembler */
#define JX3_IO    1u
#define JX3_CODE  2u
#define JX3_MSR   4u
#define JX3_IOBLK 8u                    /* step 4: LDM/STM runs to I/O registers through per-site thunks (stub_ioblk) */
#define JX3_SPSR  16u                   /* step 5: mrs rd, spsr and msr spsr_<fields> translated (stub_mrs_spsr ...) */
#define JX3_LAFLIP 32u                  /* step 8: lookaside entries for branches that change T (stub_ind_flip) */
#define JX3_LAMISS 64u                  /* step 7: a lookaside miss whose target is compiled, in assembler */
#define JX4_TURN  128u                  /* stage 4 step 2: the due events and Core::running in the assembler driver */
#define JX4_IRQ   256u                  /* stage 4 step 3: an IRQ entry / HLE return keeps the driver's slice start */
#define JX4_UBANK 512u                  /* stage 4 step 3: LDM^ / STM^ without PC translated (the user bank) */
#define JX4_ERET  1024u                 /* stage 4 step 3: subs pc, lr / movs pc, lr through stub_eret */
#define JX4_LDMRUN 2048u                /* stage 4 step 4: LDM/STM transfer code with host ldm/stm runs */
#define JX5_HLERET 4096u                /* stage 5 step 1: the HLE IRQ return word in assembler (stub_hleret) */
#define JX5_IRQ    8192u                /* stage 5 step 1: the HLE IRQ entry in one C leaf (jit_hle_irq_enter) */
#define JX5_IOX    16384u               /* stage 5 step 2: IME / IE / IF thunks that do the access themselves */
#define JX6_LIT    32768u               /* stage 6: a pc-relative load's address as one constant (emit_mem) */
#define JX6_STMDB  65536u               /* stage 6: STMDB with writeback stores r0 as the new base (emit_block) */
#define JX6_LDMPC  131072u              /* stage 6: an LDM's new pc loaded into r0, no mov from r2 (emit_block) */

#define JX_DENSE_EXIT 262144u           /* quit after a terminal jump and emit backward conditional exits in line */
#define JX_MATH_SPAN 524288u            /* move DIV/SQRT operands through native LDM/STM */
#define JX7_CHAIN   2097152u            /* dec05 irq step 2: an HLE return with an interrupt pending enters it in place (interp_g_irq_fast) */
#define JX7_IRQTASK 4194304u            /* dec05 irq step 3: a running CPU's interrupt event without the task's function (stub_run .Ltasks) */
#define JX7_HITLINK 1048576u            /* dec05 irq step 1: a direct exit whose check ends the slice is linked too (jit.c jit_hit_link) */

struct jit_cpu;
/* attach/detach (interp_glue.cpp blk_attach/blk_detach): 0 ok, -1 out of memory (nothing stays allocated) */
int  jit_attach(interp_ctx_t *x);
void jit_detach(interp_ctx_t *x);
uint32_t jit_heap_bytes(void);          /* what jit_attach allocates (0 with jit=0); part of blk_heap_bytes() */
uint32_t jit_heap_bytes_on(void);       /* the same as if jit=1 (devices.h nds_jit_heap_bytes) */
uint32_t jit_meta_words(uint32_t recs); /* the site / exit tables' u32 words for a record cache of recs records */
/* the slice loops (interp.c interp_run_nds_c / interp_run_single_c hand over when ctx->jit) */
void jit_run_nds(interp_ctx_t *x);
void jit_run_single(interp_ctx_t *x, int arm7);
/* hooks from the block cache (interp.c) */
void jit_on_flush(interp_cpu_t *st);                    /* interp_flush: every block of this CPU is gone */
void jit_on_invalidate(interp_cpu_t *st, uint32_t bi);  /* block bi was invalidated (code written) */
/* stage 4 step 3: an interrupt entry made in C (interp_glue.cpp BlkGlue::interrupt: the HLE IRQ entry or the exception
 * vector) set refetch only to say "next_pc is a jump target": with refetch clear before, no block invalidated, no
 * snapshot and the map epoch unchanged (the arguments: those before the call), refetch is cleared again and the next
 * slice may start in the target's compiled body from the assembler driver (jit_resume) */
typedef struct { uint64_t inv; uint32_t epoch; uint8_t refetch; } jit_jump_t;
void jit_jump_mark(const interp_cpu_t *st, jit_jump_t *m);
void jit_irq_entered(interp_cpu_t *st, const jit_jump_t *m);
/* stage 5 step 1: the HLE IRQ entry (BlkGlue::interrupt, once IME, IE & IF and I clear are checked and the HLE BIOS
 * takes it; unhalt(0) is the caller's, after it) as interp_hle_irq + jit_irq_entered do it, for the common case in one
 * leaf; vaddr = the handler pointer's address (DTCM + 0x3FFC / 0x3FFFFFC). 0 = not taken, nothing written (the caller's
 * path runs) */
int jit_hle_irq_enter(interp_cpu_t *st, uint32_t vaddr);
/* stage 5 step 2: the interrupt registers a per-site thunk does itself (interp_glue.cpp jit_io_inline; 0 = through the
 * register function) */
enum { JIO_NONE, JIO_R_IME, JIO_R_IE, JIO_R_IF, JIO_W_IME, JIO_W_IE, JIO_W_IF,
       JIO_W_GXQ };   /* geom-lazy: a GXFIFO word into the ARM9's stage (st->jit_gxq; gpu_3d.cpp gxqClose) */
void jit_flags_update(interp_ctx_t *x);   /* (interp_glue.cpp interp_g_jit_iod) st->jit_irqok of both CPUs */

/* THE way translated code is written (project rule): after storing into [start, start + len) of an arena,
 * before anything may execute it. Calculator: ARM926EJ-S CP15 c7 cache maintenance (jit_cache.c); qemu-arm:
 * a plain function the ARM926 plugin watches (inval=); PC: nothing. */
void jit_write_code(void *start, unsigned len);
void jit_flush_caches(void);            /* whole-cache variant, after an arena flush */

/* the start-up self-test for the calculator (review-jit-hw finding 3; DEVNOTES "CPU track: M4 JIT, stage 2"):
 * 0 = code runs from heap memory as the arenas do, a word rewritten through jit_write_code and through
 * jit_flush_caches is the one that runs next (each line read before it is written, so the D-cache clean has work),
 * and a block entered through the stubs' copy reaches a TLB stub and leaves with the guest registers and flags; else
 * a mask of JST_* bits. Nothing it runs can run off its window (guard words return 0xBB). Needs about 170 KB of heap
 * for a moment; the JIT must not be attached. ARM builds; the PC build returns 0 without running anything.
 * jit_selftest() = 1 when the mask is 0. */
#define JST_NOMEM       0x001u  /* no heap for the test */
#define JST_LINE        0x002u  /* a word rewritten through jit_write_code ran wrong */
#define JST_LINE_STALE  0x004u  /* ... and the old (guard) word ran: a stale fetch */
#define JST_FLUSH       0x008u  /* the same through jit_flush_caches */
#define JST_FLUSH_STALE 0x010u
#define JST_REACH       0x020u  /* a stub of the copy out of bl reach of the test block */
#define JST_STUB_EXIT   0x040u  /* stub_enter -> block -> stub_exit_direct -> stub_leave: wrong reason or site */
#define JST_STUB_LOAD   0x080u  /* the word load through stub9_ld32 or the block's own ALU result wrong */
#define JST_STUB_REGS   0x100u  /* guest registers not kept */
#define JST_STUB_FLAGS  0x200u  /* guest NZCVQ or CPSR bits 26:24 or the budget not kept */
#define JST_STUB_HIT    0x400u  /* the checked entry with the budget used up did not leave through stub_hit */
#define JST_PATCH       0x800u  /* stage 3: a site's bl rewritten from the C path that site called (a per-site thunk's
                                 * patch, made under the running block) was not the code that ran next */
#define JST_CPATH       0x1000u /* stage 4 (review-jit3-hw finding 2): a C path of the stubs' copy was called that the
                                 * test does not make (every jit_cfn[] entry is a function that notes it and returns) */
uint32_t jit_selftest_mask(void);
int jit_selftest(void);
uint32_t jit_selftest_logged(void);     /* the mask, logged ("jit: self-test mask M") */
/* the core's log (devices.h nds_core_set_log): NULL = stderr; jit_logf writes one line through it */
extern void (*jit_log_hook)(const char *line);
void jit_logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const char *jit_fatal_msg(void);        /* the last fatal error's text ("" = none) */
void jit_info(interp_ctx_t *x, uint32_t *w);   /* devices.h nds_jit_info's words (25) */
void jit_zone_info(interp_ctx_t *x, uint32_t *used, uint32_t *size);   /* devices.h nds_jit_zone: [2] each */
/* zone14: the audible sound HLE answers (want 1) or not (0): the ARM7's zone bytes go to the ARM9's zone or back, at
 * the next driver entry (jit.c "lent zone pages"); ctx = Core::blk (an interp_ctx_t), may be 0 */
void jit_zone_lend(void *ctx, int want);
void jit_test_la_drop(void *ctx);   /* cpu-stubs P4 (tests, not in the calculator build): the first-level lookaside emptied */
void jit_mem_log(interp_ctx_t *x);
/* M7: nds_core_reset keeps the ARM9 arena (its first pages may be on the on-chip SRAM) for the next attach */
extern int nds_jit_park;
int jit_parked(void);
void jit_unpark(void);      /* M7 sram1: the arenas and tables as "mem:" lines (headless memlog=1) */

/* counters (per CPU, since attach) */
typedef struct jit_stats {
    uint64_t blocks, recs, native_recs, code_bytes, flushes, compiles_failed;
    uint64_t enters, hits, exits_direct, links, indirect_miss, indirect_tflip, resumes, invals, forwards;
    uint64_t fallbacks, slow_reads, slow_writes, slow_exits, site_miss, epoch_checks, epoch_dropped;
    uint64_t interp_recs;               /* records the dispatcher gave to the interpreter (uncached, snapshots) */
    uint64_t helpers;                   /* system records run by the JIT's own C cases (jit_sys) */
    uint64_t la_fast;                   /* stage 3 step 7: lookaside misses served in assembler (stub_ind_miss_0 / _1) */
    uint64_t la2;                       /* cpu-stubs P4: of those, the ones the second-level lookaside held */
    uint64_t thunks, thunks_undone;     /* stage 3: per-site thunks made, and undone (a map over the page, the direct
                                         * path off, the block killed) */
    uint64_t hle_fast, irq_fast;        /* stage 5: HLE IRQ returns done by stub_hleret, entries by jit_hle_irq_enter */
    uint64_t heat_counts, promoted, promoted_bytes, unlinked;   /* stage 6: counts made, blocks recompiled into the hot zone
                                         * and their bytes, links undone at the counts' starts */
    uint64_t zone_refills;              /* stage 6: blocks compiled into the zone at once (the last count's keys) */
    uint64_t frame_reads;               /* stage 6 (cpu 0's): the frame counter read for the counts' schedule */
    uint64_t irq_chain, irq_task;       /* dec05 irq: interrupts entered in place at an HLE return / at their event by the stub's call */
    uint64_t hit_links;                 /* dec05 irq: direct exits linked after their check ended the slice (jit_hit_link) */
    uint64_t sdk_made, sdk_dropped;     /* sdk-leaf: blocks compiled as an SDK leaf's intrinsic, and those killed together
                                         * because the direct I/O path no longer serves the interrupt registers */
    uint64_t lock_compared, lock_diverged;
    uint64_t opfall[512];               /* records compiled as fallbacks, by interpreter op */
    uint64_t exec_recs, exec_fallbacks; /* PC build: records executed inside blocks, and those of them that are fallbacks */
    uint64_t opdyn[512];                /* PC build: executed fallbacks by op */
    uint32_t stack_low;                 /* lowest host sp seen in the compiler (ARM) */
    uint32_t meta_max;                  /* most site/exit table words in use */
} jit_stats_t;
const jit_stats_t *jit_stats(interp_ctx_t *x, int cpu);
void jit_stats_print(interp_ctx_t *x);  /* the "jit:" summary lines on stderr */
/* summed over both CPUs at every detach (tests): blocks, flushes, links, invalidated blocks, indirect misses,
 * fallback calls, block entries from the dispatcher, hits; then (stage 6) the hot zone's counts of the ARM9, the ARM7,
 * the frame counter's reads for their schedule; then (dec05 irq) per CPU c at [11 + 3 c]: exits linked after their check
 * ended the slice, interrupts entered in place at an HLE return, interrupt events served by the stub's call; [17] the
 * events counted for the replay's token (interp_cpu_t.memo_ev of the ARM9's state) */
const uint64_t *jit_totals(void);

/* tests (tests/suites/jit_*): one block at st->next_pc compiled (cut to nds_jit_max_recs) and run from time c;
 * returns the time after it */
uint32_t jit_test_run(interp_cpu_t *st, uint32_t c);
extern uint32_t jit_test_dl;   /* jit_test_run's deadline after its start (default 0x40000000; dec06 jitfmt tests: 1) */
extern uint32_t jit_test_hit;  /* jit-dense2: whether the last jit_test_run's slice ended (st->hit) */
/* M7: where an arena allocated at raw starts (a page, its first two pages in one megabyte, at most JIT_ARENA_EXTRA in) */
uintptr_t jit_test_arena_start(uintptr_t raw);
/* stage 6: a hot-zone count started (start 1) or ended with its promotions (start 0) on this CPU now */
void jit_test_heat(interp_cpu_t *st, int start);
uint32_t jit_test_zone_room(interp_cpu_t *st, uint32_t bytes);
int jit_test_lend(interp_ctx_t *x, uint32_t *out);   /* zone14 (blk_test_jit_lend) */
void jit_test_dump(interp_cpu_t *st, uint32_t pc_t);    /* the block's records and host code on stderr */
/* the host words of the live compiled block for pc | T (tests: encoder checks); returns the count (0 = none) */
uint32_t jit_test_code(interp_cpu_t *st, uint32_t pc_t, uint32_t *out, uint32_t max);
/* sdk-leaf: 1 = the live block for pc | T is an SDK leaf's intrinsic, 0 = not, -1 = none; the CPU's made / dropped counts */
int jit_test_sdk(interp_cpu_t *st, uint32_t pc_t, uint32_t *made, uint32_t *dropped);
/* stage 4 (review-jit3-hw finding 1): thunks on both entries of the live block for pc | T, then the block killed;
 * 1 = both entries lead to stub_inval_* afterwards, 0 = an undo wrote an entry back, -1 = no block */
int jit_test_kill_entries(interp_cpu_t *st, uint32_t pc_t);
/* dec12 block-head: the newest copy of pc | T entered at its checked entry or body with a budget (jit.c; not in the
 * calculator build): out[9] = reason, site - P, arg, P, zone, room after it, NZCVQ changed, guest r1 delta, budget */
int jit_test_head(interp_cpu_t *st, uint32_t pc_t, int32_t budget, int body, uint32_t *out);
/* integ/r1: the arena or zone word at host address a (0 outside both), *forwards the forwards made (not in the
 * calculator build) */
uint32_t jit_test_word(interp_cpu_t *st, uint32_t a, uint32_t *forwards);
/* dec05 io7t: the CPU's live LDM / STM run thunks (jit_ioblk_try's; not in the calculator build) */
uint32_t jit_test_ioblk(interp_cpu_t *st);
/* lockstep: both cores' interpreters are attached; a is the JIT side, b the shadow. Returns 0, -1 on divergence */
int jit_lockstep_run(interp_ctx_t *a, interp_ctx_t *b, int single, int arm7);

/* glue for the slow paths (interp_glue.cpp): the lockstep store log of a CPU's core */
void interp_g_log_store(interp_cpu_t *st, uint32_t addr, int size, uint32_t value);

#ifdef __cplusplus
}
#endif
#endif
