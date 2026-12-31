/* dec05 memo (irq_memo.h): the implementation, in three parts of interp_glue.cpp: the tables at file scope
 * (IRQ_MEMO_PART 1), BlkGlue's members (2: they read the machine's private state as the rest of the glue does), and
 * the hooks interp.c / jit.c / the frontends call (3). DEVNOTES "Interrupt response replay" has the argument. */
#if IRQ_MEMO_PART == 1
#include "irq_memo.h"
extern "C" {
int nds_memo = 1;
/* Headless memox bit 1: running HBlank replay (irq_running.h). Bit 0: idle H-blank lines batched
 * (memo_batch_idle, Gpu::batchIdleLines). plat60's other memo change (records and tokens used with the ARM7 awake) is
 * not taken: with the ARM7 SND HLE it would serve 0.22 interrupts a frame on Twinleaf (DEVNOTES dec12-harvest) */
int nds_memo_x = 7; /* bit 2: idle ranges across deferred SPU refills */
uint32_t nds_memo_batched;   /* dec12-harvest: H-blank lines memo_batch_idle has run in one step (tests) */
uint32_t nds_memo_full = 64;
uint32_t nds_memo_cut;
uint32_t nds_memo_gen = 1;
}
enum {
    MEMO_NREC = 6,        /* records kept (Platinum's overworld needs 2 or 3: the value variants of its H-blank response) */
    MEMO_BODYW = 256,     /* words of values a record may hold (Platinum: about 150) */
    MEMO_MAXW = 192,      /* distinct words of memory a recorded response may touch (Platinum: 104) */
    MEMO_MAXRUN = 64,     /* runs of words loaded and stored (Platinum: 25) */
    MEMO_NPG = 12,        /* 16 KB pages its data may lie in, the DTCM window apart (Platinum: 4) */
    MEMO_NCLS = 4,        /* linear mappings (host - guest) its data may lie in */
    MEMO_CPUW = 54,       /* the key's registers: r0-r14, CPSR, the pc, the banks and SPSRs (36 words), the bank loaded */
    MEMO_IOW = 13,        /* IME, IE, IF (two words each of the two), DIVCNT, DIV_NUMER, DIV_DENOM, SQRTCNT, SQRT_PARAM */
    MEMO_DMAX = 2000,     /* the longest response recorded, in cycles: less than a scanline (2130), so that no event a
                           * harmless event queues for one line on can land inside a response's time */
    MEMO_DROP = 64        /* a record whose registers matched but whose memory, I/O or pages did not this many times in a
                           * row is dropped */
};
/* why a recording was given up */
enum { MA_NONE, MA_SIZE, MA_LONG, MA_IO, MA_INSN, MA_IRQ, MA_MEM, MA_GEN, MA_END, MA_UNSTABLE, MA_ALIAS, MA_RESET, MA_COUNT };
static const char *const memo_why[MA_COUNT] = { "", "size", "long", "io", "insn", "irq", "mem", "code", "end", "unstable", "alias", "reset" };
/* why a record whose registers matched was not applied */
enum { RJ_OK, RJ_IO, RJ_WINDOW, RJ_MEM, RJ_TLB, RJ_COUNT };

/* A record. Its runs: n_r of words loaded, then n_w of words stored to; each kind's whole words first (ascending, a run
 * inside one 16 KB page, cnt words), then its words touched in part (cnt 0). body: the runs' values in that order (a
 * whole word's value; a part's mask and value), then n_xc register changes [index into the key's registers, value].
 * The part the path reads at every interrupt comes first. */
struct MemoRec {
    uint32_t gen;                 /* nds_memo_gen when it was made; 0 = none */
    uint32_t epoch;               /* the map epoch (interp_ctx_t.epoch) it was made in */
    uint32_t c_end;               /* the ARM9's time after the response's last instruction, from the interrupt's event */
    uint32_t vaddr;               /* where the HLE BIOS read the handler's address (cp15.dtcmAddr + 0x3FFC) */
    uint32_t insns;               /* guest instructions it ran (the PC build's statistics) */
    uint8_t n_r, n_w, n_xc, n_pg;
    uint8_t iew;                  /* it stores to IE with the GXFIFO bit possibly set after: Interpreter::writeIe drains
                                   * batched geometry then (gxfast), so not while any is batched */
    uint8_t mapok;                /* hp, pg, pe, win are the runs' host words in the mappings they were found in */
    uint16_t pgw;                 /* bit j: a store lies on page pg[j] (main RAM: what a mixing SPU event must not read) */
    uint8_t cpu_id;               /* records with the same cpu_e have the same one (0 .. MEMO_NREC - 1) */
    uint8_t self;                 /* memo_self: 0 not asked yet; 1 applied to a machine that matched it, it leaves one that
                                   * matches it again, IF apart; 2 it does not */
    uint16_t o_w, n_body;         /* where the stored values start in body; words of body used */
    uint32_t stamp, hits, fails;
    uint32_t cpu_e[MEMO_CPUW];
    uint32_t io_e[MEMO_IOW];
    uint32_t win[3];              /* the DTCM window (st->dtcm_base, dtcm_rlen, dtcm_wlen, dtcm_host) hp was found in */
    const uint8_t *win_host;
    uint32_t pg[MEMO_NPG];        /* the pages of the runs outside the window, and their map entries then */
    interp_tlbe_t pe[MEMO_NPG];
    uint8_t cnt[MEMO_MAXRUN];
    uint32_t *hp[MEMO_MAXRUN];    /* each run's first host word */
    uint32_t body[MEMO_BODYW];
    uint32_t io_x[MEMO_IOW];
    uint32_t addr[MEMO_MAXRUN];   /* each run's guest address and mapping class (memo_map) */
    uint8_t cls[MEMO_MAXRUN];
};
static_assert(MEMO_MAXW < 256 && MEMO_MAXRUN < 256 && MEMO_NREC <= 8, "the record's byte counts");
struct MemoWord { uint32_t addr, rmask, rval, wmask, wval; };
struct MemoStat {
    uint32_t triggers, replays, records, aborts, checks, tokens;
    uint32_t rej_arm7, rej_state, rej_cool, miss, dropped, remaps;
    uint32_t rej[RJ_COUNT], why[MA_COUNT];
};
struct Memo {
    Core *core;                   /* the core the path is on for (one at a time), or null */
    SchedTaskFn orig;             /* its ARM9_INTERRUPT task */
    uint32_t cool, miss;          /* interrupts to let pass before the next recording; recordings in a row that were no use */
    uint8_t order[MEMO_NREC];     /* the records, most recently applied first */
    /* the token (irq_memo.h "In a row"): the record applied last, if the machine it left matches it again but for IF;
     * events dispatched less quick scanline events, and both CPUs' times, as they were then */
    MemoRec *tok;
    uint32_t tok_ev, tok_c9, tok_c7;
    MemoRec *last;                /* the record made last, until the next recording that gets through looks at it */
    MemoStat stat;
    MemoRec rec[MEMO_NREC];
    /* the recording in progress */
    struct {
        uint32_t t0, lim;         /* the interrupt event's time; the last start time (from t0) an instruction may have */
        uint32_t gen, epoch, vaddr, n, nbios, nhle, c7;
        uint64_t insns0, unc0, snap0;
        uint8_t fail, halt_ok, full, iew, gxp, cut;
        MemoRec *verify;          /* self-check: the record that matched */
        uint32_t cpu_e[MEMO_CPUW], io_e[MEMO_IOW];
        uint8_t hash[256];
        MemoWord w[MEMO_MAXW];
    } s;
};
static Memo g_memo;
#include "irq_running.h"
/* (memo_task and memo_begin call it: it stays the one copy the hot list places, src/core/sram/hot_sections.ld) */
void blk_on_interrupt(Core *core, int arm7) __attribute__((noinline, noclone));
#ifndef __arm__
/* self-check (PC builds): the second record, the memory before, what the real response left */
static MemoRec g_memo_tmp;
static uint32_t g_memo_old[MEMO_MAXW], g_memo_real[MEMO_MAXW];
static uint8_t *g_memo_ram, *g_memo_dtcm;
static uint32_t g_memo_nfull;
#endif

#elif IRQ_MEMO_PART == 2
    /* ---- dec05 memo ------------------------------------------------------------------------------------ */
    static void memo_cpu(const interp_cpu_t *st, uint32_t *o)
    {
        static_assert(offsetof(interp_cpu_t, spsr_und) - offsetof(interp_cpu_t, usr) == 35 * 4, "the banks and SPSRs are 36 words in a row");
        memcpy(o, st->r, 15 * 4);
        o[15] = st->cpsr;
        o[16] = st->next_pc;
        memcpy(o + 17, st->usr, 36 * 4);
        o[53] = st->bank;
    }
    static inline bool memo_cpu_eq(const interp_cpu_t *st, const uint32_t *e)
    {
        if (st->next_pc != e[16] || st->cpsr != e[15] || st->bank != e[53]) return false;
        for (int k = 0; k < 15; k++) if (st->r[k] != e[k]) return false;
        const uint32_t *b = st->usr;
        for (int k = 0; k < 36; k++) if (b[k] != e[17 + k]) return false;
        return true;
    }
    static inline void memo_cpu_put(interp_cpu_t *st, uint32_t k, uint32_t v)
    {
        if (k < 15) st->r[k] = v;
        else if (k == 15) { st->cpsr = v; *st->noods_cpsr = v; }
        else if (k == 16) st->next_pc = v;
        else if (k < 53) { uint32_t *b = st->usr; b[k - 17] = v; }   /* (usr .. spsr_und: one run of words, memo_cpu's assert) */
        else st->bank = (uint8_t) v;
    }
    /* the I/O registers a recorded response may touch, as they read */
    static inline void memo_io(Core &core, uint32_t *o)
    {
        Interpreter &i = core.interpreter[0];
        DivSqrt &d = core.divSqrt;
        o[0] = i.ime;
        o[1] = (uint32_t) i.ie; o[2] = (uint32_t) (i.ie >> 32);
        o[3] = (uint32_t) i.irf; o[4] = (uint32_t) (i.irf >> 32);
        o[5] = d.readDivCnt();
        o[6] = d.readDivNumerL(); o[7] = d.readDivNumerH();
        o[8] = d.readDivDenomL(); o[9] = d.readDivDenomH();
        o[10] = d.readSqrtCnt();
        o[11] = d.readSqrtParamL(); o[12] = d.readSqrtParamH();
    }
    /* from the values cur to the values to: IME, IE and IF are plain fields (what their writes do besides, an interrupt
     * scheduled, a geometry drain or the GXFIFO level, a recorded response never did: memo_access, memo_finish, the
     * conditions of memo_irq); the divider's and the root's registers through their write functions, which keep the
     * operand and mark the result due (DIVCNT's bit 14 follows the denominator) */
    static inline void memo_io_apply(Core &core, const uint32_t *cur, const uint32_t *to)
    {
        Interpreter &i = core.interpreter[0];
        DivSqrt &d = core.divSqrt;
        i.ime = (uint8_t) to[0];
        i.ie = to[1] | (uint64_t) to[2] << 32;
        i.irf = to[3] | (uint64_t) to[4] << 32;
        if ((cur[5] ^ to[5]) & 3) d.writeDivCnt(0xFFFF, (uint16_t) to[5]);
        if (cur[6] != to[6]) d.writeDivNumerL(0xFFFFFFFFu, to[6]);
        if (cur[7] != to[7]) d.writeDivNumerH(0xFFFFFFFFu, to[7]);
        if (cur[8] != to[8]) d.writeDivDenomL(0xFFFFFFFFu, to[8]);
        if (cur[9] != to[9]) d.writeDivDenomH(0xFFFFFFFFu, to[9]);
        if ((cur[10] ^ to[10]) & 1) d.writeSqrtCnt(0xFFFF, (uint16_t) to[10]);
        if (cur[11] != to[11]) d.writeSqrtParamL(0xFFFFFFFFu, to[11]);
        if (cur[12] != to[12]) d.writeSqrtParamH(0xFFFFFFFFu, to[12]);
    }
    /* where the JIT's inline path would load (w = 0) or store (1) the word at a, or null when it would call out:
     * the DTCM window (*win = true), then the map entry (interp.h) */
    static inline uint32_t *memo_host(const interp_cpu_t *st, uint32_t a, int w, bool *win)
    {
        uint32_t off = a - st->dtcm_base;
        *win = off < (w ? st->dtcm_wlen : st->dtcm_rlen);
        if (*win) return (uint32_t *) (void *) (st->dtcm_host + (off & 0x3FFCu));
        if ((a >> 14) >= st->tlb_n) return 0;
        interp_tlbe_t e = st->tlb[a >> 14];
        if (e & (w ? TLB_WSLOW : TLB_RSLOW)) return 0;
        return (uint32_t *) (void *) (INTERP_TLB_BASE(st) + (uint32_t) ((e & ~7u) + a));
    }
    /* an event queued behind the interrupt's that may run inside a response's time: 1 = it neither reads nor writes
     * anything a recorded response reads or writes, sends no interrupt, wakes no CPU, and queues nothing inside that
     * time but an event of its own kind. NDS_SCANLINE355 on an ordinary line (Gpu::scanline355's quick path with no
     * V-count interrupt: VCOUNT, DISPSTAT, the windows, its own next event a line on; the first of them only, as the
     * second would see what the first changed); NDS_SPU_SAMPLE in a silent mode (Spu::silentEvent: the SPU's own
     * positions and ARM7-side registers, its own next event), or one that mixes while no capture unit runs (it stores
     * to no guest memory then: the output ring and the SPU's own state) and, for a replay, while no channel can read
     * a byte of a main RAM page the record stores to (Spu::memoApart with r's pages; a recording needs no such rule:
     * it is the real run). Everything else is not. */
    static inline bool memo_event_ok(Core *core, const SchedEvent &e, bool &line, const MemoRec *r)
    {
        if (e.task == NDS_SCANLINE355) {
            if (line || !core->gpu.memoLineQuiet()) return false;
            line = true;
            return true;
        }
        if (e.task != NDS_SPU_SAMPLE) return false;
        return r ? core->spu.memoApart(r->pg, r->pgw) : core->spu.memoApart(0, 0);
    }
    /* every event queued behind the head (the interrupt's own, running now) up to d cycles on is harmless to r
     * (r.pg, r.pgw valid: memo_map) */
    static inline bool memo_window(Core *core, uint32_t t0, uint32_t d, const MemoRec &r)
    {
        bool line = false;
        size_t n = core->events.size();
        for (size_t k = 1; k < n; k++) {
            const SchedEvent &e = core->events[k];
            uint32_t offset = e.cycles - t0;
            if (offset > d) break;
            // An already decoded sample cannot read a store moved earlier by the replay. The ARM7 is
            // halted, and the only intervening events allowed here are quiet scanlines and SPU samples.
            if (e.task == NDS_SPU_SAMPLE && r.pgw && core->spu.memoDecodedSamples() > ((d - offset) >> 10)) continue;
            if (!memo_event_ok(core, e, line, &r)) return false;
        }
        return true;
    }
    /* recording: how long the response may run (the last start time of an instruction): up to the first event that
     * is not harmless, MEMO_DMAX at most; 0 = not at all */
    static uint32_t memo_limit(Core *core, uint32_t t0)
    {
        bool line = false;
        size_t n = core->events.size();
        for (size_t k = 1; k < n; k++) {
            const SchedEvent &e = core->events[k];
            uint32_t o = e.cycles - t0;
            if (o > MEMO_DMAX) break;
            if (!memo_event_ok(core, e, line, 0)) return o ? o - 1 : 0;
        }
        return MEMO_DMAX;
    }

    /* the record was made from the code that is there now: no block of the ARM9 invalidated, no flush (nds_memo_gen),
     * no map update since (the map epoch: every block the response ran was valid in it, interp_find / interp_follow,
     * and is until the epoch moves) */
    static inline bool memo_live(const MemoRec &r, const interp_cpu_t *st) { return r.gen == nds_memo_gen && r.epoch == *st->epoch; }
    /* the host words of a record's runs in the mappings of now (r.hp), and what they depend on: the DTCM window, the
     * map entries of the pages outside it (r.win, r.pg, r.pe). Every run in one linear mapping the JIT's inline path
     * may use for its direction, runs of one class in the same one, the classes' extents apart (two guest addresses of
     * one host word would make the order of the stores matter, and a store visible to a load the record took for the
     * memory before). RJ_OK (r.mapok set) or RJ_TLB. */
    static __attribute__((noinline)) int memo_map(const interp_cpu_t *st, MemoRec &r)
    {
        uintptr_t bias[MEMO_NCLS], lo[MEMO_NCLS], hi[MEMO_NCLS];
        uint32_t seen = 0, npg = 0, pgw = 0, nall = (uint32_t) r.n_r + r.n_w;
        r.mapok = 0;
        for (uint32_t k = 0; k < nall; k++) {
            uint32_t a = r.addr[k], n = r.cnt[k] ? r.cnt[k] : 1, cls = r.cls[k];
            int w = k >= r.n_r;
            bool win, win2;
            uint32_t *h = memo_host(st, a, w, &win);
            if (!h) return RJ_TLB;
            if (n > 1 && (memo_host(st, a + 4 * (n - 1), w, &win2) != h + (n - 1) || win2 != win)) return RJ_TLB;
            uintptr_t bi = (uintptr_t) h - a, l = (uintptr_t) h, u = l + 4 * n;
            if (!((seen >> cls) & 1)) { seen |= 1u << cls; bias[cls] = bi; lo[cls] = l; hi[cls] = u; }
            else {
                if (bias[cls] != bi) return RJ_TLB;
                if (l < lo[cls]) lo[cls] = l;
                if (u > hi[cls]) hi[cls] = u;
            }
            if (!win) {   /* (a run lies in one 16 KB page: memo_build) */
                uint32_t pg = a >> 14, j = 0;
                while (j < npg && r.pg[j] != pg) j++;
                if (j == npg) {
                    if (npg == MEMO_NPG) return RJ_TLB;
                    r.pg[npg] = pg;
                    r.pe[npg++] = st->tlb[pg];
                }
                if (w) pgw |= 1u << j;   /* a store outside the window: a page of main RAM (memo_on_access) */
            }
            r.hp[k] = h;
        }
        for (uint32_t c = 0; c < MEMO_NCLS; c++)
            for (uint32_t d = c + 1; d < MEMO_NCLS; d++)
                if (((seen >> c) & 1) && ((seen >> d) & 1) && lo[c] < hi[d] && lo[d] < hi[c]) return RJ_TLB;
        r.n_pg = (uint8_t) npg;
        r.pgw = (uint16_t) pgw;
        r.win[0] = st->dtcm_base; r.win[1] = st->dtcm_rlen; r.win[2] = st->dtcm_wlen;
        r.win_host = st->dtcm_host;
        r.mapok = 1;
        return RJ_OK;
    }
    /* r.hp is what memo_map would find now: the window and the map entries it was found in are the ones of now (an
     * entry that is the same word maps the same host page with the same paths open) */
    static inline bool memo_mapped(const interp_cpu_t *st, const MemoRec &r)
    {
        if (!r.mapok || r.win[0] != st->dtcm_base || r.win[1] != st->dtcm_rlen || r.win[2] != st->dtcm_wlen || r.win_host != st->dtcm_host)
            return false;
        const interp_tlbe_t *tlb = st->tlb;
        for (uint32_t k = 0; k < r.n_pg; k++) if (tlb[r.pg[k]] != r.pe[k]) return false;
        return true;
    }
    /* the words the record loaded hold the values it loaded (r.hp valid) */
    static inline bool memo_loads_eq(const MemoRec &r)
    {
        const uint32_t *b = r.body;
        for (uint32_t k = 0; k < r.n_r; k++) {
            const uint32_t *h = r.hp[k];
            uint32_t n = r.cnt[k];
            if (!n) { if ((*h ^ b[1]) & b[0]) return false; b += 2; continue; }
            do { if (*h++ != *b++) return false; } while (--n);
        }
        return true;
    }
    /* the record's effect on the machine: the stores (r.hp valid), the registers, the I/O registers (io: as they read
     * now), the ARM9's time. The ARM9 stays halted; the dispatcher is told nothing is pending for the new pc. */
    static inline void memo_commit(Core *core, interp_cpu_t *st, const MemoRec &r, uint32_t t0, const uint32_t *io)
    {
        const uint32_t *b = r.body + r.o_w;
        for (uint32_t k = r.n_r, e = (uint32_t) r.n_r + r.n_w; k < e; k++) {
            uint32_t *h = r.hp[k];
            uint32_t n = r.cnt[k];
            if (!n) { *h = (*h & ~b[0]) | b[1]; b += 2; continue; }
            do *h++ = *b++; while (--n);
        }
        for (uint32_t k = 0; k < r.n_xc; k++) { memo_cpu_put(st, b[0], b[1]); b += 2; }
        memo_io_apply(*core, io, r.io_x);
        uint32_t c = t0 + r.c_end;
        core->interpreter[0].cycles = c;
        st->c = c;
        st->resume = 0;
        st->snap_n = 0;
        st->jit_resume = 0;
#ifdef IP_COUNT_INSNS
        st->insns += r.insns;
#endif
    }
    /* ---- in a row (the token) ----
     * Applied to a machine that matched it, does the record leave a machine that matches it again, IF apart? The
     * registers it leaves are the ones it started from (no exit word differs), IME, IE, the divider's and the root's
     * registers are as they were, and every word it loads holds, after its stores, the value it loads. Asked right
     * after memo_commit; everything looked at is the record's own key and effect (a word it loads is either one it
     * stored, or untouched and therefore still the value of the key that just matched), so the answer is the
     * record's and is kept. */
    static inline bool memo_self(MemoRec &r)
    {
        if (!r.self) {
            bool ok = !r.n_xc && memo_loads_eq(r);
            for (uint32_t k = 0; ok && k < MEMO_IOW; k++) if (k != 3 && k != 4 && r.io_x[k] != r.io_e[k]) ok = false;
            r.self = ok ? 1 : 2;
        }
        return r.self == 1;
    }
    /* after r was applied (or, self-check, ran for real and was found equal; pend = the events its real run left
     * queued that the application would not have: the halt's UPDATE_RUN) */
    static inline void memo_tok_set(Core *core, interp_cpu_t *st, MemoRec &r, uint32_t pend)
    {
        Memo &m = g_memo;
        if (!memo_self(r) || !core->spu.memoApart(0, 0)) return;
        m.tok = &r;
        m.tok_ev = st->memo_ev - core->gpu.quickLines + pend;
        m.tok_c9 = st->c;
        m.tok_c7 = core->interpreter[1].cycles;
    }
    /* At an interrupt taken from halt: is the machine the one the token's record left, IF apart, and is the request
     * the record's? Since then (1) every event dispatched but this one was a scanline event on its quick path
     * (Gpu::quickLines counts those: they store to no guest memory and run no CPU) or the SPU's event, which stores
     * nothing either in a silent mode or while no capture unit runs (Spu::memoApart(0, 0), asked when the token is
     * set and here: the mode changes only from the frontend, between runs, where run_nds / run_single / run_none
     * drop the token, and a capture unit is started only by a store of the ARM7, which has not run; one that ends in
     * between ran when the token was set); any other event, a DMA, a timer, an UPDATE_RUN of a CPU woken, an interrupt's, was
     * counted and not matched; (2) neither CPU ran (their times are the same words, the ARM7 is halted); so memory,
     * the registers, IME, IE, the divider and the root, the code and the maps are as the record left them, which is
     * a machine it matches (memo_self). What an event may have changed that a response reads is IF: compared, with
     * IME and IE. The rest is memo_try's: the code generation, the IE rule, the events inside the record's time. */
    static inline bool memo_tok_ok(Core *core, interp_cpu_t *st, const MemoRec &r, uint32_t t0)
    {
        const Memo &m = g_memo;
        const Interpreter &i = core->interpreter[0], &o = core->interpreter[1];
        return st->memo_ev - core->gpu.quickLines == m.tok_ev + 1 && st->c == m.tok_c9 && i.cycles == m.tok_c9 &&
               o.halted && o.cycles == m.tok_c7 &&
               i.ime == r.io_e[0] && (uint32_t) i.ie == r.io_e[1] && (uint32_t) (i.ie >> 32) == r.io_e[2] &&
               (uint32_t) i.irf == r.io_e[3] && (uint32_t) (i.irf >> 32) == r.io_e[4] &&
               core->spu.memoApart(0, 0) && memo_live(r, st) && !(r.iew && core->gpu3D.gxPending) &&
               jit_memo_ok(st) && memo_window(core, t0, r.c_end, r);
    }
    /* dec06-plat60: batch consecutive plain idle scanlines when both CPUs are halted and a self-repeating HBlank
     * memo token is active. Exact: only advances when IF's sole change is HBlank bit 1, no non-scanline events fire,
     * and every line satisfies scanline355/scanline256 quick paths. */
    static inline void memo_batch_idle(Core *core, interp_cpu_t *st, MemoRec &r, uint32_t t0)
    {
        Memo &m = g_memo;
        if (!(nds_memo_x & 1)) return;
#ifndef __arm__
        if (nds_memo == 2 || g_evlog) return;
#endif
        if (m.tok != &r || !core->interpreter[1].halted) return;
        if (r.io_e[3] != (r.io_x[3] | BIT(1)) || (r.io_x[3] & BIT(1)) || r.io_e[4] != r.io_x[4]) return;
        uint32_t last_t0 = t0;
        uint32_t K = (nds_memo_x & 4) && core->spu.deferPending()
            ? core->gpu.rangeIdleLines(t0, r.c_end, last_t0, r.pg, r.pgw)
            : core->gpu.batchIdleLines(t0, r.c_end, last_t0);
        if (!K) return;
        st->memo_ev += 3u * K;
        core->globalCycles = last_t0;
        uint32_t c = last_t0 + r.c_end;
        core->interpreter[0].cycles = c;
        st->c = c;
#ifdef IP_COUNT_INSNS
        st->insns += K * r.insns;
#endif
        m.tok_ev = st->memo_ev - core->gpu.quickLines;
        m.tok_c9 = c;
        r.hits += K;
        m.stat.triggers += K;
        m.stat.tokens += K;
        m.stat.replays += K;
        nds_memo_batched += K;
    }
    /* the record's application to such a machine: its stores and registers are there already; IF and the time */
    static inline void memo_tok_commit(Core *core, interp_cpu_t *st, MemoRec &r, uint32_t t0)
    {
        Memo &m = g_memo;
        Interpreter &i = core->interpreter[0];
        uint32_t c = t0 + r.c_end;
        i.irf = r.io_x[3] | (uint64_t) r.io_x[4] << 32;
        i.cycles = c;
        st->c = c;
#ifdef IP_COUNT_INSNS
        st->insns += r.insns;
#endif
        m.tok = &r;
        m.tok_ev = st->memo_ev - core->gpu.quickLines;
        m.tok_c9 = c;
        m.tok_c7 = core->interpreter[1].cycles;
        memo_batch_idle(core, st, r, t0);
    }
    /* one record against the machine at the interrupt's event; RJ_OK = applied (self-check: verified instead) */
    static inline int memo_try(Core *core, interp_cpu_t *st, MemoRec &r, uint32_t t0, const uint32_t *io)
    {
        for (uint32_t k = 0; k < MEMO_IOW; k++) if (io[k] != r.io_e[k]) return RJ_IO;
        if (r.vaddr != core->cp15.dtcmAddr + 0x3FFC || (r.iew && core->gpu3D.gxPending)) return RJ_IO;
        if (!memo_mapped(st, r)) {
            g_memo.stat.remaps++;
            if (memo_map(st, r)) return RJ_TLB;
        }
        if (!memo_window(core, t0, r.c_end, r)) return RJ_WINDOW;
        if (!memo_loads_eq(r)) return RJ_MEM;
#ifndef __arm__
        if (nds_memo == 2) { memo_begin(core, st, t0, &r); return RJ_OK; }
#endif
        memo_commit(core, st, r, t0, io);
        memo_tok_set(core, st, r, 0);
        if (core->interpreter[1].halted)
            memo_batch_idle(core, st, r, t0);
        return RJ_OK;
    }

    /* ---- recording ---- */
#include "irq_running.h"
    static void memo_end(interp_cpu_t *st, int why)
    {
        if (g_run_irq.s.active) { running_abort(st); return; }
        Memo &m = g_memo;
#ifndef __arm__
        /* (a block invalidated or the cache flushed while the response ran, MA_GEN, is the block cache's business: the
         * record is dead with it, and the check is dropped) */
        if (m.s.verify && why != MA_RESET && why != MA_GEN) {
            fprintf(stderr, "memo: SELF-CHECK FAILED: a response whose record matched broke a rule (%s) at pc %08x, %u cycles in\n",
                    memo_why[why], st->next_pc, st->c - m.s.t0);
            abort();
        }
#endif
        jit_memo_mode(st, 0);
        m.s.verify = 0;
        m.s.nhle = 0;
        m.stat.aborts++;
        m.stat.why[why]++;
        if (why != MA_RESET && !m.s.cut) {
            if (m.miss < 12) m.miss++;
            m.cool = (1u << m.miss) - 1;
        }
    }
    static void memo_begin(Core *core, interp_cpu_t *st, uint32_t t0, MemoRec *verify)
    {
        Memo &m = g_memo;
        Interpreter &i = core->interpreter[0];
        m.s.t0 = t0;
        m.s.lim = verify ? verify->c_end : memo_limit(core, t0);
        m.s.gen = nds_memo_gen;
        m.s.epoch = *st->epoch;
        m.s.vaddr = core->cp15.dtcmAddr + 0x3FFC;
        m.s.n = m.s.nbios = m.s.nhle = 0;
        m.s.c7 = core->interpreter[1].cycles;
        m.s.insns0 = st->st.insns + st->insns;
        m.s.unc0 = st->st.uncached;
        m.s.snap0 = st->st.snapshots;
        m.s.fail = m.s.halt_ok = m.s.full = m.s.iew = m.s.cut = 0;
        m.s.gxp = core->gpu3D.gxPending;
        m.s.verify = verify;
        memo_cpu(st, m.s.cpu_e);
        memo_io(*core, m.s.io_e);
        memset(m.s.hash, 0, sizeof m.s.hash);
#ifndef __arm__
        if (verify) memo_check_begin(core, st, *verify);
#endif
        jit_memo_mode(st, 1);
        /* the entry by the general path (BlkGlue::interrupt: interp_hle_irq, whose pushes and vector load report to
         * memo_access; unhalt; jit_irq_entered), not the leaf, which stores directly */
        uint8_t ok = st->jit_irqok;
        st->jit_irqok = 0;
        blk_on_interrupt(core, 0);
        st->jit_irqok = ok;
        st->jit_resume = 0;
        if (i.halted || (st->cpsr & 0x1F) != 0x12) m.s.fail = MA_END;
        if (nds_memo_cut && !verify) {   /* the hand-over test: given up part way, no backoff after */
            static uint32_t k;
            uint32_t lim = nds_memo_cut - 1 + (k++ * 7) % 53;
            if (lim < m.s.lim) m.s.lim = lim;
            m.s.cut = 1;
        }
    }
    static MemoWord *memo_word(uint32_t wa)
    {
        Memo &m = g_memo;
        uint32_t h = ((wa >> 2) ^ (wa >> 10)) & 255;
        for (;; h = (h + 1) & 255) {
            uint32_t k = m.s.hash[h];
            if (!k) break;
            if (m.s.w[k - 1].addr == wa) return &m.s.w[k - 1];
        }
        if (m.s.n >= MEMO_MAXW) return 0;
        MemoWord *e = &m.s.w[m.s.n++];
        e->addr = wa;
        e->rmask = e->rval = e->wmask = e->wval = 0;
        m.s.hash[h] = (uint8_t) m.s.n;
        return e;
    }
    static void memo_on_access(interp_cpu_t *st, uint32_t a, int size, uint32_t v, int w)
    {
        Memo &m = g_memo;
        if (m.s.fail) return;
        if (g_run_irq.s.active && !running_access(a, size, v, w)) { m.s.fail = MA_MEM; return; }
        a &= ~(uint32_t) (size - 1);
        if ((a >> 24) == 4) {
            /* I/O: IME, IE, IF, the divider and the root unit, whole (memory.cpp's maps: 0x4000208, 0x4000210,
             * 0x4000214, 0x4000280, 0x4000290-0x40002AF, 0x40002B0, 0x40002B4, 0x40002B8-0x40002BF; the bytes between
             * read 0 and ignore stores); not an acknowledge of the GXFIFO bit (Interpreter::writeIrf calls
             * Gpu3D::gxIrqLevel for it) */
            uint32_t e = a + (uint32_t) size;
            bool ok = (a >= 0x4000208u && e <= 0x400020Cu) || (a >= 0x4000210u && e <= 0x4000218u) ||
                      (a >= 0x4000280u && e <= 0x4000284u) || (a >= 0x4000290u && e <= 0x40002C0u);
            if (ok && w && a >= 0x4000214u && a < 0x4000218u && ((v << ((a & 3) * 8)) & (1u << 21))) ok = false;
            if (!ok) m.s.fail = MA_IO;
            /* a store to IE that may leave the GXFIFO bit set: with geometry batched it drains (a record of that
             * would hold what the drain did: memo_finish gives it up; memo_try does not apply such a record then) */
            if (w && a >= 0x4000210u && a < 0x4000214u && ((m.s.io_e[1] | (v << ((a & 3) * 8))) & (1u << 21))) m.s.iew = 1;
            return;
        }
        uint32_t wa = a & ~3u, sh = (a & 3) * 8, mk = (size == 4 ? 0xFFFFFFFFu : (1u << (8 * size)) - 1) << sh;
        v = (v << sh) & mk;
        MemoWord *e = memo_word(wa);
        if (!e) { m.s.fail = MA_SIZE; return; }
        if (w) {
            /* stores: main RAM and the DTCM only */
            if ((wa >> 24) != 2 && wa - st->dtcm_base >= st->dtcm_wlen) { m.s.fail = MA_MEM; return; }
            e->wval = (e->wval & ~mk) | v;
            e->wmask |= mk;
        } else {
            uint32_t known = e->wmask | e->rmask, cur = (e->wval & e->wmask) | (e->rval & ~e->wmask);
            if ((v ^ cur) & known & mk) { m.s.fail = MA_UNSTABLE; return; }   /* (something else stored there meanwhile) */
            uint32_t nw = mk & ~known;
            e->rval |= v & nw;
            e->rmask |= nw;
        }
    }
    /* the recording as a record: 0 or why not */
    static int memo_build(interp_cpu_t *st, MemoRec &r)
    {
        Memo &m = g_memo;
        Core &core = C(st);
        uint8_t idx[MEMO_MAXW];
        uint32_t n = m.s.n;
        for (uint32_t k = 0; k < n; k++) {   /* by address */
            uint32_t j = k;
            for (; j > 0 && m.s.w[idx[j - 1]].addr > m.s.w[k].addr; j--) idx[j] = idx[j - 1];
            idx[j] = (uint8_t) k;
        }
        uintptr_t bias[MEMO_NCLS];
        uint32_t ncls = 0, nb = 0, nrun = 0, *b = r.body;
        r.n_r = 0;
        r.o_w = 0;
        for (int pass = 0; pass < 4; pass++) {   /* words loaded whole, in part; words stored to whole, in part */
            int w = pass >> 1, part = pass & 1;
            if (pass == 2) { r.n_r = (uint8_t) nrun; r.o_w = (uint16_t) nb; }
            bool open = false;   /* the last run is this pass's and may grow */
            for (uint32_t k = 0; k < n; k++) {
                const MemoWord &e = m.s.w[idx[k]];
                uint32_t mk = w ? e.wmask : e.rmask, val = w ? e.wval : e.rval;
                if (!mk || (mk == 0xFFFFFFFFu) == (part != 0)) continue;
                bool win;
                uint32_t *h = memo_host(st, e.addr, w, &win);
                if (!h) return MA_MEM;
                uintptr_t bi = (uintptr_t) h - e.addr;
                uint32_t cls = 0;
                while (cls < ncls && bias[cls] != bi) cls++;
                if (cls == ncls) { if (ncls == MEMO_NCLS) return MA_SIZE; bias[ncls++] = bi; }
                if (part) {
                    if (nrun == MEMO_MAXRUN || nb + 2 > MEMO_BODYW) return MA_SIZE;
                    r.addr[nrun] = e.addr; r.cnt[nrun] = 0; r.cls[nrun] = (uint8_t) cls;
                    nrun++;
                    b[nb++] = mk; b[nb++] = val & mk;
                    continue;
                }
                if (open && r.addr[nrun - 1] + 4u * r.cnt[nrun - 1] == e.addr && r.cls[nrun - 1] == cls && (e.addr & 0x3FFF)) {
                    if (nb + 1 > MEMO_BODYW) return MA_SIZE;
                    b[nb++] = val;
                    r.cnt[nrun - 1]++;
                } else {
                    if (nrun == MEMO_MAXRUN || nb + 1 > MEMO_BODYW) return MA_SIZE;
                    r.addr[nrun] = e.addr; r.cnt[nrun] = 1; r.cls[nrun] = (uint8_t) cls;
                    nrun++;
                    b[nb++] = val;
                    open = true;
                }
            }
        }
        r.n_w = (uint8_t) (nrun - r.n_r);
        uint32_t x[MEMO_CPUW];
        memo_cpu(st, x);
        r.n_xc = 0;
        for (uint32_t k = 0; k < MEMO_CPUW; k++)
            if (x[k] != m.s.cpu_e[k]) {
                if (nb + 2 > MEMO_BODYW) return MA_SIZE;
                b[nb++] = k; b[nb++] = x[k];
                r.n_xc++;
            }
        r.n_body = (uint16_t) nb;
        memcpy(r.cpu_e, m.s.cpu_e, sizeof r.cpu_e);
        memcpy(r.io_e, m.s.io_e, sizeof r.io_e);
        memo_io(core, r.io_x);
        r.vaddr = m.s.vaddr;
        r.iew = m.s.iew;
        r.c_end = st->c - m.s.t0;
        /* (the PC build's statistic: memo_finish) */
        r.insns = (uint32_t) (st->st.insns + st->insns - m.s.insns0) - m.s.nhle;
        /* as the path will see it: every run maps, the classes apart (a response that reached one host word by two
         * addresses was logged wrongly) */
        if (memo_map(st, r)) return MA_ALIAS;
        return 0;
    }
    /* the ARM9 has halted again after an instruction of a recorded response */
    static void memo_finish(interp_cpu_t *st)
    {
        Memo &m = g_memo;
        Core &core = C(st);
        Interpreter &i = I(st);
        int why = m.s.fail;
        if (!why && (nds_memo_gen != m.s.gen || *st->epoch != m.s.epoch)) why = MA_GEN;
        /* halted by the wait for interrupt alone, the slice over, the ARM7 never awake, the BIOS's return word the only
         * uncached instruction, nothing left of the pipeline's, no geometry drained by a store to IE, no IntrWait begun */
        if (!why && (!m.s.halt_ok || i.halted != 1 || !st->shorten || st->snap_n || !core.interpreter[1].halted ||
                     core.interpreter[1].cycles != m.s.c7 || st->st.uncached - m.s.unc0 != m.s.nbios ||
                     st->st.snapshots != m.s.snap0 || (m.s.iew && (m.s.gxp || core.gpu3D.gxPending)) || i.bios->shouldCheck()))
            why = MA_END;
        if (!why) {   /* queued: the halt's UPDATE_RUN and no other, no interrupt of either CPU (IME, IE, a CPSR write) */
            uint32_t nrun = 0;
            for (size_t k = 0; k < core.events.size(); k++) {
                int t = core.events[k].task;
                if (t == UPDATE_RUN) nrun++;
                else if (t == ARM9_INTERRUPT || t == ARM7_INTERRUPT) why = MA_IRQ;
            }
            if (!why && nrun != 1) why = MA_END;
        }
        MemoRec *r = 0;
        if (!why) {
#ifndef __arm__
            if (m.s.verify) r = &g_memo_tmp;
            else
#endif
            {   /* a dead record's place, else the one applied longest ago */
                uint32_t best = 0;
                for (uint32_t k = 0; k < MEMO_NREC; k++) {
                    if (!memo_live(m.rec[k], st)) { best = k; break; }
                    if (m.rec[k].stamp < m.rec[best].stamp) best = k;
                }
                r = &m.rec[best];
                /* a recording that was no use: the live record replaced here never applied, or (review dec05-A D1) the
                 * record made last dead (an ARM9 block invalidated, a flush, a map-epoch move) before it was ever
                 * applied. Each record is looked at once, by the next recording that gets this far: a flush that kills
                 * many costs one miss at most; a slot not filled since the reset is no record */
                const MemoRec *l = m.last;
                m.last = 0;
                if ((memo_live(*r, st) && !r->hits) || (l && !l->hits && !memo_live(*l, st))) {
                    if (m.miss < 12) m.miss++;
                    m.cool = (1u << m.miss) - 1;
                }
                r->gen = 0;
            }
            why = memo_build(st, *r);
        }
#ifdef IP_COUNT_INSNS
        /* (the PC build's instruction count: a response run to its end one instruction at a time counts one more than
         * the same response run by the slice functions, measured with recordings given up at every point; a statistic) */
        st->st.insns -= m.s.nhle;
#endif
        m.s.nhle = 0;
        if (why) { memo_end(st, why); return; }
#ifndef __arm__
        if (m.s.verify) {
            MemoRec &v = *m.s.verify;
            memo_check_end(&core, st, v, *r);
            m.s.verify = 0;
            m.stat.checks++;
            jit_memo_mode(st, 0);
            memo_tok_set(&core, st, v, 1);   /* (the machine is the one the application leaves, the halt's event apart) */
            return;
        }
#endif
        /* the registers' key: the id of a live record with the same one, else an id no live record has */
        uint32_t used = 0, id = MEMO_NREC;
        for (uint32_t k = 0; k < MEMO_NREC; k++) {
            const MemoRec &q = m.rec[k];
            if (&q == r || !memo_live(q, st)) continue;
            used |= 1u << q.cpu_id;
            if (!memcmp(q.cpu_e, r->cpu_e, sizeof q.cpu_e)) id = q.cpu_id;
        }
        if (id == MEMO_NREC) for (id = 0; (used >> id) & 1; id++) { }
        r->cpu_id = (uint8_t) id;
        r->gen = nds_memo_gen;
        r->epoch = *st->epoch;
        r->hits = r->fails = 0;
        r->self = 0;
        r->stamp = m.stat.triggers;
        m.last = r;
        m.stat.records++;
        jit_memo_mode(st, 0);
    }

#ifndef __arm__
    /* ---- self-check (nds_memo 2) ---- */
    static void memo_die(const MemoRec &r, const char *what, uint32_t a, uint32_t b)
    {
        fprintf(stderr, "memo: SELF-CHECK FAILED: %s (%08x / %08x); record pc %08x cycles %u insns %u runs %u+%u\n",
                what, a, b, r.cpu_e[16], r.c_end, r.insns, r.n_r, r.n_w);
        abort();
    }
    /* the words the record stores to, as they are now (r.hp valid) */
    static uint32_t memo_peek(const MemoRec &r, uint32_t *out)
    {
        uint32_t no = 0;
        for (uint32_t k = r.n_r, e = (uint32_t) r.n_r + r.n_w; k < e; k++) {
            const uint32_t *h = r.hp[k];
            for (uint32_t j = 0, n = r.cnt[k] ? r.cnt[k] : 1; j < n; j++) out[no++] = h[j];
        }
        return no;
    }
    static void memo_poke(const MemoRec &r, const uint32_t *in)
    {
        uint32_t no = 0;
        for (uint32_t k = r.n_r, e = (uint32_t) r.n_r + r.n_w; k < e; k++) {
            uint32_t *h = r.hp[k];
            for (uint32_t j = 0, n = r.cnt[k] ? r.cnt[k] : 1; j < n; j++) h[j] = in[no++];
        }
    }
    /* r.hp as the path used it against a fresh look at the mappings */
    static void memo_check_map(const interp_cpu_t *st, MemoRec &r, const char *when)
    {
        uint32_t *hp[MEMO_MAXRUN], nall = (uint32_t) r.n_r + r.n_w;
        if (!memo_mapped(st, r)) memo_die(r, when, 1, 0);
        memcpy(hp, r.hp, sizeof hp);
        if (memo_map(st, r)) memo_die(r, when, 2, 0);
        for (uint32_t k = 0; k < nall; k++) if (hp[k] != r.hp[k]) memo_die(r, when, 3, k);
    }
    /* the token's claim against the machine: the record matches as memo_irq and memo_try would have found, and its
     * stores and registers are there already */
    static void memo_tok_check(Core *core, interp_cpu_t *st, MemoRec &r)
    {
        Interpreter &i = core->interpreter[0];
        interp_ctx_t *x = ctx(core);
        uint32_t io[MEMO_IOW];
        memo_io(*core, io);
        if (!i.bios || !core->cp15.exceptionAddr || i.bios->shouldCheck() || st->bank == 0x11 || core->gbaMode || core->dsiMode ||
            x->lockstep_log || core->memory.blkLog) memo_die(r, "token: a condition of the path does not hold", 0, 0);
        if (!memo_cpu_eq(st, r.cpu_e)) memo_die(r, "token: the registers do not match the record's key", 0, 0);
        for (uint32_t k = 0; k < MEMO_IOW; k++) if (io[k] != r.io_e[k]) memo_die(r, "token: an I/O register does not match the record's key", k, io[k]);
        if (r.vaddr != core->cp15.dtcmAddr + 0x3FFC) memo_die(r, "token: the vector's address", r.vaddr, core->cp15.dtcmAddr);
        if (!memo_mapped(st, r)) memo_die(r, "token: the record's pages are mapped differently", 0, 0);
        if (!memo_loads_eq(r)) memo_die(r, "token: a word the record loads changed (an event taken for harmless stored to it)", 0, 0);
        const uint32_t *b = r.body + r.o_w;
        for (uint32_t k = r.n_r, e = (uint32_t) r.n_r + r.n_w; k < e; k++) {
            const uint32_t *h = r.hp[k];
            if (!r.cnt[k]) { if ((*h ^ b[1]) & b[0]) memo_die(r, "token: a store in part would change memory", r.addr[k], *h); b += 2; continue; }
            for (uint32_t j = 0; j < r.cnt[k]; j++) if (h[j] != *b++) memo_die(r, "token: a store would change memory", r.addr[k] + 4 * j, h[j]);
        }
        if (r.n_xc) memo_die(r, "token: the record changes a register", r.n_xc, 0);
        for (uint32_t k = 0; k < MEMO_IOW; k++) if (k != 3 && k != 4 && r.io_x[k] != io[k]) memo_die(r, "token: the record changes an I/O register besides IF", k, r.io_x[k]);
    }
    static void memo_check_begin(Core *core, interp_cpu_t *st, MemoRec &r)
    {
        memo_check_map(st, r, "the record's host words are not where the pages map now (before)");
        memo_peek(r, g_memo_old);
        if (nds_memo_full && ++g_memo_nfull >= nds_memo_full) {
            g_memo_nfull = 0;
            if (!g_memo_ram) { g_memo_ram = (uint8_t *) malloc(sizeof core->memory.ram); g_memo_dtcm = (uint8_t *) malloc(sizeof core->memory.dataTcm); }
            memcpy(g_memo_ram, core->memory.ram, sizeof core->memory.ram);
            memcpy(g_memo_dtcm, core->memory.dataTcm, sizeof core->memory.dataTcm);
            g_memo.s.full = 1;   /* (this check compares all of memory) */
        }
    }
    /* r: the record that matched; n: the record of the response as it really ran */
    static void memo_check_end(Core *core, interp_cpu_t *st, MemoRec &r, const MemoRec &n)
    {
        Memo &m = g_memo;
        Interpreter &i = core->interpreter[0];
        uint32_t nall = (uint32_t) r.n_r + r.n_w;
        /* 1: the two records are the same record */
        if (n.vaddr != r.vaddr) memo_die(r, "vector address", r.vaddr, n.vaddr);
        if (n.c_end != r.c_end) memo_die(r, "time", r.c_end, n.c_end);
        if (n.insns != r.insns) memo_die(r, "instructions", r.insns, n.insns);
        if (n.iew != r.iew) memo_die(r, "IE store", r.iew, n.iew);
        if (n.n_r != r.n_r || n.n_w != r.n_w || n.n_xc != r.n_xc || n.n_body != r.n_body || n.o_w != r.o_w)
            memo_die(r, "shape", (uint32_t) r.n_r << 16 | r.n_w, (uint32_t) n.n_r << 16 | n.n_w);
        for (uint32_t k = 0; k < nall; k++)
            if (n.addr[k] != r.addr[k] || n.cnt[k] != r.cnt[k] || n.cls[k] != r.cls[k] || n.hp[k] != r.hp[k]) memo_die(r, "run", k, n.addr[k]);
        for (uint32_t k = 0; k < MEMO_CPUW; k++) if (n.cpu_e[k] != r.cpu_e[k]) memo_die(r, "entry register", k, n.cpu_e[k]);
        for (uint32_t k = 0; k < MEMO_IOW; k++) if (n.io_e[k] != r.io_e[k]) memo_die(r, "entry I/O", k, n.io_e[k]);
        for (uint32_t k = 0; k < MEMO_IOW; k++) if (n.io_x[k] != r.io_x[k]) memo_die(r, "exit I/O", k, n.io_x[k]);
        for (uint32_t k = 0; k < r.n_body; k++) if (n.body[k] != r.body[k]) memo_die(r, "body word", k, n.body[k]);
        /* 2: what the real response left: registers, I/O registers, time, the words stored to */
        uint32_t real_cpu[MEMO_CPUW], real_io[MEMO_IOW], now_cpu[MEMO_CPUW], now_io[MEMO_IOW], real_c = st->c, nw = 0;
        memo_cpu(st, real_cpu);
        memo_io(*core, real_io);
        memo_check_map(st, r, "the record's host words are not where the pages map now (after)");
        memo_peek(r, g_memo_real);
        {
            const uint32_t *b = r.body + r.o_w;
            for (uint32_t k = r.n_r; k < nall; k++) {
                if (!r.cnt[k]) {
                    if ((g_memo_real[nw] ^ b[1]) & b[0]) memo_die(r, "memory after the real response differs from the record's store in part", r.addr[k], g_memo_real[nw]);
                    nw++;
                    b += 2;
                    continue;
                }
                for (uint32_t j = 0; j < r.cnt[k]; j++, nw++)
                    if (g_memo_real[nw] != *b++) memo_die(r, "memory after the real response differs from the record's store", r.addr[k] + 4 * j, g_memo_real[nw]);
            }
        }
        /* 3: back to the state at the interrupt (the words stored to, the registers, the I/O registers): the record
         * must match it again as memo_irq matched it, and its application must leave what the real response left */
        memo_poke(r, g_memo_old);
        for (uint32_t k = 0; k < MEMO_CPUW; k++) memo_cpu_put(st, k, r.cpu_e[k]);
        memo_io_apply(*core, real_io, r.io_e);
        memo_io(*core, now_io);
        if (!memo_cpu_eq(st, r.cpu_e)) memo_die(r, "the registers put back do not match the key", 0, 0);
        if (memcmp(now_io, r.io_e, sizeof now_io)) memo_die(r, "the I/O registers put back do not match the key", 0, 0);
        if (!memo_loads_eq(r)) memo_die(r, "the memory put back does not match the key (something outside the record's stores changed what it loads)", 0, 0);
        uint32_t insns = st->insns;
        memo_commit(core, st, r, m.s.t0, now_io);
        st->insns = insns;
        memo_cpu(st, now_cpu);
        memo_io(*core, now_io);
        for (uint32_t k = 0; k < MEMO_CPUW; k++) if (now_cpu[k] != real_cpu[k]) memo_die(r, "register after application", k, now_cpu[k]);
        for (uint32_t k = 0; k < MEMO_IOW; k++) if (now_io[k] != real_io[k]) memo_die(r, "I/O register after application", k, now_io[k]);
        if (st->c != real_c || i.cycles != real_c) memo_die(r, "time after application", st->c, real_c);
        memo_peek(r, g_memo_old);
        for (uint32_t k = 0; k < nw; k++) if (g_memo_old[k] != g_memo_real[k]) memo_die(r, "memory after application", k, g_memo_old[k]);
        if (i.halted != 1 || *st->noods_cpsr != st->cpsr) memo_die(r, "halt / CPSR mirror after application", i.halted, st->cpsr);
        /* 4 (every nds_memo_full-th check): nothing else in main RAM or the DTCM changed across the response */
        if (m.s.full) {
            const uint8_t *lo[2] = { core->memory.ram, core->memory.dataTcm }, *old[2] = { g_memo_ram, g_memo_dtcm };
            size_t len[2] = { sizeof core->memory.ram, sizeof core->memory.dataTcm };
            for (int z = 0; z < 2; z++)
                for (size_t o = 0; o < len[z]; o += 4) {
                    if (!memcmp(lo[z] + o, old[z] + o, 4)) continue;
                    const uint32_t *p = (const uint32_t *) (const void *) (lo[z] + o);
                    bool in = false;
                    for (uint32_t k = r.n_r; k < nall && !in; k++) in = p >= r.hp[k] && p < r.hp[k] + (r.cnt[k] ? r.cnt[k] : 1);
                    if (!in) memo_die(r, z ? "a DTCM word outside the record's stores changed" : "a main RAM word outside the record's stores changed", (uint32_t) o, *p);
                }
        }
    }
#endif

    /* the ARM9_INTERRUPT event while the path is on, the ARM9 halted or its response being recorded: 1 = the
     * interrupt was taken here */
    static __attribute__((noinline)) int memo_irq(Core *core)
    {
        Memo &m = g_memo;
        interp_ctx_t *x = ctx(core);
        interp_cpu_t *st = &x->cpu[0];
        Interpreter &i = core->interpreter[0];
        if (__builtin_expect(st->memo_rec, 0)) { memo_end(st, MA_IRQ); return 0; }   /* a second interrupt inside a recorded response */
        /* taken (BlkGlue::interrupt's test), from halt and nothing else holding the ARM9 */
        MemoRec *tok = m.tok;
        m.tok = 0;
        if (i.halted != 1 || !i.ime || !(i.ie & i.irf) || (st->cpsr & 0x80)) return 0;
        m.stat.triggers++;
        if (tok && memo_tok_ok(core, st, *tok, core->globalCycles)) {
            MemoRec &r = *tok;
            r.hits++;
            r.stamp = m.stat.triggers;
            m.stat.tokens++;
#ifndef __arm__
            if (nds_memo == 2) { memo_tok_check(core, st, r); memo_begin(core, st, core->globalCycles, &r); return 1; }
#endif
            memo_tok_commit(core, st, r, core->globalCycles);
            m.stat.replays++;
            return 1;
        }
        if (!core->interpreter[1].halted) { m.stat.rej_arm7++; return 0; }
        /* what a response depends on besides its key: the HLE BIOS takes the interrupt and is in no IntrWait, DS mode,
         * no store log, no lockstep shadow, no heat count (and geometry batched, for a record that writes IE: memo_try) */
        if (!i.bios || !core->cp15.exceptionAddr || i.bios->shouldCheck() || st->bank == 0x11 ||
            core->gbaMode || core->dsiMode || x->lockstep_log || core->memory.blkLog || !jit_memo_ok(st)) { m.stat.rej_state++; return 0; }
        uint32_t t0 = core->globalCycles, io[MEMO_IOW], eq = 0, ne = 0;
        bool have_io = false, rec_ok = true;
        for (uint32_t k = 0; k < MEMO_NREC; k++) {
            uint32_t ri = m.order[k];
            MemoRec &r = m.rec[ri];
            if (!memo_live(r, st)) continue;
            uint32_t id = 1u << r.cpu_id;   /* (the registers compared once per key) */
            if (ne & id) continue;
            if (!(eq & id)) {
                if (!memo_cpu_eq(st, r.cpu_e)) { ne |= id; continue; }
                eq |= id;
            }
            if (!have_io) { memo_io(*core, io); have_io = true; }
            int why = memo_try(core, st, r, t0, io);
            if (!why) {
                for (; k > 0; k--) m.order[k] = m.order[k - 1];
                m.order[0] = (uint8_t) ri;
                r.hits++;
                r.fails = 0;
                r.stamp = m.stat.triggers;
                m.miss = 0;
#ifndef __arm__
                if (nds_memo == 2) return 1;
#endif
                m.stat.replays++;
                return 1;
            }
            m.stat.rej[why]++;
            if (why == RJ_WINDOW) rec_ok = false;   /* this response has its record: no second one */
            else if (++r.fails >= MEMO_DROP) { r.gen = 0; m.stat.dropped++; }
            if (why == RJ_TLB) rec_ok = false;
        }
        if (!have_io) m.stat.miss++;
        if (!rec_ok) return 0;
        if (m.cool) { m.cool--; m.stat.rej_cool++; return 0; }
        if (!memo_limit(core, t0)) { m.stat.rej[RJ_WINDOW]++; return 0; }
        memo_begin(core, st, t0, 0);
        return 1;
    }
    /* the ARM9_INTERRUPT task while the path is on. What it replaced is Interpreter::interrupt of the ARM9, which
     * with the block CPU attached is blk_on_interrupt(core, 0) and nothing else (interpreter.cpp): called directly.
     * On PC this is also the running replay hook. The ARM driver uses irq_fast for it. */
    static void memo_task(void *o, int)
    {
        Core *core = (Core *) o;
#ifndef __arm__
        auto &i = core->interpreter[0];
        auto *st = &ctx(core)->cpu[0];
        if (!i.halted && !st->memo_rec && i.ime && (i.ie & i.irf) == BIT(1) && !(st->cpsr & 0x80) &&
            running_irq(core, st)) return;
#endif
        if (__builtin_expect(core->interpreter[0].halted != 1, 1) && !ctx(core)->cpu[0].memo_rec) { blk_on_interrupt(core, 0); return; }
        if (!memo_irq(core)) blk_on_interrupt(core, 0);
    }
    static void memo_attach(Core *core)
    {
        Memo &m = g_memo;
        interp_ctx_t *x = ctx(core);
        if (m.core || !nds_memo || !x->jit || !x->slices || core->gbaMode || core->dsiMode) return;
        memset(m.rec, 0, sizeof m.rec);
        for (uint32_t k = 0; k < MEMO_NREC; k++) m.order[k] = (uint8_t) k;
        g_run_irq.gen = g_run_irq.cool = g_run_irq.miss = 0;
        m.cool = m.miss = 0;
        m.tok = 0;
        m.last = 0;
        m.s.verify = 0;
        m.core = core;
        if ((nds_memo_x & 2) && nds_memo == 1 && !nds_memo_cut) g_run_irq.owner = core;
        m.orig = core->tasks[ARM9_INTERRUPT];
        core->tasks[ARM9_INTERRUPT].fn = memo_task;
        core->tasks[ARM9_INTERRUPT].obj = core;
        core->tasks[ARM9_INTERRUPT].arg = 0;
    }
    /* a state load, a reset, a detach: nothing recorded survives, a recording in progress is given up */
    static void memo_reset(Core *core, bool detach)
    {
        Memo &m = g_memo;
        if (m.core != core) return;
        interp_cpu_t *st = &ctx(core)->cpu[0];
        if (st->memo_rec) memo_end(st, MA_RESET);
        for (uint32_t k = 0; k < MEMO_NREC; k++) m.rec[k].gen = 0;
        g_run_irq.gen = g_run_irq.cool = g_run_irq.miss = 0;
        m.cool = m.miss = 0;
        m.tok = 0;
        m.last = 0;
        memo_code_changed();
        if (detach) {
            core->tasks[ARM9_INTERRUPT] = m.orig;
            g_run_irq.owner = 0;
            m.core = 0;
        }
    }

#elif IRQ_MEMO_PART == 3
extern "C" void memo_access(interp_cpu_t *st, uint32_t a, int size, uint32_t v, int w) { BlkGlue::memo_on_access(st, a, size, v, w); }
/* before an instruction of a recorded response: the rules it must keep (0 = given up). The instruction is the record
 * the interpreter runs next (st->resume, else the block at next_pc as interp_resume finds it). */
extern "C" int memo_step(interp_cpu_t *st)
{
    Memo &m = g_memo;
    int why = m.s.fail;
    if (!why && st->c - m.s.t0 > m.s.lim) why = MA_LONG;
    if (!why && (nds_memo_gen != m.s.gen || *st->epoch != m.s.epoch)) why = MA_GEN;
    if (!why && st->snap_n) why = MA_INSN;
    if (!why) {
        uint32_t pc = st->next_pc, th = (st->cpsr >> 5) & 1;
        const interp_rec_t *r = !st->refetch ? st->resume : 0;
        if (!r) {
            interp_blk_t *b = interp_jit_find(st, pc, th);
            if (b) r = b->rec;
        }
        bool tmp = r && r >= st->tmp && r < st->tmp + 4;   /* an uncached instruction's record (interp_uncached) */
        if (pc == 0xFFFF0000u && !th) {
            /* the HLE BIOS's return word (interp_g_finish_hle_irq): a block of the BIOS's page, or uncached */
            m.s.nhle++;
            if (!r || tmp) { m.s.nbios++; r = 0; }
        } else if (!r || tmp || pc >= 0x10000000u) why = MA_INSN;   /* uncached code; code above the maps */
        else {
            uint32_t op = r->op == OP_COND || r->op == OP_SETPC ? r->op2 : r->op, k = r->kind;
            if (op == OP_END) { }
            else if (op == OP_WEIRD || op == OP_RESERVED || op == OP_S_RESERVED || op == OP_SWI || op == OP_S_SWI || op == OP_MRC ||
                     k == AK_SWI || k == AK_MRC || k == AK_COP || k == AK_BKPT || k == AK_UNDEF) why = MA_INSN;
            else if (op == OP_MCR || k == AK_MCR) {
                uint32_t w = r->word, cn = (w >> 16) & 15, cm = w & 15, cp = (w >> 5) & 7;   /* (interp_g_cp15_write's fields) */
                if (cn == 7 && ((cm == 0 && cp == 4) || (cm == 8 && cp == 2))) m.s.halt_ok = 1;   /* wait for interrupt */
                else if (!interp_mcr_keeps_slice(w)) why = MA_INSN;                                /* (c7's others do nothing) */
            }
        }
        if (!why && g_run_irq.s.active && !BlkGlue::running_step(st, r, m.s.nhle != 0)) why = MA_INSN;
    }
    if (why) { BlkGlue::memo_end(st, why); return 0; }
    return 1;
}
extern "C" void memo_stepped(interp_cpu_t *st)
{
    if (g_run_irq.s.active) {
        if (g_memo.s.nhle) BlkGlue::running_finish(st);
        else if (BlkGlue::I(st).halted) BlkGlue::running_abort(st);
        return;
    }
    if (st->memo_rec && BlkGlue::I(st).halted) BlkGlue::memo_finish(st);
}
extern "C" uint32_t memo_stat(int k)
{
    const MemoStat &s = g_memo.stat;
    switch (k) {
    case 0: return s.triggers;
    case 1: return s.replays;
    case 2: return s.records;
    case 3: return s.aborts;
    case 4: return s.checks;
    case 5: return s.rej_arm7;
    case 6: return s.rej_state;
    case 7: return s.rej_cool;
    case 8: return s.miss;
    case 9: return s.dropped;
    default:
        if (k >= 10 && k < 10 + RJ_COUNT) return s.rej[k - 10];
        if (k >= 20 && k < 20 + MA_COUNT) return s.why[k - 20];
        if (k == 40) return s.remaps;
        if (k == 41) return s.tokens;
        if (k == 42) return g_run_irq.hits;
        return 0;
    }
}
extern "C" void memo_stats_print(void)
{
    if (g_run_irq.hits) fprintf(stderr, "jit: running HBlank replays %u\n", g_run_irq.hits);
    const MemoStat &s = g_memo.stat;
    fprintf(stderr, "jit: memo %s from-halt %u replays %u in-a-row %u records %u checks %u not-tried: arm7 %u state %u backoff %u no-record %u; "
            "not-applied: io %u window %u memory %u tlb %u; remaps %u dropped %u; recordings given up %u (",
            nds_memo == 2 ? "self-check" : nds_memo ? "on" : "off", s.triggers, s.replays, s.tokens, s.records, s.checks, s.rej_arm7,
            s.rej_state, s.rej_cool, s.miss, s.rej[RJ_IO], s.rej[RJ_WINDOW], s.rej[RJ_MEM], s.rej[RJ_TLB], s.remaps, s.dropped, s.aborts);
    for (int k = 1, any = 0; k < MA_COUNT; k++) if (s.why[k]) { fprintf(stderr, "%s%s %u", any ? ", " : "", memo_why[k], s.why[k]); any = 1; }
    fprintf(stderr, ")\n");
}
#endif
