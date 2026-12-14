/* thumb2arm suite: every Thumb halfword (65,536) x 18 states (16 random + 2 edge-value sets) = 1,179,648 cases.
 *
 * Per case (docs/DESIGN.md section 13 WI-6, TESTING.md):
 *  - the halfword is classified first (thumb_class + format). SWI (0xDFxx), BKPT (0xBExx) and undefined encodings
 *    are NEVER executed natively (the sandbox guard counts and refuses them; the log says so); they are
 *    compared structurally and against the melonDS interpreter.
 *  - ALU / shift / MOV-CMP-ADD-SUB imm / hi-register (no PC) / SP-adjust classes run natively: the Thumb halfword
 *    and the re-encoded ARM word, same registers and flags, qemu-arm -cpu arm926; r0-r14 and NZCV must match, and
 *    both must match the melonDS interpreter running the Thumb halfword.
 *  - loads/stores (incl. unaligned, PUSH/POP, LDM/STM), PC-relative forms, branches and BL/BLX halves are compared
 *    on computed values: melonDS (ARM9) executes the Thumb halfword and the re-encoded ARM word over a 64 KB RAM
 *    window (base registers clamped into it); registers, NZCV, the write log, branch target and link must agree.
 * One CHECK per case; a failing case prints its class. "undefined" cases are counted apart in the log. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "thumb2arm.h"
#include "mel_oracle.h"

extern uint32_t sbx_in[16], sbx_out[16];
extern volatile uint16_t sbx_thumb_slot;
extern volatile uint32_t sbx_arm_slot;
void sbx_run_thumb(void);
void sbx_run_arm(void);

#define WIN_SIZE 65536u
static uint8_t window[WIN_SIZE] __attribute__((aligned(4096)));
static uint8_t golden[WIN_SIZE] __attribute__((aligned(4)));
#define W ((uint32_t) (uintptr_t) window)

/* ---- classes ---------------------------------------------------------------------------------------- */
enum { K_SHIFT, K_ADDSUB, K_IMM8, K_ALU, K_HIREG, K_BX, K_LDRPC, K_LDSTREG, K_LDSTIMM, K_LDSTH, K_LDSTSP, K_ADDPC, K_ADDSP,
       K_SPADJ, K_PUSHPOP, K_LDMSTM, K_BCOND, K_B, K_SWI, K_BKPT, K_UNDEF, K_BLPRE, K_BLSUF, K_BLXSUF, K_N };
static const char *kname[K_N] = { "shift_imm", "add_sub3", "mov_cmp_add_sub_imm8", "alu_reg", "hireg", "bx_blx_reg", "ldr_pc",
    "ldst_reg", "ldst_imm", "ldsth_imm", "ldst_sp", "add_pc", "add_sp", "sp_adjust", "push_pop", "ldm_stm", "b_cond",
    "b", "swi", "bkpt", "undefined", "bl_prefix", "bl_suffix", "blx_suffix" };

static int kind_of(uint32_t h)
{
    switch (thumb_class(h)) {
    case THUMB_SWI: return K_SWI;
    case THUMB_BKPT: return K_BKPT;
    case THUMB_UNDEF: return K_UNDEF;
    case THUMB_BL_PREFIX: return K_BLPRE;
    case THUMB_BL_SUFFIX: return K_BLSUF;
    case THUMB_BLX_SUFFIX: return K_BLXSUF;
    }
    switch (h >> 12) {
    case 0: case 1: return ((h >> 11) & 3) == 3 ? K_ADDSUB : K_SHIFT;
    case 2: case 3: return K_IMM8;
    case 4:
        if (!(h & 0x800)) return (h & 0x400) ? ((h >> 8 & 3) == 3 ? K_BX : K_HIREG) : K_ALU;
        return K_LDRPC;
    case 5: return K_LDSTREG;
    case 6: case 7: return K_LDSTIMM;
    case 8: return K_LDSTH;
    case 9: return K_LDSTSP;
    case 10: return (h & 0x800) ? K_ADDSP : K_ADDPC;
    case 11: return (h & 0xF00) == 0 ? K_SPADJ : K_PUSHPOP;
    case 12: return K_LDMSTM;
    case 13: return K_BCOND;
    default: return K_B;
    }
}
/* hi-register format 010001: ADD/CMP/MOV (g != 3) vs BX/BLX; fix the dispatch above (bit 10 set, bits 15:11 = 01000) */
static int kind_of2(uint32_t h)
{
    if ((h >> 10) == 0x11) return ((h >> 8 & 3) == 3) ? K_BX : K_HIREG;
    if ((h >> 10) == 0x10) return K_ALU;
    return kind_of(h);
}

/* ---- the sandbox guard and log -------------------------------------------------------------------- */
static FILE *logf;
static uint32_t n_native_thumb, n_native_arm, n_refused, n_guard_swi, n_guard_bkpt, n_guard_undef, n_guard_other;

static int arm_native_safe(uint32_t w)
{
    if ((w >> 28) != 0xE) return 0;
    if (((w >> 26) & 3) != 0) return 0;                        /* data processing / multiply / halfword only */
    if ((w & 0x0FFFFFD0u) == 0x012FFF10u) return 0;            /* BX, BLX */
    if ((w & 0x0FC000F0u) == 0x00000090u) return ((w >> 16) & 0xF) != 15;   /* MUL */
    if ((w & 0x0E000090u) == 0x00000090u) return 0;            /* halfword transfers, swap: memory */
    uint32_t op = (w >> 21) & 0xF;
    if ((op < 8 || op > 11) && ((w >> 12) & 0xF) == 15) return 0;   /* writes PC */
    return 1;
}
static int thumb_native_kind(int k, uint32_t h)
{
    switch (k) {
    case K_SHIFT: case K_ADDSUB: case K_IMM8: case K_ALU: case K_SPADJ: return 1;
    case K_ADDSP: return 1;
    case K_HIREG: return ((h & 7) | (h >> 4 & 8)) != 15 && ((h >> 3 & 0xF) != 15);
    }
    return 0;
}
/* The single chokepoint through which anything is executed natively. */
static int guard_thumb(uint32_t h)
{
    int c = thumb_class(h), k = kind_of2(h);
    if (c == THUMB_SWI) { n_guard_swi++; }
    else if (c == THUMB_BKPT) { n_guard_bkpt++; }
    else if (c == THUMB_UNDEF) { n_guard_undef++; }
    else if (!thumb_native_kind(k, h)) { n_guard_other++; }
    else return 1;
    n_refused++;
    fprintf(logf, "REFUSED native thumb %04x class=%s\n", h, kname[k]);
    return 0;
}
static int guard_arm(uint32_t w)
{
    if (((w >> 24) & 0xF) == 0xF) { n_guard_swi++; }
    else if ((w & 0x0FF000F0u) == 0x01200070u) { n_guard_bkpt++; }
    else if ((w & 0x0E000010u) == 0x06000010u) { n_guard_undef++; }
    else if (!arm_native_safe(w)) { n_guard_other++; }
    else return 1;
    n_refused++;
    fprintf(logf, "REFUSED native arm %08x\n", w);
    return 0;
}
static int native_thumb(uint32_t h, const uint32_t in[16], uint32_t out[16])
{
    if (!guard_thumb(h)) return 0;
    n_native_thumb++;
    memcpy(sbx_in, in, 64);
    sbx_thumb_slot = (uint16_t) h;
    sbx_run_thumb();
    memcpy(out, sbx_out, 64);
    return 1;
}
static int native_arm(uint32_t w, const uint32_t in[16], uint32_t out[16])
{
    if (!guard_arm(w)) return 0;
    n_native_arm++;
    memcpy(sbx_in, in, 64);
    sbx_arm_slot = w;
    sbx_run_arm();
    memcpy(out, sbx_out, 64);
    return 1;
}

/* ---- states ---------------------------------------------------------------------------------------- */
static uint32_t rng_s;
static uint32_t rnd(void) { rng_s ^= rng_s << 13; rng_s ^= rng_s >> 17; rng_s ^= rng_s << 5; return rng_s; }
typedef struct { uint32_t r[15]; uint32_t flags; uint32_t addr; } state_t;   /* flags: NZCV in bits 31:28 */

static void gen_state(state_t *s, uint32_t h, int n)
{
    static const uint32_t edge[5] = { 0, 1, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu };
    static const uint32_t amt[5] = { 0, 1, 31, 32, 33 };
    rng_s = (h * 2654435761u) ^ ((uint32_t) (n + 1) * 0x85EBCA6Bu) ^ 0x1234567u;
    for (int i = 0; i < 4; i++) rnd();
    for (int i = 0; i < 15; i++) {
        if (n < 16) s->r[i] = rnd();
        else if (n == 16) s->r[i] = edge[(i + h) % 5];
        else s->r[i] = amt[(i + (h >> 3)) % 5];
    }
    s->flags = n < 16 ? (rnd() & 0xF0000000u) : n == 16 ? (h & 0xF) << 28 : (~h & 0xF) << 28;
    uint32_t off = (rnd() & 0x1FE);
    if (n == 16) off &= ~2u;
    if (n == 17) off |= 2u;
    s->addr = W + 0x8000 + off;                      /* address of the instruction (PC-relative forms) */
}

/* clamp base / index registers of a memory form into the window */
static void clamp(uint32_t h, int k, state_t *s)
{
    uint32_t base = W + 0x4000 + (rnd() & 0x7FF), idx = rnd() & 0x3FF;
    switch (k) {
    case K_LDSTREG: {
        int rb = h >> 3 & 7, ri = h >> 6 & 7;
        if (rb == ri) s->r[rb] = (W + 0x4000 + (rnd() & 0x3FE)) / 2;       /* base + index = in window */
        else { s->r[rb] = base; s->r[ri] = idx; }
        break;
    }
    case K_LDSTIMM: case K_LDSTH: s->r[h >> 3 & 7] = base; break;
    case K_LDSTSP: case K_PUSHPOP: s->r[13] = base & ~3u; break;   /* melonDS T_LDR_SPREL does not rotate (SP aligned) */
    case K_LDMSTM: s->r[h >> 8 & 7] = base; break;
    }
}

/* ---- comparisons ------------------------------------------------------------------------------------ */
static void restore_log(const mel_state_t *m)
{
    uint32_t n = m->nwrites > 64 ? 64 : m->nwrites;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t o = (m->writes[i].addr & ~3u) - W;
        if (o <= WIN_SIZE - 4) memcpy(window + o, golden + o, 4);
    }
}
static int mel_same(const mel_state_t *a, const mel_state_t *b, uint32_t skipregs, int with_pc, const char **why)
{
    for (int i = 0; i < 15; i++)
        if (!(skipregs >> i & 1) && a->r[i] != b->r[i]) { *why = "reg"; return 0; }
    if (((a->cpsr ^ b->cpsr) & 0xF0000000u)) { *why = "nzcv"; return 0; }
    if (a->nwrites != b->nwrites) { *why = "nwrites"; return 0; }
    for (uint32_t i = 0; i < a->nwrites && i < 64; i++)
        if (a->writes[i].addr != b->writes[i].addr || a->writes[i].val != b->writes[i].val || a->writes[i].size != b->writes[i].size)
            { *why = "write"; return 0; }
    if (a->faults || b->faults) { *why = "fault"; return 0; }
    if (a->jumped != b->jumped) { *why = "jumped"; return 0; }
    if (with_pc && a->jumped && a->jump_addr != b->jump_addr) { *why = "target"; return 0; }
    return 1;
}
static int cond_pass(uint32_t cond, uint32_t cpsr)
{
    int n = cpsr >> 31 & 1, z = cpsr >> 30 & 1, c = cpsr >> 29 & 1, v = cpsr >> 28 & 1, r = 0;
    switch (cond >> 1) {
    case 0: r = z; break; case 1: r = c; break; case 2: r = n; break; case 3: r = v; break;
    case 4: r = c && !z; break; case 5: r = n == v; break; case 6: r = n == v && !z; break; default: r = 1;
    }
    return (cond & 1) && cond != 0xF ? !r : r;
}
static int32_t sext(uint32_t v, int bits) { return (int32_t) (v << (32 - bits)) >> (32 - bits); }

/* ---- per-class stats --------------------------------------------------------------------------------- */
static uint32_t st_cases[K_N], st_fail[K_N], st_native[K_N], st_printed[K_N];
static uint32_t why_count;

static int run_case(uint32_t h, int n, int *native_used)
{
    state_t s;
    gen_state(&s, h, n);
    int k = kind_of2(h);
    const char *why = "";
    int ok = 1;
    uint32_t aux;
    uint32_t w = thumb_to_arm(h, &aux);
    uint32_t A = s.addr;
    uint32_t pc_thumb = A + 4, pc_arm = aux ? (A + 4) & ~3u : A + 4;
    clamp(h, k, &s);

    mel_state_t mt, ma;
    memset(&mt, 0, sizeof mt);
    for (int i = 0; i < 15; i++) mt.r[i] = s.r[i];
    mt.r[15] = pc_thumb;
    mt.cpsr = s.flags | 0x10;
    ma = mt;
    ma.r[15] = pc_arm;

    int ck = thumb_class(h);
    if (ck == THUMB_SWI || ck == THUMB_BKPT || ck == THUMB_UNDEF) {
        /* never executed natively; structural + melonDS comparison */
        int mk = mel_thumb_kind((uint16_t) h);
        if (ck == THUMB_SWI) {
            ok = mk == 2 && w == (0xEF000000u | (h & 0xFF) << 16) && mel_arm_kind(w) == 2;
            if (ok) { mel_thumb((uint16_t) h, &mt); mel_arm(w, &ma); ok = mt.jumped && ma.jumped && mt.jump_addr == 8 && ma.jump_addr == 8 && mt.r[14] == A + 2 && ma.r[14] == pc_arm - 4; }
            why = "swi";
        } else {
            /* melonDS's table sends odd BLX suffixes (0xE801..) to T_BL_LONG_2, which then raises undefined itself */
            int odd_blx = (h & 0xF801) == 0xE801;
            ok = (mk == 1 || odd_blx) && w == (T2A_UDF_BASE | (h & 0xFFF) << 8 | h >> 12) && mel_arm_kind(w) == 1;
            if (ok) { mel_thumb((uint16_t) h, &mt); mel_arm(w, &ma);
                      ok = mt.jumped && ma.jumped && mt.jump_addr == ma.jump_addr && (mt.cpsr & 0x1F) == 0x1B && (ma.cpsr & 0x1F) == 0x1B; }
            why = ck == THUMB_BKPT ? "bkpt" : "undef";
        }
        /* and the guard must refuse them */
        uint32_t before = n_refused;
        if (guard_thumb(h) || guard_arm(w)) ok = 0;
        if (n_refused != before + 2) ok = 0;
        goto done;
    }

    if (mel_thumb_kind((uint16_t) h) != 0 || mel_arm_kind(w) == 1 || mel_arm_kind(w) == 2) {
        if (!(k == K_BLPRE || k == K_BLSUF || k == K_BLXSUF)) { ok = 0; why = "kind"; goto done; }
    }

    if (k == K_BLPRE || k == K_BLSUF || k == K_BLXSUF) {
        if (w != (T2A_MARKER_BASE | h << 5) || (w & T2A_MARKER_MASK) != T2A_MARKER_VALUE) { ok = 0; why = "marker"; goto done; }
        uint32_t lr_in = mt.r[14];
        mel_thumb((uint16_t) h, &mt);
        if (k == K_BLPRE) {
            ok = (w & T2A_MARKER_SUFFIX) == 0 && (w & T2A_MARKER_BL) && !mt.jumped && mt.r[14] == pc_thumb + (uint32_t) (sext(h & 0x7FF, 11) * 4096);
        } else if (k == K_BLSUF) {
            ok = (w & T2A_MARKER_SUFFIX) && (w & T2A_MARKER_BL) && mt.jumped && mt.jump_addr == ((lr_in + (h & 0x7FF) * 2) | 1) && mt.r[14] == ((A + 2) | 1);
        } else {
            /* melonDS clears bit 0 only (its JumpTo aligns ARM targets): compare the word-aligned ARM target */
            ok = (w & T2A_MARKER_SUFFIX) && !(w & T2A_MARKER_BL) && mt.jumped && !(mt.jump_addr & 1)
                 && (mt.jump_addr & ~3u) == ((lr_in + (h & 0x7FF) * 2) & ~3u) && mt.r[14] == ((A + 2) | 1);
        }
        why = "bl_half";
        goto done;
    }

    mel_thumb((uint16_t) h, &mt);
    restore_log(&mt);
    mel_arm(w, &ma);
    restore_log(&ma);

    uint32_t skip = 0;
    int with_pc = 1;
    switch (k) {
    case K_BCOND: case K_B: {
        uint32_t cond = k == K_BCOND ? h >> 8 & 0xF : 0xE;
        int taken = cond_pass(cond, mt.cpsr);
        uint32_t tgt = thumb2arm_branch_target(w, pc_arm);
        ok = (w >> 28) == (k == K_BCOND ? cond : 0xE) && mt.jumped == (uint32_t) taken && (!taken || mt.jump_addr == (tgt | 1))
             && mt.faults == 0 && (mt.cpsr & 0xF0000000u) == s.flags;
        for (int i = 0; i < 15 && ok; i++) ok = mt.r[i] == s.r[i];
        why = "branch";
        goto done;
    }
    case K_BX: {
        int blx = h >> 7 & 1;
        if (blx) { ok = mt.r[14] == ((A + 2) | 1); skip = 1u << 14; }
        why = "bx";
        if (!ok) goto done;
        break;
    }
    case K_HIREG:
        if (((h & 7) | (h >> 4 & 8)) == 15 && !(h >> 8 & 3)) { /* ADD PC,Rm */ }
        {
            uint32_t g = h >> 8 & 3, rd = (h & 7) | (h >> 4 & 8);
            if (rd == 15 && g != 1) with_pc = 2;            /* ADD/MOV PC: target compared without the state bit */
        }
        break;
    case K_PUSHPOP:
        break;
    }
    ok = mel_same(&mt, &ma, skip, with_pc == 1, &why);
    if (ok && with_pc == 2 && mt.jumped) ok = (mt.jump_addr & ~1u) == (ma.jump_addr & ~1u);
    if (!ok && why[0] == 0) why = "mel";

    /* native: the Thumb halfword and the re-encoded ARM word, then both against melonDS */
    if (ok && thumb_native_kind(k, h)) {
        uint32_t in[16], ot[16], oa[16];
        for (int i = 0; i < 15; i++) in[i] = s.r[i];
        in[15] = s.flags;
        int a = native_thumb(h, in, ot), b = native_arm(w, in, oa);
        if (!a || !b) { ok = 0; why = "native-refused"; goto done; }
        *native_used = 1;
        for (int i = 0; i < 15 && ok; i++) if (ot[i] != oa[i]) { ok = 0; why = "native thumb vs arm reg"; }
        if (((ot[15] ^ oa[15]) & 0xF8000000u) && ok) { ok = 0; why = "native thumb vs arm flags"; }
        for (int i = 0; i < 15 && ok; i++) if (ot[i] != mt.r[i]) { ok = 0; why = "native vs melonDS reg"; }
        if (ok && ((ot[15] ^ mt.cpsr) & 0xF0000000u)) { ok = 0; why = "native vs melonDS nzcv"; }
    }
done:
    if (!ok && st_printed[k]++ < 3)
        printf("  mismatch class=%s hw=%04x state=%d (%s): arm=%08x\n", kname[k], h, n, why, w);
    st_cases[k]++;
    if (!ok) { st_fail[k]++; why_count++; }
    return ok;
}

void suite_run(void)
{
    logf = fopen("build/tests/thumb2arm_sandbox.log", "w");
    if (!logf) logf = stdout;
    mel_set_window(W, WIN_SIZE);
    uint32_t x = 0x9E3779B9u;
    for (uint32_t i = 0; i < WIN_SIZE; i += 4) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; *(uint32_t *) (window + i) = x; }
    memcpy(golden, window, WIN_SIZE);

    fprintf(logf, "thumb2arm sandbox log: native = qemu-arm -cpu arm926 via sandbox.S; all else melonDS oracle only\n");
    for (uint32_t h = 0; h < 65536; h++) {
        int k = kind_of2(h);
        int nat = 0;
        for (int n = 0; n < 18; n++) {
            int used = 0;
            int ok = run_case(h, n, &used);
            CHECK(ok);
            nat |= used;
            if (used) st_native[k]++;
        }
        const char *act = (k == K_SWI || k == K_BKPT || k == K_UNDEF) ? "structural+melonDS (never executed natively)"
                        : nat ? "native+melonDS" : "melonDS";
        fprintf(logf, "hw=%04x class=%s action=%s\n", h, kname[k], act);
        fflush(logf);
    }

    fprintf(logf, "summary: native thumb executions %u, native arm executions %u, refused %u\n", n_native_thumb, n_native_arm, n_refused);
    fprintf(logf, "summary: guard refusals swi=%u bkpt=%u undefined=%u other=%u\n", n_guard_swi, n_guard_bkpt, n_guard_undef, n_guard_other);
    printf("  native executions: thumb %u, arm %u; SWI/BKPT/undefined executed natively: 0 (guard refused %u,"
           " each also compared structurally)\n", n_native_thumb, n_native_arm, n_refused);
    uint32_t und_cases = st_cases[K_SWI] + st_cases[K_BKPT] + st_cases[K_UNDEF];
    printf("  undefined-class cases (counted apart, structural+melonDS): swi %u, bkpt %u, undefined %u = %u\n",
           st_cases[K_SWI], st_cases[K_BKPT], st_cases[K_UNDEF], und_cases);
    printf("  %-22s %8s %8s %8s\n", "class", "cases", "native", "failed");
    for (int k = 0; k < K_N; k++) {
        printf("  %-22s %8u %8u %8u\n", kname[k], st_cases[k], st_native[k], st_fail[k]);
        fprintf(logf, "class %s cases=%u native=%u failed=%u\n", kname[k], st_cases[k], st_native[k], st_fail[k]);
    }
    if (logf != stdout) fclose(logf);
}
