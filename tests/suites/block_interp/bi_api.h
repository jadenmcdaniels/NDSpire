/* The block interpreter's unit-test API (src/core/cpu/interp_glue.cpp, CPU=block builds). */
#ifndef BI_API_H
#define BI_API_H
#include <stdint.h>
typedef struct {
    uint32_t r[16];        /* r[15] = address of the next instruction */
    uint32_t cpsr;
    uint32_t usr[16], fiq[7], svc[2], abt[2], irq[2], und[2];
    uint32_t spsr[5];      /* fiq svc abt irq und */
    uint32_t pipe[2];
    uint32_t cycles;
} blk_test_cpu_t;
void *blk_test_open(int block);
void *blk_test_open_fill(int block, int fill);   /* cpu-stubs: the core built on memory of that byte (fill >= 0) */
void blk_test_close(void *c);
int blk_test_tables(void);
uint32_t blk_test_read(void *c, int cpu, uint32_t a, int size);
void blk_test_write(void *c, int cpu, uint32_t a, int size, uint32_t v);
void blk_test_set(void *c, int cpu, const blk_test_cpu_t *s);
void blk_test_get(void *c, int cpu, blk_test_cpu_t *s);
uint32_t blk_test_step(void *c, int cpu);
uint32_t blk_test_stores(void *c, uint32_t *out, uint32_t max);
void blk_test_task(void *c, int task);
void blk_test_irq_regs(void *c, int cpu, uint32_t ime, uint32_t ie, uint32_t irf);
void blk_test_irq_mask(void *c, int cpu, int masked);   /* dec05 arm7-io2: CPSR's I bit alone (blk_test_set resets the time) */
void blk_test_counters(void *c, int cpu, uint64_t *decoded, uint64_t *invalidated, uint64_t *snapshots);
int blk_test_state_save(void *c, const char *path);
int blk_test_state_load(void *c, const char *path);
/* M3b TLB (tests/suites/tlb) */
uintptr_t blk_test_tlb_entry(void *c, int cpu, uint32_t addr, int fill);
uint32_t blk_test_tlb_check(void *c);
void *blk_test_tlb_host(void *c, int cpu, uint32_t addr);
void blk_test_tlb_window(void *c, uint32_t *base, uint32_t *rlen, uint32_t *wlen);
uint64_t blk_test_slow(void *c, int cpu);
/* v2d3: Memory::g2dDue set (2D lines due) or read back, with blk_vram_guard as lineDue / g2dFlushAll do */
void blk_test_g2d_due(void *c, int on);
int blk_test_g2d_due_get(void *c);
void *blk_test_current(void);
int blk_test_dtcm_inline(void);
void blk_test_jit_dump(void *c, int cpu, uint32_t pc_t);
uint32_t blk_test_jit_code(void *c, int cpu, uint32_t pc_t, uint32_t *out, uint32_t max);   /* the block's host words */
/* sdk-leaf: 1 = the live block for pc | T is an SDK leaf's intrinsic (jit_emit.c), 0 = not, -1 = none; the CPU's counts */
int blk_test_jit_sdk(void *c, int cpu, uint32_t pc_t, uint32_t *made, uint32_t *dropped);
void blk_test_jit_summary(void *c);
void blk_test_jit_shadow(void *c);
/* stage 3: the store log of a core off (log 0) or on, and the direct I/O path recomputed; the thunks a CPU made */
void blk_test_jit_iod(void *c, int log);
uint32_t blk_test_jit_thunks(void *c, int cpu);
/* stage 4: thunks on both entries of the live block for pc | T, the block killed: 1 = both entries dead (finding 1 of
 * review-jit3-hw); the register function a thunk would get, 0 = none (finding 3: none for GXFIFO under gxfast) */
int blk_test_jit_kill_entries(void *c, int cpu, uint32_t pc_t);
/* dec12 block-head: the newest compiled copy of pc | T (live or killed) entered at its checked entry (body 0) or body
 * (1) with budget through the arena's stub_enter, the CPU's state put back after; out[9]: reason, site - P, arg, P,
 * in the zone, zone / arena end - block end, NZCVQ bits changed, guest r1 after - before, budget after. 0 = no block */
int blk_test_jit_head(void *c, int cpu, uint32_t pc_t, int32_t budget, int body, uint32_t *out);
/* integ/r1: the JIT word at host address a of the CPU's arena or hot zone (0 outside both), *forwards = forwards made */
uint32_t blk_test_jit_word(void *c, int cpu, uint32_t a, uint32_t *forwards);
uint32_t blk_test_jit_io_thunk(void *c, int cpu, uint32_t a, int size, int store);
/* dec05 io7t: the CPU's live LDM / STM run thunks (jit.c jit_ioblk_try's), which blk_test_jit_thunks counts with the
 * single-access ones */
uint32_t blk_test_jit_ioblk(void *c, int cpu);
uint32_t *blk_test_gxq(void *c, int words);   /* jit_send: the GXFIFO word stage with `words` held; < 0: the next free word */
/* dec05 arm7-io: the time moved on by `cycles` with no CPU running, the events due run in order (returns how many) */
uint32_t blk_test_advance(void *c, uint32_t cycles);
/* stage 6: a hot-zone count started (start 1) / ended with its promotions (0) / nothing (-1) on a CPU; returns the bytes
 * promoted so far, *promoted the blocks */
uint32_t blk_test_jit_heat(void *c, int cpu, int start, uint32_t *promoted);
uint32_t blk_test_jit_zone_room(void *c, int cpu, uint32_t bytes);   /* set remaining bytes, return the old amount */
/* zone14: the sound HLE's wish (want 0 / 1; -1 none) and the next driver entry's handling of it, now. out[8]: the ARM9's
 * lent segment base, end, used; the ARM7's zone base, end, bytes lent; lends, unlends. Returns 1 = lent, -1 no JIT */
int blk_test_jit_lend(void *c, int want, uint32_t *out);
int blk_test_jit_regions(void *c, uint32_t *out, int max);   /* zone14: the mover's regions from the JIT, 4 words each */
uint32_t blk_test_jit_la0(void *c, int cpu);  /* occupied front pairs */
void blk_test_jit_flush(void *c, int cpu);   /* stage 6: the CPU's arena flushed at its next block */
/* stage 5: the store logs of a core off / on (both), HleBios::waitFlags (0 also clears the halt bits), the halt bits,
 * the JIT's HLE IRQ return / entry fast-path counts */
void blk_test_log(void *c, int log);
void blk_test_hle_wait(void *c, int cpu, uint32_t flags);
uint32_t blk_test_halted(void *c, int cpu);
void blk_test_halt(void *c, int cpu, uint32_t bits);   /* (the halt bits set directly: an entry from a halt) */
uint64_t blk_test_irq_get(void *c, int cpu);           /* IME, IE and IF folded (for comparisons) */
uint32_t blk_test_events(void *c);                     /* the events pending (a schedule of an event already due at the
                                                        * head's time does not move the head) */
void blk_test_jit_fast(void *c, int cpu, uint32_t *hle, uint32_t *irq);
uint32_t blk_test_next_event(void *c, uint32_t *global);   /* the next event's time; *global = Core::globalCycles */    /* this block core is the oracle side (store log 0) */   /* M4 JIT: the "jit:" counter lines */
#endif
