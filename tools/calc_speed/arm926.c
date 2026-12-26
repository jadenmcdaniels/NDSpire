/* arm926.c: a QEMU TCG plugin that estimates how many cycles an ARM program
 * would take on the TI-Nspire CX II's ARM926EJ-S. tools/speed/calc_speed.sh runs
 * a harness (unmodified NooDS, later this repo's core) under qemu-arm with this plugin;
 * TESTING.md section 3.
 *
 * History: PocketSNES's plugin (pocketsnes-files/tools/calc_speed/arm926.c, kept byte for byte in its
 * options, output lines and the imap/ibase/fastlo/fasthi/.misses features) plus, from gpSP's fork
 * (gpsp-menu-fit/tools/calc_speed/arm926.c:560-597), instruction records keyed by (address, word) so code
 * a JIT rewrites is decoded and timed again; and, new in WI-3, the data fast region, the MCR cost and the
 * stale-fetch counter below. gpSP's call-stack regions are not ported: regions are made from symbol
 * prefixes in tools/speed/speed_report.py (buckets.txt) instead.
 *
 * The model:
 *  - Pipeline: 1 cycle per instruction, plus the ARM926EJ-S's extra cycles
 *    for taken branches and other writes to the PC, LDM/STM (a cycle per
 *    register), multiplies, register-specified shifts, and a load's result
 *    used by the next instruction (or the one after, for bytes and halves).
 *  - Caches: 16 KB instruction and 8 KB data cache (what the CX II's cache
 *    type register reports), 4-way, 32-byte lines, round-robin replacement;
 *    the data cache is write-back and allocates on reads only.
 *  - Memory: one bus. A cache miss waits for the write buffer to empty, then
 *    takes "fill" cycles; a store that misses the cache goes into the write
 *    buffer (4 entries; the words of one STM share an entry), which writes
 *    one entry per "write" cycles (plus "word" per extra word) in the
 *    background and stalls the CPU only when full; a dirty line thrown out
 *    of the cache keeps the bus busy for "writeback" cycles.
 * fill, write, word and writeback are the plugin's arguments (in CPU cycles);
 * tests/calc_speed.sh passes values fitted to speed tests run on the
 * calculator.
 *
 * Arguments (-plugin arm926.so,arg=value,...):
 *   out=FILE     results (default arm926.out)
 *   mark=ADDR    address (hex) of a function called at the start of every
 *                frame: only cycles after its first call count, and the
 *                cycles between calls are listed per frame
 *   imap=FILE    where the code is in the calculator build: lines of "start end
 *                calc_start" (hex), a function's addresses here and in the
 *                calculator's ELF; the instruction cache is modelled at the
 *                calculator's addresses (functions not listed are put far away)
 *   repl=rr|counter|random   which line a fill replaces: round-robin per set
 *                (the default), one round-robin counter per cache, or
 *                pseudo-random; the calculator's (CP15 control register bit
 *                14, random after reset) isn't known
 *   ibase=N      added to the calculator's addresses: where Ndless loaded the
 *                program (only N modulo 4096 matters to the caches)
 *   rstart=ADDR rend=ADDR    addresses (hex) of the functions called at the
 *                start and the end of what the calculator's speed test times
 *                as drawing (S9xPerfTicks, S9xPerfRenderDone): the cycles and
 *                instructions between them are listed per frame too
 *   fill=N write=N word=N writeback=N    memory timings (cycles)
 *   first=N ...  the measured memory (memprobe, EXP-0100), instead of ifill=, scatter= and the lcd's: a line's words
 *                come in one after the other. first= cycles from a miss to its line's first word, beat= to each next
 *                one; fill= is what the line takes on the bus. rowread=, rowgap=: a read, a write in another row of
 *                an SDRAM bank. wrong=: the line after a taken branch in a line's last two words, fetched for nothing.
 *                iline=: going on into the next line, also a cached one. entry=: words a write buffer entry holds.
 *                ifastfill=: a line of code from fast lines
 *   scatter=N    extra bus cycles when successive SDRAM write buffer entries start more than a
 *                cache line apart. Empirical cost of switching write streams (default 0).
 *   dfastlo=ADDR dfasthi=ADDR dfill=N dwrite=N dwt=0|1   (WI-3) a data fast region: guest data
 *                addresses (hex) in [dfastlo, dfasthi), the on-chip SRAM window. Read misses there fill a
 *                line in dfill cycles (default 29: 1.8 cycles per 16-bit pixel of a sequential 32-bit read
 *                loop, FINDINGS.md "On-chip SRAM"); with dwt=1 (default) the region is write-through: every
 *                store goes to the write buffer (dwrite cycles, default 2) and lines never get dirty
 *   mcr=N        extra cycles for every MCR/MRC p15 (cache and TLB maintenance), default 0
 *   jitlo=ADDR jithi=ADDR    guest code addresses (hex) whose stores are tracked for the stale-fetch counter
 *   inval=ADDR   address (hex) of void f(void *start, unsigned len): the qemu builds' stand-in for the
 *                MCR c7,c5,1 / c7,c10,1 sequence in jit_write_code(); running it clears the tracked lines
 *                of [r0, r0+r1). A fetch from a tracked line written since its last invalidate counts as
 *                a stale fetch ("stale" line of the output, "stale_pcs" list)
 *   fastlo=ADDR fasthi=ADDR fastfill=N    instruction fetches from calculator
 *                addresses (hex) in [fastlo, fasthi) take fastfill cycles a
 *                line: code moved to the on-chip SRAM
 *   (M7 sram1, from gpSP r19's fork, its tools/calc_speed/arm926.c:59-74, 238, 302,
 *   361, 739-761, and the per-page lists of handoff-2026-11-09/sram/model/arm926_sram.c:69, 312-315, 379-382,
 *   676-681) pages remapped onto the on-chip SRAM by a second-level table (gpSP's mover, src/core/sram): their
 *   addresses stay, so the cache sees them as normal memory (write-back, read-allocate) and only a line fill,
 *   instruction or data, costs fastfill instead of fill (default fill / 4: the CX II's measured 4x for data
 *   reads; never measured for code). Lines are marked fast by
 *   fast=LO-HI    (hex, HI excluded; repeatable) at start
 *   fastfile=PATH lines "LO HI" (hex) at start
 *   fastmark=ADDR address (hex) of void f(uint32_t va, uint32_t len, uint32_t on): the qemu builds' stand-in for
 *                the page-table switch (src/core/sram/sram.c sram_model_mark); running it marks (on = 1) or
 *                clears (on = 0) the lines of [va, va + len)
 *   pages=1      FILE.pages: the instruction and data read misses of every 4 KB page while counting ("ipage ADDR
 *                MISSES STALL" / "dpage ADDR MISSES STALL": STALL = the cycles the fills waited and took)
 *   dlines=1     FILE.dlines: the data read misses of every 32-byte line while counting ("ADDR MISSES")
 *   wpages=1     (perf/sram-rank) FILE.pages and FILE.dlines count from the first frame mark through exit.
 *   wpages=2     FILE.pages and FILE.dlines count between the first and last frame marks, as wcauses=1 does.
 *   causes=1     FILE.causes: per instruction address the stall cycles by cause ("pc istall dstall smiss wstall
 *                fwait": fetch-miss and data-read-miss stalls, each with its wait for the bus, fwait being that
 *                part; store misses; cycles waited for a full write buffer) and FILE.slines: store misses per
 *                32-byte line
 *   fsplit=N     (dec05) FILE.light / FILE.heavy: the header, "frames", "frame_insns" and "pcs" lines again, for
 *                the frames of at most N instructions and for the others: a game whose frames alternate between
 *                a drawing frame and an idle one is two programs (tools/speed/split_report.sh RUN prints both)
 *   isize=BYTES iways=N dsize=BYTES dways=N   (dec05) what-if cache shapes (the calculator's are the defaults,
 *                16384 4 8192 4): 64 ways of the same size answers "conflict or capacity", 4 MB "what would this
 *                code cost with no misses at all". Never a measurement of the calculator.
 *   ctxsyms=FILE ctxmap=FILE ctxprobe=ADDR ctxirqfn=ADDR o_cpsr=N o_arm7=N o_iep=N o_noods=N o_halted=N o_usr13=N
 *   o_r13=N o_bank=N o_nextpc=N   (dec05, lane cpuprof) the guest-context profile, FILE.ctx: every instruction and
 *                cycle of the counted frames by (guest CPU, guest context, owning translated block, host function),
 *                per frame class (fsplit). The core is not changed: the plugin finds the two interp_cpu_t at the
 *                first call of the ctxprobe function (r0 = the CPU's state; jit_drv_slice_c), follows the guest's
 *                mode through the stores into its CPSR word, takes an interrupt entry from a store of mode IRQ made
 *                after the ctxirqfn function began (blk_on_interrupt; dec05 irq: or ctxirqfn2= / ctxirqfn3=, the
 *                entry's other caller interp_g_irq_fast) and reads the class (lowest bit of IE & IF),
 *                whether the CPU was halted, and the interrupted thread's stack pointer from the state block; a
 *                return into IRQ mode without an entry (the SDK switching back to a thread it left inside its
 *                interrupt tail) takes the class of the entry made with the same user stack pointer. ctxsyms is the
 *                symbols.txt and ctxmap the jitmap= file of an earlier run of the same binary with the same
 *                arguments (the heap is a static array and the run is deterministic, so the addresses are the same);
 *                the offsets come from tools/cpu/cpuprof_offsets.sh. tools/cpu/cpu_ctx.py reads FILE.ctx; the
 *                driver is tools/cpu/cpu_ctx_run.sh. With fsplit the per-instruction cache misses of each frame
 *                class are also written (FILE.light.misses / FILE.heavy.misses, the format of FILE.misses).
 *   profclock=ADDR  (dec12-calib) address (hex) of void f(uint32_t *box): its first instruction writes the low 32 bits
 *                of the cycle counter into *r0: the model's clock for the logger's time buckets (src/prof; the
 *                present-model runner's profclock=1), so a model run has the calculator's buckets
 *   ifill=N      (dec12-calib) an instruction line fill from normal memory takes N cycles (default: fill)
 *   clockcost=N  (dec12-calib) cycles added at each profclock call (the calculator's SP804 read and its scaling; half
 *                before the sample, half after), default 0
 *   tlbsdram=LO[-HI]  (dec12-calib) megabytes (hex MB numbers, HI included; repeatable) mapped by 4 KB pages whose
 *                second-level table is in SDRAM (tlb=1: a miss costs tlbpage): the calculator's stack (MB 0x17f, 32 small
 *                pages, its coarse table at 0x12137c00: Part 44 P1b) stands at the qemu stack's MB
 *   tlbsplit=MB:CHUNKS  (EXP-0116; repeatable) megabyte MB (hex) as the SRAM mover leaves it from the start: a second-level
 *                table in the on-chip SRAM (a miss costs tlbspage), 4 KB pages in the 64 KB chunks whose bit is set in
 *                CHUNKS (hex); with fast= it prices pages the program itself does not move
 *   utlb=N utlbsec=N utlbpage=N  what the fetches and the data accesses each look in before the main TLB (tlb=1): utlb
 *                entries (8 measured, EXP-0101; default 0: none), replaced in turn; a miss that the main TLB has costs
 *                utlbsec (a section, default 10) or utlbpage (a 4 KB or 64 KB page, default 12), else the walk
 *   lcdperiod=N lcdbusy=M  (dec12-calib) the LCD controller's refresh reads: the bus is busy for M cycles at the start of
 *                every N cycles of the cycle counter; a line fill (or table walk) that would start inside one waits
 *                for its end (the write buffer's drain is not delayed: a lower bound)
 *   pertb=0      (fast-model) a callback per instruction, as before 2026-12-12 (default 1: the instruction side per
 *                translated block; ctxsyms= always per instruction); bulk=0  per block without the bulk segments
 *                (default 1; off with fsplit= and wi=). Every output is the same in all three (make plugin-check).
 *   itrace=FILE itrace_from=K itrace_n=N   (perf/layout) the instruction side of frames K .. K+N-1 (counted from the
 *                first mark, 0-based) as a stream of little-endian uint32 pairs (first pc, last pc) of every run of
 *                fetches that stays in one 32-byte line and goes on sequentially; bit 0 of the first pc is set when the
 *                fetch was from a fast line by address (IS_FAST: pages the mover marked; with the default bulk mode the
 *                fetch model sees only each line's first fetch, so a run is that one instruction: pertb=0 gives whole
 *                runs); each frame starts with the
 *                pairs (0xFFFFFFFF, frame), (the plugin's instruction misses so far, those from fast lines) and (its
 *                TLB misses so far: instruction, data), low 32 bits; a last such triple (frame 0xFFFFFFFF) ends the
 *                stream. With tlb=1 also (0xFFFFFFFE, address): a data access that reached the main TLB, and
 *                (0xFFFFFFFD, MB << 20 | split << 17 | in_sram << 16 | 4 KB-page chunk mask): a megabyte's TLB geometry
 *                (each split one when the trace starts, then every change). tools/speed/layout_sim.c replays it at
 *                another layout. Nothing else changes.
 *   wcauses=1    (perf/cpu-census) FILE.wcauses: every instruction address's totals over the timed window alone (as
 *                they stood at the last frame mark less the first mark's: the main file's per-pc counts also hold the
 *                frames from the state's load, which present_observer.h counts to warm the caches, and what runs
 *                after the last mark: the exit, the last dump): "pc count cycles imiss dmiss
 *                istall dstall smiss wstall fwait itlb dtlb tlbstall" (itlb / dtlb: main-TLB misses of the
 *                instruction's fetch / its data accesses, tlb=1; tlbstall: their table-walk cycles). Turns bulk off.
 *   rtag=FILE    (perf/cpu-census) inclusive tags: what runs from an entry instruction to the next instruction in an
 *                end range (or at a closing address) is added to the entry's tag. FILE lines: "a PC REG CPU" (an entry
 *                at PC, tag = the guest address in rREG classed for guest CPU 0 / 1: I/O registers by word, OAM and
 *                palettes by KB, main RAM by 64 KB, the rest by MB), "f PC REG" (tag = rREG as is: a host function's
 *                address), "e LO HI"
 *                (hex: an instruction in [LO, HI) ends the tag: the translated code), "x PC" (ends the tag). An entry
 *                inside an open tag is part of it. FILE.rtag at exit, the window's (as wcauses): "kind cpu key calls
 *                insns cycles imiss dmiss smiss tlbmiss tlbstall". Turns bulk off. Nothing else changes.
 *   utlbpcs=1    (EXP-0116) FILE.utlb: every data access that missed those entries, "PC LINE SIZE COUNT" by the
 *                instruction, the 32-byte line and the size of the page or section it is in, over the whole run (utlb=N)
 *   tlbalt=N:ADDR[:ADDR..]  (EXP-0116) line "tlbalt": which of the main TLB's 32 sets a page falls in depends on where the
 *                program and its blocks lie, which differs between the calculator and qemu. N other placements (64 at most)
 *                looked up beside the real one, each block (split at the hex ADDRs, below the first the image, as it lies on
 *                the calculator: 0x12858000 for 0x8000) at its own offset: lookup cycles of this placement, then the N
 *                placements' mean, least and most. Changes no timing (utlb=N)
 *   gmmusyms=FILE gmmu=BITS gmmutlb=N gmmudtcm=N gmmufault=N gmmupage=N gmmubig=1   (guest-mmu, step 4) what-if: guest
 *                RAM mapped at its own addresses, so a fast ARM9 access is one permission-checked host access in the
 *                block and not a call of a stub9_* memory stub. FILE: the symbols.txt of an earlier run of the same
 *                binary and arguments. BITS: 1 word and byte accesses, 2 LDM / STM (the stub probes the first and last word:
 *                three instructions), 4 halfword and signed-byte ones (a byte probe, then the access). The program runs
 *                as it is: a stub call the design would not make is not charged, its data access is. An access to
 *                anything but fast main RAM (0x02000000-0x023FFFFF) or DTCM costs gmmufault cycles once (default 1000)
 *                and makes its site a stub call from then on, until its code is written again; one to a page the
 *                software TLB has not filled costs that each time. Every data access to guest RAM looks up 4 KB pages
 *                (gmmubig=1: 64 KB), a walk of gmmupage cycles (default tlbpage). gmmutlb / gmmudtcm: JO_TLB,
 *                JO_DTCM_BASE. pertb=0 with it. The "gmmu" line counts. Driver: tools/cpu/gmmu_whatif.sh
 *   The output's "fast" line has the fills that came from fast lines.
 * The output lists the totals, the model's cycles and the instructions of
 * every frame (lines "frames", "frame_insns", "render_cycles",
 * "render_insns"), then after a line "pcs" the instructions and cycles of
 * every instruction address (for per-function sums by tests/calc_speed.sh).
 * FILE.misses lists each address's instruction and data cache misses. */
#include <glib.h>
#include <inttypes.h>
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <qemu-plugin.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

static uint64_t p_fill = 26, p_write = 10, p_word = 2, p_writeback = 20;
/* Instruction fetches from calculator addresses in [fast_lo, fast_hi) (code
 * moved to the on-chip SRAM) take p_fast_fill cycles for a line */
static uint64_t fast_lo, fast_hi, p_fast_fill;	/* default fill / 4 (set at install) */
/* M7 sram1: remapped pages (gpSP r19's plugin: a bit per 32-byte line of the 4 GB) */
static uint8_t *fast_line;
static uint64_t stat_fast_ifill, stat_fast_dfill, fastmark_addr, stat_fastmark;
static int p_pages, p_dlines, p_causes;
/* perf/layout: the instruction-fetch trace (itrace=) */
static FILE *itrace_f;
static uint32_t *itrace_buf;
static unsigned itrace_len;
static int64_t itrace_from, itrace_n = 1;
static uint32_t itrace_first, itrace_last;
static int itrace_on;
#define ITRACE_CAP (1u << 20)
static void itrace_put(uint32_t a, uint32_t b)
{
    itrace_buf[itrace_len++] = a;
    itrace_buf[itrace_len++] = b;
    if (itrace_len >= ITRACE_CAP)
    {
	fwrite(itrace_buf, 4, itrace_len, itrace_f);
	itrace_len = 0;
    }
}
static void itrace_flush_run(void)
{
    if (itrace_first)
	itrace_put(itrace_first, itrace_last);
    itrace_first = 0;
}
/* Real-hardware ARM926EJ-S unified TLB model (off by default: tlb=0).
 * Main TLB: 64 entries = 32 sets x 2 ways, round-robin per set, unified I+D.
 * Page granularity per 1 MB section comes from sram_model_mark(va, arg, op) with op >= 2
 * (op 2: split 1 MB into 64 KB / 4 KB via coarse table; op 3: restore 1 MB). Master's sram.c does not emit
 * these yet, so tlb=1 there sees every 1 MB as one section (tlbpage/tlbspage unused). No lockdown model. */
static int p_tlb;
static uint64_t p_tlb_sec = 10, p_tlb_page = 207, p_tlb_spage = 20;
static struct { uint8_t split, in_sram; uint16_t small_mask; } tlb_mb[4096];
static struct { uint32_t base, mask; uint8_t valid; } tlb_main[32][2];
static uint8_t tlb_victim[32];
static uint32_t tlb_last_ibase, tlb_last_imask, tlb_last_dbase, tlb_last_dmask;
/* dec12-calib: the buckets' clock, the SDRAM-table megabytes, the LCD's refresh reads */
static uint64_t p_ifill;   /* dec12-calib: ifill=N, an instruction line fill from normal memory (0: fill) */
static uint64_t profclock_addr, p_clockcost, stat_profclock, p_lcd_period, p_lcd_busy, stat_lcd_wait;
static uint8_t tlb_last_ivalid, tlb_last_dvalid;
/* (fast-model) a second remembered data entry: the stack's 4 KB pages and the heap's sections alternate. Like the first
 * it only remembers an entry that is in the main TLB (a lookup that finds it changes nothing else), and it is
 * forgotten whenever the main TLB changes (a fill or a flush), so a lookup gives the same hits, misses and state */
static uint32_t tlb_last_d2base, tlb_last_d2mask;
static uint8_t tlb_last_d2valid;
/* utlb=N: what the fetches and the data accesses each look in first: N entries, any page or section in any of them, taken
 * in turn (8 measured on the calculator: with 8 megabytes in turn every access misses, with 7 and the loop's own none) */
static int p_utlb, utlb_next[2], utlb_last[2];
static uint64_t p_utlb_sec = 10, p_utlb_page = 12, stat_utlb[2];
static struct { uint32_t base, mask; } utlb[2][16];	/* (mask 0: empty) */
#define UTLB_PCS_N (1u << 20)
static struct { uint64_t key; uint32_t n; } *utlb_pcs;	/* utlbpcs=1 */
static uint64_t stat_tlb_imiss, stat_tlb_dmiss, stat_tlb_stall;
static GHashTable *tlb_miss_map;	/* pages=1 && tlb=1: (base | kind) -> misses */
static GHashTable *sline_miss;	/* causes=1: line address -> store misses */
/* fsplit=N (dec05): besides the whole-run totals, the per-instruction totals of the frames with at most N
 * instructions (OUT.light) and of those with more (OUT.heavy), each in the main file's format, so
 * tools/speed/speed_report.py reads them. For games whose frames alternate (Platinum: a frame that draws 3D,
 * a frame that does not). */
static uint64_t p_fsplit;
/* isize= iways= dsize= dways= (dec05): what-if cache shapes (bytes, ways; ways at most 128). The calculator's are
 * the defaults; other values only answer "how many of the misses are conflicts, how many capacity". */
static int p_isize = 16 * 1024, p_iways = 4, p_dsize = 8 * 1024, p_dways = 4;
static GArray *class_frames[2], *class_frame_insns[2];	/* the frames' cycles / instructions, by class */
static uint64_t class_stat[2][5];	/* imiss, dmiss, storemiss, wbstall, fillwait */
static uint64_t fs_stat[5];		/* those five at the last mark */
static uint32_t *ipage_miss, *dpage_miss;
static int p_wpages;
static uint32_t *ipage_miss0, *dpage_miss0;
static uint64_t *ipage_stall0, *dpage_stall0;
static GHashTable *dline_miss0;
static uint64_t *ipage_stall, *dpage_stall;
static GHashTable *dline_miss;	/* line address -> misses */
/* wpages=2: accumulate only the keys touched since the previous mark. */
static GHashTable *page_interval, *dline_interval;
struct page_counts {
    uint32_t imiss, dmiss;
    uint64_t istall, dstall;
};

static void page_count(uint32_t pg, uint64_t stall, int insn)
{
    if (p_wpages == 2)
    {
	gpointer key = GUINT_TO_POINTER(pg);
	struct page_counts *count = g_hash_table_lookup(page_interval, key);
	if (!count)
	{
	    count = g_new0(struct page_counts, 1);
	    g_hash_table_insert(page_interval, key, count);
	}
	if (insn)
	{
	    count->imiss++;
	    count->istall += stall;
	}
	else
	{
	    count->dmiss++;
	    count->dstall += stall;
	}
    }
    else if (insn)
    {
	ipage_miss[pg]++;
	ipage_stall[pg] += stall;
    }
    else
    {
	dpage_miss[pg]++;
	dpage_stall[pg] += stall;
    }
}

static void line_count(GHashTable *lines, gpointer key, guint count)
{
    g_hash_table_insert(lines, key, GUINT_TO_POINTER(GPOINTER_TO_UINT(g_hash_table_lookup(lines, key)) + count));
}
#define IS_FAST(a) (fast_line && (fast_line[((uint32_t) (a)) >> 8] >> ((((uint32_t) (a)) >> 5) & 7) & 1))
static void fast_range(uint64_t lo, uint64_t hi, int on)
{
    if (!fast_line)
	fast_line = g_new0(uint8_t, 1u << 24);
    for (uint64_t l = lo >> 5; l < (hi + 31) >> 5 && l < (1u << 27); l++)
	if (on)
	    fast_line[l >> 3] |= 1 << (l & 7);
	else
	    fast_line[l >> 3] &= ~(1 << (l & 7));
}
static uint64_t mark_addr, render_start_addr, render_end_addr;
static uint64_t ibase;
/* WI-3: data fast region, MCR cost, stale-fetch tracking */
static uint64_t dfast_lo, dfast_hi, p_dfill = 29, p_dwrite = 2, p_mcr;
static int p_dwt = 1;
static uint64_t jit_lo, jit_hi, inval_addr, stat_stale, stat_dfast;
static uint8_t *jit_dirty;		/* one byte per 32-byte line of [jit_lo, jit_hi) */
static struct qemu_plugin_register *reg_r0, *reg_r1, *reg_r2;
static uint64_t *imap;		/* start, end, calculator start; sorted by start */
static int imap_len;
static const char *out_path = "arm926.out";

/* What the timing needs to know about an instruction */
struct insn
{
    /* (fast-model) the fields every run of the instruction reads or writes come first, in its first 64-byte line (the
     * records are 64-byte aligned, in the order they are made: insn_alloc); a run touches one line of its record */
    uint64_t pc;
    uint64_t ipc;	/* its address in the calculator build, for the instruction cache */
    uint64_t count, cycles;
    uint32_t reads;	/* registers the instruction reads (bit n = rn) */
    uint8_t base;	/* cycles when it runs and nothing stalls */
    uint8_t taken;	/* extra cycles if the next instruction isn't pc + 4 */
    uint8_t load_rd;	/* register a load writes (0xff: none) */
    uint8_t load_lat;	/* cycles its result isn't ready for the next instruction */
    uint8_t thumb;
    uint8_t special;	/* (fast-model) pc == mark= (1), rstart= (2), rend= (4): set once, the addresses never change */
    /* wi= (dec06 dense): 1 + the what-if range the instruction is in (0 = none), its word's class (WI_*), and
     * the generation its ipc and class were computed at */
    uint8_t wrange, wcls;
    uint32_t wgen;
    uint32_t word;
    uint8_t is_inval;	/* the first instruction of the inval= function */
    uint8_t is_fastmark;	/* the first instruction of the fastmark= function */
    uint64_t stale;	/* fetches from a line written since its last invalidate */
    /* the rest: on misses, stalls, marks and at the end */
    uint64_t imiss, dmiss;
    uint64_t smiss, istall, dstall, wstall, fwait;	/* causes=1: store misses, stall cycles by cause */
    /* fsplit=N: count / cycles at the last frame mark, and their sums over the frames of each class
     * (0: at most N instructions, 1: more) */
    uint64_t f_count, f_cycles, c_count[2], c_cycles[2];
    uint64_t f_imiss, f_dmiss, c_imiss[2], c_dmiss[2];
    /* ctx (dec05 cpuprof): the host function (its symbol's address, or a CF_* for arena code), the translated block
     * the instruction is in (its P, 0 = none), 1 + the guest CPU for arena code, 1 = the block's body entry */
    uint32_t cfunc, cown;
    uint8_t cblk, centry;
    /* perf/cpu-census: main-TLB misses of the fetch / the data accesses and their walk cycles (always counted, written
     * only with wcauses=1); rtag=: 1 = the address ends an open tag (an end range or a closing address), 2 = an entry;
     * wcauses=1: every total as it stood at the last frame mark */
    uint32_t itlb, dtlb;
    uint64_t tlbstall;
    uint8_t rtag;
    uint64_t m_count, m_cycles, m_imiss, m_dmiss, m_istall, m_dstall, m_smiss, m_wstall, m_fwait, m_tlbstall;
    uint32_t m_itlb, m_dtlb;
    /* (and at the first mark: the present observer counts from the state's load, to warm the caches) */
    uint64_t b_count, b_cycles, b_imiss, b_dmiss, b_istall, b_dstall, b_smiss, b_wstall, b_fwait, b_tlbstall;
    uint32_t b_itlb, b_dtlb;
} __attribute__((aligned(64)));

/* (fast-model) records in 64-byte aligned blocks, zeroed, in the order they are made */
static struct insn *insn_alloc(void)
{
    static struct insn *pool;
    static size_t left;
    if (!left)
    {
	void *p;
	left = 4096;
	if (posix_memalign(&p, 64, left * sizeof(struct insn)))
	{
	    fprintf(stderr, "arm926: out of memory\n");
	    abort();
	}
	memset(p, 0, left * sizeof(struct insn));
	pool = p;
    }
    left--;
    return pool++;
}

/* wi=MASK wiregs=HEX wir=LO-HI (dec06, lane dense): a what-if of translated code without some of its words. The
 * program runs as it is (same emulation, same pictures); inside the wir= ranges (the JIT's block areas, hex, HI
 * excluded, up to 4) the plugin classifies every word written through the inval= function (jit_write_code) and
 * leaves out of the model the words of the classes in MASK: no fetch, no cycles, no instruction, no data access,
 * and the instruction cache sees the range compacted (a kept word's cache address = LO + 4 x the kept words below
 * it in its range). Classes: bit 0 WI_HEAD, the block head P+0..P+12 (key word, mov r3, r12, asr #31; add pc, pc,
 * r3, lsl #2; bl stub_hit: jit_int.h); bit 1 WI_SUB, the budget's sub r12, r12, #n; bit 2 WI_REG, ldr / str rX,
 * [r11, #4g] for the guest registers g in wiregs (default 0x31C0: r6 r7 r8 r12 r13); bit 3 only the head's two words
 * that the fast path never runs (WI_HEADK: the key word P+0 and bl stub_hit at P+12). Bits 0 and 3 find only the
 * four-word head of builds before dec12 block-head (two words since: key, bl stub_hit). An upper bound of what a
 * block format without those words could save: whatever would replace them is not charged. Never a measurement of
 * the calculator. Counts of the words left out while counting: FILE.wi. */
enum { WI_KEEP, WI_HEAD, WI_SUB, WI_REG, WI_HEADK };
#define WI_MAXR 4
static int p_wi, wi_n;
static uint32_t wi_regs = 0x31C0, wi_gen = 1;
static struct { uint64_t lo, hi; uint32_t nw, hw; uint8_t *cls; int32_t *fen; } wir[WI_MAXR];
static uint64_t wi_stat[5], wi_scans, wi_bumps;

static int wi_removed(int c) { return c == WI_HEADK ? (p_wi & 9) != 0 : c && (p_wi >> (c - 1) & 1); }
static void wi_fen_add(int k, uint32_t i, int d)
{
    for (i++; i <= wir[k].nw; i += i & -i)
	wir[k].fen[i - 1] += d;
}
static uint32_t wi_fen_sum(int k, uint32_t i)	/* removed words in [0, i) */
{
    int32_t s = 0;
    for (; i; i -= i & -i)
	s += wir[k].fen[i - 1];
    return (uint32_t) s;
}
/* the class of word i of w[0..n) (w[i - 3 .. i + 2] as context where they exist) */
static int wi_class(const uint32_t *w, int n, int i)
{
    uint32_t x = w[i];
    for (int j = i - 3; j <= i; j++)
	if (j >= 0 && j + 2 < n && w[j + 1] == 0xE1A03FCCu && w[j + 2] == 0xE08FF103u)
	    return i == j || i == j + 3 ? WI_HEADK : WI_HEAD;
    if ((x & 0x0FFFF000u) == 0x024CC000u)
	return WI_SUB;
    if ((x & 0x0FFFF000u) == 0x059B0000u || (x & 0x0FFFF000u) == 0x058B0000u)
    {
	uint32_t off = x & 0xFFFu;
	if (!(off & 3) && off < 64 && (wi_regs >> (off >> 2) & 1))
	    return WI_REG;
    }
    return WI_KEEP;
}
/* a code write of [a, a + len): its words and 12 bytes either side classified again */
static void wi_scan(uint64_t a, uint64_t len)
{
    static GByteArray *buf;
    if (!buf)
	buf = g_byte_array_new();
    for (int k = 0; k < wi_n; k++)
    {
	uint64_t lo = a > wir[k].lo + 12 ? (a - 12) & ~3ull : wir[k].lo, hi = ((a + len + 3) & ~3ull) + 12;
	if (hi > wir[k].hi)
	    hi = wir[k].hi;
	if (lo >= hi)
	    continue;
	g_byte_array_set_size(buf, 0);
	if (!qemu_plugin_read_memory_vaddr(lo, buf, hi - lo) || buf->len != hi - lo)
	    continue;
	const uint32_t *w = (const uint32_t *) buf->data;
	int n = (int) ((hi - lo) / 4);
	uint32_t i0 = (uint32_t) ((lo - wir[k].lo) / 4);
	for (int i = 0; i < n; i++)
	{
	    int c = wi_class(w, n, i), old = wir[k].cls[i0 + i];
	    if (c == old)
		continue;
	    wir[k].cls[i0 + i] = (uint8_t) c;
	    if (wi_removed(c) != wi_removed(old))
	    {
		wi_fen_add(k, i0 + i, wi_removed(c) ? 1 : -1);
		if (i0 + i < wir[k].hw)
		{
		    wi_gen++;	/* (a word below code already seen: every record's ipc again) */
		    wi_bumps++;
		}
	    }
	}
	if (i0 + n > wir[k].hw)
	    wir[k].hw = i0 + n;
	wi_scans++;
    }
}
static void wi_refresh(struct insn *in)
{
    int k = in->wrange - 1;
    uint32_t i = (uint32_t) ((in->pc - wir[k].lo) / 4);
    in->wcls = wir[k].cls[i];
    in->ipc = wir[k].lo + ibase + 4ull * (i - wi_fen_sum(k, i));
    in->wgen = wi_gen;
}

/* State, all on one vCPU */
static uint64_t now;			/* the cycle counter */
static uint64_t bus_free;		/* the memory bus is busy until then */
static uint64_t wb_done[4];		/* when each write buffer entry is written */
static int wb_count;			/* entries in the buffer (wb_done[0] oldest) */
static uint64_t wb_last_addr;		/* the newest entry's last word, for STM bursts */
static int wb_last_words;
static struct insn *wb_last_insn;
static struct insn *prev;		/* the instruction before this one */
static int prev_loaded;			/* it was a load and it ran (its condition passed) */
static uint8_t pending_rd = 0xff;	/* a byte/half load two instructions back */
static int counting;			/* after the first frame mark */
static GArray *frame_cycles;		/* cycles at each frame mark */
static GArray *frame_insns;		/* instructions run at each frame mark */
static GArray *frame_render_cycles;	/* drawing's cycles and instructions so far, at each mark */
static GArray *frame_render_insns;
static int in_render;			/* between rstart and rend */
static uint64_t render_cycles, render_insns, render_since_cycles, render_since_insns;
static uint64_t stat_insns, stat_imiss, stat_dmiss, stat_smiss, stat_wbstall, stat_fill_wait;
static uint64_t stat_cycles_start;
static GPtrArray *all_insns;
static GHashTable *by_pc_word;

/* ---- perf/cpu-census: wcauses=1 and rtag=FILE (the header has the rules) ---- */
static int p_wcauses;
static int p_rtag;
struct rtag_ent { uint32_t pc; uint8_t kind, reg, cpu; };
static GHashTable *rtag_entries;	/* pc -> struct rtag_ent * ("a" / "f" entries; "x" closers have kind 'x') */
static struct { uint32_t lo, hi; } rtag_end[16];
static int rtag_nend;
static int rtag_on;
static uint64_t rtag_key;
#define RTAG_N 8			/* calls insns cycles imiss dmiss smiss tlbmiss tlbstall */
static uint64_t rtag_s[RTAG_N];		/* the totals when the open tag began */
static GHashTable *rtag_acc, *rtag_mark, *rtag_first;	/* key (uint64_t *) -> uint64_t[RTAG_N]: so far, at the last
							 * mark, at the first mark */

static void rtag_now(uint64_t *v)
{
    v[0] = 0;
    v[1] = stat_insns;
    v[2] = now;
    v[3] = stat_imiss;
    v[4] = stat_dmiss;
    v[5] = stat_smiss;
    v[6] = stat_tlb_imiss + stat_tlb_dmiss;
    v[7] = stat_tlb_stall;
}

static void rtag_open(uint64_t key)
{
    rtag_on = 1;
    rtag_key = key;
    rtag_now(rtag_s);
}

static void rtag_close(void)
{
    uint64_t v[RTAG_N], *a;
    rtag_on = 0;
    rtag_now(v);
    a = g_hash_table_lookup(rtag_acc, &rtag_key);
    if (!a)
    {
	uint64_t *k = g_new(uint64_t, 1);
	*k = rtag_key;
	a = g_new0(uint64_t, RTAG_N);
	g_hash_table_insert(rtag_acc, k, a);
    }
    a[0]++;
    for (int j = 1; j < RTAG_N; j++)
	a[j] += v[j] - rtag_s[j];
}

/* the tag of a guest address: I/O registers by word, palettes and OAM by KB, main RAM by 64 KB (DTCM sits in it), the
 * rest by MB */
static uint32_t rtag_class(uint32_t a)
{
    uint32_t r = a >> 24;
    if (r == 4)
	return a & ~3u;
    if (r == 5 || r == 7)
	return a & 0xFF000C00u;
    if (r == 2)
	return a & 0xFFFF0000u;
    return a & 0xFFF00000u;
}

/* at a frame mark: a copy of the closed tags so far (the last mark's less the first's are written: counting can start
 * before the first mark, present_observer.h) */
static void rtag_copy(GHashTable *to)
{
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_remove_all(to);
    g_hash_table_iter_init(&it, rtag_acc);
    while (g_hash_table_iter_next(&it, &k, &v))
    {
	uint64_t *kk = g_new(uint64_t, 1), *vv = g_new(uint64_t, RTAG_N);
	*kk = *(uint64_t *) k;
	memcpy(vv, v, RTAG_N * sizeof *vv);
	g_hash_table_insert(to, kk, vv);
    }
}

static void rtag_mark_copy(int first)
{
    rtag_copy(rtag_mark);
    if (first)
	rtag_copy(rtag_first);
}

static int rtag_load(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[256];
    if (!f)
    {
	fprintf(stderr, "arm926: rtag: cannot open %s\n", path);
	return -1;
    }
    rtag_entries = g_hash_table_new(g_direct_hash, g_direct_equal);
    rtag_acc = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
    rtag_mark = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
    rtag_first = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
    while (fgets(line, sizeof line, f))
    {
	char k;
	unsigned a, b, c;
	if (sscanf(line, " %c %x %x %x", &k, &a, &b, &c) < 2)
	    continue;
	if (k == 'e' && rtag_nend < 16)
	{
	    rtag_end[rtag_nend].lo = a;
	    rtag_end[rtag_nend].hi = b;
	    rtag_nend++;
	}
	else if (k == 'a' || k == 'f' || k == 'x')
	{
	    struct rtag_ent *e = g_new0(struct rtag_ent, 1);
	    e->pc = a;
	    e->kind = (uint8_t) k;
	    e->reg = (uint8_t) (k == 'x' ? 0 : b);
	    e->cpu = (uint8_t) (k == 'a' ? c : 0);
	    if (e->reg > 2)
	    {
		fprintf(stderr, "arm926: rtag: register r%u (r0-r2 only)\n", e->reg);
		fclose(f);
		return -1;
	    }
	    g_hash_table_insert(rtag_entries, GUINT_TO_POINTER(a), e);
	}
    }
    fclose(f);
    p_rtag = 1;
    return 0;
}

static uint8_t rtag_flags(uint64_t pc)
{
    struct rtag_ent *e;
    if (!p_rtag)
	return 0;
    e = g_hash_table_lookup(rtag_entries, GUINT_TO_POINTER((uint32_t) pc));
    if (e)
	return e->kind == 'x' ? 1 : 2;
    for (int k = 0; k < rtag_nend; k++)
	if (pc >= rtag_end[k].lo && pc < rtag_end[k].hi)
	    return 1;
    return 0;
}

/* wcauses=1: at a frame mark, every record's totals so far (the last mark's less the first's are written: counting
 * can start before the first mark, present_observer.h) */
static void wcauses_snap(int first)
{
    for (guint i = 0; i < all_insns->len; i++)
    {
	struct insn *q = g_ptr_array_index(all_insns, i);
	if (first)
	{
	    q->b_count = q->count;
	    q->b_cycles = q->cycles;
	    q->b_imiss = q->imiss;
	    q->b_dmiss = q->dmiss;
	    q->b_istall = q->istall;
	    q->b_dstall = q->dstall;
	    q->b_smiss = q->smiss;
	    q->b_wstall = q->wstall;
	    q->b_fwait = q->fwait;
	    q->b_tlbstall = q->tlbstall;
	    q->b_itlb = q->itlb;
	    q->b_dtlb = q->dtlb;
	}
	q->m_count = q->count;
	q->m_cycles = q->cycles;
	q->m_imiss = q->imiss;
	q->m_dmiss = q->dmiss;
	q->m_istall = q->istall;
	q->m_dstall = q->dstall;
	q->m_smiss = q->smiss;
	q->m_wstall = q->wstall;
	q->m_fwait = q->fwait;
	q->m_tlbstall = q->tlbstall;
	q->m_itlb = q->itlb;
	q->m_dtlb = q->dtlb;
    }
}

/* Caches: tags per set and way, round-robin victim per set */
#define LINE_SHIFT 5
struct cache
{
    int sets, ways;
    uint64_t setmask;	/* (fast-model) sets - 1 when sets is a power of two (line & mask == line % sets), else 0 */
    uint64_t *tag;	/* sets * ways; ~0 = empty */
    uint8_t *dirty;
    uint8_t *victim;
};

static struct cache icache, dcache;
static int p_repl;	/* 0 round-robin per set, 1 one counter per cache, 2 pseudo-random */
/* (fast-model) The line of the last instruction fetch (hit or fill: it is in the cache) and of the last data access
 * that hit or filled (with its set and way). Only a fill of the same cache can take a line out, and every fill
 * updates (I) or clears (D) these, so a fetch or access of the same line is a hit without the search: the search
 * has no side effect on a hit, so the model's state and outputs are the same. ~0 = none. */
static uint64_t last_iline = ~(uint64_t) 0, last_dline = ~(uint64_t) 0;
static int last_dset, last_dway;

static void cache_init(struct cache *c, int bytes, int ways)
{
    c->ways = ways;
    c->sets = (bytes >> LINE_SHIFT) / ways;
    c->setmask = (c->sets & (c->sets - 1)) == 0 ? (uint64_t) c->sets - 1 : 0;
    c->tag = g_new(uint64_t, c->sets * ways);
    c->dirty = g_new0(uint8_t, c->sets * ways);
    c->victim = g_new0(uint8_t, c->sets);
    for (int i = 0; i < c->sets * ways; i++)
	c->tag[i] = ~(uint64_t) 0;
}

/* Returns the way holding the line, or -1 */
static inline int cache_find(struct cache *c, uint64_t addr, int *set_out)
{
    uint64_t line = addr >> LINE_SHIFT;
    int set = c->setmask || c->sets == 1 ? (int) (line & c->setmask) : (int) (line % c->sets);
    *set_out = set;
    if (c->ways == 4)
    {
	/* (fast-model) the four tags at once, the first that matches as the loop below (a line is in one way) */
	const uint64_t *t = &c->tag[set * 4];
	unsigned m = (t[0] == line) | (t[1] == line) << 1 | (t[2] == line) << 2 | (t[3] == line) << 3;
	return m ? __builtin_ctz(m) : -1;
    }
    for (int w = 0; w < c->ways; w++)
	if (c->tag[set * c->ways + w] == line)
	    return w;
    return -1;
}

/* Puts the line in; returns 1 if a dirty line was thrown out */
static int cache_fill(struct cache *c, uint64_t addr, int set)
{
    static uint32_t lfsr = 0x12345678;
    int w;
    if (p_repl == 2)
    {
	lfsr ^= lfsr << 13;
	lfsr ^= lfsr >> 17;
	lfsr ^= lfsr << 5;
	w = lfsr % c->ways;
    }
    else if (p_repl == 1)
    {
	w = c->victim[0];
	c->victim[0] = (w + 1) % c->ways;
    }
    else
    {
	w = c->victim[set];
	c->victim[set] = (w + 1) % c->ways;
    }
    int was_dirty = c->dirty[set * c->ways + w] && c->tag[set * c->ways + w] != ~(uint64_t) 0;
    c->tag[set * c->ways + w] = addr >> LINE_SHIFT;
    c->dirty[set * c->ways + w] = 0;
    return was_dirty;
}

static void stall_to(uint64_t t, struct insn *in)
{
    if (t > now)
    {
	in->cycles += t - now;
	now = t;
    }
}

static void wb_retire(void)
{
    int k = 0;
    while (k < wb_count && wb_done[k] <= now)
	k++;
    if (k)
    {
	memmove(wb_done, wb_done + k, (wb_count - k) * sizeof wb_done[0]);
	wb_count -= k;
    }
}

static int p_wrong_fills;	/* wrongfills=1: and that line is then in the cache */
static uint64_t stream_stall;	/* line_stream: what its caller waited */
static uint64_t p_first, p_beat = 3, p_rowread, p_rowgap, p_wrong, p_iline, p_ifastfill, p_entry = 8, stat_wrong, stat_rowread, stat_rowwrite;
/* the lines that last came in: from when their words count (first= added), and which */
static uint64_t dstream_t, dstream_line = ~(uint64_t) 0, istream_t, istream_line = ~(uint64_t) 0;
/* the SDRAM's open rows: 4 banks of 2 KB rows, by the strides memprobe found slow (8 KB and up always, 4 KB half) */
static uint64_t row_open[4], row_used[4], row_block;

/* 1: another row than the bank's open one, and not simply the next 2 KB */
static int row_change(uint64_t addr)
{
    uint64_t block = addr >> 11;
    int b = block & 3, other = row_open[b] != block >> 2 && block != row_block + 1;
    row_open[b] = block >> 2;
    row_block = block;
    return other;
}

/* a line from the SDRAM with first=: the caller waits for its word only; returns when the first word is there */
static uint64_t line_stream(struct insn *in, uint64_t addr, int word, uint64_t ahead)
{
    uint64_t start = now > ahead ? now - ahead : 0, before = now, t;
    if (wb_count && wb_done[wb_count - 1] > start)
	start = wb_done[wb_count - 1];
    if (bus_free > start)
	start = bus_free;
    if (start > now)
    {
	stat_fill_wait += start - now;
	in->fwait += start - now;
    }
    if (row_change(addr))
    {
	start += p_rowread;
	stat_rowread++;
    }
    t = start + p_first;
    bus_free = start + p_fill;
    row_used[addr >> 11 & 3] = bus_free;
    wb_count = 0;
    stall_to(t + p_beat * word, in);
    stream_stall = now - before;
    return t;
}

/* A line fill (instruction or data read miss): the write buffer is emptied
 * first, then the line comes in. */
static uint64_t line_fill(struct insn *in, uint64_t cost)
{
    uint64_t start = now, before = now;
    if (wb_count && wb_done[wb_count - 1] > start)
	start = wb_done[wb_count - 1];
    if (bus_free > start)
	start = bus_free;
    if (p_lcd_period)
    {
	uint64_t phase = start % p_lcd_period;
	if (phase < p_lcd_busy)
	{
	    stat_lcd_wait += p_lcd_busy - phase;
	    start += p_lcd_busy - phase;
	}
    }
    stat_fill_wait += start - now;
    in->fwait += start - now;
    stall_to(start + cost, in);
    bus_free = now;
    wb_count = 0;
    return now - before;
}

/* tlbalt=N: see above. An entry is its base with the kind in the low bits (1, 2, 3; 0: empty) */
#define TLB_ALT_MAX 64
static int p_tlb_alt, tlb_alt_nb;
static uint32_t tlb_alt_at[8], tlb_alt[TLB_ALT_MAX][32][2];
static uint8_t tlb_alt_victim[TLB_ALT_MAX][32], tlb_alt_off[TLB_ALT_MAX][9][3];
static uint64_t stat_tlb_alt[TLB_ALT_MAX], stat_tlb_alt_here;
static void tlb_alt_init(const char *v)
{
    uint32_t x = 2463534242u;
    p_tlb_alt = atoi(v);
    if (p_tlb_alt > TLB_ALT_MAX)
	p_tlb_alt = TLB_ALT_MAX;
    for (const char *q = strchr(v, ':'); q && tlb_alt_nb < 8; q = strchr(q + 1, ':'))
	tlb_alt_at[tlb_alt_nb++] = (uint32_t) strtoul(q + 1, NULL, 16);
    for (int n = 0; n < TLB_ALT_MAX; n++)
	for (int r = 0; r < 9; r++)
	    for (int k = 0; k < 3; k++)
	    {
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		tlb_alt_off[n][r][k] = r ? (uint8_t) (x >> 27) : (uint8_t) (0x12850000u >> (12 + 4 * k) & 31u);
	    }
}
static void tlb_alt_access(uint32_t va, uint32_t base, int shift, uint64_t miss, uint64_t hit, int here_hit)
{
    int r = 0, kind = shift == 12 ? 0 : shift == 16 ? 1 : 2;
    uint32_t e = base | (uint32_t) (kind + 1);
    while (r < tlb_alt_nb && va >= tlb_alt_at[r])
	r++;
    stat_tlb_alt_here += here_hit ? hit : miss;
    for (int n = 0; n < p_tlb_alt; n++)
    {
	uint32_t set = ((va >> shift) + tlb_alt_off[n][r][kind]) & 31u, *t = tlb_alt[n][set];
	if (t[0] == e || t[1] == e)
	    stat_tlb_alt[n] += hit;
	else
	{
	    stat_tlb_alt[n] += miss;
	    t[tlb_alt_victim[n][set]] = e;
	    tlb_alt_victim[n][set] ^= 1;
	}
    }
}

static void tlb_flush_main(void)
{
    memset(tlb_alt, 0, sizeof tlb_alt);
    memset(utlb, 0, sizeof utlb);
    memset(tlb_main, 0, sizeof tlb_main);
    memset(tlb_victim, 0, sizeof tlb_victim);
    tlb_last_ivalid = tlb_last_dvalid = tlb_last_d2valid = 0;
}

/* gmmu= (guest-mmu): the what-if's state; the code is before insn_hook */
enum { GM_LD32 = 1, GM_LD8, GM_ST32, GM_ST8, GM_LD16, GM_ST16, GM_BLKR, GM_BLKW };
enum { GS_ALL, GS_OK, GS_OKBLK, GS_OFF, GS_PATCHED, GS_UNFILLED, GS_FAULT, GS_SLOW, GS_ALIGN, GS_MIRROR, GS_OTHER, GS_N };
static int p_gmmu, p_gm_big, gm_skip, gm_step;
static uint32_t gm_tlb = 108, gm_dtcm = 116, gm_lr, gm_host, gm_last, gm_ram, gm_dhost;
static uint64_t p_gm_fault = 1000, p_gm_page, gm_stat[GS_N];
static uint8_t gm_late = 0xff, gm_data;
static struct insn *gm_in;
static GHashTable *gm_ents, *gm_sites;	/* entry address -> kind | data << 8 | base << 16; the sites that are stub calls */
static inline int gm_guest(uint32_t va)
{
    return (gm_ram && va - gm_ram < 0x400000u) || (gm_dhost && va - gm_dhost < 0x4000u);
}

static void tlb_geom(uint32_t va, uint32_t *mask_out, int *shift_out, uint64_t *cost_out)
{
    if (p_gmmu && gm_guest(va))
    {
	*mask_out = p_gm_big ? 0xFFFF0000u : 0xFFFFF000u;
	*shift_out = p_gm_big ? 16 : 12;
	*cost_out = p_gm_page ? p_gm_page : p_tlb_page;
	return;
    }
    uint32_t mb = va >> 20;
    if (!tlb_mb[mb].split)
    {
	*mask_out = 0xFFF00000u;
	*shift_out = 20;
	*cost_out = p_tlb_sec;
	return;
    }
    uint32_t chunk = (va >> 16) & 15u;
    if ((tlb_mb[mb].small_mask >> chunk) & 1u)
    {
	*mask_out = 0xFFFFF000u;
	*shift_out = 12;
    }
    else
    {
	*mask_out = 0xFFFF0000u;
	*shift_out = 16;
    }
    *cost_out = tlb_mb[mb].in_sram ? p_tlb_spage : p_tlb_page;
}

static void itrace_tlb_mb(uint32_t mb)
{
    itrace_put(0xFFFFFFFDu, mb << 20 | (uint32_t) tlb_mb[mb].split << 17 | (uint32_t) tlb_mb[mb].in_sram << 16
	       | tlb_mb[mb].small_mask);
}

static void tlb_model_event(uint32_t va, uint32_t arg, uint32_t op)
{
    if (itrace_on && (op == 2 || op == 3))
    {
	itrace_flush_run();
	itrace_put(0xFFFFFFFDu, (va >> 20) << 20 | (op == 2 ? 1u << 17 | (arg & 0x1FFFFu) : 0u));
    }
    if (op == 2)
    {
	uint32_t mb = va >> 20;
	tlb_mb[mb].split = 1;
	tlb_mb[mb].small_mask = (uint16_t) (arg & 0xFFFFu);
	tlb_mb[mb].in_sram = (uint8_t) ((arg >> 16) & 1u);
	tlb_flush_main();
    }
    else if (op == 3)
    {
	uint32_t mb = va >> 20;
	tlb_mb[mb].split = 0;
	tlb_mb[mb].small_mask = 0;
	tlb_mb[mb].in_sram = 0;
	tlb_flush_main();
    }
}

static inline void tlb_access(struct insn *in, uint32_t va, int is_data)
{
    if (p_utlb)
    {
	int k = utlb_last[is_data];
	if (utlb[is_data][k].mask && (va & utlb[is_data][k].mask) == utlb[is_data][k].base)
	    return;
	for (k = 0; k < p_utlb; k++)
	    if (utlb[is_data][k].mask && (va & utlb[is_data][k].mask) == utlb[is_data][k].base)
	    {
		utlb_last[is_data] = k;
		return;
	    }
	uint32_t m;
	int sh;
	uint64_t c;
	tlb_geom(va, &m, &sh, &c);
	k = utlb_next[is_data];
	utlb_next[is_data] = (k + 1) % p_utlb;
	utlb[is_data][k].base = va & m;
	utlb[is_data][k].mask = m;
	utlb_last[is_data] = k;
	stat_utlb[is_data]++;
	if (utlb_pcs && is_data)
	{
	    uint64_t key = in->pc << 32 | (va & ~31u) | (sh == 12 ? 1u : sh == 16 ? 2u : 3u);
	    uint32_t h = (uint32_t) (key * 0x9E3779B97F4A7C15ull >> 44);
	    for (int n = 0; n < 64; n++, h = (h + 1) & (UTLB_PCS_N - 1))
		if (utlb_pcs[h].key == key || !utlb_pcs[h].key)
		{
		    utlb_pcs[h].key = key;
		    utlb_pcs[h].n++;
		    break;
		}
	}
    }
    else if (!is_data)
    {
	if (tlb_last_ivalid && (va & tlb_last_imask) == tlb_last_ibase)
	    return;
    }
    else
    {
	if (tlb_last_dvalid && (va & tlb_last_dmask) == tlb_last_dbase)
	    return;
	if (tlb_last_d2valid && (va & tlb_last_d2mask) == tlb_last_d2base)
	{
	    uint32_t b = tlb_last_dbase, m = tlb_last_dmask;
	    uint8_t v = tlb_last_dvalid;
	    tlb_last_dbase = tlb_last_d2base;
	    tlb_last_dmask = tlb_last_d2mask;
	    tlb_last_dvalid = 1;
	    tlb_last_d2base = b;
	    tlb_last_d2mask = m;
	    tlb_last_d2valid = v;
	    return;
	}
    }
    if (itrace_on && is_data)
    {
	/* perf/layout: a data access that reaches the main TLB, in its place among the fetches */
	itrace_flush_run();
	itrace_put(0xFFFFFFFEu, va);
    }
    uint32_t mask;
    int shift;
    uint64_t cost;
    tlb_geom(va, &mask, &shift, &cost);
    uint32_t base = va & mask;
    int set = (int) ((va >> shift) & 31u);
    if (p_tlb_alt)
    {
	int h = 0;
	for (int w = 0; w < 2; w++)
	    h |= tlb_main[set][w].valid && tlb_main[set][w].mask == mask && tlb_main[set][w].base == base;
	tlb_alt_access(va, base, shift, cost, shift == 20 ? p_utlb_sec : p_utlb_page, h);
    }
    for (int w = 0; w < 2; w++)
    {
	if (tlb_main[set][w].valid && tlb_main[set][w].mask == mask && tlb_main[set][w].base == base)
	{
	    if (p_utlb)
	    {
		uint64_t c = shift == 20 ? p_utlb_sec : p_utlb_page;
		stat_tlb_stall += c;
		in->tlbstall += c;
		stall_to(now + c, in);
	    }
	    if (!is_data)
	    {
		tlb_last_ibase = base;
		tlb_last_imask = mask;
		tlb_last_ivalid = 1;
	    }
	    else
	    {
		tlb_last_d2base = tlb_last_dbase;
		tlb_last_d2mask = tlb_last_dmask;
		tlb_last_d2valid = tlb_last_dvalid;
		tlb_last_dbase = base;
		tlb_last_dmask = mask;
		tlb_last_dvalid = 1;
	    }
	    return;
	}
    }
    /* TLB miss: hardware page table walk, fill main TLB round-robin */
    if (is_data)
    {
	stat_tlb_dmiss++;
	in->dtlb++;
    }
    else
    {
	stat_tlb_imiss++;
	in->itlb++;
    }
    uint64_t w = line_fill(in, cost);
    stat_tlb_stall += w;
    in->tlbstall += w;
    if (tlb_miss_map)
    {
	uint32_t key = base | (shift == 12 ? 1u : shift == 16 ? 2u : 3u);
	gpointer k = GUINT_TO_POINTER(key);
	g_hash_table_insert(tlb_miss_map, k, GUINT_TO_POINTER(GPOINTER_TO_UINT(g_hash_table_lookup(tlb_miss_map, k)) + 1));
    }
    int v = tlb_victim[set];
    tlb_victim[set] = (uint8_t) (v ^ 1);
    tlb_main[set][v].base = base;
    tlb_main[set][v].mask = mask;
    tlb_main[set][v].valid = 1;
    tlb_last_ivalid = tlb_last_dvalid = tlb_last_d2valid = 0;
    if (!is_data)
    {
	tlb_last_ibase = base;
	tlb_last_imask = mask;
	tlb_last_ivalid = 1;
    }
    else
    {
	tlb_last_dbase = base;
	tlb_last_dmask = mask;
	tlb_last_dvalid = 1;
    }
}

static uint64_t p_scatter, scatter_count, scatter_last;
static int scatter_seen;

static void store_miss(struct insn *in, uint64_t addr, uint64_t wcost)
{
    wb_retire();
    /* The next word of the same STM joins the newest entry */
    if (wb_count && wb_last_insn == in && addr == wb_last_addr + 4 && wb_last_words < (int) p_entry &&
	wb_done[wb_count - 1] > now)
    {
	wb_done[wb_count - 1] += wcost == p_write ? p_word : 1;
	if (bus_free < wb_done[wb_count - 1])
	    bus_free = wb_done[wb_count - 1];
	wb_last_addr = addr;
	wb_last_words++;
	return;
    }
    if (wb_count == 4)
    {
	uint64_t before = now;
	stall_to(wb_done[0], in);
	stat_wbstall += now - before;
	in->wstall += now - before;
	wb_retire();
    }
    uint64_t start = now;
    if (wb_count && wb_done[wb_count - 1] > start)
	start = wb_done[wb_count - 1];
    if (bus_free > start)
	start = bus_free;
    /* Compare entry starts. Sequential STMs up to 8 words apart keep burst throughput.
     * Only the bus pays this cost. CPU time advances through the existing buffer stalls. */
    if (p_scatter && !IS_FAST(addr) && !(addr >= dfast_lo && addr < dfast_hi))
    {
	uint64_t stride = addr > scatter_last ? addr - scatter_last : scatter_last - addr;
	if (scatter_seen && stride > (1u << LINE_SHIFT))
	{
	    wcost += p_scatter;
	    scatter_count++;
	}
	scatter_seen = 1;
	scatter_last = addr;
    }
    if (p_first && !IS_FAST(addr) && !(addr >= dfast_lo && addr < dfast_hi))
    {
	int b = addr >> 11 & 3;
	if (row_change(addr) && row_used[b] + p_rowgap > start)
	{
	    start = row_used[b] + p_rowgap;
	    stat_rowwrite++;
	}
	row_used[b] = start + wcost;
    }
    wb_done[wb_count++] = start + wcost;
    bus_free = start + wcost;
    wb_last_insn = in;
    wb_last_addr = addr;
    wb_last_words = 1;
}

static int in_dfast(uint64_t a)
{
    return a >= dfast_lo && a < dfast_hi;
}

static int p_ctx;
static const char *ctx_syms_path, *ctx_map_path;
static uint64_t ctx_cpsr_addr[2];	/* the two guest CPSR words (0 = not found yet) */
static void ctx_cpsr_store(int k, uint32_t v);

static inline void vcpu_mem_access(struct insn *in, int store, uint64_t vaddr)
{
    int set, way;
    if (store && jit_dirty && vaddr >= jit_lo && vaddr < jit_hi)
	jit_dirty[(vaddr - jit_lo) >> LINE_SHIFT] = 1;
    if (!counting)
	return;
    if (p_tlb)
	tlb_access(in, (uint32_t) vaddr, 1);
    if ((vaddr >> LINE_SHIFT) == last_dline)
    {
	set = last_dset;
	way = last_dway;
    }
    else if ((way = cache_find(&dcache, vaddr, &set)) >= 0)
    {
	last_dline = vaddr >> LINE_SHIFT;
	last_dset = set;
	last_dway = way;
    }
    if (p_first && vaddr >> LINE_SHIFT == dstream_line && way >= 0)
    {
	uint64_t before = now;
	stall_to(dstream_t + p_beat * (vaddr >> 2 & 7), in);	/* (its line is still coming in) */
	in->dstall += now - before;
    }
    if (store)
    {
	if (dfast_hi && p_dwt && in_dfast(vaddr))
	{
	    stat_dfast++;
	    store_miss(in, vaddr, p_dwrite);	/* write-through: the buffer takes every store */
	}
	else if (way >= 0)
	    dcache.dirty[set * dcache.ways + way] = 1;
	else
	{
	    stat_smiss++;
	    in->smiss++;
	    if (p_causes)
	    {
		gpointer k = GUINT_TO_POINTER(((uint32_t) vaddr >> LINE_SHIFT) + 1);
		g_hash_table_insert(sline_miss, k, GUINT_TO_POINTER(GPOINTER_TO_UINT(g_hash_table_lookup(sline_miss, k)) + 1));
	    }
	    store_miss(in, vaddr, p_write);
	}
    }
    else
    {
	prev_loaded = 1;
	if (way < 0)
	{
	    int fast = IS_FAST(vaddr);
	    uint64_t w;
	    stat_dmiss++;
	    in->dmiss++;
	    stat_fast_dfill += fast;
	    if (p_first && !fast && !in_dfast(vaddr))
	    {
		dstream_t = line_stream(in, vaddr, vaddr >> 2 & 7, 0);
		dstream_line = vaddr >> LINE_SHIFT;
		w = stream_stall;
	    }
	    else
		w = line_fill(in, in_dfast(vaddr) ? p_dfill : fast ? p_fast_fill : p_fill);
	    in->dstall += w;
	    if (p_pages)
		page_count((uint32_t) vaddr >> 12, w, 0);
	    if (p_dlines)
	    {
		gpointer k = GUINT_TO_POINTER(((uint32_t) vaddr >> LINE_SHIFT) + 1);
		line_count(p_wpages == 2 ? dline_interval : dline_miss, k, 1);
	    }
	    last_dline = ~(uint64_t) 0;	/* (the fill may take out the remembered line) */
	    if (cache_fill(&dcache, vaddr, set))
		bus_free += p_writeback;
	}
    }
}

static void vcpu_mem_model(struct insn *in, qemu_plugin_meminfo_t info, uint64_t vaddr)
{
    vcpu_mem_access(in, qemu_plugin_mem_is_store(info), vaddr);
}

/* gmmu=: a data access inside a stub the design has no call of (1), or one that takes the first word's place */
static int gm_mem(struct insn *in, int store, uint32_t va)
{
    if (gm_skip == 1)
    {
	if (va == gm_host)
	{
	    vcpu_mem_access(gm_in, store, va);
	    if (!store && counting)
		pending_rd = gm_data;	/* (its result is ready a cycle after the next instruction's start) */
	}
	return 1;
    }
    if (gm_step == 1)
	vcpu_mem_access(in, gm_skip == 3, gm_host);
    return 1;
}

static void vcpu_mem(unsigned int vcpu, qemu_plugin_meminfo_t info, uint64_t vaddr, void *udata)
{
    if (((struct insn *) udata)->wrange && wi_removed(((struct insn *) udata)->wcls))
	return;   /* (wi=: a word left out; its vcpu_insn ran first and refreshed the class) */
    if (gm_skip && gm_mem(udata, qemu_plugin_mem_is_store(info), (uint32_t) vaddr))
	return;
    vcpu_mem_model(udata, info, vaddr);
    /* ctx: a store into a guest CPSR word (after the model: the store's own stalls belong to the old context) */
    if (p_ctx && qemu_plugin_mem_is_store(info))
    {
	int k = vaddr == ctx_cpsr_addr[0] ? 0 : vaddr == ctx_cpsr_addr[1] ? 1 : -1;
	if (k >= 0 && ctx_cpsr_addr[k])
	{
	    qemu_plugin_mem_value v = qemu_plugin_mem_get_value(info);
	    if (v.type == QEMU_PLUGIN_MEM_VALUE_U32)
		ctx_cpsr_store(k, v.data.u32);
	}
    }
}

static void vcpu_insn(unsigned int vcpu, void *udata);

static struct qemu_plugin_register *gm_regs[16];	/* (gmmu=) */
static void read_r012(uint32_t *r)
{
    struct qemu_plugin_register *h[3] = { reg_r0, reg_r1, reg_r2 };
    for (int i = 0; i < 3; i++)
    {
	GByteArray *buf = g_byte_array_new();
	r[i] = 0;
	if (h[i] && qemu_plugin_read_register(h[i], buf) == 4)
	    memcpy(&r[i], buf->data, 4);
	g_byte_array_free(buf, TRUE);
    }
}

#include "present_observer.h"

/* perf/sram-rank wpages=1: the page and line counts as they stand at the first frame mark, taken off at the exit */
static void wpages_snap(void)
{
    if (p_pages && ipage_miss)
    {
	ipage_miss0 = g_memdup2(ipage_miss, sizeof(uint32_t) << 20);
	dpage_miss0 = g_memdup2(dpage_miss, sizeof(uint32_t) << 20);
	ipage_stall0 = g_memdup2(ipage_stall, sizeof(uint64_t) << 20);
	dpage_stall0 = g_memdup2(dpage_stall, sizeof(uint64_t) << 20);
    }
    if (p_dlines && dline_miss)
    {
	GHashTableIter it;
	gpointer k, v;
	dline_miss0 = g_hash_table_new(g_direct_hash, g_direct_equal);
	g_hash_table_iter_init(&it, dline_miss);
	while (g_hash_table_iter_next(&it, &k, &v))
	    g_hash_table_insert(dline_miss0, k, v);
    }
}

/* Keep complete intervals. Discard warmup at the first mark and leave the trailing interval unmerged. */
static void wpages_fold(int first)
{
    GHashTableIter it;
    gpointer key, value;
    if (page_interval)
    {
	if (!first)
	{
	    g_hash_table_iter_init(&it, page_interval);
	    while (g_hash_table_iter_next(&it, &key, &value))
	    {
		uint32_t pg = GPOINTER_TO_UINT(key);
		const struct page_counts *count = value;
		ipage_miss[pg] += count->imiss;
		dpage_miss[pg] += count->dmiss;
		ipage_stall[pg] += count->istall;
		dpage_stall[pg] += count->dstall;
	    }
	}
	g_hash_table_remove_all(page_interval);
    }
    if (dline_interval)
    {
	if (!first)
	{
	    g_hash_table_iter_init(&it, dline_interval);
	    while (g_hash_table_iter_next(&it, &key, &value))
		line_count(dline_miss, key, GPOINTER_TO_UINT(value));
	}
	g_hash_table_remove_all(dline_interval);
    }
}

/* The first instruction of the fastmark= function: r0 = va, r1 = length/arg, r2 = 0 clear / 1 mark / 2..3 TLB split */
static void vcpu_fastmark_insn(unsigned int vcpu, void *udata)
{
    uint32_t r[3];
    read_r012(r);
    if (r[2] <= 1)
    {
	if (r[1])
	    fast_range(r[0], (uint64_t) r[0] + r[1], r[2] != 0);
	stat_fastmark++;
    }
    else if (p_tlb && r[2] <= 3)
	tlb_model_event(r[0], r[1], r[2]);
    vcpu_insn(vcpu, udata);
}

/* dec12-calib: the first instruction of the profclock= function: r0 = where the clock's value goes */
static void vcpu_profclock_insn(unsigned int vcpu, void *udata)
{
    uint32_t r[3], v;
    struct insn *in = udata;
    read_r012(r);
    if (counting)
    {
	now += p_clockcost / 2;
	in->cycles += p_clockcost / 2;
    }
    v = (uint32_t) now;
    GByteArray *b = g_byte_array_new();
    g_byte_array_append(b, (const guint8 *) &v, 4);
    if (!qemu_plugin_write_memory_vaddr(r[0], b))
    {
	fprintf(stderr, "arm926: cannot write the profclock box\n");
	abort();
    }
    g_byte_array_free(b, TRUE);
    if (counting)
    {
	now += p_clockcost - p_clockcost / 2;
	in->cycles += p_clockcost - p_clockcost / 2;
	stat_profclock++;
    }
    vcpu_insn(vcpu, udata);
}

/* The first instruction of the inval= function: r0 = start, r1 = length of what was written */
static void vcpu_inval_insn(unsigned int vcpu, void *udata)
{
    uint32_t r[2] = { 0, 0 };
    struct qemu_plugin_register *h[2] = { reg_r0, reg_r1 };
    for (int i = 0; i < 2; i++)
    {
	GByteArray *buf = g_byte_array_new();
	if (h[i] && qemu_plugin_read_register(h[i], buf) == 4)
	    memcpy(&r[i], buf->data, 4);
	g_byte_array_free(buf, TRUE);
    }
    if (jit_dirty && r[1])
    {
	uint64_t lo = r[0], hi = (uint64_t) r[0] + r[1];
	if (lo < jit_lo)
	    lo = jit_lo;
	if (hi > jit_hi)
	    hi = jit_hi;
	for (uint64_t a = lo & ~31ull; a < hi; a += 32)
	    jit_dirty[(a - jit_lo) >> LINE_SHIFT] = 0;
    }
    if (wi_n && r[1])
	wi_scan(r[0], r[1]);
    if (p_gmmu)	/* (code written: the sites in it are new ones) */
	for (uint32_t a = (r[0] + 3) & ~3u; a < r[0] + r[1]; a += 4)
	    g_hash_table_remove(gm_sites, GUINT_TO_POINTER(a + 4));
    vcpu_insn(vcpu, udata);
}

static void tb_vcpu_init(unsigned int vcpu_index);

static void vcpu_init(qemu_plugin_id_t id, unsigned int vcpu_index)
{
    GArray *regs = qemu_plugin_get_registers();
    for (guint i = 0; i < regs->len; i++)
    {
	qemu_plugin_reg_descriptor *r = &g_array_index(regs, qemu_plugin_reg_descriptor, i);
	if (r->name[0] == 'r' && r->name[1] >= '0' && r->name[1] <= '9' && atoi(r->name + 1) < 16)
	    gm_regs[atoi(r->name + 1)] = r->handle;
	else if (!strcmp(r->name, "lr"))
	    gm_regs[14] = r->handle;
	if (!strcmp(r->name, "r0"))
	    reg_r0 = r->handle;
	else if (!strcmp(r->name, "r1"))
	    reg_r1 = r->handle;
	else if (!strcmp(r->name, "r2"))
	    reg_r2 = r->handle;
    }
    g_array_free(regs, TRUE);
    tb_vcpu_init(vcpu_index);
}

/* fsplit: at a frame mark, add what every instruction did since the last mark to the ended frame's class
 * (first = the first mark: nothing ended, only take the snapshot) */
static void fsplit_fold(int first)
{
    uint64_t st[5] = { stat_imiss, stat_dmiss, stat_smiss, stat_wbstall, stat_fill_wait };
    int cls = 0;

    if (!first)
    {
	uint64_t fi = stat_insns - g_array_index(frame_insns, uint64_t, frame_insns->len - 1);
	uint64_t fc = now - g_array_index(frame_cycles, uint64_t, frame_cycles->len - 1);
	cls = fi > p_fsplit;
	g_array_append_val(class_frames[cls], fc);
	g_array_append_val(class_frame_insns[cls], fi);
	for (int k = 0; k < 5; k++)
	    class_stat[cls][k] += st[k] - fs_stat[k];
    }
    for (int k = 0; k < 5; k++)
	fs_stat[k] = st[k];
    for (guint i = 0; i < all_insns->len; i++)
    {
	struct insn *q = g_ptr_array_index(all_insns, i);
	if (!first)
	{
	    q->c_count[cls] += q->count - q->f_count;
	    q->c_cycles[cls] += q->cycles - q->f_cycles;
	    q->c_imiss[cls] += q->imiss - q->f_imiss;
	    q->c_dmiss[cls] += q->dmiss - q->f_dmiss;
	}
	q->f_count = q->count;
	q->f_cycles = q->cycles;
	q->f_imiss = q->imiss;
	q->f_dmiss = q->dmiss;
    }
}

static void fsplit_write(int cls)
{
    char *path = g_strconcat(out_path, cls ? ".heavy" : ".light", NULL);
    FILE *f = fopen(path, "w");
    uint64_t cyc = 0, ins = 0;

    g_free(path);
    if (!f)
	return;
    for (guint i = 0; i < class_frames[cls]->len; i++)
    {
	cyc += g_array_index(class_frames[cls], uint64_t, i);
	ins += g_array_index(class_frame_insns[cls], uint64_t, i);
    }
    fprintf(f, "model fill %" PRIu64 " write %" PRIu64 " word %" PRIu64 " writeback %" PRIu64 " repl %d ibase %" PRIu64
	    " imap %d\n", p_fill, p_write, p_word, p_writeback, p_repl, ibase, imap_len);
    fprintf(f, "cycles %" PRIu64 " instructions %" PRIu64 " imiss %" PRIu64 " dmiss %" PRIu64
	    " storemiss %" PRIu64 " wbstall %" PRIu64 " fillwait %" PRIu64 "\n",
	    cyc, ins, class_stat[cls][0], class_stat[cls][1], class_stat[cls][2], class_stat[cls][3],
	    class_stat[cls][4]);
    fprintf(f, "frames");
    for (guint i = 0; i < class_frames[cls]->len; i++)
	fprintf(f, " %" PRIu64, g_array_index(class_frames[cls], uint64_t, i));
    fprintf(f, "\nframe_insns");
    for (guint i = 0; i < class_frame_insns[cls]->len; i++)
	fprintf(f, " %" PRIu64, g_array_index(class_frame_insns[cls], uint64_t, i));
    fprintf(f, "\npcs\n");
    for (guint i = 0; i < all_insns->len; i++)
    {
	struct insn *in = g_ptr_array_index(all_insns, i);
	if (in->c_count[cls])
	    fprintf(f, "%" PRIx64 " %" PRIu64 " %" PRIu64 "\n", in->pc, in->c_count[cls], in->c_cycles[cls]);
    }
    fclose(f);
    /* the class's cache misses per instruction (FILE.misses' format) */
    path = g_strconcat(out_path, cls ? ".heavy" : ".light", ".misses", NULL);
    f = fopen(path, "w");
    g_free(path);
    if (!f)
	return;
    fprintf(f, "pc imiss dmiss stale\n");
    for (guint i = 0; i < all_insns->len; i++)
    {
	struct insn *in = g_ptr_array_index(all_insns, i);
	if (in->c_imiss[cls] || in->c_dmiss[cls])
	    fprintf(f, "%" PRIx64 " %" PRIu64 " %" PRIu64 " 0\n", in->pc, in->c_imiss[cls], in->c_dmiss[cls]);
    }
    fclose(f);
}


/* ---- dec05 cpuprof: the guest-context profile (ctxsyms= ...; the header has the rules) ------------------------
 * Every counted instruction belongs to a segment: a stretch of one host function (or of one translated block) run
 * for one guest CPU in one guest context. A segment's instructions, cycles and cache misses are added to the entry
 * (cpu, context, owner, function), owner = the translated block the code is in or was called from (its P; code run
 * before any block is 0). Contexts: bits 12-7 the class of the interrupt that last woke this CPU from a halt (63:
 * none yet), bits 5-0 0 = thread level, else 1 + the class of the interrupt being served, from its entry to the
 * return to USR / SYS mode (class = the lowest bit of IE & IF when the handler's first block ran; 63 = not known:
 * IRQ mode reached without an entry), bit 6 "this interrupt found the CPU halted"; at thread level bit 6 marks an
 * idle tail: the stretch from a wake interrupt's return to the next interrupt when that one found the CPU halted
 * again (the SDK's "wake the waiting thread, it looks, it sleeps again").
 * The entries of each frame are added to the frame's class at its end (fsplit). Events are entries too, with a CE_*
 * in place of the function and a count of 1. */
#define CF_BLK 0x10u		/* + cpu: a translated block's code */
#define CF_ARENA 0x12u		/* + cpu: arena code outside the blocks of ctxmap (per-site thunks; blocks dead at the end) */
#define CE_IRQ 0x20u		/* an interrupt entry: owner = the guest pc interrupted */
#define CE_RESUME 0x21u		/* a return into IRQ mode without an entry (a thread resumed inside its interrupt tail) */
#define CE_ENTRY 0x22u		/* a block's body entered: owner = the block */
#define CE_LEAVE 0x23u		/* IRQ mode left to USR / SYS mode */
struct ctx_ent
{
    uint64_t k1;		/* owner << 32 | function */
    uint32_t k2;		/* cpu << 16 | context */
    uint32_t stamp;		/* 1 + the frame it was last touched in */
    uint64_t f[4];		/* this frame: instructions, cycles, I-misses, D-misses */
    uint64_t c[2][4];		/* the classes' sums */
};
static struct ctx_ent *ctx_ents;
static uint32_t ctx_n, ctx_cap, *ctx_slots, ctx_nslots, ctx_frame = 1;
static GArray *ctx_touched;
static uint64_t ctx_probe_addr, ctx_irqfn_addr, ctx_irqfn_addr2, ctx_irqfn_addr3;   /* (dec05 irq: ctxirqfn2= / ctxirqfn3=, the entry's other callers) */
static uint32_t o_cpsr = 68, o_arm7, o_iep, o_noods, o_halted, o_usr13, o_r13 = 52, o_bank, o_nextpc;
static uint64_t ctx_st[2];
static uint32_t *ctx_sym;	/* the functions' addresses, ascending */
static int ctx_nsym;
static uint32_t ctx_arena[2][2];	/* each CPU's block area [lo, hi) */
static uint32_t *ctx_blk;	/* the blocks: P, end; by P */
static int ctx_nblk;
static struct { uint32_t mode, irq, cls, wake, ep, resolve, entry; } gc[2] = { { 0, 0, 62, 0, 63, 0, 0 }, { 0, 0, 62, 0, 63, 0, 0 } };
static GHashTable *ctx_frames[2];	/* user sp at an interrupt entry -> 1 + (cls | wake << 8) */
static int seg_on, seg_cpu;
static uint32_t seg_func, seg_owner, seg_last_blk;
static uint64_t seg_now0, seg_insns0, seg_im0, seg_dm0;
struct ctx_pend { uint32_t owner, func, cpu, frame; uint64_t v[4]; };
static GArray *ctx_frame_cls;	/* by frame number (ctx_frame): its class once it ended, 255 = not counted */
static GArray *ctx_frame_sum;	/* by frame number: the instructions the rows got (checked against the frame's own count) */
static GArray *ctx_pend;
static int pend_on, pend_cpu = -1;
static GArray *ctx_cand[2];	/* a thread-level stretch after a wake interrupt's return: idle tail or work? */
static int cand_on[2];
#define CTX_CAND_MAX 20000
static void cand_commit(int k, int idle);
static uint32_t irqfn_halt[2], irqfn_pc[2];
static uint64_t ctx_stat_entries, ctx_stat_resumes, ctx_stat_unknown, ctx_stat_nested;

static uint32_t ctx_rd(uint64_t a, int n)
{
    static GByteArray *buf;
    uint32_t v = 0;
    if (!buf)
	buf = g_byte_array_new();
    g_byte_array_set_size(buf, 0);
    if (a && qemu_plugin_read_memory_vaddr(a, buf, n) && buf->len == (guint) n)
	memcpy(&v, buf->data, n);
    return v;
}

static uint32_t ctx_val(int k)
{
    return (gc[k].ep & 63) << 7 | (gc[k].irq ? (gc[k].wake & 1) << 6 | ((gc[k].cls + 1) & 63) : 0);
}

static struct ctx_ent *ctx_get(uint64_t k1, uint32_t k2)
{
    uint64_t h = (k1 * 0x9E3779B97F4A7C15ull) ^ ((uint64_t) k2 * 0xC2B2AE3D27D4EB4Full);
    if (ctx_n * 2 >= ctx_nslots)
    {
	uint32_t ns = ctx_nslots ? ctx_nslots * 2 : 1u << 16;
	uint32_t *sl = g_new0(uint32_t, ns);
	for (uint32_t i = 0; i < ctx_n; i++)
	{
	    uint64_t hh = (ctx_ents[i].k1 * 0x9E3779B97F4A7C15ull) ^ ((uint64_t) ctx_ents[i].k2 * 0xC2B2AE3D27D4EB4Full);
	    uint32_t j = (uint32_t) (hh >> 20) & (ns - 1);
	    while (sl[j])
		j = (j + 1) & (ns - 1);
	    sl[j] = i + 1;
	}
	g_free(ctx_slots);
	ctx_slots = sl;
	ctx_nslots = ns;
    }
    uint32_t j = (uint32_t) (h >> 20) & (ctx_nslots - 1);
    while (ctx_slots[j])
    {
	struct ctx_ent *e = &ctx_ents[ctx_slots[j] - 1];
	if (e->k1 == k1 && e->k2 == k2)
	    return e;
	j = (j + 1) & (ctx_nslots - 1);
    }
    if (ctx_n == ctx_cap)
    {
	ctx_cap = ctx_cap ? ctx_cap * 2 : 1u << 15;
	ctx_ents = g_renew(struct ctx_ent, ctx_ents, ctx_cap);
    }
    struct ctx_ent *e = &ctx_ents[ctx_n];
    memset(e, 0, sizeof *e);
    e->k1 = k1;
    e->k2 = k2;
    ctx_slots[j] = ++ctx_n;
    return e;
}

static void ctx_add(int cpu, uint32_t cv, uint32_t owner, uint32_t func, const uint64_t *v)
{
    struct ctx_ent *e = ctx_get((uint64_t) owner << 32 | func, (uint32_t) cpu << 16 | cv);
    if (e->stamp != ctx_frame)
    {
	uint32_t i = (uint32_t) (e - ctx_ents);
	e->stamp = ctx_frame;
	g_array_append_val(ctx_touched, i);
    }
    for (int i = 0; i < 4; i++)
	e->f[i] += v[i];
    if (func < CE_IRQ || func > CE_LEAVE)
	g_array_index(ctx_frame_sum, uint64_t, ctx_frame) += v[0];
}

/* the same for a segment that was held in a list since frame `frame` (it may have ended meanwhile) */
static void ctx_add_at(int cpu, uint32_t cv, uint32_t owner, uint32_t func, const uint64_t *v, uint32_t frame)
{
    if (frame == ctx_frame)
	ctx_add(cpu, cv, owner, func, v);
    else
    {
	uint8_t cls = g_array_index(ctx_frame_cls, uint8_t, frame);
	if (cls < 2)
	{
	    struct ctx_ent *e = ctx_get((uint64_t) owner << 32 | func, (uint32_t) cpu << 16 | cv);
	    for (int i = 0; i < 4; i++)
		e->c[cls][i] += v[i];
	    g_array_index(ctx_frame_sum, uint64_t, frame) += v[0];
	}
    }
}

static void ctx_event(int cpu, uint32_t owner, uint32_t ev)
{
    static const uint64_t one[4] = { 1, 0, 0, 0 };
    if (counting)
	ctx_add(cpu, ctx_val(cpu), owner, ev, one);
}

/* the segment so far into its entry (or the pending list), a new one from here */
static void seg_flush(void)
{
    uint64_t v[4] = { stat_insns - seg_insns0, now - seg_now0, stat_imiss - seg_im0, stat_dmiss - seg_dm0 };
    if (seg_on && (v[0] | v[1]))
    {
	if (pend_on)
	{
	    struct ctx_pend q = { seg_owner, seg_func, (uint32_t) seg_cpu, ctx_frame, { v[0], v[1], v[2], v[3] } };
	    g_array_append_val(ctx_pend, q);
	}
	else if (cand_on[seg_cpu])
	{
	    struct ctx_pend q = { seg_owner, seg_func, (uint32_t) seg_cpu, ctx_frame, { v[0], v[1], v[2], v[3] } };
	    g_array_append_val(ctx_cand[seg_cpu], q);
	    if (ctx_cand[seg_cpu]->len > CTX_CAND_MAX)
		cand_commit(seg_cpu, 0);	/* too long for an idle tail: thread work */
	}
	else
	    ctx_add(seg_cpu, ctx_val(seg_cpu), seg_owner, seg_func, v);
    }
    seg_insns0 = stat_insns;
    seg_now0 = now;
    seg_im0 = stat_imiss;
    seg_dm0 = stat_dmiss;
}

/* CPU k's thread-level stretch since a wake interrupt's return is over: an idle tail (the next interrupt found the
 * CPU halted again and nothing else interrupted the stretch: context ep | 0x40) or thread work (context ep | 0) */
static void cand_commit(int k, int idle)
{
    uint32_t cv = (gc[k].ep & 63) << 7 | (idle ? 0x40 : 0);
    cand_on[k] = 0;
    for (guint i = 0; i < ctx_cand[k]->len; i++)
    {
	struct ctx_pend *q = &g_array_index(ctx_cand[k], struct ctx_pend, i);
	ctx_add_at(k, cv, q->owner, q->func, q->v, q->frame);
    }
    g_array_set_size(ctx_cand[k], 0);
}

/* the class of the interrupt frame CPU k is in, once its bank is swapped (at its next block, or when the pending
 * list is closed) */
static void ctx_resolve(int k)
{
    uint64_t st = ctx_st[k];
    uint32_t bank = ctx_rd(st + o_bank, 1);
    uint32_t sp = ctx_rd(st + ((bank == 0x10 || bank == 0x1F) ? o_r13 : o_usr13), 4);
    seg_flush();
    if (gc[k].entry)
    {
	uint32_t iep = ctx_rd(st + o_iep, 4);
	if (cand_on[k])
	    cand_commit(k, irqfn_halt[k] != 0);
	uint32_t m = ctx_rd(iep, 4) & ctx_rd(iep + 8, 4);
	gc[k].cls = m ? (uint32_t) __builtin_ctz(m) : 61;
	gc[k].wake = irqfn_halt[k] != 0;
	if (gc[k].wake)
	    gc[k].ep = gc[k].cls;
	g_hash_table_insert(ctx_frames[k], GUINT_TO_POINTER(sp), GUINT_TO_POINTER(1 + (gc[k].cls | gc[k].wake << 8)));
	ctx_stat_entries++;
	ctx_event(k, irqfn_pc[k], CE_IRQ);
    }
    else
    {
	uint32_t f = GPOINTER_TO_UINT(g_hash_table_lookup(ctx_frames[k], GUINT_TO_POINTER(sp)));
	if (f)
	{
	    gc[k].cls = (f - 1) & 0xFF;
	    gc[k].wake = (f - 1) >> 8;
	}
	else
	{
	    gc[k].cls = 62;
	    gc[k].wake = 0;
	    ctx_stat_unknown++;
	}
	ctx_stat_resumes++;
	ctx_event(k, 0, CE_RESUME);
    }
    gc[k].entry = gc[k].resolve = 0;
}

static void pend_commit(void)
{
    int k = pend_cpu;
    if (counting)
	seg_flush();		/* (the segment so far belongs to the list) */
    pend_on = 0;
    if (k >= 0 && gc[k].resolve)
	ctx_resolve(k);
    for (guint i = 0; i < ctx_pend->len; i++)
    {
	struct ctx_pend *q = &g_array_index(ctx_pend, struct ctx_pend, i);
	int c = k >= 0 ? k : (int) q->cpu;
	ctx_add_at(c, ctx_val(c), q->owner, q->func, q->v, q->frame);
    }
    g_array_set_size(ctx_pend, 0);
    pend_cpu = -1;
}

/* a store of v into CPU k's CPSR word */
static void ctx_cpsr_store(int k, uint32_t v)
{
    uint32_t m = v & 0x1F, was = gc[k].mode;
    gc[k].mode = m;
    if (m == 0x12 && pend_on)
    {
	/* an interrupt entry (the only store of mode IRQ between ctxirqfn and the next block) */
	if (gc[k].irq && was == 0x12)
	    ctx_stat_nested++;
	gc[k].irq = 1;
	gc[k].cls = 62;
	gc[k].wake = 0;
	gc[k].resolve = gc[k].entry = 1;
	pend_cpu = k;
	return;
    }
    if (m == was)
	return;
    if (m == 0x12)
    {
	if (gc[k].irq)
	    return;		/* back from a few instructions in SVC inside the handler */
	if (counting)
	    seg_flush();
	gc[k].irq = 1;
	gc[k].cls = 62;
	gc[k].wake = 0;
	gc[k].resolve = 1;
	gc[k].entry = 0;
    }
    else if (m == 0x10 || m == 0x1F)
    {
	if (gc[k].irq)
	{
	    if (counting)
		seg_flush();
	    ctx_event(k, 0, CE_LEAVE);
	    if (cand_on[k])
		cand_commit(k, 0);
	    cand_on[k] = counting && gc[k].wake;
	}
	gc[k].irq = 0;
	gc[k].resolve = gc[k].entry = 0;
    }
    /* SVC and the other modes: the classification stays (the SDK's context save runs a few instructions in SVC) */
}

/* the first instruction of ctxprobe (r0 = an interp_cpu_t): the CPUs' state blocks */
static void ctx_probe(void)
{
    uint32_t r[3];
    if (ctx_st[0] && ctx_st[1])
	return;
    read_r012(r);
    int k = ctx_rd((uint64_t) r[0] + o_arm7, 4) ? 1 : 0;
    if (!ctx_st[k])
    {
	ctx_st[k] = r[0];
	ctx_cpsr_addr[k] = (uint64_t) r[0] + o_cpsr;
	gc[k].mode = ctx_rd(ctx_cpsr_addr[k], 4) & 0x1F;
	gc[k].irq = gc[k].mode == 0x12;
    }
}

/* the first instruction of ctxirqfn: an interrupt may be entered; what follows is kept apart until the next block */
static void ctx_irqfn(void)
{
    if (pend_on)
	pend_commit();
    if (counting)
	seg_flush();
    pend_on = 1;
    pend_cpu = -1;
    for (int k = 0; k < 2; k++)
	if (ctx_st[k])
	{
	    irqfn_halt[k] = ctx_rd((uint64_t) ctx_rd(ctx_st[k] + o_noods, 4) + o_halted, 1);
	    irqfn_pc[k] = ctx_rd(ctx_st[k] + o_nextpc, 4);
	}
}

/* before the first counted frame: the state only */
static inline void ctx_insn_pre(struct insn *in)
{
    int k = in->cblk - 1;
    if (pend_on)
	pend_commit();
    if (gc[k].resolve && ctx_st[k])
	ctx_resolve(k);
}

/* in vcpu_insn, after the previous instruction's last cycles: which segment is this instruction in */
static inline void ctx_insn(struct insn *in)
{
    uint32_t owner = in->cown ? in->cown : seg_last_blk;
    if (in->cfunc != seg_func || owner != seg_owner || !seg_on)
    {
	seg_flush();
	seg_on = 1;
	if (in->cblk)
	{
	    int k = in->cblk - 1;
	    if (pend_on)
		pend_commit();
	    if (gc[k].resolve && ctx_st[k])
		ctx_resolve(k);
	    seg_cpu = k;
	}
	seg_func = in->cfunc;
	seg_owner = owner;
    }
    if (in->cown)
    {
	seg_last_blk = in->cown;
	if (in->centry)
	    ctx_event(seg_cpu, in->cown, CE_ENTRY);
    }
}

/* a frame ended: its entries into its class */
static void ctx_fold(int cls, int first)
{
    if (!first)
    {
	seg_flush();
	for (guint i = 0; i < ctx_touched->len; i++)
	{
	    struct ctx_ent *e = &ctx_ents[g_array_index(ctx_touched, uint32_t, i)];
	    for (int j = 0; j < 4; j++)
	    {
		e->c[cls][j] += e->f[j];
		e->f[j] = 0;
	    }
	}
    }
    else
    {
	/* the first mark: what ran before it is no frame (with lcd=device the model counts from the first present
	 * sample, tools/calc_speed/present_observer.h, so there are rows already: drop them) */
	for (guint i = 0; i < ctx_touched->len; i++)
	{
	    struct ctx_ent *e = &ctx_ents[g_array_index(ctx_touched, uint32_t, i)];
	    memset(e->f, 0, sizeof e->f);
	}
	seg_insns0 = stat_insns;
	seg_now0 = now;
	seg_im0 = stat_imiss;
	seg_dm0 = stat_dmiss;
	seg_on = 0;
	ctx_stat_entries = ctx_stat_resumes = ctx_stat_unknown = ctx_stat_nested = 0;
    }
    {
	uint8_t c = first ? 255 : (uint8_t) cls;
	uint64_t z = 0;
	g_array_index(ctx_frame_cls, uint8_t, ctx_frame) = c;
	c = 255;
	g_array_append_val(ctx_frame_cls, c);
	g_array_append_val(ctx_frame_sum, z);
    }
    g_array_set_size(ctx_touched, 0);
    ctx_frame++;
}

static void ctx_translate(struct insn *in)
{
    uint32_t pc = (uint32_t) in->pc;
    in->cown = 0;
    in->cblk = in->centry = 0;
    for (int k = 0; k < 2; k++)
	if (pc >= ctx_arena[k][0] && pc < ctx_arena[k][1])
	{
	    int lo = 0, hi = ctx_nblk - 1;
	    in->cblk = k + 1;
	    in->cfunc = CF_ARENA + k;
	    while (lo <= hi)
	    {
		int mid = (lo + hi) / 2;
		if (pc < ctx_blk[mid * 2])
		    hi = mid - 1;
		else if (pc >= ctx_blk[mid * 2 + 1])
		    lo = mid + 1;
		else
		{
		    in->cown = ctx_blk[mid * 2];
		    in->cfunc = CF_BLK + k;
		    in->centry = pc == in->cown + 8;	/* the body, P + JB_BODY (jit_int.h; 16 before dec12 block-head) */
		    break;
		}
	    }
	    if (!in->cown)
		in->cblk = 0;	/* a thunk: its caller's block stays the owner */
	    return;
	}
    {
	int lo = 0, hi = ctx_nsym - 1, at = -1;
	while (lo <= hi)
	{
	    int mid = (lo + hi) / 2;
	    if (ctx_sym[mid] <= pc)
	    {
		at = mid;
		lo = mid + 1;
	    }
	    else
		hi = mid - 1;
	}
	in->cfunc = at >= 0 ? ctx_sym[at] : 0;
    }
}

static int ctx_cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *) a, y = *(const uint32_t *) b;
    return x < y ? -1 : x > y;
}

static int ctx_load(const char *syms, const char *map)
{
    FILE *f = fopen(syms, "r");
    char line[1024];
    int cap = 0;
    if (!f)
    {
	fprintf(stderr, "arm926: can't read %s\n", syms);
	return -1;
    }
    while (fgets(line, sizeof line, f))
    {
	unsigned a;
	char t, name[64];
	if (sscanf(line, "%x %c %63s", &a, &t, name) != 3 || !strchr("tTwW", t))
	    continue;
	if (ctx_nsym == cap)
	    ctx_sym = g_renew(uint32_t, ctx_sym, cap = cap ? cap * 2 : 4096);
	ctx_sym[ctx_nsym++] = a;
	if (!strcmp(name, "jit9_code")) ctx_arena[0][0] = a;
	if (!strcmp(name, "heap_after_jit9")) ctx_arena[0][1] = a;
	if (!strcmp(name, "jit7_code")) ctx_arena[1][0] = a;
	if (!strcmp(name, "heap_after_jit7")) ctx_arena[1][1] = a;
    }
    fclose(f);
    qsort(ctx_sym, ctx_nsym, sizeof ctx_sym[0], ctx_cmp_u32);
    if (!ctx_arena[0][1] || !ctx_arena[1][1])
    {
	fprintf(stderr, "arm926: %s has no jit9_code / jit7_code symbols\n", syms);
	return -1;
    }
    cap = 0;
    f = map ? fopen(map, "r") : 0;
    if (!f)
    {
	fprintf(stderr, "arm926: ctxmap= is needed (the jitmap= file of an earlier identical run)\n");
	return -1;
    }
    {
	static char big[1 << 20];
	while (fgets(big, sizeof big, f))
	{
	    unsigned c, p, len;
	    if (big[0] != 'b' || sscanf(big + 1, "%u %x %u", &c, &p, &len) != 3)
		continue;
	    if (ctx_nblk == cap)
		ctx_blk = g_renew(uint32_t, ctx_blk, 2 * (cap = cap ? cap * 2 : 8192));
	    ctx_blk[ctx_nblk * 2] = p;
	    ctx_blk[ctx_nblk * 2 + 1] = p + len;
	    ctx_nblk++;
	}
    }
    fclose(f);
    {	/* by P (pairs) */
	uint64_t *t = g_new(uint64_t, ctx_nblk);
	for (int i = 0; i < ctx_nblk; i++)
	    t[i] = (uint64_t) ctx_blk[i * 2] << 32 | ctx_blk[i * 2 + 1];
	for (int i = 1; i < ctx_nblk; i++)	/* (the file is nearly sorted per CPU; insertion sort over runs) */
	{
	    uint64_t x = t[i];
	    int j = i - 1;
	    while (j >= 0 && t[j] > x)
	    {
		t[j + 1] = t[j];
		j--;
	    }
	    t[j + 1] = x;
	}
	for (int i = 0; i < ctx_nblk; i++)
	{
	    ctx_blk[i * 2] = (uint32_t) (t[i] >> 32);
	    ctx_blk[i * 2 + 1] = (uint32_t) t[i];
	}
	g_free(t);
    }
    ctx_touched = g_array_new(FALSE, FALSE, sizeof(uint32_t));
    ctx_pend = g_array_new(FALSE, FALSE, sizeof(struct ctx_pend));
    ctx_cand[0] = g_array_new(FALSE, FALSE, sizeof(struct ctx_pend));
    ctx_frame_cls = g_array_new(FALSE, TRUE, sizeof(uint8_t));
    ctx_frame_sum = g_array_new(FALSE, TRUE, sizeof(uint64_t));
    g_array_set_size(ctx_frame_cls, 2);		/* frame numbers start at 1 */
    g_array_set_size(ctx_frame_sum, 2);
    g_array_index(ctx_frame_cls, uint8_t, 0) = g_array_index(ctx_frame_cls, uint8_t, 1) = 255;
    ctx_cand[1] = g_array_new(FALSE, FALSE, sizeof(struct ctx_pend));
    ctx_frames[0] = g_hash_table_new(g_direct_hash, g_direct_equal);
    ctx_frames[1] = g_hash_table_new(g_direct_hash, g_direct_equal);
    return 0;
}

static void ctx_write(void)
{
    char *path = g_strconcat(out_path, ".ctx", NULL);
    FILE *f = fopen(path, "w");
    g_free(path);
    if (!f)
	return;
    /* every counted frame's rows must hold exactly the frame's instructions (the lists that were still open at the
     * last mark are closed here as thread work; a list open at the end loses nothing that was counted) */
    uint64_t drift = 0, drift_max = 0;
    guint drift_n = 0;
    if (pend_on)
	pend_commit();
    for (int k = 0; k < 2; k++)
	if (cand_on[k])
	    cand_commit(k, 0);
    for (guint i = 1; i < frame_insns->len; i++)
    {
	uint64_t fi = g_array_index(frame_insns, uint64_t, i) - g_array_index(frame_insns, uint64_t, i - 1);
	uint64_t cs = i + 1 < ctx_frame_sum->len ? g_array_index(ctx_frame_sum, uint64_t, i + 1) : 0;
	uint64_t d = fi > cs ? fi - cs : cs - fi;
	if (d)
	{
	    if (drift_n < 8)
		fprintf(stderr, "arm926: ctx frame %u: rows %" PRIu64 " instructions, the frame %" PRIu64 "\n", i, cs, fi);
	    drift_n++;
	    drift += d;
	    if (d > drift_max)
		drift_max = d;
	}
    }
    fprintf(f, "ctx 1 fsplit %" PRIu64 " frames %u %u st %" PRIx64 " %" PRIx64 " entries %" PRIu64 " resumes %" PRIu64
	    " unknown %" PRIu64 " nested %" PRIu64 " syms %d blocks %d drift %u %" PRIu64 " %" PRIu64 "\n", p_fsplit,
	    class_frames[0]->len, class_frames[1]->len, ctx_st[0], ctx_st[1], ctx_stat_entries, ctx_stat_resumes,
	    ctx_stat_unknown, ctx_stat_nested, ctx_nsym, ctx_nblk, drift_n, drift, drift_max);
    fprintf(f, "# cpu ctx owner func | light: insns cycles imiss dmiss | heavy: insns cycles imiss dmiss\n");
    for (uint32_t i = 0; i < ctx_n; i++)
    {
	struct ctx_ent *e = &ctx_ents[i];
	fprintf(f, "%u %x %x %x", e->k2 >> 16, e->k2 & 0xFFFF, (uint32_t) (e->k1 >> 32), (uint32_t) e->k1);
	for (int c = 0; c < 2; c++)
	    for (int j = 0; j < 4; j++)
		fprintf(f, " %" PRIu64, e->c[c][j]);
	fprintf(f, "\n");
    }
    fclose(f);
}

static void vcpu_ctxprobe_insn(unsigned int vcpu, void *udata)
{
    ctx_probe();
    vcpu_insn(vcpu, udata);
}

static void vcpu_ctxirqfn_insn(unsigned int vcpu, void *udata)
{
    ctx_irqfn();
    vcpu_insn(vcpu, udata);
}

/* wrong=: a taken branch in a line's last two words: the fetches ahead of it had asked for the line after */
static void wrong_path(struct insn *br)
{
    int set, fast = IS_FAST(br->pc);
    uint64_t line = (br->ipc >> LINE_SHIFT) + 1;
    if (line == last_iline || cache_find(&icache, line << LINE_SHIFT, &set) >= 0)
	return;
    stat_wrong++;
    uint64_t cost = fast ? p_wrong * (p_ifastfill ? p_ifastfill : p_fast_fill) / p_fill : p_wrong, start = now;
    if (last_iline == istream_line && istream_t + p_beat * 7 > start)
	start = istream_t + p_beat * 7;
    if (bus_free > start)
	start = bus_free;
    bus_free = start + cost;
    if (p_wrong_fills)
	cache_fill(&icache, line << LINE_SHIFT, set);
}

/* An instruction fetch's TLB lookup and instruction cache (pc and ipc are in's: given, so the per-TB path's callers
 * need not read the record unless the fetch misses) */
static inline void fetch_model(struct insn *in, uint64_t pc, uint64_t ipc)
{
    if (itrace_on)
    {
	uint32_t p = (uint32_t) pc;
	if (!itrace_first || p != itrace_last + 4 || (p >> LINE_SHIFT) != (itrace_last >> LINE_SHIFT))
	{
	    itrace_flush_run();
	    itrace_first = p | (IS_FAST(pc) ? 1u : 0u);
	}
	itrace_last = p;
    }
    if (p_tlb)
	tlb_access(in, (uint32_t) pc, 0);
    if ((ipc >> LINE_SHIFT) != last_iline)
    {
	int set, seq = prev && pc == prev->pc + 4;
	if (p_first && prev)
	{
	    uint64_t before = now;
	    if (last_iline == istream_line)	/* the line just left: its last word that ran had to come in first */
		stall_to(istream_t + p_beat * (prev->pc >> 2 & 7), prev);
	    prev->istall += now - before;
	    if (seq)
	    {
		now += p_iline;
		in->cycles += p_iline;
	    }
	}
	last_iline = ipc >> LINE_SHIFT;	/* (in the cache after this fetch: a hit, or the fill below) */
	if (cache_find(&icache, ipc, &set) < 0)
	{
	    /* (a remapped page is marked by its address in this program, as the data side: in->pc) */
	    int fast = (ipc >= fast_lo && ipc < fast_hi) || IS_FAST(pc);
	    uint64_t w;
	    stat_imiss++;
	    in->imiss++;
	    stat_fast_ifill += fast;
	    if (p_first && !fast)
	    {
		istream_t = line_stream(in, pc, pc >> 2 & 7, seq ? 10 : 0);	/* (seq: asked for by the fetches ahead) */
		istream_line = last_iline;
		w = stream_stall;
	    }
	    else
		w = line_fill(in, fast ? p_ifastfill ? p_ifastfill : p_fast_fill : p_ifill ? p_ifill : p_fill);
	    in->istall += w;
	    if (p_pages)
		page_count((uint32_t) pc >> 12, w, 1);
	    cache_fill(&icache, ipc, set);
	}
    }
}

/* The instruction side of one instruction that ran (or started: its condition may fail), in the order the instructions
 * ran: from vcpu_insn (pertb=0: a callback per instruction) or from tb_flush (the per-TB path, fast-model) */
static inline void insn_model(struct insn *in)
{
    if (gm_skip)
    {
	if ((uint32_t) in->pc == gm_lr)
	    gm_skip = 0;
	else if (gm_skip == 1)
	    return;
	else if (++gm_step > 2 && in->word != 0xE12FFF1Eu)	/* (a block's probe: two instructions and the bx lr) */
	    return;
    }
    if (p_gmmu)
	gm_late = prev_loaded && prev ? prev->load_rd : 0xff;
    if (in->wrange)
    {
	if (in->wgen != wi_gen)
	    wi_refresh(in);
	if (wi_removed(in->wcls))
	{
	    if (counting)
		wi_stat[in->wcls]++;
	    return;
	}
    }
    if (in->special & 1)	/* (pc == mark_addr) */
    {
	if (p_ctx)
	{
	    int first = frame_insns->len == 0;
	    ctx_fold(first || !p_fsplit ? 0 : stat_insns - g_array_index(frame_insns, uint64_t, frame_insns->len - 1) > p_fsplit, first);
	}
	if (p_fsplit)
	    fsplit_fold(frame_insns->len == 0);
	if (p_wcauses)
	    wcauses_snap(frame_insns->len == 0);
	if (p_rtag)
	    rtag_mark_copy(frame_insns->len == 0);
	if (p_wpages == 2)
	    wpages_fold(frame_insns->len == 0);
	else if (p_wpages && frame_insns->len == 0 && !ipage_miss0)
	    wpages_snap();
	if (!counting)
	{
	    counting = 1;
	    stat_cycles_start = now;
	}
	if (in_render)
	{
	    render_cycles += now - render_since_cycles;
	    render_insns += stat_insns - render_since_insns;
	    render_since_cycles = now;
	    render_since_insns = stat_insns;
	}
	if (itrace_f)
	{
	    int64_t k = (int64_t) frame_insns->len;	/* (this mark starts frame k) */
	    int was = itrace_on;
	    if (itrace_on)
		itrace_flush_run();
	    itrace_on = k >= itrace_from && k < itrace_from + itrace_n;
	    if (itrace_on || was)
	    {
		/* the frame's start, then the plugin's own instruction misses so far (all, and those from fast lines) */
		itrace_put(0xFFFFFFFFu, (uint32_t) k);
		itrace_put((uint32_t) stat_imiss, (uint32_t) stat_fast_ifill);
		itrace_put((uint32_t) stat_tlb_imiss, (uint32_t) stat_tlb_dmiss);
	    }
	    if (itrace_on && !was && p_tlb)
		for (uint32_t mb = 0; mb < 4096; mb++)
		    if (tlb_mb[mb].split)
			itrace_tlb_mb(mb);
	}
	g_array_append_val(frame_cycles, now);
	g_array_append_val(frame_insns, stat_insns);
	g_array_append_val(frame_render_cycles, render_cycles);
	g_array_append_val(frame_render_insns, render_insns);
    }
    if (!counting)
    {
	if (p_ctx && in->cblk && (pend_on || gc[in->cblk - 1].resolve))
	    ctx_insn_pre(in);
	return;
    }
    if (in->special & 6)	/* (pc == render_start_addr or render_end_addr) */
    {
	if (in->pc == render_start_addr && !in_render)
	{
	    in_render = 1;
	    render_since_cycles = now;
	    render_since_insns = stat_insns;
	}
	else if (in->pc == render_end_addr && in_render)
	{
	    in_render = 0;
	    render_cycles += now - render_since_cycles;
	    render_insns += stat_insns - render_since_insns;
	}
    }

    if (prev)
    {
	/* A taken branch or other jump: the pipeline refills */
	if (prev->taken && ((in->wrange || prev->wrange) ? in->ipc != prev->ipc + 4 : in->pc != prev->pc + (prev->thumb ? 2 : 4)))
	{
	    prev->cycles += prev->taken;
	    now += prev->taken;
	    if (p_wrong && !prev->thumb && (prev->pc >> 2 & 7) >= 6)
		wrong_path(prev);
	}
	if (rtag_on && (in->rtag & 1))
	    rtag_close();	/* (after the branch's refill, which belongs to the tag's return) */
	if (p_ctx)
	    ctx_insn(in);
	/* A load's result needed right away */
	if (prev_loaded && prev->load_rd != 0xff && (in->reads >> prev->load_rd & 1))
	{
	    in->cycles += prev->load_lat;
	    now += prev->load_lat;
	}
	else if (pending_rd != 0xff && (in->reads >> pending_rd & 1))
	{
	    in->cycles += 1;
	    now += 1;
	}
	pending_rd = prev_loaded && prev->load_lat > 1 ? prev->load_rd : 0xff;
    }

    /* Instruction fetch */
    if (jit_dirty && in->pc >= jit_lo && in->pc < jit_hi && jit_dirty[(in->pc - jit_lo) >> LINE_SHIFT])
    {
	stat_stale++;
	in->stale++;
#if QEMU_PLUGIN_VERSION >= 5
	if (stale_events)
	    fprintf(stale_events, "%u %" PRIx64 "\n", last_present, in->pc);
#endif
    }
    fetch_model(in, in->pc, in->ipc);

    now += in->base;
    in->cycles += in->base;
    in->count++;
    stat_insns++;
    prev = in;
    prev_loaded = 0;
}

static void vcpu_insn(unsigned int vcpu, void *udata)
{
    insn_model(udata);
    if (gm_skip > 1 && gm_step == 2)
	vcpu_mem_access(udata, gm_skip == 3, gm_last);
}

static int popcount16(uint32_t x)
{
    return __builtin_popcount(x & 0xffff);
}

/* Decodes an ARM (32-bit) instruction for the timing */
static void decode_arm(struct insn *in, uint32_t w)
{
    uint32_t cond = w >> 28;
    uint32_t rn = (w >> 16) & 15, rd = (w >> 12) & 15, rs = (w >> 8) & 15, rm = w & 15;
    in->base = 1;
    in->taken = 0;
    in->load_rd = 0xff;
    in->load_lat = 1;
    in->reads = 0;

    if (cond == 0xf)
    {
	if (((w >> 25) & 7) == 5)		/* BLX immediate */
	    in->taken = 2;
	return;				/* PLD and the like */
    }
    switch ((w >> 25) & 7)
    {
    case 0:
	if ((w & 0x0ffffff0) == 0x012fff10 || (w & 0x0ffffff0) == 0x012fff30)
	{
	    /* BX, BLX register */
	    in->reads = 1u << rm;
	    in->taken = 2;
	    return;
	}
	if ((w & 0x0fc000f0) == 0x00000090)
	{
	    /* MUL, MLA */
	    in->reads = (1u << rm) | (1u << rs) | ((w & (1 << 21)) ? 1u << rd : 0);
	    in->base = (w & (1 << 21)) ? 3 : 2;
	    return;
	}
	if ((w & 0x0f8000f0) == 0x00800090)
	{
	    /* UMULL, UMLAL, SMULL, SMLAL */
	    in->reads = (1u << rm) | (1u << rs);
	    in->base = (w & (1 << 21)) ? 4 : 3;
	    return;
	}
	if ((w & 0x0fb00ff0) == 0x01000090)
	{
	    /* SWP, SWPB */
	    in->reads = (1u << rn) | (1u << rm);
	    in->base = 2;
	    in->load_rd = rd;
	    return;
	}
	if ((w & 0x0e000090) == 0x00000090 && (w & 0x60))
	{
	    /* LDRH/STRH/LDRSB/LDRSH/LDRD/STRD */
	    int load = (w >> 20) & 1;
	    int sh = (w >> 5) & 3;
	    in->reads = 1u << rn;
	    if (!(w & (1 << 22)))
		in->reads |= 1u << rm;
	    if (!load && sh == 1)
		in->reads |= 1u << rd;			/* STRH */
	    if (!load && sh == 3)
		in->reads |= 3u << rd, in->base = 2;	/* STRD */
	    if (!load && sh == 2)
	    {
		in->base = 2;				/* LDRD */
		in->load_rd = rd + 1;
		return;
	    }
	    if (load)
	    {
		in->load_rd = rd;
		in->load_lat = 2;
		if (rd == 15)
		    in->taken = 4;
	    }
	    return;
	}
	/* Data processing, register operand (or MRS/MSR/CLZ, which cost about the same) */
	{
	    uint32_t op = (w >> 21) & 15;
	    in->reads = 1u << rm;
	    if (op != 13 && op != 15)
		in->reads |= 1u << rn;
	    if ((w & 0x10) && !(w & 0x80))
	    {
		in->reads |= 1u << rs;	/* shift by a register */
		in->base = 2;
	    }
	    if (rd == 15 && !(op >= 8 && op <= 11))
		in->taken = 2;
	}
	return;
    case 1:
	{
	    uint32_t op = (w >> 21) & 15;
	    if (op != 13 && op != 15)
		in->reads |= 1u << rn;
	    if (rd == 15 && !(op >= 8 && op <= 11))
		in->taken = 2;
	}
	return;
    case 2:
    case 3:
	if (((w >> 25) & 7) == 3 && (w & 0x10))
	    return;			/* media/undefined */
	{
	    int load = (w >> 20) & 1;
	    in->reads = 1u << rn;
	    if ((w >> 25) & 1)
		in->reads |= 1u << rm;
	    if (!load)
		in->reads |= 1u << rd;
	    else
	    {
		in->load_rd = rd;
		in->load_lat = (w & (1 << 22)) ? 2 : 1;	/* LDRB */
		if (rd == 15)
		{
		    in->taken = 4;
		    in->load_rd = 0xff;
		}
	    }
	}
	return;
    case 4:
	{
	    int load = (w >> 20) & 1;
	    uint32_t list = w & 0xffff;
	    int n = popcount16(list);
	    in->reads = 1u << rn;
	    in->base = n > 1 ? n : 2;
	    if (!load)
		in->reads |= list;
	    else
	    {
		if (list & 0x8000)
		    in->taken = 4;
		else if (list)
		    in->load_rd = 31 - __builtin_clz(list);
	    }
	}
	return;
    case 5:
	in->taken = 2;			/* B, BL */
	return;
    default:
	if (((w >> 24) & 15) == 14 && (w & 0x10) && ((w >> 8) & 15) == 15)
	    in->base += p_mcr;		/* MCR/MRC p15 */
	return;				/* coprocessor, SWI */
    }
}

/* An instruction's address in the calculator build */
static uint64_t calc_address(uint64_t pc)
{
    int lo = 0, hi = imap_len - 1;
    if (!imap_len)
	return pc + ibase;
    while (lo <= hi)
    {
	int mid = (lo + hi) / 2;
	if (pc < imap[mid * 3])
	    hi = mid - 1;
	else if (pc >= imap[mid * 3 + 1])
	    lo = mid + 1;
	else
	    return imap[mid * 3 + 2] + (pc - imap[mid * 3]) + ibase;
    }
    return pc + 0x40000000;	/* the harness's own code: somewhere else */
}

static void load_imap(const char *path)
{
    FILE *f = fopen(path, "r");
    unsigned long long a, b, c;
    int cap = 1024;
    if (!f)
    {
	fprintf(stderr, "arm926: can't read %s\n", path);
	exit(1);
    }
    imap = g_new(uint64_t, cap * 3);
    while (fscanf(f, "%llx %llx %llx", &a, &b, &c) == 3)
    {
	if (imap_len == cap)
	{
	    cap *= 2;
	    imap = g_renew(uint64_t, imap, cap * 3);
	}
	imap[imap_len * 3] = a;
	imap[imap_len * 3 + 1] = b;
	imap[imap_len * 3 + 2] = c;
	imap_len++;
    }
    fclose(f);
}

static guint pc_word_hash(gconstpointer p)
{
    const struct insn *in = p;
    return (guint) (in->pc * 2654435761u) ^ in->word;
}

static gboolean pc_word_equal(gconstpointer a, gconstpointer b)
{
    const struct insn *x = a, *y = b;
    return x->pc == y->pc && x->word == y->word;
}

/* first=, as memprobe measured them: MLA and SMLAL take no longer than MUL and SMULL, and the instruction after a
 * multiply waits a cycle more when it reads the result; the flags, shifted offsets. last: the one before in the block (a record is made once:
 * its cycle stays with it) */
static void insn_timing(struct insn *in, const struct insn *last)
{
    uint32_t w = in->word, d = 0;
    if (w >> 28 == 0xf)
	return;
    if ((w & 0x0fe000f0) == 0x00200090 || (w & 0x0fa000f0) == 0x00a00090)
	in->base--;
    else if ((w & 0x0fff0ff0) == 0x016f0f10)
	in->base = 1;					/* CLZ (decoded as a shift by a register) */
    else if ((w & 0x0fbf0fff) == 0x010f0000)
	in->base = 2;					/* MRS */
    else if ((w & 0x0fb0fff0) == 0x0120f000 || (w & 0x0fb0f000) == 0x0320f000)
	in->base = (w & 0x00070000) ? 3 : 1;		/* MSR: more than the flags */
    else if ((w & 0x0e000010) == 0x06000000 && (w & 0xfe0))
	in->base++;					/* LDR, STR (B): an offset with a shift */
    else if ((w & 0x0e108000) == 0x08108000 && !(w & 0x7fff))
	in->base = 1;					/* LDM of the pc alone: as LDR */
    if (!last || last->thumb || last->pc + 4 != in->pc)
	return;
    w = last->word;
    if (w >> 28 == 0xf)
	return;
    if ((w & 0x0fc000f0) == 0x00000090 || (w & 0x0f900090) == 0x01000080)
	d = 1u << (w >> 16 & 15);
    else if ((w & 0x0f8000f0) == 0x00800090)
	d = 1u << (w >> 16 & 15) | 1u << (w >> 12 & 15);
    w = in->word;
    if (((w & 0x0f900090) == 0x01000080 ? 1u << (w & 15) | 1u << (w >> 8 & 15) : in->reads) & d)	/* (SMULxy: decoded as if it read its result) */
	in->base++;
}

/* The record of instruction i of a block being translated (made at its first translation) */
static struct insn *insn_record(struct qemu_plugin_insn *qi, uint64_t *pc_out)
{
    uint64_t pc = qemu_plugin_insn_vaddr(qi);
    static struct insn *last;	/* the record asked for before this one */
    struct insn key, *in;
    uint32_t w = 0;
    size_t size = qemu_plugin_insn_data(qi, &w, sizeof w);

    *pc_out = pc;
    /* Keyed by address and word: code written over (a JIT's) gets a fresh record and timing */
    key.pc = pc;
    key.word = size == 4 ? w : (w & 0xffff);
    in = g_hash_table_lookup(by_pc_word, &key);
    if (!in)
    {
	in = insn_alloc();
	in->pc = pc;
	in->word = key.word;
	in->ipc = calc_address(pc);
	for (int k = 0; k < wi_n && !imap_len; k++)
	    if (pc >= wir[k].lo && pc < wir[k].hi)
	    {
		in->wrange = (uint8_t) (k + 1);
		wi_refresh(in);
	    }
	if (qemu_plugin_insn_size(qi) == 4 && size == 4)
	{
	    decode_arm(in, w);
	    if (p_first)
		insn_timing(in, last);
	}
	else
	{
	    in->thumb = 1;
	    in->base = 1;
	    in->load_rd = 0xff;
	    in->taken = 2;
	}
	if (p_ctx)
	    ctx_translate(in);
	in->is_inval = inval_addr && pc == inval_addr;
	in->is_fastmark = fastmark_addr && pc == fastmark_addr;
	in->rtag = rtag_flags(pc);
	in->special = (pc == mark_addr) | (pc == render_start_addr) << 1 | (pc == render_end_addr) << 2;
	g_hash_table_insert(by_pc_word, in, in);
	g_ptr_array_add(all_insns, in);
    }
    last = in;
    return in;
}

/* rtag=: an entry's first instruction: open its tag (unless one is open: then the entry is part of it), then the
 * instruction's model */
static void vcpu_rtag_insn(unsigned int vcpu, void *udata)
{
    struct insn *in = udata;
    if (counting && !rtag_on)
    {
	struct rtag_ent *e = g_hash_table_lookup(rtag_entries, GUINT_TO_POINTER((uint32_t) in->pc));
	uint32_t r[3];
	read_r012(r);
	if (e->kind == 'a')
	    rtag_open((uint64_t) 'a' << 40 | (uint64_t) e->cpu << 32 | rtag_class(r[e->reg]));
	else
	    rtag_open((uint64_t) 'f' << 40 | r[e->reg]);
    }
    vcpu_insn(vcpu, udata);
}

static uint32_t gm_reg(int n)
{
    static GByteArray *buf;
    uint32_t v = 0;
    if (!buf)
	buf = g_byte_array_new();
    g_byte_array_set_size(buf, 0);
    if (gm_regs[n] && qemu_plugin_read_register(gm_regs[n], buf) == 4)
	memcpy(&v, buf->data, 4);
    return v;
}
static void gm_count(int k)
{
    if (counting)
	gm_stat[k]++;
}
/* gmmu=: the first instruction of a stub9_* memory stub (or the mov before it that ldr rN, [rN] enters by) */
static void vcpu_gmmu_insn(unsigned int vcpu, void *udata)
{
    static uint32_t seen;	/* (the entry by the mov: the label after it is the same call) */
    struct insn *in = udata;
    uint32_t e = GPOINTER_TO_UINT(g_hash_table_lookup(gm_ents, GUINT_TO_POINTER((uint32_t) in->pc)));
    int k = e & 255, base = e >> 16, why = 0;
    if (gm_skip || seen == (uint32_t) in->pc)
    {
	seen = 0;
	vcpu_insn(vcpu, udata);
	return;
    }
    seen = base ? (uint32_t) in->pc + 4 : 0;
    uint32_t a = gm_reg(base), st = gm_reg(11), lr = gm_reg(14), t = ctx_rd(ctx_rd(st + gm_tlb, 4) + (a >> 14 << 2), 4);
    uint32_t last = k >= GM_BLKR ? gm_reg(1) : a, d = a - ctx_rd(st + gm_dtcm, 4);
    int store = k == GM_ST32 || k == GM_ST8 || k == GM_ST16 || k == GM_BLKW;
    int grp = k >= GM_BLKR ? 2 : k >= GM_LD16 ? 4 : 1;
    gm_count(GS_ALL);
    if (!(p_gmmu & grp))
	why = GS_OFF;
    else if (g_hash_table_contains(gm_sites, GUINT_TO_POINTER(lr)))
	why = GS_PATCHED;
    else if (t == 3)
	why = GS_UNFILLED;
    else if (t & (k == GM_ST8 ? 6 : store ? 2 : 1))
	why = GS_SLOW;
    else if ((a & (k == GM_LD32 || k == GM_ST32 || k >= GM_BLKR ? 3 : 0)) || (a ^ last) >> 14)
	why = GS_ALIGN;
    else if (d < ctx_rd(st + gm_dtcm + 4, 4) && d < 0x4000u)
	gm_dhost = ctx_rd(st + gm_dtcm + 12, 4);
    else if (a >> 22 == 0x02000000u >> 22)
	gm_ram = (t & ~7u) + 0x02000000u;
    else
	why = a >> 24 == 2 ? GS_MIRROR : GS_OTHER;
    if (!why)
    {
	gm_count(grp == 2 ? GS_OKBLK : GS_OK);
	gm_lr = lr;
	gm_host = (t & ~7u) + (k == GM_LD16 || k == GM_ST16 ? a & ~1u : a);
	gm_last = (t & ~7u) + last;
	gm_in = prev;
	gm_data = (uint8_t) (e >> 8);
	gm_step = 0;
	gm_skip = grp == 2 ? store ? 3 : 2 : 1;
	if (gm_skip == 1 && counting && prev)
	{
	    /* the address (or a store's value) loaded just before; a halfword's second access */
	    uint32_t c = (gm_late == base || (store && gm_late == 1)) + (grp == 4 ? 2 : 0);
	    now += c;
	    prev->cycles += c;
	}
    }
    else
    {
	gm_count(why);
	if (why != GS_OFF && why != GS_PATCHED)
	{
	    gm_count(GS_FAULT);
	    if (why != GS_UNFILLED)
		g_hash_table_add(gm_sites, GUINT_TO_POINTER(lr));
	    if (counting)
	    {
		now += p_gm_fault;
		in->cycles += p_gm_fault;
	    }
	}
    }
    vcpu_insn(vcpu, udata);
}
static int gm_load(const char *path)
{
    static const struct { const char *n; int k; } nm[] = {
	{ "ld32", GM_LD32 }, { "ld8", GM_LD8 }, { "st32", GM_ST32 }, { "st8", GM_ST8 }, { "ld16", GM_LD16 },
	{ "lds16", GM_LD16 }, { "lds8", GM_LD16 }, { "st16", GM_ST16 }, { "blkr", GM_BLKR }, { "blkw", GM_BLKW } };
    char line[512], name[256], kind[64];
    FILE *f = fopen(path, "r");
    if (!f)
	return -1;
    gm_ents = g_hash_table_new(g_direct_hash, g_direct_equal);
    gm_sites = g_hash_table_new(g_direct_hash, g_direct_equal);
    while (fgets(line, sizeof line, f))
    {
	unsigned a, reg = 0;
	char c;
	if (sscanf(line, "%x %c %255s", &a, &c, name) != 3 || strncmp(name, "stub9_", 6))
	    continue;
	int n = sscanf(name + 6, "%63[a-z0-9]_%u", kind, &reg);
	for (size_t i = 0; n > 0 && i < sizeof nm / sizeof nm[0]; i++)
	    if (!strcmp(kind, nm[i].n) && (n == 2 || !strchr(name + 6, '_')))
	    {
		g_hash_table_insert(gm_ents, GUINT_TO_POINTER(a), GUINT_TO_POINTER(nm[i].k | reg << 8));
		if (n == 2 && nm[i].k == GM_LD32)
		    g_hash_table_insert(gm_ents, GUINT_TO_POINTER(a - 4), GUINT_TO_POINTER(nm[i].k | reg << 8 | reg << 16));
	    }
    }
    fclose(f);
    return g_hash_table_size(gm_ents) ? 0 : -1;
}

/* The callback an instruction at pc needs at its start besides the model (the hooks that read registers or guest
 * memory, or write guest memory or the model's clock), or NULL: only the model (vcpu_insn) */
static qemu_plugin_vcpu_udata_cb_t insn_hook(struct insn *in, uint64_t pc, enum qemu_plugin_cb_flags *flags)
{
    *flags = QEMU_PLUGIN_CB_R_REGS;
    if (p_gmmu && g_hash_table_contains(gm_ents, GUINT_TO_POINTER((uint32_t) pc)))
	return vcpu_gmmu_insn;
#if QEMU_PLUGIN_VERSION >= 5
    if (presentmark_addr && pc == presentmark_addr)
	return vcpu_present_insn;
    if (presentwait_addr && pc == presentwait_addr)
	return vcpu_present_wait;
    if (pcmmark_addr && pc == pcmmark_addr)
	return observe_pcm;
#endif
    if (profclock_addr && pc == profclock_addr)
	return vcpu_profclock_insn;
    if (p_ctx && pc == ctx_probe_addr)
	return vcpu_ctxprobe_insn;
    if (p_ctx && (pc == ctx_irqfn_addr || (ctx_irqfn_addr2 && pc == ctx_irqfn_addr2) || (ctx_irqfn_addr3 && pc == ctx_irqfn_addr3)))
    {
	*flags = QEMU_PLUGIN_CB_NO_REGS;
	return vcpu_ctxirqfn_insn;
    }
    if (in->is_inval && reg_r0 && reg_r1)
	return vcpu_inval_insn;
    if (in->is_fastmark && reg_r0 && reg_r1 && reg_r2)
	return vcpu_fastmark_insn;
    if ((in->rtag & 2) && reg_r0 && reg_r1 && reg_r2)
	return vcpu_rtag_insn;
    *flags = QEMU_PLUGIN_CB_NO_REGS;
    return NULL;
}

/* pertb=0 (and ctxsyms=, whose model reads guest memory at each instruction): a callback at the start of every
 * instruction and one after every memory access, the plugin's way before fast-model */
static void tb_trans_perinsn(struct qemu_plugin_tb *tb)
{
    size_t n = qemu_plugin_tb_n_insns(tb);
    for (size_t i = 0; i < n; i++)
    {
	struct qemu_plugin_insn *qi = qemu_plugin_tb_get_insn(tb, i);
	uint64_t pc;
	struct insn *in = insn_record(qi, &pc);
	enum qemu_plugin_cb_flags fl;
	qemu_plugin_vcpu_udata_cb_t hook = insn_hook(in, pc, &fl);
	qemu_plugin_register_vcpu_insn_exec_cb(qi, hook ? hook : vcpu_insn, fl, in);
	qemu_plugin_register_vcpu_mem_cb(qi, vcpu_mem, QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_RW, in);
    }
}

/* ---- fast-model (2026-12-12): the instruction side per translated block ------------------------------------------
 * The model's state changes in one order: for each instruction that starts, its instruction side (insn_model), then
 * its data accesses in order (vcpu_mem_model), then the next instruction. Before fast-model a callback at the start
 * of every instruction ran the instruction side (a QEMU helper call each: about a fifth of a modeled run's time, the
 * model's own work being most of the rest: DEVNOTES fast-model). Now the
 * instruction side of the instructions that started is run late, just before the next event that needs the model up
 * to date, and in the same order:
 *  - every instruction stores its index + 1 into the vCPU's scoreboard word `exec` (an inline store: no call);
 *  - a block's start stores the block's list into `tb` and 0 into `done` (inline), after a callback, taken only when
 *    `exec` is not 0, that runs the instructions left over by the block before (`done` .. `exec` - 1 of its list:
 *    those that started, so a block left early, by a fault or the restart of a store into its own code, runs only
 *    what started, exactly as the per-instruction callbacks did);
 *  - a data access's callback first runs the instructions of its block up to its own, then the data side;
 *  - an instruction with a hook (insn_hook: they read registers or guest memory, write guest memory or the clock)
 *    keeps its callback, which first runs the instructions before it, then the hook (which runs the instruction's
 *    model as before);
 *  - the plugin's exit runs what is left.
 * insn_model reads nothing of the guest, so running it late gives the same state and outputs (ctxsyms= does read
 * guest memory per instruction: it stays on the per-instruction path; pertb=0 forces that path). Most instructions
 * then need no per-instruction work at all (bulk, below). tools/speed/plugin_ab.sh (make plugin-check) compares this
 * plugin in all three modes with the per-instruction plugin it replaced (make plugin-ref); TESTING.md lists the
 * identity runs. */
#ifndef ARM926_PERTB
#define ARM926_PERTB 1	/* (-DARM926_PERTB=0: the per-instruction path by default) */
#endif
static int p_pertb = ARM926_PERTB;
/* a block's instructions (slots), n + 1 of them (slot n holds only the end of the sums and counts), in one 64-byte
 * aligned piece so a block's run reads a line or two; bulk (below): the counts as differences (cnt of slot i += 1, of
 * slot j -= 1: slots i .. j - 1 ran once more; folded into the records at the end, tbd_fold), pb the sum of base of
 * the slots before, jit 1 = its pc is in [jit_lo, jit_hi); the copies are of fields set when the record is made
 * (wi= changes ipc later: bulk is off with it) */
struct slot
{
    struct insn *in;
    int64_t cnt;
    uint64_t xc;	/* pending-load cycles of bulk runs (into the record's cycles at the end, as cnt) */
    uint64_t ipc;	/* (copies of the record's fields that never change once it is made: the run reads the slots) */
    uint32_t pb;
    uint32_t pc;	/* (a 32-bit guest's) */
    uint32_t reads;
    uint16_t segend;	/* the next slot after this one that is not K_SEQ (or n) */
    uint8_t ev;		/* K_SEQ, K_LINE, K_FULL */
    uint8_t jit;
    uint8_t base, load_rd, load_lat;
};
enum { K_SEQ, K_LINE, K_FULL };
struct tbd
{
    uint32_t n;
    guint hash;
    uint64_t pad[1];
    struct slot s[];
};
struct sbe { uint64_t tb, done, exec; };	/* one vCPU's scoreboard entry */
static struct qemu_plugin_scoreboard *sb;
static qemu_plugin_u64 sb_tb, sb_done, sb_exec;
static struct sbe *sbp;		/* vCPU 0's entry (set at its init: the model has one vCPU) */
static GHashTable *tbds;	/* the distinct lists (a block translated again with the same records shares one) */
struct hookref { qemu_plugin_vcpu_udata_cb_t fn; struct insn *in; uint32_t idx; };

/* zeroed, 64-byte aligned, in the order the blocks are first translated (kept for the run) */
static struct tbd *tbd_alloc(size_t size)
{
    static uint8_t *pool;
    static size_t left;
    size = (size + 63) & ~(size_t) 63;
    if (size > left)
    {
	void *p;
	left = size > (1u << 20) ? size : 1u << 20;
	if (posix_memalign(&p, 64, left))
	{
	    fprintf(stderr, "arm926: out of memory\n");
	    abort();
	}
	memset(p, 0, left);
	pool = p;
    }
    left -= size;
    pool += size;
    return (struct tbd *) (pool - size);
}

static guint tbd_hash(gconstpointer p)
{
    return ((const struct tbd *) p)->hash;
}

static gboolean tbd_equal(gconstpointer a, gconstpointer b)
{
    const struct tbd *x = a, *y = b;
    if (x->n != y->n)
	return FALSE;
    for (uint32_t i = 0; i < x->n; i++)
	if (x->s[i].in != y->s[i].in)
	    return FALSE;
    return TRUE;
}

/* bulk (default; bulk=0 for the plain per-TB path; off with fsplit=, wi= and ctxsyms=, which read the records' counts
 * during the run or change ipc as it runs). Slots are K_FULL (a block's first, mark= / rstart= / rend=, taken-branch
 * cycles from the predecessor in the block (pc != its pc + 4), wi= ranges: insn_model as before), K_LINE (pc in
 * another 4 KB page, ipc in another cache line or pc in another JIT-tracked line than the predecessor's) or K_SEQ
 * (none of these). A K_LINE or K_SEQ slot runs right after its predecessor in the block (the block runs in order;
 * bulk_guard checks prev), so insn_model would: take no taken-branch cycles; add the pending load result
 * (prev_loaded: a load right before; pending_rd: a byte or half load two before; bulk_loaduse, from the slots'
 * copies of the record's fields); count no stale fetch unless its JIT line was written since its last invalidate
 * (then the segment runs through insn_model, every stale fetch counted and logged); look the TLB and cache up: a
 * K_LINE slot as insn_model does (fetch_model), a K_SEQ slot not at all, because the TLB returns at the remembered
 * entry (the predecessor's, same page) and the line is the one the predecessor fetched (only an instruction fill
 * takes it out), except a run's first slot (a data access came between: its TLB miss forgets the remembered entry
 * and may replace it; data accesses do not touch the instruction cache), which does the TLB lookup; then now += base,
 * count + 1, cycles + base, stat_insns + 1, prev = it. So a segment (a K_LINE or K_SEQ slot and the K_SEQ slots after
 * it in the run) is: its first slot's pending load and fetch, the next slots' pending loads (none after two: a run
 * has no data access), then now and stat_insns by the sum of base, the counts as differences and the pending-load
 * cycles in the slots, both into the records at the end (tbd_fold). Only a fetch reads now, so adding the bases after
 * the fetch gives the same clock everywhere it is read. Before the first mark (counting = 0) such slots do nothing,
 * as in insn_model. */
static int p_bulk = 1;

static void bulk_guard(struct tbd *t, uint32_t i)
{
    if (prev != t->s[i - 1].in)
    {
	fprintf(stderr, "arm926: bulk at %" PRIx64 ": the instruction before is not the block's\n", t->s[i].in->pc);
	abort();
    }
}

/* insn_model's pending load result for slot j (its predecessor j - 1 is prev), from the slots' copies */
static inline void bulk_loaduse(struct slot *s, uint32_t j)
{
    const struct slot *pv = &s[j - 1];
    unsigned lat = 0;
    if (prev_loaded && pv->load_rd != 0xff && (s[j].reads >> pv->load_rd & 1))
	lat = pv->load_lat;
    else if (pending_rd != 0xff && (s[j].reads >> pending_rd & 1))
	lat = 1;
    s[j].xc += lat;
    now += lat;
    pending_rd = prev_loaded && pv->load_lat > 1 ? pv->load_rd : 0xff;
    prev_loaded = 0;
}

static inline void tb_run(struct tbd *t, uint32_t a, uint32_t b)
{
    uint32_t i = a;
    if (!p_bulk)
    {
	for (; i < b; i++)
	    insn_model(t->s[i].in);
	return;
    }
    while (i < b)
    {
	struct slot *sl = &t->s[i];
	if (sl->ev == K_FULL)
	{
	    insn_model(sl->in);
	    i++;
	    continue;
	}
	uint32_t e = sl->segend < b ? sl->segend : b, j = i;
	if (!counting)
	{
	    i = e;
	    continue;
	}
	bulk_guard(t, i);
	if (sl->jit && jit_dirty[(sl->pc - jit_lo) >> LINE_SHIFT])
	{
	    for (; i < e; i++)
		insn_model(t->s[i].in);
	    continue;
	}
	/* slot i: its pending load result, then its fetch (a K_LINE slot: TLB and cache as insn_model; the first of a
	 * run: the TLB, as data accesses came between; else nothing: the remembered TLB entry and the line hit), then
	 * the next slots' pending load results (none after two), then the segment's base cycles and counts at once
	 * (the order of insn_model's additions to now: only a fetch reads it) */
	bulk_loaduse(t->s, j);
	if (sl->ev == K_LINE)
	    fetch_model(sl->in, sl->pc, sl->ipc);
	else if (j == a && p_tlb)
	    tlb_access(sl->in, sl->pc, 0);
	for (j++; j < e && (prev_loaded || pending_rd != 0xff); j++)
	    bulk_loaduse(t->s, j);
	now += t->s[e].pb - sl->pb;
	stat_insns += e - i;
	sl->cnt++;
	t->s[e].cnt--;
	prev = t->s[e - 1].in;
	i = e;
    }
}

/* the instructions that started and are not yet in the model */
static inline void tb_flush(struct sbe *e)
{
    if (e->exec)
    {
	tb_run((struct tbd *) (uintptr_t) e->tb, (uint32_t) e->done, (uint32_t) e->exec);
	e->done = e->exec;
	e->exec = 0;
    }
}

/* a list's bulk tables (made once per distinct list) */
static void tbd_tables(struct tbd *t)
{
    uint32_t n = t->n;
    for (uint32_t i = 0; i < n; i++)
    {
	struct insn *in = t->s[i].in, *pv = i ? t->s[i - 1].in : NULL;
	int jl = jit_dirty && in->pc >= jit_lo && in->pc < jit_hi;
	struct slot *sl = &t->s[i];
	sl->jit = (uint8_t) jl;
	sl->ipc = in->ipc;
	sl->pc = (uint32_t) in->pc;
	sl->reads = in->reads;
	sl->base = in->base;
	sl->load_rd = in->load_rd;
	sl->load_lat = in->load_lat;
	t->s[i + 1].pb = sl->pb + in->base;
	if (!pv || in->special || in->wrange || pv->wrange || in->pc >> 32 || (pv->taken && in->pc != pv->pc + (pv->thumb ? 2 : 4)))
	    sl->ev = K_FULL;
	else if ((in->ipc >> LINE_SHIFT) != (pv->ipc >> LINE_SHIFT) || (in->pc >> 12) != (pv->pc >> 12) || jl != t->s[i - 1].jit ||
		 (jl && (in->pc - jit_lo) >> LINE_SHIFT != (pv->pc - jit_lo) >> LINE_SHIFT))
	    sl->ev = K_LINE;
	else
	    sl->ev = K_SEQ;
    }
    for (uint32_t i = n, end = n; i-- > 0;)
    {
	t->s[i].segend = (uint16_t) end;
	if (t->s[i].ev != K_SEQ)
	    end = i;
    }
}

/* the bulk counts into the records (at the end, before anything is written) */
static void tbd_fold(void)
{
    GHashTableIter it;
    gpointer k, v;
    if (!tbds)
	return;
    g_hash_table_iter_init(&it, tbds);
    while (g_hash_table_iter_next(&it, &k, &v))
    {
	struct tbd *t = k;
	int64_t c = 0;
	for (uint32_t i = 0; i < t->n; i++)
	{
	    c += t->s[i].cnt;
	    if (c)
	    {
		t->s[i].in->count += (uint64_t) c;
		t->s[i].in->cycles += (uint64_t) c * t->s[i].in->base;
	    }
	    t->s[i].in->cycles += t->s[i].xc;
	    t->s[i].cnt = 0;
	    t->s[i].xc = 0;
	}
	t->s[t->n].cnt = 0;
    }
}

static void tb_start_cb(unsigned int vcpu, void *udata)
{
    tb_flush(sbp);
}

static void tb_mem_cb(unsigned int vcpu, qemu_plugin_meminfo_t info, uint64_t vaddr, void *udata)
{
    tb_flush(sbp);
    vcpu_mem(vcpu, info, vaddr, udata);
}

/* (without wi=: vcpu_mem's model alone, as ctxsyms= never takes this path; a read and a write callback, so the
 * direction is known without asking QEMU; each access runs the one of its direction, in the order they happen) */
static void tb_load_cb(unsigned int vcpu, qemu_plugin_meminfo_t info, uint64_t vaddr, void *udata)
{
    tb_flush(sbp);
    vcpu_mem_access(udata, 0, vaddr);
}

static void tb_store_cb(unsigned int vcpu, qemu_plugin_meminfo_t info, uint64_t vaddr, void *udata)
{
    tb_flush(sbp);
    vcpu_mem_access(udata, 1, vaddr);
}

static void tb_hook_cb(unsigned int vcpu, void *udata)
{
    struct hookref *h = udata;
    tb_flush(sbp);
    if (sbp->done != h->idx)
    {
	fprintf(stderr, "arm926: per-TB hook at %" PRIx64 ": %" PRIu64 " instructions run, expected %u\n", h->in->pc,
		sbp->done, h->idx);
	abort();
    }
    h->fn(vcpu, h->in);
    sbp->done = h->idx + 1;
}

static void tb_trans_pertb(struct qemu_plugin_tb *tb)
{
    size_t n = qemu_plugin_tb_n_insns(tb);
    static struct tbd *key;
    static size_t key_n;
    struct tbd *t, *have;
    if (n + 1 > key_n)
    {
	key_n = 2 * (n + 1);
	key = g_realloc(key, sizeof *key + key_n * sizeof key->s[0]);
    }
    t = key;
    t->n = (uint32_t) n;
    t->hash = (guint) n;
    for (size_t i = 0; i < n; i++)
    {
	uint64_t pc;
	t->s[i].in = insn_record(qemu_plugin_tb_get_insn(tb, i), &pc);
	t->hash = t->hash * 31u + (guint) ((uintptr_t) t->s[i].in >> 4);
    }
    if ((have = g_hash_table_lookup(tbds, t)))
	t = have;
    else
    {
	if (n > 65535)
	{
	    fprintf(stderr, "arm926: a block of %zu instructions\n", n);
	    abort();
	}
	t = tbd_alloc(sizeof *t + (n + 1) * sizeof t->s[0]);
	t->n = key->n;
	t->hash = key->hash;
	for (size_t i = 0; i < n; i++)
	    t->s[i].in = key->s[i].in;
	tbd_tables(t);
	g_hash_table_insert(tbds, t, t);
    }
    qemu_plugin_register_vcpu_tb_exec_cond_cb(tb, tb_start_cb, QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_COND_NE, sb_exec, 0,
					      NULL);
    qemu_plugin_register_vcpu_tb_exec_inline_per_vcpu(tb, QEMU_PLUGIN_INLINE_STORE_U64, sb_tb, (uintptr_t) t);
    qemu_plugin_register_vcpu_tb_exec_inline_per_vcpu(tb, QEMU_PLUGIN_INLINE_STORE_U64, sb_done, 0);
    for (size_t i = 0; i < n; i++)
    {
	struct qemu_plugin_insn *qi = qemu_plugin_tb_get_insn(tb, i);
	enum qemu_plugin_cb_flags fl;
	qemu_plugin_vcpu_udata_cb_t hook = insn_hook(t->s[i].in, qemu_plugin_insn_vaddr(qi), &fl);
	if (hook)
	{
	    struct hookref *h = g_new(struct hookref, 1);	/* (a few addresses: kept for the run) */
	    h->fn = hook;
	    h->in = t->s[i].in;
	    h->idx = (uint32_t) i;
	    qemu_plugin_register_vcpu_insn_exec_cb(qi, tb_hook_cb, fl, h);
	}
	else
	    qemu_plugin_register_vcpu_insn_exec_inline_per_vcpu(qi, QEMU_PLUGIN_INLINE_STORE_U64, sb_exec, i + 1);
	if (wi_n)
	    qemu_plugin_register_vcpu_mem_cb(qi, tb_mem_cb, QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_RW, t->s[i].in);
	else
	{
	    qemu_plugin_register_vcpu_mem_cb(qi, tb_load_cb, QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_R, t->s[i].in);
	    qemu_plugin_register_vcpu_mem_cb(qi, tb_store_cb, QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_W, t->s[i].in);
	}
    }
}

static void tb_vcpu_init(unsigned int vcpu_index)
{
    if (!p_pertb)
	return;
    if (vcpu_index)
    {
	fprintf(stderr, "arm926: a second vCPU: the model has one (pertb=0 for the per-instruction path)\n");
	abort();
    }
    sbp = qemu_plugin_scoreboard_find(sb, 0);
}

static void vcpu_tb_trans(qemu_plugin_id_t id, struct qemu_plugin_tb *tb)
{
    if (p_pertb)
	tb_trans_pertb(tb);
    else
	tb_trans_perinsn(tb);
}

static void plugin_exit(qemu_plugin_id_t id, void *p)
{
    if (itrace_f)
    {
	if (itrace_on)
	{
	    itrace_flush_run();
	    itrace_put(0xFFFFFFFFu, 0xFFFFFFFFu);
	    itrace_put((uint32_t) stat_imiss, (uint32_t) stat_fast_ifill);
	    itrace_put((uint32_t) stat_tlb_imiss, (uint32_t) stat_tlb_dmiss);
	}
	fwrite(itrace_buf, 4, itrace_len, itrace_f);
	fclose(itrace_f);
	itrace_f = NULL;
	itrace_on = 0;
    }
    if (p_pertb && sbp)
	tb_flush(sbp);		/* (the last instructions, before anything is written or closed) */
    tbd_fold();
#if QEMU_PLUGIN_VERSION >= 5
    if (present_log) fclose(present_log);
    if (pcm_log) fclose(pcm_log);
    if (stale_log) fclose(stale_log);
    if (stale_events) fclose(stale_events);
#endif
    FILE *f = fopen(out_path, "w");
    if (!f)
	return;
    fprintf(f, "model fill %" PRIu64 " write %" PRIu64 " word %" PRIu64 " writeback %" PRIu64 " repl %d ibase %" PRIu64
	    " imap %d\n", p_fill, p_write, p_word, p_writeback, p_repl, ibase, imap_len);
    fprintf(f, "cycles %" PRIu64 " instructions %" PRIu64 " imiss %" PRIu64 " dmiss %" PRIu64
	    " storemiss %" PRIu64 " wbstall %" PRIu64 " fillwait %" PRIu64 "\n",
	    now - stat_cycles_start, stat_insns, stat_imiss, stat_dmiss, stat_smiss, stat_wbstall,
	    stat_fill_wait);
    fprintf(f, "stale %" PRIu64 " dfast_stores %" PRIu64 " mcr %" PRIu64 " dfill %" PRIu64 " dwt %d\n",
	    stat_stale, stat_dfast, p_mcr, p_dfill, p_dwt);
    fprintf(f, "fast fill %" PRIu64 " ifills %" PRIu64 " dfills %" PRIu64 " marks %" PRIu64 "\n", p_fast_fill,
	    stat_fast_ifill, stat_fast_dfill, stat_fastmark);
    if (profclock_addr || p_lcd_period)
	fprintf(f, "calib profclock %" PRIu64 " clockcost %" PRIu64 " lcdperiod %" PRIu64 " lcdbusy %" PRIu64
		" lcdwait %" PRIu64 "\n", stat_profclock, p_clockcost, p_lcd_period, p_lcd_busy, stat_lcd_wait);
    if (p_gmmu)
	fprintf(f, "gmmu %d calls %" PRIu64 " inline %" PRIu64 " blocks %" PRIu64 " off %" PRIu64 " patched %" PRIu64
		" unfilled %" PRIu64 " faults %" PRIu64 " slow %" PRIu64 " align %" PRIu64 " mirror %" PRIu64 " other %" PRIu64
		" ram %x dtcm %x\n", p_gmmu, gm_stat[GS_ALL], gm_stat[GS_OK], gm_stat[GS_OKBLK], gm_stat[GS_OFF],
		gm_stat[GS_PATCHED], gm_stat[GS_UNFILLED], gm_stat[GS_FAULT], gm_stat[GS_SLOW], gm_stat[GS_ALIGN],
		gm_stat[GS_MIRROR], gm_stat[GS_OTHER], gm_ram, gm_dhost);
    if (p_utlb)
	fprintf(f, "utlb %d imiss %" PRIu64 " dmiss %" PRIu64 "\n", p_utlb, stat_utlb[0], stat_utlb[1]);
    if (p_tlb)
	fprintf(f, "tlb sec %" PRIu64 " page %" PRIu64 " spage %" PRIu64 " imiss %" PRIu64 " dmiss %" PRIu64
		" stall %" PRIu64 "\n", p_tlb_sec, p_tlb_page, p_tlb_spage,
		stat_tlb_imiss, stat_tlb_dmiss, stat_tlb_stall);
    if (p_first)
	fprintf(f, "memory rows_read %" PRIu64 " rows_written %" PRIu64 " wrong_path %" PRIu64 "\n", stat_rowread, stat_rowwrite, stat_wrong);
    if (p_scatter)
	fprintf(f, "scatter cost %" PRIu64 " count %" PRIu64 "\n", p_scatter, scatter_count);
    if (p_tlb_alt)
    {
	uint64_t sum = 0, lo = ~0ull, hi = 0;
	for (int n = 0; n < p_tlb_alt; n++)
	{
	    sum += stat_tlb_alt[n];
	    lo = stat_tlb_alt[n] < lo ? stat_tlb_alt[n] : lo;
	    hi = stat_tlb_alt[n] > hi ? stat_tlb_alt[n] : hi;
	}
	fprintf(f, "tlbalt here %" PRIu64 " mean %" PRIu64 " least %" PRIu64 " most %" PRIu64 "\n", stat_tlb_alt_here,
		sum / (uint64_t) p_tlb_alt, lo, hi);
    }
    fprintf(f, "frames");
    for (guint i = 1; i < frame_cycles->len; i++)
	fprintf(f, " %" PRIu64, g_array_index(frame_cycles, uint64_t, i) -
		g_array_index(frame_cycles, uint64_t, i - 1));
    fprintf(f, "\n");
    fprintf(f, "frame_insns");
    for (guint i = 1; i < frame_insns->len; i++)
	fprintf(f, " %" PRIu64, g_array_index(frame_insns, uint64_t, i) -
		g_array_index(frame_insns, uint64_t, i - 1));
    fprintf(f, "\n");
    fprintf(f, "render_cycles");
    for (guint i = 1; i < frame_render_cycles->len; i++)
	fprintf(f, " %" PRIu64, g_array_index(frame_render_cycles, uint64_t, i) -
		g_array_index(frame_render_cycles, uint64_t, i - 1));
    fprintf(f, "\n");
    fprintf(f, "render_insns");
    for (guint i = 1; i < frame_render_insns->len; i++)
	fprintf(f, " %" PRIu64, g_array_index(frame_render_insns, uint64_t, i) -
		g_array_index(frame_render_insns, uint64_t, i - 1));
    fprintf(f, "\n");
    fprintf(f, "pcs\n");
    for (guint i = 0; i < all_insns->len; i++)
    {
	struct insn *in = g_ptr_array_index(all_insns, i);
	if (in->count)
	    fprintf(f, "%" PRIx64 " %" PRIu64 " %" PRIu64 "\n", in->pc, in->count, in->cycles);
    }
    fclose(f);
    if (wi_n)
    {
	char *wpath = g_strconcat(out_path, ".wi", NULL);
	FILE *wf = fopen(wpath, "w");
	g_free(wpath);
	if (wf)
	{
	    fprintf(wf, "wi mask %d regs %x ranges %d head %" PRIu64 " sub %" PRIu64 " reg %" PRIu64 " headk %" PRIu64
		    " scans %" PRIu64 " bumps %" PRIu64 " frames %u\n", p_wi, wi_regs, wi_n, wi_stat[WI_HEAD],
		    wi_stat[WI_SUB], wi_stat[WI_REG], wi_stat[WI_HEADK], wi_scans, wi_bumps,
		    frame_cycles->len ? frame_cycles->len - 1 : 0);
	    for (int k = 0; k < wi_n; k++)
	    {
		uint32_t c[5] = { 0, 0, 0, 0, 0 };
		for (uint32_t i = 0; i < wir[k].hw && i < wir[k].nw; i++)
		    c[wir[k].cls[i]]++;
		fprintf(wf, "range %" PRIx64 "-%" PRIx64 " words %u keep %u head %u sub %u reg %u headk %u\n", wir[k].lo,
			wir[k].hi, wir[k].hw, c[0], c[1], c[2], c[3], c[4]);
	    }
	    fclose(wf);
	}
    }
    if (p_fsplit)
    {
	fsplit_write(0);
	fsplit_write(1);
    }
    if (p_ctx)
	ctx_write();
    /* The cache misses of every instruction address, beside the results */
    if (p_wpages && ipage_miss0)	/* (perf/sram-rank: the window alone) */
	for (uint32_t pg = 0; pg < (1u << 20); pg++)
	{
	    ipage_miss[pg] -= ipage_miss0[pg];
	    dpage_miss[pg] -= dpage_miss0[pg];
	    ipage_stall[pg] -= ipage_stall0[pg];
	    dpage_stall[pg] -= dpage_stall0[pg];
	}
    if (p_wpages && dline_miss0)
    {
	GHashTableIter it;
	gpointer k, v;
	g_hash_table_iter_init(&it, dline_miss0);
	while (g_hash_table_iter_next(&it, &k, &v))
	{
	    guint n = GPOINTER_TO_UINT(g_hash_table_lookup(dline_miss, k)) - GPOINTER_TO_UINT(v);
	    if (n)
		g_hash_table_insert(dline_miss, k, GUINT_TO_POINTER(n));
	    else
		g_hash_table_remove(dline_miss, k);
	}
    }
    if (p_pages)
    {
	char *ppath = g_strconcat(out_path, ".pages", NULL);
	FILE *pf = fopen(ppath, "w");
	g_free(ppath);
	for (uint32_t pg = 0; pf && pg < (1u << 20); pg++)
	    if (ipage_miss[pg])
		fprintf(pf, "ipage %x %u %" PRIu64 "\n", pg << 12, ipage_miss[pg], ipage_stall[pg]);
	for (uint32_t pg = 0; pf && pg < (1u << 20); pg++)
	    if (dpage_miss[pg])
		fprintf(pf, "dpage %x %u %" PRIu64 "\n", pg << 12, dpage_miss[pg], dpage_stall[pg]);
	if (pf)
	    fclose(pf);
    }
    if (p_dlines)
    {
	char *lpath = g_strconcat(out_path, ".dlines", NULL);
	FILE *lf = fopen(lpath, "w");
	GHashTableIter it;
	gpointer k, v;
	g_free(lpath);
	g_hash_table_iter_init(&it, dline_miss);
	while (lf && g_hash_table_iter_next(&it, &k, &v))
	    fprintf(lf, "%x %u\n", (GPOINTER_TO_UINT(k) - 1) << LINE_SHIFT, GPOINTER_TO_UINT(v));
	if (lf)
	    fclose(lf);
    }
    if (p_causes)
    {
	/* FILE.causes: per instruction address, the cycles its fetch misses and its data read misses stalled it
	 * (each includes the wait for the bus: fwait is that part), its store misses and the cycles it waited for a
	 * full write buffer; FILE.slines: store misses per 32-byte line */
	char *cpath = g_strconcat(out_path, ".causes", NULL);
	FILE *cf = fopen(cpath, "w");
	GHashTableIter it;
	gpointer k, v;
	g_free(cpath);
	if (cf)
	{
	    fprintf(cf, "pc istall dstall smiss wstall fwait\n");
	    for (guint i = 0; i < all_insns->len; i++)
	    {
		struct insn *in = g_ptr_array_index(all_insns, i);
		if (in->istall || in->dstall || in->smiss || in->wstall)
		    fprintf(cf, "%" PRIx64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 "\n", in->pc,
			    in->istall, in->dstall, in->smiss, in->wstall, in->fwait);
	    }
	    fclose(cf);
	}
	cpath = g_strconcat(out_path, ".slines", NULL);
	cf = fopen(cpath, "w");
	g_free(cpath);
	g_hash_table_iter_init(&it, sline_miss);
	while (cf && g_hash_table_iter_next(&it, &k, &v))
	    fprintf(cf, "%x %u\n", (GPOINTER_TO_UINT(k) - 1) << LINE_SHIFT, GPOINTER_TO_UINT(v));
	if (cf)
	    fclose(cf);
    }
    if (utlb_pcs)
    {
	char *upath = g_strconcat(out_path, ".utlb", NULL);
	FILE *uf = fopen(upath, "w");
	g_free(upath);
	for (uint32_t n = 0; uf && n < UTLB_PCS_N; n++)
	    if (utlb_pcs[n].n)
		fprintf(uf, "%08x %08x %s %u\n", (unsigned) (utlb_pcs[n].key >> 32), (unsigned) utlb_pcs[n].key & ~3u,
			(utlb_pcs[n].key & 3) == 1 ? "4K" : (utlb_pcs[n].key & 3) == 2 ? "64K" : "1M", utlb_pcs[n].n);
	if (uf)
	    fclose(uf);
    }
    if (p_pages && tlb_miss_map)
    {
	char *tpath = g_strconcat(out_path, ".tlb", NULL);
	FILE *tf = fopen(tpath, "w");
	GHashTableIter it;
	gpointer k, v;
	g_free(tpath);
	g_hash_table_iter_init(&it, tlb_miss_map);
	while (tf && g_hash_table_iter_next(&it, &k, &v))
	{
	    uint32_t key = GPOINTER_TO_UINT(k);
	    uint32_t kind = key & 3u, addr = key & ~3u;
	    fprintf(tf, "tpage %08x %s %u\n", addr, kind == 1 ? "4K" : kind == 2 ? "64K" : "1M", GPOINTER_TO_UINT(v));
	}
	if (tf)
	    fclose(tf);
    }
    if (p_wcauses)
    {
	char *wpath = g_strconcat(out_path, ".wcauses", NULL);
	FILE *wf = fopen(wpath, "w");
	g_free(wpath);
	if (wf)
	{
	    fprintf(wf, "pc count cycles imiss dmiss istall dstall smiss wstall fwait itlb dtlb tlbstall\n");
	    for (guint i = 0; i < all_insns->len; i++)
	    {
		struct insn *in = g_ptr_array_index(all_insns, i);
		if (in->m_count != in->b_count || in->m_cycles != in->b_cycles || in->m_imiss != in->b_imiss ||
		    in->m_dmiss != in->b_dmiss || in->m_smiss != in->b_smiss || in->m_dtlb != in->b_dtlb)
		    fprintf(wf, "%" PRIx64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64
			    " %" PRIu64 " %" PRIu64 " %" PRIu64 " %u %u %" PRIu64 "\n", in->pc, in->m_count - in->b_count,
			    in->m_cycles - in->b_cycles, in->m_imiss - in->b_imiss, in->m_dmiss - in->b_dmiss,
			    in->m_istall - in->b_istall, in->m_dstall - in->b_dstall, in->m_smiss - in->b_smiss,
			    in->m_wstall - in->b_wstall, in->m_fwait - in->b_fwait, in->m_itlb - in->b_itlb,
			    in->m_dtlb - in->b_dtlb, in->m_tlbstall - in->b_tlbstall);
	    }
	    fclose(wf);
	}
    }
    if (p_rtag)
    {
	char *rpath = g_strconcat(out_path, ".rtag", NULL);
	FILE *rf = fopen(rpath, "w");
	GHashTableIter it;
	gpointer k, v;
	g_free(rpath);
	if (rf)
	{
	    fprintf(rf, "kind cpu key calls insns cycles imiss dmiss smiss tlbmiss tlbstall\n");
	    g_hash_table_iter_init(&it, rtag_mark);
	    while (g_hash_table_iter_next(&it, &k, &v))
	    {
		uint64_t key = *(uint64_t *) k, *a = v, *b = g_hash_table_lookup(rtag_first, k);
		if (b && a[0] == b[0])
		    continue;
		fprintf(rf, "%c %u %08x", (char) (key >> 40), (unsigned) (key >> 32) & 0xFF, (uint32_t) key);
		for (int j = 0; j < RTAG_N; j++)
		    fprintf(rf, " %" PRIu64, a[j] - (b ? b[j] : 0));
		fprintf(rf, "\n");
	    }
	    fclose(rf);
	}
    }
    char *mpath = g_strconcat(out_path, ".misses", NULL);
    f = fopen(mpath, "w");
    g_free(mpath);
    if (!f)
	return;
    fprintf(f, "pc imiss dmiss stale\n");
    for (guint i = 0; i < all_insns->len; i++)
    {
	struct insn *in = g_ptr_array_index(all_insns, i);
	if (in->imiss || in->dmiss || in->stale)
	    fprintf(f, "%" PRIx64 " %" PRIu64 " %" PRIu64 " %" PRIu64 "\n", in->pc, in->imiss, in->dmiss, in->stale);
    }
    fclose(f);
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info,
					   int argc, char **argv)
{
    for (int i = 0; i < argc; i++)
    {
	char *eq = strchr(argv[i], '=');
	if (!eq)
	    continue;
	*eq = 0;
	const char *v = eq + 1;
	if (!strcmp(argv[i], "out"))
	    out_path = g_strdup(v);
	else if (!strcmp(argv[i], "mark"))
	    mark_addr = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "repl"))
	    p_repl = !strcmp(v, "random") ? 2 : !strcmp(v, "counter") ? 1 : 0;
	else if (!strcmp(argv[i], "imap"))
	    load_imap(v);
	else if (!strcmp(argv[i], "ibase"))
	    ibase = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "rstart"))
	    render_start_addr = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "rend"))
	    render_end_addr = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "dfastlo"))
	    dfast_lo = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "dfasthi"))
	    dfast_hi = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "dfill"))
	    p_dfill = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "dwrite"))
	    p_dwrite = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "dwt"))
	    p_dwt = strtoul(v, NULL, 0);
	else if (!strcmp(argv[i], "mcr"))
	    p_mcr = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "jitlo"))
	    jit_lo = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "jithi"))
	    jit_hi = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "inval"))
	    inval_addr = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "fastlo"))
	    fast_lo = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "fasthi"))
	    fast_hi = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "fastfill"))
	    p_fast_fill = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "fast"))
	{
	    char *dash;
	    uint64_t lo = strtoull(v, &dash, 16);
	    if (*dash != '-')
	    {
		fprintf(stderr, "arm926: fast=LO-HI\n");
		return -1;
	    }
	    fast_range(lo, strtoull(dash + 1, NULL, 16), 1);
	}
	else if (!strcmp(argv[i], "fastfile"))
	{
	    FILE *ff = fopen(v, "r");
	    unsigned long long lo, hi;
	    if (!ff)
	    {
		fprintf(stderr, "arm926: can't read %s\n", v);
		return -1;
	    }
	    while (fscanf(ff, "%llx %llx", &lo, &hi) == 2)
		fast_range(lo, hi, 1);
	    fclose(ff);
	}
	else if (!strcmp(argv[i], "presentcycles"))
	    presentcycles = atoi(v);
	else if (!strcmp(argv[i], "presentwait"))
	    presentwait_addr = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "presentmark"))
	    presentmark_addr = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "pcmmark"))
	    pcmmark_addr = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "pcmbuf"))
	    pcmbuf_addr = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "fastmark"))
	    fastmark_addr = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "wi"))
	    p_wi = (int) strtoul(v, NULL, 0);
	else if (!strcmp(argv[i], "wiregs"))
	    wi_regs = (uint32_t) strtoul(v, NULL, 16);
	else if (!strcmp(argv[i], "wir"))
	{
	    char *dash;
	    uint64_t lo = strtoull(v, &dash, 16), hi;
	    if (*dash != '-' || wi_n == WI_MAXR || (hi = strtoull(dash + 1, NULL, 16)) <= lo || ((lo | hi) & 3))
	    {
		fprintf(stderr, "arm926: wir=LO-HI (hex, word aligned, at most %d)\n", WI_MAXR);
		return -1;
	    }
	    wir[wi_n].lo = lo;
	    wir[wi_n].hi = hi;
	    wir[wi_n].nw = (uint32_t) ((hi - lo) / 4);
	    wir[wi_n].cls = g_new0(uint8_t, wir[wi_n].nw);
	    wir[wi_n].fen = g_new0(int32_t, wir[wi_n].nw);
	    wi_n++;
	}
	else if (!strcmp(argv[i], "fsplit"))
	    p_fsplit = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "gmmusyms"))
	{
	    if (gm_load(v))
	    {
		fprintf(stderr, "arm926: gmmusyms=: no stub9_* memory stubs in %s\n", v);
		return -1;
	    }
	}
	else if (!strcmp(argv[i], "gmmu"))
	    p_gmmu = atoi(v);
	else if (!strcmp(argv[i], "gmmutlb"))
	    gm_tlb = strtoul(v, NULL, 0);
	else if (!strcmp(argv[i], "gmmudtcm"))
	    gm_dtcm = strtoul(v, NULL, 0);
	else if (!strcmp(argv[i], "gmmufault"))
	    p_gm_fault = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "gmmupage"))
	    p_gm_page = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "gmmubig"))
	    p_gm_big = atoi(v);
	else if (!strcmp(argv[i], "pertb"))
	    p_pertb = atoi(v);
	else if (!strcmp(argv[i], "bulk"))
	    p_bulk = atoi(v);
	else if (!strcmp(argv[i], "ctxsyms"))
	    ctx_syms_path = g_strdup(v);
	else if (!strcmp(argv[i], "ctxmap"))
	    ctx_map_path = g_strdup(v);
	else if (!strcmp(argv[i], "ctxprobe"))
	    ctx_probe_addr = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "ctxirqfn"))
	    ctx_irqfn_addr = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "ctxirqfn2"))
	    ctx_irqfn_addr2 = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "ctxirqfn3"))
	    ctx_irqfn_addr3 = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "o_cpsr"))
	    o_cpsr = atoi(v);
	else if (!strcmp(argv[i], "o_arm7"))
	    o_arm7 = atoi(v);
	else if (!strcmp(argv[i], "o_iep"))
	    o_iep = atoi(v);
	else if (!strcmp(argv[i], "o_noods"))
	    o_noods = atoi(v);
	else if (!strcmp(argv[i], "o_halted"))
	    o_halted = atoi(v);
	else if (!strcmp(argv[i], "o_usr13"))
	    o_usr13 = atoi(v);
	else if (!strcmp(argv[i], "o_r13"))
	    o_r13 = atoi(v);
	else if (!strcmp(argv[i], "o_bank"))
	    o_bank = atoi(v);
	else if (!strcmp(argv[i], "o_nextpc"))
	    o_nextpc = atoi(v);
	else if (!strcmp(argv[i], "isize"))
	    p_isize = atoi(v);
	else if (!strcmp(argv[i], "iways"))
	    p_iways = atoi(v);
	else if (!strcmp(argv[i], "dsize"))
	    p_dsize = atoi(v);
	else if (!strcmp(argv[i], "dways"))
	    p_dways = atoi(v);
	else if (!strcmp(argv[i], "pages"))
	    p_pages = atoi(v);
	else if (!strcmp(argv[i], "dlines"))
	    p_dlines = atoi(v);
	else if (!strcmp(argv[i], "wpages"))
	    p_wpages = atoi(v);
	else if (!strcmp(argv[i], "causes"))
	    p_causes = atoi(v);
	else if (!strcmp(argv[i], "wcauses"))
	    p_wcauses = atoi(v);
	else if (!strcmp(argv[i], "rtag"))
	{
	    if (rtag_load(v))
		return -1;
	}
	else if (!strcmp(argv[i], "itrace"))
	{
	    itrace_f = fopen(v, "wb");
	    if (!itrace_f)
	    {
		fprintf(stderr, "arm926: can't write %s\n", v);
		exit(1);
	    }
	    itrace_buf = g_new(uint32_t, ITRACE_CAP + 2);
	}
	else if (!strcmp(argv[i], "itrace_from"))
	    itrace_from = strtoll(v, NULL, 0);
	else if (!strcmp(argv[i], "itrace_n"))
	    itrace_n = strtoll(v, NULL, 0);
	else if (!strcmp(argv[i], "fill"))
	    p_fill = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "write"))
	    p_write = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "word"))
	    p_word = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "first"))
	    p_first = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "beat"))
	    p_beat = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "rowread"))
	    p_rowread = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "rowgap"))
	    p_rowgap = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "wrong"))
	    p_wrong = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "wrongfills"))
	    p_wrong_fills = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "iline"))
	    p_iline = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "ifastfill"))
	    p_ifastfill = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "entry"))
	    p_entry = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "scatter"))
	    p_scatter = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "writeback"))
	    p_writeback = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "tlb"))
	    p_tlb = atoi(v);
	else if (!strcmp(argv[i], "tlbsec"))
	    p_tlb_sec = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "tlbpage"))
	    p_tlb_page = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "tlbspage"))
	    p_tlb_spage = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "profclock"))
	    profclock_addr = strtoull(v, NULL, 16);
	else if (!strcmp(argv[i], "ifill"))
	    p_ifill = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "clockcost"))
	    p_clockcost = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "lcdperiod"))
	    p_lcd_period = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "lcdbusy"))
	    p_lcd_busy = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "utlb"))
	{
	    p_utlb = atoi(v);
	    if (p_utlb < 0 || p_utlb > 16)
	    {
		fprintf(stderr, "arm926: utlb=0 to 16\n");
		return -1;
	    }
	}
	else if (!strcmp(argv[i], "tlbalt"))
	    tlb_alt_init(v);
	else if (!strcmp(argv[i], "utlbpcs"))
	{
	    if (atoi(v) && !utlb_pcs)
		utlb_pcs = calloc(UTLB_PCS_N, sizeof *utlb_pcs);
	}
	else if (!strcmp(argv[i], "utlbsec"))
	    p_utlb_sec = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "utlbpage"))
	    p_utlb_page = strtoull(v, NULL, 0);
	else if (!strcmp(argv[i], "tlbsplit"))
	{
	    char *e;
	    unsigned long mb = strtoul(v, &e, 16), chunks = *e == ':' ? strtoul(e + 1, NULL, 16) : 0;
	    if (mb >= 4096 || !chunks || chunks > 0xFFFFu)
	    {
		fprintf(stderr, "arm926: tlbsplit=MB:CHUNKS\n");
		return -1;
	    }
	    tlb_mb[mb].split = 1;
	    tlb_mb[mb].small_mask = (uint16_t) chunks;
	    tlb_mb[mb].in_sram = 1;
	}
	else if (!strcmp(argv[i], "tlbsdram"))
	{
	    char *e;
	    unsigned long lo = strtoul(v, &e, 16), hi = *e == '-' ? strtoul(e + 1, NULL, 16) : lo;
	    for (unsigned long mb = lo; mb <= hi && mb < 4096; mb++)
	    {
		tlb_mb[mb].split = 1;
		tlb_mb[mb].small_mask = 0xFFFFu;
		tlb_mb[mb].in_sram = 0;
	    }
	}
	else
	{
	    fprintf(stderr, "arm926: unknown argument %s\n", argv[i]);
	    return -1;
	}
    }
    if (ctx_syms_path)
    {
	if (!ctx_probe_addr || !ctx_irqfn_addr || !o_arm7 || !o_iep || !o_noods || !o_usr13 || !o_bank)
	{
	    fprintf(stderr, "arm926: ctxsyms= needs ctxprobe=, ctxirqfn= and the o_*= offsets (tools/cpu/cpuprof_offsets.sh)\n");
	    return -1;
	}
	if (ctx_load(ctx_syms_path, ctx_map_path))
	    return -1;
	p_ctx = 1;
	p_pertb = 0;	/* (its model reads guest memory at each instruction: fast-model's late run would see later stores) */
    }
    if (p_gmmu)
    {
	if (!gm_ents)
	{
	    fprintf(stderr, "arm926: gmmu= needs gmmusyms=\n");
	    return -1;
	}
	p_pertb = 0;	/* (it reads registers and guest memory at the stubs' entries) */
    }
    if (p_fsplit || wi_n || p_wcauses || p_rtag)
	p_bulk = 0;	/* (fsplit / wcauses read the records' counts at every mark; wi= changes ipc and drops words as it
			 * runs; rtag= sees a tag's end at its instruction) */
    if (p_pertb)
    {
	sb = qemu_plugin_scoreboard_new(sizeof(struct sbe));
	sb_tb = (qemu_plugin_u64) { sb, offsetof(struct sbe, tb) };
	sb_done = (qemu_plugin_u64) { sb, offsetof(struct sbe, done) };
	sb_exec = (qemu_plugin_u64) { sb, offsetof(struct sbe, exec) };
	tbds = g_hash_table_new(tbd_hash, tbd_equal);
    }
    if (!mark_addr)
	counting = 1;
    if (!p_fast_fill)
	p_fast_fill = p_fill / 4;
    if (p_pages)
    {
	ipage_miss = g_new0(uint32_t, 1u << 20);
	dpage_miss = g_new0(uint32_t, 1u << 20);
	ipage_stall = g_new0(uint64_t, 1u << 20);
	dpage_stall = g_new0(uint64_t, 1u << 20);
	if (p_tlb)
	    tlb_miss_map = g_hash_table_new(g_direct_hash, g_direct_equal);
	if (p_wpages == 2)
	    page_interval = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
    }
    if (p_dlines)
    {
	dline_miss = g_hash_table_new(g_direct_hash, g_direct_equal);
	if (p_wpages == 2)
	    dline_interval = g_hash_table_new(g_direct_hash, g_direct_equal);
    }
    if (p_causes)
	sline_miss = g_hash_table_new(g_direct_hash, g_direct_equal);
    if (jit_hi > jit_lo)
	jit_dirty = g_new0(uint8_t, ((jit_hi - jit_lo) >> LINE_SHIFT) + 2);
    if ((pcmmark_addr || pcmbuf_addr) &&
        (!pcmmark_addr || !pcmbuf_addr || !presentmark_addr || !inval_addr || !jit_dirty)) {
        fprintf(stderr, "arm926: PCM observation needs a return hook, buffer, LCD hook and JIT tracking\n");
        return -1;
    }
    if (presentmark_addr) {
#if QEMU_PLUGIN_VERSION >= 5
        present_log = observer_log(".pictures");
        if (!present_log) return -1;
        if (pcmmark_addr) {
            pcm_log = observer_log(".pcm");
            stale_log = observer_log(".stale");
            stale_events = observer_log(".stale-events");
            if (!pcm_log || !stale_log || !stale_events) return -1;
            pcm_reg = g_byte_array_new();
            pcm_bytes = g_byte_array_new();
            pcm_digest = g_checksum_new(G_CHECKSUM_SHA256);
        }
        stamp_bytes = g_byte_array_new();
        source_bytes = g_byte_array_new();
        portrait_bytes = g_byte_array_new();
#else
        fprintf(stderr, "arm926: the LCD observer needs QEMU plugin API 5 or newer\n");
        return -1;
#endif
    }
    cache_init(&icache, p_isize, p_iways);
    cache_init(&dcache, p_dsize, p_dways);
    frame_cycles = g_array_new(FALSE, FALSE, sizeof(uint64_t));
    frame_insns = g_array_new(FALSE, FALSE, sizeof(uint64_t));
    for (int k = 0; k < 2; k++)
    {
	class_frames[k] = g_array_new(FALSE, FALSE, sizeof(uint64_t));
	class_frame_insns[k] = g_array_new(FALSE, FALSE, sizeof(uint64_t));
    }
    frame_render_cycles = g_array_new(FALSE, FALSE, sizeof(uint64_t));
    frame_render_insns = g_array_new(FALSE, FALSE, sizeof(uint64_t));
    all_insns = g_ptr_array_new();
    by_pc_word = g_hash_table_new(pc_word_hash, pc_word_equal);
    qemu_plugin_register_vcpu_init_cb(id, vcpu_init);
    qemu_plugin_register_vcpu_tb_trans_cb(id, vcpu_tb_trans);
    qemu_plugin_register_atexit_cb(id, plugin_exit, NULL);
    return 0;
}
