/* M3a block interpreter run loop, included by interp.c twice: IP_ARM7 = 0 (interp_run9) and 1 (interp_run7). Every handler
 * follows a NooDS handler (src/noods/core/arm/interpreter_*.cpp): same results, flags, memory access order and
 * cycle returns. Records come from interp_decode_one. The loop runs instructions while the next start time is below
 * lim; a slow path (I/O, code write, SWI, MSR, CP15, mode change) sets lim = 0 so the driver looks again. */

#ifndef INTERP_RUN_HELPERS
#define INTERP_RUN_HELPERS
#ifdef IP_STATS
static void interp_stat_rec(interp_cpu_t *st, const interp_rec_t *x)
{
    st->st.kind[x->kind]++;
    for (uint32_t m = x->regs; m; m &= m - 1) st->st.reg_uses[x->thumb][__builtin_ctz(m)]++;
    st->st.thumb_insns += x->thumb;
}
static void interp_stat_mem(interp_cpu_t *st, uint32_t a, const uint8_t *p, int store)
{
    uint32_t reg = a >> 24 > 15 ? 15 : a >> 24;
    if (p && p >= st->dtcm_lo && p < st->dtcm_hi) reg = 16;
    st->st.mem_region[store][reg]++;
    if (store) st->st.stores++; else st->st.loads++;
}
#endif

static inline uint32_t interp_ror32(uint32_t v, uint32_t s) { s &= 31; return s ? (v >> s) | (v << (32 - s)) : v; }

/* shift by immediate, types as decoded: 0 LSL# 1 LSR# 2 ASR# 3 ROR# (amount 1-31), 4 LSR#32 5 ASR#32 6 RRX 7 none */
static inline uint32_t interp_shi(uint32_t v, uint32_t type, uint32_t amt, uint32_t cpsr)
{
    switch (type) {
    case 0: return v << amt;
    case 1: return v >> amt;
    case 2: return (uint32_t) ((int32_t) v >> amt);
    case 3: return (v >> amt) | (v << (32 - amt));
    case 4: return 0;
    case 5: return (uint32_t) ((int32_t) v >> 31);
    case 6: return ((cpsr & CF) << 2) | (v >> 1);
    default: return v;
    }
}
/* the S forms (lliS..rriS): also the shifter carry */
static inline uint32_t interp_shi_c(uint32_t v, uint32_t type, uint32_t amt, uint32_t *cpsr)
{
    uint32_t c;
    switch (type) {
    case 0: c = (v >> (32 - amt)) & 1; v <<= amt; break;
    case 1: c = (v >> (amt - 1)) & 1; v >>= amt; break;
    case 2: c = (v >> (amt - 1)) & 1; v = (uint32_t) ((int32_t) v >> amt); break;
    case 3: c = (v >> (amt - 1)) & 1; v = (v >> amt) | (v << (32 - amt)); break;
    case 4: c = v >> 31; v = 0; break;
    case 5: c = v >> 31; v = (uint32_t) ((int32_t) v >> 31); break;
    case 6: c = v & 1; v = ((*cpsr & CF) << 2) | (v >> 1); break;
    default: return v;
    }
    *cpsr = (*cpsr & ~CF) | (c << 29);
    return v;
}
/* shift by register (llr..rrr): s = Rs & 0xFF */
static inline uint32_t interp_shr(uint32_t v, uint32_t type, uint32_t s)
{
    switch (type) {
    case 0: return s < 32 ? v << s : 0;
    case 1: return s < 32 ? v >> s : 0;
    case 2: return (uint32_t) ((int32_t) v >> (s < 32 ? s : 31));
    default: return interp_ror32(v, s);
    }
}
static inline uint32_t interp_shr_c(uint32_t v, uint32_t type, uint32_t s, uint32_t *cpsr)
{
    if (s == 0) return v;
    uint32_t c;
    switch (type) {
    case 0: c = s <= 32 ? (v >> (32 - s)) & 1 : 0; if (s == 32) c = v & 1; v = s < 32 ? v << s : 0; break;
    case 1: c = s <= 32 ? (v >> (s - 1)) & 1 : 0; v = s < 32 ? v >> s : 0; break;
    case 2: c = (v >> (s <= 32 ? s - 1 : 31)) & 1; v = (uint32_t) ((int32_t) v >> (s < 32 ? s : 31)); break;
    default: c = (v >> ((s - 1) & 31)) & 1; v = interp_ror32(v, s); break;
    }
    *cpsr = (*cpsr & ~CF) | (c << 29);
    return v;
}
static inline int32_t interp_clampq(int64_t v, uint32_t *cpsr)
{
    if (v > 0x7FFFFFFFLL) { *cpsr |= 1u << 27; return 0x7FFFFFFF; }
    if (v < -0x80000000LL) { *cpsr |= 1u << 27; return (int32_t) 0x80000000u; }
    return (int32_t) v;
}
static inline uint32_t interp_mul_m(int32_t v)   /* ARM7 multiply timing m (alu.cpp mul: 1-4 significant bytes) */
{
    if (v >= -0x100 && v < 0x100) return 1;
    if (v >= -0x10000 && v < 0x10000) return 2;
    if (v >= -0x1000000 && v < 0x1000000) return 3;
    return 4;
}
/* user-bank view of register i (registers[16 + i] = &registersUsr[i], interpreter.cpp:24-25) */
static inline uint32_t *interp_ureg(interp_cpu_t *st, uint32_t i)
{
    if (i < 8 || i == 15 || st->bank == 0x10 || st->bank == 0x1F) return &st->r[i];
    if (st->bank == 0x11 || i >= 13) return &st->usr[i];
    return &st->r[i];
}
/* data processing with every operand form, for the rare Rd = PC case: res and (S) flags as NooDS */
static uint32_t interp_alu_generic(const interp_rec_t *x, const uint32_t *R, uint32_t *cpsr)
{
    uint32_t w = x->word, op = (w >> 21) & 15, s = (w >> 20) & 1;
    int logical = op <= 1 || op == 8 || op == 9 || op >= 12;
    uint32_t pc = interp_pcv(x), b;
    uint32_t rn = (w >> 16) & 15, rm = w & 15;
    uint32_t a;
    if (w & (1u << 25)) {
        uint32_t v = w & 0xFF, rot = (w >> 7) & 0x1E;
        b = interp_ror32(v, rot);
        if (s && logical && rot) *cpsr = (*cpsr & ~CF) | ((b >> 31) << 29);
        a = rn == 15 ? pc : R[rn];
    } else if (w & 0x10) {
        uint32_t vm = rm == 15 ? pc + 4 : R[rm], sa = R[(w >> 8) & 15] & 0xFF;
        if ((w >> 8 & 15) == 15) sa = pc & 0xFF;
        b = s && logical ? interp_shr_c(vm, (w >> 5) & 3, sa, cpsr) : interp_shr(vm, (w >> 5) & 3, sa);
        a = rn == 15 ? pc + 4 : R[rn];
    } else {
        uint32_t vm = rm == 15 ? pc : R[rm], type = (w >> 5) & 3, amt = (w >> 7) & 31;
        uint32_t t = amt ? type : (type == 0 ? 7 : 4 + type - 1);
        b = s && logical ? interp_shi_c(vm, t, amt, cpsr) : interp_shi(vm, t, amt, *cpsr);
        a = rn == 15 ? pc : R[rn];
    }
    uint32_t c = (*cpsr >> 29) & 1, r = 0, C = 0, V = 0;
    switch (op) {
    case 0: case 8: r = a & b; break;
    case 1: case 9: r = a ^ b; break;
    case 2: case 10: r = a - b; C = a >= r; V = ((b ^ a) & ~(r ^ b)) >> 31; break;
    case 3: r = b - a; C = b >= r; V = ((a ^ b) & ~(r ^ a)) >> 31; break;
    case 4: case 11: r = a + b; C = a > r; V = (~(b ^ a) & (r ^ b)) >> 31; break;
    case 5: r = a + b + c; C = a > r || (b == 0xFFFFFFFFu && c); V = (~(b ^ a) & (r ^ b)) >> 31; break;
    case 6: r = a - b - 1 + c; C = a >= r && (b != 0xFFFFFFFFu || c); V = ((b ^ a) & ~(r ^ b)) >> 31; break;
    case 7: r = b - a - 1 + c; C = b >= r && (a != 0xFFFFFFFFu || c); V = ((a ^ b) & ~(r ^ a)) >> 31; break;
    case 12: r = a | b; break;
    case 13: r = b; break;
    case 14: r = a & ~b; break;
    default: r = ~b; break;
    }
    if (s) {
        uint32_t nz = (r & 0x80000000u) | ((uint32_t) (r == 0) << 30);
        if (logical) *cpsr = (*cpsr & 0x3FFFFFFFu) | nz;
        else if (op == 7) *cpsr = (*cpsr & 0x3FFFFFFFu) | nz | C << 29 | V << 28;   /* rscs: C, V only set */
        else *cpsr = (*cpsr & 0x0FFFFFFFu) | nz | C << 29 | V << 28;
    }
    return r;
}
#endif

#ifndef IPL
#define IPCAT2(a, b) a##b
#define IPCAT(a, b) IPCAT2(a, b)
#define IPL(n) IPCAT(IP_PFX, n)
#endif

#if defined(IP_TABLE)
/* ---- one body's dispatch table, at interp_drive's function scope (stage 2 fix-up): the driver hands it to the CPU
 * state (st->tab), so DISPATCH reads its base from the state block's hot line instead of a literal pool next to
 * every handler (GCC 14 kept no register for it: ~290K literal loads a frame on MKDS, 25-31K of them D-cache misses
 * on lines of code, DEVNOTES "CPU track: stage 2 fix-up") */
#define ALU_E(o, s, k) &&IPL(alu_##o##_##s##_##k),
#define ALU_EK(o, s) ALU_E(o, s, 0) ALU_E(o, s, 1) ALU_E(o, s, 2) ALU_E(o, s, 3)
#define ALU_EO(o) ALU_EK(o, 0) ALU_EK(o, 1)
#define LS_E(ty, m, r) &&IPL(ls_##ty##_##m##_##r),
#define LS_EM(ty, m) LS_E(ty, m, 0) LS_E(ty, m, 1)
#define LS_ET(ty) LS_EM(ty, 0) LS_EM(ty, 1) LS_EM(ty, 2)
#define HF_E(ty, m, r) &&IPL(hf_##ty##_##m##_##r),
#define HF_EM(ty, m) HF_E(ty, m, 0) HF_E(ty, m, 1)
#define HF_ET(ty) HF_EM(ty, 0) HF_EM(ty, 1) HF_EM(ty, 2)
#define IP_LBL(n) &&IPL(op_##n),
#define IP_LBLS(n) &&IPCAT(IPL(op_##n), _S),
static const void *const IPL(L)[OP_COUNT] = {
    IP_SINGLE_OPS(IP_LBL)
    ALU_EO(0) ALU_EO(1) ALU_EO(2) ALU_EO(3) ALU_EO(4) ALU_EO(5) ALU_EO(6) ALU_EO(7)
    ALU_EO(8) ALU_EO(9) ALU_EO(10) ALU_EO(11) ALU_EO(12) ALU_EO(13) ALU_EO(14) ALU_EO(15)
    LS_ET(0) LS_ET(1) LS_ET(2) LS_ET(3)
    HF_ET(0) HF_ET(1) HF_ET(2) HF_ET(3)
    IP_SLICE_OPS(IP_LBLS)
};
#undef ALU_E
#undef ALU_EK
#undef ALU_EO
#undef LS_E
#undef LS_EM
#undef LS_ET
#undef HF_E
#undef HF_EM
#undef HF_ET
#undef IP_LBL
#undef IP_LBLS
#elif !defined(IP_HELPERS_ONLY)
/* ---- the body: one CPU's handlers. Included twice inside interp_drive (interp.c), IP_ARM7 0 with IP_PFX p9_ and 1
 * with p7_; the locals (st, R, TL, TB, cpsr, c, tl, t, ni, d, lim, rec) belong to interp_drive, which enters a body at
 * IPL(entry) with them loaded (IP_ENTER) and gets every batch end back at drv_after. */
{
#define SH IP_ARM7
#define ARM7 IP_ARM7


#define ISZ (rec->thumb ? 2u : 4u)
#define SYNC_OUT() do { st->cpsr = cpsr; *st->noods_cpsr = cpsr; *st->gcycles = c; st->next_pc = rec->pc + ISZ; } while (0)
#ifdef IP_STATS
#define DISPATCH() do { if (rec->op != OP_END) interp_stat_rec(st, rec); goto *st->tab[rec->op]; } while (0)
#define STAT(x) x
#else
#define DISPATCH() goto *st->tab[rec->op]
#define STAT(x)
#endif
#define ADVN(n) do { d = (uint32_t) (n) << SH; c += d; NI_INC(); if (c >= lim) goto IPL(out); } while (0)
#define NEXTN(n) do { uint32_t n_ = (n); rec++; ADVN(n_); DISPATCH(); } while (0)
#define NEXT() NEXTN(rec->cyc)
#define JUMP(tgt, th, n) do { uint32_t jn_ = (n), jt_ = (tgt), jh_ = (th); rec = interp_lookup(st, jt_, jh_); ADVN(jn_); DISPATCH(); } while (0)
/* direct target: the record caches the block */
#define JUMPD(tgt, th, n) do { uint32_t jn_ = (n), jt_ = (tgt), jh_ = (th); rec = interp_follow(st, rec, jt_, jh_); ADVN(jn_); DISPATCH(); } while (0)
#define CF_EXIT(n) do { d = (uint32_t) (n) << SH; c += d; NI_INC(); tl = c - d; goto IPL(out_cf); } while (0)
#ifdef NDS_LOCKSTEP
#define LOGW(a, sz, v) do { if (st->ctx->lockstep_log) interp_g_log_store(st, a, sz, v); } while (0)
#else
#define LOGW(a, sz, v) do { } while (0)
#endif
/* M3b: loads and stores through the TLB (interp.h). The fast path is the entry's bias + the address aligned down as
 * NooDS's read<T>/write<T> align it; a slow bit (or an unfilled entry) goes to Memory::read/write, which fills the
 * entry, and ends the batch (lim = 0) as every slow path does. (Ending it only after a side effect - a fallback or
 * a store into decoded code - measured worse: the run loop's code got longer by more than the batch exits it
 * saved, DEVNOTES "CPU track: M3b".) With IP_DTCM_INLINE the ARM9 first tries the DTCM window. */
#if defined(MEMO_PROBE) || (defined(CPUPROF_TRACE) && !defined(__arm__))
void memo_probe(interp_cpu_t *st, uint32_t a, int sz, uint32_t v, int w);
#define MPROBE(a, sz, v, w) memo_probe(st, a, sz, v, w)
#elif !IP_ARM7
/* dec05 memo (interp.h memo_access): the ARM9's accesses while its interrupt response is recorded */
#define MPROBE(a, sz, v, w) do { if (__builtin_expect(st->memo_rec, 0)) memo_access(st, a, sz, v, w); } while (0)
#else
#define MPROBE(a, sz, v, w) do { } while (0)
#endif
#if IP_ARM7
#define TLBE(a, e) do { uint32_t ti_ = (a) >> 14; e = ti_ < TLB7_ENTRIES ? TL[ti_] : (interp_tlbe_t) TLB_SLOW; } while (0)
#else
#define TLBE(a, e) (e = TL[(a) >> 14])
#endif
#define TLBH(e, a, T) ((T *) (TB + (uint32_t) (((e) & ~7u) + ((a) & ~(uint32_t) (sizeof(T) - 1)))))
#if defined(IP_DTCM_INLINE) && !IP_ARM7
#define DTCMH(a, T) ((T *) (st->dtcm_host + (((a) - st->dtcm_base) & (0x3FFFu & ~(uint32_t) (sizeof(T) - 1)))))
#define DTCM_R(T, a, out) if ((a) - st->dtcm_base < st->dtcm_rlen) out = *DTCMH(a, const T); else
#define DTCM_W(T, a, v) if ((a) - st->dtcm_base < st->dtcm_wlen) { LOGW(a, (int) sizeof(T), v); *DTCMH(a, T) = (T) (v); } else
#else
#define DTCM_R(T, a, out)
#define DTCM_W(T, a, v)
#endif
#define RDX(T, a, out) do { uint32_t ra_ = (a); interp_tlbe_t re_; STAT(interp_stat_mem(st, ra_, interp_host(st, ra_), 0);) \
        DTCM_R(T, ra_, out) { TLBE(ra_, re_); \
        if (!(re_ & TLB_RSLOW)) out = *TLBH(re_, ra_, const T); \
        else { SYNC_OUT(); out = interp_g_read(st, ra_, (int) sizeof(T)); lim = 0; } } MPROBE(ra_, (int) sizeof(T), (uint32_t) (out), 0); } while (0)
#define RD32(a, out) RDX(uint32_t, a, out)
#define RD16(a, out) RDX(uint16_t, a, out)
#define RD8(a, out)  RDX(uint8_t, a, out)
#define WRX(T, a, v) do { uint32_t wa_ = (a), wv_ = (uint32_t) (T) (v); interp_tlbe_t we_; STAT(interp_stat_mem(st, wa_, interp_host(st, wa_), 1);) MPROBE(wa_, (int) sizeof(T), wv_, 1); \
        DTCM_W(T, wa_, wv_) { TLBE(wa_, we_); \
        if (!(we_ & (sizeof(T) == 1 ? (TLB_WSLOW | TLB_NOBYTE) : TLB_WSLOW))) { LOGW(wa_, (int) sizeof(T), wv_); *TLBH(we_, wa_, T) = (T) wv_; } \
        else { SYNC_OUT(); interp_g_write(st, wa_, (int) sizeof(T), wv_); lim = 0; } } } while (0)
#define WR32(a, v) WRX(uint32_t, a, v)
#define WR16(a, v) WRX(uint16_t, a, v)
#define WR8(a, v)  WRX(uint8_t, a, v)

IPL(entry):
    STAT(st->st.batches++;)
    if (__builtin_expect(!st->refetch && !st->snap_n && st->resume != 0, 1)) rec = (interp_rec_t *) st->resume;
    else rec = interp_resume(st);
    DISPATCH();

    /* ---- prefixes, block end, no-ops ---- */
IPL(op_COND):
    if (!((st->cond_tab[rec->cond] >> (cpsr >> 28)) & 1)) {
#ifdef IP_STATS
        st->st.cond_failed++;
#endif
        NEXTN(1);
    }
    if (rec->flags & IPF_PC) { R[15] = interp_pcv(rec); R[16] = R[15] + 4; }
    goto *st->tab[rec->op2];
IPL(op_SETPC):
    R[15] = interp_pcv(rec); R[16] = R[15] + 4;
    goto *st->tab[rec->op2];
IPL(op_END):
    rec = interp_follow(st, rec, rec->pc, (cpsr >> 5) & 1);
    DISPATCH();
IPL(op_NOP):
    NEXT();
IPL(op_WEIRD):
    SYNC_OUT();
    interp_g_unhandled(st, rec, "unhandled NooDS form (writes r15 without a pipeline flush)");
    lim = 0;
    NEXTN(1);

    /* ---- data processing ---- */
#define OPERAND(K, SC) \
    uint32_t b_; \
    if (K == 0) { b_ = rec->imm; if ((SC) && rec->sub) cpsr = (cpsr & ~CF) | ((uint32_t) (rec->sub & 1) << 29); } \
    else if (K == 1) b_ = R[rec->rm]; \
    else if (K == 2) b_ = (SC) ? interp_shi_c(R[rec->rm], rec->sub, rec->rs, &cpsr) : interp_shi(R[rec->rm], rec->sub, rec->rs, cpsr); \
    else b_ = (SC) ? interp_shr_c(R[rec->rm], rec->sub, R[rec->rs] & 0xFF, &cpsr) : interp_shr(R[rec->rm], rec->sub, R[rec->rs] & 0xFF);
#define LOGICAL(o) ((o) <= 1 || (o) == 8 || (o) == 9 || (o) >= 12)
#define ALU_H(o, s, k) IPL(alu_##o##_##s##_##k): { \
        OPERAND(k, (s) && LOGICAL(o)) \
        uint32_t a_ = R[rec->rn], r_, cin_ = (cpsr >> 29) & 1; (void) cin_; \
        switch (o) { \
        case 0: case 8: r_ = a_ & b_; break; case 1: case 9: r_ = a_ ^ b_; break; \
        case 2: case 10: r_ = a_ - b_; break; case 3: r_ = b_ - a_; break; \
        case 4: case 11: r_ = a_ + b_; break; case 5: r_ = a_ + b_ + cin_; break; \
        case 6: r_ = a_ - b_ - 1 + cin_; break; case 7: r_ = b_ - a_ - 1 + cin_; break; \
        case 12: r_ = a_ | b_; break; case 13: r_ = b_; break; case 14: r_ = a_ & ~b_; break; default: r_ = ~b_; break; \
        } \
        if (!((o) >= 8 && (o) <= 11)) R[rec->rd] = r_; \
        if (s) { \
            uint32_t nz_ = (r_ & 0x80000000u) | ((uint32_t) (r_ == 0) << 30); \
            if (LOGICAL(o)) cpsr = (cpsr & 0x3FFFFFFFu) | nz_; \
            else { uint32_t C_, V_; \
                switch (o) { \
                case 2: case 10: C_ = a_ >= r_; V_ = ((b_ ^ a_) & ~(r_ ^ b_)) >> 31; break; \
                case 3: C_ = b_ >= r_; V_ = ((a_ ^ b_) & ~(r_ ^ a_)) >> 31; break; \
                case 4: case 11: C_ = a_ > r_; V_ = (~(b_ ^ a_) & (r_ ^ b_)) >> 31; break; \
                case 5: C_ = a_ > r_ || (b_ == 0xFFFFFFFFu && cin_); V_ = (~(b_ ^ a_) & (r_ ^ b_)) >> 31; break; \
                case 6: C_ = a_ >= r_ && (b_ != 0xFFFFFFFFu || cin_); V_ = ((b_ ^ a_) & ~(r_ ^ b_)) >> 31; break; \
                default: C_ = b_ >= r_ && (a_ != 0xFFFFFFFFu || cin_); V_ = ((a_ ^ b_) & ~(r_ ^ a_)) >> 31; break; \
                } \
                if ((o) == 7) cpsr = (cpsr & 0x3FFFFFFFu) | nz_ | C_ << 29 | V_ << 28; \
                else cpsr = (cpsr & 0x0FFFFFFFu) | nz_ | C_ << 29 | V_ << 28; } \
        } \
        NEXT(); }
#define ALU_HK(o, s) ALU_H(o, s, 0) ALU_H(o, s, 1) ALU_H(o, s, 2) ALU_H(o, s, 3)
#define ALU_HO(o) ALU_HK(o, 0) ALU_HK(o, 1)
    ALU_HO(0) ALU_HO(1) ALU_HO(2) ALU_HO(3) ALU_HO(4) ALU_HO(5) ALU_HO(6) ALU_HO(7)
    ALU_HO(8) ALU_HO(9) ALU_HO(10) ALU_HO(11) ALU_HO(12) ALU_HO(13) ALU_HO(14) ALU_HO(15)

IPL(op_NEG_T): {   /* negDpT: C = (result == 0), V cleared */
    uint32_t r_ = 0 - R[rec->rm];
    R[rec->rd] = r_;
    cpsr = (cpsr & 0x0FFFFFFFu) | (r_ & 0x80000000u) | ((uint32_t) (r_ == 0) << 30) | ((uint32_t) (r_ == 0) << 29);
    NEXT();
}

    /* ---- multiplies ---- */
IPL(op_MUL): {   /* mul mla muls mlas: Rd = bits 19-16, accumulate = bits 15-12 */
    uint32_t w = rec->word, rm = R[w & 15], rs = R[(w >> 8) & 15];
    uint32_t r_ = rm * rs + ((rec->sub & 1) ? R[(w >> 12) & 15] : 0);
    R[(w >> 16) & 15] = r_;
    if (rec->sub & 2) cpsr = (cpsr & 0x3FFFFFFFu) | (r_ & 0x80000000u) | ((uint32_t) (r_ == 0) << 30);
    if (ARM7) NEXTN(interp_mul_m((int32_t) rs) + 1 + (rec->sub & 1));
    NEXT();
}
IPL(op_MULL): {   /* umull umlal smull smlal (+S): RdLo = 15-12, RdHi = 19-16 */
    uint32_t w = rec->word, lo = (w >> 12) & 15, hi = (w >> 16) & 15, rm = R[w & 15], rs = R[(w >> 8) & 15];
    uint64_t r_;
    if (rec->sub & 1) r_ = (uint64_t) ((int64_t) (int32_t) rm * (int32_t) rs);
    else r_ = (uint64_t) rm * rs;
    if (rec->sub & 2) r_ += ((uint64_t) R[hi] << 32) | R[lo];
    R[lo] = (uint32_t) r_;
    R[hi] = (uint32_t) (r_ >> 32);
    if (rec->sub & 4) cpsr = (cpsr & 0x3FFFFFFFu) | (R[hi] & 0x80000000u) | ((uint32_t) (r_ == 0) << 30);
    /* ARM7: unsigned forms compare a uint32 with negative bounds, so m is always 4 (alu.cpp umull) */
    if (ARM7) NEXTN(((rec->sub & 1) ? interp_mul_m((int32_t) rs) : 4) + 2 + ((rec->sub >> 1) & 1));
    NEXT();
}
IPL(op_DSP): {   /* smulxy smulwy smlaxy smlawy smlalxy (ARM9) */
    uint32_t w = rec->word, k = rec->sub, rm = R[w & 15], rs = R[(w >> 8) & 15];
    uint32_t d = (w >> 16) & 15, a = (w >> 12) & 15;
    if (k < 4) {
        int32_t x = (int16_t) ((k & 2) ? rm >> 16 : rm), y = (int16_t) ((k & 1) ? rs >> 16 : rs);
        R[d] = (uint32_t) (x * y);
    } else if (k < 6) {
        int16_t y = (int16_t) ((k & 1) ? rs >> 16 : rs);
        R[d] = (uint32_t) (int32_t) (((int64_t) (int32_t) rm * y) >> 16);
    } else if (k < 10) {
        uint32_t j = k - 6;
        int32_t x = (int16_t) ((j & 2) ? rm >> 16 : rm), y = (int16_t) ((j & 1) ? rs >> 16 : rs);
        int64_t r_ = (int64_t) (x * y) + (int32_t) R[a];
        R[d] = (uint32_t) r_;
        cpsr |= (uint32_t) (r_ != (int32_t) r_) << 27;
    } else if (k < 12) {
        int16_t y = (int16_t) ((k & 1) ? rs >> 16 : rs);
        int64_t r_ = (((int64_t) (int32_t) rm * y) >> 16) + (int32_t) R[a];
        R[d] = (uint32_t) r_;
        cpsr |= (uint32_t) (r_ != (int32_t) r_) << 27;
    } else {
        uint32_t j = k - 12;
        int16_t x = (int16_t) ((j & 2) ? rm >> 16 : rm), y = (int16_t) ((j & 1) ? rs >> 16 : rs);
        int64_t r_ = (int64_t) (((uint64_t) R[d] << 32) | R[a]);
        r_ += x * y;
        R[a] = (uint32_t) r_;
        R[d] = (uint32_t) ((uint64_t) r_ >> 32);
    }
    NEXT();
}
IPL(op_QARITH): {   /* qadd qsub qdadd qdsub: Rd = 15-12, Rm, Rn = 19-16 */
    uint32_t w = rec->word;
    int32_t m = (int32_t) R[w & 15], n = (int32_t) R[(w >> 16) & 15];
    int32_t r_;
    switch (rec->sub) {
    case 0: r_ = interp_clampq((int64_t) m + n, &cpsr); break;
    case 1: r_ = interp_clampq((int64_t) m - n, &cpsr); break;
    case 2: r_ = interp_clampq((int64_t) m + interp_clampq((int64_t) n * 2, &cpsr), &cpsr); break;
    default: r_ = interp_clampq((int64_t) m - interp_clampq((int64_t) n * 2, &cpsr), &cpsr); break;
    }
    R[(w >> 12) & 15] = (uint32_t) r_;
    NEXT();
}
IPL(op_CLZ): {
    uint32_t v = R[rec->rm];
    R[rec->rd] = v ? (uint32_t) __builtin_clz(v) : 32;
    NEXT();
}
IPL(op_SWP): {   /* read, write, then rotate (transfer.cpp swp) */
    uint32_t a = R[rec->rn], v = R[rec->rm], o;
    RD32(a, o);
    WR32(a, v);
    if (a & 3) o = interp_ror32(o, (a & 3) * 8);
    R[rec->rd] = o;
    NEXT();
}
IPL(op_SWPB): {
    uint32_t a = R[rec->rn], v = R[rec->rm], o;
    RD8(a, o);
    WR8(a, v);
    R[rec->rd] = o;
    NEXT();
}

    /* ---- word/byte transfers ---- */
#define LS_OFF(REG) ((REG) ? ((rec->flags & IPF_NEG) ? 0u - interp_shi(R[rec->rm], rec->sub, rec->rs, cpsr) \
                                                      : interp_shi(R[rec->rm], rec->sub, rec->rs, cpsr)) : rec->imm)
#define LS_H(ty, m, rg) IPL(ls_##ty##_##m##_##rg): { \
        uint32_t off_ = LS_OFF(rg), a_; \
        if ((ty) == 0 || (ty) == 2) {   /* loads: writeback first, the loaded value wins (ldrPr, ldrPt) */ \
            if ((m) == 0) a_ = R[rec->rn] + off_; \
            else if ((m) == 1) { a_ = R[rec->rn] + off_; R[rec->rn] = a_; } \
            else { a_ = R[rec->rn]; R[rec->rn] = a_ + off_; } \
            uint32_t v_; \
            if ((ty) == 0) { RD32(a_, v_); if (a_ & 3) v_ = interp_ror32(v_, (a_ & 3) * 8); } \
            else RD8(a_, v_); \
            R[rec->rd] = v_; \
        } else {                        /* stores: the value is read before the writeback */ \
            uint32_t v_ = R[rec->rd]; \
            if ((m) == 0) a_ = R[rec->rn] + off_; \
            else if ((m) == 1) { a_ = R[rec->rn] + off_; R[rec->rn] = a_; } \
            else a_ = R[rec->rn]; \
            if ((ty) == 1) WR32(a_, v_); else WR8(a_, v_); \
            if ((m) == 2) R[rec->rn] = a_ + off_; \
        } \
        NEXT(); }
#define LS_HM(ty, m) LS_H(ty, m, 0) LS_H(ty, m, 1)
#define LS_HT(ty) LS_HM(ty, 0) LS_HM(ty, 1) LS_HM(ty, 2)
    LS_HT(0) LS_HT(1) LS_HT(2) LS_HT(3)

    /* ---- halfword and signed transfers ---- */
#define HF_OFF(REG) ((REG) ? ((rec->flags & IPF_NEG) ? 0u - R[rec->rm] : R[rec->rm]) : rec->imm)
#define HF_H(ty, m, rg) IPL(hf_##ty##_##m##_##rg): { \
        uint32_t off_ = HF_OFF(rg), a_; \
        if ((ty) != 1) { \
            if ((m) == 0) a_ = R[rec->rn] + off_; \
            else if ((m) == 1) { a_ = R[rec->rn] + off_; R[rec->rn] = a_; } \
            else { a_ = R[rec->rn]; R[rec->rn] = a_ + off_; } \
            uint32_t v_; \
            if ((ty) == 0) { RD16(a_, v_); if (ARM7 && (a_ & 1)) v_ = (v_ << 24) | (v_ >> 8); } \
            else if ((ty) == 2) { RD8(a_, v_); v_ = (uint32_t) (int32_t) (int8_t) v_; } \
            else { RD16(a_, v_); v_ = (uint32_t) (int32_t) (int16_t) v_; \
                   if (ARM7 && (a_ & 1)) v_ = (uint32_t) ((int32_t) (int16_t) v_ >> 8); } \
            R[rec->rd] = v_; \
        } else { \
            uint32_t v_ = R[rec->rd]; \
            if ((m) == 0) a_ = R[rec->rn] + off_; \
            else if ((m) == 1) { a_ = R[rec->rn] + off_; R[rec->rn] = a_; } \
            else a_ = R[rec->rn]; \
            WR16(a_, v_); \
            if ((m) == 2) R[rec->rn] = a_ + off_; \
        } \
        NEXT(); }
#define HF_HM(ty, m) HF_H(ty, m, 0) HF_H(ty, m, 1)
#define HF_HT(ty) HF_HM(ty, 0) HF_HM(ty, 1) HF_HM(ty, 2)
    HF_HT(0) HF_HT(1) HF_HT(2) HF_HT(3)

IPL(op_LDRD): {   /* ldrdOf/Pr/Pt (ARM9): Pr re-reads the base for the second word (transfer.cpp ldrdPr) */
    uint32_t m = rec->sub & 3, off = (rec->sub & 4) ? ((rec->flags & IPF_NEG) ? 0u - R[rec->rm] : R[rec->rm]) : rec->imm;
    uint32_t a, v0, v1, d = rec->rd;
    if (m == 0) { a = R[rec->rn] + off; RD32(a, v0); R[d] = v0; RD32(a + 4, v1); R[d + 1] = v1; }
    else if (m == 1) { R[rec->rn] += off; RD32(R[rec->rn], v0); R[d] = v0; RD32(R[rec->rn] + 4, v1); R[d + 1] = v1; }
    else { a = R[rec->rn]; R[rec->rn] = a + off; RD32(a, v0); R[d] = v0; RD32(a + 4, v1); R[d + 1] = v1; }
    NEXT();
}
IPL(op_STRD): {   /* strdPr: write(arm7, *op1 += op2, *registers[rd]): the argument order is unspecified; the x86-64 GCC
              * build reads the value before the writeback (block_interp), so Rn == Rd stores the old base */
    uint32_t m = rec->sub & 3, off = (rec->sub & 4) ? ((rec->flags & IPF_NEG) ? 0u - R[rec->rm] : R[rec->rm]) : rec->imm;
    uint32_t d = rec->rd, a;
    if (m == 0) { a = R[rec->rn] + off; WR32(a, R[d]); WR32(a + 4, R[d + 1]); }
    else if (m == 1) { uint32_t v0 = R[d]; R[rec->rn] += off; WR32(R[rec->rn], v0); WR32(R[rec->rn] + 4, R[d + 1]); }
    else { WR32(R[rec->rn], R[d]); WR32(R[rec->rn] + 4, R[d + 1]); R[rec->rn] += off; }
    NEXT();
}
    /* ---- block transfers ---- */
IPL(op_STM): {
    uint32_t list = rec->imm, m = rec->rs, rn = rec->rn, base = R[rn];   /* rs: registers listed */
    uint32_t mode = rec->sub & 3, a, nb;
    switch (mode) { case 0: a = base - 4 * m + 4; break; case 1: a = base; break; case 2: a = base - 4 * m; break; default: a = base + 4; break; }
    nb = (mode & 1) ? base + 4 * m : base - 4 * m;
    /* ARM7: the base is written back first when it is listed and not the lowest register (stm*W) */
    if ((rec->sub & 4) && ARM7 && (list & ((2u << rn) - 1)) > (1u << rn)) R[rn] = nb;
    int user = (rec->sub & 8) != 0;
    for (uint32_t l = list; l; l &= l - 1) {
        uint32_t i = (uint32_t) __builtin_ctz(l);
        uint32_t v = user ? *interp_ureg(st, i) : R[i];
        WR32(a, v);
        a += 4;
    }
    if (rec->sub & 4) R[rn] = nb;
    NEXT();
}

    /* ---- branches ---- */
IPL(op_BL_PREFIX):
    R[14] = rec->imm;
    NEXT();
    /* ---- the slice check points (DESIGN 2.1 "Cycles and checks"): ALU/LDR/LDM to PC, B, BL, BX, BLX, the BL
     * suffixes, SWI. interp_branch.h is included twice: as is, and with IP_CHK 1 for the _S ops the decoder picks in
     * slice mode (backward B only), whose advance also ends the batch at the slice deadline st->dl ---- */
#define IP_CHK 0
#include "interp_branch.h"
#undef IP_CHK
#define IP_CHK 1
#include "interp_branch.h"
#undef IP_CHK

    /* ---- system ---- */
IPL(op_MRS): {
    if (rec->sub == 0) R[rec->rd] = cpsr;
    else { st->cpsr = cpsr; uint32_t *sp = interp_spsr(st); if (sp) R[rec->rd] = *sp; }
    NEXT();
}
IPL(op_MSR): {   /* msrRc/Rs/Ic/Is (transfer.cpp): byte 0 through setCpsr (user mode keeps the mode bits) */
    uint32_t v = (rec->sub & 2) ? rec->imm : R[rec->rm], fm = rec->rs;
    SYNC_OUT();
    if (rec->sub & 1) {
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
    lim = 0;
    NEXT();
}
IPL(op_MRC): {
    SYNC_OUT();
    R[rec->rd] = interp_g_cp15_read(st, rec->word);
    lim = 0;
    NEXT();
}
IPL(op_MCR): {
    SYNC_OUT();
    interp_g_cp15_write(st, rec->word, R[rec->rd]);
    lim = 0;
    /* slice mode: a CP15 write (TCM move, wait for interrupt) ends the slice, except the c7 cache operations (M4 stage
     * 3 step 6, interp.h interp_mcr_keeps_slice); exact mode ignores shorten */
    if (!interp_mcr_keeps_slice(rec->word)) st->shorten = 1;
    NEXT();
}

IPL(out):
    tl = c - d;                   /* the start of the last instruction run */
    st->resume = rec;
    st->next_pc = rec->pc;
IPL(out_cf):
    st->cpsr = cpsr;              /* NooDS's mirror got every I/T change already (devices read only those) */
    st->c = c;
    NI_FOLD();
    STAT(st->st.cycles_run += c - t;)
    goto drv_after;
#undef SH
#undef ARM7
#undef ISZ
#undef SYNC_OUT
#undef DISPATCH
#undef ADVN
#undef NEXTN
#undef NEXT
#undef JUMP
#undef CF_EXIT
#undef LOGW
#undef TLBE
#undef TLBH
#undef DTCMH
#undef DTCM_R
#undef DTCM_W
#undef MPROBE
#undef RDX
#undef RD32
#undef RD16
#undef RD8
#undef WRX
#undef WR32
#undef WR16
#undef WR8
#undef OPERAND
#undef LOGICAL
#undef ALU_H
#undef ALU_HK
#undef ALU_HO
#undef LS_OFF
#undef LS_H
#undef LS_HM
#undef LS_HT
#undef HF_OFF
#undef HF_H
#undef HF_HM
#undef HF_HT
}
#endif /* IP_TABLE / IP_HELPERS_ONLY */
