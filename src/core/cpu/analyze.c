/* Written for NDSpire (#115) from the ARM Architecture Reference Manual, ARM DDI 0100I. */
#include "analyze.h"

#include <stddef.h>
#include <string.h>

#include "thumb2arm.h"

_Static_assert(AN_PAGE == 0x1000u, "page-boundary fast path assumes 4 KB pages");
_Static_assert(sizeof(an_rec_t) == 32, "an_rec_t must be 32 bytes");
_Static_assert(offsetof(an_rec_t, word) == 0 && offsetof(an_rec_t, pc) == 4 &&
               offsetof(an_rec_t, pc_value) == 8 && offsetof(an_rec_t, target) == 12 &&
               offsetof(an_rec_t, reads) == 16 && offsetof(an_rec_t, writes) == 18 &&
               offsetof(an_rec_t, flags) == 20 && offsetof(an_rec_t, nzcv_read) == 22 &&
               offsetof(an_rec_t, nzcv_write) == 23 && offsetof(an_rec_t, hw) == 24 &&
               offsetof(an_rec_t, kind) == 26 && offsetof(an_rec_t, live) == 28 &&
               offsetof(an_rec_t, nzcv_live) == 30,
               "an_rec_t layout must match analyze_arm.S");
_Static_assert(offsetof(an_block_t, pc) == 0 && offsetof(an_block_t, next_pc) == 4 &&
               offsetof(an_block_t, count) == 8 && offsetof(an_block_t, thumb) == 10 &&
               offsetof(an_block_t, arm9) == 11 && offsetof(an_block_t, end) == 12 &&
               offsetof(an_block_t, idle) == 13 && offsetof(an_block_t, rec) == 16,
               "an_block_t layout must match analyze_arm.S");

#if !defined(__arm__) || defined(__thumb__) || defined(AN_FORCE_C)

/* bits of an ARM word with the same meaning in many encodings (A3.4.1, A5.2.1, A5.4.1) */
#define S_BIT 0x00100000u       /* data processing and multiplies: update the flags */
#define L_BIT 0x00100000u       /* loads and stores: load */
#define W_BIT 0x00200000u       /* loads and stores: writeback */
#define P_BIT 0x01000000u       /* loads and stores: pre-indexed or plain offset */
#define I_BIT 0x02000000u       /* data processing: immediate operand; LDR and STR: register offset */

/* bits of a register mask */
#define LR 0x4000u
#define PC 0x8000u

/* groups of status flags */
#define NZ        (AN_N | AN_Z)
#define NZCV      (NZ | AN_C | AN_V)
#define ALL_FLAGS (NZCV | AN_Q)

/* What an instruction does, packed so that few values have to be carried from the many cases to an_decode_word's end. */
typedef struct effect {
    uint32_t kind;
    uint32_t flags;         /* AF_*, TESTS(AN_*) and SETS(AN_*) */
    uint32_t regs;          /* the registers it reads, and WRITES(the registers it writes) */
    uint32_t target;
} effect;

#define TESTS(nzcv)  ((uint32_t) (nzcv) << 16)
#define SETS(nzcv)   ((uint32_t) (nzcv) << 24)
#define WRITES(regs) ((uint32_t) (regs) << 16)

/*
 * The register named by the four bits of w from bit `at` on, as a bit of a mask. By position, because the manual's names for
 * the fields move: Rd is in bits 15 to 12, but in bits 19 to 16 of a multiply.
 */
static inline uint32_t reg(uint32_t w, int at)
{
    return 1u << (w >> at & 15);
}

/*
 * The functions below get an effect that says "undefined": AK_UNDEF, AF_SYSTEM and no registers. They describe the
 * instruction in it if the word has a meaning. They follow the lines of figure A3-1 and the extension spaces of A3.16.
 */

/* A3.4 and A5.1: immediate operand (I = 1). Caller ruled out bits 24:23=10 with S=0, so S=0 always writes Rd. */
static inline void data_processing_imm(effect *e, uint32_t w)
{
    /* Table A3-2 without memory loads or literal-pool masks:
     *   reads Rn: all ops except MOV(13) and MVN(15) => (op & 13) != 13
     *   writes Rd: all ops except TST(8)..CMN(11)    => (op & 12) != 8
     *   arithmetic (sets C,V): 2..7, 10..11          => (op & 12) == 4 || (op & 6) == 2
     *   uses C: ADC(5), SBC(6), RSC(7)               => (op - 5) <= 2 */
    const uint32_t op = w >> 21 & 15u;
    uint32_t regs = (op & 13u) != 13u ? reg(w, 16) : 0u;
    uint32_t flags = 0u;

    if (__builtin_expect(op - 5u <= 2u, 0)) flags = TESTS(AN_C);

    if (w & S_BIT) {
        if ((op & 12u) == 4u || (op & 6u) == 2u) {
            flags |= SETS(NZCV);
        } else {
            flags |= (w & 0xF00u) ? SETS(NZ | AN_C) : SETS(NZ);         /* A5.1.3: rotate_imm 0 leaves C alone */
        }
        if ((op & 12u) != 8u) {
            regs |= WRITES(reg(w, 12));
            if (__builtin_expect((regs & WRITES(PC)) != 0u, 0))         /* the CPSR comes from the SPSR (A2.5.2) */
                flags |= SETS(ALL_FLAGS) | AF_SETS_PC_MODE;
        }
    } else {
        regs |= WRITES(reg(w, 12));
    }
    e->kind = AK_ALU;
    e->flags = flags;
    e->regs = regs;
}

/* A3.4 and A5.1: register operand (I = 0). Caller ruled out bits 7:4=1xx1 and bits 24:23=10 with S=0. */
static inline void data_processing_reg(effect *e, uint32_t w)
{
    const uint32_t op = w >> 21 & 15u;
    uint32_t regs = reg(w, 0);
    uint32_t flags = 0u;

    if (__builtin_expect(op - 5u <= 2u, 0)) flags = TESTS(AN_C);

    if ((op & 13u) != 13u) regs |= reg(w, 16);
    if (__builtin_expect((w & 0x10u) != 0u, 0)) {
        regs |= reg(w, 8);                                              /* the shift amount is in a register */
    } else if (__builtin_expect((w & 0xFF0u) == 0x060u, 0)) {
        flags |= TESTS(AN_C);                                           /* RRX (A5.1.13) */
    }
    if (w & S_BIT) {
        if ((op & 12u) == 4u || (op & 6u) == 2u) {
            flags |= SETS(NZCV);
        } else if (__builtin_expect((w & 0x10u) != 0u, 0)) {
            flags |= SETS(NZ | AN_C) | TESTS(AN_C);                     /* a shift by 0 gives the old C (A5.1.6) */
        } else {
            flags |= (w & 0xFF0u) ? SETS(NZ | AN_C) : SETS(NZ);         /* A5.1.4: LSL #0 leaves C alone */
        }
        if ((op & 12u) != 8u) {
            regs |= WRITES(reg(w, 12));
            if (__builtin_expect((regs & WRITES(PC)) != 0u, 0))
                flags |= SETS(ALL_FLAGS) | AF_SETS_PC_MODE;
        }
    } else {
        regs |= WRITES(reg(w, 12));
    }
    e->kind = AK_ALU;
    e->flags = flags;
    e->regs = regs;
}

/* A3.16.2: MUL MLA, and the long multiplies with RdHi in bits 19 to 16 and RdLo in bits 15 to 12 */
static inline void multiply(effect *e, uint32_t w)
{
    const uint32_t accumulate = w & 0x00200000, high = reg(w, 16), low = reg(w, 12);

    if ((w & 0x00C00000) == 0x00400000) return;     /* UMAAL of ARMv6, and unallocated */
    e->flags = w & S_BIT ? SETS(NZ) : 0;
    e->regs = reg(w, 0) | reg(w, 8) | WRITES(high);
    if (w & 0x00800000) {
        e->kind = AK_MULL;
        e->regs |= WRITES(low);
        if (accumulate) e->regs |= high | low;
    } else {
        e->kind = AK_MUL;
        if (accumulate) e->regs |= low;
    }
}

/* the signed multiplies of figure A3-4, bits 7 to 4 = 1yx0 */
static inline void dsp_multiply(effect *e, uint32_t w)
{
    const uint32_t op = w >> 21 & 3, high = reg(w, 16), low = reg(w, 12);

    e->kind = AK_DSPMUL;
    e->flags = 0;
    e->regs = reg(w, 0) | reg(w, 8) | WRITES(high);
    if (op == 2) {                                  /* SMLALxy: no Q, it wraps around (A4.1.77) */
        e->regs |= high | low | WRITES(low);
    } else if (op == 0 || (op == 1 && !(w & 0x20))) {           /* SMLAxy, SMLAWy; not SMULxy, SMULWy */
        e->regs |= low;
        e->flags = TESTS(AN_Q) | SETS(AN_Q);        /* sticky: an overflow sets it, otherwise it stays (A4.1.74) */
    }
}

/* A3.16.3: what the data-processing opcodes 0b10xx are without S */
static inline void control(effect *e, uint32_t w, uint32_t v5)
{
    /* bits 22 and 21, and bits 7 to 4: the columns in which the lines of figure A3-4 differ */
    const uint32_t op1 = w >> 21 & 3, op2 = w >> 4 & 15;

    if ((w & I_BIT) || op2 == 0) {
        if (op1 & 1) {
            e->kind = AK_MSR;
            if (!(w & I_BIT)) e->regs = reg(w, 0);
            if ((w & 0x00480000) == 0x00080000) e->flags |= SETS(ALL_FLAGS);    /* R = 0 and the field f (A4.1.39) */
        } else if (!(w & I_BIT)) {
            e->kind = AK_MRS;
            e->flags |= TESTS(ALL_FLAGS);
            e->regs = WRITES(reg(w, 12));
        }
    } else if (op2 == 1 && op1 == 1) {
        if ((w & 0x000FFF00) != 0x000FFF00) return;
        e->kind = AK_BX;
        e->flags = 0;
        e->regs = reg(w, 0) | WRITES(PC);
    } else if (!v5) {                               /* ARMv4T has nothing else here (table A3-5) */
        return;
    } else if (op2 & 8) {
        dsp_multiply(e, w);
    } else if (op2 == 5) {
        e->kind = AK_QARITH;
        e->flags = TESTS(AN_Q) | SETS(AN_Q);
        e->regs = reg(w, 0) | reg(w, 16) | WRITES(reg(w, 12));
    } else if (op2 == 1 && op1 == 3) {
        e->kind = AK_CLZ;
        e->flags = 0;
        e->regs = reg(w, 0) | WRITES(reg(w, 12));
    } else if (op2 == 3 && op1 == 1) {
        if ((w & 0x000FFF00) != 0x000FFF00) return;
        e->kind = AK_BLX_REG;
        e->flags = AF_LINK;
        e->regs = reg(w, 0) | WRITES(LR | PC);
    } else if (op2 == 7 && op1 == 1) {
        e->kind = AK_BKPT;
    }
}

/* A3.16.4: SWP, and the loads and stores of halfwords, doublewords and signed bytes (addressing mode 3, A5.3) */
static inline void load_store_extra(effect *e, uint32_t w, uint32_t v5)
{
    const uint32_t base = reg(w, 16);
    uint32_t rd = reg(w, 12), load = w & L_BIT;

    if (!(w & 0x60)) {
        if (w & 0x00B00F00) return;                 /* LDREX STREX of ARMv6, and unallocated; should-be-zero bits */
        e->kind = AK_SWP;
        e->flags = AF_MEM_R | AF_MEM_W;
        e->regs = base | reg(w, 0) | WRITES(rd);
        return;
    }
    if (load || !(w & 0x40)) {
        e->kind = load ? AK_LDR : AK_STR;
    } else {                                        /* LDRD and STRD are in the place of signed stores (A5.3.1) */
        if (!v5 || (w & 0x1000)) return;            /* Rd has to be even (A4.1.26) */
        load = !(w & 0x20);
        e->kind = load ? AK_LDRD : AK_STRD;
        rd |= rd << 1;
    }
    e->flags = load ? AF_MEM_R : AF_MEM_W;
    e->regs = base | (load ? WRITES(rd) : rd);
    if (!(w & 0x00400000)) e->regs |= reg(w, 0);
    if ((w & (P_BIT | W_BIT)) != P_BIT) e->regs |= WRITES(base);
}

/* A3.11.2, addressing mode 2 (A5.2): words and unsigned bytes (register offset handled by caller) */
static inline void load_store(effect *e, uint32_t w)
{
    const uint32_t rd = reg(w, 12), base = reg(w, 16);

    if (w & L_BIT) {
        e->kind = AK_LDR;
        e->flags = AF_MEM_R;
        e->regs = base | WRITES(rd);
    } else {
        e->kind = AK_STR;
        e->flags = AF_MEM_W;
        e->regs = base | rd;
    }
    if ((w & (P_BIT | W_BIT)) != P_BIT) e->regs |= WRITES(base);
}

/* A3.12, addressing mode 4 (A5.4) */
static inline void load_store_multiple(effect *e, uint32_t w)
{
    const uint32_t list = w & 0xFFFF, base = reg(w, 16);

    if (w & L_BIT) {
        e->kind = AK_LDM;
        e->flags = AF_MEM_R;
        e->regs = base | WRITES(list);
    } else {
        e->kind = AK_STM;
        e->flags = AF_MEM_W;
        e->regs = base | list;
    }
    if (w & 0x00400000) {                           /* the S bit */
        if ((w & L_BIT) && (list & PC)) e->flags |= AF_SETS_PC_MODE | SETS(ALL_FLAGS);          /* LDM (3), A4.1.22 */
        else e->flags |= AF_USER_REGS;              /* LDM (2), STM (2) */
    }
    if (w & W_BIT) e->regs |= WRITES(base);
}

/* the signed 24-bit offset of B, BL and BLX(1), in bytes (A4.1.5) */
static inline uint32_t branch_offset(uint32_t w)
{
    return (uint32_t) ((int32_t) (w << 8) >> 6);
}

/* A3.3: B and BL */
static inline void branch(effect *e, uint32_t w, uint32_t pc_value, uint32_t thumb)
{
    e->target = thumb ? thumb2arm_branch_target(w, pc_value) | 1 : pc_value + branch_offset(w);
    if (w & 0x01000000) {
        e->kind = AK_BL;
        e->flags = AF_DIRECT | AF_LINK;
        e->regs = WRITES(LR | PC);
    } else {
        e->kind = AK_B;
        e->flags = AF_DIRECT;
        e->regs = WRITES(PC);
    }
}

/* A3.16.7: with the condition 0b1111. Only BLX(1) (A4.1.8) gets a record of its own. */
static inline void unconditional(effect *e, uint32_t w, uint32_t pc_value, uint32_t v5)
{
    if (!v5 || (w & 0x0E000000) != 0x0A000000) return;
    e->kind = AK_BLX_IMM;
    e->flags = AF_DIRECT | AF_LINK;
    e->regs = WRITES(LR | PC);
    e->target = (pc_value + branch_offset(w) + (w >> 23 & 2)) | 1;      /* bit 24 is bit 1 of the target */
}

/* A3.15. Only MRC and MCR of coprocessor 15 get more than AK_COP: bits 27 to 24 = 0b1110 and bit 4 = 1. */
static inline void coprocessor(effect *e, uint32_t w, uint32_t v5)
{
    if (!v5 || (w & 0x0F000F10) != 0x0E000F10) {
        e->kind = AK_COP;
    } else if (!(w & L_BIT)) {
        e->kind = AK_MCR;
        e->regs = reg(w, 12);
    } else {
        e->kind = AK_MRC;
        if ((w & 0xF000) == 0xF000) e->flags |= SETS(NZCV);     /* to the flags, not to the PC (A4.1.36) */
        else e->regs = WRITES(reg(w, 12));
    }
}

/* the words thumb_to_arm makes of halfwords without an ARM equivalent: the halves of BL and BLX(1) (A7.1.17), and BKPT */
static inline void thumb_only(effect *e, uint32_t w, uint32_t v5)
{
    if ((w & T2A_UDF_BASE) == T2A_UDF_BASE) {
        if (v5 && (w & 0x000F000F) == 0x000E000B) e->kind = AK_BKPT;    /* made of 0xBExx */
    } else if (!(w & T2A_MARKER_SUFFIX)) {
        e->kind = AK_BL_PREFIX;
        e->flags = 0;
        e->regs = WRITES(LR);
    } else if (v5 || (w & T2A_MARKER_BL)) {
        e->kind = AK_BL_SUFFIX;
        e->flags = AF_LINK;
        e->regs = LR | WRITES(LR | PC);
    }
}

/*
 * Table A3-1: the flags that a condition other than AL tests. A condition and its opposite (bit 28) test the same ones, so
 * there are four bits for each pair.
 */
static inline uint32_t condition_flags(uint32_t cond)
{
    const uint32_t tested = AN_Z | AN_C << 4 | AN_N << 8 | AN_V << 12 |         /* EQ CS MI VS */
                            (AN_C | AN_Z) << 16 |                               /* HI */
                            (AN_N | AN_V) << 20 |                               /* GE */
                            (AN_Z | AN_N | AN_V) << 24;                         /* GT */

    return tested >> (cond >> 1) * 4 & 15;
}

static inline uint32_t finish_record(an_rec_t *r, uint32_t w, uint32_t state, effect e)
{
    /* cond < 14 iff w < 0xE0000000 (cond 14 is AL, cond 15 is unconditional). */
    if (__builtin_expect(w < 0xE0000000u, 0)) e.flags |= AF_COND | TESTS(condition_flags(w >> 28));
    e.flags |= state & AF_THUMB;
    if (__builtin_expect((e.regs & WRITES(PC)) != 0u, 0))
        e.flags |= e.flags & AF_DIRECT ? AF_BRANCH : AF_BRANCH | AF_INDIRECT;

    r->target = e.target;
    memcpy(__builtin_assume_aligned((uint8_t *) r + offsetof(an_rec_t, reads), 4), &e.regs, 4);
    memcpy(__builtin_assume_aligned((uint8_t *) r + offsetof(an_rec_t, flags), 4), &e.flags, 4);
    r->kind = (uint8_t) e.kind;
    r->_pad0 = 0;
    return e.flags;
}

/* Tail-called cold decoder so an_decode_word never takes &e, needs no stack frame, and stays a leaf function. */
static __attribute__((noinline)) uint32_t an_decode_rare(an_rec_t *r, uint32_t w, uint32_t state)
{
    effect e = { .kind = AK_UNDEF, .flags = AF_SYSTEM };
    const uint32_t v5 = state & 1u;

    if (w >= 0xF0000000u) {
        unconditional(&e, w, r->pc_value, v5);
    } else {
        const uint32_t cls = w & 0x0C000000u;
        if (cls == 0u) {
            if (!(w & I_BIT) && (w & 0x90u) == 0x90u) {
                if (w & (P_BIT | 0x60u)) load_store_extra(&e, w, v5);
                else multiply(&e, w);
            } else {
                control(&e, w, v5);
            }
        } else if (cls == 0x04000000u) {
            if (state & AF_THUMB) thumb_only(&e, w, v5);
        } else if ((w & 0x03000000u) == 0x03000000u) {          /* SWI: the DS's system functions use r0 to r3 */
            e.kind = AK_SWI;
            e.regs = 0xFu | WRITES(0xFu);
        } else {
            coprocessor(&e, w, v5);
        }
    }
    return finish_record(r, w, state, e);
}

/*
 * Decodes the word w into r, all but pc and hw. state has AF_THUMB set for a word from thumb_to_arm, and bit 0 for ARMv5TE.
 * Returns the record's flags (with more above them): reading them back from r can cost a cache miss.
 */
static uint32_t an_decode_word(an_rec_t *r, uint32_t w, uint32_t pc_value, uint32_t state)
{
    effect e = { .kind = AK_UNDEF, .flags = AF_SYSTEM };

    r->word = w;
    r->pc_value = pc_value;
    if (__builtin_expect(w >= 0xF0000000u, 0))
        return an_decode_rare(r, w, state);

    const uint32_t cls = w & 0x0C000000u;
    if (__builtin_expect(cls == 0u, 1)) {
        if (w & I_BIT) {
            if (__builtin_expect((w & 0x01900000u) == 0x01000000u, 0))
                return an_decode_rare(r, w, state);
            data_processing_imm(&e, w);
        } else {
            if (__builtin_expect((w & 0x90u) == 0x90u || (w & 0x01900000u) == 0x01000000u, 0))
                return an_decode_rare(r, w, state);
            data_processing_reg(&e, w);
        }
    } else if (cls == 0x04000000u) {
        if (__builtin_expect((w & I_BIT) != 0u, 0)) {
            if (__builtin_expect((w & 0x10u) != 0u, 0))
                return an_decode_rare(r, w, state);
            load_store(&e, w);
            e.regs |= reg(w, 0);
            if (__builtin_expect((w & 0xFF0u) == 0x060u, 0)) e.flags |= TESTS(AN_C);    /* RRX */
        } else {
            load_store(&e, w);
        }
    } else if (__builtin_expect(cls == 0x08000000u, 1)) {
        if (w & I_BIT) branch(&e, w, pc_value, state & AF_THUMB);
        else load_store_multiple(&e, w);
    } else {
        return an_decode_rare(r, w, state);
    }
    return finish_record(r, w, state, e);
}

static inline uint32_t decode_arm(an_rec_t *r, uint32_t word, uint32_t pc, uint32_t v5)
{
    r->pc = pc;
    r->hw = 0;
    return an_decode_word(r, word, pc + 8, v5);
}

static inline uint32_t decode_thumb(an_rec_t *r, uint32_t hw, uint32_t pc, uint32_t v5)
{
    uint32_t aligned;
    const uint32_t word = thumb_to_arm(hw, &aligned);

    r->pc = pc;
    r->hw = (uint16_t) hw;
    return an_decode_word(r, word, (pc + 4) & ~(aligned << 1), v5 | AF_THUMB);
}

void an_decode_arm(an_rec_t *r, uint32_t word, uint32_t pc, int arm9)
{
    decode_arm(r, word, pc, arm9 != 0);
}

void an_decode_thumb(an_rec_t *r, uint32_t hw, uint32_t pc, int arm9)
{
    decode_thumb(r, hw, pc, arm9 != 0);
}

/*
 * A7.1.17: joins the suffix *r with the prefix before it. The prefix adds the high part of the offset to the PC and keeps
 * the sum in LR; the suffix adds the low part to that.
 */
static __attribute__((noinline)) void join_halves(an_rec_t *r)
{
    const uint32_t high = (uint32_t) ((int32_t) ((uint32_t) r[-1].hw << 21) >> 9);      /* offset_11, signed, << 12 */
    const uint32_t target = r[-1].pc_value + high + (r->hw & 0x7FFu) * 2;

    if (r->hw & 0x1000) {                           /* H = 11: BL */
        r->kind = AK_BL;
        r->target = target | 1;
    } else {                                        /* H = 01: BLX, to an ARM instruction */
        r->kind = AK_BLX_IMM;
        r->target = target & ~3u;
    }
    r->flags = AF_BRANCH | AF_DIRECT | AF_LINK | AF_FUSED | AF_THUMB;
    r->reads = 0;
    r[-1].flags |= AF_FUSED_HEAD;
}

static __attribute__((always_inline)) inline int an_scan_loop(an_block_t *b, an_rec_t *buf, uint32_t pc, const int thumb,
                                                              uint32_t v5, an_fetch_fn fetch, void *ctx, an_join_fn join)
{
    const int shift = thumb ? 1 : 2;                /* log2 of the size of an instruction */
    const uint32_t step = 1u << shift;
    const uint32_t page_rem = (AN_PAGE - (pc & (AN_PAGE - 1u))) >> shift;
    const int hit_page = page_rem < AN_MAX_INSNS;
    an_rec_t *const stop = buf + (hit_page ? page_rem : AN_MAX_INSNS) - 1;
    uint32_t at = pc, zeros = 0;
    uint32_t loop = UINT32_MAX;                     /* the lowest head of a loop, as an offset from pc */

    b->pc = pc;
    b->thumb = (uint8_t) thumb;
    b->arm9 = (uint8_t) v5;
    b->rec = buf;
    for (an_rec_t *r = buf;; r++) {
        const uint32_t code = fetch(ctx, at, (int) step);
        const uint32_t flags = thumb ? decode_thumb(r, code, at, v5) : decode_arm(r, code, at, v5);

        at += step;
        if (__builtin_expect(code != 0u, 1)) {
            zeros = 0;
        } else if (++zeros == 4u) {
            b->end = AN_END_ZEROS;
            break;
        }
        if (__builtin_expect(flags & (AF_BRANCH | AF_SYSTEM), 0)) {
            if (flags & AF_BRANCH) {
                if ((flags & (AF_DIRECT | AF_LINK)) == AF_DIRECT) {
                    const uint32_t to = (r->target & ~1u) - pc;         /* huge for a target before the entry */

                    if (to != 0 && to < at - step - pc && to < loop) loop = to;
                } else if (thumb && r->kind == AK_BL_SUFFIX && r != buf && r[-1].kind == AK_BL_PREFIX) {
                    join_halves(r);
                }
                if (!(flags & AF_COND)) {
                    if (!join || !join(b, buf, (int) (r - buf) + 1, fetch, ctx)) {
                        b->end = AN_END_BRANCH;
                        break;
                    }
                }
            }
            if (flags & AF_SYSTEM) {
                b->end = AN_END_SYSTEM;
                break;
            }
        }
        if (__builtin_expect(r == stop, 0)) {
            b->end = hit_page ? AN_END_PAGE : AN_END_CAP;
            break;
        }
    }
    if (loop != UINT32_MAX) {
        at = pc + loop;
        b->end = AN_END_LOOPHEAD;
    }
    b->next_pc = at;
    b->count = (uint16_t) ((at - pc) >> shift);
    return b->count;
}

int an_scan_block(an_block_t *b, an_rec_t *buf, uint32_t pc, int thumb, int arm9, an_fetch_fn fetch, void *ctx)
{
    const uint32_t v5 = arm9 != 0;
    return thumb ? an_scan_loop(b, buf, pc, 1, v5, fetch, ctx, NULL)
                 : an_scan_loop(b, buf, pc, 0, v5, fetch, ctx, NULL);
}

int an_scan_block_join(an_block_t *b, an_rec_t *buf, uint32_t pc, int thumb, int arm9, an_fetch_fn fetch, void *ctx,
                       an_join_fn join)
{
    return an_scan_loop(b, buf, pc, thumb != 0, arm9 != 0, fetch, ctx, join);
}

int an_is_idle_loop(const an_rec_t *rec, int count)
{
    uint32_t always_written = 0, may_write = 0, before = 0;     /* before: read before any unconditional write */

    for (int i = 0; i < count; i++) {
        if (rec[i].flags & (AF_MEM_W | AF_SYSTEM)) return 0;
        if (i < count - 1 && (rec[i].flags & AF_BRANCH)) return 0;
        before |= rec[i].reads & ~always_written;
        may_write |= rec[i].writes;
        if (!(rec[i].flags & AF_COND)) always_written |= rec[i].writes;
    }
    return !(before & may_write & ~PC);                         /* a register in both carries a value across turns */
}

int an_analyze(an_block_t *b, an_rec_t *buf, uint32_t pc, int thumb, int arm9, an_fetch_fn fetch, void *ctx)
{
    const int count = an_scan_block(b, buf, pc, thumb, arm9, fetch, ctx);
    uint32_t live = 0xFFFF, nzcv = ALL_FLAGS;
    const an_rec_t *first = NULL;                   /* the first branch */

    for (int i = count; i-- > 0;) {
        an_rec_t *r = &buf[i];

        if (r->flags & AF_BRANCH) {
            first = r;
            live = 0xFFFF;
            nzcv = ALL_FLAGS;
        }
        r->live = (uint16_t) live;
        r->nzcv_live = (uint8_t) nzcv;
        if (!(r->flags & AF_COND)) {
            live &= ~(uint32_t) r->writes;
            nzcv &= ~(uint32_t) r->nzcv_write;
        }
        live |= r->reads;
        nzcv |= r->nzcv_read;
    }
    b->idle = first && (first->flags & (AF_DIRECT | AF_LINK)) == AF_DIRECT && first->target == (pc | b->thumb) &&
              an_is_idle_loop(buf, (int) (first - buf) + 1);
    return count;
}
#endif
