/* M3a block interpreter: executes the analyzer's blocks (analyze.h) as pre-decoded records, for the ARM9 (ARMv5TE)
 * and the ARM7 (ARMv4T), Thumb through thumb_to_arm. Stepped by copies of NooDS's run loops with NooDS's cycle costs
 * (interp_glue.cpp), so frame hashes are those of NooDS's interpreter; it can stop after any instruction and resume
 * mid-block. Decoding follows NooDS's own tables (noods_tables.h), so every word does what NooDS's handler does,
 * quirks included (DEVNOTES "CPU track").
 *
 * Guest state (interp_cpu_t): a flat register file r[0..15] holding the registers of the current mode; the banked copies
 * of the other modes sit in NooDS's layout (usr/fiq/svc/abt/irq/und arrays) and are swapped on a mode change, so a
 * JIT can address every live register at a fixed offset from one base. CPSR is one word (NZCV in bits 31-28, Q 27).
 * Between instructions next_pc is the address of the next instruction (NooDS keeps PC+4/+2 there: its pipeline). */
#ifndef NDS4_INTERP_H
#define NDS4_INTERP_H
#include <stddef.h>
#include <stdint.h>
#include "analyze.h"
#include "../jit/jit_config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct interp_rec {
    uint16_t op;       /* dispatched handler (a prefix handler for conditional / PC-reading records) */
    uint16_t op2;      /* the handler a prefix continues to */
    uint8_t  cyc;      /* NooDS cycles of the normal path (CPU cycles; the ARM7's are doubled when charged) */
    uint8_t  cond;     /* 0-13, 14 = always */
    uint8_t  flags;    /* IPF_* */
    uint8_t  sub;      /* handler detail: shift type, carry rule, ALU op, block mode */
    uint8_t  rd, rn, rm, rs;   /* register indices; 15 = PC as read (pcv), 16 = pcv + 4; rs doubles as shift amount */
    uint32_t imm;      /* immediate, offset, target or register list */
    uint32_t pc;       /* address of the instruction (END records: the fall-through address) */
    uint32_t word;     /* the ARM word decoded (Thumb: re-encoded) */
    struct interp_blk *link;   /* direct branches and END: the target block last found (checked before use) */
    uint16_t hw;       /* Thumb halfword */
    uint8_t  kind;     /* AK_* (statistics) */
    uint8_t  thumb;
#ifdef IP_STATS
    uint16_t regs;     /* registers read or written (analyzer masks; statistics builds only) */
#endif
} interp_rec_t;

#if UINTPTR_MAX == 0xFFFFFFFFu && !defined(IP_STATS)
_Static_assert(sizeof(interp_rec_t) == 32, "a record is one 32-byte D-cache line on the ARM build");
#endif
#define IPF_PC     1   /* reads the PC: the prefix loads r[15] = pcv, r[16] = pcv + 4 */
#define IPF_NEG    2   /* offset subtracted */
#define IPF_THUMB  4
#define IPF_ALIGN  8   /* Thumb PC-relative: r15 reads Align(pc + 4, 4) */
#define IPF_LIT    16  /* cpu4: a folded pc-relative literal load, executed as mov rd, #imm (slice mode only; interp.c
                        * interp_fold_literals). The record keeps the load's cycles, pc and word */
/* r15 as the instruction reads it: ARM pc + 8, Thumb pc + 4 (aligned for LDR/ADD PC-relative) */
static inline uint32_t interp_pcv(const struct interp_rec *x)
{
    return !x->thumb ? x->pc + 8 : (x->flags & IPF_ALIGN) ? (x->pc + 4) & ~3u : x->pc + 4;
}

typedef struct interp_blk {
    uint32_t key;              /* pc | thumb */
    uint32_t pc;
    const uint8_t *host;       /* host address of the first instruction (validates the mapping) */
    interp_rec_t *rec;             /* count records + an END record */
    uint16_t count;
    uint8_t  valid;
    uint8_t  thumb;
    uint16_t page[2];          /* host pages (Memory object, 4 KB) the code lies in; page[1] = page[0] if one */
    uint32_t pnext[2];         /* next block index + 1 in each page's list */
    uint32_t epoch;            /* map epoch at which host was last checked */
    struct interp_blk *hnext;  /* hash chain */
    uint16_t lit_off, lit_len; /* cpu4: the folded literals' bytes, host + lit_off .. + lit_len (0 = none): part of what
                                * the block was decoded from, watched and checked like its code. (They took the place of
                                * `bytes`, now interp_blk_bytes(), and of the analyzer's end / idle, which nothing read:
                                * the stubs need sizeof == 44, jit_offsets.c) */
} interp_blk_t;
/* guest code bytes of a block */
static inline uint32_t interp_blk_bytes(const interp_blk_t *b) { return (uint32_t) b->count << (b->thumb ? 1 : 2); }

/* statistics (the M3 report); counted only with IP_STATS (PC build), except insns/blocks/invalidations */
typedef struct interp_stats {
    uint64_t insns;            /* guest instructions executed (always counted) */
    uint64_t blocks_entered, links_followed, cycles_run, batches;
    uint64_t blocks_decoded, records_decoded, invalidated_blocks, invalidations, flushes, snapshots, uncached;
    uint64_t kind[AK_COUNT];
    uint64_t cond_failed;
    uint64_t reg_uses[2][16];  /* [thumb][reg]: execution-weighted reads + writes */
    uint64_t block_len[AN_MAX_INSNS + 1];
    uint64_t loads, stores, mem_region[2][17];   /* [store][addr >> 24 clamped to 15; 16 = DTCM] */
    uint64_t indirect, direct_branches;
    uint64_t thumb_insns;
    uint64_t tlb_fills, tlb_clears, tlb_code_scans, slow_reads, slow_writes;
} interp_stats_t;

#if !defined(__arm__) || defined(IP_STATS)
#define IP_COUNT_INSNS 1
#endif
#ifdef __arm__
#define IP_HASH   32768u
#else
#define IP_HASH   16384u   /* PC: halved to keep fe_sound's 20000 KB open in reach after the TLB (DEVNOTES "CPU track:
                            * M3b"); on ARM 16384 cost Platinum 185K instructions a frame in interp_find_slow */
#endif

/* M3b software TLB (DESIGN 2.1 "Memory stub", 2.2): one entry per 16 KB guest page, (host - guest) | flags, filled
 * lazily from NooDS's maps by the slow path (interp_glue.cpp tlb_fill). A page is fast only when its four 4 KB
 * blocks map one contiguous host range that read<T>/write<T> would use directly (no fallback, no side effects);
 * write-fast also needs the host range inside a region whose code is tracked and no decoded code in it, so the
 * self-modifying-code check stays out of the store fast path. ARM9: 2^18 entries (the whole 32-bit space);
 * ARM7: 2^14 entries (below 0x10000000; above, the access is slow as on NooDS's maps). */
typedef uint32_t interp_tlbe_t;
#if UINTPTR_MAX > 0xFFFFFFFFu
/* 64-bit host (the PC build): an entry holds (host - membase - guest) | flags and the fast path adds membase back, so
 * the tables stay 4 bytes an entry; only hosts inside the Memory object are fast there. The ARM build adds nothing. */
#define IP_TLB_REL 1
#define INTERP_TLB_BASE(st) ((uintptr_t) (st)->membase)
#else
#define INTERP_TLB_BASE(st) ((uintptr_t) 0)
#endif
#define TLB_RSLOW    1u    /* bit0: loads take the slow path */
#define TLB_WSLOW    2u    /* bit1: stores take the slow path (I/O, read-only, code) */
#define TLB_NOBYTE   4u    /* bit2: ignore byte stores (ARM9 VRAM; M3b', unused: NooDS stores them) */
#define TLB_UNFILLED 3u    /* not filled yet: the next slow access fills it */
#define TLB_SLOW     7u    /* filled, both ways slow, no host range */
/* IP_DTCM_INLINE: the ARM9 load/store fast path tries the DTCM window (dtcm_*) before the TLB. Measured in the
 * interpreter (docs/BENCH.md M3b, DEVNOTES "CPU track: M3b"): off; the window is kept for the JIT and the tlb suite. */
#define TLB9_ENTRIES (1u << 18)
#define TLB7_ENTRIES (1u << 14)

#define INTERP_CPU_FIELDS \
    /* hot: register file and run state first */ \
    uint32_t r[17];            /* r0-r15 current mode; r[15]/r[16] are scratch for PC reads inside an instruction */ \
    uint32_t cpsr; \
    uint32_t next_pc;          /* the next instruction (between batches and before slow calls) */ \
    const interp_rec_t *resume;    /* next record to run; NULL = look up next_pc */ \
    uint32_t c;                /* cycle count after the last batch (NooDS global units) */ \
    uint32_t insns;            /* guest instructions executed (wraps; folded into st.insns by interp_fold); counted only \
                                * where IP_COUNT_INSNS is set (the PC build, STATS builds): on ARM the per-instruction \
                                * add cost a register the merged driver needs (M3c-1) */ \
    uint8_t *const *rmap;      /* NooDS read map used for fetch and data (ARM9: readMap9A, ARM7: readMap7) */ \
    uint8_t *const *wmap;      /* NooDS write map (ARM9: writeMap9A, ARM7: writeMap7) */ \
    uint8_t *codepages;        /* per host page of the Memory object: bit0 ARM9 code, bit1 ARM7 code, bit2 a cached display list (Gpu3D::dlWatch, blk_on_code_write) */ \
    const uint8_t *membase; \
    uint32_t mempages; \
    interp_tlbe_t *tlb;        /* [tlb_n] M3b TLB */ \
    uint32_t tlb_n; \
    /* DTCM window (ARM9; the JIT's inline check before the TLB, DESIGN 2.1): an access at a with \
     * (a - dtcm_base) < dtcm_rlen (loads) / dtcm_wlen (stores) is dtcm_host[(a - dtcm_base) & 0x3FFF]; 0 = off \
     * (ITCM over it, TCM disabled, the maps disagree, or code in the DTCM for stores) */ \
    uint32_t dtcm_base, dtcm_rlen, dtcm_wlen; \
    uint8_t *dtcm_host; \
    uint32_t *gcycles;         /* &Core::globalCycles */ \
    uint32_t *noods_cpsr;      /* Interpreter::cpsr, kept current for NooDS's devices (I and T bits) */ \
    void *core;                /* Core * */ \
    void *noods;               /* Interpreter * */ \
    struct interp_ctx *ctx; \
    const uint8_t *dtcm_lo, *dtcm_hi;   /* statistics: host range of the data TCM */ \
    int arm7; \
    uint8_t refetch;           /* next entry looks next_pc up again (invalidation, map change, exception) */ \
    uint8_t snap_n;            /* NooDS pipeline words to run before fetching from memory again (0 or 2) */ \
    uint8_t bank;              /* mode whose r8-r14 are in r[] (the last valid mode, as NooDS swapRegisters) */ \
    uint8_t jumped;            /* set by exception entry / HLE IRQ return from C: next_pc holds the target */ \
    uint8_t shorten;           /* M3c-2: a store that ends the slice (IPC, WRAMCNT, HALTCNT: interp_store_ends_slice; \
                                * IE/IF/IME too until M4 stage 4), a halt, a CP15 write other than c7's */ \
    uint8_t hit;               /* M3c-2: the batch ended at a check point at or past the deadline or the next event */ \
    uint32_t dl;               /* M3c-2: the slice deadline the check points (OP_S_*) compare with */ \
    const uint32_t *ev;        /* = ctx->ev: the next event's time, read live at the check points */ \
    /* stage 2 fix-up: the dispatch table of this CPU's handler body (set by interp_drive at every call) and the \
     * condition table (bit NZCV set = the condition passes; copied at init), read from this hot line instead of \
     * literal pools beside every handler (DEVNOTES "CPU track: stage 2 fix-up") */ \
    const void *const *tab; \
    uint16_t cond_tab[16]; \
    /* ---- M4 JIT begin (src/core/jit; the stubs reach these from r11 = this struct, offsets generated by \
     * src/core/jit/jit_offsets.c) ---- */ \
    struct jit_cpu *jit;       /* NULL = no JIT attached to this CPU */ \
    uint32_t jit_lim;          /* L: the time the budget was derived from, min(dl, *ev) */ \
    int32_t  jit_budget;       /* r12 at exits and around C calls: L - 1 - c (+ the block's pending cycles) */ \
    uint32_t jit_site;         /* return address of the stub call being served, or the exit site */ \
    uint32_t jit_arg;          /* exit argument: a guest pc | T, or an indirect target */ \
    uint32_t jit_hflags;       /* host CPSR kept across a slow call (cpu-stubs P4: in the miss walk, NZCVQ | the probe's class \
                                * in bits 8-9, which msr cpsr_f ignores) */ \
    uint32_t jit_tail;         /* guest register that takes r0 when a slow path leaves the block (16 = none) */ \
    uint32_t jit_entered;      /* lockstep: pc | T of the block the dispatcher entered last */ \
    uint32_t jit_resume;       /* the body the last slice stopped in front of (a hit), 0 = none */ \
    uint32_t jit_eseen;        /* the map epoch the JIT last checked its blocks at */ \
    const uint32_t *jit_epochp;    /* = epoch (that field is beyond ldr reach of the stubs) */ \
    uint32_t *jit_gp, *jit_cycp;   /* the slice driver's ctx->g and ctx->cyc[arm7] */ \
    uint32_t jit_quantum, jit_slg; /* the driver's ctx->quantum and slice start (cpu[0]) */ \
    struct interp_cpu *jit_other;  /* the other CPU */ \
    uint32_t jit_nhit, jit_nenter; /* the assembler driver's hits and entries */ \
    uint32_t *jit_evn; \
    void **jit_evdata; \
    const void *jit_tasks; \
    uint8_t *jit_runp; \
    uint8_t *jit_modep;        /* &Core::runMode: in-place mode switch inside stub_run across UPDATE_RUN */ \
    uint8_t *jit_exitp;        /* &Core::drvExit (0 = disabled): 1 on endFrame/stop/GBA/DSi -> exit stub_run */ \
    uint32_t jit_cfn[11]; \
    const uint32_t *jit_hlewait; \
    uint32_t jit_irqv, jit_irqc; \
    uint32_t jit_nhle, jit_nirq; \
    uint32_t jit_iobuf[2]; \
    uint32_t jit_nslow[2]; \
    uint32_t jit_ndirect; \
    uint8_t jit_lafast; \
    uint8_t jit_irqok; \
    uint8_t memo_rec;          /* dec05 memo (irq_memo.h): this CPU's interrupt response is being recorded (ARM9 only) */ \
    uint8_t jit_pad2[1]; \
    struct interp_blk *jit_blocks; \
    uint32_t jit_nlafast; \
    uint32_t memo_ev;          /* dec05 memo (irq_memo.h): scheduler events dispatched, the SPU's sample event apart: cpu[0]'s, counted by every dispatcher (jit_stubs.S .Ltasks, interp_glue.cpp run_tasks) */ \
    uint8_t jit_iod, jit_pad[3]; \
    const uint8_t *jit_cwbase; \
    uint32_t jit_cwp0; \
    const uint8_t *jit_imep; \
    const uint32_t *jit_iep; \
    uint32_t *jit_gxq;         /* geom-lazy: the ARM9's GXFIFO word stage, the next free word (bit 8 set: open with room; \
                                * gpu_3d.cpp gxqClose; jit_emit.c JIO_W_GXQ) */ \
    uint8_t jit_cw[256]; \
    uint32_t snap_word[2], snap_pc[2]; \
    /* banked registers in NooDS's layout (moved onto the hot SRAM page before jit_la) */ \
    uint32_t usr[16], fiq[7], svc[2], abt[2], irq[2], und[2]; \
    uint32_t spsr_fiq, spsr_svc, spsr_abt, spsr_irq, spsr_und; \
    uint32_t jit_nchain, jit_ntask;   /* dec05 irq: interrupts entered in place at an HLE return (interp_g_irq_fast, hleret 1) and \
                                       * at their event without the task's function (hleret 0); beside spsr_irq */ \
    uint32_t *jit_la2;         /* cpu-stubs P4: the second-level lookaside (JIT_LA2_N pairs; jit.c jit_la2_slot), 0 = none */ \
    uint32_t jit_nla2;         /* cpu-stubs P4: lookaside misses the second level served in assembler (part of jit_nlafast) */ \
    uint32_t jit_la0[2 * JIT_LA0_N] __attribute__((aligned(32))); /* ARM9 fused ARM probe, {key, checked entry} */ \
    /* Indirect branch lookaside, Thumb sets then ARM sets. */ \
    uint32_t jit_la[4 * JIT_LA_TOT] __attribute__((aligned(32))); \
    /* ---- M4 JIT end ---- */ \
    /* block cache */ \
    interp_blk_t *htab[IP_HASH]; \
    interp_blk_t *blocks; \
    uint32_t nblocks, maxblocks; \
    interp_rec_t *recs;        /* 32-byte aligned: one record is one D-cache line (recs_raw: the allocation) */ \
    void *recs_raw; \
    uint32_t nrecs, maxrecs; \
    uint32_t *page_head;       /* [mempages] block index + 1 */ \
    uint32_t (*gmask)[4];      /* [mempages] 32-byte granules of the page holding this CPU's valid blocks */ \
    uint32_t *epoch;           /* &ctx->epoch: bumped by every memory map update */ \
    interp_rec_t tmp[4];           /* uncached / snapshot records (up to 2 + END) */ \
    interp_stats_t st;

struct interp_cpu_unpadded { INTERP_CPU_FIELDS } __attribute__((aligned(32)));

typedef struct interp_cpu {
    INTERP_CPU_FIELDS
    uint8_t pad_4k_[4096u - (sizeof(struct interp_cpu_unpadded) & 4095u)];
} __attribute__((aligned(32))) interp_cpu_t;
#ifdef __cplusplus
static_assert(sizeof(interp_cpu_t) % 4096u == 0, "cpu[1] keeps 4 KB page alignment");
#else
_Static_assert(sizeof(interp_cpu_t) % 4096u == 0, "cpu[1] keeps 4 KB page alignment");
#endif

typedef struct interp_ctx {
    interp_cpu_t cpu[2];
    void *raw;                 /* the allocation (blk_attach aligns the context to 32 bytes) */
    uint8_t *codepages;
    uint32_t mempages;
    int map_depth;
    uint32_t epoch;
    uint32_t map_old_host[2][2];
    uint32_t map_old_word[2][2];
    uint32_t map_old_pc[2];
    uint32_t map_old_thumb[2];
    int lockstep_log;          /* lockstep: record CPU stores */
    /* M3c-1 driver (interp_drive): Core::globalCycles, the two Interpreter::cycles, EventQueue::headCycles */
    uint32_t *g, *cyc[2];
    const uint32_t *ev;
    int phase, single;         /* what the driver does after the batch; the CPU of a single-CPU run */
    int slices;                /* M3c-2: 1 = block slices (DraStic-style interleave), 0 = NooDS's exact interleave */
    uint32_t quantum;          /* slice length in ARM9 cycles while both CPUs are awake */
    uint32_t sl_g;             /* globalCycles at the slice's start (the ARM9's slow paths move *g) */
    int jit;                   /* M4: 1 = the JIT runs the slices (src/core/jit; needs slices) */
    uint16_t vram_fill[32];    /* v2d3: ARM9 VRAM TLB entries filled since blk_vram_guard last ran (interp_glue.cpp) */
    uint32_t vram_nfill;       /* how many (> 32: the whole range) */
} interp_ctx_t;

/* ---- interp.c ---- */
/* All the interpreter's heap goes through these (checked at attach, never per frame). A test build may install a
 * hook that fails chosen allocations (tests/suites/blk_alloc). */
void *interp_calloc(size_t n, size_t size);
void interp_free(void *p);
extern void *(*interp_calloc_hook)(size_t n, size_t size);
extern void (*interp_free_hook)(void *p);
#define INTERP_TASK_ARM9_IRQ 17     /* dec05 irq: NooDS's ARM9_INTERRUPT (ARM7_INTERRUPT follows it) for the assembler dispatcher (interp_glue.cpp asserts it) */
#define INTERP_TLB_ENTRIES(arm7) ((arm7) ? TLB7_ENTRIES : TLB9_ENTRIES)
#define INTERP_TASK_SPU_SAMPLE 19   /* dec05 memo: NooDS's NDS_SPU_SAMPLE for the assembler dispatcher (interp_glue.cpp asserts it) */
#define INTERP_CPU_BYTES(arm7, maxblocks, maxrecs, mempages) \
    ((size_t) (maxblocks) * sizeof(interp_blk_t) + (size_t) ((maxrecs) + 1) * sizeof(interp_rec_t) + \
     (size_t) (mempages) * (sizeof(uint32_t) + 4 * sizeof(uint32_t)) + \
     (size_t) INTERP_TLB_ENTRIES(arm7) * sizeof(interp_tlbe_t))
/* 0 ok; -1 when an allocation failed (nothing stays allocated) */
int interp_init_cpu(interp_cpu_t *st, int arm7, uint32_t maxblocks, uint32_t maxrecs, uint32_t mempages);
void interp_free_cpu(interp_cpu_t *st);
/* run instructions from time t while the next start time is below lim (at least one instruction). Returns the start
 * time of the last instruction executed; st->c is the time after it. */
uint32_t interp_run9(interp_cpu_t *st, uint32_t t, uint32_t lim);
uint32_t interp_run7(interp_cpu_t *st, uint32_t t, uint32_t lim);
void interp_run_nds_c(interp_ctx_t *x);                     /* NooDS runCoreNds / runCoreSingle on the block state */
void interp_run_single_c(interp_ctx_t *x, int arm7);
void interp_flush(interp_cpu_t *st);                       /* drop every block of this CPU */
static inline void interp_fold(interp_cpu_t *st) { st->st.insns += st->insns; st->insns = 0; }
void interp_invalidate_all(interp_ctx_t *ctx);              /* both CPUs (state load) */
void interp_cw_all(interp_ctx_t *ctx);                      /* stage 3: the ARM7 WRAM code map recomputed (jit_cw) */
/* a store of size bytes at host address h into a page holding code (value = the new bytes, little-endian) */
void interp_code_write(interp_ctx_t *ctx, uint8_t *h, int size, uint32_t value);
void interp_set_cpsr(interp_cpu_t *st, uint32_t value, int save);   /* NooDS Interpreter::setCpsr */
/* M4 stage 3, step 6 (slice mode only; reviewed and approved): an MCR of the CP15 c7 group other than wait for
 * interrupt (c7,c0,4 and c7,c8,2: Cp15::write halts the ARM9) does not end the slice. Cp15::write does nothing for them
 * (cp15.cpp:111-113, its default case: clean, invalidate, drain the write buffer, prefetch), so the slice ended only
 * out of caution; MKDS runs about 985 of them a frame (cache maintenance around its DMA). Exact mode never reads
 * shorten. */
static inline int interp_mcr_keeps_slice(uint32_t w)
{
    uint32_t cn = (w >> 16) & 15, cm = w & 15, cp = (w >> 5) & 7;
    return cn == 7 && !(cm == 0 && cp == 4) && !(cm == 8 && cp == 2);
}
/* M3c-2, slice mode only: the stores that end the slice (interp_glue.cpp interp_g_write and the JIT's direct path
 * jit_g_write_i, one rule): what the other CPU must see before this one goes on, IPCSYNC / IPCFIFOCNT / IPCFIFOSEND
 * (0x4000180-0x400018B), the map (the VRAMCNT/WRAMCNT word 0x4000244) and POSTFLG/HALTCNT (0x4000300). M4 stage 4 step
 * 1 (reviewed and approved): IME, IE and IF (0x4000208-0x4000217) no longer end it. Their handlers only
 * schedule the interrupt they enable (Interpreter::writeIme / writeIe: ARM9_INTERRUPT + arm7 at +1 / +2 from
 * Core::globalCycles, which the slow path's SYNC_OUT wrote) or clear request bits (writeIrf); the budget re-derived
 * after the slow access (L = min(dl, *ev)) ends the slice at the next check point, where the event then runs. So an
 * interrupt is now taken at the next check point instead of right after the store. Exact mode never reads shorten. */
static inline int interp_store_ends_slice(uint32_t a)
{
    uint32_t w = a & ~3u;
    return (w >= 0x4000180u && w < 0x400018Cu) || w == 0x4000244u || w == 0x4000300u;
}
uint32_t *interp_spsr(interp_cpu_t *st);                    /* current SPSR or NULL (usr/sys) */
void interp_save_bank(interp_cpu_t *st);                    /* r[8..14] into the bank storage of st->bank */
void interp_load_bank(interp_cpu_t *st, uint32_t mode);     /* r[8..14] from mode's bank; st->bank = mode */
int  interp_valid_mode(uint32_t mode);
const uint8_t *interp_host(const interp_cpu_t *st, uint32_t addr);   /* fetch host pointer (NooDS pcMap) or NULL */
/* cpu4, literal folding (slice mode): a pc-relative word load whose literal lies in the block's own linear mapping and
 * on a page the block is listed in is decoded as a constant; nds_cpu_litfold 0 turns the rule off (both the slice
 * interpreter and the JIT follow the records). interp_blk_lits_ok: the literals still map where they were read. */
extern int nds_cpu_litfold; int interp_scan_block(an_block_t *b, an_rec_t *buf, uint32_t pc, int thumb, int arm9, an_fetch_fn fetch, void *ctx);   /* (scan_join.c; on this line: the inline functions below keep the line numbers their profile knows) */
const uint8_t *interp_g_rhost(interp_cpu_t *st, uint32_t addr);       /* glue: the data map's host pointer or NULL (no fill, no side effect) */
int interp_blk_lits_ok(interp_cpu_t *st, const interp_blk_t *b);
void interp_exception(interp_cpu_t *st, uint32_t vector, uint32_t lr);   /* NooDS exception() without HLE */
void interp_hle_irq(interp_cpu_t *st);                      /* NooDS handleHleIrq */
void interp_map_begin(interp_ctx_t *ctx);                   /* hooks around Memory::updateMap9/7 (nesting counted) */
void interp_map_end(interp_ctx_t *ctx);
void interp_tlb_clear(interp_cpu_t *st, uint32_t start, uint32_t end);   /* entries of [start, end) unfilled; end <= start
                                                                          * wraps (to the top of the address space) */
void interp_tlb_clear_all(interp_ctx_t *ctx);
int  interp_decode_one(interp_cpu_t *st, interp_rec_t *x, uint32_t word, uint32_t pc, int thumb);   /* for tests */
/* M4 JIT (src/core/jit): the valid block for pc in the current mapping, decoded if need be (NULL: uncached code) */
interp_blk_t *interp_jit_find(interp_cpu_t *st, uint32_t pc, uint32_t thumb);
interp_blk_t *interp_jit_peek(interp_cpu_t *st, uint32_t pc, uint32_t thumb);   /* the same if it is the hash head, else NULL */
uint32_t interp_jit_alu(const interp_rec_t *x, const uint32_t *R, uint32_t *cpsr);   /* interp_alu_generic (Rd = PC forms) */

/* ---- interp_glue.cpp (C++ side, NooDS) ---- */
uint32_t interp_g_read(interp_cpu_t *st, uint32_t addr, int size);    /* slow loads and stores: Memory::read/write */
int      interp_g_write(interp_cpu_t *st, uint32_t addr, int size, uint32_t value);
uint32_t interp_g_fetch(interp_cpu_t *st, uint32_t addr, int size);   /* uncached code fetch (Memory::read) */
/* M4 stage 3: a word of the HLE IRQ frame (interp_hle_irq's push, interp_g_finish_hle_irq's pop, the vector): through
 * the TLB when the page's entry is filled and fast that way, which is what interp_g_read / interp_g_write would do there
 * (Memory::read/write of a mapped page: the bytes; a write-fast page holds no code; the stores under the store log keep
 * the slow path, which logs them), else the slow path, which also fills the entry. Platinum: 13 a guest IRQ, 189 IRQs a
 * frame. */
/* dec05 memo (irq_memo.h): while an interrupt response of the ARM9 is recorded (st->memo_rec), every data access of
 * the interpreter's ARM9 body (interp_run.h MPROBE) and of the HLE IRQ frame (below) is reported, after a load and
 * before a store, with the value loaded or to be stored. Not called otherwise. */
void memo_access(interp_cpu_t *st, uint32_t a, int size, uint32_t v, int write);
static inline uint32_t interp_hle_r32_(interp_cpu_t *st, uint32_t a)
{
    uint32_t i = a >> 14;
    interp_tlbe_t e = i < st->tlb_n ? st->tlb[i] : (interp_tlbe_t) TLB_SLOW;
    if (!(e & TLB_RSLOW) && !(a & 3)) return *(const uint32_t *) (const void *) (INTERP_TLB_BASE(st) + (uint32_t) ((e & ~7u) + a));
    return interp_g_read(st, a, 4);
}
static inline uint32_t interp_hle_r32(interp_cpu_t *st, uint32_t a)
{
    uint32_t v = interp_hle_r32_(st, a);
    if (__builtin_expect(st->memo_rec, 0)) memo_access(st, a, 4, v, 0);
    return v;
}
static inline void interp_hle_w32(interp_cpu_t *st, uint32_t a, uint32_t v)
{
    if (__builtin_expect(st->memo_rec, 0)) memo_access(st, a, 4, v, 1);
    uint32_t i = a >> 14;
    interp_tlbe_t e = i < st->tlb_n ? st->tlb[i] : (interp_tlbe_t) TLB_SLOW;
    if (!(e & TLB_WSLOW) && !(a & 3) && !st->ctx->lockstep_log) { *(uint32_t *) (void *) (INTERP_TLB_BASE(st) + (uint32_t) ((e & ~7u) + a)) = v; return; }
    interp_g_write(st, a, 4, v);
}
/* M4 stage 3: the host byte of the ARM9's address a >= MAP_BYTES as Memory::readHigh9 reads it (the BIOS at
 * 0xFFFF0000-0xFFFF7FFF, a TCM mapped up there), or NULL */
const uint8_t *interp_g_high9(const interp_cpu_t *st, uint32_t a);
uint32_t interp_g_cp15_read(interp_cpu_t *st, uint32_t word);
void     interp_g_cp15_write(interp_cpu_t *st, uint32_t word, uint32_t value);
int      interp_g_swi(interp_cpu_t *st, uint32_t pc, int thumb);        /* NooDS swi/swiT: HLE or exception; cycles */
int      interp_g_finish_hle_irq(interp_cpu_t *st);                     /* NooDS finishHleIrq (0xFF000000); 0 = not HLE */
int      interp_g_dldi(interp_cpu_t *st, uint32_t word);                /* NooDS handleReserved DLDI path; -1 = not DLDI */
void     interp_g_irq_check(interp_cpu_t *st);                          /* setCpsr's ARMx_INTERRUPT schedule */
/* dec05 irq (jit_stubs.S stub_hleret, stub_run .Ltasks; DEVNOTES "Interrupts and hand-offs in translated code") */
int      interp_g_irq_fast(interp_cpu_t *st, int hleret);   /* hleret 1: the HLE return's schedule (0), or the pending interrupt
                                                             * entered in place (1); 0: a running CPU's ARMx_INTERRUPT event
                                                             * without the task's function (1 = done, 0 = the function) */
uint32_t interp_g_exception_addr(interp_cpu_t *st);                     /* cp15.exceptionAddr (ARM9), 0 (ARM7) */
uint32_t interp_g_hle_irq_vector(interp_cpu_t *st);                     /* ARM9 DTCM+0x3FFC, ARM7 0x3FFFFFC */
void     interp_g_log_store(interp_cpu_t *st, uint32_t addr, int size, uint32_t value);   /* lockstep */
void     interp_g_unhandled(interp_cpu_t *st, const interp_rec_t *rec, const char *what);
void     interp_g_tlb_fill(interp_cpu_t *st, uint32_t index);           /* M3b: entry index from NooDS's maps */
int      interp_g_running(interp_ctx_t *x);                              /* core.running.exchange(true) */
void     interp_g_tasks(interp_ctx_t *x);                                /* the events due now (run_tasks) */
void     interp_g_code_page(interp_ctx_t *ctx, uint32_t page);          /* host page's code bits went 0 <-> nonzero */
void     interp_g_dtcm_window(interp_cpu_t *st);                         /* recompute dtcm_* from CP15 and the maps */

#ifdef __cplusplus
}
#endif
#endif
