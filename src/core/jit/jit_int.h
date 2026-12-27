/* The JIT's internals: shared by jit.c and jit_emit.c (C only; jit_stubs.S takes jit_config.h and the generated
 * jit_offsets.h). */
#ifndef NDS4_JIT_INT_H
#define NDS4_JIT_INT_H
#include "jit.h"
#include "../cpu/scan_join.h"
#include "jit_config.h"
#include "../cpu/interp_ops.h"

#if defined(__arm__)
#define JIT_NATIVE 1          /* translated code is executed (arm-qemu, calculator) */
#else
#define JIT_NATIVE 0          /* the PC build: emitted, linked and patched, never executed */
#endif

/* block layout in the arena (host words; dec12 block-head: two head words, was four with the test in line):
 *   P+0   guest pc | T                       data (stub_hit, stub_inval_* read it through lr)
 *   P+4   bl  stub_hit                       checked entry: the shared test (jit_stubs.S stub_hit) returns to the
 *                                            body (bx lr) when the budget is not negative, else the slice is over
 *   P+8   body                               unchecked entry
 * The test clobbers r3 and lr (as the old in-line test clobbered r3), never the host flags.
 * An invalidated block has `bl stub_inval_c` at P+4 and `bl stub_inval_u` at P+8; once the code for its key
 * exists again those two words branch to the new block (forwarding). */
#define JB_CHECKED   4
#define JB_BODY      8

typedef struct jit_blk {
    uint32_t code;            /* host address of P (0 = not compiled) */
    uint32_t meta;            /* index into meta[]: nsites site words, then nexits exit pairs */
    uint16_t len;             /* code bytes */
    uint8_t  nsites, nexits;
    uint8_t  dead;
    uint8_t  zone;            /* stage 6: 1 = this code is in the arena's hot zone (jit.c jit_heat_end) */
    uint16_t heat;            /* stage 6: dispatcher entries during the last count (saturating) */
} jit_blk_t;

/* a stub call that can reach C: the return address, the record and what happens after the call */
typedef struct jit_site {
    uint16_t off;             /* return address - P */
    uint8_t  rec;             /* record index */
    uint8_t  tail;            /* guest register that takes r0 after the call (JIT_TAIL_NONE = none); LDM/STM: the
                               * words of transfer code the C path skips */
    uint16_t pend;            /* the block's cycles not yet charged to r12 at this site */
    uint16_t data;            /* pinned host register for scalar transfers, or 0 */
} jit_site_t;
/* a direct exit */
typedef struct jit_exit {
    uint16_t off;             /* address after the exit's branch - P */
    uint16_t flags;           /* JE_* */
    uint32_t target;          /* guest pc | T */
} jit_exit_t;
#define JE_CHECK  1           /* a check point: the target's checked entry */
#define JE_LINKED 2
#define JE_COND_SHIFT 4       /* condition to keep when linking or unlinking the branch */

enum {
    JS_HIT, JS_EXIT_DIRECT, JS_INVAL_C, JS_INVAL_U, JS_FALLBACK, JS_SLOW_EXIT, JS_IND_ARM, JS_IND_THUMB,
    JS_IND_ARM_NC, JS_IND_THUMB_NC,
    JS_MEM,                   /* + cpu * 8 + JM_* */
    JS_MEMLOG = JS_MEM + 16,  /* + JM_ST*: stores that always take the C path (lockstep's store log) */
    JS_MUL7 = JS_MEMLOG + 8,
    JS_BLKR,                  /* + cpu */
    JS_BLKW = JS_BLKR + 2,    /* + cpu */
    JS_BLK_SLOW = JS_BLKW + 2, /* the C path at once (lockstep's store log) */
    JS_ENTER, JS_IND_EMPTY,   /* stub_enter (called from C), what an empty lookaside entry points at */
    JS_RUN,                   /* stub_run: the slice driver (called from C) */
    JS_MSRC,                  /* stub_msrc: msr cpsr_c (jit_c_msr) */
    JS_IO, JS_IO_X,           /* stage 3: an I/O register's function from a per-site thunk (stub_io_x re-derives) */
    JS_CW7,                   /* + JM_ST* - JM_ST32: stage 3, the ARM7's stores to its WRAM pages with code (stub7_cw*) */
    JS_MSRCF = JS_CW7 + 3,    /* stage 3: msr cpsr_c in the stubs (stub_msrcf), stub_msrc behind it */
    JS_CW7BLK,                /* stage 3: the ARM7's STM into its WRAM pages with code (stub7_cwblk) */
    JS_IOBLK,                 /* stage 3, step 4: an LDM/STM run to I/O registers (stub_ioblk, jit.c jit_ioblk) */
    JS_MRS_SPSR, JS_MSR_SPSR, /* stage 3, step 5: mrs rd, spsr / msr spsr_<fields> (the bank's SPSR from st->bank) */
    JS_BLKRU,                 /* + cpu: stage 4 step 3, LDM^ / STM^ (the user bank): stub_blk* plus r1 = &user r13 */
    JS_BLKWU = JS_BLKRU + 2,  /* + cpu */
    JS_ERET = JS_BLKWU + 2,   /* stage 4 step 3: subs pc, lr / movs pc, lr (stub_eret) */
    JS_HLERET,                /* stage 5 step 1: the HLE IRQ return word (stub_hleret) */
    JS_IND_ARM_F, JS_IND_THUMB_F,   /* dec06 jitfmt (JF_ICHK): the check points' probes that test the budget themselves */
    JS_SPIA, JS_SPDB,         /* jit-dense (JF_SPBLK): the ARM9's LDMIA sp! / STMDB sp!: the base's writeback, then stub9_blkr / blkw */
    JS_IND_ARM_F0,            /* ARM9 fused probe with a 128-pair front cache */
    JS_LDREG,                 /* + 7 * JM_LD{32,16,8} + host register - 4 */
    JS_STREG = JS_LDREG + 21, /* + host register - 4 */
    JS_LDRET = JS_STREG + 7,  /* two words per pinned load destination */
    JS_COUNT
};

#define JIT_SDK_N 32           /* sdk-leaf: intrinsic blocks a CPU keeps at once (jit_cpu.sdk_bi) */
#define JIT_MAX_SITES 160
#define JIT_MAX_EXITS 80
typedef struct jit_out {
    uint32_t *w;              /* output words */
    uint32_t addr;            /* host address of w[0] */
    uint32_t n, max;
    jit_site_t sites[JIT_MAX_SITES];
    jit_exit_t exits[JIT_MAX_EXITS];
    uint32_t nsites, nexits;
    uint32_t native;          /* records emitted natively */
    int fail;
    int sdk;                  /* sdk-leaf: the block starts with an SDK routine that reaches I/O (jit_tpl.c, jit_send_emit) */
    int nosdk;                /* sdk-leaf, in: no intrinsic (jit_compile's retry when the block could not be listed) */
    uint16_t *recoff;         /* jit-dense (measurement, not in the calculator's build): when set, recoff[i] = the word
                               * at which record i's code starts, recoff[count] = the end of the body (jit.c jit_map_write) */
} jit_out_t;

struct jit_sitec { uint32_t lr, pc; const interp_rec_t *rec; uint16_t pend, cyc; uint8_t tail, thumb, noexit, tk; };
/* tk bit 0: a thunk was tried; bit 1: the site's next two instructions are in its block (jit_site_fill), bits 2+ = data */
#define JIT_SC_N 512          /* the site cache (jit.c jit_site): 256 missed 0.7K times a frame on MKDS */
#define JM_LD32RAW 8          /* jit_mem_access: a word as LDM reads it (no rotation) */

/* stage 3: a per-site I/O thunk (jit.c jit_thunk_try): the site's bl now calls it; restored when the register may no
 * longer be served directly (jit_iod off, a map over the page) */
typedef struct jit_thunk { uint32_t site, word, addr; uint16_t type, blk; } jit_thunk_t;   /* type 0 I/O, 1 an ARM7 WRAM
                               * code page; blk (stage 6): 1 + the ioblk descriptor it uses, 0 none */
/* step 4: an LDM/STM run to I/O registers, served by stub_ioblk + jit_ioblk with the registers' functions (layout read
 * by stub_ioblk: addr at 0, generic at 4) */
typedef struct jit_ioblk {
    uint32_t addr;            /* the lowest address the thunk was made for */
    uint32_t generic;         /* the site's block stub (stub9_blkw ...): any other address goes there */
    uint16_t list;            /* the registers */
    uint8_t load, cls;        /* cls 1: a function may schedule (the budget is re-derived after the run) */
    uint32_t tail;            /* the block's transfer-code words, skipped as the C path skips them */
    uint32_t fn[16];          /* the register functions in list order (interp_glue.cpp jit_tk_*) */
    uint32_t direct, due;     /* cpu4: a run over plain operand registers (DIV_NUMER / DIV_DENOM, SQRT_PARAM): the host
                               * address of its first word and of the byte a store sets to 1 (interp_glue.cpp
                               * jit_io_operands); 0 = through fn[] */
} jit_ioblk_t;
#define JIT_IOBLK_N 64
#define JIT_THK_N 1024        /* (Platinum's ARM7 makes 256 code-page thunks in its bench window) */
#define JIT_HEAT_TOP 512      /* stage 6: the most blocks a count promotes (a 64 KB zone holds ~430 of the cutscene's) */
#define JIT_HEAT_HIST 256u    /* cpu-census, integ/r6: a count by visits' history of entries (jit_heat_visit; a power of 2) */
#define JIT_HEAT_TOP_MAX 768  /* zone14: the most a count ranks while the zone holds the ARM7's lent pages (jit.c g_heat_top) */
#define JIT_ZKEYS 1024        /* stage 6: the promoted keys' table (twice JIT_HEAT_TOP: short probes) */
#define JIT_THK_WORDS 48      /* the most words a thunk takes (JITPROF=1 builds count in them too; stage 5: 24 -> 48, the
                               * interrupt registers' thunks do the access themselves) */

struct jit_cpu {
    interp_cpu_t *st;
    uint8_t *arena;           /* heap, allocated at attach (arena_raw: the allocation, 4 KB aligned inside it) */
    void *arena_raw;
    uint32_t arena_base, arena_size, arena_used;
    uint32_t arena_first;     /* where blocks start: after the copy of the stubs at the arena's start */
    uint32_t stub[JS_COUNT];  /* the stubs' addresses in this arena's copy */
    jit_blk_t *blk;
    uint32_t maxblocks;
    uint32_t *order_code;     /* compiled blocks in code-address order: P ... */
    uint16_t *order_bi;       /* ... and the block index */
    uint32_t norder;
    uint32_t *meta;
    uint32_t nmeta, maxmeta;
    uint32_t gen;             /* bumped by every flush */
    int flush_pending;
    uint32_t epoch_seen;
    uint32_t link_site, link_target, link_flags;   /* the direct exit just taken, to be linked */
    uint32_t fwd_site;        /* the dead block just entered (its P + 8), to be forwarded */
    uint32_t la_raw, la_srct; /* the indirect branch just missed, for the lookaside */
    int la_pending;
    int stay_interp;          /* T changed in the middle of a block: the interpreter finishes its records (as the
                               * oracle does: the state takes effect at the next lookup); (stage 5: next to the other
                               * dispatcher flags, which jit_resume_peek and jit_hle_irq_enter read together) */
    int heat_on;              /* stage 6: a hot-zone count is on: every block entry goes through the dispatcher and is
                               * counted (beside the flags jit_hle_irq_enter reads) */
    jit_exit_t *hit_exit;     /* dec05 irq step 1: the direct exit whose check just ended the slice and its site, for
                               * jit_hit_link (set by the slice's last jit_step_post only: every jit_step clears it) */
    uint32_t hit_site;
    uint32_t resume_code;     /* the body the last slice stopped in front of (a hit): the next slice enters it without
                               * a lookup when nothing changed in between */
    /* stage 6: the hot zone, [zone_base, zone_end) after the stubs' copy (jit.c "the hot zone"): blocks recompiled there
     * at the end of a count, zone_used bytes of it filled; their order entries at the top of order_code / order_bi,
     * entry k at index maxblocks - 1 - k (nzorder of them, addresses ascending with k) */
    uint32_t zone_base, zone_end, zone_used, nzorder;
    uint32_t zone_mapped;     /* the bytes from the arena's start given to the mover (nds_jit_zone_pages) */
    uint8_t stubs_aliased;    /* 1 = ARM7 calls ARM9's stubs copy (whole zone_mapped goes to ARM7 hot blocks) */
    int heat_done;            /* no more counts until the next flush (nds_jit_heat_maxgap 0) */
    uint32_t heat_due;        /* (cpu 0's) the frame from which jit_drv_asm calls jit_heat_tick */
    int heat_can;             /* this CPU may count: a zone whose first page the mover moved to the SRAM (sram_arena_page_on),
                               * or jitzonefast=1 / jitheat=..,..,1; set at the first driver entry after the attach and
                               * again at the first after any change of the mover's mappings (cpu 0's heat_known: the
                               * sram_map_gen it was asked at, + 1; 0 = not yet. review-sram1 N4) */
    uint32_t heat_known;
    uint32_t heat_poll;       /* (cpu 0's) driver entries: the frame is read at every 8th while a CPU may count */
    int heat_ended;           /* a count has ended (heat_last: its frame); two counts are 60 frames apart or more */
    uint32_t heat_last;
    uint32_t heat_stop, heat_next, heat_gap;   /* frames: the count's end, the next count's start, the gap after it */
    union {   /* (the struct fits in heat_top's 4 KB: no field of jit_cpu moves) */
        uint32_t heat_top[2 * JIT_HEAT_TOP];   /* during promotion: {score, block index}, best first */
        struct {                               /* between counts (jit_heat_end and jit_heat_schedule set every field) */
            uint32_t heat_sample[2];           /* C dispatches to unseen / previously counted blocks since heat_win */
            uint32_t heat_win;                 /* the frame this CPU's sample window opened, on its own schedule alone */
            uint32_t heat_held;                /* the other CPU is counting: its C driver inflates this CPU's dispatches; */
            uint32_t heat_frz[2];              /* the sample as it was when that count started (0 after a window reset):
                                                * the decisions read it and the count's end puts it back */
            uint32_t heat_sparse;              /* 1: the last count left the zone under a quarter full (one refresh may
                                                * follow); 2: this count is that refresh (it arms no other) */
            uint32_t heat_order, heat_links;   /* compiled blocks and links made when that sparse count ended */
        };
    };
    uint32_t zkeys[JIT_ZKEYS];                 /* the keys (pc | T) the last count promoted, open addressing, ~0 = empty:
                                                * after a flush they compile into the zone at once, no count needed */
    uint32_t nzkeys;
    struct jit_sitec sc[JIT_SC_N];
    jit_thunk_t thk[JIT_THK_N];
    uint32_t nthk;
    jit_ioblk_t ioblk[JIT_IOBLK_N];
    uint32_t nioblk;
    /* sdk-leaf: the blocks compiled as an SDK leaf's intrinsic (their index; a slot whose block is killed, gone or made
     * again without one, jit_sdk_code, is reused: jit_sdk_slot): killed together when the direct I/O path may no longer
     * serve IME / IE / IF or OAM (a map over their page, jit_epoch); emptied by a flush */
    uint16_t sdk_bi[JIT_SDK_N];
    uint32_t nsdk;
    struct jit_cpu *shadow;   /* lockstep: unused */
    jit_stats_t s;
    /* zone14 (jit.c "lent zone pages"; after every older field: none of them moves): while the audible sound HLE
     * answers, the ARM7 zone's pages (already on the on-chip SRAM, mapped as before) are the ARM9 zone's second
     * segment [zone2_base, zone2_end), zone2_used bytes of it filled. The zone's order entries stay one list in address
     * order: of the two segments the lower one fills first, and zfill 1 = the lower one is closed (an entry of the
     * higher one came after it). On the ARM7: lent = the bytes its zone had before it was lent (its zone_end is
     * zone_base meanwhile), 0 = not lent. lend_want (ARM9): the HLE's wish (jit_zone_lend), done at the top level. */
    uint32_t zone2_base, zone2_end, zone2_used;
    uint32_t zfill;
    uint32_t lent;
    int lend_want;
    uint32_t lends, unlends;  /* (stats) */
    /* cpu-census, integ/r6 (after every older field): a count by visits (nds_jit_heat_visit D > 0, jit.c jit_step ->
     * jit_heat_visit below). An entry counts only when its block is not among this CPU's last D entries of the count
     * (at least D other entries came since its last one: an I-cache refetch, not a loop's next pass).
     * heat_n = the count's entries so far, heat_hist[e % JIT_HEAT_HIST] = the block index of entry e; both restart at
     * jit_heat_start (heat_n = 0). The prototype (0c085d4) kept a stamp per block instead: maxblocks x 4 B a CPU,
     * 64 KB of heap at the calculator's open; the history is 512 B a CPU inside this struct and gives the same counts */
    uint32_t heat_n;
    uint16_t heat_hist[JIT_HEAT_HIST];
};

/* cpu-census, integ/r6: one dispatcher entry of block bi (jb) while a count by visits is on (d = nds_jit_heat_visit > 0;
 * above JIT_HEAT_HIST it acts as JIT_HEAT_HIST): the block's heat rises (saturating) unless bi is among the count's
 * last d entries; the entry then joins the history. Block indices are below 65,536 (maxblocks <= 16,384). */
static inline void jit_heat_visit(struct jit_cpu *j, jit_blk_t *jb, uint32_t bi, uint32_t d)
{
    uint32_t n = j->heat_n, k = d < n ? d : n, i;
    if (k > JIT_HEAT_HIST) k = JIT_HEAT_HIST;
    for (i = 1u; i <= k && j->heat_hist[(n - i) & (JIT_HEAT_HIST - 1u)] != (uint16_t) bi; i++) {}
    if (i > k && jb->heat != 0xFFFFu) jb->heat++;
    j->heat_hist[n & (JIT_HEAT_HIST - 1u)] = (uint16_t) bi;
    j->heat_n = n + 1u;
}

/* sdk-leaf (EXP-0117): the code each listed block had when it was listed, [JIT_SDK_N]: the first words of meta[]
 * (in the struct they would move everything after it on the heap, the translated code too: 0.2 ms on one scene) */
static inline uint32_t *jit_sdk_code(const struct jit_cpu *j) { return j->meta; }
/* sdk-leaf: the slot of jit_cpu.sdk_bi block bi takes: its own, one whose block is no longer the code it was listed for
 * (killed, or its index another block's by now), or a new one; -1 = none free */
static inline int jit_sdk_slot(const struct jit_cpu *j, uint32_t bi)
{
    const uint32_t *code = jit_sdk_code(j);
    int fr = -1;
    for (uint32_t k = 0; k < j->nsdk; k++) {
        const jit_blk_t *jb = &j->blk[j->sdk_bi[k]];
        if (j->sdk_bi[k] == bi) return (int) k;
        if (fr < 0 && (jb->code != code[k] || jb->dead)) fr = (int) k;
    }
    return fr >= 0 ? fr : j->nsdk < JIT_SDK_N ? (int) j->nsdk : -1;
}

/* integ/r3 (zone14 risk 1): a count's ranking (jit.c jit_heat_end) as a bounded heap. The insertion ranking it
 * replaces kept {score, block} best first by score, then the lower key, equal entries in the order they came, and when
 * full let a candidate in unless it ranked below the last entry (removing that last one): 1.88M instructions at a
 * 768-entry count's end. Its last entry is the worst by (score, key), of equals the one that came last, so the heap's
 * root is the worst by (score lower, key higher, candidate index k higher) and a full heap takes a candidate exactly
 * when the old list did, giving up exactly the entry the old list gave up; jit_rank_finish sorts it best first by
 * (score, key, k), the old list's order (equal (score, key) pairs in the order they came: their k). The same set and
 * order for any input, equal keys too (jit_determinism checks it against the old ranking on random inputs). Entries
 * {score, k} while ranking (keys read as blocks[order_bi[k]].key, only when scores are equal), {score, block index}
 * after jit_rank_finish. */
/* zone14 change 2 / integ/r3: a block's score at a count's end (jit.c jit_heat_end): entries per byte (lines 0), or
 * entries x the 32-byte I-cache lines its copy spans per byte (lines 1: what a miss costs is a line, what the zone
 * gives is bytes). heat <= 0xFFFF, a block <= JIT_WORST_BLOCK: no overflow */
static inline uint32_t jit_heat_score(uint32_t heat, uint32_t code, uint32_t len, uint32_t lines)
{
    if (!lines) return (heat << 12) / len;
    return ((heat * (((code + len - 1u) >> 5) - (code >> 5) + 1u)) << 6) / len;
}
static inline int jit_rank_worse(const uint32_t *a, const uint32_t *b, const uint16_t *order_bi, const interp_blk_t *blocks)
{
    if (a[0] != b[0]) return a[0] < b[0];
    uint32_t ka = blocks[order_bi[a[1]]].key, kb = blocks[order_bi[b[1]]].key;
    return ka != kb ? ka > kb : a[1] > b[1];
}
static inline void jit_rank_down(uint32_t *h, uint32_t n, uint32_t i, const uint16_t *order_bi, const interp_blk_t *blocks)
{
    for (;;) {
        uint32_t c = 2u * i + 1u, w = i;
        if (c < n && jit_rank_worse(&h[2 * c], &h[2 * w], order_bi, blocks)) w = c;
        if (c + 1u < n && jit_rank_worse(&h[2 * c + 2], &h[2 * w], order_bi, blocks)) w = c + 1u;
        if (w == i) return;
        uint32_t s0 = h[2 * i], s1 = h[2 * i + 1];
        h[2 * i] = h[2 * w]; h[2 * i + 1] = h[2 * w + 1];
        h[2 * w] = s0; h[2 * w + 1] = s1;
        i = w;
    }
}
/* candidate k (score sc) offered to the heap h of *nt entries, at most cap (candidates come in increasing k) */
static inline void jit_rank_push(uint32_t *h, uint32_t *nt, uint32_t cap, uint32_t sc, uint32_t k, const uint16_t *order_bi,
                                 const interp_blk_t *blocks)
{
    uint32_t e[2] = { sc, k }, i = *nt;
    if (i == cap) {
        if (sc < h[0] || (sc == h[0] && blocks[order_bi[k]].key > blocks[order_bi[h[1]]].key)) return;
        h[0] = sc; h[1] = k;
        jit_rank_down(h, cap, 0, order_bi, blocks);
        return;
    }
    while (i > 0) {
        uint32_t p = (i - 1u) / 2u;
        if (!jit_rank_worse(e, &h[2 * p], order_bi, blocks)) break;
        h[2 * i] = h[2 * p]; h[2 * i + 1] = h[2 * p + 1];
        i = p;
    }
    h[2 * i] = sc; h[2 * i + 1] = k;
    (*nt)++;
}
/* the heap sorted best first (each worst entry to the end), k made the block index */
static inline void jit_rank_finish(uint32_t *h, uint32_t nt, const uint16_t *order_bi, const interp_blk_t *blocks)
{
    for (uint32_t n = nt; n > 1u; n--) {
        uint32_t s0 = h[0], s1 = h[1];
        h[0] = h[2 * n - 2]; h[1] = h[2 * n - 1];
        h[2 * n - 2] = s0; h[2 * n - 1] = s1;
        jit_rank_down(h, n - 1u, 0, order_bi, blocks);
    }
    for (uint32_t i = 0; i < nt; i++) h[2 * i + 1] = order_bi[h[2 * i + 1]];
}

/* The initial fill and forced profiling runs keep their schedule. For a repeat, require
 * enough new work to matter and more than a quarter of dispatches outside the last count
 * (the sample of this CPU's own window, without the other CPU's count in it). */
static inline int jit_heat_needed(const struct jit_cpu *j, uint32_t maxgap)
{
    const uint32_t *s = j->heat_held ? j->heat_frz : j->heat_sample;
    uint32_t unseen = s[0], seen = s[1];
    return !j->heat_gap || maxgap <= 60u || (unseen >= 128u && unseen > seen / 3u);
}

/* boot-heat: one extra count for a zone a count left under a quarter full once the CPU has compiled 128 more blocks
 * and made 128 more links since (linked work: its C dispatch sample never sees it; Platinum's ARM7 counted at frame 2
 * kept 1,732 of 16,384 bytes for the whole game). Measured sparseness only; a refresh arms no other. */
static inline int jit_heat_refresh(const struct jit_cpu *j)
{
    return j->heat_sparse == 1u &&
           j->zone_used + j->zone2_used < (j->zone_end - j->zone_base + j->zone2_end - j->zone2_base) / 4u &&
           j->norder - j->heat_order >= 128u && (uint32_t) j->s.links - j->heat_links >= 128u;
}

/* boot-heat: each CPU's sample covers the 60 frames before its own decision, whatever the other CPU's schedule
 * (before, any tick reset both CPUs' samples: from boot Platinum's ARM7 polled 2 frames before the ARM9, whose
 * decisions then saw 2-frame windows, and a change of the ARM7's schedule changed when the ARM9 counted) */
static inline void jit_heat_window(struct jit_cpu *j, uint32_t f)
{
    j->heat_sample[0] = j->heat_sample[1] = 0;
    j->heat_frz[0] = j->heat_frz[1] = 0;
    j->heat_win = f;
}
/* the frame of this CPU's next tick between counts: its window's opening 60 frames before the decision, then the
 * decision */
static inline uint32_t jit_heat_due_of(const struct jit_cpu *j)
{
    uint32_t a = j->heat_next - 60u;
    return (int32_t) (j->heat_win - a) < 0 ? a : j->heat_next;
}
/* the other CPU's count starts (hold) or ends (release): this CPU's dispatches in between are not part of its
 * sample (a CPU that is counting itself keeps heat_top in the union: nothing to hold) */
static inline void jit_heat_hold(struct jit_cpu *o)
{
    if (!o || o->heat_on) return;
    o->heat_frz[0] = o->heat_sample[0];
    o->heat_frz[1] = o->heat_sample[1];
    o->heat_held = 1;
}
static inline void jit_heat_release(struct jit_cpu *o)
{
    if (!o || o->heat_on || !o->heat_held) return;
    o->heat_sample[0] = o->heat_frz[0];
    o->heat_sample[1] = o->heat_frz[1];
    o->heat_frz[0] = o->heat_frz[1] = 0;
    o->heat_held = 0;
}
/* a CPU between counts at a tick at frame f: 1 = start a count now (heat_sparse 2: the refresh); else its window
 * opens or its decision is deferred by 60 frames */
static inline int jit_heat_poll(struct jit_cpu *j, uint32_t f, uint32_t maxgap)
{
    if ((int32_t) (f - j->heat_next) >= 0) {
        if (jit_heat_needed(j, maxgap)) return 1;
        if (jit_heat_refresh(j)) { j->heat_sparse = 2; return 1; }
        j->heat_next = f + 60u;
        jit_heat_window(j, f);
    } else if ((int32_t) (f - (j->heat_next - 60u)) >= 0 && (int32_t) (j->heat_win - (j->heat_next - 60u)) < 0) {
        jit_heat_window(j, f);
    }
    return 0;
}

/* the stubs' offsets from stub_enter (the copy at an arena's start keeps them) */
extern uint32_t jit_stub_off[JS_COUNT];
#define JIT_REACH (32u << 20)   /* +-32 MB: a B/BL's reach */
extern int jit_log_stores;    /* lockstep with a store log: stores go through C */

/* interp_glue.cpp: the slow accesses of translated code (interp_g_read / interp_g_write with the hot I/O registers
 * served directly) */
uint32_t jit_g_read(interp_cpu_t *st, uint32_t a, int size);
void jit_g_write(interp_cpu_t *st, uint32_t a, int size, uint32_t v);
void jit_g_gxfifo_run(interp_cpu_t *st, const uint32_t *words, uint32_t n);
/* the C paths the stubs call (through st->jit_cfn[]) */
uint32_t jit_c_mem(interp_cpu_t *st, uint32_t addr, uint32_t value, uint32_t kind);
int jit_c_fallback(interp_cpu_t *st, interp_rec_t *rec);
int jit_c_block(interp_cpu_t *st, uint32_t a);
int jit_c_msr(interp_cpu_t *st, uint32_t v);
void jit_ioblk(interp_cpu_t *st, const jit_ioblk_t *d);
uint32_t jit_c_hle_la(interp_cpu_t *st);   /* stage 5: stub_hleret's lookaside miss (the target's body or 0) */
/* the assembler slice driver's C parts (jit_stubs.S stub_run) */
void jit_drv_slice_c(interp_cpu_t *st, uint32_t c);
void jit_drv_after_c(interp_cpu_t *st, uint32_t reason);
/* jit_emit.c: the block's records [0, count) into o; returns the words emitted (o->fail set when out of room) */
uint32_t jit_emit_block(interp_cpu_t *st, const interp_blk_t *b, uint32_t count, jit_out_t *o);
/* Thunk emitters synchronize words written to w (JIT_THK_WORDS at most) and return their count,
 * or 0 if the thunk cannot be encoded. */
uint32_t jit_emit_thunk(interp_cpu_t *st, uint32_t at, uint32_t *w, uint32_t addr, int32_t pend1, uint32_t fn, int cls,
                        uint32_t generic, int inl, int data);
/* a code-page store thunk (stub7_cw*, stub7_cwblk) or an I/O run's (stub_ioblk): r2 = pend - 1, r3 = the TLB entry or
 * the run's jit_ioblk_t, then the shared stub */
uint32_t jit_emit_cwthunk(interp_cpu_t *st, uint32_t at, uint32_t *w, uint32_t entry, int32_t pend1, int stub);
int jit_tlb_in_wram7(interp_cpu_t *st, uint32_t i, uint32_t e);
/* interp_glue.cpp: the register function a thunk may call for (a, size, store) or 0, and whether it stays valid */
uint32_t jit_io_thunk(interp_cpu_t *st, uint32_t a, int size, int store, int *cls);
int jit_gxq_seen(interp_cpu_t *st);
uint32_t jit_io_operands(interp_cpu_t *st, uint32_t a, uint32_t words, uint32_t *due);   /* cpu4: 0 or the run's host address */
int jit_io_inline(interp_cpu_t *st, uint32_t a, int size, int store);   /* (jit.h JIO_*) */
uint32_t jit_io_family(interp_cpu_t *st, uint32_t a, int size, int store, uint32_t *base, uint32_t *lo, uint32_t *n,
                       uint32_t *amask, int *cls, const uint16_t **runs);
/* stage 5 step 2: a family thunk: [base + lo, base + lo + n), aligned by amask, the address into st->jit_arg, then fn
 * through stub_io (cls 0) / stub_io_x; runs (review-jit5-hw finding 2): 0 = every access of the range is the family's,
 * else {start, bytes} pairs from lo, ascending, ended by {0, 0}: addresses outside them take the miss path */
/* Return a checked host span to the generated register transfer. direct == 0 builds the IE/IF read thunk.
 * A math-operand store also sets the byte at due. */
uint32_t jit_emit_io_span(interp_cpu_t *st, uint32_t at, uint32_t *w, int32_t pend1, uint32_t generic,
                          uint32_t addr, uint32_t direct, uint32_t due);
uint32_t jit_emit_fthunk(interp_cpu_t *st, uint32_t at, uint32_t *w, uint32_t base, uint32_t lo, uint32_t n,
                         uint32_t amask, const uint16_t *runs, int32_t pend1, uint32_t fn, int cls, uint32_t generic, int data);
int jit_io_thunk_ok(interp_cpu_t *st, uint32_t a);
/* sdk-leaf (jit_tpl.c): the template of the NitroSDK routine that block b starts, copied into it; whether the direct I/O
 * path may still serve what the listed blocks reach (jit_epoch). JIT_TPL_*: the emitter's test of a first word, 1 in 6 of
 * them pass (suite jit_tpl checks that the table's do) */
int jit_tpl_emit(interp_cpu_t *st, interp_blk_t *b, uint32_t count, jit_out_t *o);
int jit_tpl_io_ok(interp_cpu_t *st, uint32_t a);
void jit_sdk_fns(uint32_t *w_ime, uint32_t *w_ie, uint32_t *w_if);   /* interp_glue.cpp jit_tk_w_ime / ie / if */
int jit_tpl_test(const uint32_t *body, uint32_t n);                   /* tests: which template a body starts with, -1 = none */
#define JIT_TPL_MUL  0x80D1AFD7u
#define JIT_TPL_HASH 0x62000911u
extern uint32_t jit_thunk_prof;   /* JITPROF=1 builds: the counter the next thunk increments */
/* the cycles a record adds to the block's static sum (the rest is subtracted by its own code) */
uint32_t jit_static_cycles(const interp_cpu_t *st, const interp_rec_t *x, int native);
uint32_t jit_rec_cycles(const interp_cpu_t *st, const interp_rec_t *x);   /* a record's cycles when it executes (ARM7 multiplies: without m) */
int jit_rec_native(const interp_cpu_t *st, const interp_blk_t *b, uint32_t i);
int jit_sys_handles(const interp_cpu_t *st, const interp_rec_t *x);   /* jit.c: a C case of the JIT runs it */
/* 1 = a B/BL at from can reach to (review-jit-hw finding 2: every encoding is checked; within one arena it always
 * can, as arenas are at most a few MB) */
static inline int jit_b_reach(uint32_t from, uint32_t to)
{
    int32_t d = (int32_t) (to - (from + 8));
    return !(d & 3) && d >= -(int32_t) JIT_REACH && d < (int32_t) JIT_REACH;
}
static inline uint32_t jit_enc_b(uint32_t cond, int link, uint32_t from, uint32_t to)
{
    return (cond << 28) | (link ? 0x0B000000u : 0x0A000000u) | ((((to - (from + 8)) >> 2)) & 0x00FFFFFFu);
}

/* jit_stubs.S (the original in .text: never run; jit_attach copies it into each arena) */
#if JIT_NATIVE
uint32_t stub_enter(interp_cpu_t *st, uint32_t code, int32_t budget);
extern const uint32_t jit_stubs_bytes;
extern const uint32_t stub9_ld32_load;   /* instruction targeted by the cache self-test */
void stub_ret0(void);                     /* stub_enter's return for a block that runs bx lr (the self-test's block) */
extern void stub_hit(void), stub_exit_direct(void), stub_inval_c(void), stub_inval_u(void), stub_fallback(void),
            stub_slow_exit(void), stub_ind_arm(void), stub_ind_thumb(void), stub_ind_miss(void), stub_mul7(void),
            stub_ind_arm_nc(void), stub_ind_thumb_nc(void), stub_ind_empty(void), stub_run(void), stub_msrc(void),
            stub_io(void), stub_io_x(void), stub7_cw32(void), stub7_cw16(void), stub7_cw8(void),
            stub_msrcf(void), stub7_cwblk(void), stub_ioblk(void), stub_mrs_spsr(void), stub_msr_spsr(void),
            stub_ind_arm_f(void), stub_ind_thumb_f(void), stub_ind_arm_f0(void);
#define JIT_MEM_STUBS(X) X(ld32) X(ld16) X(ld8) X(lds16) X(lds8) X(st32) X(st16) X(st8)
#define JIT_DECL9(n) extern void stub9_##n(void);
#define JIT_DECL7(n) extern void stub7_##n(void);
JIT_MEM_STUBS(JIT_DECL9) JIT_MEM_STUBS(JIT_DECL7)
extern void stub_log_st32(void), stub_log_st16(void), stub_log_st8(void);
extern void stub9_blkr(void), stub9_blkw(void), stub7_blkr(void), stub7_blkw(void), stub_blk_slow(void);
extern void stub9_blkru(void), stub9_blkwu(void), stub7_blkru(void), stub7_blkwu(void), stub_eret(void);
#define JIT_REGS(X) X(4) X(5) X(6) X(7) X(8) X(9) X(10)
#define JIT_DECLREG(r) extern void stub9_ld32_##r(void), stub9_ld16_##r(void), stub9_ld8_##r(void), stub9_st32_##r(void);
JIT_REGS(JIT_DECLREG)
#undef JIT_DECLREG
extern void stub9_ldret(void);
extern void stub9_spia(void), stub9_spdb(void);
extern void stub_hleret(void);
#endif
#ifdef JIT_MEMSIM   /* MEMSIM=1 (PC): jit_emit.c, the sizing of guard groups */
void jit_memsim_enter(interp_cpu_t *st, const interp_blk_t *b, uint32_t count);
void jit_memsim_rec(interp_cpu_t *st, const interp_blk_t *b, const interp_rec_t *x);
void jit_memsim_after(const interp_cpu_t *st);
void jit_memsim_frame(uint32_t n);
#endif
#endif
