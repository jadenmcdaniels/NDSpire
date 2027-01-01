/* M4 JIT: arenas, jit_write_code, the block table, the dispatcher, the slice loops, the C paths the stubs call,
 * invalidation, lockstep, counters and the start-up self-test. See jit.h for the shape and DEVNOTES "CPU track:
 * M4 JIT" for the decisions. The oracle is the slice-mode interpreter (interp.c IPD_SNDS / IPD_SSINGLE*): the loops
 * below are copies of its loops, and everything a slice does to the machine must match it bit for bit. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "jit_int.h"
#include "jit_prof.h"
#include "../sram/sram.h"
#include "../sram/core_stack.h"   /* perf/core-stack: the log hook on the OS's stack */
#include "../cpu/irq_memo.h"

#ifdef V35_POOL
#include "v35_pool.inc"
#endif

int nds_cpu_jit;
uint32_t nds_jit_arena_kb;
int nds_jit_lookaside = 1;
int nds_jit_la0 = 1;
int nds_jit_la2 = 1;   /* cpu-stubs P4: the second-level lookaside (jitla2=) */
int nds_jit_link = 1;
uint32_t nds_jit_max_recs;
int nds_jit_native = -1;
int nds_jit_lockstep;
int jit_log_stores;

#define TF 0x20u
#define NZCVQ 0xF8000000u
#define MIN2(a, b) ((a) < (b) ? (a) : (b))

/* ---------------------------------------------------------------- code writes ------------------------------- */
#if defined(_TINSPIRE)
/* The calculator. Copied from gpSP r19, which runs its dynarec on this hardware: nspire/nspire.c:1493-1549
 * (warm_cache_op_range WOP_D_CLEAN, then WOP_I_INVALIDATE, as nspire_jit_cache_sync calls them) with the operations
 * of nspire/nspire_hw.h:65-74: clean the D-cache lines of the range, drain the write buffer, invalidate the I-cache
 * lines of the range. No variations. Out of line (review-jit2-hw finding 2): the self-test runs the same instructions
 * the compiler and the patches run, not an unrolled copy of its own (about 20 calls a frame after the first ones). */
__attribute__((noinline, noclone)) void jit_write_code(void *start, unsigned len)
{
    char *addr = (char *) ((uintptr_t) start & ~(uintptr_t) 0x1F), *end = (char *) start + len, *a;
    /* (each loop's asm has a "memory" clobber, so GCC cannot sink a code store below the clean once this is inlined:
     * review-jit-hw finding 4) */
    for (a = addr; a < end; a += 32) __asm__ volatile ("mcr p15, 0, %0, c7, c10, 1" : : "r" (a) : "memory");
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" : : "r" (0) : "memory");
    for (a = addr; a < end; a += 32) __asm__ volatile ("mcr p15, 0, %0, c7, c5, 1" : : "r" (a) : "memory");
}
/* gpSP r19 nspire_sync_written_code (nspire/nspire.c:1530-1534): clean_dcache (nspire_stack_glue.S:19-25: the
 * test-and-clean loop, then the write buffer drained) and the whole I-cache invalidated (nspire_hw.h:73-74) */
void jit_flush_caches(void)
{
    __asm__ volatile ("1: mrc p15, 0, r15, c7, c10, 3\n\t"
                      "bne 1b\n\t"
                      "mov r0, #0\n\t"
                      "mcr p15, 0, r0, c7, c10, 4" : : : "r0", "cc", "memory");
    __asm__ volatile ("mcr p15, 0, %0, c7, c5, 0" : : "r" (0));
}
#elif JIT_NATIVE
/* qemu-arm cannot execute MCR p15 (SIGILL in user mode) and keeps its own translations coherent: a plain function
 * the ARM926 plugin watches (inval=ADDR: r0 = start, r1 = length at its first instruction), so a fetch from a line
 * written and not passed through here counts as stale (tools/calc_speed/arm926.c) */
__attribute__((noinline, noclone, noipa)) void jit_write_code(void *start, unsigned len)
{
    __asm__ volatile ("" : : "r" (start), "r" (len) : "memory");
}
void jit_flush_caches(void) { }
#else
void jit_write_code(void *start, unsigned len) { (void) start; (void) len; }
void jit_flush_caches(void) { }
#endif

/* ---------------------------------------------------------------- arenas and tables ------------------------- */
/* The arenas are heap memory, allocated by jit_attach only when the JIT is on (review-jit-hw finding 2: a .jit
 * section cost every user its 2.5 MB of image, JIT on or off). Each starts with a copy of the stubs
 * (jit_stubs.S is position-independent), so translated code and the stubs it calls are never further apart than
 * one arena: bl reach does not depend on where the heap puts them. The PC build gets the same allocation and
 * stand-in addresses (its words are never executed). */
#if !JIT_NATIVE
#define JIT_PC_BASE9 0x10000000u    /* the PC build's stand-in host addresses of the two arenas */
#define JIT_PC_BASE7 0x18000000u
#endif
#define JIT_ARENA_ALIGN 4096u       /* the arena's start in its allocation: one 4 KB I-cache way */
#define JIT_SRAM_HEAD (2u * 4096u)  /* M7: the pages the SRAM mover takes from an arena's start (jit_sram_regions) */
_Static_assert(JIT_ARENA_EXTRA >= JIT_ARENA_ALIGN + JIT_SRAM_HEAD - 4096u, "room to start on a page in one megabyte");
/* M7 (the frontend polish track's finding): where the heap puts an arena decides whether its first two pages lie in
 * one megabyte; across a boundary the mover's dynamic mapping (one table at level 1) refused them and level 1's gain
 * from them was gone unseen. So the arena starts on the first page of its allocation whose JIT_SRAM_HEAD bytes stay in
 * one megabyte (the next megabyte's start when the first page is the last of a megabyte): at most JIT_ARENA_EXTRA
 * past the allocation's start, the arena's size still inside it. */
static uintptr_t jit_arena_start(uintptr_t raw)
{
    uintptr_t a = (raw + JIT_ARENA_ALIGN - 1) & ~(uintptr_t) (JIT_ARENA_ALIGN - 1);
    if ((a & 0xFFFFFu) > 0x100000u - JIT_SRAM_HEAD)
        a = (a + 0xFFFFFu) & ~(uintptr_t) 0xFFFFFu;
    return a;
}
uintptr_t jit_test_arena_start(uintptr_t raw) { return jit_arena_start(raw); }

static inline uint32_t *jit_ptr(struct jit_cpu *j, uint32_t addr) { return (uint32_t *) (void *) (j->arena + (addr - j->arena_base)); }
static uint32_t jit_maxblocks(interp_cpu_t *st) { return st->maxblocks; }
/* u32 words of site and exit tables for a record cache of recs records: 11/8 a record, so that the record cache fills
 * before they do. Measured (cpu4, FINDINGS Part 37): 1.18-1.23 words a compiled record on the ARM9 (NSMB 55,038 for
 * 45,043, MKDS 49,318 for 41,761, Platinum 35,208 for 28,614), 1.24-1.30 on the ARM7. With 3/4 a record (stage 1) the
 * tables of a 65,536-record cache were full at ~40,000 records, NSMB's and MKDS's working sets: every fill is a flush
 * of the whole arena (jit_compile returns 0, jit_step flushes). */
uint32_t jit_meta_words(uint32_t recs) { return recs + (recs / 8) * 3; }
static uint32_t jit_maxmeta(interp_cpu_t *st) { return jit_meta_words(st->maxrecs); }
static uint32_t jit_arena_bytes(int c)
{
    uint32_t kb = c ? JIT_ARENA7_KB : JIT_ARENA9_KB;
    return (nds_jit_arena_kb && nds_jit_arena_kb < kb ? nds_jit_arena_kb : kb) * 1024u;
}
_Static_assert(JIT_ARENA9_KB < JIT_REACH / 1024u && JIT_ARENA7_KB < JIT_REACH / 1024u, "an arena within bl reach of itself");

/* the bytes at an arena's start that hold the stubs' copy (blocks follow, 32-byte aligned) */
static uint32_t jit_stub_area(void)
{
#if JIT_NATIVE
    return (jit_stubs_bytes + 31u) & ~31u;
#else
    return 64u * JS_COUNT;
#endif
}

/* the core's log (devices.h nds_core_set_log; review-jit-hw finding 5): one line, no newline; NULL = stderr */
void (*jit_log_hook)(const char *line);
static char jit_fatal_text[160];
void jit_logf(const char *fmt, ...)
{
    char line[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    /* perf/core-stack: from a frame this runs on the core's stack: the frontend's hook (its log file) runs on the OS's,
     * handed a copy of the line in .bss, never the core stack's line (review-sram1 L2-1); stderr: fprintf's wrapper */
    if (jit_log_hook && cs_on()) {
        static char os_line[sizeof line];
        memcpy(os_line, line, sizeof line);
        CS_OS1(void, jit_log_hook, os_line);
    } else if (jit_log_hook) jit_log_hook(line);
    else fprintf(stderr, "%s\n", line);
}
const char *jit_fatal_msg(void) { return jit_fatal_text; }

static void jit_fatal(interp_cpu_t *st, const char *what, uint32_t v)
{
    snprintf(jit_fatal_text, sizeof jit_fatal_text, "jit: ARM%d fatal: %s (%08x), next_pc %08x", st->arm7 ? 7 : 9, what,
             (unsigned) v, (unsigned) st->next_pc);
    jit_logf("%s", jit_fatal_text);
    abort();
}

uint32_t jit_stub_off[JS_COUNT];
static void jit_stubs_init(void)
{
#if JIT_NATIVE
    /* (addresses taken in code, not in a data table: the calculator's loader relocates the program) */
    const uint32_t b = (uint32_t) (uintptr_t) stub_enter;
#define JIT_OFF(k, f) jit_stub_off[k] = (uint32_t) (uintptr_t) (f) - b
    JIT_OFF(JS_HIT, stub_hit); JIT_OFF(JS_EXIT_DIRECT, stub_exit_direct);
    JIT_OFF(JS_INVAL_C, stub_inval_c); JIT_OFF(JS_INVAL_U, stub_inval_u);
    JIT_OFF(JS_FALLBACK, stub_fallback); JIT_OFF(JS_SLOW_EXIT, stub_slow_exit);
    JIT_OFF(JS_IND_ARM, stub_ind_arm); JIT_OFF(JS_IND_THUMB, stub_ind_thumb);
    JIT_OFF(JS_IND_ARM_NC, stub_ind_arm_nc); JIT_OFF(JS_IND_THUMB_NC, stub_ind_thumb_nc);
    JIT_OFF(JS_MUL7, stub_mul7);
    { int i = JS_MEM;
#define JIT_ADDR9(n) JIT_OFF(i, stub9_##n); i++;
#define JIT_ADDR7(n) JIT_OFF(i, stub7_##n); i++;
      JIT_MEM_STUBS(JIT_ADDR9) JIT_MEM_STUBS(JIT_ADDR7) }
    JIT_OFF(JS_MEMLOG + JM_ST32, stub_log_st32); JIT_OFF(JS_MEMLOG + JM_ST16, stub_log_st16);
    JIT_OFF(JS_MEMLOG + JM_ST8, stub_log_st8);
    JIT_OFF(JS_BLKR, stub9_blkr); JIT_OFF(JS_BLKR + 1, stub7_blkr);
    JIT_OFF(JS_BLKW, stub9_blkw); JIT_OFF(JS_BLKW + 1, stub7_blkw);
    JIT_OFF(JS_BLK_SLOW, stub_blk_slow);
    JIT_OFF(JS_ENTER, stub_enter); JIT_OFF(JS_IND_EMPTY, stub_ind_empty); JIT_OFF(JS_RUN, stub_run);
    JIT_OFF(JS_MSRC, stub_msrc);
    JIT_OFF(JS_IO, stub_io); JIT_OFF(JS_IO_X, stub_io_x);
    JIT_OFF(JS_CW7, stub7_cw32); JIT_OFF(JS_CW7 + 1, stub7_cw16); JIT_OFF(JS_CW7 + 2, stub7_cw8);
    JIT_OFF(JS_MSRCF, stub_msrcf); JIT_OFF(JS_CW7BLK, stub7_cwblk); JIT_OFF(JS_IOBLK, stub_ioblk);
    JIT_OFF(JS_MRS_SPSR, stub_mrs_spsr); JIT_OFF(JS_MSR_SPSR, stub_msr_spsr);
    JIT_OFF(JS_BLKRU, stub9_blkru); JIT_OFF(JS_BLKRU + 1, stub7_blkru);
    JIT_OFF(JS_BLKWU, stub9_blkwu); JIT_OFF(JS_BLKWU + 1, stub7_blkwu);
    JIT_OFF(JS_ERET, stub_eret); JIT_OFF(JS_HLERET, stub_hleret);
    JIT_OFF(JS_IND_ARM_F, stub_ind_arm_f); JIT_OFF(JS_IND_THUMB_F, stub_ind_thumb_f);
    JIT_OFF(JS_IND_ARM_F0, stub_ind_arm_f0);
#define JIT_REG_OFF(r) JIT_OFF(JS_LDREG + r - 4, stub9_ld32_##r); \
    JIT_OFF(JS_LDREG + 7 + r - 4, stub9_ld16_##r); JIT_OFF(JS_LDREG + 14 + r - 4, stub9_ld8_##r); \
    JIT_OFF(JS_STREG + r - 4, stub9_st32_##r);
    JIT_REGS(JIT_REG_OFF)
#undef JIT_REG_OFF
    JIT_OFF(JS_LDRET, stub9_ldret);
    JIT_OFF(JS_SPIA, stub9_spia); JIT_OFF(JS_SPDB, stub9_spdb);
#undef JIT_OFF
#else
    for (int i = 0; i < JS_COUNT; i++) jit_stub_off[i] = 64u * (uint32_t) i;
#endif
}

/* the heap jit_attach takes with the JIT on (the "enough memory?" probe; jit_heap_bytes() is this or 0) */
uint32_t jit_heap_bytes_on(void)
{
    extern uint32_t blk_jit_sizes(int c, uint32_t *maxrecs);   /* interp_glue.cpp: the block cache's sizes */
    size_t n = 0;
    for (int c = 0; c < 2; c++) {
        uint32_t recs, blocks = blk_jit_sizes(c, &recs);
        n += sizeof(struct jit_cpu) + (size_t) blocks * (sizeof(jit_blk_t) + 4 + 2) + (size_t) jit_meta_words(recs) * 4;
        n += c ? 0u : (size_t) JIT_LA2_N * 8u;   /* (cpu-stubs P4: the second-level lookaside, the ARM9's only) */
        n += jit_arena_bytes(c) + JIT_ARENA_EXTRA;
    }
    return (uint32_t) n;
}
uint32_t jit_heap_bytes(void) { return nds_cpu_jit ? jit_heap_bytes_on() : 0; }

/* stage 6, the hot zone (see "the hot zone" below): pages from each arena's start for the stubs' copy and the zone
 * (the ones the on-chip SRAM mover is given), the plugin's model told they fill as SRAM (qemu, measurement), the counts'
 * schedule in frames */
uint32_t nds_jit_zone_pages[2] = { 2u, 1u };
/* M7 level 2: with the on-chip SRAM switch at level 2 (sram.c sram_wants_level2) the zones are level 2's budget
 * (sram_zone_pages_l2); a count set by hand (headless jitzone=N9,N7, the tests) other than the defaults stays. Read at
 * the attach and by jit_sram_regions in the same open, so the zone and the pages mapped agree. */
static uint32_t jit_zone_pages(int c)
{
    static const uint32_t dflt[2] = { 2u, 1u };
    uint32_t p = nds_jit_zone_pages[c];
    return p == dflt[c] && sram_wants_level2() ? sram_zone_pages_l2[c] : p;
}
int nds_jit_zone_model;
uint32_t nds_jit_heat_first = 2u, nds_jit_heat_maxgap = 3840u;
/* cpu-census (integ/r6: on by default, 16): headless jitheatvisit=D. D > 0: an entry counts only when its block is not
 * among this CPU's last D entries (at least D other entries came since its last one), so a block's heat is the number
 * of times it came back after other code ran (what an I-cache miss costs), not a loop's passes (FINDINGS Part 71;
 * jit_int.h jit_heat_visit, D at most JIT_HEAT_HIST). 0: a count's heat is every dispatcher entry (before integ/r6).
 * Read at every counted entry */
uint32_t nds_jit_heat_visit = 16u;
int nds_jit_heat_always;   /* counts also when the zone's pages are normal memory (tests, measurements) */
extern uint32_t nds_core_frame_count(void) __attribute__((weak));
static uint32_t jit_frame(void) { return nds_core_frame_count ? nds_core_frame_count() : 0u; }
/* the compiled copies in order_code / order_bi: k < norder the arena's (ascending), then the zone's at the top */
static inline uint32_t jit_order_n(const struct jit_cpu *j) { return j->norder + j->nzorder; }
static inline uint32_t jit_order_idx(const struct jit_cpu *j, uint32_t k) { return k < j->norder ? k : j->maxblocks - 1 - (k - j->norder); }
/* at an attach and every flush: the zone is empty. Before the first count: a count nds_jit_heat_first frames later;
 * after one: no new count, the keys it promoted compile into the zone as they come (jit_step), the next count where the
 * schedule had it */
static inline struct jit_cpu *jit_heat_other(const struct jit_cpu *j)
{
    const interp_cpu_t *o = j->st->jit_other;
    return o ? o->jit : 0;
}
static void jit_heat_schedule(struct jit_cpu *j, uint32_t f)
{
    struct jit_cpu *o = jit_heat_other(j);
    /* (boot-heat: a sparse zone stays armed for its one refresh over a flush: the promoted keys refill it as sparse
     * as it was, and no count follows a flush that kept keys; growth is measured again from the empty arena) */
    uint32_t sparse = !j->heat_on && j->heat_sparse == 1u;
    if (j->heat_on) jit_heat_release(o);   /* (a count a flush cut short) */
    j->heat_on = 0;
    jit_heat_window(j, f);
    j->heat_held = o && o->heat_on;
    j->heat_sparse = sparse;
    j->heat_order = 0;
    j->heat_links = (uint32_t) j->s.links;
    {   /* (cpu 0's heat_due is the one jit_drv_asm reads: the next driver entry looks) */
        struct interp_ctx *x = j->st->ctx;
        if (x && x->cpu[0].jit) x->cpu[0].jit->heat_due = f;
    }
    if (j->nzkeys) return;
    j->heat_done = 0;
    j->heat_gap = 0;
    j->heat_next = f + nds_jit_heat_first;
    if (j->heat_ended && (int32_t) (j->heat_last + 60u - j->heat_next) > 0) j->heat_next = j->heat_last + 60u;   /* (still
                                                 * 60 frames between two counts) */
}
static inline uint32_t jit_zkey_slot(const struct jit_cpu *j, uint32_t key)
{
    uint32_t h = (key * 2654435761u) >> 22;   /* (JIT_ZKEYS = 1024) */
    while (j->zkeys[h] != ~0u && j->zkeys[h] != key) h = (h + 1) & (JIT_ZKEYS - 1);
    return h;
}

static inline uint32_t *jit_la_slot(interp_cpu_t *st, uint32_t raw, uint32_t thumb)
{
    if (thumb) return st->jit_la + 4 * (((raw >> 1) ^ (raw >> 9)) & (JIT_LA_TSETS - 1));
    return st->jit_la + 4 * JIT_LA_TSETS + 4 * ((raw >> 2) & (JIT_LA_ASETS - 1));
}

/* cpu-stubs P4: the second-level lookaside's pair for a raw target of the source state `thumb` (jit_stubs.S
 * stub_ind_miss_0 / _1 compute the same index): {raw target, checked entry}, made only where a same-state lookaside
 * entry is made (jit_step, stub_ind_walk) and emptied with the lookaside (jit_la_clear: an arena flush, a count's start,
 * zone14's lend and return), so a pair is always one the lookaside could hold: a block killed since leads to the
 * dispatcher through its patched entries, as a stale lookaside way does. */
static inline uint32_t *jit_la2_slot(interp_cpu_t *st, uint32_t raw, uint32_t thumb)
{
    uint32_t i = thumb ? (raw >> 1) ^ (raw >> 13) : (raw >> 2) ^ (raw >> 14);
    return st->jit_la2 + 2 * (i & (JIT_LA2_N - 1));
}

static void jit_la_clear(interp_cpu_t *st)
{
    /* No raw PC can match the key of a neighbouring front slot. Even target 0 tries the normal sets. */
    uint32_t miss = st->jit->stub[JS_IND_EMPTY];
    for (int i = 0; i < JIT_LA0_N; i++) st->jit_la0[2 * i] = ((uint32_t) i ^ 1u) << 2;
    for (int i = 0; i < JIT_LA_N; i++) { st->jit_la[2 * i] = 0; st->jit_la[2 * i + 1] = miss; }
    if (st->jit_la2)   /* (the same convention: key 0, stub_ind_empty: a "hit" for target 0 goes to the miss path) */
        for (uint32_t i = 0; i < JIT_LA2_N; i++) { st->jit_la2[2 * i] = 0; st->jit_la2[2 * i + 1] = miss; }
}

static void jit_do_flush(struct jit_cpu *j)
{
#ifdef V35_POOL
    v35_revoke();
#endif
    j->arena_used = j->arena_first;
    j->norder = 0;
    j->nmeta = JIT_SDK_N;   /* (its first words: jit_sdk_code) */
    memset(j->blk, 0, (size_t) j->maxblocks * sizeof *j->blk);
    memset(j->sc, 0, sizeof j->sc);
    jit_la_clear(j->st);
    j->link_site = j->fwd_site = 0;
    j->la_pending = 0;
    interp_cpu_t *st = j->st;
    st->jit_resume = 0;
    st->jit_irqc = 0;   /* (stage 5: the IRQ entry's cached handler body is gone with the arena) */
    j->stay_interp = 0;
    j->flush_pending = 0;
    j->nthk = 0;
    j->nioblk = 0;
    j->nsdk = 0;
    j->zone_used = j->nzorder = 0;   /* (stage 6: the zone empties with the arena; the next count after nds_jit_heat_first frames) */
    j->zone2_used = j->zfill = 0;    /* (zone14: the lent segment too; it stays lent) */
    jit_heat_schedule(j, jit_frame());
    j->s.flushes++;
#if JIT_PROF
    if (jit_prof_cnt[j->st->arm7]) memset(jit_prof_cnt[j->st->arm7], 0, (size_t) j->maxblocks * 4);
#endif
    jit_flush_caches();
}

/* M7: the ARM9 arena kept over nds_core_reset while its first pages are on the on-chip SRAM (sram.c): nds_jit_park set
 * around the reset's detach; the next attach of the same size takes it; jit_unpark frees one nobody took */
int nds_jit_park;
static void *jit_park_raw;
static uint8_t *jit_park_arena;
static uint32_t jit_park_size, jit_park_used;
int jit_parked(void) { return jit_park_raw != 0; }
void jit_unpark(void) { if (jit_park_raw) interp_free(jit_park_raw); jit_park_raw = 0; }

int jit_attach(interp_ctx_t *x)
{
    x->jit = 0;
    if (!nds_cpu_jit || !x->slices) return 0;
    /* Both CPUs need their complete stub/zone prefix and space for the first regular compile.
     * Check before taking a parked arena or copying any code. Clamp page counts before converting to bytes. */
    uint32_t stubs = jit_stub_area(), bytes[2], mapped[2], first[2];
    for (int c = 0; c < 2; c++) {
        bytes[c] = jit_arena_bytes(c);
        uint32_t pages = jit_zone_pages(c);
        mapped[c] = MIN2(pages, bytes[c] / (2u * 4096u)) * 4096u;
        first[c] = mapped[c] > stubs ? mapped[c] : stubs;
        if (bytes[c] < JIT_WORST_BLOCK || first[c] > bytes[c] - JIT_WORST_BLOCK) return -1;
    }
    jit_stubs_init();
#ifdef NDS_LOCKSTEP
    if (nds_jit_lockstep) jit_log_stores = 1;   /* the store log is compared: stores take the C path, which logs them */
#endif
    for (int c = 0; c < 2; c++) {
        interp_cpu_t *st = &x->cpu[c];
        struct jit_cpu *j = (struct jit_cpu *) interp_calloc(1, sizeof *j);
        if (j) {
            j->st = st;
            j->maxblocks = jit_maxblocks(st);
            j->maxmeta = jit_maxmeta(st);
            j->blk = (jit_blk_t *) interp_calloc(j->maxblocks, sizeof(jit_blk_t));
            j->order_code = (uint32_t *) interp_calloc(j->maxblocks, 4);
            j->order_bi = (uint16_t *) interp_calloc(j->maxblocks, 2);
            j->meta = (uint32_t *) interp_calloc(j->maxmeta, 4);
        }
        st->jit = j;
        /* cpu-stubs P4: the second-level lookaside, the ARM9's only (jit_do_flush below empties it). The ARM7's would
         * serve ~50 misses in a walk and its 32 KB put heap_probe's tj2 (the calculator's open with On 2) over the
         * player's free memory less 512 KB */
        st->jit_la2 = j && c == 0 ? (uint32_t *) interp_calloc(JIT_LA2_N, 8) : 0;
        st->jit_nla2 = 0;
        if (!j || !j->blk || !j->order_code || !j->order_bi || !j->meta || (c == 0 && !st->jit_la2)) { jit_detach(x); return -1; }
        j->arena_size = bytes[c];
        if (c == 0 && jit_park_raw && jit_park_size == j->arena_size) {
            /* M7: the arena nds_core_reset kept (its first pages may be on the on-chip SRAM): the same memory, the bytes
             * it used cleared as a fresh allocation's are */
            j->arena_raw = jit_park_raw;
            j->arena = jit_park_arena;
            memset(j->arena, 0, jit_park_used);
            if (jit_park_used) jit_write_code(j->arena, jit_park_used);
            jit_park_raw = 0;
        } else {
            j->arena_raw = interp_calloc(1, j->arena_size + JIT_ARENA_EXTRA);
            if (!j->arena_raw) { jit_detach(x); return -1; }
            j->arena = (uint8_t *) jit_arena_start((uintptr_t) j->arena_raw);
        }
#if JIT_NATIVE
        j->arena_base = (uint32_t) (uintptr_t) j->arena;
        int alias = 0;
        if (c == 1) {
            struct jit_cpu *j9 = x->cpu[0].jit;
            uint32_t s9_lo = j9->arena_base, s9_hi = s9_lo + stubs;
            uint32_t a7_lo = j->arena_base, a7_hi = a7_lo + j->arena_size;
            if (jit_b_reach(a7_lo, s9_lo) && jit_b_reach(a7_hi - 4, s9_lo) &&
                jit_b_reach(a7_lo, s9_hi - 4) && jit_b_reach(a7_hi - 4, s9_hi - 4))
                alias = 1;
        }
        j->stubs_aliased = (uint8_t) alias;
        if (alias) {
            for (int k = 0; k < JS_COUNT; k++) j->stub[k] = x->cpu[0].jit->stub[k];
            j->arena_first = mapped[c];
            j->zone_base = j->arena_base;
            j->zone_end = j->arena_base + mapped[c];
        } else {
            memcpy(j->arena, (const void *) (uintptr_t) stub_enter, jit_stubs_bytes);   /* the stubs' copy */
            jit_write_code(j->arena, jit_stubs_bytes);
            for (int k = 0; k < JS_COUNT; k++) j->stub[k] = j->arena_base + jit_stub_off[k];
            j->arena_first = first[c];
            j->zone_base = j->arena_base + stubs;
            j->zone_end = j->arena_base + first[c];
        }
#else
        j->arena_base = c ? JIT_PC_BASE7 : JIT_PC_BASE9;
        for (int k = 0; k < JS_COUNT; k++) j->stub[k] = j->arena_base + jit_stub_off[k];
        j->arena_first = first[c];
        j->zone_base = j->arena_base + stubs;
        j->zone_end = j->arena_base + first[c];
#endif
        j->zone_used = j->nzorder = 0;
        j->zone_mapped = mapped[c];
#if JIT_NATIVE && !defined(_TINSPIRE)
        if (nds_jit_zone_model && mapped[c]) sram_model_mark(j->arena_base, mapped[c], 1);   /* (measurement) */
#endif
        st->jit_cfn[0] = (uint32_t) (uintptr_t) jit_c_mem;
        st->jit_cfn[1] = (uint32_t) (uintptr_t) jit_c_fallback;
        st->jit_cfn[2] = (uint32_t) (uintptr_t) jit_c_block;
#if JIT_PROF
        if (!jit_prof_cnt[c]) jit_prof_cnt[c] = (uint32_t *) calloc(j->maxblocks, 4);
#endif
        j->epoch_seen = *st->epoch;
        st->jit_eseen = j->epoch_seen;
        st->jit_epochp = st->epoch;
        st->jit_blocks = st->blocks;   /* (also at every slice-loop entry; stage 5: the IRQ entry reads it, tests too) */
        st->jit_other = &x->cpu[1 - c];
        st->jit_cfn[3] = (uint32_t) (uintptr_t) interp_g_running;
        st->jit_cfn[4] = (uint32_t) (uintptr_t) interp_g_tasks;
        st->jit_cfn[5] = (uint32_t) (uintptr_t) jit_drv_slice_c;
        st->jit_cfn[6] = (uint32_t) (uintptr_t) jit_drv_after_c;
        st->jit_cfn[7] = (uint32_t) (uintptr_t) jit_c_msr;
        st->jit_cfn[8] = (uint32_t) (uintptr_t) jit_ioblk;
        st->jit_cfn[9] = (uint32_t) (uintptr_t) interp_g_irq_fast;   /* (dec05 irq: was interp_g_irq_check) */
        st->jit_cfn[10] = (uint32_t) (uintptr_t) jit_c_hle_la;
        st->jit_tail = JIT_TAIL_NONE;
        jit_do_flush(j);
        j->s.flushes = 0;
    }
    x->jit = 1;
#ifdef V35_POOL
    v35_attach(x);
#endif
    interp_cw_all(x);   /* (stage 3: the ARM7 WRAM code map, kept from now on) */
    jit_logf("jit: on: ARM9 arena %08x (%u KB), ARM7 arena %08x (%u KB), stubs %u B, heap %u B",
             (unsigned) x->cpu[0].jit->arena_base, (unsigned) (x->cpu[0].jit->arena_size >> 10),
             (unsigned) x->cpu[1].jit->arena_base, (unsigned) (x->cpu[1].jit->arena_size >> 10),
             (unsigned) x->cpu[0].jit->arena_first, (unsigned) jit_heap_bytes());
    return 0;
}

/* M7: what of the arenas may go to the on-chip SRAM (src/core/sram/sram.c sram_core_on): [0] the ARM9 arena's first
 * nds_jit_zone_pages[0] pages (jit_zone_pages: default 2, the stubs' copy, jit_stubs_bytes, and the hot zone; M7 level 2
 * more), [1] the ARM7 arena's first nds_jit_zone_pages[1] (default 1). Each arena's first two pages lie in one megabyte
 * (jit_arena_start) and are one region; a zone's pages after them are a region of their own, after both arenas' first
 * pages, so a megabyte boundary there costs only them. Pages written while they run (compiles, links, patches, thunks,
 * stage 6's promotions): the mover copies them back at its stop. */
void jit_sram_regions(void *ctx, sram_region_t *out, int *n, int max)
{
    interp_ctx_t *x = (interp_ctx_t *) ctx;
    sram_region_t rest[2];
    int nrest = 0;
    *n = 0;
    for (int c = 0; x && x->jit && c < 2 && c < max; c++) {   /* (max 1: the ARM9 arena alone, level 1) */
        struct jit_cpu *j = x->cpu[c].jit;
        if (!j || !j->arena) continue;
        _Static_assert(JIT_ARENA_ALIGN % 4096u == 0, "the arena starts on a page (review-sram1 finding 11)");
        uint32_t pages = j->zone_mapped / 4096u, head = pages < JIT_SRAM_HEAD / 4096u ? pages : JIT_SRAM_HEAD / 4096u;
        if (!pages) continue;
        out[*n].va = (uint32_t) (uintptr_t) j->arena;
        out[*n].len = head * 4096u;
        out[*n].max_pages = head;
        out[*n].dynamic = 1;
        (*n)++;
        if (pages > head) {
            rest[nrest].va = (uint32_t) (uintptr_t) j->arena + head * 4096u;
            rest[nrest].len = (pages - head) * 4096u;
            rest[nrest].max_pages = pages - head;
            rest[nrest].dynamic = 1;
            nrest++;
        }
    }
    for (int k = 0; k < nrest; k++) out[(*n)++] = rest[k];
}

/* M7 sram1: the JIT's heap objects as "mem: NAME ADDR SIZE" lines (interp_glue.cpp BlkGlue::mem_log, headless memlog=1) */
void jit_mem_log(interp_ctx_t *x)
{
    for (int c = 0; x && x->jit && c < 2; c++) {
        struct jit_cpu *j = x->cpu[c].jit;
        int n = c ? 7 : 9;
        fprintf(stderr, "mem: jit%d.cpu %08x %u\n", n, (unsigned) (uintptr_t) j, (unsigned) sizeof *j);
        fprintf(stderr, "mem: jit%d.stubs %08x %u\n", n, (unsigned) j->arena_base,
                (unsigned) (j->stubs_aliased ? 0u : jit_stub_area()));
        fprintf(stderr, "mem: jit%d.zone %08x %u\n", n, (unsigned) j->zone_base, (unsigned) (j->zone_end - j->zone_base));
        fprintf(stderr, "mem: jit%d.arena %08x %u\n", n, (unsigned) (j->arena_base + j->arena_first),
                (unsigned) (j->arena_size - j->arena_first));
        fprintf(stderr, "mem: jit%d.blk %08x %u\n", n, (unsigned) (uintptr_t) j->blk, (unsigned) (j->maxblocks * sizeof *j->blk));
        fprintf(stderr, "mem: jit%d.order %08x %u\n", n, (unsigned) (uintptr_t) j->order_code, (unsigned) (j->maxblocks * 4));
        fprintf(stderr, "mem: jit%d.order_bi %08x %u\n", n, (unsigned) (uintptr_t) j->order_bi, (unsigned) (j->maxblocks * 2));
        fprintf(stderr, "mem: jit%d.meta %08x %u\n", n, (unsigned) (uintptr_t) j->meta, (unsigned) (j->maxmeta * 4));
    }
}

/* devices.h nds_jit_info (interp_glue.cpp passes the open core's context, or NULL): w[0] on, [1..2] arena, [3..4]
 * arena bytes, [5..6] arena used, [7] stub bytes, [8] the image's stubs, [9] reach margin, [10] heap bytes, then two
 * words each (ARM9, ARM7): blocks, flushes, fallbacks, helpers, interp, compiles failed, invals */
void jit_info(interp_ctx_t *x, uint32_t *w)
{
    memset(w, 0, 4 * 25);
    if (!x || !x->jit) return;
    w[0] = 1;
    for (int c = 0; c < 2; c++) {
        struct jit_cpu *j = x->cpu[c].jit;
        const jit_stats_t *s = &j->s;
        w[1 + c] = j->arena_base; w[3 + c] = j->arena_size; w[5 + c] = j->arena_used;
        w[11 + c] = (uint32_t) s->blocks; w[13 + c] = (uint32_t) s->flushes; w[15 + c] = (uint32_t) s->fallbacks;
        w[17 + c] = (uint32_t) s->helpers; w[19 + c] = (uint32_t) s->interp_recs; w[21 + c] = (uint32_t) s->compiles_failed;
        w[23 + c] = (uint32_t) s->invals;
    }
    w[7] = jit_stub_area();
#if JIT_NATIVE
    w[8] = (uint32_t) (uintptr_t) stub_enter;
#endif
    w[9] = JIT_REACH - (x->cpu[0].jit->arena_size > x->cpu[1].jit->arena_size ? x->cpu[0].jit->arena_size : x->cpu[1].jit->arena_size);
    w[10] = jit_heap_bytes();
}

/* logger-off part B (devices.h nds_jit_zone): each CPU's hot zone, bytes filled and its size */
void jit_zone_info(interp_ctx_t *x, uint32_t *used, uint32_t *size)
{
    for (int c = 0; c < 2; c++) {
        struct jit_cpu *j = x && x->jit ? x->cpu[c].jit : NULL;
        used[c] = j ? j->zone_used + j->zone2_used : 0;   /* (zone14: the ARM9's with the lent segment, the ARM7's 0 then) */
        size[c] = j ? j->zone_end - j->zone_base + j->zone2_end - j->zone2_base : 0;
    }
}

/* the assembler driver's counts into the stats */
static void jit_fold(interp_cpu_t *st)
{
    struct jit_cpu *j = st->jit;
    if (!j) return;
    j->s.hits += st->jit_nhit; j->s.enters += st->jit_nenter;
    j->s.slow_reads += st->jit_nslow[0]; j->s.slow_writes += st->jit_nslow[1];
    j->s.la_fast += st->jit_nlafast;
    j->s.la2 += st->jit_nla2;
    st->jit_nla2 = 0;
    j->s.hle_fast += st->jit_nhle; j->s.irq_fast += st->jit_nirq;
    j->s.irq_chain += st->jit_nchain; j->s.irq_task += st->jit_ntask;
    st->jit_nhit = st->jit_nenter = st->jit_nslow[0] = st->jit_nslow[1] = st->jit_nlafast = st->jit_nhle = st->jit_nirq = 0;
    st->jit_nchain = st->jit_ntask = 0;
}
static uint64_t g_totals[23];   /* (stage 6: [8] / [9] the hot zone's counts of the ARM9 / ARM7, [10] the frame reads;
                                 * dec05 irq: [11 + 3 c] the CPU c's hit links, interrupts chained, interrupt events by the stub's call;
                                 * [17] cpu[0].memo_ev, the events the dispatchers counted for the replay's token) */
const uint64_t *jit_totals(void) { return g_totals; }

const char *nds_jit_map_path;
#if JIT_NATIVE && !defined(_TINSPIRE)
/* stage 6 (measurement, qemu builds): jitmap=FILE (headless) writes every live block at detach, one line
 * each: "b CPU P BYTES KEY RECORDS x<exit offsets> s<site offsets>" (hex offsets from P: an exit's is the address
 * after its branch, a site's the return address); tools/cpu/jit_map.py joins it with a bench run's per-pc counts */
/* jit-dense (measurement): the block's records after its words, "g OK OFF:PC:RAW:CLS ... END": the block emitted again
 * at its own address into a scratch buffer with the record offsets on (jit_out_t.recoff); OK = 1 when that gives the
 * live block's length (then OFF is the word at which record k's code starts, END the body's end), 0 when it does not
 * (a block cut by jit_compile's retry, an SDK leaf whose slot is gone: OFF and END are then not to be used). RAW is the
 * Thumb halfword or the ARM word, CLS the emitter's class (jit_emit.c classify, 0 = the interpreter's record) */
static void jit_map_recs(FILE *f, interp_cpu_t *st, const interp_blk_t *b, const jit_blk_t *jb)
{
    static jit_out_t mo;
    static uint32_t mw[JIT_WORST_BLOCK / 4];
    static uint16_t moff[1024];
    if (b->count + 1u > sizeof moff / sizeof moff[0]) return;
    jit_stats_t keep = st->jit->s;                             /* (classify counts fallbacks: not a compile) */
    memset(moff, 0, sizeof moff);
    mo.w = mw; mo.addr = jb->code; mo.max = JIT_WORST_BLOCK / 4; mo.n = mo.nsites = mo.nexits = mo.native = 0;
    mo.fail = 0; mo.sdk = 0; mo.nosdk = 0; mo.recoff = moff;
    uint32_t n = jit_emit_block(st, b, b->count, &mo);
    st->jit->s = keep;
    fprintf(f, "g %d", !mo.fail && 4u * n == jb->len);
    for (uint32_t k = 0; k < b->count; k++) {
        const interp_rec_t *x = &b->rec[k];
        fprintf(f, " %x:%x:%x:%d", (unsigned) moff[k], (unsigned) x->pc, (unsigned) (b->thumb ? x->hw : x->word),
                jit_rec_native(st, b, k));
    }
    fprintf(f, " %x\n", (unsigned) moff[b->count]);
}

static void jit_map_write(interp_ctx_t *x)
{
    const char *path = nds_jit_map_path;
    FILE *f = path ? fopen(path, "w") : 0;
    if (!f) return;
    for (int c = 0; c < 2; c++) {
        interp_cpu_t *st = &x->cpu[c];
        struct jit_cpu *j = st->jit;
        if (!j) continue;
        for (uint32_t i = 0; i < j->maxblocks; i++) {
            const jit_blk_t *jb = &j->blk[i];
            if (!jb->code || jb->dead) continue;
            fprintf(f, "b %d %08x %u %08x %u", c, (unsigned) jb->code, (unsigned) jb->len, (unsigned) st->blocks[i].key,
                    (unsigned) st->blocks[i].count);
            const jit_site_t *s = (const jit_site_t *) (const void *) &j->meta[jb->meta];
            const jit_exit_t *e = (const jit_exit_t *) (const void *) &j->meta[jb->meta + 2u * jb->nsites];
            for (uint32_t k = 0; k < jb->nexits; k++) fprintf(f, " x%x", (unsigned) e[k].off);
            for (uint32_t k = 0; k < jb->nsites; k++) fprintf(f, " s%x", (unsigned) s[k].off);
            if (jb->zone) fputs(" z1", f);
            fputs("\nw", f);
            for (uint32_t k = 0; k < jb->len / 4u; k++) fprintf(f, " %x", (unsigned) jit_ptr(j, jb->code)[k]);
            fputc('\n', f);
            jit_map_recs(f, st, &st->blocks[i], jb);
        }
        /* (dec05 irq2) the live per-site thunks: "t CPU SITE THUNK ADDR TYPE", THUNK the bl's target at the site
         * (tools/cpu/io_thunks.py adds their model cycles up by register) */
        for (uint32_t k = 0; k < j->nthk; k++) {
            const jit_thunk_t *t = &j->thk[k];
            if (!t->site) continue;
            uint32_t w = *jit_ptr(j, t->site);
            uint32_t to = (w & 0x0F000000u) == 0x0B000000u ? t->site + 8u + (uint32_t) ((int32_t) (w << 8) >> 6) : 0;
            fprintf(f, "t %d %08x %08x %08x %u\n", c, (unsigned) t->site, (unsigned) to, (unsigned) t->addr, (unsigned) t->type);
        }
    }
    fclose(f);
}
#endif

void jit_detach(interp_ctx_t *x)
{
#ifdef V35_POOL
    v35_forget(&x->cpu[0]);
#endif
#if JIT_NATIVE && !defined(_TINSPIRE)
    jit_map_write(x);
#endif
    if (x->cpu[0].jit) g_totals[17] += x->cpu[0].memo_ev;
    for (int c = 0; c < 2; c++) {
        struct jit_cpu *j = x->cpu[c].jit;
        if (!j) { interp_free(x->cpu[c].jit_la2); x->cpu[c].jit_la2 = 0; continue; }
        jit_fold(&x->cpu[c]);
        g_totals[0] += j->s.blocks; g_totals[1] += j->s.flushes; g_totals[2] += j->s.links; g_totals[3] += j->s.invals;
        g_totals[4] += j->s.indirect_miss; g_totals[5] += j->s.fallbacks; g_totals[6] += j->s.enters; g_totals[7] += j->s.hits;
        g_totals[8 + c] += j->s.heat_counts;
        g_totals[10] += j->s.frame_reads;
        g_totals[11 + 3 * c] += j->s.hit_links; g_totals[12 + 3 * c] += j->s.irq_chain; g_totals[13 + 3 * c] += j->s.irq_task;
        g_totals[18] += j->lends; g_totals[19] += j->unlends;   /* (zone14) */
        g_totals[20] += j->s.sdk_made; g_totals[21] += j->s.sdk_dropped;   /* (integ/r3: sdk-leaf's intrinsic blocks) */
        g_totals[22] += j->s.la2;   /* (cpu-stubs P4: misses the second-level lookaside served) */
#if JIT_NATIVE && !defined(_TINSPIRE)
        if (nds_jit_zone_model && j->arena && j->zone_mapped)   /* (measurement: the plugin's model back) */
            sram_model_mark(j->arena_base, j->zone_mapped, 0);
#endif
        interp_free(j->blk); interp_free(j->order_code); interp_free(j->order_bi); interp_free(j->meta);
        interp_free(x->cpu[c].jit_la2);
        x->cpu[c].jit_la2 = 0;
        if (c == 0 && nds_jit_park && !jit_park_raw && j->arena_raw) {
            /* M7: nds_core_reset keeps the ARM9 arena (and so its on-chip SRAM mapping) for the next attach; also an
             * attach of the reset that fails after it took the kept arena parks it again (review-sram1 S2-1: the reset
             * then takes its mapping down before it frees it) */
            jit_park_raw = j->arena_raw;
            jit_park_arena = j->arena;
            jit_park_size = j->arena_size;
            jit_park_used = j->arena_used;
        } else
            interp_free(j->arena_raw);
        interp_free(j);
        x->cpu[c].jit = 0;
    }
    x->jit = 0;
}

void jit_on_flush(interp_cpu_t *st)
{
#ifdef V35_POOL
    v35_revoke();
#endif
    if (!st->arm7) memo_code_changed();   /* dec05 memo (irq_memo.h): the code a record ran may be gone */
    /* the interpreter's block cache was emptied: the translated blocks describe records that are gone. This can
     * come from inside a fallback call, so the arena itself is reset by the dispatcher (flushes only there) */
    st->jit->flush_pending = 1;
    st->jit->gen++;
    st->jit_resume = 0;   /* (the assembler driver resumes only through jit_resume: nothing to resume into now) */
    st->jit_irqc = 0;     /* (stage 5: nor through the IRQ entry's cache) */
}

static void jit_patch(struct jit_cpu *j, uint32_t addr, uint32_t word)
{
    uint32_t *p = jit_ptr(j, addr);
    *p = word;
    jit_write_code(p, 4);
}

static void jit_thunk_undo(struct jit_cpu *j, jit_thunk_t *t);
/* both entries of a block lead to the dispatcher from now on, and its sites call their memory stubs again (stage 3:
 * a code-page thunk relies on the block being valid: the site's next two instructions are decoded code, so the
 * granules of the CPU's pipeline words are marked; a dead block may run on to its exit). The thunks are undone
 * first (review-jit3-hw finding 1): an undo writes the site's original word back, so a site at P + 4 or P + 8 (a
 * record whose first host word is its call) undone after the entry patches would make the dead body enterable again
 * (jit_test_kill_entries). */
static void jit_kill(struct jit_cpu *j, jit_blk_t *jb)
{
    uint32_t p = jb->code;
    if (!jit_b_reach(p + JB_CHECKED, j->stub[JS_INVAL_C]) || !jit_b_reach(p + JB_BODY, j->stub[JS_INVAL_U]))
        jit_fatal(j->st, "a block out of bl reach of its arena's stubs", p);
    for (uint32_t k = 0; k < j->nthk; k++)
        if (j->thk[k].site - p < jb->len) jit_thunk_undo(j, &j->thk[k]);
    jit_patch(j, p + JB_CHECKED, jit_enc_b(14, 1, p + JB_CHECKED, j->stub[JS_INVAL_C]));
    jit_patch(j, p + JB_BODY, jit_enc_b(14, 1, p + JB_BODY, j->stub[JS_INVAL_U]));
    jb->dead = 1;
    j->s.invals++;
}

void jit_on_invalidate(interp_cpu_t *st, uint32_t bi)
{
    struct jit_cpu *j = st->jit;
    if (!st->arm7) memo_code_changed();   /* dec05 memo (irq_memo.h) */
    if (j->flush_pending || bi >= j->maxblocks) return;
    jit_blk_t *jb = &j->blk[bi];
    if (jb->code && !jb->dead) jit_kill(j, jb);
}

/* a map update (WRAMCNT, CP15, VRAM with code): blocks whose guest address now shows other host memory are dropped
 * (the interpreter checks b->host at its next lookup, interp_find_slow; links here would not). Done at once when a
 * C path sees the epoch move, so that the running block goes on as the interpreter's records would and the next
 * block transition finds what interp_follow would find. */
static void jit_thunks_check(struct jit_cpu *j, int all);
/* sdk-leaf (EXP-0117), out of line after the code whose place in the link is fixed (section .coldend): a map over the
 * registers or OAM kills the listed blocks (jit_epoch), a new one is listed (jit_compile). JIT_PAD: unreached bytes that
 * give a function the size it had, so that the hot code after it stays on its cache lines (0.3 to 0.7 ms on three scenes) */
#define JIT_COLDEND __attribute__((noinline, section(".coldend")))
#ifdef __arm__
#define JIT_PAD(n) __asm__ volatile("b 1f\n .space %c0\n1:" :: "i" (n))
#else
#define JIT_PAD(n) ((void) 0)
#endif
#define JIT_PAD_EPOCH 0x90     /* jit_epoch 0x2c4, jit_compile 0x5a0 */
#define JIT_PAD_COMPILE 4
static JIT_COLDEND void jit_sdk_epoch(struct jit_cpu *j)
{
    if (jit_tpl_io_ok(j->st, 0x04000208u)) return;
    for (uint32_t k = 0; k < j->nsdk; k++) {
        jit_blk_t *jb = &j->blk[j->sdk_bi[k]];
        if (jb->code == jit_sdk_code(j)[k] && !jb->dead) { jit_kill(j, jb); jb->dead = 2; j->s.sdk_dropped++; }
    }
    j->nsdk = 0;
}
static JIT_COLDEND void jit_sdk_list(struct jit_cpu *j, uint32_t k, uint32_t bi, uint32_t code)
{
    if (k >= JIT_SDK_N) return;
    j->sdk_bi[k] = (uint16_t) bi;
    jit_sdk_code(j)[k] = code;
    if (k == j->nsdk) j->nsdk++;
    j->s.sdk_made++;
}
static void jit_epoch(struct jit_cpu *j)
{
    interp_cpu_t *st = j->st;
    j->epoch_seen = *st->epoch;
    st->jit_eseen = j->epoch_seen;
    j->s.epoch_checks++;
    for (uint32_t kk = 0; kk < jit_order_n(j); kk++) {
        uint32_t k = jit_order_idx(j, kk);
        jit_blk_t *jb = &j->blk[j->order_bi[k]];
        const interp_blk_t *b = &st->blocks[j->order_bi[k]];
        if (!jb->code || jb->code != j->order_code[k] || jb->dead || !b->valid) continue;
        if (interp_host(st, b->pc) != b->host || !interp_blk_lits_ok(st, b)) { jit_kill(j, jb); jb->dead = 2; j->s.epoch_dropped++; }   /* (its body may be running; cpu4: its folded literals moved) */
    }
    jit_thunks_check(j, 0);   /* (stage 3: a map over an I/O page) */
    if (j->nsdk) jit_sdk_epoch(j);   /* (sdk-leaf: the same for the intrinsics' registers and OAM) */
    JIT_PAD(JIT_PAD_EPOCH);
}
#if defined(__arm__)
/* EXP-0102: the bytes jit_epoch lost (jit_thunk_unpatch), so that the code after it, in no ordering file, stays in place */
__asm__(".pushsection .text.jit_epoch,\"ax\",%progbits\n .space 20\n .popsection");
#endif

/* zone14: the zone's search for an address in the lent segment (the zone's order entries are one list in address order
 * over both segments: jit_zone_compile) */
static __attribute__((noinline)) jit_blk_t *jit_block_at_lent(struct jit_cpu *j, uint32_t addr, uint32_t *bi_out)
{
    uint32_t lo = 0, hi = j->nzorder, top = j->maxblocks - 1, idx;
    if (!hi || j->order_code[top] >= addr) return 0;
    while (hi - lo > 1) {
        uint32_t mid = (lo + hi) >> 1;
        if (j->order_code[top - mid] < addr) lo = mid; else hi = mid;
    }
    idx = top - lo;
    jit_blk_t *jb = &j->blk[j->order_bi[idx]];
    if (jb->code != j->order_code[idx] || addr - jb->code > jb->len) return 0;
    *bi_out = j->order_bi[idx];
    return jb;
}
/* the compiled block whose code holds addr (a return address or an exit site) */
static jit_blk_t *jit_block_at(struct jit_cpu *j, uint32_t addr, uint32_t *bi_out)
{
    uint32_t lo = 0, hi = j->norder, idx;
    if (addr > j->zone_base && addr <= j->zone_base + j->zone_used) {   /* stage 6: the zone's, entry k at the top - k */
        uint32_t top = j->maxblocks - 1;
        hi = j->nzorder;
        if (!hi || j->order_code[top] >= addr) return 0;
        while (hi - lo > 1) {
            uint32_t mid = (lo + hi) >> 1;
            if (j->order_code[top - mid] < addr) lo = mid; else hi = mid;
        }
        idx = top - lo;
    } else {
        if (!hi || j->order_code[0] >= addr) goto lent;
        while (hi - lo > 1) {   /* addr is an address after a branch: the last one of a block is the next block's P */
            uint32_t mid = (lo + hi) >> 1;
            if (j->order_code[mid] < addr) lo = mid; else hi = mid;
        }
        idx = lo;
    }
    jit_blk_t *jb = &j->blk[j->order_bi[idx]];
    if (jb->code != j->order_code[idx] || addr - jb->code > jb->len) goto lent;
    *bi_out = j->order_bi[idx];
    return jb;
lent:   /* zone14: not the arena's: the lent segment's (looked at only after the arena's search failed) */
    if (addr - j->zone2_base - 1u < j->zone2_used) return jit_block_at_lent(j, addr, bi_out);
    return 0;
}

static __attribute__((noinline)) const struct jit_sitec *jit_site_fill(struct jit_cpu *j, uint32_t lr)
{
    interp_cpu_t *st = j->st;
    struct jit_sitec *c = &j->sc[(lr >> 2) & (JIT_SC_N - 1)];
    j->s.site_miss++;
    JPROF(st->arm7, JP_SITE_MISS);
    uint32_t bi = 0;
    jit_blk_t *jb = jit_block_at(j, lr, &bi);
    if (!jb) jit_fatal(st, "no block at a call site", lr);
    const jit_site_t *s = (const jit_site_t *) (const void *) &j->meta[jb->meta];
    uint32_t i;
    for (i = 0; i < jb->nsites; i++) if (s[i].off == lr - jb->code) break;
    if (i == jb->nsites) jit_fatal(st, "call site not in its block's table", lr);
    const interp_blk_t *b = &st->blocks[bi];
    const interp_rec_t *x = &b->rec[s[i].rec];
    uint32_t pend = s[i].pend;
    uint32_t op = x->op == OP_COND || x->op == OP_SETPC ? x->op2 : x->op;
    c->lr = lr;
    c->pc = x->pc;
    c->rec = x;
    c->thumb = x->thumb;
    c->pend = (uint16_t) pend;
    c->cyc = (uint16_t) (jit_rec_cycles(st, x) << st->arm7);
    c->tail = s[i].tail;
    /* a load into the PC goes on to its jump in the block: it cannot leave from the load */
    c->noexit = op == OP_LD_PC || op == OP_S_LD_PC || op == OP_LDM_PC || op == OP_S_LDM_PC;
    c->tk = (uint8_t) ((s[i].data << 2) | (s[i].rec + 2u < b->count ? 2 : 0));
    return c;
}
/* the call site a slow path serves (st->jit_site = the stub call's return address): JIT_SC_N direct-mapped entries in
 * front of the blocks' site tables */
static inline const struct jit_sitec *jit_site(struct jit_cpu *j, uint32_t lr)
{
    const struct jit_sitec *c = &j->sc[(lr >> 2) & (JIT_SC_N - 1)];
    if (__builtin_expect(c->lr == lr, 1)) return c;
    return jit_site_fill(j, lr);
}

/* 1 = compiled; 0 = no room (the caller flushes and calls again). zone (stage 6): into the hot zone's free end, the
 * whole block or nothing (0: it stays where it is); zone 2 (zone14): into the lent segment's (jit_zone_compile) */
static int jit_compile(struct jit_cpu *j, interp_blk_t *b, int zone)
{
    interp_cpu_t *st = j->st;
    uint32_t bi = (uint32_t) (b - st->blocks);
    uint32_t count = b->count;
    if (nds_jit_max_recs && count > nds_jit_max_recs) count = nds_jit_max_recs;
    if ((!zone && j->arena_used + JIT_WORST_BLOCK > j->arena_size) || jit_order_n(j) >= j->maxblocks ||
        j->nmeta + 2 * JIT_MAX_SITES + 2 * JIT_MAX_EXITS > j->maxmeta) return 0;
#if JIT_NATIVE
    { uint32_t sp = (uint32_t) (uintptr_t) __builtin_frame_address(0); if (!j->s.stack_low || sp < j->s.stack_low) j->s.stack_low = sp; }
#endif
    static jit_out_t o;                    /* compiles never nest (dispatcher only) */
    uint32_t n;
    int nosdk = 0, sdk_k = -1;
    for (;;) {                             /* (a block that does not fit the worst case is cut: jitmax does the same) */
        o.addr = zone == 2 ? j->zone2_base + j->zone2_used : zone ? j->zone_base + j->zone_used : j->arena_base + j->arena_used;
        o.w = jit_ptr(j, o.addr);
        o.max = zone ? MIN2(JIT_WORST_BLOCK, (zone == 2 ? j->zone2_end : j->zone_end) - o.addr) / 4 : JIT_WORST_BLOCK / 4;
        o.n = o.nsites = o.nexits = o.native = 0;
        o.fail = 0;
        o.sdk = 0;
        o.nosdk = nosdk;
        n = jit_emit_block(st, b, count, &o);
        if (!o.fail && o.sdk && (sdk_k = jit_sdk_slot(j, bi)) < 0) {
            /* sdk-leaf, fail closed: an intrinsic block that cannot be listed (for jit_epoch's kill) is made again
             * without the intrinsic (jit_tpl_emit refuses when there is no slot, so this is not expected) */
            if (n) jit_write_code(o.w, n * 4);
            nosdk = 1;
            continue;
        }
        if (!o.fail) break;
        /* A partial write can share a cache line with live code, even when the block is discarded. */
        if (n) jit_write_code(o.w, n * 4);
        if (zone) return 0;
        if (count == 1) jit_fatal(st, "a record larger than JIT_WORST_BLOCK", b->pc);
        count /= 2;
        j->s.compiles_failed++;
    }
    jit_blk_t *jb = &j->blk[bi];
    jb->code = o.addr;
    jb->len = (uint16_t) (n * 4);
    jb->nsites = (uint8_t) o.nsites;
    jb->nexits = (uint8_t) o.nexits;
    jb->dead = 0;
    jb->zone = (uint8_t) zone;
    jb->meta = j->nmeta;
#ifdef V35_POOL
    v35_metadata(j, 2 * (o.nsites + o.nexits));
#endif
    memcpy(&j->meta[j->nmeta], o.sites, o.nsites * sizeof(jit_site_t));
    j->nmeta += 2 * o.nsites;
    memcpy(&j->meta[j->nmeta], o.exits, o.nexits * sizeof(jit_exit_t));
    j->nmeta += 2 * o.nexits;
    if (zone) {
        uint32_t k = j->maxblocks - 1 - j->nzorder++;
        j->order_code[k] = o.addr;
        j->order_bi[k] = (uint16_t) bi;
        if (zone == 2) j->zone2_used += n * 4; else j->zone_used += n * 4;
    } else {
        j->order_code[j->norder] = o.addr;
        j->order_bi[j->norder++] = (uint16_t) bi;
        j->arena_used += n * 4;
    }
    if (j->nmeta > j->s.meta_max) j->s.meta_max = j->nmeta;
    if (o.sdk) {   /* (sdk-leaf: listed once, in the slot checked above) */
        jit_sdk_list(j, (uint32_t) sdk_k, bi, o.addr);
        JIT_PAD(JIT_PAD_COMPILE);
    }
    jit_write_code(o.w, n * 4);
    j->s.blocks++;
    j->s.recs += count;
    j->s.native_recs += o.native;
    j->s.code_bytes += n * 4;
    return 1;
}

static __attribute__((noinline)) jit_exit_t *jit_exit_at(struct jit_cpu *j, uint32_t site)   /* (noinline: M7's hot stretch names it, src/core/sram/hot_sections.ld) */
{
    uint32_t bi = 0;
    jit_blk_t *jb = jit_block_at(j, site, &bi);
    if (!jb) return 0;
    jit_exit_t *e = (jit_exit_t *) (void *) &j->meta[jb->meta + 2u * jb->nsites];
    for (uint32_t i = 0; i < jb->nexits; i++) if (e[i].off == site - jb->code) return &e[i];
    return 0;
}

/* ---------------------------------------------------------------- lockstep ---------------------------------- */
/* jitlock=1: a second core (the shadow) runs the slice interpreter. After every translated block (and every record
 * the dispatcher gives to the interpreter) the shadow CPU is stepped to the same time and the two CPU states, the
 * slice flags and (builds with NDS_LOCKSTEP) the stores are compared; the first difference stops the run. */
static interp_ctx_t *g_sh;
static int g_lock_failed;
extern int interp_g_log_cmp(interp_cpu_t *a, interp_cpu_t *b, int print);   /* interp_glue.cpp */

static void jit_dump_block(interp_cpu_t *st, uint32_t pc_t)
{
    struct jit_cpu *j = st->jit;
    for (uint32_t kk = 0; kk < jit_order_n(j); kk++) {
        uint32_t k = jit_order_idx(j, kk), bi = j->order_bi[k];
        const interp_blk_t *b = &st->blocks[bi];
        jit_blk_t *jb = &j->blk[bi];
        if (b->key != pc_t || jb->code != j->order_code[k]) continue;
        fprintf(stderr, "  block %08x%s: %u records, host code %08x (%u bytes)%s\n", (unsigned) b->pc, b->thumb ? " thumb" : "",
                b->count, (unsigned) jb->code, jb->len, jb->dead ? " dead" : "");
        for (uint32_t i = 0; i < b->count; i++)
            fprintf(stderr, "    %08x: %08x op %u cond %u cyc %u%s\n", (unsigned) b->rec[i].pc, (unsigned) b->rec[i].word,
                    b->rec[i].op == OP_COND || b->rec[i].op == OP_SETPC ? b->rec[i].op2 : b->rec[i].op, b->rec[i].cond,
                    b->rec[i].cyc, jit_rec_native(st, b, i) ? "" : "  (interpreter)");
        const uint32_t *w = jit_ptr(j, jb->code);
        for (uint32_t i = 0; i < jb->len / 4u; i++) fprintf(stderr, "    host %08x: %08x\n", (unsigned) (jb->code + 4 * i), (unsigned) w[i]);
    }
}

/* dec05 irq2: the banked words that hold state while the bank a->bank is current (TESTING.md "Lockstep and stale
 * fetches", DEVNOTES "Interrupts and hand-offs in translated code, second step"). The others are dead, written before
 * anything reads them again: usr[0..7] and usr[15] are only the state file's copies (sync_out writes them from r[] and
 * next_pc before every save); the current bank's own r13 / r14 slots are written by interp_save_bank before any
 * interp_load_bank reads them; and outside FIQ usr[8..12] is written by the save that enters FIQ (always
 * interp_set_cpsr: every stub sends FIQ to C) before the load that leaves it reads it. The interpreter's swap writes
 * usr[8..12] at every change of bank, the JIT's stubs (stub_msrcf, stub_eret, stub_hleret, jit_hle_irq_enter) write only
 * r13 / r14 when neither side is FIQ, so the dead words differ legitimately (the ARM lockstep's divergences at
 * rockwrestler's msr cpsr_c and jamclown's HLE return: usr[8..12] after a swap between two non-FIQ banks). Everything
 * live is compared: the SPSRs always. */
static int jit_lock_banks(const interp_cpu_t *a, const interp_cpu_t *b)
{
    uint32_t k = a->bank;
    if (k != b->bank || memcmp(&a->spsr_fiq, &b->spsr_fiq, 5 * sizeof a->spsr_fiq)) return 0;
    if (k == 0x11 ? memcmp(&a->usr[8], &b->usr[8], 5 * 4) != 0 : memcmp(a->fiq, b->fiq, sizeof a->fiq) != 0) return 0;
    if (k != 0x10 && k != 0x1F && memcmp(&a->usr[13], &b->usr[13], 2 * 4)) return 0;
    if ((k != 0x13 && memcmp(a->svc, b->svc, sizeof a->svc)) || (k != 0x17 && memcmp(a->abt, b->abt, sizeof a->abt)) ||
        (k != 0x12 && memcmp(a->irq, b->irq, sizeof a->irq)) || (k != 0x1B && memcmp(a->und, b->und, sizeof a->und)))
        return 0;
    return 1;
}
static int jit_lock_same(const interp_cpu_t *a, const interp_cpu_t *b, const char **why)
{
    *why = 0;
    for (int i = 0; i < 15 && !*why; i++) if (a->r[i] != b->r[i]) *why = "register";
    if (!*why && a->cpsr != b->cpsr) *why = "cpsr";
    if (!*why && a->next_pc != b->next_pc) *why = "next pc";
    if (!*why && a->c != b->c) *why = "cycles";
    if (!*why && (a->hit != b->hit || a->shorten != b->shorten)) *why = "slice end";
    if (!*why && !jit_lock_banks(a, b)) *why = "banked registers";
    if (!*why && (a->snap_n != b->snap_n || *a->ev != *b->ev)) *why = "snapshot or next event";
    return !*why;
}

static void jit_lock_check(interp_cpu_t *st, uint32_t entered)
{
    interp_cpu_t *sh = &g_sh->cpu[st->arm7];
    const char *why;
    int guard = 0;
    if (g_lock_failed) return;
    while ((int32_t) (st->c - sh->c) > 0 && !sh->hit && !sh->shorten && guard++ < 4096) {
        if (sh->arm7) interp_run7(sh, sh->c, 0); else interp_run9(sh, sh->c, 0);
    }
    /* a record that costs no cycles (an HLE call may) leaves the shadow one step behind at the same time */
    for (int k = 0; k < 2 && !jit_lock_same(st, sh, &why) && sh->c == st->c && !sh->hit && !sh->shorten; k++) {
        if (sh->arm7) interp_run7(sh, sh->c, 0); else interp_run9(sh, sh->c, 0);
    }
    st->jit->s.lock_compared++;
    int same = jit_lock_same(st, sh, &why);
    if (same && interp_g_log_cmp(st, sh, 0)) { same = 0; why = "stores"; }
    if (same) return;
    g_lock_failed = 1;
    st->jit->s.lock_diverged++;
    fprintf(stderr, "jit lockstep: DIVERGENCE (%s) on ARM%d after the block at %08x%s, comparison %llu\n", why, st->arm7 ? 7 : 9,
            (unsigned) (entered & ~1u), (entered & 1) ? " (thumb)" : "", (unsigned long long) st->jit->s.lock_compared);
    for (int k = 0; k < 2; k++) {
        const interp_cpu_t *p = k ? sh : st;
        fprintf(stderr, "  %s: next %08x cpsr %08x c %u hit %u shorten %u snap %u next event %u global %u\n   ", k ? "interp" : "jit   ",
                (unsigned) p->next_pc, (unsigned) p->cpsr, (unsigned) p->c, p->hit, p->shorten, p->snap_n, (unsigned) *p->ev,
                (unsigned) *p->gcycles);
        for (int i = 0; i < 15; i++) fprintf(stderr, " r%d=%08x", i, (unsigned) p->r[i]);
        fprintf(stderr, "\n");
    }
    interp_g_log_cmp(st, sh, 1);
    jit_dump_block(st, entered);
}


/* ---------------------------------------------------------------- JITPROF=1 counters (jit_prof.h) ----------- */
#if JIT_PROF
int jit_prof_on;
uint64_t jit_prof[2][JP_N];
uint32_t jit_prof_ind[2], jit_prof_hle[2];
uint32_t *jit_prof_cnt[2];
uint64_t jit_prof_words[2][JIT_PROF_CLS][2];
static uint64_t *jit_prof_tot[2];          /* entries a block over the window (the hottest are dumped at exit) */
uint32_t jit_prof_thk[2][JIT_THK_N], jit_prof_thk_key[2][JIT_THK_N];
typedef struct { uint32_t key; uint32_t used; uint64_t n; } jit_prof_ent_t;
#define JPT_SIZE 4096
static jit_prof_ent_t jit_prof_tab[JPT_N][JPT_SIZE];
static uint32_t jit_prof_frames, jit_prof_last_frame = 0xFFFFFFFFu, jit_prof_window;
static uint32_t jit_prof_ind0[2], jit_prof_hle0[2];
extern uint32_t nds_core_frame_count(void) __attribute__((weak));
static void jit_prof_key_n(int t, uint32_t key, uint64_t n)
{
    uint32_t h = (key * 2654435761u) >> 20;
    jit_prof_ent_t *e = jit_prof_tab[t];
    for (uint32_t k = 0; k < JPT_SIZE; k++, h = (h + 1) & (JPT_SIZE - 1))
        if (!e[h].used || e[h].key == key) { e[h].used = 1; e[h].key = key; e[h].n += n; return; }
}
void jit_prof_key(int t, uint32_t key) { jit_prof_key_n(t, key, 1); }
/* the frame that just ended: its working set from the block counters, then the counters cleared */
static void jit_prof_frame_end(interp_ctx_t *x)
{
    for (int c = 0; c < 2; c++) {
        struct jit_cpu *j = x->cpu[c].jit;
        uint32_t *cnt = jit_prof_cnt[c];
        if (!j || !cnt) continue;
        for (uint32_t bi = 0; bi < j->maxblocks; bi++) {
            uint32_t n = cnt[bi];
            if (!n) continue;
            cnt[bi] = 0;
            if (!jit_prof_on) continue;
            if (!jit_prof_tot[c]) jit_prof_tot[c] = (uint64_t *) calloc(j->maxblocks, 8);
            if (jit_prof_tot[c]) jit_prof_tot[c][bi] += n;
            jit_blk_t *jb = &j->blk[bi];
            uint32_t len = jb->len, lines = len ? ((jb->code + len - 1) >> 5) - (jb->code >> 5) + 1 : 0;
            jit_prof[c][JP_WS_BLOCKS]++;
            jit_prof[c][JP_WS_BYTES] += len;
            jit_prof[c][JP_WS_LINES] += lines;
            jit_prof[c][JP_ENTRIES] += n;
            jit_prof[c][JP_ENTRY_RECS] += (uint64_t) n * x->cpu[c].blocks[bi].count;
            if (n >= 16) { jit_prof[c][JP_WS_HOT_BLOCKS]++; jit_prof[c][JP_WS_HOT_BYTES] += len; }
        }
        if (jit_prof_on) jit_prof[c][JP_IND_EXEC] += jit_prof_ind[c] - jit_prof_ind0[c];
        jit_prof_ind0[c] = jit_prof_ind[c];
        if (jit_prof_on) jit_prof[c][JP_HLE_RET] += jit_prof_hle[c] - jit_prof_hle0[c];
        jit_prof_hle0[c] = jit_prof_hle[c];
        for (uint32_t k = 0; k < JIT_THK_N; k++) {   /* the thunks' own counts into the io keys */
            uint32_t n = jit_prof_thk[c][k];
            if (!n) continue;
            jit_prof_thk[c][k] = 0;
            if (!jit_prof_on) continue;
            jit_prof[c][JP_THUNK] += n;
            jit_prof_key_n(JPT_THK, jit_prof_thk_key[c][k], n);
        }
    }
}
static void jit_prof_tick(interp_ctx_t *x)
{
    if (!nds_core_frame_count) return;
    uint32_t f = nds_core_frame_count();
    if (f == jit_prof_last_frame) return;
    if (jit_prof_last_frame != 0xFFFFFFFFu) {
        jit_prof_frame_end(x);
        if (jit_prof_on) jit_prof_window++;
        jit_prof_frames++;
        const char *sk = getenv("JITPROF_SKIP");
        if (!jit_prof_on && jit_prof_frames >= (sk ? (uint32_t) atoi(sk) : 10u)) jit_prof_on = 1;
    }
    jit_prof_last_frame = f;
}
static int jit_prof_cmp(const void *a, const void *b)
{
    const jit_prof_ent_t *p = (const jit_prof_ent_t *) a, *q = (const jit_prof_ent_t *) b;
    return p->n < q->n ? 1 : p->n > q->n ? -1 : 0;
}
static void jit_prof_print(void)
{
    static const char *const names[JP_N] = {
        "slices", "slice-cycles", "end-hit", "end-direct", "end-indirect", "end-inval", "end-c-hit", "end-shorten",
        "end-interp", "steps", "step-resume", "step-tstay", "step-interp", "step-compile", "step-enter", "x-hit",
        "x-direct", "x-indirect", "x-resume", "x-inval", "res-slow", "res-sys", "res-fallback", "res-block",
        "la-tflip", "la-empty", "la-conflict", "la-off", "la-unaligned", "slow-r", "slow-w", "slow-exit",
        "site-miss", "c-mem", "c-block", "c-block-io", "c-sys", "c-fallback", "run-nds", "run-single", "run-return",
        "tasks", "drv-iter", "ws-blocks", "ws-bytes", "ws-lines", "ws-hot-blocks", "ws-hot-bytes", "entries",
        "entry-recs", "indirect-exec", "thunk-served", "hle-ret", "irq-fast", "irq-c" };
    uint32_t w = jit_prof_window ? jit_prof_window : 1;
    fprintf(stderr, "jitprof: window %u frames (per-frame means; ARM9 / ARM7)\n", (unsigned) jit_prof_window);
    for (int k = 0; k < JP_N; k++)
        fprintf(stderr, "jitprof: %-14s %10llu %10llu\n", names[k], (unsigned long long) (jit_prof[0][k] / w),
                (unsigned long long) (jit_prof[1][k] / w));
    for (int c = 0; c < 2; c++)
        for (int k = 0; k < JIT_PROF_CLS; k++)
            if (jit_prof_words[c][k][0])
                fprintf(stderr, "jitprof: words ARM%d class %2d: %8llu records %9llu words\n", c ? 7 : 9, k,
                        (unsigned long long) jit_prof_words[c][k][0], (unsigned long long) jit_prof_words[c][k][1]);
    static const char *const tn[JPT_N] = { "io", "sys", "fallback", "thunk", "blk" };
    static jit_prof_ent_t tmp[JPT_SIZE];
    for (int t = 0; t < JPT_N; t++) {
        memcpy(tmp, jit_prof_tab[t], sizeof tmp);
        qsort(tmp, JPT_SIZE, sizeof tmp[0], jit_prof_cmp);
        for (int k = 0; k < 64 && tmp[k].n; k++)
            fprintf(stderr, "jitprof: %s %08x %llu.%02llu\n", tn[t], (unsigned) tmp[k].key, (unsigned long long) (tmp[k].n / w),
                    (unsigned long long) (tmp[k].n * 100 / w % 100));
    }
}
#define JPROF_TICK(x) jit_prof_tick(x)
/* io keys: arm7 << 31 | store << 30 | log2(size) << 28 | address (I/O), or the region's top byte << 20 | 0xFFFFF */
#define JPROF_IO(st, a, size, store) JPROF_KEY(JPT_IO, (uint32_t) (st)->arm7 << 31 | (uint32_t) (store) << 30 | \
    (uint32_t) ((size) == 4 ? 2 : (size) == 2 ? 1 : 0) << 28 | (((a) >> 24) == 4 ? (a) & 0x0FFFFFFFu : (((a) >> 20) & 0xFF0u) << 16 | 0xFFFFFu))
#else
#define JPROF_TICK(x) do { } while (0)
#define JPROF_IO(st, a, size, store) do { } while (0)
#endif

/* ---------------------------------------------------------------- the C paths of the stubs ------------------ */
static void jit_indirect(interp_cpu_t *st, uint32_t v, uint32_t kind);
static inline void jit_rederive(interp_cpu_t *st, uint32_t c)
{
    uint32_t l = MIN2(st->dl, *st->ev);
    st->jit_lim = l;
    st->jit_budget = (int32_t) (l - 1 - c);
}

static inline uint32_t jit_ror32(uint32_t v, uint32_t s) { s &= 31; return s ? (v >> s) | (v << (32 - s)) : v; }

/* one load or store exactly as the interpreter's RDX/WRX do it (interp_run.h): the TLB entry, else Memory::read/
 * write; *slow is set when the access took the slow path */
/* What the interpreter's SYNC_OUT leaves for NooDS before a slow access (interp_run.h): the time and the next pc.
 * Only a slow access writes them, and Core::globalCycles then stays until the next one: a later schedule() that no
 * SYNC_OUT precedes (the interrupt check after `subs pc, lr` restores the CPSR) takes its time from it, so the JIT
 * must write it exactly where the interpreter does (found by lockstep: next-event times 3 cycles apart). */
static inline void jit_sync_out(interp_cpu_t *st, uint32_t c, uint32_t next_pc)
{
    *st->noods_cpsr = st->cpsr;
    *st->gcycles = c;
    st->next_pc = next_pc;
}

/* (always inline: in its three callers the kind is mostly a constant; stage 1's out-of-line copy cost MKDS 0.14M and
 * Platinum 0.26M instructions a frame) */
static inline __attribute__((always_inline)) uint32_t jit_mem_access(interp_cpu_t *st, uint32_t a, uint32_t v, uint32_t kind,
                                                                     uint32_t c, uint32_t next_pc)
{
    static const uint8_t size_of[9] = { 4, 2, 1, 2, 1, 4, 2, 1, 4 };
    uint32_t size = size_of[kind], ti = a >> 14;
    interp_tlbe_t e = ti < st->tlb_n ? st->tlb[ti] : (interp_tlbe_t) TLB_SLOW;
    uint8_t *h = (uint8_t *) (INTERP_TLB_BASE(st) + (uint32_t) ((e & ~7u) + (a & ~(size - 1))));
    if (kind >= JM_ST32 && kind != JM_LD32RAW) {
        if (!(e & (size == 1 ? (TLB_WSLOW | TLB_NOBYTE) : TLB_WSLOW))) {
            if (st->ctx->lockstep_log) interp_g_log_store(st, a, (int) size, size == 4 ? v : v & ((1u << (8 * size)) - 1));
            if (size == 4) *(uint32_t *) (void *) h = v; else if (size == 2) *(uint16_t *) (void *) h = (uint16_t) v; else *h = (uint8_t) v;
        } else {
            st->jit_nslow[1]++;
            JPROF(st->arm7, JP_SLOW_W);
            JPROF_IO(st, a, size, 1);
            jit_sync_out(st, c, next_pc);
            jit_g_write(st, a, (int) size, size == 4 ? v : v & ((1u << (8 * size)) - 1));
        }
        return 0;
    }
    uint32_t out;
    if (!(e & TLB_RSLOW)) out = size == 4 ? *(const uint32_t *) (const void *) h : size == 2 ? *(const uint16_t *) (const void *) h : *h;
    else {
        st->jit_nslow[0]++;
        JPROF(st->arm7, JP_SLOW_R);
        JPROF_IO(st, a, size, 0);
        jit_sync_out(st, c, next_pc);
        out = jit_g_read(st, a, (int) size);
    }
    switch (kind) {
    case JM_LD32: if (a & 3) out = jit_ror32(out, (a & 3) * 8); break;
    case JM_LD16: if (st->arm7 && (a & 1)) out = (out << 24) | (out >> 8); break;
    case JM_LDS16:
        out = (uint32_t) (int32_t) (int16_t) out;
        if (st->arm7 && (a & 1)) out = (uint32_t) ((int32_t) (int16_t) out >> 8);
        break;
    case JM_LDS8: out = (uint32_t) (int32_t) (int8_t) out; break;
    default: break;
    }
    return out;
}

/* the call site being served: its time, and the flags into the state block (a slow access hands them on) */
static inline const struct jit_sitec *jit_sync_site(interp_cpu_t *st, uint32_t *c)
{
    const struct jit_sitec *s = jit_site(st->jit, st->jit_site);
    *c = st->jit_lim - 1 - ((uint32_t) st->jit_budget - s->pend);
    st->cpsr = (st->cpsr & ~NZCVQ) | (st->jit_hflags & NZCVQ);
    return s;
}

/* after the C part of a native record: go on in the block (the budget follows the limit, which the call may have
 * moved), or leave it when the interpreter's next batch would start differently (interp_run.h IPL(entry)) or the
 * slice ends */
static __attribute__((noinline)) void jit_leave_slow(interp_cpu_t *st, const struct jit_sitec *s, uint32_t c, uint32_t lim0, uint32_t out)
{
    if (st->jit->epoch_seen != *st->epoch) jit_epoch(st->jit);
    if (st->refetch || st->snap_n || st->shorten) {
        st->next_pc = s->pc + (s->thumb ? 2u : 4u);   /* leaving: the next record */
        uint32_t cend = c + s->cyc;
        if (s->noexit) {   /* ldr pc: the jump the block would make (interp_branch.h op_LD_PC), a check point */
            jit_indirect(st, out, st->arm7 ? JI_KEEP : JI_LOAD9);
            st->jit->la_pending = 0;
            cend = c + (5u << st->arm7);
            if (cend >= st->dl || cend >= *st->ev) st->hit = 1;
        }
        jit_rederive(st, cend);
        st->jit_tail = s->tail;
        st->jit_site = st->jit->stub[JS_SLOW_EXIT];
        st->jit->s.slow_exits++;
        JPROF(st->arm7, JP_SLOW_EXIT);
    } else {
        uint32_t l = MIN2(st->dl, *st->ev);
        st->jit_budget += (int32_t) (l - lim0);
        st->jit_lim = l;
    }
}
static inline void jit_after_slow(interp_cpu_t *st, const struct jit_sitec *s, uint32_t c, uint32_t lim0, uint32_t out)
{
    if (__builtin_expect(st->jit->epoch_seen != *st->epoch || st->refetch || st->snap_n || st->shorten, 0)) {
        jit_leave_slow(st, s, c, lim0, out);
        return;
    }
    uint32_t l = MIN2(st->dl, *st->ev);
    st->jit_budget += (int32_t) (l - lim0);
    st->jit_lim = l;
}

/* ---- stage 3: per-site I/O thunks (DEVNOTES "CPU track: M4 JIT, stage 3") ----
 * A site whose slow access the direct I/O path just served, at one of the registers interp_glue.cpp jit_io_thunk
 * lists, gets a thunk at the arena's end and its `bl stub9_xx` / `bl stub7_xx` becomes `bl thunk`: from then on that
 * register costs the thunk, stub_io and the register's function (the time written as here, the budget re-derived
 * when the handler may schedule), and every other address goes to the memory stub as before. The patch is made here,
 * under the block that is running (the bl is behind the return address; the next execution fetches the new word
 * after jit_write_code), never a flush: no room = no thunk. A thunk is undone (the bl written back) when the register
 * may no longer be served directly: a map over the page (jit_epoch), or the direct path switched off (jit_drv_asm). */
/* the site's bl back to its memory stub (the thunk's words stay, unused) */
/* stage 6: an ioblk descriptor no live thunk uses (a promotion recompiles blocks, whose sites then get new thunks;
 * the old ones were undone) */
static __attribute__((unused)) uint32_t jit_ioblk_slot(struct jit_cpu *j)
{
    uint8_t used[JIT_IOBLK_N];
    memset(used, 0, sizeof used);
    for (uint32_t k = 0; k < j->nthk; k++) if (j->thk[k].site && j->thk[k].blk) used[j->thk[k].blk - 1] = 1;
    for (uint32_t i = 0; i < j->nioblk; i++) if (!used[i]) return i;
    return j->nioblk;
}
/* stage 6: the undone thunks' slots given back (at a count's start; JITPROF keeps them: its counters are by slot) */
static void jit_thk_compact(struct jit_cpu *j)
{
#if !JIT_PROF
    uint32_t n = 0;
    for (uint32_t k = 0; k < j->nthk; k++) if (j->thk[k].site) j->thk[n++] = j->thk[k];
    j->nthk = n;
#else
    (void) j;
#endif
}
/* a GXFIFO store site gets (on) or loses its stage thunk: when it is the str of the word-send loop whose run is at its
 * block's head (jit_emit.c jit_send_emit), the run is switched on or off: its second word, P + 12, is `cmp r0, #0x400`
 * or a branch past the run, to where the bne after it goes. (A copy that is no longer its block's is not found: its
 * entries are patched, nothing reaches the run.) */
static NDS_COLD_FN void jit_send_gate(struct jit_cpu *j, uint32_t site, int on)
{
    uint32_t bi;
    const jit_blk_t *jb = jit_block_at(j, site, &bi);
    if (!jb || jb->dead || jb->len < 28 || jb->nsites < 2) return;
    /* (the loop's own str, the block's second call site after its ldm: code after the loop may store there too) */
    if (((const jit_site_t *) (const void *) &j->meta[jb->meta])[1].off != site + 4 - jb->code) return;
    const uint32_t *w = jit_ptr(j, jb->code);
    if (w[2] != 0xE2450301u || w[4] >> 24 != 0x1Au || w[5] != (0xE59B1000u | (uint32_t) offsetof(interp_cpu_t, jit_gxq))) return;
    uint32_t off = 0xEA000000u | ((w[4] + 1u) & 0x00FFFFFFu);
    if (w[3] != off && w[3] != 0xE3500B01u) return;
    jit_patch(j, jb->code + 12, on ? 0xE3500B01u : off);
}
/* jit_patch for a thunk's site that gets its own word back (before a kill's entry patches): a run it held on goes off.
 * (jit_patch's own arguments here and in jit_thunk_patch: the callers do not grow, the hand-ordered code keeps its place) */
static NDS_COLD_FN void jit_thunk_unpatch(struct jit_cpu *j, uint32_t site, uint32_t word)
{
    jit_send_gate(j, site, 0);
    jit_patch(j, site, word);
}
static void jit_thunk_undo(struct jit_cpu *j, jit_thunk_t *t)
{
    if (!t->site) return;
    jit_thunk_unpatch(j, t->site, t->word);
    struct jit_sitec *c = &j->sc[((t->site + 4) >> 2) & (JIT_SC_N - 1)];
    if (c->lr == t->site + 4) c->tk &= (uint8_t) ~1u;   /* (the site may get a thunk again later) */
    t->site = 0;
    j->s.thunks_undone++;
}
static void jit_thunks_check(struct jit_cpu *j, int all)
{
    for (uint32_t k = 0; k < j->nthk; k++) {
        jit_thunk_t *t = &j->thk[k];
        if (!t->site || (!all && (t->type || jit_io_thunk_ok(j->st, t->addr)))) continue;   /* (code-page thunks check
                                                                                         * their page themselves) */
        jit_thunk_undo(j, t);
    }
}
#if JIT_NATIVE
/* Step 9A: place thunks for promoted (hot-zone) blocks inside the SRAM hot zone when reserved space remains,
 * eliminating cold-SDRAM I-cache misses on promoted blocks' I/O sites; non-zone blocks stay in the main arena. */
static inline int jit_thk_reserve(struct jit_cpu *j, uint32_t at, uint32_t *t_out, int *in_zone_out)
{
    if (at >= j->zone_base && at < j->zone_end &&
        j->zone_used + 4u * JIT_THK_WORDS <= j->zone_end - j->zone_base) {
        *t_out = j->zone_base + j->zone_used;
        *in_zone_out = 1;
        return 1;
    }
    if (at - j->zone2_base < j->zone2_end - j->zone2_base &&   /* zone14: a site in the lent segment: its thunk there */
        j->zone2_used + 4u * JIT_THK_WORDS <= j->zone2_end - j->zone2_base) {
        *t_out = j->zone2_base + j->zone2_used;
        *in_zone_out = 2;
        return 1;
    }
    if (j->arena_used + 4u * JIT_THK_WORDS > j->arena_size) return 0;
    *t_out = j->arena_base + j->arena_used;
    *in_zone_out = 0;
    return 1;
}
static inline void jit_thk_commit(struct jit_cpu *j, int in_zone, uint32_t bytes)
{
    if (in_zone == 2) j->zone2_used += bytes; else if (in_zone) j->zone_used += bytes; else j->arena_used += bytes;
}
/* the ARM7's store to its own WRAM page with code (stage 3, step 2): the thunk passes the page's TLB entry to
 * stub7_cw*, which stores directly when the entry is still that one and the store's 256 bytes hold no code */
static void jit_cwthunk_try(interp_cpu_t *st, const struct jit_sitec *s, uint32_t addr, uint32_t kind)
{
    struct jit_cpu *j = st->jit;
    uint32_t i = addr >> 14;
    if (!(nds_jit_x & JX3_CODE) || !st->arm7 || kind < JM_ST32 || kind > JM_ST8 || !(s->tk & 2) || !st->jit_iod || i >= st->tlb_n ||
        j->nthk >= JIT_THK_N || j->flush_pending)
        return;
    uint32_t e = st->tlb[i];
    if ((e & 7u) != TLB_WSLOW || !(e & ~7u) || !jit_tlb_in_wram7(st, i, e)) return;
    uint32_t at = s->lr - 4, word = *jit_ptr(j, at), stub = j->stub[JS_MEM + 8 + kind];
    if (word != jit_enc_b(14, 1, at, stub)) return;
    uint32_t t = 0;
    int in_zone = 0;
    if (!jit_thk_reserve(j, at, &t, &in_zone)) return;
    uint32_t *w = jit_ptr(j, t);
#if JIT_PROF
    jit_prof_thk[1][j->nthk] = 0;
    jit_prof_thk_key[1][j->nthk] = 1u << 31 | 1u << 30 | (uint32_t) (kind == JM_ST32 ? 2 : kind == JM_ST16 ? 1 : 0) << 28 |
                                   0x0E3FFFFFu;   /* (the code-page thunk's calls: its own io key) */
    jit_thunk_prof = (uint32_t) (uintptr_t) &jit_prof_thk[1][j->nthk];
#endif
    uint32_t n = jit_emit_cwthunk(st, t, w, e, (int32_t) s->pend - 1, JS_CW7 + (int) (kind - JM_ST32));
    if (!n || !jit_b_reach(at, t)) return;
    jit_thk_commit(j, in_zone, 4 * n);
    j->thk[j->nthk].site = at; j->thk[j->nthk].word = word; j->thk[j->nthk].addr = addr; j->thk[j->nthk].type = 1; j->thk[j->nthk].blk = 0;
    j->nthk++;
    jit_patch(j, at, jit_enc_b(14, 1, at, t));
    j->s.thunks++;
}
/* jit_patch for the newest thunk's site, which calls it from now on: a GXFIFO word's stage thunk lets a run start */
static NDS_COLD_FN void jit_thunk_patch(struct jit_cpu *j, uint32_t at, uint32_t word)
{
    if (j->thk[j->nthk - 1].addr == 0x04000400u && (nds_jit_x & JX5_IOX) && jit_io_inline(j->st, 0x04000400u, 4, 1) == JIO_W_GXQ)
        jit_send_gate(j, at, 1);
    jit_patch(j, at, word);
}
static __attribute__((noinline)) void jit_thunk_try(interp_cpu_t *st, const struct jit_sitec *s, uint32_t addr, uint32_t kind,
                                                    int direct)
{
    static const uint8_t size_of[8] = { 4, 2, 1, 2, 1, 4, 2, 1 };
    struct jit_cpu *j = st->jit;
    int cls = 0;
    ((struct jit_sitec *) (uintptr_t) s)->tk |= 1;   /* one try a site (while its site cache entry lives) */
    if (!direct) { jit_cwthunk_try(st, s, addr, kind); return; }
    if (!(nds_jit_x & JX3_IO) || kind == JM_LDS16 || kind == JM_LDS8 || kind > JM_ST8 || s->noexit || !st->jit_iod || j->nthk >= JIT_THK_N ||
        j->flush_pending)
        return;
    const uint16_t *fruns = 0;
    uint32_t fbase = 0, flo = 0, fnum = 0, famask = 3;
    uint32_t fn = (nds_jit_x & JX5_IOX) ? jit_io_family(st, addr, size_of[kind], kind >= JM_ST32, &fbase, &flo, &fnum, &famask, &cls, &fruns) : 0;
    if (!fn) fn = jit_io_thunk(st, addr, size_of[kind], kind >= JM_ST32, &cls);
    if (!fn) return;
    /* the site's word must be the bl to this CPU's stub for this kind (not the store log's, not a thunk already) */
    uint32_t at = s->lr - 4, word = *jit_ptr(j, at), stub = j->stub[JS_MEM + 8 * (uint32_t) st->arm7 + kind];
    int data = s->tk >> 2;
    if (data) {
        stub = j->stub[(kind < JM_ST32 ? JS_LDREG + 7 * kind : JS_STREG) + data - 4];
        /* A word loaded through its destination enters one word early. */
        if (kind == JM_LD32 && word == jit_enc_b(14, 1, at, stub - 4)) stub -= 4;
        if (kind < JM_ST32) data = -data;
    }
    if (word != jit_enc_b(14, 1, at, stub)) return;
    uint32_t t = 0;
    int in_zone = 0;
    if (!jit_thk_reserve(j, at, &t, &in_zone)) return;
    uint32_t *w = jit_ptr(j, t);
#if JIT_PROF
    jit_prof_thk[st->arm7][j->nthk] = 0;
    jit_prof_thk_key[st->arm7][j->nthk] = (uint32_t) st->arm7 << 31 | (uint32_t) (kind >= JM_ST32) << 30 |
        (uint32_t) (size_of[kind] == 4 ? 2 : size_of[kind] == 2 ? 1 : 0) << 28 | (addr & 0x0FFFFFFFu);
    jit_thunk_prof = (uint32_t) (uintptr_t) &jit_prof_thk[st->arm7][j->nthk];
#endif
    int inl = (nds_jit_x & JX5_IOX) ? jit_io_inline(st, addr, size_of[kind], kind >= JM_ST32) : JIO_NONE;
    uint32_t n = fnum ? jit_emit_fthunk(st, t, w, fbase, flo, fnum, famask, fruns, (int32_t) s->pend - 1, fn, cls, stub, data)
                      : jit_emit_thunk(st, t, w, addr, (int32_t) s->pend - 1, fn, cls, stub, inl, data);
    if (!n || !jit_b_reach(at, t)) return;
    jit_thk_commit(j, in_zone, 4 * n);
    j->thk[j->nthk].site = at; j->thk[j->nthk].word = word; j->thk[j->nthk].addr = addr; j->thk[j->nthk].type = 0; j->thk[j->nthk].blk = 0;
    j->nthk++;
    jit_thunk_patch(j, at, jit_enc_b(14, 1, at, t));
    j->s.thunks++;
}
/* the ARM7's STM into its own WRAM page with code (the stack beside the code, 449 a frame on MKDS): stub7_cwblk
 * returns the host pointer (the block stores the words itself, as on a fast page) when the run is aligned, in one
 * page, that page's entry is still the one the thunk was made for and the run's 256-byte granules (at most two: a
 * run is at most 64 bytes) hold no decoded code; else stub7_blkw as before */
static __attribute__((noinline)) void jit_cwblk_try(interp_cpu_t *st, const struct jit_sitec *s, uint32_t a, uint32_t last)
{
    struct jit_cpu *j = st->jit;
    uint32_t i = a >> 14;
    ((struct jit_sitec *) (uintptr_t) s)->tk |= 1;
    if (!(s->tk & 2) || (a & 3) || (last >> 14) != i || i >= st->tlb_n || !st->jit_iod || j->nthk >= JIT_THK_N ||
        j->flush_pending)
        return;
    uint32_t e = st->tlb[i];
    if ((e & 7u) != TLB_WSLOW || !(e & ~7u) || !jit_tlb_in_wram7(st, i, e)) return;
    uint32_t at = s->lr - 4, word = *jit_ptr(j, at);
    if (word != jit_enc_b(14, 1, at, j->stub[JS_BLKW + 1])) return;   /* (not the store log's stub_blk_slow) */
    uint32_t t = 0;
    int in_zone = 0;
    if (!jit_thk_reserve(j, at, &t, &in_zone)) return;
    uint32_t *w = jit_ptr(j, t);
#if JIT_PROF
    jit_prof_thk[1][j->nthk] = 0;
    jit_prof_thk_key[1][j->nthk] = 1u << 31 | 1u << 30 | 3u << 28 | 0x0E3FFFFFu;   /* (every call, served or not) */
    jit_thunk_prof = (uint32_t) (uintptr_t) &jit_prof_thk[1][j->nthk];
#endif
    uint32_t n = jit_emit_cwthunk(st, t, w, e, (int32_t) s->pend - 1, JS_CW7BLK);
    if (!n || !jit_b_reach(at, t)) return;
    jit_thk_commit(j, in_zone, 4 * n);
    j->thk[j->nthk].site = at; j->thk[j->nthk].word = word; j->thk[j->nthk].addr = a; j->thk[j->nthk].type = 1; j->thk[j->nthk].blk = 0;
    j->nthk++;
    jit_patch(j, at, jit_enc_b(14, 1, at, t));
    j->s.thunks++;
}
/* step 4: an LDM/STM site whose run went to I/O registers that all have a register function (the GXFIFO and its
 * mirrors, DIV/SQRT, the rest of jit_io_thunk's list; never a store that ends the slice) gets a thunk to stub_ioblk:
 * the registers spilled, the time written once (every word's SYNC_OUT has the record's start time), the functions
 * called in list order (jit_ioblk), the budget re-derived when one may schedule, and on after the block's transfer
 * code, as jit_c_block goes on. Another address goes to the site's block stub. */
static __attribute__((noinline)) void jit_ioblk_try(interp_cpu_t *st, const struct jit_sitec *s, uint32_t a, int load)
{
    struct jit_cpu *j = st->jit;
    const interp_rec_t *x = s->rec;
    uint32_t list = x->imm, m = x->rs, last = a + 4 * m - 4;
    ((struct jit_sitec *) (uintptr_t) s)->tk |= 1;
    if (!m || m > 16 || (list & 0x8000) || (a & 3) || (a >> 12) != (last >> 12) || s->noexit || !st->jit_iod ||
        !jit_io_thunk_ok(st, a) || j->nthk >= JIT_THK_N || j->flush_pending)
        return;
    uint32_t at = s->lr - 4, word = *jit_ptr(j, at), generic = j->stub[(load ? JS_BLKR : JS_BLKW) + (uint32_t) st->arm7];
    if (word != jit_enc_b(14, 1, at, generic)) return;   /* (not the store log's stub_blk_slow, not a thunk already) */
    if (load && m == 2 && a == 0x4000210u && (nds_jit_x & JX5_IOX)) {   /* stage 5 step 2: IE, IF into the block's code */
        uint32_t t = 0;
        int in_zone = 0;
        if (!jit_thk_reserve(j, at, &t, &in_zone)) return;
        uint32_t *w = jit_ptr(j, t);
#if JIT_PROF
        jit_prof_thk[st->arm7][j->nthk] = 0;
        jit_prof_thk_key[st->arm7][j->nthk] = (uint32_t) st->arm7 << 31 | 3u << 28 | 2u << 22 | (a & 0x3FFFFFu);
        jit_thunk_prof = (uint32_t) (uintptr_t) &jit_prof_thk[st->arm7][j->nthk];
#endif
        uint32_t n = jit_emit_io_span(st, t, w, (int32_t) s->pend - 1, generic, a, 0, 0);
        if (!n || !jit_b_reach(at, t)) return;
        jit_thk_commit(j, in_zone, 4 * n);
        j->thk[j->nthk].site = at; j->thk[j->nthk].word = word; j->thk[j->nthk].addr = a; j->thk[j->nthk].type = 0; j->thk[j->nthk].blk = 0;
        j->nthk++;
        jit_patch(j, at, jit_enc_b(14, 1, at, t));
        j->s.thunks++;
        return;
    }
    uint32_t di = jit_ioblk_slot(j);   /* (stage 6: a descriptor no live thunk uses) */
    if (di >= JIT_IOBLK_N) return;
    jit_ioblk_t *d = &j->ioblk[di];
    d->cls = 0;
    for (uint32_t k = 0; k < m; k++) {
        int cls = 0;
        d->fn[k] = jit_io_thunk(st, a + 4 * k, 4, !load, &cls);
        if (!d->fn[k]) return;
        d->cls |= (uint8_t) cls;
    }
    d->addr = a; d->generic = generic; d->list = (uint16_t) list; d->load = (uint8_t) load; d->tail = s->tail;
    if (!load && !st->arm7 && a >= 0x4000400u && last < 0x4000440u) d->cls |= 2u;   /* pure GXFIFO STM run -> writeGxFifoRun */
    d->due = 0;
    d->direct = d->cls ? 0 : jit_io_operands(st, a, m, &d->due);   /* cpu4: operands moved as memory (jit_ioblk) */
    uint32_t t = 0;
    int in_zone = 0;
    if (!jit_thk_reserve(j, at, &t, &in_zone)) return;
    uint32_t *w = jit_ptr(j, t);
#if JIT_PROF
    jit_prof_thk[st->arm7][j->nthk] = 0;
    jit_prof_thk_key[st->arm7][j->nthk] = (uint32_t) st->arm7 << 31 | (uint32_t) !load << 30 | 3u << 28 | (m & 0x3Fu) << 22 |
                                          (a & 0x3FFFFFu);   /* (every call, served or not) */
    jit_thunk_prof = (uint32_t) (uintptr_t) &jit_prof_thk[st->arm7][j->nthk];
#endif
    uint32_t n;
    if (d->direct && (nds_jit_x & JX_MATH_SPAN))
        n = jit_emit_io_span(st, t, w, (int32_t) s->pend - 1, generic, a, d->direct, load ? 0 : d->due);
    else
        n = jit_emit_cwthunk(st, t, w, (uint32_t) (uintptr_t) d, (int32_t) s->pend - 1, JS_IOBLK);
    if (!n || !jit_b_reach(at, t)) return;
    jit_thk_commit(j, in_zone, 4 * n);
    if (di == j->nioblk) j->nioblk++;
    j->thk[j->nthk].site = at; j->thk[j->nthk].word = word; j->thk[j->nthk].addr = a; j->thk[j->nthk].type = 0; j->thk[j->nthk].blk = 0;
    j->thk[j->nthk].blk = (uint16_t) (di + 1);
    j->nthk++;
    jit_patch(j, at, jit_enc_b(14, 1, at, t));
    j->s.thunks++;
}
#endif

/* stub_ioblk's C part: the run through the register functions (the guest registers are in the state block, the time
 * is written); then on after the block's transfer code */
void jit_ioblk(interp_cpu_t *st, const jit_ioblk_t *d)
{
    typedef uint32_t (*fn_t)(interp_cpu_t *, uint32_t);
    const uint32_t *fn = d->fn;
    uint32_t lim0 = st->jit_lim;
    if (d->direct) {
        /* cpu4: a run over operand registers that are plain storage (DIV_NUMER / DIV_DENOM, SQRT_PARAM): each word's
         * register function only reads the word or stores it whole and marks the result due, so the run is a move
         * and one flag; nothing can schedule (cls 0) */
        typedef uint32_t __attribute__((may_alias)) w32;
        w32 *p = (w32 *) (uintptr_t) d->direct;
        if (d->load) for (uint32_t l = d->list; l; l &= l - 1) st->r[__builtin_ctz(l)] = *p++;
        else {
            for (uint32_t l = d->list; l; l &= l - 1) *p++ = st->r[__builtin_ctz(l)];
            *(uint8_t *) (uintptr_t) d->due = 1;
        }
        st->jit_site += 4u * d->tail;
        return;
    }
    if (d->cls & 2u) {
        uint32_t w[16], n = 0;
        for (uint32_t l = d->list; l; l &= l - 1) w[n++] = st->r[__builtin_ctz(l)];
        jit_g_gxfifo_run(st, w, n);
    } else if (d->load) for (uint32_t l = d->list; l; l &= l - 1) st->r[__builtin_ctz(l)] = ((fn_t) (uintptr_t) *fn++)(st, 0);
    else for (uint32_t l = d->list; l; l &= l - 1) ((fn_t) (uintptr_t) *fn++)(st, st->r[__builtin_ctz(l)]);
    if (d->cls) {
        uint32_t l = MIN2(st->dl, *st->ev);
        st->jit_budget += (int32_t) (l - lim0);
        st->jit_lim = l;
    }
    st->jit_site += 4u * d->tail;
}

/* a load or store a stub could not serve (stub_mem_slow): the interpreter's RDX/WRX slow branch, then on in the
 * block unless the access ended it */
uint32_t jit_c_mem(interp_cpu_t *st, uint32_t addr, uint32_t value, uint32_t kind)
{
    uint32_t c, lim0 = st->jit_lim;
    JPROF(st->arm7, JP_C_MEM);
    const struct jit_sitec *s = jit_sync_site(st, &c);
#if JIT_NATIVE
    uint32_t nd = st->jit_ndirect;
#endif
#if JIT_PROF
    if (st->arm7 && kind >= JM_ST32 && (addr >> 24) == 3) {
        static uint32_t cnt[8], tot; uint32_t i = addr >> 14, e = i < st->tlb_n ? st->tlb[i] : 7;
        uint32_t word = *jit_ptr(st->jit, s->lr - 4), stub = st->jit->stub[JS_MEM + 8 + kind];
        int k;
        if (word != jit_enc_b(14, 1, s->lr - 4, stub)) {   /* a thunk there */
            uintptr_t h = INTERP_TLB_BASE(st) + (uint32_t) ((e & ~7u) + addr);
            k = st->jit_cw[(h - (uintptr_t) st->jit_cwbase) >> 8] ? 0 : 1;
        } else k = (s->tk & 1) ? ((s->tk & 2) ? 2 : 3) : 4;
        if ((e & 7) != 2) k = 5 + (e & 1);
        cnt[k]++;
        if (++tot % 200000 == 0) fprintf(stderr, "cwdbg thunk-code %u thunk-nocode %u tried %u tried-notk2 %u untried %u e!=2 %u/%u\n", cnt[0], cnt[1], cnt[2], cnt[3], cnt[4], cnt[5], cnt[6]);
    }
#endif
    uint32_t out = jit_mem_access(st, addr, value, kind, c, s->pc + (s->thumb ? 2u : 4u));
#if JIT_NATIVE
    if (__builtin_expect(!(s->tk & 1) && (st->jit_ndirect != nd || (st->arm7 && kind >= JM_ST32)), 0))
        jit_thunk_try(st, s, addr, kind, st->jit_ndirect != nd);
#endif
    jit_after_slow(st, s, c, lim0, out);
    /* A forced exit already commits r0 via jit_tail. Otherwise route the
     * result to the pinned destination before resuming at the site. */
    if (kind < JM_ST32 && (s->tk >> 2) && st->jit_site == s->lr) {
        st->jit_arg = s->lr;
        st->jit_site = st->jit->stub[JS_LDRET] + 8u * ((s->tk >> 2) - 4u);
    }
    return out;
}

/* LDM/STM whose words are not one fast, aligned run of a page: the whole transfer, as the interpreter's handlers do
 * it (interp_run.h op_STM, interp_branch.h op_LDM): the registers are in the state block (stub_blk_slow), the
 * writeback is the block's own code (before the call, or after the transfer code for an STM that stores its base).
 * 0 = go on after the transfer code, else the exit reason. */
static inline uint32_t *jit_ureg(interp_cpu_t *st, uint32_t i);
int jit_c_block(interp_cpu_t *st, uint32_t a)
{
    uint32_t c, lim0 = st->jit_lim;
    JPROF(st->arm7, JP_C_BLOCK);
    if ((a >> 24) == 4) JPROF(st->arm7, JP_C_BLOCK_IO);
    const struct jit_sitec *s = jit_sync_site(st, &c);
    const interp_rec_t *x = s->rec;
    uint32_t op = x->op == OP_COND || x->op == OP_SETPC ? x->op2 : x->op, list = x->imm, pcval = 0;
    int load = op != OP_STM;
    /* blk keys: arm7 << 31 | load << 30 | words << 24 | the address's low 24 bits */
    if ((a >> 24) == 4) JPROF_KEY(JPT_BLK, (uint32_t) st->arm7 << 31 | (uint32_t) load << 30 | (x->rs & 0x3Fu) << 24 | (a & 0xFFFFFFu));
    int user = (x->sub & 8) != 0;   /* (stage 4 step 3: the translated ^ forms have no PC: the user bank, jit_ureg) */
    for (uint32_t l = list; l; l &= l - 1) {
        uint32_t i = (uint32_t) __builtin_ctz(l);
        if (load) {
            uint32_t v = jit_mem_access(st, a, 0, JM_LD32RAW, c, s->pc + (s->thumb ? 2u : 4u));
            if (i == 15) pcval = v; else if (user) *jit_ureg(st, i) = v; else st->r[i] = v;
        } else jit_mem_access(st, a, i == 15 ? interp_pcv(x) : user ? *jit_ureg(st, i) : st->r[i], JM_ST32, c,
                              s->pc + (s->thumb ? 2u : 4u));
        a += 4;
    }
    st->jit_arg = pcval;
#if JIT_NATIVE
    if (__builtin_expect(!load && st->arm7 && !(s->tk & 1) && (nds_jit_x & JX3_CODE) && ((a - 4u * x->rs) >> 24) == 3, 0))
        jit_cwblk_try(st, s, a - 4u * x->rs, a - 4u);   /* (a is past the run now) */
    if (__builtin_expect(!(s->tk & 1) && (nds_jit_x & JX3_IOBLK) && !user && ((a - 4u * x->rs) >> 24) == 4, 0))
        jit_ioblk_try(st, s, a - 4u * x->rs, load);
#endif
    if (st->jit->epoch_seen != *st->epoch) jit_epoch(st->jit);
    if (st->refetch || st->snap_n || st->shorten) {
        uint32_t cend = c + s->cyc;
        st->next_pc = s->pc + (s->thumb ? 2u : 4u);
        if (!load && (x->sub & 4) && (list & (1u << x->rn)))   /* the writeback its code would do after the stores */
            st->r[x->rn] += (x->sub & 1) ? 4u * x->rs : 0u - 4u * x->rs;
        if (load && (list & 0x8000)) {   /* the jump the block would make (interp_branch.h op_LDM_PC), a check point */
            jit_indirect(st, pcval, st->arm7 ? JI_KEEP : JI_BX);
            st->jit->la_pending = 0;
            if (cend >= st->dl || cend >= *st->ev) st->hit = 1;
        }
        if (getenv("JIT_DEBUG")) fprintf(stderr, "jit: block transfer at %08x left its block: refetch %u snap %u shorten %u\n",
                                         (unsigned) s->pc, st->refetch, st->snap_n, st->shorten);
        jit_rederive(st, cend);
        st->jit->s.slow_exits++;
        JPROF(st->arm7, JP_RES_BLK);
        return JX_RESUME;
    }
    uint32_t l = MIN2(st->dl, *st->ev);
    st->jit_budget += (int32_t) (l - lim0);
    st->jit_lim = l;
    st->jit_site += 4u * s->tail;
    return 0;
}

/* ---------------------------------------------------------------- system records in C ----------------------- */
/* The records the emitter does not translate but that run often enough to keep away from the interpreter's entry
 * and exit (measured from boot: MSR 1-16M executions a game, SWPB 4.8M in MKDS, MCR 2-3M, the SPSR/user-bank
 * forms of an interrupt handler): each case below is the interpreter's handler (interp_run.h, interp_branch.h)
 * with its cycles, its check point and its SYNC_OUT (or none: MRS, the ALU into PC, and the block transfers and
 * SWP unless an access is slow). The fuzz and lockstep compare them like translated code.
 * jit_sys: 0 = not one of these (the interpreter runs it), 1 = done, the next record follows, 2 = done and left
 * (next_pc set). st->c = the time after it; the condition is the record's own. */
static const uint16_t jit_cond_tab[16] = {   /* interp_run.h interp_cond_tab */
    0xF0F0, 0x0F0F, 0xCCCC, 0x3333, 0xFF00, 0x00FF, 0xAAAA, 0x5555,
    0x0C0C, 0xF3F3, 0xAA55, 0x55AA, 0x0A05, 0xF5FA, 0xFFFF, 0x0000 };
static inline uint32_t *jit_ureg(interp_cpu_t *st, uint32_t i)   /* interp_run.h interp_ureg */
{
    if (i < 8 || i == 15 || st->bank == 0x10 || st->bank == 0x1F) return &st->r[i];
    if (st->bank == 0x11 || i >= 13) return &st->usr[i];
    return &st->r[i];
}
static inline uint32_t jit_rop(const interp_rec_t *x) { return x->op == OP_COND || x->op == OP_SETPC ? x->op2 : x->op; }

int jit_sys_handles(const interp_cpu_t *st, const interp_rec_t *x)
{
    (void) st;
    if (!(nds_jit_native & 64)) return 0;
    switch (jit_rop(x)) {
    case OP_MRS: case OP_MSR: case OP_SWP: case OP_SWPB: case OP_MRC: case OP_MCR: case OP_SWI: case OP_S_SWI:
    case OP_ALU_PC: case OP_S_ALU_PC: case OP_LDM: case OP_S_LDM: case OP_LDM_PC: case OP_S_LDM_PC: case OP_STM:
        return 1;
    case OP_RESERVED: case OP_S_RESERVED: return (x->word & 0x0E000000u) != 0x0A000000u;
    default: return 0;
    }
}

/* stage 3, step 5: the host bytes of an LDM/STM run of m words at a when the whole run is aligned in one page that the
 * TLB serves fast for its direction: then each word's jit_mem_access would take its fast branch (no slow path, no
 * SYNC_OUT), and a store would be logged only under the store log, which keeps the word by word path. Else NULL. (The
 * IRQ handler's context switch: Platinum's LDM^ / STM^ of r0-r14, 564 runs a frame.) */
static inline uint8_t *jit_run_host(interp_cpu_t *st, uint32_t a, uint32_t m, int store)
{
    uint32_t ti = a >> 14;
    if (!m || (a & 3) || ((a + 4 * m - 4) >> 14) != ti || ti >= st->tlb_n || (store && st->ctx->lockstep_log)) return 0;
    interp_tlbe_t e = st->tlb[ti];
    if (e & (store ? TLB_WSLOW : TLB_RSLOW)) return 0;
    return (uint8_t *) (INTERP_TLB_BASE(st) + (uint32_t) ((e & ~7u) + a));
}

/* (stage 4 step 3) jit_sys's memory cases out of line: with jit_mem_access inlined they made jit_c_fallback 5.3 KB, and
 * every C case touched lines all over it; the user-bank LDM/STM are translated now, these are rare. Returns 1 when the
 * record left (an LDM with PC): *target, *cpsr set */
static __attribute__((noinline)) int jit_sys_mem(interp_cpu_t *st, const interp_rec_t *x, uint32_t c, uint32_t op, uint32_t *cpsrp,
                                                 uint32_t *targetp)
{
    uint32_t cpsr = *cpsrp, *R = st->r, isz = x->thumb ? 2u : 4u, target = 0;
    int arm7 = st->arm7, left = 0;
    switch (op) {
    case OP_SWP: {
        uint32_t a = R[x->rn], v = R[x->rm], o;
        o = jit_mem_access(st, a, 0, JM_LD32RAW, c, x->pc + isz);
        jit_mem_access(st, a, v, JM_ST32, c, x->pc + isz);
        if (a & 3) o = jit_ror32(o, (a & 3) * 8);
        R[x->rd] = o;
        break;
    }
    case OP_SWPB: {
        uint32_t a = R[x->rn], v = R[x->rm], o;
        o = jit_mem_access(st, a, 0, JM_LD8, c, x->pc + isz);
        jit_mem_access(st, a, v, JM_ST8, c, x->pc + isz);
        R[x->rd] = o;
        break;
    }
    case OP_LDM: case OP_S_LDM: case OP_LDM_PC: case OP_S_LDM_PC: {
        uint32_t list = x->imm, m = x->rs, rn = x->rn, base = R[rn], mode = x->sub & 3, a, nb, pcval = 0;
        switch (mode) { case 0: a = base - 4 * m + 4; break; case 1: a = base; break; case 2: a = base - 4 * m; break; default: a = base + 4; break; }
        nb = (mode & 1) ? base + 4 * m : base - 4 * m;
        if (x->sub & 4) R[rn] = nb;
        int user = (x->sub & 8) && !(list & 0x8000);
        const uint8_t *hp = jit_run_host(st, a, m, 0);
        for (uint32_t l = list; l; l &= l - 1, hp = hp ? hp + 4 : 0) {
            uint32_t i = (uint32_t) __builtin_ctz(l);
            uint32_t v = hp ? *(const uint32_t *) (const void *) hp : jit_mem_access(st, a, 0, JM_LD32RAW, c, x->pc + isz);
            if (i == 15) pcval = v;
            else if (user) *jit_ureg(st, i) = v;
            else R[i] = v;
            a += 4;
        }
        if ((x->sub & 4) && !arm7 && ((list & ~((2u << rn) - 1)) || list == (1u << rn))) R[rn] = nb;
        if (!(list & 0x8000)) break;
        if (x->sub & 8) {
            st->cpsr = cpsr;
            uint32_t *sp = interp_spsr(st);
            if (sp) { interp_set_cpsr(st, *sp, 0); cpsr = st->cpsr; }
            if (!arm7) cpsr |= (pcval & 1) << 5;
        } else if (!arm7) cpsr = (cpsr & ~TF) | ((pcval & 1) << 5);
        if ((cpsr ^ st->cpsr) & TF) { st->cpsr = cpsr; *st->noods_cpsr = cpsr; }
        target = pcval & (((cpsr >> 5) & 1) ? ~1u : ~3u);
        left = 1;
        break;
    }
    case OP_STM: {
        uint32_t list = x->imm, m = x->rs, rn = x->rn, base = R[rn], mode = x->sub & 3, a, nb;
        switch (mode) { case 0: a = base - 4 * m + 4; break; case 1: a = base; break; case 2: a = base - 4 * m; break; default: a = base + 4; break; }
        nb = (mode & 1) ? base + 4 * m : base - 4 * m;
        if ((x->sub & 4) && arm7 && (list & ((2u << rn) - 1)) > (1u << rn)) R[rn] = nb;
        int user = (x->sub & 8) != 0;
        uint8_t *hp = jit_run_host(st, a, m, 1);
        for (uint32_t l = list; l; l &= l - 1, hp = hp ? hp + 4 : 0) {
            uint32_t i = (uint32_t) __builtin_ctz(l), v = user ? *jit_ureg(st, i) : R[i];
            if (hp) *(uint32_t *) (void *) hp = v; else jit_mem_access(st, a, v, JM_ST32, c, x->pc + isz);
            a += 4;
        }
        if (x->sub & 4) R[rn] = nb;
        break;
    }
    default: break;
    }
    *cpsrp = cpsr;
    *targetp = target;
    return left;
}

static int jit_jump_clean(interp_cpu_t *st, const jit_jump_t *m);
static int jit_sys(interp_cpu_t *st, const interp_rec_t *x, uint32_t c)
{
    uint32_t op = jit_rop(x), cpsr = st->cpsr, *R = st->r, sh = (uint32_t) st->arm7, isz = x->thumb ? 2u : 4u, n = x->cyc;
    uint32_t w = x->word, target = 0;
    int chk = op > OP_S_FIRST, left = 0;
    if (!jit_sys_handles(st, x)) return 0;
    JPROF(st->arm7, JP_SYS);
    JPROF_KEY(JPT_SYS, (uint32_t) st->arm7 << 31 | op << 20 | ((op == OP_SWI || op == OP_S_SWI) ? (x->thumb ? w & 0xFF : (w >> 16) & 0xFF) :
              (op == OP_MSR || op == OP_MRS || op == OP_MCR || op == OP_MRC) ? (w & 0x000FFFFFu) : 0));
    if (x->op == OP_COND && !((jit_cond_tab[x->cond] >> (cpsr >> 28)) & 1)) {
        st->c = c + (1u << sh);
        st->next_pc = x->pc + isz;
        return 1;
    }
    if (x->flags & IPF_PC) { R[15] = interp_pcv(x); R[16] = R[15] + 4; }
#define JSYNC() do { st->cpsr = cpsr; *st->noods_cpsr = cpsr; *st->gcycles = c; st->next_pc = x->pc + isz; } while (0)
    switch (op) {
    case OP_MRS:
        if (x->sub == 0) R[x->rd] = cpsr;
        else { uint32_t *sp = interp_spsr(st); if (sp) R[x->rd] = *sp; }
        break;
    case OP_MSR: {
        uint32_t v = (x->sub & 2) ? x->imm : R[x->rm], fm = x->rs;
        JSYNC();
        if (x->sub & 1) {
            uint32_t *sp = interp_spsr(st);
            if (sp) for (uint32_t i = 0; i < 4; i++) if (fm & (1u << i)) *sp = (*sp & ~(0xFFu << (8 * i))) | (v & (0xFFu << (8 * i)));
        } else {
            if (fm & 1) {
                uint32_t mk = (cpsr & 0x1F) == 0x10 ? 0xE0u : 0xFFu;
                interp_set_cpsr(st, (cpsr & ~mk) | (v & mk), 0);
                cpsr = st->cpsr;
            }
            for (uint32_t i = 1; i < 4; i++) if (fm & (1u << i)) cpsr = (cpsr & ~(0xFFu << (8 * i))) | (v & (0xFFu << (8 * i)));
            st->cpsr = cpsr;
            *st->noods_cpsr = cpsr;
        }
        break;
    }
    case OP_SWP: case OP_SWPB: case OP_LDM: case OP_S_LDM: case OP_LDM_PC: case OP_S_LDM_PC: case OP_STM:
        left = jit_sys_mem(st, x, c, op, &cpsr, &target);
        break;
    case OP_MRC:
        JSYNC();
        R[x->rd] = interp_g_cp15_read(st, w);
        break;
    case OP_MCR:
        JSYNC();
        interp_g_cp15_write(st, w, R[x->rd]);
        if (!interp_mcr_keeps_slice(w)) st->shorten = 1;   /* (step 6: the c7 cache operations do not end the slice) */
        break;
    case OP_SWI: case OP_S_SWI:
        JSYNC();
        st->jumped = 0;
        n = (uint32_t) interp_g_swi(st, x->pc, x->thumb);
        cpsr = st->cpsr;
        if (st->jumped) { st->c = c + (n << sh); if (chk) st->hit = 1; return 2; }   /* CF_EXIT: the exception set next_pc */
        break;
    case OP_ALU_PC: case OP_S_ALU_PC: {
        uint32_t res = interp_jit_alu(x, R, &cpsr);
        if ((w >> 20) & 1) {
            st->cpsr = cpsr;
            uint32_t *sp = interp_spsr(st);
            if (sp) { interp_set_cpsr(st, *sp, 0); cpsr = st->cpsr; }
        }
        target = res & (((cpsr >> 5) & 1) ? ~1u : ~3u);
        left = 1;
        break;
    }
    default: {   /* OP_RESERVED: the HLE IRQ return word, DLDI, else a 1-cycle no-op (handleReserved) */
        JSYNC();
        if (w == 0xFF000000u) {   /* the HLE IRQ return (stage 4 step 3: its refetch is only the jump: jit_jump_clean) */
            jit_jump_t m;
            jit_jump_mark(st, &m);
            if (interp_g_finish_hle_irq(st)) { st->c = c + (3u << sh); if (chk) st->hit = 1; jit_jump_clean(st, &m); return 2; }
        }
        if (interp_g_dldi(st, w) >= 0) {
            uint32_t v = R[14], th = v & 1;
            cpsr = (cpsr & ~TF) | th << 5;
            *st->noods_cpsr = cpsr;
            target = v & (th ? ~1u : ~3u);
            n = 3;
            left = 1;
            break;
        }
        n = 1;
        break;
    }
    }
#undef JSYNC
    c += n << sh;
    st->cpsr = cpsr;
    st->c = c;
    st->next_pc = left ? target : x->pc + isz;
    if (chk && (c >= st->dl || c >= *st->ev)) st->hit = 1;
    return left ? 2 : 1;
}

/* a record the emitter does not translate: one of the C cases above, else the interpreter runs it (one record:
 * lim 0). 0 = go on in the block */
int jit_c_fallback(interp_cpu_t *st, interp_rec_t *rec)
{
    struct jit_cpu *j = st->jit;
    uint32_t gen = j->gen, c = st->jit_lim - 1 - (uint32_t) st->jit_budget;
    int r = jit_sys(st, rec, c), fell;
    if (r) { j->s.helpers++; fell = r == 1; st->resume = 0; }
    else {
        st->resume = rec;
        st->next_pc = rec->pc;
        if (st->arm7) interp_run7(st, c, 0); else interp_run9(st, c, 0);
        j->s.fallbacks++;
        JPROF(st->arm7, JP_FALLBACK);
        JPROF_KEY(JPT_FALL, (uint32_t) st->arm7 << 31 | jit_rop(rec));
        fell = j->gen == gen && st->resume == rec + 1;
    }
    if (j->gen == gen && j->epoch_seen != *st->epoch) jit_epoch(j);
    jit_rederive(st, st->c);
    if (fell && !st->refetch && !st->snap_n && !st->hit && !st->shorten) {
        if (((st->cpsr >> 5) & 1) == rec->thumb) { st->resume = 0; return 0; }
        st->resume = rec + 1;                                  /* the rest of the block is the interpreter's */
        j->stay_interp = 1;
    }
    JPROF(st->arm7, r ? JP_RES_SYS : JP_RES_FALL);
    return JX_RESUME;
}

/* msr cpsr_c (stub_msrc; stage 2): jit_sys's MSR case for the control byte alone, the record translated (its cycles
 * are the block's): the registers were spilled by the stub and are reloaded after, so a mode change is fine.
 * 0 = on in the block, else JX_RESUME with the state set as the fallback would set it. */
int jit_c_msr(interp_cpu_t *st, uint32_t v)
{
    struct jit_cpu *j = st->jit;
    uint32_t c, lim0 = st->jit_lim, gen = j->gen;
    const struct jit_sitec *s = jit_sync_site(st, &c);
    const interp_rec_t *x = s->rec;
    uint32_t cpsr = st->cpsr, isz = x->thumb ? 2u : 4u;
    *st->noods_cpsr = cpsr;                                    /* JSYNC */
    *st->gcycles = c;
    st->next_pc = x->pc + isz;
    uint32_t mk = (cpsr & 0x1F) == 0x10 ? 0xE0u : 0xFFu;
    interp_set_cpsr(st, (cpsr & ~mk) | (v & mk), 0);
    JPROF(st->arm7, JP_SYS);
    JPROF_KEY(JPT_SYS, (uint32_t) st->arm7 << 31 | (uint32_t) OP_MSR << 20 | (x->word & 0x000FFFFFu));
    if (j->gen == gen && j->epoch_seen != *st->epoch) jit_epoch(j);
    if (__builtin_expect(((st->cpsr >> 5) & 1) == x->thumb && !st->refetch && !st->snap_n && !st->hit && !st->shorten &&
                         j->gen == gen, 1)) {
        uint32_t l = MIN2(st->dl, *st->ev);                    /* on in the block (an interrupt check may have moved the
                                                                * next event: seen at the next check point) */
        st->jit_budget += (int32_t) (l - lim0);
        st->jit_lim = l;
        return 0;
    }
    st->c = c + (jit_rec_cycles(st, x) << st->arm7);           /* leaving, as jit_c_fallback leaves after a C case */
    jit_rederive(st, st->c);
    st->resume = 0;
    if (((st->cpsr >> 5) & 1) != x->thumb && !st->refetch && !st->snap_n && !st->hit && !st->shorten && j->gen == gen) {
        st->resume = x + 1;                                    /* the rest of the block is the interpreter's */
        j->stay_interp = 1;
    }
    return JX_RESUME;
}

/* ---------------------------------------------------------------- the dispatcher ---------------------------- */
static inline int jit_check(const interp_cpu_t *st) { return st->c >= st->dl || st->c >= *st->ev; }

static void jit_interp_one(interp_cpu_t *st)
{
    if (st->arm7) interp_run7(st, st->c, 0); else interp_run9(st, st->c, 0);
    st->jit->s.interp_recs++;
}

#if !JIT_NATIVE
/* the PC build's stand-in for translated code: the block's records through the interpreter, one per call */
#ifdef CPUPROF_TRACE
void cpuprof_trace(int t, int m, uint32_t a, uint32_t b, uint32_t c, uint32_t n);   /* interp_glue.cpp (lane cpuprof) */
static uint32_t jit_pc_exec_(struct jit_cpu *j, interp_cpu_t *st, interp_blk_t *b, uint32_t count);
static uint32_t jit_pc_exec(struct jit_cpu *j, interp_cpu_t *st, interp_blk_t *b, uint32_t count)
{
    uint32_t key = b->key, sp = st->r[13], lr = st->r[14], m = (uint32_t) st->arm7 << 7 | (st->cpsr & 0x1F), n0 = st->insns;
    uint32_t r = jit_pc_exec_(j, st, b, count);
    cpuprof_trace('B', (int) m, key, sp, lr, st->insns - n0);
    return r;
}
#define jit_pc_exec jit_pc_exec_
#endif
/* The ARM7 SND HLE's shadow gate (PC builds; src/noods/core/hle/snd_shadow.cpp): the block at this ARM7 address
 * (SND_SeqMain's entry) calls the hook with r0 */
uint32_t nds_snd_hook_pc;
void (*nds_snd_hook)(uint32_t r0);
static uint32_t jit_pc_exec(struct jit_cpu *j, interp_cpu_t *st, interp_blk_t *b, uint32_t count)
{
    uint32_t gen = j->gen, key = b->key;
    jit_blk_t *jb = &j->blk[b - st->blocks];
    st->resume = b->rec;
    if (__builtin_expect(nds_snd_hook_pc != 0, 0) && st->arm7 && b->pc == nds_snd_hook_pc && nds_snd_hook) nds_snd_hook(st->r[0]);
#ifdef JIT_MEMSIM
    jit_memsim_enter(st, b, count);
#endif
#if JIT_PROF
    if (jit_prof_cnt[st->arm7]) jit_prof_cnt[st->arm7][b - st->blocks]++;
#endif
    for (;;) {
        /* the dynamic coverage (this build counts what the ARM build would run as a fallback), and the C cases of
         * the system records run here as they do there */
        const interp_rec_t *q = st->resume;
        int sys = 0;
        if (q >= b->rec && q < b->rec + count) {
            j->s.exec_recs++;
#ifdef JIT_MEMSIM
            if (j->gen == gen && b->key == key) jit_memsim_rec(st, b, q);
#endif
            if (!jit_rec_native(st, b, (uint32_t) (q - b->rec))) {
                uint32_t op = q->op == OP_COND || q->op == OP_SETPC ? q->op2 : q->op;
                sys = jit_sys(st, q, st->c);
                if (sys) j->s.helpers++;
                else { j->s.exec_fallbacks++; if (op < 512) j->s.opdyn[op]++; }
            }
        }
        if (sys) {
            st->resume = sys == 1 ? q + 1 : 0;
            if (sys == 1 && ((st->cpsr >> 5) & 1) != q->thumb && !st->refetch && !st->snap_n && !st->hit && !st->shorten) {
                j->stay_interp = 1;
                return JX_RESUME;
            }
            if (sys == 2) return JX_RESUME;
        } else if (st->arm7) interp_run7(st, st->c, 0); else interp_run9(st, st->c, 0);
#ifdef JIT_MEMSIM
        jit_memsim_after(st);
#endif
        if (j->gen != gen || st->hit || st->shorten || st->refetch || st->snap_n) return JX_RESUME;
        const interp_rec_t *r = st->resume;
        if (!r || r < b->rec || r >= b->rec + count) break;
    }
    /* which direct exit was that? (so that linking runs on this build too) */
    if (jb->code && !jb->dead && b->key == key) {
        jit_exit_t *e = (jit_exit_t *) (void *) &j->meta[jb->meta + 2u * jb->nsites];
        uint32_t t = st->next_pc | ((st->cpsr >> 5) & 1);
        for (uint32_t i = 0; i < jb->nexits; i++)
            if (e[i].target == t && !(e[i].flags & JE_LINKED)) {
                j->link_site = jb->code + e[i].off; j->link_target = t; j->link_flags = e[i].flags;
                break;
            }
    }
    st->resume = 0;
    return JX_RESUME;
}
#endif

/* an indirect branch that missed the lookaside: pc and T from the raw value as the interpreter's handler does
 * (noinline, noclone: jit-dense2's constant kind at jit_step_post's call made GCC copy it in, +148 B in the stretch) */
static __attribute__((noinline, noclone)) void jit_indirect(interp_cpu_t *st, uint32_t v, uint32_t kind)
{
    uint32_t cpsr = st->cpsr, th = (cpsr >> 5) & 1, was = th;
    if (kind == JI_BX) th = v & 1;
    else if (kind == JI_LOAD9) th |= v & 1;
    if (th != was) {
        cpsr = (cpsr & ~TF) | th << 5;
        st->cpsr = cpsr;
        *st->noods_cpsr = cpsr;
        st->jit->s.indirect_tflip++;
    }
    st->next_pc = v & (th ? ~1u : ~3u);
    st->jit->la_pending = th == was || (nds_jit_x & JX3_LAFLIP);   /* (step 8: a T change gets a flip entry) */
    st->jit->la_raw = v;
    st->jit->la_srct = was;
}

/* one turn of the dispatcher: the block at next_pc found (decoded, compiled), linked to the exit that led here,
 * run. Returns 1 when the slice is over (st->hit or st->shorten set). */
static int jit_step_post(interp_cpu_t *st, uint32_t reason);
#if JIT_PROF
static int jit_prof_end;      /* why the slice ended (JP_END_*) */
#define JPROF_END(k) (jit_prof_end = (k))
#else
#define JPROF_END(k) ((void) 0)
#endif
/* ---------------------------------------------------------------- the hot zone (stage 6) ------------------- */
/* What the I-cache misses most: on NSMB's cutscene 76% of the ARM9 arena's misses are in the blocks of the game's ITCM
 * code (its interrupt and geometry-FIFO path), run 130-420 times a frame and fetched again every time; the 8 KB of
 * blocks with the most misses per byte hold 41% of them (Platinum: 67%). The zone [zone_base, zone_end) after the stubs'
 * copy, inside the pages the on-chip SRAM mover is given (jit_sram_regions), holds the blocks with the most dispatcher
 * entries per byte of a count (their stand-in for misses per byte: ~37% at 8 KB on the cutscene against 41% ideal),
 * whether the mover is on or not (with it on those lines fill at 29 cycles instead of 118).
 * A count (jit_heat_start .. jit_heat_end, two frames): every link undone (jit_unlink_all) and none made, no lookaside
 * entries, no driver resume, no IRQ entry cache, the C driver: so every block entry goes through jit_step, which counts
 * it (jb->heat). Before it the zone's blocks are killed (they run from the arena until the count's end) and every stale
 * copy forwarded into the zone is pointed at the dispatcher again, so nothing leads into the zone. At its end the best
 * blocks by entries per byte (ties: the lower key) are recompiled into the zone, each old copy killed (its entries lead
 * to the dispatcher, which finds the zone's copy). Counts: nds_jit_heat_first frames after an attach or a flush, then
 * eligible after gaps of 480, 960, ... up to nds_jit_heat_maxgap frames. A stable sample defers the next decision
 * by 60 frames without increasing the gap. Each CPU's sample is the 60 frames before its own decision, without the
 * other CPU's counts in it (boot-heat: jit_int.h jit_heat_poll / jit_heat_hold); a count that leaves the zone under
 * a quarter full earns one refresh once the CPU has grown by 128 blocks and links (jit_heat_refresh). Two counts are
 * 60 frames apart or more (a flush right after a
 * count too); a block is promoted at most once a count, so at most once a second of emulated time. Exact: links,
 * the lookaside, the driver's resume and the IRQ cache are shortcuts the dispatcher's own path matches (lockstep and
 * identity check it); the choice depends only on the emulation (deterministic). */
static void jit_kill_copy(struct jit_cpu *j, uint32_t p, uint32_t len)   /* jit_kill for a copy that is not jb's */
{
    for (uint32_t k = 0; k < j->nthk; k++)
        if (j->thk[k].site - p < len) jit_thunk_undo(j, &j->thk[k]);
    jit_patch(j, p + JB_CHECKED, jit_enc_b(14, 1, p + JB_CHECKED, j->stub[JS_INVAL_C]));
    jit_patch(j, p + JB_BODY, jit_enc_b(14, 1, p + JB_BODY, j->stub[JS_INVAL_U]));
}
static void jit_unlink_all(struct jit_cpu *j)   /* every live block's linked exits back to stub_exit_direct */
{
    for (uint32_t kk = 0; kk < jit_order_n(j); kk++) {
        uint32_t k = jit_order_idx(j, kk);
        jit_blk_t *jb = &j->blk[j->order_bi[k]];
        if (jb->code != j->order_code[k] || jb->dead || !jb->nexits) continue;
        jit_exit_t *e = (jit_exit_t *) (void *) &j->meta[jb->meta + 2u * jb->nsites];
        for (uint32_t i = 0; i < jb->nexits; i++) {
            if (!(e[i].flags & JE_LINKED)) continue;
            uint32_t at = jb->code + e[i].off - 4u;
            jit_patch(j, at, jit_enc_b(e[i].flags >> JE_COND_SHIFT, 1, at, j->stub[JS_EXIT_DIRECT]));
            e[i].flags = (uint16_t) (e[i].flags & ~JE_LINKED);
            j->s.unlinked++;
        }
    }
}
#ifndef _TINSPIRE
/* integ/r2: the frames of each CPU's first counts, printed in its stats line ("count-frames"): how the boot-heat
 * counts fall (a storm of recounts, an endless refresh) shows there without a profile. Not in the calculator's build. */
static struct { const struct jit_cpu *j; uint32_t n, f[12]; } g_heat_log[2];
static void jit_heat_log(const struct jit_cpu *j, uint32_t f)
{
    for (int i = 0; i < 2; i++) {
        if (g_heat_log[i].j && g_heat_log[i].j != j) continue;
        g_heat_log[i].j = j;
        if (g_heat_log[i].n < 12u) g_heat_log[i].f[g_heat_log[i].n] = f;
        g_heat_log[i].n++;
        return;
    }
}
#endif
/* A count's start, before the count (and zone14's lending, either way): nothing of this CPU's leads into its zone
 * (both segments while it holds lent pages) any more, its memory may be reused. Links undone; the zone's blocks killed
 * and left dead = 2 (recompiled outside it at their next entry); every stale copy forwarded into the zone pointed at
 * stub_inval_* again; the site cache, the lookaside, jit_resume, the IRQ entry cache and the dispatcher's pending
 * link / forward / lookaside dropped. keys: the promoted keys go too (a count; zone14's lending of the ARM7's pages);
 * 0 = they stay (zone14's return of the lent pages: the ARM9's refill its own segment as they come back). At the top
 * level only (no block runs: jit_heat_tick, jit_heat_can). */
static void jit_zone_empty(struct jit_cpu *j, int keys)
{
    interp_cpu_t *st = j->st;
    jit_unlink_all(j);
    for (uint32_t kk = 0; kk < j->nzorder; kk++) {   /* the zone's blocks dead (dead = 2: recompiled at their next entry) */
        uint32_t k = j->maxblocks - 1 - kk;
        jit_blk_t *jb = &j->blk[j->order_bi[k]];
        if (jb->code != j->order_code[k] || jb->dead) continue;
        jit_kill_copy(j, jb->code, jb->len);
        jb->dead = 2;
        jb->zone = 0;
    }
    for (uint32_t k = 0; k < j->norder; k++) {   /* a stale copy forwarded into the zone (jit_step's fwd_site) */
        uint32_t p = j->order_code[k], w = *jit_ptr(j, p + JB_CHECKED);
        const jit_blk_t *jb = &j->blk[j->order_bi[k]];
        if ((jb->code == p && !jb->dead) || (w & 0x0F000000u) != 0x0A000000u) continue;
        uint32_t to = p + JB_CHECKED + 8u + (uint32_t) ((int32_t) (w << 8) >> 6);
        if (to - j->zone_base >= j->zone_end - j->zone_base && to - j->zone2_base >= j->zone2_end - j->zone2_base) continue;
        jit_patch(j, p + JB_CHECKED, jit_enc_b(14, 1, p + JB_CHECKED, j->stub[JS_INVAL_C]));
        jit_patch(j, p + JB_BODY, jit_enc_b(14, 1, p + JB_BODY, j->stub[JS_INVAL_U]));
    }
    j->zone_used = j->nzorder = 0;
    j->zone2_used = j->zfill = 0;
    if (keys) {
        memset(j->zkeys, 0xFF, sizeof j->zkeys);
        j->nzkeys = 0;
    }
    memset(j->sc, 0, sizeof j->sc);   /* (return addresses in the zone name other code after the count) */
    jit_thk_compact(j);
    jit_la_clear(st);
    st->jit_resume = 0;
    st->jit_irqc = 0;
    j->link_site = j->fwd_site = 0;
    j->la_pending = 0;
}
static void jit_heat_start(struct jit_cpu *j, uint32_t f)
{
    jit_zone_empty(j, 1);
    for (uint32_t bi = 0; bi < j->maxblocks; bi++) j->blk[bi].heat = 0;
    j->heat_n = 0;   /* (cpu-census: the visits' history restarts, jit_heat_visit) */
    j->heat_on = 1;
    j->heat_stop = f + 2u;     /* 2-frame count covers both halves of a 30 Hz game's cadence */
    j->s.heat_counts++;
#ifndef _TINSPIRE
    jit_heat_log(j, f);
#endif
    jit_heat_hold(jit_heat_other(j));   /* (boot-heat: the other CPU's sample skips this count's C-driver frames) */
}
/* zone14: a compile into the hot zone (a count's promotion: len = its arena copy's bytes, res / res2 = the thunk
 * headroom of each segment, checked as jit_heat_end always has; a refill: len 0, the room as it is). One segment (the
 * CPU's own): as before. Two (the ARM9 while it holds the ARM7's lent pages): the lower one first; once a block went into
 * the higher one the lower one is closed until the zone empties (zfill), so the zone's order entries stay one list in
 * address order (jit_block_at, jit_block_at_lent). */
static __attribute__((noinline)) int jit_zone_compile(struct jit_cpu *j, interp_blk_t *b, uint32_t len, uint32_t res,
                                                      uint32_t res2)
{
    if (j->zone2_end == j->zone2_base)
        return !(len && len > (j->zone_end - j->zone_base - res) - j->zone_used) && jit_compile(j, b, 1);
    int lent_low = j->zone2_base < j->zone_base;
    for (uint32_t pass = j->zfill; pass < 2u; pass++) {
        int seg = (pass == 0u) == lent_low ? 2 : 1;
        uint32_t room = seg == 2 ? j->zone2_end - j->zone2_base - res2 : j->zone_end - j->zone_base - res;
        if (len && len > room - (seg == 2 ? j->zone2_used : j->zone_used)) continue;
        if (!jit_compile(j, b, seg)) continue;
        j->zfill = pass;
        return 1;
    }
    return 0;
}
/* zone14: the most blocks a count ranks: JIT_HEAT_TOP for a zone of its own, JIT_HEAT_TOP_MAX while it holds lent
 * pages (measured on Platinum's walk: 512 ranked filled 42,188 of 49,344 bytes, 768 promoted 569 blocks into 47,768;
 * FINDINGS "zone14"); headless jitheattop=N (1 .. JIT_HEAT_TOP_MAX) sets it for both. Above JIT_HEAT_TOP the ranking is kept in
 * g_heat_top (jit_cpu's union holds JIT_HEAT_TOP entries, and no field of jit_cpu moves) */
uint32_t nds_jit_heat_top;
uint32_t nds_jit_heat_lines = 1;   /* headless jitheatlines=0|1 (jit_int.h jit_heat_score) */
static uint32_t g_heat_top[2 * JIT_HEAT_TOP_MAX];
static void jit_heat_end(struct jit_cpu *j, uint32_t f)
{
    interp_cpu_t *st = j->st;
    uint32_t cap = !nds_jit_heat_top ? (j->zone2_end != j->zone2_base ? JIT_HEAT_TOP_MAX : JIT_HEAT_TOP) :
                   nds_jit_heat_top > JIT_HEAT_TOP_MAX ? JIT_HEAT_TOP_MAX : nds_jit_heat_top;
    uint32_t *top = cap > JIT_HEAT_TOP ? g_heat_top : j->heat_top, nt = 0, room = j->zone_end - j->zone_base;
    /* Step 9A: reserve headroom at the top of the SRAM hot zone for promoted blocks' I/O thunks */
    uint32_t thk_res = room >= 16384u ? 2048u : room >= 8192u ? 1024u : 0u;
    uint32_t blk_room = room - thk_res;
    /* zone14: the lent segment's, the same way */
    uint32_t room2 = j->zone2_end - j->zone2_base, thk_res2 = room2 >= 16384u ? 2048u : room2 >= 8192u ? 1024u : 0u;
    uint32_t blk_max = room2 - thk_res2 > blk_room ? room2 - thk_res2 : blk_room;
    uint32_t refresh = j->heat_sparse == 2u;   /* (read before the ranking reuses the union) */
    struct jit_cpu *o = jit_heat_other(j);
    j->heat_on = 0;
    for (uint32_t k = 0; k < j->norder; k++) {   /* the best cap (JIT_HEAT_TOP) by entries per byte, then the lower key */
        const jit_blk_t *jb = &j->blk[j->order_bi[k]];
        if (jb->code != j->order_code[k] || jb->dead || !jb->heat || jb->len > blk_max) continue;
        jit_rank_push(top, &nt, cap, jit_heat_score(jb->heat, jb->code, jb->len, nds_jit_heat_lines), k, j->order_bi, st->blocks);   /* (integ/r3: a
                                                                                       * bounded heap, jit_int.h) */
    }
    jit_rank_finish(top, nt, j->order_bi, st->blocks);
    /* (review-jit6-hw note: the zone's pages may be on the on-chip SRAM already, mapped before these writes; the mover's
     * copy-back at unmap (sram.c map_off) relies on every write to them going through jit_write_code / jit_patch, which
     * clean the D-cache for the range: jit_compile here and for a refill, jit_kill_copy, jit_unlink_all, the forward
     * re-kill in jit_heat_start. A write that bypasses them would leave a dirty line the copy-back misses) */
    for (uint32_t i = 0; i < nt; i++) {
        uint32_t bi = top[2 * i + 1];
        jit_blk_t *jb = &j->blk[bi];
        uint32_t old = jb->code, len = jb->len;
        if (!jit_zone_compile(j, &st->blocks[bi], len, thk_res, thk_res2)) continue;
        jit_kill_copy(j, old, len);
        j->s.promoted++;
        j->s.promoted_bytes += jb->len;
        if (j->nzkeys < (nt > JIT_HEAT_TOP ? JIT_ZKEYS * 3u / 4u : JIT_ZKEYS / 2u)) {   /* (zone14: more keys when more ranked) */
            uint32_t key = st->blocks[bi].key;
            j->zkeys[jit_zkey_slot(j, key)] = key;
            j->nzkeys++;
        }
    }
    st->jit_resume = 0;
    st->jit_irqc = 0;
    j->link_site = j->fwd_site = 0;
    j->la_pending = 0;
    jit_heat_window(j, f);
    j->heat_held = o && o->heat_on;
    j->heat_sparse = !refresh && j->zone_used + j->zone2_used < (room + room2) / 4u;
    j->heat_order = j->norder;
    j->heat_links = (uint32_t) j->s.links;
    jit_heat_release(o);
    j->heat_last = f;
    j->heat_ended = 1;
    if (!nds_jit_heat_maxgap) { j->heat_done = 1; return; }
    j->heat_gap = j->heat_gap ? MIN2(2u * j->heat_gap, nds_jit_heat_maxgap) : MIN2(480u, nds_jit_heat_maxgap);
    if (j->heat_gap < 60u) j->heat_gap = 60u;
    j->heat_next = f + j->heat_gap;
}
/* at a driver entry (the top level: no block is running) once the frame x->cpu[0].jit->heat_due has come or while a
 * count is on: a count started or ended; 1 = one is on (the C driver then runs the slices, so that every entry is the
 * dispatcher's). Counts only while the zone's pages fill from the on-chip SRAM (the mover maps the arena: measured with
 * it off, the counts' relinks and refills cost more than the zone's packing gives: DEVNOTES stage 6), or under the
 * plugin's model (jitzonefast=1), or when asked (jitheat=..,..,1). Cold: jit_drv_asm checks the frame alone. */
static __attribute__((noinline)) int jit_heat_tick(interp_ctx_t *x, uint32_t f)
{
    int on = 0;
    uint32_t due = f + 60u;
    for (int c = 0; c < 2; c++) {
        struct jit_cpu *j = x->cpu[c].jit;
        if (!j || !j->heat_can || j->flush_pending) continue;
        if (j->heat_on) { if ((int32_t) (f - j->heat_stop) >= 0) jit_heat_end(j, f); }
        else if (!j->heat_done && jit_heat_poll(j, f, nds_jit_heat_maxgap)) jit_heat_start(j, f);
        on |= j->heat_on;
        uint32_t d = j->heat_on ? j->heat_stop : j->heat_done ? f + 60u : jit_heat_due_of(j);
        if ((int32_t) (d - due) < 0) due = d;
    }
    x->cpu[0].jit->heat_due = due;
    return on;
}
/* review-jit6-hw finding 1: per CPU, whether it may count: its zone's first page is one the mover moved (the mover is
 * asked per page: sram.c sram_arena_page_on; level 1 maps the ARM9 arena's pages alone), or the plugin's model marks the
 * zone (jitzonefast=1), or counts were asked for (jitheat=..,..,1). At the first driver entry after the attach (the
 * mover maps after blk_attach, at nds_core_open and at a reset, which attaches again) and, review-sram1 N4, at the first
 * after any change of the mover's mappings (sram_map_gen: a state save or load takes level 2's dynamic mapping down and
 * makes it again, which may be refused; level 2 refused for level 1; a region that found no slot): a CPU whose zone is
 * no longer moved stops counting, a count that is on ends there (its promotions are right, only no faster), and one
 * whose zone is moved again counts again on its schedule. A zone moved in part (level 2 refused: level 1's 2 of the 10
 * pages) still counts, as at level 1: the hottest blocks go into its first pages. */
/* ---------------------------------------------------------------- lent zone pages (zone14) ---------------- */
/* While the audible sound HLE answers (snd_hle.cpp: SndHle::engage, a version-14 / legacy version-12 state's trailer), the ARM7 runs ~219
 * guest instructions a frame and its zone holds little. Its zone's bytes (the ARM7 arena's first pages after its stubs'
 * copy, if it has one: on the on-chip SRAM at level 2) then become the ARM9 zone's second segment; at a handoff to the
 * real driver, a version-13 (or legacy version-11) state, the HLE's disable (a reset) or the key off they go back.
 * The SRAM mapping is not touched: nothing here writes a page table, a TLB entry or the SRAM, nor calls the mover; the
 * mover is given the same regions (jit_sram_regions reads zone_mapped, which nothing here changes) and maps the same
 * pages at the same opens. Only which CPU's blocks the already-mapped bytes hold changes, and only in the ways a count
 * already changes them: blocks compiled there through jit_compile / jit_write_code, killed through jit_patch.
 * The HLE records its wish (jit_zone_lend: lend_want and a stale heat_known); the change is made by jit_heat_can at the
 * next driver entry (the top level, between slices: no translated code is running), only while neither CPU counts and
 * no flush is pending (else again at the next entry), by the count's own teardown (jit_zone_empty) of the CPU that
 * gives the bytes up: afterwards nothing of its own leads into them (links, forwards, the site cache, the lookaside,
 * jit_resume, the IRQ entry cache), as at a count's start, after which the same memory holds other blocks. */
int nds_jit_lend = 1;   /* headless jitlend=0: never lent (the 10/4 split as before, for A/B in one binary) */
/* every page of [lo, hi) fills from the on-chip SRAM (or the plugin's model is told the zones do, or counts were asked
 * for in normal memory): what jit_heat_can asks of a zone's first page, asked of each */
#if JIT_NATIVE
static int jit_zone_moved(uint32_t lo, uint32_t hi)
{
    if (hi <= lo) return 0;
    if (nds_jit_zone_model || nds_jit_heat_always) return 1;
    for (uint32_t va = lo & ~0xFFFu; va < hi; va += 4096u)
        if (!sram_arena_page_on(va)) return 0;
    return 1;
}
#endif
/* whether the ARM7's zone may be lent now: counts on, the ARM9's zone moved (as its heat_can), every page of the ARM7's
 * zone moved, and every byte of it within a branch's reach of the ARM9's stubs' copy both ways (the ARM9's blocks there
 * call them; jit_kill's check) */
static int jit_lend_can(interp_ctx_t *x)
{
#if JIT_NATIVE
    const struct jit_cpu *j9 = x->cpu[0].jit, *j7 = x->cpu[1].jit;
    uint32_t lo = j7->zone_base, hi = j7->lent ? j7->zone_base + j7->lent : j7->zone_end;
    uint32_t s_lo = j9->arena_base, s_hi = j9->arena_base + jit_stub_area();
    if (!nds_jit_lend || !nds_jit_heat_first || j9->zone_end == j9->zone_base || hi <= lo) return 0;
    if (!jit_zone_moved(j9->zone_base, j9->zone_base + 1u) || !jit_zone_moved(lo, hi)) return 0;
    return jit_b_reach(lo, s_lo) && jit_b_reach(lo, s_hi - 4u) && jit_b_reach(hi - 4u, s_lo) && jit_b_reach(hi - 4u, s_hi - 4u) &&
           jit_b_reach(s_lo, lo) && jit_b_reach(s_hi - 4u, hi - 4u);
#else
    (void) x;
    return 0;   /* (the PC build: its arenas' stand-in addresses are 128 MB apart, out of a branch's reach) */
#endif
}
/* the lending made or undone as wished; 1 = not now (a count on or a flush pending): again at the next driver entry */
static int jit_lend_apply(interp_ctx_t *x)
{
    struct jit_cpu *j9 = x->cpu[0].jit, *j7 = x->cpu[1].jit;
    int lent = j7->lent != 0, want = j9->lend_want && jit_lend_can(x);
    if (want == lent) return 0;
    if (j9->heat_on || j7->heat_on || j9->flush_pending || j7->flush_pending) return 1;
    if (want) {
        jit_zone_empty(j7, 1);   /* (the ARM7's zone: nothing of its own leads there any more; its keys go) */
        j7->lent = j7->zone_end - j7->zone_base;
        j9->zone2_base = j7->zone_base;
        j9->zone2_end = j7->zone_end;
        j9->zone2_used = 0;
        j7->zone_end = j7->zone_base;   /* (its zone empty: it neither counts nor refills nor puts a thunk there) */
        /* (the lower segment fills first: a lent segment below the ARM9's own, which holds blocks already, waits for the
         * zone's next emptying, a count or a flush) */
        /* (no count is scheduled: the ARM9's counts fall where they fall without the lending, so its dispatcher entries
         * stay those of the 10 / 4 split; a segment lent after a count waits for the next one, at most
         * nds_jit_heat_maxgap frames on) */
        j9->zfill = j9->nzorder && j9->zone2_base < j9->zone_base;
        j9->lends++;
    } else {
        jit_zone_empty(j9, 0);   /* (both segments: nothing of the ARM9's leads there; its keys refill its own) */
        j9->zone2_base = j9->zone2_end = j9->zone2_used = 0;
        j9->zfill = 0;
        j7->zone_end = j7->zone_base + j7->lent;
        j7->lent = 0;
        jit_heat_schedule(j7, jit_frame());   /* (its zone empty, no keys: a count nds_jit_heat_first frames on, as after a
                                               * flush) */
        j9->unlends++;
    }
    return 0;
}
#ifndef _TINSPIRE
/* cpu-stubs P4 (jit_determinism): the first-level lookaside of both CPUs emptied, the second level kept, so the next
 * misses find their targets there (a test of stub_ind_walk's second level; between slices, as nds_core_test_la_drop
 * calls it from the frame's end: no stub is inside a probe) */
void jit_test_la_drop(void *ctx)
{
    interp_ctx_t *x = (interp_ctx_t *) ctx;
    for (int c = 0; x && x->jit && c < 2; c++) {
        interp_cpu_t *st = &x->cpu[c];
        if (!st->jit) continue;
        uint32_t miss = st->jit->stub[JS_IND_EMPTY];
        for (int i = 0; i < JIT_LA0_N; i++) st->jit_la0[2 * i] = ((uint32_t) i ^ 1u) << 2;
        for (int i = 0; i < JIT_LA_N; i++) { st->jit_la[2 * i] = 0; st->jit_la[2 * i + 1] = miss; }
    }
}
#endif
/* the audible sound HLE's wish (snd_hle.cpp sndHleZone): 1 while it answers. Recorded only; jit_heat_can at the next
 * driver entry (cpu 0's heat_known made stale) does it */
void jit_zone_lend(void *ctx, int want)
{
    interp_ctx_t *x = (interp_ctx_t *) ctx;
    struct jit_cpu *j9 = x && x->jit ? x->cpu[0].jit : 0;
    if (!j9 || j9->lend_want == (want != 0)) return;
    j9->lend_want = want != 0;
    j9->heat_known = sram_map_gen;   /* (!= sram_map_gen + 1: jit_drv_asm calls jit_heat_can) */
}
static __attribute__((noinline)) void jit_heat_can(interp_ctx_t *x)
{
    int again = jit_lend_apply(x);   /* (zone14: first, it changes the ARM7's zone) */
    for (int c = 0; c < 2; c++) {
        struct jit_cpu *j = x->cpu[c].jit;
        j->heat_can = nds_jit_heat_first && j->zone_end > j->zone_base &&
                      (nds_jit_zone_model || nds_jit_heat_always || sram_arena_page_on(j->zone_base));
        if (!j->heat_can && j->heat_on && !j->flush_pending) jit_heat_end(j, jit_frame());
    }
    x->cpu[0].jit->heat_known = again ? sram_map_gen : sram_map_gen + 1u;
}
/* tests: a count started (start 1) or ended with its promotions (start 0) on this CPU now */
void jit_test_heat(interp_cpu_t *st, int start)
{
    struct jit_cpu *j = st->jit;
    if (!j || j->zone_end == j->zone_base || j->flush_pending) return;
    if (start && !j->heat_on) jit_heat_start(j, jit_frame());
    else if (!start && j->heat_on) jit_heat_end(j, jit_frame());
}

#ifndef _TINSPIRE
/* zone14 (tests): what the next driver entry does about the lent zone pages, now (the caller is at the top level);
 * out[8]: the ARM9's lent segment base, end, used; the ARM7's zone base, end, bytes lent; lends, unlends. 1 = lent */
int jit_test_lend(interp_ctx_t *x, uint32_t *out)
{
    jit_heat_can(x);
    struct jit_cpu *j9 = x->cpu[0].jit, *j7 = x->cpu[1].jit;
    if (out) {
        out[0] = j9->zone2_base; out[1] = j9->zone2_end; out[2] = j9->zone2_used;
        out[3] = j7->zone_base; out[4] = j7->zone_end; out[5] = j7->lent; out[6] = j9->lends; out[7] = j9->unlends;
    }
    return j7->lent != 0;
}
/* Tests can temporarily limit the remaining space without moving the arena or its mappings. */
uint32_t jit_test_zone_room(interp_cpu_t *st, uint32_t bytes)
{
    struct jit_cpu *j = st->jit;
    uint32_t tail = j->zone_base + j->zone_used;
    uint32_t old = j->zone_end - tail;
    j->zone_end = tail + bytes;
    return old;
}
#endif

/* cpu-census, integ/r6: a counted entry by visits, out of jit_step's line (counts are two frames now and then) */
static __attribute__((noinline)) void jit_heat_visit_c(struct jit_cpu *j, jit_blk_t *jb, uint32_t d)
{
    jit_heat_visit(j, jb, (uint32_t) (jb - j->blk), d);
}

#ifdef CPUPROF_TRACE
#undef jit_pc_exec
#endif
static int jit_step(interp_cpu_t *st)
{
    struct jit_cpu *j = st->jit;
    uint32_t code, reason;
    JPROF(st->arm7, JP_STEPS);
    JPROF_END(JP_END_INTERP);
    j->hit_exit = 0;
    if (j->flush_pending) jit_do_flush(j);
    if (j->epoch_seen != *st->epoch) jit_epoch(j);
#if JIT_NATIVE
    /* the slice before ended at a checked entry: its body is where this one starts, unless something intervened
     * (an interrupt or a state load set refetch; an invalidated block's body leads back here by itself) */
    code = st->jit_resume;
    st->jit_resume = 0;
    if (code && !st->refetch && !st->snap_n && !g_sh && !j->heat_on) { j->s.enters++; JPROF(st->arm7, JP_STEP_RESUME); goto enter; }
#endif
    if (j->stay_interp) {   /* T changed inside a block: its remaining records as the interpreter runs them */
        const interp_rec_t *r0 = st->resume;
        if (r0 && !st->refetch && !st->snap_n) {
            jit_interp_one(st);
            JPROF(st->arm7, JP_STEP_STAY);
            if (st->resume != r0 + 1) j->stay_interp = 0;
            if (g_sh) jit_lock_check(st, st->jit_entered);
            return st->hit || st->shorten;
        }
        j->stay_interp = 0;
    }
    /* the interpreter's batch entry (interp_run.h IPL(entry), interp_resume): snapshots of NooDS's pipeline and
     * uncached code stay with the interpreter */
    if (st->refetch) { st->refetch = 0; st->resume = 0; }
    uint32_t thumb = (st->cpsr >> 5) & 1, entered = st->next_pc | thumb;
    st->jit_entered = entered;
    const interp_rec_t *r = st->resume;
    interp_blk_t *b = 0;
    if (!st->snap_n && !(r && r >= st->tmp && r < st->tmp + 4 && r->op != OP_END)) {
        st->resume = 0;
        b = interp_jit_find(st, st->next_pc, thumb);
        if (j->flush_pending) jit_do_flush(j);
    }
    if (!b) {
        j->link_site = j->fwd_site = 0;
        j->la_pending = 0;
#if defined(CPUPROF_TRACE) && !JIT_NATIVE
        cpuprof_trace('i', (int) ((uint32_t) st->arm7 << 7 | (st->cpsr & 0x1F)), st->next_pc | thumb, st->r[13], st->r[14], 1);
#endif
#if !JIT_NATIVE
        if (__builtin_expect(nds_snd_hook_pc != 0, 0) && st->arm7 && st->next_pc == nds_snd_hook_pc && nds_snd_hook) nds_snd_hook(st->r[0]);
#endif
        jit_interp_one(st);
        JPROF(st->arm7, JP_STEP_INTERP);
        if (g_sh) jit_lock_check(st, entered);
        return st->hit || st->shorten;
    }
    jit_blk_t *jb = &j->blk[b - st->blocks];
    if (!jb->code || jb->dead) {
        if (jb->dead == 1) jit_fatal(st, "a valid block with dead code", b->pc);
        JPROF(st->arm7, JP_STEP_COMPILE);
        if (j->nzkeys && !j->heat_on && j->zkeys[jit_zkey_slot(j, b->key)] == b->key && jit_zone_compile(j, b, 0, 0, 0))
            j->s.zone_refills++;   /* (stage 6: a block the last count promoted, after a flush or an invalidation) */
        else if (!jit_compile(j, b, 0)) {
            jit_do_flush(j);
            if (!jit_compile(j, b, 0)) jit_fatal(st, "no room for a block in an empty arena", b->pc);
        }
    }
    code = jb->code;
    if (j->heat_on) {
        uint32_t d = nds_jit_heat_visit;
        if (!d) {
            if (jb->heat != 0xFFFFu) jb->heat++;
        } else jit_heat_visit_c(j, jb, d);   /* cpu-census: a visit, not an entry */
    } else {
        /* Linked execution stays untouched. Nonzero heat identifies the last count's
         * working set, including blocks that did not fit. Flushes clear block heat. */
        j->heat_sample[jb->heat != 0]++;
    }
    if (j->link_site) {                                      /* the direct exit that led here */
        jit_exit_t *e = nds_jit_link && !g_sh && !j->heat_on && j->link_target == b->key ? jit_exit_at(j, j->link_site) : 0;   /* (lockstep: block by block) */
        uint32_t at = j->link_site - 4, to = code + (e && (e->flags & JE_CHECK) ? JB_CHECKED : JB_BODY);
        if (e && !(e->flags & JE_LINKED) && jit_b_reach(at, to)) {   /* (out of reach: stays unlinked) */
            jit_patch(j, at, jit_enc_b(e->flags >> JE_COND_SHIFT, 0, at, to));
            e->flags |= JE_LINKED;
            j->s.links++;
        }
        j->link_site = 0;
    }
    if (j->fwd_site) {                                       /* the dead block that led here: its entries go on */
        uint32_t p = j->fwd_site - 8;
        if (p != code && p - j->arena_base < j->arena_used && *jit_ptr(j, p) == b->key && jit_b_reach(p + JB_CHECKED, code + JB_CHECKED)) {
            jit_patch(j, p + JB_CHECKED, jit_enc_b(14, 0, p + JB_CHECKED, code + JB_CHECKED));
            jit_patch(j, p + JB_BODY, jit_enc_b(14, 0, p + JB_BODY, code + JB_BODY));
            j->s.forwards++;
        }
        j->fwd_site = 0;
    }
    if (j->la_pending) {                                     /* the indirect branch that led here */
        if (nds_jit_lookaside && !g_sh && !j->heat_on && (j->la_raw & ~1u) == st->next_pc && (j->la_raw & 1) == thumb) {
            /* stage 3 step 8: in the source state's table (the stub that probes it indexes by its own state), two ways:
             * the new entry goes to way 0, way 0's to way 1 (the probe tries way 0 first). A branch that changed T
             * (BX / BLX reg, ldr pc and ldm pc on the ARM9: the only kinds that can) gets a flip entry, code | 2:
             * stub_ind_flip changes T as jit_indirect does, then enters */
            uint32_t src = j->la_srct, flip = src != thumb;
            uint32_t *la = jit_la_slot(st, j->la_raw, src);
            la[2] = la[0];
            la[3] = la[1];
            la[0] = j->la_raw;
            la[1] = (code + JB_CHECKED) | (flip ? 2u : 0u);
            if (!flip && (st->jit_lafast & 2)) {   /* cpu-stubs P4: the second level, for the same-state misses */
                uint32_t *p = jit_la2_slot(st, j->la_raw, src);
                p[0] = j->la_raw;
                p[1] = code + JB_CHECKED;
            }
        }
        j->la_pending = 0;
    }
    j->s.enters++;
    JPROF(st->arm7, JP_STEP_ENTER);
    code += JB_BODY;
#if JIT_NATIVE
enter:
    jit_rederive(st, st->c);
    reason = ((uint32_t (*)(interp_cpu_t *, uint32_t, int32_t)) (uintptr_t) j->stub[JS_ENTER])(st, code, st->jit_budget);
    st->c = st->jit_lim - 1 - (uint32_t) st->jit_budget;
#else
    { uint32_t count = b->count; if (nds_jit_max_recs && count > nds_jit_max_recs) count = nds_jit_max_recs;
      reason = jit_pc_exec(j, st, b, count); }
#endif
    return jit_step_post(st, reason);
}

/* what translated code came back with (stub_enter's return), as the dispatcher handles it; 1 = the slice is over */
static int jit_step_post(interp_cpu_t *st, uint32_t reason)
{
    struct jit_cpu *j = st->jit;
    int over = 0;
    switch (reason) {
    case JX_HIT:
        st->next_pc = st->jit_arg & ~1u;
        st->hit = 1;
        j->s.hits++;
        JPROF(st->arm7, JP_X_HIT);
        JPROF_END(JP_END_HIT);
        st->jit_resume = st->jit_site;
        over = 1;
        break;
    case JX_DIRECT: {
        jit_exit_t *e = jit_exit_at(j, st->jit_site);
        if (!e) jit_fatal(st, "no exit at a direct exit's site", st->jit_site);
        st->next_pc = e->target & ~1u;
        j->s.exits_direct++;
        JPROF(st->arm7, JP_X_DIRECT);
        if ((e->flags & JE_CHECK) && jit_check(st)) {
            st->hit = 1; over = 1; JPROF_END(JP_END_DIRECT);
            if (nds_jit_x & JX7_HITLINK) { j->hit_exit = e; j->hit_site = st->jit_site; }   /* (jit_hit_link) */
            break;
        }
        j->link_site = st->jit_site; j->link_target = e->target; j->link_flags = e->flags;
        break;
    }
    case JX_INDIRECT: {
        /* jit-dense2 (JF_NOKIND): not the word after the call site's bl (a D-miss in translated code; with JF_NOKIND
         * there is none): the class is the probe's, which the stubs leave in jit_hflags (jit_stubs.S stub_ind_miss),
         * and every kind is JI_BX's rule here: JI_KEEP's sites set r0's bit 0 to the state they keep (emit_indirect,
         * stub_eret), JI_LOAD9 is ARM state's (ldr pc), where T |= bit 0 is T = bit 0 */
#if JIT_NATIVE
        uint32_t kind = st->jit_hflags & JI_NOCHECK;
#else
        uint32_t kind = 0;
#endif
        jit_indirect(st, st->jit_arg, JI_BX);
        j->s.indirect_miss++;
        JPROF(st->arm7, JP_X_INDIRECT);
#if JIT_PROF
        if (!j->la_pending || ((st->cpsr >> 5) & 1) != j->la_srct) JPROF(st->arm7, (st->jit_arg & ~1u) != st->next_pc ? JP_LA_UNALIGNED : JP_LA_TFLIP);
        else if ((st->jit_arg & ~1u) != st->next_pc) JPROF(st->arm7, JP_LA_UNALIGNED);
        else if (!nds_jit_lookaside) JPROF(st->arm7, JP_LA_OFF);
        else {
            uint32_t sth = j->la_srct, *la = jit_la_slot(st, j->la_raw, sth);
            JPROF(st->arm7, la[2] ? JP_LA_CONFLICT : JP_LA_EMPTY);
        }
#endif
        if (!(kind & JI_NOCHECK) && jit_check(st)) { st->hit = 1; over = 1; j->la_pending = 0; JPROF_END(JP_END_IND); }
        break;
    }
    case JX_INVAL_C:
    case JX_INVAL_U:
        st->next_pc = st->jit_arg & ~1u;
        JPROF(st->arm7, JP_X_INVAL);
        if (reason == JX_INVAL_C && jit_check(st)) { st->hit = 1; over = 1; JPROF_END(JP_END_INVAL); break; }
        j->fwd_site = st->jit_site;
        break;
    default:   /* JX_RESUME: a C helper set everything */
        j->s.resumes++;
        over = st->hit || st->shorten;
        JPROF(st->arm7, JP_X_RESUME);
        JPROF_END(st->shorten ? JP_END_SHORTEN : JP_END_CHIT);
        break;
    }
    if (g_sh) jit_lock_check(st, st->jit_entered);
    return over;
}

/* a CPU's slice: from time c until a check point at or past the deadline st->dl or the next event, or a store
 * that ends it (interp.c: PH_S9 / PH_S7 / PH_SS re-entering until hit or shorten) */
static void jit_slice(interp_cpu_t *st, uint32_t c)
{
    st->c = c;
    if (g_sh) { interp_cpu_t *sh = &g_sh->cpu[st->arm7]; sh->c = c; sh->dl = st->dl; }
    while (!jit_step(st) && !g_lock_failed) { }
#if JIT_PROF
    JPROF(st->arm7, JP_SLICES);
    JPROF_ADD(st->arm7, JP_SLICE_CYC, st->c - c);
    JPROF(st->arm7, (jit_prof_end == JP_END_INTERP && st->shorten) ? JP_END_SHORTEN : jit_prof_end);
#endif
}

/* ---- the assembler slice driver (jit_stubs.S stub_run; DESIGN 2.1 "Interleave") ----
 * It runs jit_run_nds's / jit_run_single's loops itself and starts a slice in translated code when the last one of
 * that CPU stopped at a checked entry (st->jit_resume) and nothing intervened; a slice that ends at a checked entry
 * comes back to it directly. These two do the rest in C, as jit_drv_slice does: a slice from its start, and the rest
 * of a slice whose translated code came back for another reason. Off with jitdrv=0, under lockstep, in JITPROF
 * builds and on the PC build (the C loops below run then). */
int nds_jit_drv = 1;
int nds_jit_memreg = JMR_ALL;
int nds_jit_fmt = JF_ICHK | JF_FWD | JF_SPBLK | JF_BLPFX;   /* jit-dense2: 15, jit-dense's two cuts on; JF_NOKIND off (not
                                                             * kept: DEVNOTES "jit-dense2"); jitfmt=31 */
int nds_jit_sdk = JSDK_ALL;   /* sdk-leaf (jit.h) */
int nds_jit_x = (int) (JX3_IO | JX3_CODE | JX3_MSR | JX3_IOBLK | JX3_SPSR | JX3_LAFLIP | JX3_LAMISS | JX4_TURN | JX4_IRQ |
                      JX4_UBANK | JX4_ERET | JX4_LDMRUN | JX5_HLERET | JX5_IRQ | JX5_IOX | JX6_LIT | JX6_STMDB | JX6_LDMPC | JX_DENSE_EXIT | JX_MATH_SPAN | JX7_HITLINK | JX7_CHAIN | JX7_IRQTASK);
/* a slice that ended in C (a store that ends it, a check point found in C): when the block at next_pc is compiled
 * and nothing is pending for the dispatcher, the next slice can start in its body from the driver too, as
 * jit_step would enter it (the budget is fresh then, so the checked entry would pass) */
static void jit_resume_peek(interp_cpu_t *st)
{
    struct jit_cpu *j = st->jit;
    if (st->jit_resume || st->refetch || st->snap_n || j->stay_interp || j->flush_pending || j->link_site ||
        j->fwd_site || j->la_pending || j->epoch_seen != *st->epoch) return;
    uint32_t thumb = (st->cpsr >> 5) & 1;
    const interp_blk_t *b = interp_jit_peek(st, st->next_pc, thumb);
    if (!b) return;
    const jit_blk_t *jb = &j->blk[b - st->blocks];
    if (jb->code && !jb->dead) st->jit_resume = jb->code + JB_BODY;
}
/* stage 4 step 3: an exception entry or return made in C (interp_hle_irq / interp_exception from the interrupt event,
 * interp_g_finish_hle_irq from the HLE return word) sets refetch as its "next_pc is a jump target" signal for the
 * interpreter's batch. For the JIT that is only a lookup of next_pc, which jit_resume_peek makes too; so when refetch
 * was clear before the call and the call invalidated no block (an invalidation of next_pc's block sets refetch for its
 * own reason), took no snapshot and moved no map, refetch is cleared again: the next slice can start from the driver.
 * Not under lockstep (the shadow interpreter keeps its refetch: the C loops' lookup is the same either way). */
void jit_jump_mark(const interp_cpu_t *st, jit_jump_t *m)
{
    m->inv = st->st.invalidated_blocks;
    m->epoch = *st->epoch;
    m->refetch = st->refetch;
}
static int jit_jump_clean(interp_cpu_t *st, const jit_jump_t *m)
{
    if (g_sh || m->refetch || st->snap_n || st->st.invalidated_blocks != m->inv || *st->epoch != m->epoch || !st->refetch ||
        !(nds_jit_x & JX4_IRQ))
        return 0;
    st->refetch = 0;
    return 1;
}
void jit_irq_entered(interp_cpu_t *st, const jit_jump_t *m)
{
    if (st->jit) JPROF(st->arm7, JP_IRQ_C);
    if (!st->jit || !jit_jump_clean(st, m)) return;
    st->jit_resume = 0;                                   /* (the block the CPU was interrupted in front of) */
#if JIT_NATIVE
    jit_resume_peek(st);
#endif
}
/* stage 5 step 1: an HLE IRQ entry for the JIT's common case in one leaf: interp_hle_irq + i.unhalt(0) + jit_irq_entered
 * with the same writes (BlkGlue::interrupt has checked IME, IE & IF, I clear and the HLE BIOS taking it, and calls
 * unhalt(0) after it, which touches nothing it reads or writes). Taken when nothing of the general path is needed: st->jit_irqok (not
 * under lockstep or the store log, jitx with 256 and 8192: jit_flags_update), refetch clear before (so jit_jump_clean
 * leaves it clear after), the bank not FIQ, and the push's six words and the handler pointer on TLB pages fast for
 * their direction (interp_hle_w32 / interp_hle_r32 take their fast branches there: no slow access, so no TLB fill, no
 * code invalidated, no map moved). interp_set_cpsr's irq_check schedules nothing (the new CPSR has I set). The
 * handler's compiled body for the driver's next slice from a one-entry cache (jit_irqv / jit_irqc, cleared by every
 * flush; a dead block's body leads to the dispatcher, a forwarded one to its new code) or as jit_resume_peek finds it,
 * under the same conditions (no dispatcher work pending, the map epoch the one the blocks were checked at). Every field
 * it reads is on interp_cpu_t's first lines, the banks' lines, or the dispatcher flags' line of struct jit_cpu (the
 * first version read ctx->lockstep_log, *st->epoch and st->blocks beyond the htab, and copied usr[8..12] with memcpy:
 * 3.1K model cycles an entry). 0 = not taken, nothing written. */
int jit_hle_irq_enter(interp_cpu_t *st, uint32_t vaddr)
{
    uint32_t cpsr = st->cpsr, bank = st->bank, mode = cpsr & 0x1Fu;
    if (!st->jit_irqok || st->refetch || bank == 0x11) return 0;
    int swap = mode != 0x12 && bank != 0x12;                  /* interp_set_cpsr: the mode changes, the bank is not IRQ's */
    uint32_t sp = (swap ? st->irq[0] : st->r[13]) - 24;
    if ((sp | vaddr) & 3) return 0;
    uint32_t *h;
    const uint32_t *vp;
    uint32_t dbase = st->dtcm_base, doff = sp - dbase;
    if (st->dtcm_wlen >= 24u && doff <= st->dtcm_wlen - 24u && (doff & 0x3FFFu) <= 0x4000u - 24u) {
        h = (uint32_t *) (void *) (st->dtcm_host + (doff & 0x3FFFu));
    } else {
        uint32_t ti = sp >> 14;
        if (((sp + 20) >> 14) != ti || ti >= st->tlb_n) return 0;
        interp_tlbe_t es = st->tlb[ti];
        if (es & TLB_WSLOW) return 0;
        h = (uint32_t *) (void *) (INTERP_TLB_BASE(st) + (uint32_t) ((es & ~7u) + sp));
    }
    uint32_t voff = vaddr - dbase;
    if (voff < st->dtcm_rlen) {
        vp = (const uint32_t *) (const void *) (st->dtcm_host + (voff & 0x3FFFu));
    } else {
        uint32_t vi = vaddr >> 14;
        if (vi >= st->tlb_n) return 0;
        interp_tlbe_t ev = st->tlb[vi];
        if (ev & TLB_RSLOW) return 0;
        vp = (const uint32_t *) (const void *) (INTERP_TLB_BASE(st) + (uint32_t) ((ev & ~7u) + vaddr));
    }
    JPROF(st->arm7, JP_IRQ_FAST);
    st->jit_nirq++;
    uint32_t *R = st->r;
    if (swap) {                                               /* interp_save_bank (not FIQ), interp_load_bank(IRQ) */
        uint32_t *hi = bank == 0x13 ? st->svc : bank == 0x17 ? st->abt : bank == 0x1B ? st->und : &st->usr[13];
        hi[0] = R[13];
        hi[1] = R[14];
        R[13] = st->irq[0];
        st->bank = 0x12;
    }
    st->spsr_irq = cpsr;
    cpsr = (cpsr & ~0x3Fu) | 0x92u;
    st->cpsr = cpsr;
    *st->noods_cpsr = cpsr;
    uint32_t lr = st->next_pc + 4;
    h[0] = R[0]; h[1] = R[1]; h[2] = R[2]; h[3] = R[3]; h[4] = R[12]; h[5] = lr;
    R[13] = sp;
    R[14] = (uint32_t) (st->arm7 - 1) << 16;                  /* 0xFFFF0000 (ARM9), 0 (ARM7): no literal load */
    uint32_t key = *vp & ~3u;
    st->next_pc = key;
    st->resume = 0;
    st->snap_n = 0;
    st->jumped = 1;
    /* jit_irq_entered: refetch stays clear; jit_resume_peek, through the cache */
    st->jit_resume = 0;
#if JIT_NATIVE
    struct jit_cpu *j = st->jit;
    if (j->stay_interp | j->flush_pending | j->la_pending | j->heat_on | (int) j->link_site | (int) j->fwd_site ||
        st->jit_eseen != *st->jit_epochp)
        return 1;
    if (key == st->jit_irqv && st->jit_irqc) { st->jit_resume = st->jit_irqc; return 1; }
    const interp_blk_t *b = interp_jit_peek(st, key, 0);
    if (!b) return 1;
    const jit_blk_t *jb = &j->blk[b - st->jit_blocks];
    if (jb->code && !jb->dead) { st->jit_irqv = key; st->jit_irqc = st->jit_resume = jb->code + JB_BODY; }
#endif
    return 1;
}
void jit_flags_update(interp_ctx_t *x)
{
    for (int c = 0; c < 2; c++)
        x->cpu[c].jit_irqok = (uint8_t) (x->cpu[c].jit && !g_sh && !x->lockstep_log &&
                                         (nds_jit_x & (JX5_IRQ | JX4_IRQ)) == (JX5_IRQ | JX4_IRQ)
                                         ? 1 | ((nds_jit_x & JX7_CHAIN) ? 2 : 0) | ((nds_jit_x & JX7_IRQTASK) ? 4 : 0) : 0);   /* (dec05 irq: bits 1, 2) */
}

/* stage 5 step 1, stub_hleret's lookaside miss: the HLE IRQ return's target (next_pc in the state of st->cpsr) in that
 * state's lookaside, as jit_step makes the entry for an indirect branch's target, and its body for the driver to resume
 * at (the slice ends there: op_RESERVED_S's CF_EXIT), or 0 when it is not compiled, under lockstep, with the lookaside
 * off or the map epoch moved (the slice then ends in C) */
uint32_t jit_c_hle_la(interp_cpu_t *st)
{
    struct jit_cpu *j = st->jit;
    uint32_t thumb = (st->cpsr >> 5) & 1;
    if (g_sh || !nds_jit_lookaside || j->heat_on || st->refetch || st->snap_n || j->epoch_seen != *st->epoch) return 0;
    const interp_blk_t *b = interp_jit_peek(st, st->next_pc, thumb);
    if (!b) return 0;
    const jit_blk_t *jb = &j->blk[b - st->blocks];
    if (!jb->code || jb->dead) return 0;
    uint32_t key = st->next_pc | thumb;
    uint32_t *la = jit_la_slot(st, key, thumb);
    la[2] = la[0];
    la[3] = la[1];
    la[0] = key;
    la[1] = jb->code + JB_CHECKED;
    return jb->code + JB_BODY;
}

/* dec05 irq step 1 (jitx 1048576): a direct exit whose check ended the slice (JX_DIRECT with the deadline or an event
 * due: jit_step_post) never reached jit_step's linking, which links the exit that led into the block it enters: an exit
 * that ends the slice every time it is taken (the block after a store that starts a DMA at +1: Platinum's GXFIFO
 * sender, 202 a drawing frame) paid stub_exit_direct, jit_exit_at's search of the block order and jit_resume_peek's
 * lookup every time. When jit_resume_peek found the exit's target compiled and nothing pending for the dispatcher
 * (st->jit_resume is its body then), the exit is linked to the target's checked entry as jit_step would link it: from
 * then on a budget used up leaves through stub_hit there (JX_HIT with the target's key and body: the same next_pc, time
 * and resume point this path leaves), and a budget not used up runs on as any linked exit does. Not under lockstep or a
 * count (jit_step's conditions). */
static void jit_hit_link(interp_cpu_t *st)
{
    struct jit_cpu *j = st->jit;
    jit_exit_t *e = j->hit_exit;
    j->hit_exit = 0;
    if (!e || !st->jit_resume || !nds_jit_link || g_sh || j->heat_on) return;
    uint32_t code = st->jit_resume - JB_BODY, at = j->hit_site - 4, to = code + JB_CHECKED;
    if (*jit_ptr(j, code) != e->target || (e->flags & JE_LINKED) || !jit_b_reach(at, to)) return;
    jit_patch(j, at, jit_enc_b(e->flags >> JE_COND_SHIFT, 0, at, to));
    e->flags |= JE_LINKED;
    j->s.links++;
    j->s.hit_links++;
}
void jit_drv_slice_c(interp_cpu_t *st, uint32_t c)
{
    jit_slice(st, c);
    *st->jit_cycp = st->c;
    st->hit = st->shorten = 0;
    jit_resume_peek(st);
    if (st->jit->hit_exit) jit_hit_link(st);
}
void jit_drv_after_c(interp_cpu_t *st, uint32_t reason)
{
    st->c = st->jit_lim - 1 - (uint32_t) st->jit_budget;
    st->jit->hit_exit = 0;
    if (!jit_step_post(st, reason)) while (!jit_step(st) && !g_lock_failed) { }
    *st->jit_cycp = st->c;
    st->hit = st->shorten = 0;
    jit_resume_peek(st);
    if (st->jit->hit_exit) jit_hit_link(st);
}
/* ---- dec05 memo (src/core/cpu/irq_memo.h): the slices of a CPU whose interrupt response is being recorded ----
 * Every instruction by the interpreter, one at a time (jit_interp_one, as the dispatcher runs code it has no block
 * for), memo_step before it and memo_stepped after it; where a slice ends is the interpreter's check points' business
 * either way (st->hit / st->shorten). When the recording ends inside a slice, the rest of the slice is the dispatcher's.
 * No translated code runs and st->jit_resume stays 0 meanwhile, so the assembler driver takes its C path for every
 * slice (jit_cfn[5], jit_memo_mode) and never comes back through jit_drv_after_c. */
static void jit_memo_slice(interp_cpu_t *st, uint32_t c)
{
    st->c = c;
    while (st->memo_rec) {
        if (!memo_step(st)) break;
        jit_interp_one(st);
        memo_stepped(st);
        if (st->hit || st->shorten) return;
    }
    while (!jit_step(st) && !g_lock_failed) { }
}
static void jit_memo_slice_c(interp_cpu_t *st, uint32_t c)   /* jit_drv_slice_c while recording */
{
    jit_memo_slice(st, c);
    *st->jit_cycp = st->c;
    st->hit = st->shorten = 0;
    if (!st->memo_rec) jit_resume_peek(st);
}
/* (dec05 irq2: not in a jitlock=1 run at all. g_sh is set only inside jit_lockstep_run; while both CPUs are halted
 * blk_jit_lockstep_runcore runs the two cores' runCoreNone unlocked, and the replay then recorded on the JIT's core
 * alone: a recording's slices (jit_memo_slice) step no shadow, so the run fell out of lockstep, jamclown's "driver:
 * running" at frame 120) */
int jit_memo_ok(const interp_cpu_t *st)
{
    return st->jit && !g_sh && !nds_jit_lockstep && !st->jit->heat_on && !(st->jit_other && st->jit_other->jit && st->jit_other->jit->heat_on);
}
void jit_memo_mode(interp_cpu_t *st, int on)
{
    struct jit_cpu *j = st->jit;
    st->memo_rec = (uint8_t) (on != 0);
    st->jit_cfn[5] = (uint32_t) (uintptr_t) (on ? jit_memo_slice_c : jit_drv_slice_c);
    if (on) {   /* nothing of the dispatcher's is pending across the interpreter's run (as before jit_interp_one in jit_step) */
        st->jit_resume = 0;
        j->stay_interp = 0;
        j->link_site = j->fwd_site = 0;
        j->la_pending = 0;
    }
}

static int jit_drv_asm(interp_ctx_t *x)
{
    extern void interp_g_jit_iod(interp_ctx_t *x);   /* interp_glue.cpp: st->jit_iod of both CPUs */
    interp_g_jit_iod(x);
    for (int c = 0; c < 2; c++) if (!x->cpu[c].jit_iod && x->cpu[c].jit->nthk) jit_thunks_check(x->cpu[c].jit, 1);
    int heat = 0;                  /* (stage 6: a count runs with the C driver, no lookaside fills) */
    {   /* review-jit6-hw finding 2: no frame read while no CPU may count; while one may, at every 8th driver entry */
        struct jit_cpu *j9 = x->cpu[0].jit, *j7 = x->cpu[1].jit;
        if (j9->heat_known != sram_map_gen + 1u) jit_heat_can(x);   /* (review-sram1 N4: after every change of the mappings) */
        if (j9->heat_on | j7->heat_on) { j9->s.frame_reads++; heat = jit_heat_tick(x, jit_frame()); }
        else if (j9->heat_can | j7->heat_can) {
            uint32_t f = jit_frame();
            j9->s.frame_reads++;
            if ((int32_t) (f - j9->heat_due) >= 0) heat = jit_heat_tick(x, f);
        }
    }
    for (int c = 0; c < 2; c++) {   /* step 7: lookaside misses in assembler (never under lockstep: block by block) */
        x->cpu[c].jit_lafast = (uint8_t) (nds_jit_lookaside && !g_sh && !heat && (nds_jit_x & JX3_LAMISS));
        x->cpu[c].jit_lafast |= (uint8_t) (x->cpu[c].jit_lafast && nds_jit_la2 && x->cpu[c].jit_la2 ? 2 : 0);   /* (cpu-stubs P4) */
        x->cpu[c].jit_blocks = x->cpu[c].blocks;
    }
#if JIT_NATIVE && !JIT_PROF
    if (!nds_jit_drv || g_sh || heat) return 0;
    for (int c = 0; c < 2; c++) {
        x->cpu[c].jit_gp = x->g;
        x->cpu[c].jit_cycp = x->cyc[c];
    }
    {   /* stage 4 step 2: the events and the running flag in stub_run (interp_glue.cpp checks the layout it reads). Stage 5
         * step 3: once, while the pointers stand: they point at the queue's count and data pointer, the task table and the
         * running byte of this core, none of which moves (the data pointer may, but the driver reads it through &data);
         * Platinum enters the driver ~400 times a frame (the run mode changes at every halt and wake) */
        extern void interp_g_jit_drv(interp_ctx_t *x);
        if (!x->cpu[0].jit_evn || !x->cpu[0].jit_runp) interp_g_jit_drv(x);
        if (!(nds_jit_x & JX4_TURN))
            for (int c = 0; c < 2; c++) x->cpu[c].jit_evn = 0, x->cpu[c].jit_runp = 0, x->cpu[c].jit_exitp = 0;
        if (x->cpu[0].jit_exitp && x->cpu[0].jit_runp)
            *x->cpu[0].jit_exitp = (uint8_t) (!(*x->cpu[0].jit_runp) || !x->cpu[0].jit_iod);
    }
    x->cpu[0].jit_quantum = x->quantum;
    return 1;
#else
    (void) x;
    return 0;
#endif
}

void jit_test_dump(interp_cpu_t *st, uint32_t pc_t) { jit_dump_block(st, pc_t); }
uint32_t jit_test_code(interp_cpu_t *st, uint32_t pc_t, uint32_t *out, uint32_t max)
{
    struct jit_cpu *j = st->jit;
    for (uint32_t kk = j ? jit_order_n(j) : 0; kk-- > 0;) {
        uint32_t k = jit_order_idx(j, kk), bi = j->order_bi[k];
        jit_blk_t *jb = &j->blk[bi];
        if (st->blocks[bi].key != pc_t || jb->code != j->order_code[k] || jb->dead) continue;
        uint32_t n = jb->len / 4u < max ? jb->len / 4u : max;
        memcpy(out, jit_ptr(j, jb->code), 4 * n);
        return n;
    }
    return 0;
}

/* tests (sdk-leaf): 1 = the live compiled block for pc | T starts with a NitroSDK routine's template (jit_tpl_arm.S), 0 = it
 * does not, -1 = no live block; *made / *dropped the CPU's counts (jit_stats_t) */
int jit_test_sdk(interp_cpu_t *st, uint32_t pc_t, uint32_t *made, uint32_t *dropped)
{
    struct jit_cpu *j = st->jit;
    static uint32_t w[256];
    if (made) *made = j ? (uint32_t) j->s.sdk_made : 0;
    if (dropped) *dropped = j ? (uint32_t) j->s.sdk_dropped : 0;
    uint32_t n = jit_test_code(st, pc_t, w, 256);
    return n < 3 ? -1 : jit_tpl_test(w + JB_BODY / 4, n - JB_BODY / 4) >= 0;
}

/* tests (review-jit3-hw finding 1): a killed block's entries must lead to stub_inval_* whatever thunks its sites had.
 * Two stand-in thunks are registered at the live block for pc | T on its checked entry (P + 4) and its body (P + 8),
 * the sites the density work could make (a record whose first host word is its call), each with the word there as
 * the word an undo writes back; then the block is killed. 1 = both entries are the stub_inval_* calls; the block is
 * left for recompilation (dead = 2, as jit_epoch leaves it); -1 = no such block or no thunk slots */
int jit_test_kill_entries(interp_cpu_t *st, uint32_t pc_t)
{
    struct jit_cpu *j = st->jit;
    for (uint32_t kk = j ? jit_order_n(j) : 0; kk-- > 0;) {
        uint32_t k = jit_order_idx(j, kk), bi = j->order_bi[k];
        jit_blk_t *jb = &j->blk[bi];
        if (st->blocks[bi].key != pc_t || jb->code != j->order_code[k] || jb->dead) continue;
        if (j->nthk + 2 > JIT_THK_N) return -1;
        uint32_t p = jb->code;
        for (uint32_t e = 0; e < 2; e++) {
            jit_thunk_t *t = &j->thk[j->nthk++];
            t->site = p + (e ? JB_BODY : JB_CHECKED);
            t->word = *jit_ptr(j, t->site);
            t->addr = 0;
            t->type = 1;
            t->blk = 0;
        }
        jit_kill(j, jb);
        jb->dead = 2;
        return *jit_ptr(j, p + JB_CHECKED) == jit_enc_b(14, 1, p + JB_CHECKED, j->stub[JS_INVAL_C]) &&
               *jit_ptr(j, p + JB_BODY) == jit_enc_b(14, 1, p + JB_BODY, j->stub[JS_INVAL_U]);
    }
    return -1;
}
#ifndef _TINSPIRE   /* (test only, as the blk_test_* hooks) */
/* tests (dec12 block-head): the newest compiled copy of pc | T (live or killed) entered through the arena's stub_enter
 * at its checked entry (body 0) or its body (body 1) with budget, the CPU's state block saved before and put back
 * after (the guest registers and flags the run left are reported, not kept). out[0] the exit reason (JX_*), [1] jit_site
 * - P, [2] jit_arg, [3] P, [4] the block's zone flag, [5] where its zone or arena ends - (P + its length), [6] the
 * NZCVQ bits the run changed, [7] guest r1 after - before, [8] the budget after. 1 = entered, 0 = no such block or the
 * PC build (no execution) */
/* tests (integ/r1): the word at host address a of this CPU's arena or hot zone (0 outside both); *forwards = the
 * forwards made so far (jit_step's fwd_site: a dead copy's two head words branched to the new copy) */
uint32_t jit_test_word(interp_cpu_t *st, uint32_t a, uint32_t *forwards)
{
    struct jit_cpu *j = st->jit;
    if (!j) return 0;
    if (forwards) *forwards = (uint32_t) j->s.forwards;
    if (a - j->arena_base >= j->arena_used && a - j->zone_base >= j->zone_end - j->zone_base &&
        a - j->zone2_base >= j->zone2_end - j->zone2_base) return 0;
    return *jit_ptr(j, a);
}
int jit_test_head(interp_cpu_t *st, uint32_t pc_t, int32_t budget, int body, uint32_t *out)
{
    struct jit_cpu *j = st->jit;
    for (uint32_t kk = j ? jit_order_n(j) : 0; kk-- > 0;) {
        uint32_t k = jit_order_idx(j, kk), bi = j->order_bi[k];
        jit_blk_t *jb = &j->blk[bi];
        if (st->blocks[bi].key != pc_t || jb->code != j->order_code[k]) continue;
#if JIT_NATIVE
        interp_cpu_t *save = (interp_cpu_t *) malloc(sizeof *st);
        if (!save) return 0;
        memcpy(save, st, sizeof *st);
        typedef uint32_t (*enter_t)(interp_cpu_t *, uint32_t, int32_t);
        uint32_t p = jb->code, end = jb->zone == 2 ? j->zone2_base + j->zone2_used : jb->zone ? j->zone_base + j->zone_used :
                                     j->arena_base + j->arena_used;
        out[0] = ((enter_t) (uintptr_t) j->stub[JS_ENTER])(st, p + (body ? JB_BODY : JB_CHECKED), budget);
        out[1] = st->jit_site - p;
        out[2] = st->jit_arg;
        out[3] = p;
        out[4] = jb->zone;
        out[5] = (jb->zone == 2 ? j->zone2_end : jb->zone ? j->zone_end : end) - (p + jb->len);
        out[6] = (st->cpsr ^ save->cpsr) & 0xF8000000u;
        out[7] = st->r[1] - save->r[1];
        out[8] = (uint32_t) st->jit_budget;
        memcpy(st, save, sizeof *st);
        free(save);
        return 1;
#else
        (void) budget; (void) body; (void) out;
        return 0;
#endif
    }
    return 0;
}
/* tests (dec05 io7t, review2-dec05-E2 N1): this CPU's live LDM / STM run thunks, jit_ioblk_try's (a stub_ioblk
 * descriptor each: thk[].blk), which the thunk count (s.thunks) does not tell from the single-access thunks */
uint32_t jit_test_ioblk(interp_cpu_t *st)
{
    const struct jit_cpu *j = st->jit;
    uint32_t n = 0;
    for (uint32_t k = 0; j && k < j->nthk; k++) n += j->thk[k].site && j->thk[k].blk;
    return n;
}
#endif

uint32_t jit_test_dl = 0x40000000u;   /* dec06 jitfmt: tests set 1 for a budget used up at every check point */
uint32_t jit_test_hit;                 /* jit-dense2: the last jit_test_run's st->hit (the slice ended there) */
uint32_t jit_test_run(interp_cpu_t *st, uint32_t c)
{
    st->c = c;
    st->dl = c + jit_test_dl;
    jit_step(st);
    jit_test_hit = st->hit;
    st->hit = st->shorten = 0;
    return st->c;
}

/* ---------------------------------------------------------------- the slice loops --------------------------- */
/* Copies of interp_drive's IPD_SNDS and IPD_SSINGLE* (interp.c), a CPU's slice being jit_slice. With a lockstep
 * shadow every step is done on both machines and the times are compared. */
static void jit_drv_fail(const char *what) { if (!g_lock_failed) fprintf(stderr, "jit lockstep: DIVERGENCE (driver: %s)\n", what); g_lock_failed = 1; }
static int jit_drv_running(interp_ctx_t *x)
{
    int r = interp_g_running(x);
    if (g_sh && interp_g_running(g_sh) != r) jit_drv_fail("running");
    return r && !g_lock_failed;
}
static void jit_drv_tasks(interp_ctx_t *x) { interp_g_tasks(x); if (g_sh) interp_g_tasks(g_sh); }
static void jit_drv_cmp(interp_ctx_t *x)
{
    interp_ctx_t *s = g_sh;
    if (s && (*s->g != *x->g || *s->ev != *x->ev || *s->cyc[0] != *x->cyc[0] || *s->cyc[1] != *x->cyc[1])) jit_drv_fail("times");
}
static void jit_drv_slice(interp_ctx_t *x, int c, uint32_t t)
{
    if (__builtin_expect(x->cpu[c].memo_rec, 0)) jit_memo_slice(&x->cpu[c], t);   /* dec05 memo (never with a shadow) */
    else jit_slice(&x->cpu[c], t);
    *x->cyc[c] = x->cpu[c].c;
    x->cpu[c].hit = x->cpu[c].shorten = 0;
    if (g_sh) { *g_sh->cyc[c] = g_sh->cpu[c].c; g_sh->cpu[c].hit = g_sh->cpu[c].shorten = 0; }
}

void jit_run_nds(interp_ctx_t *x)
{
    JPROF_TICK(x);
    JPROF(0, JP_RUN_NDS);
    if (jit_drv_asm(x)) {
        ((void (*)(interp_ctx_t *, uint32_t)) (uintptr_t) x->cpu[0].jit->stub[JS_RUN])(x, 0);
        return;
    }
    while (jit_drv_running(x)) {
        for (;;) {
            uint32_t g = *x->g, e = *x->ev, c9 = *x->cyc[0];
            jit_drv_cmp(x);
            JPROF(0, JP_DRV_ITER);
            if (e <= g || g_lock_failed) { JPROF(0, JP_TASKS); jit_drv_tasks(x); break; }
            uint32_t dd = g + x->quantum;
            x->sl_g = g;
            x->cpu[0].dl = e < dd ? e : dd;
            if (c9 < x->cpu[0].dl) jit_drv_slice(x, 0, c9 > g ? c9 : g);
            c9 = *x->cyc[0];
            e = *x->ev;
            uint32_t c7 = *x->cyc[1], t7 = c9 < e ? c9 : e;
            x->cpu[1].dl = t7;
            if (c7 < t7) { jit_drv_slice(x, 1, c7 > x->sl_g ? c7 : x->sl_g); c7 = x->cpu[1].c; c9 = *x->cyc[0]; }
            *x->g = MIN2(c9, c7);
            if (g_sh) *g_sh->g = *x->g;
        }
    }
}

void jit_run_single(interp_ctx_t *x, int arm7)
{
    JPROF_TICK(x);
    JPROF(arm7, JP_RUN_SINGLE);
    if (jit_drv_asm(x)) {
        ((void (*)(interp_ctx_t *, uint32_t)) (uintptr_t) x->cpu[0].jit->stub[JS_RUN])(x, 1u + (uint32_t) arm7);
        return;
    }
    while (jit_drv_running(x)) {
        if (*x->g < *x->cyc[arm7]) { *x->g = *x->cyc[arm7]; if (g_sh) *g_sh->g = *x->g; }
        jit_drv_cmp(x);
        while (*x->ev > *x->cyc[arm7] && !g_lock_failed) {
            x->cpu[arm7].dl = *x->ev;
            jit_drv_slice(x, arm7, *x->g);
            JPROF(arm7, JP_DRV_ITER);
            *x->g = x->cpu[arm7].c;
            if (g_sh) *g_sh->g = *x->g;
        }
        JPROF(arm7, JP_TASKS);
        jit_drv_tasks(x);
    }
}

int jit_lockstep_run(interp_ctx_t *a, interp_ctx_t *b, int single, int arm7)
{
    g_sh = b;
    if (single) jit_run_single(a, arm7); else jit_run_nds(a);
    g_sh = 0;
    return g_lock_failed ? -1 : 0;
}

/* ---------------------------------------------------------------- counters ---------------------------------- */
const jit_stats_t *jit_stats(interp_ctx_t *x, int cpu) { jit_fold(&x->cpu[cpu]); return x->cpu[cpu].jit ? &x->cpu[cpu].jit->s : 0; }

void jit_stats_print(interp_ctx_t *x)
{
#if JIT_PROF
    jit_prof_print();
    for (int c = 0; c < 2; c++) {   /* the 8 hottest blocks (entries x code bytes; getenv is NULL under qemu semihosting) */
        struct jit_cpu *j = x->cpu[c].jit;
        if (!j || !jit_prof_tot[c]) continue;
        for (int k = 0; k < 8; k++) {
            uint64_t best = 0; uint32_t bb = 0;
            for (uint32_t bi = 0; bi < j->maxblocks; bi++) {
                uint64_t v = jit_prof_tot[c][bi] * j->blk[bi].len;
                if (v > best) { best = v; bb = bi; }
            }
            if (!best) break;
            fprintf(stderr, "jitprof: hot block ARM%d #%d: %llu entries a frame x %u bytes\n", c ? 7 : 9, k,
                    (unsigned long long) (jit_prof_tot[c][bb] / (jit_prof_window ? jit_prof_window : 1)), j->blk[bb].len);
            jit_dump_block(&x->cpu[c], x->cpu[c].blocks[bb].key);
            jit_prof_tot[c][bb] = 0;
        }
    }
#endif
    for (int c = 0; c < 2; c++) {
        struct jit_cpu *j = x->cpu[c].jit;
        if (!j) continue;
        jit_fold(&x->cpu[c]);
        const jit_stats_t *s = &j->s;
        unsigned long long pct10 = s->recs ? s->native_recs * 1000 / s->recs : 0, bpr10 = s->recs ? s->code_bytes * 10 / s->recs : 0;
        fprintf(stderr, "jit: ARM%d blocks %llu records %llu native %llu (%llu.%llu%%) code %llu B (%llu.%llu B/record) flushes %llu "
                "enters %llu hits %llu direct %llu links %llu indirect-miss %llu (T %llu) resumes %llu helpers %llu fallbacks %llu "
                "interp %llu slow r/w %llu/%llu exits %llu site-miss %llu invals %llu forwards %llu epochs %llu (dropped %llu)",
                c ? 7 : 9, (unsigned long long) s->blocks, (unsigned long long) s->recs, (unsigned long long) s->native_recs,
                pct10 / 10, pct10 % 10, (unsigned long long) s->code_bytes, bpr10 / 10, bpr10 % 10, (unsigned long long) s->flushes,
                (unsigned long long) s->enters, (unsigned long long) s->hits, (unsigned long long) s->exits_direct,
                (unsigned long long) s->links, (unsigned long long) s->indirect_miss, (unsigned long long) s->indirect_tflip,
                (unsigned long long) s->resumes, (unsigned long long) s->helpers, (unsigned long long) s->fallbacks, (unsigned long long) s->interp_recs,
                (unsigned long long) s->slow_reads, (unsigned long long) s->slow_writes, (unsigned long long) s->slow_exits,
                (unsigned long long) s->site_miss, (unsigned long long) s->invals, (unsigned long long) s->forwards,
                (unsigned long long) s->epoch_checks, (unsigned long long) s->epoch_dropped);
        if (s->lock_compared) fprintf(stderr, " lockstep %llu compared %llu diverged", (unsigned long long) s->lock_compared,
                                      (unsigned long long) s->lock_diverged);
        fprintf(stderr, " la-fast %llu thunks %llu (undone %llu) hle-fast %llu irq-fast %llu meta-words %u heap %u",
                (unsigned long long) s->la_fast, (unsigned long long) s->thunks, (unsigned long long) s->thunks_undone,
                (unsigned long long) s->hle_fast, (unsigned long long) s->irq_fast, (unsigned) s->meta_max,
                (unsigned) jit_heap_bytes());
        /* the arena's place (tools/speed/calc_speed.sh makes symbols of it for the profile: jit9_code / jit7_code
         * from the block area, the stubs' copy under their own names) */
        fprintf(stderr, " zone %u used %u promoted %llu (%llu B) counts %llu unlinked %llu refills %llu", (unsigned) (j->zone_end - j->zone_base),
                (unsigned) j->zone_used, (unsigned long long) s->promoted, (unsigned long long) s->promoted_bytes,
                (unsigned long long) s->heat_counts, (unsigned long long) s->unlinked, (unsigned long long) s->zone_refills);
        if (j->lends | j->unlends | j->lent | (j->zone2_end - j->zone2_base))   /* zone14: the lent segment (ARM9), the bytes lent (ARM7) */
            fprintf(stderr, " lent-zone %u used %u lent %u lends %u unlends %u", (unsigned) (j->zone2_end - j->zone2_base),
                    (unsigned) j->zone2_used, (unsigned) j->lent, (unsigned) j->lends, (unsigned) j->unlends);
#ifndef _TINSPIRE
        for (int i = 0; i < 2; i++)
            if (g_heat_log[i].j == j && g_heat_log[i].n) {
                fprintf(stderr, " count-frames");
                for (uint32_t k = 0; k < g_heat_log[i].n && k < 12u; k++) fprintf(stderr, "%c%u", k ? ',' : ' ', (unsigned) g_heat_log[i].f[k]);
                if (g_heat_log[i].n > 12u) fprintf(stderr, ",...");
            }
#endif
        fprintf(stderr, " arena %08x bytes %u stubs %u", (unsigned) j->arena_base, (unsigned) j->arena_size,
                (unsigned) (j->stubs_aliased ? 0u : jit_stub_area()));
        if (s->stack_low) fprintf(stderr, " compile-sp-low %08x", (unsigned) s->stack_low);
        fprintf(stderr, " hit-links %llu irq-chain %llu irq-task %llu", (unsigned long long) s->hit_links,
                (unsigned long long) s->irq_chain, (unsigned long long) s->irq_task);
        if (s->sdk_made) fprintf(stderr, " sdk-leaf %llu dropped %llu", (unsigned long long) s->sdk_made,
                                 (unsigned long long) s->sdk_dropped);
        if (s->la2) fprintf(stderr, " la2 %llu", (unsigned long long) s->la2);   /* (cpu-stubs P4: of la-fast) */
        fprintf(stderr, "\n");
        if (s->exec_recs) {
            unsigned long long f10k = (s->exec_fallbacks + s->interp_recs) * 10000 / (s->exec_recs + s->interp_recs);
            fprintf(stderr, "jit: ARM%d executed records %llu, through the interpreter %llu + %llu outside blocks = %llu.%02llu%%\n",
                    c ? 7 : 9, (unsigned long long) s->exec_recs, (unsigned long long) s->exec_fallbacks,
                    (unsigned long long) s->interp_recs, f10k / 100, f10k % 100);
        }
        if (getenv("JIT_OPFALL")) {
            fprintf(stderr, "jit: ARM%d records compiled as interpreter calls, by op:", c ? 7 : 9);
            for (int i = 0; i < 512; i++) if (s->opfall[i]) fprintf(stderr, " %d:%llu", i, (unsigned long long) s->opfall[i]);
            fprintf(stderr, "\njit: ARM%d records executed through the interpreter, by op:", c ? 7 : 9);
            for (int i = 0; i < 512; i++) if (s->opdyn[i]) fprintf(stderr, " %d:%llu", i, (unsigned long long) s->opdyn[i]);
            fprintf(stderr, "\n");
        }
    }
}

/* ---------------------------------------------------------------- the start-up self-test -------------------- */
/* What only the calculator can prove before the JIT is trusted there (review-jit-hw finding 3): code runs from
 * heap memory as the arenas do, code rewritten through jit_write_code is the code that runs next, the whole-cache
 * path (jit_flush_caches) works too, and a block entered through the stubs' copy reaches a TLB stub and leaves with
 * the guest registers and flags intact. Returns 0 when everything held, else a mask of JST_* bits; the JIT must not
 * be attached (the test uses its own heap block). Run it once per program start, before anything has executed from
 * the heap (a JIT session's arena lines could still be in the I-cache of a unit whose cache maintenance is broken).
 *
 * Nothing it runs may hang or run off its window when the cache operations do nothing (review-jit2-hw finding 1):
 *  - Every word that can be fetched is a guard before anything runs: the stub area and the window are filled with
 *    guard pairs, made visible through both maintenance paths and then pushed to memory without them (a 256 KB read
 *    evicts the D-cache: a dirty guard line is written back even when the clean does nothing; the D-cache allocates
 *    on reads only, and a fresh heap block has no I-cache lines). A guard pair is `mov r0, #0xBB` (even word) and a
 *    return (odd word), so a stale or half-written line returns 0xBB to whoever called into it; staleness has the
 *    granularity of a half line (16 bytes: the D-cache's dirty bits), and every mix of guard and new words returns.
 *  - Rounds A and B (per-line and whole-cache rewrites) are called from C: their window returns with `bx lr`.
 *  - Part 3 (the stub round trip) runs only when rounds A and B held, and each of its writes goes through both paths.
 *    Its code runs inside stub_enter's frame, so there the guards return with `pop {r3-r11, pc}` (stub_enter's own
 *    first half line keeps `bx lr`: it runs before the push). stub_enter enters the block with lr = stub_ret0 (which
 *    leaves the same way), and the block is laid out so that its stub calls return into the half line they were made
 *    from: no `bx lr` of a guard can lead back into the block. jit_determinism makes each half line of part 3 stale in
 *    turn (jit_selftest_stale) and checks that the test returns. */
#define JST_GUARD 0xE3A000BBu        /* mov r0, #0xBB (the review's 0xBA is 3 * (2 * 29 + 4), a correct result below) */
#define JST_GV    0xBBu
/* round B rewrites through jit_flush_caches alone; under qemu that is an empty function the ARM926 plugin cannot see
 * as an invalidate (its inval= hook is jit_write_code), so the qemu builds also tell the plugin, or its stale-fetch
 * counter would count round B's correct fetches (1,920 in jit_determinism). The calculator build tests the whole-cache
 * path alone. */
#if defined(_TINSPIRE)
#define JST_PLUGIN(f, n) ((void) 0)
#else
#define JST_PLUGIN(f, n) jit_write_code((void *) (uintptr_t) (f), (n))
#endif
uint32_t jit_selftest_inject;        /* tests only: 1 skip a round-A patch, 2 skip round B's first write, 4 break the
                                      * stubs' copy of the word load, 8 point the checked entry's bl elsewhere, 16 skip
                                      * part 4's site patch, 32 (stage 4) part 3's page read-slow: the load reaches a C
                                      * path (jst_bad: JST_CPATH; with a 0 table it was a call through 0) */
uint32_t jit_selftest_stale;         /* tests only: half line h (16 bytes from the stub area's start) + 1 keeps its guard
                                      * words after part 3 writes it (as a stale line would); bit 16: a window half line
                                      * shows round B's `bx lr` guards (the refill did not reach the fetch either) */
uint32_t jit_selftest_part3;         /* tests only: how many times part 3 ran */
#define JST_BXLR  0xE12FFF1Eu        /* bx lr */
#define JST_POP   0xE8BD8FF8u        /* pop {r3-r11, pc}: stub_enter's frame */
#define JST_EVICT (256u * 1024)      /* bytes read to evict every D-cache line (64 lines a set of 4 ways) */
#if JIT_NATIVE
/* part 4's C path (in place of jit_c_mem, through st->jit_cfn[0]): the thunk and the site's patch, then the value */
static uint32_t jst_site, jst_thunk, jst_calls, jst_data;
static uint32_t jst_cmem(interp_cpu_t *st, uint32_t addr, uint32_t value, uint32_t kind)
{
    (void) addr; (void) value; (void) kind;
    jst_calls++;
    if (st->jit_site == jst_site + 4) {
        volatile uint32_t *t = (volatile uint32_t *) (uintptr_t) jst_thunk;
        uint32_t sink = t[0] + t[1];
        (void) sink;
        t[0] = 0xE3A0005Au;                                   /* mov r0, #0x5A */
        t[1] = JST_BXLR;                                      /* bx lr: back to the site's return */
        jit_write_code((void *) (uintptr_t) t, 8);
        volatile uint32_t *s = (volatile uint32_t *) (uintptr_t) jst_site;
        sink = *s;
        if (!(jit_selftest_inject & 16)) *s = jit_enc_b(14, 1, jst_site, jst_thunk);   /* bl thunk */
        jit_write_code((void *) (uintptr_t) s, 4);
    }
    return jst_data;
}
/* what every other C path of the stubs' copy calls during the test (review-jit3-hw finding 2: st->jit_cfn[] was 0,
 * a `blx 0` into the OS's vectors): it notes the call and returns nonzero, so stub_fallback / stub_blk_slow /
 * stub_msrc leave through stub_enter's frame (popne) and stub_mem_slow / stub_ioblk return into the block */
static uint32_t jst_bad_calls;
static uint32_t jst_bad(interp_cpu_t *st, uint32_t a, uint32_t b, uint32_t c)
{
    (void) st; (void) a; (void) b; (void) c;
    jst_bad_calls++;
    return JX_RESUME;
}
static void jst_fill(volatile uint32_t *w, uint32_t n, uint32_t ret) { for (uint32_t i = 0; i + 1 < n; i += 2) { w[i] = JST_GUARD; w[i + 1] = ret; } }
static void jst_both(volatile uint32_t *w, uint32_t bytes) { jit_write_code((void *) (uintptr_t) w, bytes); jit_flush_caches(); }
#endif
uint32_t jit_selftest_mask(void)
{
#if JIT_NATIVE
    typedef uint32_t (*fn_t)(uint32_t);
    const uint32_t win = 64, guard_after = 16;               /* words: the test window and the guard words after it */
    jit_stubs_init();
    uint32_t stubs = jit_stub_area(), mask = 0;
    size_t bytes = stubs + 4 * (win + guard_after) + 256 + sizeof(interp_cpu_t) + 64;
    uint8_t *raw = (uint8_t *) malloc(bytes + 64);
    if (!raw) return JST_NOMEM;
    uint8_t *base = (uint8_t *) (((uintptr_t) raw + 31) & ~(uintptr_t) 31);
    volatile uint32_t *sw = (volatile uint32_t *) (void *) base;           /* the stub area */
    volatile uint32_t *w = (volatile uint32_t *) (void *) (base + stubs);   /* the window */
    uint32_t sink = 0;
    /* the guards: the stub area's first half line returns to C (stub_enter before its push), the rest of it through
     * stub_enter's frame; the window to C (rounds A and B) */
    jst_fill(sw, 4, JST_BXLR);
    jst_fill(sw + 4, stubs / 4 - 4, JST_POP);
    jst_fill(w, win + guard_after, JST_BXLR);
    jst_both(sw, stubs + 4 * (win + guard_after));
    {   /* ... and into memory without the cache operations */
        volatile uint32_t *ev = (volatile uint32_t *) malloc(JST_EVICT);
        if (ev) { for (uint32_t i = 0; i < JST_EVICT / 4; i += 8) sink += ev[i]; free((void *) (uintptr_t) ev); }
    }
    /* rounds A (per-line maintenance) and B (the whole caches) */
    for (uint32_t round = 0; round < 2; round++) {
        uint32_t wrong = round ? JST_FLUSH : JST_LINE, stale = round ? JST_FLUSH_STALE : JST_LINE_STALE;
        for (uint32_t k = 0; k < 32; k++) {
            volatile uint32_t *f = w + 2 * (k & 15);         /* 16 starts over the window's first lines, even words */
            for (int i = 0; i < 3; i++) sink += f[i];        /* the lines into the D-cache: the stores below dirty them */
            if (!(round && (jit_selftest_inject & 2))) f[0] = 0xE2800000u | (k + 1);   /* add r0, r0, #k+1 */
            f[1] = 0xE0800080u;                               /* add r0, r0, r0, lsl #1 */
            f[2] = JST_BXLR;
            if (round) { jit_flush_caches(); JST_PLUGIN(f, 12); } else jit_write_code((void *) (uintptr_t) f, 12);
            uint32_t r = ((fn_t) (uintptr_t) f)(k);
            if (r == JST_GV) mask |= stale; else if (r != 3 * (2 * k + 1)) mask |= wrong;
            sink += f[0];
            if (!(!round && (jit_selftest_inject & 1))) f[0] = 0xE2400000u | (k + 1);   /* patched: sub r0, r0, #k+1 */
            if (round) { jit_flush_caches(); JST_PLUGIN(f, 4); } else jit_write_code((void *) (uintptr_t) f, 4);
            r = ((fn_t) (uintptr_t) f)(3 * k + 5);
            if (r == JST_GV) mask |= stale; else if (r != 3 * (2 * k + 4)) mask |= wrong;
            /* back to guard pairs for the next start (f is on an even word: f[0..3] are two pairs) */
            f[0] = JST_GUARD; f[1] = JST_BXLR; f[2] = JST_GUARD; f[3] = JST_BXLR;
            if (round) { jit_flush_caches(); JST_PLUGIN(f, 16); } else jit_write_code((void *) (uintptr_t) f, 16);
        }
    }
    /* review-jit2-hw finding 1: part 3 runs code whose freshness only working cache maintenance makes sure of */
    if (mask) { free(raw); return mask; }
    jit_selftest_part3++;
    /* part 3: a real block through the stubs' copy: stub_enter, its checked entry, a word load through stub9_ld32 (a
     * fast TLB entry), an exit through stub_exit_direct and stub_leave; then the same block with the budget used up
     * (stub_hit). Every write through both maintenance paths. The window's guards return through stub_enter's frame. */
    jst_fill(w, win + guard_after, JST_POP);
    jst_both(w, 4 * (win + guard_after));
    for (uint32_t i = 0; i < jit_stubs_bytes / 4; i++) sink += sw[i];
    memcpy(base, (const void *) (uintptr_t) stub_enter, jit_stubs_bytes);
    if (jit_selftest_inject & 4) {   /* replace the actual load in the copy with mov r0, #0 */
        uintptr_t offset = (uintptr_t) &stub9_ld32_load - (uintptr_t) stub_enter;
        *(uint32_t *) (void *) (base + offset) = 0xE3A00000u;
    }
    uint32_t sh = (jit_selftest_stale & 0xFFFF) - 1;      /* (0xFFFF: none) */
    if (sh < stubs / 16) jst_fill(sw + 4 * sh, 4, sh ? JST_POP : JST_BXLR);   /* a stale half line of the copy */
    jst_both(sw, jit_stubs_bytes);
    interp_cpu_t *st = (interp_cpu_t *) (void *) (base + stubs + 4 * (win + guard_after) + 256);
    st = (interp_cpu_t *) (((uintptr_t) st + 31) & ~(uintptr_t) 31);
    memset(st, 0, sizeof *st);
    /* every C path a stub of the copy can call: jst_bad (part 4 puts its own C path in [0]) */
    for (uint32_t k = 0; k < sizeof st->jit_cfn / sizeof st->jit_cfn[0]; k++) st->jit_cfn[k] = (uint32_t) (uintptr_t) jst_bad;
    jst_bad_calls = 0;
    uint32_t *data = (uint32_t *) (void *) (base + stubs + 4 * (win + guard_after));   /* 256 bytes of guest memory */
    for (uint32_t i = 0; i < 64; i++) data[i] = 0x5E1F0000u + i;
    interp_tlbe_t tlbe = (interp_tlbe_t) (uintptr_t) data;   /* page 0: host - guest, fast both ways */
    if (jit_selftest_inject & 32) tlbe |= TLB_RSLOW;          /* (tests: the load reaches a C path, jst_bad) */
    st->tlb = &tlbe;
    st->tlb_n = 1;
    /* the block at window word 4 (dec12 block-head: the two-word head; it was at word 3 with four): its checked entry
     * and the body's first two words are half line 1 (words 4-7), the load's call, its return and the exit's call are
     * half line 2 (words 8-11). bl stub_hit leaves lr = the body, so the body's first word reloads lr with stub_ret0
     * (the literal at word 3, half line 0): a stale half line 2 of `bx lr` guards then returns to C as it did when the
     * head left lr alone, instead of looping on the body (review-jit2-hw finding 1; jit_determinism's stale sweep) */
    uint32_t B = (uint32_t) (uintptr_t) base, P = (uint32_t) (uintptr_t) (w + 4);
    uint32_t off[JS_COUNT];
    for (int k = 0; k < JS_COUNT; k++) off[k] = B + jit_stub_off[k];
    uint32_t code[9], n = 0, ld_site;
    code[n++] = 0x02000000u;                                  /* the block's pc | T word */
    code[n] = jit_enc_b(14, 1, P + 4 * n, off[(jit_selftest_inject & 8) ? JS_EXIT_DIRECT : JS_HIT]); n++;   /* bl stub_hit */
    code[n++] = 0xE51FE014u;                                  /* body: ldr lr, [pc, #-20] (word 3: stub_ret0) */
    code[n++] = 0xE3A00024u;                                  /* mov r0, #0x24 (guest address) */
    ld_site = P + 4 * n;
    code[n] = jit_enc_b(14, 1, P + 4 * n, off[JS_MEM + JM_LD32]); n++;   /* bl stub9_ld32 */
    code[n++] = 0xE1A04000u;                                  /* mov r4, r0: guest r0 = the word */
    code[n++] = 0xE2855001u;                                  /* add r5, r5, #1: guest r1 + 1 */
    code[n] = jit_enc_b(14, 1, P + 4 * n, off[JS_EXIT_DIRECT]); n++;   /* bl stub_exit_direct */
    uint32_t reach = 1;
    for (int k = JS_HIT; k < JS_COUNT; k++) reach &= (uint32_t) jit_b_reach(P, off[k]);
    if (!reach) mask |= JST_REACH;
    sink += w[3]; w[3] = B + (uint32_t) ((uintptr_t) stub_ret0 - (uintptr_t) stub_enter);   /* the ldr's literal: the copy's stub_ret0 */
    for (uint32_t i = 0; i < n; i++) { sink += w[4 + i]; w[4 + i] = code[i]; }
    uint32_t wh = sh - stubs / 16;                            /* a stale half line of the window */
    if (wh < (win + guard_after) / 4) jst_fill(w + 4 * wh, 4, (jit_selftest_stale & 0x10000) ? JST_BXLR : JST_POP);
    jst_both(w, 4 * (win + guard_after));
    typedef uint32_t (*enter_t)(interp_cpu_t *, uint32_t, int32_t);
    enter_t enter = (enter_t) (uintptr_t) off[JS_ENTER];
    static const uint32_t flags[4] = { 0x00000000u, 0xF8000000u, 0x50000000u, 0xA8000000u };
    for (int t = 0; t < 4; t++) {
        for (int i = 0; i < 15; i++) st->r[i] = 0x1000u * (uint32_t) t + 0x11u * (uint32_t) i;
        st->cpsr = flags[t] | 0x0700001Fu;                    /* NZCVQ to the host; bits 26:24 must stay in the word */
        uint32_t reason = enter(st, P + 4, 100);
        if (reason != JX_DIRECT || st->jit_site != P + 4 * n) mask |= JST_STUB_EXIT;
        if (st->r[0] != data[9] || st->r[1] != 0x1000u * (uint32_t) t + 0x11u + 1) mask |= JST_STUB_LOAD;
        for (int i = 2; i < 6; i++) if (st->r[i] != 0x1000u * (uint32_t) t + 0x11u * (uint32_t) i) mask |= JST_STUB_REGS;
        if (st->r[14] != 0x1000u * (uint32_t) t + 0x11u * 14) mask |= JST_STUB_REGS;
        if (st->cpsr != (flags[t] | 0x0700001Fu) || st->jit_budget != 100) mask |= JST_STUB_FLAGS;
        st->jit_site = 0;
        reason = enter(st, P + 4, -1);                        /* the budget is used up: the checked entry leaves */
        if (reason != JX_HIT || st->jit_arg != 0x02000000u || st->jit_site != P + JB_BODY) mask |= JST_STUB_HIT;
    }
    if (jst_bad_calls) mask |= JST_CPATH;                     /* part 3 makes no C call */
    /* part 4 (stage 3): the patch a per-site thunk makes (jit_thunk_try). The page is read-slow now, so the load goes
     * through stub_mem_slow to its C path (jst_cmem here), which writes a 2-word "thunk" at window word 16, then
     * rewrites the site's bl (ld_site) to call it, as jit_thunk_try does: from inside the call the block made,
     * with the block's next word (the return) in the same line. The block goes on with the C path's value; entered
     * again it must run the new bl (the thunk's value, no C path). */
    if (!mask) {
        jst_site = ld_site;
        jst_thunk = (uint32_t) (uintptr_t) (w + 16);
        jst_calls = 0;
        jst_data = data[9];
        st->jit_cfn[0] = (uint32_t) (uintptr_t) jst_cmem;
        tlbe = (interp_tlbe_t) (uintptr_t) data | TLB_RSLOW;
        for (int t = 0; t < 2; t++) {
            st->r[0] = 0;
            uint32_t reason = enter(st, P + 4, 100);
            if (reason != JX_DIRECT || st->r[0] != (t ? 0x5Au : data[9]) || jst_calls != 1 || st->jit_budget != 100) mask |= JST_PATCH;
        }
        if (jst_bad_calls) mask |= JST_CPATH;                 /* (only jit_cfn[0], jst_cmem, may be called) */
    }
    (void) sink;
    free(raw);
    return mask;
#else
    return 0;
#endif
}
int jit_selftest(void) { return jit_selftest_mask() == 0; }
uint32_t jit_selftest_logged(void)
{
    uint32_t m = jit_selftest_mask();
    jit_logf("jit: self-test mask %03x (%s)", (unsigned) m, m ? "FAILED: keep the interpreter" : "passed");
    return m;
}
