/* Written for NDSpire (#115) from src/core/jit/jit_tpl.h, src/common/code_hash.h, and NDSpire's jit_tpl suite.
 * jit_tpl_sdk (EXP-0117; make test-games). Every NitroSDK routine that the JIT does whole (the templates of
 * src/core/jit/jit_tpl_arm.S), on three cores: NooDS's interpreter (A, an instruction a step), the JIT with the templates (B)
 * and the JIT without them (C, sdkleaf=0).
 *   The routines' words are not in this repository (#115). They are looked for by the templates' own hashes in the memory of
 * your games, a second after each was started, and are kept in this program's memory only.
 *   The routines lie in guest memory with what they call around them; their blocks are linked, so one run goes from the call to
 * the return.
 *   cases: random arguments, registers, flags, IME / IE / IF, I, GXSTAT's mode, words in the FIFO's batch or stage, DMA
 *     control words that start a transfer or do not, tables and queues in fast memory or not; each stopped after every
 *     number of cycles from 1 to past the end. B stops where C does, with the same registers of every mode, memory (the stack
 *     below sp too), OAM and its change counts, DMA registers, IME / IE / IF, GXSTAT, Core::globalCycles and events; and A,
 *     run for as many cycles, agrees. For each routine some runs must have gone through its template (fewer block entries
 *     than C's with the links off).
 *     The sends also across the end of main RAM, and with the engine halted for its swap and the FIFO within a few words of
 *     stopping the CPU.
 *   words: each compared word changed: no template, and the code runs as NooDS does; each watched word rewritten after the
 *     match: the template goes, and comes back with the word (once the block is made again).
 *   callee: MI_DmaSetParams holds OS_DisableInterrupts's code: the callee rewritten before and after the match, never run
 *     before, moved away by a map.
 *   devices: the direct I/O path off, the DTCM over the I/O page or over OAM.
 * The first-word filter (jit_int.h JIT_TPL_*) passes every word of the table. */
#include <stdio.h>
#include <string.h>
#include "check.h"
#include "rom_flat.h"
#include "fe_api.h"
#include "bi_api.h"
#include "cpu_select.h"
#include "../jit/jit.h"
#include "../jit/jit_int.h"
#include "../jit/jit_tpl.h"
#include "../../common/code_hash.h"
#include "devices.h"

int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }
extern int nds_gx_fast;
extern uint32_t jit_test_dl, jit_test_hit;
extern const uint32_t jit_tpl_index[];
uint32_t jit_tpl_test_open(void *core, int how, uint32_t words);
void jit_tpl_test_dev(void *core, uint32_t *out, int back);   /* jit_tpl_dev.cpp: OAM's counts, the FIFO, the events */

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"
#define X0   0x02310000u      /* the routines, a page each */
#define DISI 0x0233E000u      /* OS_DisableInterrupts, OS_RestoreInterrupts: pages of their own */
#define RESI 0x0233F000u
#define HND  0x0233D000u      /* an interrupt's handler */
#define RET  0x0233C000u      /* the caller (never run) */
#define Y9   0x02335000u      /* the mcr that moves the DTCM: under no map that it makes */
#define STK  0x02341000u      /* the stack */
#define TAB  0x02342000u      /* OS's interrupt table, the thread queue, the reschedule flag */
#define QUE  0x02342100u
#define RSC  0x02342110u
#define DAT  0x02343F80u      /* source words, across a 16 KB page's end (0x02344000) */
#define TOP  0x023FFF80u      /* the same words across the end of main RAM: they go on in its mirror's first page */
#define DST  0x02348000u      /* where DMAs write */
#define OAM  0x07000000u
#define NOPR9 0xE1A09009u
#define BXLR  0xE12FFF1Eu
#define MOVPC 0xE1A0F00Eu
static void *A, *B, *C, *cs[3];
static uint32_t rnd_s = 0x1F123BB5u;
static uint32_t rnd(void) { rnd_s ^= rnd_s << 13; rnd_s ^= rnd_s >> 17; rnd_s ^= rnd_s << 5; return rnd_s; }
static uint32_t one_of(uint32_t n) { return rnd() % n; }
static void wr(uint32_t a, uint32_t v) { for (int k = 0; k < 3; k++) blk_test_write(cs[k], 0, a, 4, v); }

/* ---- the routines: a game's own words, the ones a template does not compare filled in ---- */
enum { K_IE_OR_A, K_IE_ANDN_A, K_IE_SET_A, K_IF_ACK_A, K_IE_OR_B, K_IE_SET_B, K_IF_ACK_B, K_IE_ANDN_B, K_DIS, K_RES, K_DMA_A,
       K_COPY, K_SETIRQ, K_GETIRQ, K_IRQ_A, K_IRQEND_A, K_SEND, K_N };
#define TPLS(X) X(ie_or_a, "OS_EnableIrqMask A", JSDK_IRQ) X(ie_andn_a, "OS_DisableIrqMask A", JSDK_IRQ) \
    X(ie_set_a, "OS_SetIrqMask A", JSDK_IRQ) X(if_ack_a, "OS_ResetRequestIrqMask A", JSDK_IRQ) \
    X(ie_or_b, "OS_EnableIrqMask B", JSDK_IRQ) X(ie_set_b, "OS_SetIrqMask B", JSDK_IRQ) \
    X(if_ack_b, "OS_ResetRequestIrqMask B", JSDK_IRQ) X(ie_andn_b, "OS_DisableIrqMask B", JSDK_IRQ) \
    X(cpsr_dis, "OS_DisableInterrupts", JSDK_CPSR) X(cpsr_res, "OS_RestoreInterrupts", JSDK_CPSR) \
    X(dma_a, "MI_DmaSetParams", JSDK_DMA) X(copy16, "MIi_CpuCopy16", JSDK_COPY) X(setirq, "OS_SetIrqFunction", JSDK_IRQFN) \
    X(getirq, "OS_GetIrqFunction", JSDK_IRQFN) X(irq_a, "OS_IrqHandler", JSDK_IRQH) X(irqend_a, "its return", JSDK_IRQH) \
    X(gxsend, "MIi_CpuSend32", JSDK_GXSEND)
#define DECL(sym, name, bit) extern const uint32_t jit_tplw_##sym[];
#define ROW_(sym, name, bit) { name, jit_tplw_##sym, bit },
TPLS(DECL)
typedef struct { const char *name; const uint32_t *entry; int bit; } kind_t;
static const kind_t kind[K_N] = { TPLS(ROW_) };   /* (in the order of the enum) */
typedef struct { uint32_t x, n, nmatch, w[96], any[96]; } code_t;   /* any: 1 = not compared */
static code_t code[K_N];
static const jit_tpl_t *entry_of(int k) { return (const jit_tpl_t *) (const void *) kind[k].entry; }
static int is_any(const jit_tpl_t *t, uint32_t i) { return i >= t->nguest || (i < 32 ? t->any_lo >> i & 1u : i < 64 ? t->any_hi >> (i - 32) & 1u : 0); }

/* the words of the routines in a game: found[k] = 1 and sdk[k] once a routine's hash was met */
static uint32_t sdk[K_N][96], found[K_N];
static uint32_t look(uint32_t from, uint32_t to)
{
    uint32_t first[K_N], n = 0;
    for (int k = 0; k < K_N; k++)
        for (const uint32_t *p = jit_tpl_index; p[0]; p += 2)
            if (jit_tpl_index + (int32_t) p[1] / 4 == kind[k].entry) first[k] = p[0];
    for (uint32_t a = from; a + 96 * 4 <= to; a += 4) {
        uint32_t w = noods_dbg_read(0, a, 4, 1), fh, g[96];   /* (g[0], g[1] first: the table goes by both) */
        if (!(JIT_TPL_HASH >> (w * JIT_TPL_MUL >> 27) & 1u)) continue;   /* (the emitter's own test of a first word) */
        g[0] = w;
        g[1] = noods_dbg_read(0, a + 4, 4, 1);
        fh = code_hash_head(g);
        for (int k = 0; k < K_N; k++) {
            const jit_tpl_t *t = entry_of(k);
            uint32_t h[4];
            if (found[k] || first[k] != fh) continue;
            for (uint32_t i = 0; i < t->nguest; i++) g[i] = noods_dbg_read(0, a + 4 * i, 4, 1);
            code_hash128(g, t->nguest, (uint64_t) t->any_hi << 32 | t->any_lo, t->dis_pos, h);
            if (h[0] != t->h0 || h[1] != t->h1 || h[2] != t->h2 || h[3] != t->h3) continue;
            for (uint32_t i = 0; i < 96; i++) sdk[k][i] = noods_dbg_read(0, a + 4 * i, 4, 1);
            found[k] = 1;
            n++;
        }
    }
    return n;
}
static void from_games(void)
{
    static const char *const games[] = { "platinum.nds", "nsmb.nds", "mkds.nds" };
    uint32_t have = 0;
    for (int i = 0; i < 3 && have < K_N; i++) {
        char path[512];
        snprintf(path, sizeof path, "%s%s", NDSPIRE_GAMES_DIR, games[i]);
        if (rom_flat_open(path)) { printf("  no %s\n", games[i]); continue; }
        nds_options_t opt = { FE_API_VERSION, NDS_OPT_ROM_STREAM, 2048, 0 };
        CHECK(nds_core_open(&opt) == 0);
        CHECK_EQ_U32(nds_core_run(60), 60);
        uint32_t n = look(0x02000000u, 0x02400000u) + look(0x01FF8000u, 0x02000000u);
        have += n;
        nds_core_close();
        rom_flat_close();
        printf("  %s: %u of the %u routines (%u so far)\n", games[i], n, (uint32_t) K_N, have);
    }
    for (int k = 0; k < K_N; k++) if (!found[k]) printf("    in none of the games: %s\n", kind[k].name);
    CHECK_EQ_U32(have, K_N);
}
static uint32_t bl(uint32_t from, uint32_t to) { return 0xEB000000u | ((to - from - 8) >> 2 & 0xFFFFFFu); }
static void put(int k) { for (uint32_t i = 0; i < code[k].n; i++) wr(code[k].x + 4 * i, code[k].w[i]); }
static void put_all(void)   /* (again after a changed routine has run: it may have stored anywhere) */
{
    for (int k = 0; k < K_N; k++) put(k);
    wr(Y9, 0xEE090F11u); wr(Y9 + 4, BXLR); wr(Y9 + 0x100u, NOPR9); wr(Y9 + 0x104u, BXLR);   /* mcr p15, 0, r0, c9, c1, 0 */
    wr(HND, 0xE2855001u); wr(HND + 4, BXLR);                       /* add r5, r5, #1 */
}
static void lay_out(void)
{
    for (int k = 0; k < K_N; k++) {
        code_t *c = &code[k];
        const jit_tpl_t *t = entry_of(k);
        CHECK_EQ_U32(t->bit, kind[k].bit);
        c->x = k == K_DIS ? DISI : k == K_RES ? RESI : X0 + 0x1000u * (uint32_t) k;
        if (k >= K_IRQ_A && k <= K_IRQEND_A) c->x = 0x01FF8000u + 0x1000u * (uint32_t) (k - K_IRQ_A);   /* (in the ITCM, as the SDK's) */
        c->nmatch = t->nguest;
        c->n = t->nwatch;
        for (uint32_t i = 0; i < c->n; i++) {
            c->any[i] = is_any(t, i);
            c->w[i] = i == t->dis_pos ? bl(c->x + 4 * i, DISI) : c->any[i] ? NOPR9 : sdk[k][i];
        }
        switch (k) {
        case K_DMA_A: c->w[14] = bl(c->x + 56, RESI); c->w[15] = sdk[k][15]; c->n = 16; c->any[15] = 1; break;
        case K_SETIRQ: c->w[32] = TAB; c->w[33] = TAB + 0x200u; break;
        case K_GETIRQ: c->w[33] = TAB; c->w[34] = TAB + 0x200u; break;
        case K_IRQ_A: c->w[c->n - 2] = TAB; c->w[c->n - 1] = 0x01FF9000u; break;
        case K_IRQEND_A:
            c->w[c->nmatch] = c->w[c->nmatch + 1] = 0xE49DF004u;   /* (past the test of the reschedule flag: back as well) */
            c->w[c->n - 2] = QUE; c->w[c->n - 1] = RSC;
            break;
        }
    }
    put_all();
}

/* ---- one run ---- */
#define MAXSTEPS (links ? 40u : 400u)
typedef struct {
    int k;
    blk_test_cpu_t cpu;
    uint32_t end;             /* where the routine comes back to */
    uint32_t ime, ie, irf, gxstat, words, pend, full, due, oam[8], stk[32], tab[32], que, rsc;
} case_t;
typedef struct {
    blk_test_cpu_t cpu;
    uint32_t cyc, steps, irq, g, ev, hit;
    uint64_t irqs;
    uint32_t dev[8], stk[32], tab[32], oam[8], dma[12], que[21];
} out_t;
static int links = 1, stage;
static uint32_t opened[4], swaps, filled;

static void prepare(void *c, const case_t *q)
{
    for (uint32_t i = 0; i < 4; i++) blk_test_write(c, 0, 0x040000B8u + 12 * i, 4, 0);   /* (a DMA that waits for its start) */
    blk_test_write(c, 0, 0x04000600u, 4, q->gxstat);
    if (q->full) {                                                /* (the engine waits for its swap, this many commands behind it) */
        blk_test_write(c, 0, 0x04000440u + 0x100u, 4, 0);
        blk_test_advance(c, 4096);
        for (uint32_t i = 0; i < q->full; i++) blk_test_write(c, 0, 0x04000454u, 4, 0);   /* MTX_IDENTITY */
        filled += (blk_test_read(c, 0, 0x04000600u, 4) >> 16 & 0x1FFu) >= 250;
    }
    for (uint32_t i = 0; c != A && i < q->words; i++) blk_test_write(c, 0, 0x04000400u, 4, i & 1 ? 0x00000010u : i >> 1 & 3u);   /* MTX_MODE m */
    if (c != A && stage == 2) {                                   /* (the engine records; NOPs held) */
        blk_test_gxq(c, 63);
        opened[jit_tpl_test_open(c, 2, q->pend ? q->pend - 1 : 0)]++;
    }
    else if (c != A && q->pend) {                                 /* (the words held: NOPs) */
        memset(blk_test_gxq(c, (int) q->pend - 1), 0, 63 * 4);
        jit_tpl_test_open(c, 1, 0);
    }
    blk_test_g2d_due(c, 0);
    for (uint32_t i = 0; i < 8; i++) blk_test_write(c, 0, OAM + 0x3F0u + 4 * i, 4, q->oam[i]);
    for (uint32_t i = 0; i < 32; i++) blk_test_write(c, 0, STK - 64 + 4 * i, 4, q->stk[i]);
    if (q->k >= K_SETIRQ && q->k <= K_IRQEND_A) {
        for (uint32_t i = 0; i < 32; i++) blk_test_write(c, 0, TAB + 4 * i, 4, q->tab[i]);
        blk_test_write(c, 0, QUE, 4, q->que); blk_test_write(c, 0, RSC, 4, q->rsc);
    }
    if (c != A) blk_test_g2d_due(c, (int) q->due);
    blk_test_irq_regs(c, 0, q->ime, q->ie, q->irf);
    blk_test_set(c, 0, &q->cpu);
}
static void step(void *c, out_t *o)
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
    jit_tpl_test_dev(c, o->dev, 0);
    for (uint32_t i = 0; i < 32; i++) o->stk[i] = blk_test_read(c, 0, STK - 64 + 4 * i, 4);
    for (uint32_t i = 0; i < 32; i++) o->tab[i] = blk_test_read(c, 0, TAB + 4 * i, 4);
    for (uint32_t i = 0; i < 8; i++) o->oam[i] = blk_test_read(c, 0, OAM + 0x3F0u + 4 * i, 4);
    for (uint32_t i = 0; i < 12; i++) o->dma[i] = blk_test_read(c, 0, 0x040000B0u + 4 * i, 4);
    o->que[0] = blk_test_read(c, 0, QUE, 4); o->que[1] = blk_test_read(c, 0, RSC, 4);
    o->que[2] = blk_test_read(c, 0, 0x04000600u, 4);              /* (GXSTAT: settles the batch) */
    o->que[3] = blk_test_read(c, 0, 0x04000604u, 4);
    for (uint32_t i = 0; i < 16; i++) o->que[4 + i] = blk_test_read(c, 0, 0x04000640u + 4 * i, 4);   /* (the clip matrix: what the words did) */
}
static void drain(void *c)
{
    uint32_t junk[3 * 64];
    if (c != A && stage == 2) jit_tpl_test_open(c, 0, 0);
    jit_tpl_test_dev(c, junk, 1);
    blk_test_irq_regs(c, 0, 0, 0, 0);
    blk_test_advance(c, 4096);                                    /* (the transfers, the FIFO's commands) */
    for (int i = 0; i < 64 && jit_tpl_test_open(c, 3, 0); i++, swaps++) blk_test_advance(c, 4096);   /* (a swap halts the engine) */
    blk_test_stores(c, junk, 64);
}
/* the JIT until the check point at which dl cycles are used up, or the routine's end; with links the whole run is one step
 * once everything is translated and linked. (An exit that is not linked yet ends a step but no slice: on from there) */
static int run_once(void *c, int sdk, const case_t *q, uint32_t dl, out_t *o)
{
    int keep = nds_jit_sdk;
    nds_jit_sdk = sdk;
    memset(o, 0, sizeof *o);
    prepare(c, q);
    do {
        jit_test_dl = o->cyc < dl ? dl - o->cyc : 0;              /* (0: used up, the next check point ends it) */
        step(c, o);
    } while ((!jit_test_hit || (int32_t) (dl - o->cyc) > 0) && o->cpu.r[15] != q->end && o->steps < MAXSTEPS);
    jit_test_dl = 0x40000000u;
    nds_jit_sdk = keep;
    collect(c, o);
    drain(c);
    return o->steps == 1;
}
static void run_jit(const case_t *q, uint32_t dl, out_t *b, out_t *c)   /* (both as often: what adds up stays the same) */
{
    for (int t = 0; t < 12; t++) {
        int one = run_once(B, JSDK_ALL, q, dl, b);
        one &= run_once(C, 0, q, dl, c);
        if (one || !links) break;
    }
}
static void run_a(const case_t *q, uint32_t cyc, out_t *o)
{
    memset(o, 0, sizeof *o);
    prepare(A, q);
    while (o->cyc < cyc) step(A, o);
    collect(A, o);
    drain(A);
}
static int same_cpu(const blk_test_cpu_t *a, const blk_test_cpu_t *b)
{
    return !memcmp(a->r, b->r, sizeof a->r) && a->cpsr == b->cpsr && !memcmp(a->usr, b->usr, 13 * 4) && !memcmp(a->svc, b->svc, 8) &&
           !memcmp(a->irq, b->irq, 8) && !memcmp(a->spsr, b->spsr, sizeof a->spsr) && a->pipe[0] == b->pipe[0] && a->pipe[1] == b->pipe[1];
}
static uint32_t multi, endless;
static int changed;                                               /* (words(): the routine has a changed word) */
static int compare(const case_t *q, uint32_t dl, const out_t *a, const out_t *b, const out_t *c)
{
    /* (with a stage opened by hand its open flag is not compared: this engine, which records nothing, does not open an empty
     * one again as the game's does) */
    int bc = same_cpu(&b->cpu, &c->cpu) && b->cyc == c->cyc && b->irqs == c->irqs && !memcmp(b->dev, c->dev, 4 * 3) &&
             (!links || (b->dev[3] == c->dev[3] && (stage || b->dev[4] == c->dev[4]) && !memcmp(b->dev + 5, c->dev + 5, 12))) &&
             !memcmp(b->stk, c->stk, sizeof b->stk) && !memcmp(b->tab, c->tab, sizeof b->tab) && !memcmp(b->oam, c->oam, sizeof b->oam) &&
             !memcmp(b->dma, c->dma, sizeof b->dma) && !memcmp(b->que, c->que, sizeof b->que);
    if (links && b->steps == 1 && c->steps == 1) bc &= b->g == c->g && b->irq == c->irq && b->ev == c->ev;
    int ab = a->cyc == b->cyc && same_cpu(&a->cpu, &b->cpu) && !memcmp(a->stk, b->stk, sizeof a->stk) && !memcmp(a->tab, b->tab, sizeof a->tab) &&
             !memcmp(a->oam, b->oam, sizeof a->oam) && !memcmp(a->dma, b->dma, 4 * 12) && !memcmp(a->que, b->que, 8) &&
             !((a->irqs ^ b->irqs) & ~(uint64_t) (q->gxstat ? 0x200000u : 0u));   /* (A's FIFO has its own times: GXFIFO's request) */
    multi += links && (b->steps != 1 || c->steps != 1);
    /* (a changed word can make a loop for ever: both cut off by the step limit, each at a check point of its own) */
    if (changed && b->steps == MAXSTEPS && c->steps == MAXSTEPS && b->cyc != c->cyc) { endless++; return 1; }
    if (bc && ab) return 1;
    static uint32_t shown[K_N];
    if (shown[q->k]++ < 2) {
#define D(f) (memcmp(&b->f, &c->f, sizeof b->f) ? #f " " : "")
        printf("    differ (%s): %s, stop after %u: cycles %u %u %u, steps %u %u, pc %08x %08x %08x, cpsr %08x %08x %08x, irq %u %u %u, time %u %u, "
               "events %u %u; B/C: %s%s%s%s%s%s%s\n", bc ? "NooDS" : ab ? "JIT" : "both", kind[q->k].name, dl, a->cyc, b->cyc, c->cyc, b->steps, c->steps,
               a->cpu.r[15], b->cpu.r[15], c->cpu.r[15], a->cpu.cpsr, b->cpu.cpsr, c->cpu.cpsr, a->irq, b->irq, c->irq, b->g, c->g, b->ev, c->ev,
               D(irqs), D(dev), D(stk), D(tab), D(oam), D(dma), D(que));
        printf("      in: ime %u ie %08x if %08x gxstat %08x words %u stage %u due %u; IRQ regs %016llx %016llx %016llx; dev %x %x %x / %x %x %x; que %x %x / "
               "%x %x\n", q->ime, q->ie, q->irf, q->gxstat, q->words, q->pend, q->due, (unsigned long long) a->irqs, (unsigned long long) b->irqs,
               (unsigned long long) c->irqs, b->dev[0], b->dev[1], b->dev[2], c->dev[0], c->dev[1], c->dev[2], b->que[2], b->que[3], c->que[2], c->que[3]);
        for (int i = 0; i < 15; i++)
            if (a->cpu.r[i] != b->cpu.r[i] || b->cpu.r[i] != c->cpu.r[i]) printf("      r%d %08x: %08x %08x %08x\n", i, q->cpu.r[i], a->cpu.r[i], b->cpu.r[i], c->cpu.r[i]);
        for (int i = 0; i < 32; i++) if (a->stk[i] != b->stk[i] || b->stk[i] != c->stk[i]) printf("      sp%+d: %08x %08x %08x\n", 4 * i - 64, a->stk[i], b->stk[i], c->stk[i]);
        for (int i = 0; i < 12; i++) if (a->dma[i] != b->dma[i] || b->dma[i] != c->dma[i]) printf("      dma %d: %08x %08x %08x\n", i, a->dma[i], b->dma[i], c->dma[i]);
        for (int i = 0; i < 8; i++) if (a->oam[i] != b->oam[i] || b->oam[i] != c->oam[i]) printf("      oam %d: %08x %08x %08x\n", i, a->oam[i], b->oam[i], c->oam[i]);
    }
    return 0;
}
static int run3(const case_t *q, uint32_t dl, out_t *b, out_t *c)
{
    out_t a;
    run_jit(q, dl, b, c);
    run_a(q, b->cyc, &a);
    return compare(q, dl, &a, b, c);
}

/* ---- the cases ---- */
#define GXI 0x00200000u
static void make_case(int k, case_t *q, int plain)
{
    static const uint32_t mode[] = { 0x1F, 0x13, 0x12, 0x1F };
    static const uint32_t mask[] = { 0x1, 0x4, GXI, GXI | 0x18, 0x80, 0x81, 0x00FF0003, 0xFFFFFFFFu, 0, 0x00200080u };
    memset(q, 0, sizeof *q);
    q->k = k; q->end = RET;
    for (int i = 0; i < 16; i++) { q->cpu.r[i] = rnd(); q->cpu.usr[i] = rnd(); }
    q->cpu.svc[0] = q->cpu.irq[0] = STK; q->cpu.svc[1] = q->cpu.irq[1] = RET;
    q->cpu.cpsr = mode[one_of(4)] | (plain ? 0 : rnd() & 0xF8000080u);
    q->cpu.r[13] = STK; q->cpu.r[14] = RET; q->cpu.r[15] = code[k].x;
    for (int i = 0; i < 8; i++) q->oam[i] = rnd();
    for (int i = 0; i < 32; i++) q->stk[i] = i < 16 ? rnd() : RET;   /* (a changed word may pop too much) */
    for (int i = 0; i < 32; i++) q->tab[i] = HND;
    q->ime = plain || one_of(3) ? 1 : 0;
    q->ie = plain ? GXI | 1 : one_of(2) ? mask[one_of(10)] : rnd();
    q->irf = plain ? 0 : one_of(2) ? mask[one_of(10)] : rnd() & rnd();
    q->gxstat = plain ? 0 : one_of(4) << 30;
    q->words = plain || one_of(2) ? 0 : 2 * one_of(6);
    q->pend = stage && one_of(3) ? one_of(3) ? 1 + one_of(20) : 1 + one_of(63) : 0;   /* (the words held, and 1) */
    switch (k) {
    case K_IE_OR_A: case K_IE_ANDN_A: case K_IE_SET_A: case K_IF_ACK_A: case K_IE_OR_B: case K_IE_SET_B: case K_IF_ACK_B: case K_IE_ANDN_B:
        q->cpu.r[0] = plain ? 4 : one_of(4) ? mask[one_of(10)] : rnd();
        if (!plain && !one_of(12)) q->cpu.r[13] = STK + (one_of(2) ? 2u : 0x4000u);
        break;
    case K_RES: q->cpu.r[0] = plain || one_of(3) ? 0 : 0x80; break;
    case K_DMA_A:
        q->cpu.r[0] = plain || one_of(8) ? one_of(4) : one_of(40);
        if (q->cpu.r[0] > 3 && q->cpu.r[0] < 8) q->cpu.r[0] = 9;
        q->cpu.r[1] = DAT & ~31u; q->cpu.r[2] = DST + 0x100u * one_of(16);
        if (!one_of(4)) { q->cpu.r[1] |= 0x10000000u; q->cpu.r[2] |= 0x40000000u; }
        q->cpu.r[3] = (one_of(4) ? 0x84000000u : 0x04000000u) | (1 + one_of(16)) | (one_of(4) ? 0 : 0x40000000u);
        if (!plain && !one_of(5)) q->cpu.r[3] |= 0x08000000u;       /* (at the next V-blank) */
        if (!plain && !one_of(16)) q->cpu.r[13] = 0x02344000u + 8;  /* (the frame across a page's start) */
        break;
    case K_COPY:
        q->cpu.r[0] = DAT + 2 * one_of(80); q->cpu.r[1] = OAM + 0x3F0u + 2 * one_of(8); q->cpu.r[2] = 2 * (1 + one_of(6));
        if (!plain && !one_of(4)) q->cpu.r[2] = one_of(16) - 3u;
        if (!plain && !one_of(12)) q->cpu.r[1] = STK - 64;
        if (!plain && !one_of(12)) q->cpu.r[0] |= 1;
        q->due = !plain && !one_of(6);
        break;
    case K_SETIRQ: case K_GETIRQ:
        q->cpu.r[0] = plain || one_of(3) ? GXI : one_of(2) ? 1u << one_of(24) : rnd() & 0x3FFFFF;
        q->cpu.r[1] = HND;
        break;
    case K_IRQ_A: {
        uint32_t m = plain || one_of(2) ? GXI : 1u << one_of(22);
        q->cpu.cpsr = 0x92u | (rnd() & 0xF8000000u);
        if (!plain && !one_of(8)) q->cpu.cpsr &= ~0x80u;
        q->ie = m | (plain ? 0 : rnd() & 0x3F80u); q->irf = m | (plain || one_of(6) ? 0 : rnd() & 0x3Fu);
        if (!plain && !one_of(4)) q->ie |= rnd() & 0x3Fu;
        q->que = plain || one_of(5) ? 0 : 1; q->rsc = plain || one_of(5) ? 0 : 1;
        break;
    }
    case K_IRQEND_A:
        q->que = plain || one_of(4) ? 0 : 1; q->rsc = plain || one_of(4) ? 0 : 0x10001;
        break;
    case K_SEND: {
        uint32_t n = plain ? 20 : one_of(72);
        q->cpu.r[0] = DAT + 4 * one_of(40); q->cpu.r[12] = q->cpu.r[0] + 4 * n - (plain ? 0 : one_of(8) ? 0 : one_of(4)); q->cpu.r[1] = 0x04000400u;
        if (!plain && !one_of(4)) { q->cpu.r[0] += TOP - DAT; q->cpu.r[12] += TOP - DAT; }
        if (!plain && !one_of(16)) q->cpu.r[1] = 0x04000440u;
        if (!plain && !one_of(12)) q->cpu.r[0] += 2;
        q->irf |= one_of(3) ? GXI : 0;
        if (!plain && !stage && !one_of(4)) q->full = 200 + one_of(61);
        break;
    }
    }
    if (q->k == K_IRQ_A) q->cpu.irq[0] = STK;
}
/* what a word of the send loop's source holds: whole commands that no test or swap stops at */
static void fill_source(int packed)                               /* packed: four commands a word, none with a parameter */
{
    static const struct { uint32_t cmd, n; } g[] = { { 0x10, 1 }, { 0x11, 0 }, { 0x12, 1 }, { 0x15, 0 }, { 0x1C, 3 }, { 0x20, 1 }, { 0x24, 1 },
                                                     { 0x1B, 3 }, { 0x21, 1 }, { 0x29, 1 }, { 0, 0 } };
    uint32_t i = 0;
    while (packed && i < 160) wr(DAT + 4 * i++, 0x15151515u);
    while (i < 160) {
        uint32_t k = one_of(11), arg = g[k].cmd == 0x10 ? one_of(4) : g[k].cmd == 0x12 ? 1 : rnd() & 0xFFFFu;
        wr(DAT + 4 * i++, g[k].cmd);
        for (uint32_t j = 0; j < g[k].n; j++) wr(DAT + 4 * i++, arg);
    }
    for (i = 0; i < 160; i++) wr(TOP + 4 * i, blk_test_read(A, 0, DAT + 4 * i, 4));
}

static void cases(int from, int to)
{
    enum { FULL = 0x4000 };
    static case_t q;
    static out_t b, c;
    uint32_t total = 0;
    for (int k = from; k < to; k++) {
        uint32_t bad = 0, n = 0, len = 0, whole = 0, not = 0, made, dropped;
        for (int i = 0; i < 48; i++) {
            make_case(k, &q, i < 3);
            if (k >= K_SEND) fill_source(q.full & 1);
            links = 1;
            bad += !run3(&q, FULL, &b, &c); n++;
            uint32_t end = b.cyc;
            if (end > len) len = end;
            not += blk_test_jit_sdk(B, 0, code[k].x, &made, &dropped) != 1 || blk_test_jit_sdk(C, 0, code[k].x, &made, &dropped) == 1;
            uint32_t st = end > 60 ? 1 + end / 60 : 1;             /* stopped at every cycle (a long one: at 60 of them, */
            for (uint32_t d = 1 + (st > 1 ? one_of(st) : 0); d < end + 2; d += st, n++) bad += !run3(&q, d, &b, &c);   /* others each time) */
            if (i & 3) continue;
            links = 0;                                            /* a block a step: the template is one for several */
            nds_jit_link = nds_jit_lookaside = 0;
            blk_test_jit_flush(B, 0); blk_test_jit_flush(C, 0);
            bad += !run3(&q, FULL, &b, &c);                        /* (translated, its pages in the TLB) */
            bad += !run3(&q, FULL, &b, &c); n += 2;
            whole += b.steps < c.steps;
            nds_jit_link = nds_jit_lookaside = links = 1;
            blk_test_jit_flush(B, 0); blk_test_jit_flush(C, 0);
        }
        CHECK_EQ_U32(bad, 0);
        if (k == K_SEND && stage) CHECK_EQ_U32(not, 48);          /* (while the engine records the loop is JSDK_SEND's) */
        else CHECK_EQ_U32(not, 0);
        total += n;
        printf("  %-26s %5u runs, differ %u, not a template %u, up to %u cycles; in fewer blocks %u of 12\n", kind[k].name, n, bad, not, len, whole);
        if (k >= K_DIS && !(k == K_SEND && stage) && stage < 2) CHECK(whole >= 3);                        /* (an interrupt-mask leaf is one block either way) */
    }
    printf("  %u runs, %u not in one step\n", total, multi);
}

static int is_tpl(int k) { uint32_t m, d; return blk_test_jit_sdk(B, 0, code[k].x, &m, &d); }
static void remake(int k) { wr(code[k].x, NOPR9); wr(code[k].x, code[k].w[0]); }
static void words(void)
{
    static case_t q;
    static out_t b, c;
    uint32_t bad = 0, miss = 0, kept = 0, back = 0, n = 0, r = 0;
    for (int k = 0; k < K_N; k++) {
        const code_t *x = &code[k];
        put_all();
        make_case(k, &q, 1);
        if (k == K_DIS) q.cpu.r[0] = q.cpu.r[1] = 0x1F;                        /* (what a changed mrs leaves goes into the CPSR) */
        if (k == K_RES) q.cpu.r[1] = q.cpu.r[2] = 0x1F;
        for (uint32_t i = 0; i < x->n; i++) {
            uint32_t nw = x->w[i] == NOPR9 ? 0xE1A08008u : x->w[i] == BXLR ? MOVPC : (x->w[i] & 0x0F000000u) == 0x0B000000u ? NOPR9 : NOPR9;
            if (k == K_DMA_A && i == 15) continue;
            run3(&q, 600, &b, &c);
            if (is_tpl(k) != 1) { if (back++ < 4) printf("    %s: none before word %u (%d)\n", kind[k].name, i, is_tpl(k)); }
            wr(x->x + 4 * i, nw);                                 /* after the match */
            kept += is_tpl(k) == 1;
            if (!x->any[i]) {                                     /* and before one: the block made with that word */
                changed = 1; bad += !run3(&q, 60, &b, &c); r++; changed = 0;
                miss += is_tpl(k) == 1;
            }
            wr(x->x + 4 * i, x->w[i]);
            remake(k);
            n++;
        }
        bad += !run3(&q, 600, &b, &c); r++;
        back += is_tpl(k) != 1;
    }
    CHECK_EQ_U32(bad, 0); CHECK_EQ_U32(miss, 0); CHECK_EQ_U32(kept, 0); CHECK_EQ_U32(back, 0);
    CHECK(endless <= 4);
    printf("  words: %u changed, a template all the same %u, kept %u, not back %u; %u runs, differ %u, for ever %u\n", n, miss, kept, back, r, bad, endless);
}

static void mcr_dtcm(uint32_t v)   /* mcr p15, 0, r0, c9, c1, 0 on every core, then a nop: that step sees the new map */
{
    blk_test_cpu_t s, r;
    jit_test_dl = 1;
    for (int i = 0; i < 2; i++) {
        memset(&s, 0, sizeof s);
        s.cpsr = 0x1F; s.r[0] = v; s.r[14] = RET; s.r[15] = Y9 + 0x100u * (uint32_t) i;
        for (int k = 0; k < 3; k++) { blk_test_set(cs[k], 0, &s); blk_test_step(cs[k], 0); blk_test_get(cs[k], 0, &r); drain(cs[k]); }
    }
    jit_test_dl = 0x40000000u;
    uint32_t base, rl, wl;
    blk_test_tlb_window(B, &base, &rl, &wl);
    CHECK_EQ_U32(base, v & 0xFFFFF000u);
}
/* MI_DmaSetParams's template holds OS_DisableInterrupts, which it calls */
static void callee(void)
{
    enum { K = K_DMA_A, AT = DISI, LONG = 0x4000 };
    static case_t q;
    static out_t b, c;
    const uint32_t *w = code[K_DIS].w, nw = code[K_DIS].n;
    uint32_t bad = 0, base = 0, rl = 0, wl = 0, n = 0, miss = 0, gone = 0;
    blk_test_tlb_window(B, &base, &rl, &wl);
    put_all();
    make_case(K, &q, 1);
    for (uint32_t t = 0; t < nw + 7; t++, n += 3) {
        /* t < nw: a word of the callee changed after the match, then back; nw: never run yet; nw + 1: its map moved away;
         * the rest: other code dropped (the guard looks again and finds it as it was) */
        bad += !run3(&q, LONG, &b, &c);
        gone += is_tpl(K) != 1;
        if (t < nw) wr(AT + 4 * t, w[t] == BXLR ? MOVPC : 0xE3A00000u | 0x1000u * (t & 1));
        else if (t == nw) { blk_test_jit_flush(B, 0); wr(AT, NOPR9); wr(AT, w[0]); }
        else if (t == nw + 1) mcr_dtcm((AT & ~0x3FFFu) | 0x0Au);
        else wr(HND + 0x100u, rnd());
        if (t != nw + 1) bad += !run3(&q, 700, &b, &c);            /* (then the callee is what the DTCM holds) */
        if (t < nw) {                                              /* and changed before one: no template */
            remake(K);
            bad += !run3(&q, 700, &b, &c); n++;
            miss += is_tpl(K) == 1;
            put_all();
            remake(K);
        }
        if (t == nw + 1) mcr_dtcm(base | 0x0Au);
        bad += !run3(&q, LONG, &b, &c);
    }
    CHECK_EQ_U32(bad, 0); CHECK_EQ_U32(miss, 0); CHECK_EQ_U32(gone, 0);
    printf("  callee: %u runs, differ %u, a template with a changed callee %u\n", n, bad, miss);
}

static void devices(void)
{
    static case_t q;
    static out_t b, c;
    uint32_t bad = 0, base = 0, rl = 0, wl = 0, n = 0, live = 0;
    put_all();
    blk_test_tlb_window(B, &base, &rl, &wl);
    for (int k = 0; k < K_N; k++) {
        make_case(k, &q, 1);
        bad += !run3(&q, 0x4000, &b, &c);
        blk_test_jit_iod(B, 1); blk_test_jit_iod(C, 1);
        bad += !run3(&q, 0x4000, &b, &c);
        blk_test_jit_iod(B, 0); blk_test_jit_iod(C, 0);
        bad += !run3(&q, 0x4000, &b, &c);
        n += 3;
    }
    for (int t = 0; t < 2; t++) {                                 /* the DTCM over the registers' page, over OAM's */
        for (int k = 0; k < K_N; k++) { remake(k); make_case(k, &q, 1); bad += !run3(&q, 0x4000, &b, &c); CHECK(is_tpl(k) == 1); }
        mcr_dtcm((t ? OAM : 0x04000000u) | 0x0Au);
        for (int k = 0; k < K_N; k++) if (k != K_DIS && k != K_RES && k != K_SETIRQ && k != K_GETIRQ && k < K_IRQEND_A) live += is_tpl(k) == 1;
        mcr_dtcm(base | 0x0Au);
        for (int k = 0; k < K_N; k++) { remake(k); make_case(k, &q, 1); bad += !run3(&q, 0x4000, &b, &c); n += 2; }
    }
    CHECK_EQ_U32(bad, 0); CHECK_EQ_U32(live, 0);
    printf("  devices: %u runs, differ %u; templates left alive under a map over their page %u\n", n, bad, live);
}

void suite_run(void)
{
    from_games();
    for (int k = 0; k < K_N; k++) if (!found[k]) return;
    CHECK(rom_flat_open(RW) == 0);
    int gx = nds_gx_fast;
    nds_gx_fast = 2;
    A = blk_test_open(0);
    nds_cpu_slices = 1; nds_cpu_jit = 1; nds_jit_max_recs = 0; nds_jit_link = 1; nds_jit_lookaside = 1;
    B = blk_test_open(1);
    C = blk_test_open(1);
    nds_gx_fast = gx;
    CHECK(A && B && C);
    if (!A || !B || !C) return;
    cs[0] = A; cs[1] = B; cs[2] = C;
    for (int k = 0; k < 3; k++) { blk_test_irq_regs(cs[k], 0, 0, 0, 0); blk_test_irq_regs(cs[k], 1, 0, 0, 0); if (k) blk_test_jit_iod(cs[k], 0); }
    lay_out();
    fill_source(0);
    cases(0, K_N);
    words();
    callee();
    devices();
    stage = 1;                                                     /* (the engine records from here on: the send loop is JSDK_SEND's) */
    cases(0, K_IE_ANDN_B + 1);
    cases(K_IRQ_A, K_IRQ_A + 1);
    stage = 2;                                                     /* (and here it does) */
    cases(K_SEND, K_SEND + 1);
    printf("  engine at the start: %u plain, %u stage, %u records, %u records with its stage open; %u swaps\n", opened[0], opened[1], opened[2],
           opened[3], swaps);
    CHECK(opened[3] > 1000 && !opened[0]);
    CHECK(filled > 1000);
    printf("  a nearly full FIFO at the start: %u\n", filled);
    for (int k = 0; k < 3; k++) blk_test_close(cs[k]);
    rom_flat_close();
}
