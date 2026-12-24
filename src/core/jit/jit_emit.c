/* M4 JIT emitter: the block interpreter's records (interp.h interp_rec_t) to host ARM words. Every record is either
 * translated (jit_rec_native != 0) or becomes a call of the interpreter for that one record (stub_fallback), so
 * what is not handled here is still correct. The rules each translation follows are the interpreter's handlers
 * (interp_run.h, interp_branch.h), which follow NooDS; the JIT fuzz (tests/suites/jit_fuzz) and lockstep compare.
 *
 * Cycles: e->pend holds the cycles of the records emitted so far that r12 has not been charged (a failed
 * condition costs 1, so a conditional record adds 1 here and its body subtracts the rest); every exit subtracts
 * pend + its own cost; a call of the interpreter is preceded by a subtraction and restarts pend at 0. The C paths
 * of the stubs get pend from the same rule (jit_static_cycles, jit.c jit_site).
 * Nothing emitted here changes the host flags except the guest's own instructions. */
#include <stddef.h>
#include <string.h>
#include "jit_int.h"
#include "jit_prof.h"
#include "../cpu/cpu_select.h"

#define R11_OFF(f) ((uint32_t) offsetof(interp_cpu_t, f))
#define AL 14u
static const int8_t jit_pin[17] = { 4, 5, 6, 7, 8, 9, -1, -1, -1, -1, -1, -1, -1, -1, 10, -1, -1 };

enum { JC_FALL = 0, JC_NOP, JC_ALU, JC_NEG, JC_MUL, JC_MULL, JC_DSP, JC_Q, JC_CLZ, JC_MRS, JC_MSR, JC_BLPFX,
       JC_B, JC_BL, JC_BLX, JC_BLSFX, JC_BLXSFX, JC_LDST, JC_HALF, JC_BX, JC_BLXR, JC_LDPC, JC_ALUPC, JC_LDM, JC_STM,
       JC_BLSFX_IND, JC_MSRC, JC_MCR7, JC_MRSS, JC_MSRS, JC_ERET, JC_HLERET, JC_LIT, JC_SWI7, JC_HALT };

typedef struct {
    jit_out_t *o;
    interp_cpu_t *st;
    const interp_blk_t *b;
    uint32_t pend, sh;
    int fallthrough;           /* the last translated record has a sequential successor */
    int leaves;               /* the record being emitted always leaves the block when it executes */
    /* Conditional exits that need an out-of-line target sequence. */
    struct { uint32_t at, cycles, target, flags, lr, tflip; uint8_t has_lr; } ex[JIT_MAX_EXITS];
    uint32_t nex;
    int temp;                 /* unpinned guest value also in r0, or -1 */
} E;

static inline void W(E *e, uint32_t w) { jit_out_t *o = e->o; if (o->n < o->max) o->w[o->n++] = w; else o->fail = 1; }
static inline uint32_t HERE(E *e) { return e->o->addr + 4 * e->o->n; }

static int enc_imm(uint32_t v, uint32_t *enc)
{
    for (uint32_t r = 0; r < 16; r++) {
        uint32_t x = r ? (v << (2 * r)) | (v >> (32 - 2 * r)) : v;
        if (x < 256) { *enc = (r << 8) | x; return 1; }
    }
    return 0;
}
/* the lowest 8-bit chunk of v at an even bit position (an ARM immediate) */
static uint32_t low_chunk(uint32_t v)
{
    uint32_t p = (uint32_t) __builtin_ctz(v) & ~1u;
    return v & (0xFFu << p);
}
static void emit_const(E *e, uint32_t cond, uint32_t rd, uint32_t v)
{
    uint32_t enc = 0;
    if (enc_imm(v, &enc)) { W(e, cond << 28 | 0x03A00000u | rd << 12 | enc); return; }
    if (enc_imm(~v, &enc)) { W(e, cond << 28 | 0x03E00000u | rd << 12 | enc); return; }
    int first = 1;
    while (v) {
        uint32_t c = low_chunk(v);
        enc_imm(c, &enc);
        W(e, cond << 28 | (first ? 0x03A00000u : 0x03800000u | rd << 16) | rd << 12 | enc);
        v &= ~c;
        first = 0;
    }
}
/* rd = rn + v (any v) */
static void emit_addi(E *e, uint32_t cond, uint32_t rd, uint32_t rn, uint32_t v)
{
    uint32_t enc = 0, neg = 0u - v;
    if (!v) { if (rd != rn) W(e, cond << 28 | 0x01A00000u | rd << 12 | rn); return; }
    uint32_t op = 0x02800000u;                                /* add */
    if (!enc_imm(v, &enc) && (enc_imm(neg, &enc) || neg < v)) { op = 0x02400000u; v = neg; }   /* sub */
    while (v) {
        uint32_t c = low_chunk(v);
        enc_imm(c, &enc);
        W(e, cond << 28 | op | rn << 16 | rd << 12 | enc);
        v &= ~c;
        rn = rd;
    }
}
static void emit_sub12(E *e, uint32_t cond, uint32_t n) { emit_addi(e, cond, 12, 12, 0u - n); }
static inline void emit_ldr(E *e, uint32_t cond, uint32_t rd, uint32_t off) { W(e, cond << 28 | 0x059B0000u | rd << 12 | off); }
static inline void emit_str(E *e, uint32_t cond, uint32_t rd, uint32_t off) { W(e, cond << 28 | 0x058B0000u | rd << 12 | off); }
static inline void emit_mov(E *e, uint32_t cond, uint32_t rd, uint32_t rm) { if (rd != rm) W(e, cond << 28 | 0x01A00000u | rd << 12 | rm); }
/* a bl to this arena's copy of a stub (always in reach; a failed check fails the compile, which is fatal) */
static inline void emit_bl(E *e, int stub)
{
    uint32_t to = e->st->jit->stub[stub];
    if (!jit_b_reach(HERE(e), to)) e->o->fail = 1;
    W(e, jit_enc_b(AL, 1, HERE(e), to));
}

/* guest register g (15 = pcv, 16 = pcv + 4) readable in a host register: its pinned one, or scratch loaded */
static uint32_t src_reg(E *e, const interp_rec_t *x, uint32_t g, uint32_t scratch)
{
    if (g >= 15) { emit_const(e, AL, scratch, interp_pcv(x) + (g == 16 ? 4u : 0u)); return scratch; }
    if (jit_pin[g] >= 0) return (uint32_t) jit_pin[g];
    emit_ldr(e, AL, scratch, 4 * g);
    return scratch;
}
static void put_reg(E *e, uint32_t cond, uint32_t g, uint32_t h)   /* guest g = host h */
{
    if (jit_pin[g] >= 0) emit_mov(e, cond, (uint32_t) jit_pin[g], h);
    else emit_str(e, cond, h, 4 * g);
}

static inline uint32_t rec_op(const interp_rec_t *x) { return x->op == OP_COND || x->op == OP_SETPC ? x->op2 : x->op; }

/* ---------------------------------------------------------------- the ARM7's table SWIs (dec05 arm7) --------- */
/* SWI 0x1B (GetPitchTable) and 0x1C (GetVolumeTable) of the ARM7's HLE BIOS: the SDK's sound code calls each 33 to 37
 * times a frame (Platinum, NSMB, MKDS), each about 2,400 model cycles through stub_fallback, jit_c_fallback, jit_sys,
 * interp_g_swi and HleBios::execute. Translated instead as the table read it is (emit_swi7). The table is the SWI's own
 * values (hle_bios.cpp hle_bios_swi7_table: got from its function for every r0 below its clamp), the SWI number is the
 * record's (HleBios::execute reads the same byte: the comment of the instruction at pc, whose block is invalidated if it
 * changes), the BIOS is checked when the block is translated (an ARM7 without HLE BIOS, or GBA mode's table, keeps the
 * C case; a mode change remaps the ARM7's memory, after which every block re-checks its host address). jitswi7=0: the
 * C case as before. */
int nds_jit_swi7 = 1;
const void *hle_bios_swi7_table(void *core, uint32_t num, uint32_t *n, uint32_t *esize, uint32_t *cycles);
static const void *jit_swi7_table(const interp_cpu_t *st, const interp_rec_t *x, uint32_t *n, uint32_t *es, uint32_t *cy)
{
    if (!nds_jit_swi7 || !st->arm7 || !st->core) return 0;
    /* the comment byte HleBios::execute reads: a Thumb record's word is its ARM form (thumb2arm: swi #n -> 0xEFnn0000) */
    uint32_t w = x->word, num;
    if ((w & 0x0F000000u) == 0x0F000000u) num = (w >> 16) & 0xFFu;
    else if (x->thumb && (w & 0xFF00u) == 0xDF00u) num = w & 0xFFu;
    else return 0;
    const void *t = hle_bios_swi7_table(st->core, num, n, es, cy);
    return t && *n && (*es == 1 || *es == 2) ? t : 0;
}

/* ---------------------------------------------------------------- halts (dec06 cpucuts item 1) -------------- */
/* The ARM9's wait for interrupt (MCR p15, c7,c0,4 / c7,c8,2: Cp15::write's only effect is interpreter[0].halt(0),
 * cp15.cpp:91-94) and the ARM7's HLE BIOS halt (SWI 0x06 through swiTable7: swiHalt's only effect is
 * interpreter[1].halt(0), and it returns 3 cycles, hle_bios.cpp:179-183). jit_sys's C case for them (stub_fallback,
 * jit_c_fallback, JSYNC, interp_g_cp15_write or interp_g_swi -> HleBios::execute, then shorten: the slice ends after
 * the record, and the driver's C path for JX_RESUME) cost about 4,000 model cycles a halt on Twinleaf. emit_halt does
 * the same in translated code: Core::globalCycles = the record's start (JSYNC's time), Interpreter::halt(0) called
 * directly, then the slice's deadline and limit set to that start, so the record's checked exit to the next
 * instruction always ends the slice there (linked: the target's checked entry sees r12 < 0, stub_hit; unlinked:
 * jit_step_post's JE_CHECK test, c >= dl), at the same time c = start + the record's cycles, with the same next_pc,
 * as shorten ends it. 1 = the MCR, 2 = the SWI (*cy its cycles), 0 = the C case. Unconditional records only; not under
 * lockstep (the shadow interpreter's slice ends by shorten, which the compare tells from hit). */
int nds_jit_cut = JCUT_HALT;
uint32_t hle_bios_swi7_halt(void *core, uint32_t num);
uint32_t interp_g_halt_fn(void);
static int jit_halt_kind(const interp_cpu_t *st, const interp_rec_t *x, uint32_t *cy)
{
    uint32_t op = rec_op(x), w = x->word;
    if (!(nds_jit_cut & JCUT_HALT) || nds_jit_lockstep || x->cond != AL || x->op == OP_COND || !st->noods) return 0;
    if (op == OP_MCR) {
        uint32_t cn = (w >> 16) & 15, cm = w & 15, cp = (w >> 5) & 7;   /* (interp_g_cp15_write's fields) */
        if (st->arm7 || cn != 7 || !((cm == 0 && cp == 4) || (cm == 8 && cp == 2))) return 0;
        *cy = jit_rec_cycles(st, x);
        return 1;
    }
    if ((op == OP_SWI || op == OP_S_SWI) && st->arm7 && st->core) {
        uint32_t num;   /* the comment byte HleBios::execute reads (as jit_swi7_table decodes it) */
        if ((w & 0x0F000000u) == 0x0F000000u) num = (w >> 16) & 0xFFu;
        else if (x->thumb && (w & 0xFF00u) == 0xDF00u) num = w & 0xFFu;
        else return 0;
        *cy = hle_bios_swi7_halt(st->core, num);
        return *cy ? 2 : 0;
    }
    return 0;
}

/* ---------------------------------------------------------------- what is translated ------------------------ */
static int classify(const interp_cpu_t *st, const interp_blk_t *b, uint32_t i)
{
    const interp_rec_t *x = &b->rec[i];
    uint32_t op = rec_op(x), w = x->word, m = (uint32_t) nds_jit_native;
    int arm7 = st->arm7;
    if (!m) return JC_FALL;
    if (x->flags & IPF_LIT) return (m & 1) ? JC_LIT : JC_FALL;   /* cpu4: a folded literal (its word is still the load's) */
    if (op >= OP_ALU && op < OP_LDST) {
        uint32_t k = op - OP_ALU, aluop = k >> 3, s = (k >> 2) & 1, kind = k & 3;
        if (!(m & 1)) return JC_FALL;
        if (((w >> 21) & 15) != aluop || ((w >> 20) & 1) != s) return JC_FALL;
        if (kind == 0 ? !(w & (1u << 25)) : (w & (1u << 25))) return JC_FALL;
        if (kind == 3 ? (w & 0x90) != 0x10 : kind ? (w & 0x10) != 0 : 0) return JC_FALL;
        if (aluop == 7 && s) return JC_FALL;                  /* NooDS's RSCS keeps C and V set (alu.cpp:527) */
        if (!(aluop >= 8 && aluop <= 11) && x->rd >= 15) return JC_FALL;
        return JC_ALU;
    }
    if (op >= OP_LDST && op < OP_SLICE) {
        uint32_t k = op >= OP_HALF ? op - OP_HALF : op - OP_LDST, mode = (k / 2) % 3;
        int load = op >= OP_HALF ? k / 6 != 1 : !((k / 6) & 1);
        if (!(m & 4)) return JC_FALL;
        if (load && x->rd >= 15) return JC_FALL;
        if (mode && x->rn >= 15) return JC_FALL;
        if (op < OP_HALF && (k & 1) && (w & 0x10)) return JC_FALL;
        return op >= OP_HALF ? JC_HALF : JC_LDST;
    }
    switch (op) {
    case OP_NOP: return (m & 1) ? JC_NOP : JC_FALL;
    case OP_NEG_T: return (m & 1) ? JC_NEG : JC_FALL;
    case OP_BL_PREFIX: return (m & 1) ? JC_BLPFX : JC_FALL;
    case OP_MUL:
        if (!(m & (arm7 ? 32 : 1)) || ((w >> 16) & 15) == 15) return JC_FALL;
        return JC_MUL;
    case OP_MULL: {
        uint32_t lo = (w >> 12) & 15, hi = (w >> 16) & 15;
        if (!(m & (arm7 ? 32 : 1)) || lo == hi || lo == 15 || hi == 15) return JC_FALL;
        return JC_MULL;
    }
    case OP_BX: case OP_S_BX: return (m & 8) ? JC_BX : JC_FALL;
    case OP_BLX_REG: case OP_S_BLX_REG: return (m & 8) ? JC_BLXR : JC_FALL;
    case OP_LD_PC: case OP_S_LD_PC: {
        /* ldr pc, [..]: the word form, immediate or plain/shifted register offset; the rest is rare */
        if (!(m & 8) || x->sub != 0 || ((w & (1u << 25)) && (w & 0x10))) return JC_FALL;
        int pre = (w >> 24) & 1, wb = (w >> 21) & 1;
        if ((!pre || wb) && x->rn >= 15) return JC_FALL;
        return JC_LDPC;
    }
    case OP_ALU_PC: case OP_S_ALU_PC:
        if (!(m & 8) || (!(w & (1u << 25)) && (w & 0x90) == 0x90)) return JC_FALL;
        if ((w >> 20) & 1) {   /* S: the SPSR comes back (an exception return: stage 4 step 3, stub_eret, a check point;
                                * the test ops with Rd = PC are other encodings: C) */
            uint32_t aluop = (w >> 21) & 15;
            return (nds_jit_x & JX4_ERET) && (m & 64) && op == OP_S_ALU_PC && !(aluop >= 8 && aluop <= 11) ? JC_ERET : JC_FALL;
        }
        return JC_ALUPC;
    case OP_STM: case OP_LDM: case OP_S_LDM: case OP_LDM_PC: case OP_S_LDM_PC: {
        uint32_t list = x->imm;
        int wback = (x->sub & 4) != 0, inlist = (list >> x->rn) & 1;
        if (!(m & 16) || !list || x->rn >= 15) return JC_FALL;
        /* stage 4 step 3: the user-bank forms without PC (the IRQ handler's context switch: stmia r0, {r0-r14}^ /
         * ldmia r0, {r0-r14}^, 565 a frame on Platinum) through stub9_blkru / blkwu, which also give the user r13 / r14
         * slots; an STM^ also with writeback of a base below r8 (Platinum's stmib r0!, {r2-r14}^, 188 a frame: the
         * base is the same register in every bank, op_STM writes it back after the stores, as emit_block's late
         * writeback does when the base is listed); LDM^ with PC (an exception return), other writebacks and FIQ stay
         * C cases */
        if ((x->sub & 8) && (!(nds_jit_x & JX4_UBANK) || (wback && (op != OP_STM || x->rn >= 8)) || (list & 0x8000) ||
                             !(m & 64)))
            return JC_FALL;
        if (op == OP_STM) {
            /* the ARM7 writes the base back first when it is listed and not the lowest (stm*W) */
            if (wback && inlist && arm7 && (list & ((2u << x->rn) - 1)) > (1u << x->rn)) return JC_FALL;
            return JC_STM;
        }
        if (wback && inlist) return JC_FALL;                   /* loaded base against written-back base: the rules of ldm*W */
        return JC_LDM;
    }
    case OP_DSP: {
        uint32_t d = (w >> 16) & 15, a = (w >> 12) & 15;
        if (arm7 || !(m & 1) || d == 15 || (x->sub >= 12 && (a == 15 || a == d))) return JC_FALL;
        return JC_DSP;
    }
    case OP_QARITH: return !arm7 && (m & 1) && ((w >> 12) & 15) != 15 ? JC_Q : JC_FALL;
    case OP_SWI: case OP_S_SWI: {   /* dec05 arm7: the ARM7's BIOS table calls (emit_swi7); dec06: its halt (emit_halt) */
        uint32_t n, es, cy;
        if ((m & 64) && jit_halt_kind(st, x, &cy)) return JC_HALT;
        return (m & 64) && arm7 && x->cond == AL && x->op != OP_COND && jit_swi7_table(st, x, &n, &es, &cy) ? JC_SWI7 : JC_FALL;
    }
    case OP_CLZ: return !arm7 && (m & 1) && x->rd < 15 ? JC_CLZ : JC_FALL;
    case OP_MRS:
        if (!(m & 1) || x->rd >= 15) return JC_FALL;
        /* stage 3 step 5: mrs rd, spsr through stub_mrs_spsr (the IRQ handler's, 187 a frame on Platinum) */
        return x->sub == 0 ? JC_MRS : (nds_jit_x & JX3_SPSR) ? JC_MRSS : JC_FALL;
    /* msr cpsr_f (the other forms are C cases of the JIT, jit_sys) */
    case OP_MSR:
        if ((m & 1) && !(x->sub & 1) && x->rs == 8 && ((x->sub & 2) || x->rm < 15)) return JC_MSR;
        /* stage 2: msr cpsr_c (the interrupt enable/disable pairs: 1.8K a frame in Platinum) through stub_msrc and
         * jit_c_msr, the C case without the fallback's glue */
        if ((m & 64) && !(x->sub & 1) && x->rs == 1 && ((x->sub & 2) || x->rm < 15)) return JC_MSRC;
        /* stage 3 step 5: msr spsr_<fields> through stub_msr_spsr */
        if ((m & 1) && (nds_jit_x & JX3_SPSR) && (x->sub & 1) && ((x->sub & 2) || x->rm < 15)) return JC_MSRS;
        return JC_FALL;
    /* stage 3 step 6: an MCR of the c7 cache operations (not wait for interrupt): Cp15::write does nothing for it and it
     * no longer ends the slice, so all that is left of op_MCR is its SYNC_OUT (the time) */
    case OP_MCR: {
        uint32_t cy;
        if ((m & 64) && jit_halt_kind(st, x, &cy)) return JC_HALT;   /* dec06: wait for interrupt (emit_halt) */
        return (m & 1) && !arm7 && interp_mcr_keeps_slice(w) ? JC_MCR7 : JC_FALL;
    }
    case OP_B: case OP_S_B: return (m & 2) ? JC_B : JC_FALL;
    case OP_BL: case OP_S_BL: return (m & 2) ? JC_BL : JC_FALL;
    case OP_BLX_IMM: case OP_S_BLX_IMM: case OP_RESERVED: case OP_S_RESERVED:
        /* stage 5 step 1: NooDS's HLE IRQ return word (0xFF000000 at 0xFFFF0000 / 0x00000000, a check point that ends
         * the slice: interp_branch.h op_RESERVED_S's CF_EXIT) through stub_hleret, with its C case behind it */
        if (op == OP_S_RESERVED && x->op == OP_S_RESERVED && x->cond == AL && w == 0xFF000000u && (m & 64) &&
            (nds_jit_x & JX5_HLERET))
            return JC_HLERET;
        /* BLX label (ARM9). On the ARM7 it is a 1-cycle no-op that is still a check point as an S record: the
         * interpreter's (never seen in a game) */
        return (m & 2) && !arm7 && (w & 0x0E000000u) == 0x0A000000u ? JC_BLX : JC_FALL;
    case OP_BL_SUFFIX: case OP_S_BL_SUFFIX:
        if (i > 0 && b->rec[i - 1].op == OP_BL_PREFIX) return (m & 2) ? JC_BLSFX : JC_FALL;
        return (m & 8) ? JC_BLSFX_IND : JC_FALL;
    case OP_BLX_SUFFIX: case OP_S_BLX_SUFFIX:
        return (m & 2) && i > 0 && b->rec[i - 1].op == OP_BL_PREFIX ? JC_BLXSFX : JC_FALL;
    default: return JC_FALL;
    }
}
int jit_rec_native(const interp_cpu_t *st, const interp_blk_t *b, uint32_t i) { return classify(st, b, i); }

/* the cycles of a record that executes: the record's own, except the ARM7's multiplies, whose m (1-4, from Rs) is
 * charged by stub_mul7: MUL m + 1 + accumulate, signed long m + 2 + accumulate, unsigned long 4 + 2 + accumulate
 * (interp_run.h op_MUL, op_MULL) */
uint32_t jit_rec_cycles(const interp_cpu_t *st, const interp_rec_t *x)
{
    uint32_t op = rec_op(x);
    if (st->arm7 && op == OP_MUL) return 1u + (x->sub & 1);
    if (st->arm7 && op == OP_MULL) return ((x->sub & 1) ? 2u : 6u) + ((x->sub >> 1) & 1);
    return x->cyc;
}
uint32_t jit_static_cycles(const interp_cpu_t *st, const interp_rec_t *x, int native)
{
    if (!native) return 0;
    return (x->cond != AL ? 1 : jit_rec_cycles(st, x)) << st->arm7;
}

/* ---------------------------------------------------------------- conditions -------------------------------- */
/* a record's body under its condition: a branch over it with the inverse condition; the cycles beyond the 1 of a
 * failed condition are charged inside */
static uint32_t cond_open(E *e, const interp_rec_t *x)
{
    if (x->cond == AL) return 0;
    uint32_t at = e->o->n;
    W(e, 0);
    return at + 1;
}
static void cond_close(E *e, const interp_rec_t *x, uint32_t tok)
{
    if (!tok) return;
    uint32_t cyc = jit_rec_cycles(e->st, x);
    if (cyc > 1 && !e->leaves) emit_sub12(e, AL, (cyc - 1) << e->sh);
    uint32_t at = tok - 1, from = e->o->addr + 4 * at;
    if (at < e->o->max) e->o->w[at] = jit_enc_b(x->cond ^ 1u, 0, from, HERE(e));
}

/* ---------------------------------------------------------------- register instructions --------------------- */
/* One guest instruction as one host instruction with its register fields mapped. g[k] is the guest register of
 * the field at bit pos[k]: 0-14, 15/16 = a PC value (read only), 32 + h = host register h as it is, -1 = the field
 * is written as 0, -2 = the field's bits are kept (not a register). rw[k] bit0 = read, bit1 = written. Each field
 * has its own scratch (r0-r3), so fields never collide. */
#define G_ZERO (-1)
#define G_KEEP (-2)
static void emit_fields_c(E *e, const interp_rec_t *x, uint32_t w, const int g[4], const int rw[4], int uncond);
static void emit_fields(E *e, const interp_rec_t *x, uint32_t w, const int g[4], const int rw[4]) { emit_fields_c(e, x, w, g, rw, 0); }
/* uncond: the caller has opened the record's condition itself */
static void emit_fields_c(E *e, const interp_rec_t *x, uint32_t w, const int g[4], const int rw[4], int uncond)
{
    static const uint32_t pos[4] = { 12, 16, 0, 8 };
    uint32_t h[4] = { 0, 0, 0, 0 }, word = w & 0x0FFFFFFFu;
    int stores = 0;
    for (int k = 0; k < 4; k++) {
        if (g[k] == G_KEEP) continue;
        word &= ~(0xFu << pos[k]);
        if (g[k] < 0) continue;
        if (g[k] >= 32) h[k] = (uint32_t) g[k] - 32;
        else if (rw[k] & 1) h[k] = src_reg(e, x, (uint32_t) g[k], (uint32_t) k);
        else h[k] = jit_pin[g[k]] >= 0 ? (uint32_t) jit_pin[g[k]] : (uint32_t) k;
        if ((rw[k] & 2) && g[k] < 15 && jit_pin[g[k]] < 0) stores++;
        word |= h[k] << pos[k];
    }
    if (!uncond && x->cond != AL && !stores && jit_rec_cycles(e->st, x) <= 1) { W(e, word | (uint32_t) x->cond << 28); return; }
    uint32_t tok = uncond ? 0 : cond_open(e, x);
    W(e, word | AL << 28);
    for (int k = 0; k < 4; k++) if (g[k] >= 0 && g[k] < 15 && (rw[k] & 2) && jit_pin[g[k]] < 0) emit_str(e, AL, h[k], 4 * (uint32_t) g[k]);
    cond_close(e, x, tok);
}

static void emit_alu(E *e, const interp_rec_t *x)
{
    uint32_t k = rec_op(x) - OP_ALU, aluop = k >> 3, kind = k & 3;
    int test = aluop >= 8 && aluop <= 11, mov = aluop == 13 || aluop == 15;
    int g[4] = { test ? G_ZERO : x->rd, mov ? G_ZERO : x->rn, kind ? x->rm : G_KEEP, kind == 3 ? x->rs : G_KEEP };
    static const int rw[4] = { 2, 1, 1, 1 };
    /* A plain register MOV between a pinned register and the state
     * block is itself a host load or store. Keep its condition. */
    if ((nds_jit_memreg & JMR_MOV) && !e->st->arm7 && aluop == 13 && kind && !(x->word & 0x00100FF0u) &&
        x->rm < 15 && jit_rec_cycles(e->st, x) == 1) {
        int d = jit_pin[x->rd], m = jit_pin[x->rm];
        if (d < 0 && m >= 0) {
            emit_str(e, x->cond, (uint32_t) m, 4u * x->rd);
            if (e->temp == x->rd) e->temp = -1;
            return;
        }
        if (d >= 0 && m < 0) {
            if (e->temp == x->rm) emit_mov(e, x->cond, (uint32_t) d, 0);
            else emit_ldr(e, x->cond, (uint32_t) d, 4u * x->rm);
            return;
        }
    }
    /* Only ALU source fields get this alias: scratch 1..3 remain independent,
     * and r0 is written as the result after all inputs have been read. */
    if (e->temp >= 0) {
        for (int i = 1; i < 4; i++) if (g[i] == e->temp) g[i] = 32;
    }
    emit_fields(e, x, x->word, g, rw);
    if (!test && jit_pin[x->rd] < 0) e->temp = x->cond == AL ? x->rd : -1;
}

/* cpu4: a folded literal (interp.c interp_fold_literals): guest rd = the constant; nothing else of the load is left */
static void emit_lit(E *e, const interp_rec_t *x)
{
    uint32_t tok = cond_open(e, x), h = jit_pin[x->rd] >= 0 ? (uint32_t) jit_pin[x->rd] : 0u;
    emit_const(e, AL, h, x->imm);
    if (jit_pin[x->rd] < 0) emit_str(e, AL, h, 4 * (uint32_t) x->rd);
    cond_close(e, x, tok);
}

static void emit_mul(E *e, const interp_rec_t *x)
{
    /* mul/mla: Rd 19:16, Rn (accumulate) 15:12, Rs 11:8, Rm 3:0. ARMv5: Rd must not be Rm (the guest's own
     * choice may be: NooDS computes it): the operands are swapped, or Rm goes through a scratch */
    uint32_t w = x->word, d = (w >> 16) & 15, a = (w >> 12) & 15, s = (w >> 8) & 15, m = w & 15;
    int g[4] = { (x->sub & 1) ? (int) a : G_ZERO, (int) d, (int) m, (int) s };
    static const int rw[4] = { 1, 2, 1, 1 };
    uint32_t tok = e->st->arm7 ? cond_open(e, x) : 0;
    if (e->st->arm7) { emit_mov(e, AL, 0, src_reg(e, x, s, 0)); emit_bl(e, JS_MUL7); }   /* m from Rs, before Rd is written */
    if (d == m && d != s) { g[2] = (int) s; g[3] = (int) m; }
    else if (d == m) { emit_mov(e, AL, 2, src_reg(e, x, m, 2)); g[2] = g[3] = 32 + 2; }
    emit_fields_c(e, x, w, g, rw, e->st->arm7);
    cond_close(e, x, tok);
}

static void emit_mull(E *e, const interp_rec_t *x)
{
    /* RdLo 15:12, RdHi 19:16, Rs 11:8, Rm 3:0; ARMv5: RdLo, RdHi and Rm distinct: swapped with Rs, or a scratch */
    uint32_t w = x->word, lo = (w >> 12) & 15, hi = (w >> 16) & 15, s = (w >> 8) & 15, m = w & 15;
    int acc = (x->sub & 2) != 0;
    int g[4] = { (int) lo, (int) hi, (int) m, (int) s };
    int rw[4] = { acc ? 3 : 2, acc ? 3 : 2, 1, 1 };
    uint32_t tok = e->st->arm7 ? cond_open(e, x) : 0;
    if (e->st->arm7 && (x->sub & 1)) { emit_mov(e, AL, 0, src_reg(e, x, s, 0)); emit_bl(e, JS_MUL7); }   /* signed: m from Rs */
    if (m == lo || m == hi) {
        if (s != lo && s != hi) { g[2] = (int) s; g[3] = (int) m; }
        else { emit_mov(e, AL, 2, src_reg(e, x, m, 2)); g[2] = 32 + 2; if (s == m) g[3] = 32 + 2; }
    }
    emit_fields_c(e, x, w, g, rw, e->st->arm7);
    cond_close(e, x, tok);
}

static void emit_dsp(E *e, const interp_rec_t *x)
{
    /* smulxy smulwy: Rd 19:16; smlaxy smlawy: + Rn 15:12; smlalxy: RdHi 19:16, RdLo 15:12 (read and written) */
    uint32_t w = x->word, k = x->sub;
    int g[4] = { G_ZERO, (int) ((w >> 16) & 15), (int) (w & 15), (int) ((w >> 8) & 15) };
    int rw[4] = { 0, 2, 1, 1 };
    if (k >= 12) { g[0] = (int) ((w >> 12) & 15); rw[0] = 3; rw[1] = 3; }
    else if (k >= 6) { g[0] = (int) ((w >> 12) & 15); rw[0] = 1; }
    emit_fields(e, x, w, g, rw);
}

static void emit_mrs(E *e, const interp_rec_t *x)
{
    uint32_t tok = cond_open(e, x), hd = jit_pin[x->rd] >= 0 ? (uint32_t) jit_pin[x->rd] : 0;
    W(e, 0xE10F0000u);                                         /* mrs r0, cpsr */
    emit_ldr(e, AL, 1, R11_OFF(cpsr));
    W(e, 0xE20004F8u);                                         /* and r0, r0, #0xF8000000 */
    W(e, 0xE3C114F8u);                                         /* bic r1, r1, #0xF8000000 */
    W(e, 0xE1800001u | hd << 12);                              /* orr hd, r0, r1 */
    if (jit_pin[x->rd] < 0) emit_str(e, AL, hd, 4 * (uint32_t) x->rd);
    cond_close(e, x, tok);
}

/* The interpreter's SYNC_OUT of a record that has one without a slow access (MSR, ldr pc): Core::globalCycles =
 * the time the record starts, L - r12 + pend - 1. NooDS schedules from it later (DEVNOTES "Core::globalCycles is
 * state between slow accesses"). r1, r2 scratch. */
static void emit_gcycles(E *e)
{
    emit_ldr(e, AL, 1, R11_OFF(jit_lim));
    emit_ldr(e, AL, 2, R11_OFF(gcycles));
    W(e, 0xE041100Cu);                                         /* sub r1, r1, r12 */
    emit_addi(e, AL, 1, 1, e->pend - 1);
    W(e, 0xE5821000u);                                         /* str r1, [r2] */
}

static void emit_msr_flags(E *e, const interp_rec_t *x)
{
    /* msr cpsr_f: the flag byte; its bits 26:24 are not host flags and stay in the state block's word, and only
     * NZCVQ reaches the host CPSR (bit 24 is the ARM926EJ-S J bit: review-jit-hw finding 1; jit_fuzz checks it) */
    uint32_t tok = cond_open(e, x), hv;
    emit_gcycles(e);
    if (x->sub & 2) { emit_const(e, AL, 0, x->imm); hv = 0; } else hv = src_reg(e, x, x->rm, 0);
    emit_ldr(e, AL, 1, R11_OFF(cpsr));
    W(e, 0xE2002407u | hv << 16);                              /* and r2, hv, #0x07000000 */
    W(e, 0xE3C114FFu);                                         /* bic r1, r1, #0xFF000000 */
    W(e, 0xE1811002u);                                         /* orr r1, r1, r2 */
    emit_str(e, AL, 1, R11_OFF(cpsr));
    W(e, 0xE20024F8u | hv << 16);                              /* and r2, hv, #0xF8000000 */
    W(e, 0xE128F002u);                                         /* msr cpsr_f, r2 */
    cond_close(e, x, tok);
}

/* ---------------------------------------------------------------- exits ------------------------------------- */
static void add_exit(E *e, uint32_t cond, uint32_t target, uint32_t flags)
{
    jit_out_t *o = e->o;
    uint32_t stub = e->st->jit->stub[JS_EXIT_DIRECT];
    if (!jit_b_reach(HERE(e), stub)) o->fail = 1;
    W(e, jit_enc_b(cond, 1, HERE(e), stub));
    if (o->nexits < JIT_MAX_EXITS) {
        o->exits[o->nexits].off = (uint16_t) (4 * o->n);
        o->exits[o->nexits].flags = (uint16_t) (flags | cond << JE_COND_SHIFT);
        o->exits[o->nexits].target = target;
        o->nexits++;
    } else o->fail = 1;
}
/* T of the guest CPSR set or cleared (and NooDS's mirror, which the devices read): BLX */
static void emit_tflip(E *e, int thumb)
{
    emit_ldr(e, AL, 0, R11_OFF(cpsr));
    emit_ldr(e, AL, 1, R11_OFF(noods_cpsr));
    W(e, thumb ? 0xE3800020u : 0xE3C00020u);                   /* orr / bic r0, r0, #0x20 */
    emit_str(e, AL, 0, R11_OFF(cpsr));
    W(e, 0xE5810000u);                                         /* str r0, [r1] */
}
/* a direct exit: lr (has_lr), T change (tflip 1 = to Thumb, 2 = to ARM), the cycles, the branch. A conditional one
 * can branch from the body to this sequence after the body. */
static void emit_exit_code(E *e, uint32_t cycles, uint32_t target, uint32_t flags, int has_lr, uint32_t lr, uint32_t tflip)
{
    if (has_lr) emit_const(e, AL, 10, lr);
    if (tflip) emit_tflip(e, tflip == 1);
    emit_sub12(e, AL, cycles);
    add_exit(e, AL, target, flags);
}
static void emit_branch(E *e, const interp_rec_t *x, uint32_t target, uint32_t flags, int has_lr, uint32_t lr, uint32_t tflip)
{
    uint32_t cycles = e->pend + (3u << e->sh);                 /* every taken direct branch costs 3 (interp_branch.h) */
    if (x->cond == AL) {
        e->fallthrough = 0;
        emit_exit_code(e, cycles, target, flags, has_lr, lr, tflip);
        return;
    }
    if ((nds_jit_x & JX_DENSE_EXIT) && !has_lr && !tflip && ((target & ~1u) <= x->pc || (nds_jit_fmt & JF_FWD))) {
        /* A taken loop branch can pay its cycles and jump to its linked target in place.
         * Neither instruction writes flags. A failed condition runs on with the original budget.
         * dec06 jitfmt (JF_FWD): a forward one too (taken: 4 cycles, not 7 through the sequence after the body; not
         * taken: 2, not 1; one word fewer in all). */
        emit_sub12(e, x->cond, cycles);
        add_exit(e, x->cond, target, flags);
        return;
    }
    if (e->nex >= JIT_MAX_EXITS) { e->o->fail = 1; return; }
    e->ex[e->nex].at = e->o->n;
    e->ex[e->nex].cycles = cycles; e->ex[e->nex].target = target; e->ex[e->nex].flags = flags;
    e->ex[e->nex].has_lr = (uint8_t) has_lr; e->ex[e->nex].lr = lr; e->ex[e->nex].tflip = tflip;
    e->nex++;
    W(e, (uint32_t) x->cond << 28);
}

/* ---------------------------------------------------------------- loads and stores -------------------------- */
static void add_site(E *e, uint32_t rec, uint32_t tail)
{
    jit_out_t *o = e->o;
    if (o->nsites < JIT_MAX_SITES) {
        o->sites[o->nsites].off = (uint16_t) (4 * o->n);
        o->sites[o->nsites].rec = (uint8_t) rec;
        o->sites[o->nsites].tail = (uint8_t) tail;
        o->sites[o->nsites].pend = (uint16_t) e->pend;
        o->sites[o->nsites].data = 0;
        o->nsites++;
    } else o->fail = 1;
}

static void emit_mem(E *e, const interp_rec_t *x, uint32_t i, int cls)
{
    uint32_t op = rec_op(x), w = x->word, k, mode, kind;
    int load, reg;
    if (cls == JC_LDST) {
        k = op - OP_LDST; mode = (k / 2) % 3; reg = (int) (k & 1);
        static const uint8_t kinds[4] = { JM_LD32, JM_ST32, JM_LD8, JM_ST8 };
        kind = kinds[k / 6]; load = !((k / 6) & 1);
    } else {
        k = op - OP_HALF; mode = (k / 2) % 3; reg = (int) (k & 1);
        static const uint8_t kinds[4] = { JM_LD16, JM_ST16, JM_LDS8, JM_LDS16 };
        kind = kinds[k / 6]; load = k / 6 != 1;
    }
    uint32_t tok = cond_open(e, x);
    /* A store that writes back its source must still capture the old value. */
    int data = 0;
    if (!e->st->arm7 && jit_pin[x->rd] >= 0 &&
        ((kind == JM_LD32 && (nds_jit_memreg & JMR_WORD)) ||
         ((kind == JM_LD16 || kind == JM_LD8) && (nds_jit_memreg & JMR_SMALL)) ||
         (kind == JM_ST32 && (nds_jit_memreg & JMR_STORE) && !jit_log_stores && (!mode || x->rn != x->rd))))
        data = jit_pin[x->rd];
    if (!load && !data) {                                       /* the value, before any writeback */
        uint32_t hv = src_reg(e, x, x->rd, 1);
        emit_mov(e, AL, 1, hv);
    }
    /* r3 = base + offset (or r0 when no writeback keeps the old base) */
    uint32_t ra = mode == 2 ? 3u : 0u, hn = 0;
    int self = data && kind == JM_LD32 && !reg && !mode && x->rn == x->rd && !x->imm;
    if (self) { /* address supplied by the stub's preceding MOV */ }
    else if (x->rn == 15 && !reg && mode == 0 && (nds_jit_x & JX6_LIT))
        emit_const(e, AL, ra, interp_pcv(x) + x->imm);       /* stage 6: a literal's address as one constant */
    else {
        /* A store has so far touched at most r1. The offset uses r2. */
        hn = e->temp == x->rn ? 0 : src_reg(e, x, x->rn, 0);
        /* With a pinned post-index base we can update it directly after
         * copying the original bus address. This also covers Rm == Rn. */
        if (mode == 2 && jit_pin[x->rn] >= 0 && (nds_jit_memreg & JMR_POST)) {
            emit_mov(e, AL, 0, hn);
            ra = hn;
        }
        if (!reg) emit_addi(e, AL, ra, hn, x->imm);
        else {
            uint32_t hm = src_reg(e, x, x->rm, 2);
            int neg = (x->flags & IPF_NEG) != 0;
            uint32_t sh = cls == JC_LDST ? (w & 0xFE0u) : 0;   /* shift amount and type as the ALU operand encodes it */
            W(e, 0xE0000000u | (neg ? 0x00400000u : 0x00800000u) | hn << 16 | ra << 12 | sh | hm);
        }
    }
    if (mode == 1) put_reg(e, AL, x->rn, 0);
    else if (mode == 2 && ra == 3) { emit_mov(e, AL, 0, hn); put_reg(e, AL, x->rn, 3); }
    int stub = JS_MEM + (e->st->arm7 ? 8 : 0) + (int) kind;
    if (!load && jit_log_stores) stub = JS_MEMLOG + (int) kind;
    if (data) stub = (load ? JS_LDREG + (int) kind * 7 : JS_STREG) + data - 4;
    if (self) {
        uint32_t to = e->st->jit->stub[stub] - 4;
        if (!jit_b_reach(HERE(e), to)) e->o->fail = 1;
        W(e, jit_enc_b(AL, 1, HERE(e), to));
    } else emit_bl(e, stub);
    add_site(e, i, load ? x->rd : JIT_TAIL_NONE);
    if (data && !e->o->fail) e->o->sites[e->o->nsites - 1].data = (uint16_t) data;
    if (load && !data) put_reg(e, AL, x->rd, 0);
    e->temp = load && x->cond == AL && jit_pin[x->rd] < 0 ? x->rd : -1;
    cond_close(e, x, tok);
}

/* ---------------------------------------------------------------- indirect branches ------------------------- */
/* r0 = the raw target: the cycles, then the lookaside probe of the block's state; the word after the bl tells the
 * dispatcher how a miss becomes pc and T (JI_*). A target that keeps T in Thumb state is probed with bit 0 set. */
#if JIT_PROF
/* JITPROF=1: ++*addr with rp, rq (flag-free) */
static void emit_prof_inc(E *e, uint32_t rp, uint32_t rq, uint32_t addr)
{
    emit_const(e, AL, rp, addr);
    W(e, 0xE5900000u | rp << 16 | rq << 12);                   /* ldr rq, [rp] */
    W(e, 0xE2800001u | rq << 16 | rq << 12);                   /* add rq, rq, #1 */
    W(e, 0xE5800000u | rp << 16 | rq << 12);                   /* str rq, [rp] */
}
#endif
static void emit_indirect(E *e, const interp_rec_t *x, uint32_t cyc, uint32_t kind)
{
    e->fallthrough = x->cond != AL;
    int check = rec_op(x) > OP_S_FIRST;                        /* a check point only as an OP_S_* record */
#if JIT_PROF
    emit_prof_inc(e, 1, 2, (uint32_t) (uintptr_t) &jit_prof_ind[e->st->arm7]);
#endif
    if (kind == JI_KEEP && e->b->thumb) W(e, 0xE3800001u);    /* orr r0, r0, #1 */
    else if (kind == JI_KEEP) W(e, 0xE3C00001u);              /* bic r0, r0, #1: (stage 3 step 8) a branch that keeps ARM
                                                               * state must not match an ARM->Thumb flip entry (odd key) */
    emit_sub12(e, AL, e->pend + (cyc << e->sh));
    int fused = check && (nds_jit_fmt & JF_ICHK);              /* dec06 jitfmt: the probe tests the budget (stub_ind_*_f) */
    int arm_f = !e->st->arm7 && nds_jit_la0 ? JS_IND_ARM_F0 : JS_IND_ARM_F;
    emit_bl(e, fused ? (e->b->thumb ? JS_IND_THUMB_F : arm_f) : (e->b->thumb ? JS_IND_THUMB : JS_IND_ARM) + (check ? 0 : 2));
    /* jit-dense2 (JF_NOKIND): no kind word. Nothing reads it any more: a miss's class is the probe's (jit_stubs.S
     * stub_ind_miss), its kind JI_BX's rule (r0's bit 0 is the state JI_KEEP keeps, set above; JI_LOAD9 is an ARM-state
     * record's, where its rule is BX's) */
    if (!(nds_jit_fmt & JF_NOKIND)) W(e, kind | (check ? (fused ? JI_FUSED : 0) : JI_NOCHECK));
}

static void emit_bx(E *e, const interp_rec_t *x, int link)
{
    e->leaves = 1;
    uint32_t tok = cond_open(e, x);
    emit_mov(e, AL, 0, src_reg(e, x, x->rm, 0));
    if (link) emit_const(e, AL, 10, x->imm);                   /* after the target is read (blx lr) */
    emit_indirect(e, x, 3, JI_BX);
    cond_close(e, x, tok);
    e->leaves = 0;
}

static void emit_alu_pc(E *e, const interp_rec_t *x)
{
    /* Rd = PC without S: the result is the target, T stays (interp_branch.h op_ALU_PC, interp_alu_generic) */
    uint32_t w = x->word, rn = (w >> 16) & 15, rm = w & 15, aluop = (w >> 21) & 15;
    int imm = (w >> 25) & 1, regsh = !imm && (w & 0x10), mov = aluop == 13 || aluop == 15;
    int g[4] = { 32 + 0, mov ? G_ZERO : (int) (rn == 15 ? (regsh ? 16 : 15) : rn),
                 imm ? G_KEEP : (int) (rm == 15 ? (regsh ? 16 : 15) : rm), regsh ? (int) ((w >> 8) & 15) : G_KEEP };
    static const int rw[4] = { 2, 1, 1, 1 };
    e->leaves = 1;
    uint32_t tok = cond_open(e, x);
    emit_fields_c(e, x, w, g, rw, 1);
    emit_indirect(e, x, x->cyc, JI_KEEP);
    cond_close(e, x, tok);
    e->leaves = 0;
}

/* stage 4 step 3: an ALU op into PC with S (subs pc, lr, #4 / movs pc, lr: the exception return). r0 = the ALU result
 * (the host op without S), the record's cycles charged as an indirect branch does, then stub_eret: CPSR = the bank's SPSR
 * and the jump in the new state's lookaside (JI_KEEP), or the record's C case (the word after the kind: the record;
 * the kind word's top half: its cycles, given back first) when the stub cannot (no SPSR, FIQ, an invalid mode, an
 * interrupt that the restore would let in) */
static void emit_eret(E *e, const interp_rec_t *x)
{
    uint32_t w = x->word, rn = (w >> 16) & 15, rm = w & 15, aluop = (w >> 21) & 15, cyc = (uint32_t) x->cyc << e->sh;
    int imm = (w >> 25) & 1, regsh = !imm && (w & 0x10), mov = aluop == 13 || aluop == 15;
    int g[4] = { 32 + 0, mov ? G_ZERO : (int) (rn == 15 ? (regsh ? 16 : 15) : rn),
                 imm ? G_KEEP : (int) (rm == 15 ? (regsh ? 16 : 15) : rm), regsh ? (int) ((w >> 8) & 15) : G_KEEP };
    static const int rw[4] = { 2, 1, 1, 1 };
    e->leaves = 1;
    uint32_t tok = cond_open(e, x);
    emit_fields_c(e, x, w & ~(1u << 20), g, rw, 1);          /* (no S: the host flags stay the guest's) */
    emit_sub12(e, AL, e->pend + cyc);
    emit_bl(e, JS_ERET);
    W(e, JI_KEEP | cyc << 16);
    W(e, (uint32_t) (uintptr_t) x);
    cond_close(e, x, tok);
    e->leaves = 0;
}

/* r0 (or ra) = the address of a word/byte transfer as the word encodes it, the base written back as it asks */
static void emit_ld_pc(E *e, const interp_rec_t *x, uint32_t i)
{
    uint32_t w = x->word;
    int pre = (w >> 24) & 1, up = (w >> 23) & 1, wb = !pre || ((w >> 21) & 1);
    e->leaves = 1;
    uint32_t tok = cond_open(e, x), hn = src_reg(e, x, x->rn, 0), ra = pre ? 0u : 3u;
    if (!(w & (1u << 25))) emit_addi(e, AL, ra, hn, up ? (w & 0xFFF) : 0u - (w & 0xFFF));
    else {
        uint32_t hm = src_reg(e, x, x->rm, 2);
        W(e, 0xE0000000u | (up ? 0x00800000u : 0x00400000u) | hn << 16 | ra << 12 | (w & 0xFE0u) | hm);
    }
    if (pre && wb) put_reg(e, AL, x->rn, 0);
    else if (!pre) { emit_mov(e, AL, 0, hn); put_reg(e, AL, x->rn, 3); }
    emit_gcycles(e);                                           /* (op_LD_PC has a SYNC_OUT) */
    emit_bl(e, JS_MEM + (e->st->arm7 ? 8 : 0) + JM_LD32);
    add_site(e, i, JIT_TAIL_NONE);
    emit_indirect(e, x, 5, e->st->arm7 ? JI_KEEP : JI_LOAD9);
    cond_close(e, x, tok);
    e->leaves = 0;
}

/* ---------------------------------------------------------------- LDM / STM --------------------------------- */
/* stage 4 step 4: the transfer code of a plain LDM/STM with host ldm/stm (r0 = the host pointer of the lowest word,
 * advanced with writeback). Guest r0-r5 and r14 live in host r4-r10, in the same order, so every run of them in the
 * list is one host ldmia / stmia r0!; the others (r6-r13: the state block) go through the scratch registers r1, r2, r3,
 * lr in chunks of up to four (one host ldm/stm on the guest memory side, and on the state block's side one str/ldr
 * each, or for four consecutive registers r11 moved over them for one stm/ldm); PC last (an LDM's new pc in r2, an STM's
 * pc value through r1). Was one ldr/str per register and two for r6-r13: {r4-r11, lr} 15 -> 9 words. */
static void emit_xfer_runs(E *e, const interp_rec_t *x, uint32_t list, int load)
{
    static const uint32_t sc[4] = { 1, 2, 3, 14 };
    uint32_t l = list;
    while (l) {
        uint32_t r = (uint32_t) __builtin_ctz(l);
        if (r == 15) {
            if (load) W(e, (nds_jit_x & JX6_LDMPC) ? 0xE5900000u : 0xE5902000u);   /* ldr r0 / r2, [r0]: the new pc */
            else { emit_const(e, AL, 1, interp_pcv(x)); W(e, 0xE5801000u); }   /* str r1, [r0] */
            break;
        }
        uint32_t hl = 0, g[4], n = 0;
        if (jit_pin[r] >= 0) {
            while (l && __builtin_ctz(l) < 15 && jit_pin[__builtin_ctz(l)] >= 0) { hl |= 1u << jit_pin[__builtin_ctz(l)]; l &= l - 1; }
            W(e, (load ? 0xE8B00000u : 0xE8A00000u) | hl);      /* ldmia / stmia r0!, {pinned} */
            continue;
        }
        while (l && n < 4 && __builtin_ctz(l) < 15 && jit_pin[__builtin_ctz(l)] < 0) { g[n] = (uint32_t) __builtin_ctz(l); hl |= 1u << sc[n]; n++; l &= l - 1; }
        int run4 = n == 4 && g[3] == g[0] + 3;                   /* four consecutive state-block registers */
        if (load) W(e, 0xE8B00000u | hl);                       /* ldmia r0!, {scratch} */
        if (run4) {
            W(e, 0xE28BB000u | 4 * g[0]);                       /* add r11, r11, #4*g0 */
            W(e, (load ? 0xE88B0000u : 0xE89B0000u) | hl);      /* stmia / ldmia r11, {scratch} */
            W(e, 0xE24BB000u | 4 * g[0]);                       /* sub r11, r11, #4*g0 */
        } else for (uint32_t k = 0; k < n; k++) {
            if (load) emit_str(e, AL, sc[k], 4 * g[k]); else emit_ldr(e, AL, sc[k], 4 * g[k]);
        }
        if (!load) W(e, 0xE8A00000u | hl);                      /* stmia r0!, {scratch} */
    }
}

/* The base's writeback first (the interpreter writes it before the loads; for stores the order only shows when
 * the base is stored, then it comes after), the lowest address to stub_blk*, which returns the host pointer of a
 * fast run, then one ldr/str per register; the C path does the transfer itself and skips those. */
static void emit_block(E *e, const interp_rec_t *x, uint32_t i, int cls)
{
    uint32_t op = rec_op(x), list = x->imm, m = x->rs, mode = x->sub & 3, rn = x->rn;
    int load = cls == JC_LDM, wback = (x->sub & 4) != 0, inlist = (list >> rn) & 1, haspc = (list >> 15) & 1;
    uint32_t first = mode == 0 ? 4u - 4u * m : mode == 1 ? 0u : mode == 2 ? 0u - 4u * m : 4u;
    uint32_t delta = (mode & 1) ? 4u * m : 0u - 4u * m;
    int late = wback && inlist;                                /* only an STM storing its base (classify) */
    int user = (x->sub & 8) != 0;                              /* (classify: no PC, no writeback) */
    if (load && haspc) e->leaves = 1;
    uint32_t tok = cond_open(e, x);
    /* jit-dense (JF_SPBLK): the ARM9's pop (LDMIA sp!) and push (STMDB sp!) with r13 in the state block: r1 = 4m and
     * stub9_spia / stub9_spdb do the base's writeback and r0 / r1 as the words below would, then stub9_blkr / blkw */
    if ((nds_jit_fmt & JF_SPBLK) && !e->st->arm7 && rn == 13 && jit_pin[13] < 0 && wback && !inlist && !user &&
        m >= 1 && m <= 16 && (load ? mode == 1 : mode == 2 && !jit_log_stores)) {
        emit_const(e, AL, 1, 4u * m);                          /* mov r1, #4m */
        emit_bl(e, load ? JS_SPIA : JS_SPDB);
    } else {
        uint32_t hn = src_reg(e, x, rn, 0);
        emit_addi(e, AL, 0, hn, first);                        /* r0 = the lowest address */
        if (wback && !late) {
            if (jit_pin[rn] >= 0) emit_addi(e, AL, (uint32_t) jit_pin[rn], (uint32_t) jit_pin[rn], delta);
            else if (delta == first && (nds_jit_x & JX6_STMDB)) emit_str(e, AL, 0, 4 * rn);   /* stage 6: (STMDB!) the new base is r0 */
            else { emit_addi(e, AL, 1, 0, delta - first); emit_str(e, AL, 1, 4 * rn); }
        }
        emit_addi(e, AL, 1, 0, 4u * m - 4u);                   /* r1 = the last word's address */
        if (user && (list & 0x4000)) emit_str(e, AL, 10, 4 * 14);   /* (the user r14 slot may be r[14]: r10 spilled) */
        emit_bl(e, !load && jit_log_stores ? JS_BLK_SLOW : user ? (load ? JS_BLKRU : JS_BLKWU) + (e->st->arm7 ? 1 : 0) :
                                                                  (load ? JS_BLKR : JS_BLKW) + (e->st->arm7 ? 1 : 0));
    }
    uint32_t site = e->o->nsites, start = e->o->n;
    add_site(e, i, 0);
    uint32_t k = 0;
    if (!user && (nds_jit_x & JX4_LDMRUN)) { emit_xfer_runs(e, x, list, load); goto xfer_done; }
    for (uint32_t l = list; l; l &= l - 1, k += 4) {
        uint32_t r = (uint32_t) __builtin_ctz(l);
        if (user && r >= 13) {                                 /* r1 = &user r13 (r[13] in USR/SYS, else usr[13]) */
            if (load) { W(e, 0xE5902000u | k); W(e, 0xE5812000u | (r - 13) * 4); }   /* ldr r2, [r0, #k]; str r2, [r1, #] */
            else { W(e, 0xE5912000u | (r - 13) * 4); W(e, 0xE5802000u | k); }        /* ldr r2, [r1, #]; str r2, [r0, #k] */
            continue;
        }
        uint32_t sc = user ? 2u : 1u;                          /* (scratch: r1 holds the user slots for ^) */
        if (load) {
            if (r == 15) W(e, ((nds_jit_x & JX6_LDMPC) ? 0xE5900000u : 0xE5902000u) | k);   /* ldr r0 / r2, [r0, #k]: the new pc */
            else if (jit_pin[r] >= 0) W(e, 0xE5900000u | (uint32_t) jit_pin[r] << 12 | k);
            else { W(e, 0xE5900000u | sc << 12 | k); emit_str(e, AL, sc, 4 * r); }
        } else {
            uint32_t h = r == 15 ? 1u : jit_pin[r] >= 0 ? (uint32_t) jit_pin[r] : sc;
            if (r == 15) emit_const(e, AL, 1, interp_pcv(x));
            else if (jit_pin[r] < 0) emit_ldr(e, AL, sc, 4 * r);
            W(e, 0xE5800000u | h << 12 | k);                   /* str h, [r0, #k] */
        }
    }
    if (user && load && (list & 0x4000)) emit_ldr(e, AL, 10, 4 * 14);   /* (r14 back: new if it was the user one) */
xfer_done:
    if (site < JIT_MAX_SITES) e->o->sites[site].tail = (uint8_t) (e->o->n - start);
    if (late) {
        if (jit_pin[rn] >= 0) emit_addi(e, AL, (uint32_t) jit_pin[rn], (uint32_t) jit_pin[rn], delta);
        else { emit_ldr(e, AL, 1, 4 * rn); emit_addi(e, AL, 1, 1, delta); emit_str(e, AL, 1, 4 * rn); }
    }
    if (load && haspc) {
        if (!(nds_jit_x & JX6_LDMPC)) emit_mov(e, AL, 0, 2);    /* (stage 6: loaded into r0 itself; stub_blk_slow sets both) */
        emit_indirect(e, x, x->cyc, e->st->arm7 ? JI_KEEP : JI_BX);
    }
    cond_close(e, x, tok);
    e->leaves = 0;
    (void) op;
}

/* ---------------------------------------------------------------- the block --------------------------------- */
static void emit_fallback(E *e, const interp_rec_t *x)
{
    if (e->pend) emit_sub12(e, AL, e->pend);
    e->pend = 0;
    emit_const(e, AL, 0, (uint32_t) (uintptr_t) x);
    emit_bl(e, JS_FALLBACK);
}

/* dec05 arm7: an ARM7 table SWI (jit_swi7_table) as jit_sys's C case does it when r0 is below the table's end: Core::
 * globalCycles = the record's time (JSYNC, as stub_io's SYNC_OUT), r0 = table[r0], the function's cycles, then the
 * block's end (a SWI ends its block) through a direct exit, linked to the next block's checked entry when the record is a
 * check point (OP_S_SWI: jit_sys's st->hit test, c >= dl or the next event, is the checked entry's budget test). r0 at
 * or past the end, or st->jit_iod clear (GBA mode, where the ARM7's BIOS is another one, or the lockstep store log:
 * interp_glue.cpp interp_g_jit_iod at every slice-loop entry; GBA mode is entered by an ARM7 HALTCNT store, which ends
 * the slice): the C case (stub_fallback) as before, then the block's own end. The guest flags stay in the host CPSR
 * (mrs / msr cpsr_f around the compares, as the I/O thunks do). */
_Static_assert(offsetof(interp_cpu_t, jit_iod) < 4096, "emit_swi7's ldrb");
static void emit_swi7(E *e, const interp_rec_t *x)
{
    uint32_t n = 0, es = 0, cy = 0, enc = 0, isz = x->thumb ? 2u : 4u, p = e->pend;
    const void *tab = jit_swi7_table(e->st, x, &n, &es, &cy);
    emit_gcycles(e);
    W(e, 0xE10F3000u);                                         /* mrs r3, cpsr */
    W(e, 0xE5DB1000u | R11_OFF(jit_iod));                      /* ldrb r1, [r11, #jit_iod] */
    W(e, 0xE3510000u);                                         /* cmp r1, #0 */
    uint32_t beq = e->o->n;
    W(e, 0);                                                   /* beq: the C case */
    uint32_t h = src_reg(e, x, 0, 0);
    if (enc_imm(n, &enc)) W(e, 0xE3500000u | h << 16 | enc);   /* cmp h, #n */
    else { emit_const(e, AL, 1, n); W(e, 0xE1500001u | h << 16); }   /* cmp h, r1 */
    uint32_t bhs = e->o->n;
    W(e, 0);                                                   /* bhs: the C case */
    emit_const(e, AL, 2, (uint32_t) (uintptr_t) tab);
    if (es == 2) { W(e, 0xE0822080u | h); W(e, 0xE1D200B0u); }   /* add r2, r2, h, lsl #1; ldrh r0, [r2] */
    else W(e, 0xE7D20000u | h);                                /* ldrb r0, [r2, h] */
    W(e, 0xE128F003u);                                         /* msr cpsr_f, r3 */
    put_reg(e, AL, 0, 0);
    emit_exit_code(e, p + (cy << e->sh), (x->pc + isz) | x->thumb, rec_op(x) == OP_S_SWI ? JE_CHECK : 0, 0, 0, 0);
    if (beq < e->o->max) e->o->w[beq] = jit_enc_b(0, 0, e->o->addr + 4 * beq, HERE(e));   /* EQ */
    if (bhs < e->o->max) e->o->w[bhs] = jit_enc_b(2, 0, e->o->addr + 4 * bhs, HERE(e));   /* HS */
    W(e, 0xE128F003u);                                         /* msr cpsr_f, r3 */
    emit_fallback(e, x);
    e->fallthrough = 1;
}

/* dec06 cpucuts item 1 (jit_halt_kind above): the halt in translated code. r1 = s, the record's start (emit_gcycles,
 * which writes Core::globalCycles = s, JSYNC's time; the ARM7's SWI tests st->jit_iod first, as emit_swi7: clear in GBA
 * mode, where SWI 0x06 is another function, and under the store log: the C case then); the guest flags kept in
 * jit_hflags across the call (as the stubs keep them); st->dl = st->jit_lim = s; Interpreter::halt(st->noods, 0), an
 * AAPCS call (r4-r11 are callee-saved; r12, the budget, is set after it); r12 = s - 1 - (s + cycles), the budget at the
 * record's end against the new limit, negative; then the checked exit to the next instruction. The time the dispatcher
 * reads there, lim - 1 - r12, is s + the cycles, as jit_sys's c. The block's records after the halt are not reached. */
static void emit_halt(E *e, const interp_rec_t *x, uint32_t kind, uint32_t cy)
{
    uint32_t isz = x->thumb ? 2u : 4u, cyc = cy << e->sh, enc = 0, fb = 0, p = e->pend;
    emit_gcycles(e);                                           /* r1 = s, *gcycles = s */
    W(e, 0xE10F3000u);                                         /* mrs r3, cpsr */
    if (kind == 2) {
        W(e, 0xE5DB2000u | R11_OFF(jit_iod));                  /* ldrb r2, [r11, #jit_iod] */
        W(e, 0xE3520000u);                                     /* cmp r2, #0 */
        fb = e->o->n;
        W(e, 0);                                               /* beq: the C case */
    }
    emit_str(e, AL, 3, R11_OFF(jit_hflags));
    emit_str(e, AL, 1, R11_OFF(dl));
    emit_str(e, AL, 1, R11_OFF(jit_lim));
    emit_ldr(e, AL, 0, R11_OFF(noods));
    W(e, 0xE3A01000u);                                         /* mov r1, #0 */
    emit_const(e, AL, 12, interp_g_halt_fn());
    W(e, 0xE12FFF3Cu);                                         /* blx ip: Interpreter::halt(0) */
    emit_ldr(e, AL, 3, R11_OFF(jit_hflags));
    W(e, 0xE128F003u);                                         /* msr cpsr_f, r3 */
    if (!enc_imm(cyc, &enc)) { e->o->fail = 1; return; }
    W(e, 0xE3E0C000u | enc);                                   /* mvn r12, #cycles: -1 - cycles */
    add_exit(e, AL, (x->pc + isz) | x->thumb, JE_CHECK);
    e->pend = 0;
    e->fallthrough = 0;
    if (kind == 2) {
        if (fb < e->o->max) e->o->w[fb] = jit_enc_b(0, 0, e->o->addr + 4 * fb, HERE(e));   /* EQ */
        W(e, 0xE128F003u);                                     /* msr cpsr_f, r3 */
        e->pend = p;                                           /* (r12 untouched on this path) */
        emit_fallback(e, x);
        e->fallthrough = 1;
    }
}
_Static_assert(offsetof(interp_cpu_t, jit_hflags) < 4096 && offsetof(interp_cpu_t, dl) < 4096 &&
               offsetof(interp_cpu_t, jit_lim) < 4096 && offsetof(interp_cpu_t, noods) < 4096, "emit_halt's ldr / str");

/* ---------------------------------------------------------------- NitroSDK leaves (sdk-leaf) ----------------- */
/* A block that starts at a known NitroSDK leaf routine, recognised by every one of its guest words (code and folded
 * literals, no masks), is translated as a call to a helper that does the routine's accesses in the same order through
 * the same functions, then the routine's return; the routine's own translation follows it in the block and runs
 * instead when the helper declines. Anything else, including a routine one word away from a table entry, is
 * translated as before. The interrupt-mask leaves (OS_EnableIrqMask, OS_DisableIrqMask, OS_SetIrqMask,
 * OS_ResetRequestIrqMask; two SDK layouts: A with IE / IF at [IME + 8] / [IME + 12], B with a second literal):
 *     old = IME; IME = 0; x = REG; REG = x | m, x & ~m or m; (IME read); IME = old; return x
 * with REG = IE or IF and m = r0. The intrinsic (jit_sdk_emit, in the block) does it as the routine's translation does it with the
 * direct I/O path (jit_emit_thunk's inline IME / IE / IF code and the register functions of jit_io_thunk): the IME and
 * IE / IF reads and the IME stores from the Interpreter's fields (st->jit_imep, st->jit_iep), the REG store always
 * through its function (jit_tk_w_ie / jit_tk_w_if: writeIe / writeIrf with gxfast's drain and IRQ level), the last IME
 * store through writeIme when it schedules the interrupt it enables (old & 1, NooDS's CPSR without I, ie & irf),
 * Core::globalCycles = each called function's access time (L - budget + pend - 1, pend = the static cycles of the
 * records before the access, as stub_io), and the last store's time at the end; then the budget re-derived as
 * stub_io_x does. The block charges the same cycles as the translation (the return: emit_bx with pend = the static
 * cycles of every record before it), so the slice ends, and an interrupt the last store made pending is taken, at the
 * same guest PC and time. It declines (the routine's translation) when st->jit_iod is off (the store log of lockstep,
 * GBA mode). Only matched in slice mode with literal folding (the literals are records whose bytes the block watches:
 * a change of any word of the routine invalidates it), on the ARM9, in ARM state, without a store log; the block must
 * be the routine exactly (its records end at its bx lr). The map over the I/O page that would stop the direct path is
 * checked at the match and at every epoch (jit.c jit_epoch kills the listed blocks). Block layout after P + 8:
 *     b 1f; .word fn_reg; .word fn_ime; 1: <test st->jit_iod>; b body (off); <IME, REG, IME: stub_io_x for the
 *     functions>; <results>; <return>
 *     body: the routine's translation */
enum { SR_KEEP, SR_X, SR_OLD, SR_DUMMY, SR_NEW, SR_ZERO, SR_IMEA, SR_REGA };
#define JSK_OR 0u
#define JSK_ANDN 1u
#define JSK_SET 2u
#define JSK_IF 4u
typedef struct {
    uint8_t ncode, nlit, kind, t_reg, t_ime;   /* records; literal words; JSK_*; the REG store's and the last IME store's record */
    uint8_t res[13];                           /* r0-r12 after the routine (SR_*) */
    uint32_t w[16];                            /* the code words, then the literals */
} jit_sdk_sig_t;
#define R4(a, b, c, d) { a, b, c, d, 0, 0, 0, 0, 0, 0, 0, 0, 0 }
#define R12(a, b, c, d, ip) { a, b, c, d, 0, 0, 0, 0, 0, 0, 0, 0, ip }
static const jit_sdk_sig_t jit_sdk_sigs[] = {
    /* layout A (Pokemon Platinum's SDK): ldr r3 / ip, =IME; IE at +8, IF at +12 */
    { 11, 1, JSK_OR, 6, 9, R4(SR_X, SR_X, SR_OLD, SR_IMEA),                      /* OS_EnableIrqMask */
      { 0xE59F3024u, 0xE3A01000u, 0xE1D320B0u, 0xE1C310B0u, 0xE5931008u, 0xE1810000u, 0xE5830008u, 0xE1D300B0u,
        0xE1A00001u, 0xE1C320B0u, 0xE12FFF1Eu, 0x04000208u } },
    { 11, 1, JSK_ANDN, 7, 9, R12(SR_X, SR_DUMMY, SR_ZERO, SR_OLD, SR_IMEA),     /* OS_DisableIrqMask */
      { 0xE59FC024u, 0xE3A02000u, 0xE1DC30B0u, 0xE1E01000u, 0xE1CC20B0u, 0xE59C0008u, 0xE0001001u, 0xE58C1008u,
        0xE1DC10B0u, 0xE1CC30B0u, 0xE12FFF1Eu, 0x04000208u } },
    { 10, 1, JSK_SET, 5, 8, R4(SR_X, SR_X, SR_OLD, SR_IMEA),                     /* OS_SetIrqMask */
      { 0xE59F3020u, 0xE3A01000u, 0xE1D320B0u, 0xE1C310B0u, 0xE5931008u, 0xE5830008u, 0xE1D300B0u, 0xE1A00001u,
        0xE1C320B0u, 0xE12FFF1Eu, 0x04000208u } },
    { 10, 1, JSK_SET | JSK_IF, 5, 8, R4(SR_X, SR_X, SR_OLD, SR_IMEA),            /* OS_ResetRequestIrqMask */
      { 0xE59F3020u, 0xE3A01000u, 0xE1D320B0u, 0xE1C310B0u, 0xE593100Cu, 0xE583000Cu, 0xE1D300B0u, 0xE1A00001u,
        0xE1C320B0u, 0xE12FFF1Eu, 0x04000208u } },
    /* layout B (NSMB's, MKDS's SDK): ldr ip, =IME; ldr r2, =IE / IF (OS_DisableIrqMask there saves lr on the stack:
     * not in the table) */
    { 12, 2, JSK_OR, 7, 10, R12(SR_X, SR_X, SR_REGA, SR_OLD, SR_IMEA),          /* OS_EnableIrqMask */
      { 0xE59FC028u, 0xE3A01000u, 0xE1DC30B0u, 0xE59F2020u, 0xE1CC10B0u, 0xE5921000u, 0xE1810000u, 0xE5820000u,
        0xE1DC00B0u, 0xE1A00001u, 0xE1CC30B0u, 0xE12FFF1Eu, 0x04000208u, 0x04000210u } },
    { 11, 2, JSK_SET, 6, 9, R12(SR_X, SR_X, SR_REGA, SR_OLD, SR_IMEA),          /* OS_SetIrqMask */
      { 0xE59FC024u, 0xE3A01000u, 0xE1DC30B0u, 0xE59F201Cu, 0xE1CC10B0u, 0xE5921000u, 0xE5820000u, 0xE1DC00B0u,
        0xE1A00001u, 0xE1CC30B0u, 0xE12FFF1Eu, 0x04000208u, 0x04000210u } },
    { 11, 2, JSK_SET | JSK_IF, 6, 9, R12(SR_X, SR_X, SR_REGA, SR_OLD, SR_IMEA), /* OS_ResetRequestIrqMask */
      { 0xE59FC024u, 0xE3A01000u, 0xE1DC30B0u, 0xE59F201Cu, 0xE1CC10B0u, 0xE5921000u, 0xE5820000u, 0xE1DC00B0u,
        0xE1A00001u, 0xE1CC30B0u, 0xE12FFF1Eu, 0x04000208u, 0x04000214u } },
};
#undef R4
#undef R12
#define JIT_SDK_NSIGS (sizeof jit_sdk_sigs / sizeof jit_sdk_sigs[0])

/* the table entry block b is, or 0 (see above for the conditions) */
static __attribute__((noinline)) const jit_sdk_sig_t *jit_sdk_find(interp_cpu_t *st, const interp_blk_t *b, uint32_t count)
{
    if (!(nds_jit_sdk & JSDK_IRQ) || st->arm7 || b->thumb || jit_log_stores || !st->jit || !st->ctx || !st->ctx->slices)
        return 0;
    if (count != b->count || count < 10 || count > 12) return 0;
    const jit_sdk_sig_t *g = 0;
    for (uint32_t k = 0; k < JIT_SDK_NSIGS && !g; k++)
        if (jit_sdk_sigs[k].ncode == count && jit_sdk_sigs[k].w[0] == b->rec[0].word) g = &jit_sdk_sigs[k];
    for (uint32_t k = 0; g && k < JIT_SDK_NSIGS; k++) {   /* (layouts share first words: the whole entry decides) */
        const jit_sdk_sig_t *t = &jit_sdk_sigs[k];
        if (t->ncode != count) continue;
        uint32_t i = 0;
        for (; i < count; i++) {
            const interp_rec_t *x = &b->rec[i];
            if (x->word != t->w[i] || x->pc != b->pc + 4 * i || x->cond != AL || classify(st, b, i) == JC_FALL) break;
            if ((t->w[i] & 0x0FFF0000u) == 0x059F0000u) {   /* ldr rd, [pc, #imm]: folded, its literal the entry's */
                uint32_t li = (8u + (t->w[i] & 0xFFFu)) / 4u + i - count;
                if (!(x->flags & IPF_LIT) || li >= t->nlit || x->imm != t->w[count + li]) break;
            } else if (x->flags & IPF_LIT) break;
        }
        if (i == count) {
            uint32_t cy = 0;
            for (uint32_t r = 0; r < count; r++) cy += jit_static_cycles(st, &b->rec[r], 1);
            if (cy > 255u || t->res[0] != SR_X || (t->res[1] != SR_X && t->res[1] != SR_DUMMY) ||
                (t->res[2] != SR_OLD && t->res[3] != SR_OLD)) return 0;
            if (jit_sdk_slot(st->jit, (uint32_t) (b - st->blocks)) < 0 || !jit_io_thunk_ok(st, 0x04000208u)) return 0;
            return t;
        }
    }
    return 0;
}
int jit_sdk_match(interp_cpu_t *st, const interp_blk_t *b, uint32_t count) { return jit_sdk_find(st, b, count) != 0; }

/* the intrinsic at P + 8 (e->pend 0); the routine's translation follows, entered by the decline branch */
/* the intrinsic at P + 8 (e->pend 0) up to its return, which jit_emit_block emits as the routine's last record with
 * e->pend = the static cycles of the records before it (as the translation charges it); returns the index of the
 * decline branch (`b body`), which jit_emit_block points at the routine's translation after the return. In the block
 * itself (no stub of its own: the stubs' copy keeps its size), the two register functions through stub_io_x as a
 * thunk calls them (r0 = the function, r1 = the value, r2 = pend - 1, r3 = the flags; it restores them and re-derives
 * the budget). Raw words, no emit helper but the stub call (GCC's clones of the emitter stay as they were). Host
 * registers: r4 = guest r0 = the mask until the REG store, then x; r5 (guest r1) = x, then the IME read after the
 * store where the routine keeps it in r1; OLD = the guest register the routine leaves the old IME in (r2 or r3: host
 * r6 or r7); the rest of the results (0, IME's and REG's addresses) at the end; r0-r3 scratch, r3 the flags */
/* one word (out of line: the intrinsic's ~70 words would otherwise be ~70 inlined W) */
static __attribute__((noinline)) void SW(E *e, uint32_t w) { W(e, w); }
static __attribute__((noinline)) uint32_t jit_sdk_emit(E *e, const jit_sdk_sig_t *g)
{
    const interp_blk_t *b = e->b;
    interp_cpu_t *st = e->st;
    uint32_t pend = 0, treg = 0, time = 0, fime, fie, fif, n = g->ncode, oldh = 0, dummy = 0;
    for (uint32_t i = 0; i < n - 1; i++) {
        if (i == g->t_reg) treg = pend - 1u;
        if (i == g->t_ime) time = pend - 1u;
        pend += jit_static_cycles(st, &b->rec[i], 1);
    }
    for (uint32_t r = 0; r < 6; r++) {
        if (g->res[r] == SR_OLD) oldh = 4 + r;
        if (g->res[r] == SR_DUMMY) dummy = 1;   /* (the table has it in r1 only) */
    }
    jit_sdk_fns(&fime, &fie, &fif);
    jit_out_t *o = e->o;
    uint32_t at = o->n;
    SW(e, jit_enc_b(AL, 0, HERE(e), HERE(e) + 12));                              /* b over the two words */
    SW(e, (g->kind & JSK_IF) ? fif : fie);                                     /* at + 1: the REG store's function */
    SW(e, fime);                                                               /* at + 2: writeIme's */
#define SDK_LIT(rd, k) SW(e, 0xE51F0000u | (rd) << 12 | (HERE(e) + 8u - (o->addr + 4u * (at + (k)))))   /* ldr rd, [pc, #-] */
    SW(e, 0xE10F3000u);                                                        /* mrs r3, cpsr */
    SW(e, 0xE5DB0000u | R11_OFF(jit_iod));                                     /* ldrb r0, [r11, #jit_iod] */
    SW(e, 0xE3500000u);                                                        /* cmp r0, #0 */
    SW(e, 0x1A000001u);                                                        /* bne +2 (the direct path is on) */
    SW(e, 0xE128F003u);                                                        /* msr cpsr_f, r3 */
    uint32_t decline = o->n;
    SW(e, 0);                                                                  /* b body: the routine's translation */
    SW(e, 0xE59B0000u | R11_OFF(jit_imep));                                    /* ldr r0, [r11, #jit_imep] */
    SW(e, 0xE5D00000u | oldh << 12);                                           /* ldrb OLD, [r0]: readIme */
    SW(e, 0xE3A01000u);                                                        /* mov r1, #0 */
    SW(e, 0xE5C01000u);                                                        /* strb r1, [r0]: IME = 0 (schedules nothing) */
    SW(e, 0xE59B0000u | R11_OFF(jit_iep));                                     /* ldr r0, [r11, #jit_iep] */
    SW(e, 0xE5905000u | ((g->kind & JSK_IF) ? 8u : 0u));                       /* ldr r5, [r0, #0 / #8]: x = IE / IF */
    static const uint32_t newv[3] = { 0xE1851004u, 0xE1C51004u, 0xE1A01004u };   /* orr r1, r5, r4 / bic / mov r1, r4 */
    SW(e, newv[g->kind & 3]);
    SW(e, 0xE3A02000u | treg);                                                 /* mov r2, #treg (pend - 1) */
    SDK_LIT(0, 1);                                                            /* r0 = jit_tk_w_ie / jit_tk_w_if */
    emit_bl(e, JS_IO_X);                                                      /* (flags back, budget re-derived) */
    SW(e, 0xE10F3000u);                                                        /* mrs r3, cpsr */
    SW(e, 0xE1A04005u);                                                        /* mov r4, r5: guest r0 = x */
    if (dummy) {
        SW(e, 0xE59B0000u | R11_OFF(jit_imep));                                /* ldr r0, [r11, #jit_imep] */
        SW(e, 0xE5D05000u);                                                    /* ldrb r5, [r0]: the IME read */
    }
    /* IME = OLD: writeIme through stub_io_x when it schedules (old & 1, I clear in NooDS's CPSR, ie & irf), else the
     * field and Core::globalCycles = the store's time (jit_emit_thunk's JIO_W_IME) */
    SW(e, 0xE3100001u | oldh << 16);                                           /* tst OLD, #1 */
    uint32_t b1 = o->n; SW(e, 0);                                              /* beq store */
    SW(e, 0xE59B0000u | R11_OFF(noods_cpsr));                                  /* ldr r0, [r11, #noods_cpsr] */
    SW(e, 0xE5900000u);                                                        /* ldr r0, [r0] */
    SW(e, 0xE3100080u);                                                        /* tst r0, #0x80 */
    uint32_t b2 = o->n; SW(e, 0);                                              /* bne store */
    SW(e, 0xE59B0000u | R11_OFF(jit_iep));                                     /* ldr r0, [r11, #jit_iep] */
    SW(e, 0xE5901000u);                                                        /* ldr r1, [r0]: ie lo */
    SW(e, 0xE5902008u);                                                        /* ldr r2, [r0, #8]: irf lo */
    SW(e, 0xE0011002u);                                                        /* and r1, r1, r2 */
    SW(e, 0xE5902004u);                                                        /* ldr r2, [r0, #4]: ie hi */
    SW(e, 0xE590000Cu);                                                        /* ldr r0, [r0, #12]: irf hi */
    SW(e, 0xE0000002u);                                                        /* and r0, r0, r2 */
    SW(e, 0xE1900001u);                                                        /* orrs r0, r0, r1 */
    uint32_t b3 = o->n; SW(e, 0);                                              /* beq store */
    SW(e, 0xE1A01000u | oldh);                                                 /* mov r1, OLD */
    SW(e, 0xE3A02000u | time);                                                 /* mov r2, #time */
    SDK_LIT(0, 2);                                                            /* r0 = jit_tk_w_ime */
    emit_bl(e, JS_IO_X);
    uint32_t bd = o->n; SW(e, 0);                                              /* b done */
    uint32_t store = o->n;
    SW(e, 0xE59B0000u | R11_OFF(jit_lim));                                     /* ldr r0, [r11, #jit_lim] */
    SW(e, 0xE040000Cu);                                                        /* sub r0, r0, r12 */
    SW(e, 0xE2800000u | time);                                                 /* add r0, r0, #time */
    SW(e, 0xE59B1000u | R11_OFF(gcycles));                                     /* ldr r1, [r11, #gcycles] */
    SW(e, 0xE5810000u);                                                        /* str r0, [r1]: the store's time */
    SW(e, 0xE59B0000u | R11_OFF(jit_imep));                                    /* ldr r0, [r11, #jit_imep] */
    SW(e, 0xE2001001u | oldh << 16);                                           /* and r1, OLD, #1 */
    SW(e, 0xE5C01000u);                                                        /* strb r1, [r0] */
    SW(e, 0xE128F003u);                                                        /* msr cpsr_f, r3 */
#undef SDK_LIT
    uint32_t done = o->n;
    if (bd < o->max) {
        o->w[b1] = jit_enc_b(0, 0, o->addr + 4 * b1, o->addr + 4 * store);    /* EQ */
        o->w[b2] = jit_enc_b(1, 0, o->addr + 4 * b2, o->addr + 4 * store);    /* NE */
        o->w[b3] = jit_enc_b(0, 0, o->addr + 4 * b3, o->addr + 4 * store);    /* EQ */
        o->w[bd] = jit_enc_b(AL, 0, o->addr + 4 * bd, o->addr + 4 * done);
    }
    for (uint32_t r = 0; r < 13; r++) {   /* the constants (r0 = x, r1 = x or the IME read, OLD are in place) */
        uint32_t k = g->res[r];
        if (k < SR_ZERO) continue;
        SW(e, k == SR_ZERO ? 0xE3A00000u : 0xE3A00301u);                       /* mov r0, #0 / #0x04000000 */
        if (k == SR_IMEA) SW(e, 0xE3800F82u);                                   /* orr r0, r0, #0x208 */
        if (k == SR_REGA) SW(e, (g->kind & JSK_IF) ? 0xE3800F85u : 0xE3800F84u);   /* #0x214 / #0x210 */
        if (r < 6) SW(e, 0xE1A00000u | (4 + r) << 12);                          /* mov r(4 + r), r0 */
        else SW(e, 0xE58B0030u);                                                 /* str r0, [r11, #48]: r12 */
    }
    e->pend = pend;
    return decline;
}

/* join (cpu/scan_join.h): records i, i + 1, i + 2 are `Bcc +0; B +0; X`, X's class one that is emitted under a
 * condition. Then *x = X with the condition cc, and the triple is 3 static cycles (cc: the taken Bcc; not cc: 1 + 3 for the
 * two branches, whose 4th cycle is the 1 of X's failed condition) and *x. The slice can only stop in or after X (forward
 * branches are not check points), where the time and the next PC are the guest's. Returns X's class, 0 = no triple */
static NDS_COLD_FN int jit_join_at(const interp_cpu_t *st, const interp_blk_t *b, uint32_t i, uint32_t count, interp_rec_t *x)
{
    if (!(nds_jit_sdk & JSDK_JOIN) || b->thumb || i + 2 >= count || !an_join_head(b->rec[i].word, b->rec[i + 1].word)) return 0;
    int cls = classify(st, b, i + 2);
    if (b->rec[i + 2].cond != AL || !((1ull << cls) & (1ull << JC_ALU | 1ull << JC_MUL | 1ull << JC_MULL | 1ull << JC_LIT |
                                                       1ull << JC_LDST | 1ull << JC_HALF | 1ull << JC_LDM | 1ull << JC_STM)))
        return 0;
    if (classify(st, b, i) != JC_B || classify(st, b, i + 1) != JC_B) return 0;   /* (jitnative masks) */
    *x = b->rec[i + 2];
    x->cond = b->rec[i].cond;
    return cls;
}

/* ---- a word-send loop to the GXFIFO, in runs (JSDK_SEND) ----
 * The block is the whole loop of MIi_CpuSend32, from its head:
 *     cmp r0, ip;  ldmia r0!, {r2} LT;  str r2, [r1] LT;  blt head
 * with each LT instruction as it is or as a joined triple (jit_join_at: Platinum's SDK). Returns the cycles of an iteration
 * that goes on to the next one, 0 = another block. (MIi_CpuCopy16 to OAM is not worth a run: Platinum copies 2 halfwords a
 * call, EXP-0102) */
static NDS_COLD_FN uint32_t jit_send_match(interp_cpu_t *st, const interp_blk_t *b, uint32_t count)
{
    uint32_t i = 1, cy;
    if (!(nds_jit_sdk & JSDK_SEND) || st->arm7 || b->thumb || jit_log_stores || !st->jit || !st->ctx || !st->ctx->slices ||
        count < 4 || b->rec[0].word != JSDK_SEND_HEAD || classify(st, b, 0) != JC_ALU) return 0;
    cy = jit_rec_cycles(st, &b->rec[0]);
    for (uint32_t k = 0; k < 2; k++, i++) {
        interp_rec_t xj;
        const interp_rec_t *x;
        if (i >= count) return 0;
        x = &b->rec[i];
        if (jit_join_at(st, b, i, count, &xj)) { x = &xj; i += 2; cy += 3; }
        if (x->cond != 11 || (x->word & 0x0FFFFFFFu) != (k ? 0x05812000u : 0x08B00004u) ||   /* str r2, [r1]; ldmia r0!, {r2} */
            classify(st, b, i) != (k ? JC_LDST : JC_LDM)) return 0;
        cy += jit_rec_cycles(st, x);
    }
    if (i >= count || b->rec[i].cond != 11 || classify(st, b, i) != JC_B || (b->rec[i].word & 0x0F000000u) != 0x0A000000u ||
        b->rec[i].imm != b->pc) return 0;
    cy += 3;
    if (cy > 32 || jit_sdk_slot(st->jit, (uint32_t) (b - st->blocks)) < 0 || !jit_io_thunk_ok(st, 0x04000208u) || !jit_gxq_seen(st)) return 0;
    return cy;   /* (0x04000208: GXFIFO's page, which jit_epoch checks for every listed block) */
}
/* one word of the run (a call each: the cold block it lies in is small) */
static NDS_COLD_FN void jit_sw(E *e, uint32_t w) { SW(e, w); }
/* At P + 8, before the loop's translation: n whole iterations at once, then on into the translation at the loop's head,
 * where they would have led. n is the least of the words left, the words to the end of the source's 16 KB page, the
 * stage's room and the iterations after which the budget is still not negative (each one's blt is a check point), 0 when
 * anything is not as the per-word path would find it at every one of them:
 *   - r1 is GXFIFO, the direct I/O path is on, the stage is open with room, IF bit 21 set, IE & IF 0: the store thunk's
 *     own tests (JIO_W_GXQ). No event runs between two check points that both pass, and the words change none of it;
 *   - the source is word-aligned and its page read-fast in the TLB: what stub9_blkr tests.
 *   - the block's own str has its stage thunk: jit.c switches the run on as it makes that thunk and off as it undoes it
 *     (jit_send_gate). Without the thunk the first word goes through C, which writes Core::globalCycles (the ARM7's
 *     slice can see that time) and the thunk's words do not.
 * After them r0, r2, the stage's pointer and the budget are as the translation leaves them. The flags are dead at the
 * head (its cmp writes NZCV; nothing here writes Q). r0-r3, lr scratch; r4, r5, r6 = guest r0, r1, r2 */
static NDS_COLD_FN void jit_send_emit(E *e, uint32_t cy)
{
    jit_out_t *o = e->o;
    uint32_t out[10], nout = 0, sh = cy <= 16 ? 4 : 5;                     /* (budget / 16 or / 32: never too many) */
#define OUT(c) do { out[nout++] = o->n | (uint32_t) (c) << 28; jit_sw(e, 0); } while (0)
    jit_sw(e, 0xE2450301u);                                                    /* sub r0, r5, #0x04000000 */
    OUT(14);                                                               /* P + 12: off; on: cmp r0, #0x400 (jit_send_gate) */
    OUT(1);
    jit_sw(e, 0xE59B1000u | R11_OFF(jit_gxq));                                 /* ldr r1, [r11, #jit_gxq] */
    jit_sw(e, 0xE3110C01u);                                                    /* tst r1, #0x100: open with room */
    OUT(0);
    jit_sw(e, 0xE59B0030u);                                                    /* ldr r0, [r11, #48]: guest ip, the end */
    jit_sw(e, 0xE0503004u);                                                    /* subs r3, r0, r4: the bytes left */
    OUT(13);                                                               /* le */
    jit_sw(e, 0xE59B2000u | R11_OFF(jit_iep));                                 /* ldr r2, [r11, #jit_iep] */
    jit_sw(e, 0xE5920008u);                                                    /* ldr r0, [r2, #8]: irf lo */
    jit_sw(e, 0xE5922000u);                                                    /* ldr r2, [r2]: ie lo */
    jit_sw(e, 0xE3100602u);                                                    /* tst r0, #0x200000 */
    OUT(0);
    jit_sw(e, 0xE1100002u);                                                    /* tst r0, r2 */
    OUT(1);
    jit_sw(e, 0xE5DB0000u | R11_OFF(jit_iod));                                 /* ldrb r0, [r11, #jit_iod] */
    jit_sw(e, 0xE59BE000u | R11_OFF(tlb));                                     /* ldr lr, [r11, #tlb] */
    jit_sw(e, 0xE3500000u);                                                    /* cmp r0, #0 */
    OUT(0);
    jit_sw(e, 0xE1A02724u);                                                    /* mov r2, r4, lsr #14 */
    jit_sw(e, 0xE79EE102u);                                                    /* ldr lr, [lr, r2, lsl #2]: the page's entry */
    jit_sw(e, 0xE1A00904u);                                                    /* mov r0, r4, lsl #18 */
    jit_sw(e, 0xE31E0001u);                                                    /* tst lr, #1: read-slow */
    jit_sw(e, 0x03140003u);                                                    /* tsteq r4, #3: unaligned */
    OUT(1);
    jit_sw(e, 0xE2833003u);                                                    /* add r3, r3, #3: (the last word may end after ip) */
    jit_sw(e, 0xE2600000u);                                                    /* rsb r0, r0, #0 */
    jit_sw(e, 0xE1A00920u);                                                    /* mov r0, r0, lsr #18: bytes to the page's end, */
    jit_sw(e, 0xE3500000u);                                                    /* cmp r0, #0                       0 = all 16 KB */
    jit_sw(e, 0x03A00901u);                                                    /* moveq r0, #0x4000 */
    jit_sw(e, 0xE1530000u);                                                    /* cmp r3, r0 */
    jit_sw(e, 0x81A03000u);                                                    /* movhi r3, r0 */
    jit_sw(e, 0xE2610000u);                                                    /* rsb r0, r1, #0 */
    jit_sw(e, 0xE20000FCu);                                                    /* and r0, r0, #0xFC: the stage's room, 4 to 252 bytes */
    jit_sw(e, 0xE1530000u);                                                    /* cmp r3, r0 */
    jit_sw(e, 0x81A03000u);                                                    /* movhi r3, r0 */
    jit_sw(e, 0xE153000Cu | (sh - 2) << 7 | 0x40u);                            /* cmp r3, r12, asr #(sh - 2) */
    jit_sw(e, 0xC1A0304Cu | (sh - 2) << 7);                                    /* movgt r3, r12, asr #(sh - 2) */
    jit_sw(e, 0xE1B03143u);                                                    /* movs r3, r3, asr #2: n */
    OUT(13);                                                               /* le */
    jit_sw(e, 0xE3CEE007u);                                                    /* bic lr, lr, #7 */
    jit_sw(e, 0xE08E0004u);                                                    /* add r0, lr, r4: the source */
    jit_sw(e, 0xE0844103u);                                                    /* add r4, r4, r3, lsl #2 */
    jit_sw(e, 0xE3A02000u | cy);                                               /* mov r2, #cy */
    jit_sw(e, 0xE00E0392u);                                                    /* mul lr, r2, r3 */
    jit_sw(e, 0xE04CC00Eu);                                                    /* sub r12, r12, lr */
    jit_sw(e, 0xE3130001u);                                                    /* tst r3, #1 */
    jit_sw(e, 0x14906004u);                                                    /* ldrne r6, [r0], #4 */
    jit_sw(e, 0x14816004u);                                                    /* strne r6, [r1], #4 */
    jit_sw(e, 0xE1B030A3u);                                                    /* movs r3, r3, lsr #1 */
    jit_sw(e, 0x0A000003u);                                                    /* beq 2f */
    jit_sw(e, 0xE8B00044u);                                                    /* 1: ldmia r0!, {r2, r6} */
    jit_sw(e, 0xE2533001u);                                                    /* subs r3, r3, #1 */
    jit_sw(e, 0xE8A10044u);                                                    /* stmia r1!, {r2, r6} */
    jit_sw(e, 0x1AFFFFFBu);                                                    /* bne 1b */
    jit_sw(e, 0xE58B1000u | R11_OFF(jit_gxq));                                 /* 2: str r1, [r11, #jit_gxq] */
#undef OUT
    for (uint32_t k = 0; k < nout; k++) {
        uint32_t at = out[k] & 0x0FFFFFFFu;
        if (at < o->max) o->w[at] = jit_enc_b(out[k] >> 28, 0, o->addr + 4 * at, HERE(e));
    }
    o->sdk = 1;
}

/* jit_emit_block's hooks. One word is tested first, and only the pattern goes on into the cold block (a call there for
 * each block and branch cost 0.3% where many blocks are translated, plat-bag; EXP-0102) */
static NDS_COLD_FN void jit_send(E *e, uint32_t count)
{
    uint32_t cy = jit_send_match(e->st, e->b, count);
    if (cy) jit_send_emit(e, cy);
}
/* A known routine at the block's head: returns the first record left to translate. Not inlined: jit_emit_block must not
 * grow, the hand-ordered code lies after it (this one is in the room before the next boundary, pgo/hot_tns.ld) */
static __attribute__((noinline)) uint32_t jit_head(E *e, uint32_t count, uint32_t *decline)
{
    if (e->o->nosdk) return 0;
    const jit_sdk_sig_t *g = jit_sdk_find(e->st, e->b, count);   /* sdk-leaf: the intrinsic, then its return */
    if (g) { *decline = jit_sdk_emit(e, g); return count - 1; }
    if (e->b->rec[0].word == JSDK_SEND_HEAD) jit_send(e, count);
    return 0;
}
/* Record i, a branch: 0, or it starts a joined triple: its X in *xj, the class of X returned, the branches' cycles added */
static NDS_COLD_FN int jit_join(E *e, uint32_t i, uint32_t count, interp_rec_t *xj)
{
    int cls = jit_join_at(e->st, e->b, i, count, xj);
    if (!cls) return 0;
#ifndef _TINSPIRE
    if (e->o->recoff) e->o->recoff[i + 1] = e->o->recoff[i + 2] = (uint16_t) e->o->n;
#endif
    e->pend += 3u << e->sh;
    e->o->native += 2;
    return cls;
}

uint32_t jit_emit_block(interp_cpu_t *st, const interp_blk_t *b, uint32_t count, jit_out_t *o)
{
    E es, *e = &es;
    e->o = o; e->st = st; e->b = b; e->pend = 0; e->sh = (uint32_t) st->arm7; e->nex = 0; e->leaves = 0;
    uint32_t thumb = b->thumb, p = o->addr;
    W(e, b->pc | thumb);
    /* checked entry (jit_int.h): bl stub_hit, whose shared budget test returns to the body at P + JB_BODY */
    if (!jit_b_reach(p + JB_CHECKED, st->jit->stub[JS_HIT])) o->fail = 1;
    W(e, jit_enc_b(AL, 1, p + JB_CHECKED, st->jit->stub[JS_HIT]));
    _Static_assert(JB_BODY == JB_CHECKED + 4, "the head is the key and one bl");
#if JIT_PROF && JIT_NATIVE
    if (jit_prof_cnt[st->arm7]) emit_prof_inc(e, 0, 1, (uint32_t) (uintptr_t) &jit_prof_cnt[st->arm7][b - st->blocks]);
#endif
    e->fallthrough = 1;
    uint32_t sdk_decl = 0, i = jit_head(e, count, &sdk_decl);
    /* r0 never survives a call. The only exceptions below seed it
     * afresh after a completed load. All state writes are retained. */
    e->temp = -1;
    for (; i < count; i++) {
        e->fallthrough = 1;
        const interp_rec_t *x = &b->rec[i];
#ifndef _TINSPIRE
        if (o->recoff) o->recoff[i] = (uint16_t) o->n;         /* jit-dense: the map's record offsets (measurement) */
#endif
        int cls = classify(st, b, i);
        interp_rec_t xj;
        if (cls == JC_B && (x->word & 0x0FFFFFFFu) == 0x0A000000u) {   /* Bcc +0 (scan_join.h) */
            int k = jit_join(e, i, count, &xj);
            if (k) { cls = k; x = &xj; i += 2; }
        }
        if (!(nds_jit_memreg & JMR_TEMP) || st->arm7 ||
            (cls != JC_ALU && cls != JC_LDST && cls != JC_HALF)) e->temp = -1;
        uint32_t op = rec_op(x);
        if (cls == JC_FALL) {
            emit_fallback(e, x);
            if (st->jit && op < 512) st->jit->s.opfall[op]++;
            continue;
        }
        o->native++;
#if JIT_PROF
        uint32_t n0 = o->n;
#endif
        if (cls == JC_HLERET) {
            /* stage 5 step 1: the HLE IRQ return word. The block's cycles before it are charged first (as before a
             * fallback); the record's own 3 cycles are the first data word, charged by stub_hleret's fast path and by
             * the C case (jit_sys) on its slow path, which gets the record from the second word and goes on after both
             * (only without an HLE BIOS does it fall through: handleReserved's no-op) */
            if (e->pend) emit_sub12(e, AL, e->pend);
            e->pend = 0;
#if JIT_PROF
            emit_prof_inc(e, 1, 2, (uint32_t) (uintptr_t) &jit_prof_hle[st->arm7]);
#endif
            emit_bl(e, JS_HLERET);
            W(e, 3u << e->sh);
            W(e, (uint32_t) (uintptr_t) x);
#if JIT_PROF
            jit_prof_words[st->arm7][cls][0]++;
            jit_prof_words[st->arm7][cls][1] += o->n - n0;
#endif
            continue;
        }
        if (cls == JC_HALT) {   /* dec06 cpucuts item 1 (its cycles are in its exit, or the C case's) */
            uint32_t cy = 0, kind = (uint32_t) jit_halt_kind(st, x, &cy);
            emit_halt(e, x, kind, cy);
#if JIT_PROF
            jit_prof_words[st->arm7][cls][0]++;
            jit_prof_words[st->arm7][cls][1] += o->n - n0;
#endif
            if (kind == 1) break;                              /* (the records after it are not reached) */
            continue;
        }
        if (cls == JC_SWI7) {   /* (its cycles are in its exit, or the C case's) */
            emit_swi7(e, x);
#if JIT_PROF
            jit_prof_words[st->arm7][cls][0]++;
            jit_prof_words[st->arm7][cls][1] += o->n - n0;
#endif
            continue;
        }
        switch (cls) {
        case JC_NOP: break;
        case JC_ALU: emit_alu(e, x); break;
        case JC_LIT:
            emit_lit(e, x);
            if (x->cond == AL && jit_pin[x->rd] < 0) e->temp = x->rd;
            break;
        case JC_NEG: {   /* negDpT: rsbs, V always clear: cmnvs rd, #0 gives N=1 Z=0 C=0 V=0 for 0x80000000 */
            int g[4] = { x->rd, x->rm, G_KEEP, G_KEEP };
            static const int rw[4] = { 2, 1, 0, 0 };
            emit_fields(e, x, 0xE2700000u, g, rw);
            { uint32_t hd = jit_pin[x->rd] >= 0 ? (uint32_t) jit_pin[x->rd] : 0; W(e, 0x63700000u | hd << 16); }
            break;
        }
        case JC_MUL: emit_mul(e, x); break;
        case JC_MULL: emit_mull(e, x); break;
        case JC_DSP: emit_dsp(e, x); break;
        case JC_Q: {
            /* QADD/QSUB/QDADD/QDSUB: bits 11:8 are should-be-zero in ARMv5TE and NooDS decodes the word as a Q op
             * whatever they hold; the host word gets zeros there (review-jit2-hw finding 3: a copied nonzero field
             * is UNPREDICTABLE on the ARM926) */
            uint32_t w = x->word;
            int g[4] = { (int) ((w >> 12) & 15), (int) ((w >> 16) & 15), (int) (w & 15), G_ZERO };
            static const int rw[4] = { 2, 1, 1, 0 };
            emit_fields(e, x, w, g, rw);
            break;
        }
        case JC_CLZ: {
            int g[4] = { x->rd, G_KEEP, x->rm, G_KEEP };
            static const int rw[4] = { 2, 0, 1, 0 };
            emit_fields(e, x, 0x016F0F10u, g, rw);
            break;
        }
        case JC_MRS: emit_mrs(e, x); break;
        case JC_MSR: emit_msr_flags(e, x); break;
        case JC_MRSS: {   /* mrs rd, spsr: r0 = rd, which the stub overwrites with the bank's SPSR when there is one */
            uint32_t tok = cond_open(e, x);
            emit_mov(e, AL, 0, src_reg(e, x, x->rd, 0));
            emit_bl(e, JS_MRS_SPSR);
            put_reg(e, AL, x->rd, 0);
            cond_close(e, x, tok);
            break;
        }
        case JC_MSRS: {   /* msr spsr_<fields>: op_MSR's SYNC_OUT time, r0 = the value, r1 = the fields' bytes */
            uint32_t tok = cond_open(e, x), mask = 0;
            emit_gcycles(e);
            if (x->sub & 2) emit_const(e, AL, 0, x->imm); else emit_mov(e, AL, 0, src_reg(e, x, x->rm, 0));
            for (uint32_t k = 0; k < 4; k++) if (x->rs & (1u << k)) mask |= 0xFFu << (8 * k);
            emit_const(e, AL, 1, mask);
            emit_bl(e, JS_MSR_SPSR);
            cond_close(e, x, tok);
            break;
        }
        case JC_MCR7: {   /* (NooDS's mirror of the CPSR and next_pc, the rest of the SYNC_OUT: as stub_io, jit.c) */
            uint32_t tok = cond_open(e, x);
            emit_gcycles(e);
            cond_close(e, x, tok);
            break;
        }
        case JC_MSRC: {   /* r0 = the value, r2 = pend - 1: stub_msrcf (stage 3), and behind it stub_msrc, which spills
                           * and reloads every pinned register (a mode change) */
            uint32_t tok = cond_open(e, x);
            if (x->sub & 2) emit_const(e, AL, 0, x->imm); else emit_mov(e, AL, 0, src_reg(e, x, x->rm, 0));
            if (nds_jit_x & JX3_MSR) { emit_const(e, AL, 2, e->pend - 1u); emit_bl(e, JS_MSRCF); }
            else emit_bl(e, JS_MSRC);
            add_site(e, i, JIT_TAIL_NONE);
            cond_close(e, x, tok);
            break;
        }
        case JC_BLPFX:   /* jit-dense (JF_BLPFX): no lr constant when the suffix follows natively (it sets lr itself and
                          * its target is the prefix's imm + its own; nothing between them can leave the block) */
            if ((nds_jit_fmt & JF_BLPFX) && i + 1 < count) {
                int nx = classify(st, b, i + 1);
                if (nx == JC_BLSFX || nx == JC_BLXSFX) break;
            }
            emit_const(e, AL, 10, x->imm);
            break;
        case JC_B: emit_branch(e, x, x->imm | thumb, op == OP_S_B ? JE_CHECK : 0, 0, 0, 0); break;
        case JC_BL: emit_branch(e, x, x->imm, op == OP_S_BL ? JE_CHECK : 0, 1, x->pc + 4, 0); break;
        case JC_BLX:
            emit_branch(e, x, (x->imm & ~1u) | 1, op == OP_S_BLX_IMM || op == OP_S_RESERVED ? JE_CHECK : 0, 1, x->pc + 4, 1);
            break;
        case JC_BLSFX:
            emit_branch(e, x, ((b->rec[i - 1].imm + x->imm) & ~1u) | 1, op == OP_S_BL_SUFFIX ? JE_CHECK : 0, 1, (x->pc + 2) | 1, 0);
            break;
        case JC_BLXSFX:
            emit_branch(e, x, (b->rec[i - 1].imm + x->imm) & ~3u, op == OP_S_BLX_SUFFIX ? JE_CHECK : 0, 1, (x->pc + 2) | 1, 2);
            break;
        case JC_LDST: case JC_HALF: emit_mem(e, x, i, cls); break;
        case JC_BX: emit_bx(e, x, 0); break;
        case JC_BLXR: emit_bx(e, x, 1); break;
        case JC_BLSFX_IND:   /* a BL suffix without its prefix in the block: lr + offset, T stays */
            emit_addi(e, AL, 0, 10, x->imm);
            emit_const(e, AL, 10, (x->pc + 2) | 1);
            emit_indirect(e, x, 3, JI_KEEP);
            break;
        case JC_LDPC: emit_ld_pc(e, x, i); break;
        case JC_ALUPC: emit_alu_pc(e, x); break;
        case JC_ERET: emit_eret(e, x); break;
        case JC_LDM: case JC_STM: emit_block(e, x, i, cls); break;
        default: break;
        }
        e->pend += jit_static_cycles(st, x, 1);
#if JIT_PROF
        jit_prof_words[st->arm7][cls][0]++;
        jit_prof_words[st->arm7][cls][1] += o->n - n0;
#endif
        if (sdk_decl) {   /* sdk-leaf: the intrinsic's return is out; the routine's translation follows, from record 0 */
            if (sdk_decl < o->max) o->w[sdk_decl] = jit_enc_b(AL, 0, o->addr + 4 * sdk_decl, HERE(e));
            sdk_decl = 0;
            e->pend = 0;
            o->sdk = 1;
            i = ~0u;
        }
    }
    /* the block's end: the next instruction, unchecked (interp_run.h op_END) */
#if JIT_PROF
    uint32_t nt = o->n;
#endif
#ifndef _TINSPIRE
    if (o->recoff) o->recoff[count] = (uint16_t) o->n;
#endif
    if (e->fallthrough || !(nds_jit_x & JX_DENSE_EXIT))
        emit_exit_code(e, e->pend, b->rec[count].pc | thumb, 0, 0, 0, 0);
    for (uint32_t k = 0; k < e->nex; k++) {
        uint32_t at = e->ex[k].at, cond = at < o->max ? o->w[at] >> 28 : AL;
        if (at < o->max) o->w[at] = jit_enc_b(cond, 0, o->addr + 4 * at, HERE(e));
        emit_exit_code(e, e->ex[k].cycles, e->ex[k].target, e->ex[k].flags, e->ex[k].has_lr, e->ex[k].lr, e->ex[k].tflip);
    }
#if JIT_PROF
    jit_prof_words[st->arm7][JIT_PROF_CLS - 1][0]++;            /* the block's head and its exits after the body */
    jit_prof_words[st->arm7][JIT_PROF_CLS - 1][1] += 4 + o->n - nt;
#endif
    return o->n;
}

/* ---------------------------------------------------------------- per-site I/O thunks (stage 3) ------------- */
/* Synchronize all the words written, including a failed thunk's partial output. */
static uint32_t finish_thunk(jit_out_t *o)
{
    if (o->n) jit_write_code(o->w, o->n * 4);
    return o->fail ? 0 : o->n;
}

#if JIT_PROF
uint32_t jit_thunk_prof;      /* the counter the next thunk increments (jit.c) */
#endif
/* What a site's bl calls once the site's slow access was an I/O register the direct path serves (jit.c
 * jit_thunk_try): the address the thunk was made for goes to the register's function through the shared stub_io /
 * stub_io_x (r2 = the site's pending cycles - 1, r0 = the function, r3 = the flags), any other address to the site's
 * own memory stub, as before (the miss keeps the site in lr). Flag-safe: mrs before the compare, msr
 * on the way to the memory stub; the shared stub restores them. */
/* data < 0: save the site's return address in the load destination
 * (callee-saved) until the handler returns to the thunk. A store's data
 * is already in r1 at this point. */
static void emit_io_return(E *e, int cls, int data)
{
    if (data < 0) emit_mov(e, AL, (uint32_t) -data, 14);
    emit_bl(e, cls ? JS_IO_X : JS_IO);
    if (data < 0) {
        emit_mov(e, AL, 14, (uint32_t) -data);
        emit_mov(e, AL, (uint32_t) -data, 0);
        W(e, 0xE12FFF1Eu);                                     /* bx lr */
    } else if (!e->o->fail) e->o->w[e->o->n - 1] &= ~0x01000000u;
}

uint32_t jit_emit_thunk(interp_cpu_t *st, uint32_t at, uint32_t *w, uint32_t addr, int32_t pend1, uint32_t fn, int cls,
                        uint32_t generic, int inl, int data)
{
    jit_out_t o;
    E es, *e = &es;
    memset(&o, 0, sizeof o);
    o.w = w; o.addr = at; o.max = JIT_THK_WORDS;
    e->o = &o; e->st = st; e->b = 0; e->pend = 0; e->sh = (uint32_t) st->arm7; e->nex = 0; e->leaves = 0;
    uint32_t enc = 0, off = addr - 0x04000000u, hi = 0, eh;
    if ((addr >> 24) != 4 || (off > 0xFFFu && (off < 0x100000u || off > 0x1000FFu))) return 0;
    if (!enc_imm(off, &enc)) {                                 /* (stage 5: off = hi + low byte, two encodable parts) */
        hi = off & ~0xFFu;
        if (!enc_imm(hi, &eh) || !enc_imm(off & 0xFFu, &enc)) return 0;
    }
    if (data < 0 && generic + 4 == st->jit->stub[JS_LDREG - data - 4]) emit_mov(e, AL, 0, (uint32_t) -data);
    W(e, 0xE10F3000u);                                         /* mrs r3, cpsr */
    W(e, 0xE2402301u);                                         /* sub r2, r0, #0x04000000 */
    if (hi) W(e, 0xE2422000u | eh);   /* sub r2, r2, #hi */
    W(e, 0xE3520000u | enc);                                   /* cmp r2, #off (or its low byte) */
    uint32_t bne = o.n;
    W(e, 0);                                                   /* bne miss */
#if JIT_PROF
    if (jit_thunk_prof) emit_prof_inc(e, 0, 2, jit_thunk_prof);   /* (JITPROF=1: the thunk's served accesses) */
#endif
    if (data > 0) emit_mov(e, AL, 1, (uint32_t) data);
    if (inl == JIO_W_GXQ) {
        /* geom-lazy (DEVNOTES "geom-lazy"): a GXFIFO word of the ARM9 goes into the stage (st->jit_gxq, the next free
         * word; Gpu3D::gxqClose delivers the words at the engine's next access, before anything else reaches it) when
         * bit 8 of the pointer is set (clear: closed, full at 63 words, or never attached: null) and the delivery's
         * GXFIFO interrupt is nothing now: IF bit 21 already set and IE & IF zero (the ARM9's IE high word is always
         * 0, writeIe's mask), the CPU running. No time is written: nothing in the delivery reads it (gxfast=2).
         * Anything else goes to the register's function through stub_io_x as before; a closed stage (the eager
         * engine, every word of MKDS and NSMB) falls through to it after three instructions. r0, r2 scratch; r1 the
         * value, r3 the flags, lr, r12 kept */
        emit_ldr(e, AL, 0, R11_OFF(jit_gxq));
        W(e, 0xE3100C01u);                                     /* tst r0, #0x100 (Gpu3D::GXQ_ROOM) */
        uint32_t bq = o.n; W(e, 0);                            /* bne stage */
        uint32_t slow = o.n;
        emit_const(e, AL, 2, (uint32_t) pend1);
        emit_const(e, AL, 0, fn);
        emit_bl(e, JS_IO_X);
        o.w[o.n - 1] &= ~0x01000000u;                          /* (b, not bl: lr stays the site's) */
        if (bq < o.max) o.w[bq] = jit_enc_b(1, 0, at + 4 * bq, HERE(e));   /* NE */
        emit_ldr(e, AL, 2, R11_OFF(jit_iep));
        W(e, 0xE5920008u);                                     /* ldr r0, [r2, #8]: irf lo */
        W(e, 0xE3100602u);                                     /* tst r0, #0x200000 */
        uint32_t b1 = o.n; W(e, 0);                            /* beq slow: IF bit 21 clear */
        if (b1 < o.max) o.w[b1] = jit_enc_b(0, 0, at + 4 * b1, at + 4 * slow);
        W(e, 0xE5922000u);                                     /* ldr r2, [r2]: ie lo */
        W(e, 0xE1120000u);                                     /* tst r2, r0 */
        uint32_t b2 = o.n; W(e, 0);                            /* bne slow: an interrupt enabled and requested */
        if (b2 < o.max) o.w[b2] = jit_enc_b(1, 0, at + 4 * b2, at + 4 * slow);
        emit_ldr(e, AL, 0, R11_OFF(jit_gxq));
        W(e, 0xE4801004u);                                     /* str r1, [r0], #4 */
        emit_str(e, AL, 0, R11_OFF(jit_gxq));
        W(e, 0xE128F003u);                                     /* msr cpsr_f, r3 */
        W(e, 0xE12FFF1Eu);                                     /* bx lr */
        if (bne < o.max) o.w[bne] = jit_enc_b(1, 0, at + 4 * bne, HERE(e));   /* NE */
        W(e, 0xE128F003u);                                     /* miss: msr cpsr_f, r3 */
        if (!jit_b_reach(HERE(e), generic)) o.fail = 1;
        W(e, jit_enc_b(AL, 0, HERE(e), generic));
        (void) cls;
        return finish_thunk(&o);
    }
    if (inl) {
        /* stage 5 step 2: an interrupt register done here (interp_glue.cpp jit_io_inline): Core::globalCycles = the
         * access's start time, L - r12 + pend - 1 (what stub_io writes), then the Interpreter's field through
         * st->jit_imep / jit_iep (ie at +0, irf at +8); a store of IME or IE that would schedule the interrupt it
         * enables (writeIme / writeIe: ime, ie & irf both words, I clear in NooDS's CPSR mirror) goes to the register's
         * function through stub_io_x instead, with nothing written. r0, r2 scratch (r1 the value, r3 the flags, lr
         * the site, r12 the budget stay); r4 / r5 pushed around the check */
        uint32_t slow = 0;
        emit_ldr(e, AL, 2, R11_OFF(jit_lim));
        W(e, 0xE042200Cu);                                     /* sub r2, r2, r12 */
        emit_addi(e, AL, 2, 2, (uint32_t) pend1);
        emit_ldr(e, AL, 0, R11_OFF(gcycles));
        W(e, 0xE5802000u);                                     /* str r2, [r0] */
        switch (inl) {
        case JIO_R_IME: emit_ldr(e, AL, 0, R11_OFF(jit_imep)); W(e, 0xE5D00000u); break;   /* ldrb r0, [r0] */
        case JIO_R_IE:  emit_ldr(e, AL, 0, R11_OFF(jit_iep)); W(e, 0xE5900000u); break;    /* ldr r0, [r0] */
        case JIO_R_IF:  emit_ldr(e, AL, 0, R11_OFF(jit_iep)); W(e, 0xE5900008u); break;    /* ldr r0, [r0, #8] */
        case JIO_W_IF:
            emit_ldr(e, AL, 0, R11_OFF(jit_iep));
            W(e, 0xE5902008u);                                 /* ldr r2, [r0, #8] */
            W(e, 0xE1C22001u);                                 /* bic r2, r2, r1 */
            W(e, 0xE5802008u);                                 /* str r2, [r0, #8] */
            break;
        case JIO_W_IME: {
            W(e, 0xE3110001u);                                 /* tst r1, #1 */
            uint32_t b1 = o.n; W(e, 0);                        /* beq store: IME 0 schedules nothing */
            emit_ldr(e, AL, 0, R11_OFF(noods_cpsr));
            W(e, 0xE5900000u);                                 /* ldr r0, [r0] */
            W(e, 0xE3100080u);                                 /* tst r0, #0x80 */
            uint32_t b2 = o.n; W(e, 0);                        /* bne store: I set */
            W(e, 0xE92D0030u);                                 /* push {r4, r5} */
            emit_ldr(e, AL, 0, R11_OFF(jit_iep));
            W(e, 0xE8900035u);                                 /* ldmia r0, {r0, r2, r4, r5}: ie lo, hi, irf lo, hi */
            W(e, 0xE0000004u);                                 /* and r0, r0, r4 */
            W(e, 0xE0022005u);                                 /* and r2, r2, r5 */
            W(e, 0xE8BD0030u);                                 /* pop {r4, r5} */
            W(e, 0xE1900002u);                                 /* orrs r0, r0, r2 */
            slow = o.n; W(e, 0);                               /* bne slow: writeIme schedules */
            if (b1 < o.max) o.w[b1] = jit_enc_b(0, 0, at + 4 * b1, HERE(e));   /* EQ */
            if (b2 < o.max) o.w[b2] = jit_enc_b(1, 0, at + 4 * b2, HERE(e));   /* NE */
            emit_ldr(e, AL, 0, R11_OFF(jit_imep));
            W(e, 0xE2012001u);                                 /* and r2, r1, #1 */
            W(e, 0xE5C02000u);                                 /* strb r2, [r0] */
            break;
        }
        case JIO_W_IE: {
            /* the new low word: writeIe(0, ~0, v)'s mask, ARM9 0xFFFFFF7F (bit 7 kept), ARM7 (not GBA mode) all */
            if (!st->arm7) {
                emit_ldr(e, AL, 0, R11_OFF(jit_iep));
                W(e, 0xE5900000u);                             /* ldr r0, [r0] */
                W(e, 0xE2000080u);                             /* and r0, r0, #0x80 */
                W(e, 0xE3C12080u);                             /* bic r2, r1, #0x80 */
                W(e, 0xE1822000u);                             /* orr r2, r2, r0 */
            } else W(e, 0xE1A02001u);                          /* mov r2, r1 */
            emit_ldr(e, AL, 0, R11_OFF(jit_imep));
            W(e, 0xE5D00000u);                                 /* ldrb r0, [r0] */
            W(e, 0xE3500000u);                                 /* cmp r0, #0 */
            uint32_t b1 = o.n; W(e, 0);                        /* beq store: IME off */
            emit_ldr(e, AL, 0, R11_OFF(noods_cpsr));
            W(e, 0xE5900000u);                                 /* ldr r0, [r0] */
            W(e, 0xE3100080u);                                 /* tst r0, #0x80 */
            uint32_t b2 = o.n; W(e, 0);                        /* bne store: I set */
            W(e, 0xE92D0030u);                                 /* push {r4, r5} */
            emit_ldr(e, AL, 0, R11_OFF(jit_iep));
            W(e, 0xE5904008u);                                 /* ldr r4, [r0, #8]: irf lo */
            W(e, 0xE0044002u);                                 /* and r4, r4, r2: & the new ie lo */
            W(e, 0xE5905004u);                                 /* ldr r5, [r0, #4]: ie hi */
            W(e, 0xE590000Cu);                                 /* ldr r0, [r0, #12]: irf hi */
            W(e, 0xE0000005u);                                 /* and r0, r0, r5 */
            W(e, 0xE1900004u);                                 /* orrs r0, r0, r4 */
            W(e, 0xE8BD0030u);                                 /* pop {r4, r5} */
            slow = o.n; W(e, 0);                               /* bne slow: writeIe schedules */
            if (b1 < o.max) o.w[b1] = jit_enc_b(0, 0, at + 4 * b1, HERE(e));   /* EQ */
            if (b2 < o.max) o.w[b2] = jit_enc_b(1, 0, at + 4 * b2, HERE(e));   /* NE */
            emit_ldr(e, AL, 0, R11_OFF(jit_iep));
            W(e, 0xE5802000u);                                 /* str r2, [r0] */
            break;
        }
        default: o.fail = 1; return finish_thunk(&o);
        }
        W(e, 0xE128F003u);                                     /* msr cpsr_f, r3 (an mrs value: NZCVQ) */
        if (data < 0) emit_mov(e, AL, (uint32_t) -data, 0);
        W(e, 0xE12FFF1Eu);                                     /* bx lr */
        if (slow) {
            if (slow < o.max) o.w[slow] = jit_enc_b(1, 0, at + 4 * slow, HERE(e));   /* NE: the register's function */
            emit_const(e, AL, 2, (uint32_t) pend1);
            emit_const(e, AL, 0, fn);
            emit_bl(e, JS_IO_X);
            o.w[o.n - 1] &= ~0x01000000u;                      /* (b, not bl: lr stays the site's) */
        }
        if (bne < o.max) o.w[bne] = jit_enc_b(1, 0, at + 4 * bne, HERE(e));   /* NE */
        W(e, 0xE128F003u);                                     /* miss: msr cpsr_f, r3 */
        if (!jit_b_reach(HERE(e), generic)) o.fail = 1;
        W(e, jit_enc_b(AL, 0, HERE(e), generic));
        (void) cls;
        return finish_thunk(&o);
    }
    emit_const(e, AL, 2, (uint32_t) pend1);                    /* r2 = pend - 1 */
    emit_const(e, AL, 0, fn);                                  /* r0 = the register's function (r12 is the budget) */
    emit_io_return(e, cls, data);
    if (bne < o.max) o.w[bne] = jit_enc_b(1, 0, at + 4 * bne, HERE(e));   /* NE */
    W(e, 0xE128F003u);                                         /* miss: msr cpsr_f, r3 (an mrs value: NZCVQ) */
    if (!jit_b_reach(HERE(e), generic)) o.fail = 1;
    W(e, jit_enc_b(AL, 0, HERE(e), generic));                  /* b the site's memory stub */
    return finish_thunk(&o);
}

/* Let the compiled register transfer access an ordinary host span after checking the guest I/O address and
 * publishing the record's timestamp. IE and IF are collected in jit_iobuf. DIV/SQRT operand words already live
 * contiguously, and their full-word stores only need to mark the result dirty. A different address takes the
 * original block stub with r0, r1 and the guest flags intact. */
uint32_t jit_emit_io_span(interp_cpu_t *st, uint32_t at, uint32_t *w, int32_t pend1, uint32_t generic,
                          uint32_t addr, uint32_t direct, uint32_t due)
{
    jit_out_t o;
    E es, *e = &es;
    memset(&o, 0, sizeof o);
    o.w = w; o.addr = at; o.max = JIT_THK_WORDS;
    e->o = &o; e->st = st; e->b = 0; e->pend = 0; e->sh = (uint32_t) st->arm7; e->nex = 0; e->leaves = 0;
    uint32_t offset;
    if (!enc_imm(addr - 0x04000000u, &offset)) return 0;
    W(e, 0xE10F3000u);                                         /* mrs r3, cpsr */
    W(e, 0xE2402301u);                                         /* sub r2, r0, #0x04000000 */
    W(e, 0xE3520000u | offset);                                /* cmp r2, #offset */
    uint32_t bne = o.n;
    W(e, 0);                                                   /* bne miss */
#if JIT_PROF
    if (jit_thunk_prof) emit_prof_inc(e, 0, 2, jit_thunk_prof);
#endif
    emit_ldr(e, AL, 2, R11_OFF(jit_lim));
    W(e, 0xE042200Cu);                                         /* sub r2, r2, r12 */
    emit_addi(e, AL, 2, 2, (uint32_t) pend1);
    emit_ldr(e, AL, 0, R11_OFF(gcycles));
    W(e, 0xE5802000u);                                         /* str r2, [r0]: Core::globalCycles */
    if (direct) {
        if (due) {
            emit_const(e, AL, 2, due);
            emit_const(e, AL, 0, 1);
            W(e, 0xE5C20000u);                                 /* strb r0, [r2]: mark math result due */
        }
        emit_const(e, AL, 0, direct);                          /* the generated LDM/STM transfers the operands */
    } else {
        emit_ldr(e, AL, 2, R11_OFF(jit_iep));
        W(e, 0xE5920000u);                                         /* ldr r0, [r2]: IE */
        W(e, 0xE5922008u);                                         /* ldr r2, [r2, #8]: IF */
        emit_str(e, AL, 0, R11_OFF(jit_iobuf[0]));
        emit_str(e, AL, 2, R11_OFF(jit_iobuf[1]));
        emit_addi(e, AL, 0, 11, R11_OFF(jit_iobuf[0]));            /* r0 = the buffer: the run's "host pointer" */
    }
    W(e, 0xE128F003u);                                         /* msr cpsr_f, r3 */
    W(e, 0xE12FFF1Eu);                                         /* bx lr */
    if (bne < o.max) o.w[bne] = jit_enc_b(1, 0, at + 4 * bne, HERE(e));   /* NE */
    W(e, 0xE128F003u);                                         /* miss: msr cpsr_f, r3 */
    if (!jit_b_reach(HERE(e), generic)) o.fail = 1;
    W(e, jit_enc_b(AL, 0, HERE(e), generic));
    return finish_thunk(&o);
}

/* stage 5 step 2: a family's thunk (interp_glue.cpp jit_io_family): any aligned address in [0x4000000 + lo, + n) goes
 * to the family's function, which reads the address from st->jit_arg; anything else to the site's memory stub. The
 * flags as jit_emit_thunk keeps them (mrs first; stub_io restores them, the miss path with msr). runs (review-jit5-hw
 * finding 2): only the words in these {start, bytes} pairs from lo are the family's (the command ports' holes miss:
 * no address the family has no function for reaches Memory::write from a thunk) */
uint32_t jit_emit_fthunk(interp_cpu_t *st, uint32_t at, uint32_t *w, uint32_t base, uint32_t lo, uint32_t n,
                         uint32_t amask, const uint16_t *runs, int32_t pend1, uint32_t fn, int cls, uint32_t generic, int data)
{
    jit_out_t o;
    E es, *e = &es;
    memset(&o, 0, sizeof o);
    o.w = w; o.addr = at; o.max = JIT_THK_WORDS;
    e->o = &o; e->st = st; e->b = 0; e->pend = 0; e->sh = (uint32_t) st->arm7; e->nex = 0; e->leaves = 0;
    uint32_t ebase, elo = 0, en;
    if (!enc_imm(base, &ebase) || (lo && !enc_imm(lo, &elo)) || !enc_imm(n, &en) || amask > 0xFFu) return 0;
    if (data < 0 && generic + 4 == st->jit->stub[JS_LDREG - data - 4]) emit_mov(e, AL, 0, (uint32_t) -data);
    W(e, 0xE10F3000u);                                         /* mrs r3, cpsr */
    W(e, 0xE2402000u | ebase);                                 /* sub r2, r0, #base */
    if (lo) W(e, 0xE2422000u | elo);                           /* sub r2, r2, #lo */
    W(e, 0xE3520000u | en);                                    /* cmp r2, #n */
    uint32_t bhs = o.n;
    W(e, 0);                                                   /* bhs miss (below lo wraps high) */
    W(e, 0xE3100000u | amask);                                 /* tst r0, #amask */
    uint32_t bne = o.n;
    W(e, 0);                                                   /* bne miss */
    uint32_t okb[16], nok = 0, holes = 0;
    if (runs) {   /* r2 = the offset from lo: each run as an unsigned range test on r2 less the run's start */
        uint32_t sub = 0;
        for (; runs[1] && nok < 16; runs += 2) {
            uint32_t d = runs[0] - sub, ed, el;
            if (runs[0] < sub || !enc_imm(d, &ed) || !enc_imm(runs[1], &el)) {
                o.fail = 1;
                return finish_thunk(&o);
            }
            if (d) W(e, 0xE2422000u | ed);                     /* sub r2, r2, #(start - the last start) */
            sub = runs[0];
            W(e, 0xE3520000u | el);                            /* cmp r2, #bytes */
            okb[nok++] = o.n;
            W(e, 0);                                           /* blo ok */
        }
        if (runs[1]) {
            o.fail = 1;
            return finish_thunk(&o);
        }
        holes = o.n;
        W(e, 0);                                               /* b miss */
    }
    for (uint32_t i = 0; i < nok; i++) if (okb[i] < o.max) o.w[okb[i]] = jit_enc_b(3, 0, at + 4 * okb[i], HERE(e));   /* LO */
    if (data > 0) emit_mov(e, AL, 1, (uint32_t) data);
    emit_str(e, AL, 0, R11_OFF(jit_arg));                      /* the address for the family's function */
#if JIT_PROF
    if (jit_thunk_prof) emit_prof_inc(e, 0, 2, jit_thunk_prof);   /* (after the str: r1 is the value) */
#endif
    emit_const(e, AL, 2, (uint32_t) pend1);
    emit_const(e, AL, 0, fn);
    emit_io_return(e, cls, data);
    if (bhs < o.max) o.w[bhs] = jit_enc_b(2, 0, at + 4 * bhs, HERE(e));   /* HS */
    if (bne < o.max) o.w[bne] = jit_enc_b(1, 0, at + 4 * bne, HERE(e));   /* NE */
    if (holes && holes < o.max) o.w[holes] = jit_enc_b(AL, 0, at + 4 * holes, HERE(e));
    W(e, 0xE128F003u);                                         /* miss: msr cpsr_f, r3 */
    if (!jit_b_reach(HERE(e), generic)) o.fail = 1;
    W(e, jit_enc_b(AL, 0, HERE(e), generic));
    return finish_thunk(&o);
}

/* the ARM7's code-page store thunk: the site's pending cycles and the TLB entry it was made for, then stub7_cw* */
uint32_t jit_emit_cwthunk(interp_cpu_t *st, uint32_t at, uint32_t *w, uint32_t entry, int32_t pend1, int stub)
{
    jit_out_t o;
    E es, *e = &es;
    memset(&o, 0, sizeof o);
    o.w = w; o.addr = at; o.max = JIT_THK_WORDS;
    e->o = &o; e->st = st; e->b = 0; e->pend = 0; e->sh = (uint32_t) st->arm7; e->nex = 0; e->leaves = 0;
#if JIT_PROF
    if (jit_thunk_prof) emit_prof_inc(e, 2, 3, jit_thunk_prof);   /* (JITPROF=1: every call, served or not) */
#endif
    emit_const(e, AL, 2, (uint32_t) pend1);
    emit_const(e, AL, 3, entry);
    emit_bl(e, stub);
    o.w[o.n - 1] &= ~0x01000000u;                              /* (b: lr stays the site's) */
    return finish_thunk(&o);
}

/* ---------------------------------------------------------------- MEMSIM=1: sizing of guard groups (PC only) -- */
/* dec05-mem "measure first": what a guard checked once per block would turn into direct accesses. For every block run
 * (jit.c jit_pc_exec calls jit_memsim_rec before each record) the block's memory records are grouped by base register
 * as the emitter could do it statically (the base unchanged or moved by constants since the group's first access),
 * the group's guard is evaluated against the live TLB when its first member is reached (one 16 KB page, the entry
 * fast for the group's directions, every member aligned), and the members that then execute are counted. Printed at
 * exit as "memsim:" lines per frame class (MEMSIM_SPLIT = accesses a frame from which a frame is a drawing one). */
#if defined(JIT_MEMSIM) && !defined(__arm__)
#include <stdio.h>
#include <stdlib.h>
#define MG_MAXG 24
typedef struct { uint8_t base, n, ld, st, m4, m2, first, pad; int32_t lo, hi; } mg_grp_t;
typedef struct { int8_t g; uint8_t size, mem, store, bcls, isconst, blk, pad; int32_t off, roff; uint32_t caddr; } mg_rec_t;
typedef struct { mg_grp_t g[MG_MAXG]; mg_rec_t r[AN_MAX_INSNS + 2]; uint32_t ng; } mg_t;
static uint32_t ms_bases = 0x7FFF, ms_flags = 1, ms_span = 4096, ms_min = 2, ms_split = 30000;
static int ms_init;

static void mg_build(const interp_cpu_t *st, const interp_blk_t *b, uint32_t count, mg_t *mg)
{
    int8_t cur[16];
    int32_t delta[16];
    uint8_t kc[16];
    uint32_t kv[16];
    memset(cur, -1, sizeof cur); memset(delta, 0, sizeof delta); memset(kc, 0, sizeof kc); memset(kv, 0, sizeof kv);
    mg->ng = 0;
    for (uint32_t i = 0; i < count && i <= AN_MAX_INSNS; i++) {
        const interp_rec_t *x = &b->rec[i];
        mg_rec_t *r = &mg->r[i];
        int cls = classify(st, b, i), cond = x->cond != AL;
        uint32_t op = rec_op(x), w = x->word, kill = 0;
        memset(r, 0, sizeof *r); r->g = -1;
        int mem = 0, store = 0, wb = 0, isblk = 0;
        uint32_t rn = x->rn, size = 0, written = 0;
        int32_t off = 0, wbd = 0, len = 0;
        if (cls == JC_FALL || cls == JC_ERET || cls == JC_HLERET) kill = 0xFFFF;
        else if (cls == JC_LDST || cls == JC_HALF) {
            uint32_t k = cls == JC_LDST ? op - OP_LDST : op - OP_HALF, mode = (k / 2) % 3, reg = k & 1;
            int load = cls == JC_LDST ? !((k / 6) & 1) : k / 6 != 1;
            size = cls == JC_LDST ? ((k / 6) >= 2 ? 1 : 4) : (k / 6 == 2 ? 1 : 2);
            mem = reg ? 2 : 1; store = !load; len = (int32_t) size;
            if (!reg) { off = mode == 2 ? 0 : (int32_t) x->imm; if (mode) { wb = 1; wbd = (int32_t) x->imm; } }
            else if (mode) kill |= 1u << rn;
            if (load) written |= 1u << x->rd;
        } else if (cls == JC_LDM || cls == JC_STM) {
            uint32_t list = x->imm, m = x->rs, mode = x->sub & 3;
            if (x->sub & 8) { mem = 2; kill = 0xFFFF; }
            else {
                mem = 1; isblk = 1; size = 4; len = (int32_t) (4 * m); store = cls == JC_STM;
                off = (int32_t) (mode == 0 ? 4u - 4u * m : mode == 1 ? 0u : mode == 2 ? 0u - 4u * m : 4u);
                if (x->sub & 4) { wb = 1; wbd = (mode & 1) ? (int32_t) (4 * m) : -(int32_t) (4 * m); }
                if (cls == JC_LDM) written |= list & 0x7FFF;
            }
        } else if (cls == JC_LDPC) {
            int pre = (w >> 24) & 1, up = (w >> 23) & 1, wbk = !pre || ((w >> 21) & 1);
            size = 4; len = 4;
            if (w & (1u << 25)) { mem = 2; if (wbk) kill |= 1u << rn; }
            else {
                int32_t im = up ? (int32_t) (w & 0xFFF) : -(int32_t) (w & 0xFFF);
                mem = 1; off = pre ? im : 0;
                if (wbk) { wb = 1; wbd = im; }
            }
        } else if (cls == JC_ALU) {
            uint32_t k = op - OP_ALU, aluop = k >> 3, kind = k & 3;
            if (!(aluop >= 8 && aluop <= 11)) {
                uint32_t rd = x->rd;
                if (!cond && kind == 0 && (aluop == 4 || aluop == 2) && rd == rn && rd < 15) {
                    int32_t d = aluop == 4 ? (int32_t) x->imm : -(int32_t) x->imm;
                    delta[rd] += d; kv[rd] += (uint32_t) d;
                } else if (!cond && kind == 0 && aluop == 13 && rd < 15) { kill |= 1u << rd; kc[rd] = 2; kv[rd] = x->imm; }
                else if (rd < 15) written |= 1u << rd;
            }
        } else if (cls == JC_LIT) { if (x->rd < 15) { kill |= 1u << x->rd; if (!cond) { kc[x->rd] = 2; kv[x->rd] = x->imm; } else kc[x->rd] = 0; } }
        else if (cls == JC_NEG || cls == JC_CLZ || cls == JC_MRS || cls == JC_MRSS) written |= 1u << x->rd;
        else if (cls == JC_SWI7) kill = 0xFFFF;               /* (its C case may run: as a fallback) */
        else if (cls == JC_MUL) written |= 1u << ((w >> 16) & 15);
        else if (cls == JC_MULL) written |= 1u << ((w >> 16) & 15) | 1u << ((w >> 12) & 15);
        else if (cls == JC_DSP) written |= 1u << ((w >> 16) & 15) | (x->sub >= 12 ? 1u << ((w >> 12) & 15) : 0);
        else if (cls == JC_Q) written |= 1u << ((w >> 12) & 15);
        else if (cls == JC_MSRC) kill |= 0x7F00;
        else if (cls == JC_BLPFX || cls == JC_BL || cls == JC_BLX || cls == JC_BLSFX || cls == JC_BLXSFX || cls == JC_BLXR ||
                 cls == JC_BLSFX_IND) written |= 1u << 14;
        r->mem = (uint8_t) mem; r->store = (uint8_t) store; r->size = (uint8_t) size; r->blk = (uint8_t) isblk; r->roff = off;
        r->bcls = (uint8_t) (rn == 13 ? 0 : rn >= 15 ? 3 : jit_pin[rn] >= 0 ? 1 : 2);
        if (mem == 1 && rn < 15 && kc[rn]) { r->isconst = 1; r->caddr = kv[rn] + (uint32_t) off; }
        if (mem == 1 && rn >= 15 && !isblk) { r->isconst = 1; r->caddr = interp_pcv(x) + (uint32_t) off; }
        if (mem == 1 && rn < 15 && ((ms_bases >> rn) & 1) && (!isblk || (ms_flags & 1)) && !(cls == JC_LDPC && !(ms_flags & 1))) {
            int32_t o = delta[rn] + off;
            int g = cur[rn];
            if (g >= 0) {
                int32_t lo = mg->g[g].lo < o ? mg->g[g].lo : o, hi = mg->g[g].hi > o + len ? mg->g[g].hi : o + len;
                if ((uint32_t) (hi - lo) > ms_span) g = -1;
            }
            if (g < 0 && mg->ng < MG_MAXG) {
                g = (int) mg->ng++;
                mg_grp_t *q = &mg->g[g];
                memset(q, 0, sizeof *q);
                q->base = (uint8_t) rn; q->first = (uint8_t) i; q->lo = 0; q->hi = 0;
                cur[rn] = (int8_t) g; delta[rn] = 0; o = off;
                q->lo = o; q->hi = o + len;
            }
            if (g >= 0) {
                mg_grp_t *q = &mg->g[g];
                if (o < q->lo) q->lo = o;
                if (o + len > q->hi) q->hi = o + len;
                q->n++;
                if (store) q->st = 1; else q->ld = 1;
                if (size == 4) q->m4 |= (uint8_t) (1u << (o & 3));
                if (size == 2) q->m2 |= (uint8_t) (1u << (o & 1));
                r->g = (int8_t) g; r->off = o;
            }
        }
        if (wb) { if (cond) kill |= 1u << rn; else { delta[rn] += wbd; kv[rn] += (uint32_t) wbd; } }
        kill |= written;
        /* a written base ends its group; a register just set to a constant (kc 2) stays one until its next write */
        for (uint32_t g = 0; g < 15; g++) if ((kill >> g) & 1) { cur[g] = -1; delta[g] = 0; kc[g] = kc[g] == 2; }
    }
    for (uint32_t i = 0; i < count && i <= AN_MAX_INSNS; i++)
        if (mg->r[i].g >= 0 && mg->g[mg->r[i].g].n < ms_min) mg->r[i].g = -1;
}

typedef struct { uint32_t key, used; uint32_t fr[5], tot[2][5], failed, nfail[3]; uint8_t base, n, cpu, pad; } ms_gs_t;
#define MS_TAB 65536
static ms_gs_t ms_tab[MS_TAB];
/* [cpu][frame class][counter] */
enum { MS_ACC, MS_SCAL, MS_BLK, MS_REGOFF, MS_SP, MS_PIN, MS_UNPIN, MS_PCB, MS_CONST, MS_CONSTFAST, MS_MEMBER, MS_GUARD, MS_DIRECT, MS_FAIL,
       MS_FAILPAGE, MS_FAILTAG, MS_FAILALIGN, MS_LOSTMEM, MS_ENTER, MS_RECS, MS_SLOWNOW, MS_BGUARD, MS_CONSTNOGRP, MS_IMMFAST, MS_IMMSLOW,
       MS_RG, MS_FLD = MS_RG + 9, MS_FST, MS_FBLK, MS_F02, MS_FDTCM, MS_FMIRROR, MS_PAGES, MS_HTLB4, MS_HTLB64, MS_HTLB1M, MS_TSCAL, MS_TBLK, MS_THALF, MS_TUNAL, MS_TW0, MS_TW1, MS_TCYC, MS_N };
static uint32_t ms_pg[2][4096], ms_htlb[2][3][32][2];
static uint8_t ms_hrr[2][3][32];
static uint64_t ms_fr[2][MS_N], ms_tot[2][2][MS_N];
static uint32_t ms_frames[2];
static uint64_t ms_hist[2][2][9], ms_histfr[2][9];
static struct { const interp_blk_t *b; uint32_t key; mg_t mg; uint8_t live[MG_MAXG]; uint8_t nx[MG_MAXG]; ms_gs_t *gs[MG_MAXG]; int any; } ms_cur[2];

/* jit-dead-flags (EXP-0111, ROADMAP W1.1): how often the host flags need not survive a stub. A record's flags are dead
 * when every later path of its block writes N, Z, C and V before something reads them or can leave the block. Three
 * rules: 0 only branches, system records and fallbacks see the flags (ROADMAP's wording); 1 also a store, whose slow
 * path can end the slice (the CPSR an interrupt then saves is the guest's); 2 also a load. Q is never clobbered. */
enum { FD_LD32, FD_LDS, FD_ST32, FD_STS, FD_LDM, FD_STM, FD_LIT, FD_ENTER, FD_HIT, FD_LOOP, FD_K };
enum { FL_LD, FL_ST, FL_LDHIT, FL_STHIT, FL_SHORT_LD, FL_REFETCH_LD, FL_SNAP_LD, FL_SHORT_ST, FL_REFETCH_ST, FL_SNAP_ST, FL_N };
static uint64_t fd_fr[2][FD_K][4], fd_tot[2][2][FD_K][4], fl_fr[2][FL_N], fl_tot[2][2][FL_N];
static struct { uint8_t after[3][AN_MAX_INSNS + 2], in[3]; uint8_t direct[AN_MAX_INSNS + 2]; } fd_cur[2];
static uint8_t fd_last[2], fd_slow[2];      /* the last record: a taken direct check point; a slow access (1 load, 2 store) */
static uint32_t fd_lastkey[2];
static void fd_build(const interp_cpu_t *st, const interp_blk_t *b, uint32_t count)
{
    int c = st->arm7;
    uint8_t live[3] = { 15, 15, 15 };
    for (uint32_t i = count; i-- > 0; ) {
        const interp_rec_t *x = &b->rec[i];
        an_rec_t r;
        memset(&r, 0, sizeof r);
        if (i > AN_MAX_INSNS) continue;
        if (x->thumb) an_decode_thumb(&r, x->hw, x->pc, !c); else an_decode_arm(&r, x->word, x->pc, !c);
        int cls = classify(st, b, i), sys = (r.flags & (AF_BRANCH | AF_SYSTEM)) || cls == JC_FALL || cls == JC_ERET ||
                  cls == JC_HLERET || cls == JC_HALT || cls == JC_SWI7 || cls == JC_MSRC;
        fd_cur[c].direct[i] = (r.flags & AF_DIRECT) != 0 || cls == JC_BLSFX || cls == JC_BLXSFX;
        for (int k = 0; k < 3; k++) {
            int see = sys || i == count - 1 || (k >= 1 && (r.flags & AF_MEM_W)) || (k >= 2 && (r.flags & AF_MEM_R));
            /* (what follows a memory record is counted without its own slow path: that is the variant's own problem) */
            fd_cur[c].after[k][i] = sys || i == count - 1 ? 15 : live[k];
            uint8_t l = see ? 15 : live[k];
            if (!(r.flags & AF_COND) && !see) l &= (uint8_t) ~r.nzcv_write;
            live[k] = (l | r.nzcv_read) & 15;
        }
    }
    for (int k = 0; k < 3; k++) fd_cur[c].in[k] = live[k];
}
static void fd_add(int c, int k, const uint8_t live[3])
{
    fd_fr[c][k][0]++;
    for (int v = 0; v < 3; v++) fd_fr[c][k][1 + v] += !live[v];
}
static void fd_enter(const interp_cpu_t *st, const interp_blk_t *b, uint32_t count)
{
    int c = st->arm7;
    fd_build(st, b, count);
    fd_add(c, FD_ENTER, fd_cur[c].in);
    if (fd_last[c]) { fd_add(c, FD_HIT, fd_cur[c].in); if (fd_lastkey[c] == b->key) fd_add(c, FD_LOOP, fd_cur[c].in); }
    fd_last[c] = 0; fd_lastkey[c] = b->key;
}
static void fd_mem(int c, uint32_t i, int k)
{
    uint8_t l[3] = { fd_cur[c].after[0][i], fd_cur[c].after[1][i], fd_cur[c].after[2][i] };
    fd_add(c, k, l);
}
/* after the record ran: did a slow access leave the block as jit_leave_slow would? */
void jit_memsim_after(const interp_cpu_t *st)
{
    int c = st->arm7, s = fd_slow[c];
    if (!s) return;
    fd_slow[c] = 0;
    fl_fr[c][s == 1 ? FL_LD : FL_ST]++;
    if (st->hit) fl_fr[c][s == 1 ? FL_LDHIT : FL_STHIT]++;
    int o = s == 1 ? FL_SHORT_LD : FL_SHORT_ST;
    if (st->shorten) fl_fr[c][o]++;
    if (st->refetch) fl_fr[c][o + 1]++;
    if (st->snap_n) fl_fr[c][o + 2]++;
}
static void fd_report(int f, double n)
{
    static const char *nk[FD_K] = { "ld32", "ld16/8", "st32", "st16/8", "ldm", "stm", "literal", "block-enters", "direct-checks", "self-loop-checks" };
    static const char *nl[FL_N] = { "slow-loads", "slow-stores", "slow-load+hit", "slow-store+hit", "load-shorten", "load-refetch", "load-snap",
                                    "store-shorten", "store-refetch", "store-snap" };
    for (int c = 0; c < 2; c++) {
        printf("deadflags: %s arm%d %-17s %10s %10s %10s %10s\n", f ? "drawing" : "idle", c ? 7 : 9, "a frame", "all", "naive", "store-safe", "strict");
        for (int k = 0; k < FD_K; k++)
            printf("deadflags:   %-24s %10.1f %10.1f %10.1f %10.1f\n", nk[k], (double) fd_tot[c][f][k][0] / n, (double) fd_tot[c][f][k][1] / n,
                   (double) fd_tot[c][f][k][2] / n, (double) fd_tot[c][f][k][3] / n);
        for (int k = 0; k < FL_N; k++) printf("deadflags:   %-24s %10.2f\n", nl[k], (double) fl_tot[c][f][k] / n);
    }
}

/* the estimate's unit costs in tenths of a cycle, from the measured map (notes/dec05-cpuprof.md 2.1-2.3, Twinleaf fast
 * mode, drawing frame): an executed block word 6.2 cycles (11.916 ms of 760,189 words); a scalar stub call 18.7 cycles
 * beyond the guest's own data (1.79 ms of about 37,800 calls); an LDM/STM stub call 23.7 (0.94 ms of about 15,700).
 * Today a scalar site is 3 words, an LDM/STM's address set-up and call 3.3. The design: a guard call 3 words and 25
 * cycles (range, tag and alignment check, the host base stored), a direct access 2 words and 3 cycles (the host base
 * reloaded from the state block; "lr" variant: 1 word and 1 cycle for every member after a group's first) */
#define MS_C_SCAL (3 * 62 + 187)
#define MS_C_BLK (33 * 62 / 10 + 237)
#define MS_C_GUARD (3 * 62 + 250)
#define MS_C_DIRECT (2 * 62 + 30)
#define MS_C_DIRECT_LR (62 + 10)
static void ms_report(void)
{
    static const char *nm[MS_N] = { "accesses", "scalar", "ldm/stm", "reg-offset", "base-sp", "base-pinned", "base-unpinned", "base-pc",
        "const-addr", "const-addr-fast", "group-members", "guards", "direct", "guard-fails", "fail-page", "fail-tag", "fail-align",
        "members-after-fail", "block-enters", "records", "member-slow-now", "blocks-with-guard", "const-fast-not-direct", "addr-fast-now", "addr-slow-now",
        "region-00/01", "region-02", "region-03", "region-04", "region-05", "region-06", "region-07", "region-ff", "region-other",
        "fast-loads", "fast-stores", "fast-ldm/stm", "fast-in-main-ram", "fast-in-dtcm", "fast-in-ram-mirror", "fast-4k-pages", "hw-tlb-miss-4k", "hw-tlb-miss-64k", "hw-tlb-miss-1m",
        "t-form-scalar", "t-form-ldm/stm", "stays-stub-half/s8", "fast-unaligned", "t-words-today", "t-words-t-form", "t-cycles-saved" };
    for (int f = 0; f < 2; f++) {
        if (!ms_frames[f]) continue;
        printf("memsim: %s frames %u (bases %x flags %x span %u min %u)\n", f ? "drawing" : "idle", ms_frames[f], ms_bases, ms_flags, ms_span, ms_min);
        fd_report(f, (double) ms_frames[f]);
        for (int k = 0; k < MS_N; k++)
            printf("memsim:   %-20s arm9 %9.1f  arm7 %9.1f\n", nm[k], (double) ms_tot[0][f][k] / ms_frames[f] / (k == MS_TCYC ? 10 : 1),
                   (double) ms_tot[1][f][k] / ms_frames[f] / (k == MS_TCYC ? 10 : 1));
        printf("memsim:   Part 2 (T forms): arm9 %.3f ms a frame, arm7 %.3f ms\n", (double) ms_tot[0][f][MS_TCYC] / 10 / ms_frames[f] / 396000.0,
               (double) ms_tot[1][f][MS_TCYC] / 10 / ms_frames[f] / 396000.0);
        for (int c = 0; c < 2; c++) {
            printf("memsim:   arm%d members per passed group run:", c ? 7 : 9);
            for (int k = 0; k < 9; k++) printf(" %d:%.1f", k, (double) ms_hist[c][f][k] / ms_frames[f]);
            printf("\n");
        }
        /* never-failing groups only */
        for (int c = 0; c < 2; c++) {
            uint64_t g = 0, d = 0, m = 0, fg = 0, fm = 0, ngr = 0, nfg = 0;
            int64_t before = 0, after = 0, afterlr = 0, pb = 0, pa = 0, pal = 0, pg = 0, pm = 0;
            for (uint32_t i = 0; i < MS_TAB; i++) {
                ms_gs_t *s = &ms_tab[i];
                if (!s->used || s->cpu != c) continue;
                if (s->failed) { fg += s->tot[f][0]; fm += s->tot[f][2]; nfg++; }
                else {
                    g += s->tot[f][0]; d += s->tot[f][1]; m += s->tot[f][2]; ngr++;
                    /* [3] = the members' cost today, [4] = how many members were a group run's first */
                    int64_t b = s->tot[f][3], a = (int64_t) s->tot[f][0] * MS_C_GUARD + (int64_t) s->tot[f][2] * MS_C_DIRECT;
                    int64_t al = (int64_t) s->tot[f][0] * MS_C_GUARD + (int64_t) s->tot[f][4] * MS_C_DIRECT +
                                 ((int64_t) s->tot[f][2] - (int64_t) s->tot[f][4]) * MS_C_DIRECT_LR;
                    before += b; after += a; afterlr += al;
                    /* a group the emitter would keep: one that pays over the whole run (it cannot know: an upper bound) */
                    if (s->tot[0][3] + s->tot[1][3] > (uint64_t) (s->tot[0][0] + s->tot[1][0]) * MS_C_GUARD + (uint64_t) (s->tot[0][2] + s->tot[1][2]) * MS_C_DIRECT) {
                        pb += b; pa += a; pal += al; pg += s->tot[f][0]; pm += s->tot[f][2];
                    }
                }
            }
            printf("memsim:   arm%d estimate, never-failing groups: today %.0f cycles a frame, direct %.0f (%.3f ms saved), with lr reuse %.0f (%.3f ms)\n",
                   c ? 7 : 9, (double) before / 10 / ms_frames[f], (double) after / 10 / ms_frames[f],
                   (double) (before - after) / 10 / ms_frames[f] / 396000.0, (double) afterlr / 10 / ms_frames[f],
                   (double) (before - afterlr) / 10 / ms_frames[f] / 396000.0);
            printf("memsim:   arm%d estimate, only the groups that pay over the run: guards %.1f members %.1f, %.3f ms saved, with lr reuse %.3f ms\n",
                   c ? 7 : 9, (double) pg / ms_frames[f], (double) pm / ms_frames[f], (double) (pb - pa) / 10 / ms_frames[f] / 396000.0,
                   (double) (pb - pal) / 10 / ms_frames[f] / 396000.0);
            printf("memsim:   arm%d never-failing groups %llu: guards %.1f members %.1f (saved calls %.1f); failing groups %llu: guards %.1f members %.1f\n",
                   c ? 7 : 9, (unsigned long long) ngr, (double) g / ms_frames[f], (double) m / ms_frames[f],
                   ((double) m - (double) g) / ms_frames[f], (unsigned long long) nfg, (double) fg / ms_frames[f], (double) fm / ms_frames[f]);
        }
    }
}
void jit_memsim_frame(uint32_t n)
{
    (void) n;
    uint64_t acc = ms_fr[0][MS_ACC] + ms_fr[1][MS_ACC];
    int f = acc >= ms_split;
    if (getenv("MEMSIM_FRAMES")) printf("memsim: frame %u accesses %llu + %llu\n", n, (unsigned long long) ms_fr[0][MS_ACC], (unsigned long long) ms_fr[1][MS_ACC]);
    ms_frames[f]++;
    for (int c = 0; c < 2; c++) for (int k = 0; k < MS_N; k++) { ms_tot[c][f][k] += ms_fr[c][k]; ms_fr[c][k] = 0; }
    for (int c = 0; c < 2; c++) for (int k = 0; k < 9; k++) { ms_hist[c][f][k] += ms_histfr[c][k]; ms_histfr[c][k] = 0; }
    for (int c = 0; c < 2; c++) {
        for (int k = 0; k < FD_K; k++) for (int v = 0; v < 4; v++) fd_tot[c][f][k][v] += fd_fr[c][k][v];
        for (int k = 0; k < FL_N; k++) fl_tot[c][f][k] += fl_fr[c][k];
    }
    memset(fd_fr, 0, sizeof fd_fr); memset(fl_fr, 0, sizeof fl_fr);
    memset(ms_pg, 0, sizeof ms_pg);
    for (uint32_t i = 0; i < MS_TAB; i++) {
        ms_gs_t *s = &ms_tab[i];
        if (!s->used) continue;
        for (int k = 0; k < 5; k++) { s->tot[f][k] += s->fr[k]; s->fr[k] = 0; }
    }
}
void jit_memsim_reset(void)
{
    memset(ms_fr, 0, sizeof ms_fr); memset(ms_histfr, 0, sizeof ms_histfr);
    memset(fd_fr, 0, sizeof fd_fr); memset(fl_fr, 0, sizeof fl_fr);
    for (uint32_t i = 0; i < MS_TAB; i++) memset(ms_tab[i].fr, 0, sizeof ms_tab[i].fr);
}
static int ms_cond(uint32_t cond, uint32_t cpsr)
{
    uint32_t n = cpsr >> 31, z = (cpsr >> 30) & 1, c = (cpsr >> 29) & 1, v = (cpsr >> 28) & 1;
    switch (cond) {
    case 0: return z; case 1: return !z; case 2: return c; case 3: return !c; case 4: return n; case 5: return !n;
    case 6: return v; case 7: return !v; case 8: return c && !z; case 9: return !c || z; case 10: return n == v;
    case 11: return n != v; case 12: return !z && n == v; case 13: return z || n != v; default: return 1;
    }
}
static int ms_fast(const interp_cpu_t *st, uint32_t a, int ld, int stw)
{
    uint32_t i = a >> 14;
    if (i >= st->tlb_n) return 0;
    uint32_t t = (uint32_t) st->tlb[i];
    return !((ld && (t & TLB_RSLOW)) || (stw && (t & TLB_WSLOW)));
}
/* Part 2's estimate (notes/dec05-mem.md): a fast access as an LDRT / STRT / LDRBT / STRBT in line (the guest's RAM
 * mapped at its own addresses, the page's permission standing for the TLB tag). The words of today's site (emit_mem,
 * emit_block) against the T form's; halfword and signed-byte accesses have no T form on ARMv5 and stay stub calls.
 * Cycles saved = the words at 6.2 + the stub call's 18.7 (scalar) or 23.7 (LDM / STM). */
static void ms_tform(const interp_cpu_t *st, const interp_rec_t *x, const mg_rec_t *r, uint32_t a)
{
    int c = st->arm7;
    uint32_t op = rec_op(x), today = 0, tf = 0;
    int pn = x->rn < 15 && jit_pin[x->rn] >= 0;
    if (r->blk) {
        uint32_t list = x->imm, m = x->rs, mode = x->sub & 3, wb = (x->sub & 4) != 0, load = !r->store;
        uint32_t first = mode == 0 ? 4u - 4u * m : mode == 1 ? 0u : mode == 2 ? 0u - 4u * m : 4u;
        uint32_t head = (pn ? 0u : 1u) + 1u + (wb ? (pn ? 1u : (mode == 2 ? 1u : 2u)) : 0u);
        uint32_t xt = 0, xf = 0;
        (void) first;
        for (uint32_t l = list & 0x7FFF; l; ) {
            uint32_t g = (uint32_t) __builtin_ctz(l), n = 0;
            if (jit_pin[g] >= 0) { while (l && jit_pin[__builtin_ctz(l)] >= 0) { n++; l &= l - 1; } xt += 1; xf += n; continue; }
            uint32_t g0 = g, glast = g;
            while (l && n < 4 && jit_pin[__builtin_ctz(l)] < 0) { glast = (uint32_t) __builtin_ctz(l); n++; l &= l - 1; }
            xt += (n == 4 && glast == g0 + 3) ? 4u : n + 1u;
            xf += 2 * n;
        }
        if (list & 0x8000) { xt += load ? 1u : 2u; xf += load ? 1u : 2u; }
        today = head + 2u + xt; tf = head + xf;
        ms_fr[c][MS_TBLK]++;
        ms_fr[c][MS_TCYC] += (uint64_t) (((int64_t) today - (int64_t) tf) * 62 + 237);
    } else {
        uint32_t k = op >= OP_HALF ? op - OP_HALF : op - OP_LDST, mode = (k / 2) % 3, reg = k & 1;
        int half = op >= OP_HALF, load = !r->store, pd = x->rd < 15 && jit_pin[x->rd] >= 0;
        int pm = reg && x->rm < 15 && jit_pin[x->rm] >= 0;
        if (rec_op(x) == OP_LD_PC || rec_op(x) == OP_S_LD_PC) { half = 0; mode = 0; reg = 0; pd = 1; }
        if (r->size == 4 && (a & 3)) ms_fr[c][MS_TUNAL]++;
        if (half || (r->size == 4 && (a & 3))) { ms_fr[c][MS_THALF]++; return; }
        uint32_t ad = reg ? 1u + (pm ? 0u : 1u) : (r->roff || mode) ? 1u : pn ? 1u : 0u;
        today = (pn ? 0u : 1u) + ad + (mode == 1 ? 1u : mode == 2 ? 2u : 0u) + 1u + (load ? 1u : 1u + (pd ? 0u : 1u));
        uint32_t tad = mode == 2 ? (pn ? 0u : 1u) : mode == 1 ? 1u + (pn ? 0u : 1u) : reg ? 1u + (pm ? 0u : 1u) : r->roff ? 1u : 0u;
        tf = (pn ? 0u : 1u) + tad + 1u + (pd ? 0u : 1u) + (load && pd && pn && x->rd == x->rn && !mode && !reg && !r->roff ? 1u : 0u);
        ms_fr[c][MS_TSCAL]++;
        ms_fr[c][MS_TCYC] += (uint64_t) (((int64_t) today - (int64_t) tf) * 62 + 187);
    }
    ms_fr[c][MS_TW0] += today; ms_fr[c][MS_TW1] += tf;
}
void jit_memsim_enter(interp_cpu_t *st, const interp_blk_t *b, uint32_t count)
{
    int c = st->arm7;
    if (!ms_init) {
        ms_init = 1;
        if (getenv("MEMSIM_BASES")) ms_bases = (uint32_t) strtoul(getenv("MEMSIM_BASES"), 0, 0);
        if (getenv("MEMSIM_FLAGS")) ms_flags = (uint32_t) strtoul(getenv("MEMSIM_FLAGS"), 0, 0);
        if (getenv("MEMSIM_SPAN")) ms_span = (uint32_t) strtoul(getenv("MEMSIM_SPAN"), 0, 0);
        if (getenv("MEMSIM_MIN")) ms_min = (uint32_t) strtoul(getenv("MEMSIM_MIN"), 0, 0);
        if (getenv("MEMSIM_SPLIT")) ms_split = (uint32_t) strtoul(getenv("MEMSIM_SPLIT"), 0, 0);
        atexit(ms_report);
    }
    /* the run that ends here: its passed groups' sizes */
    for (uint32_t g = 0; g < ms_cur[c].mg.ng && ms_cur[c].b; g++)
        if (ms_cur[c].live[g] == 1) ms_histfr[c][ms_cur[c].nx[g] > 8 ? 8 : ms_cur[c].nx[g]]++;
    ms_cur[c].b = b; ms_cur[c].key = b->key;
    mg_build(st, b, count, &ms_cur[c].mg);
    memset(ms_cur[c].live, 0, sizeof ms_cur[c].live);
    memset(ms_cur[c].nx, 0, sizeof ms_cur[c].nx);
    ms_cur[c].any = 0;
    for (uint32_t g = 0; g < ms_cur[c].mg.ng; g++) {
        const mg_grp_t *q = &ms_cur[c].mg.g[g];
        uint32_t key = b->key * 2654435761u ^ ((uint32_t) q->first << 8 | q->base | (uint32_t) c << 20), h = (key ^ key >> 15) % MS_TAB;
        ms_gs_t *s = 0;
        for (uint32_t t = 0; t < MS_TAB; t++, h = (h + 1) % MS_TAB) {
            s = &ms_tab[h];
            if (!s->used) { s->used = 1; s->key = b->key; s->base = q->base; s->n = q->first; s->cpu = (uint8_t) c; break; }
            if (s->key == b->key && s->base == q->base && s->n == q->first && s->cpu == c) break;
        }
        ms_cur[c].gs[g] = s;
    }
    ms_fr[c][MS_ENTER]++;
    fd_enter(st, b, count);
}
void jit_memsim_rec(interp_cpu_t *st, const interp_blk_t *b, const interp_rec_t *x)
{
    int c = st->arm7;
    uint32_t i = (uint32_t) (x - b->rec);
    if (ms_cur[c].b != b || ms_cur[c].key != b->key || i > AN_MAX_INSNS) return;
    const mg_rec_t *r = &ms_cur[c].mg.r[i];
    int exec = x->cond == AL || ms_cond(x->cond, st->cpsr);
    ms_fr[c][MS_RECS]++;
    fd_last[c] = (uint8_t) (exec && rec_op(x) > OP_S_FIRST && fd_cur[c].direct[i]);
    if (r->g >= 0 && !ms_cur[c].live[r->g]) {                   /* the guard, where its first member is reached */
        const mg_grp_t *q = &ms_cur[c].mg.g[r->g];
        uint32_t b0 = st->r[q->base], lo = b0 + (uint32_t) q->lo, hi = b0 + (uint32_t) q->hi - 1;
        int why = 0;
        if ((lo >> 14) != (hi >> 14)) why = 1;
        else if (!ms_fast(st, lo, q->ld, q->st)) why = 2;
        else {
            for (uint32_t k = 0; k < 4; k++) if (((q->m4 >> k) & 1) && ((b0 + k) & 3)) why = 3;
            for (uint32_t k = 0; k < 2; k++) if (((q->m2 >> k) & 1) && ((b0 + k) & 1)) why = 3;
        }
        ms_cur[c].live[r->g] = why ? 2 : 1;
        ms_fr[c][MS_GUARD]++;
        if (!ms_cur[c].any) { ms_cur[c].any = 1; ms_fr[c][MS_BGUARD]++; }
        ms_cur[c].gs[r->g]->fr[0]++;
        if (why) { ms_fr[c][MS_FAIL]++; ms_fr[c][MS_FAILPAGE + why - 1]++; ms_cur[c].gs[r->g]->failed = 1; }
    }
    if (!exec || !r->mem) return;
    ms_fr[c][MS_ACC]++;
    ms_fr[c][r->blk ? MS_BLK : MS_SCAL]++;
    if (r->mem == 2) ms_fr[c][MS_REGOFF]++;
    ms_fr[c][MS_SP + r->bcls]++;
    if (r->isconst) {
        ms_fr[c][MS_CONST]++;
        if (x->rn == 15 && ms_fast(st, r->caddr, 1, 0)) fd_mem(c, i, FD_LIT);
        if (ms_fast(st, r->caddr, !r->store, r->store)) { ms_fr[c][MS_CONSTFAST]++; if (!(r->g >= 0 && ms_cur[c].live[r->g] == 1)) ms_fr[c][MS_CONSTNOGRP]++; }
    }
    if ((r->mem == 1 && x->rn < 15) || (r->mem == 2 && r->size && x->rn < 15 && x->rm < 15)) {
        uint32_t a = st->r[x->rn] + (uint32_t) r->roff, rg;
        if (r->mem == 2) {                                      /* a register offset: as interp_run.h shifts it */
            uint32_t v = st->r[x->rm], amt = x->rs, t = x->sub, k = rec_op(x) >= OP_HALF ? 7 : t;
            uint32_t o = k == 7 ? v : k == 0 ? v << amt : k == 1 ? v >> amt : k == 2 ? (uint32_t) ((int32_t) v >> amt) :
                         k == 3 ? (v >> amt | v << (32 - amt)) : k == 4 ? 0 : k == 5 ? (uint32_t) ((int32_t) v >> 31) :
                         (v >> 1 | ((st->cpsr >> 29) & 1) << 31);
            uint32_t kk = rec_op(x) >= OP_HALF ? rec_op(x) - OP_HALF : rec_op(x) - OP_LDST, mode = (kk / 2) % 3;
            a = mode == 2 ? st->r[x->rn] : (x->flags & IPF_NEG) ? st->r[x->rn] - o : st->r[x->rn] + o;
        }
        rg = a >> 24;
        int fast = ms_fast(st, a, !r->store, r->store);
        ms_fr[c][fast ? MS_IMMFAST : MS_IMMSLOW]++;
        if (fast) fd_mem(c, i, r->blk ? (r->store ? FD_STM : FD_LDM) : r->size == 4 ? (r->store ? FD_ST32 : FD_LD32) : r->store ? FD_STS : FD_LDS);
        else fd_slow[c] = r->store ? 2 : 1;
        ms_fr[c][MS_RG + (rg < 2 ? 0 : rg < 8 ? rg - 1 : rg == 0xFF ? 7 : 8)]++;
        if (fast) ms_fr[c][r->blk ? MS_FBLK : r->store ? MS_FST : MS_FLD]++;
        if (fast && rg == 2) ms_fr[c][MS_F02]++;
        if (fast) ms_tform(st, x, r, a);
        if (fast && !c && a - st->dtcm_base < st->dtcm_rlen) ms_fr[c][MS_FDTCM]++;
        else if (fast && rg == 2 && a >= 0x02400000u) ms_fr[c][MS_FMIRROR]++;
        if (fast) {
            /* a 64-entry two-way hardware TLB (the ARM926's main TLB) over these accesses alone, the window mapped
             * with 4 KB pages, 64 KB pages or 1 MB sections: misses (table walks) a frame */
            static const uint8_t sh[3] = { 12, 16, 20 };
            for (int k = 0; k < 3; k++) {
                uint32_t pg = (a >> sh[k]) + 1, set = (pg - 1) & 31;
                if (ms_htlb[c][k][set][0] != pg && ms_htlb[c][k][set][1] != pg) {
                    ms_htlb[c][k][set][ms_hrr[c][k][set]++ & 1] = pg;
                    ms_fr[c][MS_HTLB4 + k]++;
                }
            }
        }
        if (fast) {                                             /* how many 4 KB pages and megabytes a frame touches */
            uint32_t pg = a >> 12, h = (pg * 2654435761u) >> 20;
            while (ms_pg[c][h] && ms_pg[c][h] != pg + 1) h = (h + 1) & 4095;
            if (!ms_pg[c][h]) { ms_pg[c][h] = pg + 1; ms_fr[c][MS_PAGES]++; }
        }
    }
    if (r->g >= 0) {
        ms_fr[c][MS_MEMBER]++;
        ms_cur[c].gs[r->g]->fr[2]++;
        ms_cur[c].gs[r->g]->fr[3] += r->blk ? MS_C_BLK : MS_C_SCAL;
        if (ms_cur[c].live[r->g] == 1) {
            ms_fr[c][MS_DIRECT]++; ms_cur[c].gs[r->g]->fr[1]++;
            if (!ms_cur[c].nx[r->g]) ms_cur[c].gs[r->g]->fr[4]++;
            if (ms_cur[c].nx[r->g] < 255) ms_cur[c].nx[r->g]++;
        }
        else ms_fr[c][MS_LOSTMEM]++;
    }
}
#endif
