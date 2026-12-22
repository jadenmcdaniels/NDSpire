/* M3a block interpreter: decoder (NooDS-table driven), block cache with page-level invalidation, NooDS pipeline
 * snapshots, register banks and exceptions. The run loops are interp_run.h, included twice below (ARM9, ARM7).
 * NooDS file:line references are to src/noods/core/arm/ unless named otherwise. */
#include <stdlib.h>
#include <string.h>
#include "interp.h"
#include "interp_ops.h"
#include "noods_tables.h"
#include "thumb2arm.h"
#include "../jit/jit.h"   /* M4 JIT hooks (jit_on_*, jit_run_*) */

#ifdef V35_POOL
#include "../jit/v35_pool.h"
#endif

#define CF 0x20000000u
#define TF 0x20u
#define MAPB 0x10000000u   /* Memory::MAP_BYTES */

static inline int32_t sext(uint32_t v, int bits) { return (int32_t) (v << (32 - bits)) >> (32 - bits); }

/* ---------------------------------------------------------------- register banks (NooDS swapRegisters) ---- */
int interp_valid_mode(uint32_t m)
{
    switch (m & 0x1F) { case 0x10: case 0x11: case 0x12: case 0x13: case 0x17: case 0x1B: case 0x1F: return 1; }
    return 0;
}

static uint32_t *interp_bank_hi(interp_cpu_t *st, uint32_t mode)   /* where r13-r14 of mode live while banked */
{
    switch (mode) {
    case 0x11: return &st->fiq[5];
    case 0x12: return st->irq;
    case 0x13: return st->svc;
    case 0x17: return st->abt;
    case 0x1B: return st->und;
    default: return &st->usr[13];
    }
}

void interp_save_bank(interp_cpu_t *st)
{
    uint32_t *lo = st->bank == 0x11 ? st->fiq : &st->usr[8];
    for (int i = 0; i < 5; i++) lo[i] = st->r[8 + i];
    uint32_t *hi = interp_bank_hi(st, st->bank);
    hi[0] = st->r[13];
    hi[1] = st->r[14];
}

void interp_load_bank(interp_cpu_t *st, uint32_t mode)
{
    const uint32_t *lo = mode == 0x11 ? st->fiq : &st->usr[8];
    for (int i = 0; i < 5; i++) st->r[8 + i] = lo[i];
    const uint32_t *hi = interp_bank_hi(st, mode);
    st->r[13] = hi[0];
    st->r[14] = hi[1];
    st->bank = (uint8_t) mode;
}

uint32_t *interp_spsr(interp_cpu_t *st)
{
    switch (st->bank) {
    case 0x11: return &st->spsr_fiq;
    case 0x12: return &st->spsr_irq;
    case 0x13: return &st->spsr_svc;
    case 0x17: return &st->spsr_abt;
    case 0x1B: return &st->spsr_und;
    default: return 0;
    }
}

/* NooDS Interpreter::setCpsr (interpreter.cpp:385-397): swap banks when the mode changes (an invalid mode keeps the
 * banks, swapRegisters default case), save the old CPSR into the new SPSR, then the interrupt check */
void interp_set_cpsr(interp_cpu_t *st, uint32_t value, int save)
{
    if ((value & 0x1F) != (st->cpsr & 0x1F) && interp_valid_mode(value)) {
        if ((value & 0x1F) != st->bank) {
            interp_save_bank(st);
            interp_load_bank(st, value & 0x1F);
        }
    }
    uint32_t *sp = interp_spsr(st);
    if (save && sp) *sp = st->cpsr;
    st->cpsr = value;
    *st->noods_cpsr = value;
    interp_g_irq_check(st);
}

/* ---------------------------------------------------------------- fetch -------------------------------------- */
const uint8_t *interp_host(const interp_cpu_t *st, uint32_t a)
{
    /* M4 stage 3: the ARM9's BIOS (high vectors: Platinum's IRQs return through NooDS's HLE word at 0xFFFF0000, 366
     * times a frame) is cached like any other code; its bytes never change, nothing writes them */
    if (a >= MAPB) return st->arm7 ? 0 : interp_g_high9(st, a);
    const uint8_t *p = st->rmap[a >> 12];
    return p ? p + (a & 0xFFF) : 0;
}

static uint32_t interp_an_fetch(void *ctx, uint32_t a, int size)
{
    interp_cpu_t *st = (interp_cpu_t *) ctx;
    const uint8_t *p = interp_host(st, a);
    if (!p) return interp_g_fetch(st, a, size);
    if (size == 2) { p = (const uint8_t *) ((uintptr_t) p & ~(uintptr_t) 1); return (uint32_t) p[0] | (uint32_t) p[1] << 8; }
    p = (const uint8_t *) ((uintptr_t) p & ~(uintptr_t) 3);
    return (uint32_t) p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
}

/* ---------------------------------------------------------------- decoder ------------------------------------ */
/* register index for a PC operand: 15 reads pcv, 16 reads pcv + 4 */
#define PCR(r, plus4) ((r) == 15 ? ((plus4) ? 16 : 15) : (r))

static void interp_set_weird(interp_rec_t *x) { x->op = OP_WEIRD; x->cyc = 1; }

static int interp_arm_mult_cycles9(int id)
{
    switch (id) {
    case NH_mul: case NH_mla: return 2;
    case NH_muls: case NH_mlas: return 4;
    case NH_umull: case NH_umlal: case NH_smull: case NH_smlal: return 3;
    default: return 5;   /* the S forms of the long multiplies */
    }
}

/* Decode one ARM word as NooDS's table entry for it would execute it (arm7 from st). */
static void interp_decode_arm(interp_cpu_t *st, interp_rec_t *x, uint32_t w)
{
    int arm7 = st->arm7;
    uint32_t rn = (w >> 16) & 15, rd = (w >> 12) & 15, rs = (w >> 8) & 15, rm = w & 15;
    int id = noods_arm_tab[((w >> 16) & 0xFF0) | ((w >> 4) & 0xF)];
    x->word = w;
    x->rd = (uint8_t) rd; x->rn = (uint8_t) rn; x->rm = (uint8_t) rm; x->rs = (uint8_t) rs;
    x->cyc = 1;
    x->sub = 0;
    x->imm = 0;
    x->kind = AK_ALU;
    if (id < NH_FULL) {                                       /* ALU: interpreter_alu.cpp ALU_FUNCS */
        int k = id - NH_ALU, aluop = k / 18, s = (k / 9) & 1, shk = k % 9;
        int regshift = shk == 1 || shk == 3 || shk == 5 || shk == 7;
        int test = aluop >= 8 && aluop <= 11;
        int kind;
        if (shk == 8) {                                       /* imm (imm/immS) */
            uint32_t v = w & 0xFF, rot = (w >> 7) & 0x1E;
            x->imm = rot ? (v >> rot) | (v << (32 - rot)) : v;
            /* immS: carry = bit (rot-1) of the 8-bit value when rot != 0 (the result's bit 31) */
            x->sub = rot ? (uint8_t) (2 | (x->imm >> 31)) : 0;
            kind = 0;
        } else if (!regshift) {
            uint32_t amt = (w >> 7) & 31, type = (uint32_t) (shk >> 1);   /* 0 LSL 1 LSR 2 ASR 3 ROR */
            if (type == 0 && amt == 0) kind = 1;
            else {
                kind = 2;
                x->rs = (uint8_t) amt;
                x->sub = (uint8_t) (amt ? type : 4 + type - 1);   /* 4 LSR#32, 5 ASR#32, 6 RRX */
                if (type == 0) x->sub = 0;
            }
        } else {
            kind = 3;
            x->sub = (uint8_t) (shk >> 1);
            /* register shift: Rm = PC and Rn = PC read PC+12 (alu.cpp llr..rrr, and the 0x20F0010 test) */
            x->rm = (uint8_t) PCR(rm, 1);
            x->rn = (uint8_t) PCR(rn, (w & 0x20F0010u) == 0x00F0010u);
            x->rs = (uint8_t) rs;
        }
        x->op = (uint16_t) (OP_ALU + (aluop * 2 + s) * 4 + kind);
        x->cyc = (uint8_t) (1 + regshift);
        if (!test && rd == 15) {                              /* flushPipeline; S: SPSR -> CPSR */
            x->op = OP_ALU_PC;
            x->sub = (uint8_t) (aluop | s << 4 | kind << 5);
            if (kind == 0) x->sub = (uint8_t) (aluop | s << 4), x->rs = (uint8_t) ((w >> 7) & 0x1E);
            if (kind == 2 || kind == 1) { x->sub = (uint8_t) (aluop | s << 4 | 1 << 5); x->rs = (uint8_t) ((w >> 5) & 0x7F); }
            if (kind == 3) x->sub = (uint8_t) (aluop | s << 4 | 3 << 5);
            x->cyc = (uint8_t) (3 + regshift);
        }
        return;
    }
    if (id < NH_HALF) {                                       /* LDR STR LDRB STRB: interpreter_transfer.cpp FULL */
        int k = id - NH_FULL, type = k / 30, mode = (k / 10) % 3, off = k % 10;
        int load = type == 0 || type == 2;
        x->kind = load ? AK_LDR : AK_STR;
        int neg = off < 6 && off != 1 ? 1 : 0;                /* im, rm*: minus; ip, rp*: plus */
        if (off == 0 || off == 1) { x->imm = w & 0xFFF; x->op = (uint16_t) (OP_LDST + (type * 3 + mode) * 2); }
        else {
            uint32_t t = (uint32_t) ((off - 2) & 3), amt = (w >> 7) & 31;
            x->sub = (uint8_t) (amt ? t : (t == 0 ? 7 : 4 + t - 1));  /* 7 = no shift */
            if (t == 0 && amt) x->sub = 0;
            x->rs = (uint8_t) amt;
            x->op = (uint16_t) (OP_LDST + (type * 3 + mode) * 2 + 1);
        }
        x->flags = (uint8_t) (x->flags | (neg ? IPF_NEG : 0));
        if (neg && (off == 0)) x->imm = (uint32_t) -(int32_t) x->imm;
        if (off == 0 || off == 1) x->flags &= (uint8_t) ~IPF_NEG;
        if (load) x->cyc = (uint8_t) ((arm7 << 1) + 1);
        else { x->cyc = (uint8_t) (arm7 + 1); x->rd = (uint8_t) PCR(rd, 1); }
        if (mode != 0 && rn == 15) { interp_set_weird(x); return; }   /* writeback into r15 without a flush */
        if (load && rd == 15) { x->op = OP_LD_PC; x->sub = (uint8_t) (type == 2 ? 1 : 0); x->cyc = 5; }
        return;
    }
    if (id < NH_BLK) {                                        /* LDRH STRH LDRSB LDRSH LDRD STRD: HALF_FUNCS */
        int k = id - NH_HALF, type = k / 12, mode = (k / 4) % 3, off = k % 4;   /* off: rm im rp ip */
        int reg = off == 0 || off == 2, neg = off < 2;
        if (!reg) x->imm = ((w >> 4) & 0xF0) | (w & 0xF);
        if (neg) x->flags |= IPF_NEG;
        if (!reg && neg) { x->imm = (uint32_t) -(int32_t) x->imm; x->flags &= (uint8_t) ~IPF_NEG; }
        if (type >= 4) {                                      /* LDRD STRD: ARM9 only, Rd != 15 (ldrdOf..) */
            x->kind = type == 4 ? AK_LDRD : AK_STRD;
            if (arm7 || rd == 15) { x->op = OP_NOP; return; }
            if (rd == 14 && type == 4) { interp_set_weird(x); return; }   /* loads r15 without a flush */
            if (mode != 0 && rn == 15) { interp_set_weird(x); return; }
            x->op = type == 4 ? OP_LDRD : OP_STRD;
            x->sub = (uint8_t) (mode | reg << 2);
            x->cyc = 2;
            return;
        }
        static const int map[4] = { 0, 1, 2, 3 };            /* ldrh strh ldrsb ldrsh */
        int t = map[type];
        int load = t != 1;
        x->kind = load ? AK_LDR : AK_STR;
        x->op = (uint16_t) (OP_HALF + (t * 3 + mode) * 2 + reg);
        if (load) x->cyc = (uint8_t) ((arm7 << 1) + 1);
        else { x->cyc = (uint8_t) (arm7 + 1); x->rd = (uint8_t) PCR(rd, 1); }
        if (mode != 0 && rn == 15) { interp_set_weird(x); return; }
        if (load && rd == 15) { x->op = OP_LD_PC; x->sub = (uint8_t) (2 + t); x->cyc = 5; }
        return;
    }
    if (id < NH_OTHER) {                                      /* LDM STM: interpreter_transfer.cpp ldmda.. stmibUW */
        int k = id - NH_BLK, load = k / 16, mode = (k / 4) & 3, wu = k & 3;
        uint32_t list = w & 0xFFFF;
        int m = __builtin_popcount(list);
        x->imm = list;
        x->rs = (uint8_t) m;   /* the handlers' register count (ARMv5 has no popcount instruction) */
        x->sub = (uint8_t) (mode | (wu & 1) << 2 | (wu >> 1) << 3);   /* bit2 W, bit3 U(^) */
        x->kind = load ? AK_LDM : AK_STM;
        if ((wu & 1) && rn == 15) { interp_set_weird(x); return; }
        if (load) {
            if (list & 0x8000) { x->op = OP_LDM_PC; x->cyc = (uint8_t) (m + 4); }
            else { x->op = OP_LDM; x->cyc = (uint8_t) (m + (arm7 ? 2 : (m < 2))); }
        } else { x->op = OP_STM; x->cyc = (uint8_t) (m + (arm7 || m < 2)); }
        return;
    }
    switch (id) {
    case NH_unkArm: x->op = OP_NOP; x->kind = AK_UNDEF; return;
    case NH_mul: case NH_mla: case NH_muls: case NH_mlas:
        x->kind = AK_MUL;
        if (rn == 15) { interp_set_weird(x); return; }
        x->op = OP_MUL;
        x->sub = (uint8_t) ((id == NH_mla || id == NH_mlas) | (id == NH_muls || id == NH_mlas) << 1);
        x->cyc = (uint8_t) (arm7 ? 0 : interp_arm_mult_cycles9(id));   /* ARM7: m-dependent, in the handler */
        return;
    case NH_umull: case NH_umlal: case NH_smull: case NH_smlal:
    case NH_umulls: case NH_umlals: case NH_smulls: case NH_smlals:
        x->kind = AK_MULL;
        if (rd == 15 || rn == 15) { interp_set_weird(x); return; }
        x->op = OP_MULL;
        x->sub = (uint8_t) ((id == NH_smull || id == NH_smlal || id == NH_smulls || id == NH_smlals) |
                            (id == NH_umlal || id == NH_smlal || id == NH_umlals || id == NH_smlals) << 1 |
                            (id >= NH_umulls && id <= NH_smlals) << 2);
        x->cyc = (uint8_t) (arm7 ? 0 : interp_arm_mult_cycles9(id));
        return;
    case NH_qadd: case NH_qsub: case NH_qdadd: case NH_qdsub:
        x->kind = AK_QARITH;
        if (arm7) { x->op = OP_NOP; return; }
        if (rd == 15) { interp_set_weird(x); return; }
        x->op = OP_QARITH; x->sub = (uint8_t) (id - NH_qadd);
        return;
    case NH_clz:
        x->kind = AK_CLZ;
        if (arm7) { x->op = OP_NOP; return; }
        if (rd == 15) { interp_set_weird(x); return; }
        x->op = OP_CLZ;
        return;
    case NH_swp: case NH_swpb:
        x->kind = AK_SWP;
        if (rd == 15) { interp_set_weird(x); return; }
        x->op = id == NH_swp ? OP_SWP : OP_SWPB; x->cyc = (uint8_t) ((arm7 << 1) + 2);
        return;
    case NH_msrRc: case NH_msrRs: case NH_msrIc: case NH_msrIs: {
        x->kind = AK_MSR;
        x->op = OP_MSR;
        x->sub = (uint8_t) ((id == NH_msrRs || id == NH_msrIs) | (id == NH_msrIc || id == NH_msrIs) << 1);
        if (x->sub & 2) { uint32_t v = w & 0xFF, rot = (w >> 7) & 0x1E; x->imm = rot ? (v >> rot) | (v << (32 - rot)) : v; }
        x->rs = (uint8_t) ((w >> 16) & 15);                   /* field mask */
        return;
    }
    case NH_mrsRc: case NH_mrsRs:
        x->kind = AK_MRS;
        if (rd == 15) { interp_set_weird(x); return; }
        x->op = OP_MRS; x->sub = (uint8_t) (id == NH_mrsRs); x->cyc = (uint8_t) (2 - arm7);
        return;
    case NH_mrc: case NH_mcr:
        x->kind = id == NH_mrc ? AK_MRC : AK_MCR;
        if (arm7) { x->op = OP_NOP; return; }
        if (id == NH_mrc && rd == 15) { interp_set_weird(x); return; }
        x->op = id == NH_mrc ? OP_MRC : OP_MCR;
        return;
    case NH_bx: x->kind = AK_BX; x->op = OP_BX; x->cyc = 3; return;
    case NH_blxReg:
        x->kind = AK_BLX_REG;
        if (arm7) { x->op = OP_NOP; return; }
        x->op = OP_BLX_REG; x->cyc = 3; x->imm = x->pc + 4;
        return;
    case NH_b: case NH_bl:
        x->kind = id == NH_b ? AK_B : AK_BL;
        x->op = id == NH_b ? OP_B : OP_BL;
        x->imm = x->pc + 8 + (uint32_t) (sext(w, 24) * 4);
        x->cyc = 3;
        return;
    case NH_swi: x->kind = AK_SWI; x->op = OP_SWI; return;
    default:
        if (id >= NH_smulbb && id <= NH_smlaltt) {
            x->kind = AK_DSPMUL;
            if (arm7) { x->op = OP_NOP; return; }
            if (rn == 15 || (id >= NH_smlalbb && rd == 15)) { interp_set_weird(x); return; }
            x->op = OP_DSP; x->sub = (uint8_t) (id - NH_smulbb);
            x->cyc = (uint8_t) (id >= NH_smlalbb ? 2 : 1);
            return;
        }
        x->op = OP_NOP;
        return;
    }
}

/* M3c-2 slice mode: the check points run their _S handler (interp_branch.h); a B only when it goes back (forward
 * exits only add cycles, DESIGN 2.1: every loop has a backward or indirect edge). Applied to every record
 * interp_decode_one makes, whichever path decoded it: until the stage 2 fix-up the ARM cond-15 words (BLX label, the
 * HLE IRQ return word, DLDI) and the Thumb BL/BLX suffixes, BLX reg and SWI returned before the mapping, so they were
 * never check points, and an HLE IRQ return that halted the CPU again (IntrWait) did not end its slice: the driver
 * re-entered the halted CPU, which ran on out of IntrWait (DEVNOTES "CPU track: stage 2 fix-up"). */
static void interp_slice_op(interp_rec_t *x)
{
    uint16_t *opp = x->op == OP_COND || x->op == OP_SETPC ? &x->op2 : &x->op;
    switch (*opp) {
#define IP_SMAP(n) case OP_##n: *opp = OP_S_##n; break;
    case OP_B: if (x->imm <= x->pc) *opp = OP_S_B; break;
    IP_SMAP(ALU_PC) IP_SMAP(LD_PC) IP_SMAP(LDM_PC) IP_SMAP(BL) IP_SMAP(BX) IP_SMAP(BLX_REG) IP_SMAP(BLX_IMM)
    IP_SMAP(RESERVED) IP_SMAP(BL_SUFFIX) IP_SMAP(BLX_SUFFIX) IP_SMAP(SWI)
#undef IP_SMAP
    default: break;
    }
}

static int interp_decode_raw(interp_cpu_t *st, interp_rec_t *x, uint32_t word, uint32_t pc, int thumb);

/* Decode one guest instruction (ARM word or Thumb halfword) into x. Returns 1 if it may write the PC or is a system
 * record (a block ends there for the interpreter's own bookkeeping; the analyzer decides the block). */
int interp_decode_one(interp_cpu_t *st, interp_rec_t *x, uint32_t word, uint32_t pc, int thumb)
{
    int r = interp_decode_raw(st, x, word, pc, thumb);
    if (st->ctx && st->ctx->slices) interp_slice_op(x);
    return r;
}

static int interp_decode_raw(interp_cpu_t *st, interp_rec_t *x, uint32_t word, uint32_t pc, int thumb)
{
    *x = (interp_rec_t) { 0 };
    x->pc = pc;
    x->thumb = (uint8_t) thumb;
    x->cond = 14;
    if (!thumb) {
        uint32_t cond = word >> 28;
        if (cond == 15) {                                     /* handleReserved (interpreter.cpp:399-424) */
            x->word = word; x->op = OP_RESERVED; x->cyc = 1; x->kind = AK_UNDEF;
            if ((word & 0x0E000000u) == 0x0A000000u) {
                x->kind = AK_BLX_IMM;
                x->imm = (x->pc + 8 + (uint32_t) (sext(word, 24) * 4)) | ((word >> 23) & 2);
            }
            return 1;
        }
        interp_decode_arm(st, x, word);
        if (cond != 14) { x->cond = (uint8_t) cond; x->op2 = x->op; x->op = OP_COND; }
    } else {
        uint32_t hw = word & 0xFFFF, aligned = 0;
        uint32_t w = thumb_to_arm(hw, &aligned);
        int nt = noods_thumb_tab[hw >> 6];
        x->hw = (uint16_t) hw;
        x->flags |= IPF_THUMB;
        if (aligned) x->flags |= IPF_ALIGN;
        switch (nt) {
        case NT_unkThumb: x->op = OP_NOP; x->cyc = 1; x->kind = AK_UNDEF; x->word = w; return 1;
        case NT_blSetupT:                                     /* LR = PC + (off << 12): branch.cpp blSetupT */
            x->op = OP_BL_PREFIX; x->cyc = 1; x->kind = AK_BL_PREFIX;
            x->imm = interp_pcv(x) + (uint32_t) (sext(hw, 11) * 4096); x->word = w;
            return 0;
        case NT_blOffT:
            x->op = OP_BL_SUFFIX; x->cyc = 3; x->kind = AK_BL_SUFFIX; x->imm = (hw & 0x7FF) << 1; x->word = w;
            return 1;
        case NT_blxOffT:                                      /* odd suffixes too: blxOffT does not test bit 0 */
            x->kind = AK_BL_SUFFIX; x->word = w; x->imm = (hw & 0x7FF) << 1;
            if (st->arm7) { x->op = OP_NOP; x->cyc = 1; return 0; }
            x->op = OP_BLX_SUFFIX; x->cyc = 3;
            return 1;
        case NT_swiT: x->op = OP_SWI; x->kind = AK_SWI; x->word = w; return 1;
        case NT_negDpT:                                       /* RSBS Rd,Rs,#0 with V always cleared (negDpT) */
            x->op = OP_NEG_T; x->rd = (uint8_t) (hw & 7); x->rm = (uint8_t) ((hw >> 3) & 7); x->cyc = 1; x->word = w;
            return 0;
        case NT_blxRegT:
            x->kind = AK_BLX_REG; x->word = w; x->rm = (uint8_t) ((hw >> 3) & 15);
            if (st->arm7) { x->op = OP_NOP; x->cyc = 1; return 0; }
            x->op = OP_BLX_REG; x->cyc = 3; x->imm = (pc + 2) | 1;
            if (x->rm == 15) { x->flags |= IPF_PC; x->op2 = x->op; x->op = OP_SETPC; }
            return 1;
        default: break;
        }
        interp_decode_arm(st, x, w);
        x->word = w;
        if (nt == NT_lslDpT || nt == NT_lsrDpT || nt == NT_asrDpT || nt == NT_rorDpT) x->cyc = 1;
        if ((w & 0x0E000000u) == 0x0A000000u) {               /* B, Bcond: Thumb offset units (thumb2arm.h) */
            x->imm = thumb2arm_branch_target(w, pc + 4);
            if ((w >> 28) != 14) { x->cond = (uint8_t) (w >> 28); x->op2 = x->op; x->op = OP_COND; }
        }
    }
    /* PC operands: the prefix loads r15/r16 */
    {
        int pcread = 0;
        uint16_t op = x->op == OP_COND ? x->op2 : x->op;
        if (op >= OP_ALU && op < OP_LDST) {
            int kind = (op - OP_ALU) & 3, aluop = (op - OP_ALU) >> 3;
            pcread = (aluop != 13 && aluop != 15 && x->rn >= 15) || (kind != 0 && x->rm >= 15) || (kind == 3 && x->rs == 15);
        } else if (op == OP_ALU_PC) {
            int kind = x->sub >> 5, aluop = x->sub & 15;
            pcread = (aluop != 13 && aluop != 15 && x->rn >= 15) || (kind != 0 && x->rm >= 15) || (kind == 3 && x->rs == 15);
        } else if (op >= OP_LDST && op < OP_COUNT) {
            pcread = x->rn == 15 || x->rd >= 15 || (((op - OP_LDST) & 1) && x->rm == 15);
        } else switch (op) {
            case OP_LD_PC: pcread = x->rn == 15 || x->rm == 15; break;
            case OP_LDRD: case OP_STRD: pcread = x->rn == 15 || ((x->sub & 4) && x->rm == 15) || (op == OP_STRD && x->rd == 14); break;
            case OP_LDM: case OP_LDM_PC: pcread = x->rn == 15; break;
            case OP_STM: pcread = x->rn == 15 || (x->imm & 0x8000); break;
            case OP_MUL: case OP_MULL: case OP_DSP: case OP_QARITH: case OP_CLZ: case OP_SWP: case OP_SWPB:
            case OP_BX: case OP_BLX_REG: case OP_MSR: case OP_MCR: case OP_NEG_T:
                pcread = x->rn == 15 || x->rm == 15 || x->rs == 15 || x->rd == 15; break;
            default: break;
        }
        if (op == OP_MSR && (x->sub & 2)) pcread = 0;
        if (op == OP_MRS || op == OP_MRC || op == OP_B || op == OP_BL || op == OP_SWI || op == OP_NOP) pcread = 0;
        if (pcread) {
            x->flags |= IPF_PC;
            if (x->op != OP_COND) { x->op2 = x->op; x->op = OP_SETPC; }
        }
    }
    {
        uint16_t op = x->op == OP_COND || x->op == OP_SETPC ? x->op2 : x->op;
        return op == OP_ALU_PC || op == OP_LD_PC || op == OP_LDM_PC || op == OP_B || op == OP_BL || op == OP_BX ||
               op == OP_BLX_REG || op == OP_BLX_IMM || op == OP_BL_SUFFIX || op == OP_BLX_SUFFIX || op == OP_SWI ||
               op == OP_MSR || op == OP_MCR || op == OP_RESERVED || op == OP_WEIRD;
    }
}

/* ---------------------------------------------------------------- block cache -------------------------------- */
static inline uint32_t interp_hash_key(uint32_t key) { return ((key >> 1) ^ (key >> 13) ^ (key >> 22)) & (IP_HASH - 1); }

void *(*interp_calloc_hook)(size_t n, size_t size);
void (*interp_free_hook)(void *p);
void *interp_calloc(size_t n, size_t size) { return interp_calloc_hook ? interp_calloc_hook(n, size) : calloc(n, size); }
void interp_free(void *p) { if (!p) return; if (interp_free_hook) interp_free_hook(p); else free(p); }

static const uint16_t interp_cond_tab[16] = {   /* bit (NZCV) set = condition passes (melonDS ARM.cpp:90-108) */
    0xF0F0, 0x0F0F, 0xCCCC, 0x3333, 0xFF00, 0x00FF, 0xAAAA, 0x5555,
    0x0C0C, 0xF3F3, 0xAA55, 0x55AA, 0x0A05, 0xF5FA, 0xFFFF, 0x0000 };

int interp_init_cpu(interp_cpu_t *st, int arm7, uint32_t maxblocks, uint32_t maxrecs, uint32_t mempages)
{
    st->arm7 = arm7;
    memcpy(st->cond_tab, interp_cond_tab, sizeof st->cond_tab);
    st->maxblocks = maxblocks;
    st->maxrecs = maxrecs;
    st->mempages = mempages;
    st->blocks = (interp_blk_t *) interp_calloc(maxblocks, sizeof(interp_blk_t));
    st->recs_raw = interp_calloc(maxrecs + 1, sizeof(interp_rec_t));   /* + 1: room to align to 32 bytes */
    st->recs = st->recs_raw ? (interp_rec_t *) (((uintptr_t) st->recs_raw + 31) & ~(uintptr_t) 31) : 0;
    st->page_head = (uint32_t *) interp_calloc(mempages, sizeof(uint32_t));
    st->gmask = (uint32_t (*)[4]) interp_calloc(mempages, sizeof *st->gmask);
    st->tlb_n = INTERP_TLB_ENTRIES(arm7);
    st->tlb = (interp_tlbe_t *) interp_calloc(st->tlb_n, sizeof(interp_tlbe_t));
    if (!st->blocks || !st->recs || !st->page_head || !st->gmask || !st->tlb) { interp_free_cpu(st); return -1; }
    st->nblocks = st->nrecs = 0;
    memset(st->htab, 0, sizeof st->htab);
    interp_tlb_clear(st, 0, 0);
    st->dtcm_base = st->dtcm_rlen = st->dtcm_wlen = 0;
    st->dtcm_host = 0;
    return 0;
}

void interp_free_cpu(interp_cpu_t *st)
{
#ifdef V35_POOL
    v35_forget(st);
#endif
    interp_free(st->blocks); interp_free(st->recs_raw); interp_free(st->page_head); interp_free(st->gmask);
    interp_free(st->tlb);
    st->blocks = 0; st->recs = 0; st->recs_raw = 0; st->page_head = 0; st->gmask = 0; st->tlb = 0; st->tlb_n = 0;
}

/* ---------------------------------------------------------------- M3b TLB ------------------------------------ */
void interp_tlb_clear(interp_cpu_t *st, uint32_t start, uint32_t end)
{
    if (!st->tlb) return;
    uint32_t first = start >> 14, last;   /* last: inclusive page index */
    if (end > start) last = (end - 1) >> 14;
    else last = 0xFFFFFFFFu >> 14;        /* wraps: to the top (a range ending at 4 GB) */
    if (end <= start && end) interp_tlb_clear(st, 0, end);
    if (first >= st->tlb_n) return;
    if (last >= st->tlb_n) last = st->tlb_n - 1;
    for (uint32_t i = first; i <= last; i++) st->tlb[i] = TLB_UNFILLED;
    st->st.tlb_clears++;
}

void interp_tlb_clear_all(interp_ctx_t *ctx)
{
    for (int c = 0; c < 2; c++) {
        interp_tlb_clear(&ctx->cpu[c], 0, 0);
        if (ctx->cpu[c].core) interp_g_dtcm_window(&ctx->cpu[c]);
    }
}

void interp_flush(interp_cpu_t *st)
{
    uint8_t bit = (uint8_t) (1u << st->arm7);
    for (uint32_t p = 0; p < st->mempages; p++) {
        st->page_head[p] = 0;
        st->codepages[p] &= (uint8_t) ~bit;
        memset(st->gmask[p], 0, sizeof st->gmask[p]);
    }
    memset(st->htab, 0, sizeof st->htab);
    st->nblocks = st->nrecs = 0;
    st->resume = 0;
    st->refetch = 1;
    st->st.flushes++;
    if (st->jit) jit_on_flush(st);                /* M4 JIT: its blocks are these blocks */
    if (st->ctx) interp_cw_all(st->ctx);
    if (st->ctx) interp_tlb_clear_all(st->ctx);   /* pages without code any more may be write-fast again */
}

void interp_invalidate_all(interp_ctx_t *ctx)
{
    for (int c = 0; c < 2; c++) { interp_flush(&ctx->cpu[c]); ctx->cpu[c].snap_n = 0; }
}

static uint32_t interp_host_page(const interp_cpu_t *st, const uint8_t *h, int *ok)
{
    uintptr_t o = (uintptr_t) (h - st->membase);
    *ok = h >= st->membase && (o >> 12) < st->mempages;
    return (uint32_t) (o >> 12);
}

/* set the 32-byte granules of page p that block b covers: its code and (cpu4) its folded literals */
static void interp_mark_range(const interp_cpu_t *st, const uint8_t *h, uint32_t n, uint32_t p, uint32_t *mask)
{
    uintptr_t lo = (uintptr_t) (h - st->membase), hi = lo + n - 1, pb = (uintptr_t) p << 12;
    if (hi < pb || lo > pb + 0xFFF) return;
    if (lo < pb) lo = pb;
    if (hi > pb + 0xFFF) hi = pb + 0xFFF;
    for (uintptr_t g = (lo & 0xFFF) >> 5; g <= ((hi & 0xFFF) >> 5); g++) mask[g >> 5] |= 1u << (g & 31);
}
static void interp_mark_granules(interp_cpu_t *st, const interp_blk_t *b, uint32_t p, uint32_t *mask)
{
    interp_mark_range(st, b->host, interp_blk_bytes(b), p, mask);
    if (b->lit_len) interp_mark_range(st, b->host + b->lit_off, b->lit_len, p, mask);
}

/* stage 3 (M4 JIT): the ARM7 WRAM code map of host page p (interp.h jit_cw) after its granule masks changed */
static void interp_cw_page(interp_ctx_t *ctx, uint32_t p)
{
    interp_cpu_t *s7 = &ctx->cpu[1];
    uint32_t k = p - s7->jit_cwp0;
    if (!ctx->jit || !s7->jit_cwbase || k >= 16) return;
    for (uint32_t i = 0; i < 16; i++) {
        uint32_t w = ctx->cpu[0].gmask[p][i >> 2] | s7->gmask[p][i >> 2];
        s7->jit_cw[16 * k + i] = ((w >> (8 * (i & 3))) & 0xFF) != 0;
    }
}
void interp_cw_all(interp_ctx_t *ctx)
{
    for (uint32_t k = 0; k < 16; k++) interp_cw_page(ctx, ctx->cpu[1].jit_cwp0 + k);
}

static void interp_link_page(interp_cpu_t *st, uint32_t bi, int slot, uint32_t page)
{
    interp_blk_t *b = &st->blocks[bi];
    b->page[slot] = (uint16_t) page;
    b->pnext[slot] = st->page_head[page];
    st->page_head[page] = bi + 1;
    if (!st->codepages[page]) {   /* the page holds code now: its TLB entries must become write-slow */
        st->codepages[page] = (uint8_t) (1u << st->arm7);
        interp_g_code_page(st->ctx, page);
    }
    st->codepages[page] |= (uint8_t) (1u << st->arm7);
    interp_mark_granules(st, b, page, st->gmask[page]);
    interp_cw_page(st->ctx, page);
}

/* cpu4: literal folding, a rule of slice mode (exact mode never folds: its records are NooDS's instruction for
 * instruction). A record `ldr rd, [pc, #imm]` (word load, offset form, rd not the pc, the address word-aligned) becomes
 * `mov rd, #value` with the load's cycles when the literal
 *  - lies after the block's start in the block's own linear mapping, for the data map as for the fetch map
 *    (interp_g_rhost(a) == host + (a - pc): no TCM or other overlay between what a fetch and what a load sees), and
 *  - lies on a host page the block is listed in: the page of its first or its last instruction, or, when those are
 *    one page, the page after it (page1, the block's second list slot).
 * The literals' bytes (lit_off, lit_len: from the first folded literal to the end of the last) are then watched exactly
 * as the code's are: the pages are code pages (write-slow in both TLBs, Memory's writes call interp_code_write), the
 * granules are marked, a changed byte invalidates the block (interp_invalidate_range), and a map epoch change checks
 * their mapping with the code's (interp_blk_lits_ok). What the oracle loses with the load: a first touch of the
 * literal's 16 KB page no longer fills the TLB entry there (and no longer ends the batch and writes the CPU's time);
 * DEVNOTES "cpu4: literal folding". Returns the second page to list the block in, or page0 when none. */
int nds_cpu_litfold = 1;
int nds_cpu_join = 1;
static uint32_t interp_fold_literals(interp_cpu_t *st, interp_blk_t *b, interp_rec_t *x, int n, uint32_t page0, uint32_t pageE)
{
    uint32_t lo = 0, hi = 0, page1 = pageE;
    for (int i = 0; i < n; i++) {
        interp_rec_t *r = &x[i];
        uint16_t op = r->op == OP_COND || r->op == OP_SETPC ? r->op2 : r->op;
        if (op != OP_LDST || r->rn != 15 || r->rd >= 15 || (r->flags & IPF_NEG)) continue;   /* ldr rd, [pc, #+imm] */
        uint32_t a = interp_pcv(r) + r->imm, off = a - b->pc;
        if ((a & 3) || a < b->pc || off > 0xFFFCu - 4u) continue;
        const uint8_t *h = b->host + off;
        if (interp_host(st, a) != h || interp_g_rhost(st, a) != h) continue;
        int ok;
        uint32_t pg = interp_host_page(st, h, &ok), pg3 = interp_host_page(st, h + 3, &ok);
        if (!ok || pg != pg3) continue;
        if (pg != page0 && pg != page1) {
            if (page1 != page0 || pg != page0 + 1) continue;
            page1 = pg;                                        /* the block's free second slot takes the literal's page */
        }
        uint32_t v = (uint32_t) h[0] | (uint32_t) h[1] << 8 | (uint32_t) h[2] << 16 | (uint32_t) h[3] << 24;
        uint16_t mov = (uint16_t) (OP_ALU + (13 * 2 + 0) * 4 + 0);   /* mov rd, #imm: R[rd] = imm, no flag, NEXT() with cyc */
        if (r->cond != 14) { r->op = OP_COND; r->op2 = mov; } else { r->op = mov; r->op2 = 0; }
        r->flags = (uint8_t) ((r->flags & ~IPF_PC) | IPF_LIT);
        r->rn = 0;                                             /* (the ALU handler reads R[rn] whatever the op) */
        r->imm = v;
        if (!hi) lo = off, hi = off + 4;
        else { if (off < lo) lo = off; if (off + 4 > hi) hi = off + 4; }
    }
    if (hi) { b->lit_off = (uint16_t) lo; b->lit_len = (uint16_t) (hi - lo); }
    return page1;
}
int interp_blk_lits_ok(interp_cpu_t *st, const interp_blk_t *b)
{
    if (!b->lit_len) return 1;
    uint32_t a0 = b->pc + b->lit_off, a1 = a0 + b->lit_len - 4;
    const uint8_t *h0 = b->host + b->lit_off, *h1 = h0 + b->lit_len - 4;
    return interp_host(st, a0) == h0 && interp_g_rhost(st, a0) == h0 && interp_host(st, a1) == h1 && interp_g_rhost(st, a1) == h1;
}

/* decode the block at pc (thumb) into the cache; NULL if the code cannot be cached (unmapped, outside Memory) */
static interp_blk_t *interp_build_block(interp_cpu_t *st, uint32_t pc, uint32_t thumb, const uint8_t *host)
{
    int ok;
    uint32_t page0 = interp_host_page(st, host, &ok);
    if (!host || !ok) return 0;
    if (st->nblocks + 1 > st->maxblocks || st->nrecs + AN_MAX_INSNS + 1 > st->maxrecs) interp_flush(st);
    static an_rec_t abuf[AN_MAX_INSNS];
    an_block_t ab;
    int n = (nds_cpu_join && st->jit && st->ctx && st->ctx->slices ? an_scan_join : an_scan_block)
        (&ab, abuf, pc, (int) thumb, !st->arm7, interp_an_fetch, st);
#ifdef V35_POOL
    v35_decode(st, (unsigned) n + 1);
#endif
    uint32_t bi = st->nblocks++;
    interp_blk_t *b = &st->blocks[bi];
    interp_rec_t *x = &st->recs[st->nrecs];
    st->nrecs += (uint32_t) n + 1;
    uint32_t isize = thumb ? 2 : 4;
    for (int i = 0; i < n; i++) {
        uint32_t a = pc + (uint32_t) i * isize;
        interp_decode_one(st, &x[i], thumb ? abuf[i].hw : abuf[i].word, a, (int) thumb);
#ifdef IP_STATS
        x[i].regs = (uint16_t) (abuf[i].reads | abuf[i].writes);
#endif
    }
    memset(&x[n], 0, sizeof x[n]);
    x[n].op = OP_END;
    x[n].pc = pc + (uint32_t) n * isize;
    x[n].thumb = (uint8_t) thumb;
    b->key = pc | thumb;
    b->pc = pc;
    b->host = host;
    b->rec = x;
    b->count = (uint16_t) n;
    b->valid = 1;
    b->thumb = (uint8_t) thumb;
    b->epoch = *st->epoch;
    b->lit_off = b->lit_len = 0;
    uint32_t page1 = interp_host_page(st, host + (uint32_t) n * isize - 1, &ok);
    if (!ok) page1 = page0;
    if (nds_cpu_litfold && st->ctx && st->ctx->slices && st->core) page1 = interp_fold_literals(st, b, x, n, page0, page1);
    interp_link_page(st, bi, 0, page0);
    if (page1 != page0) interp_link_page(st, bi, 1, page1);
    else b->page[1] = b->page[0], b->pnext[1] = 0;
    uint32_t hk = interp_hash_key(b->key);
    b->hnext = st->htab[hk];
    st->htab[hk] = b;
    st->st.blocks_decoded++;
    st->st.records_decoded += (uint64_t) n;
    return b;
}

/* one uncached instruction (BIOS above 256 MB, unmapped code): a temporary record + END */
static const interp_rec_t *interp_uncached(interp_cpu_t *st, uint32_t pc, uint32_t thumb)
{
    uint32_t w = interp_g_fetch(st, pc, thumb ? 2 : 4);
    interp_decode_one(st, &st->tmp[0], w, pc, (int) thumb);
    memset(&st->tmp[1], 0, sizeof st->tmp[1]);
    st->tmp[1].op = OP_END;
    st->tmp[1].pc = pc + (thumb ? 2 : 4);
    st->tmp[1].thumb = (uint8_t) thumb;
    st->st.uncached++;
    return st->tmp;
}

/* the block for pc, or NULL when the code cannot be cached (then *tmp holds an uncached record) */
/* walk the hash chain: unlink invalid blocks, return the valid block for key in the current mapping */
static interp_blk_t *interp_find_slow(interp_cpu_t *st, uint32_t pc, uint32_t thumb)
{
    const uint8_t *host = interp_host(st, pc);
    uint32_t key = pc | thumb;
    interp_blk_t **pb = &st->htab[interp_hash_key(key)];
    while (*pb) {
        interp_blk_t *b = *pb;
        if (!b->valid) { *pb = b->hnext; continue; }
        if (b->key == key && b->host == host) {
            if (interp_blk_lits_ok(st, b)) { b->epoch = *st->epoch; return b; }
            /* cpu4: the code maps as before but a folded literal does not: the block is no longer what its bytes say */
            b->valid = 0;
            if (st->jit) jit_on_invalidate(st, (uint32_t) (b - st->blocks));
            st->st.invalidated_blocks++;
            *pb = b->hnext;
            continue;
        }
        pb = &b->hnext;
    }
    return interp_build_block(st, pc, thumb, host);
}

static inline interp_blk_t *interp_find(interp_cpu_t *st, uint32_t pc, uint32_t thumb)
{
    uint32_t key = pc | thumb;
    interp_blk_t *b = st->htab[interp_hash_key(key)];
    if (!(b && b->key == key && b->valid && b->epoch == *st->epoch)) b = interp_find_slow(st, pc, thumb);
#ifdef IP_STATS
    if (b) { st->st.blocks_entered++; st->st.block_len[b->count]++; }
#endif
    return b;
}

static inline interp_rec_t *interp_lookup(interp_cpu_t *st, uint32_t pc, uint32_t thumb)
{
    interp_blk_t *b = interp_find(st, pc, thumb);
    return b ? b->rec : (interp_rec_t *) interp_uncached(st, pc, thumb);
}

/* a direct branch or a block end: follow the record's link when its block is still valid in this map epoch */
static inline interp_rec_t *interp_follow(interp_cpu_t *st, interp_rec_t *x, uint32_t pc, uint32_t thumb)
{
    interp_blk_t *b = x->link;
    if (b && b->valid && b->epoch == *st->epoch && b->key == (pc | thumb)) {
#ifdef IP_STATS
        st->st.blocks_entered++; st->st.block_len[b->count]++; st->st.links_followed++;
#endif
        return b->rec;
    }
    b = interp_find(st, pc, thumb);
    if (!b) return (interp_rec_t *) interp_uncached(st, pc, thumb);
    if (x < st->tmp || x >= st->tmp + 4) x->link = b;
    return b->rec;
}

/* snapshot of NooDS's pipeline: the two words NooDS already fetched run before memory is read again */
static interp_rec_t *interp_run_snapshot(interp_cpu_t *st, uint32_t thumb)
{
    for (int k = 0; k < 2; k++) interp_decode_one(st, &st->tmp[k], st->snap_word[k], st->snap_pc[k], (int) thumb);
    memset(&st->tmp[2], 0, sizeof st->tmp[2]);
    st->tmp[2].op = OP_END;
    st->tmp[2].pc = st->snap_pc[1] + (thumb ? 2 : 4);
    st->tmp[2].thumb = (uint8_t) thumb;
    st->snap_n = 0;
    return st->tmp;
}

static interp_rec_t *interp_resume(interp_cpu_t *st)
{
    uint32_t thumb = (st->cpsr >> 5) & 1;
    if (st->refetch) { st->refetch = 0; st->resume = 0; }
    if (st->snap_n) {
        if (st->snap_pc[0] == st->next_pc) return interp_run_snapshot(st, thumb);
        st->snap_n = 0;
    }
    if (st->resume) return (interp_rec_t *) st->resume;
    return interp_lookup(st, st->next_pc, thumb);
}

/* ---------------------------------------------------------------- invalidation ------------------------------- */
static int interp_overlaps(const uint8_t *a, int na, const uint8_t *b, int nb)
{
    return a && b && a < b + nb && b < a + na;
}

/* the pipeline of CPU c holds the words at next_pc and next_pc + size; a store into them is not seen by NooDS
 * until both have run (interpreter.cpp:200-214): keep the old words */
static void interp_maybe_snapshot(interp_cpu_t *st, const uint8_t *h, int size)
{
    if (st->snap_n) return;
    uint32_t thumb = (st->cpsr >> 5) & 1, isz = thumb ? 2 : 4;
    const uint8_t *p0 = interp_host(st, st->next_pc), *p1 = interp_host(st, st->next_pc + isz);
    if (!interp_overlaps(h, size, p0, (int) isz) && !interp_overlaps(h, size, p1, (int) isz)) return;
    for (int k = 0; k < 2; k++) {
        const uint8_t *p = k ? p1 : p0;
        uint32_t v = 0;
        if (p) for (uint32_t i = 0; i < isz; i++) v |= (uint32_t) p[i] << (8 * i);
        else v = interp_g_fetch(st, st->next_pc + k * isz, (int) isz);
        st->snap_word[k] = v;
        st->snap_pc[k] = st->next_pc + k * isz;
    }
    st->snap_n = 2;
    st->refetch = 1;
    st->st.snapshots++;
}

/* invalidate this CPU's blocks of host page p that overlap [h, h + size); prune invalid blocks from the page's
 * list and recompute its granule mask */
static void interp_invalidate_range(interp_cpu_t *st, uint32_t page, const uint8_t *h, int size)
{
    uint32_t *link = &st->page_head[page], bi = *link, mask[4] = { 0, 0, 0, 0 };
    int n = 0, any = 0;
    while (bi) {
        interp_blk_t *b = &st->blocks[bi - 1];
        int slot = b->page[0] == page ? 0 : 1;
        uint32_t next = b->pnext[slot];
        if (b->valid && (interp_overlaps(b->host, (int) interp_blk_bytes(b), h, size) ||
                         (b->lit_len && interp_overlaps(b->host + b->lit_off, b->lit_len, h, size)))) {
            b->valid = 0;
            if (st->jit) jit_on_invalidate(st, (uint32_t) (bi - 1));   /* M4 JIT: its entry leads to the dispatcher */
            n++;
            if (st->next_pc - b->pc < interp_blk_bytes(b) && b->thumb == ((st->cpsr >> 5) & 1)) st->refetch = 1;
        }
        if (!b->valid) *link = next;
        else { interp_mark_granules(st, b, page, mask); link = &b->pnext[slot]; any = 1; }
        bi = next;
    }
    memcpy(st->gmask[page], mask, sizeof mask);
    interp_cw_page(st->ctx, page);
    if (!any && st->codepages[page]) {
        st->codepages[page] &= (uint8_t) ~(1u << st->arm7);
        if (!st->codepages[page]) interp_g_code_page(st->ctx, page);   /* no code left: may be write-fast again */
    }
    if (n) {
        st->st.invalidated_blocks += (uint64_t) n;
        st->st.invalidations++;
    }
}

void interp_code_write(interp_ctx_t *ctx, uint8_t *h, int size, uint32_t value)
{
    /* an identical rewrite changes nothing: no invalidation (DESIGN 2.1, memhooks.S:465-470) */
    uint32_t old = 0;
    for (int i = 0; i < size; i++) old |= (uint32_t) h[i] << (8 * i);
    uint32_t mask = size == 4 ? 0xFFFFFFFFu : (1u << (8 * size)) - 1;
    if (((old ^ value) & mask) == 0) return;
    interp_cpu_t *s0 = &ctx->cpu[0];
    int ok;
    uint32_t page = interp_host_page(s0, h, &ok);
    if (!ok) return;
    uint32_t g = (uint32_t) ((uintptr_t) (h - s0->membase) >> 5) & 127;
    for (int c = 0; c < 2; c++) {
        interp_cpu_t *st = &ctx->cpu[c];
        interp_maybe_snapshot(st, h, size);
        if ((ctx->codepages[page] & (1u << c)) && (st->gmask[page][g >> 5] >> (g & 31) & 1))
            interp_invalidate_range(st, page, h, size);
    }
}

/* Memory::updateMap9/7 (memory.cpp:200, 290): NooDS refreshes its fetch pointer at the end (getOpcode16), so code
 * after the two pipeline words comes through the new map; the pipeline words keep the old mapping */
void interp_map_begin(interp_ctx_t *ctx)
{
    if (ctx->map_depth++) return;
    for (int c = 0; c < 2; c++) {
        interp_cpu_t *st = &ctx->cpu[c];
        uint32_t thumb = (st->cpsr >> 5) & 1, isz = thumb ? 2 : 4;
        ctx->map_old_pc[c] = st->next_pc;
        ctx->map_old_thumb[c] = thumb;
        for (int k = 0; k < 2; k++) {
            const uint8_t *p = interp_host(st, st->next_pc + k * isz);
            ctx->map_old_host[c][k] = p ? (uint32_t) (uintptr_t) (p - st->membase) : 0xFFFFFFFFu;
            uint32_t v = 0;
            if (p) for (uint32_t i = 0; i < isz; i++) v |= (uint32_t) p[i] << (8 * i);
            ctx->map_old_word[c][k] = v;
        }
    }
}

void interp_map_end(interp_ctx_t *ctx)
{
    if (--ctx->map_depth) return;
    ctx->epoch++;   /* every cached block re-checks its host address once */
    ctx->cpu[0].jit_resume = ctx->cpu[1].jit_resume = 0;   /* (M4 JIT stage 3: the next slices start in C, which runs
                                                            * jit_epoch; the assembler driver no longer reads the epoch) */
    for (int c = 0; c < 2; c++) {
        interp_cpu_t *st = &ctx->cpu[c];
        uint32_t thumb = ctx->map_old_thumb[c], isz = thumb ? 2 : 4;
        int changed = 0;
        for (int k = 0; k < 2; k++) {
            const uint8_t *p = interp_host(st, ctx->map_old_pc[c] + k * isz);
            uint32_t o = p ? (uint32_t) (uintptr_t) (p - st->membase) : 0xFFFFFFFFu;
            if (o != ctx->map_old_host[c][k]) changed = 1;
        }
        if (changed) st->refetch = 1;   /* the code under the next instructions moved: look it up again */
        if (changed && !st->snap_n && ctx->map_old_host[c][0] != 0xFFFFFFFFu && ctx->map_old_host[c][1] != 0xFFFFFFFFu) {
            for (int k = 0; k < 2; k++) {
                st->snap_word[k] = ctx->map_old_word[c][k];
                st->snap_pc[k] = ctx->map_old_pc[c] + k * isz;
            }
            st->snap_n = 2;
            st->st.snapshots++;
        }
    }
}

/* ---------------------------------------------------------------- exceptions --------------------------------- */
/* NooDS exception() without HLE (interpreter.cpp:281-293): new mode with the old CPSR saved, ARM state, IRQs off.
 * lr: NooDS's r15 + ((spsr & T) >> 4): next + 4 for an interrupt, pc + 4 (ARM) / pc + 2 (Thumb) for a SWI */
void interp_exception(interp_cpu_t *st, uint32_t vector, uint32_t lr)
{
    static const uint8_t modes[] = { 0x13, 0x1B, 0x13, 0x17, 0x17, 0x13, 0x12, 0x11 };
    interp_set_cpsr(st, (st->cpsr & ~0x3Fu) | 0x80u | modes[vector >> 2], 1);
    st->r[14] = lr;
    st->next_pc = (interp_g_exception_addr(st) + vector) & ~3u;
    st->resume = 0;
    st->refetch = 1;
    st->snap_n = 0;
    st->jumped = 1;
}

/* NooDS handleHleIrq (interpreter.cpp:426-437): IRQ mode, push r0-r3, r12, lr, call the handler at [DTCM+0x3FFC]
 * (ARM7: [0x3FFFFFC]) with LR = the HLE return word; the cycles it returns are dropped by interrupt() */
void interp_hle_irq(interp_cpu_t *st)
{
    uint32_t next = st->next_pc;
    interp_set_cpsr(st, (st->cpsr & ~0x3Fu) | 0x80u | 0x12u, 1);
    st->r[14] = next + 4;
    /* stmdbW r13!, {r0-r3, r12, r14} (transfer.cpp stmdbW: r13 is not in the list, no early writeback) */
    uint32_t addr = st->r[13] - 24;
    static const uint8_t regs[6] = { 0, 1, 2, 3, 12, 14 };
    for (int i = 0; i < 6; i++) { interp_hle_w32(st, addr, st->r[regs[i]]); addr += 4; }
    st->r[13] = addr - 24;
    st->r[14] = st->arm7 ? 0x00000000u : 0xFFFF0000u;
    st->next_pc = interp_hle_r32(st, interp_g_hle_irq_vector(st)) & ~3u;
    st->resume = 0;
    st->refetch = 1;
    st->snap_n = 0;
    st->jumped = 1;
}

/* ---------------------------------------------------------------- the driver -------------------------------- */
/* M3c-1: one function holds both CPUs' handlers (interp_run.h included twice) and NooDS's run loops
 * (interpreter.cpp runCoreNds / runCoreSingle, as BlkGlue::run_nds / run_single did in C++ until M3c-1): a switch
 * between the CPUs stores one CPU's {cpsr, c, resume, next_pc} (the body's exit) and loads the other's (IP_ENTER),
 * with no call, prologue or epilogue. mode IPD_ONE9 / IPD_ONE7 runs one batch from t below lim and returns the start
 * time of its last instruction (interp_run9/7: tests and lockstep); IPD_NDS / IPD_SINGLE9 / IPD_SINGLE7 run the core
 * until NooDS's `running` flag drops (interp_g_running), the events through interp_g_tasks. The event head, the
 * global and the two CPUs' cycle counters are read through ctx pointers (glue: blk_attach). */
#define IP_HELPERS_ONLY
#include "interp_run.h"
#undef IP_HELPERS_ONLY
enum { IPD_ONE9, IPD_ONE7, IPD_NDS, IPD_SINGLE9, IPD_SINGLE7, IPD_SNDS, IPD_SSINGLE9, IPD_SSINGLE7 };
enum { PH_RET, PH_NDS9, PH_NDS7, PH_SINGLE, PH_S9, PH_S7, PH_SS };

static uint32_t interp_drive(interp_ctx_t *x, int mode, uint32_t t0, uint32_t lim0)
{
    /* the locals the bodies use; nothing else stays live across them (x, the phase, the single CPU and the last
     * start time live in the context), so the bodies get the registers they had as separate functions */
    interp_cpu_t *st;
    uint32_t *R;
    interp_tlbe_t *TL;
    uintptr_t TB;
    uint32_t cpsr, c, tl, d, lim;
#ifdef IP_COUNT_INSNS
    uint32_t ni;
#endif
#ifdef IP_STATS
    uint32_t t;
#define IP_SET_T(T) (t = (T))
#else
#define IP_SET_T(T) ((void) 0)
#endif
    interp_rec_t *rec;
#define IP_ENTERX(S, T, LIM, PH, LBL) do { st = (S); x->phase = (PH); R = st->r; TL = st->tlb; TB = INTERP_TLB_BASE(st); \
        cpsr = st->cpsr; c = (T); IP_SET_T(c); NI_RESET(); d = 0; lim = (LIM); goto LBL; } while (0)
#define IP_ENTER9(T, LIM, PH) IP_ENTERX(&x->cpu[0], T, LIM, PH, p9_entry)
#define IP_ENTER7(T, LIM, PH) IP_ENTERX(&x->cpu[1], T, LIM, PH, p7_entry)
#define IP_ENTER(S, T, LIM, PH) do { if (!(S)->arm7) IP_ENTER9(T, LIM, PH); else IP_ENTER7(T, LIM, PH); } while (0)
#define MIN2(a, b) ((a) < (b) ? (a) : (b))
#ifdef IP_COUNT_INSNS
#define NI_INC() (ni++)
#define NI_FOLD() (st->insns += ni)
#define NI_RESET() (ni = 0)
#else
#define NI_INC() ((void) 0)
#define NI_FOLD() ((void) 0)
#define NI_RESET() ((void) 0)
#endif

    /* the two bodies' dispatch tables (interp_run.h with IP_TABLE), handed to the CPU states for DISPATCH */
#define IP_TABLE
#define IP_PFX p9_
#include "interp_run.h"
#undef IP_PFX
#define IP_PFX p7_
#include "interp_run.h"
#undef IP_PFX
#undef IP_TABLE
    x->cpu[0].tab = p9_L;
    x->cpu[1].tab = p7_L;
    switch (mode) {
    case IPD_ONE9: IP_ENTER9(t0, lim0, PH_RET);
    case IPD_ONE7: IP_ENTER7(t0, lim0, PH_RET);
    case IPD_NDS: goto nds_top;
    case IPD_SNDS: goto snds_top;
    case IPD_SSINGLE9: case IPD_SSINGLE7: x->single = mode == IPD_SSINGLE7; goto ssingle_top;
    default: x->single = mode == IPD_SINGLE7; goto single_top;
    }

    /* M3c-2 slices (DESIGN 2.1 "Interleave"): the ARM9 runs from the slice start to the deadline D = min(next event,
     * start + quantum): the slice ends only at a check point (OP_S_*, interp_branch.h) whose time is at or past D or
     * the next event (read live there), or after a store that shortens it (IPC, WRAMCNT, HALTCNT: interp.h
     * interp_store_ends_slice; IE/IF/IME until M4 stage 4), a halt or a CP15 write other than the c7 operations; then
     * the ARM7 catches up to the ARM9's time (or the next event) the same way; then the events that are due. lim is
     * ~0 in this mode, so an ordinary instruction never ends a batch; a slow path still sets lim = 0 and the driver
     * goes on with the same CPU and deadline, so where a slice ends depends only on the guest code, the times and
     * the events, never on batch, block, TLB or cache boundaries. */
snds_top:
    if (!interp_g_running(x)) return 0;
snds_loop: {
        uint32_t g = *x->g, e = *x->ev, c9 = *x->cyc[0];
        if (e <= g) { interp_g_tasks(x); goto snds_top; }
        uint32_t dd = g + x->quantum;
        x->sl_g = g;
        x->cpu[0].dl = e < dd ? e : dd;
        if (c9 < x->cpu[0].dl) IP_ENTER9(c9 > g ? c9 : g, ~0u, PH_S9);
        goto snds_arm7;
    }
snds_arm7: {
        uint32_t c9 = *x->cyc[0], e = *x->ev, c7 = *x->cyc[1], t7 = c9 < e ? c9 : e;
        x->cpu[1].dl = t7;
        if (c7 < t7) IP_ENTER7(c7 > x->sl_g ? c7 : x->sl_g, ~0u, PH_S7);
        *x->g = MIN2(c9, c7);
        goto snds_loop;
    }
ssingle_top:
    if (!interp_g_running(x)) return 0;
    if (*x->g < *x->cyc[x->single]) *x->g = *x->cyc[x->single];
ssingle_loop:
    if (*x->ev > *x->cyc[x->single]) { x->cpu[x->single].dl = *x->ev; IP_ENTER(&x->cpu[x->single], *x->g, ~0u, PH_SS); }
    interp_g_tasks(x);
    goto ssingle_top;

    /* runCoreNds (interpreter.cpp:151-163) in batches: the ARM9 runs while its next start is <= the ARM7's and below
     * the next event; at a tie it runs one instruction and the ARM7 follows at the same time; the ARM7 runs while its
     * next start is below the ARM9's and the next event. Every slow path ends a batch (lim = 0). */
nds_top:
    if (!interp_g_running(x)) return 0;
nds_loop: {
        uint32_t g = *x->g, e = *x->ev, c9 = *x->cyc[0], c7 = *x->cyc[1];
        if (e <= g) { interp_g_tasks(x); goto nds_top; }
        if (g >= c9) {
            uint32_t l = 0;
            if (g < c7) l = c7 >= e ? e : c7 + 1;
            IP_ENTER9(g, l, PH_NDS9);
        }
        if (g >= c7) IP_ENTER7(g, MIN2(c9, e), PH_NDS7);
        *x->g = MIN2(c9, c7);
        goto nds_loop;
    }

    /* runCoreSingle (interpreter.cpp:130-149): the one awake CPU runs to the next event */
single_top:
    if (!interp_g_running(x)) return 0;
    if (*x->g < *x->cyc[x->single]) *x->g = *x->cyc[x->single];
single_loop:
    if (*x->ev > *x->cyc[x->single]) IP_ENTER(&x->cpu[x->single], *x->g, *x->ev, PH_SINGLE);
    interp_g_tasks(x);
    goto single_top;

drv_after:   /* a body's exit: st is the CPU that ran, tl the start of its last instruction */
    x = st->ctx;
    /* The exact phases are the switch's three cases, as in M3c-1; the slice phases and PH_RET go through its
     * default. With all seven phases as cases GCC 14 made the switch a byte jump table whose base it kept in a stack
     * slot, refilled from a literal pool at every IP_ENTER: one literal load (a D-read of a code line), a stack
     * store, a stack load and a table load more per batch in exact mode, +35K literal loads and +16.5K D-read misses
     * a frame on MKDS (DEVNOTES "CPU track: stage 2 fix-up"). A range test before the switch instead cost a cmp and
     * a branch per batch (+56K instructions a frame on NSMB). Keep three cases, or check the code for
     * `add pc, pc, rN, lsl #2` after the load of x->phase. */
    switch (x->phase) {
    case PH_NDS9: {
        uint32_t c7 = *x->cyc[1];
        *x->cyc[0] = st->c;
        if (tl >= c7) { *x->g = tl; IP_ENTER7(tl, 0, PH_NDS7); }
        *x->g = MIN2(st->c, c7);
        goto nds_loop;
    }
    case PH_NDS7:
        *x->cyc[1] = st->c;
        *x->g = MIN2(*x->cyc[0], st->c);
        goto nds_loop;
    case PH_SINGLE:
        *x->cyc[x->single] = *x->g = st->c;
        goto single_loop;
    default:
        break;
    }
    if (x->phase == PH_RET) return tl;
    if (x->phase == PH_SS) {
        *x->cyc[x->single] = *x->g = st->c;
        if (!st->hit && !st->shorten) IP_ENTER(&x->cpu[x->single], st->c, ~0u, PH_SS);
        st->hit = st->shorten = 0;
        goto ssingle_loop;
    }
    /* PH_S9, PH_S7 */
    *x->cyc[st->arm7] = st->c;
    if (!st->hit && !st->shorten) {                  /* a slow path ended the batch: same CPU, same slice */
        if (!st->arm7) IP_ENTER9(st->c, ~0u, PH_S9);
        IP_ENTER7(st->c, ~0u, PH_S7);
    }
    st->hit = st->shorten = 0;
    if (!st->arm7) goto snds_arm7;
    *x->g = MIN2(*x->cyc[0], st->c);
    goto snds_loop;

#define IP_ARM7 0
#define IP_PFX p9_
#include "interp_run.h"
#undef IP_ARM7
#undef IP_PFX
#define IP_ARM7 1
#define IP_PFX p7_
#include "interp_run.h"
#undef IP_ARM7
#undef IP_PFX
#undef IP_ENTER
#undef IP_ENTERX
#undef IP_ENTER9
#undef IP_ENTER7
#undef IP_SET_T
#undef MIN2
#undef NI_INC
#undef NI_FOLD
#undef NI_RESET
}

interp_blk_t *interp_jit_find(interp_cpu_t *st, uint32_t pc, uint32_t thumb) { return interp_find(st, pc, thumb); }   /* M4 JIT */
interp_blk_t *interp_jit_peek(interp_cpu_t *st, uint32_t pc, uint32_t thumb)   /* M4 JIT stage 2: interp_find's fast path alone */
{
    uint32_t key = pc | thumb;
    interp_blk_t *b = st->htab[interp_hash_key(key)];
    return b && b->key == key && b->valid && b->epoch == *st->epoch ? b : 0;
}
uint32_t interp_jit_alu(const interp_rec_t *x, const uint32_t *R, uint32_t *cpsr) { return interp_alu_generic(x, R, cpsr); }   /* M4 JIT */
uint32_t interp_run9(interp_cpu_t *st, uint32_t t, uint32_t lim) { return interp_drive(st->ctx, IPD_ONE9, t, lim); }
uint32_t interp_run7(interp_cpu_t *st, uint32_t t, uint32_t lim) { return interp_drive(st->ctx, IPD_ONE7, t, lim); }
void interp_run_nds_c(interp_ctx_t *x)
{
    if (x->jit) { jit_run_nds(x); return; }       /* M4 JIT: its own copy of the slice loops (src/core/jit/jit.c) */
    interp_drive(x, x->slices ? IPD_SNDS : IPD_NDS, 0, 0);
}
void interp_run_single_c(interp_ctx_t *x, int arm7)
{
    if (x->jit) { jit_run_single(x, arm7); return; }   /* M4 JIT */
    interp_drive(x, x->slices ? (arm7 ? IPD_SSINGLE7 : IPD_SSINGLE9) : (arm7 ? IPD_SINGLE7 : IPD_SINGLE9), 0, 0);
}
