/* Written for NDSpire (#115) from the ARM Architecture Reference Manual, ARM DDI 0100I, and the interface in analyze.h.
 *
 * analyze_records: the analyzer's records and blocks.
 *  - Every ARM instruction of ARMv5TE and ARMv4T, built from the manual's diagrams with random fields: kind, registers and
 *    flags read and written, AF_* and target are those this file says (it encodes; it has no decoder). The opcode bits (27 to
 *    20 and 7 to 4) that none of these uses have to be undefined, and so has the condition field 0b1111 but for BLX.
 *  - Every Thumb halfword: the ARM words by their digest, and the record of its ARM word with what Thumb changes.
 *  - Blocks made by hand (encodings from arm-none-eabi-as -march=armv5te) and thousands of random ones: where they end, what
 *    is fetched, pairs of BL halves, the cut at a loop's head, scans that a callback carries on, liveness, idle loops. The
 *    expected values are worked out here in another way than a decoder would: forward, from the definitions. */
#include <stdio.h>
#include <string.h>
#include "check.h"
#include "analyze.h"
#include "thumb2arm.h"

#define R(i) (1u << (i))
#define LR R(14)
#define PC R(15)
#define NZCV (AN_N | AN_Z | AN_C | AN_V)
#define ALLF (NZCV | AN_Q)
#define AL 0xE0000000u

static uint32_t seed = 0x1234567u;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static uint32_t below(uint32_t n) { return (uint32_t) (((uint64_t) rnd() * n) >> 32); }

/* ---- what a record has to say ---- */
typedef struct { uint32_t w, target; uint16_t reads, writes, flags; uint8_t kind, nr, nw, v5; } want_t;
static uint32_t n_bad;
static uint8_t used[2][4096];     /* [ARMv5TE][bits 27:20 and 7:4]: an instruction above has them */

static int differs(const char *what, uint32_t w, int arm9, const an_rec_t *r, const want_t *x)
{
    const char *f = r->kind != x->kind ? "kind" : r->reads != x->reads ? "reads" : r->writes != x->writes ? "writes" :
        r->flags != x->flags ? "flags" :
                    r->nzcv_read != x->nr ? "nzcv_read" : r->nzcv_write != x->nw ? "nzcv_write" :
                        r->target != x->target ? "target" : NULL;
    uint32_t got, exp;
    if (!f) return 0;
    got = f[0] == 'k' ? r->kind : f[0] == 'r' ? r->reads : f[0] == 'w' ? r->writes : f[0] == 'f' ? r->flags :
        f[0] == 't' ? r->target : f[5] == 'r' ? r->nzcv_read : r->nzcv_write;
    exp = f[0] == 'k' ? x->kind : f[0] == 'r' ? x->reads : f[0] == 'w' ? x->writes : f[0] == 'f' ? x->flags :
        f[0] == 't' ? x->target : f[5] == 'r' ? x->nr : x->nw;
    if (n_bad++ < 25) printf("  %s %08x (%s): %s is %x, expected %x\n", what, (unsigned) w, arm9 ? "ARMv5TE" : "ARMv4T",
        f, (unsigned) got, (unsigned) exp);
    return 1;
}
static const uint8_t cond_reads[15] = { AN_Z, AN_Z, AN_C, AN_C, AN_N, AN_N, AN_V, AN_V, AN_C | AN_Z, AN_C | AN_Z,
    AN_N | AN_V, AN_N | AN_V,
                                        AN_N | AN_Z | AN_V, AN_N | AN_Z | AN_V, 0 };
#define ADDR 0x02000100u
/* x->w without its condition: under every condition, on both processors */
static void expect(const char *what, want_t x)
{
    want_t undef = { .kind = AK_UNDEF, .flags = AF_SYSTEM };
    uint32_t key = (x.w >> 20 & 0xFF) << 4 | (x.w >> 4 & 15);
    if (x.writes & PC) x.flags |= AF_BRANCH | (x.flags & AF_DIRECT ? 0 : AF_INDIRECT);
    for (int arm9 = 0; arm9 < 2; arm9++) {
        uint32_t c = below(15);
        const want_t *e = x.v5 && !arm9 ? &undef : &x;
        if (!(x.v5 && !arm9)) used[arm9][key] = 1;
        for (int k = 0; k < 2; k++, c = 14) {
            want_t y = *e;
            an_rec_t r;
            uint32_t w = (x.w & 0x0FFFFFFFu) | c << 28;
            memset(&r, 0xAA, sizeof r);
            y.nr |= cond_reads[c];
            if (c != 14) y.flags |= AF_COND;
            an_decode_arm(&r, w, ADDR, arm9);
            if (differs(what, w, arm9, &r, &y)) return;
            if (r.word != w || r.pc != ADDR || r.pc_value != ADDR + 8 || r.hw != 0 || r.live != 0xAAAA ||
                r.nzcv_live != 0xAA) {
                if (n_bad++ < 25) printf("  %s %08x: word, pc, pc_value, hw, or a field that is not the decoder's\n",
                    what, (unsigned) w);
                return;
            }
        }
    }
}

/* ---- the instructions (A4, A5) ---- */
/* an offset or operand in a register, with its shift: bits 11:0, and what it reads */
static uint32_t shifted(want_t *x, int by_reg, int *carry)
{
    uint32_t rm = below(16), type = below(4), amount = below(3) ? below(32) : 0;
    x->reads |= R(rm);
    if (by_reg) { uint32_t rs = below(16); x->reads |= R(rs); *carry = 1; return rs << 8 | type << 5 | 1u << 4 | rm; }
    if (type == 3 && amount == 0) x->nr |= AN_C;                                 /* RRX */
    *carry = type || amount;
    return amount << 7 | type << 5 | rm;
}
static void data_processing(void)
{
    static const char *const name[16] = { "AND", "EOR", "SUB", "RSB", "ADD", "ADC", "SBC", "RSC", "TST", "TEQ", "CMP",
        "CMN", "ORR", "MOV", "BIC", "MVN" };
    for (int i = 0; i < 24000; i++) {
        want_t x = { .kind = AK_ALU };
        uint32_t op = (uint32_t) i & 15, s = (uint32_t) i >> 4 & 1, form = below(3), rn = below(16), rd = below(16), low;
        int test = op >= 8 && op <= 11, logical = op < 2 || op == 8 || op == 9 || op >= 12, carry = 0;
        if (test) s = 1;
        if (form == 0) { uint32_t rot = below(2) * below(16); low = 1u << 25 | rot << 8 | below(256); carry = rot != 0; }
        else low = shifted(&x, form == 2, &carry);
        x.w = low | op << 21 | s << 20 | rn << 16 | rd << 12;
        if (op != 13 && op != 15) x.reads |= R(rn);
        if (!test) x.writes = (uint16_t) R(rd);
        if (op >= 5 && op <= 7) x.nr |= AN_C;
        if (s && logical) { x.nw = AN_N | AN_Z | (carry ? AN_C : 0); if (form == 2) x.nr |= AN_C; }
        if (s && !logical) x.nw = NZCV;
        if (s && !test && rd == 15) { x.nw = ALLF; x.flags = AF_SETS_PC_MODE; }
        expect(name[op], x);
    }
}
static void multiplies(void)
{
    for (int i = 0; i < 4000; i++) {
        uint32_t rd = below(16), rn = below(16), rs = below(16), rm = below(16), s = below(2), a = below(2), u = below(2);
        uint32_t f = rd << 16 | rn << 12 | rs << 8 | rm, y = below(2) << 6, xt = below(2) << 5;
        uint16_t ab = (uint16_t) (R(rm) | R(rs)), hilo = (uint16_t) (R(rd) | R(rn));
        uint8_t nz = s ? AN_N | AN_Z : 0;
        expect(a ? "MLA" : "MUL", (want_t) { .w = a << 21 | s << 20 | f | 0x90, .kind = AK_MUL,
            .reads = (uint16_t) (ab | (a ? R(rn) : 0)), .writes = (uint16_t) R(rd), .nw = nz });
        expect("long multiply", (want_t) { .w = 1u << 23 | u << 22 | a << 21 | s << 20 | f | 0x90, .kind = AK_MULL,
            .reads = (uint16_t) (ab | (a ? hilo : 0)), .writes = hilo, .nw = nz });
        expect("SMLAxy", (want_t) { .w = 0x01000080 | f | y | xt, .kind = AK_DSPMUL, .reads = (uint16_t) (ab | R(rn)),
            .writes = (uint16_t) R(rd), .nr = AN_Q, .nw = AN_Q, .v5 = 1 });
        expect("SMLAWy", (want_t) { .w = 0x01200080 | f | y, .kind = AK_DSPMUL, .reads = (uint16_t) (ab | R(rn)),
            .writes = (uint16_t) R(rd), .nr = AN_Q, .nw = AN_Q, .v5 = 1 });
        expect("SMULWy", (want_t) { .w = 0x012000A0 | f | y, .kind = AK_DSPMUL, .reads = ab, .writes = (uint16_t) R(rd),
            .v5 = 1 });
        expect("SMLALxy", (want_t) { .w = 0x01400080 | f | y | xt, .kind = AK_DSPMUL, .reads = (uint16_t) (ab | hilo),
            .writes = hilo, .v5 = 1 });
        expect("SMULxy", (want_t) { .w = 0x01600080 | f | y | xt, .kind = AK_DSPMUL, .reads = ab,
            .writes = (uint16_t) R(rd), .v5 = 1 });
        /* QADD and the like: Rn 19:16, Rd 15:12 */
        expect("QADD, QSUB, QDADD, QDSUB",
            (want_t) { .w = 0x01000050 | below(4) << 21 | rn << 16 | rd << 12 | rs << 8 | rm, .kind = AK_QARITH,
            .reads = (uint16_t) (R(rm) | R(rn)),
                                           .writes = (uint16_t) R(rd), .nr = AN_Q, .nw = AN_Q, .v5 = 1 });
        expect("CLZ", (want_t) { .w = 0x01600010 | (i & 1 ? 0xF0F00u : rn << 16 | rs << 8) | rd << 12 | rm,
            .kind = AK_CLZ, .reads = (uint16_t) R(rm), .writes = (uint16_t) R(rd), .v5 = 1 });
    }
}
static void loads_and_stores(void)
{
    for (int i = 0; i < 24000; i++) {
        uint32_t p = below(2), u = below(2), wb = below(2), l = below(2), rn = below(16), rd = below(16);
        int carry;
        want_t x = { .reads = (uint16_t) R(rn), .writes = (uint16_t) (!p || wb ? R(rn) : 0) };
        uint32_t f = p << 24 | u << 23 | wb << 21 | rn << 16 | rd << 12;
        if (i & 1) {                                     /* LDR STR LDRB STRB, and the T forms (post-indexed with W) */
            x.w = 1u << 26 | below(2) << 22 | l << 20 | f | (below(2) ? below(4096) : 1u << 25 | shifted(&x, 0, &carry));
            x.kind = l ? AK_LDR : AK_STR;
            if (l) x.writes |= (uint16_t) R(rd); else x.reads |= (uint16_t) R(rd);
        } else {                                         /* the halfword and doubleword forms (A5.3) */
            uint32_t sh = 1 + below(3), rm = below(16), imm = below(2), two = !l && sh > 1;
            x.w = f | l << 20 | imm << 22 | (imm ? below(16) << 8 : below(4) ? 0 : below(16) << 8) | 0x90 | sh << 5 | rm;
            if (!imm) x.reads |= (uint16_t) R(rm);
            x.v5 = (uint8_t) two;
            l |= sh == 2;
            x.kind = two ? (l ? AK_LDRD : AK_STRD) : l ? AK_LDR : AK_STR;
            if (two && (rd & 1)) x = (want_t) { .w = x.w, .kind = AK_UNDEF, .flags = AF_SYSTEM, .v5 = 1 };
            else if (l) x.writes |= (uint16_t) (R(rd) | (two ? R(rd + 1) : 0));
            else x.reads |= (uint16_t) (R(rd) | (two ? R(rd + 1) : 0));
        }
        if (x.kind != AK_UNDEF) x.flags |= l ? AF_MEM_R : AF_MEM_W;
        expect(x.kind == AK_UNDEF ? "LDRD or STRD of an odd register" : l ? "load" : "store", x);
    }
    for (int i = 0; i < 12000; i++) {                    /* LDM STM: every list bit, S and W */
        uint32_t l = below(2), s = below(2), wb = below(2), rn = below(16),
            list = below(8) ? rnd() & 0xFFFF & (below(2) ? 0x7FFF : 0xFFFF) : 0;
        want_t x = { .w = 1u << 27 | below(4) << 23 | s << 22 | wb << 21 | l << 20 | rn << 16 | list, .kind = l ? AK_LDM :
            AK_STM, .flags = l ? AF_MEM_R : AF_MEM_W };
        x.reads = (uint16_t) (R(rn) | (l ? 0 : list));
        x.writes = (uint16_t) ((wb ? R(rn) : 0) | (l ? list : 0));
        if (s && l && (list & PC)) { x.flags |= AF_SETS_PC_MODE; x.nw = ALLF; }
        else if (s) x.flags |= AF_USER_REGS;
        expect(l ? "LDM" : "STM", x);
    }
    for (int i = 0; i < 400; i++) {
        uint32_t rn = below(16), rd = below(16), rm = below(16), sbz = i & 1 ? 1 + below(15) : 0;
        want_t x = { .w = 0x01000090 | below(2) << 22 | rn << 16 | rd << 12 | sbz << 8 | rm, .kind = AK_SWP,
            .reads = (uint16_t) (R(rn) | R(rm)), .writes = (uint16_t) R(rd), .flags = AF_MEM_R | AF_MEM_W };
        if (sbz) x = (want_t) { .w = x.w, .kind = AK_UNDEF, .flags = AF_SYSTEM };
        expect("SWP", x);
    }
}
static void branches_and_system(void)
{
    for (int i = 0; i < 3000; i++) {
        uint32_t imm = rnd() & 0xFFFFFF, rm = below(16), rd = below(16), rn = below(16), op1 = (uint32_t) i >> 2 & 7,
            op2 = (uint32_t) i >> 5 & 7, any = rnd() & 0xFFFFF, t;
        int32_t off = (int32_t) (imm << 8) >> 8;
        t = ADDR + 8 + (uint32_t) off * 4;
        expect("B", (want_t) { .w = 0x0A000000 | imm, .kind = AK_B, .writes = PC, .flags = AF_DIRECT, .target = t });
        expect("BL", (want_t) { .w = 0x0B000000 | imm, .kind = AK_BL, .writes = PC | LR, .flags = AF_DIRECT | AF_LINK,
            .target = t });
        expect("BX", (want_t) { .w = 0x012FFF10 | rm, .kind = AK_BX, .reads = (uint16_t) R(rm), .writes = PC });
        expect("BLX(2)", (want_t) { .w = 0x012FFF30 | rm, .kind = AK_BLX_REG, .reads = (uint16_t) R(rm),
            .writes = PC | LR, .flags = AF_LINK, .v5 = 1 });
        if ((any & 0xFFF00) != 0xFFF00) {
            expect("BX with a wrong SBO field", (want_t) { .w = 0x01200010 | (any & 0xFFF0F), .kind = AK_UNDEF,
                .flags = AF_SYSTEM });
            expect("BLX(2) with a wrong SBO field", (want_t) { .w = 0x01200030 | (any & 0xFFF0F), .kind = AK_UNDEF,
                .flags = AF_SYSTEM });
        }
        expect("BKPT", (want_t) { .w = 0x01200070 | (any & 0xFFF0F), .kind = AK_BKPT, .flags = AF_SYSTEM, .v5 = 1 });
        expect("SWI", (want_t) { .w = 0x0F000000 | imm, .kind = AK_SWI, .reads = 15, .writes = 15, .flags = AF_SYSTEM });
        expect("MRS", (want_t) { .w = 0x01000000 | below(2) << 22 | (i & 1 ? 0xF0000 : rn << 16) | rd << 12,
            .kind = AK_MRS, .writes = (uint16_t) R(rd), .nr = ALLF, .flags = AF_SYSTEM });
        {   uint32_t spsr = below(2), mask = below(16);
            uint8_t nw = !spsr && (mask & 8) ? ALLF : 0;
            uint32_t f = 0x01200000 | spsr << 22 | mask << 16 | (i & 1 ? 0xF000 : rd << 12);
            expect("MSR, register", (want_t) { .w = f | rm, .kind = AK_MSR, .reads = (uint16_t) R(rm), .nw = nw,
                .flags = AF_SYSTEM });
            expect("MSR, immediate", (want_t) { .w = f | 1u << 25 | below(4096), .kind = AK_MSR, .nw = nw,
                .flags = AF_SYSTEM });
        }
        {   uint32_t l = (uint32_t) i & 1, cp = i & 2 ? 15 : below(16),
            f = 0x0E000010 | l << 20 | op1 << 21 | rn << 16 | rd << 12 | cp << 8 | op2 << 5 | rm;
            want_t cop = { .w = f, .kind = AK_COP, .flags = AF_SYSTEM }, x = cop;
            if (cp == 15) {
                x.kind = l ? AK_MRC : AK_MCR;
                if (!l) x.reads = (uint16_t) R(rd); else if (rd == 15) x.nw = NZCV; else x.writes = (uint16_t) R(rd);
                x.v5 = 2;                                /* (the ARM7 has another kind for it, not none) */
            }
            for (int a9 = 0; a9 < 2; a9++) {
                const want_t *e = a9 ? &x : &cop;
                an_rec_t r;
                used[a9][(f >> 20 & 0xFF) << 4 | (f >> 4 & 15)] = 1;
                an_decode_arm(&r, AL | f, ADDR, a9);
                {   want_t y = *e; if (y.writes & PC) y.flags |= AF_BRANCH | AF_INDIRECT;
                    differs(l ? "MRC" : "MCR", AL | f, a9, &r, &y); }
            }
            expect("CDP",
                (want_t) { .w = 0x0E000000 | (rnd() & 0x000FFF0F) | ((uint32_t) i & 15) << 20 | ((uint32_t) i >> 4 & 7) << 5, .kind = AK_COP, .flags = AF_SYSTEM });
            expect("LDC, STC, MCRR, MRRC",
                (want_t) { .w = 0x0C000000 | (rnd() & 0x000FFF0F) | ((uint32_t) i & 31) << 20 | ((uint32_t) i >> 5 & 15) << 4, .kind = AK_COP, .flags = AF_SYSTEM });
        }
        /* BLX(1), and the rest of the condition field 0b1111 */
        for (int a9 = 0; a9 < 2; a9++) {
            uint32_t h = below(2), w = 0xFA000000u | h << 24 | imm, other = 0xF0000000u | (rnd() & 0x0FFFFFFF);
            want_t undef = { .kind = AK_UNDEF, .flags = AF_SYSTEM };
            want_t blx = { .kind = AK_BLX_IMM, .writes = PC | LR, .flags = AF_BRANCH | AF_DIRECT | AF_LINK,
                .target = (t + h * 2) | 1 };
            an_rec_t r;
            an_decode_arm(&r, w, ADDR, a9); differs("BLX(1)", w, a9, &r, a9 ? &blx : &undef);
            if ((other & 0x0E000000) == 0x0A000000) other ^= 0x04000000;
            an_decode_arm(&r, other, ADDR, a9); differs("condition 0b1111", other, a9, &r, &undef);
            an_decode_arm(&r, 0xF5D0F000u | rn << 16, ADDR, a9); differs("PLD", 0xF5D0F000u | rn << 16, a9, &r, &undef);
        }
    }
}
/* the opcode bits that no instruction above has: undefined, whatever the other bits are */
static void undefined_space(void)
{
    uint32_t free_keys = 0;
    for (int a9 = 0; a9 < 2; a9++) for (uint32_t k = 0; k < 4096; k++) {
        if (used[a9][k]) continue;
        free_keys++;
        for (int i = 0; i < 40; i++) {
            want_t undef = { .kind = AK_UNDEF, .flags = AF_SYSTEM };
            uint32_t w = AL | k >> 4 << 20 | (k & 15) << 4 | (rnd() & 0xFFF0F);
            an_rec_t r;
            an_decode_arm(&r, w, ADDR, a9);
            if (differs("unallocated", w, a9, &r, &undef)) break;
        }
    }
    printf("  opcodes (bits 27:20, 7:4) without an instruction: %u of 8192 (both processors)\n", (unsigned) free_keys);
    CHECK(free_keys > 300 && free_keys < 900);
}

/* ---- Thumb: every halfword ---- */
/* the digest of the words of each 4,096 halfwords, made with arm-none-eabi-as from assembler text:
 * tests/suites/thumb2arm/words.py prints this */
static const uint32_t words_want[16] = {
    0x270375C5u, 0x86D425C5u, 0x38438DC5u, 0x748C2DC5u, 0x9817F4A5u, 0x5C3727C5u, 0x312ABDC5u, 0xEA9685C5u,
    0x48323DC5u, 0x026C9DC5u, 0x78506DC5u, 0x886EB5C5u, 0x48CA4DC5u, 0x4BA1BAC5u, 0xD993E5C5u, 0x48875DC5u,
};
static void word_tests(void)
{
    uint32_t bad = 0;
    for (uint32_t g = 0; g < 16; g++) {
        uint32_t x = 0x811C9DC5u;
        for (uint32_t h = g << 12; h < (g + 1) << 12; h++) {
            uint32_t aligned = 7, w = thumb_to_arm(h, &aligned);
            x = (x ^ w) * 0x01000193u;
            /* LDR Rd,[PC,#] and ADD Rd,PC,# */
            bad += aligned != (h >> 11 == 9 || h >> 11 == 20) || thumb_to_arm(h, NULL) != w;
            /* upper 16 bits of hw are ignored defensively */
            if ((h & 63u) == 0u) {
                uint32_t a2 = 7;
                bad += thumb_to_arm(h | 0xCAFE0000u, &a2) != w || a2 != aligned ||
                       thumb_class(h | 0xCAFE0000u) != thumb_class(h);
            }
        }
        CHECK_EQ_U32(x, words_want[g]);
    }
    CHECK_EQ_U32(bad, 0);
    CHECK_EQ_U32(thumb2arm_branch_target(0xEA000000u, 0x104), 0x104);
    CHECK_EQ_U32(thumb2arm_branch_target(0xEAFFFFFEu, 0x104), 0x100);
    CHECK_EQ_U32(thumb2arm_branch_target(0x0A7FFFFFu, 4), 4 + 0xFFFFFEu);
}
static void thumb_tests(void)
{
    uint32_t kinds[AK_COUNT] = { 0 };
    for (int a9 = 0; a9 < 2; a9++) for (uint32_t h = 0; h < 65536; h++) {
        uint32_t aligned = 7, pc = ADDR + 2 * (h & 1), w = thumb_to_arm(h, &aligned);
        int c = thumb_class(h);
        an_rec_t a, t;
        want_t x;
        memset(&t, 0xAA, sizeof t);
        an_decode_arm(&a, w, pc, a9);
        an_decode_thumb(&t, h, pc, a9);
        x = (want_t) { .w = w, .kind = a.kind, .reads = a.reads, .writes = a.writes, .flags = a.flags | AF_THUMB,
            .nr = a.nzcv_read, .nw = a.nzcv_write };
        if (a.kind == AK_B) x.target = (pc + 4 + (uint32_t) (((int32_t) (w << 8) >> 8) * 2)) | 1;
        if (c == THUMB_BL_PREFIX) x = (want_t) { .kind = AK_BL_PREFIX, .writes = LR, .flags = AF_THUMB };
        if (c == THUMB_BL_SUFFIX || (c == THUMB_BLX_SUFFIX && a9)) x = (want_t) { .kind = AK_BL_SUFFIX, .reads = LR,
            .writes = LR | PC, .flags = AF_THUMB | AF_BRANCH | AF_LINK | AF_INDIRECT };
        if (c == THUMB_UNDEF || (c == THUMB_BLX_SUFFIX && !a9) || (c == THUMB_BKPT &&
            !a9)) x = (want_t) { .kind = AK_UNDEF, .flags = AF_THUMB | AF_SYSTEM };
        if (c == THUMB_BKPT && a9) x = (want_t) { .kind = AK_BKPT, .flags = AF_THUMB | AF_SYSTEM };
        if (c == THUMB_SWI && a.kind != AK_SWI) n_bad++;
        if (differs("Thumb", h, a9, &t, &x)) continue;
        if (t.word != w || t.pc != pc || t.hw != h || t.pc_value != (aligned ? (pc + 4) & ~3u : pc + 4) ||
            t.live != 0xAAAA || t.nzcv_live != 0xAA) {
            if (n_bad++ < 25) printf("  Thumb %04x: word, pc, hw, pc_value, or a field that is not the decoder's\n",
                (unsigned) h);
        }
        kinds[t.kind]++;
    }
    /* (the words themselves are the thumb2arm suite's; here only that no format has become something else) */
    CHECK_EQ_U32(kinds[AK_B], 2 * (14 * 256 + 2048)); CHECK_EQ_U32(kinds[AK_BL_PREFIX], 4096);
    CHECK_EQ_U32(kinds[AK_SWI], 512);
    CHECK_EQ_U32(kinds[AK_BX], 256); CHECK_EQ_U32(kinds[AK_BLX_REG], 128); CHECK_EQ_U32(kinds[AK_MUL], 128);
    CHECK_EQ_U32(kinds[AK_BKPT], 256);
    CHECK_EQ_U32(kinds[AK_LDM], 2 * (2048 + 512)); CHECK_EQ_U32(kinds[AK_STM], 2 * (2048 + 512));
    CHECK_EQ_U32(kinds[AK_BL_SUFFIX], 4096 + 1024);
}

/* ---- blocks ---- */
#define BASE 0x02000000u
static uint8_t mem[0x4000];
static struct { uint32_t addr[AN_MAX_INSNS + 1]; int size[AN_MAX_INSNS + 1], n; } log_;
static uint32_t peek(uint32_t a, int size)
{
    uint32_t o = a - BASE, v = 0;
    for (int i = 0; i < size; i++) v |= (uint32_t) mem[(o + (uint32_t) i) & 0x3FFF] << (8 * i);
    return v;
}
static uint32_t fetch(void *ctx, uint32_t a, int size)
{
    if (ctx != &log_) n_bad++;
    if (log_.n <= AN_MAX_INSNS) { log_.addr[log_.n] = a; log_.size[log_.n] = size; }
    log_.n++;
    return peek(a, size);
}
static void poke(uint32_t a, uint32_t v, int size) { for (int i = 0; i < size;
    i++) mem[(a - BASE + (uint32_t) i) & 0x3FFF] = (uint8_t) (v >> (8 * i)); }

static an_rec_t buf[AN_MAX_INSNS];
static an_block_t blk;
static an_join_fn go_on;             /* NULL: an_scan_block and an_analyze */
static int went_on;                  /* its last answer */
static int thumb_suffix(uint32_t h) { return h >= 0xE800 && (h < 0xF000 ? !(h & 1) : h >= 0xF800); }

/* Analyzes at pc; holds the result against the definitions, and an_scan_block against an_analyze */
static int ana(uint32_t pc, int thumb, int arm9)
{
    static an_rec_t scan[AN_MAX_INSNS], one;
    an_block_t sb;
    int n, all, size = thumb ? 2 : 4, bad = 0, end = 0, zeros = 0, last;
    uint32_t cut = 0;
    memset(buf, 0xAA, sizeof buf); memset(scan, 0xAA, sizeof scan); memset(&sb, 0xAA, sizeof sb);
    memset(&blk, 0xAA, sizeof blk);
    log_.n = 0;
    n = go_on ? an_scan_block_join(&sb, scan, pc, thumb, arm9, fetch, &log_, go_on) : an_scan_block(&sb, scan, pc, thumb,
        arm9, fetch, &log_);
    all = log_.n;
    if (go_on) { blk = sb; memcpy(buf, scan, sizeof buf); }
    else {
        bad += sb.idle != 0xAA;
        log_.n = 0;
        bad += an_analyze(&blk, buf, pc, thumb, arm9, fetch, &log_) != n || log_.n != all;
        bad += sb.pc != blk.pc || sb.next_pc != blk.next_pc || sb.count != blk.count || sb.thumb != blk.thumb ||
            sb.arm9 != blk.arm9 || sb.end != blk.end || sb.rec != scan || blk.rec != buf;
        for (int i = 0; i < AN_MAX_INSNS; i++) { one = buf[i];
            if (i < n) { one.live = 0xAAAA; one.nzcv_live = 0xAA; } bad += memcmp(&one, &scan[i], sizeof one) != 0; }
    }
    bad += blk.pc != pc || blk.count != n || blk.next_pc != pc + (uint32_t) (n * size) || blk.thumb != thumb ||
        blk.arm9 != arm9 || n < 1 || n > AN_MAX_INSNS;
    if (bad) { if (n_bad++ < 25) printf("  block %08x: an_scan_block and an_analyze, or the block's head\n",
        (unsigned) pc); return n; }
    /* what was scanned: `all` records (a callback fetches too: its own test counts those) */
    if (go_on) for (all = 0; all < AN_MAX_INSNS && buf[all].pc == pc + (uint32_t) (all * size); all++) { }
    for (int i = 0; i < all; i++) {
        uint32_t a = pc + (uint32_t) (i * size), v = peek(a, size);
        an_rec_t *r = &buf[i], e;
        if (!go_on) bad += log_.addr[i] != a || log_.size[i] != size;
        if (thumb) an_decode_thumb(&e, v, a, arm9); else an_decode_arm(&e, v, a, arm9);
        if (thumb && i + 1 < all && v >> 11 == 30 && thumb_suffix(peek(a + 2, 2)) &&
            (arm9 || peek(a + 2, 2) >= 0xF800)) e.flags |= AF_FUSED_HEAD;
        if (thumb && i > 0 && e.kind == AK_BL_SUFFIX && peek(a - 2, 2) >> 11 == 30) {
            uint32_t p = peek(a - 2, 2), t = a + 2 + (uint32_t) ((int32_t) (p << 21) >> 21) * 4096u + (v & 0x7FF) * 2;
            e.kind = v >= 0xF800 ? AK_BL : AK_BLX_IMM;
            e.target = v >= 0xF800 ? t | 1 : t & ~3u;
            e.flags = AF_BRANCH | AF_DIRECT | AF_LINK | AF_FUSED | AF_THUMB;
            e.reads = 0;
        }
        bad += r->word != e.word || r->pc != a || r->pc_value != e.pc_value || r->target != e.target ||
            r->reads != e.reads || r->writes != e.writes || r->flags != e.flags ||
               r->hw != e.hw || r->kind != e.kind || r->nzcv_read != e.nzcv_read || r->nzcv_write != e.nzcv_write;
        if ((e.flags & AF_DIRECT) && !(e.flags & AF_LINK) && (e.target & 1) == (uint32_t) thumb) {
            uint32_t t = e.target & ~1u;
            if (t > pc && t < a && (!cut || t < cut)) cut = t;
        }
        zeros = v == 0 ? zeros + 1 : 0;
        last = zeros == 4 ? AN_END_ZEROS : (e.flags & AF_BRANCH) && !(e.flags & AF_COND) ? AN_END_BRANCH :
            (e.flags & AF_SYSTEM) ? AN_END_SYSTEM : 0;
        if (last && i < all - 1 && !(last == AN_END_BRANCH && go_on)) bad++;     /* it had to stop here */
        end = last;
    }
    if (end == AN_END_BRANCH && go_on && went_on) end = 0;
    if (!end) { end = all == AN_MAX_INSNS ? AN_END_CAP : AN_END_PAGE;
        if (end == AN_END_PAGE) bad += ((pc + (uint32_t) (all * size)) & (AN_PAGE - 1)) != 0; }
    if (cut) { end = AN_END_LOOPHEAD; bad += blk.next_pc != cut; } else bad += n != all;
    bad += blk.end != end;
    if (bad) { if (n_bad++ < 25) printf("  block %08x (%s, ARM%d): %d records, end %d; scanned %d, expected end %d\n",
        (unsigned) pc, thumb ? "Thumb" : "ARM", arm9 ? 9 : 7, n, blk.end, all, end); return n; }
    if (go_on) return n;
    /* live: forward, one register or flag at a time: is there a way to a read, or out of the block, without a sure write? */
    for (int i = 0; i < n && !bad; i++) {
        uint32_t live = 0, flags = 0;
        for (uint32_t bit = 0; bit < 21; bit++) {
            int j = i, l = 0;
            for (;; ) {
                if (j == n - 1 || (buf[j].flags & AF_BRANCH)) { l = 1; break; }
                j++;
                if (bit < 16 ? buf[j].reads >> bit & 1 : buf[j].nzcv_read >> (bit - 16) & 1) { l = 1; break; }
                if (!(buf[j].flags & AF_COND) && (bit < 16 ? buf[j].writes >> bit & 1 :
                    buf[j].nzcv_write >> (bit - 16) & 1)) break;
            }
            if (bit < 16) live |= (uint32_t) l << bit; else flags |= (uint32_t) l << (bit - 16);
        }
        if (buf[i].live != live || buf[i].nzcv_live != flags) {
            bad++; if (n_bad++ < 25) printf("  block %08x: record %d live %04x/%02x, expected %04x/%02x\n", (unsigned) pc,
                i, buf[i].live, buf[i].nzcv_live, (unsigned) live, (unsigned) flags);
        }
    }
    /* idle: the loop from the entry to the first branch, one register at a time */
    {
        int m = 0, idle;
        while (m < n && !(buf[m].flags & AF_BRANCH)) m++;
        idle = m < n && (buf[m].flags & (AF_DIRECT | AF_LINK)) == AF_DIRECT && buf[m].target == (pc | (uint32_t) thumb);
        for (int i = 0; idle && i <= m; i++) if (buf[i].flags & (AF_MEM_W | AF_SYSTEM)) idle = 0;
        for (int reg = 0; idle && reg < 15; reg++) {
            int rd = -1, uw = -1, mw = 0;
            for (int i = 0; i <= m; i++) {
                if (rd < 0 && (buf[i].reads >> reg & 1)) rd = i;
                if (buf[i].writes >> reg & 1) {
                    mw = 1;
                    if (uw < 0 && !(buf[i].flags & AF_COND)) uw = i;
                }
            }
            if (rd >= 0 && mw && (uw < 0 || rd <= uw)) idle = 0;     /* read before any unconditional write */
        }
        if (blk.idle != idle) { if (n_bad++ < 25) printf("  block %08x: idle %d, expected %d\n", (unsigned) pc, blk.idle,
            idle); }
    }
    return n;
}

static uint32_t next_code;
static uint32_t arm_code(const uint32_t *w, int n) { uint32_t a = next_code; next_code += 0x100;
    for (int i = 0; i < n; i++) poke(a + 4u * (uint32_t) i, w[i], 4); return a; }
static uint32_t thumb_code(const uint16_t *h, int n) { uint32_t a = next_code; next_code += 0x100;
    for (int i = 0; i < n; i++) poke(a + 2u * (uint32_t) i, h[i], 2); return a; }
#define ARM(...) arm_code((const uint32_t[]) { __VA_ARGS__ }, (int) (sizeof((const uint32_t[]) { __VA_ARGS__ }) / 4))
#define THUMB(...) thumb_code((const uint16_t[]) { __VA_ARGS__ }, (int) (sizeof((const uint16_t[]) { __VA_ARGS__ }) / 2))
#define BLOCK(n, e) do { CHECK_EQ_U32(got, (n)); CHECK_EQ_U32(blk.end, (e)); } while (0)

static void hand_made_blocks(void)
{
    int got;
    uint32_t a;
    next_code = BASE;
    a = ARM(0xe3a00001, 0xe0801002, 0xe12fff1e);                                 /* mov r0,#1; add r1,r0,r2; bx lr */
    got = ana(a, 0, 1); BLOCK(3, AN_END_BRANCH); CHECK_EQ_U32(blk.next_pc, a + 12);
    /* cmp r0,#0; beq; mov r1,#2; b back to the entry */
    a = ARM(0xe3500000, 0x0a000001, 0xe3a01002, 0xeafffffb);
    got = ana(a, 0, 1); BLOCK(4, AN_END_BRANCH); CHECK_EQ_U32(buf[1].target, a + 0x10); CHECK_EQ_U32(buf[3].target, a);
    CHECK_EQ_U32(blk.idle, 0);
    /* mov r0,#0; L: add r0,#1; cmp r0,#10; bne L; bx lr */
    a = ARM(0xe3a00000, 0xe2800001, 0xe350000a, 0x1afffffc, 0xe12fff1e);
    got = ana(a, 0, 1); BLOCK(1, AN_END_LOOPHEAD); CHECK_EQ_U32(blk.next_pc, a + 4); CHECK_EQ_U32(buf[4].kind, AK_BX);
    CHECK_EQ_U32(buf[4].live, 0xAAAA);
    got = ana(a + 4, 0, 1); BLOCK(4, AN_END_BRANCH); CHECK_EQ_U32(blk.idle, 0);
    /* L: ldr r0,[r1]; cmp r0,#0; beq L; bx lr */
    a = ARM(0xe5910000, 0xe3500000, 0x0afffffc, 0xe12fff1e);
    got = ana(a, 0, 1); BLOCK(4, AN_END_BRANCH); CHECK_EQ_U32(blk.idle, 1);
    /* conditional write does not kill a register across turns: L: moveq r1,#0; add r1,r1,#1; cmp r1,#10; bne L; bx lr */
    a = ARM(0x03a01000, 0xe2811001, 0xe351000a, 0x1afffffb, 0xe12fff1e);
    got = ana(a, 0, 1); BLOCK(5, AN_END_BRANCH); CHECK_EQ_U32(blk.idle, 0);
    /* conditional write only, read later in the loop: L: moveq r1,#0; cmp r1,#10; bne L; bx lr */
    a = ARM(0x03a01000, 0xe351000a, 0x1afffffc, 0xe12fff1e);
    got = ana(a, 0, 1); BLOCK(4, AN_END_BRANCH); CHECK_EQ_U32(blk.idle, 0);
    /* unconditional write kills r0 before conditional write and read -> still idle */
    a = ARM(0xe5910000, 0x03a00001, 0xe3500002, 0x1afffffb, 0xe12fff1e);
    got = ana(a, 0, 1); BLOCK(5, AN_END_BRANCH); CHECK_EQ_U32(blk.idle, 1);
    /* conditional write to unread register -> still idle */
    a = ARM(0xe5910000, 0x03a02001, 0xe3500000, 0x0afffffb, 0xe12fff1e);
    got = ana(a, 0, 1); BLOCK(5, AN_END_BRANCH); CHECK_EQ_U32(blk.idle, 1);
    /* mrseq pc, cpsr: conditional branch AND system -> must end as AN_END_SYSTEM */
    a = ARM(0x010ff000, 0xe12fff1e);
    got = ana(a, 0, 1); BLOCK(1, AN_END_SYSTEM);
    a = ARM(0xe3a00001, 0, 0, 0, 0, 0xe12fff1e);
    got = ana(a, 0, 1); BLOCK(5, AN_END_ZEROS);
    a = ARM(0xe3a00001, 0, 0, 0, 0xe1a00000, 0, 0xe12fff1e);                     /* (three zeros are not four) */
    got = ana(a, 0, 1); BLOCK(7, AN_END_BRANCH);
    a = ARM(0xe3a00000, 0xef050000, 0xe3a00001); got = ana(a, 0, 1); BLOCK(2, AN_END_SYSTEM);       /* swi */
    a = ARM(0x0f050000, 0xe3a00001); got = ana(a, 0, 1); BLOCK(1, AN_END_SYSTEM);                   /* swieq too */
    a = ARM(0xe321f01f, 0xe3a00001); got = ana(a, 0, 1); BLOCK(1, AN_END_SYSTEM);                   /* msr */
    /* mcr p15 */
    a = ARM(0xee070f90, 0xe3a00001); got = ana(a, 0, 1); BLOCK(1, AN_END_SYSTEM); got = ana(a, 0, 0);
    BLOCK(1, AN_END_SYSTEM);
    a = ARM(0xe8bd8070); got = ana(a, 0, 1); BLOCK(1, AN_END_BRANCH);                               /* pop {r4-r6,pc} */
    a = ARM(0x08bd8070, 0xe12fff1e); got = ana(a, 0, 1); BLOCK(2, AN_END_BRANCH);                   /* popeq goes on */
    /* clz */
    a = ARM(0xe16f0f11, 0xe12fff1e); got = ana(a, 0, 1); BLOCK(2, AN_END_BRANCH); got = ana(a, 0, 0);
    BLOCK(1, AN_END_SYSTEM);
    /* r0 is dead after the first, live after the second */
    a = ARM(0xe3a00001, 0xe3a00002, 0xe12fff1e);
    got = ana(a, 0, 1); CHECK_EQ_U32(buf[0].live, 0x7FFE); CHECK_EQ_U32(buf[1].live, 0x7FFF);   /* (bx writes the PC) */
    /* cmp r0,#0; movs r2,r1: N and Z dead after the cmp */
    a = ARM(0xe3500000, 0xe1b02001, 0xe12fff1e);
    got = ana(a, 0, 1); CHECK_EQ_U32(buf[0].nzcv_live, AN_C | AN_V | AN_Q);
    /* movs r2,r1,lsl r3: C passes through when r3 is 0 */
    a = ARM(0xe3500000, 0xe1b02311, 0xe2922001, 0xe12fff1e);
    got = ana(a, 0, 1); CHECK_EQ_U32(buf[0].nzcv_live, AN_C | AN_Q); CHECK_EQ_U32(buf[1].nzcv_live, AN_Q);
    a = ARM(0xe3500000, 0x01a02001, 0x03a00000, 0xe12fff1e);                     /* a conditional write kills nothing */
    got = ana(a, 0, 1); CHECK_EQ_U32(buf[0].live, 0x7FFF);
    a = THUMB(0x2001, 0x1c81, 0x4770); got = ana(a, 1, 1); BLOCK(3, AN_END_BRANCH); CHECK_EQ_U32(blk.next_pc, a + 6);
    a = THUMB(0xf000, 0xf915, 0x46c0);                                           /* bl */
    got = ana(a, 1, 1); BLOCK(2, AN_END_BRANCH); CHECK_EQ_U32(buf[1].kind, AK_BL);
    CHECK_EQ_U32(buf[1].target, (a + 4 + 0x22a) | 1);
    CHECK_EQ_U32(buf[0].flags, AF_THUMB | AF_FUSED_HEAD);
    /* blx backward, the prefix at an address that is not a multiple of 4 */
    a = THUMB(0x46c0, 0xf7ff, 0xe800) + 2;
    got = ana(a, 1, 1); BLOCK(2, AN_END_BRANCH); CHECK_EQ_U32(buf[1].kind, AK_BLX_IMM);
    CHECK_EQ_U32(buf[1].target, (a + 4 - 0x1000) & ~3u);
    got = ana(a, 1, 0); BLOCK(2, AN_END_SYSTEM); CHECK_EQ_U32(buf[1].kind, AK_UNDEF); CHECK_EQ_U32(buf[0].flags, AF_THUMB);
    a = THUMB(0xf915); got = ana(a, 1, 1); BLOCK(1, AN_END_BRANCH); CHECK_EQ_U32(buf[0].kind, AK_BL_SUFFIX);
    /* two prefixes: the second one counts */
    a = THUMB(0xf000, 0xf000, 0xf802); got = ana(a, 1, 1); BLOCK(3, AN_END_BRANCH);
    CHECK_EQ_U32(buf[2].target, (a + 2 + 4 + 4) | 1); CHECK_EQ_U32(buf[0].flags, AF_THUMB);
    a = THUMB(0x2801, 0xd000, 0xe7fc); got = ana(a, 1, 1); BLOCK(3, AN_END_BRANCH);
    CHECK_EQ_U32(buf[1].target, (a + 6) | 1); CHECK_EQ_U32(buf[2].target, a | 1);
    a = THUMB(0x2000, 0x3001, 0x2809, 0xd1fc, 0x4770); got = ana(a, 1, 1); BLOCK(1, AN_END_LOOPHEAD);
    CHECK_EQ_U32(blk.next_pc, a + 2);
    /* the lower head counts */
    a = THUMB(0x2000, 0x3001, 0x2809, 0xd1fd, 0xd1fb, 0x4770); got = ana(a, 1, 1); BLOCK(1, AN_END_LOOPHEAD);
    /* a branch to itself is no head behind the entry */
    a = THUMB(0x2000, 0xd0fe, 0x4770); got = ana(a, 1, 1); BLOCK(3, AN_END_BRANCH);
    a = THUMB(0x46c0, 0x4802, 0xa101, 0x4770); got = ana(a, 1, 1); CHECK_EQ_U32(buf[1].pc_value, a + 4);
    CHECK_EQ_U32(buf[2].pc_value, a + 8);
    a = THUMB(0x2000, 0xdf05, 0x2001); got = ana(a, 1, 1); BLOCK(2, AN_END_SYSTEM);
    a = THUMB(0xde00, 0x2001); got = ana(a, 1, 1); BLOCK(1, AN_END_SYSTEM);
    /* halfwords count in Thumb state */
    a = THUMB(0x2000, 0, 0, 0, 0, 0x4770); got = ana(a, 1, 1); BLOCK(5, AN_END_ZEROS);
    a = THUMB(0, 0, 0, 0x2000, 0, 0, 0, 0x4770); got = ana(a, 1, 1); BLOCK(8, AN_END_BRANCH);
    /* a page's end; a pair that it cuts in two */
    poke(BASE + 0x2FF8, 0xe3a00001, 4); poke(BASE + 0x2FFC, 0xe3a00002, 4); poke(BASE + 0x3000, 0xe3a00003, 4);
    got = ana(BASE + 0x2FF8, 0, 1); BLOCK(2, AN_END_PAGE); CHECK_EQ_U32(blk.next_pc, BASE + 0x3000);
    poke(BASE + 0x2FFE, 0xf000, 2); poke(BASE + 0x3000, 0xf915, 2);
    got = ana(BASE + 0x2FFE, 1, 1); BLOCK(1, AN_END_PAGE); CHECK_EQ_U32(buf[0].flags, AF_THUMB);
    /* the cap; a branch as the last record it allows; a pair the cap cuts */
    for (uint32_t i = 0; i < 70; i++) poke(BASE + 0x3100 + 4 * i, 0xe3a00001, 4);
    got = ana(BASE + 0x3100, 0, 1); BLOCK(64, AN_END_CAP); CHECK_EQ_U32(buf[62].live, 0xFFFE);
    poke(BASE + 0x3100 + 4 * 63, 0xe12fff1e, 4); got = ana(BASE + 0x3100, 0, 1); BLOCK(64, AN_END_BRANCH);
    for (uint32_t i = 0; i < 70; i++) poke(BASE + 0x3100 + 2 * i, 0x2001, 2);
    poke(BASE + 0x3100 + 126, 0xf000, 2); poke(BASE + 0x3100 + 128, 0xf800, 2);
    got = ana(BASE + 0x3100, 1, 1); BLOCK(64, AN_END_CAP); CHECK_EQ_U32(buf[63].flags, AF_THUMB);
    /* the top page: no record past the end of the addresses */
    poke(0xFFFFFFFCu, 0xe3a00001, 4); got = ana(0xFFFFFFFCu, 0, 1); BLOCK(1, AN_END_PAGE); CHECK_EQ_U32(blk.next_pc, 0);
}

/* ---- scans that go on ---- */
static int join_calls, join_limit, join_bad;
static uint32_t join_pc;
static int join_cb(const an_block_t *b, const an_rec_t *r, int n, an_fetch_fn f, void *ctx)
{
    join_bad += b->pc != join_pc || b->rec != r || b->thumb > 1 || b->arm9 > 1 || n < 1 || n > AN_MAX_INSNS ||
        f != fetch || ctx != &log_;
    join_bad += !(r[n - 1].flags & AF_BRANCH) || (r[n - 1].flags & AF_COND) != 0 ||
        r[n - 1].pc != join_pc + (uint32_t) ((n - 1) * (b->thumb ? 2 : 4));
    return went_on = ++join_calls <= join_limit;
}
static int joined(uint32_t pc, int thumb, int arm9, int limit)
{
    join_pc = pc; join_calls = 0; join_limit = limit; went_on = 0; go_on = join_cb;
    int n = ana(pc, thumb, arm9);
    go_on = NULL;
    return n;
}
static void join_tests(void)
{
    int got;
    uint32_t a;
    next_code = BASE;
    /* beq +0; b +0; mov; bne entry; bx lr; mov; mov pc,lr */
    a = ARM(0x0a000000, 0xea000000, 0xe3a01002, 0x1afffffb, 0xe12fff1e, 0xe3a00001, 0xe1a0f00e);
    got = joined(a, 0, 1, 0); BLOCK(2, AN_END_BRANCH); CHECK_EQ_U32(join_calls, 1);
    got = joined(a, 0, 1, 1); BLOCK(5, AN_END_BRANCH); CHECK_EQ_U32(join_calls, 2);
    got = joined(a, 0, 1, 2); BLOCK(7, AN_END_BRANCH); CHECK_EQ_U32(join_calls, 3);
    /* a loop's head found behind the branch gone past */
    a = ARM(0xe3a00000, 0xe2800001, 0xe12fff1e, 0x1afffffc, 0xef000000);
    got = joined(a, 0, 1, 9); BLOCK(1, AN_END_LOOPHEAD);
    got = joined(a, 0, 1, 0); BLOCK(3, AN_END_BRANCH);
    a = ARM(0xe12fff1e, 0, 0, 0, 0, 0xe3a00000); got = joined(a, 0, 1, 1); BLOCK(5, AN_END_ZEROS);
    for (uint32_t i = 0; i < 70; i++) poke(BASE + 0x3100 + 4 * i, 0xe12fff1e, 4);
    got = joined(BASE + 0x3100, 0, 1, 1000); BLOCK(64, AN_END_CAP); CHECK_EQ_U32(join_calls, 64);
    poke(BASE + 0x2FFC, 0xe12fff1e, 4); got = joined(BASE + 0x2FFC, 0, 0, 9); BLOCK(1, AN_END_PAGE);
    CHECK_EQ_U32(join_calls, 1);
    a = THUMB(0xe000, 0x4770, 0xf000, 0xf800, 0xdf00); got = joined(a, 1, 1, 9); BLOCK(5, AN_END_SYSTEM);
    CHECK_EQ_U32(join_calls, 3);
    CHECK_EQ_U32(join_bad, 0);
}

static void random_blocks(void)
{
    uint32_t ends[8] = { 0 }, idle = 0, pairs = 0;
    static const uint16_t at[] = { 0x100, 0x100, 0x100, 0xF00, 0xFC0, 0xFE0, 0xFF8, 0xFFC };
#ifdef __arm__
    enum { N = 6000 };
#else
    enum { N = 60000 };
#endif
    for (int i = 0; i < N; i++) {
        int thumb = (int) below(2), arm9 = below(4) != 0, size = thumb ? 2 : 4, n = 72;
        uint32_t pc = BASE + at[below(8)];
        for (int k = 0; k < n; k++) {
            uint32_t v, c = below(20), back = below(40);
            if (thumb) v = c < 2 ? 0xD000 | below(14) << 8 | (below(3) ? (0u - back) & 0xFF : below(128)) :
                c < 3 ? 0xE000 | ((0u - back) & 0x7FF) : c < 6 ? 0xF000 | below(2048)
                         : c < 9 ? (below(3) ? 0xF800 | below(2048) : 0xE800 | below(2048)) : c < 10 ? 0 :
                             c < 18 ? below(0x8000) : rnd() & 0xFFFF;
            else v = c < 2 ? below(14) << 28 | 0x0A000000 | ((0u - back) & 0xFFFFFF) :
                c < 3 ? 0xEA000000 | ((0u - back) & 0xFFFFFF) : c < 4 ? 0xEB000000 | (rnd() & 0xFFFFFF)
                       : c < 7 ? 0 : c < 18 ? (below(6) ? AL :
                           below(14) << 28) | (below(3) << 26 | 1u << 23 | below(2) << 25 | below(2) << 20 | below(12) << 12 | below(12) << 16 | below(12)) : rnd();
            poke(pc + (uint32_t) (k * size), v, size);
        }
        if (below(3) == 0) {                             /* a short loop back to the entry */
            uint32_t m = 1 + below(5), d = 0u - (m + 2);
            poke(pc + m * (uint32_t) size, thumb ? 0xD000 | below(14) << 8 | (d & 0xFF) :
                below(15) << 28 | 0x0A000000 | (d & 0xFFFFFF), size);
        }
        ana(pc, thumb, arm9);
        ends[blk.end & 7]++; idle += blk.idle == 1;
        for (int k = 0; k < blk.count; k++) pairs += (buf[k].flags & AF_FUSED) != 0;
        if (i % 4 == 0) joined(pc, thumb, arm9, (int) below(4));
    }
    CHECK_EQ_U32(join_bad, 0);
    printf("  random blocks: %d; ends: branch %u, system %u, cap %u, page %u, loop head %u, zeros %u; idle %u; joined halves %u\n", N, (unsigned) ends[AN_END_BRANCH], (unsigned) ends[AN_END_SYSTEM],
           (unsigned) ends[AN_END_CAP], (unsigned) ends[AN_END_PAGE], (unsigned) ends[AN_END_LOOPHEAD],
               (unsigned) ends[AN_END_ZEROS], (unsigned) idle, (unsigned) pairs);
    CHECK(ends[AN_END_BRANCH] && ends[AN_END_SYSTEM] && ends[AN_END_PAGE] && ends[AN_END_LOOPHEAD] &&
        ends[AN_END_ZEROS] && idle > 20 && pairs > 50);
}

#define PART(f) do { uint32_t before = n_bad; f(); CHECK_EQ_U32(n_bad - before, 0); } while (0)
void suite_run(void)
{
    PART(data_processing);
    PART(multiplies);
    PART(loads_and_stores);
    PART(branches_and_system);
    PART(undefined_space);
    word_tests();
    PART(thumb_tests);
    PART(hand_made_blocks);
    PART(join_tests);
    PART(random_blocks);
}
