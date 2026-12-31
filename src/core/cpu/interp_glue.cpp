/* NooDS side of the M3a block interpreter (built with -DNDS_CPU_BLOCK): copies of NooDS's run loops that step
 * interp_run9/interp_run7 in batches (interpreter.cpp:121-163), the slow paths (Memory::read/write, CP15, HLE BIOS), the
 * state sync with NooDS's Interpreter objects, the hooks NooDS calls (memory.h, memory.cpp, interpreter.cpp) and the
 * lockstep shadow mode. NooDS file:line references are to src/noods/core/. */
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstddef>
#include "core/core.h"
#include "interp.h"
#include "scan_join.h"
#include "interp_ops.h"
#include "cpu_select.h"
#include "noods_tables.h"
#include "devices.h"   /* M4 JIT: nds_log_fn, nds_jit_info_t (review-jit-hw finding 5) */
#include "../jit/jit.h"   /* M4 JIT: attach/detach, lockstep (fenced below) */
#include "../sram/sram.h"   /* M7 level 2: sram_region_t (blk_sram_regions2) */
#include "../sram/core_stack.h"   /* integ/r7: the core's stack's page only while it is registered (cs_lo, cs_len) */
#define SRAM_DATA_DEFAULT 0x5c6u   /* raster-mem, integ/r4, integ/r7: nds_sram_data's default (below, at its definition) */
extern "C" uint32_t nds_sram_data;
extern "C" const void *r3df_arena_at(uint32_t *bytes);   /* (src/video/r3d/r3df.h; raster-census: memlog's arena line) */

extern "C" {
int nds_cpu_block = 1;
int nds_lockstep = 0;
int nds_lockstep_quiet = 0;
int nds_cpu_slices = 0;
uint32_t nds_cpu_quantum = 512;   /* stage 2 fix-up: the largest of 128 / 256 / 512 at which every scene passes (DEVNOTES) */
uint32_t nds_cpu_cache_blocks = 0;
const char *nds_cpu_stats_path = 0;
const char *nds_cpu_evlog_path = 0;
uint32_t nds_cpu_slice_dbg = 0, nds_cpu_slice_lo = 0, nds_cpu_slice_hi = 0;
}
static interp_ctx_t *g_last_ctx;
static Core *g_jit_shadow;   /* M4 JIT lockstep: the core that runs the slice interpreter (store log 0) */

/* Debug (PC builds only): evlog=FILE logs the device events with their times - every scheduler task, every slow
 * I/O store and every I/O load whose value differs from the last one the same CPU read there, IRQ entries - so that
 * exact and slice mode can be compared by the ORDER of events (tools/cpu/evlog_diff.py). */
#ifndef __arm__
#include <unordered_map>
static FILE *g_evlog;
static std::unordered_map<uint32_t, uint32_t> g_evlog_last[2];
static uint32_t g_evlog_frame;
static void evlog_open()
{
    if (g_evlog || !nds_cpu_evlog_path) return;
    g_evlog = fopen(nds_cpu_evlog_path, "w");
    g_evlog_last[0].clear(); g_evlog_last[1].clear();
}
#define EVLOG(...) do { if (g_evlog) fprintf(g_evlog, __VA_ARGS__); } while (0)
#else
#define EVLOG(...) do { } while (0)
static void evlog_open() { }
#endif

#if defined(CPUPROF_TRACE) && !defined(__arm__)
/* Lane cpuprof (dec05, analysis only, never merged): CPUPROF_TRACE=FILE in the environment writes a binary trace of
 * what the guest does (16-byte records: three words, a count, the CPU / mode byte, the type): 'B' a block run by the
 * PC build's stand-in for translated code (jit.c jit_pc_exec: key, sp, lr at its entry, guest instructions run),
 * 'I' an interrupt entry (the pc interrupted, IE & IF, halted), 'Q' the HLE interrupt return, 'S' an HLE SWI (pc,
 * r0, halted after), 'r' / 'w' an I/O access through the slow path (address, value, size in the count), 'F' a
 * frame mark (the frame number), 'm' / 'M' a memory load / store of the interpreter's fast path with
 * CPUPROF_TRACE_MEM=MASK (1 the ARM9's, 2 the ARM7's). tools/cpu/cpu_trace.py reads it. */
struct cpt_rec { uint32_t a, b, c; uint16_t n; uint8_t m, t; };
static FILE *g_cpt;
static int g_cpt_state, g_cpt_mem, g_cpt_live;
extern "C" void cpuprof_trace(int t, int m, uint32_t a, uint32_t b, uint32_t c, uint32_t n)
{
    if (!g_cpt_state) {
        const char *path = getenv("CPUPROF_TRACE"), *mm = getenv("CPUPROF_TRACE_MEM");
        g_cpt = path ? fopen(path, "wb") : 0;
        g_cpt_mem = mm ? atoi(mm) : 0;
        g_cpt_state = 1;
    }
    if (t == 'F') g_cpt_live = 1;
    if (t == 'F' && getenv("CPUPROF_DUMP") && g_last_ctx && !(g_cpt_state & 2)) {
        /* the guest's code as it is in memory (for naming routines; a derived file: build/ only, never committed):
         * "ADDR LEN" header lines then the bytes, for the ARM9's ITCM mirror and main RAM and the ARM7's WRAM */
        FILE *d = fopen(getenv("CPUPROF_DUMP"), "wb");
        Core &core = *(Core *) g_last_ctx->cpu[0].core;
        static const uint32_t rg[][3] = { { 0, 0x01FF8000u, 0x8000u }, { 0, 0x02000000u, 0x400000u }, { 1, 0x037F8000u, 0x18000u } };
        for (int k = 0; d && k < 3; k++) {
            fprintf(d, "%d %08x %u\n", (int) rg[k][0], (unsigned) rg[k][1], (unsigned) rg[k][2]);
            for (uint32_t x = 0; x < rg[k][2]; x++) fputc(core.memory.read<uint8_t>(rg[k][0], rg[k][1] + x), d);
        }
        if (d) fclose(d);
        g_cpt_state |= 2;
    }
    if (!g_cpt || !g_cpt_live) return;
    cpt_rec r = { a, b, c, (uint16_t) (n > 0xFFFF ? 0xFFFF : n), (uint8_t) m, (uint8_t) t };
    fwrite(&r, sizeof r, 1, g_cpt);
}
#define CPT(t, m, a, b, c, n) cpuprof_trace(t, m, a, b, c, n)
#else
#define CPT(t, m, a, b, c, n) do { } while (0)
#endif

typedef struct {
    uint32_t r[16];        /* r[15] = address of the next instruction */
    uint32_t cpsr;
    uint32_t usr[16], fiq[7], svc[2], abt[2], irq[2], und[2];   /* NooDS bank arrays (current mode's values too) */
    uint32_t spsr[5];      /* fiq svc abt irq und */
    uint32_t pipe[2];
    uint32_t cycles;
} blk_test_cpu_t;
int blk_attach(Core *core);
void blk_detach(Core *core);
void blk_sync_out(Core *core);
void blk_sync_in(Core *core);
static uint64_t g_ls_compared, g_ls_divergences;
static uint64_t g_counters_done[2][6];

#define IRQ_MEMO_PART 1
#include "irq_memo_glue.h"
#undef IRQ_MEMO_PART

struct BlkGlue {
    static Interpreter &I(interp_cpu_t *st) { return *(Interpreter *) st->noods; }
    static Core &C(interp_cpu_t *st) { return *(Core *) st->core; }
    static interp_ctx_t *ctx(Core *core) { return (interp_ctx_t *) core->blk; }
    static uint32_t *cpsr_ptr(Interpreter &i) { return &i.cpsr; }
    static uint32_t *cycles_ptr(Interpreter &i) { return &i.cycles; }
    static uint8_t *wram7(Core &c) { return c.memory.wram7; }   /* (M4 JIT stage 3: the code map's place) */

    /* ---- state sync ------------------------------------------------------------------------------------ */
    static uint32_t bank_of(Interpreter &i)
    {
        if (i.registers[13] == &i.registersFiq[5]) return 0x11;
        if (i.registers[13] == &i.registersIrq[0]) return 0x12;
        if (i.registers[13] == &i.registersSvc[0]) return 0x13;
        if (i.registers[13] == &i.registersAbt[0]) return 0x17;
        if (i.registers[13] == &i.registersUnd[0]) return 0x1B;
        return (i.cpsr & 0x1F) == 0x1F ? 0x1F : 0x10;
    }

    /* NooDS -> block: after construction and after a state load */
    static void sync_in(interp_cpu_t *st)
    {
        Interpreter &i = I(st);
        memcpy(st->usr, i.registersUsr, sizeof st->usr);
        memcpy(st->fiq, i.registersFiq, sizeof st->fiq);
        memcpy(st->svc, i.registersSvc, sizeof st->svc);
        memcpy(st->abt, i.registersAbt, sizeof st->abt);
        memcpy(st->irq, i.registersIrq, sizeof st->irq);
        memcpy(st->und, i.registersUnd, sizeof st->und);
        st->spsr_fiq = i.spsrFiq; st->spsr_svc = i.spsrSvc; st->spsr_abt = i.spsrAbt;
        st->spsr_irq = i.spsrIrq; st->spsr_und = i.spsrUnd;
        st->cpsr = i.cpsr;
        st->bank = (uint8_t) bank_of(i);
        for (int r = 0; r < 15; r++) st->r[r] = *i.registers[r];
        uint32_t th = (i.cpsr >> 5) & 1, isz = th ? 2 : 4;
        st->next_pc = i.registersUsr[15] - isz;
        st->resume = 0;
        st->refetch = 1;
        st->snap_n = 0;
        /* NooDS runs pipeline[0], pipeline[1] next (interpreter.cpp:201-214); if they are not what memory holds
         * (code changed after they were fetched), run them from a snapshot */
        uint32_t m0 = fetch_now(st, st->next_pc, isz), m1 = fetch_now(st, st->next_pc + isz, isz);
        if (m0 != i.pipeline[0] || m1 != i.pipeline[1]) {
            st->snap_word[0] = i.pipeline[0];
            st->snap_word[1] = i.pipeline[1];
            st->snap_pc[0] = st->next_pc;
            st->snap_pc[1] = st->next_pc + isz;
            st->snap_n = 2;
        }
        *st->noods_cpsr = st->cpsr;
    }

    static uint32_t fetch_now(interp_cpu_t *st, uint32_t a, uint32_t isz)
    {
        Core &c = C(st);
        return isz == 2 ? c.memory.read<uint16_t>(st->arm7, a) : c.memory.read<uint32_t>(st->arm7, a);
    }

    /* the word NooDS has in pipeline[k] (k = 0 is the next instruction) */
    static uint32_t pipe_word(interp_cpu_t *st, int k, uint32_t isz)
    {
        if (st->snap_n) return st->snap_word[k];
        const interp_rec_t *r = st->resume;
        if (r && r >= st->tmp && r < st->tmp + 4 && r->op != OP_END && !st->refetch) {
            if (k == 0) return r->thumb ? r->hw : r->word;
            if (r[1].op != OP_END) return r[1].thumb ? r[1].hw : r[1].word;
        }
        return fetch_now(st, st->next_pc + (uint32_t) k * isz, isz);
    }

    /* block -> NooDS: before a state save and for lockstep comparisons. The live registers stay where they are. */
    static void sync_out(interp_cpu_t *st)
    {
        Interpreter &i = I(st);
        interp_save_bank(st);
        for (int r = 0; r < 8; r++) st->usr[r] = st->r[r];
        uint32_t th = (st->cpsr >> 5) & 1, isz = th ? 2 : 4;
        memcpy(i.registersUsr, st->usr, sizeof st->usr);
        i.registersUsr[15] = st->next_pc + isz;
        memcpy(i.registersFiq, st->fiq, sizeof st->fiq);
        memcpy(i.registersSvc, st->svc, sizeof st->svc);
        memcpy(i.registersAbt, st->abt, sizeof st->abt);
        memcpy(i.registersIrq, st->irq, sizeof st->irq);
        memcpy(i.registersUnd, st->und, sizeof st->und);
        i.spsrFiq = st->spsr_fiq; i.spsrSvc = st->spsr_svc; i.spsrAbt = st->spsr_abt;
        i.spsrIrq = st->spsr_irq; i.spsrUnd = st->spsr_und;
        i.cpsr = st->cpsr;
        i.swapRegisters(st->bank);
        i.pipeline[0] = pipe_word(st, 0, isz);
        i.pipeline[1] = pipe_word(st, 1, isz);
        i.pcData = nullptr;
    }

    /* ---- run loops: interpreter.cpp:124-163 with batches ------------------------------------------------- */
    static inline void ip_fold_all(Core &core)
    {
        interp_ctx_t *x = ctx(&core);
        if (x && (x->cpu[0].insns | x->cpu[1].insns) >= 0x40000000u) { interp_fold(&x->cpu[0]); interp_fold(&x->cpu[1]); }
    }
    static inline void run_tasks(Core &core)
    {
        ip_fold_all(core);
        core.globalCycles = core.events[0].cycles;
        while (core.events[0].cycles <= core.globalCycles) {
            /* dec05 memo (irq_memo.h): the events dispatched, the SPU's sample event apart (as jit_stubs.S .Ltasks) */
            static_assert(NDS_SPU_SAMPLE == INTERP_TASK_SPU_SAMPLE, "the assembler dispatcher's id of the SPU's event");
            if (core.events[0].task != NDS_SPU_SAMPLE) { interp_ctx_t *mx = ctx(&core); if (mx) mx->cpu[0].memo_ev++; }
#ifndef __arm__
            if (g_evlog) {
                int t = core.events[0].task;
                uint32_t f0 = core.interpreter[0].irf, f1 = core.interpreter[1].irf;
                if (t == NDS_SCANLINE256 || t == NDS_SCANLINE355 || t == NDS_SPU_SAMPLE) {
                    if (t == NDS_SCANLINE256 && core.gpu.readVCount() == 192) {   /* once a frame: where the CPUs are */
                        interp_ctx_t *x = ctx(&core);
                        EVLOG("F %u %u\n", g_evlog_frame++, core.globalCycles);
                        for (int c = 0; c < 2; c++)
                            EVLOG("P%d pc=%x cpsr=%x halted=%x ime=%x ie=%x if=%x cyc=%u %u\n", c ? 7 : 9, x->cpu[c].next_pc,
                                  x->cpu[c].cpsr, (unsigned) core.interpreter[c].halted, (unsigned) core.interpreter[c].ime, (unsigned) core.interpreter[c].ie,
                                  (unsigned) core.interpreter[c].irf, core.interpreter[c].cycles, core.globalCycles);
                    }
                } else EVLOG("T %d %u\n", t, core.globalCycles);
                core.tasks[core.events[0].task]();
                if (core.interpreter[0].irf != f0) EVLOG("IF9 %x %u\n", core.interpreter[0].irf, core.globalCycles);
                if (core.interpreter[1].irf != f1) EVLOG("IF7 %x %u\n", core.interpreter[1].irf, core.globalCycles);
                core.events.erase(core.events.begin());
                continue;
            }
#endif
            core.tasks[core.events[0].task]();
            core.events.erase(core.events.begin());
        }
    }

    /* dec05 memo (irq_memo.h): the token does not outlive an entry from NooDS's run loop, since before one the
     * frontend may have had the machine (a frame's end, a stop request: a poke, a cheat, a mode switch). The PC build's
     * self-check keeps it: there the C driver comes back here at every change of the run mode, which the path's real
     * use never has between two interrupts it applies in a row, and a frame's end is an event that ends the row anyway. */
    static inline void memo_run_enter(void)
    {
#ifndef __arm__
        if (nds_memo == 2) return;
#endif
        g_memo.tok = 0;
    }
    static void run_nds(Core &core) { memo_run_enter(); interp_run_nds_c(ctx(&core)); }
    static void run_single(Core &core, int arm7) { memo_run_enter(); interp_run_single_c(ctx(&core), arm7); }
    /* both CPUs halted (Interpreter::runCoreNone's loop, with this file's dispatcher: it counts the events) */
    static void run_none(Core &core) { memo_run_enter(); while (core.running.exchange(true)) run_tasks(core); }
    /* the C++ drivers until M3c-1 (kept for reference; interp_drive in interp.c is the same loop) */
    static void run_nds_cpp(Core &core)
    {
        interp_ctx_t *x = ctx(&core);
        Interpreter &a9 = core.interpreter[0], &a7 = core.interpreter[1];
        interp_cpu_t *s9 = &x->cpu[0], *s7 = &x->cpu[1];
        uint32_t &g = core.globalCycles;
        while (core.running.exchange(true)) {
            while (core.events[0].cycles > g) {
                uint32_t e = core.events[0].cycles;
                if (g >= a9.cycles) {
                    /* the ARM9 runs alone while its next start is <= the ARM7's and below the next event; at a tie
                     * it runs one instruction and the ARM7 follows at the same time */
                    uint32_t lim = 0;
                    if (g < a7.cycles) lim = a7.cycles >= e ? e : a7.cycles + 1;
                    uint32_t tl = interp_run9(s9, g, lim);
                    a9.cycles = s9->c;
                    if (tl >= a7.cycles) {
                        g = tl;
                        interp_run7(s7, tl, 0);
                        a7.cycles = s7->c;
                    }
                } else if (g >= a7.cycles) {
                    uint32_t lim = a9.cycles < e ? a9.cycles : e;
                    interp_run7(s7, g, lim);
                    a7.cycles = s7->c;
                }
                g = std::min<uint32_t>(a9.cycles, a7.cycles);
            }
            run_tasks(core);
        }
    }

    static void run_single_cpp(Core &core, int arm7)
    {
        interp_ctx_t *x = ctx(&core);
        Interpreter &arm = core.interpreter[arm7];
        interp_cpu_t *s = &x->cpu[arm7];
        uint32_t &g = core.globalCycles;
        while (core.running.exchange(true)) {
            g = std::max(g, arm.cycles);
            while (core.events[0].cycles > arm.cycles) {
                if (arm7) interp_run7(s, g, core.events[0].cycles);
                else interp_run9(s, g, core.events[0].cycles);
                arm.cycles = g = s->c;
            }
            run_tasks(core);
        }
    }

    /* stage 3 (stub_msrcf): where irq_check's three fields are */
    static void irq_ptrs(interp_cpu_t *st)
    {
        Interpreter &i = I(st);
        static_assert(sizeof(i.ime) == 1 && sizeof(i.ie) == 4 && sizeof(i.irf) == 4, "irq_check's fields");
        st->jit_imep = &i.ime;
        st->jit_iep = &i.ie;
        if ((const uint8_t *) &i.irf != (const uint8_t *) &i.ie + JIT_IEP_IF) abort();   /* (the stubs read irf there) */
    }
    static void irq_check(interp_cpu_t *st)
    {
        Core &core = C(st);
        Interpreter &i = I(st);
        if (i.ime && (i.ie & i.irf) && !(st->cpsr & 0x80))
            core.schedule(SchedTask(ARM9_INTERRUPT + st->arm7), (st->arm7 && !core.gbaMode) + 1);
    }

    /* ---- dec05 irq (DEVNOTES "Interrupts and hand-offs in translated code") ----
     * Step 2, stub_hleret's interrupt check (jit_stubs.S; the stub has restored the CPSR and found I clear, IME set and
     * IE & IF not 0, Core::globalCycles is the return word's start time s, and the state block holds r0-r3, r12-r14 and
     * next_pc as the return left them): irq_check schedules ARMx_INTERRUPT at s + 1 (ARM7: s + 2). What follows in the
     * drivers when this CPU runs alone (Core::runMode 1 + arm7: the other one halted) and the queue's head H is later
     * than the return's end c = s + 3 (ARM7: s + 6): the slice ends by rule (*cyc = *g = c); the event is the head and
     * due, alone in its batch (globalCycles = its time; nothing else is due before c); Interpreter::interrupt finds the
     * conditions the stub found (nothing ran in between) and enters; the head is H again; the single loop sets
     * *g = *cyc = c and starts the next slice at c with the deadline H. Entering here instead (jit_hle_irq_enter, the
     * same leaf with the same state, so the same decision and writes) and scheduling nothing leaves the same machine:
     * the stub ends the slice at c as before, the queue is the one the event would have left, the single loop writes
     * *g = c and starts the next slice at c with the deadline H. With both CPUs running the other one's slice would
     * come between the return and the entry and the round's times differ, so not then; with an event due by c (an
     * UPDATE_RUN of a halt the block made included), not then; a leaf that declines writes nothing: the event as
     * before. The halted test is for the reader: a halted CPU has its UPDATE_RUN queued at or before s.
     * The replay's token (irq_memo.h "In a row") needs every interrupt delivery between two of its applications
     * counted in cpu[0].memo_ev: the event this entry replaces would have been, so the entry counts one. (The token
     * could not hold anyway: the CPU entered here has run since, and the token compares both CPUs' times.) */
    /* Step 3, stub_run's event loop at an ARMx_INTERRUPT event (the head, due; the stub found st->jit_irqok & 4): the
     * task's function is NooDS's lambda -> Interpreter::interrupt -> blk_on_interrupt -> BlkGlue::interrupt (with the
     * replay attached, memo_task first, which hands a CPU that is not halted and not being recorded straight to
     * blk_on_interrupt). For a CPU that is not halted and not recorded this is BlkGlue::interrupt's fast branch alone:
     * the conditions, running HBlank replay or the leaf, and unhalt(0) of a running CPU (nothing). 0 = not served here and nothing
     * written: the task's function (a halted CPU, so the replay's hook sees every interrupt taken from halt; a
     * recording; an entry the leaf declines; no HLE BIOS). */
    /* (one function for both, so that both fit the hot stretch: hleret 1 = step 2, 0 = step 3 below) */
    static int irq_fast(interp_cpu_t *st, int hleret)
    {
        Core &core = C(st);
        Interpreter &i = I(st);
        uint32_t a7 = st->arm7;
        if (hleret) {
            if (!((st->jit_irqok & 2) && core.runMode == 1 + a7 && core.events.headCycles > core.globalCycles + (3u << a7))) goto sched;
        } else {
            if (st->memo_rec || i.halted) return 0;   /* (the replay's hook sees every event of a halted or recorded ARM9) */
            if (!(i.ime && (i.ie & i.irf) && !(st->cpsr & 0x80))) return 1;   /* (the conditions no longer hold: nothing) */
            if (!a7 && (i.ie & i.irf) == BIT(1) && running_irq(&core, st)) return 1;
        }
        if (!i.halted && i.bios && (a7 || core.cp15.exceptionAddr) && jit_hle_irq_enter(st, a7 ? 0x3FFFFFCu : core.cp15.dtcmAddr + 0x3FFC)) {
            (&st->jit_nchain)[!hleret]++;   /* (jit_nchain, jit_ntask) */
            /* dec05 memo's rule (irq_memo.h "In a row"): an interrupt delivered outside a dispatched event is counted
             * as the event it replaces (cpu[0]'s count; at its event, hleret 0, the dispatcher has counted it) */
            (st - a7)->memo_ev += (uint32_t) hleret;
            return 1;
        }
        if (!hleret) return 0;
    sched:
        core.schedule(SchedTask(ARM9_INTERRUPT + a7), (a7 && !core.gbaMode) + 1);
        return 0;
    }

    /* Interpreter::interrupt (interpreter.cpp:273-279) on the block state */
    static void interrupt(Core *core, int arm7)
    {
        interp_cpu_t *st = &ctx(core)->cpu[arm7];
        Interpreter &i = core->interpreter[arm7];
        if (i.ime && (i.ie & i.irf) && !(st->cpsr & 0x80)) {
            EVLOG("X%d %x %u\n", arm7 ? 7 : 9, (unsigned) (i.ie & i.irf), core->globalCycles);
            EVLOG("Y%d irq at pc=%x halted=%d cyc=%u other=%d\n", arm7 ? 7 : 9, st->next_pc, i.halted, i.cycles, core->interpreter[!arm7].halted);
            CPT('I', arm7 << 7 | (st->cpsr & 0x1F), st->next_pc, (uint32_t) (i.ie & i.irf), i.halted, 0);
            /* M4 stage 5 step 1: the HLE entry in one leaf when nothing of the general path is needed (jit.c
             * jit_hle_irq_enter; else it writes nothing), then unhalt(0) as below (it touches nothing the leaf reads
             * or writes: the halt bits, NooDS's cycles, an UPDATE_RUN event) */
            if (st->jit && i.bios && (arm7 || core->cp15.exceptionAddr) &&
                jit_hle_irq_enter(st, arm7 ? 0x3FFFFFCu : core->cp15.dtcmAddr + 0x3FFC)) {
                i.unhalt(0);
                return;
            }
            jit_jump_t m;
            if (st->jit) jit_jump_mark(st, &m);   /* (M4 stage 4 step 3) */
            if (i.bios && (arm7 || core->cp15.exceptionAddr)) interp_hle_irq(st);
            else interp_exception(st, 0x18, st->next_pc + 4);
            i.unhalt(0);
            if (st->jit) jit_irq_entered(st, &m);   /* the next slice may start in the handler from the JIT's driver */
        }
    }

    /* ---- M3b TLB ---------------------------------------------------------------------------------------- */
    /* the pointer Memory::read/write use for the 4 KB block holding a (ARM9: with TCM), null = the fallback; above
     * 0x10000000 the ARM9 follows readHigh9/writeHigh9 (memory.cpp), the ARM7 always falls back */
    static inline __attribute__((always_inline)) uint8_t *page_ptr(Core &core, int arm7, uint32_t a, int write)
    {
        Memory &m = core.memory;
        if (a < Memory::MAP_BYTES)
            return arm7 ? (write ? m.writeMap7[a >> 12] : m.readMap7[a >> 12]) : (write ? m.writeMap9A[a >> 12] : m.readMap9A[a >> 12]);
        if (arm7) return nullptr;
        Cp15 &c = core.cp15;
        uint32_t page = a & ~0xFFFu;
        uint8_t *d = nullptr;
        if (!write && (page & 0xFFFF8000u) == 0xFFFF0000u) d = &m.bios9[page & 0xFFFF];
        if (page < c.itcmSize) { if (write ? c.itcmCanWrite : c.itcmCanRead) d = &m.instrTcm[page & 0x7FFF]; }
        else if (page - c.dtcmAddr < c.dtcmSize) { if (write ? c.dtcmCanWrite : c.dtcmCanRead) d = &m.dataTcm[(page - c.dtcmAddr) & 0x3FFF]; }
        return d;
    }
    /* the host arrays whose decoded code is tracked (codepages): a write-fast entry maps only these, so a code page
     * appearing (interp_link_page) finds every entry that maps it in the guest ranges of code_page below */
    static inline __attribute__((always_inline)) int tracked(Memory &m, const uint8_t *h, size_t n)
    {
#define TR(a) if (h >= (a) && h + n <= (a) + sizeof(a)) return 1;
        TR(m.ram) TR(m.wram) TR(m.instrTcm) TR(m.dataTcm) TR(m.wram7)
        TR(m.vramA) TR(m.vramB) TR(m.vramC) TR(m.vramD) TR(m.vramE) TR(m.vramF) TR(m.vramG) TR(m.vramH) TR(m.vramI)
#undef TR
        return 0;
    }
    /* M7 level 2 (src/core/sram/sram.c core_regions, FINDINGS Part 38: the budget): the dynamic mapping's pages beyond
     * the arenas' zones, most model ms per page first: the ARM9 CPU state's hot lines (the context's allocation has a
     * page before it: blk_attach), the 3D engine's first lines, the scheduler's (the Core's blk, events, tasks,
     * globalCycles), the ARM7 CPU state's, the divider's and the DMA's. Each region is the whole page around those lines
     * and is given only when they lie wholly inside the context's allocation or the Core: made at the open (and a
     * reset), freed at the close (or a reset) after the mapping is taken down, never a DMA buffer (the state's parts
     * are, as file buffers: noods_core.cpp SramIoHold takes the mapping down around every state save and load). */
    static int sram_regions2(interp_ctx_t *x, sram_region_t *out, int max)
    {
        Core *c = x ? (Core *) x->cpu[0].core : 0;
        int n = 0;
        if (!c) return 0;
        auto add = [&](const void *lo, size_t len, uint32_t maxp, const void *obj, size_t objlen) {
            uintptr_t a = (uintptr_t) lo & ~(uintptr_t) 0xFFF, e = ((uintptr_t) lo + len + 0xFFF) & ~(uintptr_t) 0xFFF;
            if (maxp == 1) {   /* the page that holds most of the lines (after master 339e327 the ARM9's state lay 96 bytes
                                * in one page and 608 in the next, and the first was taken: sram.c sram_region_page) */
                a = sram_region_page((uint32_t) (uintptr_t) lo, (uint32_t) len);
                e = a + 4096;
            }
            if (n >= max || a < (uintptr_t) obj || e > (uintptr_t) obj + objlen) return;
            out[n].va = (uint32_t) a;
            out[n].len = (uint32_t) (e - a);
            out[n].max_pages = maxp;
            out[n].dynamic = 1;
            n++;
        };
        size_t ctx_len = (size_t) ((const char *) (x + 1) - (const char *) x->raw);
        /* integ/r4 (raster-mem review note 1): the Core's allocation as new_core recorded it (devices.h noods_core_tail:
         * g_core's NOODS_CORE_TAIL, 0 for any other Core), so a tail-less Core's pages past sizeof(Core), its rows
         * block among them, are refused by add's bound instead of covering the next heap chunk */
        const size_t core_len = sizeof *c + noods_core_tail(c);
        const uint32_t keep = nds_sram_data;   /* (raster-mem: which of the regions below; default SRAM_DATA_DEFAULT,
                                                 * others for measurements) */
        /* perf/core-stack: the core's own stack's top page (devices.h noods_core_stack, core_stack.h): a frame's
         * scheduler loop and everything it calls, the translated code's frames included, down to its first 4 KB. First
         * of the data pages (the most model ms a page: FINDINGS Parts 73-74); only g_core has the stack (its tail) */
        if ((keep & 1024) && noods_core_tail(c) && cs_len &&
            cs_lo == noods_core_stack(c, sizeof *c))   /* (integ/r7: only while it is the registered stack: corestack=0) */
            add((const void *) (noods_core_stack(c, sizeof *c) + NOODS_STACK_BYTES - 4096u), 4096u, 1, c, core_len);
        if (keep & 1) add(&x->cpu[0], offsetof(interp_cpu_t, htab), 2, x->raw, ctx_len);
        else if (keep & 128) add(&x->cpu[0], offsetof(interp_cpu_t, htab), 1, x->raw, ctx_len);   /* (its first page) */
        if (keep & 2) add(&c->gpu3D, 0x400, 1, c, core_len);
        if (keep & 4)   /* (perf/core-stack, after perf/sram-rank: core.h's run from events to the timers, before Spu;
                         * g_core puts events at a page boundary, so this page holds Spu's first 0xb68 bytes too: bit
                         * 256 names the same page) */
            add(&c->events, (const char *) &c->spu - (const char *) &c->events, 1, c, core_len);
        if (keep & 8) add(&x->cpu[1], 4096u, 1, x->raw, ctx_len);
        if (keep & 16)
            add(&c->divSqrt, (const char *) (&c->dma + 1) - (const char *) &c->divSqrt, 1, c, core_len);
        /* raster-mem: the 3D raster's rows block (devices.h noods_rows_block: page-aligned in the Core's tail, its two
         * pages wholly inside the allocation), whether or not the raster uses it now (headless r3drows=0) */
        if (keep & 32)
            add((const void *) noods_rows_block(c, sizeof *c), NOODS_ROWS_BYTES, NOODS_ROWS_BYTES / 4096u, c, core_len);
        else if (keep & 64)   /* (its first page only: the default) */
            add((const void *) noods_rows_block(c, sizeof *c), 4096u, 1, c, core_len);
        /* integ/r4: the sound unit's first lines (Spu's buffer pointers, ADPCM state, channel timers and registers, the
         * mixer's per-channel records), read and written by the mixer every sample in every game that plays sound: the
         * page holding most of Spu's first 0x600 bytes (in the model 70-83 % of that page's read misses lie in them and
         * 97-100 % in the Spu; budget runs rq0 / rq1) */
        if (keep & 256) add(&c->spu, 0x600u, 1, c, core_len);
        return n;
    }
    /* M7 sram1: where the core's objects are, one "mem: NAME ADDR SIZE" line each (headless memlog=1): the miss ranking
     * by 4 KB page (tools/speed/sram_pages.py) names the data pages with them */
    static void mem_log(Core *c)
    {
#define ML(name, p, n) fprintf(stderr, "mem: %s %08x %u\n", name, (unsigned) (uintptr_t) (p), (unsigned) (n));
#define MM(x) ML("core." #x, &c->x, sizeof c->x)
        ML("core", c, sizeof *c);
        MM(actionReplay) MM(cartridgeGba) MM(cartridgeNds) MM(cp15) MM(divSqrt) MM(dldi) MM(dma) MM(gpu)
        MM(gpu2D[0]) MM(gpu2D[1]) MM(gpu3D) MM(gpu3DRenderer) MM(hleArm7) MM(hleBios) MM(input) MM(interpreter[0])
        MM(interpreter[1]) MM(ipc) MM(rtc) MM(saveStates) MM(spi) MM(spu) MM(timers) MM(wifi) MM(events)
        MM(tasks) MM(globalCycles)
        MM(gpu.scratchRow)   /* (v2d3 / draw5: the row a late 2D line is composed in, meant to stay in the D-cache) */
        MM(gpuTurn)          /* (dec05 twod: GpuTurn, its rows the ones a late line is composed in while turning) */
        ML("core.r3drows", noods_rows_block(c, sizeof *c), NOODS_ROWS_BYTES)   /* (raster-mem: the 3D rows block) */
        { uint32_t n = 0; const void *a = r3df_arena_at(&n);   /* (raster-census: the decoded textures) */
          if (a) ML("r3df.arena", a, n) }
        Memory &m = c->memory;
#define MA(x) ML("mem." #x, m.x, sizeof m.x)
        MA(bios9) MA(bios7) MA(gbaBios) MA(ram) MA(wram) MA(instrTcm) MA(dataTcm) MA(wram7) MA(wifiRam) MA(vramA) MA(vramB)
        MA(vramC) MA(vramD) MA(vramE) MA(vramF) MA(vramG) MA(vramH) MA(vramI) MA(readMap9A) MA(readMap9B) MA(readMap7)
        MA(writeMap9A) MA(writeMap9B) MA(writeMap7) MA(palette) MA(oam) MA(palShadow)
        ML("mem.rest", &m.palGen, (const char *) (&m + 1) - (const char *) &m.palGen);
        interp_ctx_t *x = ctx(c);
        if (!x) return;
        ML("blk.ctx", x, sizeof *x);
        ML("blk.codepages", x->codepages, x->mempages);
        for (int k = 0; k < 2; k++) {
            interp_cpu_t *st = &x->cpu[k];
            char n[48];
#define MC(lbl, p, sz) do { snprintf(n, sizeof n, "blk%d.%s", k ? 7 : 9, lbl); ML(n, p, sz); } while (0)
            MC("hot", st, offsetof(interp_cpu_t, snap_word));
            MC("banks", st->snap_word, offsetof(interp_cpu_t, jit_la) - offsetof(interp_cpu_t, snap_word));
            MC("la", st->jit_la, sizeof st->jit_la);
            MC("htab", st->htab, sizeof st->htab);
            MC("tail", &st->blocks, sizeof *st - offsetof(interp_cpu_t, blocks));
            MC("blocks", st->blocks, (size_t) st->maxblocks * sizeof(interp_blk_t));
            MC("recs", st->recs, (size_t) st->maxrecs * sizeof(interp_rec_t));
            MC("tlb", st->tlb, (size_t) st->tlb_n * sizeof(interp_tlbe_t));
            MC("page_head", st->page_head, (size_t) x->mempages * 4);
            MC("gmask", st->gmask, (size_t) x->mempages * sizeof *st->gmask);
#undef MC
        }
        jit_mem_log(x);
#undef MA
#undef MM
#undef ML
    }
    /* memory.h puts the host arrays first, each a multiple of 4 KB: a code-bitmap page holds one array only */
    static void layout_checks()
    {
        static_assert(offsetof(Memory, bios9) == 0, "host arrays first in Memory");
        static_assert(sizeof(Memory::bios9) % 4096 == 0 && sizeof(Memory::ram) % 4096 == 0 && sizeof(Memory::wram) % 4096 == 0 &&
                      sizeof(Memory::instrTcm) % 4096 == 0 && sizeof(Memory::dataTcm) % 4096 == 0 &&
                      sizeof(Memory::wram7) % 4096 == 0 && sizeof(Memory::wifiRam) % 4096 == 0 &&
                      sizeof(Memory::vramE) % 4096 == 0 && sizeof(Memory::vramF) % 4096 == 0 &&
                      sizeof(Memory::vramH) % 4096 == 0 && sizeof(Memory::vramI) % 4096 == 0, "4 KB arrays");
        static_assert(offsetof(Memory, vramI) + sizeof(Memory::vramI) == offsetof(Memory, vramA) + 4 * 0x20000 + 0x10000 + 3 * 0x4000 + 0x8000,
                      "VRAM banks contiguous");
    }
    static int has_code(interp_cpu_t *st, const uint8_t *h, size_t n)
    {
        uintptr_t o = (uintptr_t) (h - st->membase);
        for (uintptr_t p = o >> 12; p <= (o + n - 1) >> 12; p++) if (p < st->mempages && st->codepages[p]) return 1;
        return 0;
    }
    static void tlb_fill(interp_cpu_t *st, uint32_t i)
    {
        st->tlb[i] = tlb_compute(st, i);
        st->st.tlb_fills++;
        if (i - (0x6000000u >> 14) < 0x400u && !st->arm7) {   /* v2d3: the ARM9's VRAM entries filled (blk_vram_guard) */
            interp_ctx_t *x = st->ctx;
            if (x->vram_nfill < sizeof x->vram_fill / sizeof x->vram_fill[0]) x->vram_fill[x->vram_nfill] = (uint16_t) i;
            if (x->vram_nfill < 255) x->vram_nfill++;
            /* Writable 2D VRAM TLB entry (0x06000000..0x067FFFFF): direct stores bypass Memory::write until blk_vram_guard */
            if (!(st->tlb[i] & TLB_WSLOW) && (i - (0x6000000u >> 14)) < 0x200u)
                C(st).memory.vramWriteGen[(i >> 7) & 1]++;
        }
    }
    static interp_tlbe_t tlb_compute(interp_cpu_t *st, uint32_t i)
    {
        Core &core = C(st);
        int arm7 = st->arm7;
        uint32_t g = i << 14;
        uint8_t *r0 = page_ptr(core, arm7, g, 0), *w0 = page_ptr(core, arm7, g, 1);
        int rf = r0 != nullptr, wf = w0 != nullptr;
        for (uint32_t k = 1; k < 4; k++) {
            uint8_t *r = page_ptr(core, arm7, g + k * 0x1000, 0), *w = page_ptr(core, arm7, g + k * 0x1000, 1);
            if (!r || r != r0 + k * 0x1000) rf = 0;
            if (!w || w != w0 + k * 0x1000) wf = 0;
        }
        if (wf && (!tracked(core.memory, w0, 0x4000) || has_code(st, w0, 0x4000))) wf = 0;
        if (wf && !arm7 && core.memory.g2dDue && w0 >= core.memory.vramA && w0 < core.memory.vramI + sizeof core.memory.vramI)
            wf = 0;   /* v2d3: 2D lines are due: VRAM stores take Memory::write, which draws them first */
        if (rf && wf && r0 != w0) wf = 0;
        uint8_t *h = rf ? r0 : wf ? w0 : nullptr;
        interp_tlbe_t e = TLB_SLOW;
#ifdef IP_TLB_REL
        if (h && (h < st->membase || h + 0x4000 > st->membase + sizeof(Memory))) h = nullptr;   /* 32-bit offsets only */
#endif
        if (h) {
            interp_tlbe_t bias = (interp_tlbe_t) ((uintptr_t) h - INTERP_TLB_BASE(st)) - g;
            if (!(bias & 7) && bias) e = bias | (rf ? 0 : TLB_RSLOW) | (wf ? 0 : TLB_WSLOW);
        }
        return e;
    }
    /* filled entries of [lo, hi) whose host range overlaps [h0, h1) become unfilled */
    static void tlb_unmap_host(interp_cpu_t *st, uint64_t lo, uint64_t hi, uintptr_t h0, uintptr_t h1)
    {
        uint64_t first = lo >> 14, last = (hi + 0x3FFF) >> 14;
        if (last > st->tlb_n) last = st->tlb_n;
        for (uint64_t i = first; i < last; i++) {
            interp_tlbe_t e = st->tlb[i];
            if (e == TLB_UNFILLED || e == TLB_SLOW) continue;
            uintptr_t hs = INTERP_TLB_BASE(st) + (uint32_t) ((e & ~7u) + ((uint32_t) i << 14));
            if (hs < h1 && hs + 0x4000 > h0) st->tlb[i] = TLB_UNFILLED;
        }
        st->st.tlb_code_scans++;
    }
    /* host page p of the Memory object started or stopped holding code: the entries mapping it refill */
    static void code_page(interp_ctx_t *x, uint32_t p)
    {
        interp_cpu_t *s9 = &x->cpu[0], *s7 = &x->cpu[1];
        Core &core = C(s9);
        Memory &m = core.memory;
        uintptr_t h0 = (uintptr_t) s9->membase + ((uintptr_t) p << 12), h1 = h0 + 0x1000;
        auto in = [&](const uint8_t *a, size_t n) { return h0 < (uintptr_t) a + n && h1 > (uintptr_t) a; };
        if (in(m.ram, sizeof m.ram)) {
            for (int c = 0; c < 2; c++)
                tlb_unmap_host(&x->cpu[c], 0x2000000, 0x3000000, h0, h1);
        }
        if (in(m.wram, sizeof m.wram)) { tlb_unmap_host(s9, 0x3000000, 0x4000000, h0, h1); tlb_unmap_host(s7, 0x3000000, 0x3800000, h0, h1); }
        if (in(m.wram7, sizeof m.wram7)) tlb_unmap_host(s7, 0x3000000, 0x4000000, h0, h1);
        if (in(m.instrTcm, sizeof m.instrTcm)) tlb_unmap_host(s9, 0, core.cp15.itcmSize, h0, h1);
        if (in(m.dataTcm, sizeof m.dataTcm)) {
            uint64_t lo = core.cp15.dtcmAddr, hi = lo + core.cp15.dtcmSize;
            if (hi > 0x100000000ull) tlb_unmap_host(s9, 0, hi - 0x100000000ull, h0, h1);   /* wraps */
            tlb_unmap_host(s9, lo, hi, h0, h1);
            dtcm_window(s9);
        }
        if (in(m.vramA, (size_t) (m.vramI + sizeof m.vramI - m.vramA))) {
            tlb_unmap_host(s9, 0x6000000, 0x7000000, h0, h1);
            tlb_unmap_host(s7, 0x6000000, 0x7000000, h0, h1);
        }
    }
#line 646 // (issue #115: the line pgo/ knows what follows by)
    /* the DTCM window: CP15's DTCM where the maps agree with it (ITCM not over it, readable / writable, no code) */
    static void dtcm_window(interp_cpu_t *st)
    {
        st->dtcm_rlen = st->dtcm_wlen = 0;
        if (st->arm7) return;
        Core &core = C(st);
        Cp15 &c = core.cp15;
        Memory &m = core.memory;
        uint32_t base = c.dtcmAddr, size = c.dtcmSize;
        st->dtcm_base = base;
        st->dtcm_host = m.dataTcm;
        if (!size || size > 0x100000 || (uint64_t) base + size > 0x100000000ull || base < c.itcmSize) return;
        int r = c.dtcmCanRead, w = c.dtcmCanWrite;
        for (uint32_t o = 0; o < size && (r || w); o += 0x1000) {
            uint8_t *want = &m.dataTcm[o & 0x3FFF];
            if (page_ptr(core, 0, base + o, 0) != want) r = 0;
            if (page_ptr(core, 0, base + o, 1) != want) w = 0;
        }
        if (w && has_code(st, m.dataTcm, sizeof m.dataTcm)) w = 0;
        st->dtcm_rlen = r ? size : 0;
        st->dtcm_wlen = w ? size : 0;
    }

    /* ---- lockstep: both cores stepped one guest instruction at a time ---------------------------------- */
    struct Stepper {
        Core *core;
        int block;
        int state;      /* 0 top of runCore, 1 inner check, 2 ARM7 check, 3 g update */
        int mode;       /* 0 none, 1 nds, 2 single ARM9, 3 single ARM7 (ARM7 shift 1) */
        int last_cpu;
        uint32_t last_pc, last_word;
    };
    enum { ST_INSN, ST_TASKS, ST_RETURN };

    static int mode_of(Core *core)
    {
        if (core->runFunc == &Interpreter::runCoreNone) return 0;
        if (core->runFunc == &Interpreter::runCoreNds) return 1;
        if (core->runFunc == &Interpreter::runCoreSingle<false, 0>) return 2;
        return 3;
    }

    /* one instruction on cpu at time g; returns the global-cycle increment */
    static uint32_t exec(Stepper &s, int cpu, uint32_t g)
    {
        Interpreter &i = s.core->interpreter[cpu];
        if (!s.block) {
            uint32_t th = (i.cpsr >> 5) & 1;
            s.last_pc = i.registersUsr[15] - (th ? 2 : 4);
            s.last_word = i.pipeline[0];
            int n = i.stepOpcode();
            return (uint32_t) n << (cpu ? 1 : 0);
        }
        interp_cpu_t *st = &ctx(s.core)->cpu[cpu];
        s.last_pc = st->next_pc;
        if (cpu) interp_run7(st, g, 0); else interp_run9(st, g, 0);
        return st->c - g;
    }

    static int step(Stepper &s)
    {
        Core &core = *s.core;
        uint32_t &g = core.globalCycles;
        Interpreter &a9 = core.interpreter[0], &a7 = core.interpreter[1];
        for (;;) {
            switch (s.state) {
            case 0:
                if (!core.running.exchange(true)) return ST_RETURN;
                s.mode = mode_of(&core);
                if (s.mode == 2 || s.mode == 3) { Interpreter &a = core.interpreter[s.mode == 3]; g = std::max(g, a.cycles); }
                s.state = 1;
                continue;
            case 1:
                if (s.mode == 0) { run_tasks(core); s.state = 0; return ST_TASKS; }
                if (s.mode >= 2) {
                    int cpu = s.mode == 3;
                    Interpreter &a = core.interpreter[cpu];
                    if (core.events[0].cycles > a.cycles) {
                        uint32_t n = exec(s, cpu, g);
                        a.cycles = (g += n);
                        s.last_cpu = cpu;
                        return ST_INSN;
                    }
                    run_tasks(core); s.state = 0; return ST_TASKS;
                }
                if (!(core.events[0].cycles > g)) { run_tasks(core); s.state = 0; return ST_TASKS; }
                s.state = 2;
                if (g >= a9.cycles) { a9.cycles = g + exec(s, 0, g); s.last_cpu = 0; return ST_INSN; }
                continue;
            case 2:
                s.state = 3;
                if (g >= a7.cycles) { a7.cycles = g + exec(s, 1, g); s.last_cpu = 1; return ST_INSN; }
                continue;
            default:
                g = std::min<uint32_t>(a9.cycles, a7.cycles);
                s.state = 1;
                continue;
            }
        }
    }

    /* ---- unit-test helpers ---- */
    static int check_tables()
    {
        int bad = 0;
#define H(name, id) if (Interpreter::armInstrs[i] == &Interpreter::name && noods_arm_tab[i] != (id)) bad++;
#define HT(name, id) if (Interpreter::thumbInstrs[i] == &Interpreter::name && noods_thumb_tab[i] != (id)) bad++;
        for (int i = 0; i < 4096; i++) {
            int seen = 0;
#define HS(name, id) if (Interpreter::armInstrs[i] == &Interpreter::name) seen++;
            NOODS_ARM_HANDLERS(HS)
            if (seen != 1) bad++;
            NOODS_ARM_HANDLERS(H)
        }
        for (int i = 0; i < 1024; i++) { NOODS_THUMB_HANDLERS(HT) }
#undef H
#undef HT
#undef HS
        return bad;
    }
    static void test_set(Core *c, int cpu, const blk_test_cpu_t *s)
    {
        Interpreter &i = c->interpreter[cpu];
        memcpy(i.registersUsr, s->usr, sizeof i.registersUsr);
        memcpy(i.registersFiq, s->fiq, sizeof i.registersFiq);
        memcpy(i.registersSvc, s->svc, 8); memcpy(i.registersAbt, s->abt, 8);
        memcpy(i.registersIrq, s->irq, 8); memcpy(i.registersUnd, s->und, 8);
        i.spsrFiq = s->spsr[0]; i.spsrSvc = s->spsr[1]; i.spsrAbt = s->spsr[2]; i.spsrIrq = s->spsr[3]; i.spsrUnd = s->spsr[4];
        i.cpsr = s->cpsr;
        i.swapRegisters(s->cpsr);
        for (int r = 0; r < 15; r++) *i.registers[r] = s->r[r];
        uint32_t isz = (s->cpsr & 0x20) ? 2 : 4;
        i.registersUsr[15] = s->r[15] + isz;
        i.pipeline[0] = fetch_raw(c, cpu, s->r[15], isz);
        i.pipeline[1] = fetch_raw(c, cpu, s->r[15] + isz, isz);
        i.pcData = nullptr;
        i.cycles = 0;
        c->globalCycles = 0;
        if (c->blk) sync_in(&ctx(c)->cpu[cpu]);
    }
    static uint32_t fetch_raw(Core *c, int cpu, uint32_t a, uint32_t isz)
    {
        return isz == 2 ? c->memory.read<uint16_t>(cpu, a) : c->memory.read<uint32_t>(cpu, a);
    }
    static void test_get(Core *c, int cpu, blk_test_cpu_t *s)
    {
        Interpreter &i = c->interpreter[cpu];
        if (c->blk) sync_out(&ctx(c)->cpu[cpu]);
        for (int r = 0; r < 15; r++) s->r[r] = *i.registers[r];
        uint32_t isz = (i.cpsr & 0x20) ? 2 : 4;
        s->r[15] = i.registersUsr[15] - isz;
        s->cpsr = i.cpsr;
        memcpy(s->usr, i.registersUsr, sizeof s->usr);
        s->usr[15] = s->r[15];
        memcpy(s->fiq, i.registersFiq, sizeof s->fiq);
        memcpy(s->svc, i.registersSvc, 8); memcpy(s->abt, i.registersAbt, 8);
        memcpy(s->irq, i.registersIrq, 8); memcpy(s->und, i.registersUnd, 8);
        s->spsr[0] = i.spsrFiq; s->spsr[1] = i.spsrSvc; s->spsr[2] = i.spsrAbt; s->spsr[3] = i.spsrIrq; s->spsr[4] = i.spsrUnd;
        s->pipe[0] = i.pipeline[0]; s->pipe[1] = i.pipeline[1];
        s->cycles = i.cycles;
    }
    static uint32_t test_step(Core *c, int cpu)
    {
        c->globalCycles = 0;
        if (!c->blk) return (uint32_t) c->interpreter[cpu].stepOpcode();
        interp_cpu_t *st = &ctx(c)->cpu[cpu];
        if (ctx(c)->jit) return jit_test_run(st, 0) >> cpu;   /* M4 JIT: the block at next_pc (tests cut it to 1 record) */
        if (cpu) interp_run7(st, 0, 0); else interp_run9(st, 0, 0);
        return st->c >> cpu;
    }
    static void test_irq(Core *c, int cpu, uint32_t ime, uint32_t ie, uint32_t irf)
    {
        Interpreter &i = c->interpreter[cpu];
        i.ime = (uint8_t) ime; i.ie = ie; i.irf = irf;
    }
    static void test_irq_mask(Core *c, int cpu, int masked)   /* (the I bit alone: unlike test_set, the time stays) */
    {
        Interpreter &i = c->interpreter[cpu];
        i.cpsr = (i.cpsr & ~0x80u) | (masked ? 0x80u : 0u);
        if (c->blk) ctx(c)->cpu[cpu].cpsr = (ctx(c)->cpu[cpu].cpsr & ~0x80u) | (masked ? 0x80u : 0u);
    }

    struct WLog { uint32_t addr, size, value, arm7; };
    static WLog *g_log[2];
    static uint32_t g_log_n[2], g_log_cap;

    static int log_index(Core *core) { return core->blk && core != g_jit_shadow ? 1 : 0; }

    static void log_store(Core *core, int arm7, uint32_t addr, int size, uint32_t value)
    {
        int k = log_index(core);
        if (!g_log_cap) return;
        if (g_log_n[k] < g_log_cap) g_log[k][g_log_n[k]] = WLog { addr, (uint32_t) size, value, (uint32_t) arm7 };
        g_log_n[k]++;
    }

    static void dump_cpu(const char *who, Interpreter &i, uint32_t next_pc)
    {
        fprintf(stderr, "  %s: pc %08x cpsr %08x cycles %u halted %u\n   ", who, next_pc, i.cpsr, i.cycles, i.halted);
        for (int r = 0; r < 15; r++) fprintf(stderr, " r%d=%08x", r, *i.registers[r]);
        fprintf(stderr, "\n");
    }

    /* compare cpu after one step; returns 0 if equal */
    static int compare(Stepper &a, Stepper &b, int cpu)
    {
        Core &ca = *a.core, &cb = *b.core;
        interp_cpu_t *st = &ctx(&cb)->cpu[cpu];
        Interpreter &ia = ca.interpreter[cpu], &ib = cb.interpreter[cpu];
        sync_out(st);
        const char *why = 0;
        uint32_t tha = (ia.cpsr >> 5) & 1;
        uint32_t pca = ia.registersUsr[15] - (tha ? 2 : 4);
        if (ia.cpsr != ib.cpsr) why = "cpsr";
        else if (pca != st->next_pc) why = "pc";
        else if (ia.cycles != ib.cycles) why = "cycles";
        else if (ca.globalCycles != cb.globalCycles) why = "globalCycles";
        else if (ia.halted != ib.halted) why = "halted";
        for (int r = 0; r < 15 && !why; r++) if (*ia.registers[r] != *ib.registers[r]) why = "register";
        if (!why && memcmp(ia.registersUsr, ib.registersUsr, 15 * 4)) why = "usr bank";
        if (!why && memcmp(ia.registersFiq, ib.registersFiq, sizeof ia.registersFiq)) why = "fiq bank";
        if (!why && (memcmp(ia.registersSvc, ib.registersSvc, 8) || memcmp(ia.registersIrq, ib.registersIrq, 8) ||
                     memcmp(ia.registersAbt, ib.registersAbt, 8) || memcmp(ia.registersUnd, ib.registersUnd, 8))) why = "banks";
        if (!why && (ia.spsrSvc != ib.spsrSvc || ia.spsrIrq != ib.spsrIrq || ia.spsrFiq != ib.spsrFiq ||
                     ia.spsrAbt != ib.spsrAbt || ia.spsrUnd != ib.spsrUnd)) why = "spsr";
        if (!why && (ia.pipeline[0] != ib.pipeline[0] || ia.pipeline[1] != ib.pipeline[1])) why = "pipeline";
        if (!why && g_log_n[0] != g_log_n[1]) why = "store count";
        for (uint32_t k = 0; !why && k < g_log_n[0] && k < g_log_cap; k++) {
            WLog &x = g_log[0][k], &y = g_log[1][k];
            if (x.addr != y.addr || x.size != y.size || x.value != y.value || x.arm7 != y.arm7) why = "store";
        }
        g_ls_compared++;
        if (!why) { g_log_n[0] = g_log_n[1] = 0; return 0; }
        g_ls_divergences++;
        fprintf(stderr, "lockstep: DIVERGENCE (%s) on ARM%d after the instruction at %08x (word %08x, %s, mode %02x), "
                "instruction %llu compared\n", why, cpu ? 7 : 9, a.last_pc, a.last_word, tha ? "thumb" : "arm",
                ia.cpsr & 0x1F, (unsigned long long) g_ls_compared);
        dump_cpu("noods", ia, pca);
        dump_cpu("block", ib, st->next_pc);
        fprintf(stderr, "  pipeline noods %08x %08x block %08x %08x; globalCycles %u / %u\n", ia.pipeline[0],
                ia.pipeline[1], ib.pipeline[0], ib.pipeline[1], ca.globalCycles, cb.globalCycles);
        for (int k = 0; k < 2; k++) {
            fprintf(stderr, "  stores (%s, %u):", k ? "block" : "noods", g_log_n[k]);
            for (uint32_t j = 0; j < g_log_n[k] && j < 8; j++)
                fprintf(stderr, " [%08x]%u=%08x", g_log[k][j].addr, g_log[k][j].size, g_log[k][j].value);
            fprintf(stderr, "\n");
        }
        g_log_n[0] = g_log_n[1] = 0;
        return 1;
    }
#define IRQ_MEMO_PART 2
#include "irq_memo_glue.h"
#undef IRQ_MEMO_PART
};
BlkGlue::WLog *BlkGlue::g_log[2];
#define IRQ_MEMO_PART 3
#include "irq_memo_glue.h"
#undef IRQ_MEMO_PART
uint32_t BlkGlue::g_log_n[2], BlkGlue::g_log_cap;

/* ---- hooks called by NooDS ---------------------------------------------------------------------------- */
void interp_run_nds(Core &core) { BlkGlue::run_nds(core); }
void interp_run_single(Core &core, int arm7) { BlkGlue::run_single(core, arm7); }
void interp_run_none(Core &core) { BlkGlue::run_none(core); }
void blk_on_interrupt(Core *core, int arm7) { BlkGlue::interrupt(core, arm7); }
void blk_on_code_write(Core *core, uint8_t *data, int size, uint32_t value)
{
    if (!core->blk) return;
    interp_ctx_t *x = BlkGlue::ctx(core);
    uint32_t page = (uint32_t) ((uintptr_t) (data - (uint8_t *) &core->memory) >> 12);
    if (page < x->mempages && (x->codepages[page] & 0x04u)) {
        core->gpu3D.invalidateDlPage(page);
        x->codepages[page] &= (uint8_t) ~0x04u;
        if (!x->codepages[page]) BlkGlue::code_page(x, page);
    }
    if (page < x->mempages && (x->codepages[page] & 0x03u))
        interp_code_write(x, data, size, value);
}
void blk_dl_mark_pages(Core *core, uint32_t p0, uint32_t p1)
{
    if (!core->blk) return;
    interp_ctx_t *x = BlkGlue::ctx(core);
    for (uint32_t p = p0; p <= p1 && p < x->mempages; p++) {
        uint8_t was = x->codepages[p];
        if (!(was & 0x04u)) {
            x->codepages[p] = (uint8_t) (was | 0x04u);
            if (!was) BlkGlue::code_page(x, p);
        }
    }
}
void blk_dl_clear_pages(Core *core)
{
    if (!core->blk) return;
    interp_ctx_t *x = BlkGlue::ctx(core);
    for (uint32_t p = 0; p < x->mempages; p++) {
        if (x->codepages[p] & 0x04u) {
            x->codepages[p] &= (uint8_t) ~0x04u;
            if (!x->codepages[p]) BlkGlue::code_page(x, p);
        }
    }
}
void blk_on_log(Core *core, bool arm7, uint32_t address, int size, uint32_t value)
{
    BlkGlue::log_store(core, arm7, address, size, value);
}
void blk_on_map(Core *core, int end)
{
    if (!core->blk) return;
    if (end) interp_map_end(BlkGlue::ctx(core)); else interp_map_begin(BlkGlue::ctx(core));
}
/* updateMap9/7 rewrote the map entries of [start, end) (both passes for the ARM9): their TLB entries refill */
void blk_on_tlb(Core *core, int arm7, uint32_t start, uint32_t end)
{
    interp_ctx_t *x = BlkGlue::ctx(core);
    if (!x) return;
    interp_tlb_clear(&x->cpu[arm7], start, end);
    if (!arm7) BlkGlue::dtcm_window(&x->cpu[0]);
}
/* v2d3: Memory::g2dDue changed: the ARM9's VRAM entries filled since the last change refill (write-slow while lines
 * are due, tlb_compute). The filled ones are listed as they fill (tlb_fill); past the list's 32, the whole range */
void blk_vram_guard(Core *core)
{
    interp_ctx_t *x = BlkGlue::ctx(core);
    if (!x) return;
    interp_cpu_t *st = &x->cpu[0];
    if (x->vram_nfill > sizeof x->vram_fill / sizeof x->vram_fill[0]) interp_tlb_clear(st, 0x6000000, 0x7000000);
    else for (uint32_t k = 0; k < x->vram_nfill; k++) st->tlb[x->vram_fill[k]] = TLB_UNFILLED;
    x->vram_nfill = 0;
}
/* updateVramMaps is about to rewrite the entries of one VRAM slot (it has no updateMap9/7 hooks): the TLB entries
 * refill, and code decoded under the old mapping is checked again (map epoch) */
void blk_on_vram_slot(Core *core, int arm7, uint32_t start, uint32_t end)
{
    interp_ctx_t *x = BlkGlue::ctx(core);
    if (!x) return;
    interp_cpu_t *st = &x->cpu[arm7];
    interp_tlb_clear(st, start, end);
    for (uint32_t a = start; a < end; a += 0x1000) {
        const uint8_t *p = BlkGlue::page_ptr(*core, arm7, a, 0);
        if (p && BlkGlue::has_code(st, p, 0x1000)) {
            x->epoch++;
            x->cpu[0].refetch = x->cpu[1].refetch = 1;
            x->cpu[0].jit_resume = x->cpu[1].jit_resume = 0;   /* (M4 JIT stage 3: as interp_map_end) */
            break;
        }
    }
}

// Without a TCM overlay all eight LCDC mirrors share the same old host pages.
// Check those pages for code once before replacing any mapping, clear every mirror.
void blk_on_lcdc_bank(Core *core, uint32_t start)
{
    blk_on_vram_slot(core, 0, start, start + 0x20000);
    interp_ctx_t *x = BlkGlue::ctx(core);
    for (uint32_t a = start + 0x100000; a < 0x7000000; a += 0x100000)
        interp_tlb_clear(&x->cpu[0], a, a + 0x20000);
}

/* ---- slow paths called by interp.c ------------------------------------------------------------------ */
extern "C" void interp_g_tlb_fill(interp_cpu_t *st, uint32_t i) { BlkGlue::tlb_fill(st, i); }
/* cpu4: where a data load of address a reads its bytes (NooDS's read map with the TCM overlays, as tlb_compute sees
 * it), or NULL; nothing is filled or counted */
extern "C" const uint8_t *interp_g_rhost(interp_cpu_t *st, uint32_t a)
{
    if (!st->core) return nullptr;
    uint8_t *p = BlkGlue::page_ptr(BlkGlue::C(st), st->arm7, a & ~0xFFFu, 0);
    return p ? p + (a & 0xFFF) : nullptr;
}
extern "C" int interp_g_running(interp_ctx_t *x) { return BlkGlue::C(&x->cpu[0]).running.exchange(true); }
extern "C" void interp_g_tasks(interp_ctx_t *x) { BlkGlue::run_tasks(BlkGlue::C(&x->cpu[0])); }
extern "C" void interp_g_code_page(interp_ctx_t *x, uint32_t page) { if (x && x->cpu[0].core) BlkGlue::code_page(x, page); }
extern "C" void interp_g_dtcm_window(interp_cpu_t *st) { BlkGlue::dtcm_window(st); }
/* the slow path fills an unfilled entry on its way (the value comes from Memory either way) */
static inline void tlb_touch(interp_cpu_t *st, uint32_t a)
{
    uint32_t i = a >> 14;
    if (i < st->tlb_n && st->tlb[i] == TLB_UNFILLED) BlkGlue::tlb_fill(st, i);
}
#ifdef MEMO_PROBE
extern "C" void memo_probe(interp_cpu_t *st, uint32_t a, int sz, uint32_t v, int w)
{
    if (g_evlog && !st->arm7) fprintf(g_evlog, "m %c %x %d %x\n", w ? 'w' : 'r', a, sz, v);
}
#endif
#if defined(CPUPROF_TRACE) && !defined(__arm__) && !defined(MEMO_PROBE)
extern "C" void memo_probe(interp_cpu_t *st, uint32_t a, int sz, uint32_t v, int w)
{
    if (g_cpt_mem >> st->arm7 & 1) CPT(w ? 'M' : 'm', st->arm7 << 7 | (st->cpsr & 0x1F), a, v, 0, sz);
}
#endif
extern "C" uint32_t interp_g_read(interp_cpu_t *st, uint32_t a, int size)
{
    tlb_touch(st, a);
    st->st.slow_reads++;
#ifndef __arm__
    if (st->ctx->slices && nds_cpu_slice_dbg && a - nds_cpu_slice_lo < nds_cpu_slice_hi - nds_cpu_slice_lo &&
        (nds_cpu_slice_dbg >> st->arm7) & 4) st->shorten = 1;   /* debug: this load ends the slice */
#endif
    Memory &m = BlkGlue::C(st).memory;
    uint32_t v;
    switch (size) {
    case 1: v = m.read<uint8_t>(st->arm7, a); break;
    case 2: v = m.read<uint16_t>(st->arm7, a); break;
    default: v = m.read<uint32_t>(st->arm7, a); break;
    }
#ifndef __arm__
    if (g_evlog && (a >> 24) == 4) {
        auto it = g_evlog_last[st->arm7].find(a);
        if (it == g_evlog_last[st->arm7].end() || it->second != v) {
            g_evlog_last[st->arm7][a] = v;
            EVLOG("R%d %x %d %x %u\n", st->arm7 ? 7 : 9, a, size, v, *st->gcycles);
        }
    }
#endif
    if ((a >> 24) == 4) CPT('r', st->arm7 << 7 | (st->cpsr & 0x1F), a, v, 0, size);
    return v;
}
extern "C" int interp_g_write(interp_cpu_t *st, uint32_t a, int size, uint32_t v)
{
    tlb_touch(st, a);
    st->st.slow_writes++;
    if (st->ctx->slices) {   /* M3c-2: stores the other CPU must see before this one goes on end the slice (IME/IE/IF no
                              * longer since M4 stage 4: interp.h interp_store_ends_slice) */
        if (interp_store_ends_slice(a)) st->shorten = 1;
#ifndef __arm__
        if (nds_cpu_slice_dbg && a - nds_cpu_slice_lo < nds_cpu_slice_hi - nds_cpu_slice_lo && (nds_cpu_slice_dbg >> st->arm7) & 1)
            st->shorten = 1;   /* debug: this store ends the slice */
#endif
    }
    if ((a >> 24) == 4) EVLOG("W%d %x %d %x %u\n", st->arm7 ? 7 : 9, a, size, v, *st->gcycles);
    if ((a >> 24) == 4) CPT('w', st->arm7 << 7 | (st->cpsr & 0x1F), a, v, 0, size);
#ifndef __arm__
    if (g_evlog && BlkGlue::I(st).halted) EVLOG("H%d store while halted pc=%x %u\n", st->arm7 ? 7 : 9, st->next_pc, *st->gcycles);
#endif
    Memory &m = BlkGlue::C(st).memory;
    switch (size) {
    case 1: m.write<uint8_t>(st->arm7, a, (uint8_t) v); break;
    case 2: m.write<uint16_t>(st->arm7, a, (uint16_t) v); break;
    default: m.write<uint32_t>(st->arm7, a, v); break;
    }
    return 1;
}
extern "C" const uint8_t *interp_g_high9(const interp_cpu_t *st, uint32_t a)
{
    uint8_t *p = BlkGlue::page_ptr(BlkGlue::C((interp_cpu_t *) st), 0, a & ~0xFFFu, 0);
    return p ? p + (a & 0xFFF) : 0;
}
extern "C" uint32_t interp_g_fetch(interp_cpu_t *st, uint32_t a, int size)
{
    Memory &m = BlkGlue::C(st).memory;
    return size == 2 ? m.read<uint16_t>(st->arm7, a) : m.read<uint32_t>(st->arm7, a);
}
extern "C" uint32_t interp_g_cp15_read(interp_cpu_t *st, uint32_t w)
{
    return BlkGlue::C(st).cp15.read((w >> 16) & 15, w & 15, (w >> 5) & 7);
}
extern "C" void interp_g_cp15_write(interp_cpu_t *st, uint32_t w, uint32_t v)
{
    BlkGlue::C(st).cp15.write((w >> 16) & 15, w & 15, (w >> 5) & 7, v);
}
/* dec06 cpucuts item 1 (jit_emit.c emit_halt): the address of Interpreter::halt(int), which translated code calls with
 * this = st->noods (BlkGlue::I) and bit 0, as Cp15::write's wait for interrupt and HleBios::swiHalt do. A non-virtual
 * member: GCC's bound-pointer extension gives its code address. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpmf-conversions"
extern "C" uint32_t interp_g_halt_fn(void)
{
    return (uint32_t) (uintptr_t) (void (*)(Interpreter *, int)) (&Interpreter::halt);
}
#pragma GCC diagnostic pop
/* swi/swiT (branch.cpp) -> exception(0x08) (interpreter.cpp:281): the HLE BIOS reads r0-r3 and r15, where NooDS
 * has r15 = pc+8 (ARM) / pc+4 (Thumb) again after execute() adds 4 (hle_bios.cpp:72-83) */
extern "C" int interp_g_swi(interp_cpu_t *st, uint32_t pc, int thumb)
{
    Core &core = BlkGlue::C(st);
    Interpreter &i = BlkGlue::I(st);
    if (i.bios && (st->arm7 || core.cp15.exceptionAddr)) {
        uint32_t r15 = thumb ? pc : pc + 4, *regs[16];
        for (int r = 0; r < 15; r++) regs[r] = &st->r[r];
        regs[15] = &r15;
#ifndef __arm__
        uint8_t h0 = i.halted;
#endif
        int n = i.bios->execute(0x08, regs);
        EVLOG("S%d swi pc=%x r0=%x r1=%x halted %d->%d ev=%u %u\n", st->arm7 ? 7 : 9, pc, st->r[0], st->r[1], h0, i.halted,
              core.events.headCycles, *st->gcycles);
        CPT('S', st->arm7 << 7 | (st->cpsr & 0x1F), pc, st->r[0], i.halted, 0);
        if (i.halted && st->ctx->slices) st->shorten = 1;   /* slices: a CPU that halts ends its slice */
        return n;
    }
    interp_exception(st, 0x08, thumb ? pc + 2 : pc + 4);
    return 3;
}
/* finishHleIrq (interpreter.cpp:439-450) */
extern "C" int interp_g_finish_hle_irq(interp_cpu_t *st)
{
    Interpreter &i = BlkGlue::I(st);
    if (!i.bios) return 0;
#ifndef __arm__
    uint8_t h0 = i.halted;
#endif
    if (i.bios->shouldCheck()) i.bios->checkWaitFlags();
    EVLOG("Q%d irqret halted %d->%d lr=%x %u\n", st->arm7 ? 7 : 9, h0, i.halted, st->r[14], *st->gcycles);
    CPT('Q', st->arm7 << 7 | (st->cpsr & 0x1F), st->r[14], 0, i.halted, 0);
    if (i.halted && st->ctx->slices) st->shorten = 1;   /* slices: IntrWait halted the CPU again: its slice ends here */
    /* ldmiaW r13!, {r0-r3, r12, r14}: the base is written back first; r14 follows r13 in the list, so the ARM9
     * writes the same value back again (transfer.cpp ldmiaW) */
    uint32_t a = st->r[13];
    st->r[13] = a + 24;
    static const uint8_t regs[6] = { 0, 1, 2, 3, 12, 14 };
    for (int k = 0; k < 6; k++) { st->r[regs[k]] = interp_hle_r32(st, a); a += 4; }   /* (M4 stage 3: interp.h) */
    uint32_t next = st->r[14] - 4;
    uint32_t *sp = interp_spsr(st);
    if (sp) interp_set_cpsr(st, *sp, 0);
    uint32_t th = (st->cpsr >> 5) & 1;
    st->next_pc = next & (th ? ~1u : ~3u);
    st->resume = 0;
    st->refetch = 1;
    st->snap_n = 0;
    st->jumped = 1;
    return 1;
}
extern "C" int interp_g_dldi(interp_cpu_t *st, uint32_t w)
{
    Core &core = BlkGlue::C(st);
    if (!core.dldi.isPatched()) return -1;
    uint32_t *r = st->r;
    switch (w) {
    case DLDI_START: r[0] = core.dldi.startup(); break;
    case DLDI_INSERT: r[0] = core.dldi.isInserted(); break;
    case DLDI_READ: r[0] = core.dldi.readSectors(st->arm7, r[0], r[1], r[2]); break;
    case DLDI_WRITE: r[0] = core.dldi.writeSectors(st->arm7, r[0], r[1], r[2]); break;
    case DLDI_CLEAR: r[0] = core.dldi.clearStatus(); break;
    case DLDI_STOP: r[0] = core.dldi.shutdown(); break;
    }
    return 0;
}
/* setCpsr's interrupt check (interpreter.cpp:394-396) */
extern "C" void interp_g_irq_check(interp_cpu_t *st) { BlkGlue::irq_check(st); }
static_assert(ARM9_INTERRUPT == INTERP_TASK_ARM9_IRQ && ARM7_INTERRUPT == INTERP_TASK_ARM9_IRQ + 1, "the assembler dispatcher's ids of the interrupt events");
static_assert(offsetof(interp_cpu_t, jit_ntask) == offsetof(interp_cpu_t, jit_nchain) + 4, "irq_fast's two counters");
extern "C" int interp_g_irq_fast(interp_cpu_t *st, int hleret) { return BlkGlue::irq_fast(st, hleret); }
extern "C" uint32_t interp_g_exception_addr(interp_cpu_t *st) { return st->arm7 ? 0 : BlkGlue::C(st).cp15.exceptionAddr; }
extern "C" uint32_t interp_g_hle_irq_vector(interp_cpu_t *st)
{
    return st->arm7 ? 0x3FFFFFCu : BlkGlue::C(st).cp15.dtcmAddr + 0x3FFC;
}
extern "C" void interp_g_log_store(interp_cpu_t *st, uint32_t a, int size, uint32_t v)
{
    BlkGlue::log_store(&BlkGlue::C(st), st->arm7, a, size, v);
}
extern "C" void interp_g_unhandled(interp_cpu_t *st, const interp_rec_t *rec, const char *what)
{
    static int n;
    if (n++ < 16) fprintf(stderr, "block interpreter: ARM%d %08x word %08x: %s\n", st->arm7 ? 7 : 9, rec->pc, rec->word, what);
}

/* ---- attach / detach / state ------------------------------------------------------------------------ */
/* cache sizes: about 5.7 MB for both CPUs (noods_sizes keeps the arm heap under 18 MB) */
#define BLK_PAGES ((uint32_t) (sizeof(Memory) >> 12) + 2)
static const uint32_t blk_maxblocks_std[2] = { 16384, 4096 }, blk_maxrecs_std[2] = { 98304, 24576 };
/* fe/polish1: the ARM9's cache with the JIT on (nds_cpu_jit at the attach): 65,536 records and 12,288 blocks. The
 * JIT compiles these blocks and keeps both forms; what a game runs in a frame is about 30,000 records (MKDS's race,
 * NSMB's World 1-1), the rest is code invalidated since the last flush, kept until the cache is full. Measured from
 * boot on the PC (headless jit=1, the bench keys): full-cache flushes with 98,304 / 65,536 records NSMB 1 / 2 in
 * 3,700 frames, MKDS 2 / 4 in 2,460, Platinum 1 / 4 in 19,360 (frame hashes identical); a flush costs the
 * re-compile of the working set, ~65 ms on the calculator (DEVNOTES "fe/polish1"). 32,768 records thrash (a flush
 * every frame in MKDS's race). Saves 1,384 KB of the JIT open (records 1 MB, blocks 4,096 x 66 B with the JIT's
 * per-block tables, the JIT's meta 96 KB): the 4 MB ROM cache fits on a CX II again.
 * cpu4: those counts were the record cache's own flushes. The JIT's site / exit tables (jit.c jit_meta_words, then 3/4
 * of a word a record) filled first, at ~40,000 records, and each fill flushes the arena: from boot with the bench keys
 * the ARM9 compiled 372,827 records in 9 arena flushes on NSMB (3,700 frames) and 386,886 in 10 on MKDS (2,460). With
 * 11/8 of a word a record the record cache is what fills; 61,440 records then cost the bytes 65,536 did (32 B a record
 * + 5.5 B of tables: 2,304,000 against 2,293,760) and compile 165,227 records in 2 flushes on NSMB, 266,131 in 4 on
 * MKDS (frame hashes identical). The ARM7's cache with the JIT on: 20,480 records (16,718 compiled from boot on MKDS,
 * 12,616 on NSMB: no flush; 24,576 with 3/4 a record flushed once on MKDS), 92 KB less than before. The curve for
 * other sizes: DEVNOTES "cpu4". */
static const uint32_t blk_maxblocks_jit9 = 12288, blk_maxrecs_jit9 = 61440, blk_maxrecs_jit7 = 20480;
static uint32_t blk_std_blocks(int c, int jit) { return !c && jit ? blk_maxblocks_jit9 : blk_maxblocks_std[c]; }
static uint32_t blk_std_recs(int c, int jit) { return jit ? (c ? blk_maxrecs_jit7 : blk_maxrecs_jit9) : blk_maxrecs_std[c]; }
/* nds_cpu_cache_blocks (tests): a smaller cache, AN_MAX_INSNS + 1 records a block */
static uint32_t blk_maxblocks_for(int c, int jit)
{
    uint32_t n = nds_cpu_cache_blocks, s = blk_std_blocks(c, jit);
    return n && n < s ? n : s;
}
static uint32_t blk_maxrecs_for(int c, int jit)
{
    uint32_t n = nds_cpu_cache_blocks;
    return n && n < blk_std_blocks(c, jit) ? n * (AN_MAX_INSNS + 1) : blk_std_recs(c, jit);
}
/* tests (block_interp's jit suites): -1 = the sizes follow nds_cpu_jit; 0 / 1 = the interpreter's / the JIT's for every
 * core, so an oracle core and a JIT core flush at the same points */
int nds_cpu_cache_jit = -1;
static int blk_jit_sized(void) { return nds_cpu_cache_jit >= 0 ? nds_cpu_cache_jit : nds_cpu_jit != 0; }
static uint32_t blk_maxblocks(int c) { return blk_maxblocks_for(c, blk_jit_sized()); }
static uint32_t blk_maxrecs(int c) { return blk_maxrecs_for(c, blk_jit_sized()); }

/* every byte blk_attach allocates for an open with the JIT on (jit) or off, without the JIT's own tables */
extern "C" uint32_t blk_heap_bytes_for(int jit)
{
    size_t n = sizeof(interp_ctx_t) + 4096 + BLK_PAGES;   /* (M7 level 2: 4 KB alignment: blk_attach) */
    for (int c = 0; c < 2; c++) n += INTERP_CPU_BYTES(c, blk_maxblocks_for(c, jit), blk_maxrecs_for(c, jit), BLK_PAGES);
    return (uint32_t) n;
}
/* every byte blk_attach allocates (the frontend's memory probe; blk_alloc checks it against the allocator) */
extern "C" uint32_t blk_heap_bytes(void)
{
    return blk_heap_bytes_for(blk_jit_sized()) + jit_heap_bytes();   /* M4 JIT: its tables, when jit=1 */
}
/* ---- M4 JIT begin: what src/core/jit needs from this side ---- */
/* (jit_heap_bytes_on: the JIT-on figure, so the JIT-on sizes whatever nds_cpu_jit is now) */
extern "C" uint32_t blk_jit_sizes(int c, uint32_t *maxrecs) { *maxrecs = blk_maxrecs_for(c, 1); return blk_maxblocks_for(c, 1); }
/* lockstep: the stores of the JIT core (log 1) against the shadow's (log 0) since the last call; 0 = the same */
extern "C" int interp_g_log_cmp(interp_cpu_t *a, interp_cpu_t *b, int print)
{
    (void) a; (void) b;
    uint32_t n0 = BlkGlue::g_log_n[0], n1 = BlkGlue::g_log_n[1];
    int bad = n0 != n1;
    for (uint32_t k = 0; !bad && k < n0 && k < BlkGlue::g_log_cap; k++) {
        BlkGlue::WLog &x = BlkGlue::g_log[0][k], &y = BlkGlue::g_log[1][k];
        if (x.addr != y.addr || x.size != y.size || x.value != y.value || x.arm7 != y.arm7) bad = 1;
    }
    if (print) {
        for (int k = 0; k < 2 && BlkGlue::g_log_cap; k++) {
            fprintf(stderr, "  stores (%s, %u):", k ? "jit" : "interp", BlkGlue::g_log_n[k]);
            for (uint32_t j = 0; j < BlkGlue::g_log_n[k] && j < 12; j++)
                fprintf(stderr, " [%08x]%u=%08x", BlkGlue::g_log[k][j].addr, BlkGlue::g_log[k][j].size, BlkGlue::g_log[k][j].value);
            fprintf(stderr, "\n");
        }
    }
    if (!bad || print) BlkGlue::g_log_n[0] = BlkGlue::g_log_n[1] = 0;
    return bad;
}
/* runCore() for the JIT core and its shadow (the slice interpreter on a second machine): 0, or -1 at a divergence */
int blk_jit_lockstep_runcore(Core *jc, Core *sh)
{
    g_jit_shadow = sh;
#ifdef NDS_LOCKSTEP
    if (!BlkGlue::g_log_cap) {
        BlkGlue::g_log_cap = 4096;
        for (int k = 0; k < 2; k++) BlkGlue::g_log[k] = (BlkGlue::WLog *) calloc(BlkGlue::g_log_cap, sizeof(BlkGlue::WLog));
        sh->memory.blkLog = 1;
        jc->memory.blkLog = 1;
        BlkGlue::ctx(jc)->lockstep_log = 1;
        BlkGlue::ctx(sh)->lockstep_log = 1;
    }
#endif
    int m = BlkGlue::mode_of(jc);
    if (m != BlkGlue::mode_of(sh)) { fprintf(stderr, "jit lockstep: DIVERGENCE (run mode)\n"); return -1; }
    if (m == 0) { jc->runCore(); sh->runCore(); return 0; }
    return jit_lockstep_run(BlkGlue::ctx(jc), BlkGlue::ctx(sh), m != 1, m == 3);
}
int nds_mem_log;   /* M7 sram1: headless memlog=1 (BlkGlue::mem_log at every open) */
/* raster-mem: level 2's data regions (BlkGlue::sram_regions2), a bit each in its order: 1 the ARM9 CPU state's first
 * two pages (128 instead: its first page only), 2 the 3D engine's first lines, 4 the scheduler's, 8 the ARM7 CPU
 * state's, 16 the divider's and the DMA's, 32 the 3D raster's rows block (2 pages; 64 instead: its first page only).
 * 0x1f is the list before raster-mem: 2 + 1 + 1 + 1 pages after the zones' 14 fill the dynamic mapping's 19, so 16 was
 * never mapped (sram.c sram_pick stops at the plan's page count). The default (DEVNOTES/FINDINGS "raster-mem"): 128 2 4
 * 8 64, the ARM9 state's second page given up for the rows block's first (its depth rows), 19 pages as before. 0xa6
 * (the block's two pages for the ARM9 state's second and the ARM7 state's) gave 0.3-0.4 ms more on the walks but cost
 * MKDS 0.585 ms with the sound key off (headless sramdata=MASK: measurements). integ/r4: 256 the sound unit's first
 * lines (the page holding most of Spu's first 0x600 bytes). The default is 0x1c6 = 128 2 4 64 256: the ARM9 state's
 * first page, the 3D engine's, the scheduler's, the rows block's first and the sound unit's, 19 pages as before; the
 * ARM9 state's second page and the ARM7 state's page are given up. Against 0x1f in one binary (DEVNOTES "Integration
 * r4"): the walk -1.14 / -1.09 ms (key on / off), NSMB -0.21 / -0.17, MKDS -0.33 / -0.11; 0xce cost NSMB +0.13 and
 * MKDS +0.27 in both keys. integ/r7 (perf/core-stack option B, with perf/sram-rank a67b2a9's packing): 1024 the core's
 * own stack's top page (first in the list; only while that stack is registered: headless corestack=0 leaves it out), and
 * 4 is now the run from `events` to Spu (core.h), on the page `events` starts, which holds Spu's first 0xb68 bytes too:
 * 256 names the same page (sram_pick takes it once). The default is 0x5c6 = 1024 128 2 4 64 256: the stack's page, the
 * ARM9 state's first, the 3D engine's, the scheduler's with the sound unit's, the rows block's first: five pages, 19
 * on the dynamic mapping as before (DEVNOTES "core-stack", "Integration r7"; FINDINGS Parts 73-74). */
extern "C" { uint32_t nds_sram_data = SRAM_DATA_DEFAULT; }
extern "C" void nds_mem_map_log(void *core) { if (core) BlkGlue::mem_log((Core *) core); }
extern "C" int blk_sram_regions2(void *ctx, sram_region_t *out, int max)
{
    return max > 0 ? BlkGlue::sram_regions2((interp_ctx_t *) ctx, out, max) : 0;
}
void blk_jit_summary(Core *core)
{
    if (!core->blk || !BlkGlue::ctx(core)->jit) return;
    jit_stats_print(BlkGlue::ctx(core));
    if (g_memo.core == core) memo_stats_print();   /* dec05 memo */
}
#if !defined(_TINSPIRE) && !defined(NDS_TNS_PARITY)   /* unit-test hooks: not in the calculator build (hardware review E, N1: with what only they reach, 120 KB of text and 10 KB of data; suite tns_link checks it) */
extern "C" void blk_test_jit_summary(void *p) { blk_jit_summary((Core *) p); }
extern "C" void blk_test_g2d_due(void *p, int on) { Core *c = (Core *) p; c->memory.g2dDue = (uint8_t) on; blk_vram_guard(c); }
extern "C" int blk_test_g2d_due_get(void *p) { return ((Core *) p)->memory.g2dDue; }
extern "C" void blk_test_jit_shadow(void *p) { g_jit_shadow = (Core *) p; }
#endif   /* !_TINSPIRE */
extern "C" int nds_jit_selftest(void) { return jit_selftest_logged() == 0; }
/* review-jit-hw findings 3 and 5 (devices.h): the self-test's mask, the JIT's heap, the log, the open core's JIT */
extern "C" uint32_t nds_jit_selftest_mask(void) { return jit_selftest_logged(); }
extern "C" uint32_t nds_jit_heap_bytes(void) { return jit_heap_bytes_on(); }
extern "C" void nds_core_set_log(nds_log_fn fn) { jit_log_hook = fn; }
extern "C" const char *nds_jit_fatal_text(void) { return jit_fatal_msg(); }
int blk_jit_zone(Core *core, uint32_t *used, uint32_t *size)   /* noods_core.cpp nds_jit_zone (logger-off part B) */
{
    interp_ctx_t *x = core ? BlkGlue::ctx(core) : 0;
    jit_zone_info(x, used, size);
    return x && x->jit ? 0 : -1;
}
int blk_jit_info(Core *core, nds_jit_info_t *out)   /* noods_core.cpp nds_jit_info: the open game core */
{
    uint32_t w[25];
    interp_ctx_t *x = core ? BlkGlue::ctx(core) : 0;
    jit_info(x, w);
    memset(out, 0, sizeof *out);
    out->on = w[0];
    for (int c = 0; c < 2; c++) {
        out->arena[c] = w[1 + c]; out->arena_bytes[c] = w[3 + c]; out->arena_used[c] = w[5 + c];
        out->blocks[c] = w[11 + c]; out->flushes[c] = w[13 + c]; out->fallbacks[c] = w[15 + c]; out->helpers[c] = w[17 + c];
        out->interp[c] = w[19 + c]; out->compiles_failed[c] = w[21 + c]; out->invals[c] = w[23 + c];
    }
    out->stub_bytes = w[7]; out->image_stubs = w[8]; out->reach_margin = w[9]; out->heap_bytes = w[10];
    snprintf(out->fatal, sizeof out->fatal, "%s", jit_fatal_msg());
    return w[0] ? 0 : -1;
}
#if !defined(_TINSPIRE) && !defined(NDS_TNS_PARITY)   /* unit-test hooks: not in the calculator build (hardware review E, N1: with what only they reach, 120 KB of text and 10 KB of data; suite tns_link checks it) */
extern "C" void blk_test_jit_dump(void *p, int cpu, uint32_t pc_t) { Core *c = (Core *) p; if (c->blk) jit_test_dump(&BlkGlue::ctx(c)->cpu[cpu], pc_t); }
extern "C" uint32_t blk_test_jit_code(void *p, int cpu, uint32_t pc_t, uint32_t *out, uint32_t max)
{
    Core *c = (Core *) p;
    return c->blk && BlkGlue::ctx(c)->jit ? jit_test_code(&BlkGlue::ctx(c)->cpu[cpu], pc_t, out, max) : 0;
}
extern "C" int blk_test_jit_sdk(void *p, int cpu, uint32_t pc_t, uint32_t *made, uint32_t *dropped)   /* sdk-leaf */
{
    Core *c = (Core *) p;
    if (!c->blk || !BlkGlue::ctx(c)->jit) { *made = *dropped = 0; return -1; }
    return jit_test_sdk(&BlkGlue::ctx(c)->cpu[cpu], pc_t, made, dropped);
}
#endif   /* !_TINSPIRE */
/* ---- M4 JIT stage 2: the slow accesses of translated code (jit.c jit_mem_access) ----------------------------- */
/* interp_g_read / interp_g_write, with the I/O registers the three games use most (JITPROF=1 profile, DEVNOTES "CPU
 * track: M4 JIT, stage 2") called directly, exactly as Memory::read/write -> readFallback/writeFallback ->
 * ioRead9/7 / ioWrite9/7 call them for an aligned access of the register's own width (mask = all ones of that width;
 * an IME access of any width reads or writes the IME byte alone): Memory's two layers and the register switch are
 * skipped, nothing else. Not taken when a map covers the page (a TCM over I/O), in GBA mode, with the store log on
 * (lockstep), or on the PC build (whose interp_g_* keep their debug hooks). The suite jit_mem compares every served
 * register both ways (blk_test_io). */
/* M4 stage 5 step 2: the geometry engine's command ports (memory.cpp ioWrite9 0x4000440-0x40005C8: each a GX_WRITE,
 * gpu_3d.cpp, that adds one FIFO entry as GXFIFO's word does) */
#define JIT_GX_PORTS(X) X(0x440, writeMtxMode) X(0x444, writeMtxPush) X(0x448, writeMtxPop) X(0x44C, writeMtxStore) \
    X(0x450, writeMtxRestore) X(0x454, writeMtxIdentity) X(0x458, writeMtxLoad44) X(0x45C, writeMtxLoad43) \
    X(0x460, writeMtxMult44) X(0x464, writeMtxMult43) X(0x468, writeMtxMult33) X(0x46C, writeMtxScale) \
    X(0x470, writeMtxTrans) X(0x480, writeColor) X(0x484, writeNormal) X(0x488, writeTexCoord) X(0x48C, writeVtx16) \
    X(0x490, writeVtx10) X(0x494, writeVtxXY) X(0x498, writeVtxXZ) X(0x49C, writeVtxYZ) X(0x4A0, writeVtxDiff) \
    X(0x4A4, writePolygonAttr) X(0x4A8, writeTexImageParam) X(0x4AC, writePlttBase) X(0x4C0, writeDifAmb) \
    X(0x4C4, writeSpeEmi) X(0x4C8, writeLightVector) X(0x4CC, writeLightColor) X(0x4D0, writeShininess) \
    X(0x500, writeBeginVtxs) X(0x504, writeEndVtxs) X(0x540, writeSwapBuffers) X(0x580, writeViewport) \
    X(0x5C0, writeBoxTest) X(0x5C4, writePosTest) X(0x5C8, writeVecTest)
static inline int jit_io_read(Core &core, int arm7, uint32_t a, int size, uint32_t *out)
{
    if ((a >> 24) != 4) return 0;
    uint32_t r = a & 0xFFFFFFu;
    if (size == 4) {
        switch (r) {
        case 0x208: *out = core.interpreter[arm7].readIme(); return 1;
        case 0x210: *out = core.interpreter[arm7].readIe(); return 1;
        case 0x214: *out = core.interpreter[arm7].readIrf(); return 1;
        case 0x1A4: *out = core.cartridgeNds.readRomCtrl(arm7); return 1;
        case 0x100010: *out = core.cartridgeNds.readRomDataIn(arm7); return 1;
        }
        if (r - 0xB0u < 0x30u && !(r & 3)) {   /* stage 5 step 2: DMA0-3 SAD / DAD / CNT (memory.cpp ioRead9 / ioRead7) */
            uint32_t k = r - 0xB0u, ch = k / 12u, f = k % 12u;
            *out = f == 0 ? core.dma[arm7].readDmaSad((int) ch) : f == 4 ? core.dma[arm7].readDmaDad((int) ch) : core.dma[arm7].readDmaCnt((int) ch);
            return 1;
        }
        if (arm7) return 0;
        if (r - 0x640u < 0x40u && !(r & 3)) { *out = core.gpu3D.readClipMtxResult((int) (r - 0x640u) >> 2); return 1; }   /* (stage 5) */
        if (r - 0x680u < 0x24u && !(r & 3)) { *out = core.gpu3D.readVecMtxResult((int) (r - 0x680u) >> 2); return 1; }
        switch (r) {
        case 0x290: *out = core.divSqrt.readDivNumerL(); return 1;
        case 0x294: *out = core.divSqrt.readDivNumerH(); return 1;
        case 0x298: *out = core.divSqrt.readDivDenomL(); return 1;
        case 0x29C: *out = core.divSqrt.readDivDenomH(); return 1;
        case 0x2A0: *out = core.divSqrt.readDivResultL(); return 1;
        case 0x2A4: *out = core.divSqrt.readDivResultH(); return 1;
        case 0x2A8: *out = core.divSqrt.readDivRemResultL(); return 1;
        case 0x2AC: *out = core.divSqrt.readDivRemResultH(); return 1;
        case 0x2B4: *out = core.divSqrt.readSqrtResult(); return 1;
        case 0x2B8: *out = core.divSqrt.readSqrtParamL(); return 1;
        case 0x2BC: *out = core.divSqrt.readSqrtParamH(); return 1;
        case 0x600: *out = core.gpu3D.readGxStat(); return 1;
        }
        return 0;
    }
    if (size == 2) {
        if (r >= 0x100 && r < 0x110) {
            uint32_t t = (r - 0x100) >> 2;
            *out = (r & 2) ? core.timers[arm7].readTmCntH(t) : core.timers[arm7].readTmCntL(t);
            return 1;
        }
        switch (r) {
        case 0x004: *out = core.gpu.readDispStat(arm7); return 1;
        case 0x006: *out = core.gpu.readVCount(); return 1;
        case 0x130: *out = core.input.readKeyInput(); return 1;
        case 0x180: *out = core.ipc.readIpcSync(arm7); return 1;
        case 0x184: *out = core.ipc.readIpcFifoCnt(arm7); return 1;
        case 0x208: *out = core.interpreter[arm7].readIme(); return 1;
        }
        if (arm7) return 0;
        switch (r) {
        case 0x280: *out = core.divSqrt.readDivCnt(); return 1;
        case 0x2B0: *out = core.divSqrt.readSqrtCnt(); return 1;
        }
        return 0;
    }
    if (r == 0x208) { *out = core.interpreter[arm7].readIme(); return 1; }
    return 0;
}
/* (arm7-io stage 2: every ARM7 store goes to jit_io7_write, out of line, which serves the ARM7's cases of the list
 * below and the lane's: what is left inline is the ARM9's, with arm7 a constant 0, so jit_g_write in the hot stretch
 * does not grow) */
__attribute__((section(".text.jit_io7"), noinline)) static int jit_io7_write(Core &core, uint32_t a, int size, uint32_t v);
static inline int jit_io_write(Core &core, int arm7, uint32_t a, int size, uint32_t v)
{
    if (arm7) return jit_io7_write(core, a, size, v);
    if ((a >> 24) == 7) {
        if (arm7 || size != 2 || (a & 0xFFFFFFu) >= 0x800u || (a & 1)) return 0;
        Memory &m = core.memory;
        if (__builtin_expect(m.g2dDue, 0)) g2dFlushAll(&core, G2D_FL_OAM);
        uint32_t off = a & 0x7FEu;
        uint16_t *p = (uint16_t *) (void *) &m.oam[off];
        uint16_t nv = (uint16_t) v;
        if (*p != nv) { *p = nv; m.oamGen[off >> 10]++; }
        return 1;
    }
    if ((a >> 24) != 4) return 0;
    uint32_t r = a & 0xFFFFFFu;
    if (r == 0x208) { core.interpreter[arm7].writeIme((uint8_t) v); return 1; }
    if (size == 4) {
        switch (r) {
        case 0x210: core.interpreter[arm7].writeIe(0xFFFFFFFFu, v); return 1;
        case 0x214: core.interpreter[arm7].writeIrf(0xFFFFFFFFu, v); return 1;
        }
        if (r - 0xB0u < 0x30u && !(r & 3)) {   /* stage 5 step 2: DMA0-3 SAD / DAD / CNT (memory.cpp ioWrite9 / ioWrite7) */
            uint32_t k = r - 0xB0u, ch = k / 12u, f = k % 12u;
            Dma &d = core.dma[arm7];
            if (f == 0) d.writeDmaSad((int) ch, 0xFFFFFFFFu, v); else if (f == 4) d.writeDmaDad((int) ch, 0xFFFFFFFFu, v);
            else d.writeDmaCnt((int) ch, 0xFFFFFFFFu, v);
            return 1;
        }
        if (arm7) return 0;
        switch (r) {   /* stage 5 step 2: the geometry command ports and GXSTAT */
#define X(o, f) case o: core.gpu3D.f(0xFFFFFFFFu, v); return 1;
        JIT_GX_PORTS(X)
#undef X
        case 0x600: core.gpu3D.writeGxStat(0xFFFFFFFFu, v); return 1;
        }
        switch (r) {
        case 0x290: core.divSqrt.writeDivNumerL(0xFFFFFFFFu, v); return 1;
        case 0x294: core.divSqrt.writeDivNumerH(0xFFFFFFFFu, v); return 1;
        case 0x298: core.divSqrt.writeDivDenomL(0xFFFFFFFFu, v); return 1;
        case 0x29C: core.divSqrt.writeDivDenomH(0xFFFFFFFFu, v); return 1;
        case 0x2B8: core.divSqrt.writeSqrtParamL(0xFFFFFFFFu, v); return 1;
        case 0x2BC: core.divSqrt.writeSqrtParamH(0xFFFFFFFFu, v); return 1;
        case 0x400: core.gpu3D.writeGxFifo(0xFFFFFFFFu, v); return 1;
        }
        if (r - 0x404u < 0x3Cu && !(r & 3)) { core.gpu3D.writeGxFifo(0xFFFFFFFFu, v); return 1; }   /* (stage 3: GXFIFO's
                                                       * mirrors, which STM runs write: memory.cpp ioWrite9 0x4000404-3C) */
        return 0;
    }
    if (size == 2 && !arm7) {
        switch (r) {
        case 0x280: core.divSqrt.writeDivCnt(0xFFFF, (uint16_t) v); return 1;
        case 0x2B0: core.divSqrt.writeSqrtCnt(0xFFFF, (uint16_t) v); return 1;
        }
    }
    return 0;
}
/* ---- dec05 arm7-io (notes/brief-arm7-io.md; DEVNOTES "The ARM7's sound registers without the C path"): the ARM7's
 * registers jit_io_read / jit_io_write do not serve, by family, each behind a bit of nds_jit_io7 (cpu_select.h JIO7_*;
 * headless jitio7=MASK). Out of line in a section of their own (.text.jit_io7), outside the full hot stretch: the hot
 * jit_g_read only calls jit_io7_read after its own cases missed. What each case calls is what Memory::ioRead7 /
 * ioWrite7 (memory.cpp) call for that address and width, with their byte cuts and masks. */
extern "C" { int nds_jit_io7 = JIO7_ALL; }
#ifdef JIT_IO7_BISECT
extern "C" { uint32_t nds_jit_io7_skip[4]; }
static int jit_io7_skip(uint32_t a, uint32_t n)   /* 1 = a skipped address in [a, a + n) */
{
    for (int k = 0; k < 4; k++) if (nds_jit_io7_skip[k] && nds_jit_io7_skip[k] - a < n) return 1;
    return 0;
}
#define JIO7_SKIP(a, n) jit_io7_skip(a, n)
#else
#define JIO7_SKIP(a, n) 0
#endif
#define JIO7 __attribute__((section(".text.jit_io7"), noinline))
/* 1 = served (*out set). a is an ARM7 I/O address (jit_io_read's test), no map over its page (jit_io_direct's) */
JIO7 static int jit_io7_read(Core &core, uint32_t a, int size, uint32_t *out)
{
    uint32_t r = a & 0xFFFFFFu;
    if (JIO7_SKIP(a, (uint32_t) size)) return 0;
    if (nds_jit_io7 & JIO7_SND_R) {
        /* SOUNDxCNT (0x400 + 16x, ioRead7's DEF_IO32 -> Spu::readSoundCnt(x): syncLate, the field), cut to the bytes
         * asked for as ioRead7 cuts them (memory.cpp `value |= (data >> (base * 8)) << (i * 8)`). SAD / TMR / PNT / LEN
         * (+4 .. +F) are write-only (ioRead7: 0 and a log line) and an unaligned access is aligned by Memory: both keep
         * the C path */
        if (r - 0x400u < 0x100u) {
            if ((r & 0xCu) || (r & (uint32_t) (size - 1))) return 0;
            uint32_t v = core.spu.readSoundCnt((int) (r >> 4) & 15);
            *out = size == 4 ? v : size == 2 ? (uint32_t) (uint16_t) (v >> (8 * (r & 2))) : (uint32_t) (uint8_t) (v >> (8 * (r & 3)));
            return 1;
        }
        /* SNDCAP0CNT / SNDCAP1CNT (0x508 / 0x509, DEF_IO08 -> readSndCapCnt): bytes only (a halfword at 0x508 reads
         * both registers: the C path) */
        if (size == 1 && (r == 0x508 || r == 0x509)) { *out = core.spu.readSndCapCnt((int) (r & 1)); return 1; }
        /* SOUNDCNT (0x500, DEF_IO16 -> readMainSoundCnt): its bytes, the halfword, and the word, whose upper half
         * (0x502-0x503) is no register: ioRead7 ignores those bytes and returns the halfword */
        if (r == 0x500 && size != 1) { *out = core.spu.readMainSoundCnt(); return 1; }
        if (size == 1 && (r == 0x500 || r == 0x501)) { *out = (uint8_t) (core.spu.readMainSoundCnt() >> (8 * (r & 1))); return 1; }
    }
    if (a & (uint32_t) (size - 1)) return 0;   /* (stages 4-5: aligned forms only; Memory aligns the others) */
    /* stage 4: SPICNT (0x1C0, DEF_IO16: readSpiCnt) as a halfword; SPIDATA (0x1C2, DEF_IO08: readSpiData) as a byte or
     * a halfword (0x1C3 is no register: ioRead7 ignores that byte) */
    /* issue #79: the card's save chip, AUXSPICNT (0x1A0, DEF_IO16: readAuxSpiCnt(1)) as a halfword, AUXSPIDATA (0x1A2,
     * DEF_IO08: readAuxSpiData(1)) as a byte or a halfword (0x1A3 is no register: ioRead7 ignores that byte) */
    if (r - 0x1A0u < 0x24u) {   /* (one compare for an address of neither) */
        if ((nds_jit_io7 & JIO7_SPI) && r == 0x1C0 && size == 2) { *out = core.spi.readSpiCnt(); return 1; }
        if ((nds_jit_io7 & JIO7_SPI) && r == 0x1C2 && size != 4) { *out = core.spi.readSpiData(); return 1; }
        if ((nds_jit_io7 & JIO7_AUX) && r == 0x1A0 && size == 2) { *out = core.cartridgeNds.readAuxSpiCnt(1); return 1; }
        if ((nds_jit_io7 & JIO7_AUX) && r == 0x1A2 && size != 4) { *out = core.cartridgeNds.readAuxSpiData(1); return 1; }
    }
    /* stage 5: RCNT (0x134: no register in DS mode, ioRead7's unknown first byte: the whole access reads 0, a
     * word too), EXTKEYIN (0x136, DEF_IO16: readExtKeyIn, a byte its half), RTC (0x138, DEF_IO08: readRtc; 0x139-0x13B
     * are no registers, ignored by a wider access) */
    if (nds_jit_io7 & JIO7_KEYRTC) {
        if (r == 0x134 || r == 0x135) { *out = 0; return 1; }
        if ((r == 0x136 && size != 4) || (r == 0x137 && size == 1)) { *out = (uint32_t) (core.input.readExtKeyIn() >> (8 * (r & 1))) & (size == 1 ? 0xFFu : 0xFFFFu); return 1; }
        if (r == 0x138) { *out = core.rtc.readRtc(); return 1; }
    }
    /* stage 5: IPCFIFORECV (0x4100000, DEF_IO32: readIpcFifoRecv(1)) as a word; a narrower load pops too, the C path */
    if ((nds_jit_io7 & JIO7_FIFO_R) && r == 0x100000 && size == 4) { *out = core.ipc.readIpcFifoRecv(1); return 1; }
    return 0;
}
#line 1578 // (issue #115: the line pgo/ knows what follows by)
/* arm7-io stage 2: a store of `size` bytes (v cut to them) at an aligned address a of the sound channels' registers
 * [0x400, 0x500) (a channel's 16 bytes: CNT 32, SAD 32, TMR 16, PNT 16, LEN 32 bits), done as Memory::ioWrite7's loop
 * does it: each register the store touches in address order, mask = the store's bytes from there on and data = the
 * value from there on, both shifted to the register's byte (IOWR_PARAMS; the 16-bit registers' functions take them cut
 * to 16 bits). So a word at TMR is TMR then PNT; every byte of the range is a register */
JIO7 static void jit_io7_sndw(Spu &spu, uint32_t a, uint32_t size, uint32_t v)
{
    int ch = (int) (a >> 4) & 15;
    for (uint32_t i = 0; i < size;) {
        uint32_t o = (a + i) & 0xFu, n = size - i, half = (o >> 2) == 2;   /* (TMR, PNT: 16 bits) */
        uint32_t mask = n == 4 ? 0xFFFFFFFFu : (1u << (8 * n)) - 1u, base = o & (half ? 1u : 3u);
        uint32_t m = mask << (8 * base), d = (v >> (8 * i)) << (8 * base);
        switch (o >> 2) {
        case 0: spu.writeSoundCnt(ch, m, d); break;
        case 1: spu.writeSoundSad(ch, m, d); break;
        case 2:
            if (o & 2) spu.writeSoundPnt(ch, (uint16_t) m, (uint16_t) d);
            else spu.writeSoundTmr(ch, (uint16_t) m, (uint16_t) d);
            break;
        default: spu.writeSoundLen(ch, m, d); break;
        }
        i += (half ? 2u : 4u) - base;
    }
}
/* every ARM7 store of the direct path (jit_io_write sends them here): first jit_io_write's own ARM7 cases (IME, IE,
 * IF, DMA0-3: the same calls, whatever the lane's switch), then the lane's, as jit_io7_read's reads: 1 = served. What
 * each lane case calls is what Memory::ioWrite7 calls for that address and width (an aligned store; an unaligned one
 * keeps the C path, where Memory aligns it), with its masks and data. None of the lane's registers ends the slice
 * (interp_store_ends_slice). */
JIO7 static int jit_io7_write(Core &core, uint32_t a, int size, uint32_t v)
{
    uint32_t r = a & 0xFFFFFFu;
    if (JIO7_SKIP(a, (uint32_t) size) || (a >> 24) != 4 || (a & (uint32_t) (size - 1))) return 0;
    if (r == 0x208) { core.interpreter[1].writeIme((uint8_t) v); return 1; }   /* (jit_io_write's, for arm7 = 1) */
    if (size == 4) {
        if (r == 0x210) { core.interpreter[1].writeIe(0xFFFFFFFFu, v); return 1; }
        if (r == 0x214) { core.interpreter[1].writeIrf(0xFFFFFFFFu, v); return 1; }
        if (r - 0xB0u < 0x30u) {
            uint32_t k = r - 0xB0u, ch = k / 12u, f = k % 12u;
            Dma &d = core.dma[1];
            if (f == 0) d.writeDmaSad((int) ch, 0xFFFFFFFFu, v); else if (f == 4) d.writeDmaDad((int) ch, 0xFFFFFFFFu, v);
            else d.writeDmaCnt((int) ch, 0xFFFFFFFFu, v);
            return 1;
        }
    }
    if (size != 4) v &= (1u << (8 * size)) - 1u;   /* (the store's bytes: ioWrite7's T value) */
    if (nds_jit_io7 & JIO7_SND_W) {
        if (r - 0x400u < 0x100u) { jit_io7_sndw(core.spu, a, (uint32_t) size, v); return 1; }
        /* SOUNDCNT (0x500, DEF_IO16): a word's upper half (0x502-0x503) is no register: ignored */
        if (r == 0x500) { core.spu.writeMainSoundCnt(size == 1 ? 0xFF : 0xFFFF, (uint16_t) v); return 1; }
        if (r == 0x501) { core.spu.writeMainSoundCnt(0xFF00, (uint16_t) (v << 8)); return 1; }
        /* SNDCAP0CNT / SNDCAP1CNT (0x508 / 0x509, DEF_IO08 -> writeSndCapCnt(x, data)): bytes only */
        if (size == 1 && (r == 0x508 || r == 0x509)) { core.spu.writeSndCapCnt((int) (r & 1), (uint8_t) v); return 1; }
    }
    /* stage 3: TMxCNT_L / TMxCNT_H (0x100 + 4x / + 2, DEF_IO16: writeTmCntL / writeTmCntH(x, 0xFFFF, v)); a word at
     * TMxCNT_L is both, L first (ioWrite7: mask 0xFFFFFFFF cut to 16 bits, then the high half) */
    if ((nds_jit_io7 & JIO7_TMR_W) && r - 0x100u < 0x10u && size != 1) {
        Timers &t = core.timers[1];
        int x = (int) (r >> 2) & 3;
        if (r & 2) t.writeTmCntH(x, 0xFFFF, (uint16_t) v);
        else {
            t.writeTmCntL(x, 0xFFFF, (uint16_t) v);
            if (size == 4) t.writeTmCntH(x, 0xFFFF, (uint16_t) (v >> 16));
        }
        return 1;
    }
    /* stage 4: SPICNT as a halfword (writeSpiCnt(0xFFFF, v)); SPIDATA as a byte or a halfword (writeSpiData(data):
     * the transfer; 0x1C3 is no register: ignored) */
    /* issue #79: AUXSPICNT as a halfword (writeAuxSpiCnt(1, 0xFFFF, v)); AUXSPIDATA as a byte or a halfword
     * (writeAuxSpiData(1, data): the save chip's next byte; 0x1A3 is no register: ignored) */
    if (r - 0x1A0u < 0x24u) {   /* (one compare for an address of neither) */
        if ((nds_jit_io7 & JIO7_SPI) && r == 0x1C0 && size == 2) { core.spi.writeSpiCnt(0xFFFF, (uint16_t) v); return 1; }
        if ((nds_jit_io7 & JIO7_SPI) && r == 0x1C2 && size != 4) { core.spi.writeSpiData((uint8_t) v); return 1; }
        if ((nds_jit_io7 & JIO7_AUX) && r == 0x1A0 && size == 2) { core.cartridgeNds.writeAuxSpiCnt(1, 0xFFFF, (uint16_t) v); return 1; }
        if ((nds_jit_io7 & JIO7_AUX) && r == 0x1A2 && size != 4) { core.cartridgeNds.writeAuxSpiData(1, (uint8_t) v); return 1; }
    }
    /* stage 5: RCNT and EXTKEYIN have no write handler (ioWrite7's unknown first byte: nothing, a word at 0x134 too);
     * RTC (0x138, DEF_IO08: writeRtc(data), the bit-bang step; 0x139-0x13B ignored) */
    if (nds_jit_io7 & JIO7_KEYRTC) {
        if (r - 0x134u < 4u) return 1;
        if (r == 0x138) { core.rtc.writeRtc((uint8_t) v); return 1; }
    }
    /* stage 5: DISPSTAT (0x004, DEF_IO16: writeDispStat(1, mask, data) at the byte's place; a word: 0x006, VCOUNT, has
     * no ARM7 write handler, ignored) */
    if ((nds_jit_io7 & JIO7_DISP_W) && (r == 0x004 || r == 0x005)) {
        uint32_t sh = 8 * (r & 1);
        core.gpu.writeDispStat(1, (uint16_t) ((size == 1 ? 0xFFu : 0xFFFFu) << sh), (uint16_t) (v << sh));
        return 1;
    }
    return 0;
}
#line 1665 // (issue #115: the line pgo/ knows what follows by)
static inline int jit_io_direct(interp_cpu_t *st, Core &core, int arm7, uint32_t a)
{
    if (!st->jit_iod) return 0;
    uint32_t top = a >> 24;
    if (top != 4 && (top != 7 || arm7 || (a & 0xFFFFFFu) >= 0x800u)) return 0;
    return !(arm7 ? core.memory.readMap7[a >> 12] : core.memory.readMap9A[a >> 12]) &&
           !(arm7 ? core.memory.writeMap7[a >> 12] : core.memory.writeMap9A[a >> 12]);
}
/* jit.c, at every slice-loop entry: whether the direct path may be used (st->jit_iod, on the CPU's hot line) */
extern "C" void interp_g_jit_iod(interp_ctx_t *x)
{
    Core &core = BlkGlue::C(&x->cpu[0]);
    x->cpu[0].jit_iod = x->cpu[1].jit_iod = !core.gbaMode && !core.memory.blkLog;
    for (int c = 0; c < 2; c++) {   /* stage 5: stub_hleret's test of HleBios::shouldCheck (0: no HLE BIOS, the C case) */
        HleBios *b = core.interpreter[c].bios;
        x->cpu[c].jit_hlewait = b ? b->waitFlagsPtr() : 0;
    }
    if (x->jit) jit_flags_update(x);
}
/* M4 stage 4 step 2: what the assembler slice driver (jit_stubs.S stub_run) needs to run BlkGlue::run_tasks and
 * Core::running.exchange(true) itself: &events' count and data pointer, the task table, the running flag's byte.
 * EventQueue keeps n and data private: they are found next to its public headCycles (declaration order) and checked
 * against its public interface at every call; any mismatch leaves the pointers 0 and the driver calls interp_g_tasks /
 * interp_g_running as before (a layout change of Core's scheduler can only make it slower, not wrong). */
static_assert(sizeof(SchedEvent) == 8 && offsetof(SchedEvent, cycles) == 4, "stub_run reads {task (low byte), cycles}");
static_assert(offsetof(SchedTaskFn, fn) == 0 && offsetof(SchedTaskFn, obj) == sizeof(void *) &&
              offsetof(SchedTaskFn, arg) == 2 * sizeof(void *) && sizeof(SchedTaskFn) == 3 * sizeof(void *),
              "stub_run calls tasks[t].fn(obj, arg) from a 12-byte entry");
static_assert(sizeof(std::atomic<bool>) == 1, "running.exchange(true) as one byte");
extern "C" void interp_g_jit_drv(interp_ctx_t *x)
{
    Core &core = BlkGlue::C(&x->cpu[0]);
    EventQueue &q = core.events;
    uint32_t *n = (uint32_t *) (void *) ((char *) &q.headCycles + 4);
    SchedEvent **data = (SchedEvent **) (void *) ((char *) &q.headCycles + ((12 + alignof(SchedEvent *) - 1) & ~(alignof(SchedEvent *) - 1)));
    int ok = *n == q.size() && *n > 0 && *data + *n - 1 == q.begin() && &(*data)[*n - 1].cycles == &q[0].cycles &&
             q.headCycles == q[0].cycles;
    uint8_t *run = (uint8_t *) (void *) &core.running;
    int rok = (*run != 0) == core.running.load();
    int mok = ok && rok && !core.gbaMode && !core.memory.blkLog;
    for (int c = 0; c < 2; c++) {
        x->cpu[c].jit_evn = ok ? n : 0;
        x->cpu[c].jit_evdata = ok ? (void **) (void *) data : 0;
        x->cpu[c].jit_tasks = ok ? (const void *) core.tasks : 0;
        x->cpu[c].jit_runp = rok ? run : 0;
        x->cpu[c].jit_modep = mok ? &core.runMode : 0;
        x->cpu[c].jit_exitp = mok ? &core.drvExit : 0;
    }
}
/* 1 = served directly (*out set) */
static inline int jit_g_read_i(interp_cpu_t *st, uint32_t a, int size, uint32_t *out)
{
#ifdef __arm__
    Core &core = BlkGlue::C(st);
#ifdef JIT_IO7_BISECT
    if (st->arm7 && jit_io7_skip(a, (uint32_t) size)) { *out = interp_g_read(st, a, size); return 0; }
#endif
    if (jit_io_direct(st, core, st->arm7, a) &&
        (jit_io_read(core, st->arm7, a, size, out) || (st->arm7 && jit_io7_read(core, a, size, out)))) {   /* (arm7-io) */
        tlb_touch(st, a);
        st->jit_ndirect++;
        return 1;
    }
#endif
    *out = interp_g_read(st, a, size);
    return 0;
}
static inline int jit_g_write_i(interp_cpu_t *st, uint32_t a, int size, uint32_t v)
{
#ifdef __arm__
    Core &core = BlkGlue::C(st);
#ifdef JIT_IO7_BISECT
    if (st->arm7 && jit_io7_skip(a, (uint32_t) size)) { interp_g_write(st, a, size, v); return 0; }
#endif
    if (jit_io_direct(st, core, st->arm7, a)) {
        int sh = interp_store_ends_slice(a);   /* (interp_g_write's slice rule) */
        tlb_touch(st, a);
        if (jit_io_write(core, st->arm7, a, size, v)) {
            st->jit_ndirect++;
            if (sh && st->ctx->slices) st->shorten = 1;
            return 1;
        }
    }
#endif
    interp_g_write(st, a, size, v);
    return 0;
}
extern "C" uint32_t jit_g_read(interp_cpu_t *st, uint32_t a, int size) { uint32_t v; jit_g_read_i(st, a, size, &v); return v; }
extern "C" void jit_g_write(interp_cpu_t *st, uint32_t a, int size, uint32_t v) { jit_g_write_i(st, a, size, v); }
extern "C" void jit_g_gxfifo_run(interp_cpu_t *st, const uint32_t *words, uint32_t n)
{
    CPT('w', st->arm7 << 7 | (st->cpsr & 0x1F), 0x4000400, words[0], 1, n);
    ((Core *) st->core)->gpu3D.writeGxFifoRun(words, n);
}
#if !defined(_TINSPIRE) && !defined(NDS_TNS_PARITY)   /* unit-test hooks: not in the calculator build (hardware review E, N1: with what only they reach, 120 KB of text and 10 KB of data; suite tns_link checks it) */
/* jit_mem's comparison of the two ways (the test core p): direct 1 = jit_g_read/write, 0 = interp_g_*; *served bit 0
 * = the direct path served it, bit 1 = the access ended the slice (st->shorten). A read returns the value. */
extern "C" uint32_t blk_test_io(void *p, int cpu, uint32_t a, int size, uint32_t v, int write, int direct, int *served)
{
    Core *c = (Core *) p;
    interp_cpu_t *st = &BlkGlue::ctx(c)->cpu[cpu];
    uint32_t r = 0;
    uint8_t log = c->memory.blkLog;
    c->memory.blkLog = 0;   /* (the test cores log every store; the direct path stays off while a log is kept) */
    interp_g_jit_iod(BlkGlue::ctx(c));
    st->shorten = 0;
    if (write) {
        if (direct) *served = jit_g_write_i(st, a, size, v); else { interp_g_write(st, a, size, v); *served = 0; }
    } else if (direct) *served = jit_g_read_i(st, a, size, &r);
    else { r = interp_g_read(st, a, size); *served = 0; }
    *served |= st->shorten << 1;
    st->shorten = 0;
    c->memory.blkLog = log;
    interp_g_jit_iod(BlkGlue::ctx(c));
    return r;
}
#endif   /* !_TINSPIRE */
/* ---- M4 JIT stage 3: the I/O registers translated code calls directly (per-site thunks, jit.c jit_thunk_try) ----
 * One function per register and direction, (st, value) -> the value read, called by the shared stubs stub_io /
 * stub_io_x (jit_stubs.S IOSTUB) after the time is written (Core::globalCycles = the access's start time, as SYNC_OUT): the
 * same call jit_io_read / jit_io_write make for an aligned access of the register's width. Only the registers whose
 * handlers can neither end the slice nor change a map, the code, the pipeline or the CPU state are here; which of them
 * may schedule (and so need the budget re-derived after the call) is the class (DEVNOTES "CPU track: M4 JIT, stage
 * 3", the proof per register). Kept together by name in the hot stretch (sram/hot_sections.ld; one hot run of I-cache lines). */
#define JTK __attribute__((noinline)) static uint32_t
#define JC(st) (*(Core *) (st)->core)
JTK jit_tk_r_ime(interp_cpu_t *st, uint32_t) { return JC(st).interpreter[st->arm7].readIme(); }
JTK jit_tk_r_ie(interp_cpu_t *st, uint32_t) { return JC(st).interpreter[st->arm7].readIe(); }
JTK jit_tk_r_if(interp_cpu_t *st, uint32_t) { return JC(st).interpreter[st->arm7].readIrf(); }
JTK jit_tk_r_romctrl(interp_cpu_t *st, uint32_t) { return JC(st).cartridgeNds.readRomCtrl(st->arm7); }
JTK jit_tk_r_romdata(interp_cpu_t *st, uint32_t) { return JC(st).cartridgeNds.readRomDataIn(st->arm7); }
static_assert(offsetof(Memory, oam) % 2 == 0, "Memory::oam must be halfword aligned for jit_tk_w_oam16");
JTK jit_tk_w_oam16(interp_cpu_t *st, uint32_t v)
{
    Core &core = JC(st);
    Memory &m = core.memory;
    if (__builtin_expect(m.g2dDue, 0)) g2dFlushAll(&core, G2D_FL_OAM);
    uint32_t off = st->jit_arg & 0x7FEu;
    uint16_t *p = (uint16_t *) (void *) &m.oam[off];
    uint16_t nv = (uint16_t) v;
    if (*p != nv) { *p = nv; m.oamGen[off >> 10]++; }
    return 0;
}
JTK jit_tk_r_divnl(interp_cpu_t *st, uint32_t) { return JC(st).divSqrt.readDivNumerL(); }
JTK jit_tk_r_divnh(interp_cpu_t *st, uint32_t) { return JC(st).divSqrt.readDivNumerH(); }
JTK jit_tk_r_divdl(interp_cpu_t *st, uint32_t) { return JC(st).divSqrt.readDivDenomL(); }
JTK jit_tk_r_divdh(interp_cpu_t *st, uint32_t) { return JC(st).divSqrt.readDivDenomH(); }
JTK jit_tk_r_divrl(interp_cpu_t *st, uint32_t) { return JC(st).divSqrt.readDivResultL(); }
JTK jit_tk_r_divrh(interp_cpu_t *st, uint32_t) { return JC(st).divSqrt.readDivResultH(); }
JTK jit_tk_r_divml(interp_cpu_t *st, uint32_t) { return JC(st).divSqrt.readDivRemResultL(); }
JTK jit_tk_r_divmh(interp_cpu_t *st, uint32_t) { return JC(st).divSqrt.readDivRemResultH(); }
JTK jit_tk_r_sqrtr(interp_cpu_t *st, uint32_t) { return JC(st).divSqrt.readSqrtResult(); }
JTK jit_tk_r_sqrtpl(interp_cpu_t *st, uint32_t) { return JC(st).divSqrt.readSqrtParamL(); }
JTK jit_tk_r_sqrtph(interp_cpu_t *st, uint32_t) { return JC(st).divSqrt.readSqrtParamH(); }
JTK jit_tk_r_gxstat(interp_cpu_t *st, uint32_t) { LZP(lzp.gxstatReads++); return JC(st).gpu3D.readGxStat(); }
JTK jit_tk_r_divcnt(interp_cpu_t *st, uint32_t) { return JC(st).divSqrt.readDivCnt(); }
JTK jit_tk_r_sqrtcnt(interp_cpu_t *st, uint32_t) { return JC(st).divSqrt.readSqrtCnt(); }
JTK jit_tk_r_dispstat(interp_cpu_t *st, uint32_t) { return JC(st).gpu.readDispStat(st->arm7); }
JTK jit_tk_r_vcount(interp_cpu_t *st, uint32_t) { return JC(st).gpu.readVCount(); }
JTK jit_tk_r_keyinput(interp_cpu_t *st, uint32_t) { return JC(st).input.readKeyInput(); }
JTK jit_tk_r_ipcsync(interp_cpu_t *st, uint32_t) { return JC(st).ipc.readIpcSync(st->arm7); }
JTK jit_tk_r_ipcfifocnt(interp_cpu_t *st, uint32_t) { return JC(st).ipc.readIpcFifoCnt(st->arm7); }
JTK jit_tk_r_tm0l(interp_cpu_t *st, uint32_t) { return JC(st).timers[st->arm7].readTmCntL(0); }
JTK jit_tk_r_tm1l(interp_cpu_t *st, uint32_t) { return JC(st).timers[st->arm7].readTmCntL(1); }
JTK jit_tk_r_tm2l(interp_cpu_t *st, uint32_t) { return JC(st).timers[st->arm7].readTmCntL(2); }
JTK jit_tk_r_tm3l(interp_cpu_t *st, uint32_t) { return JC(st).timers[st->arm7].readTmCntL(3); }
JTK jit_tk_r_tm0h(interp_cpu_t *st, uint32_t) { return JC(st).timers[st->arm7].readTmCntH(0); }
JTK jit_tk_r_tm1h(interp_cpu_t *st, uint32_t) { return JC(st).timers[st->arm7].readTmCntH(1); }
JTK jit_tk_r_tm2h(interp_cpu_t *st, uint32_t) { return JC(st).timers[st->arm7].readTmCntH(2); }
JTK jit_tk_r_tm3h(interp_cpu_t *st, uint32_t) { return JC(st).timers[st->arm7].readTmCntH(3); }
JTK jit_tk_w_divnl(interp_cpu_t *st, uint32_t v) { JC(st).divSqrt.writeDivNumerL(0xFFFFFFFFu, v); return 0; }
JTK jit_tk_w_divnh(interp_cpu_t *st, uint32_t v) { JC(st).divSqrt.writeDivNumerH(0xFFFFFFFFu, v); return 0; }
JTK jit_tk_w_divdl(interp_cpu_t *st, uint32_t v) { JC(st).divSqrt.writeDivDenomL(0xFFFFFFFFu, v); return 0; }
JTK jit_tk_w_divdh(interp_cpu_t *st, uint32_t v) { JC(st).divSqrt.writeDivDenomH(0xFFFFFFFFu, v); return 0; }
JTK jit_tk_w_sqrtpl(interp_cpu_t *st, uint32_t v) { JC(st).divSqrt.writeSqrtParamL(0xFFFFFFFFu, v); return 0; }
JTK jit_tk_w_sqrtph(interp_cpu_t *st, uint32_t v) { JC(st).divSqrt.writeSqrtParamH(0xFFFFFFFFu, v); return 0; }
JTK jit_tk_w_divcnt(interp_cpu_t *st, uint32_t v) { JC(st).divSqrt.writeDivCnt(0xFFFF, (uint16_t) v); return 0; }
JTK jit_tk_w_sqrtcnt(interp_cpu_t *st, uint32_t v) { JC(st).divSqrt.writeSqrtCnt(0xFFFF, (uint16_t) v); return 0; }
/* cls 1 because writeGxFifo may schedule (GPU3D_COMMANDS, the FIFO-full halt's UPDATE_RUN); under gx1's gxfast it would
 * run runCommands itself, whose GX_DMA / GX_IRQ / GX_UNHALT also only schedule, but jit_io_thunk gives no GXFIFO thunk
 * then (review-jit3-hw finding 3): the C path serves them */
/* dec12-harvest (plat60 027e28c): Gpu3D::writeGxFifo32, the same word in one call (headless gx32=0: writeGxFifo); the
 * GEOM_CHECK build keeps writeGxFifo, whose wrapper runs the oracle too */
#ifdef GEOM_CHECK
JTK jit_tk_w_gxfifo(interp_cpu_t *st, uint32_t v) { JC(st).gpu3D.writeGxFifo(0xFFFFFFFFu, v); return 0; }
#else
/* (only while a stretch is recorded, where it pays: drawn frames keep writeGxFifo, in the hot stretch; MKDS draws every
 * frame and lost 0.4% to it, DEVNOTES dec12-harvest) */
JTK jit_tk_w_gxfifo(interp_cpu_t *st, uint32_t v) {
    Gpu3D &g = JC(st).gpu3D;
    LZP(g.skipping() ? lzp.cpuWordsSkip++ : 0);
    if (g.skipping()) g.writeGxFifo32(v); else g.writeGxFifo(0xFFFFFFFFu, v); // (gx32=0: writeGxFifo32 passes it on)
    return 0;
}
#endif
/* stage 5 step 2: DMA0-3 (both CPUs: dma[arm7]), the geometry command ports, GXSTAT's store, CLIPMTX / VECMTX */
#define JTK_DMA(n) \
JTK jit_tk_w_dsad##n(interp_cpu_t *st, uint32_t v) { JC(st).dma[st->arm7].writeDmaSad(n, 0xFFFFFFFFu, v); return 0; } \
JTK jit_tk_w_ddad##n(interp_cpu_t *st, uint32_t v) { JC(st).dma[st->arm7].writeDmaDad(n, 0xFFFFFFFFu, v); return 0; } \
JTK jit_tk_w_dcnt##n(interp_cpu_t *st, uint32_t v) { JC(st).dma[st->arm7].writeDmaCnt(n, 0xFFFFFFFFu, v); return 0; } \
JTK jit_tk_r_dsad##n(interp_cpu_t *st, uint32_t) { return JC(st).dma[st->arm7].readDmaSad(n); } \
JTK jit_tk_r_ddad##n(interp_cpu_t *st, uint32_t) { return JC(st).dma[st->arm7].readDmaDad(n); } \
JTK jit_tk_r_dcnt##n(interp_cpu_t *st, uint32_t) { return JC(st).dma[st->arm7].readDmaCnt(n); }
JTK_DMA(0) JTK_DMA(1) JTK_DMA(2) JTK_DMA(3)
#undef JTK_DMA
#define X(o, f) JTK jit_tk_gx_##f(interp_cpu_t *st, uint32_t v) { JC(st).gpu3D.f(0xFFFFFFFFu, v); return 0; }
JIT_GX_PORTS(X)
#undef X
JTK jit_tk_w_gxstat(interp_cpu_t *st, uint32_t v) { JC(st).gpu3D.writeGxStat(0xFFFFFFFFu, v); return 0; }
#define JTK_MTX(n) \
JTK jit_tk_r_clip##n(interp_cpu_t *st, uint32_t) { return JC(st).gpu3D.readClipMtxResult(n); }
JTK_MTX(0) JTK_MTX(1) JTK_MTX(2) JTK_MTX(3) JTK_MTX(4) JTK_MTX(5) JTK_MTX(6) JTK_MTX(7) JTK_MTX(8) JTK_MTX(9) JTK_MTX(10)
JTK_MTX(11) JTK_MTX(12) JTK_MTX(13) JTK_MTX(14) JTK_MTX(15)
#undef JTK_MTX
#define JTK_VEC(n) \
JTK jit_tk_r_vec##n(interp_cpu_t *st, uint32_t) { return JC(st).gpu3D.readVecMtxResult(n); }
JTK_VEC(0) JTK_VEC(1) JTK_VEC(2) JTK_VEC(3) JTK_VEC(4) JTK_VEC(5) JTK_VEC(6) JTK_VEC(7) JTK_VEC(8)
#undef JTK_VEC
/* stage 5 step 2: the register families a thunk serves whatever the address in them is: a site that writes the DMA
 * channel or the command port it is given (the SDK's DMA set-up and geometry command functions) checks the range in its
 * thunk and leaves the address in st->jit_arg (free while translated code runs) for the family's function, which does
 * what jit_io_read / jit_io_write do for that address; a hole between the command ports goes to Memory::write (its
 * ioWrite9 default: nothing but a log line). The proofs of the single registers' classes hold for every member */
JTK jit_tk_w_dma(interp_cpu_t *st, uint32_t v)
{
    uint32_t k = (st->jit_arg & 0xFFu) - 0xB0u, ch = k / 12u, f = k % 12u;
    Dma &d = JC(st).dma[st->arm7];
    if (f == 0) d.writeDmaSad((int) ch, 0xFFFFFFFFu, v); else if (f == 4) d.writeDmaDad((int) ch, 0xFFFFFFFFu, v);
    else d.writeDmaCnt((int) ch, 0xFFFFFFFFu, v);
    return 0;
}
JTK jit_tk_r_dma(interp_cpu_t *st, uint32_t)
{
    uint32_t k = (st->jit_arg & 0xFFu) - 0xB0u, ch = k / 12u, f = k % 12u;
    Dma &d = JC(st).dma[st->arm7];
    return f == 0 ? d.readDmaSad((int) ch) : f == 4 ? d.readDmaDad((int) ch) : d.readDmaCnt((int) ch);
}
JTK jit_tk_w_gxport(interp_cpu_t *st, uint32_t v)
{
    switch (st->jit_arg & 0xFFFu) {
#define X(o, f) case o: JC(st).gpu3D.f(0xFFFFFFFFu, v); return 0;
    JIT_GX_PORTS(X)
#undef X
    default: JC(st).memory.write<uint32_t>(0, st->jit_arg, v); return 0;   /* (not reached: the thunk misses the holes) */
    }
}
/* stage 4 step 1: the interrupt registers' stores (jit_io_write's calls; they no longer end the slice) */
JTK jit_tk_w_ime(interp_cpu_t *st, uint32_t v) { JC(st).interpreter[st->arm7].writeIme((uint8_t) v); return 0; }
JTK jit_tk_w_ie(interp_cpu_t *st, uint32_t v) { JC(st).interpreter[st->arm7].writeIe(0xFFFFFFFFu, v); return 0; }
JTK jit_tk_w_if(interp_cpu_t *st, uint32_t v) { JC(st).interpreter[st->arm7].writeIrf(0xFFFFFFFFu, v); return 0; }
/* sdk-leaf: the store functions of the SDK leaves' intrinsics (jit_emit.c jit_sdk_emit writes them into the block: addresses taken in code) */
extern "C" void jit_sdk_fns(uint32_t *w_ime, uint32_t *w_ie, uint32_t *w_if)
{
    *w_ime = (uint32_t) (uintptr_t) jit_tk_w_ime;
    *w_ie = (uint32_t) (uintptr_t) jit_tk_w_ie;
    *w_if = (uint32_t) (uintptr_t) jit_tk_w_if;
}
#undef JTK
/* dec05 arm7-io: the ARM7's register functions for its thunks (jit_io7_read's calls, the same cuts), in .text.jit_io7
 * with jit_io7_read (not in the hot stretch: brief-arm7-io.md "Placement"). Named jit_io7_* (not jit_tk_*: the
 * stretch's line takes every jit_tk_*, sram/hot_sections.ld, tools/speed/sram_hot.py SECT_OF). Stage 1, the sound
 * reads, class 0: Spu::readSoundCnt / readSndCapCnt / readMainSoundCnt are syncLate() and a field (spu.h), and no
 * thunk is made while syncLate can do anything (spuev, Spu::lateEvents(): it mixes, and a capture store could reach
 * code; lateN only ever goes to 0 after the core is built, spu.cpp setLate / setSilent, so a thunk made with it 0 stays
 * valid). Nothing here schedules, halts, interrupts, ends the slice or changes a map, the code or the CPU state.
 * dec13 spu-late (Spu::setDefer, on by default in loose slice mode) keeps every thunk: its samples are deferred only
 * while the ARM7 is halted, and Interpreter::unhaltAct mixes them and puts the SPU event back at the next sample
 * before the ARM7 runs again (Spu::deferWake), so syncLate finds nothing deferred in any ARM7 access (spu_mix's
 * defer test checks it at every sample); no thunk depends on the capture units, so none is invalidated when they
 * switch. */
#define JTK7 __attribute__((section(".text.jit_io7"), noinline)) static uint32_t
/* the family's (st->jit_arg = the address: a SOUNDxCNT byte, halfword or word, jit_io_family's amask) */
JTK7 jit_io7_r_sndcnt8(interp_cpu_t *st, uint32_t) { uint32_t a = st->jit_arg; return (uint8_t) (JC(st).spu.readSoundCnt((int) (a >> 4) & 15) >> (8 * (a & 3))); }
JTK7 jit_io7_r_sndcnt16(interp_cpu_t *st, uint32_t) { uint32_t a = st->jit_arg; return (uint16_t) (JC(st).spu.readSoundCnt((int) (a >> 4) & 15) >> (8 * (a & 2))); }
JTK7 jit_io7_r_sndcnt32(interp_cpu_t *st, uint32_t) { return JC(st).spu.readSoundCnt((int) (st->jit_arg >> 4) & 15); }
JTK7 jit_io7_r_sndcap0(interp_cpu_t *st, uint32_t) { return JC(st).spu.readSndCapCnt(0); }
JTK7 jit_io7_r_sndcap1(interp_cpu_t *st, uint32_t) { return JC(st).spu.readSndCapCnt(1); }
JTK7 jit_io7_r_soundcnt(interp_cpu_t *st, uint32_t) { return JC(st).spu.readMainSoundCnt(); }   /* (r16 and r32) */
JTK7 jit_io7_r_soundcnt0(interp_cpu_t *st, uint32_t) { return (uint8_t) JC(st).spu.readMainSoundCnt(); }
JTK7 jit_io7_r_soundcnt1(interp_cpu_t *st, uint32_t) { return (uint8_t) (JC(st).spu.readMainSoundCnt() >> 8); }
/* stage 2, the sound registers' stores (jit_io7_write's calls), class 1: Spu::writeSoundCnt / Sad / Tmr / Pnt / Len,
 * writeMainSoundCnt and writeSndCapCnt (spu.cpp) do syncLate (nothing: no thunk under spuev, as stage 1), the silent
 * modes' sync of the channel or unit to now (arithmetic on the SPU's fields), syncW (rewindWindow: the window's
 * channels decoded again into its sums, reads of sample data only), the field, startChannel (an ADPCM header read
 * through Memory::read, as on the C path), and at the end silChanPost / silCapPost / silQueue, which may unschedule and
 * schedule NDS_SPU_SAMPLE: the budget is re-derived after the call. No store to guest memory (the capture stores are
 * made at the sample's event only: runSampleFast / captureExact / captureUnit), no interrupt, no halt, no map. The
 * family's functions take the address from st->jit_arg; the value is cut to the store's width (r1 is the register) */
JTK7 jit_io7_w_snd8(interp_cpu_t *st, uint32_t v) { jit_io7_sndw(JC(st).spu, st->jit_arg, 1, (uint8_t) v); return 0; }
JTK7 jit_io7_w_snd16(interp_cpu_t *st, uint32_t v) { jit_io7_sndw(JC(st).spu, st->jit_arg, 2, (uint16_t) v); return 0; }
JTK7 jit_io7_w_snd32(interp_cpu_t *st, uint32_t v) { jit_io7_sndw(JC(st).spu, st->jit_arg, 4, v); return 0; }
JTK7 jit_io7_w_soundcnt(interp_cpu_t *st, uint32_t v) { JC(st).spu.writeMainSoundCnt(0xFFFF, (uint16_t) v); return 0; }   /* (w16, w32) */
JTK7 jit_io7_w_soundcnt0(interp_cpu_t *st, uint32_t v) { JC(st).spu.writeMainSoundCnt(0xFF, (uint8_t) v); return 0; }
JTK7 jit_io7_w_soundcnt1(interp_cpu_t *st, uint32_t v) { JC(st).spu.writeMainSoundCnt(0xFF00, (uint16_t) ((v & 0xFF) << 8)); return 0; }
JTK7 jit_io7_w_sndcap0(interp_cpu_t *st, uint32_t v) { JC(st).spu.writeSndCapCnt(0, (uint8_t) v); return 0; }
JTK7 jit_io7_w_sndcap1(interp_cpu_t *st, uint32_t v) { JC(st).spu.writeSndCapCnt(1, (uint8_t) v); return 0; }
/* stage 3, the ARM7's timer stores, one family over TM0CNT_L .. TM3CNT_H (st->jit_arg = the address), class 1:
 * Timers::writeTmCntL sets the reload only; writeTmCntH brings the count up to Core::globalCycles (the access's start,
 * written by stub_io_x), sets the fields and may schedule the overflow (TIMER7_OVERFLOWx at (0x10000 - count) << shift
 * from now: timers.cpp). Neither interrupts (the IRQ is sent by overflow, an event), halts or maps anything */
JTK7 jit_io7_w_tm16(interp_cpu_t *st, uint32_t v)
{
    uint32_t a = st->jit_arg;
    Timers &t = JC(st).timers[1];
    if (a & 2) t.writeTmCntH((int) (a >> 2) & 3, 0xFFFF, (uint16_t) v); else t.writeTmCntL((int) (a >> 2) & 3, 0xFFFF, (uint16_t) v);
    return 0;
}
JTK7 jit_io7_w_tm32(interp_cpu_t *st, uint32_t v)
{
    int x = (int) (st->jit_arg >> 2) & 3;
    Timers &t = JC(st).timers[1];
    t.writeTmCntL(x, 0xFFFF, (uint16_t) v);
    t.writeTmCntH(x, 0xFFFF, (uint16_t) (v >> 16));
    return 0;
}
/* stage 4, SPI (single registers): readSpiCnt / readSpiData read a field, writeSpiCnt writes the fields (mask
 * 0xCF03): class 0. writeSpiData runs the byte's transfer (the firmware's bytes, the touchscreen's ADC, the
 * microphone's sample from Core::globalCycles: fields and the firmware image) and, with SPICNT bit 14, sends IRQ 23 to
 * the ARM7, the CPU that is running: Interpreter::sendInterrupt sets IF and at most schedules ARM7_INTERRUPT (its
 * unhalt(0) does nothing to a running CPU): class 1 */
JTK7 jit_io7_r_spicnt(interp_cpu_t *st, uint32_t) { return JC(st).spi.readSpiCnt(); }
JTK7 jit_io7_r_spidata(interp_cpu_t *st, uint32_t) { return JC(st).spi.readSpiData(); }
JTK7 jit_io7_w_spicnt(interp_cpu_t *st, uint32_t v) { JC(st).spi.writeSpiCnt(0xFFFF, (uint16_t) v); return 0; }
JTK7 jit_io7_w_spidata(interp_cpu_t *st, uint32_t v) { JC(st).spi.writeSpiData((uint8_t) v); return 0; }
/* issue #79, the card's save chip (single registers), class 0: the reads and writeAuxSpiCnt are a field (mask 0xE043);
 * writeAuxSpiData steps the chip's command: the cartridge's fields and the save memory (a game that is in no list may
 * get a larger one). Nothing schedules or interrupts: the busy bit never shows, the byte is there at once */
JTK7 jit_io7_r_auxcnt(interp_cpu_t *st, uint32_t) { return JC(st).cartridgeNds.readAuxSpiCnt(1); }
JTK7 jit_io7_r_auxdata(interp_cpu_t *st, uint32_t) { return JC(st).cartridgeNds.readAuxSpiData(1); }
JTK7 jit_io7_w_auxcnt(interp_cpu_t *st, uint32_t v) { JC(st).cartridgeNds.writeAuxSpiCnt(1, 0xFFFF, (uint16_t) v); return 0; }
JTK7 jit_io7_w_auxdata(interp_cpu_t *st, uint32_t v) { JC(st).cartridgeNds.writeAuxSpiData(1, (uint8_t) v); return 0; }
#line 1989 // (issue #115: the line pgo/ knows what follows by)
/* stage 5, class 0 (single registers). RCNT: no register (loads 0, stores nothing; EXTKEYIN's stores too).
 * Input::readExtKeyIn is a field. Rtc::readRtc reads fields; Rtc::writeRtc sets the register and steps the bit-bang
 * (updateRtc: the command's bits, readRegister / writeRegister on the RTC's fields, updateDateTime from the host's
 * std::time / localtime as on the C path, reset): fields only. Gpu::writeDispStat(1, ..) writes the field (mask
 * 0xFFB8; the VCount match is looked at by the scanline events only) */
JTK7 jit_io7_r_zero(interp_cpu_t *, uint32_t) { return 0; }
JTK7 jit_io7_w_none(interp_cpu_t *, uint32_t) { return 0; }
JTK7 jit_io7_r_extkey(interp_cpu_t *st, uint32_t) { return JC(st).input.readExtKeyIn(); }
JTK7 jit_io7_r_extkey0(interp_cpu_t *st, uint32_t) { return (uint8_t) JC(st).input.readExtKeyIn(); }
JTK7 jit_io7_r_extkey1(interp_cpu_t *st, uint32_t) { return (uint8_t) (JC(st).input.readExtKeyIn() >> 8); }
JTK7 jit_io7_r_rtc(interp_cpu_t *st, uint32_t) { return JC(st).rtc.readRtc(); }
JTK7 jit_io7_w_rtc(interp_cpu_t *st, uint32_t v) { JC(st).rtc.writeRtc((uint8_t) v); return 0; }
JTK7 jit_io7_w_dispstat(interp_cpu_t *st, uint32_t v) { JC(st).gpu.writeDispStat(1, 0xFFFF, (uint16_t) v); return 0; }   /* (w16, w32) */
JTK7 jit_io7_w_dispstat0(interp_cpu_t *st, uint32_t v) { JC(st).gpu.writeDispStat(1, 0xFF, (uint8_t) v); return 0; }
JTK7 jit_io7_w_dispstat1(interp_cpu_t *st, uint32_t v) { JC(st).gpu.writeDispStat(1, 0xFF00, (uint16_t) ((v & 0xFF) << 8)); return 0; }
/* stage 5, IPCFIFORECV, class 1: Ipc::readIpcFifoRecv(1) pops the ARM9's send FIFO (fields) and, when that empties it
 * with the ARM9's send-empty IRQ enabled, sends IRQ 17 to the ARM9: Interpreter::sendInterrupt sets its IF and at most
 * schedules ARM9_INTERRUPT (IME and I clear), or with IME set and the ARM9 halted unhalts it (unhaltAct: the halt bit,
 * NooDS's cycles = 0 and UPDATE_RUN scheduled now). Schedules only, as on the C path, where nothing else follows the
 * load either (a load never ends the slice: interp_store_ends_slice); the budget is re-derived after the call */
JTK7 jit_io7_r_fiforecv(interp_cpu_t *st, uint32_t) { return JC(st).ipc.readIpcFifoRecv(1); }
#undef JTK7
/* the function a single-register thunk of the ARM7's lane registers calls for (a, size, store), or 0 (cls as
 * jit_io_thunk's). The sound channels are a family (jit_io_family) only: their thunk functions take the address from
 * st->jit_arg, which a single-register thunk does not set. Only forms jit_io7_read / jit_io7_write serve (jit_io_thunk
 * asks it first for every ARM7 address) */
static __attribute__((noinline)) uint32_t jit_io7_thunk(interp_cpu_t *st, uint32_t a, int size, int store, int *cls)
{
    uint32_t r = a & 0xFFFFFFu;
    *cls = 0;
    if (JIO7_SKIP(a, (uint32_t) size)) return 0;
    if (!store && (nds_jit_io7 & JIO7_SND_R) && !JC(st).spu.lateEvents()) {
        if (size == 1 && r == 0x508) return (uint32_t) (uintptr_t) jit_io7_r_sndcap0;
        if (size == 1 && r == 0x509) return (uint32_t) (uintptr_t) jit_io7_r_sndcap1;
        if (size != 1 && r == 0x500) return (uint32_t) (uintptr_t) jit_io7_r_soundcnt;
        if (size == 1 && r == 0x500) return (uint32_t) (uintptr_t) jit_io7_r_soundcnt0;
        if (size == 1 && r == 0x501) return (uint32_t) (uintptr_t) jit_io7_r_soundcnt1;
    }
    if (store && (nds_jit_io7 & JIO7_SND_W) && !JC(st).spu.lateEvents()) {   /* stage 2 (class 1) */
        *cls = 1;
        if (r == 0x500) return (uint32_t) (uintptr_t) (size == 1 ? jit_io7_w_soundcnt0 : jit_io7_w_soundcnt);
        if (r == 0x501) return (uint32_t) (uintptr_t) jit_io7_w_soundcnt1;
        if (size == 1 && r == 0x508) return (uint32_t) (uintptr_t) jit_io7_w_sndcap0;
        if (size == 1 && r == 0x509) return (uint32_t) (uintptr_t) jit_io7_w_sndcap1;
        *cls = 0;
    }
    if ((nds_jit_io7 & JIO7_SPI) && (r == 0x1C0 ? size == 2 : r == 0x1C2 && size != 4)) {   /* stage 4 */
        if (!store) return (uint32_t) (uintptr_t) (r == 0x1C0 ? jit_io7_r_spicnt : jit_io7_r_spidata);
        *cls = r == 0x1C2;
        return (uint32_t) (uintptr_t) (r == 0x1C0 ? jit_io7_w_spicnt : jit_io7_w_spidata);
    }
    if ((nds_jit_io7 & JIO7_AUX) && (r == 0x1A0 ? size == 2 : r == 0x1A2 && size != 4)) {   /* issue #79 */
        if (!store) return (uint32_t) (uintptr_t) (r == 0x1A0 ? jit_io7_r_auxcnt : jit_io7_r_auxdata);
        return (uint32_t) (uintptr_t) (r == 0x1A0 ? jit_io7_w_auxcnt : jit_io7_w_auxdata);
    }
    if ((nds_jit_io7 & JIO7_KEYRTC) && r - 0x134u < 5u) {   /* stage 5 (jit_io7_read / jit_io7_write's forms) */
        if (store) return (uint32_t) (uintptr_t) (r == 0x138 ? jit_io7_w_rtc : jit_io7_w_none);
        if (r == 0x138) return (uint32_t) (uintptr_t) jit_io7_r_rtc;
        if (r < 0x136) return (uint32_t) (uintptr_t) jit_io7_r_zero;
        if (size == 4) return 0;
        return (uint32_t) (uintptr_t) (size == 2 ? jit_io7_r_extkey : r == 0x136 ? jit_io7_r_extkey0 : jit_io7_r_extkey1);
    }
    if ((nds_jit_io7 & JIO7_DISP_W) && store && (r == 0x004 || r == 0x005))
        return (uint32_t) (uintptr_t) (size != 1 ? jit_io7_w_dispstat : r == 0x004 ? jit_io7_w_dispstat0 : jit_io7_w_dispstat1);
    if ((nds_jit_io7 & JIO7_FIFO_R) && !store && r == 0x100000 && size == 4) {
        *cls = 1;
        return (uint32_t) (uintptr_t) jit_io7_r_fiforecv;
    }
    return 0;
}
#line 2055 // (issue #115: the line pgo/ knows what follows by)
/* jit_io_family's ARM7 part: the 16 sound channels' SOUNDxCNT reads at the site's width, [0x400, 0x500) with the
 * thunk's `tst r0, #amask` taking only the CNT word's bytes of each channel (bits 3:2 clear) at the width's alignment;
 * any other address of the range (SAD, TMR, PNT, LEN: write-only) takes the miss path, the site's memory stub.
 * Stage 2: the channels' stores at the site's width, any aligned address of the range (every byte is a register:
 * jit_io7_sndw), class 1 */
static __attribute__((noinline)) uint32_t jit_io7_family(interp_cpu_t *st, uint32_t a, int size, int store, uint32_t *base, uint32_t *lo,
                                                         uint32_t *n, uint32_t *amask, int *cls)
{
    uint32_t r = a & 0xFFFFFFu;
    if (store && r - 0x100u < 0x10u) {   /* stage 3: the timers' stores, w16 at any of the 8 halfwords, w32 at TMxCNT_L */
        if (!(nds_jit_io7 & JIO7_TMR_W) || size == 1 || (a & (uint32_t) (size - 1)) || JIO7_SKIP(0x04000100u, 0x10u)) return 0;
        *base = 0x04000000u; *lo = 0x100; *n = 0x10; *amask = (uint32_t) (size - 1); *cls = 1;
        return (uint32_t) (uintptr_t) (size == 2 ? jit_io7_w_tm16 : jit_io7_w_tm32);
    }
    if (store) {
        if (!(nds_jit_io7 & JIO7_SND_W) || JC(st).spu.lateEvents() || r - 0x400u >= 0x100u || (a & (uint32_t) (size - 1)) ||
            JIO7_SKIP(0x04000400u, 0x100u))
            return 0;
        *base = 0x04000000u; *lo = 0x400; *n = 0x100; *amask = (uint32_t) (size - 1); *cls = 1;
        return (uint32_t) (uintptr_t) (size == 1 ? jit_io7_w_snd8 : size == 2 ? jit_io7_w_snd16 : jit_io7_w_snd32);
    }
    if (!(nds_jit_io7 & JIO7_SND_R) || JC(st).spu.lateEvents() || r - 0x400u >= 0x100u ||
        (r & 0xCu) || (a & (uint32_t) (size - 1)) || JIO7_SKIP(0x04000400u, 0x100u))
        return 0;
    *base = 0x04000000u; *lo = 0x400; *n = 0x100; *amask = 0xCu | (uint32_t) (size - 1); *cls = 0;
    return (uint32_t) (uintptr_t) (size == 1 ? jit_io7_r_sndcnt8 : size == 2 ? jit_io7_r_sndcnt16 : jit_io7_r_sndcnt32);
}
#undef JC
/* the function a thunk for (address, size, direction) may call, or 0: exactly the cases of jit_io_read / jit_io_write
 * that leave the slice going (the IME/IE/IF stores end it: the C path keeps them). *cls = 1: the handler may schedule
 * an event (the budget is re-derived after the call); 0: it only reads or writes the device's fields */
/* cpu4: an LDM / STM run of `words` words at a that lies wholly in the divider's or the square root's operand
 * registers (ARM9 only): the host address of the first word and of the unit's due flag (div_sqrt.h jitOperands), else 0.
 * 32-bit hosts only (the descriptor holds addresses in 32 bits) */
extern "C" uint32_t jit_io_operands(interp_cpu_t *st, uint32_t a, uint32_t words, uint32_t *due)
{
#if UINTPTR_MAX == 0xFFFFFFFFu
    if (st->arm7 || !st->core) return 0;
    uint8_t *f = nullptr, *p = ((Core *) st->core)->divSqrt.jitOperands(a, words, &f);
    if (!p) return 0;
    *due = (uint32_t) (uintptr_t) f;
    return (uint32_t) (uintptr_t) p;
#else
    (void) st; (void) a; (void) words; (void) due;
    return 0;
#endif
}
extern "C" uint32_t jit_io_thunk(interp_cpu_t *st, uint32_t a, int size, int store, int *cls)
{
    typedef uint32_t (*fn_t)(interp_cpu_t *, uint32_t);
    uint32_t r = a & 0xFFFFFFu;
    int arm7 = st->arm7;
    fn_t f = 0;
    *cls = 0;
    if ((a >> 24) != 4 || (a & (uint32_t) (size - 1))) return 0;
#ifdef JIT_IO7_BISECT
    if (arm7 && jit_io7_skip(a, (uint32_t) size)) return 0;
#endif
    if (arm7) {   /* (dec05 arm7-io: the lane's registers first; the sound registers [0x400, 0x50A) had no ARM7 case
                   * here before, the others (SPI, ...) none either: a miss there goes on to the cases below) */
        uint32_t f7 = jit_io7_thunk(st, a, size, store, cls);
        if (f7 || r - 0x400u < 0x10Au) return f7;
    }
    if (!store) {
        if (size == 4) {
            switch (r) {
            case 0x208: f = jit_tk_r_ime; break;
            case 0x210: f = jit_tk_r_ie; break;
            case 0x214: f = jit_tk_r_if; break;
            case 0x1A4: f = jit_tk_r_romctrl; break;
            case 0x100010: f = jit_tk_r_romdata; *cls = 1; break;
            }
            if (!f && r - 0xB0u < 0x30u && !(r & 3)) {   /* stage 5 step 2: DMA (field reads) */
                static const fn_t t[3][4] = { { jit_tk_r_dsad0, jit_tk_r_dsad1, jit_tk_r_dsad2, jit_tk_r_dsad3 },
                                              { jit_tk_r_ddad0, jit_tk_r_ddad1, jit_tk_r_ddad2, jit_tk_r_ddad3 },
                                              { jit_tk_r_dcnt0, jit_tk_r_dcnt1, jit_tk_r_dcnt2, jit_tk_r_dcnt3 } };
                f = t[((r - 0xB0u) % 12u) >> 2][(r - 0xB0u) / 12u];
            }
            if (!f && !arm7 && r - 0x640u < 0x40u) {      /* stage 5 step 2: CLIPMTX_RESULT (computed from the matrices) */
                static const fn_t t[16] = { jit_tk_r_clip0, jit_tk_r_clip1, jit_tk_r_clip2, jit_tk_r_clip3, jit_tk_r_clip4,
                    jit_tk_r_clip5, jit_tk_r_clip6, jit_tk_r_clip7, jit_tk_r_clip8, jit_tk_r_clip9, jit_tk_r_clip10,
                    jit_tk_r_clip11, jit_tk_r_clip12, jit_tk_r_clip13, jit_tk_r_clip14, jit_tk_r_clip15 };
                f = t[(r - 0x640u) >> 2];
                if (BlkGlue::C(st).gpu3D.gxFast == 2) *cls = 1;
            }
            if (!f && !arm7 && r - 0x680u < 0x24u) {      /* VECMTX_RESULT */
                static const fn_t t[9] = { jit_tk_r_vec0, jit_tk_r_vec1, jit_tk_r_vec2, jit_tk_r_vec3, jit_tk_r_vec4,
                    jit_tk_r_vec5, jit_tk_r_vec6, jit_tk_r_vec7, jit_tk_r_vec8 };
                f = t[(r - 0x680u) >> 2];
                if (BlkGlue::C(st).gpu3D.gxFast == 2) *cls = 1;
            }
            if (!f && !arm7) switch (r) {
            case 0x290: f = jit_tk_r_divnl; break; case 0x294: f = jit_tk_r_divnh; break;
            case 0x298: f = jit_tk_r_divdl; break; case 0x29C: f = jit_tk_r_divdh; break;
            case 0x2A0: f = jit_tk_r_divrl; break; case 0x2A4: f = jit_tk_r_divrh; break;
            case 0x2A8: f = jit_tk_r_divml; break; case 0x2AC: f = jit_tk_r_divmh; break;
            case 0x2B4: f = jit_tk_r_sqrtr; break; case 0x2B8: f = jit_tk_r_sqrtpl; break;
            case 0x2BC: f = jit_tk_r_sqrtph; break;
            case 0x600: f = jit_tk_r_gxstat; if (BlkGlue::C(st).gpu3D.gxFast == 2) *cls = 1; break;
            }
        } else if (size == 2) {
            static const fn_t tl[4] = { jit_tk_r_tm0l, jit_tk_r_tm1l, jit_tk_r_tm2l, jit_tk_r_tm3l }, th[4] = { jit_tk_r_tm0h, jit_tk_r_tm1h, jit_tk_r_tm2h, jit_tk_r_tm3h };
            if (r >= 0x100 && r < 0x110) f = (r & 2) ? th[(r - 0x100) >> 2] : tl[(r - 0x100) >> 2];
            else switch (r) {
            case 0x004: f = jit_tk_r_dispstat; break;
            case 0x006: f = jit_tk_r_vcount; break;
            case 0x130: f = jit_tk_r_keyinput; break;
            case 0x180: f = jit_tk_r_ipcsync; break;
            case 0x184: f = jit_tk_r_ipcfifocnt; break;
            case 0x208: f = jit_tk_r_ime; break;
            case 0x280: if (!arm7) f = jit_tk_r_divcnt; break;
            case 0x2B0: if (!arm7) f = jit_tk_r_sqrtcnt; break;
            }
        } else if (r == 0x208) f = jit_tk_r_ime;
    } else if (r == 0x208 || (size == 4 && (r == 0x210 || r == 0x214))) {
        /* stage 4 step 1: IME, IE, IF stores of both CPUs (jit_io_write's cases; they no longer end the slice:
         * interp.h interp_store_ends_slice). writeIme / writeIe schedule the interrupt they enable (class 1: the
         * budget is re-derived after the call, so the next check point ends the slice for it, as after the C path);
         * writeIrf only clears request bits, except under gx1's gxfast, where an acknowledge of IF bit 21 may send the
         * GXFIFO IRQ again (Gpu3D::gxIrqLevel -> sendInterrupt: a schedule, or unhalt(0) of this running CPU, a no-op) */
        if (r == 0x208) f = jit_tk_w_ime;
        else if (r == 0x210) f = jit_tk_w_ie;
        else f = jit_tk_w_if;
        *cls = r != 0x214 || BlkGlue::C(st).gpu3D.gxFast;
    } else if (size == 4 && r - 0xB0u < 0x30u) {
        /* stage 5 step 2: DMA0-3 of both CPUs. Dma::writeDmaSad / Dad write their field; writeDmaCnt writes its field,
         * the armed-modes mask (updateArmed) and the internal registers on an enable, and at most schedules the
         * channel's transfer (DMAn_TRANSFERm at startDelay from Core::globalCycles: immediate mode, or the GXFIFO mode
         * with the FIFO half empty, readGxStat a field read): class 1 for CNT. No transfer, IRQ, map or code change in
         * the write itself (dma.cpp:209-252) */
        static const fn_t t[3][4] = { { jit_tk_w_dsad0, jit_tk_w_dsad1, jit_tk_w_dsad2, jit_tk_w_dsad3 },
                                      { jit_tk_w_ddad0, jit_tk_w_ddad1, jit_tk_w_ddad2, jit_tk_w_ddad3 },
                                      { jit_tk_w_dcnt0, jit_tk_w_dcnt1, jit_tk_w_dcnt2, jit_tk_w_dcnt3 } };
        uint32_t fld = ((r - 0xB0u) % 12u) >> 2;
        f = t[fld][(r - 0xB0u) / 12u];
        *cls = fld == 2;
    } else if (!arm7) {
        if (size == 4 && BlkGlue::C(st).gpu3D.gxFast != 1) switch (r) {
            /* stage 5 step 2: the command ports, GXFIFO's class (gpu_3d.cpp GX_WRITE: addEntry, which may schedule
             * GPU3D_COMMANDS or halt the ARM9 through UPDATE_RUN when the FIFO is full; class 1), and GXSTAT's store
             * (writeGxStat: fields; under gxfast=2 drains and gxIrqLevel may schedule -> class 1); none under gxfast=1 */
#define X(o, fn) case o: f = jit_tk_gx_##fn; *cls = 1; break;
            JIT_GX_PORTS(X)
#undef X
            case 0x600: f = jit_tk_w_gxstat; if (BlkGlue::C(st).gpu3D.gxFast == 2) *cls = 1; break;
        }
        if (f) {}
        else if (size == 4) switch (r) {
            case 0x290: f = jit_tk_w_divnl; break; case 0x294: f = jit_tk_w_divnh; break;
            case 0x298: f = jit_tk_w_divdl; break; case 0x29C: f = jit_tk_w_divdh; break;
            case 0x2B8: f = jit_tk_w_sqrtpl; break; case 0x2BC: f = jit_tk_w_sqrtph; break;
            /* GXFIFO and its mirrors: not under gx1's gxfast=1 (review-jit3-hw finding 3); enabled under gxfast=2
             * (batched lazy drain, where batchEnd side effects GX_DMA/GX_IRQ/GX_UNHALT/GX_HALT only schedule -> class 1) */
            case 0x400: if (BlkGlue::C(st).gpu3D.gxFast != 1) { f = jit_tk_w_gxfifo; *cls = 1; } break;
            default: if (r - 0x404u < 0x3Cu && !(r & 3) && BlkGlue::C(st).gpu3D.gxFast != 1) { f = jit_tk_w_gxfifo; *cls = 1; } break;   /* (the mirrors) */
        } else if (size == 2) switch (r) {
            case 0x280: f = jit_tk_w_divcnt; break;
            case 0x2B0: f = jit_tk_w_sqrtcnt; break;
        }
    }
    return (uint32_t) (uintptr_t) f;
}
/* stage 5 step 2: the family a site's access belongs to (DMA0-3 of both CPUs: [0xB0, 0xE0); the ARM9's command ports
 * [0x440, 0x5D0) for stores, not under gxfast): its function (jit_tk_*_dma, jit_tk_w_gxport: the address from
 * st->jit_arg), the range from 0x4000000 and the class; 0 = none (a single register's thunk then, or none) */
static const uint16_t *jit_gx_runs(void)   /* JIT_GX_PORTS as {start, bytes} runs from 0x440, ended by {0, 0} */
{
    static uint16_t runs[2 * 16 + 2];
    static int made;
    if (!made) {
        static const uint16_t offs[] = {
#define X(o, f) (uint16_t) (o - 0x440),
            JIT_GX_PORTS(X)
#undef X
        };
        unsigned m = 0;
        for (unsigned i = 0; i < sizeof offs / sizeof offs[0]; i++) {
            if (m && runs[m - 2] + runs[m - 1] == offs[i]) { runs[m - 1] = (uint16_t) (runs[m - 1] + 4); continue; }
            if (m >= 2 * 16) return 0;   /* (more runs than a thunk tests: no family thunk) */
            runs[m++] = offs[i];
            runs[m++] = 4;
        }
        runs[m] = runs[m + 1] = 0;
        made = 1;
    }
    return runs;
}
extern "C" uint32_t jit_io_family(interp_cpu_t *st, uint32_t a, int size, int store, uint32_t *base, uint32_t *lo,
                                  uint32_t *n, uint32_t *amask, int *cls, const uint16_t **runs)
{
    uint32_t r = a & 0xFFFFFFu;
    *runs = 0;
    if (!st->arm7 && store && size == 2 && (a >> 24) == 7 && r < 0x800u && !(a & 1)) {
        *base = 0x07000000u; *lo = 0; *n = 0x800u; *amask = 1; *cls = 0;
        return (uint32_t) (uintptr_t) jit_tk_w_oam16;
    }
#ifdef JIT_IO7_BISECT
    if (st->arm7 && jit_io7_skip(a, (uint32_t) size)) return 0;
#endif
    if (st->arm7 && (a >> 24) == 4 && (r - 0x400u < 0x100u || (store && r - 0x100u < 0x10u)))   /* (dec05 arm7-io: sound, timers) */
        return jit_io7_family(st, a, size, store, base, lo, n, amask, cls);
    if ((a >> 24) != 4 || size != 4 || (a & 3)) return 0;
    if (r - 0xB0u < 0x30u) { *base = 0x04000000u; *lo = 0xB0; *n = 0x30; *amask = 3; *cls = store; return (uint32_t) (uintptr_t) (store ? jit_tk_w_dma : jit_tk_r_dma); }
    if (!st->arm7 && store && r - 0x440u < 0x190u && BlkGlue::C(st).gpu3D.gxFast != 1) {
        /* review-jit5-hw finding 2: the holes between the ports (0x474-0x47C, 0x4B0-0x4BC, ...) take the thunk's miss
         * path, so jit_tk_w_gxport serves only the ports of JIT_GX_PORTS, each with its class proof */
        *runs = jit_gx_runs();
        if (!*runs) return 0;
        *base = 0x04000000u; *lo = 0x440; *n = 0x190; *amask = 3; *cls = 1;
        return (uint32_t) (uintptr_t) jit_tk_w_gxport;
    }
    return 0;
}
/* stage 5 step 2: the interrupt registers whose thunk does the access itself (jit_emit.c jit_emit_thunk): IME at any
 * width (Interpreter::readIme / writeIme of the byte), IE and IF words (readIe() / writeIe(~0, v), readIrf() /
 * writeIrf(~0, v)). The thunk does what those functions do to the Interpreter's fields (st->jit_imep, st->jit_iep:
 * ie at +0, irf at +4) except where writeIme / writeIe would schedule the interrupt they enable (ime, (ie & irf) and
 * NooDS's CPSR mirror without I): that case goes to the function through stub_io_x as before. IF under gxfast keeps the
 * function (writeIrf's gxIrqLevel). Only jit_io_thunk's cases of these registers. */
/* geom-lazy (gpu_3d.cpp Gpu3D::geomPlan): every translation of the ARM9 made again, once the engine has recorded, so
 * its GXFIFO sites' thunks are made again as the stage's (jit_io_inline, Gpu3D::gxqAttach). p is &st->jit_gxq */
static void gxq_jit_flush(uint32_t **p)
{
    interp_cpu_t *st = (interp_cpu_t *) (void *) ((char *) p - offsetof(interp_cpu_t, jit_gxq));
    if (st->jit) jit_on_flush(st);
}
/* EXP-0102 (jit_emit.c jit_send_match): the engine has recorded, so GXFIFO sites get the stage's thunk. Before that, and
 * for a whole game whose engine never records (MKDS), the stage never opens. The next geomPlan then has everything
 * translated again (gxq_jit_flush), unless a site attached the stage first: older loops then stay plain, only slower */
extern "C" NDS_COLD_FN int jit_gxq_seen(interp_cpu_t *st) { return BlkGlue::C(st).gpu3D.gxqSeen != 0; }
extern "C" int jit_io_inline(interp_cpu_t *st, uint32_t a, int size, int store)
{
    uint32_t r = a & 0xFFFFFFu;
    if ((a >> 24) != 4 || (a & (uint32_t) (size - 1))) return JIO_NONE;
    if (r == 0x208) return store ? JIO_W_IME : JIO_R_IME;
    if (size != 4) return JIO_NONE;
    if (r == 0x210) return !store ? JIO_R_IE : (!st->arm7 && BlkGlue::C(st).gpu3D.gxFast == 2) ? JIO_NONE : JIO_W_IE;
    if (r == 0x214) return !store ? JIO_R_IF : BlkGlue::C(st).gpu3D.gxFast ? JIO_NONE : JIO_W_IF;
#ifndef GEOM_CHECK
    /* geom-lazy: GXFIFO and its mirrors under gxfast=2 (headless gxq=0|1): the word into the stage (Gpu3D::gxqAttach) */
    if (store && !st->arm7 && (r == 0x400 || (r - 0x404u < 0x3Cu && !(r & 3))) && BlkGlue::C(st).gpu3D.gxqAttach(&st->jit_gxq, gxq_jit_flush))
        return JIO_W_GXQ;
#endif
    return JIO_NONE;
}
/* stage 3, the code-page store thunks: 1 = the 16 KB host range of TLB entry e at guest page i is inside the ARM7's
 * own WRAM (no other CPU can map it, so no other CPU's pipeline can be there) */
extern "C" int jit_tlb_in_wram7(interp_cpu_t *st, uint32_t i, uint32_t e)
{
    Core &core = BlkGlue::C(st);
    uintptr_t h = INTERP_TLB_BASE(st) + (uint32_t) ((e & ~7u) + (i << 14));
    uintptr_t w7 = (uintptr_t) BlkGlue::wram7(core);
    return h >= w7 && h + 0x4000 <= w7 + 0x10000;
}
/* 1 = the direct path may serve an access at a now (jit_iod set, no map over its page): a thunk stays valid */
extern "C" int jit_io_thunk_ok(interp_cpu_t *st, uint32_t a)
{
    Core &core = BlkGlue::C(st);
    return jit_io_direct(st, core, st->arm7, a);
}
#if !defined(_TINSPIRE) && !defined(NDS_TNS_PARITY)   /* unit-test hooks: not in the calculator build (hardware review E, N1: with what only they reach, 120 KB of text and 10 KB of data; suite tns_link checks it) */
/* stage 5 (jit_mem irq_hle): the store log of a test core off (0) or on, Memory's and the interpreter's (lockstep_log)
 * together, so that the IRQ frame's words take the TLB's fast paths as in a game; HleBios::waitFlags of a CPU (an
 * IntrWait pending; 0 also clears the halt bits a test's IntrWait left); the halt bits; the fast paths' counts */
extern "C" void blk_test_log(void *p, int log)
{
    Core *c = (Core *) p;
    c->memory.blkLog = (uint8_t) log;
    if (c->blk) { BlkGlue::ctx(c)->lockstep_log = log; interp_g_jit_iod(BlkGlue::ctx(c)); }
}
extern "C" void blk_test_hle_wait(void *p, int cpu, uint32_t flags)
{
    Core *c = (Core *) p;
    Interpreter &i = c->interpreter[cpu];
    if (i.bios) *(uint32_t *) (uintptr_t) i.bios->waitFlagsPtr() = flags;   /* (test only: the accessor is read-only) */
    if (!flags) i.halted = 0;
}
extern "C" uint32_t blk_test_halted(void *p, int cpu) { return ((Core *) p)->interpreter[cpu].halted; }
extern "C" void blk_test_halt(void *p, int cpu, uint32_t bits) { ((Core *) p)->interpreter[cpu].halted = (uint8_t) bits; }
extern "C" uint32_t blk_test_events(void *p) { return (uint32_t) ((Core *) p)->events.size(); }   /* (every schedule counts) */
extern "C" uint64_t blk_test_irq_get(void *p, int cpu)   /* ime << 63 | ie low 31 bits << 32 | irf low word */
{
    Interpreter &i = ((Core *) p)->interpreter[cpu];
    return (uint64_t) (i.readIme() & 1) << 63 | (uint64_t) (i.readIe() & 0x7FFFFFFFu) << 32 |
           i.readIrf();
}
extern "C" void blk_test_jit_fast(void *p, int cpu, uint32_t *hle, uint32_t *irq)
{
    Core *c = (Core *) p;
    const jit_stats_t *s = c->blk && BlkGlue::ctx(c)->jit ? jit_stats(BlkGlue::ctx(c), cpu) : 0;
    *hle = s ? (uint32_t) s->hle_fast : 0;
    *irq = s ? (uint32_t) s->irq_fast : 0;
}
extern "C" void blk_test_jit_iod(void *p, int log)
{
    Core *c = (Core *) p;
    c->memory.blkLog = (uint8_t) log;
    interp_g_jit_iod(BlkGlue::ctx(c));
}
/* the next event's time and, with the store log's core, the global time: msr cpsr_c's interrupt check schedules */
extern "C" uint32_t blk_test_next_event(void *p, uint32_t *global)
{
    Core *c = (Core *) p;
    *global = c->globalCycles;
    return c->events.headCycles;
}
extern "C" uint32_t blk_test_jit_thunks(void *p, int cpu)
{
    Core *c = (Core *) p;
    const jit_stats_t *s = BlkGlue::ctx(c)->jit ? jit_stats(BlkGlue::ctx(c), cpu) : 0;
    return s ? (uint32_t) s->thunks : 0;
}
/* stage 4: jit.c jit_test_kill_entries on a test core (review-jit3-hw finding 1) */
extern "C" int blk_test_jit_kill_entries(void *p, int cpu, uint32_t pc_t)
{
    Core *c = (Core *) p;
    return BlkGlue::ctx(c)->jit ? jit_test_kill_entries(&BlkGlue::ctx(c)->cpu[cpu], pc_t) : -1;
}
/* A valid front-cache key maps back to its own index (jit.c jit_la_clear). */
extern "C" uint32_t blk_test_jit_la0(void *p, int cpu)
{
    Core *c = (Core *) p;
    const interp_cpu_t *st = &BlkGlue::ctx(c)->cpu[cpu];
    uint32_t count = 0;
    for (uint32_t i = 0; i < JIT_LA0_N; i++) count += ((st->jit_la0[2 * i] >> 2) & (JIT_LA0_N - 1u)) == i;
    return count;
}
/* dec12 block-head: jit.c jit_test_head on a test core */
extern "C" int blk_test_jit_head(void *p, int cpu, uint32_t pc_t, int32_t budget, int body, uint32_t *out)
{
    Core *c = (Core *) p;
    return BlkGlue::ctx(c)->jit ? jit_test_head(&BlkGlue::ctx(c)->cpu[cpu], pc_t, budget, body, out) : 0;
}
/* integ/r1: jit.c jit_test_word on a test core */
extern "C" uint32_t blk_test_jit_word(void *p, int cpu, uint32_t a, uint32_t *forwards)
{
    Core *c = (Core *) p;
    if (forwards) *forwards = 0;
    return BlkGlue::ctx(c)->jit ? jit_test_word(&BlkGlue::ctx(c)->cpu[cpu], a, forwards) : 0;
}
/* stage 6: the JIT's arena of a test core's CPU flushed at the next block (as interp_flush asks) */
extern "C" void blk_test_jit_flush(void *p, int cpu)
{
    Core *c = (Core *) p;
    if (BlkGlue::ctx(c)->jit) jit_on_flush(&BlkGlue::ctx(c)->cpu[cpu]);
}
/* stage 6: a hot-zone count started (start 1) or ended with its promotions (0) on a test core's CPU; the CPU's zone
 * bytes used and promotions so far (*promoted) */
extern "C" uint32_t blk_test_jit_heat(void *p, int cpu, int start, uint32_t *promoted)
{
    Core *c = (Core *) p;
    if (!BlkGlue::ctx(c)->jit) return 0;
    if (start >= 0) jit_test_heat(&BlkGlue::ctx(c)->cpu[cpu], start);
    const jit_stats_t *s = jit_stats(BlkGlue::ctx(c), cpu);
    if (promoted) *promoted = (uint32_t) s->promoted;
    return (uint32_t) s->promoted_bytes;
}
extern "C" uint32_t blk_test_jit_zone_room(void *p, int cpu, uint32_t bytes)
{
    Core *c = (Core *) p;
    return jit_test_zone_room(&BlkGlue::ctx(c)->cpu[cpu], bytes);
}
/* zone14: the regions the JIT gives the on-chip SRAM mover's dynamic mapping (jit.c jit_sram_regions, max 2: level
 * 2's), as {va, len, max_pages, dynamic} words; returns how many */
extern "C" void jit_sram_regions(void *ctx, sram_region_t *out, int *n, int max);   /* src/core/jit/jit.c */
extern "C" int blk_test_jit_regions(void *p, uint32_t *out, int max)
{
    Core *c = (Core *) p;
    sram_region_t rg[4];
    int n = 0;
    jit_sram_regions(c->blk, rg, &n, 2);
    for (int i = 0; i < n && i < max; i++) { out[4 * i] = rg[i].va; out[4 * i + 1] = rg[i].len; out[4 * i + 2] = rg[i].max_pages; out[4 * i + 3] = rg[i].dynamic; }
    return n;
}
/* zone14: the sound HLE's wish told (want 0 / 1, or -1: nothing told), then what the next driver entry does with it done
 * now (jit.c jit_heat_can: the test's caller is at the top level); out[8] as jit_test_lend gives it; 1 = lent */
extern "C" int blk_test_jit_lend(void *p, int want, uint32_t *out)
{
    Core *c = (Core *) p;
    if (!BlkGlue::ctx(c)->jit) return -1;
    if (want >= 0) jit_zone_lend(c->blk, want);
    return jit_test_lend(BlkGlue::ctx(c), out);
}
/* stage 4 (review-jit3-hw finding 3): the register function a thunk would get for (a, size, store) on a test core's
 * CPU, 0 = none (gxfast: no GXFIFO thunk) */
extern "C" uint32_t blk_test_jit_io_thunk(void *p, int cpu, uint32_t a, int size, int store)
{
    Core *c = (Core *) p;
    int cls = 0;
    return jit_io_thunk(&BlkGlue::ctx(c)->cpu[cpu], a, size, store, &cls);
}
/* jit_send: the ARM9's GXFIFO word stage of a test core, taken as if the engine had recorded: `words` held (63: closed), the
 * engine not told (gxqOpen 0: nothing delivers them), returns its first word; words < 0: returns the next free word */
extern "C" uint32_t *blk_test_gxq(void *p, int words)
{
    Core *c = (Core *) p;
    interp_cpu_t *st = &BlkGlue::ctx(c)->cpu[0];
    if (words < 0) return st->jit_gxq;
    c->gpu3D.gxqSeen = 2;
    if (!c->gpu3D.gxqBuf && !c->gpu3D.gxqAttach(&st->jit_gxq, gxq_jit_flush)) return nullptr;
    c->gpu3D.gxqOpen = 0;
    st->jit_gxq = c->gpu3D.gxqBuf + words;
    return c->gpu3D.gxqBuf;
}
/* dec05 io7t (review2-dec05-E2 N1): a test core's CPU's live LDM / STM run thunks (jit.c jit_test_ioblk) */
extern "C" uint32_t blk_test_jit_ioblk(void *p, int cpu)
{
    Core *c = (Core *) p;
    return c->blk && BlkGlue::ctx(c)->jit ? jit_test_ioblk(&BlkGlue::ctx(c)->cpu[cpu]) : 0;
}
#endif   /* !_TINSPIRE */
/* ---- M4 JIT end ---- */

/* 0 ok, -1 out of memory (nothing stays allocated, the core keeps running NooDS's interpreter if the caller wants) */
int blk_attach(Core *core)
{
    if (core->blk) return 0;
    void *raw = interp_calloc(1, sizeof(interp_ctx_t) + 4096);
    if (!raw) return -1;
    /* Place x at a 4 KB page boundary: both cpu[0] and cpu[1] (sizeof(interp_cpu_t) is a 4 KB multiple) align cleanly
     * so the hot registers and first lookaside sets map into pages wholly inside
     * this allocation (BlkGlue::sram_regions2). */
    uintptr_t p0 = ((uintptr_t) raw + 4095u) & ~(uintptr_t) 4095u;
    interp_ctx_t *x = (interp_ctx_t *) p0;
    x->raw = raw;
    uint32_t pages = BLK_PAGES;
    x->mempages = pages;
    x->codepages = (uint8_t *) interp_calloc(pages, 1);
    if (!x->codepages) { interp_free(x->raw); return -1; }
    for (int c = 0; c < 2; c++) {
        interp_cpu_t *st = &x->cpu[c];
        if (interp_init_cpu(st, c, blk_maxblocks(c), blk_maxrecs(c), pages)) {
            if (c) interp_free_cpu(&x->cpu[0]);
            interp_free(x->codepages);
            interp_free(x->raw);
            return -1;
        }
        st->rmap = c ? core->memory.readMap7 : core->memory.readMap9A;
        st->wmap = c ? core->memory.writeMap7 : core->memory.writeMap9A;
        st->codepages = x->codepages;
        st->epoch = &x->epoch;
        st->membase = (const uint8_t *) &core->memory;
        st->gcycles = &core->globalCycles;
        st->noods_cpsr = BlkGlue::cpsr_ptr(core->interpreter[c]);
        st->core = core;
        st->noods = &core->interpreter[c];
        st->ctx = x;
        BlkGlue::sync_in(st);
    }
    core->memory.blkCodePages = x->codepages;
    core->blk = x;
    g_last_ctx = x;
    BlkGlue::dtcm_window(&x->cpu[0]);
    BlkGlue::dtcm_window(&x->cpu[1]);
    x->g = &core->globalCycles;
    x->cyc[0] = BlkGlue::cycles_ptr(core->interpreter[0]);
    x->cyc[1] = BlkGlue::cycles_ptr(core->interpreter[1]);
    x->ev = &core->events.headCycles;
    x->slices = nds_cpu_slices != 0;
    evlog_open();
    x->cpu[0].ev = x->cpu[1].ev = x->ev;
    x->quantum = nds_cpu_quantum ? nds_cpu_quantum : 512;
    /* M4 JIT stage 3: the ARM7 WRAM's place for the code map (interp.h jit_cw) */
    x->cpu[1].jit_cwbase = BlkGlue::wram7(*core);
    x->cpu[1].jit_cwp0 = (uint32_t) ((BlkGlue::wram7(*core) - (uint8_t *) &core->memory) >> 12);
    BlkGlue::layout_checks();   /* (the host arrays are 4 KB multiples: the code map's pages are whole) */
    for (int c = 0; c < 2; c++) BlkGlue::irq_ptrs(&x->cpu[c]);
    if (jit_attach(x)) { blk_detach(core); return -1; }   /* M4 JIT (jit=1 with slices=1): out of memory */
    BlkGlue::memo_attach(core);                           /* dec05 memo (irq_memo.h): with the JIT in slice mode */
    /* statistics: the data TCM's host range (direct boot maps it, cp15.cpp) */
    uint32_t da = core->cp15.dtcmAddr;
    const uint8_t *dp = da < 0x10000000u ? core->memory.readMap9A[da >> 12] : 0;
    x->cpu[0].dtcm_lo = dp;
    x->cpu[0].dtcm_hi = dp ? dp + 0x4000 : 0;
    return 0;
}

/* the M3 report's raw counters (tools/cpu/m3_report.py reads them): key value lines per CPU */
extern "C" void nds_cpu_stats_dump(const char *path, uint32_t frames)
{
    interp_ctx_t *x = g_last_ctx;
    FILE *f = path ? fopen(path, "w") : 0;
    if (!f || !x) { if (f) fclose(f); return; }
    static const char *const kn[AK_COUNT] = { "alu", "mul", "mull", "dspmul", "qarith", "clz", "ldr", "str", "ldrd",
        "strd", "ldm", "stm", "swp", "b", "bl", "blx_imm", "bx", "blx_reg", "bl_prefix", "bl_suffix", "swi", "mrs",
        "msr", "mrc", "mcr", "cop", "bkpt", "undef" };
    fprintf(f, "frames %u\n", frames);
#ifdef IP_STATS
    fprintf(f, "stats 1\n");
#endif
    for (int c = 0; c < 2; c++) {
        interp_fold(&x->cpu[c]);
        interp_stats_t &s = x->cpu[c].st;
        const char *p = c ? "arm7" : "arm9";
        fprintf(f, "%s.insns %llu\n%s.thumb_insns %llu\n%s.batches %llu\n%s.cycles_run %llu\n", p, (unsigned long long) s.insns,
                p, (unsigned long long) s.thumb_insns, p, (unsigned long long) s.batches, p, (unsigned long long) s.cycles_run);
        fprintf(f, "%s.blocks_entered %llu\n%s.links_followed %llu\n%s.blocks_decoded %llu\n%s.records_decoded %llu\n", p,
                (unsigned long long) s.blocks_entered, p, (unsigned long long) s.links_followed, p,
                (unsigned long long) s.blocks_decoded, p, (unsigned long long) s.records_decoded);
        fprintf(f, "%s.invalidations %llu\n%s.invalidated_blocks %llu\n%s.flushes %llu\n%s.snapshots %llu\n%s.uncached %llu\n",
                p, (unsigned long long) s.invalidations, p, (unsigned long long) s.invalidated_blocks, p,
                (unsigned long long) s.flushes, p, (unsigned long long) s.snapshots, p, (unsigned long long) s.uncached);
        fprintf(f, "%s.tlb_fills %llu\n%s.tlb_clears %llu\n%s.tlb_code_scans %llu\n%s.slow_reads %llu\n%s.slow_writes %llu\n",
                p, (unsigned long long) s.tlb_fills, p, (unsigned long long) s.tlb_clears, p, (unsigned long long) s.tlb_code_scans,
                p, (unsigned long long) s.slow_reads, p, (unsigned long long) s.slow_writes);
        fprintf(f, "%s.cond_failed %llu\n%s.indirect %llu\n%s.loads %llu\n%s.stores %llu\n", p, (unsigned long long) s.cond_failed,
                p, (unsigned long long) s.indirect, p, (unsigned long long) s.loads, p, (unsigned long long) s.stores);
        for (int k = 0; k < AK_COUNT; k++) fprintf(f, "%s.kind.%s %llu\n", p, kn[k], (unsigned long long) s.kind[k]);
        for (int t = 0; t < 2; t++)
            for (int r = 0; r < 16; r++) fprintf(f, "%s.reg.%s.r%d %llu\n", p, t ? "thumb" : "arm", r, (unsigned long long) s.reg_uses[t][r]);
        for (int n = 0; n <= AN_MAX_INSNS; n++) if (s.block_len[n]) fprintf(f, "%s.blocklen.%d %llu\n", p, n, (unsigned long long) s.block_len[n]);
        for (int w = 0; w < 2; w++)
            for (int r = 0; r < 17; r++) if (s.mem_region[w][r])
                fprintf(f, "%s.mem.%s.%s %llu\n", p, w ? "store" : "load", r == 16 ? "dtcm" : (char[3]) { "0123456789ABCDEF"[r], 0, 0 },
                        (unsigned long long) s.mem_region[w][r]);
    }
    fclose(f);
}

void blk_detach(Core *core)
{
    interp_ctx_t *x = BlkGlue::ctx(core);
    if (!x) return;
    BlkGlue::memo_reset(core, true);   /* dec05 memo: its ARM9_INTERRUPT task taken off again */
    jit_detach(x);   /* M4 JIT */
    for (int c = 0; c < 2; c++) {
        interp_fold(&x->cpu[c]);
        interp_stats_t &s = x->cpu[c].st;
        g_counters_done[c][0] += s.insns; g_counters_done[c][1] += s.blocks_decoded;
        g_counters_done[c][2] += s.invalidations; g_counters_done[c][3] += s.invalidated_blocks;
        g_counters_done[c][4] += s.flushes; g_counters_done[c][5] += s.snapshots;
        interp_free_cpu(&x->cpu[c]);
    }
    core->memory.blkCodePages = nullptr;
    core->blk = nullptr;
    if (g_last_ctx == x) g_last_ctx = nullptr;   /* (no dangling context after a close) */
    interp_free(x->codepages);
    interp_free(x->raw);
}

void blk_sync_out(Core *core)
{
    if (!core->blk) return;
    for (int c = 0; c < 2; c++) BlkGlue::sync_out(&BlkGlue::ctx(core)->cpu[c]);
}

void blk_sync_in(Core *core)
{
    if (!core->blk) return;
    interp_ctx_t *x = BlkGlue::ctx(core);
    BlkGlue::memo_reset(core, false);   /* dec05 memo: no record or recording outlives a state load */
    interp_invalidate_all(x);   /* (flushes clear both TLBs and recompute the DTCM window) */
    for (int c = 0; c < 2; c++) BlkGlue::sync_in(&x->cpu[c]);
}

/* runCore() for both cores in lockstep: returns 0, or -1 at the first divergence */
int blk_lockstep_runcore(Core *blk, Core *ref)
{
    static BlkGlue::Stepper sa, sb;
    if (!BlkGlue::g_log_cap) {
        BlkGlue::g_log_cap = 4096;
        for (int k = 0; k < 2; k++) BlkGlue::g_log[k] = (BlkGlue::WLog *) calloc(BlkGlue::g_log_cap, sizeof(BlkGlue::WLog));
        ref->memory.blkLog = 1;
        blk->memory.blkLog = 1;
        BlkGlue::ctx(blk)->lockstep_log = 1;
    }
    sa.core = ref; sa.block = 0; sa.state = 0;
    sb.core = blk; sb.block = 1; sb.state = 0;
    for (;;) {
        int ka = BlkGlue::step(sa), kb = BlkGlue::step(sb);
        if (ka != kb || (ka == BlkGlue::ST_INSN && sa.last_cpu != sb.last_cpu)) {
            g_ls_divergences++;
            fprintf(stderr, "lockstep: DIVERGENCE (run loop) noods step %d cpu %d pc %08x / block step %d cpu %d pc %08x; "
                    "globalCycles %u / %u\n", ka, sa.last_cpu, sa.last_pc, kb, sb.last_cpu, sb.last_pc,
                    ref->globalCycles, blk->globalCycles);
            return -1;
        }
        if (ka == BlkGlue::ST_RETURN) return 0;
        if (ka == BlkGlue::ST_INSN) { if (BlkGlue::compare(sa, sb, sa.last_cpu)) return -1; }
        else if (BlkGlue::g_log_n[0] != BlkGlue::g_log_n[1]) {
            g_ls_divergences++;
            fprintf(stderr, "lockstep: DIVERGENCE (event stores %u / %u)\n", BlkGlue::g_log_n[0], BlkGlue::g_log_n[1]);
            return -1;
        } else BlkGlue::g_log_n[0] = BlkGlue::g_log_n[1] = 0;
    }
}

extern "C" void nds_cpu_counters(nds_cpu_counters_t *out)
{
    memset(out, 0, sizeof *out);
    for (int c = 0; c < 2; c++) {
        out->insns[c] = g_counters_done[c][0]; out->blocks_decoded[c] = g_counters_done[c][1];
        out->invalidations[c] = g_counters_done[c][2]; out->invalidated_blocks[c] = g_counters_done[c][3];
        out->flushes[c] = g_counters_done[c][4]; out->snapshots[c] = g_counters_done[c][5];
    }
    out->lockstep_compared = g_ls_compared;
    out->lockstep_divergences = g_ls_divergences;
}

#if !defined(_TINSPIRE) && !defined(NDS_TNS_PARITY)   /* unit-test hooks: not in the calculator build (hardware review E, N1: with what only they reach, 120 KB of text and 10 KB of data; suite tns_link checks it) */
/* ---- unit-test API (block_interp, code_invalidate): cores opened on the ROM rom_read() serves, a CPU state set
 * on both the NooDS and the block side, single instructions, the store log ------------------------------------ */
extern "C" {

/* cpu-stubs: fill >= 0 builds the core on memory filled with that byte first, so a field no constructor sets
 * shows up as a state that depends on the fill (tests/suites/block_interp fresh_fill; Gpu3D's s, t were such fields,
 * gpu_3d.h:469). fill < 0 is the plain new of blk_test_open. */
void *blk_test_open_fill(int block, int fill)
{
    Settings::basePath = ".";
    Settings::directBoot = 1;
    Settings::romInRam = 1;
    Settings::fpsLimiter = 0;
    Settings::threaded2D = 0;
    Settings::threaded3D = 0;
    Settings::emulateAudio = 1;
    Settings::arm7Hle = 0;
    Settings::saveDb = 0;
    Settings::ndsBios9Path = "./no-bios9.bin";
    Settings::ndsBios7Path = "./no-bios7.bin";
    Settings::ndsFirmPath = "./no-firmware.bin";
    Settings::gbaBiosPath = "./no-gba-bios.bin";
    static_assert(alignof(Core) <= alignof(std::max_align_t), "plain operator new suits Core");
    Core *c;
    if (fill < 0) c = new (std::nothrow) Core("/rom.nds");
    else {
        void *m = ::operator new(sizeof(Core), std::nothrow);   /* (delete c frees it: ~Core, then operator delete) */
        if (m) memset(m, fill, sizeof(Core));
        c = m ? new (m) Core("/rom.nds") : 0;
    }
    if (!c || c->error) { delete c; return 0; }
    if (block && blk_attach(c)) { delete c; return 0; }
    if (!BlkGlue::g_log_cap) {
        BlkGlue::g_log_cap = 4096;
        for (int k = 0; k < 2; k++) BlkGlue::g_log[k] = (BlkGlue::WLog *) calloc(BlkGlue::g_log_cap, sizeof(BlkGlue::WLog));
    }
    c->memory.blkLog = 1;
    if (block) BlkGlue::ctx(c)->lockstep_log = 1;
    return c;
}
void *blk_test_open(int block) { return blk_test_open_fill(block, -1); }
void blk_test_close(void *p) { Core *c = (Core *) p; blk_detach(c); delete c; }

/* every entry of the generated noods_tables.h against NooDS's member-function tables; returns the mismatches */
int blk_test_tables(void) { return BlkGlue::check_tables(); }

uint32_t blk_test_read(void *p, int cpu, uint32_t a, int size) { Core *c = (Core *) p;
    return size == 1 ? c->memory.read<uint8_t>(cpu, a) : size == 2 ? c->memory.read<uint16_t>(cpu, a) : c->memory.read<uint32_t>(cpu, a); }
void blk_test_write(void *p, int cpu, uint32_t a, int size, uint32_t v) { Core *c = (Core *) p;
    if (size == 1) c->memory.write<uint8_t>(cpu, a, v); else if (size == 2) c->memory.write<uint16_t>(cpu, a, v);
    else c->memory.write<uint32_t>(cpu, a, v); }

void blk_test_set(void *p, int cpu, const blk_test_cpu_t *s) { BlkGlue::test_set((Core *) p, cpu, s); }
void blk_test_get(void *p, int cpu, blk_test_cpu_t *s) { BlkGlue::test_get((Core *) p, cpu, s); }
/* one instruction; returns the CPU cycles it took */
uint32_t blk_test_step(void *p, int cpu) { return BlkGlue::test_step((Core *) p, cpu); }
/* the stores logged since the last call: returns the count, fills up to max (addr, size, value) triples */
uint32_t blk_test_stores(void *p, uint32_t *out, uint32_t max)
{
    int k = BlkGlue::log_index((Core *) p);
    uint32_t n = BlkGlue::g_log_n[k];
    for (uint32_t i = 0; i < n && i < max && i < BlkGlue::g_log_cap; i++) {
        out[3 * i] = BlkGlue::g_log[k][i].addr; out[3 * i + 1] = BlkGlue::g_log[k][i].size; out[3 * i + 2] = BlkGlue::g_log[k][i].value;
    }
    BlkGlue::g_log_n[k] = 0;
    return n;
}
void blk_test_task(void *p, int task) { Core *c = (Core *) p; c->tasks[task](); }
/* dec05 arm7-io (jit_mem io_sound7): the time moved on by `cycles` with no CPU running, the events due on the way run
 * in order at their times as run_tasks runs them (Core::globalCycles = each event's time); returns the events run */
uint32_t blk_test_advance(void *p, uint32_t cycles)
{
    Core *c = (Core *) p;
    uint32_t n = 0;
    for (;;) {
        uint32_t d = c->events[0].cycles - c->globalCycles;   /* (a task may shift every time: Core::resetCycles) */
        if (d > cycles) break;
        cycles -= d;
        c->globalCycles = c->events[0].cycles;
        c->tasks[c->events[0].task]();
        c->events.erase(c->events.begin());
        n++;
    }
    c->globalCycles += cycles;
    return n;
}
void blk_test_irq_regs(void *p, int cpu, uint32_t ime, uint32_t ie, uint32_t irf) { BlkGlue::test_irq((Core *) p, cpu, ime, ie, irf); }
void blk_test_irq_mask(void *p, int cpu, int masked) { BlkGlue::test_irq_mask((Core *) p, cpu, masked); }
void blk_test_counters(void *p, int cpu, uint64_t *decoded, uint64_t *invalidated, uint64_t *snapshots)
{
    interp_ctx_t *x = BlkGlue::ctx((Core *) p);
    if (!x) { *decoded = *invalidated = *snapshots = 0; return; }
    *decoded = x->cpu[cpu].st.blocks_decoded; *invalidated = x->cpu[cpu].st.invalidated_blocks; *snapshots = x->cpu[cpu].st.snapshots;
}
/* M3b TLB (tests/suites/tlb): the entry of addr (fill = fill it first when unfilled); the number of entries of both
 * CPUs that are neither unfilled nor what a fill would give now, plus 1 if the DTCM window differs from a fresh
 * computation; the window; the slow-path accesses so far */
uintptr_t blk_test_tlb_entry(void *p, int cpu, uint32_t addr, int fill)
{
    interp_ctx_t *x = BlkGlue::ctx((Core *) p);
    interp_cpu_t *st = &x->cpu[cpu];
    uint32_t i = addr >> 14;
    if (i >= st->tlb_n) return TLB_SLOW;
    if (fill && st->tlb[i] == TLB_UNFILLED) BlkGlue::tlb_fill(st, i);
    return st->tlb[i];
}
uint32_t blk_test_tlb_check(void *p)
{
    interp_ctx_t *x = BlkGlue::ctx((Core *) p);
    uint32_t bad = 0;
    for (int c = 0; c < 2; c++) {
        interp_cpu_t *st = &x->cpu[c];
        for (uint32_t i = 0; i < st->tlb_n; i++)
            if (st->tlb[i] != TLB_UNFILLED && st->tlb[i] != BlkGlue::tlb_compute(st, i)) {
                if (bad < 4) fprintf(stderr, "tlb: ARM%d entry %05x (%08x) is %llx, a fill gives %llx\n", c ? 7 : 9, i, i << 14,
                                     (unsigned long long) st->tlb[i], (unsigned long long) BlkGlue::tlb_compute(st, i));
                bad++;
            }
    }
    interp_cpu_t *s9 = &x->cpu[0];
    uint32_t b = s9->dtcm_base, r = s9->dtcm_rlen, w = s9->dtcm_wlen;
    uint8_t *h = s9->dtcm_host;
    BlkGlue::dtcm_window(s9);
    if ((r && (b != s9->dtcm_base || h != s9->dtcm_host)) || r != s9->dtcm_rlen || w != s9->dtcm_wlen) bad++;
    s9->dtcm_base = b; s9->dtcm_rlen = r; s9->dtcm_wlen = w; s9->dtcm_host = h;
    return bad;
}
/* the host byte the fast path reaches for addr through the current entry (NULL: not filled or slow both ways) */
void *blk_test_tlb_host(void *p, int cpu, uint32_t addr)
{
    interp_cpu_t *st = &BlkGlue::ctx((Core *) p)->cpu[cpu];
    uint32_t i = addr >> 14;
    if (i >= st->tlb_n || st->tlb[i] == TLB_UNFILLED || st->tlb[i] == TLB_SLOW) return 0;
    return (void *) (INTERP_TLB_BASE(st) + (uint32_t) ((st->tlb[i] & ~7u) + addr));
}
void blk_test_tlb_window(void *p, uint32_t *base, uint32_t *rlen, uint32_t *wlen)
{
    interp_cpu_t *s9 = &BlkGlue::ctx((Core *) p)->cpu[0];
    *base = s9->dtcm_base; *rlen = s9->dtcm_rlen; *wlen = s9->dtcm_wlen;
}
uint64_t blk_test_slow(void *p, int cpu)
{
    interp_cpu_t *st = &BlkGlue::ctx((Core *) p)->cpu[cpu];
    return st->st.slow_reads + st->st.slow_writes + st->jit_ndirect;   /* (stage 2: the direct I/O path counts there) */
}
int blk_test_dtcm_inline(void)
{
#ifdef IP_DTCM_INLINE
    return 1;
#else
    return 0;
#endif
}
/* the core nds_core_open made last (its block context), for suites that go through fe_api.h */
void *blk_test_current(void) { return g_last_ctx ? g_last_ctx->cpu[0].core : 0; }
int blk_test_state_save(void *p, const char *path) { Core *c = (Core *) p; blk_sync_out(c); c->saveStates.setPath(path, false); return c->saveStates.saveState() ? 0 : -1; }
int blk_test_state_load(void *p, const char *path) { Core *c = (Core *) p; c->saveStates.setPath(path, false);
    if (c->saveStates.checkState() != STATE_SUCCESS || !c->saveStates.loadState()) return -1; blk_sync_in(c); return 0; }
/* raster-mem (jit_determinism): level 2's data regions of a core as the mover is given them (sram_regions2), the
 * core's allocation (the Core and its tail) and its rows block */
int blk_test_sram_regions2(void *p, sram_region_t *out, int max)
{
    Core *c = (Core *) p;
    return c && c->blk && max > 0 ? BlkGlue::sram_regions2(BlkGlue::ctx(c), out, max) : 0;
}
uint32_t blk_test_core_bytes(void) { return (uint32_t) (sizeof(Core) + NOODS_CORE_TAIL); }
/* integ/r4 (jit_determinism sram_rows_checks): where the sound unit starts in a core (sramdata bit 256's region) */
uintptr_t blk_test_spu(void *p) { return p ? (uintptr_t) &((Core *) p)->spu : 0; }
/* integ/r4 (jit_determinism core_tail_checks): the core's context allocation, [raw, end of the context) */
int blk_test_ctx_span(void *p, uintptr_t *lo, uintptr_t *hi)
{
    Core *c = (Core *) p;
    interp_ctx_t *x = c && c->blk ? BlkGlue::ctx(c) : nullptr;
    if (!x) return -1;
    *lo = (uintptr_t) x->raw;
    *hi = (uintptr_t) (x + 1);
    return 0;
}
uintptr_t blk_test_rows_block(void *p) { return p ? noods_rows_block(p, sizeof(Core)) : 0; }
}
#endif   /* !_TINSPIRE */
