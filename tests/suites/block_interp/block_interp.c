/* block_interp: the M3a block interpreter against NooDS's interpreter, one instruction at a time. Two cores boot
 * rockwrestler.nds (direct boot); each case writes one instruction (plus NOPs after it) into main RAM on both, sets
 * the same random CPU state on both, runs it on the NooDS core (Interpreter::stepOpcode) and on the block core
 * (interp_run9/7 with lim 0), and compares every register bank, CPSR/SPSRs, the next PC, NooDS's two pipeline words,
 * the cycles returned and the stores made. Classes: every ARM data-processing op x shifter form x S x condition,
 * Rd = PC forms, multiplies (ARM7 operand timing), DSP and saturating ops, CLZ, the LDR/STR/LDRH/LDRSx/LDRD/STRD
 * family with every addressing mode and PC forms, LDM/STM (base in list, empty list, ^ in every mode), MRS/MSR,
 * HLE SWIs, the exception path (vectors at 0), IRQ entry and the HLE IRQ return, B/BL/BX/BLX interworking, the
 * undefined/coprocessor space, every Thumb halfword, on the ARM9 (ARMv5TE) and the ARM7 (ARMv4T: CLZ/BLX/QADD/
 * SMULxy/LDRD/MRC are no-ops there, LDR/LDM pc do not interwork). Plus: the generated decode tables against NooDS's,
 * and the register-only ARM classes against the melonDS interpreter (NooDS's known differences counted apart). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "rom_flat.h"
#include "bi_api.h"
#ifndef BI_JIT
#ifdef HAVE_MELONDS_ORACLE
#include "mel_oracle.h"
#endif
#else
/* jit_fuzz (ARM, tests/suites/jit_fuzz): the same generator with the JIT as the block side: every instruction is
 * compiled as a one-record block and run as translated code (qemu-arm -cpu arm926) against NooDS's interpreter */
#include "cpu_select.h"
extern int jit_log_stores;
#endif
#include "fe_api.h"

int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }   /* the cores here are stepped directly */

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"
#define CODE9 0x02300000u
#define CODE7 0x023C0000u
#define DATA  0x02200000u
#define DSIZE 0x10000u

static void *A, *B;
static int no_store_cmp;   /* jit_mem: the JIT's own store paths are not logged; memory is read back instead */
static uint32_t rs = 0x2545F491u;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static uint32_t rv(void)   /* a register value: random, edge values, small shift amounts */
{
    static const uint32_t edge[] = { 0, 1, 2, 31, 32, 33, 255, 256, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu, 0xFFFFFF00u, 0x8000u };
    uint32_t k = rnd() & 7;
    return k < 5 ? rnd() : k == 5 ? edge[rnd() % 13] : rnd() & 0x3F;
}
static uint32_t daddr(void) { return DATA + 0x1000 + (rnd() % (DSIZE - 0x2000)); }
static uint32_t caddr(int cpu) { return (cpu ? CODE7 : CODE9) + 0x800 + (rnd() & 0x3FC); }
static const uint32_t modes[] = { 0x10, 0x11, 0x12, 0x13, 0x17, 0x1B, 0x1F };

typedef struct { const char *name; uint32_t cases, fail, printed; } cls_t;
static cls_t cls[80];
static int ncls;
static cls_t *C(const char *n)
{
    for (int i = 0; i < ncls; i++) if (!strcmp(cls[i].name, n)) return &cls[i];
    if ((unsigned) ncls >= sizeof cls / sizeof cls[0]) {
        CHECK(0 && "test class table full");
        return &cls[0];
    }
    cls[ncls].name = n;
    return &cls[ncls++];
}

static void state(blk_test_cpu_t *s, int cpu, int thumb, uint32_t mode)
{
    memset(s, 0, sizeof *s);
    for (int i = 0; i < 16; i++) s->usr[i] = rv();
    for (int i = 0; i < 7; i++) s->fiq[i] = rv();
    for (int i = 0; i < 2; i++) { s->svc[i] = rv(); s->abt[i] = rv(); s->irq[i] = rv(); s->und[i] = rv(); }
    for (int i = 0; i < 5; i++) s->spsr[i] = (rnd() & 0xF80000E0u) | modes[rnd() % 7];
    s->cpsr = (rnd() & 0xF80000C0u) | (thumb ? 0x20u : 0) | mode;
    for (int i = 0; i < 15; i++) s->r[i] = rv();
    s->r[15] = caddr(cpu) & (thumb ? ~1u : ~3u);
}

static void put_code(int cpu, uint32_t pc, int thumb, uint32_t word)
{
    uint32_t isz = thumb ? 2 : 4;
    void *cs[2] = { A, B };
    for (int k = 0; k < 2; k++) {
        blk_test_write(cs[k], cpu, pc, (int) isz, word);
        for (int j = 1; j <= 3; j++) blk_test_write(cs[k], cpu, pc + j * isz, (int) isz, thumb ? 0x46C0u : 0xE1A00000u);
    }
}

static int same(const blk_test_cpu_t *a, const blk_test_cpu_t *b, const char **why)
{
    if (memcmp(a->r, b->r, sizeof a->r)) { *why = a->r[15] != b->r[15] ? "pc" : "registers"; return 0; }
    if (a->cpsr != b->cpsr) { *why = "cpsr"; return 0; }
    if (memcmp(a->usr, b->usr, 15 * 4) || memcmp(a->fiq, b->fiq, sizeof a->fiq) || memcmp(a->svc, b->svc, 8) ||
        memcmp(a->abt, b->abt, 8) || memcmp(a->irq, b->irq, 8) || memcmp(a->und, b->und, 8)) { *why = "banks"; return 0; }
    if (memcmp(a->spsr, b->spsr, sizeof a->spsr)) { *why = "spsr"; return 0; }
    if (a->pipe[0] != b->pipe[0] || a->pipe[1] != b->pipe[1]) { *why = "pipeline"; return 0; }
    return 1;
}

/* one instruction on both cores; s is the state before it (r[15] = its address) */
#ifdef BI_JIT
/* stage 6, the hot zone: every zone_cycle-th case of a class runs inside a count (jit.c jit_heat_start: links and
 * the zone undone, every entry counted), the count ends with its promotions (jit_heat_end: the block recompiled into
 * the zone, the old copy killed), and the case runs again from the zone's copy, compared again */
static int zone_cycle;
static uint32_t zone_counts, zone_promoted;
#endif
static int one_run(cls_t *k, const char *name, int cpu, int thumb, uint32_t word, const blk_test_cpu_t *s);
static int one(const char *name, int cpu, int thumb, uint32_t word, const blk_test_cpu_t *s)
{
    cls_t *k = C(name);
    put_code(cpu, s->r[15], thumb, word);
#ifdef BI_JIT
    int zc = zone_cycle && k->cases % (uint32_t) zone_cycle == (uint32_t) zone_cycle - 1;
    if (zc) blk_test_jit_heat(B, cpu, 1, 0);
#endif
    int ok = one_run(k, name, cpu, thumb, word, s);
#ifdef BI_JIT
    if (zc) {
        uint32_t p0 = 0, p1 = 0;
        blk_test_jit_heat(B, cpu, -1, &p0);
        blk_test_jit_heat(B, cpu, 0, &p1);
        zone_counts++;
        if (p1 > p0) { zone_promoted++; ok &= one_run(k, name, cpu, thumb, word, s); }
    }
#endif
    return ok;
}
static int one_run(cls_t *k, const char *name, int cpu, int thumb, uint32_t word, const blk_test_cpu_t *s)
{
    uint32_t sa[3 * 64], sb[3 * 64];
    blk_test_stores(A, sa, 64);
    blk_test_stores(B, sb, 64);
    blk_test_set(A, cpu, s);
    blk_test_set(B, cpu, s);
    uint32_t ca = blk_test_step(A, cpu), cb = blk_test_step(B, cpu);
    blk_test_cpu_t ra, rb;
    blk_test_get(A, cpu, &ra);
    blk_test_get(B, cpu, &rb);
    uint32_t na = blk_test_stores(A, sa, 64), nb = blk_test_stores(B, sb, 64);
    const char *why = 0;
    if (!same(&ra, &rb, &why)) {}
    else if (ca != cb) why = "cycles";
    else if (!no_store_cmp && (na != nb || memcmp(sa, sb, 12 * (na < 64 ? na : 64)))) why = "stores";
    k->cases++;
    CHECK(why == 0);
    if (!why) return 1;
    k->fail++;
    if (k->printed++ < 4)
    {
        printf("  mismatch %s ARM%d %s %0*x (%s): cycles %u/%u cpsr %08x/%08x pc %08x/%08x\n", name, cpu ? 7 : 9,
               thumb ? "thumb" : "arm", thumb ? 4 : 8, word, why, ca, cb, ra.cpsr, rb.cpsr, ra.r[15], rb.r[15]);
        for (int r = 0; r < 15; r++) if (ra.r[r] != rb.r[r]) printf("    r%d noods %08x block %08x (before %08x)\n", r, ra.r[r], rb.r[r], s->r[r]);
        for (int r = 8; r < 15; r++) if (ra.usr[r] != rb.usr[r]) printf("    usr r%d noods %08x block %08x\n", r, ra.usr[r], rb.usr[r]);
        for (int r = 0; r < 7; r++) if (ra.fiq[r] != rb.fiq[r]) printf("    fiq r%d noods %08x block %08x\n", r + 8, ra.fiq[r], rb.fiq[r]);
#ifdef BI_JIT
        printf("    stores: noods %u, jit %u\n", na, nb);
        fflush(stdout);
        if (k->printed <= 2) blk_test_jit_dump(B, cpu, s->r[15] | (uint32_t) thumb);
#endif
        if (na != nb || memcmp(sa, sb, 12 * (na < 64 ? na : 64))) for (uint32_t j = 0; j < na && j < 4; j++)
            printf("    store %u noods [%08x]%u=%08x block [%08x]%u=%08x\n", j, sa[3*j], sa[3*j+1], sa[3*j+2], sb[3*j], sb[3*j+1], sb[3*j+2]);
    }
    return 0;
}

static uint32_t cond(void) { return (rnd() % 8) ? 0xEu : rnd() % 15; }

/* ---- ARM classes ---- */
static void alu(int cpu, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t op = rnd() & 15, s = (op >= 8 && op <= 11) ? 1 : rnd() & 1, form = rnd() & 3;
        uint32_t rd = rnd() % 15, rn = (rnd() & 7) ? rnd() % 15 : 15, rm = (rnd() & 7) ? rnd() % 15 : 15;
        uint32_t w = cond() << 28 | op << 21 | s << 20 | rn << 16 | rd << 12;
        if (form == 0) w |= 1u << 25 | (rnd() & 0xFFF);
        else if (form == 1) w |= rm;
        else if (form == 2) w |= rm | (rnd() & 3) << 5 | (rnd() & 31) << 7;
        else w |= rm | 1u << 4 | (rnd() & 3) << 5 | (rnd() % 15) << 8;
        blk_test_cpu_t st;
        state(&st, cpu, 0, modes[rnd() % 7]);
        static const char *const nm[4] = { "alu_imm", "alu_reg", "alu_shift_imm", "alu_shift_reg" };
        one(nm[form], cpu, 0, w, &st);
    }
}

static void alu_pc(int cpu, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t k = rnd() % 4, s = rnd() & 1, rn = rnd() % 15, rm = rnd() % 15, w;
        blk_test_cpu_t st;
        state(&st, cpu, 0, modes[rnd() % 7]);
        uint32_t tgt = caddr(cpu) | (rnd() & 1);
        if (k == 0) { w = 0xE1A0F000u | s << 20 | rm; st.r[rm] = tgt; }                       /* MOV(S) pc, Rm */
        else if (k == 1) { w = 0xE280F000u | s << 20 | rn << 16 | 8; st.r[rn] = tgt - 8; }   /* ADD(S) pc, Rn, #8 */
        else if (k == 2) { w = 0xE240F000u | s << 20 | rn << 16 | 4; st.r[rn] = tgt + 4; }   /* SUB(S) pc, Rn, #4 */
        else { w = 0xE1A0F000u | s << 20 | rm | 1u << 4 | (rnd() % 15) << 8; st.r[rm] = tgt; st.r[(w >> 8) & 15] = 0; }
        if (rn == rm && k >= 1 && k <= 2) continue;
        /* a restored CPSR (S forms in a mode with an SPSR) must have a valid mode: keep the generated SPSRs */
        one("alu_pc", cpu, 0, w, &st);
    }
}

static void mult(int cpu, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t k = rnd() & 15, rd = rnd() % 15, rn = rnd() % 15, rm = rnd() % 15, rs = rnd() % 15, w;
        blk_test_cpu_t st;
        state(&st, cpu, 0, modes[rnd() % 7]);
        const char *name;
        if (k < 4) { w = 0x00000090u | (k & 1) << 21 | (k >> 1) << 20 | rd << 16 | rn << 12 | rs << 8 | rm; name = "mul"; }
        else if (k < 12) { if (rd == rn) rn = (rn + 1) % 15; w = 0x00800090u | ((k - 4) & 3) << 21 | ((k - 4) >> 2) << 20 | rd << 16 | rn << 12 | rs << 8 | rm; name = "mull"; }
        else if (k == 12) { w = 0x016F0F10u | rd << 12 | rm; name = "clz"; }
        else if (k == 13) { w = 0x01000050u | (rnd() & 3) << 21 | rn << 16 | rd << 12 | rm; name = "qarith"; }
        else { uint32_t op = rnd() & 3; if (op == 2 && rd == rn) rn = (rn + 1) % 15;
               w = 0x01000080u | op << 21 | rd << 16 | rn << 12 | rs << 8 | (rnd() & 3) << 5 | rm; name = "dsp"; }
        st.r[rs] = (rnd() & 1) ? (uint32_t) (int32_t) (int16_t) rnd() : rv();
        one(name, cpu, 0, w | cond() << 28, &st);
    }
}

static void ldst(int cpu, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t p = rnd() & 1, u = rnd() & 1, b = rnd() & 1, wb = rnd() & 1, l = rnd() & 1, reg = rnd() & 1;
        uint32_t rn = rnd() % 15, rd = (rnd() & 7) ? rnd() % 15 : 15, rm = rnd() % 15;
        if (!p) wb = 0;
        int pcrel = (rnd() & 7) == 0 && !wb && p;
        if (pcrel) rn = 15;
        if ((wb || !p) && rd == rn && !l) {}
        uint32_t w = 0xE4000000u | reg << 25 | p << 24 | u << 23 | b << 22 | wb << 21 | l << 20 | rn << 16 | rd << 12;
        if (reg) w |= rm | (rnd() & 3) << 5 | (rnd() & 7) << 7; else w |= rnd() & 0xFFF;
        blk_test_cpu_t st;
        state(&st, cpu, 0, modes[rnd() % 7]);
        if (rn != 15) st.r[rn] = daddr();
        if (reg) { st.r[rm] = rnd() & 0x1FF; if (rm == rn) continue; }
        if (pcrel && l && rd == 15) continue;
        one(l ? (rd == 15 ? "ldr_pc" : "ldr") : "str", cpu, 0, (w & 0x0FFFFFFFu) | cond() << 28, &st);
    }
}

/* cpu4: pc-relative word loads. Slice mode (the JIT suites) decodes the aligned forward ones whose literal lies on a
 * page of the block as constants (interp.c interp_fold_literals); the literal is a fresh random word in three of four
 * cases, so a constant taken from anywhere else differs. Backward, unaligned and far literals stay loads. Twice each:
 * the second run rewrites the literal first (the block made by the first run holds the old constant) */
static void lit(int cpu, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t rd = rnd() % 15, u = (rnd() & 7) != 0, imm = rnd() & 0xFFF;
        if (rnd() & 3) imm &= ~3u;
        if (rnd() & 1) imm &= 0xFF;
        blk_test_cpu_t st;
        state(&st, cpu, 0, modes[rnd() % 7]);
        uint32_t a = st.r[15] + 8 + (u ? imm : 0u - imm), w = 0x051F0000u | u << 23 | rd << 12 | imm;
        w |= cond() << 28;
        for (int k = 0; k < 2; k++) {
            if (!(a & 3) && a != st.r[15] && (rnd() & 3)) put_code(cpu, a, 0, rv());
            one("ldr_literal", cpu, 0, w, &st);
        }
    }
}

static void half(int cpu, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t p = rnd() & 1, u = rnd() & 1, imm = rnd() & 1, wb = rnd() & 1, l = rnd() & 1, sh = 1 + rnd() % 3;
        uint32_t rn = rnd() % 15, rd = (rnd() & 7) ? rnd() % 14 : 15, rm = rnd() % 15;
        if (!p) wb = 0;
        uint32_t w = 0xE0000090u | p << 24 | u << 23 | imm << 22 | wb << 21 | l << 20 | rn << 16 | rd << 12 | sh << 5;
        if (imm) w |= (rnd() & 0xF) | (rnd() & 0xF) << 8; else w |= rm;
        blk_test_cpu_t st;
        state(&st, cpu, 0, modes[rnd() % 7]);
        st.r[rn] = daddr();
        if (!imm) { st.r[rm] = rnd() & 0xFF; if (rm == rn) continue; }
        if (l && rd == 15 && (rnd() & 1)) continue;
        one(!l && sh >= 2 ? "ldrd_strd" : "ldrh_family", cpu, 0, w, &st);
    }
}

static void block(int cpu, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t p = rnd() & 1, u = rnd() & 1, s = (rnd() & 3) == 0, wb = rnd() & 1, l = rnd() & 1, rn = rnd() % 15;
        uint32_t list = rnd() & 0xFFFF;
        if ((rnd() & 15) == 0) list = 0;
        if ((rnd() & 3) == 0) list &= 0xFF;
        uint32_t w = 0xE8000000u | p << 24 | u << 23 | s << 22 | wb << 21 | l << 20 | rn << 16 | list;
        blk_test_cpu_t st;
        state(&st, cpu, 0, modes[rnd() % 7]);
        st.r[rn] = daddr() & ~3u;
        if (rnd() & 1) st.r[rn] |= rnd() & 3;
        one(l ? ((list & 0x8000) ? "ldm_pc" : "ldm") : "stm", cpu, 0, w, &st);
    }
}

static void psr(int cpu, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t k = rnd() & 3, r = rnd() & 1, rd = rnd() % 15, w;
        if (k == 0) w = 0xE10F0000u | r << 22 | rd << 12;                                   /* MRS */
        else if (k == 1) w = 0xE120F000u | r << 22 | (rnd() & 15) << 16 | (rnd() % 15);       /* MSR reg */
        else w = 0xE320F000u | r << 22 | (rnd() & 15) << 16 | (rnd() & 0xFFF);                /* MSR imm */
        blk_test_cpu_t st;
        state(&st, cpu, 0, modes[rnd() % 7]);
        /* keep the written mode bits valid most of the time; never set T through MSR (UNPREDICTABLE: NooDS keeps
         * fetching 32-bit words into a Thumb pipeline) */
        if (k == 1 && (rnd() & 3)) st.r[w & 15] = (rv() & ~0x1Fu) | modes[rnd() % 7];
        if (k == 1) st.r[w & 15] &= ~0x20u;
        if (k >= 2 && !r && (w & (1u << 16))) { uint32_t v = w & 0xFF, rot = (w >> 7) & 0x1E; v = rot ? (v >> rot) | (v << (32 - rot)) : v; if (v & 0x20) continue; }
        one(k == 0 ? "mrs" : "msr", cpu, 0, w, &st);
    }
}

static void branch(int cpu, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t k = rnd() % 5, rm = rnd() % 15, w;
        blk_test_cpu_t st;
        state(&st, cpu, 0, modes[rnd() % 7]);
        if (k == 0) { w = 0xE12FFF10u | rm; st.r[rm] = caddr(cpu) | (rnd() & 1); }                 /* BX */
        else if (k == 1) { w = 0xE12FFF30u | rm; st.r[rm] = caddr(cpu) | (rnd() & 1); }            /* BLX Rm */
        else if (k == 2) w = 0xFA000000u | (rnd() & 1) << 24 | ((rnd() & 0xFF) - 0x80) & 0xFFFFFF; /* BLX label */
        else w = 0xEA000000u | (k == 4) << 24 | (((rnd() & 0xFF) - 0x80) & 0xFFFFFF);            /* B, BL */
        one(k <= 1 ? "bx_blx" : k == 2 ? "blx_imm" : "b_bl", cpu, 0, w | (k <= 1 || k >= 3 ? cond() << 28 & 0 : 0), &st);
    }
}

#if defined(BI_JIT) && !defined(BI_JIT_MEM)
/* review-jit-hw finding 1: only NZCVQ may reach the host CPSR (bit 24 is the ARM926EJ-S J bit). Every msr cpsr_f
 * in w[0, n) must take its register from an mrs, an `and rN, rX, #0xF8000000` or a load of jit_hflags (which holds
 * mrs values only): the nearest earlier instruction that writes rN is checked. Returns the msr count, -1 = one
 * is unmasked. */
#include <stddef.h>
#include "interp.h"
static int msr_masked(const uint32_t *w, uint32_t n)
{
    int count = 0;
    for (uint32_t i = 0; i < n; i++) {
        if ((w[i] & 0x0FFFFFF0u) != 0x0128F000u) continue;   /* msr cpsr_f, rN */
        uint32_t rn = w[i] & 15;
        int ok = 0;
        for (uint32_t k = i; k-- > 0 && i - k <= 24;) {
            uint32_t x = w[k], rd = (x >> 12) & 15;
            if (rd != rn) continue;
            if (x == (0xE10F0000u | rn << 12)) { ok = 1; break; }                                  /* mrs rN, cpsr */
            if ((x & 0x0FF00000u) == 0x02000000u) {                                               /* and rN, rX, #imm */
                uint32_t v = x & 0xFF, r = (x >> 7) & 0x1E;
                v = r ? (v >> r) | (v << (32 - r)) : v;
                if (!(v & ~0xF8000000u)) { ok = 1; break; }                                       /* imm within NZCVQ */
            }
            if (x == (0xE59B0000u | rn << 12 | (uint32_t) offsetof(interp_cpu_t, jit_hflags))) { ok = 1; break; }
            uint32_t c = (x >> 26) & 3;
            if (c == 0 && (x & 0x01900000u) == 0x01100000u) continue;                             /* tst/teq/cmp/cmn */
            if (c == 1 && !(x & (1u << 20))) continue;                                            /* a store */
            if (c == 0 || c == 1) break;                                                          /* another writer */
        }
        if (!ok) { printf("  unmasked msr cpsr_f, r%u at word %u (%08x)\n", rn, i, w[i]); return -1; }
        count++;
    }
    return count;
}
extern void stub_enter(void);
extern const uint32_t jit_stubs_bytes;
/* the guest's CPSR bits 26:24 set through MSR (register and immediate, cpsr_f and every field mask) and through the
 * loaded state: the JIT's result must still equal the interpreter's, and the emitted MSRs and the stubs' are masked */
static void psr_j(int cpu, int n)
{
    uint32_t code[512];
    int emitted = 0, bad = 0;
    for (int i = 0; i < n; i++) {
        uint32_t k = rnd() % 4, rd = rnd() % 15, w;
        blk_test_cpu_t st;
        state(&st, cpu, 0, modes[rnd() % 7]);
        if (rnd() & 1) st.cpsr |= (1u + rnd() % 7) << 24;                    /* through the state (a state file) */
        if (k == 0) w = 0xE128F000u | rd;                                    /* msr cpsr_f, rd */
        else if (k == 1) w = 0xE328F400u | (1u + rnd() % 7) | (rnd() & 0xF8);  /* msr cpsr_f, #imm with bits 26:24 */
        else if (k == 2) w = 0xE120F000u | (rnd() & 15) << 16 | rd;           /* msr cpsr_<any>, rd */
        else w = 0xE10F0000u | rd << 12;                                     /* mrs rd, cpsr: read back */
        if (k == 0 || k == 2) {
            st.r[rd] = (rnd() & 0xFF000000u) | ((1u + rnd() % 7) << 24) | (st.cpsr & 0xFFFFFFu);
            if ((w >> 16) & 1) st.r[rd] = (st.r[rd] & ~0x3Fu) | modes[rnd() % 7];   /* the control byte: valid, ARM */
        }
        one("msr_j", cpu, 0, w, &st);
        uint32_t nw = blk_test_jit_code(B, cpu, st.r[15], code, 512);
        if (k == 0 || k == 1) { int m = msr_masked(code, nw); if (m < 0) bad++; else emitted += m; }
    }
    CHECK(bad == 0);
    CHECK(emitted > 0);   /* (cpsr_f is translated; the other field masks are C cases) */
    int sm = msr_masked((const uint32_t *) (const void *) stub_enter, jit_stubs_bytes / 4);
    CHECK(sm >= 10);      /* the stubs' msr cpsr_f: stub_enter, stub_fallback, the ARM7 stubs, the slow paths */
    if (cpu == 0) printf("  msr_j: %d emitted msr cpsr_f checked, %d in the stubs\n", emitted, sm);
}
/* stage 3: msr cpsr_c (register and immediate) that sets or clears I and F in the current mode, with IME, IE and IF
 * random (an enabled interrupt pending or not) and the value's other bits as the mode keeps them, or not (a mode or
 * T change, user mode's ignored mode bits): the JIT's in-stub path (stub_msrcf) or its C case against the interpreter,
 * the next event's time (the interrupt irq_check schedules) and Core::globalCycles compared too */
static void msr_c(int cpu, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t mode = modes[rnd() % 7], rd = rnd() % 15, imm = rnd() & 1, w;
        blk_test_cpu_t st;
        state(&st, cpu, 0, mode);
        uint32_t v = (st.cpsr & 0xFF & ~0xC0u) | (rnd() & 0xC0u);
        if ((rnd() & 7) == 0) v = (v & ~0x1Fu) | modes[rnd() % 7];   /* a mode change (the C case) */
        if (mode == 0x10 && (rnd() & 1)) v ^= 0x0Fu;                  /* user mode: its mode bits are ignored */
        if (imm) w = 0xE321F000u | (v & 0xFF);                        /* msr cpsr_c, #v */
        else { w = 0xE121F000u | rd; st.r[rd] = (rv() & ~0xFFu) | v; }   /* msr cpsr_c, rd */
        uint32_t ime = rnd() & 1, ie = rnd() & 0x3F, irf = (rnd() & 1) ? ie & rnd() : 0;
        blk_test_irq_regs(A, cpu, ime, ie, irf);
        blk_test_irq_regs(B, cpu, ime, ie, irf);
        one("msr_c", cpu, 0, w, &st);
        uint32_t ga, gb, ea = blk_test_next_event(A, &ga), eb = blk_test_next_event(B, &gb);
        CHECK(ea == eb && ga == gb);
        if ((ea != eb || ga != gb) && C("msr_c")->printed++ < 4)
            printf("  msr_c: %08x mode %02x ime %u ie %02x if %02x: next event %u / %u, global %u / %u\n", w, mode, ime, ie, irf, ea, eb, ga, gb);
    }
    blk_test_irq_regs(A, cpu, 0, 0, 0);
    blk_test_irq_regs(B, cpu, 0, 0, 0);
}

/* stage 4 step 3: the IRQ path's forms. eret: subs pc, lr, #4 / movs pc, lr / subs pc, rN, #imm / adds pc, rN, #8 (an
 * ALU op into PC with S: stub_eret) in every mode, with SPSRs of every mode (FIQ, USR, SYS, the invalid ones), T and I
 * random and IME / IE / IF random (a pending interrupt that the restore lets in goes to the C case): every bank, the
 * CPSR, the target, the cycles, the next event and Core::globalCycles against the interpreter. ubank: ldmia / stmia
 * rN, {list}^ without PC and writeback (stub*_blkru / blkwu: the user r13 / r14 slots; FIQ and slow runs through
 * jit_c_block's user bank) in every mode, lists with and without r8-r14, runs in main RAM, across a 16 KB page, at
 * unaligned bases and in I/O (the C path) */
static void eret(int cpu, int n)
{
    static const uint32_t all[] = { 0x10, 0x11, 0x12, 0x13, 0x17, 0x1B, 0x1F, 0x14, 0x00, 0x1A };
    for (int i = 0; i < n; i++) {
        uint32_t mode = modes[rnd() % 7], k = rnd() % 4, rn = rnd() % 15, w;
        blk_test_cpu_t st;
        state(&st, cpu, 0, mode);
        for (int s = 0; s < 5; s++) {   /* SPSRs: any mode now and then, T and I random */
            uint32_t m = all[(rnd() & 3) ? rnd() % 7 : 7 + rnd() % 3];
            st.spsr[s] = (rnd() & 0xF80000E0u) | m;
        }
        uint32_t tgt = caddr(cpu) | (rnd() & 3);
        if (k == 0) { w = 0xE25EF004u; st.r[14] = tgt + 4; }                                  /* subs pc, lr, #4 */
        else if (k == 1) { w = 0xE1B0F00Eu; st.r[14] = tgt; }                                 /* movs pc, lr */
        else if (k == 2) { w = 0xE250F000u | rn << 16 | 8; st.r[rn] = tgt + 8; }             /* subs pc, rN, #8 */
        else { w = 0xE290F004u | rn << 16; st.r[rn] = tgt - 4; }                              /* adds pc, rN, #4 */
        if (rnd() & 7) w = (w & 0x0FFFFFFFu) | 0xE0000000u; else w = (w & 0x0FFFFFFFu) | (rnd() % 15) << 28;   /* any condition */
        uint32_t ime = rnd() & 1, ie = rnd() & 0x3F, irf = (rnd() & 1) ? ie & rnd() : 0;
        blk_test_irq_regs(A, cpu, ime, ie, irf);
        blk_test_irq_regs(B, cpu, ime, ie, irf);
        one("eret", cpu, 0, w, &st);
        uint32_t ga, gb, ea = blk_test_next_event(A, &ga), eb = blk_test_next_event(B, &gb);
        CHECK(ea == eb && ga == gb);
        if ((ea != eb || ga != gb) && C("eret")->printed++ < 4)
            printf("  eret: %08x mode %02x ime %u ie %02x if %02x: next event %u / %u, global %u / %u\n", w, mode, ime, ie, irf, ea, eb, ga, gb);
    }
    blk_test_irq_regs(A, cpu, 0, 0, 0);
    blk_test_irq_regs(B, cpu, 0, 0, 0);
}
static void ubank(int cpu, int n)
{
    static const uint32_t lists[] = { 0x7FFF, 0x6000, 0x4000, 0x2000, 0x7F00, 0x1F0F, 0x00FF, 0x6003, 0x5555, 0x2AAA };
    for (int i = 0; i < n; i++) {
        uint32_t p = rnd() & 1, u = rnd() & 1, l = rnd() & 1, rn = rnd() % 15, list = lists[rnd() % 10];
        if (rnd() & 3) list &= rnd() | 0x6000;
        if (!list) list = 0x4000;
        uint32_t wb = !l && (rnd() & 1);                       /* (STM^ with writeback: translated for a base below r8) */
        uint32_t w = 0xE8400000u | p << 24 | u << 23 | wb << 21 | l << 20 | rn << 16 | list;   /* ldm / stm{da,ia,db,ib} rN{!}, {list}^ */
        blk_test_cpu_t st;
        state(&st, cpu, 0, modes[rnd() % 7]);
        uint32_t k = rnd() % 8;
        st.r[rn] = daddr() & ~3u;
        if (k == 1) st.r[rn] = (DATA + 0x4000u) - 8;          /* the run across a 16 KB page */
        if (k == 2) st.r[rn] |= 1 + rnd() % 3;                /* unaligned: the C path */
        if (k == 3) st.r[rn] = 0x04000010u;                   /* I/O (the 2D scroll registers): the C path */
        one(l ? "ubank_ldm" : "ubank_stm", cpu, 0, w, &st);
    }
}

/* stage 3 step 5: msr cpsr_c that changes the mode (stub_msrcf's bank swap; FIQ, invalid modes and a pending
 * interrupt with I cleared go to the C case; every bank and r13/r14 compared after it), and mrs/msr of the SPSR
 * (stub_mrs_spsr / stub_msr_spsr) in every mode, any field mask, any condition */
static void msr_mode(int cpu, int n)
{
    static const uint32_t all[] = { 0x10, 0x11, 0x12, 0x13, 0x17, 0x1B, 0x1F, 0x14, 0x00, 0x1A };
    for (int i = 0; i < n; i++) {
        uint32_t mode = modes[rnd() % 7], k = rnd() % 4, rd = rnd() % 15, w;
        blk_test_cpu_t st;
        state(&st, cpu, 0, mode);
        if (k <= 1) {   /* msr cpsr_c, #v / rd */
            uint32_t v = (rnd() & 0xC0u) | all[(rnd() & 3) ? rnd() % 7 : 7 + rnd() % 3];
            if (k == 0) w = 0xE321F000u | v; else { w = 0xE121F000u | rd; st.r[rd] = (rv() & ~0xFFu) | v; }
            uint32_t ime = rnd() & 1, ie = rnd() & 0x3F, irf = (rnd() & 1) ? ie & rnd() : 0;
            blk_test_irq_regs(A, cpu, ime, ie, irf);
            blk_test_irq_regs(B, cpu, ime, ie, irf);
            one("msr_mode", cpu, 0, w, &st);
            uint32_t ga, gb, ea = blk_test_next_event(A, &ga), eb = blk_test_next_event(B, &gb);
            CHECK(ea == eb && ga == gb);
        } else if (k == 2) {   /* mrs rd, spsr */
            one("mrs_spsr", cpu, 0, (cond() << 28) | 0x014F0000u | rd << 12, &st);
        } else {   /* msr spsr_<fields>, rd / #imm */
            uint32_t fm = rnd() & 15;
            if (rnd() & 1) { w = (cond() << 28) | 0x0160F000u | fm << 16 | rd; st.r[rd] = rv(); }
            else w = (cond() << 28) | 0x0360F000u | fm << 16 | (rnd() & 0xFFF);
            one("msr_spsr", cpu, 0, w, &st);
        }
    }
    blk_test_irq_regs(A, cpu, 0, 0, 0);
    blk_test_irq_regs(B, cpu, 0, 0, 0);
}

/* review-jit2-hw finding 3: QADD/QSUB/QDADD/QDSUB with their should-be-zero bits 11:8 set (NooDS runs them as Q ops):
 * the same result as the interpreter, and no emitted Q instruction carries those bits (UNPREDICTABLE on the host) */
static void q_sbz(int cpu, int n)
{
    uint32_t code[512];
    int seen = 0, bad = 0;
    for (int i = 0; i < n; i++) {
        uint32_t rd = rnd() % 15, rn = rnd() % 15, rm = rnd() % 15, sbz = 1u + rnd() % 15;
        uint32_t w = 0x01000050u | (rnd() & 3) << 21 | rn << 16 | rd << 12 | sbz << 8 | rm | cond() << 28;
        blk_test_cpu_t st;
        state(&st, cpu, 0, modes[rnd() % 7]);
        if (rnd() & 1) st.r[rm] = 0x7FFFFFF0u + (rnd() & 31);   /* near saturation */
        one("q_sbz", cpu, 0, w, &st);
        uint32_t nw = blk_test_jit_code(B, cpu, st.r[15], code, 512);
        for (uint32_t k = 0; k < nw; k++) {
            if ((code[k] & 0x0F9000F0u) != 0x01000050u) continue;   /* a Q op */
            seen++;
            if (code[k] & 0x00000F00u) { bad++; if (bad < 4) printf("  q_sbz: emitted %08x for %08x\n", code[k], w); }
        }
    }
    CHECK(bad == 0);
    CHECK(cpu == 1 || seen > 0);   /* (the ARM7 has no Q ops: the interpreter's) */
}
#endif

static void swi(int cpu, int n)
{
    static const uint32_t ok[] = { 0x03, 0x09, 0x0D, 0x0E, 0x0B, 0x0C, 0x1F };
    for (int i = 0; i < n; i++) {
        uint32_t f = ok[rnd() % 7], thumb = rnd() & 1;
        blk_test_cpu_t st;
        state(&st, cpu, (int) thumb, modes[rnd() % 7]);
        st.r[0] = rnd() & 0xFF; st.r[1] = rnd() | 1;
        if (f == 0x0E) { st.r[1] = daddr(); st.r[2] = rnd() & 0x3E; }
        if (f == 0x0B || f == 0x0C) { st.r[0] = daddr() & ~3u; st.r[1] = daddr() & ~3u; st.r[2] = (rnd() & 0x1F) | (rnd() & 1) << 24 | (rnd() & 1) << 26; }
        one("swi_hle", cpu, (int) thumb, thumb ? 0xDF00u | f : 0xEF000000u | f << 16, &st);
    }
}

static void undef_space(int cpu, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t k = rnd() % 4, w;
        if (k == 0) w = 0xE6000010u | (rnd() & 0x01FFFFEFu);          /* media/undefined */
        else if (k == 1) w = 0xEE000000u | (rnd() & 0x00FFFFEFu);      /* CDP */
        else if (k == 2) w = 0xEC000000u | (rnd() & 0x01FFFFFFu);      /* LDC/STC */
        else w = 0xF5D0F000u | (rnd() & 0xFFF);                        /* PLD (cond NV) */
        blk_test_cpu_t st;
        state(&st, cpu, 0, modes[rnd() % 7]);
        st.r[14] = caddr(cpu);   /* DLDI-patched ROMs return through LR from the reserved space (handleReserved) */
        if (k == 2) continue;   /* LDC/STC: NooDS decodes some as unknown, some not at all; covered by the table check */
        one("undef_cop", cpu, 0, w, &st);
    }
}

static void cp15(int n)
{
    static const uint32_t reads[] = { 0xEE100F10u, 0xEE100F30u, 0xEE110F10u, 0xEE190F11u, 0xEE190F31u, 0xEE1D0F30u };
    for (int i = 0; i < n; i++) {
        blk_test_cpu_t st;
        state(&st, 0, 0, modes[rnd() % 7]);
        uint32_t rd = rnd() % 15;
        if (rnd() & 1) one("mrc", 0, 0, reads[rnd() % 6] | rd << 12, &st);
        else one("mcr", 0, 0, 0xEE0D0F30u | rd << 12, &st);   /* trace process ID */
        {   /* stage 3 step 6: the c7 cache operations (the JIT translates them as the time store alone), any condition;
             * wait for interrupt (c7,c0,4 / c7,c8,2) stays a C case and is not run here (it halts the ARM9) */
            static const uint32_t c7[] = { 0xEE070F15u, 0xEE070F35u, 0xEE070F16u, 0xEE070F36u, 0xEE070F3Au, 0xEE070F9Au,
                                           0xEE070F5Au, 0xEE070F3Eu, 0xEE070F3Du, 0xEE070F1Eu };
            uint32_t c = cond();
            one("mcr7", 0, 0, c << 28 | (c7[rnd() % 10] & 0x0FFFFFFFu) | rd << 12, &st);
        }
        one("mrc_arm7", 1, 0, reads[rnd() % 6] | rd << 12, &st);
    }
}

/* every Thumb halfword with registers pointing into the data area (branch registers into the code area) */
static void thumb_all(int cpu)
{
    for (uint32_t h = 0; h < 0x10000; h++) {
        if ((h >> 8) == 0xDF) { uint32_t c = h & 0xFF; if (c != 3 && c != 9 && c != 0xD && c != 0x1F) continue; }
        blk_test_cpu_t st;
        state(&st, cpu, 1, modes[rnd() % 7]);
        for (int r = 0; r < 13; r++) st.r[r] = (rnd() & 3) ? daddr() : rnd() & 0x3F;
        st.r[13] = daddr() & ~3u;
        st.r[14] = caddr(cpu) | 1;
        if ((h & 0xFF00) == 0x4700 || (h & 0xFC00) == 0x4400) {     /* BX/BLX/hi-register ops: a code address */
            uint32_t rm = (h >> 3) & 15;
            if (rm < 15) st.r[rm] = caddr(cpu) | (rnd() & 1);
            if ((h & 0xFF00) != 0x4700) { uint32_t rd = (h & 7) | (h >> 4 & 8); if (rd == 15) st.r[rm] = 8 + (rnd() & 0x3E); }
        }
        if ((h >> 8) == 0xDF && (h & 0xFF) == 9) st.r[1] |= 1;
        one(h >= 0xE800 ? "thumb_bl" : "thumb", cpu, 1, h, &st);
    }
}

/* the IRQ path: HLE entry (handleHleIrq), the handler's BX LR to the HLE return word, finishHleIrq */
static void irq(int cpu, int n)
{
    for (int i = 0; i < n; i++) {
        blk_test_cpu_t st;
        int thumb = rnd() & 1;
        state(&st, cpu, thumb, (rnd() & 1) ? 0x1Fu : 0x13u);
        st.cpsr &= ~0x80u;
        uint32_t handler = caddr(cpu) & ~3u, vec = cpu ? 0x03FFFFFCu : 0;
        void *cs[2] = { A, B };
        blk_test_cpu_t r0;
        blk_test_get(A, 0, &r0);
        for (int k = 0; k < 2; k++) {
            blk_test_set(cs[k], cpu, &st);
            if (!cpu) vec = 0x027C0000u + 0x3FFC;   /* replaced below by the DTCM address read through CP15 */
        }
        /* the DTCM vector: read the DTCM base with an MRC on a scratch state */
        if (!cpu) {
            blk_test_cpu_t t = st;
            t.cpsr = 0x1F; t.r[15] = CODE9 + 0x700;
            put_code(0, t.r[15], 0, 0xEE190F11u);   /* mrc p15,0,r0,c9,c1,0 */
            blk_test_set(A, 0, &t); blk_test_step(A, 0); blk_test_get(A, 0, &t);
            vec = (t.r[0] & 0xFFFFF000u) + 0x3FFC;
        }
        for (int k = 0; k < 2; k++) {
            blk_test_write(cs[k], cpu, vec, 4, handler);
            blk_test_write(cs[k], cpu, handler, 4, 0xE12FFF1Eu);   /* bx lr */
            blk_test_set(cs[k], cpu, &st);
            blk_test_irq_regs(cs[k], cpu, 1, 1, 1);
            blk_test_task(cs[k], 17 + cpu);                          /* ARM9_INTERRUPT / ARM7_INTERRUPT */
        }
        blk_test_cpu_t a, b;
        const char *why;
        for (int step = 0; step < 3; step++) {
            blk_test_get(A, cpu, &a); blk_test_get(B, cpu, &b);
            C("irq_hle")->cases++;
            int ok = same(&a, &b, &why);
            CHECK(ok);
            if (!ok) { if (C("irq_hle")->fail++ < 4) printf("  mismatch irq ARM%d step %d (%s) pc %08x/%08x\n", cpu ? 7 : 9, step, why, a.r[15], b.r[15]); break; }
            uint32_t ca = blk_test_step(A, cpu), cb = blk_test_step(B, cpu);
            CHECK_EQ_U32(ca, cb);
        }
        for (int k = 0; k < 2; k++) blk_test_irq_regs(cs[k], cpu, 0, 0, 0);
    }
}

#if !defined(BI_JIT) && defined(HAVE_MELONDS_ORACLE)
/* register-only ARM classes against melonDS (ARMv5TE); NooDS's own behaviour where it differs is counted apart */
static void melon(int n)
{
    uint32_t cases = 0, diff = 0, quirk = 0;
    for (int i = 0; i < n; i++) {
        uint32_t k = rnd() % 6, w, rd = rnd() % 15, rn = rnd() % 15, rm = rnd() % 15, rs = rnd() % 15;
        uint32_t op = rnd() & 15, s = (op >= 8 && op <= 11) ? 1 : rnd() & 1;
        if (k <= 1) {
            w = cond() << 28 | op << 21 | s << 20 | rn << 16 | rd << 12;
            if (k == 0) w |= 1u << 25 | (rnd() & 0xFFF);
            else if (rnd() & 1) w |= rm | (rnd() & 3) << 5 | (rnd() & 31) << 7;
            else w |= rm | 1u << 4 | (rnd() & 3) << 5 | rs << 8;
        } else if (k == 2) { w = 0xE0000090u | (rnd() & 3) << 20 | rd << 16 | rn << 12 | rs << 8 | rm; }
        else if (k == 3) { if (rd == rn) continue; w = 0xE0800090u | (rnd() & 7) << 20 | rd << 16 | rn << 12 | rs << 8 | rm; }
        else if (k == 4) { w = 0xE1000050u | (rnd() & 3) << 21 | rn << 16 | rd << 12 | rm; }
        else { uint32_t o = rnd() & 3; if (o == 2 && rd == rn) continue; w = 0xE1000080u | o << 21 | rd << 16 | rn << 12 | rs << 8 | (rnd() & 3) << 5 | rm; }
        blk_test_cpu_t st;
        state(&st, 0, 0, 0x1F);
        st.cpsr &= ~0x08000000u;
        put_code(0, st.r[15], 0, w);
        blk_test_set(B, 0, &st);
        blk_test_step(B, 0);
        blk_test_cpu_t r;
        blk_test_get(B, 0, &r);
        mel_state_t m;
        memset(&m, 0, sizeof m);
        for (int j = 0; j < 15; j++) m.r[j] = st.r[j];
        m.r[15] = st.r[15] + 8;
        m.cpsr = st.cpsr;
        mel_arm(w, &m);
        cases++;
        int eq = !memcmp(m.r, r.r, 15 * 4) && !((m.cpsr ^ r.cpsr) & 0xF8000000u);
        /* NooDS's RSCS clears only N and Z and ORs in C and V (interpreter_alu.cpp rscs) */
        int is_rscs = k <= 1 && op == 7 && s;
        if (!eq && is_rscs) { quirk++; continue; }
        if (!eq) { diff++; if (diff < 12) printf("  melonDS differs: %08x cpsr %08x/%08x\n", w, m.cpsr, r.cpsr); }
    }
    printf("  melonDS register-only classes: %u cases, %u differ, %u NooDS RSCS-flag cases set apart\n", cases, diff, quirk);
    CHECK_EQ_U32(diff, 0);
}

#endif

#ifdef BI_JIT_MEM
/* jit_mem (ARM, tests/suites/jit_mem): every load and store form through the JIT's stubs themselves (the store log
 * is off, so stores take the assembler fast paths) at every alignment and at the 16 KB page edges of every region,
 * against the block interpreter: the registers after it, the slow-path counter (an access is fast in the stub
 * exactly when the interpreter's is), and the memory around the address read back on both cores. */
static void mem_region(const char *name, int cpu, uint32_t base, int readback)
{
    static const uint32_t insns[] = {
        0xE5910000u, 0xE5D10000u, 0xE1D100B0u, 0xE1D100D0u, 0xE1D100F0u,   /* ldr ldrb ldrh ldrsb ldrsh r0,[r1] */
        0xE5810000u, 0xE5C10000u, 0xE1C100B0u,                             /* str strb strh r0,[r1] */
        0xE7910002u, 0xE7810102u,                                          /* ldr r0,[r1,r2]; str r0,[r1,r2,lsl #2] */
        0xE4910004u, 0xE5A10004u, 0xE0C100B2u,                             /* ldr r0,[r1],#4; str r0,[r1,#4]!; strh r0,[r1],#2 */
        0xE8910070u, 0xE8810070u, 0xE9310070u, 0xE9210070u,                /* ldmia/stmia r1,{r4-r6}; ldmdb/stmdb r1!,{r4-r6} */
        0xE89100FFu, 0xE8A1C0F0u };                                        /* ldmia r1,{r0-r7}; stmia r1!,{r4-r7,lr,pc} */
    static const uint32_t offs[] = { 0, 1, 2, 3, 0x3FF4, 0x3FF9, 0x3FFC, 0x3FFE, 0x3FFF, 0x4000, 0x7FFD };
    static const uint16_t thumbs[] = { 0xB4F0, 0xBCF0, 0x6808, 0x6008, 0x8808, 0x7008, 0xC870, 0xC170 };   /* push pop ldr str ldrh strb ldmia stmia */
    for (unsigned o = 0; o < sizeof offs / sizeof offs[0]; o++) {
        for (unsigned k = 0; k < sizeof insns / sizeof insns[0] + sizeof thumbs / sizeof thumbs[0]; k++) {
            int thumb = k >= sizeof insns / sizeof insns[0];
            uint32_t w = thumb ? thumbs[k - sizeof insns / sizeof insns[0]] : insns[k];
            if (!w) continue;
            blk_test_cpu_t st;
            state(&st, cpu, thumb, 0x1F);
            uint32_t a = base + offs[o];
            st.r[1] = a; st.r[13] = a; st.usr[13] = a; st.r[2] = 4; st.r[0] = 0xA1B2C3D4u + k; st.r[4] = 0x11223344u; st.r[5] = 0x55667788u ^ k;
            uint64_t sa0 = blk_test_slow(A, cpu), sb0 = blk_test_slow(B, cpu);
            one(name, cpu, thumb, w, &st);
            CHECK_EQ_U32((uint32_t) (blk_test_slow(A, cpu) - sa0), (uint32_t) (blk_test_slow(B, cpu) - sb0));
            if (readback) {
                int eq = 1;
                for (uint32_t x = (a & ~3u) - 16; x != (a & ~3u) + 48; x += 4) eq &= blk_test_read(A, cpu, x, 4) == blk_test_read(B, cpu, x, 4);
                CHECK(eq);
            }
        }
    }
}
/* LDR[EQ] rN,[rN]: the patched call must still take the address from the
 * pin. Exercise the inline IME, GXSTAT handler and DMA family returns.
 * The first call takes the slow path and patches the site exactly once.
 * Keep that same translation through RAM misses and a skipped LDREQ. */
static void mem_pinned_io(uint32_t r, uint32_t pc)
{
    static const uint32_t io[] = { 0x04000208u, 0x04000600u, 0x040000B8u };
    const uint32_t ram = DATA + 0x2400;
    blk_test_write(A, 0, ram, 4, 0xA1B2C3D4u);
    blk_test_write(B, 0, ram, 4, 0xA1B2C3D4u);
    cls_t *test = C("pinned io");
    for (unsigned k = 0; k < 6; k++) {
        uint32_t a = io[k % 3], w = (k < 3 ? 0xE5900000u : 0x05900000u) | r << 16 | r << 12;
        /* Also hit DMA3CNT with the thunk made for DMA0CNT. */
        uint32_t addr[] = { a, a, ram, ram + 1, ram + 2, ram + 3, a, k % 3 == 2 ? 0x040000DCu : a };
        uint32_t plain = 0;
        for (unsigned on = 0; on < 2; on++) {
            nds_jit_memreg = on ? 63 : 0;
            uint32_t site = pc + 32 * k + 16 * on;
            put_code(0, site, 0, w);
            uint32_t before = blk_test_jit_thunks(B, 0);
            for (unsigned t = 0; t < sizeof addr / sizeof addr[0]; t++) {
                blk_test_cpu_t st;
                state(&st, 0, 0, 0x1F);
                st.r[15] = site;
                st.r[r] = addr[t];
                if (k >= 3) {
                    if (t == 6) st.cpsr &= ~0x40000000u;
                    else st.cpsr |= 0x40000000u;
                }
                uint64_t slow = blk_test_slow(B, 0);
                one_run(test, test->name, 0, 0, w, &st);
                CHECK_EQ_U32(blk_test_jit_thunks(B, 0) - before, 1);
                CHECK_EQ_U32((uint32_t) (blk_test_slow(B, 0) - slow), t == 0);
                if (!t) {
                    uint32_t code[32], n = blk_test_jit_code(B, 0, site, code, 32);
                    CHECK(n > 0 && n < 32);
                    if (!on) plain = n;
                    else CHECK_EQ_U32(n + 2, plain);   /* no address or result MOV in the block */
                }
            }
        }
    }
}

/* Pinned scalar transfers: check the emitted length as well as the result.
 * Each mask has its own sites. First cover ordinary slow I/O returns
 * with logging on, then patch separate sites with direct I/O enabled.
 * Store-base aliasing must capture the old value before post-indexing. */
static void mem_pinned(void)
{
    static const uint32_t regs[] = { 0, 1, 2, 3, 4, 5, 14 };
    static const uint32_t ops[] = { 0xE5980000u, 0xE1D800B0u, 0xE5D80000u, 0xE5880000u };
    int saved = nds_jit_memreg;
    uint32_t lens[5][7];
    for (unsigned on = 0; on < 2; on++) {
        nds_jit_memreg = on ? 15 : 0;
        for (unsigned i = 0; i < 7; i++) {
            uint32_t r = regs[i], pc = CODE9 + 0x18000 + on * 0x1000 + i * 0x100;
            for (unsigned k = 0; k < 5; k++) {
                uint32_t w = (k == 4 ? 0xE5900000u | (r << 16) : ops[k]) | (r << 12);
                for (unsigned t = 0; t < 7; t++) {
                    blk_test_cpu_t st;
                    state(&st, 0, 0, 0x1F);
                    st.r[15] = pc + k * 16;
                    st.r[8] = t < 2 || t == 6 ? (k ? 0x04000208u : 0x04000600u) : DATA + 0x1800 + t;
                    st.r[r] = t < 2 || t == 6 ? 0 : 0xC0A0B000u + 16 * i + t;
                    if (k == 4) st.r[r] = st.r[8];   /* ldr rN,[rN] enters at the preceding mov */
                    one("pinned", 0, 0, w, &st);
                    if (k == 3 && t >= 2 && t < 6)
                        CHECK_EQ_U32(blk_test_read(B, 0, st.r[8] & ~3u, 4), st.r[r]);
                    if (!t) {
                        uint32_t code[32], n = blk_test_jit_code(B, 0, st.r[15], code, 32);
                        CHECK(n > 0 && n < 32);
                        if (!on) lens[k][i] = n;
                        else CHECK_EQ_U32(n + (k == 4 ? 2u : 1u), lens[k][i]);
                    }
                }
            }
            for (unsigned k = 0; k < 4; k++) {
                blk_test_cpu_t st;
                state(&st, 0, 0, 0x1F);
                st.r[15] = pc + 0x80 + k * 16;
                st.r[r] = DATA + 0x2000 + 16 * i + 4 * k;
                uint32_t op = k == 0 ? 0xE4800004u : k == 1 ? 0xE5A00004u : k == 2 ? 0xE6800000u | r : 0xE4900004u;
                one("pinned", 0, 0, op | (r << 16) | (r << 12), &st);
                if (k != 3) CHECK_EQ_U32(blk_test_read(B, 0, st.r[r] + (k == 1 ? 4u : 0u), 4), st.r[r]);
            }
        }
    }
    blk_test_jit_iod(B, 0);   /* store logging disables direct I/O and thunk creation */
    for (unsigned i = 0; i < 7; i++) mem_pinned_io(regs[i], CODE9 + 0x1B000 + i * 0x100);
    blk_test_jit_iod(B, 1);
    nds_jit_memreg = saved;
}

static void mem_sweep(void)
{
    /* ARM9: ITCM and a mirror, main RAM and a mirror, the DTCM (direct boot's), shared WRAM, I/O, palette, VRAM
     * (BG, LCDC), OAM, the GBA slot, unmapped, the BIOS page, the top of the address space */
    static const struct { const char *n; uint32_t a; int rb; } r9[] = {
        { "mem9 itcm", 0x00000100, 1 }, { "mem9 itcm mirror", 0x01FF8100, 1 }, { "mem9 main", 0x02200000, 1 },
        { "mem9 main mirror", 0x02A00000, 1 }, { "mem9 dtcm", 0x027C0100, 1 }, { "mem9 dtcm high", 0x0B000000, 1 },
        { "mem9 wram", 0x03000000, 1 }, { "mem9 wram mirror", 0x037F8000, 1 }, { "mem9 io", 0x04000010, 0 },
        { "mem9 io ime", 0x04000208, 0 }, { "mem9 palette", 0x05000000, 1 }, { "mem9 vram bg", 0x06000000, 1 },
        { "mem9 vram lcdc", 0x06800000, 1 }, { "mem9 oam", 0x07000000, 1 }, { "mem9 gba", 0x08000000, 0 },
        { "mem9 unmapped", 0x0C000000, 0 }, { "mem9 high", 0x10000000, 0 }, { "mem9 bios", 0xFFFF0000, 0 },
        { "mem9 top", 0xFFFFC000, 0 } };
    static const struct { const char *n; uint32_t a; int rb; } r7[] = {
        { "mem7 bios", 0x00000100, 0 }, { "mem7 main", 0x02210000, 1 }, { "mem7 wram", 0x03000000, 1 },
        { "mem7 wram7", 0x03800000, 1 }, { "mem7 wram7 mirror", 0x03FF8000, 1 }, { "mem7 io", 0x04000010, 0 },
        { "mem7 io ime", 0x04000208, 0 }, { "mem7 wifi", 0x04804000, 0 }, { "mem7 vram", 0x06000000, 1 },
        { "mem7 gba", 0x08000000, 0 }, { "mem7 table end", 0x0FFFC000, 0 }, { "mem7 high", 0x10000000, 0 },
        { "mem7 top", 0xFFFFC000, 0 } };
    for (unsigned i = 0; i < sizeof r9 / sizeof r9[0]; i++) mem_region(r9[i].n, 0, r9[i].a, r9[i].rb);
    for (unsigned i = 0; i < sizeof r7 / sizeof r7[0]; i++) mem_region(r7[i].n, 1, r7[i].a, r7[i].rb);
    /* An out-of-range ARM7 store must leave its writable low-28-bit alias untouched for
     * every upper nibble, store width and guest flag bit. */
    {
        const uint32_t low = 0x02210024u, sentinel = 0xa1b2c3d4u;
        const uint32_t store[] = { 0xE5810000u, 0xE1C100B0u, 0xE5C10000u };   /* str, strh, strb */
        blk_test_write(A, 1, low, 4, sentinel);
        blk_test_write(B, 1, low, 4, sentinel);
        CHECK_EQ_U32((uint32_t) blk_test_tlb_entry(B, 1, low, 1) & 7u, 0);
        for (uint32_t flags = 0; flags < 32; flags++) {
            for (unsigned k = 0; k < sizeof store / sizeof store[0]; k++) {
                blk_test_cpu_t st;
                state(&st, 1, 0, 0x1F);
                st.cpsr = (st.cpsr & 0x07ffffffu) | (flags << 27);
                st.r[0] = 0x10203040u;
                st.r[1] = ((1u + flags % 15) << 28) | low | (flags & 3u);
                one("mem7 high", 1, 0, store[k], &st);
                CHECK_EQ_U32(blk_test_read(B, 1, low, 4), sentinel);
            }
        }
    }
    /* the regions again after the remaps that move them: WRAMCNT 0-3, VRAM banks mapped */
    for (uint32_t wc = 0; wc < 4; wc++) {
        blk_test_write(A, 0, 0x04000247u, 1, wc); blk_test_write(B, 0, 0x04000247u, 1, wc);
        mem_region("mem9 wram wramcnt", 0, 0x03000000, 1);
        mem_region("mem7 wram wramcnt", 1, 0x03000000, 1);
    }
    for (uint32_t k = 0; k < 2; k++) {
        blk_test_write(A, 0, 0x04000240u, 1, k ? 0x81 : 0x80); blk_test_write(B, 0, 0x04000240u, 1, k ? 0x81 : 0x80);
        mem_region("mem9 vram remapped", 0, 0x06000000, 1);
        mem_region("mem9 lcdc remapped", 0, 0x06800000, 1);
    }
}

/* stage 2: the I/O registers translated code reaches without Memory's layers (interp_glue.cpp jit_io_read /
 * jit_io_write) against interp_g_read / interp_g_write on the other core: every served register and width, reads
 * after random writes (in a mixed order, so the devices' side effects compare too: DIV/SQRT results, IRQ requests,
 * the geometry FIFO's status), the slice-ending flag, the slow-access counters, the TLB entries, and the whole state
 * file at the end. The forms the direct path does not serve (other widths, unaligned) must take the old one. */
extern uint32_t blk_test_io(void *p, int cpu, uint32_t a, int size, uint32_t v, int write, int direct, int *served);
static void io_direct(void)
{
    static const struct { uint32_t a; uint8_t cpu, size, w; } reg[] = {
        { 0x4000208, 0, 1, 1 }, { 0x4000208, 0, 2, 1 }, { 0x4000208, 0, 4, 1 }, { 0x4000210, 0, 4, 1 }, { 0x4000214, 0, 4, 1 },
        { 0x40001A4, 0, 4, 0 }, { 0x4000280, 0, 2, 1 }, { 0x4000290, 0, 4, 1 }, { 0x4000294, 0, 4, 1 }, { 0x4000298, 0, 4, 1 },
        { 0x400029C, 0, 4, 1 }, { 0x40002A0, 0, 4, 0 }, { 0x40002A4, 0, 4, 0 }, { 0x40002A8, 0, 4, 0 }, { 0x40002AC, 0, 4, 0 },
        { 0x40002B0, 0, 2, 1 }, { 0x40002B4, 0, 4, 0 }, { 0x40002B8, 0, 4, 1 }, { 0x40002BC, 0, 4, 1 }, { 0x4000600, 0, 4, 0 },
        { 0x4000400, 0, 4, 2 }, { 0x4000004, 0, 2, 0 }, { 0x4000006, 0, 2, 0 }, { 0x4000130, 0, 2, 0 }, { 0x4000180, 0, 2, 0 },
        { 0x4000184, 0, 2, 0 }, { 0x4000100, 0, 2, 0 }, { 0x4000102, 0, 2, 0 }, { 0x400010C, 0, 2, 0 }, { 0x400010E, 0, 2, 0 },
        { 0x4000208, 1, 1, 1 }, { 0x4000208, 1, 2, 1 }, { 0x4000208, 1, 4, 1 }, { 0x4000210, 1, 4, 1 }, { 0x4000214, 1, 4, 1 },
        { 0x40001A4, 1, 4, 0 }, { 0x4000004, 1, 2, 0 }, { 0x4000006, 1, 2, 0 }, { 0x4000180, 1, 2, 0 }, { 0x4000184, 1, 2, 0 },
        { 0x4000104, 1, 2, 0 }, { 0x4000106, 1, 2, 0 }, { 0x4000130, 1, 2, 0 },
        { 0x4000404, 0, 4, 2 }, { 0x4000420, 0, 4, 2 }, { 0x400043C, 0, 4, 2 },     /* (stage 3: GXFIFO's mirrors) */
        /* stage 5 step 2: DMA SAD / DAD / CNT of both CPUs, the geometry command ports, GXSTAT's store, CLIPMTX / VECMTX */
        { 0x40000B0, 0, 4, 1 }, { 0x40000B4, 0, 4, 1 }, { 0x40000B8, 0, 4, 1 }, { 0x40000D4, 0, 4, 1 },
        { 0x40000D8, 0, 4, 1 }, { 0x40000DC, 0, 4, 1 }, { 0x40000C4, 1, 4, 1 }, { 0x40000DC, 1, 4, 1 },
        { 0x4000440, 0, 4, 2 }, { 0x4000454, 0, 4, 2 }, { 0x4000488, 0, 4, 2 }, { 0x4000490, 0, 4, 2 },
        { 0x40004A4, 0, 4, 2 }, { 0x4000500, 0, 4, 2 }, { 0x4000504, 0, 4, 2 }, { 0x4000600, 0, 4, 1 },
        { 0x4000640, 0, 4, 0 }, { 0x400067C, 0, 4, 0 }, { 0x4000680, 0, 4, 0 }, { 0x40006A0, 0, 4, 0 } };
    /* not served: other widths / alignments, which must go the old way and still agree */
    static const struct { uint32_t a; uint8_t cpu, size; } other[] = {
        { 0x4000210, 0, 2 }, { 0x4000212, 0, 2 }, { 0x4000004, 0, 4 }, { 0x4000290, 0, 2 }, { 0x40002A2, 0, 2 },
        { 0x4000100, 0, 4 }, { 0x4000214, 1, 2 }, { 0x4000404, 1, 4 }, { 0x4000290, 1, 4 }, { 0x4000280, 0, 4 },
        { 0x4000474, 0, 4 }, { 0x40000DE, 0, 2 }, { 0x4000600, 0, 2 } };   /* (stage 5: 0x4000440 is served now; dec05
                                     * arm7-io: the ARM7's 0x4000400 word too, SOUND0CNT: io_sound7 has the ARM7's sound) */
    const unsigned nreg = sizeof reg / sizeof reg[0], noth = sizeof other / sizeof other[0];
    int bad = 0, served_bad = 0;
    for (int round = 0; round < 400; round++) {
        unsigned k = rnd() % nreg;
        int sa, sb;
        uint32_t v = rnd();
        if (reg[k].w == 2) v = (rnd() & 1) ? 0x11 + (rnd() % 0x30) : rnd();   /* GXFIFO: packed commands, or noise */
        if (reg[k].a == 0x4000214) v &= 0x00200000u;   /* (IF: acknowledge one rarely-used bit only) */
        if (reg[k].w == 2 || (reg[k].w && (rnd() & 1))) {   /* (2: write-only) */
            blk_test_io(A, reg[k].cpu, reg[k].a, reg[k].size, v, 1, 0, &sa);
            blk_test_io(B, reg[k].cpu, reg[k].a, reg[k].size, v, 1, 1, &sb);
        } else {
            uint32_t ra = blk_test_io(A, reg[k].cpu, reg[k].a, reg[k].size, 0, 0, 0, &sa);
            uint32_t rb = blk_test_io(B, reg[k].cpu, reg[k].a, reg[k].size, 0, 0, 1, &sb);
            if (ra != rb) { if (bad++ < 4) printf("  io direct: ARM%d read %08x/%u: %08x vs %08x\n", reg[k].cpu ? 7 : 9, reg[k].a, reg[k].size, ra, rb); }
        }
        if (!(sb & 1) && served_bad++ < 4) printf("  io direct: ARM%d %08x/%u not served\n", reg[k].cpu ? 7 : 9, reg[k].a, reg[k].size);
        if ((sa ^ sb) & 2) { if (bad++ < 4) printf("  io direct: ARM%d %08x/%u: slice end %d vs %d\n", reg[k].cpu ? 7 : 9, reg[k].a, reg[k].size, sa >> 1, sb >> 1); }
        unsigned o = rnd() % noth;
        uint32_t ra = blk_test_io(A, other[o].cpu, other[o].a, other[o].size, 0, 0, 0, &sa);
        uint32_t rb = blk_test_io(B, other[o].cpu, other[o].a, other[o].size, 0, 0, 1, &sb);
        if (ra != rb || (sb & 1)) { if (bad++ < 4) printf("  io direct: ARM%d other %08x/%u: %08x vs %08x served %d\n", other[o].cpu ? 7 : 9, other[o].a, other[o].size, ra, rb, sb & 1); }
    }
    for (unsigned k = 0; k < nreg; k++) {   /* every served register read once more, and the counters */
        int sa, sb;
        if (reg[k].w == 2) continue;
        uint32_t ra = blk_test_io(A, reg[k].cpu, reg[k].a, reg[k].size, 0, 0, 0, &sa);
        uint32_t rb = blk_test_io(B, reg[k].cpu, reg[k].a, reg[k].size, 0, 0, 1, &sb);
        if (ra != rb) { if (bad++ < 8) printf("  io direct: ARM%d final read %08x/%u: %08x vs %08x\n", reg[k].cpu ? 7 : 9, reg[k].a, reg[k].size, ra, rb); }
        if (!(sb & 1)) served_bad++;
        CHECK_EQ_U32((uint32_t) blk_test_tlb_entry(A, reg[k].cpu, reg[k].a, 0), (uint32_t) blk_test_tlb_entry(B, reg[k].cpu, reg[k].a, 0));
    }
    for (int cpu = 0; cpu < 2; cpu++) CHECK(blk_test_slow(A, cpu) == blk_test_slow(B, cpu));
    CHECK_EQ_U32((uint32_t) bad, 0);
    CHECK_EQ_U32((uint32_t) served_bad, 0);
    CHECK(blk_test_state_save(A, "build/tests/jit_mem_io_a.state") == 0 && blk_test_state_save(B, "build/tests/jit_mem_io_b.state") == 0);
    FILE *fa = fopen("build/tests/jit_mem_io_a.state", "rb"), *fb = fopen("build/tests/jit_mem_io_b.state", "rb");
    int same_state = fa && fb;
    for (int ca = 0, cb = 0; same_state && (ca != EOF || cb != EOF);) { ca = fgetc(fa); cb = fgetc(fb); if (ca != cb) same_state = 0; }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    CHECK(same_state);
    printf("  io direct: %u served register forms, %u others: %s\n", nreg, noth, bad || served_bad || !same_state ? "DIFFER" : "the same both ways");
}

/* stage 3: per-site I/O thunks (jit.c jit_thunk_try). Each register form a thunk serves is one instruction at its own
 * address, run again and again on both cores with the store log off on the JIT core (the direct path on): the first
 * run makes the thunk, the next ones go through it (the time written, the budget, the flags, the value, the other
 * registers and the cycles against the interpreter), some with an address the thunk was not made for (its miss path:
 * main RAM, an unserved I/O register). A running timer reads the time. Then the DTCM over the I/O page (CP15 c9):
 * the thunks of that page must be undone (the accesses go to the DTCM on both cores), and the DTCM back. At the end
 * the state files must be the same. */
static void io_thunk(void)
{
    static const struct { uint32_t a; uint8_t size, store; } f[] = {
        { 0x4000208, 4, 0 }, { 0x4000208, 2, 0 }, { 0x4000208, 1, 0 }, { 0x4000210, 4, 0 }, { 0x4000214, 4, 0 },
        { 0x40001A4, 4, 0 }, { 0x4000290, 4, 0 }, { 0x40002A0, 4, 0 }, { 0x40002A4, 4, 0 }, { 0x40002A8, 4, 0 },
        { 0x40002B4, 4, 0 }, { 0x4000600, 4, 0 }, { 0x4000280, 2, 0 }, { 0x40002B0, 2, 0 }, { 0x4000004, 2, 0 },
        { 0x4000006, 2, 0 }, { 0x4000130, 2, 0 }, { 0x4000180, 2, 0 }, { 0x4000184, 2, 0 }, { 0x4000100, 2, 0 },
        { 0x4000102, 2, 0 }, { 0x4000290, 4, 1 }, { 0x4000294, 4, 1 }, { 0x4000298, 4, 1 }, { 0x400029C, 4, 1 },
        { 0x40002B8, 4, 1 }, { 0x40002BC, 4, 1 }, { 0x4000280, 2, 1 }, { 0x40002B0, 2, 1 }, { 0x4000400, 4, 1 },
        /* stage 4 step 1: IME / IE / IF stores of both CPUs (they no longer end the slice; IME and IE schedule the
         * interrupt they enable: the next event's time is compared) */
        { 0x4000208, 4, 1 }, { 0x4000208, 2, 1 }, { 0x4000208, 1, 1 }, { 0x4000210, 4, 1 }, { 0x4000214, 4, 1 },
        /* stage 5 step 2: DMA (both CPUs; CNT may schedule its transfer), the command ports (they may schedule the
         * batch), GXSTAT's store, CLIPMTX / VECMTX loads */
        { 0x40000D4, 4, 1 }, { 0x40000D8, 4, 1 }, { 0x40000DC, 4, 1 }, { 0x40000DC, 4, 0 }, { 0x40000B8, 4, 1 },
        { 0x4000440, 4, 1 }, { 0x4000488, 4, 1 }, { 0x4000500, 4, 1 }, { 0x4000600, 4, 1 }, { 0x4000640, 4, 0 },
        { 0x4000668, 4, 0 }, { 0x4000684, 4, 0 } };
    const unsigned nf = sizeof f / sizeof f[0];
    blk_test_jit_iod(B, 0);
    for (int k = 0; k < 2; k++) {   /* timer 0 running (its count reads the time), DIV in 64-bit mode */
        void *c = k ? B : A;
        blk_test_write(c, 0, 0x4000102, 2, 0x0080); blk_test_write(c, 1, 0x4000102, 2, 0x0080);
        blk_test_write(c, 0, 0x4000280, 2, 1);
        blk_test_irq_regs(c, 0, 0, 0, 0x00240001u); blk_test_irq_regs(c, 1, 0, 0, 0x00010001u);   /* requests pending */
    }
    uint32_t t0 = blk_test_jit_thunks(B, 0) + blk_test_jit_thunks(B, 1), bad = 0, runs = 0, served = 0;
    for (int pass = 0; pass < 3; pass++) {
        if (pass == 1)   /* the DTCM over the I/O page: mcr p15, 0, r0, c9, c1, 0 with r0 = 0x04000000, 16 KB */
            for (int k = 0; k < 2; k++) { blk_test_cpu_t st; state(&st, 0, 0, 0x1F); st.r[0] = 0x0400000Au; st.r[15] = CODE9 + 0x700; one("io_thunk dtcm", 0, 0, 0xEE090F11u, &st); }
        if (pass == 2)   /* and back where the direct boot keeps it */
            for (int k = 0; k < 2; k++) { blk_test_cpu_t st; state(&st, 0, 0, 0x1F); st.r[0] = 0x027C000Au; st.r[15] = CODE9 + 0x708; one("io_thunk dtcm", 0, 0, 0xEE090F11u, &st); }
        for (int rep = 0; rep < 10; rep++)
            for (unsigned i = 0; i < nf; i++)
                for (int cpu = 0; cpu < 2; cpu++) {
                    int irq = f[i].a >= 0x4000208 && f[i].a < 0x4000218, dma = f[i].a >= 0x40000B0 && f[i].a < 0x40000E0;
                    if (cpu && ((f[i].store && !irq && !dma) || (f[i].a >= 0x4000280 && f[i].a < 0x4000700))) continue;   /* (the ARM7's: loads
                                                                     * of the shared ones, its interrupt and DMA registers' stores) */
                    {   /* stage 5: IME / IE / IF random (the interrupt thunks' stores that schedule take the function) */
                        uint32_t ime = rnd() & 1, ie = rnd() & 0x3F, irf = rnd() & 0x3F;
                        for (int k = 0; k < 2; k++) blk_test_irq_regs(k ? B : A, cpu, ime, ie, irf);
                    }
                    blk_test_cpu_t st;
                    state(&st, cpu, 0, 0x1F);
                    uint32_t w = f[i].store ? (f[i].size == 4 ? 0xE5810000u : f[i].size == 2 ? 0xE1C100B0u : 0xE5C10000u)   /* str / strh / strb */
                                            : (f[i].size == 4 ? 0xE5910000u : f[i].size == 2 ? 0xE1D100B0u : 0xE5D10000u);
                    st.r[15] = (cpu ? CODE7 : CODE9) + 0x800 + 16 * i;   /* one site per form */
                    st.r[1] = f[i].a;
                    if (rep == 3) st.r[1] = DATA + 0x100 + 4 * i;         /* not the thunk's address: main RAM */
                    if (rep == 6) st.r[1] = 0x4000010;                    /* an I/O register no thunk serves */
                    st.r[0] = f[i].a == 0x4000400 ? 0x11 + rnd() % 0x30 : rnd();
                    if (f[i].a == 0x4000280 || f[i].a == 0x40002B0) st.r[0] &= 3;
                    if (f[i].store && f[i].a == 0x4000214) st.r[0] &= 0x0020003Fu;   /* (IF: acknowledge bit 21 and low bits) */
                    uint64_t b0 = blk_test_slow(B, cpu);
                    if (!one("io_thunk", cpu, 0, w, &st)) bad++;
                    uint32_t ga, gb;
                    if (blk_test_next_event(A, &ga) != blk_test_next_event(B, &gb)) bad++;   /* (an interrupt scheduled) */
                    if (blk_test_events(A) != blk_test_events(B)) bad++;                     /* (stage 5: every schedule) */
                    if (blk_test_irq_get(A, cpu) != blk_test_irq_get(B, cpu)) bad++;          /* (and IME / IE / IF) */
                    if (rep && rep != 3 && rep != 6) { runs++; served += blk_test_slow(B, cpu) == b0; }   /* (no C path) */
                }
    }
    uint32_t made = blk_test_jit_thunks(B, 0) + blk_test_jit_thunks(B, 1) - t0;
    printf("  io thunk: %u register forms, %u thunks made (made again after the DTCM left the I/O page), %u of %u runs "
           "served by a thunk, %u differ\n", nf, made, served, runs, bad);
    CHECK(made >= 2 * nf);
    CHECK(served * 3 >= runs);   /* (the DTCM pass runs to the DTCM; the timer forms 0x102 have no thunk) */   /* every form's site, and again after the DTCM pass undid them */
    CHECK_EQ_U32(bad, 0);
    CHECK(blk_test_state_save(A, "build/tests/jit_mem_thk_a.state") == 0 && blk_test_state_save(B, "build/tests/jit_mem_thk_b.state") == 0);
    FILE *fa = fopen("build/tests/jit_mem_thk_a.state", "rb"), *fb = fopen("build/tests/jit_mem_thk_b.state", "rb");
    int same_state = fa && fb;
    for (int ca = 0, cb = 0; same_state && (ca != EOF || cb != EOF);) { ca = fgetc(fa); cb = fgetc(fb); if (ca != cb) same_state = 0; }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    CHECK(same_state);
    blk_test_jit_iod(B, 1);
    for (int k = 0; k < 2; k++) { void *c = k ? B : A; blk_test_irq_regs(c, 0, 0, 0, 0); blk_test_irq_regs(c, 1, 0, 0, 0); }
}

/* stage 5 step 2: the register families (interp_glue.cpp jit_io_family): one store site and one load site per CPU whose
 * address changes from run to run over DMA0-3's SAD / DAD / CNT (both CPUs) and the ARM9's command ports, the first and
 * last of each run of ports and the holes between them (review-jit5-hw finding 2: a hole takes the thunk's miss path,
 * never served by it), sometimes misaligned or outside the range (the miss path); registers, cycles, the events and the
 * interrupt registers after every run, the state files at the end */
static void io_family(void)
{
    static const uint32_t gx[] = { 0x4000440, 0x4000454, 0x4000488, 0x400048C, 0x4000490, 0x40004A4, 0x40004A8, 0x40004AC,
                                   0x400046C, 0x4000470, 0x4000480, 0x40004C0, 0x40004D0, 0x4000500, 0x4000504, 0x4000540,
                                   0x4000580, 0x40005C0, 0x40005C8,
                                   /* review-jit5-hw finding 2: the holes between the ports take the thunk's miss path */
                                   0x4000474, 0x400047C, 0x40004B0, 0x40004BC, 0x40004D4, 0x40004FC, 0x4000508, 0x400053C,
                                   0x4000544, 0x400057C, 0x4000584, 0x40005BC, 0x40005CC };
    const unsigned nport = 19, ngx = sizeof gx / sizeof gx[0];
    blk_test_jit_iod(B, 0);
    uint32_t t0 = blk_test_jit_thunks(B, 0) + blk_test_jit_thunks(B, 1), bad = 0, runs = 0, served = 0, hruns = 0, hserved = 0;
    for (int rep = 0; rep < 160; rep++)
        for (int cpu = 0; cpu < 2; cpu++)
            for (int load = 0; load < 2; load++) {
                blk_test_cpu_t st;
                state(&st, cpu, 0, 0x1F);
                st.r[15] = (cpu ? CODE7 : CODE9) + 0xE00 + 16 * (uint32_t) load;
                uint32_t k = rnd() % 16, g = rnd() % ngx;
                st.r[1] = 0x40000B0u + 12 * (rnd() % 4) + 4 * (rnd() % 3);          /* DMAn SAD / DAD / CNT */
                if (!cpu && !load && k < 8) { st.r[1] = gx[g]; st.r[15] += 32; }   /* (its own site) */
                int hole = !cpu && !load && k < 8 && g >= nport;
                if (k == 9) st.r[1] |= 2;                                          /* misaligned: the miss path */
                if (k == 10) st.r[1] = 0x40000A8u;                                 /* below the range */
                st.r[0] = (st.r[1] & 0xF) == 8 ? rnd() & 0x87FFFFFFu : rnd();      /* (CNT: no enable of the GBA modes) */
                uint64_t b0 = blk_test_slow(B, cpu);
                if (!one("io_family", cpu, 0, load ? 0xE5910000u : 0xE5810000u, &st)) bad++;   /* ldr / str r0, [r1] */
                uint32_t ga, gb;
                if (blk_test_next_event(A, &ga) != blk_test_next_event(B, &gb) || blk_test_events(A) != blk_test_events(B)) bad++;
                if (blk_test_irq_get(A, cpu) != blk_test_irq_get(B, cpu)) bad++;
                if (rep && k < 9 && !hole) { runs++; served += blk_test_slow(B, cpu) == b0; }
                if (rep && hole) { hruns++; hserved += blk_test_slow(B, cpu) == b0; }
            }
    uint32_t made = blk_test_jit_thunks(B, 0) + blk_test_jit_thunks(B, 1) - t0;
    printf("  io family: %u thunks made, %u of %u runs to a family served by its thunk, %u of %u to a hole between the "
           "command ports, %u differ\n", made, served, runs, hserved, hruns, bad);
    CHECK(made >= 3);
    CHECK(served * 10 >= runs * 8);
    CHECK(hruns >= 20);
    CHECK_EQ_U32(hserved, 0);
    CHECK_EQ_U32(bad, 0);
    CHECK(blk_test_state_save(A, "build/tests/jit_mem_fam_a.state") == 0 && blk_test_state_save(B, "build/tests/jit_mem_fam_b.state") == 0);
    FILE *fa = fopen("build/tests/jit_mem_fam_a.state", "rb"), *fb = fopen("build/tests/jit_mem_fam_b.state", "rb");
    int same_state = fa && fb;
    for (int ca = 0, cb = 0; same_state && (ca != EOF || cb != EOF);) { ca = fgetc(fa); cb = fgetc(fb); if (ca != cb) same_state = 0; }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    CHECK(same_state);
    blk_test_jit_iod(B, 1);
}

/* dec05 arm7-io stage 1 (interp_glue.cpp jit_io7_read; notes brief-arm7-io.md): the ARM7's sound registers' reads
 * served without Memory's layers, against interp_g_read on a second core with the same machine state, in each of the
 * SPU's modes (spusilent 0: mixing in windows, 1: silent with the sample events, 2: one event at the next end): two
 * fresh cores, sample data in main RAM, one-shot channels and capture units started now and then (the same stores
 * on both through interp_g_write), the time moved on through the events on both (blk_test_advance: the busy bits fall
 * at their sample's event), and between, reads of every form: SOUNDxCNT's bytes, halfwords and word (served), the
 * channels' write-only registers, unaligned forms, SNDCAPxCNT and SOUNDCNT at the widths served and not; the value,
 * the served flag (bit 1 of nds_jit_io7 on: exactly the served forms; off: none), the slice-end flag; at the end the
 * slow-access counters, the I/O page's TLB entry and the two state files byte for byte. */
extern uint32_t nds_spu_silent;   /* spu.cpp (read when a core is built) */
extern int nds_jit_io7;           /* interp_glue.cpp (cpu_select.h JIO7_*) */
/* arm7-io stages 2-5: the ARM7's stores jit_io7_write serves with the bits of nds_jit_io7 now set (aligned forms) */
static int io7_w_served(uint32_t addr, int size)
{
    uint32_t r = addr & 0xFFFFFFu;
    if (addr & (uint32_t) (size - 1)) return 0;
    if ((nds_jit_io7 & JIO7_SND_W) && (r - 0x400u < 0x100u || r == 0x500 || r == 0x501 || (size == 1 && (r == 0x508 || r == 0x509))))
        return 1;
    if ((nds_jit_io7 & JIO7_TMR_W) && r - 0x100u < 0x10u && size != 1) return 1;
    if ((nds_jit_io7 & JIO7_SPI) && (r == 0x1C0 ? size == 2 : r == 0x1C2 && size != 4)) return 1;
    if ((nds_jit_io7 & JIO7_AUX) && (r == 0x1A0 ? size == 2 : r == 0x1A2 && size != 4)) return 1;
    if ((nds_jit_io7 & JIO7_KEYRTC) && r - 0x134u < 5u) return 1;
    if ((nds_jit_io7 & JIO7_DISP_W) && (r == 0x004 || r == 0x005)) return 1;
    return 0;
}
/* the ARM7's loads the direct path serves (aligned forms; the stage-1 sound reads are io_sound7's): jit_io_read's own
 * (the timers' counts and controls, DISPSTAT, IPCFIFOCNT, whatever the switch) and the lane's with its bits */
static int io7_r_served(uint32_t addr, int size)
{
    uint32_t r = addr & 0xFFFFFFu;
    if (addr & (uint32_t) (size - 1)) return 0;
    if (size == 2 && (r - 0x100u < 0x10u || r == 0x004 || r == 0x006 || r == 0x130 || r == 0x180 || r == 0x184 || r == 0x208)) return 1;
    if (size == 4 && (r == 0x208 || r == 0x210 || r == 0x214 || r == 0x1A4 || r == 0x100010 || r - 0xB0u < 0x30u)) return 1;
    if (size == 1 && r == 0x208) return 1;
    if ((nds_jit_io7 & JIO7_SPI) && (r == 0x1C0 ? size == 2 : r == 0x1C2 && size != 4)) return 1;
    if ((nds_jit_io7 & JIO7_AUX) && (r == 0x1A0 ? size == 2 : r == 0x1A2 && size != 4)) return 1;
    if ((nds_jit_io7 & JIO7_KEYRTC) && (r == 0x134 || r == 0x135 || r == 0x138 || r == 0x136 || r == 0x137)) return 1;
    if ((nds_jit_io7 & JIO7_FIFO_R) && r == 0x100000 && size == 4) return 1;
    return 0;
}
/* a store on both cores: a through interp_g_write, b through the direct path (stage 2 on: jit_io7_write); the served
 * flag as io7_w_served says, the slice-end flag, the next event and the events' count the same on both */
static uint32_t snd7_wbad, snd7_wserved_bad, snd7_wn, snd7_wserved;
static void snd7_w(void *a, void *b, uint32_t addr, int size, uint32_t v)
{
    int sa, sb;
    uint32_t ga, gb;
    blk_test_io(a, 1, addr, size, v, 1, 0, &sa);
    blk_test_io(b, 1, addr, size, v, 1, 1, &sb);
    snd7_wn++;
    snd7_wserved += (uint32_t) (sb & 1);
    if ((sb & 1) != io7_w_served(addr, size) && snd7_wserved_bad++ < 4)
        printf("  io arm7 store %08x/%u: served %d\n", addr, size, sb & 1);
    if (((sa ^ sb) & 2) || blk_test_next_event(a, &ga) != blk_test_next_event(b, &gb) || ga != gb || blk_test_events(a) != blk_test_events(b))
        if (snd7_wbad++ < 4) printf("  io arm7 store %08x/%u = %08x: slice end %d / %d or the events differ\n", addr, size, v, sa >> 1, sb >> 1);
}
/* stage 2: one store of a random form to channel ch's registers, SOUNDCNT or SNDCAPxCNT, with values that keep the
 * sound going (sample addresses in the data area, the master enable on but now and then) */
static void snd7_wform(void *a, void *b, uint32_t ch)
{
    uint32_t base = 0x04000400u + 16 * ch, k = rnd() % 24, v = rnd();
    uint32_t cnt = (v & 0x7F037F7Fu) | (rnd() % 3) << 29 | (rnd() & 1) << 31;   /* format 0-2, repeat, busy bit */
    uint32_t sad = 0x02280000u + (v & 0x1FFCu), tmr = 0xF000u | (v & 0xFFF);
    switch (k) {
    case 0: snd7_w(a, b, base, 4, cnt); break;
    case 1: snd7_w(a, b, base, 2, cnt & 0xFFFF); break;               /* CNT low half (volume, shift, hold) */
    case 2: snd7_w(a, b, base + 2, 2, cnt >> 16); break;              /* high half (panning, format, start) */
    case 3: case 4: case 5: case 6: snd7_w(a, b, base + (k - 3), 1, cnt >> (8 * (k - 3))); break;
    case 7: snd7_w(a, b, base + 4, 4, sad); break;
    case 8: snd7_w(a, b, base + 4, 2, sad & 0xFFFF); break;
    case 9: snd7_w(a, b, base + 6, 2, sad >> 16); break;
    case 10: snd7_w(a, b, base + 4 + (v >> 30), 1, sad >> (8 * (v >> 30))); break;
    case 11: snd7_w(a, b, base + 8, 2, tmr); break;
    case 12: snd7_w(a, b, base + 8, 4, tmr | (v & 0x3F0000u)); break;    /* TMR then PNT */
    case 13: snd7_w(a, b, base + 8 + (v >> 31), 1, tmr >> (8 * (v >> 31))); break;
    case 14: snd7_w(a, b, base + 10, 2, v & 0x3F); break;              /* PNT */
    case 15: snd7_w(a, b, base + 10 + (v >> 31), 1, v & 0x3F); break;
    case 16: snd7_w(a, b, base + 12, 4, 1 + (v & 7)); break;           /* LEN */
    case 17: snd7_w(a, b, base + 12, 2, 1 + (v & 7)); break;
    case 18: snd7_w(a, b, base + 12 + (v >> 30), 1, (v >> 30) ? 0 : 1 + (v & 7)); break;
    case 19: snd7_w(a, b, 0x04000500u, 1 << (rnd() % 3), (rnd() % 8 ? 0x8000u : 0) | (v & 0x3F7F)); break;   /* SOUNDCNT */
    case 20: snd7_w(a, b, 0x04000501u, 1, (rnd() % 8 ? 0x80u : 0) | (v & 0x3F)); break;
    case 21: snd7_w(a, b, 0x04000508u + (v & 1), 1, v & 0x0F); break;   /* SNDCAPxCNT: settings, off */
    case 22: snd7_w(a, b, base + 1 + 2 * (v & 1), 2, cnt & 0xFFFF); break;   /* unaligned: the C path (Memory aligns) */
    default: snd7_w(a, b, base + 2 + 8 * (v & 1), 4, cnt); break;
    }
}
static void snd7_start(void *a, void *b, uint32_t ch, uint32_t k)   /* channel ch one-shot: 4 .. 64 samples */
{
    uint32_t base = 0x04000400u + 16 * ch, fmt = k % 3;
    snd7_w(a, b, base + 4, 4, 0x02280000u + 0x40u * (k & 63));     /* SAD */
    snd7_w(a, b, base + 8, 2, 0xFE00u - 0x200u * ((k >> 2) & 3));  /* TMR: 1 .. 4 samples a step */
    snd7_w(a, b, base + 10, 2, 0);                                /* PNT */
    snd7_w(a, b, base + 12, 4, 1 + ((k >> 4) & 3));               /* LEN, words */
    snd7_w(a, b, base, 4, 0x80000000u | fmt << 29 | 2u << 27 | 0x40u << 16 | (k & 0x7F));   /* start, one-shot */
}
static void io_sound7_both(uint32_t mode, int bits, int rounds, uint32_t *seen1, uint32_t *seen0)
{
    int on = (bits & JIO7_SND_R) != 0;
    /* the forms read: address, size, served (with the bit on) */
    static const struct { uint32_t a; uint8_t size, served; } f[] = {
        { 0x400, 1, 1 }, { 0x401, 1, 1 }, { 0x402, 1, 1 }, { 0x403, 1, 1 }, { 0x400, 2, 1 }, { 0x402, 2, 1 }, { 0x400, 4, 1 },
        { 0x403, 1, 1 }, { 0x403, 1, 1 }, { 0x403, 1, 1 },                         /* (the busy-bit byte more often) */
        { 0x404, 4, 0 }, { 0x408, 2, 0 }, { 0x40A, 2, 0 }, { 0x40C, 4, 0 }, { 0x40B, 1, 0 }, { 0x405, 1, 0 },   /* write-only */
        { 0x401, 2, 0 }, { 0x402, 4, 0 }, { 0x403, 2, 0 },                         /* unaligned: Memory aligns them */
        { 0x508, 1, 1 }, { 0x509, 1, 1 }, { 0x508, 2, 0 }, { 0x500, 1, 1 }, { 0x501, 1, 1 }, { 0x500, 2, 1 }, { 0x500, 4, 1 },
        { 0x502, 2, 0 }, { 0x504, 2, 0 }, { 0x50A, 1, 0 }, { 0x510, 4, 0 } };     /* (+ SOUNDBIAS, SNDCAP0DAD: not served) */
    const unsigned nf = sizeof f / sizeof f[0];
    uint32_t s0 = nds_spu_silent;
    int io0 = nds_jit_io7;
    nds_spu_silent = mode;
    nds_jit_io7 = bits;
    snd7_wbad = snd7_wserved_bad = snd7_wn = snd7_wserved = 0;
    void *a = blk_test_open(1), *b = blk_test_open(1);
    nds_spu_silent = s0;
    CHECK(a && b);
    if (!a || !b) { if (a) blk_test_close(a); if (b) blk_test_close(b); nds_jit_io7 = io0; return; }
    blk_test_log(a, 0); blk_test_log(b, 0);
    uint32_t r = 0x9E3779B9u ^ mode;
    for (uint32_t k = 0; k < 0x2000; k += 4) {   /* the samples (and the capture buffers' area) */
        r = r * 1664525u + 1013904223u;
        blk_test_write(a, 1, 0x02280000u + k, 4, r); blk_test_write(b, 1, 0x02280000u + k, 4, r);
    }
    snd7_w(a, b, 0x04000500u, 2, 0x807Fu);   /* SOUNDCNT: on, master volume */
    uint32_t bad = 0, served_bad = 0, ev = 0, ends = 0, starts = 0, last[16] = { 0 };
    for (int round = 0; round < rounds; round++) {
        if (rnd() % 4 == 0) { snd7_start(a, b, rnd() % 16, rnd()); starts++; }
        if (rnd() % 16 == 0) {   /* a capture unit, one-shot over 4 words of the buffer area */
            uint32_t u = rnd() & 1;
            snd7_w(a, b, 0x04000510u + 8 * u, 4, 0x02281000u + 0x400u * u);
            snd7_w(a, b, 0x04000514u + 8 * u, 2, 4);
            snd7_w(a, b, 0x04000508u + u, 1, 0x88u | (rnd() & 7));
        }
        if (rnd() % 2 == 0) snd7_wform(a, b, rnd() % 16);   /* (stage 2: a store of any form, both ways) */
        uint32_t dt = rnd() % 4096, na = blk_test_advance(a, dt), nb = blk_test_advance(b, dt);
        if (na != nb) bad++;
        ev += na;
        for (int q = 0; q < 6; q++) {
            unsigned k = rnd() % nf;
            uint32_t ch = rnd() % 16, ad = 0x04000000u + f[k].a + (f[k].a < 0x500 ? 16 * ch : 0);
            int sa, sb;
            uint32_t va = blk_test_io(a, 1, ad, f[k].size, 0, 0, 0, &sa);
            uint32_t vb = blk_test_io(b, 1, ad, f[k].size, 0, 0, 1, &sb);
            if (va != vb || ((sa ^ sb) & 2)) { if (bad++ < 4) printf("  io sound7 mode %u: read %08x/%u: %08x vs %08x\n", mode, ad, f[k].size, va, vb); }
            if ((sb & 1) != (on && f[k].served)) { if (served_bad++ < 4) printf("  io sound7 mode %u: %08x/%u served %d\n", mode, ad, f[k].size, sb & 1); }
            if (f[k].a == 0x403 && f[k].size == 1) {
                if (vb & 0x80) (*seen1)++; else (*seen0)++;
                if ((last[ch] & 0x80) && !(vb & 0x80)) ends++;
                last[ch] = vb;
            }
        }
    }
    printf("  io sound7: spusilent %u, jitio7 %d: %d rounds, %u starts, %u events, %u busy-bit ends seen, %u / %u differ / served wrong;"
           " stores %u (%u served), %u / %u differ / served wrong\n",
           mode, bits, rounds, starts, ev, ends, bad, served_bad, snd7_wn, snd7_wserved, snd7_wbad, snd7_wserved_bad);
    CHECK_EQ_U32(bad, 0);
    CHECK_EQ_U32(served_bad, 0);
    CHECK_EQ_U32(snd7_wbad, 0);
    CHECK_EQ_U32(snd7_wserved_bad, 0);
    CHECK(!(bits & JIO7_SND_W) || snd7_wserved * 2 > snd7_wn);
    CHECK(blk_test_slow(a, 1) == blk_test_slow(b, 1));
    CHECK_EQ_U32((uint32_t) blk_test_tlb_entry(a, 1, 0x04000400u, 0), (uint32_t) blk_test_tlb_entry(b, 1, 0x04000400u, 0));
    CHECK(blk_test_state_save(a, "build/tests/jit_mem_snd_a.state") == 0 && blk_test_state_save(b, "build/tests/jit_mem_snd_b.state") == 0);
    FILE *fa = fopen("build/tests/jit_mem_snd_a.state", "rb"), *fb = fopen("build/tests/jit_mem_snd_b.state", "rb");
    int same_state = fa && fb;
    for (int ca = 0, cb = 0; same_state && (ca != EOF || cb != EOF);) { ca = fgetc(fa); cb = fgetc(fb); if (ca != cb) same_state = 0; }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    CHECK(same_state);
    blk_test_close(a);
    blk_test_close(b);
    nds_jit_io7 = io0;
}

/* the same registers through translated code on the suite's cores (B the JIT, A the slice interpreter): one load site
 * per width whose address moves over the 16 channels' SOUNDxCNT bytes (the family thunk, jit_io7_family), now and then
 * to a write-only register of the range, an unaligned form or SOUNDCNT (the thunk's miss path: the C path); sites at
 * SNDCAPxCNT and SOUNDCNT (single-register thunks); a signed byte load (no thunk: the direct path). Some channels
 * playing (started on both), the rest not. Then the bit off: new sites, no thunk made, every run through the C path.
 * Registers and cycles after every run (one()), the state files at the end. */
static void io_sound7_thunk(void)
{
    static const struct { uint32_t w, size; } site[] = {
        { 0xE5D10000u, 1 }, { 0xE1D100B0u, 2 }, { 0xE5910000u, 4 }, { 0xE1D100D0u, 1 } };   /* ldrb ldrh ldr ldrsb r0, [r1] */
    static const uint32_t single[][2] = { { 0x4000508, 0 }, { 0x4000509, 0 }, { 0x4000500, 0 }, { 0x4000501, 0 }, { 0x4000500, 1 }, { 0x4000500, 2 } };
    int io0 = nds_jit_io7;
    blk_test_jit_iod(B, 0);
    for (int k = 0; k < 2; k++) {
        void *c = k ? B : A;
        blk_test_write(c, 1, 0x04000500u, 2, 0x807Fu);
        for (uint32_t ch = 0; ch < 16; ch += 3) {   /* channels 0, 3, ..., 15 started: busy */
            uint32_t base = 0x04000400u + 16 * ch;
            blk_test_write(c, 1, base + 4, 4, 0x02280000u);
            blk_test_write(c, 1, base + 8, 2, 0xF000u);
            blk_test_write(c, 1, base + 12, 4, 0x100u);
            blk_test_write(c, 1, base, 4, 0x80000000u | (ch & 1) << 29 | 1u << 27 | (0x11u * ch) << 16 | (0x7Fu - ch));
        }
        blk_test_write(c, 1, 0x04000410u, 4, 0x08123456u);   /* channel 1: not started, the other fields set */
    }
    for (int pass = 0; pass < 2; pass++) {
        nds_jit_io7 = pass ? JIO7_ALL & ~JIO7_SND_R : JIO7_ALL;
        uint32_t t0 = blk_test_jit_thunks(B, 1), bad = 0, runs = 0, served = 0, sruns = 0, sserved = 0;
        for (int rep = 0; rep < 200; rep++) {
            for (unsigned i = 0; i < 4; i++) {
                blk_test_cpu_t st;
                state(&st, 1, 0, 0x1F);
                st.r[15] = CODE7 + 0xC00 + 0x200 * (uint32_t) pass + 16 * i;
                uint32_t k = rnd() % 16, ch = rnd() % 16, sz = site[i].size;
                st.r[1] = 0x04000400u + 16 * ch + (sz == 1 ? rnd() % 4 : sz == 2 ? 2 * (rnd() % 2) : 0);
                int cnt = 1;
                if (k == 9) { st.r[1] += 4 + 4 * (rnd() % 3); cnt = 0; }          /* SAD / TMR+PNT / LEN: the miss path */
                if (k == 10 && sz > 1) { st.r[1] |= 1; cnt = 0; }                 /* unaligned */
                if (k == 11) { st.r[1] = 0x04000500u; cnt = 0; }                 /* SOUNDCNT: not the family */
                uint64_t b0 = blk_test_slow(B, 1);
                if (!one("io_sound7", 1, 0, site[i].w, &st)) bad++;
                if (rep && cnt && i < 3) { runs++; served += blk_test_slow(B, 1) == b0; }
            }
            for (unsigned i = 0; i < sizeof single / sizeof single[0]; i++) {
                blk_test_cpu_t st;
                state(&st, 1, 0, 0x1F);
                st.r[15] = CODE7 + 0xC40 + 0x200 * (uint32_t) pass + 16 * i;
                st.r[1] = single[i][0];
                uint64_t b0 = blk_test_slow(B, 1);
                if (!one("io_sound7", 1, 0, site[single[i][1]].w, &st)) bad++;
                if (rep) { sruns++; sserved += blk_test_slow(B, 1) == b0; }
            }
        }
        uint32_t made = blk_test_jit_thunks(B, 1) - t0;
        printf("  io sound7 thunks, bit %s: %u made, %u of %u runs to SOUNDxCNT served by the family's thunk, %u of %u to "
               "SNDCAPxCNT / SOUNDCNT by theirs, %u differ\n", pass ? "off" : "on", made, served, runs, sserved, sruns, bad);
        CHECK_EQ_U32(bad, 0);
        if (!pass) {
            CHECK(made >= 3 + 5);                  /* (the three widths' families, the five single registers' forms) */
            CHECK(served * 10 >= runs * 9);
            CHECK(sserved * 10 >= sruns * 9);
        } else {
            CHECK_EQ_U32(made, 0);
            CHECK_EQ_U32(served + sserved, 0);
        }
    }
    CHECK(blk_test_state_save(A, "build/tests/jit_mem_snd7_a.state") == 0 && blk_test_state_save(B, "build/tests/jit_mem_snd7_b.state") == 0);
    FILE *fa = fopen("build/tests/jit_mem_snd7_a.state", "rb"), *fb = fopen("build/tests/jit_mem_snd7_b.state", "rb");
    int same_state = fa && fb;
    for (int ca = 0, cb = 0; same_state && (ca != EOF || cb != EOF);) { ca = fgetc(fa); cb = fgetc(fb); if (ca != cb) same_state = 0; }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    CHECK(same_state);
    nds_jit_io7 = io0;
    blk_test_jit_iod(B, 1);
}
/* stage 2: a value that keeps the sound going for a store of `size` bytes at addr (a channel register, SOUNDCNT or
 * SNDCAPxCNT): the register's bytes from addr on (sample addresses in the data area, 1 .. 8 words, the master on) */
static uint32_t snd7_val(uint32_t addr, int size)
{
    uint32_t r = addr & 0xFFFu, o = r & 0xFu, v = rnd(), w;
    (void) size;
    if (r == 0x508 || r == 0x509) return v & 0x0F;
    if (r == 0x501) return 0x80u | (v & 0x3F);
    if (r >= 0x500) return 0x8000u | (v & 0x3F7F);
    switch (o >> 2) {
    case 0: w = (v & 0x7F037F7Fu) | (rnd() % 3) << 29 | (rnd() & 1) << 31; break;   /* CNT: formats 0-2, start or not */
    case 1: w = 0x02280000u + (v & 0x1FFCu); break;                                  /* SAD */
    case 2: w = 0xF000u | (v & 0xFFF) | (v & 0x3F0000u); break;                      /* TMR, PNT */
    default: w = 1 + (v & 7); break;                                                 /* LEN */
    }
    return w >> (8 * (o & 3));
}
/* stage 2, the stores through translated code on the suite's cores (B the JIT, A the slice interpreter): one store site
 * per width whose address moves over the 16 channels' registers (the family thunk: any aligned address of the range),
 * now and then unaligned or at SOUNDCNT (the miss path: the C path); sites at SOUNDCNT (w8 / w16 / w32) and SNDCAPxCNT
 * (w8: single-register thunks). Registers and cycles (one()), the next event's time and the events' count (the class-1
 * re-derive) after every run; then the bit off: new sites, no thunk; the state files at the end. */
static void io_sound7_wthunk(void)
{
    static const struct { uint32_t w, size; } site[] = { { 0xE5C10000u, 1 }, { 0xE1C100B0u, 2 }, { 0xE5810000u, 4 } };   /* strb strh str r0, [r1] */
    static const uint32_t single[][2] = { { 0x4000500, 0 }, { 0x4000501, 0 }, { 0x4000500, 1 }, { 0x4000500, 2 }, { 0x4000508, 0 }, { 0x4000509, 0 } };
    int io0 = nds_jit_io7;
    blk_test_jit_iod(B, 0);
    for (int pass = 0; pass < 2; pass++) {
        nds_jit_io7 = pass ? JIO7_ALL & ~JIO7_SND_W : JIO7_ALL;
        uint32_t t0 = blk_test_jit_thunks(B, 1), bad = 0, runs = 0, served = 0, sruns = 0, sserved = 0;
        for (int rep = 0; rep < 200; rep++) {
            for (unsigned i = 0; i < 3; i++) {
                blk_test_cpu_t st;
                uint32_t ga, gb, sz = site[i].size, k = rnd() % 16;
                state(&st, 1, 0, 0x1F);
                st.r[15] = CODE7 + 0xD00 + 0x200 * (uint32_t) pass + 16 * i;
                st.r[1] = 0x04000400u + 16 * (rnd() % 16) + ((rnd() % 16) & ~(sz - 1));
                st.r[0] = snd7_val(st.r[1], (int) sz);
                int cnt = 1;
                if (k == 10 && sz > 1) { st.r[1] |= 1; cnt = 0; }                       /* unaligned */
                if (k == 11) { st.r[1] = 0x04000500u; st.r[0] = snd7_val(st.r[1], (int) sz); cnt = 0; }   /* not the family */
                uint64_t b0 = blk_test_slow(B, 1);
                if (!one("io_sound7 store", 1, 0, site[i].w, &st)) bad++;
                if (blk_test_next_event(A, &ga) != blk_test_next_event(B, &gb) || ga != gb || blk_test_events(A) != blk_test_events(B)) bad++;
                if (rep && cnt) { runs++; served += blk_test_slow(B, 1) == b0; }
            }
            for (unsigned i = 0; i < sizeof single / sizeof single[0]; i++) {
                blk_test_cpu_t st;
                uint32_t ga, gb;
                state(&st, 1, 0, 0x1F);
                st.r[15] = CODE7 + 0xD40 + 0x200 * (uint32_t) pass + 16 * i;
                st.r[1] = single[i][0];
                st.r[0] = snd7_val(st.r[1], (int) site[single[i][1]].size);
                uint64_t b0 = blk_test_slow(B, 1);
                if (!one("io_sound7 store", 1, 0, site[single[i][1]].w, &st)) bad++;
                if (blk_test_next_event(A, &ga) != blk_test_next_event(B, &gb) || ga != gb || blk_test_events(A) != blk_test_events(B)) bad++;
                if (rep) { sruns++; sserved += blk_test_slow(B, 1) == b0; }
            }
        }
        uint32_t made = blk_test_jit_thunks(B, 1) - t0;
        printf("  io sound7 store thunks, bit %s: %u made, %u of %u runs to the channels served by the family's thunk, %u of %u "
               "to SOUNDCNT / SNDCAPxCNT by theirs, %u differ\n", pass ? "off" : "on", made, served, runs, sserved, sruns, bad);
        CHECK_EQ_U32(bad, 0);
        if (!pass) {
            CHECK(made >= 3 + 6);
            CHECK(served * 10 >= runs * 9);
            CHECK(sserved * 10 >= sruns * 9);
        } else {
            CHECK_EQ_U32(made, 0);
            CHECK_EQ_U32(served + sserved, 0);
        }
    }
    CHECK(blk_test_state_save(A, "build/tests/jit_mem_snd7w_a.state") == 0 && blk_test_state_save(B, "build/tests/jit_mem_snd7w_b.state") == 0);
    FILE *fa = fopen("build/tests/jit_mem_snd7w_a.state", "rb"), *fb = fopen("build/tests/jit_mem_snd7w_b.state", "rb");
    int same_state = fa && fb;
    for (int ca = 0, cb = 0; same_state && (ca != EOF || cb != EOF);) { ca = fgetc(fa); cb = fgetc(fb); if (ca != cb) same_state = 0; }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    CHECK(same_state);
    nds_jit_io7 = io0;
    blk_test_jit_iod(B, 1);
}
static void io_sound7(void)
{
    uint32_t seen1 = 0, seen0 = 0;
    for (uint32_t mode = 0; mode < 3; mode++) io_sound7_both(mode, JIO7_ALL, 1500, &seen1, &seen0);
    io_sound7_both(2, 0, 300, &seen1, &seen0);
    printf("  io sound7: busy-bit reads %u set, %u clear\n", seen1, seen0);
    CHECK(seen1 > 300 && seen0 > 300);
    io_sound7_thunk();
    io_sound7_wthunk();
}

/* arm7-io stages 3-5, the both ways comparison of a family: two fresh cores, a family's accesses of every form (a step
 * function: served forms and not, random values) on a through interp_g_*, on b through the direct path, the time moved
 * on through the events on both between steps; after every access the value read, the served flag (io7_w_served /
 * io7_r_served), the slice-end flag, the next event's time, the events' count, both CPUs' IME / IE / IF and the ARM9's
 * halt bits; at the end the slow-access counters and the state files. Run with the family's bit on and off. */
static uint32_t io7_bad, io7_sbad, io7_n, io7_ns, io7_sched, io7_unhalt;
static uint32_t io7_acc(void *a, void *b, uint32_t addr, int size, int store, uint32_t v)
{
    int sa, sb;
    uint32_t ga, gb, e0 = blk_test_events(b), h0 = blk_test_halted(b, 0);
    uint32_t ra = blk_test_io(a, 1, addr, size, v, store, 0, &sa);
    uint32_t rb = blk_test_io(b, 1, addr, size, v, store, 1, &sb);
    int want = store ? io7_w_served(addr, size) : io7_r_served(addr, size);
    io7_n++;
    io7_ns += (uint32_t) (sb & 1);
    io7_sched += blk_test_events(b) > e0;   /* (an event scheduled by the access) */
    io7_unhalt += h0 && !blk_test_halted(b, 0);   /* (the ARM9 unhalted by it) */
    if ((sb & 1) != want && io7_sbad++ < 4) printf("  io arm7 %s %08x/%u: served %d\n", store ? "store" : "load", addr, size, sb & 1);
    if (ra != rb || ((sa ^ sb) & 2) || blk_test_next_event(a, &ga) != blk_test_next_event(b, &gb) || ga != gb ||
        blk_test_events(a) != blk_test_events(b) || blk_test_irq_get(a, 0) != blk_test_irq_get(b, 0) ||
        blk_test_irq_get(a, 1) != blk_test_irq_get(b, 1) || blk_test_halted(a, 0) != blk_test_halted(b, 0))
        if (io7_bad++ < 4) printf("  io arm7 %s %08x/%u (%08x): %08x / %08x, or the slice end, events, interrupts or halts differ\n",
                                  store ? "store" : "load", addr, size, v, ra, rb);
    return rb;
}
typedef void (*io7_step_t)(void *a, void *b);
static int same_files(const char *x, const char *y)
{
    FILE *fa = fopen(x, "rb"), *fb = fopen(y, "rb");
    int same = fa && fb;
    for (int ca = 0, cb = 0; same && (ca != EOF || cb != EOF);) { ca = fgetc(fa); cb = fgetc(fb); if (ca != cb) same = 0; }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    return same;
}
static void io7_both(const char *name, int bit, io7_step_t init, io7_step_t step, int rounds, int need_sched)
{
    int io0 = nds_jit_io7;
    for (int on = 1; on >= 0; on--) {
        nds_jit_io7 = on ? JIO7_ALL : JIO7_ALL & ~bit;
        void *a = blk_test_open(1), *b = blk_test_open(1);
        CHECK(a && b);
        if (!a || !b) { if (a) blk_test_close(a); if (b) blk_test_close(b); continue; }
        blk_test_log(a, 0); blk_test_log(b, 0);
        /* both from one state: a fresh core's saved bytes include fields and padding the core never wrote (a's heap
         * may hold an earlier core's bytes where b's is zero: Gpu3D's lists, seen with the SPI run's interrupts) */
        int s0 = blk_test_state_save(a, "build/tests/jit_mem_io7_0.state");
        CHECK(s0 == 0 && blk_test_state_load(a, "build/tests/jit_mem_io7_0.state") == 0 &&
              blk_test_state_load(b, "build/tests/jit_mem_io7_0.state") == 0);
        io7_bad = io7_sbad = io7_n = io7_ns = io7_sched = io7_unhalt = 0;
        if (init) init(a, b);
        uint32_t ev = 0;
        for (int round = 0; round < rounds; round++) {
            step(a, b);
            uint32_t dt = rnd() % 2048, na = blk_test_advance(a, dt), nb = blk_test_advance(b, dt);
            if (na != nb) io7_bad++;
            ev += na;
        }
        printf("  io arm7 %s, bit %s: %d rounds, %u events, %u accesses (%u served, %u scheduled an event, %u unhalted the "
               "ARM9), %u / %u differ / served wrong\n", name, on ? "on" : "off", rounds, ev, io7_n, io7_ns, io7_sched, io7_unhalt,
               io7_bad, io7_sbad);
        if (need_sched) CHECK(io7_sched > 0);
        if (need_sched > 1) CHECK(io7_unhalt > 0);
        CHECK_EQ_U32(io7_bad, 0);
        CHECK_EQ_U32(io7_sbad, 0);
        CHECK(blk_test_slow(a, 1) == blk_test_slow(b, 1));
        CHECK(blk_test_state_save(a, "build/tests/jit_mem_io7_a.state") == 0 && blk_test_state_save(b, "build/tests/jit_mem_io7_b.state") == 0);
        CHECK(same_files("build/tests/jit_mem_io7_a.state", "build/tests/jit_mem_io7_b.state"));
        blk_test_close(a);
        blk_test_close(b);
    }
    nds_jit_io7 = io0;
}
/* the same family through translated code on the suite's cores (B the JIT, A the slice interpreter): each site one
 * instruction run again and again with an address picked from its list (a family thunk's members, or the one register
 * of a single-register thunk) and a value from val(); registers and cycles (one()), the next event, the events' count,
 * the interrupt registers and the ARM9's halt bits after every run; the runs after the first must be served by the
 * thunk (no slow access); then the bit off: new sites, no thunk, every run the C path; the state files at the end */
typedef struct { uint32_t w; uint8_t size; uint32_t a[6]; } io7site_t;   /* (a: 0 ends the list) */
typedef uint32_t (*io7_val_t)(uint32_t addr, int size);
static void io7_sites(const char *name, int bit, const io7site_t *s, unsigned ns, uint32_t code, io7_val_t val, uint32_t min_made,
                      io7_step_t init)
{
    int io0 = nds_jit_io7;
    blk_test_jit_iod(B, 0);
    for (int pass = 0; pass < 2; pass++) {
        nds_jit_io7 = pass ? JIO7_ALL & ~bit : JIO7_ALL;
        if (init) init(A, B);
        uint32_t t0 = blk_test_jit_thunks(B, 1), bad = 0, runs = 0, served = 0;
        for (int rep = 0; rep < 150; rep++)
            for (unsigned i = 0; i < ns; i++) {
                blk_test_cpu_t st;
                uint32_t ga, gb, na = 0;
                while (na < 6 && s[i].a[na]) na++;
                state(&st, 1, 0, 0x1F);
                st.r[15] = code + 0x200 * (uint32_t) pass + 16 * i;
                st.r[1] = s[i].a[rnd() % na];
                st.r[0] = val(st.r[1], s[i].size);
                uint64_t b0 = blk_test_slow(B, 1);
                if (!one(name, 1, 0, s[i].w, &st)) bad++;
                if (blk_test_next_event(A, &ga) != blk_test_next_event(B, &gb) || ga != gb || blk_test_events(A) != blk_test_events(B) ||
                    blk_test_irq_get(A, 0) != blk_test_irq_get(B, 0) || blk_test_irq_get(A, 1) != blk_test_irq_get(B, 1) ||
                    blk_test_halted(A, 0) != blk_test_halted(B, 0))
                    bad++;
                if (rep) { runs++; served += blk_test_slow(B, 1) == b0; }
            }
        uint32_t made = blk_test_jit_thunks(B, 1) - t0;
        printf("  io arm7 %s thunks, bit %s: %u made, %u of %u runs served by them, %u differ\n", name, pass ? "off" : "on", made,
               served, runs, bad);
        CHECK_EQ_U32(bad, 0);
        if (!pass) {
            CHECK(made >= min_made);
            CHECK(served * 10 >= runs * 9);
        } else {
            CHECK_EQ_U32(made, 0);
            CHECK_EQ_U32(served, 0);
        }
    }
    CHECK(blk_test_state_save(A, "build/tests/jit_mem_io7s_a.state") == 0 && blk_test_state_save(B, "build/tests/jit_mem_io7s_b.state") == 0);
    CHECK(same_files("build/tests/jit_mem_io7s_a.state", "build/tests/jit_mem_io7s_b.state"));
    nds_jit_io7 = io0;
    blk_test_jit_iod(B, 1);
}
#define STRB 0xE5C10000u   /* strb r0, [r1] */
#define STRH 0xE1C100B0u
#define STR  0xE5810000u
#define LDRB 0xE5D10000u
#define LDRH 0xE1D100B0u
#define LDR  0xE5910000u

/* stage 3: the timers' stores (TMxCNT_L / _H w16, TMxCNT w32: the reload, and the controls that start, stop, change
 * the prescaler or count up, with and without the overflow IRQ; the overflows run as events), the counts read between
 * (jit_io_read's), byte and unaligned stores (the C path) */
static void io7_step_tmr(void *a, void *b)
{
    uint32_t x = rnd() % 4, base = 0x04000100u + 4 * x, ctl = rnd() & 0xC7, rel = (rnd() & 1) ? 0xFF00u | (rnd() & 0xFF) : rnd() & 0xFFFF;
    switch (rnd() % 9) {
    case 0: io7_acc(a, b, base, 2, 1, rel); break;
    case 1: case 2: io7_acc(a, b, base + 2, 2, 1, ctl); break;
    case 3: io7_acc(a, b, base, 4, 1, rel | ctl << 16); break;
    case 4: io7_acc(a, b, base, 2, 0, 0); break;
    case 5: io7_acc(a, b, base + 2, 2, 0, 0); break;
    case 6: io7_acc(a, b, base + 2 + (rnd() & 1), 1, 1, ctl); break;   /* bytes: the C path */
    case 7: io7_acc(a, b, base + 1, 2, 1, rel); break;                  /* unaligned: the C path */
    default: io7_acc(a, b, base + 2, 4, 1, rel); break;                 /* unaligned word */
    }
}
static uint32_t io7_val_tmr(uint32_t addr, int size)
{
    uint32_t ctl = rnd() & 0xC7, rel = 0xF000u | (rnd() & 0xFFF);
    return size == 4 ? rel | ctl << 16 : (addr & 2) ? ctl : rel;
}
static void io_tmr7(void)
{
    static const io7site_t s[] = {
        { STRH, 2, { 0x4000104, 0x4000106, 0x4000100, 0x400010E, 0x4000108, 0 } },   /* the family: any timer, L or H */
        { STRH, 2, { 0x4000106, 0 } },
        { STR, 4, { 0x4000104, 0x400010C, 0x4000100, 0 } } };
    io7_both("timers", JIO7_TMR_W, 0, io7_step_tmr, 1500, 1);
    io7_sites("timers", JIO7_TMR_W, s, 3, CODE7 + 0x1000, io7_val_tmr, 3, 0);
    for (uint32_t x = 0; x < 4; x++) { blk_test_write(A, 1, 0x4000102u + 4 * x, 2, 0); blk_test_write(B, 1, 0x4000102u + 4 * x, 2, 0); }
}

/* stage 4: SPI. SPICNT stores (on / off, the firmware, the touchscreen or the power device, the chip held or
 * released, the transfer IRQ) and SPIDATA stores (a command, then bytes: the firmware's read command's address and
 * data bytes, the touchscreen's X / Y / AUX channels), their reads, the C-path forms between (bytes of SPICNT, words,
 * unaligned). The ARM7 has IME and IE bit 23 set and its I bit cleared now and then: a store with SPICNT bit 14
 * schedules the interrupt, which the events then take */
static void io7_init_spi(void *a, void *b)
{
    blk_test_irq_regs(a, 1, 1, 1u << 23, 0);
    blk_test_irq_regs(b, 1, 1, 1u << 23, 0);
}
static uint32_t io7_spicnt(void)
{
    static const uint16_t dev[4] = { 0x0000, 0x0100, 0x0200, 0x0300 };
    return 0x8000u * (rnd() % 5 != 0) | dev[rnd() % 4] | 0x0800u * (rnd() % 3 != 0) | 0x4000u * (rnd() % 3 == 0) |
           (rnd() & 3) | (rnd() & 0x0480u);
}
static uint32_t io7_spidata(void)
{
    static const uint8_t cmd[6] = { 0x03, 0x03, 0xD0, 0x90, 0xE0, 0x05 };   /* firmware read; touch X, Y, AUX; others */
    return (rnd() & 1) ? cmd[rnd() % 6] : rnd() & 0xFF;
}
static void io7_step_spi(void *a, void *b)
{
    if (rnd() % 8 == 0) { int m = (int) (rnd() & 1); blk_test_irq_mask(a, 1, m); blk_test_irq_mask(b, 1, m); }
    if (rnd() % 16 == 0) { blk_test_irq_regs(a, 1, 1, 1u << 23, 0); blk_test_irq_regs(b, 1, 1, 1u << 23, 0); }
    switch (rnd() % 12) {
    case 0: case 1: io7_acc(a, b, 0x40001C0, 2, 1, io7_spicnt()); break;
    case 2: case 3: case 4: io7_acc(a, b, 0x40001C2, 2, 1, io7_spidata() | (rnd() & 0xFF00)); break;
    case 5: io7_acc(a, b, 0x40001C2, 1, 1, io7_spidata()); break;
    case 6: io7_acc(a, b, 0x40001C0, 2, 0, 0); break;
    case 7: io7_acc(a, b, 0x40001C2, 1 + (rnd() & 1), 0, 0); break;
    case 8: io7_acc(a, b, 0x40001C0 + (rnd() & 1), 1, 1, io7_spicnt() >> (8 * (rnd() & 1))); break;   /* the C path */
    case 9: io7_acc(a, b, 0x40001C0, 4, 1, io7_spicnt() | io7_spidata() << 16); break;              /* SPICNT + SPIDATA */
    case 10: io7_acc(a, b, 0x40001C0, 4, 0, 0); break;
    default: io7_acc(a, b, 0x40001C1 + (rnd() & 2), 1, (int) (rnd() & 1), io7_spidata()); break;   /* 0x1C1 / 0x1C3 */
    }
}
static uint32_t io7_val_spi(uint32_t addr, int size)
{
    (void) size;
    return (addr & 2) ? io7_spidata() : io7_spicnt();
}
static void io_spi7(void)
{
    static const io7site_t s[] = {
        { STRH, 2, { 0x40001C0, 0 } }, { STRH, 2, { 0x40001C2, 0 } }, { STRB, 1, { 0x40001C2, 0 } },
        { LDRH, 2, { 0x40001C0, 0 } }, { LDRH, 2, { 0x40001C2, 0 } }, { LDRB, 1, { 0x40001C2, 0 } } };
    io7_both("SPI", JIO7_SPI, io7_init_spi, io7_step_spi, 1500, 1);
    io7_sites("SPI", JIO7_SPI, s, 6, CODE7 + 0x1400, io7_val_spi, 6, 0);
    blk_test_write(A, 1, 0x40001C0, 2, 0);
    blk_test_write(B, 1, 0x40001C0, 2, 0);
}

/* issue #79: the card's save chip, AUXSPICNT and AUXSPIDATA. Whole commands (read and write, status, write enable, any
 * byte), an address and up to 40 data bytes, the chip held or let go before the last one, polls of AUXSPICNT and both
 * widths of AUXSPIDATA between, and the C-path forms (AUXSPICNT's bytes, words, unaligned). The first command of a run
 * decides the chip, as in NooDS: 0.5 KB, 64 KB or 512 KB. The state files hold the save memory, so what was written to
 * it is compared too. Nothing may schedule an event */
static uint32_t io7_aux_first;
static void io7_aux_cmd(void *a, void *b, uint32_t cmd)
{
    uint32_t n = 1 + rnd() % 44, hold = rnd() % 8 != 0;
    io7_acc(a, b, 0x40001A0, 2, 1, 0xA040u | (rnd() & 0x4003));   /* on, the save chip's bus, held (the IRQ bit now and then) */
    io7_acc(a, b, 0x40001A2, 1 + (rnd() & 1), 1, cmd);
    for (uint32_t i = 0; i < n; i++) {
        if (i + 1 == n && hold) io7_acc(a, b, 0x40001A0, 2, 1, 0xA000u);   /* let go behind the last byte */
        io7_acc(a, b, 0x40001A2, 1 + (rnd() & 1), 1, i < 2 && rnd() % 4 ? rnd() & 1 : rnd() & 0xFFFF);
        if (rnd() % 3 == 0) io7_acc(a, b, 0x40001A0, 2, 0, 0);
        if (rnd() % 3) io7_acc(a, b, 0x40001A2, 1 + (rnd() & 1), 0, 0);
    }
}
static void io7_init_aux(void *a, void *b) { io7_aux_cmd(a, b, io7_aux_first); }
static uint32_t io7_auxcnt(void) { return 0xA000u | 0x40u * (rnd() % 4 != 0) | (rnd() & 0x4003) | (rnd() % 16 ? 0 : rnd() & 0xFFFF); }
static uint32_t io7_auxdata(void)
{
    static const uint8_t cmd[8] = { 0x03, 0x03, 0x02, 0x0A, 0x0B, 0x05, 0x06, 0x9F };
    return (rnd() & 1) ? cmd[rnd() % 8] : rnd() & 0xFF;
}
static void io7_step_aux(void *a, void *b)
{
    switch (rnd() % 12) {
    case 0: case 1: case 2: io7_aux_cmd(a, b, io7_auxdata()); break;
    case 3: io7_acc(a, b, 0x40001A0, 2, 1, io7_auxcnt()); break;
    case 4: io7_acc(a, b, 0x40001A2, 2, 1, io7_auxdata() | (rnd() & 0xFF00)); break;
    case 5: io7_acc(a, b, 0x40001A2, 1, 1, io7_auxdata()); break;
    case 6: io7_acc(a, b, 0x40001A0, 2, 0, 0); break;
    case 7: io7_acc(a, b, 0x40001A2, 1 + (rnd() & 1), 0, 0); break;
    case 8: io7_acc(a, b, 0x40001A0 + (rnd() & 1), 1, (int) (rnd() & 1), io7_auxcnt() >> (8 * (rnd() & 1))); break;   /* the C path */
    case 9: io7_acc(a, b, 0x40001A0, 4, 1, io7_auxcnt() | io7_auxdata() << 16); break;                   /* both registers */
    case 10: io7_acc(a, b, 0x40001A0, 4, 0, 0); break;
    default: io7_acc(a, b, 0x40001A1 + (rnd() & 2), 1 + (rnd() & 1), (int) (rnd() & 1), io7_auxdata()); break;   /* 0x1A1 / 0x1A3 */
    }
}
static uint32_t io7_val_aux(uint32_t addr, int size)
{
    (void) size;
    return (addr & 2) ? io7_auxdata() : io7_auxcnt();
}
static void io_aux7(void)
{
    static const io7site_t s[] = {
        { STRH, 2, { 0x40001A0, 0 } }, { STRH, 2, { 0x40001A2, 0 } }, { STRB, 1, { 0x40001A2, 0 } },
        { LDRH, 2, { 0x40001A0, 0 } }, { LDRH, 2, { 0x40001A2, 0 } }, { LDRB, 1, { 0x40001A2, 0 } } };
    static const uint8_t first[3] = { 0x0B, 0x02, 0x0A };   /* 0.5 KB, 64 KB, 512 KB */
    static const char *const chip[3] = { "save chip, 0.5 KB", "save chip, 64 KB", "save chip, 512 KB" };
    uint32_t seed = rs;   /* (what follows keeps its random numbers) */
    for (int k = 0; k < 3; k++) {
        io7_aux_first = first[k];
        io7_both(chip[k], JIO7_AUX, io7_init_aux, io7_step_aux, 1000, 0);
        CHECK_EQ_U32(io7_sched, 0);
    }
    io7_sites("save chip", JIO7_AUX, s, 6, CODE7 + 0x2800, io7_val_aux, 6, 0);
    blk_test_write(A, 1, 0x40001A0, 2, 0);
    blk_test_write(B, 1, 0x40001A0, 2, 0);
    rs = seed;
}

/* stage 5: RCNT, EXTKEYIN and the RTC. Every form of the three (RCNT and EXTKEYIN stores do nothing), the RTC's
 * register written at random and, now and then, a whole bit-banged transaction: CS up, a command sent MSB first on
 * the SCK edges (read date / time, time, status, a status write, or any byte), then up to 56 data bits, the data bit
 * read back between (the date and time come from the wrapped time / localtime: the same on both) */
static void io7_rtc_cmd(void *a, void *b)
{
    static const uint8_t cmds[5] = { 0x65, 0x67, 0x61, 0x60, 0 };
    uint32_t cmd = cmds[rnd() % 5], bits = 8 + rnd() % 57;
    if (!cmd) cmd = rnd() & 0xFF;
    io7_acc(a, b, 0x4000138, 1, 1, 0x72);   /* CS down, SCK low */
    io7_acc(a, b, 0x4000138, 1, 1, 0x76);   /* CS up */
    for (uint32_t i = 0; i < bits; i++) {
        uint32_t dir = i < 8 || !(cmd & 1) ? 0x70u : 0x60u;   /* (a read's data bits: SIO driven by the RTC) */
        uint32_t sio = i < 8 ? (cmd >> (7 - i)) & 1 : rnd() & 1;
        io7_acc(a, b, 0x4000138, 1, 1, dir | 6 | sio);   /* SCK low */
        io7_acc(a, b, 0x4000138, 1, 1, dir | 4 | sio);   /* SCK high: the edge */
        if (rnd() % 3 == 0) io7_acc(a, b, 0x4000138, 1, 0, 0);
    }
}
static void io7_step_keyrtc(void *a, void *b)
{
    uint32_t v = (rnd() & 1) ? 0x70u | (rnd() & 7) : rnd() & 0xFF;
    switch (rnd() % 16) {
    case 0: io7_rtc_cmd(a, b); break;
    case 1: case 2: case 3: io7_acc(a, b, 0x4000138, 1, 1, v); break;
    case 4: io7_acc(a, b, 0x4000138, 2u << (rnd() & 1), 1, v | (rnd() & 0xFFFFFF00u)); break;   /* (0x139-0x13B ignored) */
    case 5: case 6: io7_acc(a, b, 0x4000138, 1u << (rnd() % 3), 0, 0); break;
    case 7: case 8: io7_acc(a, b, 0x4000136, 1 + (rnd() & 1), 0, 0); break;
    case 9: io7_acc(a, b, 0x4000137, 1, 0, 0); break;
    case 10: io7_acc(a, b, 0x4000134, 1u << (rnd() % 3), 0, 0); break;
    case 11: io7_acc(a, b, 0x4000135, 1, 0, 0); break;
    case 12: io7_acc(a, b, 0x4000134 + (rnd() & 3), 1, 1, rnd()); break;
    case 13: io7_acc(a, b, 0x4000134 + 2 * (rnd() & 1), 2, 1, rnd()); break;
    case 14: io7_acc(a, b, 0x4000134, 4, 1, rnd()); break;
    default: io7_acc(a, b, 0x4000135 + 2 * (rnd() & 1), 2, (int) (rnd() & 1), rnd()); break;   /* unaligned: the C path */
    }
}
static uint32_t io7_val_keyrtc(uint32_t addr, int size)
{
    (void) size;
    return (addr & 0xFFF) == 0x138 ? 0x70u | (rnd() & 7) : rnd();
}
static void io_keyrtc7(void)
{
    static const io7site_t s[] = {
        { LDRH, 2, { 0x4000136, 0 } }, { LDRB, 1, { 0x4000137, 0 } }, { LDRB, 1, { 0x4000138, 0 } }, { STRB, 1, { 0x4000138, 0 } },
        { STRH, 2, { 0x4000138, 0 } }, { STRH, 2, { 0x4000134, 0 } }, { LDR, 4, { 0x4000134, 0 } } };
    io7_both("RCNT / EXTKEYIN / RTC", JIO7_KEYRTC, 0, io7_step_keyrtc, 1500, 0);
    io7_sites("RCNT / EXTKEYIN / RTC", JIO7_KEYRTC, s, 7, CODE7 + 0x1800, io7_val_keyrtc, 7, 0);
}

/* stage 5: DISPSTAT stores (bytes, halfwords, words: VCOUNT's half ignored), the VCount setting and the IRQ enables
 * at random, with the ARM7's IME and IE (VBlank, HBlank, VCount) set and its I bit toggled: the scanline events take
 * what the settings send; reads of DISPSTAT and VCOUNT (jit_io_read's) between */
static void io7_init_disp(void *a, void *b)
{
    blk_test_irq_regs(a, 1, 1, 7, 0);
    blk_test_irq_regs(b, 1, 1, 7, 0);
}
static void io7_step_disp(void *a, void *b)
{
    uint32_t v = (rnd() % 263) << 8 | (rnd() & 0xB8) | (rnd() & 7);
    if (rnd() % 8 == 0) { int m = (int) (rnd() & 1); blk_test_irq_mask(a, 1, m); blk_test_irq_mask(b, 1, m); }
    if (rnd() % 16 == 0) { blk_test_irq_regs(a, 1, 1, 7, 0); blk_test_irq_regs(b, 1, 1, 7, 0); }
    switch (rnd() % 8) {
    case 0: case 1: io7_acc(a, b, 0x4000004, 2, 1, v); break;
    case 2: io7_acc(a, b, 0x4000004 + (rnd() & 1), 1, 1, v >> (8 * (rnd() & 1))); break;
    case 3: io7_acc(a, b, 0x4000004, 4, 1, v | rnd() << 16); break;
    case 4: case 5: io7_acc(a, b, 0x4000004, 2, 0, 0); break;
    case 6: io7_acc(a, b, 0x4000005, 2, 1, v); break;   /* unaligned: the C path */
    default: io7_acc(a, b, 0x4000006, 2, 0, 0); break;
    }
}
static uint32_t io7_val_disp(uint32_t addr, int size)
{
    uint32_t v = (rnd() % 263) << 8 | (rnd() & 0xB8);
    return size == 1 ? (v >> (8 * (addr & 1))) & 0xFF : v;
}
static void io_disp7(void)
{
    static const io7site_t s[] = {
        { STRH, 2, { 0x4000004, 0 } }, { STRB, 1, { 0x4000004, 0 } }, { STRB, 1, { 0x4000005, 0 } }, { STR, 4, { 0x4000004, 0 } } };
    uint32_t d = blk_test_read(A, 1, 0x4000004, 2);
    io7_both("DISPSTAT", JIO7_DISP_W, io7_init_disp, io7_step_disp, 1500, 0);
    io7_sites("DISPSTAT", JIO7_DISP_W, s, 4, CODE7 + 0x1C00, io7_val_disp, 4, 0);
    blk_test_write(A, 1, 0x4000004, 2, d);
    blk_test_write(B, 1, 0x4000004, 2, d);
}

/* stage 5: IPCFIFORECV. The ARM9 sends words (1-4 at a time, an error when full), the ARM7 pops them (word loads:
 * served; halfword and byte loads pop too: the C path) and reads IPCFIFOCNT; the ARM9's send-empty IRQ on and off,
 * its IME, its I bit and its halt bit toggled: an emptying pop then schedules ARM9_INTERRUPT or unhalts the ARM9
 * (UPDATE_RUN), which the events run; the ARM7's FIFO switched off and on now and then */
static void io7_init_fifo(void *a, void *b)
{
    void *c[2] = { a, b };
    for (int k = 0; k < 2; k++) {
        blk_test_write(c[k], 0, 0x4000184, 2, 0xC00C);   /* ARM9: on, errors and its send FIFO cleared, the send-empty IRQ */
        blk_test_write(c[k], 1, 0x4000184, 2, 0xC008);   /* ARM7: on, errors and its send FIFO cleared */
        blk_test_irq_regs(c[k], 0, 1, 1u << 17, 0);
    }
}
static void io7_step_fifo(void *a, void *b)
{
    uint32_t k = rnd() % 16;   /* (fewer words sent than popped: the FIFO empties often) */
    if (k < 2) {
        for (uint32_t n = 1 + rnd() % 3; n; n--) {
            uint32_t w = rnd();
            blk_test_write(a, 0, 0x4000188, 4, w);
            blk_test_write(b, 0, 0x4000188, 4, w);
        }
    } else if (k < 8 || k == 15) io7_acc(a, b, 0x4100000, 4, 0, 0);
    else if (k == 8) io7_acc(a, b, 0x4000184, 2, 0, 0);
    else if (k == 9) io7_acc(a, b, 0x4100000, 2u >> (rnd() & 1), 0, 0);
    else if (k == 10) { blk_test_halt(a, 0, 1); blk_test_halt(b, 0, 1); }
    else if (k == 11) { int m = (int) (rnd() & 1); blk_test_irq_mask(a, 0, m); blk_test_irq_mask(b, 0, m); }
    else if (k == 12) { uint32_t ime = rnd() % 4 != 0; blk_test_irq_regs(a, 0, ime, 1u << 17, 0); blk_test_irq_regs(b, 0, ime, 1u << 17, 0); }
    else if (k == 13) io7_acc(a, b, 0x4000184, 2, 1, (rnd() % 4) ? 0xC000 : 0x4000);
    else { uint32_t v = 0x8000u | 4 * (rnd() % 4 != 0); blk_test_write(a, 0, 0x4000184, 2, v); blk_test_write(b, 0, 0x4000184, 2, v); }
}
static uint32_t io7_val_fifo(uint32_t addr, int size)
{
    (void) addr; (void) size;
    if (rnd() % 3) {   /* (a word sent on both suite cores before most pops) */
        uint32_t w = rnd();
        blk_test_write(A, 0, 0x4000188, 4, w);
        blk_test_write(B, 0, 0x4000188, 4, w);
    }
    return 0;
}
static void io_fifo7(void)
{
    static const io7site_t s[] = { { LDR, 4, { 0x4100000, 0 } } };
    io7_both("IPCFIFORECV", JIO7_FIFO_R, io7_init_fifo, io7_step_fifo, 1500, 2);
    io7_sites("IPCFIFORECV", JIO7_FIFO_R, s, 1, CODE7 + 0x2000, io7_val_fifo, 1, io7_init_fifo);
    blk_test_write(A, 0, 0x4000184, 2, 0x0008);
    blk_test_write(B, 0, 0x4000184, 2, 0x0008);
    blk_test_write(A, 1, 0x4000184, 2, 0x0008);
    blk_test_write(B, 1, 0x4000184, 2, 0x0008);
}

/* dec05 io7t (review2-dec05-E2 N1): the ARM7's LDM / STM runs over the lane's registers. jit.c jit_ioblk_try builds a
 * run thunk (stub_ioblk) from jit_io_thunk's function for every word, and jit_io_thunk asks jit_io7_thunk first for
 * every ARM7 address: with the lane's bits on, a run whose every word has a lane function (DISPSTAT stores; RCNT /
 * EXTKEYIN and the RTC both ways; SOUNDCNT both ways, its store class 1; IPCFIFORECV loads, class 1) is served by a
 * run thunk; a run that goes on to a register with none (0x008, 0x13C, SOUNDBIAS, 0x04100004) or over a sound
 * channel's registers (a family's: no single-register function) keeps jit_c_block, a word at a time. Each site one
 * instruction (ARM IA / IB / DB, with and without writeback; Thumb LDMIA / STMIA, which jit_c_block hands to
 * jit_ioblk_try the same way), run again and again against the interpreter: registers and cycles (one()), then the
 * registers stored read back on both cores, the next event, the events' count, both CPUs' IME / IE / IF and halt
 * bits. Bit on (JIO7_ALL): a thunked site's runs after the first take no C-path access and the run thunks
 * (blk_test_jit_ioblk) are exactly the sites expected; the others take the C path every run. Its family's bit off
 * (the others on), on new sites: no thunk, every run the C path. The FIFO sites: before a run the ARM9 sends 0-3 words,
 * its send-empty IRQ enabled and acknowledged, its IME and halt bit set now and then: pops that empty the FIFO (IRQ 17
 * on the ARM9, an unhalt) and pops of an empty FIFO. The state files at the end. */
typedef struct { uint32_t w; uint8_t thumb, thunk, kind, bit; uint32_t a; } io7blk_t;   /* kind: 0 DISPSTAT, 1 RCNT / RTC,
                                                                                         * 2 SOUNDCNT, 3 a channel, 4 FIFO */
static uint32_t io7blk_val(int kind)
{
    switch (kind) {
    case 0: return io7_val_disp(0x4000004, 2) | rnd() << 16;
    case 1: return (rnd() % 8) ? (rnd() & 0xFFFFFF00u) | 0x70u | (rnd() & 7) : rnd();   /* (RCNT, 0x13C: ignored) */
    case 2: return (rnd() % 8 ? 0x8000u : 0) | (rnd() & 0x3F7Fu) | (rnd() & 0x3FFu) << 16;   /* (SOUNDBIAS: 10 bits) */
    default: return rnd();
    }
}
static uint32_t io7blk_read(void *c, int kind, uint32_t ch)   /* the registers a store run wrote, read back */
{
    switch (kind) {
    case 0: return blk_test_read(c, 1, 0x4000004, 2);
    case 1: return blk_test_read(c, 1, 0x4000138, 1);
    case 2: return blk_test_read(c, 1, 0x4000500, 2) | blk_test_read(c, 1, 0x4000504, 2) << 16;
    case 3: return blk_test_read(c, 1, 0x4000400u + 16 * ch, 4);
    default: return blk_test_read(c, 1, 0x4000184, 2);   /* (IPCFIFOCNT: never the FIFO, a read pops) */
    }
}
static void io_block7(void)
{
#define K JIO7_KEYRTC
    static const io7blk_t s[] = {
        { 0xE8810001u, 0, 1, 0, JIO7_DISP_W, 0x4000004 },   /* stmia r1, {r0}: DISPSTAT */
        { 0xE9810001u, 0, 1, 0, JIO7_DISP_W, 0x4000000 },   /* stmib r1, {r0}: DISPSTAT */
        { 0xE8A10001u, 0, 1, 0, JIO7_DISP_W, 0x4000004 },   /* stmia r1!, {r0} */
        { 0xE8810005u, 0, 0, 0, JIO7_DISP_W, 0x4000004 },   /* stmia r1, {r0, r2}: DISPSTAT, 0x008 (none): C path */
        { 0xE8810005u, 0, 1, 1, K, 0x4000134 },             /* stmia r1, {r0, r2}: RCNT / EXTKEYIN, RTC */
        { 0xE8A10005u, 0, 1, 1, K, 0x4000134 },             /* stmia r1!, {r0, r2} */
        { 0xE9810004u, 0, 1, 1, K, 0x4000134 },             /* stmib r1, {r2}: RTC */
        { 0xE9010005u, 0, 1, 1, K, 0x400013C },             /* stmdb r1, {r0, r2}: RCNT, RTC */
        { 0xE881000Du, 0, 0, 1, K, 0x4000134 },             /* stmia r1, {r0, r2, r3}: RCNT, RTC, 0x13C: C path */
        { 0xE881000Cu, 0, 0, 1, K, 0x4000138 },             /* stmia r1, {r2, r3}: RTC, 0x13C: C path */
        { 0xE8810001u, 0, 1, 2, JIO7_SND_W, 0x4000500 },    /* stmia r1, {r0}: SOUNDCNT (class 1) */
        { 0xE8A10001u, 0, 1, 2, JIO7_SND_W, 0x4000500 },    /* stmia r1!, {r0} */
        { 0xE8810005u, 0, 0, 2, JIO7_SND_W, 0x4000500 },    /* stmia r1, {r0, r2}: SOUNDCNT, SOUNDBIAS: C path */
        { 0xE881001Du, 0, 0, 3, JIO7_SND_W, 0x4000400 },    /* stmia r1, {r0, r2-r4}: a channel's CNT, SAD, TMR, LEN */
        { 0xE981001Cu, 0, 0, 3, JIO7_SND_W, 0x4000400 },    /* stmib r1, {r2-r4}: SAD, TMR / PNT, LEN */
        { 0xC105u, 1, 1, 1, K, 0x4000134 },                 /* Thumb stmia r1!, {r0, r2}: RCNT, RTC */
        { 0xE891000Cu, 0, 1, 1, K, 0x4000134 },             /* ldmia r1, {r2, r3}: RCNT / EXTKEYIN, RTC */
        { 0xE8B1000Cu, 0, 1, 1, K, 0x4000134 },             /* ldmia r1!, {r2, r3} */
        { 0xE9910004u, 0, 1, 1, K, 0x4000134 },             /* ldmib r1, {r2}: RTC */
        { 0xE8910004u, 0, 1, 1, K, 0x4000138 },             /* ldmia r1, {r2}: RTC */
        { 0xE911000Cu, 0, 1, 1, K, 0x400013C },             /* ldmdb r1, {r2, r3}: RCNT, RTC */
        { 0xE891001Cu, 0, 0, 1, K, 0x4000134 },             /* ldmia r1, {r2-r4}: RCNT, RTC, 0x13C: C path */
        { 0xE8910004u, 0, 1, 2, JIO7_SND_R, 0x4000500 },    /* ldmia r1, {r2}: SOUNDCNT */
        { 0xE891000Cu, 0, 0, 2, JIO7_SND_R, 0x4000500 },    /* ldmia r1, {r2, r3}: SOUNDCNT, SOUNDBIAS: C path */
        { 0xC905u, 1, 1, 1, K, 0x4000134 },                 /* Thumb ldmia r1!, {r0, r2}: RCNT, RTC */
        { 0xE8910004u, 0, 1, 4, JIO7_FIFO_R, 0x4100000 },   /* ldmia r1, {r2}: IPCFIFORECV (class 1) */
        { 0xE8B10004u, 0, 1, 4, JIO7_FIFO_R, 0x4100000 },   /* ldmia r1!, {r2} */
        { 0xE9910004u, 0, 1, 4, JIO7_FIFO_R, 0x40FFFFC },   /* ldmib r1, {r2} */
        { 0xE891000Cu, 0, 0, 4, JIO7_FIFO_R, 0x4100000 },   /* ldmia r1, {r2, r3}: IPCFIFORECV, 0x04100004: C path */
        { 0xC904u, 1, 1, 4, JIO7_FIFO_R, 0x4100000 } };     /* Thumb ldmia r1!, {r2} */
#undef K
    const unsigned ns = sizeof s / sizeof s[0];
    unsigned nthunk = 0;
    for (unsigned i = 0; i < ns; i++) nthunk += s[i].thunk;
    /* a core pair of its own (the suite's are filled with earlier cases' blocks: a block-cache flush in the middle would
     * undo the thunks counted), as the suite's: A the slice interpreter (the oracle, the shadow's store log), B the JIT;
     * both from one saved state (a fresh core's saved bytes include bytes it never wrote) */
    void *suite_a = A, *suite_b = B;
    int jit0 = nds_cpu_jit, io0 = nds_jit_io7;
    nds_cpu_jit = 0;
    A = blk_test_open(1);
    nds_cpu_jit = jit0;
    B = blk_test_open(1);
    CHECK(A && B);
    if (A && B) {
        blk_test_jit_shadow(A);
        CHECK(blk_test_state_save(A, "build/tests/jit_mem_io7b_0.state") == 0 &&
              blk_test_state_load(A, "build/tests/jit_mem_io7b_0.state") == 0 &&
              blk_test_state_load(B, "build/tests/jit_mem_io7b_0.state") == 0);
        blk_test_jit_iod(B, 0);
        io7_init_fifo(A, B);
        for (int pass = 0; pass < 2; pass++)   /* (every site's code first: new code written into the page later would
                                                * kill the blocks already there, and their thunks with them) */
            for (unsigned i = 0; i < ns; i++) put_code(1, CODE7 + 0x2400 + 0x200 * (uint32_t) pass + 16 * i, s[i].thumb, s[i].w);
    }
    for (int pass = 0; A && B && pass < 2; pass++) {
        uint32_t t0 = blk_test_jit_thunks(B, 1), k0 = blk_test_jit_ioblk(B, 1), bad = 0, bad_site = ~0u;
        uint32_t runs[2] = { 0, 0 }, served[2] = { 0, 0 }, empties = 0, irq17 = 0, unhalts = 0, sched = 0, empty_pops = 0;
        for (int rep = 0; rep < 120; rep++)
            for (unsigned i = 0; i < ns; i++) {
                blk_test_cpu_t st;
                uint32_t ga, gb, ch = rnd() % 16;
                nds_jit_io7 = pass ? JIO7_ALL & ~s[i].bit : JIO7_ALL;
                state(&st, 1, s[i].thumb, 0x1F);
                st.r[15] = CODE7 + 0x2400 + 0x200 * (uint32_t) pass + 16 * i;
                st.r[1] = s[i].a + (s[i].kind == 3 ? 16 * ch : 0);
                st.r[0] = st.r[2] = st.r[3] = st.r[4] = 0;
                for (int r = 0; r < 5; r++) if (r != 1) st.r[r] = io7blk_val(s[i].kind);
                if (s[i].kind == 3) {   /* a channel's CNT (one-shot or not, started or not), SAD, TMR | PNT, LEN */
                    uint32_t v = rnd();
                    st.r[0] = (v & 0x7F037F7Fu) | (rnd() % 3) << 29 | (rnd() & 1) << 31;
                    st.r[2] = 0x02280000u + (v & 0x1FFCu);
                    st.r[3] = 0xF000u | (v & 0xFFF) | (rnd() & 0x3F) << 16;
                    st.r[4] = 1 + (rnd() & 7);
                }
                uint32_t e9 = 0, h9 = 0, fc = 0, n9 = 0;
                if (s[i].kind == 4) {   /* the ARM9's side of the FIFO */
                    uint32_t ime = rnd() % 4 != 0;   /* (IME off now and then; the I bit set: an unhalt, clear: the
                                                       * interrupt scheduled) */
                    int m = (int) (rnd() & 1);
                    for (int k = 0; k < 2; k++) {
                        void *c = k ? B : A;
                        blk_test_write(c, 0, 0x4000214, 4, 1u << 17);   /* (IF bit 17 acknowledged) */
                        blk_test_irq_regs(c, 0, ime, 1u << 17, 0);
                        blk_test_irq_mask(c, 0, m);
                    }
                    for (uint32_t n = rnd() % 3 ? 0 : 1 + rnd() % 3; n; n--) {   /* (fewer words sent than popped) */
                        uint32_t w = rnd();
                        blk_test_write(A, 0, 0x4000188, 4, w);
                        blk_test_write(B, 0, 0x4000188, 4, w);
                    }
                    if (rnd() % 3 == 0) { blk_test_halt(A, 0, 1); blk_test_halt(B, 0, 1); }
                    fc = blk_test_read(B, 1, 0x4000184, 2);
                    h9 = blk_test_halted(B, 0);
                    e9 = blk_test_read(B, 0, 0x4000214, 4) & (1u << 17);
                    n9 = blk_test_events(B);
                }
                uint64_t b0 = blk_test_slow(B, 1);
                if (!one("io_block7", 1, s[i].thumb, s[i].w, &st)) bad++, bad_site = i;
                uint64_t b1 = blk_test_slow(B, 1);
                if (blk_test_next_event(A, &ga) != blk_test_next_event(B, &gb) || ga != gb || blk_test_events(A) != blk_test_events(B) ||
                    blk_test_irq_get(A, 0) != blk_test_irq_get(B, 0) || blk_test_irq_get(A, 1) != blk_test_irq_get(B, 1) ||
                    blk_test_halted(A, 0) != blk_test_halted(B, 0) || blk_test_halted(A, 1) != blk_test_halted(B, 1) ||
                    io7blk_read(A, s[i].kind, ch) != io7blk_read(B, s[i].kind, ch))
                    bad++, bad_site = i;
                if (s[i].kind == 4) {
                    empty_pops += (fc & 0x100) != 0;   /* (the ARM7's receive FIFO empty before the run) */
                    empties += !(fc & 0x100) && (blk_test_read(B, 1, 0x4000184, 2) & 0x100);
                    irq17 += !e9 && (blk_test_read(B, 0, 0x4000214, 4) & (1u << 17));
                    unhalts += h9 && !blk_test_halted(B, 0);
                    sched += blk_test_events(B) > n9;
                    blk_test_halt(A, 0, 0); blk_test_halt(B, 0, 0);
                }
                if (rep) {
                    int t = !pass && s[i].thunk;
                    runs[t]++;
                    served[t] += b1 == b0;
                }
            }
        uint32_t made = blk_test_jit_thunks(B, 1) - t0, blk = blk_test_jit_ioblk(B, 1) - k0;
        printf("  io arm7 LDM / STM runs, bits %s: %u sites (%u with a run thunk expected), %u thunks made, %u run thunks; "
               "%u of %u runs served by them, %u of %u others; FIFO: %u pops emptied it (%u raised IRQ 17 on the ARM9, %u "
               "unhalted it, %u scheduled an event), %u popped it empty; %u differ\n", pass ? "off" : "on", ns, pass ? 0 : nthunk,
               made, blk, served[1], runs[1], served[0], runs[0], empties, irq17, unhalts, sched, empty_pops, bad);
        if (bad) printf("    the last site that differs: %u (%08x)\n", bad_site, bad_site < ns ? s[bad_site].w : 0);
        CHECK_EQ_U32(bad, 0);
        CHECK_EQ_U32(served[0], 0);   /* (no thunk: every run through the C path) */
        if (!pass) {
            CHECK_EQ_U32(made, nthunk);
            CHECK_EQ_U32(blk, nthunk);
            CHECK_EQ_U32(served[1], runs[1]);
            CHECK(empties > 20 && irq17 > 10 && unhalts > 0 && sched > 0 && empty_pops > 20);
        } else {
            CHECK_EQ_U32(made, 0);
            CHECK_EQ_U32(blk, 0);
        }
    }
    if (A && B) {
        CHECK(blk_test_state_save(A, "build/tests/jit_mem_io7b_a.state") == 0 && blk_test_state_save(B, "build/tests/jit_mem_io7b_b.state") == 0);
        CHECK(same_files("build/tests/jit_mem_io7b_a.state", "build/tests/jit_mem_io7b_b.state"));
    }
    nds_jit_io7 = io0;
    if (A) blk_test_close(A);
    if (B) blk_test_close(B);
    A = suite_a;
    B = suite_b;
    blk_test_jit_shadow(A);
}

/* stage 3, step 2: the ARM7's stores to a page of its own WRAM that holds code (write-slow for the code; jit.c
 * jit_cwthunk_try, jit_stubs.S stub7_cw*). An ARM7 instruction is run at 0x03800100 so that the page holds decoded
 * code, then str/strh/strb sites store again and again into that 16 KB page: 256-byte granules without code (served by
 * the thunk after the first time), the granule with the code (the C path: the block is invalidated on both cores, and
 * run again to show it), and, once no code is left in the page, the page write-fast again (the thunk's entry no
 * longer matches). Registers, cycles and the bytes read back against the interpreter. */
static void io_codepage(void)
{
    static const uint32_t w[4] = { 0xE5810000u, 0xE1C100B0u, 0xE5C10000u,   /* str strh strb r0, [r1] */
                                   0xE881000Du };                          /* stmia r1, {r0, r2, r3} (jit_cwblk_try) */
    blk_test_jit_iod(B, 0);
    uint32_t t0 = blk_test_jit_thunks(B, 1), bad = 0, runs = 0, served = 0;
    for (int pass = 0; pass < 3; pass++) {
        {   /* code in the page: one ARM7 instruction run at 0x03800100 (passes 0, 1; pass 2: none left after pass 1's
             * store over it, so the page is write-fast again) */
            blk_test_cpu_t st;
            state(&st, 1, 0, 0x1F);
            st.r[15] = 0x03800100u;
            if (pass < 2 && !one("io_codepage code", 1, 0, 0xE2800001u, &st)) bad++;   /* add r0, r0, #1 */
        }
        for (int rep = 0; rep < 8; rep++)
            for (unsigned k = 0; k < 4; k++) {
                blk_test_cpu_t st;
                state(&st, 1, 0, 0x1F);
                st.r[15] = CODE7 + 0x900 + 16 * k;   /* one site per form; its next two instructions in its block */
                st.r[1] = 0x03800400u + 0x100 * (uint32_t) rep + 4 * k + (rnd() & 3);
                if (k == 3) st.r[1] = 0x038004F8u + 0x100 * (uint32_t) rep - 8 * (rnd() & 1);   /* a run over a granule
                                                                                              * border, or not */
                if (k == 3 && rep == 2) st.r[1] = 0x03803FFCu;   /* a run over the 16 KB page's end */
                if (pass == 1 && rep == 5) st.r[1] = 0x03800100u + (k == 0 ? 0 : k == 1 ? 2 : k == 2 ? 3 : 0);   /* over the code */
                if (pass == 1 && rep == 6 && k == 3) st.r[1] = 0x038000F8u;   /* a run ending in the code's granule */
                st.r[0] = rnd();
                uint64_t a0 = blk_test_slow(A, 1), b0 = blk_test_slow(B, 1);
                if (!one("io_codepage", 1, 0, w[k], &st)) bad++;
                if (blk_test_slow(A, 1) != a0) { runs++; served += blk_test_slow(B, 1) == b0; }   /* (slow for the
                                                                     * interpreter: the page holds code; no C path) */
                for (uint32_t x = (st.r[1] & ~3u) - 8; x != (st.r[1] & ~3u) + 12; x += 4)
                    if (blk_test_read(A, 1, x, 4) != blk_test_read(B, 1, x, 4)) bad++;
            }
    }
    uint32_t made = blk_test_jit_thunks(B, 1) - t0;
    printf("  io codepage: %u thunks made, %u of %u stores to the page with code served by a thunk, %u differ\n", made,
           served, runs, bad);
    CHECK(made >= 4);
    CHECK(served * 2 >= runs);
    CHECK_EQ_U32(bad, 0);
    blk_test_jit_iod(B, 1);
}

/* stage 3, step 4: LDM/STM runs to I/O registers (jit.c jit_ioblk_try, jit_stubs.S stub_ioblk): STM runs to the
 * GXFIFO and its mirrors (packed commands and their parameters), to DIV's operands and SQRT's parameter, LDM runs from
 * DIV/SQRT and IE/IF; each form at its own site, run again and again (the thunk serves from the second run on),
 * sometimes at another address (main RAM; a run starting at DIVCNT, which no thunk serves: the site's block stub) and
 * with the DTCM moved over the I/O page and back. Registers, cycles and the next event against the interpreter, then
 * the state files. */
static void io_block(void)
{
    static const struct { uint32_t a, w; uint8_t load, cpu; } f[] = {
        { 0x4000400, 0xE8811FFDu, 0, 0 },   /* stmia r1, {r0, r2-r12}: 12 words over the GXFIFO mirrors */
        { 0x4000400, 0xE881000Du, 0, 0 },   /* stmia r1, {r0, r2, r3} */
        { 0x4000420, 0xE88100FDu, 0, 0 },   /* stmia r1, {r0, r2-r7} from a mirror */
        { 0x4000290, 0xE881001Du, 0, 0 },   /* stmia r1, {r0, r2-r4}: DIVNUMER, DIVDENOM */
        { 0x40002B8, 0xE8810005u, 0, 0 },   /* stmia r1, {r0, r2}: SQRTPARAM */
        { 0x40002A0, 0xE891000Cu, 1, 0 },   /* ldmia r1, {r2, r3}: DIV_RESULT */
        { 0x40002A0, 0xE89103C0u, 1, 0 },   /* ldmia r1, {r6-r9}: DIV_RESULT, DIVREM_RESULT */
        { 0x4000290, 0xE891000Cu, 1, 0 },   /* ldmia r1, {r2, r3}: DIVNUMER back */
        { 0x4000210, 0xE891000Cu, 1, 0 },   /* ldmia r1, {r2, r3}: IE, IF */
        { 0x4000210, 0xE891000Cu, 1, 1 },   /* the same on the ARM7 */
        { 0x40002B4, 0xE8910004u, 1, 0 },   /* ldmia r1, {r2}: SQRT_RESULT */
        /* cpu4: runs over the operand registers alone are moved as memory (jit.c jit_ioblk, d->direct): parts of them,
         * all of them back, and after each store a result read above must still be the oracle's (the due flag) */
        { 0x4000290, 0xE8A1404Au, 0, 0 },   /* stmia r1!, {r1,r3,r6,lr}: original base stored, late writeback */
        { 0x4000290, 0xE8B15044u, 1, 0 },   /* ldmia r1!, {r2,r6,ip,lr}: mixed pinned/state registers */
        { 0x4000298, 0xE8810005u, 0, 0 },   /* stmia r1, {r0, r2}: DIVDENOM alone */
        { 0x40002A0, 0xE891000Cu, 1, 0 },   /* ldmia r1, {r2, r3}: DIV_RESULT after it */
        { 0x400029C, 0xE8810001u, 0, 0 },   /* stmia r1, {r0}: DIVDENOM's high word */
        { 0x40002A8, 0xE891000Cu, 1, 0 },   /* ldmia r1, {r2, r3}: DIVREM_RESULT after it */
        { 0x4000290, 0xE891003Cu, 1, 0 },   /* ldmia r1, {r2-r5}: DIVNUMER, DIVDENOM back */
        { 0x40002BC, 0xE8810004u, 0, 0 },   /* stmia r1, {r2}: SQRTPARAM's high word */
        { 0x40002B4, 0xE8910004u, 1, 0 },   /* ldmia r1, {r2}: SQRT_RESULT after it */
        { 0x40002B8, 0xE891000Cu, 1, 0 } }; /* ldmia r1, {r2, r3}: SQRTPARAM back */
    const unsigned nf = sizeof f / sizeof f[0];
    blk_test_jit_iod(B, 0);
    for (int k = 0; k < 2; k++) { void *c = k ? B : A; blk_test_write(c, 0, 0x4000280, 2, 1); }   /* DIV 64/32 */
    uint32_t t0 = blk_test_jit_thunks(B, 0) + blk_test_jit_thunks(B, 1), bad = 0, runs = 0, served = 0;
    for (int pass = 0; pass < 3; pass++) {
        if (pass == 1)   /* the DTCM over the I/O page, then back (as io_thunk) */
            for (int k = 0; k < 2; k++) { blk_test_cpu_t st; state(&st, 0, 0, 0x1F); st.r[0] = 0x0400000Au; st.r[15] = CODE9 + 0x700; one("io_block dtcm", 0, 0, 0xEE090F11u, &st); }
        if (pass == 2)
            for (int k = 0; k < 2; k++) { blk_test_cpu_t st; state(&st, 0, 0, 0x1F); st.r[0] = 0x027C000Au; st.r[15] = CODE9 + 0x708; one("io_block dtcm", 0, 0, 0xEE090F11u, &st); }
        for (int rep = 0; rep < 10; rep++)
            for (unsigned i = 0; i < nf; i++) {
                blk_test_cpu_t st;
                state(&st, f[i].cpu, 0, 0x1F);
                st.r[15] = (f[i].cpu ? CODE7 : CODE9) + 0xA00 + 16 * i;
                for (int r = 0; r < 13; r++) st.r[r] = (r & 1) ? rnd() : 0x10 + rnd() % 0x30 + (rnd() & 0x1F00);
                st.r[1] = f[i].a;
                if (rep == 4) st.r[1] = DATA + 0x200 + 64 * i;                     /* main RAM */
                if (rep == 7 && !f[i].load) st.r[1] = 0x4000280;                   /* DIVCNT first: not served */
                if (f[i].a == 0x4000290 && !f[i].load) st.r[3] = rnd() & 0xFF;     /* (a small denominator) */
                {   /* stage 5: IE / IF random (the IE, IF LDM thunk reads them) */
                    uint32_t ie = rnd(), irf = rnd();
                    for (int k = 0; k < 2; k++) blk_test_irq_regs(k ? B : A, f[i].cpu, 0, ie, irf);
                }
                uint64_t b0 = blk_test_slow(B, f[i].cpu);
                if (!one("io_block", f[i].cpu, 0, f[i].w, &st)) bad++;
                uint32_t ga, gb, ea = blk_test_next_event(A, &ga), eb = blk_test_next_event(B, &gb);
                if (ea != eb) bad++;
                if (rep && rep != 4 && rep != 7 && pass != 1) { runs++; served += blk_test_slow(B, f[i].cpu) == b0; }
            }
    }
    uint32_t made = blk_test_jit_thunks(B, 0) + blk_test_jit_thunks(B, 1) - t0;
    printf("  io block: %u run forms, %u thunks made, %u of %u runs served by a thunk, %u differ\n", nf, made, served, runs, bad);
    CHECK(made >= nf);
    CHECK_EQ_U32(bad, 0);
    CHECK(served * 4 >= runs * 3);
    CHECK(blk_test_state_save(A, "build/tests/jit_mem_blk_a.state") == 0 && blk_test_state_save(B, "build/tests/jit_mem_blk_b.state") == 0);
    FILE *fa = fopen("build/tests/jit_mem_blk_a.state", "rb"), *fb = fopen("build/tests/jit_mem_blk_b.state", "rb");
    int same_state = fa && fb;
    for (int ca = 0, cb = 0; same_state && (ca != EOF || cb != EOF);) { ca = fgetc(fa); cb = fgetc(fb); if (ca != cb) same_state = 0; }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    CHECK(same_state);
    blk_test_jit_iod(B, 1);
}

/* stage 5 step 1: the HLE IRQ entry (jit.c jit_hle_irq_enter) and return (jit_stubs.S stub_hleret) with the store logs
 * off on both cores (the IRQ frame's words then take the TLB's fast paths on both, as in a game). irq_hle: an interrupt
 * taken in every mode (FIQ: the C path), ARM or Thumb, the IRQ stack in the DTCM / WRAM7, main RAM, across a 16 KB page
 * or misaligned (the C paths), the handler pointer misaligned now and then; the handler ARM or Thumb (ARM -> Thumb by
 * bx, back to the HLE word by bx lr), nested (msr cpsr_c clears I in IRQ mode, the interrupt taken again there, two
 * returns), taken from a halt (the entry then unhalts: UPDATE_RUN), the request acknowledged before the return or left pending (the return's irq_check schedules the interrupt
 * again: back to back), an IntrWait pending at the return now and then (checkWaitFlags in C: may halt the CPU), the
 * lookaside on or off (the return's target from it, or from jit_c_hle_la, or the slice's end in C). irq_ret: the
 * return word alone in every mode with every SPSR (FIQ, USR / SYS, the invalid modes, T and I random) and random stack
 * words. After every step: every register and bank, the CPSR / SPSRs, the next pc, the cycles, the next event and
 * Core::globalCycles, the halt bits, and the stack words read back, against the interpreter. */
static int irq_cmp(const char *name, int cpu, uint32_t lo, uint32_t n, uint32_t ca, uint32_t cb)
{
    blk_test_cpu_t a, b;
    const char *why = 0;
    blk_test_get(A, cpu, &a);
    blk_test_get(B, cpu, &b);
    cls_t *k = C(name);
    k->cases++;
    int ok = same(&a, &b, &why);
    uint32_t ga, gb, ea = blk_test_next_event(A, &ga), eb = blk_test_next_event(B, &gb);
    if (ok && ca != cb) { ok = 0; why = "cycles"; }
    if (ok && (ea != eb || ga != gb)) { ok = 0; why = "next event / global time"; }
    if (ok && blk_test_events(A) != blk_test_events(B)) { ok = 0; why = "events pending"; }
    if (ok && blk_test_irq_get(A, cpu) != blk_test_irq_get(B, cpu)) { ok = 0; why = "IME / IE / IF"; }
    if (ok && blk_test_halted(A, cpu) != blk_test_halted(B, cpu)) { ok = 0; why = "halt"; }
    for (uint32_t x = lo & ~3u; ok && x < lo + n; x += 4) if (blk_test_read(A, cpu, x, 4) != blk_test_read(B, cpu, x, 4)) { ok = 0; why = "stack words"; }
    CHECK(ok);
    if (!ok) {
        k->fail++;
        if (k->printed++ < 4) {
            printf("  mismatch %s ARM%d (%s): pc %08x/%08x cpsr %08x/%08x cycles %u/%u event %u/%u global %u/%u\n", name,
                   cpu ? 7 : 9, why, a.r[15], b.r[15], a.cpsr, b.cpsr, ca, cb, ea, eb, ga, gb);
            for (int r = 0; r < 15; r++) if (a.r[r] != b.r[r]) printf("    r%d interp %08x jit %08x\n", r, a.r[r], b.r[r]);
        }
    }
    return ok;
}
static void irq_hle(int cpu, int n)
{
    static const uint32_t all[] = { 0x10, 0x11, 0x12, 0x13, 0x17, 0x1B, 0x1F, 0x14, 0x00, 0x1A };
    extern int nds_jit_lookaside;
    int la0 = nds_jit_lookaside;
    uint32_t hle = cpu ? 0x00000000u : 0xFFFF0000u, base = cpu ? 0x03800000u : 0;
    if (!cpu) {   /* the DTCM's base (CP15 c9,c1) */
        blk_test_cpu_t t;
        state(&t, 0, 0, 0x1F);
        t.r[15] = CODE9 + 0x700;
        put_code(0, t.r[15], 0, 0xEE190F11u);   /* mrc p15, 0, r0, c9, c1, 0 */
        blk_test_set(A, 0, &t); blk_test_step(A, 0); blk_test_get(A, 0, &t);
        base = t.r[0] & 0xFFFFF000u;
    }
    uint32_t vec = cpu ? 0x03FFFFFCu : base + 0x3FFC, stack = cpu ? 0x0380FD00u : base + 0x3E00;
    /* four handlers: [nop | msr cpsr_c, #0x12 (I clear: nested)] then [bx lr | add r12, pc, #1; bx r12; Thumb bx lr] */
    uint32_t hbase = (cpu ? CODE7 : CODE9) + 0x600;
    for (int h = 0; h < 4; h++) {
        uint32_t a = hbase + 32 * (uint32_t) h, w0 = (h & 1) ? 0xE321F012u : 0xE1A00000u;
        for (int k = 0; k < 2; k++) {
            void *c = k ? B : A;
            blk_test_write(c, cpu, a, 4, w0);
            if (h & 2) {
                blk_test_write(c, cpu, a + 4, 4, 0xE28FC001u);   /* add r12, pc, #1: the Thumb code at a + 12 */
                blk_test_write(c, cpu, a + 8, 4, 0xE12FFF1Cu);   /* bx r12 */
                blk_test_write(c, cpu, a + 12, 4, 0x46C04770u);  /* (Thumb) bx lr; nop */
            } else blk_test_write(c, cpu, a + 4, 4, 0xE12FFF1Eu); /* bx lr */
        }
    }
    blk_test_log(A, 0);
    blk_test_log(B, 0);
    uint32_t hle0, irq0, hle1, irq1, entries = 0, returns = 0;
    blk_test_jit_fast(B, cpu, &hle0, &irq0);
    for (int i = 0; i < n; i++) {
        nds_jit_lookaside = (i >> 1) & 1;
        int thumb = rnd() & 1, h = rnd() & 3, kind = rnd() % 8;
        uint32_t mode = modes[rnd() % 7];
        blk_test_cpu_t st;
        state(&st, cpu, thumb, mode);
        st.cpsr &= ~0x80u;
        uint32_t sp = stack - 8 * (rnd() % 32);
        if (kind == 5) sp = DATA + 0x800 + 8 * (rnd() % 64);              /* main RAM */
        if (kind == 6) sp = DATA + 0x4000 + 4 + 4 * (rnd() % 5);           /* the frame across a 16 KB page: C */
        if (kind == 7) sp += 1 + rnd() % 3;                                /* misaligned: C */
        st.irq[0] = sp;
        if (mode == 0x12) st.r[13] = sp;
        st.r[15] = (cpu ? CODE7 : CODE9) + 0x800 + 16 * (rnd() % 8);
        /* the interrupted code changes r14 and r13 first, so that the old bank's slots differ from them (a missing
         * save of the bank shows) */
        put_code(cpu, st.r[15], thumb, thumb ? 0x4686u : 0xE28EE004u);                      /* mov lr, r0 / add lr, lr, #4 */
        put_code(cpu, st.r[15] + (thumb ? 2u : 4u), thumb, thumb ? 0xB082u : 0xE24DD008u);   /* sub sp, #8 */
        uint32_t handler = hbase + 32 * (uint32_t) h, ime = 1, ie = rnd() | 1, irf = (ie & rnd()) | 1;
        uint32_t vword = handler | ((rnd() & 3) ? 0 : 2);   /* (the entry masks the pointer's low bits) */
        for (int k = 0; k < 2; k++) {
            void *c = k ? B : A;
            blk_test_write(c, cpu, vec, 4, vword);
            blk_test_set(c, cpu, &st);
            blk_test_irq_regs(c, cpu, ime, ie, irf);
        }
        /* (no state read between the steps and the entry: blk_test_get's sync_out saves the bank into its slots, which
         * would hide a missing save in the entry) */
        uint32_t ca = blk_test_step(A, cpu), cb = blk_test_step(B, cpu);   /* (the JIT's refetch is clear then) */
        ca += blk_test_step(A, cpu); cb += blk_test_step(B, cpu);
        C("irq_hle step")->cases++;
        CHECK_EQ_U32(ca, cb);
        int depth = 1, ok = 1;
        if ((rnd() & 7) == 0) { blk_test_halt(A, cpu, 1); blk_test_halt(B, cpu, 1); }   /* taken from a halt: unhalt(0) */
        blk_test_task(A, 17 + cpu); blk_test_task(B, 17 + cpu);
        entries++;
        ok = irq_cmp("irq_hle entry", cpu, sp - 56, 64, 0, 0);
        for (int s = 0; ok && s < 24 && depth > 0; s++) {
            blk_test_cpu_t a;
            blk_test_get(A, cpu, &a);
            uint32_t pc = a.r[15];
            if ((h & 1) && depth == 1 && pc == handler + 4 && (rnd() & 1)) {   /* I is clear in IRQ mode: nested */
                blk_test_task(A, 17 + cpu); blk_test_task(B, 17 + cpu);
                depth++; entries++;
                ok = irq_cmp("irq_hle nested", cpu, sp - 80, 88, 0, 0);
                continue;
            }
            if (pc == hle) {
                uint32_t r = rnd() % 8, wf = 1u << (rnd() % 4);
                for (int k = 0; k < 2; k++) {
                    void *c = k ? B : A;
                    if (r < 4) blk_test_irq_regs(c, cpu, ime, ie, 0);       /* acknowledged; else pending: back to back */
                    if (r == 7) blk_test_hle_wait(c, cpu, wf);              /* an IntrWait: checkWaitFlags in C */
                }
            }
            ca = blk_test_step(A, cpu); cb = blk_test_step(B, cpu);
            ok = irq_cmp(pc == hle ? "irq_hle return" : "irq_hle handler", cpu, sp - 80, 88, ca, cb);
            if (pc == hle) { depth--; returns++; }
        }
        for (int k = 0; k < 2; k++) { void *c = k ? B : A; blk_test_hle_wait(c, cpu, 0); blk_test_irq_regs(c, cpu, 0, 0, 0); }
    }
    if (!cpu) put_code(0, 0, 0, 0xE1A00000u);   /* (the ARM9's ITCM at 0: nops; the ARM7's 0 is the HLE word itself) */
    for (int i = 0; i < n; i++) {   /* irq_ret: the return word alone, every mode, every SPSR */
        nds_jit_lookaside = i & 1;
        /* review-jit5-hw finding 1: every fourth case returns to ARM address 0 (r14 = 4..7) in IRQ mode with the
         * lookaside on, whose key 0 is an empty entry's key too; the next step then runs from where the return left
         * the next slice to start (the ARM9's nop at 0, the ARM7's HLE word at 0 returning again to normal code) */
        int z = (i & 3) == 3;
        blk_test_cpu_t st;
        state(&st, cpu, 0, z ? 0x12u : modes[rnd() % 7]);
        for (int s = 0; s < 5; s++) st.spsr[s] = (rnd() & 0xF80000E0u) | all[(rnd() & 3) ? rnd() % 7 : 7 + rnd() % 3];
        if (z) st.spsr[3] = (rnd() & 0xF80000C0u) | 0x12u;   /* SPSR_irq: IRQ mode, ARM */
        uint32_t sp = stack - 8 * (rnd() % 32), tgt = (cpu ? CODE7 : CODE9) + 0x800 + 16 * (rnd() % 8);
        if ((rnd() & 7) == 0 && !z) sp += 1 + rnd() % 3;
        st.r[13] = sp;
        st.r[15] = hle;
        uint32_t words[12], ime = rnd() & 1, ie = rnd() & 0x3F, irf = rnd() & 0x3F;
        for (uint32_t w = 0; w < 12; w++) words[w] = w == 5 || w == 11 ? tgt + 4 + (rnd() & 3) : rv();
        if (z) words[5] = 4 + (rnd() & 3);
        put_code(cpu, tgt, 0, 0xE1A00000u);
        for (int k = 0; k < 2; k++) {
            void *c = k ? B : A;
            for (uint32_t w = 0; w < (z ? 12u : 6u); w++) blk_test_write(c, cpu, (sp & ~3u) + 4 * w, 4, words[w]);
            blk_test_set(c, cpu, &st);
            blk_test_irq_regs(c, cpu, ime, ie, irf);
        }
        uint32_t ca = blk_test_step(A, cpu), cb = blk_test_step(B, cpu);
        int ok = irq_cmp(z ? "irq_ret to 0" : "irq_ret", cpu, sp - 8, 40, ca, cb);
        if (z && ok) {
            ca = blk_test_step(A, cpu); cb = blk_test_step(B, cpu);
            irq_cmp("irq_ret to 0, then", cpu, sp - 8, 64, ca, cb);
        }
        for (int k = 0; k < 2; k++) { void *c = k ? B : A; blk_test_irq_regs(c, cpu, 0, 0, 0); }
    }
    if (!cpu) CHECK_EQ_U32(blk_test_read(A, 0, 0, 4), 0xE1A00000u);   /* (the ARM9's case ran code at 0) */
    blk_test_jit_fast(B, cpu, &hle1, &irq1);
    printf("  irq hle ARM%d: %u entries (%u by jit_hle_irq_enter), %u returns + %d alone (%u by stub_hleret)\n", cpu ? 7 : 9,
           entries, irq1 - irq0, returns, n, hle1 - hle0);
    CHECK((irq1 - irq0) * 2 >= entries);      /* (FIQ, the slow stacks and the first touch of a page take the C path) */
    CHECK((hle1 - hle0) * 3 >= returns);
    nds_jit_lookaside = la0;
    blk_test_log(A, 1);
    blk_test_log(B, 1);
}

/* stage 6: the hot zone with many blocks in one count (jit.c jit_heat_start / jit_heat_end): 60 one-record blocks at
 * their own addresses, block i run i % 7 + 1 times inside the count; its end promotes the best that fit (jit_mem's zone
 * holds about 48 of the 60); every block
 * runs again (from the zone or the arena); block 0 rewritten (its zone copy killed by the store) and run; a second
 * count (the zone's copies killed and the zone emptied first) and its promotions; a flush of the JIT's arena (the zone
 * empties with it); each run compared with the interpreter (registers, cycles, memory read back) */
static int zrun(int cpu, uint32_t pc, uint32_t word)
{
    blk_test_cpu_t st;
    state(&st, cpu, 0, 0x1F);
    st.r[15] = pc;
    st.r[2] = DATA + 0x1000 + (rnd() & 0xFF8);
    return one_run(C("zone"), "zone", cpu, 0, word, &st);
}
static void zone_refill_partial(void)
{
    const uint32_t live = CODE9 + 0x2900, candidate = live + 32;
    const uint32_t nop = 0xE1A00000u;
    uint32_t before, after;
    put_code(0, live, 0, nop);
    put_code(0, candidate, 0, nop);
    blk_test_jit_heat(B, 0, -1, &before);
    blk_test_jit_heat(B, 0, 1, 0);
    CHECK(zrun(0, live, nop));
    CHECK(zrun(0, candidate, nop));
    blk_test_jit_heat(B, 0, 0, &after);
    CHECK_EQ_U32(after - before, 2);

    blk_test_jit_flush(B, 0);   /* keep the promoted keys so the dispatcher tries refilling them */
    CHECK(zrun(0, live, nop));
    uint32_t room = blk_test_jit_zone_room(B, 0, 4);
    CHECK(room > 4 && (room & 31u));   /* the remaining word shares the live block's exit line */
    CHECK(zrun(0, candidate, nop));   /* writes its key word, then falls back to the main arena */
    CHECK_EQ_U32(blk_test_jit_zone_room(B, 0, room), 4);   /* failed refill consumed no space */
    CHECK(zrun(0, live, nop));        /* the ARM926 plugin checks for a stale fetch on the shared line */
}

static void zone_test(void)
{
    static const uint32_t w[8] = { 0xE2800001u, 0xE0811002u, 0xE5923000u, 0xE1A04005u,   /* add r0, #1; add r1, r1, r2;
                                                                                         * ldr r3, [r2]; mov r4, r5 */
                                   0xE0030192u, 0xE5823004u, 0xE3A05C01u, 0xE2466001u }; /* mul r3, r2, r1; str r3,
                                                                                         * [r2, #4]; mov r5, #256; sub r6, #1 */
    for (int cpu = 0; cpu < 2; cpu++) {
        uint32_t base = (cpu ? CODE7 : CODE9) + 0x3000, n = cpu ? 350 : 60, p0 = 0, p1 = 0, p2 = 0, b0, b1, bad = 0;
        for (uint32_t i = 0; i < n; i++) put_code(cpu, base + 32 * i, 0, w[i % 8]);
        b0 = blk_test_jit_heat(B, cpu, -1, &p0);
        blk_test_jit_heat(B, cpu, 1, 0);
        for (uint32_t i = 0; i < n; i++)
            for (uint32_t r = 0; r <= i % 7; r++) bad += !zrun(cpu, base + 32 * i, w[i % 8]);
        b1 = blk_test_jit_heat(B, cpu, 0, &p1);
        for (uint32_t i = 0; i < n; i++) bad += !zrun(cpu, base + 32 * i, w[i % 8]);
        put_code(cpu, base, 0, 0xE2800002u);   /* add r0, r0, #2 over block 0 (promoted: the most entries per byte tie) */
        bad += !zrun(cpu, base, 0xE2800002u);
        blk_test_jit_heat(B, cpu, 1, 0);
        for (uint32_t i = 0; i < n; i++) bad += !zrun(cpu, base + 32 * i, i ? w[i % 8] : 0xE2800002u);
        blk_test_jit_heat(B, cpu, 0, &p2);
        for (uint32_t i = 0; i < n; i++) bad += !zrun(cpu, base + 32 * i, i ? w[i % 8] : 0xE2800002u);
        blk_test_jit_flush(B, cpu);
        for (uint32_t i = 0; i < n; i++) bad += !zrun(cpu, base + 32 * i, i ? w[i % 8] : 0xE2800002u);
        printf("  hot zone ARM%d: count 1 promoted %u blocks (%u B), count 2 %u; %u runs differ\n", cpu ? 7 : 9, p1 - p0,
               b1 - b0, p2 - p1, bad);
        CHECK(p1 - p0 >= 4 && p2 - p1 >= 4 && p1 - p0 < n);   /* (the tiny zone holds some of them, not all) */
        CHECK_EQ_U32(bad, 0);
    }
}

/* Branch through both ways of the ARM lookaside and through interworking targets.
 * A hit can enter the target in the same dispatcher turn. The oracle takes two
 * instructions either way. Neither instruction writes NZCVQ. */
static void indirect_flags(void)
{
    extern int nds_jit_lookaside;
    int old = nds_jit_lookaside;
    nds_jit_lookaside = 1;
    for (int cpu = 0; cpu < 2; cpu++) {
        uint32_t base = cpu ? CODE7 : CODE9;
        for (int from_thumb = 0; from_thumb < 2; from_thumb++) {
            uint32_t src = base + 0x12000 + 32 * from_thumb;
            put_code(cpu, src, from_thumb, from_thumb ? 0x4700 : 0xe12fff10); /* bx r0 */
            for (int to_thumb = 0; to_thumb < 2; to_thumb++) {
                uint32_t dst = base + 0x16000 + 32 * to_thumb;
                uint32_t width = to_thumb ? 2 : 4;
                for (int way = 0; way < 2; way++)
                    put_code(cpu, dst + 0x1000 * way, to_thumb, to_thumb ? 0x4691 : 0xe1a09002); /* mov r9, r2 */
                unsigned hits = 0;
                for (unsigned flags = 0; flags < 32; flags++) {
                    uint32_t target = dst + 0x1000 * (flags & 1u);
                    blk_test_cpu_t before, a, b;
                    state(&before, cpu, from_thumb, 0x1f);
                    before.cpsr = (before.cpsr & 0x07ffffffu) | (flags << 27);
                    before.r[0] = target | (uint32_t) to_thumb;
                    before.r[15] = src;
                    blk_test_set(A, cpu, &before);
                    blk_test_set(B, cpu, &before);
                    uint32_t ca = blk_test_step(A, cpu);
                    ca += blk_test_step(A, cpu);
                    uint32_t cb = blk_test_step(B, cpu);
                    blk_test_get(B, cpu, &b);
                    if (b.r[15] == target) cb += blk_test_step(B, cpu);
                    else if (b.r[15] == target + width) hits++;
                    blk_test_get(A, cpu, &a);
                    blk_test_get(B, cpu, &b);
                    const char *why = 0;
                    CHECK_EQ_U32(a.r[15], target + width);
                    CHECK_EQ_U32(a.cpsr, (before.cpsr & ~0x20u) | ((uint32_t) to_thumb << 5));
                    CHECK_EQ_U32(ca, cb);
                    CHECK(same(&a, &b, &why));
                }
                CHECK(hits > 0);
            }
        }
    }
    nds_jit_lookaside = old;
}

/* stage 4, review-jit3-hw finding 1: a killed block's two entries must lead to stub_inval_* even when thunks sit on
 * them (a record whose first host word is its call, as the density work can make): jit.c jit_test_kill_entries puts
 * two stand-in thunks on P + 4 and P + 8 (P + 16 before dec12 block-head) of a live block and kills it; then the block runs again (recompiled) */
static void kill_entries(void)
{
    uint32_t bad = 0;
    for (int k = 0; k < 3; k++) {
        blk_test_cpu_t st;
        state(&st, 0, 0, 0x1F);
        st.r[15] = CODE9 + 0xD00;
        if (!one("kill entries", 0, 0, 0xE2811001u, &st)) bad++;   /* add r1, r1, #1 (compiled and run) */
        if (k < 2) CHECK_EQ_U32((uint32_t) blk_test_jit_kill_entries(B, 0, CODE9 + 0xD00), 1);
    }
    CHECK_EQ_U32(bad, 0);
    printf("  kill entries: thunks on both entries undone before the entries are patched\n");
}

/* dec12 block-head: the two-word block head (jit_int.h: the key word, then the checked entry `bl stub_hit`, whose
 * shared test returns to the body at P + 8 when the budget is not negative). Each block is entered directly through
 * the arena's stub_enter (jit.c jit_test_head) at its checked entry or body with budgets around the sign edge and the
 * four flag patterns of the self-test: a budget used up leaves at the block boundary (JX_HIT, site = the body, arg =
 * pc | T, guest registers, flags and budget unchanged); else the body runs (add r1, r1, #1) and leaves through its
 * direct exit with the flags kept. Then the same block killed (jit_kill: both head words patched): either entry
 * leaves through stub_inval_* with site P + 8 whatever the budget. Last, a block that ends exactly at the hot zone's
 * end (the zone / arena border): promoted, the zone flushed and given exactly its length, compiled again there. */
static void block_head(void)
{
    static const int32_t budgets[6] = { 0, 1, 0x7FFFFFFF, -1, -2, (int32_t) 0x80000000u };
    static const uint32_t flags[4] = { 0x00000000u, 0xF8000000u, 0x50000000u, 0xA8000000u };
    const uint32_t add = 0xE2811001u;   /* add r1, r1, #1 */
    uint32_t o[9], w[16], bad = 0;
    for (int cpu = 0; cpu < 2; cpu++) {
        uint32_t pc = (cpu ? CODE7 : CODE9) + 0x1A000;
        blk_test_cpu_t st;
        state(&st, cpu, 0, 0x1F);
        st.r[15] = pc;
        CHECK(one("block head", cpu, 0, add, &st));
        uint32_t n = blk_test_jit_code(B, cpu, pc, w, 16);
        CHECK(n >= 3);
        CHECK_EQ_U32(w[0], pc);                     /* P + 0: the key */
        CHECK_EQ_U32(w[1] >> 24, 0xEBu);            /* P + 4: bl (the four-word head had mov r3, r12, asr #31 here) */
        CHECK(w[2] != 0xE08FF103u && w[2] >> 24 != 0xEBu);   /* P + 8: the body, no in-line test, no second call */
        for (int f = 0; f < 4; f++)
            for (int k = 0; k < 6; k++)
                for (int body = 0; body < 2; body++) {
                    st.cpsr = (st.cpsr & 0x07FFFFFFu) | flags[f];
                    blk_test_set(B, cpu, &st);
                    if (!blk_test_jit_head(B, cpu, pc, budgets[k], body, o)) { bad++; continue; }
                    int used = budgets[k] < 0 && !body;
                    if (o[6] != 0) bad++;                                    /* NZCVQ kept on every path */
                    if (used) {
                        if (o[0] != 1 || o[1] != 8 || o[2] != pc || o[7] != 0 || o[8] != (uint32_t) budgets[k]) bad++;
                    } else if (o[0] != 2 || o[7] != 1) bad++;                /* JX_DIRECT after the body */
                }
        CHECK_EQ_U32(bad, 0);
        /* invalidated: both head words lead to stub_inval_c / _u (JX_INVAL_C 5 / JX_INVAL_U 6), site P + 8 */
        CHECK_EQ_U32((uint32_t) blk_test_jit_kill_entries(B, cpu, pc), 1);
        for (int k = 0; k < 6; k++)
            for (int body = 0; body < 2; body++) {
                if (!blk_test_jit_head(B, cpu, pc, budgets[k], body, o)) { bad++; continue; }
                if (o[0] != (body ? 6u : 5u) || o[1] != 8 || o[2] != pc || o[6] != 0 || o[7] != 0) bad++;
            }
        CHECK_EQ_U32(bad, 0);
        CHECK(one("block head", cpu, 0, add, &st));          /* recompiled after the kill */
        CHECK_EQ_U32(blk_test_jit_code(B, cpu, pc, w, 16), n);
        CHECK_EQ_U32(w[1] >> 24, 0xEBu);
    }
    /* the zone / arena border: a block whose last word is the zone's last */
    uint32_t zpc = CODE9 + 0x1A040, p0 = 0, p1 = 0;
    put_code(0, zpc, 0, add);
    blk_test_jit_heat(B, 0, -1, &p0);
    blk_test_jit_heat(B, 0, 1, 0);
    CHECK(zrun(0, zpc, add));
    blk_test_jit_heat(B, 0, 0, &p1);
    CHECK(p1 > p0);
    blk_test_jit_flush(B, 0);                                 /* the promoted key compiles into the zone again */
    CHECK(zrun(0, zpc, add));                                 /* (the flush, then the zone copy) */
    CHECK(blk_test_jit_head(B, 0, zpc, -1, 0, o) && o[4] == 1);
    uint32_t len = 4 * blk_test_jit_code(B, 0, zpc, w, 16);   /* the zone copy's length (shorter than the arena's) */
    CHECK(len >= 12);
    blk_test_jit_flush(B, 0);                                 /* (done at the next block: another one, not promoted) */
    put_code(0, zpc + 0x40, 0, add);
    CHECK(zrun(0, zpc + 0x40, add));
    uint32_t room = blk_test_jit_zone_room(B, 0, len);
    CHECK(room > len);
    CHECK(zrun(0, zpc, add));
    CHECK(blk_test_jit_head(B, 0, zpc, -1, 0, o));
    CHECK_EQ_U32(o[4], 1);                                    /* in the zone */
    CHECK_EQ_U32(o[5], 0);                                    /* ends at its end */
    CHECK(o[0] == 1 && o[1] == 8 && o[2] == zpc && o[7] == 0);
    CHECK(blk_test_jit_head(B, 0, zpc, 3, 0, o));
    CHECK(o[0] == 2 && o[4] == 1 && o[6] == 0 && o[7] == 1);
    CHECK_EQ_U32(blk_test_jit_zone_room(B, 0, room - len), 0);   /* the zone as it was, the block in it */
    CHECK(zrun(0, zpc, add));
    printf("  block head: two words (key, bl stub_hit); budget edge, killed entries and a zone-border block\n");
}

/* stage 4, review-jit3-hw finding 3: under gx1's gxfast (writeGxFifo runs the geometry batches inside the store) no
 * GXFIFO store gets a thunk. On a pair of gxfast cores, str and stmia to the GXFIFO take the C path every time (no
 * thunk made, the slow counter moves at every run) and agree with the interpreter; on the suite's cores (no gxfast)
 * the same registers have their thunk function */
static void io_gxfast(void)
{
    extern int nds_gx_fast;
    void *a0 = A, *b0 = B;
    CHECK(blk_test_jit_io_thunk(B, 0, 0x4000400, 4, 1) != 0);
    CHECK(blk_test_jit_io_thunk(B, 0, 0x4000420, 4, 1) != 0);
    nds_gx_fast = 1;
    nds_cpu_jit = 0; A = blk_test_open(1);
    nds_cpu_jit = 1; B = blk_test_open(1);
    nds_gx_fast = 0;
    CHECK(A && B);
    if (A && B) {
        blk_test_jit_shadow(A);
        for (int k = 0; k < 2; k++) { void *c = k ? B : A; blk_test_irq_regs(c, 0, 0, 0, 0); blk_test_irq_regs(c, 1, 0, 0, 0); }
        CHECK(blk_test_jit_io_thunk(B, 0, 0x4000400, 4, 1) == 0);
        CHECK(blk_test_jit_io_thunk(B, 0, 0x4000420, 4, 1) == 0);
        CHECK(blk_test_jit_io_thunk(B, 0, 0x4000290, 4, 1) != 0);   /* (the other registers keep theirs) */
        blk_test_jit_iod(B, 0);
        uint32_t t0 = blk_test_jit_thunks(B, 0), bad = 0, runs = 0, slow = 0;
        for (int rep = 0; rep < 8; rep++)
            for (int k = 0; k < 2; k++) {
                blk_test_cpu_t st;
                state(&st, 0, 0, 0x1F);
                st.r[15] = CODE9 + 0xC00 + 16 * (uint32_t) k;
                for (int r = 0; r < 13; r++) st.r[r] = (r & 1) ? rnd() : 0x10 + rnd() % 0x30;
                st.r[1] = k ? 0x4000400u : 0x4000400u + 4 * (rnd() % 16);
                uint64_t s0 = blk_test_slow(B, 0);
                if (!one("io_gxfast", 0, 0, k ? 0xE881000Du : 0xE5810000u, &st)) bad++;   /* stmia r1, {r0, r2, r3}; str r0, [r1] */
                runs++;
                slow += blk_test_slow(B, 0) != s0;
            }
        uint32_t made = blk_test_jit_thunks(B, 0) - t0;
        printf("  io gxfast: %u GXFIFO stores, %u through the C path, %u thunks made, %u differ\n", runs, slow, made, bad);
        CHECK_EQ_U32(made, 0);
        CHECK_EQ_U32(slow, runs);
        CHECK_EQ_U32(bad, 0);
    }
    if (A) blk_test_close(A);
    if (B) blk_test_close(B);
    A = a0; B = b0;
    blk_test_jit_shadow(A);
}
#endif

/* cpu-stubs: a fresh core's state is the same whatever its memory held before. Two cores built on memory of 0x00 and
 * of 0xFF (blk_test_open_fill), each saved at once: the files the same byte for byte. Gpu3D's s, t had no initialiser
 * (gpu_3d.h:469), so the state saved the heap's old bytes there; jit_mem's io sound7 state comparisons failed on that
 * when the heap's layout moved (DEVNOTES "Gpu3D's s, t set at construction"). */
#if defined(BI_JIT_MEM)
#define BI_FILL_PATH "build/tests/jit_mem_fill_"
#elif defined(BI_JIT)
#define BI_FILL_PATH "build/tests/jit_fuzz_fill_"
#else
#define BI_FILL_PATH "build/tests/block_interp_fill_"
#endif
static void fresh_fill(void)
{
    void *z = blk_test_open_fill(0, 0x00), *f = blk_test_open_fill(0, 0xFF);
    CHECK(z && f);
    if (z && f) {
        CHECK(blk_test_state_save(z, BI_FILL_PATH "00.state") == 0 && blk_test_state_save(f, BI_FILL_PATH "ff.state") == 0);
        FILE *fz = fopen(BI_FILL_PATH "00.state", "rb"), *ff = fopen(BI_FILL_PATH "ff.state", "rb");
        long n = 0, differ = 0, first = -1;
        int cz = 0, cf = 0;
        while (fz && ff) {
            cz = fgetc(fz); cf = fgetc(ff);
            if (cz == EOF && cf == EOF) break;
            if (cz != cf) { differ++; if (first < 0) first = n; }
            n++;
        }
        if (fz) fclose(fz);
        if (ff) fclose(ff);
        printf("  fresh fill: states of cores built on 0x00 and 0xFF memory: %ld bytes, %ld differ (first at %ld)\n",
               n, differ, first);
        CHECK(fz && ff && n > 1000000);
        CHECK_EQ_U32((uint32_t) differ, 0);
    }
    if (z) blk_test_close(z);
    if (f) blk_test_close(f);
}

void suite_run(void)
{
    CHECK_EQ_U32(blk_test_tables(), 0);
    CHECK(rom_flat_open(RW) == 0);
    fresh_fill();
#ifndef BI_JIT
    A = blk_test_open(0);
#else
    /* the JIT's oracle is the slice-mode block interpreter of the same build (NooDS's own ARM build differs from
     * its x86-64 build where C leaves the order open: strdPr, LDM with the base listed; block_interp is the host
     * suite that ties the interpreter to NooDS) */
    nds_cpu_slices = 1; nds_cpu_jit = 0;
    nds_cpu_cache_jit = 1;   /* fe/polish1: the oracle's block cache as the JIT core's (they flush at the same points) */
    A = blk_test_open(1);
    blk_test_jit_shadow(A);
    nds_cpu_jit = 1; nds_jit_max_recs = 1; nds_jit_link = 0; nds_jit_lookaside = 0;
    jit_log_stores = 1;   /* stores through the C path, which logs them (the stubs' own paths: jit_mem) */
    /* stage 6: jit_fuzz with a full zone (16 + 4 pages: every promotion fits), jit_mem with a tiny one (the stubs'
     * pages + 1: most do not), a count every 5th / 3rd case of a class */
    nds_jit_zone_pages[0] = 16; nds_jit_zone_pages[1] = 4; zone_cycle = 5;
#ifdef BI_JIT_MEM
    jit_log_stores = 0;
    no_store_cmp = 1;
    nds_jit_zone_pages[0] = 2; nds_jit_zone_pages[1] = 2; zone_cycle = 0;   /* (the io tests count thunk-served
                                                                             * runs: a promotion's new copy has none yet) */
#endif
#endif
    B = blk_test_open(1);
    CHECK(A && B);
    if (!A || !B) return;
    for (int k = 0; k < 2; k++) {
        void *c = k ? B : A;
        for (uint32_t a = 0; a < DSIZE; a += 4) blk_test_write(c, 0, DATA + a, 4, 0);
        blk_test_irq_regs(c, 0, 0, 0, 0);
        blk_test_irq_regs(c, 1, 0, 0, 0);
    }
    rs = 12345;
    for (uint32_t a = 0; a < DSIZE; a += 4) {
        uint32_t v = (rnd() & 1) ? 0x02000000u | (rnd() & 0x3FFFFCu) : CODE9 + 0x800 + (rnd() & 0x3FC);
        if (rnd() & 1) v = (CODE9 + 0x800 + (rnd() & 0x3FC)) | (rnd() & 1);
        blk_test_write(A, 0, DATA + a, 4, v);
        blk_test_write(B, 0, DATA + a, 4, v);
    }
#ifdef BI_JIT_MEM
    uint32_t saved_seed = rs;
    indirect_flags();
    rs = saved_seed;
    io_direct();
    io_thunk();
    io_family();
    io_sound7();
    io_tmr7();
    io_spi7();
    io_aux7();
    io_keyrtc7();
    io_disp7();
    io_fifo7();
    io_codepage();
    io_block();
    kill_entries();
    block_head();
    zone_test();
    io_gxfast();
    zone_cycle = 3;
    mem_sweep();
    zone_cycle = 0;
    irq_hle(0, 1500);
    irq_hle(1, 1500);
    io_block7();
    zone_refill_partial();
    mem_pinned();
    if (0)
#endif
    for (int cpu = 0; cpu < 2; cpu++) {
        alu(cpu, 40000);
        alu_pc(cpu, 2000);
        mult(cpu, 8000);
        ldst(cpu, 12000);
        lit(cpu, 6000);
        half(cpu, 8000);
        block(cpu, 8000);
        psr(cpu, 4000);
#if defined(BI_JIT) && !defined(BI_JIT_MEM)
        psr_j(cpu, 2000);
        q_sbz(cpu, 1000);
        msr_c(cpu, 4000);
        msr_mode(cpu, 4000);
        eret(cpu, 4000);
        ubank(cpu, 4000);
#endif
        branch(cpu, 3000);
        swi(cpu, 1000);
        undef_space(cpu, 1000);
        thumb_all(cpu);
        irq(cpu, 200);
    }
#ifndef BI_JIT_MEM
    cp15(500);
#endif
#ifndef BI_JIT
#ifdef HAVE_MELONDS_ORACLE
    melon(30000);
#else
    printf("  melonDS register-only classes: skipped (set NDSPIRE_MELONDS for the melonDS ARM oracle)\n");
#endif
#else
    blk_test_jit_summary(B);
    printf("  hot zone: %u counts, %u with the case promoted and run again from the zone\n", zone_counts, zone_promoted);
    CHECK(zone_counts > 1000 && zone_promoted * 4 > zone_counts * 3);
#endif
    printf("  %-16s %8s %8s\n", "class", "cases", "failed");
    for (int i = 0; i < ncls; i++) printf("  %-16s %8u %8u\n", cls[i].name, cls[i].cases, cls[i].fail);
    blk_test_close(A);
    blk_test_close(B);
    rom_flat_close();
}
