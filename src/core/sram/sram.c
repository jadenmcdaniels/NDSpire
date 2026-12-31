/* M7: the program's hottest 4 KB pages run from the CX II's on-chip SRAM. The mover is gpSP r19's
 * (nspire_sram.c; itself PocketSNES's sram_code_*), with
 * what differs marked "nds4nspire:" (PROVENANCE.md lists it; DEVNOTES "M7 on-chip SRAM" has the decisions and what is
 * still not as gpSP does it, FINDINGS Part 28 the ranking that chose the pages, notes/review-sram1.md the review).
 *
 * Two mappings, each gpSP's mechanism on its own pages, table slots and record:
 *  - the hot stretch (static: code that never changes), mapped once per program start (sram_start, or at the first
 *    nds_core_open with the switch on) and left until the program quits (sram_quit) or the switch goes off, as gpSP maps
 *    its hot stretch: src/core/sram/hot_sections.ld puts the functions with the most model ms given back per byte first
 *    in .text between nds_hot_begin and nds_hot_end; up to 7 pages, coarse-table slots 0-1, record at +0xC00 (gpSP's
 *    place);
 *  - the ARM9 JIT arena's first two pages (the stubs' copy every translated block calls, and the first blocks; heap,
 *    written while mapped: "dynamic", copied back at the stop), mapped at nds_core_open and undone at nds_core_close;
 *    nds_core_reset keeps the arena and so its mapping (jit.c jit_park); 2 pages, table slot 2, record at +0xE00.
 * Level 2 (nds_sram 2; only after level 1's mapping of the hot stretch was made and verified in the same run): the same
 * two mappings with more pages: the hot stretch's next 9 pages, and in the dynamic mapping the JIT's hot zones (the
 * ARM9 arena's first 10 pages, the ARM7's first 4) and the context's and the Core's hottest lines (FINDINGS Part 38 has
 * the ranking and the budget), on 26
 * pages of 0xA4008000-0xA4021FFF and a second table page 0xA4022000 for the megabytes that come in: the boot loader's
 * bytes, the same in both dumps (RESEARCH.txt 2.3, "second choice"); each is checked against the dumps' CRC-32 before
 * it is used (a page that differs: level 2 is off), saved and put back like level 1's.
 * Level 3 (nds_sram 5, EXP-0116): the same two mappings with the 13 pages left, 0xA4023000, 0xA4027000-2AFFF, 0xA4034000
 * and 0xA4036000-3CFFF, or those of them nds_sram_l3 allows. No more megabytes and no more tables: the hot stretch's
 * mapping goes on past nds_hot_end into the code and the hot static data the linker puts there (the data's pages are
 * dynamic: copied back at the stop), the dynamic mapping takes more of the Core's and the context's pages. These pages
 * hold power-on noise in part, different at every start, so there is no checksum of a page to test them against: on the
 * calculator only pages that tools/sram_probe/sram3_probe.c has watched and written on a CX II are used (SRAM_L3_PROVEN,
 * 0 until then).
 * Their pages are copied into SRAM pages nothing had written since power-on in two CX II SRAM dumps
 * (handoff-2026-11-09/sram/RESEARCH.txt 2.3: 0xA4030000-33FFF, 0xA4024000-26FFF, 0xA403D000-3EFFF), and each megabyte
 * they are in gets a second-level table (in 0xA402B000, a page of zeros in both dumps) that maps everything else to the
 * same physical memory as before (64 KB pages; 4 KB pages in the 64 KB around the moved ones) and the moved pages to
 * their SRAM copies, with the section's access and cache bits. Everything keeps its address.
 *
 * Writes, all of them (level 1): the 9 SRAM pages of sram_page[] and the table page 0xA402B000 (constants: sram_guard is asserted
 * on them before any write, and run on the addresses a record from a dead run gives), and in the OS's first-level
 * table at 0xA4004000 the entries of at most 3 megabytes, each checked to be a 1:1 section of normal memory
 * (0x10000000-0x13FFFFFF) before it is replaced and to point at our own table before it is put back. Never the rest of
 * the SRAM's first 32 KB, the clock switch's page 0xA4035000 or the top page 0xA403F000. Every SRAM byte used is saved
 * first and put back when the last mapping goes.
 *
 * A marker (the frontend's, sram_set_marker) is written and closed before the first SRAM write of a run and removed
 * once all is back with nothing found changed. Records next to the tables let the next start undo a mapping that is
 * still there (sram_boot: the program died, the OS did not), gpSP's too.
 *
 * Builds that are not the calculator's run the same code on a simulated MMU (a fake first-level table, a 256 KB buffer
 * for the SRAM's physical addresses): tests/suites/sram_map checks the tables, the records, the undo and the put-back
 * there; under qemu the switch also tells the ARM926 plugin which lines now fill from SRAM (sram_model_mark). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sram.h"

typedef uint32_t u32;
typedef uint8_t u8;

int nds_sram;
/* the switch's values (sram.h): 1 level 1, 2 level 2, 3 TEST (level 1's tables), 4 TEST 2 (level 2's tables), 5 level 3 */
#define TABLES_ONLY() (nds_sram == 3 || nds_sram == 4)
#define WANT_L2() (nds_sram == 2 || nds_sram == 4 || nds_sram == 5)
uint32_t nds_sram_l3 = SRAM_L3_ALL;
#if !NDS_SRAM_LEVEL3
#define L3_MASK() 0u
#elif defined(_TINSPIRE)
#define L3_MASK() (nds_sram_l3 & SRAM_L3_ALL & SRAM_L3_PROVEN)
#else
#define L3_MASK() (nds_sram_l3 & SRAM_L3_ALL)
#endif
#define IS_L3(level) (NDS_SRAM_LEVEL3 && (level) == 3)
#define WANT_L3() (nds_sram == 5 && L3_MASK())
uint32_t nds_sram_avoid;       /* measurement knob (headless sramavoid=MASK): level 2's dynamic regions treated as in a megabyte
                                * the mover may not take, a bit each in core_regions' order; all of them: refused, as one was before */
uint32_t nds_sram_plan = 3;   /* measurement knob (headless sramplan=): 1 the ARM9 arena's pages, 2 the hot stretch */
uint32_t sram_test_flags, sram_test_stale_mb;

/* nds4nspire (review-sram1 finding 1): a stop found an SRAM code page changed by someone else: for the rest of the run
 * no mapping is made and the marker is never removed again (gpSP stops once a run, so its one stop leaves the marker
 * and nothing maps again; here a core's close, reset or open may come after it) */
static int sram_tainted;
static int (*marker_fn)(int on);
static int marker_written;      /* this run wrote the marker and has not removed it */
static int marker_hold;         /* internal remap in progress: keep the marker on flash instead of deleting and rewriting it */
static int start_refused;       /* sram_start said no in this run: not tried again at every open */

/* the hot stretch's ends (hot_sections.ld puts them around the chosen functions) */
__attribute__((section(".text.nds_hot_begin"), noinline, used)) void nds_hot_begin(void) { __asm__ volatile (""); }
__attribute__((section(".text.nds_hot_end"), noinline, used)) void nds_hot_end(void) { __asm__ volatile (""); }

/* qemu: the plugin's fastmark= watches this function's first instruction (r0 = va, r1 = len, r2 = on) */
__attribute__((noinline, noclone, noipa)) void sram_model_mark(uint32_t va, uint32_t len, uint32_t on)
{
    __asm__ volatile ("" : : "r" (va), "r" (len), "r" (on) : "memory");
}

#define SRAM_START   0xA4000000u
#define SRAM_TTB     0xA4004000u   /* the OS's first-level table (CX II, OS 6.4) */
#define SRAM_TABLES  0xA402B000u   /* level 1's table page: coarse tables (1 KB each) in slots 0-2, our records at +0xC00
                                     * and +0xE00 */
#define SRAM_TABLES2 0xA4022000u   /* level 2's table page: slots 3-6 (sram_page[]: why this page) */
#define SRAM_SLOTS   7
#define SRAM_RECORD1 (SRAM_TABLES + 0x800)   /* gpSP's older GPS1 record (its magic word cleared as gpSP does) */
#define SRAM_MAGIC   0x3253444Eu   /* nds4nspire: "NDS2" (struct sram_record) */
#define SRAM_MAGIC3  0x3353444Eu   /* "NDS3": NDS2's layout, some of its pages level 3's. Another magic because a build that knows
                                     * only level 2 would undo it without copying those pages back, over whatever lives there now */
#define SRAM_MAGIC1  0x3153444Eu   /* "NDS1": a level-1 build's record (gpSP's layout, struct sram_record_g) */
#define SRAM_MAGIC_GPSP  0x32535047u   /* gpSP r19's "GPS2" */
#define SRAM_MAGIC_GPSP1 0x31535047u   /* gpSP's older "GPS1" */

/* The pages nothing had written in either CX II dump, first choice first (RESEARCH.txt 2.3, 7.1: "whole pages
 * nothing has written: 24 25 26 2B 30 31 32 33 3D 3E"; 2B holds the tables). Not 0xA4035000 (the clock switch's), not
 * 0xA403F000 (the top could be a stack's: a guess). (gpSP's list, in gpSP's order.) */
static const u32 sram_page[SRAM_PAGES + SRAM_PAGES3] =
{
    0xA4030000u, 0xA4031000u, 0xA4032000u, 0xA4033000u,
    0xA4024000u, 0xA4025000u, 0xA4026000u, 0xA403D000u, 0xA403E000u,
    /* nds4nspire level 2: 0xA4008000-0xA4021FFF, the boot loader's code and data, the same in both dumps (RESEARCH.txt
     * 2.3: "second choice"). Their table page is the next one, 0xA4022000 (SRAM_TABLES2): of the 27 it holds the
     * fewest bytes that matter (2,709 of its 4,096 are zero, the end of the boot loader's image), and it is the one
     * farthest from the OS's first-level table at 0xA4004000-0xA4007FFF; 0xA4023000 above it is boot data nothing of
     * ours writes. */
    0xA4008000u, 0xA4009000u, 0xA400A000u, 0xA400B000u, 0xA400C000u, 0xA400D000u, 0xA400E000u, 0xA400F000u,
    0xA4010000u, 0xA4011000u, 0xA4012000u, 0xA4013000u, 0xA4014000u, 0xA4015000u, 0xA4016000u, 0xA4017000u,
    0xA4018000u, 0xA4019000u, 0xA401A000u, 0xA401B000u, 0xA401C000u, 0xA401D000u, 0xA401E000u, 0xA401F000u,
    0xA4020000u, 0xA4021000u,
    /* level 3: what neither level 1's list nor the boot loader's image covers and no table, clock switch or top page is in.
     * In both dumps they hold the boot loader's data in some 64-byte blocks (0xA4034000, 36000, 37000 and 3B000 whole) and
     * power-on noise in the others (0xA4039000 whole): tools/sram_probe/l3_known.py. Never 0xA402C000-0xA402FFFF (someone's
     * small tables), 0xA4035000 or 0xA403F000 */
    0xA4023000u, 0xA4027000u, 0xA4028000u, 0xA4029000u, 0xA402A000u, 0xA4034000u,
    0xA4036000u, 0xA4037000u, 0xA4038000u, 0xA4039000u, 0xA403A000u, 0xA403B000u, 0xA403C000u
};
/* level 2's pages as the boot loader leaves them: zlib's CRC-32 of 0xA4008000 + n x 4 KB, n = 0..26 (the 26 pages
 * above, then the table page), the same in two CX II dumps (computed from pocketsnes-nspire's
 * tests/calc/{dma-run1,sram-latest}/pocketsnes_sram.bin; a checksum, not the bytes) */
static const u32 l2_crc_dumps[SRAM_PAGES2 + 1] =
{
    0x90e553c2u, 0xadf255f1u, 0x08b68ba4u, 0x759984d8u, 0x1d280356u, 0xb91d8da8u, 0x5b28c57bu, 0xd97ce95bu,
    0x12aa274bu, 0x881b2a31u, 0x78778ddeu, 0x1612edbdu, 0x9b2f84b9u, 0x032100bbu, 0xc6074b1au, 0x38b16ad6u,
    0x94a1dcecu, 0x1e61b117u, 0x9784e60bu, 0x24025774u, 0x318197cbu, 0xfdfd3980u, 0x166934e7u, 0xe77f2463u,
    0x98d56685u, 0x27b0fddfu, 0xa963fddau
};
_Static_assert(SRAM_PAGES == 35, "level 1's 9 and level 2's 26");

/* nds4nspire: the trap on our SRAM addresses: [pa, pa + len) inside the table page or one of sram_page[], never the
 * OS's first 32 KB, the clock switch's page or the top page. The mover's own write addresses are constants checked by
 * sram_check_lists() once before the first write (on the calculator the compiler folds that to nothing: it holds by
 * construction); a dead run's record gives addresses that are checked here at run time (sram_boot). */
static int sram_guard(u32 pa, u32 len)
{
    u32 n;
    if (len == 0 || len > 4096 || pa < 0xA4008000u || pa + len > 0xA403F000u || pa + len < pa)
        return 0;
    if ((pa & ~0xFFFu) != ((pa + len - 1) & ~0xFFFu))
        return 0;
    if ((pa & ~0xFFFu) == SRAM_TABLES || (pa & ~0xFFFu) == SRAM_TABLES2)
        return 1;
    for (n = 0; n < SRAM_PAGES; n++)
        if ((pa & ~0xFFFu) == sram_page[n])
            return (pa & ~0xFFFu) != 0xA4035000u;
    for (n = 0; n < SRAM_PAGES3; n++)   /* (level 3's: only those allowed) */
        if ((pa & ~0xFFFu) == sram_page[SRAM_PAGES + n])
            return L3_MASK() >> n & 1;
    return 0;
}
/* a page a record may name: read at a boot's undo, never written, so level 3's all count, whatever this run allows (the
 * run that died was allowed them) */
static __attribute__((noinline)) int sram_page_known(u32 pa)
{
    u32 n;
    for (n = 0; n < SRAM_PAGES3; n++)
        if (pa == sram_page[SRAM_PAGES + n])
            return 1;
    return sram_guard(pa, 4096);
}
int sram_test_guard(uint32_t pa, uint32_t len) { return sram_guard(pa, len); }

/* nds4nspire level 2: zlib's CRC-32 of a 4 KB page (a 16-entry table: a few ms for all 27 pages at 396 MHz) */
static u32 page_crc(const volatile u8 *p)
{
    static const u32 t[16] = { 0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u,
                               0x4DB26158u, 0x5005713Cu, 0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
                               0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu };
    u32 c = ~0u, n;
    for (n = 0; n < 4096; n++)
    {
        c ^= p[n];
        c = (c >> 4) ^ t[c & 15];
        c = (c >> 4) ^ t[c & 15];
    }
    return ~c;
}
uint32_t sram_test_page(int n) { return n >= 0 && n < SRAM_PAGES + SRAM_PAGES3 ? sram_page[n] : 0; }
uint32_t sram_test_crc(const void *page) { return page_crc((const volatile u8 *) page); }


/* What a mapping put where (at its record), for the next start if this run dies with the OS alive. dynamic: pages
 * written while they run (the JIT's arena), so their SRAM copy changes and goes back to normal memory. (gpSP's layout;
 * the record in the SRAM is only for the next start: this run keeps its own copy in RAM, review-sram1 finding 4.) */
struct sram_record
{
    u32 magic;                   /* nds4nspire: "NDS2"; "NDS3" when level 3's pages are among sram[] */
    u32 sections;                /* megabytes with a coarse table: 1 to SRAM_SECTIONS */
    u32 mb[SRAM_SECTIONS];       /* their first-level entries */
    u32 original[SRAM_SECTIONS]; /* the section descriptors they had */
    u32 table[SRAM_SECTIONS];    /* nds4nspire: each one's coarse table (a slot of SRAM_TABLES or SRAM_TABLES2) */
    u32 pages, dynamic;          /* the moved pages; a bit each: written while it runs */
    u32 va[SRAM_MAP_PAGES];      /* each one's address */
    u32 sram[SRAM_MAP_PAGES];    /* each one's SRAM copy */
    u32 sum[SRAM_MAP_PAGES];     /* each page's sum when copied */
};
_Static_assert(sizeof(struct sram_record) <= 0x200, "two records fit after the three tables");
/* the record's n-th SRAM page is one its level may have used */
static int record_page(const struct sram_record *r, u32 n)
{
    return r->magic == SRAM_MAGIC3 ? sram_page_known(r->sram[n]) : sram_guard(r->sram[n], 4096);
}
/* gpSP r19's record ("GPS2", nspire_sram.c) and a level-1 build's ("NDS1"): the same layout, table i in slot table0 + i */
struct sram_record_g
{
    u32 magic, sections, mb[3], original[3], pages, dynamic, va[9], sram[9], sum[9];
};
/* gpSP's older record (nspire_sram.c:206-213): pages in a row from va */
struct sram_record1
{
    u32 magic, sections, mb[2], original[2], va, pages, sram[7], sum[7];
};

/* nds4nspire: what a mapping may use at each level: its SRAM pages (indexes into sram_page[]) and its coarse-table
 * slots (0-2 in SRAM_TABLES, 3-6 in SRAM_TABLES2) */
struct sram_plan { u32 npages; const u8 *page; u32 ntables; const u8 *slot; };
static const u8 s1_pages[] = { 2, 3, 4, 5, 6, 7, 8 }, s1_slots[] = { 0, 1 };
static const u8 d1_pages[] = { 0, 1 }, d1_slots[] = { 2 };
/* level 2's budget (FINDINGS Part 38: every candidate page ranked by model ms given back, weighted to the test
 * scenes): the hot stretch 7 + 9 pages; the dynamic mapping 2 + 17: the ARM9 zone's next 8, the ARM7 zone's 4
 * (sram_zone_pages_l2), five pages of the context's and the Core's hottest lines */
static const u8 s2_pages[] = { 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17 }, s2_slots[] = { 0, 1 };
static const u8 d2_pages[] = { 0, 1, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34 },
                d2_slots[] = { 2, 3, 4, 5, 6 };
#define PLAN(p, t) { sizeof(p), p, sizeof(t), t }
_Static_assert(sizeof(s2_pages) + sizeof(d2_pages) == SRAM_PAGES && sizeof(s2_pages) <= SRAM_MAP_PAGES &&
               sizeof(d2_slots) <= SRAM_SECTIONS, "level 2 uses every page once");
/* level 3's (l3_plans): each mapping has level 2's number of pages and its share of those allowed. The hot stretch's gets
 * all of 0xA4010000-0xA401FFFF, 64 KB in a row at a 64 KB boundary, first: they back a 64 KB piece of it that one table
 * entry maps (big_chunk) */
static u8 s3_pages[sizeof(s2_pages) + SRAM_L3_STRETCH], d3_pages[sizeof(d2_pages) + SRAM_PAGES3 - SRAM_L3_STRETCH];
#define SRAM_BIG 0xA4010000u
#define BIG_PAGE 17u             /* its index in sram_page[] */
_Static_assert(sizeof(s3_pages) <= SRAM_MAP_PAGES && sizeof(d3_pages) <= SRAM_MAP_PAGES, "a record holds level 3's plan");

/* nds4nspire: the two mappings */
struct sram_inst
{
    const char *name;
    struct sram_plan plan[3];    /* level 1, level 2, level 3 (its pages: l3_plans) */
    u32 record;                  /* its record's address */
    int on, tables_only, level;  /* tables_only: TEST (nds_sram 3): the tables, nothing moved; level: 1 to 3 */
    struct sram_record live;     /* what it put where, in RAM */
    u8 use[SRAM_MAP_PAGES];      /* its n-th moved page's SRAM page (an index into sram_page[]): the plan's order, or as
                                  * big_chunk put them */
    u8 *saved;                   /* its SRAM pages' bytes */
    char state[160];
};
static struct sram_inst inst[2] =
{
    { "hot stretch", { PLAN(s1_pages, s1_slots), PLAN(s2_pages, s2_slots), PLAN(s3_pages, s2_slots) }, SRAM_TABLES + 0xC00, 0, 0, 1, { 0 }, { 0 }, 0,
      "hot stretch off" },
    { "arena", { PLAN(d1_pages, d1_slots), PLAN(d2_pages, d2_slots), PLAN(d3_pages, d2_slots) }, SRAM_TABLES + 0xE00, 0, 0, 1, { 0 }, { 0 }, 0,
      "arena off" },
};
static const struct sram_plan *plan_of(const struct sram_inst *m) { return &m->plan[m->level - 1]; }
/* how many of level 3's allowed pages mapping k gets (0 the hot stretch, 1 the dynamic one) */
static u32 l3_share(int k)
{
    u32 n, all = 0, s;
    for (n = 0; n < SRAM_PAGES3; n++)
        all += L3_MASK() >> n & 1;
    s = all < SRAM_L3_STRETCH ? all : SRAM_L3_STRETCH;
    return k == 0 ? s : all - s;
}
/* level 3's plans for the pages allowed now; only while neither mapping is on */
static void l3_plans(void)
{
    static const u8 d_own[] = { 0, 1, 9, 10, 11, 12, 13, 14, 15, 16, 33, 34 };   /* (never the hot stretch's) */
    u32 n, s = 0, d = sizeof(d_own), smax = (u32) sizeof(s2_pages) + l3_share(0);
    memcpy(d3_pages, d_own, sizeof(d_own));
    for (n = 0; n < 16 + 7 + SRAM_PAGES3; n++)
    {
        /* 0xA4010000-1FFFF, then the rest of level 1's pages, then level 3's */
        u32 pg = n < 16 ? BIG_PAGE + n : n < 23 ? n - 16 + 2 : SRAM_PAGES + n - 23;
        if (pg >= SRAM_PAGES && !(L3_MASK() >> (pg - SRAM_PAGES) & 1))
            continue;
        if (s < smax) s3_pages[s++] = (u8) pg;
        else d3_pages[d++] = (u8) pg;
    }
    inst[0].plan[2].npages = s;
    inst[1].plan[2].npages = d;
}
/* The SRAM page of each of the pages va[0..pages-1] into use[]: the plan's, in order. Level 3's hot stretch: when a whole
 * 64 KB piece of the addresses is among them, 0xA4010000-0xA401FFFF go to it in order, and one 64 KB entry can map it: the
 * CPU's few translation entries then hold 16 pages of code and data in one (in the model 0.1-0.7 ms a frame against 4 KB
 * entries: EXP-0116). Where the piece lies depends on where the program was loaded; none: 4 KB entries. Returns the
 * piece's address, or ~0. */
static u32 big_chunk(const struct sram_plan *p, const u32 *va, u32 pages, u8 *use)
{
    u32 n, k, at = ~0u, next = 0;
    int whole = NDS_SRAM_LEVEL3 && p->npages >= 16;
    for (n = 0; n < 16 && whole; n++)
        whole = p->page[n] == BIG_PAGE + n;
    for (n = 0; n < pages && whole && at == ~0u; n++)
        if (!(va[n] & 0xFFFFu))
        {
            u32 seen = 0;
            for (k = 0; k < pages; k++)
                if ((va[k] & ~0xFFFFu) == va[n])
                    seen |= 1u << (va[k] >> 12 & 15);
            if (seen == 0xFFFFu)
                at = va[n];
        }
    if (at != ~0u)
        next = 16;
    for (n = 0; n < pages; n++)
        use[n] = at != ~0u && (va[n] & ~0xFFFFu) == at ? (u8) (BIG_PAGE + (va[n] >> 12 & 15)) : p->page[next++];
    return at;
}
static u32 slot_addr(u32 k) { return k < 3 ? SRAM_TABLES + k * 0x400 : SRAM_TABLES2 + (k - 3) * 0x400; }
static int is_slot(u32 t)
{
    u32 k;
    for (k = 0; k < SRAM_SLOTS; k++)
        if (t == slot_addr(k))
            return 1;
    return 0;
}
static int plan_uses_b(const struct sram_plan *p)
{
    u32 k;
    for (k = 0; k < p->ntables; k++)
        if (p->slot[k] >= 3)
            return 1;
    return 0;
}
static u8 *saved_tables;         /* the table page's bytes: saved by the first mapping of a run, back with the last */
static u8 *saved_tables2;        /* level 2's table page: saved by the first mapping using it, back with the last */
static int level_cap = 3;        /* the highest level not refused in this run (the reason in why, for level why_level) */
static int why_level = 2;
static char why[160];
/* the level the switch asks for, and what is left of it after this run's refusals */
static int asked_level(void) { return WANT_L3() ? 3 : WANT_L2() ? 2 : 1; }
static int want_level(void) { int l = asked_level(); return l < level_cap ? l : level_cap; }
static void refused(int level, const char *state)
{
    why_level = level;
    snprintf(why, sizeof(why), "%s", state);
}
static int exit_set;
static char state_text[520] = "sram: off";

/* ---- nds4nspire: the machine under the mover. The calculator: CP15, the SRAM at its physical address (mapped 1:1).
 * Other builds: a simulated MMU, so that tests/suites/sram_map runs every line above the hardware calls. ---------- */
#if defined(_TINSPIRE)
#define SRAM_HW 1
static inline volatile u32 *S(u32 pa) { return (volatile u32 *) (uintptr_t) pa; }
static inline void *SB(u32 pa) { return (void *) (uintptr_t) pa; }

static u32 *first_level(void)
{
    u32 ttb;
    __asm__ volatile ("mrc p15, 0, %0, c2, c0, 0" : "=r" (ttb));
    return (u32 *) (ttb & 0xFFFFC000u);
}
static u32 ttb_address(void) { return (u32) (uintptr_t) first_level(); }

static u32 irq_off(void)
{
    u32 old, off;
    __asm__ volatile ("mrs %0, cpsr\n\torr %1, %0, #0xC0\n\tmsr cpsr_c, %1" : "=r" (old), "=r" (off) : : "memory");
    return old;
}
static void irq_restore(u32 old)
{
    __asm__ volatile ("msr cpsr_c, %0" : : "r" (old) : "memory");
}
/* The whole data cache written back and dropped, the write buffer drained. */
static void dcache_clean_flush(void)
{
    __asm__ volatile ("1: mrc p15, 0, r15, c7, c14, 3\n\t"
                      "bne 1b\n\t"
                      "mcr p15, 0, %0, c7, c10, 4" : : "r" (0) : "cc", "memory");
}
/* After a table changed: the TLBs and the instruction cache start over. */
static void mmu_changed(void)
{
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4\n\t"   /* drain the write buffer */
                      "mcr p15, 0, %0, c8, c7, 0\n\t"    /* invalidate both TLBs */
                      "mcr p15, 0, %0, c7, c5, 0"        /* invalidate the instruction cache */
                      : : "r" (0) : "memory");
}
/* one D-cache line written back by its address, the write buffer drained (the post-switch check's word) */
static void dline_clean(u32 va)
{
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 1\n\t"
                      "mcr p15, 0, %1, c7, c10, 4" : : "r" (va & ~31u), "r" (0) : "memory");
}
/* a word as the CPU reads it through the MMU */
static u32 read_mapped(u32 va) { return *(volatile u32 *) (uintptr_t) va; }
static void write_mapped(u32 va, u32 v) { *(volatile u32 *) (uintptr_t) va = v; dline_clean(va); }
static void model_marks(const struct sram_inst *m, int on) { (void) m; (void) on; }
static void sim_live_to_sram(const struct sram_record *r, u32 which) { (void) r; (void) which; }
static void sim_code_back(u32 va) { (void) va; }
#else
#define SRAM_HW 0
/* the fake first-level table: 1:1 sections C=1 B=1 (normal memory's 0x...C1E) and the SRAM's section 0xA4000C1A, as
 * the CX II's OS 6.4 maps them (RESEARCH 2.2), except that virtual 0 is a 1:1 section too (the calculator maps the
 * vectors' uncached alias there; qemu-arm loads the program image there); the fake SRAM: 256 KB standing for
 * 0xA4000000-0xA403FFFF, filled with a pattern ("noise") */
static u32 *sim_ttb;
static u8 *sim_sram;
static u32 page_crc(const volatile u8 *p);
static u32 sim_l2_crc[SRAM_PAGES2 + 1];   /* level 2's expected CRCs on this simulated machine */
uint32_t *sram_sim_ttb(void) { return sim_ttb; }
uint8_t *sram_sim_sram(void) { return sim_sram; }
void sram_sim_reset(void)
{
    u32 i, x = 0x12345678u;
    if (!sim_ttb) sim_ttb = (u32 *) calloc(4096, 4);
    if (!sim_sram) sim_sram = (u8 *) malloc(0x40000);
    if (!sim_ttb || !sim_sram) { free(sim_ttb); free(sim_sram); sim_ttb = 0; sim_sram = 0; return; }
    for (i = 0; i < 4096; i++) sim_ttb[i] = i << 20 | 0xC1Eu;
    sim_ttb[0xA40] = 0xA4000C1Au;
    for (i = 0; i < 0x40000; i += 4) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; memcpy(sim_sram + i, &x, 4); }
    memset(sim_sram + (SRAM_TABLES - SRAM_START), 0, 4096);   /* (a page of zeros in both dumps) */
    /* level 2's pages "as the boot loader left them": this simulated machine's own bytes there */
    for (i = 0; i <= SRAM_PAGES2; i++)
        sim_l2_crc[i] = page_crc(sim_sram + 0x8000 + i * 0x1000);
}
static inline volatile u32 *S(u32 pa) { return (volatile u32 *) (void *) (sim_sram + (pa - SRAM_START)); }
static inline void *SB(u32 pa) { return sim_sram + (pa - SRAM_START); }
static u32 *first_level(void) { if (!sim_ttb) sram_sim_reset(); return sim_ttb; }
static u32 ttb_address(void) { return SRAM_TTB; }
static u32 irq_off(void) { return 0; }
static void irq_restore(u32 old) { (void) old; }
static void dcache_clean_flush(void) { }
static void mmu_changed(void) { }
static u32 lookup(u32 va);
/* (simulated: a moved page's bytes are its SRAM copy when the walk says so) */
static u32 read_mapped(u32 va)
{
    /* (tests: 4 = as if the switch had not taken; sram_test_stale_mb: not taken in that megabyte only) */
    u32 pa = (sram_test_flags & 4) || (sram_test_stale_mb && va >> 20 == sram_test_stale_mb) ? va : lookup(va);
    return pa >= SRAM_START && pa < SRAM_START + 0x40000 ? *S(pa) : *(volatile u32 *) (uintptr_t) va;
}
static void write_mapped(u32 va, u32 v)
{
    u32 pa = lookup(va);
    if (pa >= SRAM_START && pa < SRAM_START + 0x40000) *S(pa) = v; else *(volatile u32 *) (uintptr_t) va = v;
}
static void model_marks(const struct sram_inst *m, int on);
static void sim_live_to_sram(const struct sram_record *r, u32 which);
#endif

static u32 page_sum(const volatile u32 *p)
{
    u32 sum = 0, i;
    for (i = 0; i < 1024; i++)
        sum = (sum << 5 | sum >> 27) ^ p[i];
    return sum;
}

/* A second-level entry: a 4 KB page (type 2) or one of the 16 of a 64 KB page (type 1), with the section's access
 * (all four subpages) and C/B. */
static u32 page_entry(u32 pa, u32 section, int small)
{
    u32 ap = (section >> 10) & 3;
    return pa | (ap * 0x55u) << 4 | (section & 0xC) | (small ? 2u : 1u);
}

/* The physical address the MMU gives va, or ~0 if it is not a section, a 64 KB or a 4 KB page (tables are read at
 * VA = PA, as Ndless does). (nds4nspire: a table in the SRAM is read through S(), the simulated SRAM off the
 * calculator.) */
static u32 lookup(u32 va)
{
    u32 e = first_level()[va >> 20];
    if ((e & 3) == 2)
        return (e & 0xFFF00000u) | (va & 0xFFFFFu);
    if ((e & 3) == 1)
    {
        u32 t = e & 0xFFFFFC00u, s;
        if (!SRAM_HW && (t < SRAM_START || t >= SRAM_START + 0x40000))
            return ~0u;
        s = S(t)[(va >> 12) & 0xFF];
        if ((s & 3) == 1)
            return (s & 0xFFFF0000u) | (va & 0xFFFFu);
        if ((s & 3) == 2)
            return (s & 0xFFFFF000u) | (va & 0xFFFu);
    }
    return ~0u;
}
#if !SRAM_HW
uint32_t sram_sim_lookup(uint32_t va) { return sim_ttb ? lookup(va) : ~0u; }
#endif

/* (nds4nspire: gpSP's tables_here with each section's own table, one of our slots) */
static int tables_here(const struct sram_record *r)
{
    u32 *table = first_level();
    u32 i;
    for (i = 0; i < r->sections && i < SRAM_SECTIONS; i++)
        if (r->mb[i] >= 4096 || (table[r->mb[i]] & 3) != 1 || (table[r->mb[i]] & 0xFFFFFC00u) != r->table[i] ||
            !is_slot(r->table[i]))
            return 0;
    return 1;
}
/* nds4nspire: a megabyte the mover may give a table to (on the calculator: normal memory) */
static int mb_ok(u32 mb) { return mb < 4096 && (!SRAM_HW || (mb >= 0x100 && mb < 0x140)); }

#if !SRAM_HW
/* nds4nspire, simulated MMU: the moved pages' bytes live at their addresses (nothing redirects them), so before the
 * copy back the SRAM copies of the pages copied back are given what the program wrote, as the real mapping would
 * have (the static pages' copies are left as they are: the checksum at stop compares them); and the plugin is told
 * which lines fill from SRAM while the mapping is on */
static void sim_live_to_sram(const struct sram_record *r, u32 which)
{
    u32 n;
    for (n = 0; n < r->pages && n < SRAM_MAP_PAGES; n++)
        if ((which >> n & 1) && record_page(r, n))
            memcpy(SB(r->sram[n]), (const void *) (uintptr_t) r->va[n], 4096);
}
/* nds4nspire, simulated MMU: a page copied back holds the same bytes as the code that ran from its SRAM copy, and on the
 * calculator the whole I-cache is invalidated after it (mmu_changed); the qemu builds' stale-fetch check
 * (tools/cpu/jit_stale.sh) watches the heap's stores and takes jit_write_code as the invalidate: told so here */
extern void jit_write_code(void *start, unsigned len) __attribute__((weak));
static void sim_code_back(u32 va)
{
    if (jit_write_code)
        jit_write_code((void *) (uintptr_t) va, 4096);
}
static void model_marks(const struct sram_inst *m, int on)
{
    u32 n, i;
    if (!m->tables_only)
        for (n = 0; n < m->live.pages && n < SRAM_MAP_PAGES; n++)
            sram_model_mark(m->live.va[n], 4096, (u32) on);
    /* dec12-calib (the TLB marks of perf/dec09-tlb e0cdb34, without its lockdown): each megabyte with a coarse table,
     * for the plugin's tlb=1: op 2 with the 64 KB chunks that hold 4 KB pages (bit n: chunk n) and bit 16 = the table
     * is in the on-chip SRAM (all of ours are: SRAM_TABLES, SRAM_TABLES2); op 3 when the section is back */
    for (i = 0; i < m->live.sections && i < SRAM_SECTIONS; i++) {
        u32 smask = 0;
        if (on) {
            volatile u32 *pt = S(m->live.table[i]);
            for (n = 0; n < 16; n++)
                if ((pt[n * 16] & 3u) == 2u) smask |= 1u << n;
        }
        sram_model_mark(m->live.mb[i] << 20, on ? smask | 1u << 16 : 0, on ? 2u : 3u);
    }
}
#endif

/* The section descriptors back (gpSP's undo). With copy_back, the moved pages' contents (whatever is there now) go
 * back to normal memory: all of them after a run that didn't end (a new program may live there and have been written
 * into the SRAM), the dynamic ones when it is turned off. nds4nspire (review-sram1 finding 4): r is a copy in RAM, and
 * an entry is written only when its megabyte is one the mover may take and the entry still points at our table
 * (table0 + i); the copy back goes only to whole pages inside those megabytes. srec: the record in the SRAM, its magic
 * cleared. */
static u32 undo_rec(const struct sram_record *r, volatile u32 *srec, int copy_back, u32 which)
{
    u32 *table = first_level();
    u32 cpsr = irq_off(), i, n, skipped = 0, put = 0;

    if (copy_back)
        sim_live_to_sram(r, which);   /* (nds4nspire: simulated MMU only) */
    dcache_clean_flush();
    for (i = 0; i < r->sections && i < SRAM_SECTIONS; i++)
    {
        u32 mb = r->mb[i];
        /* (review-sram1 S2-5: and the descriptor put back is a 1:1 section of that megabyte, as the live path's always
         * is: a dead run's record is checked by the same rule) */
        if (!mb_ok(mb) || (table[mb] & 3) != 1 || (table[mb] & 0xFFFFFC00u) != r->table[i] || !is_slot(r->table[i]) ||
            (r->original[i] & 3) != 2 || (r->original[i] & 0xFFF00000u) != mb << 20)
        {
            skipped++;
            continue;
        }
        table[mb] = r->original[i];
        put |= 1u << i;
    }
    mmu_changed();
    if (copy_back)
    {
        for (n = 0; n < r->pages && n < SRAM_MAP_PAGES; n++)
        {
            int in = 0;
            for (i = 0; i < r->sections && i < SRAM_SECTIONS; i++)
                in |= (put >> i & 1) && r->va[n] >> 20 == r->mb[i];
            if ((which >> n & 1) && in && !(r->va[n] & 0xFFFu) && record_page(r, n))
            {
                memcpy((void *) (uintptr_t) r->va[n], SB(r->sram[n]), 4096);
                sim_code_back(r->va[n]);   /* (nds4nspire: simulated MMU only) */
            }
        }
        dcache_clean_flush();
        mmu_changed();
    }
    if (srec)
        srec[0] = 0;
    dcache_clean_flush();
    irq_restore(cpsr);
    return skipped;
}

static u32 undo(struct sram_inst *m, int copy_back, u32 which)
{
    u32 skipped = undo_rec(&m->live, S(m->record), copy_back, which);
    model_marks(m, 0);           /* (nds4nspire: qemu's model only) */
    if (skipped)
        snprintf(m->state, sizeof(m->state), "%s: %lu entries NOT put back (not ours any more)", m->name,
                 (unsigned long) skipped);
    return skipped;
}

static const struct sram_inst *other_of(const struct sram_inst *m) { return m == &inst[0] ? &inst[1] : &inst[0]; }
static int others_on(const struct sram_inst *m) { return other_of(m)->on; }
static int on_using_b(const struct sram_inst *m) { return m->on && plan_uses_b(plan_of(m)); }

/* The SRAM's saved bytes back: the mapping's pages, and a table page when no other mapping uses it. */
static int keep_sram;   /* finding 4: an entry was not ours to put back: the SRAM is left as it is */
static void put_back(struct sram_inst *m)
{
    u32 cpsr, n;

    if (keep_sram)
    {
        free(m->saved);
        m->saved = NULL;
        return;
    }
    cpsr = irq_off();

    dcache_clean_flush();
    if (m->saved)
        for (n = 0; n < m->live.pages && n < plan_of(m)->npages; n++)
            memcpy(SB(sram_page[m->use[n]]), m->saved + n * 4096, 4096);
    if (!others_on(m) && saved_tables)
        memcpy(SB(SRAM_TABLES), saved_tables, 4096);
    if (plan_uses_b(plan_of(m)) && !on_using_b(other_of(m)) && saved_tables2)
        memcpy(SB(SRAM_TABLES2), saved_tables2, 4096);
    dcache_clean_flush();
    irq_restore(cpsr);
    free(m->saved);
    m->saved = NULL;
    if (!others_on(m))
    {
        free(saved_tables);
        saved_tables = NULL;
    }
    if (plan_uses_b(plan_of(m)) && !on_using_b(other_of(m)))
    {
        free(saved_tables2);
        saved_tables2 = NULL;
    }
}

/* exit() by any other way than sram_quit(), and the abort path: the mappings and the bytes back, no file calls (the
 * marker stays: the next start turns the setting off). */
static void tell_raster(void);
static void at_exit(void)
{
    int k;
    for (k = 1; k >= 0; k--)
        if (inst[k].on)
        {
            /* (EXP-0116: level 3's hot static data goes back with what was written there: exit()'s other handlers may
             * still read it; the arena's and the Core's pages do not matter any more) */
            if (NDS_SRAM_LEVEL3 && k == 0 && inst[k].live.dynamic) undo(&inst[k], 1, inst[k].live.dynamic);
            else undo(&inst[k], 0, 0);
            inst[k].on = 0;      /* (before put_back: the table page goes back with the last one) */
            tell_raster();
            put_back(&inst[k]);
        }
}
void sram_abort(void) { at_exit(); }

/* The distinct megabytes of va[0..pages-1] into mb (at most max of them); returns how many, or max + 1 if there are
 * more. */
static u32 megabytes(const u32 *va, u32 pages, u32 *mb, u32 max)
{
    u32 count = 0, n, i;
    for (n = 0; n < pages; n++)
    {
        for (i = 0; i < count && mb[i] != va[n] >> 20; i++)
            ;
        if (i < count)
            continue;
        if (count == max)
            return max + 1;
        mb[count++] = va[n] >> 20;
    }
    return count;
}

/* What goes to the SRAM, at most maxpages pages in at most maxtables megabytes (nds4nspire: from the regions passed,
 * in their order; gpSP picks its hot stretch and the translation caches' first pages): a region's pages are left out
 * when its megabyte would need one more table; a page already taken is not taken twice. A static region is rounded
 * out to whole pages (code beside code); a dynamic one in (review-sram1 finding 11, gpSP nspire_sram.c:428-432: the
 * bytes beside it are someone else's and may be written while mapped). Returns the pages, their addresses in va[],
 * the dynamic ones in *dyn. */
static u32 sram_pick(const sram_region_t *rg, int nr, u32 maxpages, u32 maxtables, u32 *va, u32 *dyn, u32 *mb,
                     u32 *sections)
{
    u32 pages = 0, k;
    int i;

    *dyn = 0;
    for (i = 0; i < nr; i++)
    {
        u32 first = pages, bits = *dyn, start, end;
        if (rg[i].dynamic)
        {
            start = (rg[i].va + 0xFFF) & ~0xFFFu;
            end = (rg[i].va + rg[i].len) & ~0xFFFu;
        }
        else
        {
            start = rg[i].va & ~0xFFFu;
            end = (rg[i].va + rg[i].len + 0xFFF) & ~0xFFFu;
        }
        if (!rg[i].len || end <= start)
            continue;
        for (k = 0; start < end && k < rg[i].max_pages && pages < maxpages; start += 4096, k++)
        {
            u32 n;
            for (n = 0; n < pages && va[n] != start; n++)
                ;
            if (n < pages)
                continue;
            if (rg[i].dynamic)
                bits |= 1u << pages;
            va[pages++] = start;
        }
        if (megabytes(va, pages, mb, maxtables) > maxtables)
            pages = first;   /* no table left for its megabyte: not this region */
        else
            *dyn = bits;
    }
    *sections = pages ? megabytes(va, pages, mb, maxtables) : 0;
    return pages;
}

static int marker_write(void)
{
    return marker_fn ? marker_fn(1) : !SRAM_HW;   /* (no marker: on the calculator never; in tests and qemu yes) */
}
static void marker_remove(void)
{
    if (marker_fn)
        marker_fn(0);
}

/* nds4nspire: the lists the mover writes, checked once (constants: on the calculator this folds away) */
static int sram_check_lists(const struct sram_plan *p)
{
    u32 n;
    if (!sram_guard(SRAM_TABLES, 4096) || !sram_guard(SRAM_TABLES2, 4096))
        return 0;
    for (n = 0; n < SRAM_PAGES; n++)
        if (!sram_guard(sram_page[n], 4096))
            return 0;
    for (n = 0; NDS_SRAM_LEVEL3 && n < p->npages; n++)
        if (p->page[n] >= SRAM_PAGES + SRAM_PAGES3 || !sram_guard(sram_page[p->page[n]], 4096))
            return 0;
    return 1;
}

/* level 3: base is in one of its pages the plan uses */
static int l3_in_plan(const struct sram_plan *p, u32 base)
{
    u32 n;
    for (n = 0; n < p->npages; n++)
        if (p->page[n] >= SRAM_PAGES && sram_page[p->page[n]] == (base & ~0xFFFu))
            return 1;
    return 0;
}

/* nds4nspire level 2: the boot loader's pages a mapping is about to use still hold what the dumps hold (nothing has
 * written them since power-on, or a run of ours put them back): 0, or the first page that differs. b: the table page
 * too (when no other mapping of ours has its tables there now). */
static u32 l2_not_as_dumped(const struct sram_plan *p, int b)
{
    u32 n, k;
    for (n = 0; n <= SRAM_PAGES2; n++)
    {
        u32 pa = 0xA4008000u + n * 0x1000, want = SRAM_HW ? l2_crc_dumps[n] : 0;
#if !SRAM_HW
        want = sim_l2_crc[n];
#endif
        int used = n == SRAM_PAGES2 && b;
        for (k = 0; k < p->npages && !used; k++)
            used = sram_page[p->page[k]] == pa;
        if (used && page_crc((const volatile u8 *) S(pa)) != want)
            return pa;
    }
    return 0;
}

/* A megabyte that may get a table: a section of normal memory, not the other mapping's */
static int mb_free(const u32 *table, const struct sram_inst *o, u32 mb)
{
    u32 n;
    if (!mb_ok(mb) || (table[mb] & 3) != 2 || (table[mb] & 0xFFF00000u) != mb << 20)
        return 0;
    for (n = 0; o->on && n < o->live.sections; n++)
        if (o->live.mb[n] == mb)
            return 0;
    return 1;
}

/* Level 2's dynamic mapping: the regions (dynamic, some pages each) without those that touch a megabyte the mover may
 * not take. One such region refused them all: the heap reaches the megabyte 0x13E, which the OS maps with small pages,
 * and then 8 KB went on-chip instead of 76 (2026-12-22: 2 of 7 runs of one job; about 4 ms a Platinum frame). Returns
 * how many are kept; *kb what was left out, *bad its first megabyte. */
static int regions_free(const u32 *table, const struct sram_inst *o, const sram_region_t *in, int n, sram_region_t *out,
                        int max, u32 *kb, u32 *bad)
{
    int i, kept = 0;
    *kb = 0;
    for (i = 0; i < n && kept < max; i++)
    {
        u32 a = in[i].va >> 20, e = in[i].len ? (in[i].va + in[i].len - 1) >> 20 : a;
        while (a <= e && mb_free(table, o, a) && !(nds_sram_avoid >> i & 1))
            a++;
        if (a <= e && in[i].dynamic)
        {
            if (!*kb)
                *bad = a;
            *kb += in[i].len / 1024;
            continue;
        }
        out[kept++] = in[i];
    }
    return kept;
}

/* gpSP's sram_enable for one mapping. 0 = on; else off (its state says why). nds4nspire: the level's plan. */
uint32_t sram_map_gen;
static const char *const level_text[3] = { "", " (level 2)", " (level 3)" };
#define SRAM_REGIONS (NDS_SRAM_LEVEL3 ? 16 : 12)   /* at most regions of the dynamic mapping */
/* EXP-0116: whether the first whole page of the raster's polygon array, the block's last item, is on-chip: it then holds the
 * packed frame's jobs too (r3df_scan.h). The frames are the same either way */
static void tell_raster(void)
{
    const struct sram_inst *m = &inst[0];
    u32 n, pf = ((u32) (uintptr_t) nds_l3_pf + 0x7FFu) & ~0xFFFu, on = 0;
    if (!NDS_SRAM_LEVEL3 || !&r3df_pf_onchip)
        return;
    for (n = 0; m->on && nds_l3_pf && n < m->live.pages && n < SRAM_MAP_PAGES; n++)
        on |= m->live.va[n] == pf;
    r3df_pf_onchip = (int) on;
}
static int map_on(struct sram_inst *m, const sram_region_t *regions, int nregions, int tables_only, int level)
{
    u32 *table = first_level();
    u32 ttb = ttb_address(), se;
    u32 va[SRAM_MAP_PAGES], dyn, mb[SRAM_SECTIONS], checked[SRAM_SECTIONS], sections, pages, i, n, cpsr;
    u32 sum[SRAM_MAP_PAGES];
    volatile struct sram_record *r;
    struct sram_record *l = &m->live;
    const struct sram_inst *o = other_of(m);
    const struct sram_plan *p;
    int first = !others_on(m), first_b, wrote_marker = 0;
    u32 flip_n[SRAM_SECTIONS], flip_orig[SRAM_SECTIONS], flip_seen[SRAM_SECTIONS], flips_ok = 1;
    sram_region_t usable[SRAM_REGIONS];
    u32 left_kb = 0, left_mb = 0, big;

    if (m->on)
        return 0;
    sram_map_gen++;   /* (review-sram1 N4: made or refused, the JIT asks again) */
    m->level = level;
    if (IS_L3(level) && first)
        l3_plans();
    p = plan_of(m);
    first_b = plan_uses_b(p) && !on_using_b(o);
    if (sram_tainted)
    {
        snprintf(m->state, sizeof(m->state), "%s off: an SRAM code page was changed by someone else earlier in this run",
                 m->name);
        return -1;
    }
    if (!table)
    {
        snprintf(m->state, sizeof(m->state), "%s off: no memory for the simulated MMU", m->name);
        return -1;
    }
    se = table[SRAM_START >> 20];
    r = (volatile struct sram_record *) S(m->record);
    if (ttb != SRAM_TTB)
    {
        snprintf(m->state, sizeof(m->state), "%s off: the page table is at %08lx, not %08lx", m->name,
                 (unsigned long) ttb, (unsigned long) SRAM_TTB);
        return -1;
    }
    if ((se & 3) != 2 || (se & 0xFFF00000u) != SRAM_START || !((se >> 10) & 3))
    {
        snprintf(m->state, sizeof(m->state), "%s off: the SRAM is mapped %08lx", m->name, (unsigned long) se);
        return -1;
    }
    /* (EXP-0116: and never an SRAM page the other mapping is using, whatever the two levels) */
    for (n = 0; NDS_SRAM_LEVEL3 && n < p->npages && o->on && !tables_only; n++)
        for (i = 0; i < o->live.pages && i < SRAM_MAP_PAGES; i++)
            if (o->live.sram[i] == sram_page[p->page[n]])
            {
                snprintf(m->state, sizeof(m->state), "%s off: page %08lx is the other mapping's", m->name,
                         (unsigned long) o->live.sram[i]);
                return -1;
            }
    if (!sram_check_lists(p))
    {
        snprintf(m->state, sizeof(m->state), "%s off: a page of the list is not allowed", m->name);
        return -1;
    }
    if (m == &inst[1] && m->level >= 2 && nregions <= SRAM_REGIONS)
    {
        nregions = regions_free(table, o, regions, nregions, usable, SRAM_REGIONS, &left_kb, &left_mb);
        regions = usable;
    }
    pages = sram_pick(regions, nregions, p->npages, p->ntables, va, &dyn, mb, &sections);
    if (!pages)
    {
        snprintf(m->state, sizeof(m->state), "%s off: nothing to move (%d regions)", m->name, nregions);
        return -2;
    }
    big = big_chunk(p, va, pages, m->use);
    for (i = 0; i < sections; i++)
    {
        int theirs = 0;
        for (n = 0; o->on && n < o->live.sections; n++)
            theirs |= o->live.mb[n] == mb[i];
        if ((table[mb[i]] & 3) != 2 || (table[mb[i]] & 0xFFF00000u) != mb[i] << 20 || !mb_ok(mb[i]) || theirs)
        {
            snprintf(m->state, sizeof(m->state), "%s off: the megabyte %03lx is mapped %08lx%s", m->name,
                     (unsigned long) mb[i], (unsigned long) table[mb[i]], theirs ? " (the other mapping's)" : "");
            return -2;
        }
        checked[i] = table[mb[i]];
    }
    /* No table of the OS's (or of another program's mover: gpSP's tables are in the same page) in the pages used;
     * (nds4nspire) our other mapping's own entries excepted; level 2: none in 0xA4008000-0xA4022FFF either; level 3: none in its
     * pages. */
    for (i = 0; i < 4096; i++)
    {
        u32 e = table[i], base;
        int ours = 0;
        if ((e & 3) != 1 && (e & 3) != 3)
            continue;
        for (n = 0; o->on && n < o->live.sections; n++)
            ours |= o->live.mb[n] == i && (e & 0xFFFFFC00u) == o->live.table[n] && (e & 3) == 1;
        base = e & ((e & 3) == 1 ? 0xFFFFFC00u : 0xFFFFF000u);
        if (!ours && ((base >= 0xA4024000u && base < 0xA4034000u) || (base >= 0xA403D000u && base < 0xA403F000u) ||
                      (m->level >= 2 && base >= 0xA4008000u && base < 0xA4023000u) ||
                      (IS_L3(m->level) && l3_in_plan(p, base))))
        {
            snprintf(m->state, sizeof(m->state), "%s off: entry %03lx has a table at %08lx%s", m->name, (unsigned long) i,
                     (unsigned long) base, (u32) (e & 0xFFFFF000u) == SRAM_TABLES ? " (gpSP's? start gpSP once)" : "");
            return -1;
        }
    }
    /* nds4nspire: none of the moved pages is in the SRAM itself */
    for (n = 0; n < pages; n++)
        if (va[n] >= SRAM_START && va[n] < SRAM_START + 0x40000)
        {
            snprintf(m->state, sizeof(m->state), "%s off: page %08lx is the SRAM's", m->name, (unsigned long) va[n]);
            return -1;
        }
    /* nds4nspire level 2: the boot loader's pages to be used are as the dumps have them */
    if (m->level >= 2)
    {
        u32 bad = l2_not_as_dumped(p, first_b);
        if (bad)
        {
            snprintf(m->state, sizeof(m->state), "%s off: level 2's page %08lx does not hold the boot loader's bytes of "
                     "the dumps (a reset puts them back)", m->name, (unsigned long) bad);
            return -1;
        }
    }
    m->saved = tables_only ? NULL : (u8 *) malloc(pages * 4096);
    if (first && !saved_tables)
        saved_tables = (u8 *) malloc(4096);
    if (first_b && !saved_tables2)
        saved_tables2 = (u8 *) malloc(4096);
    if ((!tables_only && !m->saved) || (first && !saved_tables) || (first_b && !saved_tables2))
    {
        free(m->saved);
        m->saved = NULL;
        if (first) { free(saved_tables); saved_tables = NULL; }
        if (first_b) { free(saved_tables2); saved_tables2 = NULL; }
        snprintf(m->state, sizeof(m->state), "%s off: no %lu KB free", m->name, (unsigned long) (pages + 2) * 4);
        return -2;
    }
    if (!marker_written)
    {
        if (!marker_write())
        {
            free(m->saved);
            m->saved = NULL;
            if (first) { free(saved_tables); saved_tables = NULL; }
            if (first_b) { free(saved_tables2); saved_tables2 = NULL; }
            marker_remove();
            snprintf(m->state, sizeof(m->state), "%s off: the marker couldn't be written", m->name);
            return -2;
        }
        marker_written = wrote_marker = 1;
    }
#if SRAM_HW
    if (!exit_set)
        exit_set = atexit(at_exit) == 0;
#else
    (void) exit_set;
#endif

    cpsr = irq_off();
    /* nds4nspire (review-sram1 finding 8): the entries as checked before the marker's file calls */
    for (i = 0; i < sections; i++)
        if (table[mb[i]] != checked[i])
            break;
    if (i < sections)
    {
        irq_restore(cpsr);
        free(m->saved);
        m->saved = NULL;
        if (first) { free(saved_tables); saved_tables = NULL; }
        if (first_b) { free(saved_tables2); saved_tables2 = NULL; }
        if (wrote_marker) { marker_remove(); marker_written = 0; }
        snprintf(m->state, sizeof(m->state), "%s off: the megabyte %03lx's entry changed during the start", m->name,
                 (unsigned long) mb[i]);
        return -1;
    }
    dcache_clean_flush();
    /* (review-sram1 S2-4: the first moved page of each megabyte that gets a table, and its first word now) */
    for (i = 0; i < sections; i++)
    {
        for (n = 0; n < pages && va[n] >> 20 != mb[i]; n++)
            ;
        flip_n[i] = n;
        flip_orig[i] = n < pages ? *(const volatile u32 *) (uintptr_t) va[n] : 0;
    }
    if (first)
    {
        memcpy(saved_tables, SB(SRAM_TABLES), 4096);
        /* review-sram1 S2-2: our records are never put back by the last put_back (a stale one, left by a run that froze,
         * would otherwise come back after every run); a level-1 build's "NDS1" too */
        for (n = 0; n < 2; n++)
        {
            u32 *w = (u32 *) (void *) (saved_tables + inst[n].record - SRAM_TABLES);
            if (w[0] == SRAM_MAGIC || w[0] == SRAM_MAGIC1 || w[0] == SRAM_MAGIC3)
                w[0] = 0;
        }
    }
    if (first_b)
        memcpy(saved_tables2, SB(SRAM_TABLES2), 4096);
    for (n = 0; n < pages; n++)
    {
        sum[n] = page_sum((const volatile u32 *) (uintptr_t) va[n]);
        if (tables_only)
            continue;
        memcpy(m->saved + n * 4096, SB(sram_page[m->use[n]]), 4096);
        memcpy(SB(sram_page[m->use[n]]), (const void *) (uintptr_t) va[n], 4096);
    }
    r->magic = 0;
    if (first)
        S(SRAM_RECORD1)[0] = 0;   /* gpSP's RECORD1->magic = 0 (review-sram1 finding 3); +0x800 is our slot 2 otherwise */
    for (i = 0; i < sections; i++)
    {
        u32 section = table[mb[i]];
        u32 base = section & 0xFFF00000u;
        volatile u32 *pt = S(slot_addr(p->slot[i]));
        u32 chunk, k;
        for (chunk = 0; chunk < 16; chunk++)
        {
            u32 chunk_va = (mb[i] << 20) + chunk * 0x10000;
            int small = 0, whole = chunk_va == big && !tables_only;   /* (the 64 KB in a row: one entry, 16 times) */
            for (n = 0; n < pages && !whole; n++)
                small |= (va[n] & ~0xFFFFu) == chunk_va;
            for (k = 0; k < 16; k++)
            {
                u32 page_va = chunk_va + k * 4096;
                u32 pa = whole ? SRAM_BIG : small ? base + (page_va & 0xFF000u) : base + (chunk_va & 0xF0000u);
                for (n = 0; n < pages && !tables_only && !whole; n++)
                    if (va[n] == page_va)
                        pa = sram_page[m->use[n]];
                pt[chunk * 16 + k] = page_entry(pa, section, small);
            }
        }
        l->mb[i] = mb[i];
        l->original[i] = section;
        l->table[i] = slot_addr(p->slot[i]);
    }
    for (n = 0; n < pages; n++)
    {
        l->va[n] = va[n];
        l->sram[n] = tables_only ? 0 : sram_page[m->use[n]];
        l->sum[n] = sum[n];
    }
    l->sections = sections;
    l->pages = tables_only ? 0 : pages;
    l->dynamic = tables_only ? 0 : dyn;
    l->magic = SRAM_MAGIC;
    for (n = 0; NDS_SRAM_LEVEL3 && n < l->pages; n++)
        if (m->use[n] >= SRAM_PAGES)
            l->magic = SRAM_MAGIC3;
    for (i = 0; i < sections; i++) { r->mb[i] = l->mb[i]; r->original[i] = l->original[i]; r->table[i] = l->table[i]; }
    for (n = 0; n < l->pages; n++) { r->va[n] = l->va[n]; r->sram[n] = l->sram[n]; r->sum[n] = l->sum[n]; }
    r->sections = l->sections;
    r->pages = l->pages;
    r->dynamic = l->dynamic;
    r->magic = l->magic;
    /* nds4nspire (review-sram1 finding 9, S2-4): one word of each megabyte's first moved page's SRAM copy flipped
     * through the SRAM's own address, read through the page's own address after the switch (a megabyte whose switch
     * did not take reads it unflipped: the SDRAM's word), then put back through the page's address */
    for (i = 0; i < sections && !tables_only; i++)
        if (flip_n[i] < pages)
            S(sram_page[m->use[flip_n[i]]])[0] = ~flip_orig[i];
    dcache_clean_flush();
    /* The domain from the section (bits 8-5); bit 4 set, as the ARM926 wants. */
    for (i = 0; i < sections; i++)
        table[mb[i]] = slot_addr(p->slot[i]) | (l->original[i] & 0x1E0u) | 0x10 | 1;
    mmu_changed();
    m->tables_only = tables_only;
    m->on = 1;
    model_marks(m, 1);           /* (nds4nspire: qemu's model only) */
    for (i = 0; i < sections && !tables_only; i++)
        if (flip_n[i] < pages)
        {
            flip_seen[i] = read_mapped(va[flip_n[i]]);
            write_mapped(va[flip_n[i]], flip_orig[i]);
            flips_ok &= flip_seen[i] == ~flip_orig[i];
        }
    irq_restore(cpsr);

    /* Through the moved pages' own addresses now: the SRAM, with their bytes (the arena's pages too: nothing ran since
     * the copy). TEST: every page still its own. */
    for (n = 0; n < pages; n++)
        if (lookup(va[n]) != (tables_only ? va[n] : sram_page[m->use[n]]) ||
            page_sum((const volatile u32 *) (uintptr_t) va[n]) != sum[n] || (sram_test_flags & 1) || !flips_ok)
            break;
    if (n < pages)
    {
        u32 pa = lookup(va[n]);
        undo(m, 0, 0);
        m->on = 0;
        put_back(m);
        if (wrote_marker && !others_on(m)) { marker_remove(); marker_written = 0; }
        snprintf(m->state, sizeof(m->state), "%s off: the mapping didn't take (page %lu at %08lx: %08lx%s)", m->name,
                 (unsigned long) n, (unsigned long) va[n], (unsigned long) pa,
                 !flips_ok ? ", the SRAM's word not seen" : "");
        return -1;
    }
    if (tables_only)
        snprintf(m->state, sizeof(m->state), "%s TEST: the tables for %lu pages (%lu MB), nothing moved%s", m->name,
                 (unsigned long) pages, (unsigned long) sections, level_text[m->level - 1]);
    else
        snprintf(m->state, sizeof(m->state), "%s on: %lu KB from %08lx, %lu MB%s%s", m->name, (unsigned long) pages * 4,
                 (unsigned long) va[0], (unsigned long) sections, level_text[m->level - 1],
                 big != ~0u ? ", 64K" : "");
    if (left_kb)
        snprintf(m->state + strlen(m->state), sizeof(m->state) - strlen(m->state), "; %lu KB left out: the megabyte %03lx",
                 (unsigned long) left_kb, (unsigned long) left_mb);
    tell_raster();
    return 0;
}

/* gpSP's nspire_sram_stop for one mapping: the dynamic pages copied back, the static ones compared with their SRAM
 * copy, its SRAM bytes put back (the table page with the last mapping), the marker removed when nothing was found
 * changed and no mapping is left. */
static void map_off(struct sram_inst *m)
{
    u32 pages, dyn, n, changed = 0, code = 0, skipped;
    u32 va[SRAM_MAP_PAGES];
    sram_map_gen++;   /* (review-sram1 N4: the JIT asks again) */

    if (!m->on)
        return;
    pages = m->live.pages;
    dyn = m->live.dynamic;
    for (n = 0; n < pages && n < SRAM_MAP_PAGES; n++)
        va[n] = m->live.va[n];
    /* The dynamic pages go back with what was written there. */
    skipped = undo(m, 1, dyn);
    /* Normal memory has the code again: the SRAM copy should hold the same bytes still (nothing writes the code);
     * anything else wrote there. */
    for (n = 0; n < pages && n < SRAM_MAP_PAGES && n < plan_of(m)->npages; n++)
        if (!(dyn >> n & 1))
        {
            code++;
            if (page_sum(S(sram_page[m->use[n]])) != page_sum((const volatile u32 *) (uintptr_t) va[n]) ||
                (sram_test_flags & 2))
                changed++;
        }
    m->on = 0;
    tell_raster();
    if (skipped)
    {
        /* nds4nspire (finding 4): an entry that is not ours any more was left as it is: our tables and copies may still
         * be in use, so this mapping's SRAM bytes and the table page stay as they are for the rest of the run */
        keep_sram = 1;
        sram_tainted = 1;
    }
    put_back(m);
    if (changed)
        sram_tainted = 1;
    if (changed)
        /* The marker stays: the next start turns the setting off. */
        snprintf(m->state, sizeof(m->state),
                 "%s was on; %lu of %lu SRAM code pages CHANGED by someone else: off at the next start", m->name,
                 (unsigned long) changed, (unsigned long) code);
    else if (sram_tainted)
        snprintf(m->state, sizeof(m->state), "%s was on, put back; the marker stays (a change earlier in this run)",
                 m->name);
    else
    {
        if (!others_on(m) && marker_written && !marker_hold) { marker_remove(); marker_written = 0; }
        snprintf(m->state, sizeof(m->state), m->tables_only ? "%s was on (TEST, tables only), put back"
                                                            : "%s was on (%lu KB from %08lx%s), put back, unchanged",
                 m->name, (unsigned long) pages * 4, (unsigned long) (pages ? va[0] : 0),
                 IS_L3(m->level) ? ", level 3" : m->level == 2 ? ", level 2" : "");
    }
    if (skipped)
        snprintf(m->state, sizeof(m->state), "%s was on; %lu entries NOT put back (not ours any more)", m->name,
                 (unsigned long) skipped);
}

/* ---- the calls (sram.h) ---------------------------------------------------------------------------------------- */
const char *sram_state(void)
{
    int said = level_cap < 3 || strstr(inst[0].state, " refused") != 0 || strstr(inst[1].state, " refused") != 0;
    snprintf(state_text, sizeof(state_text), "sram: %s; %s%s", inst[0].state, inst[1].state,
             sram_tainted ? "; CHANGED in this run" : "");
    if (said)
        snprintf(state_text + strlen(state_text), sizeof(state_text) - strlen(state_text), "; level %d: %s", why_level, why);
    return state_text;
}
int sram_active(void) { return inst[0].on || inst[1].on; }
int sram_arena_on(void) { return inst[1].on; }
int sram_arena_keep(void) { return inst[1].on && inst[1].level == 1; }
int sram_wants_level2(void) { return WANT_L2(); }
int sram_has_level3(void) { return L3_MASK() != 0; }
/* level 2's hot zones (jit.c jit_zone_pages): the ARM9 arena's first N9 pages (its stubs' copy and the zone the JIT
 * promotes its hottest blocks into), the ARM7's first N7 (FINDINGS Part 38: the budget) */
const uint32_t sram_zone_pages_l2[2] = { 10u, 4u };
int sram_level(void) { return inst[0].on ? inst[0].level : 0; }
uint32_t sram_open_heap_bytes(void)
{
    int tonly = TABLES_ONLY(), level = want_level();
    u32 n = 0, pages[2];
    if (!nds_sram || sizeof(void *) != 4)
        return 0;
    pages[0] = inst[0].plan[level > 1].npages + (IS_L3(level) ? l3_share(0) : 0);
    pages[1] = inst[1].plan[level > 1].npages + (IS_L3(level) ? l3_share(1) : 0);
    /* the hot stretch: made at this open unless it is on as the switch wants it (sram_core_on) */
    if ((nds_sram_plan & 2) && !(inst[0].on && inst[0].tables_only == tonly && inst[0].level == level) &&
        !start_refused)
        n += (tonly ? 0u : pages[0] * 4096u) + 4096u;   /* (its pages, the table page) */
    /* the dynamic mapping: made at every open (taken down at the close) */
    if (nds_sram_plan & 1)
        n += (tonly ? 0u : pages[1] * 4096u) + (level > 1 ? 4096u : 0u);   /* (+ 0xA4022000's) */
    return n;
}
uint32_t sram_region_page(uint32_t lo, uint32_t len)
{
    u32 a = lo & ~0xFFFu, best = a, most = 0;
    for (; a < lo + len; a += 4096) {
        u32 s = a > lo ? a : lo, e = a + 4096 < lo + len ? a + 4096 : lo + len;
        if (e - s > most) { most = e - s; best = a; }
    }
    return best;
}
int sram_arena_page_on(uint32_t va)
{
    u32 n;
    if (!inst[1].on || inst[1].tables_only)
        return 0;
    for (n = 0; n < inst[1].live.pages && n < SRAM_MAP_PAGES; n++)
        if (inst[1].live.va[n] == (va & ~0xFFFu))
            return 1;
    return 0;
}
int sram_was_changed(void) { return sram_tainted; }
uint32_t sram_pages_arena(void) { return inst[1].on ? inst[1].live.pages : 0; }

/* review-sram1 L2-1: no OS call is ever handed an address inside a moved page (the OS's file layer may move data by
 * DMA at the physical address: the SDRAM copy, stale while mapped). sram_io_check says whether [p, p + n) touches one;
 * the builds that are not the calculator's wrap fwrite and fread with it (-Wl,--wrap=fwrite,--wrap=fread: the PC
 * program, the arm-qemu program, jit_determinism) and abort on a hit (tests: sram_io_abort 0 counts in sram_io_bad). */
int sram_io_abort = 1;
uint32_t sram_io_bad;
int sram_io_check(const void *p, size_t n, const char *what)
{
    u32 a = (u32) (uintptr_t) p, k, i;
    if (!n || sizeof(void *) != 4)
        return 0;
    for (k = 0; k < 2; k++)
        for (i = 0; inst[k].on && !inst[k].tables_only && i < inst[k].live.pages && i < SRAM_MAP_PAGES; i++)
            if (a < inst[k].live.va[i] + 4096 && a + n > inst[k].live.va[i])
            {
                sram_io_bad++;
                fprintf(stderr, "sram: %s was handed %08lx+%lu, in the moved page %08lx (%s)\n", what, (unsigned long) a,
                        (unsigned long) n, (unsigned long) inst[k].live.va[i], inst[k].name);
                if (sram_io_abort)
                    abort();
                return 1;
            }
    return 0;
}
/* (the wrappers: sram_iowrap.c, linked into the builds that wrap fwrite and fread) */
uint32_t sram_pages_on(void)
{
    return (inst[0].on ? inst[0].live.pages : 0) + (inst[1].on ? inst[1].live.pages : 0);
}
void sram_set_marker(int (*fn)(int on)) { marker_fn = fn; }
void sram_test_reset_run(void)
{
    sram_tainted = 0; start_refused = 0; keep_sram = 0; level_cap = 3; marker_written = 0; marker_hold = 0;
    free(saved_tables); saved_tables = NULL;
    free(saved_tables2); saved_tables2 = NULL;
}

/* (the probe and the tests: the switch's level; TEST: level 1's tables) */
int sram_enable(const sram_region_t *regions, int nregions)
{
    return map_on(&inst[0], regions, nregions, TABLES_ONLY(), asked_level());
}
void sram_stop(void) { map_off(&inst[1]); map_off(&inst[0]); }

/* what the hot stretch's mapping takes: the stretch; at level 3 also what the linker puts after it (hot_sections.ld): code
 * up to the page the data starts in, if any, then from that page on the hot static data and the code after it, whose pages
 * are written while they are mapped (dynamic: copied back). The link starts the data on a 4 KB page (tests/suites/tns_link),
 * and Ndless loads the program on one; if it ever does not, the stretch's last page, which then holds data too, is left
 * out of the stretch: a static page is not copied back. */
static int stretch_split(u32 begin, u32 end, u32 data, u32 stop, int level, sram_region_t *rg)
{
    u32 n = 1;
    int block = NDS_SRAM_LEVEL3 && data && stop;
    data &= ~0xFFFu;
    stop &= ~0xFFFu;
    /* EXP-0116: when level 3's 28-page stretch starts at +0x1000 in a 64 KB window (e.g. a 64 KB-aligned Ndless load,
     * where _start is at +0x0000 and nds_hot_begin at +0x1000), [0x1000..0x1CFFF] holds no whole 64 KB chunk and
     * big_chunk() would miss. Including the program's own page 0 (_start, static) restores [0x0000..0xFFFF]. */
    if (IS_L3(level) && block && (begin & 0xFFFFu) == 0x1000u && begin >= 0x1000u)
        begin -= 0x1000u;
    if (block && data >= begin && data < end)
        end = data;
    rg[0].va = begin; rg[0].len = end - begin; rg[0].dynamic = 0;
    rg[0].max_pages = SRAM_MAP_PAGES;   /* (the level's plan takes the first 7, or 16, pages of it) */
    if (!IS_L3(level) || !block || data < end || stop <= data)
        return 1;
    end = (end + 0xFFF) & ~0xFFFu;
    if (data > end)
    {
        rg[n].va = end; rg[n].len = data - end; rg[n].max_pages = SRAM_MAP_PAGES; rg[n++].dynamic = 0;
    }
    rg[n].va = data; rg[n].len = stop - data; rg[n].max_pages = SRAM_MAP_PAGES; rg[n++].dynamic = 1;
    return (int) n;
}
static int stretch_regions(sram_region_t *rg, int level)
{
    return stretch_split((u32) (uintptr_t) nds_hot_begin, (u32) (uintptr_t) nds_hot_end, (u32) (uintptr_t) nds_l3_data,
                         (u32) (uintptr_t) nds_l3_end, level, rg);
}
int sram_test_stretch(uint32_t begin, uint32_t end, uint32_t data, uint32_t stop, int level, sram_region_t *rg)
{
    return stretch_split(begin, end, data, stop, level, rg);
}

int sram_start(void)
{
    sram_region_t rg[3];
    int level, asked, rc;
    if (inst[0].on)
        return 0;
    if (sizeof(void *) != 4)
    {
        /* (the PC build: 64-bit addresses, no page to remap; the frames are the same either way) */
        snprintf(inst[0].state, sizeof(inst[0].state), "off (not a 32-bit build)");
        start_refused = 1;
        return -1;
    }
    if (!nds_sram || !(nds_sram_plan & 2))
        return -1;
    if ((rc = map_on(&inst[0], rg, stretch_regions(rg, 1), TABLES_ONLY(), 1)) != 0)
    {
        if (rc != -2)
            start_refused = 1;
        return -1;
    }
    asked = level = want_level();
    if (level == 1)
        return 0;
    /* nds4nspire levels 2 and 3: only after level 1's pages mapped and verified in this run (just now: the verification
     * of map_on), and level 1's put back unchanged; then the level's plan; refused: the next lower one (a transient -2
     * refusal such as a short heap or busy marker drops only this start, not level_cap for the rest of the run) */
    map_off(&inst[0]);
    if (sram_tainted)
    {
        start_refused = 1;
        return -1;
    }
    for (; (rc = map_on(&inst[0], rg, stretch_regions(rg, level), TABLES_ONLY(), level)) != 0; level--)
    {
        if (level == 1)
        {
            if (rc != -2)
                start_refused = 1;
            return -1;
        }
        if (rc != -2)
            level_cap = level - 1;
        refused(level, inst[0].state);
    }
    if (level < asked)
        snprintf(inst[0].state + strlen(inst[0].state), sizeof(inst[0].state) - strlen(inst[0].state),
                 "; level %d refused", level + 1);
    return 0;
}

void sram_quit(void) { sram_stop(); }

extern void jit_sram_regions(void *jit_ctx, sram_region_t *out, int *n, int max) __attribute__((weak));   /* src/core/jit/jit.c */
/* (src/core/cpu/interp_glue.cpp; absent from the probe's and the tests' builds) */
extern int blk_sram_regions2(void *jit_ctx, sram_region_t *out, int max) __attribute__((weak));
/* (src/noods/noods_core.cpp: level 3's) */
extern int noods_sram_regions3(sram_region_t *out, int max) __attribute__((weak));
/* the dynamic mapping's regions: level 1 the ARM9 arena's first two pages (its stubs' copy and the JIT's hot zone);
 * level 2 the arenas' zones (jit.c jit_sram_regions: both arenas' first pages, then the rest of their zones, as level
 * 2's budget sram_zone_pages_l2 makes them), then the context's and the Core's pages (blk_sram_regions2); level 3 the
 * same and more of the Core's (noods_sram_regions3) */
static int core_regions(void *jit_ctx, sram_region_t *rg, int level)
{
    int n = 0;
    if (jit_sram_regions)
        jit_sram_regions(jit_ctx, rg, &n, level >= 2 ? 2 : 1);
    if (level >= 2 && blk_sram_regions2)
        n += blk_sram_regions2(jit_ctx, rg + n, SRAM_REGIONS - n);
    if (IS_L3(level) && noods_sram_regions3)
        n += noods_sram_regions3(rg + n, SRAM_REGIONS - n);
    return n;
}
int sram_core_on(void *jit_ctx)
{
    sram_region_t rg[SRAM_REGIONS];
    int n = 0, level, asked, tonly = TABLES_ONLY();
    /* the switch as it is now: the hot stretch follows it at this open (on: mapped once and left until the program
     * quits; off: put back now) */
    if (!nds_sram)
    {
        map_off(&inst[1]);   /* (a reset that kept the arena with the switch now off) */
        map_off(&inst[0]);
        return -1;
    }
    if (sizeof(void *) != 4)
    {
        snprintf(inst[0].state, sizeof(inst[0].state), "off (not a 32-bit build)");
        return -1;
    }
    /* the switch changed (TEST, on, level 2 or back) since the mappings were made: off now, made again below
     * (keep the crash marker in place across the internal remap so a busy USB flash cannot refuse it) */
    int held = 0;
    if (inst[0].on && (inst[0].tables_only != tonly || inst[0].level != want_level()))
    {
        held = marker_written;
        marker_hold = held;
        map_off(&inst[1]);
        map_off(&inst[0]);
    }
    if (!inst[0].on && !start_refused)
        sram_start();
    if (held)
    {
        marker_hold = 0;
        if (!inst[0].on && !inst[1].on && !sram_tainted && marker_written)
        {
            marker_remove();
            marker_written = 0;
        }
    }
    asked = level = inst[0].on ? inst[0].level : 1;   /* (level 2 or 3 only after the hot stretch's) */
    if (inst[1].on && (inst[1].tables_only != tonly || inst[1].level != level))
        map_off(&inst[1]);   /* (a reset that kept the arena, with the switch changed) */
    if (inst[1].on || !jit_ctx || !(nds_sram_plan & 1))
        return inst[0].on ? 0 : -1;
    /* the hot stretch's level; refused: the next lower one, the reason kept */
    for (; ; level--)
    {
        int rc;
        n = core_regions(jit_ctx, rg, level);
        rc = map_on(&inst[1], rg, n, tonly, level);
        if (rc == 0)
            break;
        if (level == 1)
            return -1;
        refused(level, inst[1].state);
        if (IS_L3(level))
        {
            /* (EXP-0116: level 2's plan of this mapping has SRAM pages that level 3's of the hot stretch uses, so the two
             * levels are never mixed: the hot stretch goes down with it; a permanent refusal caps the rest of the run,
             * while a transient one (heap shortage or this open's megabytes) only drops this open. Hold the crash
             * marker across the internal remap so a busy USB flash cannot turn SRAM off.) */
            int saved_cap = level_cap, rheld = marker_written;
            level_cap = 2;
            marker_hold = rheld;
            map_off(&inst[0]);
            sram_start();
            marker_hold = 0;
            if (!inst[0].on && !inst[1].on && !sram_tainted && marker_written)
            {
                marker_remove();
                marker_written = 0;
            }
            if (rc == -2)
                level_cap = saved_cap;
            level = (inst[0].on ? inst[0].level : 1) + 1;   /* (the loop's next: level 2, or 1) */
        }
    }
    if (level < asked)
        snprintf(inst[1].state + strlen(inst[1].state), sizeof(inst[1].state) - strlen(inst[1].state),
                 "; level %d refused", level + 1);
    return 0;
}
void sram_core_off(void) { map_off(&inst[1]); }

/* gpSP's nspire_sram_start without the setting and the marker (the frontend's): the program died and the OS lived on:
 * its mapping is still there. nds4nspire: our two records, and gpSP's (GPS2 at +0xC00, the same layout, undone as gpSP's
 * own start undoes it; GPS1 at +0x800, as gpSP's undo_gps1), each copied into RAM and checked first: its pages whole
 * pages in its megabytes, megabytes the mover may take, SRAM pages of the list; and (review-sram1 finding 10) no copy
 * back over this program's own undo code, memcpy or stack: that mapping is left on (the calculator needs a reset to
 * clear it) and said so. Returns 0 nothing found, 1 ours undone, 2 gpSP's undone, 3 one left on. */
static int overlaps_own(const struct sram_record *r)
{
    u32 n, k, sp = (u32) (uintptr_t) __builtin_frame_address(0);
    u32 own[6] = { (u32) (uintptr_t) undo_rec, (u32) (uintptr_t) undo_rec + 0x800, (u32) (uintptr_t) memcpy,
                   (u32) (uintptr_t) memcpy + 0x400, sp, sp + 0x1000 };
    for (n = 0; n < r->pages && n < SRAM_MAP_PAGES; n++)
        for (k = 0; k < 6; k++)
            if ((own[k] & ~0xFFFu) == r->va[n])
                return 1;
    return 0;
}
static int record_ok(const struct sram_record *r)
{
    u32 n, i;
    if (r->sections < 1 || r->sections > SRAM_SECTIONS || r->pages > SRAM_MAP_PAGES || !tables_here(r))
        return 0;
    for (i = 0; i < r->sections; i++)
        if (!mb_ok(r->mb[i]))
            return 0;
    for (n = 0; n < r->pages; n++)
    {
        u32 in_mb = 0;
        for (i = 0; i < r->sections; i++)
            in_mb |= r->va[n] >> 20 == r->mb[i];
        if ((r->va[n] & 0xFFFu) || !in_mb || !record_page(r, n))
            return 0;
    }
    return 1;
}
/* a dead run's record, copied into RAM (r): undone when its entries are live (gpSP's start) */
static int boot_rec(struct sram_record *r, volatile u32 *srec, int bad, int *left)
{
    if (r->sections < 1 || r->sections > SRAM_SECTIONS || !tables_here(r))
        return 0;   /* (no live entries point at it: a stale record, nothing to undo) */
    if (overlaps_own(r))
    {
        *left = 1;
        return 0;
    }
    if (bad || !record_ok(r))
        r->pages = 0;       /* the entries back, nothing copied */
    /* (an entry left (S2-5: its descriptor not a section of its megabyte): that mapping stays: as one left on) */
    if (undo_rec(r, srec, r->pages != 0, ~0u))
        *left = 1;
    return 1;
}
/* gpSP's layout (its "GPS2"; a level-1 build's "NDS1"): table i in slot table0 + i */
static int boot_one(u32 rec, u32 magic, u32 table0, int *left)
{
    volatile struct sram_record_g *g = (volatile struct sram_record_g *) S(rec);
    struct sram_record r;
    u32 n;
    if (g->magic != magic || g->sections < 1 || g->sections > 3)
        return 0;
    memset(&r, 0, sizeof r);
    r.magic = magic; r.sections = g->sections; r.pages = g->pages > 9 ? 0 : g->pages; r.dynamic = g->dynamic;
    for (n = 0; n < 3; n++) { r.mb[n] = g->mb[n]; r.original[n] = g->original[n]; r.table[n] = SRAM_TABLES + (table0 + n) * 0x400; }
    for (n = 0; n < 9; n++) { r.va[n] = g->va[n]; r.sram[n] = g->sram[n]; r.sum[n] = g->sum[n]; }
    return boot_rec(&r, (volatile u32 *) g, g->pages > 9, left);
}
/* ours ("NDS2", "NDS3") */
static int boot_new(u32 rec, int *left)
{
    volatile struct sram_record *g = (volatile struct sram_record *) S(rec);
    struct sram_record r;
    u32 n;
    if ((g->magic != SRAM_MAGIC && g->magic != SRAM_MAGIC3) || g->sections < 1 || g->sections > SRAM_SECTIONS)
        return 0;
    memset(&r, 0, sizeof r);
    r.magic = g->magic; r.sections = g->sections; r.pages = g->pages > SRAM_MAP_PAGES ? 0 : g->pages;
    r.dynamic = g->dynamic;
    for (n = 0; n < SRAM_SECTIONS; n++) { r.mb[n] = g->mb[n]; r.original[n] = g->original[n]; r.table[n] = g->table[n]; }
    for (n = 0; n < SRAM_MAP_PAGES; n++) { r.va[n] = g->va[n]; r.sram[n] = g->sram[n]; r.sum[n] = g->sum[n]; }
    return boot_rec(&r, (volatile u32 *) g, g->pages > SRAM_MAP_PAGES, left);
}
static int boot_gps1(int *left)
{
    volatile struct sram_record1 *s1 = (volatile struct sram_record1 *) S(SRAM_RECORD1);
    struct sram_record r;
    u32 n;
    if (s1->magic != SRAM_MAGIC_GPSP1 || s1->sections < 1 || s1->sections > 2 || s1->pages > 7)
        return 0;
    memset(&r, 0, sizeof r);
    r.sections = s1->sections;
    r.pages = s1->pages;
    for (n = 0; n < r.sections; n++) { r.mb[n] = s1->mb[n]; r.original[n] = s1->original[n]; r.table[n] = SRAM_TABLES + n * 0x400; }
    for (n = 0; n < r.pages; n++) { r.va[n] = s1->va + n * 4096; r.sram[n] = s1->sram[n]; }
    return boot_rec(&r, (volatile u32 *) s1, 0, left);
}
int sram_boot(void)
{
    int left = 0, ours, gpsp;
    if (!first_level())
        return 0;
    /* (review-sram1 S2-2: gpSP's first: a stale arena record of ours cannot then act on gpSP's live slot 2) */
    gpsp = boot_one(SRAM_TABLES + 0xC00, SRAM_MAGIC_GPSP, 0, &left);
    if (!gpsp)
        gpsp = boot_gps1(&left);
    /* ours: this build's records, then a level-1 build's (its arena in slot 2, its hot stretch in 0-1) */
    ours = boot_new(inst[1].record, &left);
    ours |= boot_one(inst[1].record, SRAM_MAGIC1, 2, &left);
    ours |= boot_new(inst[0].record, &left);
    ours |= boot_one(inst[0].record, SRAM_MAGIC1, 0, &left);
    if (left)
    {
        snprintf(inst[0].state, sizeof(inst[0].state),
                 "off: a mapping a run left is still on (over this program's code, or not as recorded): reset the "
                 "calculator");
        start_refused = 1;
    }
    else if (ours || gpsp)
        snprintf(inst[0].state, sizeof(inst[0].state), "off: %s left by a run that died was undone",
                 ours && gpsp ? "our mapping and gpSP's" : ours ? "our mapping" : "gpSP's mapping");
    return (ours ? 1 : 0) | (gpsp ? 2 : 0) | (left ? 4 : 0);
}
#if !SRAM_HW
uint32_t sram_test_undo_page(void) { return (u32) (uintptr_t) undo_rec & ~0xFFFu; }
#endif
