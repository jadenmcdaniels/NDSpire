/* The block interpreter's check-point handlers (interp_run.h includes this file twice per CPU body): IP_CHK 0 gives
 * the ops the exact mode runs, IP_CHK 1 the _S copies of slice mode (interp_decode_one picks them): their advance
 * also ends the batch, with st->hit set, when the time reaches the slice deadline st->dl or the next event (read
 * live, so an event a slow path scheduled is seen at the next check point). Only a hit ends a slice; a batch that a
 * slow path ended (I/O, a TLB fill, a code store) goes on with the same CPU, so where a slice ends never depends on
 * the TLB or block cache. Every handler here is the M3a one moved, unchanged. */
#if IP_CHK
#define IPLB(n) IPCAT(IPL(n), _S)
#undef ADVN
#define ADVN(n) do { d = (uint32_t) (n) << SH; c += d; NI_INC(); \
        if (c >= st->dl || c >= *st->ev) { st->hit = 1; goto IPL(out); } if (c >= lim) goto IPL(out); } while (0)
#undef CF_EXIT   /* an exception entry or an HLE IRQ return ends the slice (it may have halted the CPU) */
#define CF_EXIT(n) do { d = (uint32_t) (n) << SH; c += d; NI_INC(); tl = c - d; st->hit = 1; goto IPL(out_cf); } while (0)
#else
#define IPLB(n) IPL(n)
#endif

IPLB(op_ALU_PC): { STAT(st->st.indirect++;)   /* Rd = PC: alu.cpp <op>(): flushPipeline, S forms restore CPSR from SPSR first */
    uint32_t res = interp_alu_generic(rec, R, &cpsr);
    if ((rec->word >> 20) & 1) {
        st->cpsr = cpsr;
        uint32_t *sp = interp_spsr(st);
        if (sp) { interp_set_cpsr(st, *sp, 0); cpsr = st->cpsr; }
        lim = 0;
    }
    uint32_t th = (cpsr >> 5) & 1;
    JUMP(res & (th ? ~1u : ~3u), th, rec->cyc);
}
IPLB(op_LD_PC): { STAT(st->st.indirect++;)   /* any load into r15: 5 cycles; LDR and LDRB interwork on the ARM9 */
    uint32_t w = rec->word, a, v = 0, base = R[rec->rn], off, wb = 0;
    int half = rec->sub >= 2;
    int pre = (w >> 24) & 1, up = (w >> 23) & 1, wback = (w >> 21) & 1;
    if (!half) {
        if (w & (1u << 25)) { uint32_t ty = (w >> 5) & 3, am = (w >> 7) & 31;
                              off = interp_shi(rec->rm == 15 ? interp_pcv(rec) : R[rec->rm], am ? ty : (ty == 0 ? 7 : 4 + ty - 1), am, cpsr); }
        else off = w & 0xFFF;
    } else off = (w & (1u << 22)) ? (((w >> 4) & 0xF0) | (w & 0xF)) : (rec->rm == 15 ? interp_pcv(rec) : R[rec->rm]);
    if (!up) off = 0u - off;
    a = pre ? base + off : base;
    if (!pre || wback) { wb = 1; R[rec->rn] = base + off; }
    (void) wb;
    switch (rec->sub) {
    case 0: RD32(a, v); if (a & 3) v = interp_ror32(v, (a & 3) * 8); break;
    case 1: RD8(a, v); break;
    case 2: RD16(a, v); if (ARM7 && (a & 1)) v = (v << 24) | (v >> 8); break;   /* ldrh */
    case 4: RD8(a, v); v = (uint32_t) (int32_t) (int8_t) v; break;               /* ldrsb */
    default: RD16(a, v); v = (uint32_t) (int32_t) (int16_t) v; if (ARM7 && (a & 1)) v = (uint32_t) ((int32_t) (int16_t) v >> 8); break;
    }
    uint32_t th = (cpsr >> 5) & 1;
    if (!ARM7 && rec->sub <= 1) { th |= v & 1; cpsr |= th << 5; }
    SYNC_OUT();
    JUMP(v & (th ? ~1u : ~3u), th, 5);
}

IPLB(op_LDM):
IPLB(op_LDM_PC): {
    STAT(if (rec->imm & 0x8000) st->st.indirect++;)
    uint32_t list = rec->imm, m = rec->rs, rn = rec->rn, base = R[rn];   /* rs: registers listed */
    uint32_t mode = rec->sub & 3, a, nb;
    switch (mode) { case 0: a = base - 4 * m + 4; break; case 1: a = base; break; case 2: a = base - 4 * m; break; default: a = base + 4; break; }
    nb = (mode & 1) ? base + 4 * m : base - 4 * m;
    if (rec->sub & 4) R[rn] = nb;
    int user = (rec->sub & 8) && !(list & 0x8000);
    uint32_t pcval = 0;
    for (uint32_t l = list; l; l &= l - 1) {
        uint32_t i = (uint32_t) __builtin_ctz(l), v;
        RD32(a, v);
        if (i == 15) pcval = v;
        else if (user) *interp_ureg(st, i) = v;
        else R[i] = v;
        a += 4;
    }
    if ((rec->sub & 4) && !ARM7 && ((list & ~((2u << rn) - 1)) || list == (1u << rn))) R[rn] = nb;
    if (!(list & 0x8000)) NEXT();
    /* PC loaded: ^ restores CPSR from SPSR; the ARM9 interworks on bit 0 (ldm*: cpsr |= bit0 << 5; Thumb popPcT
     * sets T = bit 0) */
    if (rec->sub & 8) {
        st->cpsr = cpsr;
        uint32_t *sp = interp_spsr(st);
        if (sp) { interp_set_cpsr(st, *sp, 0); cpsr = st->cpsr; }
        lim = 0;
        if (!ARM7) cpsr |= (pcval & 1) << 5;
    } else if (!ARM7) cpsr = (cpsr & ~TF) | ((pcval & 1) << 5);
    uint32_t th = (cpsr >> 5) & 1;
    if ((cpsr ^ st->cpsr) & TF) { st->cpsr = cpsr; *st->noods_cpsr = cpsr; }
    JUMP(pcval & (th ? ~1u : ~3u), th, rec->cyc);
}
IPLB(op_B):
    JUMPD(rec->imm, rec->thumb, 3);
IPLB(op_BL):
    R[14] = rec->pc + 4;
    JUMPD(rec->imm, 0, 3);
IPLB(op_BX): { STAT(st->st.indirect++;)
    uint32_t v = R[rec->rm], th = v & 1;
    cpsr = (cpsr & ~TF) | th << 5;
    *st->noods_cpsr = cpsr;
    JUMP(v & (th ? ~1u : ~3u), th, 3);
}
IPLB(op_BLX_REG): { STAT(st->st.indirect++;)
    uint32_t v = R[rec->rm], th = v & 1;
    R[14] = rec->imm;
    cpsr = (cpsr & ~TF) | th << 5;
    *st->noods_cpsr = cpsr;
    JUMP(v & (th ? ~1u : ~3u), th, 3);
}
IPLB(op_BLX_IMM):
IPLB(op_RESERVED): {   /* handleReserved: BLX label, HLE IRQ return, DLDI, else unknown */
    uint32_t w = rec->word;
    if ((w & 0x0E000000u) == 0x0A000000u) {
        if (ARM7) NEXTN(1);
        R[14] = rec->pc + 4;
        cpsr |= TF;
        *st->noods_cpsr = cpsr;
        JUMPD(rec->imm & ~1u, 1, 3);
    }
    SYNC_OUT();
    if (w == 0xFF000000u && interp_g_finish_hle_irq(st)) { cpsr = st->cpsr; lim = 0; CF_EXIT(3); }
    int r_ = interp_g_dldi(st, w);
    if (r_ >= 0) {
        uint32_t v = R[14], th = v & 1;
        cpsr = (cpsr & ~TF) | th << 5;
        *st->noods_cpsr = cpsr;
        lim = 0;
        JUMP(v & (th ? ~1u : ~3u), th, 3);
    }
    NEXTN(1);
}
IPLB(op_BL_SUFFIX): { STAT(st->st.indirect++;)
    uint32_t t_ = R[14] + rec->imm;
    R[14] = (rec->pc + 2) | 1;
    JUMP(t_ & ~1u, 1, 3);
}
IPLB(op_BLX_SUFFIX): {
    uint32_t t_ = R[14] + rec->imm;
    R[14] = (rec->pc + 2) | 1;
    cpsr &= ~TF;
    *st->noods_cpsr = cpsr;
    JUMP(t_ & ~3u, 0, 3);
}

IPLB(op_SWI): {
    SYNC_OUT();
    st->jumped = 0;
    int n = interp_g_swi(st, rec->pc, rec->thumb);
    cpsr = st->cpsr;
    lim = 0;
    if (st->jumped) CF_EXIT(n);   /* exception entry: next_pc set by interp_exception */
    NEXTN(n);
}

#if IP_CHK
#undef ADVN
#define ADVN(n) do { d = (uint32_t) (n) << SH; c += d; NI_INC(); if (c >= lim) goto IPL(out); } while (0)
#undef CF_EXIT
#define CF_EXIT(n) do { d = (uint32_t) (n) << SH; c += d; NI_INC(); tl = c - d; goto IPL(out_cf); } while (0)
#endif
#undef IPLB
