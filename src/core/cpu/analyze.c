/* Block analyzer (WI-6). Rules from SeedlessDS-Core cpu/jit-arm64/analyze.c, rewritten with named fields; see
 * analyze.h for what is kept and what changed. SDS line references are to that file. */
#include <string.h>
#include "analyze.h"
#include "thumb2arm.h"

#define BIT(n) (1u << (n))
#define PCBIT  0x8000u
#define LR     BIT(14)

static const char *const kind_names[AK_COUNT] = {
    "alu", "mul", "mull", "dspmul", "qarith", "clz", "ldr", "str", "ldrd", "strd", "ldm", "stm", "swp", "b", "bl",
    "blx_imm", "bx", "blx_reg", "bl_prefix", "bl_suffix", "swi", "mrs", "msr", "mrc", "mcr", "cop", "bkpt", "undef"
};
const char *an_kind_name(int kind) { return kind >= 0 && kind < AK_COUNT ? kind_names[kind] : "?"; }

/* NZCV read by a condition code (SDS TAB_COND keeps one mask per condition pair) */
static uint8_t cond_reads(uint32_t cond)
{
    static const uint8_t m[16] = { AN_Z, AN_Z, AN_C, AN_C, AN_N, AN_N, AN_V, AN_V, AN_C | AN_Z, AN_C | AN_Z,
                                   AN_N | AN_V, AN_N | AN_V, AN_N | AN_Z | AN_V, AN_N | AN_Z | AN_V, 0, 0 };
    return m[cond & 15];
}

static inline int32_t sext24(uint32_t w) { return (int32_t) (w << 8) >> 8; }

static void undef(an_rec_t *r)
{
    r->kind = AK_UNDEF;
    r->flags = (uint16_t) ((r->flags & AF_COND) | AF_SYSTEM);
    r->reads = r->writes = 0;
    r->nzcv_write = 0;
}

/* data processing: operand 2 and the flags it reads/writes */
static void dp(an_rec_t *r, uint32_t w)
{
    uint32_t op = (w >> 21) & 15, s = (w >> 20) & 1, rn = (w >> 16) & 15, rd = (w >> 12) & 15;
    int imm = (w >> 25) & 1, logical = op <= 1 || (op >= 8 && op <= 9) || op >= 12;
    r->kind = AK_ALU;
    if (op != 13 && op != 15) r->reads |= (uint16_t) BIT(rn);
    int shifter_c = 0, reads_c = 0;
    if (imm) shifter_c = ((w >> 8) & 15) != 0;
    else {
        r->reads |= (uint16_t) BIT(w & 15);
        if (w & 0x10) { r->reads |= (uint16_t) BIT((w >> 8) & 15); shifter_c = 1; }
        else {
            uint32_t type = (w >> 5) & 3, amt = (w >> 7) & 31;
            shifter_c = !(type == 0 && amt == 0);
            if (type == 3 && amt == 0) reads_c = 1;           /* RRX */
        }
    }
    if (op == 5 || op == 6 || op == 7) reads_c = 1;           /* ADC SBC RSC */
    if (reads_c) r->nzcv_read |= AN_C;
    if (!(op >= 8 && op <= 11)) r->writes |= (uint16_t) BIT(rd);
    if (s) {
        if (logical) {
            r->nzcv_write |= AN_N | AN_Z;
            if (shifter_c) r->nzcv_write |= AN_C;
            else if (!imm && (w & 0x10) == 0) { /* LSL #0: C kept */ }
        } else r->nzcv_write |= AN_N | AN_Z | AN_C | AN_V;
    }
    if ((r->writes & PCBIT)) {
        r->flags |= AF_BRANCH | AF_INDIRECT;
        if (s) { r->flags |= AF_SETS_PC_MODE; r->nzcv_write = AN_N | AN_Z | AN_C | AN_V | AN_Q; }
    }
}

void an_decode_arm(an_rec_t *r, uint32_t w, uint32_t pc, int arm9)
{
    uint32_t cond = w >> 28, rn = (w >> 16) & 15, rd = (w >> 12) & 15, rs = (w >> 8) & 15, rm = w & 15;
    r->word = w;
    r->pc = pc;
    r->reads = r->writes = 0;
    r->flags = 0;
    r->nzcv_read = r->nzcv_write = 0;
    r->target = 0;
    r->kind = AK_UNDEF;
    if (cond < 14) { r->flags |= AF_COND; r->nzcv_read = cond_reads(cond); }
    if (cond == 15) {
        if ((w & 0x0E000000u) == 0x0A000000u && arm9) {      /* BLX label */
            r->kind = AK_BLX_IMM;
            r->target = (pc + 8 + (uint32_t) (sext24(w) * 4) + ((w >> 23) & 2)) | 1;
            r->writes = PCBIT | LR;
            r->flags = AF_BRANCH | AF_DIRECT | AF_LINK;
        } else undef(r);                                      /* PLD and the rest of the NV space */
        return;
    }
    switch ((w >> 25) & 7) {
    case 0:
        if ((w & 0x0FFFFFF0u) == 0x012FFF10u) {               /* BX */
            r->kind = AK_BX; r->reads = (uint16_t) BIT(rm); r->writes = PCBIT; r->flags |= AF_BRANCH | AF_INDIRECT;
        } else if ((w & 0x0FFFFFF0u) == 0x012FFF30u) {        /* BLX Rm */
            if (!arm9) { undef(r); return; }
            r->kind = AK_BLX_REG; r->reads = (uint16_t) BIT(rm); r->writes = PCBIT | LR;
            r->flags |= AF_BRANCH | AF_INDIRECT | AF_LINK;
        } else if ((w & 0x0FB00FF0u) == 0x01000090u) {        /* SWP SWPB */
            r->kind = AK_SWP; r->reads = (uint16_t) (BIT(rn) | BIT(rm)); r->writes = (uint16_t) BIT(rd);
            r->flags |= AF_MEM_R | AF_MEM_W;
        } else if ((w & 0x0FC000F0u) == 0x00000090u) {        /* MUL MLA */
            r->kind = AK_MUL; r->reads = (uint16_t) (BIT(rm) | BIT(rs) | ((w & BIT(21)) ? BIT(rd) : 0));
            r->writes = (uint16_t) BIT(rn);
            if (w & BIT(20)) r->nzcv_write = AN_N | AN_Z;
        } else if ((w & 0x0F8000F0u) == 0x00800090u) {        /* UMULL UMLAL SMULL SMLAL */
            r->kind = AK_MULL; r->reads = (uint16_t) (BIT(rm) | BIT(rs) | ((w & BIT(21)) ? BIT(rd) | BIT(rn) : 0));
            r->writes = (uint16_t) (BIT(rd) | BIT(rn));
            if (w & BIT(20)) r->nzcv_write = AN_N | AN_Z;
        } else if ((w & 0x0E000090u) == 0x00000090u && (w & 0x60)) {   /* halfword, signed and dual transfers */
            uint32_t l = (w >> 20) & 1, sh = (w >> 5) & 3, p = (w >> 24) & 1, wb = (w >> 21) & 1;
            r->reads = (uint16_t) BIT(rn);
            if (!(w & BIT(22))) r->reads |= (uint16_t) BIT(rm);
            if (!l && sh >= 2) {                              /* LDRD STRD (ARMv5TE) */
                if (!arm9) { undef(r); return; }
                if (sh == 2) { r->kind = AK_LDRD; r->writes = (uint16_t) (BIT(rd) | BIT((rd + 1) & 15)); r->flags |= AF_MEM_R; }
                else { r->kind = AK_STRD; r->reads |= (uint16_t) (BIT(rd) | BIT((rd + 1) & 15)); r->flags |= AF_MEM_W; }
            } else if (l) { r->kind = AK_LDR; r->writes = (uint16_t) BIT(rd); r->flags |= AF_MEM_R; }
            else { r->kind = AK_STR; r->reads |= (uint16_t) BIT(rd); r->flags |= AF_MEM_W; }
            if (!p || wb) r->writes |= (uint16_t) BIT(rn);
            if (r->writes & PCBIT) r->flags |= AF_BRANCH | AF_INDIRECT;
        } else if ((w & 0x0FB000F0u) == 0x01000000u) {        /* MRS */
            r->kind = AK_MRS; r->writes = (uint16_t) BIT(rd); r->nzcv_read |= AN_N | AN_Z | AN_C | AN_V | AN_Q;
            r->flags |= AF_SYSTEM;
        } else if ((w & 0x0FB000F0u) == 0x01200000u) {        /* MSR reg */
            r->kind = AK_MSR; r->reads = (uint16_t) BIT(rm);
            if ((w & BIT(19)) && !(w & BIT(22))) r->nzcv_write = AN_N | AN_Z | AN_C | AN_V | AN_Q;
            r->flags |= AF_SYSTEM;
        } else if ((w & 0x0FF000F0u) == 0x01600010u) {        /* CLZ */
            if (!arm9) { undef(r); return; }
            r->kind = AK_CLZ; r->reads = (uint16_t) BIT(rm); r->writes = (uint16_t) BIT(rd);
        } else if ((w & 0x0F9000F0u) == 0x01000050u) {        /* QADD QSUB QDADD QDSUB */
            if (!arm9) { undef(r); return; }
            r->kind = AK_QARITH; r->reads = (uint16_t) (BIT(rm) | BIT(rn)); r->writes = (uint16_t) BIT(rd);
            r->nzcv_write = AN_Q;
        } else if ((w & 0x0F900090u) == 0x01000080u) {        /* SMLAxy SMLAWy SMULWy SMLALxy SMULxy */
            if (!arm9) { undef(r); return; }
            uint32_t op = (w >> 21) & 3;
            r->kind = AK_DSPMUL; r->reads = (uint16_t) (BIT(rm) | BIT(rs)); r->writes = (uint16_t) BIT(rn);
            if (op == 0 || (op == 1 && !(w & 0x20))) { r->reads |= (uint16_t) BIT(rd); r->nzcv_write = AN_Q; }
            if (op == 2) { r->reads |= (uint16_t) (BIT(rd) | BIT(rn)); r->writes |= (uint16_t) BIT(rd); }
        } else if ((w & 0x0FF000F0u) == 0x01200070u) {        /* BKPT */
            if (!arm9) { undef(r); return; }
            r->kind = AK_BKPT; r->flags |= AF_SYSTEM;
        } else if ((w & 0x01900000u) == 0x01000000u) undef(r);   /* TST..CMN without S: the rest of the misc space */
        else dp(r, w);
        break;
    case 1:
        if ((w & 0x0FB00000u) == 0x03200000u) {               /* MSR imm */
            r->kind = AK_MSR;
            if ((w & BIT(19)) && !(w & BIT(22))) r->nzcv_write = AN_N | AN_Z | AN_C | AN_V | AN_Q;
            r->flags |= AF_SYSTEM;
        } else if ((w & 0x01900000u) == 0x01000000u) undef(r);
        else dp(r, w);
        break;
    case 3:
        if (w & 0x10) { undef(r); break; }
        /* fall through */
    case 2: {
        uint32_t l = (w >> 20) & 1, p = (w >> 24) & 1, wb = (w >> 21) & 1;
        r->reads = (uint16_t) BIT(rn);
        if (w & BIT(25)) {
            r->reads |= (uint16_t) BIT(rm);
            if (((w >> 5) & 3) == 3 && ((w >> 7) & 31) == 0) r->nzcv_read |= AN_C;   /* RRX offset */
        }
        if (l) { r->kind = AK_LDR; r->writes = (uint16_t) BIT(rd); r->flags |= AF_MEM_R; }
        else { r->kind = AK_STR; r->reads |= (uint16_t) BIT(rd); r->flags |= AF_MEM_W; }
        if (!p || wb) r->writes |= (uint16_t) BIT(rn);
        if (r->writes & PCBIT) r->flags |= AF_BRANCH | AF_INDIRECT;
        break;
    }
    case 4: {
        uint32_t l = (w >> 20) & 1, list = w & 0xFFFF;
        r->reads = (uint16_t) BIT(rn);
        if (l) { r->kind = AK_LDM; r->writes = (uint16_t) list; r->flags |= AF_MEM_R; }
        else { r->kind = AK_STM; r->reads |= (uint16_t) list; r->flags |= AF_MEM_W; }
        if (w & BIT(21)) r->writes |= (uint16_t) BIT(rn);
        if (l && (list & PCBIT)) {
            r->flags |= AF_BRANCH | AF_INDIRECT;
            if (w & BIT(22)) { r->flags |= AF_SETS_PC_MODE; r->nzcv_write = AN_N | AN_Z | AN_C | AN_V | AN_Q; }
        } else if (w & BIT(22)) r->flags |= AF_USER_REGS;
        break;
    }
    case 5:                                                    /* B BL */
        r->kind = (w & BIT(24)) ? AK_BL : AK_B;
        r->target = pc + 8 + (uint32_t) (sext24(w) * 4);
        r->writes = PCBIT | ((w & BIT(24)) ? LR : 0);
        r->flags |= AF_BRANCH | AF_DIRECT | ((w & BIT(24)) ? AF_LINK : 0);
        break;
    case 6:                                                    /* LDC STC */
        r->kind = AK_COP; r->flags |= AF_SYSTEM;
        break;
    default:
        if (w & BIT(24)) {                                     /* SWI: HLE reads and writes r0-r3 */
            r->kind = AK_SWI; r->reads = 0xF; r->writes = 0xF; r->flags |= AF_SYSTEM;
        } else if (w & 0x10) {                                 /* MRC MCR */
            if (!arm9 || ((w >> 8) & 15) != 15) { r->kind = AK_COP; r->flags |= AF_SYSTEM; break; }
            if (w & BIT(20)) { r->kind = AK_MRC; r->writes = (uint16_t) BIT(rd); }
            else { r->kind = AK_MCR; r->reads = (uint16_t) BIT(rd); }
            r->flags |= AF_SYSTEM;
        } else { r->kind = AK_COP; r->flags |= AF_SYSTEM; }    /* CDP */
        break;
    }
}

void an_decode_thumb(an_rec_t *r, uint32_t hw, uint32_t pc, int arm9)
{
    uint32_t aligned = 0;
    uint32_t w = thumb_to_arm(hw, &aligned);
    int cls = thumb_class(hw);
    an_decode_arm(r, w, pc, arm9);
    r->hw = (uint16_t) hw;
    r->flags |= AF_THUMB;
    r->pc_value = aligned ? (pc + 4) & ~3u : pc + 4;
    switch (cls) {
    case THUMB_SWI: break;
    case THUMB_BKPT: r->kind = AK_BKPT; r->flags = AF_THUMB | AF_SYSTEM; r->reads = r->writes = 0; break;
    case THUMB_UNDEF: r->kind = AK_UNDEF; r->flags = AF_THUMB | AF_SYSTEM; r->reads = r->writes = 0; break;
    case THUMB_BL_PREFIX:
        r->kind = AK_BL_PREFIX; r->flags = AF_THUMB; r->reads = 0; r->writes = LR; r->nzcv_read = 0;
        break;
    case THUMB_BL_SUFFIX: case THUMB_BLX_SUFFIX:
        if (cls == THUMB_BLX_SUFFIX && !arm9) {               /* ARMv4T: BLX undefined */
            r->kind = AK_UNDEF; r->flags = AF_THUMB | AF_SYSTEM; r->reads = r->writes = 0; break;
        }
        r->kind = AK_BL_SUFFIX; r->flags = AF_THUMB | AF_BRANCH | AF_INDIRECT | AF_LINK;
        r->reads = LR; r->writes = PCBIT | LR; r->nzcv_read = 0;
        break;
    default:
        if ((w & 0x0E000000u) == 0x0A000000u && (w >> 28) != 15) {    /* B / Bcond: Thumb offset units */
            r->target = thumb2arm_branch_target(w, pc + 4) | 1;
        }
        break;
    }
}

/* DraStic's cost model (ARM9 cycles): 1 per instruction (analyze.c:165), 2 for multiplies and register-shifted ALU
 * (analyze.c:356, 596), 3 for a load into the PC (analyze.c:387), LDM/STM max(2, n) registers + 1 with the PC
 * loaded (analyze.c:686-699), and +1 when an instruction reads a register the previous load wrote (load-use
 * interlock, analyze.c:824-827). Verified against the SDS rules only as far as these lines; M3c re-checks it before
 * the DraStic timing switch uses it. */
static uint8_t an_cycles(const an_rec_t *r, uint16_t prev_load_dst)
{
    uint32_t c = 1, w = r->word;
    switch (r->kind) {
    case AK_ALU: if (!(w & BIT(25)) && (w & 0x10)) c = 2; break;
    case AK_MUL: c = 2; break;
    case AK_MULL: c = 3; break;
    case AK_DSPMUL: c = ((w >> 21) & 3) == 2 ? 2 : 1; break;
    case AK_LDR: if (r->writes & PCBIT & BIT((w >> 12) & 15)) c = 3; break;
    case AK_LDRD: case AK_STRD: case AK_SWP: c = 2; break;
    case AK_LDM: case AK_STM: {
        uint32_t n = (uint32_t) __builtin_popcount(w & 0xFFFF);
        c = n < 2 ? 2 : n;
        if (r->kind == AK_LDM && (w & PCBIT)) c++;
        break;
    }
    default: break;
    }
    if (r->reads & prev_load_dst) c++;
    return (uint8_t) c;
}

int an_is_idle_loop(const an_rec_t *rec, int count, int thumb)
{
    uint16_t written = 0, disallowed = 0;
    for (int i = 0; i < count; i++) {
        const an_rec_t *r = &rec[i];
        if (r->flags & AF_MEM_W) return 0;
        if (!thumb && (r->kind == AK_MSR || r->kind == AK_MRS || r->kind == AK_MCR || r->kind == AK_MRC)) return 0;
        if (r->kind == AK_SWI || r->kind == AK_UNDEF || r->kind == AK_BKPT || r->kind == AK_COP) return 0;
        if (i < count - 1 && (r->flags & AF_BRANCH)) return 0;
        uint16_t src = r->reads & 0x7FFF, dst = r->writes & 0x7FFF;
        disallowed |= src & (uint16_t) ~written;
        if (dst & disallowed) return 0;
        written |= dst;
    }
    return 1;
}

/* join: the unconditional branch buf[n - 1] ends `Bcc +0; B +0; X`, X under cc: 1 when X is there to be the block's next
 * record. Not inlined, and not in the ordering file: an_scan's size places the warm code after it (Gpu3D::writeGxFifoRun:
 * 0.3% on Mario Kart, EXP-0102) */
static __attribute__((noinline)) int an_join_next(const an_block_t *b, const an_rec_t *buf, int n, an_fetch_fn fetch, void *ctx)
{
    uint32_t nx = b->pc + 4u * (uint32_t) n;
    if (b->thumb || n < 2 || n >= AN_MAX_INSNS || ((nx ^ b->pc) & ~(AN_PAGE - 1)) || !an_join_head(buf[n - 2].word, buf[n - 1].word)) return 0;
    an_rec_t t;
    an_decode_arm(&t, fetch(ctx, nx, 4), nx, b->arm9);
    return an_join_body(&t);
}

/* Return the number of decoded records, including any discarded by the loop-head cut. */
static int an_scan(an_block_t *b, an_rec_t *buf, uint32_t pc, int thumb, int arm9, an_fetch_fn fetch, void *ctx, int join)
{
    uint32_t isize = thumb ? 2 : 4;
    int n = 0, zeros = 0;
    uint32_t dist = 0xFFFFFFFFu;
    b->pc = pc;
    b->thumb = (uint8_t) (thumb != 0);
    b->arm9 = (uint8_t) (arm9 != 0);
    b->rec = buf;
    b->end = AN_END_CAP;
    for (;;) {
        uint32_t addr = pc + (uint32_t) n * isize;
        if (n == AN_MAX_INSNS) { b->end = AN_END_CAP; break; }
        if (n > 0 && ((addr ^ pc) & ~(AN_PAGE - 1))) { b->end = AN_END_PAGE; break; }
        an_rec_t *r = &buf[n];
        if (thumb) an_decode_thumb(r, fetch(ctx, addr, 2) & 0xFFFF, addr, arm9);
        else { an_decode_arm(r, fetch(ctx, addr, 4), addr, arm9); r->pc_value = addr + 8; r->hw = 0; }
        /* Thumb BL pair: fuse the suffix with the prefix just before it (analyze.c:828-833, 930-954) */
        if (thumb && r->kind == AK_BL_SUFFIX && n > 0 && buf[n - 1].kind == AK_BL_PREFIX) {
            an_rec_t *p = &buf[n - 1];
            uint32_t lr = p->pc + 4 + (uint32_t) (((int32_t) (p->hw << 21) >> 21) * 4096);
            uint32_t t = lr + (r->hw & 0x7FFu) * 2;
            int blx = (r->hw & 0xF800) == 0xE800;
            r->kind = blx ? AK_BLX_IMM : AK_BL;
            r->target = blx ? t & ~3u : t | 1;
            r->flags = (uint16_t) (AF_THUMB | AF_BRANCH | AF_DIRECT | AF_LINK | AF_FUSED);
            r->reads = 0;
            p->flags |= AF_FUSED_HEAD;
        }
        /* Note the nearest backward target strictly inside the block, then finish the normal fetch span. */
        if ((r->flags & (AF_DIRECT | AF_LINK)) == AF_DIRECT && (r->target & 1) == (uint32_t) b->thumb) {
            uint32_t t = r->target & ~1u, d = t - pc;
            if ((int32_t) d >= 1 && t < r->pc && d < dist) dist = d;
        }
        zeros = (thumb ? r->hw : r->word) == 0 ? zeros + 1 : 0;
        n++;
        if (zeros == 4) { b->end = AN_END_ZEROS; break; }
        if ((r->flags & AF_BRANCH) && !(r->flags & AF_COND)) {
            if (join && an_join_next(b, buf, n, fetch, ctx)) continue;
            b->end = AN_END_BRANCH;
            break;
        }
        if (r->flags & AF_SYSTEM) { b->end = AN_END_SYSTEM; break; }
    }
    b->count = (uint16_t) n;
    if (dist != 0xFFFFFFFFu) {
        b->count = (uint16_t) (dist / isize);
        b->end = AN_END_LOOPHEAD;
    }
    b->next_pc = pc + (uint32_t) b->count * isize;
    return n;
}

int an_scan_block(an_block_t *b, an_rec_t *buf, uint32_t pc, int thumb, int arm9, an_fetch_fn fetch, void *ctx)
{
    an_scan(b, buf, pc, thumb, arm9, fetch, ctx, 0);
    return b->count;
}

int an_scan_join(an_block_t *b, an_rec_t *buf, uint32_t pc, int thumb, int arm9, an_fetch_fn fetch, void *ctx)
{
    an_scan(b, buf, pc, thumb, arm9, fetch, ctx, 1);
    return b->count;
}

int an_analyze(an_block_t *b, an_rec_t *buf, uint32_t pc, int thumb, int arm9, an_fetch_fn fetch, void *ctx)
{
    b->idle = 0;
    int scanned = an_scan(b, buf, pc, thumb, arm9, fetch, ctx, 0);
    int n = b->count;
    /* Preserve per-record timing for the decoded tail as well as the retained block. */
    uint16_t prev_load = 0;
    for (int i = 0; i < scanned; i++) {
        an_rec_t *r = &buf[i];
        r->cycles = an_cycles(r, prev_load);
        prev_load = (r->kind == AK_LDR || r->kind == AK_LDRD) ? (uint16_t) (r->writes & 0x7FFF & ~BIT((r->word >> 16) & 15)) : 0;
        if (r->kind == AK_LDR && (r->writes & BIT((r->word >> 12) & 15))) prev_load = (uint16_t) BIT((r->word >> 12) & 15);
    }
    /* idle loop: the first direct branch back to the entry closes a loop over the records up to it
     * (analyze.c:1071-1139 checks the first link record whose target is the block PC; rules of melonDS IsIdleLoop) */
    for (int i = 0; i < n; i++) {
        const an_rec_t *r = &buf[i];
        if (!(r->flags & AF_DIRECT) || (r->flags & AF_LINK)) continue;
        if ((r->target & ~1u) == pc && (r->target & 1) == (uint32_t) b->thumb) b->idle = (uint8_t) an_is_idle_loop(buf, i + 1, thumb);
        break;
    }
    /* backward liveness (analyze.c:1258-1312): everything is live at the block end and after any branch or system
     * record; a conditional record does not kill what it writes */
    uint16_t live = 0xFFFF;
    uint8_t flive = 0x1F;
    uint32_t cyc = 0;
    for (int i = n - 1; i >= 0; i--) {
        an_rec_t *r = &buf[i];
        if (i == n - 1 || (r->flags & (AF_BRANCH | AF_SYSTEM))) { live = 0xFFFF; flive = 0x1F; }
        r->live = live;
        r->nzcv_live = flive;
        int uncond = !(r->flags & AF_COND);
        live = (uint16_t) ((live & (uncond ? ~r->writes : 0xFFFF)) | r->reads);
        flive = (uint8_t) ((flive & (uncond ? ~r->nzcv_write : 0xFF)) | r->nzcv_read);
        cyc += r->cycles;
    }
    b->cycles = (uint16_t) cyc;
    return n;
}
