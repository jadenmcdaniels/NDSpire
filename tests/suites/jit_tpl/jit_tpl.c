/* jit_tpl (EXP-0117, unit layer — no commercial ROMs, zero NitroSDK guest instruction words).
 * Tests the hashed template engine (src/core/jit/jit_tpl.c, jit_tpl_arm.S):
 *   1. index_table: structural audit of all 17 hashed production entries in jit_tpl_index (unique non-zero 128-bit
 *      hashes, valid counts, masks, dis_pos, and host markers).
 *   2. hash_engine: jit_tpl_hash_head and jit_tpl_hash128 determinism, single-bit flip sensitivity across every
 *      non-wildcard word, any_lo/any_hi wildcard invariance, dis_pos invariance, swap and length sensitivity.
 *   3. Clean-room synthetic templates (syn_tpl_arm.S, registered via jit_tpl_test_extra / jit_tpl_test_callee)
 *      exercising every feature on 3 cores (NooDS interpreter A, JIT with templates B, JIT without templates C):
 *      TF_ALL, TF_DEV, any_lo/any_hi (>31), nwatch > nguest, dis_pos + tpl_callee + jit_tpl_guard, TH_IOX, TH_IND,
 *      TH_SELF, TH_ADDR, TH_CALL, TH_PC, TH_WORD, TH_DEST, TH_ZERO, SMC watch invalidation (host + guest STR),
 *      DTCM overlays (callee, I/O page, OAM), direct I/O path off, page-crossing rejection, sdkleaf bit gating.
 * The 17 production templates themselves, stopped at every cycle: tests/suites/jit_tpl_sdk, with the routines out of your games;
 * whole games with and without them: tests/suites/jit_tpl_games (both make test-games). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "rom_flat.h"
#include "fe_api.h"
#include "bi_api.h"
#include "cpu_select.h"
#include "../jit/jit.h"
#include "../jit/jit_int.h"
#include "../jit/jit_tpl.h"

int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }
extern uint32_t jit_test_dl, jit_test_hit;
extern const uint32_t jit_tpl_index[];
extern const uint32_t jit_tplw_cpsr_dis[];

/* Clean-room synthetic guest & host code from syn_tpl_arm.S */
extern const uint32_t syn_guest_callee[], syn_guest_callee_end[];
extern const uint32_t syn_host_callee[],  syn_host_callee_end[];
extern const uint32_t syn_guest_wide[],   syn_guest_wide_end[];
extern const uint32_t syn_host_wide[],    syn_host_wide_end[];
extern const uint32_t syn_guest_loop[],   syn_guest_loop_end[];
extern const uint32_t syn_host_loop[],    syn_host_loop_end[];
extern const uint32_t syn_guest_guard[],  syn_guest_guard_end[];
extern const uint32_t syn_host_guard[],   syn_host_guard_end[];
extern const uint32_t syn_guest_iox[],    syn_guest_iox_end[];
extern const uint32_t syn_host_iox[],     syn_host_iox_end[];

#define RW    NDSPIRE_TESTROMS_DIR "rockwrestler.nds"
#define X0    0x02310000u     /* synthetic routines, a 4 KB page each */
#define CALLE 0x02320000u     /* syn_callee on its own page */
#define TAIL  0x02321000u     /* syn_tail called by syn_guard */
#define RET   0x02328000u     /* return sentinel (never run) */
#define Y9    0x02329000u     /* helper code (guest STR, DTCM mcr) */
#define STK   0x02341000u     /* guest stack */
#define OAM   0x07000000u
#define NOPR9 0xE1A09009u     /* mov r9, r9 */
#define BXLR  0xE12FFF1Eu
#define MOVPC 0xE1A0F00Eu

static void *A, *B, *C, *cs[3];
static uint32_t rnd_s = 0x517CC1B7u;
static uint32_t rnd(void) { rnd_s ^= rnd_s << 13; rnd_s ^= rnd_s >> 17; rnd_s ^= rnd_s << 5; return rnd_s; }
static uint32_t one_of(uint32_t n) { return rnd() % n; }
static void wr(uint32_t a, uint32_t v) { for (int k = 0; k < 3; k++) blk_test_write(cs[k], 0, a, 4, v); }
static uint32_t enc_bl(uint32_t from, uint32_t to) { return 0xEB000000u | (((to - from - 8u) >> 2) & 0xFFFFFFu); }

enum { S_CALLEE, S_WIDE, S_LOOP, S_GUARD, S_IOX, S_N };
typedef struct {
    const char *name;
    const uint32_t *g_src, *g_end;
    const uint32_t *h_src, *h_end;
    uint16_t nguest, nwatch, bit, flags, dis_pos;
    uint64_t any_mask;
    uint32_t addr;
} syn_spec_t;

static const syn_spec_t specs[S_N] = {
    { "syn_callee", syn_guest_callee, syn_guest_callee_end, syn_host_callee, syn_host_callee_end,
      4,  4,  JSDK_CPSR,   TF_ALL, TPL_DIS_NONE, 0ull,                                     CALLE },
    { "syn_wide",   syn_guest_wide,   syn_guest_wide_end,   syn_host_wide,   syn_host_wide_end,
      36, 40, JSDK_IRQFN,  0,      TPL_DIS_NONE, (1ull << 5) | (1ull << 17) | (1ull << 34), X0 + 0x1000u },
    { "syn_loop",   syn_guest_loop,   syn_guest_loop_end,   syn_host_loop,   syn_host_loop_end,
      4,  4,  JSDK_GXSEND, 0,      TPL_DIS_NONE, 0ull,                                     X0 + 0x2000u },
    { "syn_guard",  syn_guest_guard,  syn_guest_guard_end,  syn_host_guard,  syn_host_guard_end,
      8,  8,  JSDK_DMA,    TF_DEV, 2,            (1ull << 5),                              X0 + 0x3000u },
    { "syn_iox",    syn_guest_iox,    syn_guest_iox_end,    syn_host_iox,    syn_host_iox_end,
      10, 10, JSDK_IRQ,    TF_DEV, TPL_DIS_NONE, 0ull,                                     X0 + 0x4000u },
};

static jit_tpl_t *syn_tpls[S_N];
static jit_tpl_extra_t syn_extra[S_N + 1];
static uint32_t syn_guest[S_N][48];
static uint32_t syn_emits[S_N];

const jit_tpl_extra_t *jit_tpl_test_extra(void) { return syn_extra; }
const jit_tpl_t *jit_tpl_test_callee(void) { return syn_tpls[S_CALLEE]; }
void jit_tpl_test_on_emit(int idx)
{
    if (idx >= 100 && idx < 100 + S_N) syn_emits[idx - 100]++;
}

/* ---- 1. Structural audit of all 17 production entries in jit_tpl_index ---- */
static void index_table_checks(void)
{
    uint32_t count = 0, dis_count = 0, cpsr_dis_seen = 0;
    uint32_t hashes[32][4];
    for (const uint32_t *x = jit_tpl_index; x[0]; x += 2) {
        CHECK(count < 32);
        const jit_tpl_t *t = (const jit_tpl_t *) (const void *) (jit_tpl_index + (int32_t) x[1] / 4);
        CHECK(x[0] != 0);
        CHECK(t->nguest >= 1 && t->nguest <= 64);
        CHECK(t->nwatch >= t->nguest && t->nwatch <= 128);
        CHECK(t->nhost >= 1 && t->nhost <= 200);
        CHECK(t->bit != 0 && (t->bit & (t->bit - 1u)) == 0 && (t->bit & JSDK_ALL) == t->bit);
        CHECK((t->flags & ~(TF_DEV | TF_ALL)) == 0);

        uint64_t any = ((uint64_t) t->any_hi << 32) | t->any_lo;
        CHECK((any & 3ull) == 0 && t->dis_pos > 1 && t->nguest >= 2);   /* (the first two words are the key) */
        if (t->nguest < 64) CHECK((any >> t->nguest) == 0);

        if (t->dis_pos != TPL_DIS_NONE) {
            CHECK(t->dis_pos > 0 && t->dis_pos < t->nguest);
            CHECK(((any >> t->dis_pos) & 1ull) == 0);
            dis_count++;
        }

        CHECK((t->h0 | t->h1 | t->h2 | t->h3) != 0);
        for (uint32_t j = 0; j < count; j++) {
            int same = hashes[j][0] == t->h0 && hashes[j][1] == t->h1 &&
                       hashes[j][2] == t->h2 && hashes[j][3] == t->h3;
            CHECK(!same);
        }
        hashes[count][0] = t->h0; hashes[count][1] = t->h1;
        hashes[count][2] = t->h2; hashes[count][3] = t->h3;

        /* Audit every host marker word */
        for (uint32_t i = 0; i < t->nhost; i++) {
            uint32_t w = t->host[i];
            if ((w >> 28) != 0xFu) continue;
            uint32_t hi = w >> 24, n = (w >> 16) & 0xFFu;
            switch (hi) {
            case TH_IOX >> 24:
                CHECK(w == TH_IOX || w == TH_IND || w == TH_SELF);
                if (w == TH_IND) { CHECK(i + 1 < t->nhost && t->host[i + 1] == 0); i++; }
                break;
            case TH_ADDR >> 24: CHECK((w & 0xFFFFFFu) < TK_COUNT); break;
            case TH_CALL >> 24: CHECK(n < t->nwatch); break;
            case TH_PC >> 24:   CHECK((w & 0xFFFFu) <= 4u * t->nwatch); break;
            case TH_WORD >> 24: CHECK(n < t->nwatch); break;
            case TH_DEST >> 24: CHECK(n < t->nguest); break;
            case TH_ZERO >> 24: CHECK(w == TH_ZERO); break;
            default: CHECK(0); break;
            }
        }

        if ((const void *) t == (const void *) jit_tplw_cpsr_dis) {
            cpsr_dis_seen++;
            CHECK_EQ_U32(t->bit, JSDK_CPSR);
            CHECK_EQ_U32(t->flags, TF_ALL);
            CHECK_EQ_U32(t->dis_pos, TPL_DIS_NONE);
            CHECK_EQ_U32(t->any_lo | t->any_hi, 0);
        }
        count++;
    }
    CHECK_EQ_U32(jit_tpl_index[2 * count], 0);
    CHECK_EQ_U32(jit_tpl_index[2 * count + 1], 0);
    CHECK_EQ_U32(count, 17);
    CHECK_EQ_U32(dis_count, 1);
    CHECK_EQ_U32(cpsr_dis_seen, 1);
    printf("  index_table: %u hashed production entries verified (17 unique 128-bit digests, valid markers)\n", count);
}

/* ---- 2. Hash engine unit checks ---- */
static void hash_engine_checks(void)
{
    /* jit_tpl_hash_head: deterministic, non-zero, a flipped bit of either word shows */
    static const uint32_t edge[] = { 0u, 1u, 0xFFFFFFFFu, 0xE12FFF1Eu, 0xE2801018u, 0xE92D4070u };
    enum { NE = sizeof edge / sizeof edge[0] };
    for (unsigned k = 0; k < NE; k++) {
        uint32_t w[2] = { edge[k], edge[(k + 1) % NE] }, h = jit_tpl_hash_head(w);
        CHECK(h != 0);
        CHECK_EQ_U32(h, jit_tpl_hash_head(w));
        for (uint32_t b = 0; b < 64; b++) {
            w[b / 32] ^= 1u << (b % 32);
            CHECK(jit_tpl_hash_head(w) != h);
            w[b / 32] ^= 1u << (b % 32);
        }
    }
    for (uint32_t i = 0; i < 512; i++) { uint32_t w[2] = { rnd(), rnd() }; CHECK(jit_tpl_hash_head(w) != 0); }

    /* a made-up routine's numbers, the same as tools/code_hash.py --check has */
    static const uint32_t made_up[4] = { 0xE2800001u, 0xE2811002u, 0x12345678u, 0xE12FFF1Eu }, known[4] = { 0xEA9A99C2u, 0xDBF0D4E8u, 0xFF578420u, 0x4819307Fu };
    uint32_t got[4];
    CHECK_EQ_U32(jit_tpl_hash_head(made_up), 0x13D1D294u);
    jit_tpl_hash128(made_up, 4, 1u << 2, TPL_DIS_NONE, got);
    CHECK_MEM(got, known, sizeof known);

    /* jit_tpl_hash128: 40-word buffer with any_lo, any_hi, and dis_pos */
    uint32_t buf[40], base[4], dig[4];
    for (uint32_t i = 0; i < 40; i++) buf[i] = 0xE0000000u ^ (i * 0x01010101u) ^ rnd();
    uint64_t any = (1ull << 5) | (1ull << 17) | (1ull << 32) | (1ull << 33) | (1ull << 38);
    uint32_t dis = 11;
    jit_tpl_hash128(buf, 40, any, dis, base);
    CHECK((base[0] | base[1] | base[2] | base[3]) != 0);
    jit_tpl_hash128(buf, 40, any, dis, dig);
    CHECK(memcmp(base, dig, sizeof base) == 0);

    uint32_t bit_tests = 0, bit_diff = 0, wild_same = 0;
    for (uint32_t i = 0; i < 40; i++) {
        int skip = (((any >> i) & 1ull) != 0) || i == dis;
        if (skip) {
            uint32_t saved = buf[i];
            buf[i] ^= 0xA55A5AA5u;
            jit_tpl_hash128(buf, 40, any, dis, dig);
            wild_same += memcmp(base, dig, sizeof base) == 0;
            buf[i] = saved;
        } else {
            for (uint32_t b = 0; b < 32; b++) {
                buf[i] ^= 1u << b;
                jit_tpl_hash128(buf, 40, any, dis, dig);
                bit_diff += memcmp(base, dig, sizeof base) != 0;
                bit_tests++;
                buf[i] ^= 1u << b;
            }
        }
    }
    CHECK_EQ_U32(wild_same, 6);
    CHECK_EQ_U32(bit_diff, bit_tests);

    /* Position swap sensitivity */
    uint32_t t = buf[2]; buf[2] = buf[3]; buf[3] = t;
    jit_tpl_hash128(buf, 40, any, dis, dig);
    CHECK(memcmp(base, dig, sizeof base) != 0);
    t = buf[2]; buf[2] = buf[3]; buf[3] = t;

    /* Length sensitivity (even if trailing word is a wildcard) */
    jit_tpl_hash128(buf, 39, any, dis, dig);
    CHECK(memcmp(base, dig, sizeof base) != 0);
    printf("  hash_engine: %u single-bit flips all distinct, %u wildcards invariant, swap & length sensitive\n",
           bit_tests, wild_same);
}

/* ---- 3. Build & register clean-room synthetic templates ---- */
static void build_syn_templates(void)
{
    for (int k = 0; k < S_N; k++) {
        const syn_spec_t *sp = &specs[k];
        uint32_t gwords = (uint32_t) (sp->g_end - sp->g_src);
        uint32_t nhost = (uint32_t) (sp->h_end - sp->h_src);
        CHECK_EQ_U32(gwords, sp->nwatch);
        CHECK(nhost > 0);
        memcpy(syn_guest[k], sp->g_src, 4u * gwords);
        if (k == S_GUARD) {
            syn_guest[k][2] = enc_bl(sp->addr + 8u, CALLE);
            syn_guest[k][5] = enc_bl(sp->addr + 20u, TAIL);
        }
        /* First word must pass the bloom filter in jit_emit.c */
        CHECK_EQ_U32((JIT_TPL_HASH >> (syn_guest[k][0] * JIT_TPL_MUL >> 27)) & 1u, 1u);

        jit_tpl_t *t = calloc(1, sizeof *t + 4u * nhost);
        CHECK(t != NULL);
        t->nguest = sp->nguest;
        t->nwatch = sp->nwatch;
        t->nhost = (uint16_t) nhost;
        t->bit = sp->bit;
        t->flags = sp->flags;
        t->dis_pos = sp->dis_pos;
        t->any_lo = (uint32_t) sp->any_mask;
        t->any_hi = (uint32_t) (sp->any_mask >> 32);
        uint32_t dig[4];
        jit_tpl_hash128(syn_guest[k], sp->nguest, sp->any_mask, sp->dis_pos, dig);
        t->h0 = dig[0]; t->h1 = dig[1]; t->h2 = dig[2]; t->h3 = dig[3];
        memcpy(t->host, sp->h_src, 4u * nhost);
        syn_tpls[k] = t;
        syn_extra[k].head_hash = jit_tpl_hash_head(syn_guest[k]);
        syn_extra[k].tpl = t;
    }
    syn_extra[S_N].head_hash = 0;
    syn_extra[S_N].tpl = NULL;
}

static void put_syn(int k)
{
    for (uint32_t i = 0; i < specs[k].nwatch; i++) wr(specs[k].addr + 4u * i, syn_guest[k][i]);
}
static void put_all(void)
{
    for (int k = 0; k < S_N; k++) put_syn(k);
    /* syn_tail: add r0, r0, #0x20; bx lr */
    wr(TAIL, 0xE2800020u); wr(TAIL + 4u, BXLR);
    /* Y9: mcr p15, 0, r0, c9, c1, 0; bx lr; Y9+0x100: nop; bx lr; Y9+0x200: str r1, [r2]; bx lr */
    wr(Y9, 0xEE090F11u); wr(Y9 + 4u, BXLR);
    wr(Y9 + 0x100u, NOPR9); wr(Y9 + 0x104u, BXLR);
    wr(Y9 + 0x200u, 0xE5821000u); wr(Y9 + 0x204u, BXLR);
}

/* ---- Three-core runner ---- */
typedef struct {
    int k;
    blk_test_cpu_t cpu;
    uint32_t ime, ie, irf;
    uint32_t stk[16];
} case_t;
typedef struct {
    blk_test_cpu_t cpu;
    uint32_t cyc, steps, irq, g, ev;
    uint64_t irqs;
    uint32_t stk[16];
} out_t;
static int links = 1;

static void prepare(void *c, const case_t *q)
{
    for (uint32_t i = 0; i < 16; i++) blk_test_write(c, 0, STK - 32u + 4u * i, 4, q->stk[i]);
    blk_test_irq_regs(c, 0, q->ime, q->ie, q->irf);
    blk_test_set(c, 0, &q->cpu);
}
static void step_core(void *c, out_t *o)
{
    uint32_t e = blk_test_events(c), g, off = o->cyc, h;
    o->cyc += blk_test_step(c, 0);
    o->steps++;
    h = blk_test_next_event(c, &g);
    if (blk_test_events(c) != e) { o->irq = off + h; o->ev++; }
    if (g) o->g = off + g;
    blk_test_get(c, 0, &o->cpu);
}
static void collect(void *c, out_t *o)
{
    o->irqs = blk_test_irq_get(c, 0);
    for (uint32_t i = 0; i < 16; i++) o->stk[i] = blk_test_read(c, 0, STK - 32u + 4u * i, 4);
}
static void drain(void *c)
{
    uint32_t junk[3 * 64];
    blk_test_irq_regs(c, 0, 0, 0, 0);
    blk_test_advance(c, 256);
    blk_test_stores(c, junk, 64);
}
static int run_once(void *c, int sdk, const case_t *q, uint32_t dl, out_t *o)
{
    int keep = nds_jit_sdk;
    nds_jit_sdk = sdk;
    memset(o, 0, sizeof *o);
    prepare(c, q);
    do {
        jit_test_dl = o->cyc < dl ? dl - o->cyc : 0;
        step_core(c, o);
    } while ((!jit_test_hit || (int32_t) (dl - o->cyc) > 0) && o->cpu.r[15] != RET && o->steps < 80u);
    jit_test_dl = 0x40000000u;
    nds_jit_sdk = keep;
    collect(c, o);
    drain(c);
    return o->steps == 1;
}
static int same_cpu(const blk_test_cpu_t *a, const blk_test_cpu_t *b)
{
    return !memcmp(a->r, b->r, sizeof a->r) && a->cpsr == b->cpsr &&
           a->pipe[0] == b->pipe[0] && a->pipe[1] == b->pipe[1];
}
static int run3(const case_t *q, uint32_t dl, out_t *b, out_t *c)
{
    out_t a;
    for (int t = 0; t < 8; t++) {
        int one = run_once(B, JSDK_ALL, q, dl, b);
        one &= run_once(C, 0, q, dl, c);
        if (one || !links) break;
    }
    memset(&a, 0, sizeof a);
    prepare(A, q);
    while (a.cyc < b->cyc && a.steps < 4000u) step_core(A, &a);
    collect(A, &a);
    drain(A);

    int bc = same_cpu(&b->cpu, &c->cpu) && b->cyc == c->cyc && b->irqs == c->irqs &&
             !memcmp(b->stk, c->stk, sizeof b->stk);
    if (links && b->steps == 1 && c->steps == 1) bc &= b->g == c->g && b->irq == c->irq && b->ev == c->ev;
    int ab = a.cyc == b->cyc && same_cpu(&a.cpu, &b->cpu) && a.irqs == b->irqs &&
             !memcmp(a.stk, b->stk, sizeof a.stk);
    if (bc && ab) return 1;
    printf("    differ (%s): %s dl=%u cyc A=%u B=%u C=%u steps B=%u C=%u pc %08x %08x %08x cpsr %08x %08x %08x "
           "r0 %08x %08x %08x r1 %08x %08x %08x r2 %08x %08x %08x r3 %08x %08x %08x g %u %u irq %u %u\n",
           bc ? "NooDS" : ab ? "JIT" : "both", specs[q->k].name, dl, a.cyc, b->cyc, c->cyc, b->steps, c->steps,
           a.cpu.r[15], b->cpu.r[15], c->cpu.r[15], a.cpu.cpsr, b->cpu.cpsr, c->cpu.cpsr,
           a.cpu.r[0], b->cpu.r[0], c->cpu.r[0], a.cpu.r[1], b->cpu.r[1], c->cpu.r[1],
           a.cpu.r[2], b->cpu.r[2], c->cpu.r[2], a.cpu.r[3], b->cpu.r[3], c->cpu.r[3], b->g, c->g, b->irq, c->irq);
    return 0;
}

static void make_case(int k, case_t *q, int fast)
{
    memset(q, 0, sizeof *q);
    q->k = k;
    for (int i = 0; i < 13; i++) q->cpu.r[i] = rnd();
    q->cpu.cpsr = 0x1Fu | (fast ? 0u : (rnd() & 0xF8000080u));
    q->cpu.r[13] = STK;
    q->cpu.r[14] = RET;
    q->cpu.r[15] = specs[k].addr;
    for (int i = 0; i < 16; i++) q->stk[i] = rnd();
    q->ime = fast ? 1u : one_of(2);
    q->ie  = fast ? 0x00000005u : (rnd() & 0x001F00FFu);
    q->irf = fast ? 0u : (one_of(2) ? 0x00000004u : 0u);
    switch (k) {
    case S_CALLEE:
        q->cpu.r[0] = rnd();
        break;
    case S_WIDE:
        q->cpu.r[0] = (fast || one_of(3)) ? 0x42u : (rnd() & 0xFFu);
        break;
    case S_LOOP:
        q->cpu.r[0] = fast ? 8u : one_of(20);
        break;
    case S_GUARD:
        q->cpu.r[0] = rnd();
        if (!fast && !one_of(8)) q->cpu.r[13] = STK + 2u; /* unaligned stack -> decline */
        break;
    case S_IOX:
        q->cpu.r[0] = fast ? 0x00000003u : (rnd() & 0x000F007Fu);
        break;
    }
}

static int is_tpl(int k)
{
    uint32_t m, d;
    return blk_test_jit_sdk(B, 0, specs[k].addr, &m, &d);
}
static void remake(int k)
{
    wr(specs[k].addr, NOPR9);
    wr(specs[k].addr, syn_guest[k][0]);
}

/* ---- 4. Randomized execution & cycle-by-cycle deadline tests ---- */
static void cases(void)
{
    static case_t q;
    static out_t b, c;
    uint32_t total = 0;
    for (int k = 0; k < S_N; k++) {
        uint32_t bad = 0, n = 0, not = 0, made, dropped;
        for (int i = 0; i < 24; i++) {
            make_case(k, &q, i < 4);
            links = 1;
            bad += !run3(&q, 0x4000u, &b, &c); n++;
            not += blk_test_jit_sdk(B, 0, specs[k].addr, &made, &dropped) != 1 ||
                   blk_test_jit_sdk(C, 0, specs[k].addr, &made, &dropped) == 1;
            uint32_t end = b.cyc;
            for (uint32_t d = 1; d < end + 2; d += (end > 40 ? 3 : 1), n++)
                bad += !run3(&q, d, &b, &c);
        }
        CHECK_EQ_U32(bad, 0);
        CHECK_EQ_U32(not, 0);
        CHECK(syn_emits[k] > 0);
        total += n;
        printf("  %-14s %4u runs, differ %u, not template %u, emits %u\n", specs[k].name, n, bad, not, syn_emits[k]);
    }
    printf("  cases total: %u runs\n", total);
}

/* ---- 5. Wildcard invariance, single-bit mismatch rejection, SMC watch invalidation ---- */
static void words_and_wildcards(void)
{
    static case_t q;
    static out_t b, c;
    uint32_t bad = 0, miss = 0, kept = 0, back = 0, wild_ok = 0, n = 0;

    /* Wildcard slots (any_lo bits 5, 17 and any_hi bit 34 in syn_wide): arbitrary values still match */
    static const uint32_t wpos[3] = { 5, 17, 34 };
    make_case(S_WIDE, &q, 1);
    for (int p = 0; p < 3; p++) {
        uint32_t idx = wpos[p];
        wr(specs[S_WIDE].addr + 4u * idx, 0xDEAD0000u | rnd());
        remake(S_WIDE);
        bad += !run3(&q, 0x4000u, &b, &c);
        wild_ok += is_tpl(S_WIDE) == 1;
        wr(specs[S_WIDE].addr + 4u * idx, syn_guest[S_WIDE][idx]);
    }
    remake(S_WIDE);
    CHECK_EQ_U32(wild_ok, 3);
    CHECK_EQ_U32(bad, 0);

    /* Every word of every template: SMC after match drops it; non-wildcard word changed before match rejects it */
    for (int k = 0; k < S_N; k++) {
        const syn_spec_t *sp = &specs[k];
        put_all();
        make_case(k, &q, 1);
        for (uint32_t i = 0; i < sp->nwatch; i++) {
            uint32_t orig = syn_guest[k][i];
            int is_wild = i >= sp->nguest || (((sp->any_mask >> i) & 1ull) != 0);
            uint32_t nw = orig == BXLR ? MOVPC : (orig == NOPR9 ? 0xE1A08008u : NOPR9);
            if (i >= sp->nguest && i >= 38) nw = orig ^ 0x00000001u; /* literal / sentinel */

            bad += !run3(&q, 0x4000u, &b, &c);
            back += is_tpl(k) != 1;

            /* Rewrite AFTER match (alternate host write and guest STR!) */
            if (i & 1u) {
                wr(sp->addr + 4u * i, nw);
            } else {
                blk_test_cpu_t s, r;
                memset(&s, 0, sizeof s);
                s.cpsr = 0x1Fu; s.r[1] = nw; s.r[2] = sp->addr + 4u * i; s.r[14] = RET; s.r[15] = Y9 + 0x200u;
                for (int u = 0; u < 3; u++) { blk_test_set(cs[u], 0, &s); blk_test_step(cs[u], 0); blk_test_get(cs[u], 0, &r); drain(cs[u]); }
            }
            kept += is_tpl(k) == 1;

            /* Non-wildcard word (and dis_pos) changed BEFORE match must NOT match */
            if (!is_wild) {
                bad += !run3(&q, 60u, &b, &c);
                miss += is_tpl(k) == 1;
            }
            wr(sp->addr + 4u * i, orig);
            remake(k);
            n++;
        }
        bad += !run3(&q, 0x4000u, &b, &c);
        back += is_tpl(k) != 1;
    }
    CHECK_EQ_U32(bad, 0);
    CHECK_EQ_U32(miss, 0);
    CHECK_EQ_U32(kept, 0);
    CHECK_EQ_U32(back, 0);
    printf("  words & wildcards: %u wildcards invariant, %u watched words tested, kept %u, false match %u, not back %u, differ %u\n",
           wild_ok, n, kept, miss, back, bad);
}

/* ---- 6. dis_pos + tpl_callee + jit_tpl_guard ---- */
static void mcr_dtcm(uint32_t v)
{
    blk_test_cpu_t s, r;
    jit_test_dl = 1;
    for (int i = 0; i < 2; i++) {
        memset(&s, 0, sizeof s);
        s.cpsr = 0x1Fu; s.r[0] = v; s.r[14] = RET; s.r[15] = Y9 + 0x100u * (uint32_t) i;
        for (int k = 0; k < 3; k++) { blk_test_set(cs[k], 0, &s); blk_test_step(cs[k], 0); blk_test_get(cs[k], 0, &r); drain(cs[k]); }
    }
    jit_test_dl = 0x40000000u;
    uint32_t base, rl, wl;
    blk_test_tlb_window(B, &base, &rl, &wl);
    CHECK_EQ_U32(base, v & 0xFFFFF000u);
}

static void callee_and_guard(void)
{
    static case_t q;
    static out_t b, c;
    uint32_t nw = specs[S_CALLEE].nwatch, bad = 0, miss = 0, gone = 0;
    uint32_t base = 0, rl = 0, wl = 0;
    blk_test_tlb_window(B, &base, &rl, &wl);
    put_all();
    make_case(S_GUARD, &q, 1);

    for (uint32_t t = 0; t < nw + 5; t++) {
        bad += !run3(&q, 0x4000u, &b, &c);
        gone += is_tpl(S_GUARD) != 1;
        if (t < nw) {
            uint32_t orig = syn_guest[S_CALLEE][t];
            wr(CALLE + 4u * t, orig == BXLR ? MOVPC : NOPR9);
        } else if (t == nw) {
            /* Callee flushed / never decoded yet -> guard declines safely */
            blk_test_jit_flush(B, 0);
            wr(CALLE, NOPR9); wr(CALLE, syn_guest[S_CALLEE][0]);
        } else if (t == nw + 1) {
            /* DTCM moved over callee page -> epoch bump triggers guard */
            mcr_dtcm((CALLE & ~0x3FFFu) | 0x0Au);
        } else {
            /* Unrelated code write bumps nds_memo_gen -> guard re-verifies callee intact */
            wr(TAIL + 0x100u, rnd());
        }
        if (t != nw + 1) bad += !run3(&q, 0x4000u, &b, &c);
        if (t < nw) {
            /* Changed BEFORE match: tpl_callee(..., 0) must reject */
            remake(S_GUARD);
            bad += !run3(&q, 0x4000u, &b, &c);
            miss += is_tpl(S_GUARD) == 1;
            put_all();
            remake(S_GUARD);
        }
        if (t == nw + 1) mcr_dtcm(base | 0x0Au);
        bad += !run3(&q, 0x4000u, &b, &c);
    }
    CHECK_EQ_U32(bad, 0);
    CHECK_EQ_U32(miss, 0);
    CHECK_EQ_U32(gone, 0);
    printf("  callee & guard: %u scenarios, differ %u, false match %u, lost %u\n", nw + 5, bad, miss, gone);
}

/* ---- 7. Devices, DTCM overlays, page boundary, sdkleaf bitmask ---- */
static void devices_and_edges(void)
{
    static case_t q;
    static out_t b, c;
    uint32_t bad = 0, base = 0, rl = 0, wl = 0, live_dev = 0, keep_nondev = 0;
    put_all();
    blk_test_tlb_window(B, &base, &rl, &wl);

    /* Direct I/O path off -> templates decline cleanly */
    for (int k = 0; k < S_N; k++) {
        make_case(k, &q, 1);
        bad += !run3(&q, 0x4000u, &b, &c);
        blk_test_jit_iod(B, 1); blk_test_jit_iod(C, 1);
        bad += !run3(&q, 0x4000u, &b, &c);
        blk_test_jit_iod(B, 0); blk_test_jit_iod(C, 0);
        bad += !run3(&q, 0x4000u, &b, &c);
    }

    /* DTCM over I/O page (0x04000000) and over OAM (0x07000000) drops TF_DEV templates */
    for (int t = 0; t < 2; t++) {
        for (int k = 0; k < S_N; k++) {
            remake(k); make_case(k, &q, 1);
            bad += !run3(&q, 0x4000u, &b, &c);
            CHECK_EQ_U32((uint32_t) is_tpl(k), 1);
        }
        mcr_dtcm((t ? OAM : 0x04000000u) | 0x0Au);
        for (int k = 0; k < S_N; k++) {
            if (specs[k].flags & TF_DEV) live_dev += is_tpl(k) == 1;
            else keep_nondev += is_tpl(k) == 1;
        }
        mcr_dtcm(base | 0x0Au);
        for (int k = 0; k < S_N; k++) { remake(k); make_case(k, &q, 1); bad += !run3(&q, 0x4000u, &b, &c); }
    }
    CHECK_EQ_U32(live_dev, 0);
    CHECK_EQ_U32(keep_nondev, 6); /* 3 non-TF_DEV templates x 2 DTCM tests */

    /* Page boundary crossing: syn_callee placed at 0x...FF8 crosses 4 KB page -> rejected */
    uint32_t x_cross = X0 + 0x5FF8u;
    for (uint32_t i = 0; i < specs[S_CALLEE].nwatch; i++) wr(x_cross + 4u * i, syn_guest[S_CALLEE][i]);
    make_case(S_CALLEE, &q, 1);
    q.cpu.r[15] = x_cross;
    bad += !run3(&q, 0x4000u, &b, &c);
    uint32_t m, d;
    CHECK_EQ_U32((uint32_t) blk_test_jit_sdk(B, 0, x_cross, &m, &d), 0);

    /* sdkleaf bitmask gating: clearing syn_callee's JSDK_CPSR bit prevents matching it */
    remake(S_CALLEE);
    make_case(S_CALLEE, &q, 1);
    run_once(B, JSDK_ALL & ~(int) JSDK_CPSR, &q, 0x4000u, &b);
    CHECK_EQ_U32((uint32_t) is_tpl(S_CALLEE), 0);
    remake(S_CALLEE);
    bad += !run3(&q, 0x4000u, &b, &c);
    CHECK_EQ_U32((uint32_t) is_tpl(S_CALLEE), 1);

    CHECK_EQ_U32(bad, 0);
    printf("  devices & edges: differ %u, TF_DEV left alive under DTCM %u, non-TF_DEV kept %u, page-cross & bitmask ok\n",
           bad, live_dev, keep_nondev);
}

void suite_run(void)
{
    index_table_checks();
    hash_engine_checks();
    build_syn_templates();

    CHECK(rom_flat_open(RW) == 0);
    A = blk_test_open(0);
    nds_cpu_slices = 1; nds_cpu_jit = 1; nds_jit_max_recs = 0; nds_jit_link = 1; nds_jit_lookaside = 1;
    B = blk_test_open(1);
    C = blk_test_open(1);
    CHECK(A && B && C);
    if (!A || !B || !C) return;
    cs[0] = A; cs[1] = B; cs[2] = C;
    for (int k = 0; k < 3; k++) {
        blk_test_irq_regs(cs[k], 0, 0, 0, 0);
        blk_test_irq_regs(cs[k], 1, 0, 0, 0);
        if (k) blk_test_jit_iod(cs[k], 0);
    }
    put_all();
    cases();
    words_and_wildcards();
    callee_and_guard();
    devices_and_edges();

    for (int k = 0; k < 3; k++) blk_test_close(cs[k]);
    for (int k = 0; k < S_N; k++) free(syn_tpls[k]);
    rom_flat_close();
}
