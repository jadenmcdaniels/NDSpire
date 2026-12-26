/* Replaying a short HBlank handler on a running ARM9. Included by irq_memo_glue.h.
 *
 * A key containing the interrupted PC and every live register almost never repeats.
 * Instead, during a real recording, prove the handler is independent of those inputs.
 * Every register is either still its original value or a function only of the key
 * (known). Original values can only be pushed to a private DTCM stack and popped
 * back to their register. IRQ sp is in the key, IRQ lr is the HLE return address.
 * NZCV are unknown until overwritten together. No access to SPSR, no mode switch
 * or exception, and every conditional branch needs known flags. Thus memory addresses,
 * the instructions executed and their cycle charges are the same for every match.
 * A failed proof simply hands the machine back to the ordinary dispatcher.
 */
#if IRQ_MEMO_PART == 1
enum { RUN_STACK = 32 };
struct RunningIrq {
    struct Word { const uint32_t *ptr; uint32_t value; };
    Core *owner;
    uint32_t gen, cycles, ie, irf;
    uint32_t *stack;
    const Word *end, *saved;
    uint32_t hits, miss, cool, insns;
    Word check[40 + RUN_STACK];
    struct {
        uint32_t known, sp, depth, peak, address, count;
        int8_t source[RUN_STACK];
        bool active, flags, store;
    } s;
};
static RunningIrq g_run_irq;
static MemoRec g_run_irq_rec;   /* EXP-0116: ~2.1 KB recording-only scratch kept out of hot SRAM */
#else
    static bool running_stack(bool store, uint32_t list)
    {
        auto &s = g_run_irq.s;
        unsigned n = (unsigned) __builtin_popcount(list);
        if ((list & BIT(13)) || !n) return false;
        if (store) {
            if (s.depth + n > RUN_STACK || (list & BIT(15))) return false;
            s.depth += n;
            if (s.depth > s.peak) s.peak = s.depth;
        } else if (s.depth < 6 + n) return false;   // leave the BIOS frame untouched
        s.address = s.sp - 4 * s.depth;
        s.store = store;
        s.count = n;
        uint32_t k = s.depth;
        for (; list; list &= list - 1) {
            unsigned i = (unsigned) __builtin_ctz(list);
            int8_t &v = s.source[--k];
            if (store) v = (s.known & BIT(i)) ? -1 : (int8_t) i;
            else if (v < 0) s.known |= BIT(i);
            else if ((unsigned) v != i) return false;
            else s.known &= ~BIT(i);
        }
        if (!store) s.depth -= n;
        return true;
    }

    static bool running_access(uint32_t a, int size, uint32_t v, bool w)
    {
        auto &s = g_run_irq.s;
        if (s.count) {
            if (w != s.store || size != 4 || a != s.address) return false;
            s.count--;
            s.address += 4;
            return true;
        }
        if (w) return a == 0x04000214 && size == 4 && v == BIT(1);
        if ((a >> 24) == 4) return size == 4 && (a == 0x04000208 || a == 0x04000210 || a == 0x04000214);
        // No other access may observe a symbolic save. The DTCM window is exactly 16 KiB.
        return s.sp - (a & ~3u) - 1 >= 4 * RUN_STACK;
    }

    static bool running_step(interp_cpu_t *st, const interp_rec_t *r, bool bios)
    {
        auto &s = g_run_irq.s;
        if (s.count || st->r[13] != s.sp - 4 * s.depth || st->bank != 0x12) return false;
        if (bios) {
            if (s.depth != 6 || (s.known & 0xFF0u)) return false;
            s.address = st->r[13];
            s.store = false;
            s.count = 6;
            return true;
        }
        // An END follows its link without consuming an instruction (interp_run.h).
        if (r->op == OP_END) {
            if (r->pc != st->next_pc) return false;
            interp_blk_t *b = interp_jit_find(st, r->pc, (st->cpsr >> 5) & 1);
            if (!b || !b->count) return false;
            r = b->rec;
        }
        unsigned op = r->op;
        if (op == OP_COND || op == OP_SETPC) {
            // Only branches can be predicated. They change no data-flow facts.
            if (op == OP_COND && (!s.flags || (r->op2 != OP_B && r->op2 != OP_S_B))) return false;
            op = r->op2;
        }
        unsigned dst = 0, src = 0;
        if (op >= OP_ALU && op < OP_LDST) {
            unsigned alu = (op - OP_ALU) >> 3, kind = (op - OP_ALU) & 3;
            if (alu >= 5 && alu <= 7) return false;    // ADC, SBC, RSC
            if (alu != 13 && alu != 15) src |= BIT(r->rn);
            if (kind) src |= BIT(r->rm);
            if (kind == 3) src |= BIT(r->rs);
            if (kind == 2 && r->sub == 6) return false; // RRX
            if (alu < 8 || alu > 11) dst = BIT(r->rd);
            if (((op - OP_ALU) & 4) && ((alu >= 2 && alu <= 4) || alu == 10 || alu == 11)) s.flags = true;
        } else if (op == OP_LDST || op == OP_LDST + 1 || op == OP_HALF) {
            src = BIT(r->rn);
            if (op == OP_LDST + 1) {
                if (r->sub == 6) return false;
                src |= BIT(r->rm);
            }
            dst = BIT(r->rd);
        } else if (op == OP_LDST + 6) {                // STR offset, always checked by running_access
            src = BIT(r->rn) | BIT(r->rd);
        } else if (op == OP_LDM || op == OP_S_LDM || op == OP_LDM_PC || op == OP_S_LDM_PC) {
            if (r->rn == 13 && r->sub == 5) return running_stack(false, r->imm);
            if (r->sub != 1 || !r->imm || (r->imm & BIT(15))) return false;
            src = BIT(r->rn);
            dst = r->imm;
        } else if (op == OP_STM) {
            return r->rn == 13 && r->sub == 6 && running_stack(true, r->imm);
        } else if (op == OP_LD_PC || op == OP_S_LD_PC) {
            // LDR pc,[sp],#4
            return (r->word & 0x0FFFFFFFu) == 0x049DF004u && running_stack(false, BIT(15));
        } else if (op == OP_CLZ) {
            src = BIT(r->rm);
            dst = BIT(r->rd);
        } else if (op == OP_BX || op == OP_S_BX || op == OP_BLX_REG || op == OP_S_BLX_REG) {
            src = BIT(r->rm);
            if (op == OP_BLX_REG || op == OP_S_BLX_REG) dst = BIT(14);
        } else if (op != OP_B && op != OP_S_B) return false;
        if ((src & (BIT(15) | BIT(16))) && !(r->flags & IPF_PC)) return false;
        if ((src & ~s.known) || (dst & (BIT(13) | BIT(15)))) return false;
        s.known |= dst;
        return true;
    }

    static void running_abort(interp_cpu_t *st)
    {
        RunningIrq &a = g_run_irq;
        jit_memo_mode(st, 0);
        a.s.active = false;
        if (a.miss < 12) a.miss++;
        a.cool = (1u << a.miss) - 1;
    }

    static void running_finish(interp_cpu_t *st)
    {
        RunningIrq &a = g_run_irq;
        MemoRec &r = g_run_irq_rec;
        Memo &m = g_memo;
        Core &core = C(st);
        Interpreter &i = I(st);
        a.gen = 0;
        if (m.s.fail || a.s.count || !st->hit || st->snap_n || st->shorten || i.halted ||
            st->st.snapshots != m.s.snap0 || st->st.uncached - m.s.unc0 != m.s.nbios ||
            st->next_pc != m.s.cpu_e[16] || st->cpsr != m.s.cpu_e[15] || i.irf != (m.s.io_e[3] & ~BIT(1)) ||
            st->c - m.s.t0 > m.s.lim || nds_memo_gen != m.s.gen || *st->epoch != m.s.epoch ||
            memo_build(st, r) || r.n_w != 1 || r.cnt[r.n_r] != a.s.peak ||
            r.addr[r.n_r] != a.s.sp - 4 * a.s.peak || r.pgw) {
            running_abort(st);
            return;
        }
        // Compact ordered guard list. TLB and DTCM checks precede *all* cached
        // memory pointers. The TLB allocation and dataTcm live until detach.
        unsigned n = 0;
        auto check = [&](const uint32_t *p, uint32_t value) {
            a.check[n++] = {p, value};
        };
        if (r.n_pg + r.o_w + 6 + a.s.peak > sizeof a.check / sizeof a.check[0]) {
            running_abort(st);
            return;
        }
        check(st->epoch, m.s.epoch);
        check(&st->irq[0], a.s.sp);
        check(&st->dtcm_base, r.win[0]);
        check(&st->dtcm_rlen, r.win[1]);
        check(&st->dtcm_wlen, r.win[2]);
        check(&core.cp15.dtcmAddr, r.vaddr - 0x3FFC);
        for (unsigned k = 0; k < r.n_pg; k++) check(&st->tlb[r.pg[k]], r.pe[k]);
        const uint32_t *b = r.body;
        for (unsigned k = 0; k < r.n_r; k++) {
            // Compare a whole mapped word even on partial loads. No data read
            // overlaps a stack store, so untouched bytes can only add a miss.
            if (!r.cnt[k]) { check(r.hp[k], *r.hp[k]); b += 2; }
            else for (unsigned j = 0; j < r.cnt[k]; j++) check(r.hp[k] + j, *b++);
        }
        a.end = a.check + n;
        a.stack = r.hp[r.n_r];
        for (unsigned k = 0; k < a.s.peak - 6; k++) {
            int reg = a.s.source[a.s.peak - 1 - k];
            auto &w = a.check[n++];
            w.value = r.body[r.o_w + k];
            w.ptr = reg < 0 ? &w.value : &st->r[reg];
        }
        a.saved = a.check + n;
        a.ie = r.io_e[1];
        a.irf = r.io_e[3];
        a.gen = m.s.gen;
        a.cycles = r.c_end;
        a.insns = r.insns + m.s.nhle;
        a.s.active = false;
        jit_memo_mode(st, 0);
    }

    static __attribute__((noinline)) bool running_miss(Core *core, interp_cpu_t *st, uint32_t t, uint32_t room)
    {
        RunningIrq &a = g_run_irq;
        if (a.cool) { a.cool--; return false; }
        uint32_t sp = st->irq[0], off = sp - st->dtcm_base;
        if ((st->dtcm_base >> 24) == 4 || room <= 16 || (sp & 3) || off < 4 * RUN_STACK || off > 0x4000 ||
            st->dtcm_wlen != 0x4000 || st->dtcm_rlen != 0x4000) return false;
        if (a.miss < 12) a.miss++; // back off if a successful recording never hits
        a.cool = (1u << a.miss) - 1;
        a.s = {};
        a.s.active = true;
        a.s.sp = sp;
        a.s.depth = a.s.peak = a.s.count = 6;
        a.s.address = sp - 24;
        a.s.store = true;
        a.s.known = BIT(13) | BIT(14) | BIT(15) | BIT(16);
        g_memo.tok = 0;
        memo_begin(core, st, t, 0);
        g_memo.s.lim = std::min(room - 1, 512u);
        return true;
    }

    // Called from the IRQ event itself, never a chained entry. runMode 1 starts the
    // next ARM9 slice at max(globalCycles, cycles). The IRQ return ends that slice.
    static __attribute__((always_inline)) bool running_irq(Core *core, interp_cpu_t *st)
    {
        RunningIrq &a = g_run_irq;
        Interpreter &i = core->interpreter[0];
        // A prior task in this batch may have requested a driver exit (e.g. endFrame).
        // In that case the frontend can see the IRQ entry before its handler runs.
        if (a.owner != core || !core->running.load() ||
            core->runMode != 1 || !core->interpreter[1].halted || st->bank != 0x1F || (st->cpsr & 31) != 0x1F ||
            !i.bios || !core->cp15.exceptionAddr || i.bios->shouldCheck() || st->refetch || st->snap_n ||
            core->gbaMode || core->dsiMode || st->ctx->lockstep_log || core->memory.blkLog || !jit_memo_ok(st) ||
            i.irf >> 32 || i.ie >> 32 || (st->next_pc & ((st->cpsr & 32) ? 1 : 3))) return false;
        uint32_t t = std::max(core->globalCycles, i.cycles);
        if (core->events.size() < 2 || core->events[1].cycles <= t) return false;
        uint32_t room = core->events[1].cycles - t;
        if (a.gen != nds_memo_gen || i.ie != a.ie || i.irf != a.irf || i.ime != 1)
            return running_miss(core, st, t, room);
        if (room <= a.cycles) return false;
        const auto *c = a.check;
        for (; c != a.end; ++c)
            if (*c->ptr != c->value) return running_miss(core, st, t, room);
        // Recreate every saved word, even though the handler has already popped it.
        uint32_t *p = a.stack;
        for (; c != a.saved; ++c) *p++ = *c->ptr;
        p[0] = st->r[0]; p[1] = st->r[1]; p[2] = st->r[2]; p[3] = st->r[3];
        p[4] = st->r[12]; p[5] = st->next_pc + 4;
        st->irq[1] = st->next_pc + 4;
        st->spsr_irq = st->cpsr;
        st->usr[13] = st->r[13];
        st->usr[14] = st->r[14];
        st->resume = 0;
        st->jumped = 1;
        i.irf &= ~uint64_t(BIT(1));
        st->c = i.cycles = t + a.cycles;
#ifdef IP_COUNT_INSNS
        st->insns += a.insns;
#endif
        a.miss = 0;
        a.hits++;
        return true;
    }
#endif
