/* M7: gpSP r19's SRAM mover as src/core/sram/sram.c has it (two mappings: the hot stretch, static, table slots 0-1, SRAM
 * pages 2-8, record +0xC00; the ARM9 arena's pages, dynamic, slot 2, pages 0-1, record +0xE00), run on the simulated MMU
 * (a fake first-level table, a 256 KB buffer standing for 0xA4000000-0xA403FFFF), with notes/review-sram1.md's findings
 * as cases. What the calculator adds is the CP15 work and the real copy through the mapping (DEVNOTES "M7 on-chip SRAM":
 * what only the calculator can answer). Every loop is bounded. */
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "sram.h"

#define SRAM0 0xA4000000u
#define TABLES 0xA402B000u
#define REC_S (TABLES + 0xC00)
#define REC_A (TABLES + 0xE00)
#define TABLES2 0xA4022000u
#define NDS1 0x3153444Eu   /* a level-1 build's record (gpSP's layout: mb +8, original +20, pages +32, va +40, sram +76) */
#define NDS2 0x3253444Eu   /* this build's: */
#define R_MB 8
#define R_ORIG 28
#define R_TAB 48
#define R_PAGES 68
#define R_VA 76
#define R_SRAM 204
static const uint32_t PAGES[SRAM_PAGES1] = { 0xA4030000u, 0xA4031000u, 0xA4032000u, 0xA4033000u, 0xA4024000u,
                                            0xA4025000u, 0xA4026000u, 0xA403D000u, 0xA403E000u };
#define SP(n) PAGES[2 + (n)]   /* the hot stretch's n-th page */
#define AP(n) PAGES[(n)]       /* the arena's */

/* sram.c's sram_core_on asks the JIT for its regions: the test's stand-in arena (level 2: more regions, in arena_rgs) */
static sram_region_t arena_rg, arena_rgs[8];
static int arena_n, arena_rgs_n;
void jit_sram_regions(void *ctx, sram_region_t *out, int *n, int max)
{
    (void) ctx;
    *n = 0;
    if (arena_rgs_n && max >= 2)
        for (int k = 0; k < arena_rgs_n; k++) out[(*n)++] = arena_rgs[k];
    else if (arena_n)
        out[(*n)++] = arena_rg;
}
#define L2P(k) sram_test_page(SRAM_PAGES1 + (k))   /* level 2's k-th page (0xA4008000 + k x 4 KB) */

static int marker_on, marker_writes, marker_removes, marker_fail, marker_fail_on;
static uint32_t marker_poke_mb, marker_poke_val;   /* finding 8: an entry changed during the marker's file calls */
static int marker(int on)
{
    if (on) {
        marker_writes++;
        if (marker_poke_mb) sram_sim_ttb()[marker_poke_mb] = marker_poke_val;
        if (marker_fail || (marker_fail_on && marker_writes == marker_fail_on)) return 0;
        marker_on = 1;
        return 1;
    }
    marker_removes++; marker_on = 0; return 1;
}

static uint8_t *mem;
static uint32_t mem_base;
static uint8_t snap_sram[0x40000];
static uint32_t snap_ttb[4096];

static void fill(uint32_t va, uint32_t len, uint32_t seed)
{
    for (uint32_t i = 0; i < len; i += 4) { uint32_t v = seed * 2654435761u + i; memcpy((void *) (uintptr_t) (va + i), &v, 4); }
}
static void snapshot(void)
{
    memcpy(snap_sram, sram_sim_sram(), sizeof snap_sram);
    memcpy(snap_ttb, sram_sim_ttb(), sizeof snap_ttb);
}
static int sram_same(void) { return !memcmp(snap_sram, sram_sim_sram(), sizeof snap_sram); }
static int ttb_same(void) { return !memcmp(snap_ttb, sram_sim_ttb(), sizeof snap_ttb); }
static uint32_t W(uint32_t pa) { uint32_t v; memcpy(&v, sram_sim_sram() + (pa - SRAM0), 4); return v; }
static void Wset(uint32_t pa, uint32_t v) { memcpy(sram_sim_sram() + (pa - SRAM0), &v, 4); }
/* the bytes of the fake SRAM outside the allowed pages equal the snapshot */
static int only_allowed_written(void)
{
    const uint8_t *s = sram_sim_sram();
    for (uint32_t pa = SRAM0; pa < SRAM0 + 0x40000; pa += 4096) {
        int ok = pa == TABLES;
        for (int n = 0; n < SRAM_PAGES1; n++) ok |= pa == PAGES[n];
        if (!ok && memcmp(s + (pa - SRAM0), snap_sram + (pa - SRAM0), 4096)) return 0;
    }
    return 1;
}
static void new_run(void) { sram_test_reset_run(); sram_sim_reset(); snapshot(); marker_writes = marker_removes = 0; }

static void guard_checks(void)
{
    CHECK(!sram_test_guard(0xA4000000u, 4));
    CHECK(!sram_test_guard(0xA4004000u, 4096));   /* the MMU's first-level table */
    CHECK(!sram_test_guard(0xA4007FFCu, 4));
    CHECK(sram_test_guard(0xA4008000u, 4096));    /* level 2's first page */
    CHECK(!sram_test_guard(0xA4035000u, 4096));   /* the clock switch's page */
    CHECK(!sram_test_guard(0xA403F000u, 4096));   /* the top page */
    CHECK(!sram_test_guard(0xA4027000u, 4096));   /* boot data */
    CHECK(!sram_test_guard(0xA402C000u, 4096));   /* someone's small tables */
    CHECK(!sram_test_guard(0xA4030F00u, 0x200));  /* across two pages */
    CHECK(!sram_test_guard(0xA4030000u, 0));
    CHECK(!sram_test_guard(0xFFFFF000u, 4096));
    CHECK(sram_test_guard(TABLES, 4096));
    for (int n = 0; n < SRAM_PAGES1; n++) CHECK(sram_test_guard(PAGES[n], 4096));
    /* level 2: 0xA4008000-0xA4021FFF and its table page 0xA4022000; not 0xA4023000 (boot data), not 0xA4007000 */
    for (int n = 0; n < SRAM_PAGES2; n++) CHECK_EQ_U32(sram_test_page(SRAM_PAGES1 + n), 0xA4008000u + 0x1000u * n);
    for (int n = 0; n < SRAM_PAGES; n++) CHECK(sram_test_guard(sram_test_page(n), 4096));
    CHECK(sram_test_guard(0xA4022000u, 4096));
    CHECK(!sram_test_guard(0xA4023000u, 4096));
    CHECK(!sram_test_guard(0xA4007000u, 4096));
    CHECK(!sram_test_guard(0xA4021F00u, 0x200));
    /* level 2's check is zlib's CRC-32 (the dumps' values were taken with Python's zlib.crc32) */
    static uint8_t pg[4096];
    CHECK_EQ_U32(sram_test_crc(pg), 0xC71C0011u);
    for (int i = 0; i < 4096; i++) pg[i] = (uint8_t) (i * 7 + 3);
    CHECK_EQ_U32(sram_test_crc(pg), 0x5E4E1995u);
}

/* the coarse entry of megabyte mb points at table slot k */
static int entry_is(uint32_t mb, uint32_t k)
{
    uint32_t e = sram_sim_ttb()[mb];
    return (e & 3) == 1 && (e & 0xFFFFFC00u) == TABLES + 0x400u * k && (e & 0x1E0u) == (snap_ttb[mb] & 0x1E0u);
}

/* ---- EXP-0116, level 3 (nds_sram 5): the 13 pages left, those nds_sram_l3 allows ---------------------------------- */
#define NDS3 0x3353444Eu
#define L3P(k) sram_test_page(SRAM_PAGES + (k))
static const uint32_t L3_PAGES[SRAM_PAGES3] = { 0xA4023000u, 0xA4027000u, 0xA4028000u, 0xA4029000u, 0xA402A000u, 0xA4034000u,
    0xA4036000u, 0xA4037000u, 0xA4038000u, 0xA4039000u, 0xA403A000u, 0xA403B000u, 0xA403C000u };
/* the raster's flag and array as sram.c looks for them (r3df_raster.c, the order file) */
int r3df_pf_onchip;
char nds_l3_pf[0x3000] __attribute__((aligned(4096)));

/* each of the npages at va[] has an SRAM page of the list, all different, none level 3's outside mask; every other page of
 * their megabytes is where it was. The number that are wrong */
static uint32_t map_wrong(const uint32_t *va, int npages, uint32_t mask, uint32_t *used)
{
    uint32_t wrong = 0;
    uint8_t seen[64] = { 0 };
    for (int n = 0; n < npages; n++) {
        uint32_t pa = sram_sim_lookup(va[n]), listed = 0;
        for (int k = 0; k < SRAM_PAGES + SRAM_PAGES3; k++)
            if (sram_test_page(k) == pa) listed = k < SRAM_PAGES || (mask >> (k - SRAM_PAGES) & 1);
        if (!listed || seen[(pa >> 12) & 63]++) { wrong++; continue; }
        wrong += sram_sim_lookup(va[n] + 0xFFC) != pa + 0xFFC;
        *used += 1;
    }
    for (int n = 0; n < npages; n++) {
        if (n && va[n] >> 20 == va[n - 1] >> 20) continue;
        for (uint32_t a = va[n] & ~0xFFFFFu, e = a + 0x100000; a < e; a += 4096) {
            int moved = 0;
            for (int k = 0; k < npages; k++) moved |= va[k] == a;
            wrong += !moved && sram_sim_lookup(a + 0x40) != a + 0x40;
        }
    }
    return wrong;
}
static int bits(uint32_t m) { int n = 0; for (; m; m &= m - 1) n++; return n; }
/* the level 3 pages outside mask, and the pages no level may touch, are as in the snapshot */
static int outside_untouched(uint32_t mask)
{
    static const uint32_t never[] = { 0xA402C000u, 0xA402D000u, 0xA402E000u, 0xA402F000u, 0xA4035000u, 0xA403F000u };
    int ok = !memcmp(sram_sim_sram(), snap_sram, 0x8000);
    for (int k = 0; k < 6; k++) ok &= !memcmp(sram_sim_sram() + (never[k] - SRAM0), snap_sram + (never[k] - SRAM0), 4096);
    for (int k = 0; k < SRAM_PAGES3; k++)
        if (!(mask >> k & 1)) ok &= !memcmp(sram_sim_sram() + (L3P(k) - SRAM0), snap_sram + (L3P(k) - SRAM0), 4096);
    return ok;
}

#if !NDS_SRAM_LEVEL3
/* the suite sram_map_l2: the mover as the default build has it, without level 3 (NDS_SRAM_LEVEL3 0): the switch at 5 is level 2
 * and no level 3 page is allowed, whatever nds_sram_l3 says; a record that names one is still undone and its page copied back */
static void level3(void)
{
    uint32_t A = mem_base + 0x10000;
    int n = 0;
    nds_sram_l3 = ~0u;
    for (int k = 0; k < SRAM_PAGES3; k++) CHECK(!sram_test_guard(L3P(k), 4096));
    for (uint32_t pa = SRAM0; pa < SRAM0 + 0x40000; pa += 4096) n += sram_test_guard(pa, 4096);
    CHECK_EQ_U32(n, SRAM_PAGES + 2);
    CHECK(!sram_has_level3());
    nds_sram = 5; nds_sram_plan = 3;
    new_run();
    CHECK(sram_start() == 0 && sram_level() == 2 && strstr(sram_state(), "refused") == 0);
    for (int k = 0; k < SRAM_PAGES3; k++) CHECK_MEM(sram_sim_sram() + (L3P(k) - SRAM0), snap_sram + (L3P(k) - SRAM0), 4096);
    sram_quit();
    CHECK(sram_same() && ttb_same() && !marker_on);
    for (int i = 0; i < 2; i++) {
        static uint8_t live_sram[0x40000];
        static uint32_t live_ttb[4096];
        sram_region_t r = { A, 0x10000, 32, 1 };
        uint8_t *w = (uint8_t *) malloc(4096);
        new_run();
        CHECK(sram_enable(&r, 1) == 0 && W(REC_S) == NDS2);
        memcpy(live_sram, sram_sim_sram(), sizeof live_sram);
        memcpy(live_ttb, sram_sim_ttb(), sizeof live_ttb);
        sram_abort();
        memcpy(sram_sim_sram(), live_sram, sizeof live_sram);
        memcpy(sram_sim_ttb(), live_ttb, sizeof live_ttb);
        fill(A + 0x3000, 0x1000, 61);   /* written through the mapping still on */
        memcpy(w, (const void *) (uintptr_t) (A + 0x3000), 4096);
        if (i) Wset(REC_S, NDS3);
        Wset(REC_S + R_SRAM + 4 * 3, L3P(5));
        CHECK(sram_boot() == 1);
        CHECK(ttb_same() && W(REC_S) == 0);
        if (i) CHECK_MEM((const void *) (uintptr_t) (A + 0x3000), w, 4096);
        CHECK(sram_boot() == 0);
        free(w);
    }
}
#else
static void level3(void)
{
    static uint8_t live_sram[0x40000];
    static uint32_t live_ttb[4096];
    uint32_t A = mem_base + 0x10000, D = mem_base + 0x300000, E = mem_base + 0x400000, F = mem_base + 0x500000;
    uint32_t va[48], used;
    int n;

    /* 20. the trap: a level 3 page is allowed by its bit of nds_sram_l3 alone; bits past the 13th add nothing; the pages no
     * level may touch stay refused with all of them set */
    for (int k = 0; k < SRAM_PAGES3; k++) CHECK_EQ_U32(L3P(k), L3_PAGES[k]);
    CHECK_EQ_U32(sram_test_page(SRAM_PAGES + SRAM_PAGES3), 0);
    nds_sram_l3 = 0;
    for (int k = 0; k < SRAM_PAGES3; k++) CHECK(!sram_test_guard(L3P(k), 4096));
    for (int b = 0; b < SRAM_PAGES3; b++) {
        nds_sram_l3 = 1u << b;
        for (int k = 0; k < SRAM_PAGES3; k++) CHECK_EQ_U32(sram_test_guard(L3P(k), 4096), k == b);
    }
    nds_sram_l3 = ~0u;
    n = 0;
    for (uint32_t pa = SRAM0; pa < SRAM0 + 0x40000; pa += 4096) n += sram_test_guard(pa, 4096);
    CHECK_EQ_U32(n, SRAM_PAGES + SRAM_PAGES3 + 2);   /* (and the two table pages) */
    for (uint32_t pa = SRAM0; pa < SRAM0 + 0x8000; pa += 4096) CHECK(!sram_test_guard(pa, 4));
    for (uint32_t pa = 0xA402C000u; pa < 0xA4030000u; pa += 4096) CHECK(!sram_test_guard(pa, 4));
    CHECK(!sram_test_guard(0xA4035000u, 4) && !sram_test_guard(0xA403F000u, 4) && !sram_test_guard(0xA4034F00u, 0x200));

    /* 21. the regions of the hot stretch's mapping, by the link's symbols: the data on the page after the stretch; code
     * between them (static); the data's page shared with the stretch's end (cut off it: a static page is not copied back);
     * levels 1 and 2, or no block: the stretch alone, a shared page still left out; the end rounded down (its last page also
     * holds what the program keeps there) */
    {
        sram_region_t r[3];
        CHECK_EQ_U32(sram_test_stretch(0x9000, 0x17E0C, 0x18000, 0x36020, 3, r), 2);
        CHECK(r[0].va == 0x9000 && r[0].len == 0xEE0C && !r[0].dynamic);
        CHECK(r[1].va == 0x18000 && r[1].len == 0x1E000 && r[1].dynamic);
        CHECK_EQ_U32(sram_test_stretch(0x9000, 0x15E0C, 0x18000, 0x36020, 3, r), 3);
        CHECK(r[1].va == 0x16000 && r[1].len == 0x2000 && !r[1].dynamic && r[2].va == 0x18000 && r[2].dynamic);
        CHECK_EQ_U32(sram_test_stretch(0x9000, 0x17E0C, 0x17F00, 0x36020, 3, r), 2);
        CHECK(r[0].len == 0xE000 && r[1].va == 0x17000 && r[1].dynamic);
        CHECK_EQ_U32(sram_test_stretch(0x9000, 0x17E0C, 0x17F00, 0x36020, 2, r), 1);
        CHECK(r[0].len == 0xE000 && !r[0].dynamic);
        CHECK_EQ_U32(sram_test_stretch(0x9000, 0x18C00, 0, 0, 3, r), 1);
        CHECK(r[0].len == 0xFC00);
        CHECK_EQ_U32(sram_test_stretch(0x9000, 0x18C00, 0x19000, 0x19800, 3, r), 1);   /* (no whole page of it) */
        /* 64 KB-aligned load (_start at +0x0000, nds_hot_begin at +0x1000): level 3 includes page 0 for big_chunk */
        CHECK_EQ_U32(sram_test_stretch(0x1000, 0xFE0C, 0x10000, 0x2E000, 3, r), 2);
        CHECK(r[0].va == 0x0000 && r[0].len == 0xFE0C && !r[0].dynamic && r[1].va == 0x10000 && r[1].dynamic);
        CHECK_EQ_U32(sram_test_stretch(0x1000, 0xFE0C, 0x10000, 0x2E000, 2, r), 1);
        CHECK(r[0].va == 0x1000 && r[0].len == 0xEE0C && !r[0].dynamic);
    }

    /* 22. the hot stretch's mapping with every page: 15 static pages and 13 dynamic ones from a 64 KB boundary: 28 SRAM pages
     * in the stretch's two table slots, the first 64 KB on 0xA4010000-1FFFF in their own order by one 64 KB entry (16 equal
     * words), the record "NDS3" with the dynamic pages' bits */
    nds_sram = 5; nds_sram_l3 = SRAM_L3_ALL;
    new_run();
    fill(A, 0x1C000, 41); fill(D, 0x14000, 42);
    snapshot();
    sram_region_t st[2] = { { A, 0xF000, 32, 0 }, { A + 0xF000, 0x10000, 32, 1 } };
    CHECK(sram_enable(st, 2) == 0 && sram_level() == 3);
    CHECK(strstr(sram_state(), "hot stretch on: 112 KB") != 0 && strstr(sram_state(), "(level 3)") != 0);
    for (n = 0; n < 28; n++) va[n] = A + 0x1000u * n;
    used = 0;
    CHECK_EQ_U32(map_wrong(va, 28, SRAM_L3_ALL, &used), 0);
    CHECK_EQ_U32(used, 28);
    for (n = 0; n < 16; n++) CHECK_EQ_U32(sram_sim_lookup(A + 0x1000u * n), 0xA4010000u + 0x1000u * n);
    {
        const uint32_t *t0 = (const uint32_t *) (const void *) (sram_sim_sram() + (TABLES - SRAM0));
        uint32_t sec = snap_ttb[mem_base >> 20];
        for (n = 0; n < 16; n++) CHECK_EQ_U32(t0[0x10 + n], 0xA4010000u | ((sec >> 10) & 3) * 0x55u << 4 | (sec & 0xC) | 1u);
        CHECK_EQ_U32(t0[0x20] & 3u, 2);
    }
    CHECK_EQ_U32(sram_sim_ttb()[mem_base >> 20] & 0xFFFFFC00u, TABLES);
    CHECK_EQ_U32(sram_sim_ttb()[(mem_base >> 20) + 1], snap_ttb[(mem_base >> 20) + 1]);
    CHECK(W(REC_S) == NDS3 && W(REC_S + R_PAGES) == 28 && W(REC_S + R_PAGES + 4) == 0x0FFF8000u);
    CHECK(outside_untouched(SRAM_L3_ALL));

    /* 23. the dynamic mapping takes the other 20: all 48 pages, each once; data written through both comes back; nothing else
     * of the SRAM changed, all of it as before after the quit */
    arena_rgs[0] = (sram_region_t) { D, 0x8000, 8, 1 };
    arena_rgs[1] = (sram_region_t) { E, 0x8000, 8, 1 };
    arena_rgs[2] = (sram_region_t) { F, 0x8000, 8, 1 };
    arena_rgs_n = 3;
    CHECK(sram_core_on((void *) 1) == 0 && sram_arena_on() && !sram_arena_keep());
    CHECK(strstr(sram_state(), "arena on: 80 KB") != 0);
    CHECK_EQ_U32(sram_pages_on(), 48);
    for (n = 0; n < 20; n++) va[28 + n] = (n < 8 ? D : n < 16 ? E : F) + 0x1000u * (n & 7);
    used = 0;
    CHECK_EQ_U32(map_wrong(va, 48, SRAM_L3_ALL, &used), 0);
    CHECK_EQ_U32(used, 48);
    CHECK(W(REC_A) == NDS3 && W(REC_A + R_PAGES) == 20);
    CHECK(sram_arena_page_on(D) && sram_arena_page_on(F + 0x3000) && !sram_arena_page_on(F + 0x4000));
    fill(A + 0x12000, 0x1000, 77); fill(E + 0x3000, 0x1000, 78);
    uint8_t *w77 = (uint8_t *) malloc(0x2000);
    memcpy(w77, (const void *) (uintptr_t) (A + 0x12000), 4096); memcpy(w77 + 4096, (const void *) (uintptr_t) (E + 0x3000), 4096);
    sram_core_off();
    CHECK(!sram_arena_on() && sram_level() == 3);
    CHECK_MEM((const void *) (uintptr_t) (E + 0x3000), w77 + 4096, 4096);
    sram_quit();
    CHECK(strstr(sram_state(), "put back, unchanged") != 0 && !sram_active());
    CHECK_MEM((const void *) (uintptr_t) (A + 0x12000), w77, 4096);
    CHECK(sram_same() && ttb_same() && !marker_on);

    /* 24. the exit's undo (atexit): the hot static data goes back with what was written, then the SRAM */
    CHECK(sram_enable(st, 2) == 0 && sram_core_on((void *) 1) == 0);
    fill(A + 0x12000, 0x1000, 79);
    memcpy(w77, (const void *) (uintptr_t) (A + 0x12000), 4096);
    sram_abort();
    CHECK_MEM((const void *) (uintptr_t) (A + 0x12000), w77, 4096);
    CHECK(!sram_active() && !sram_arena_on() && sram_same() && ttb_same());

    /* 25. fewer pages allowed (what a probe that excluded some would leave): that many fewer mapped, the others never
     * written, at any mask; none allowed: level 2 */
    static const uint32_t masks[] = { 0x1FFFu, 0x1FFEu, 0x0FFFu, 0x155u, 0x1010u, 0x0001u, 0x1000u, 0x170Bu };
    for (int i = 0; i < 8; i++) {
        nds_sram_l3 = masks[i];
        new_run();
        CHECK(sram_enable(st, 2) == 0 && sram_level() == 3 && sram_core_on((void *) 1) == 0);
        CHECK_EQ_U32(sram_pages_on(), SRAM_PAGES + bits(masks[i]));
        CHECK_EQ_U32(sram_open_heap_bytes(), (sram_pages_on() - W(REC_S + R_PAGES)) * 4096u + 4096u);
        used = 0;
        int s = (int) W(REC_S + R_PAGES), d = (int) W(REC_A + R_PAGES);
        for (n = 0; n < s; n++) va[n] = A + 0x1000u * n;
        for (n = 0; n < d; n++) va[s + n] = (n < 8 ? D : n < 16 ? E : F) + 0x1000u * (n & 7);
        CHECK_EQ_U32(map_wrong(va, s + d, masks[i], &used), 0);
        CHECK(outside_untouched(masks[i]));
        sram_quit();
        CHECK(sram_same() && ttb_same());
    }
    for (n = 0; n < 28; n++) va[n] = A + 0x1000u * n;
    nds_sram_l3 = 0;
    new_run();
    CHECK(sram_enable(st, 2) == 0 && sram_level() == 2 && W(REC_S) == NDS2);
    CHECK(outside_untouched(0));
    sram_quit();
    CHECK(sram_same() && ttb_same());
    nds_sram_l3 = SRAM_L3_ALL;

    /* 26. no 64 KB in a row on a 64 KB boundary: single pages, right all the same */
    new_run();
    sram_region_t off[1] = { { A + 0x1000, 0xF000, 32, 0 } };
    CHECK(sram_enable(off, 1) == 0 && sram_level() == 3);
    used = 0;
    CHECK_EQ_U32(map_wrong(va + 1, 15, SRAM_L3_ALL, &used), 0);
    CHECK_EQ_U32(((const uint32_t *) (const void *) (sram_sim_sram() + (TABLES - SRAM0)))[0x11] & 3u, 2);
    sram_quit();
    CHECK(sram_same() && ttb_same());

    /* 27. refused, one level at a time: someone's table in a level 3 page of the hot stretch's plan: level 2, the reason
     * said; in one of the dynamic mapping's: found when that is made, both then at level 2 (level 2's plan of the one
     * overlaps level 3's of the other: never mixed); in one no plan has (the mask): level 3; in a level 2 page, or its
     * bytes not the boot loader's: level 1; the switch not taken: undone. sram_start maps level 1's pages first each time */
    for (int i = 0; i < 3; i++) {   /* (2: the hot stretch's mapping full, 28 pages) */
        new_run();
        sram_sim_ttb()[0x123] = (i ? 0xA4038000u : 0xA4023000u) | 1u;
        CHECK((i == 2 ? sram_enable(st, 2) : sram_start()) == 0);
        CHECK_EQ_U32(sram_level(), i ? 3 : 2);
        CHECK(sram_core_on((void *) 1) == 0 && sram_arena_on());
        CHECK_EQ_U32(sram_level(), 2);
        CHECK(strstr(sram_state(), i ? "has a table at a4038000" : "has a table at a4023000") != 0);
        CHECK(strstr(sram_state(), "arena on: 76 KB") != 0);
        used = 0;
        int s = (int) W(REC_S + R_PAGES), d = (int) W(REC_A + R_PAGES);
        for (n = 0; n < s; n++) va[n] = W(REC_S + R_VA + 4 * n);
        for (n = 0; n < d; n++) va[s + n] = W(REC_A + R_VA + 4 * n);
        CHECK_EQ_U32(map_wrong(va, s + d, 0, &used), 0);   /* (no SRAM page twice) */
        CHECK(outside_untouched(0));
        sram_core_off();
        CHECK(sram_core_on((void *) 1) == 0 && sram_level() == 2 && sram_arena_on());   /* (the next game: level 2 at once) */
        sram_quit();
        sram_sim_ttb()[0x123] = snap_ttb[0x123];
        CHECK(sram_same() && ttb_same());
    }
    new_run();
    sram_sim_ttb()[0x123] = 0xA4038000u | 1u;
    nds_sram_l3 = SRAM_L3_ALL & ~(1u << 8);
    CHECK(sram_start() == 0 && sram_level() == 3);
    sram_quit();
    nds_sram_l3 = SRAM_L3_ALL;
    new_run();
    sram_sim_ttb()[0x123] = 0xA4010000u | 1u;
    CHECK(sram_start() == 0 && sram_level() == 1 && strstr(sram_state(), "level 2 refused") != 0);
    sram_quit();
    new_run();
    sram_sim_sram()[L2P(3) - SRAM0 + 9] ^= 4;
    snapshot();
    CHECK(sram_start() == 0);   /* (0xA400B000: the dynamic mapping's at level 3, the hot stretch's at level 2) */
    CHECK(sram_core_on((void *) 1) == 0 && sram_level() == 1 && sram_arena_keep());
    CHECK(outside_untouched(0));
    sram_quit();
    CHECK(sram_same());
    sram_sim_reset();
    new_run();
    sram_test_flags = 4;
    CHECK(sram_enable(st, 2) != 0 && !sram_active() && strstr(sram_state(), "the SRAM's word not seen") != 0);
    sram_test_flags = 0;
    CHECK(sram_same() && ttb_same() && !marker_on);
    new_run();
    CHECK(sram_start() == 0 && sram_level() == 3 && marker_writes == 2 && marker_removes == 1);
    sram_quit();
    CHECK(sram_same() && ttb_same());

    /* 27b. a transient level 3 refusal on the arena (e.g. heap fragmentation / megabytes unavailable on one open)
     * drops that open to level 2/1 without permanently capping level 3 for the next game open, and holds the crash
     * marker in place across both internal remaps (safe even when flash writes are refused while USB is busy) */
    new_run();
    CHECK(sram_start() == 0 && sram_level() == 3 && marker_writes == 2 && marker_removes == 1 && marker_on);
    marker_fail = 1;
    nds_sram_avoid = 0xFFFu;
    CHECK(sram_core_on((void *) 1) == 0 && sram_arena_on() && sram_level() == 2 && sram_arena_keep());
    CHECK(strstr(sram_state(), "level 2 refused") != 0);
    CHECK(marker_writes == 2 && marker_removes == 1 && marker_on);
    sram_core_off();
    nds_sram_avoid = 0;
    CHECK(sram_core_on((void *) 1) == 0 && sram_arena_on() && sram_level() == 3 && !sram_arena_keep());
    CHECK(strstr(sram_state(), "refused") == 0);
    CHECK(marker_writes == 2 && marker_removes == 1 && marker_on);
    marker_fail = 0;
    sram_quit();
    CHECK(sram_same() && ttb_same() && !marker_on);

    /* 27c. a transient refusal in sram_start() (e.g. busy marker or short heap at level 3) neither sets start_refused
     * permanently nor lowers level_cap for the rest of the run */
    new_run();
    marker_fail = 1;
    CHECK(sram_start() != 0 && !sram_active() && !marker_on);
    marker_fail = 0;
    CHECK(sram_core_on((void *) 1) == 0 && sram_level() == 3 && sram_arena_on());
    sram_quit();
    CHECK(sram_same() && ttb_same() && !marker_on);
    new_run();
    marker_fail_on = 2;   /* level 1 succeeds (#1), level 3's marker write fails transiently (#2), level 2 succeeds (#3) */
    CHECK(sram_start() == 0 && sram_level() == 2 && strstr(sram_state(), "level 3 refused") != 0 &&
          strstr(sram_state(), "level 3: hot stretch off: the marker") != 0);
    marker_fail_on = 0;
    CHECK(sram_core_on((void *) 1) == 0 && sram_level() == 3 && sram_arena_on() && strstr(sram_state(), "refused") == 0);
    sram_quit();
    CHECK(sram_same() && ttb_same() && !marker_on);

    /* 28. a level 3 run that died with both mappings on: the next start, allowed no level 3 page, undoes both "NDS3" records
     * and copies the written pages back; the same record called "NDS2" by a build that has no level 3: its entries go
     * back, nothing is copied (a page it may not name); one that names the clock switch's page: the same */
    for (int i = 0; i < 3; i++) {
        nds_sram_l3 = SRAM_L3_ALL;
        new_run();
        fill(A, 0x1C000, 51);
        CHECK(sram_enable(st, 2) == 0 && sram_core_on((void *) 1) == 0);
        memcpy(live_sram, sram_sim_sram(), sizeof live_sram);
        memcpy(live_ttb, sram_sim_ttb(), sizeof live_ttb);
        sram_abort();
        memcpy(sram_sim_sram(), live_sram, sizeof live_sram);
        memcpy(sram_sim_ttb(), live_ttb, sizeof live_ttb);
        fill(A + 0x1A000, 0x1000, 52);   /* written through the mapping still on */
        memcpy(w77, (const void *) (uintptr_t) (A + 0x1A000), 4096);
        nds_sram_l3 = 0;
        if (i == 1) Wset(REC_S, NDS2);
        if (i == 2) Wset(REC_S + R_SRAM + 4 * 5, 0xA4035000u);
        CHECK(sram_boot() == 1);
        CHECK(ttb_same() && W(REC_S) == 0 && W(REC_A) == 0);
        if (i == 0) CHECK_MEM((const void *) (uintptr_t) (A + 0x1A000), w77, 4096);
        CHECK_MEM(sram_sim_sram() + 0x35000, snap_sram + 0x35000, 4096);
        CHECK(sram_boot() == 0);
    }

    /* 29. the raster told whether its array's first whole page is on-chip (it then draws its jobs there): only while it is */
    nds_sram_l3 = SRAM_L3_ALL;
    new_run();
    CHECK(r3df_pf_onchip == 0);
    CHECK(sram_enable(st, 2) == 0 && r3df_pf_onchip == 0);
    sram_quit();
    sram_region_t pfr = { (uint32_t) (uintptr_t) nds_l3_pf, 0x3000, 32, 1 };
    CHECK(sram_enable(&pfr, 1) == 0 && r3df_pf_onchip == 1);
    sram_quit();
    CHECK(r3df_pf_onchip == 0);
    CHECK(sram_enable(&pfr, 1) == 0 && r3df_pf_onchip == 1);
    sram_abort();
    CHECK(r3df_pf_onchip == 0 && ttb_same());
    pfr.va += 0x1000;
    CHECK(sram_enable(&pfr, 1) == 0 && r3df_pf_onchip == 0);
    sram_quit();
    CHECK(sram_same() && ttb_same() && !marker_on);
    free(w77);
    arena_rgs_n = 0;
}
#endif

void suite_run(void)
{
    /* off: nothing made, nothing touched */
    nds_sram = 0;
    CHECK(sram_core_on(0) == -1);
    CHECK(sram_sim_sram() == 0 && sram_sim_ttb() == 0);
    nds_sram_l3 = 0;           /* (as the shipped calculator build until level 3's pages are signed off; cases 20-29 allow them) */
    CHECK(sram_boot() == 0);   /* (makes the simulated machine: a fresh one has no record) */
    CHECK(sram_sim_sram() != 0);
    guard_checks();

    mem = (uint8_t *) malloc(10u << 20);
    CHECK(mem != 0);
    if (!mem) return;
    mem_base = ((uint32_t) (uintptr_t) mem + 0xFFFFFu) & ~0xFFFFFu;
    uint32_t A = mem_base + 0x10000, B = mem_base + 0x100000 + 0x8000, C = mem_base + 0x200000, D = mem_base + 0x300000;
    sram_set_marker(marker);

    /* 1. the hot stretch's mapping: 3 static pages (rounded out) in A's megabyte, 2 in B's, one in a third megabyte that
     * gets no table (2 slots), one already taken */
    new_run();
    fill(A, 0x4000, 1); fill(B, 0x3000, 2); fill(C, 0x5000, 3); fill(D, 0x2000, 4);
    snapshot();
    Wset(TABLES + 0x800, 0x31535047u);   /* a stale gpSP GPS1 record word: the first mapping clears it (finding 3) */
    snapshot();
    sram_region_t rg[5] = { { A + 0x10, 0x2000, 9, 0 }, { B, 0x2000, 2, 0 }, { C, 0x1000, 1, 0 }, { A, 0x1000, 1, 0 } };
    CHECK(sram_enable(rg, 4) == 0);
    CHECK(sram_active() && !sram_arena_on());
    CHECK(marker_writes == 1 && marker_on);
    CHECK(strstr(sram_state(), "hot stretch on: 20 KB") != 0);
    uint32_t want[5] = { A, A + 0x1000, A + 0x2000, B, B + 0x1000 };
    for (int n = 0; n < 5; n++) {
        CHECK_EQ_U32(sram_sim_lookup(want[n]), SP(n));
        CHECK_EQ_U32(sram_sim_lookup(want[n] + 0x7FC), SP(n) + 0x7FC);
        CHECK_MEM(sram_sim_sram() + (SP(n) - SRAM0), (const void *) (uintptr_t) want[n], 4096);   /* (word 0 flipped and put back) */
    }
    CHECK_EQ_U32(sram_sim_lookup(C), C);
    CHECK(entry_is(mem_base >> 20, 0) && entry_is((mem_base >> 20) + 1, 1));
    CHECK_EQ_U32(sram_sim_ttb()[C >> 20], snap_ttb[C >> 20]);
    uint32_t bad = 0;
    for (uint32_t va = mem_base; va < mem_base + 0x200000; va += 0x1000) {
        int moved = 0;
        for (int n = 0; n < 5; n++) moved |= va == want[n];
        if (!moved && sram_sim_lookup(va + 0x123) != va + 0x123) bad++;
    }
    CHECK_EQ_U32(bad, 0);
    {
        const uint32_t *t0 = (const uint32_t *) (const void *) (sram_sim_sram() + (TABLES - SRAM0));
        uint32_t sec = snap_ttb[mem_base >> 20];
        CHECK_EQ_U32(t0[0x10], SP(0) | ((sec >> 10) & 3) * 0x55u << 4 | (sec & 0xC) | 2u);   /* small pages around A */
        CHECK_EQ_U32(t0[0x00], mem_base | ((sec >> 10) & 3) * 0x55u << 4 | (sec & 0xC) | 1u); /* 64 KB elsewhere */
        CHECK_EQ_U32(t0[0x0F], t0[0x00]);
    }
    CHECK_EQ_U32(W(REC_S), NDS2);
    CHECK_EQ_U32(W(TABLES + 0x800), 0);   /* finding 3: gpSP's GPS1 word cleared as gpSP does */
    CHECK(only_allowed_written());
    CHECK_MEM(sram_sim_sram(), snap_sram, 0x8000);
    CHECK_MEM(sram_sim_sram() + 0x35000, snap_sram + 0x35000, 0x1000);
    CHECK_MEM(sram_sim_sram() + 0x3F000, snap_sram + 0x3F000, 0x1000);
    CHECK(sram_enable(rg, 4) == 0 && marker_writes == 1);   /* twice: nothing more */

    /* 2. the arena's mapping beside it: its own slot (2), record, pages; one marker for both; the arena region rounded
     * in (finding 11); stop it, the hot stretch stays; quit: everything back */
    fill(D, 0x3000, 9);
    arena_rg = (sram_region_t) { D + 0x10, 0x3000, 2, 1 };   /* -> D + 0x1000, D + 0x2000 */
    arena_n = 1;
    nds_sram = 1;
    CHECK(sram_core_on((void *) 1) == 0);
    CHECK(sram_arena_on());
    CHECK(marker_writes == 1);
    CHECK_EQ_U32(sram_sim_lookup(D), D);
    CHECK_EQ_U32(sram_sim_lookup(D + 0x1000), AP(0));
    CHECK_EQ_U32(sram_sim_lookup(D + 0x2000), AP(1));
    CHECK(entry_is(D >> 20, 2));
    CHECK_EQ_U32(W(REC_A), NDS2);
    CHECK(strstr(sram_state(), "arena on: 8 KB") != 0);
    /* review-jit6-hw finding 1: the mover answers per page (the JIT's hot zone counts only where its page is moved) */
    CHECK(sram_arena_page_on(D + 0x1000) && sram_arena_page_on(D + 0x2FFC));
    CHECK(!sram_arena_page_on(D + 0x10) && !sram_arena_page_on(D + 0x3000));   /* (rounded inward; past the region) */
    /* level 2's one-page regions take the page holding most of their lines (interp_glue.cpp sram_regions2; after master
     * 339e327 the ARM9's 704-byte state lay 96 bytes in one page and 608 in the next, and the first was taken) */
    CHECK_EQ_U32(sram_region_page(0x02cd0fa0u, 704), 0x02cd1000u);   /* 96 | 608: the second */
    CHECK_EQ_U32(sram_region_page(0x02cd0d80u, 704), 0x02cd0000u);   /* 640 | 64: the first */
    CHECK_EQ_U32(sram_region_page(0x02cd0e00u, 1024), 0x02cd0000u);  /* 512 | 512: the first */
    CHECK_EQ_U32(sram_region_page(0x02cd0960u, 704), 0x02cd0000u);   /* inside one page */
    CHECK_EQ_U32(sram_region_page(0x004b5a90u, 0x400), 0x004b5000u);
    fill(D + 0x1000, 0x2000, 77);   /* the JIT writes its pages */
    uint8_t *expect = (uint8_t *) malloc(0x2000);
    memcpy(expect, (const void *) (uintptr_t) (D + 0x1000), 0x2000);
    sram_core_off();
    CHECK(!sram_arena_on() && sram_active());
    CHECK(!sram_arena_page_on(D + 0x1000));
    CHECK_MEM((const void *) (uintptr_t) (D + 0x1000), expect, 0x2000);
    CHECK_EQ_U32(sram_sim_ttb()[D >> 20], snap_ttb[D >> 20]);
    CHECK_MEM(sram_sim_sram() + (AP(0) - SRAM0), snap_sram + (AP(0) - SRAM0), 0x2000);   /* its pages back */
    CHECK(marker_on && marker_removes == 0);   /* the hot stretch is still on */
    CHECK_EQ_U32(sram_sim_lookup(A), SP(0));
    sram_quit();
    CHECK(!sram_active());
    CHECK(sram_same() && ttb_same());
    CHECK(marker_removes == 1 && !marker_on);
    sram_quit();   /* twice: safe */
    CHECK(marker_removes == 1);
    free(expect);

    /* 2b. the switch changed at a reset that kept the arena (sram_core_on with both on): On -> Test remaps both as tables
     * only, Test -> off puts both back */
    new_run();
    CHECK(sram_enable(rg, 2) == 0);
    arena_rg = (sram_region_t) { D, 0x2000, 2, 1 };
    CHECK(sram_core_on((void *) 1) == 0 && sram_arena_on());
    nds_sram = 3;   /* TEST */
    sram_core_on((void *) 1);
    CHECK(sram_arena_on() && strstr(sram_state(), "arena TEST") != 0 && strstr(sram_state(), "hot stretch TEST") != 0);
    CHECK(!sram_arena_page_on(D + 0x1000));   /* (TEST moves nothing: no zone counts) */
    CHECK_EQ_U32(sram_sim_lookup(D), D);
    nds_sram = 0;
    CHECK(sram_core_on((void *) 1) != 0 && !sram_active());
    CHECK(sram_same() && ttb_same() && !marker_on);
    nds_sram = 1;

    /* 3. the arena in the hot stretch's megabyte: refused, nothing written for it */
    new_run();
    CHECK(sram_enable(rg, 2) == 0);
    arena_rg = (sram_region_t) { A + 0x8000, 0x2000, 2, 1 };
    CHECK(sram_core_on((void *) 1) != 0);
    CHECK(!sram_arena_on() && strstr(sram_state(), "the other mapping's") != 0);
    sram_quit();
    CHECK(sram_same() && ttb_same());

    /* 4. finding 1: a static page's SRAM copy changed by someone else: put back all the same, the marker stays, and no
     * mapping for the rest of the run */
    new_run();
    CHECK(sram_enable(rg, 2) == 0);
    sram_sim_sram()[SP(1) - SRAM0 + 100] ^= 0x55;
    sram_quit();
    CHECK(strstr(sram_state(), "CHANGED") != 0 && sram_was_changed());
    CHECK(sram_same() && ttb_same());
    CHECK(marker_writes == 1 && marker_removes == 0 && marker_on);
    marker_writes = 0;
    CHECK(sram_enable(rg, 2) != 0 && strstr(sram_state(), "changed by someone else earlier") != 0);
    arena_rg = (sram_region_t) { D, 0x2000, 2, 1 };
    CHECK(sram_core_on((void *) 1) != 0);
    CHECK(marker_writes == 0 && marker_on);
    CHECK(sram_same() && ttb_same());
    marker_on = 0;

    /* 5. finding 4: the record in the SRAM overwritten while on: the stop uses its RAM copy; an entry that is not ours
     * any more is not written back */
    new_run();
    CHECK(sram_enable(rg, 2) == 0);
    Wset(REC_S + R_MB, 0);              /* mb[0] = 0: the vectors' megabyte */
    Wset(REC_S + R_VA, 0xA4004000u);    /* va[0] = the OS's table */
    sram_quit();
    CHECK(sram_same() && ttb_same());   /* (mb 0 untouched, nothing copied over the "OS's table") */
    new_run();
    CHECK(sram_enable(rg, 2) == 0);
    sram_sim_ttb()[(mem_base >> 20) + 1] = 0xA4026001u;   /* B's entry now someone else's table */
    {
        static uint8_t tp[4096];
        memcpy(tp, sram_sim_sram() + (TABLES - SRAM0), 4096);
        sram_quit();
        CHECK(strstr(sram_state(), "NOT put back") != 0 && sram_was_changed());
        CHECK_EQ_U32(sram_sim_ttb()[(mem_base >> 20) + 1], 0xA4026001u);
        CHECK_EQ_U32(sram_sim_ttb()[mem_base >> 20], snap_ttb[mem_base >> 20]);
        memset(tp + 0xC00, 0, 4);                                  /* (the record's magic cleared: its undo ran) */
        CHECK_MEM(sram_sim_sram() + (TABLES - SRAM0), tp, 4096);   /* our tables left in place */
        CHECK(marker_on);                                          /* and the marker */
    }
    sram_sim_ttb()[(mem_base >> 20) + 1] = snap_ttb[(mem_base >> 20) + 1];
    marker_on = 0;

    /* 6. the verification fails (sram_test_flags 1), or the switch does not take (4: the flipped word not seen, finding
     * 9): undone, put back, the marker gone */
    for (uint32_t f = 1; f <= 4; f *= 4) {
        new_run();
        sram_test_flags = f;
        CHECK(sram_enable(rg, 2) != 0);
        sram_test_flags = 0;
        CHECK(!sram_active() && strstr(sram_state(), "didn't take") != 0);
        CHECK(f != 4 || strstr(sram_state(), "the SRAM's word not seen") != 0);
        CHECK(sram_same() && ttb_same());
        CHECK(!marker_on);
    }

    /* 7. refusals, each before any SRAM byte is written; finding 8: an entry changed during the marker's file calls */
    new_run();
    sram_sim_ttb()[B >> 20] = 0x12340001u;
    CHECK(sram_enable(rg, 2) != 0 && strstr(sram_state(), "megabyte") != 0);
    sram_sim_ttb()[B >> 20] = snap_ttb[B >> 20];
    sram_sim_ttb()[0x123] = 0xA4025000u | 1u;   /* someone's coarse table in our pages */
    CHECK(sram_enable(rg, 2) != 0 && strstr(sram_state(), "has a table") != 0);
    sram_sim_ttb()[0x123] = TABLES | 0x11u;     /* (one at 0xA402B000: gpSP's, said so) */
    CHECK(sram_enable(rg, 2) != 0 && strstr(sram_state(), "gpSP's?") != 0);
    sram_sim_ttb()[0x123] = snap_ttb[0x123];
    sram_sim_ttb()[0xA40] = 0xA4000002u;        /* the SRAM not writable (AP 0) */
    CHECK(sram_enable(rg, 2) != 0 && strstr(sram_state(), "SRAM is mapped") != 0);
    sram_sim_ttb()[0xA40] = snap_ttb[0xA40];
    {
        sram_region_t in_sram = { 0xA4030000u, 0x1000, 1, 0 };
        CHECK(sram_enable(&in_sram, 1) != 0 && strstr(sram_state(), "SRAM's") != 0);
        sram_region_t none = { A, 0, 1, 0 };
        CHECK(sram_enable(&none, 1) != 0 && strstr(sram_state(), "nothing") != 0);
        sram_region_t tiny = { A + 0x10, 0x1000, 1, 1 };   /* dynamic, not one whole page inside: rounded in to none */
        CHECK(sram_enable(&tiny, 1) != 0 && strstr(sram_state(), "nothing") != 0);
    }
    marker_fail = 1;
    CHECK(sram_enable(rg, 2) != 0 && strstr(sram_state(), "marker") != 0);
    marker_fail = 0;
    marker_poke_mb = mem_base >> 20; marker_poke_val = 0x12300001u;
    CHECK(sram_enable(rg, 2) != 0 && strstr(sram_state(), "changed during the start") != 0);
    CHECK(!marker_on);
    marker_poke_mb = 0;
    sram_sim_ttb()[mem_base >> 20] = snap_ttb[mem_base >> 20];
    CHECK(sram_same() && ttb_same());

    /* 8. the hot stretch's page limit (7) */
    new_run();
    sram_region_t big = { C, 0x9000, 9, 0 };
    CHECK(sram_enable(&big, 1) == 0 && strstr(sram_state(), "hot stretch on: 28 KB") != 0);
    CHECK_EQ_U32(sram_sim_lookup(C + 0x6000), SP(6));
    CHECK_EQ_U32(sram_sim_lookup(C + 0x7000), C + 0x7000);
    sram_quit();
    CHECK(sram_same() && ttb_same());

    /* 9. TEST (nds_sram 2): the same tables, every page its own, no SRAM page written */
    new_run();
    nds_sram = 3;   /* TEST */
    CHECK(sram_enable(rg, 2) == 0 && strstr(sram_state(), "TEST: the tables for 5 pages (2 MB)") != 0);
    CHECK(entry_is(mem_base >> 20, 0) && entry_is((mem_base >> 20) + 1, 1));
    CHECK_EQ_U32(sram_sim_lookup(A), A);
    CHECK_EQ_U32(sram_sim_lookup(B + 0x1000), B + 0x1000);
    CHECK_EQ_U32(sram_pages_on(), 0);
    {
        const uint32_t *t0 = (const uint32_t *) (const void *) (sram_sim_sram() + (TABLES - SRAM0));
        CHECK_EQ_U32(t0[0x10] & 3, 2);   /* the same small pages as the real mapping */
    }
    for (int n = 0; n < SRAM_PAGES1; n++) CHECK_MEM(sram_sim_sram() + (PAGES[n] - SRAM0), snap_sram + (PAGES[n] - SRAM0), 4096);
    sram_quit();
    CHECK(sram_same() && ttb_same() && !marker_on);
    nds_sram = 1;

    /* 10. a run died with both mappings on and the OS lived: the next start undoes both records and copies every moved
     * page back; a record whose page is not a whole page of its megabytes: entries back, nothing copied */
    new_run();
    fill(A, 0x4000, 1); fill(B, 0x3000, 2); fill(D, 0x3000, 3);
    CHECK(sram_enable(rg, 2) == 0);
    arena_rg = (sram_region_t) { D, 0x2000, 2, 1 };
    CHECK(sram_core_on((void *) 1) == 0 && sram_arena_on());
    static uint8_t live_sram[0x40000];
    static uint32_t live_ttb[4096];
    memcpy(live_sram, sram_sim_sram(), sizeof live_sram);
    memcpy(live_ttb, sram_sim_ttb(), sizeof live_ttb);
    sram_abort();
    CHECK(!sram_active() && sram_same() && ttb_same());
    memcpy(sram_sim_sram(), live_sram, sizeof live_sram);   /* ... the machine as the dead run left it */
    memcpy(sram_sim_ttb(), live_ttb, sizeof live_ttb);
    fill(A, 0x1000, 55);   /* a new program wrote its first page through the mapping still on (live bytes in place) */
    uint8_t *p55 = (uint8_t *) malloc(4096);
    memcpy(p55, (const void *) (uintptr_t) A, 4096);
    CHECK(sram_boot() == 1);
    CHECK(ttb_same());
    CHECK_MEM((const void *) (uintptr_t) A, p55, 4096);
    CHECK_MEM((const void *) (uintptr_t) (A + 0x2000), live_sram + (SP(2) - SRAM0), 4096);
    CHECK_MEM((const void *) (uintptr_t) (D + 0x1000), live_sram + (AP(1) - SRAM0), 4096);
    CHECK(W(REC_S) == 0 && W(REC_A) == 0);
    CHECK(sram_boot() == 0);
    memcpy(sram_sim_sram(), live_sram, sizeof live_sram);
    memcpy(sram_sim_ttb(), live_ttb, sizeof live_ttb);
    Wset(REC_S + R_VA, W(REC_S + R_VA) + 0x10);   /* va[0] of the hot stretch's record not a whole page */
    fill(A + 0x2000, 0x1000, 6);
    CHECK(sram_boot() == 1);
    CHECK(ttb_same());
    CHECK_MEM(sram_sim_sram() + (SP(2) - SRAM0), live_sram + (SP(2) - SRAM0), 4096);   /* (not carried: not copied) */
    free(p55);

    /* 11. gpSP's mappings left on (findings 3 and 12): its GPS2 record (our layout at +0xC00) and its older GPS1 one
     * (+0x800) are undone as gpSP's own start undoes them */
    new_run();
    CHECK(sram_enable(rg, 2) == 0);
    memcpy(live_sram, sram_sim_sram(), sizeof live_sram);
    memcpy(live_ttb, sram_sim_ttb(), sizeof live_ttb);
    sram_abort();
    memcpy(sram_sim_sram(), live_sram, sizeof live_sram);
    memcpy(sram_sim_ttb(), live_ttb, sizeof live_ttb);
    {   /* our NDS2 record rewritten in gpSP's layout as "GPS2" (gpSP's tables are in slots 0-2 as ours are) */
        uint32_t sec = W(REC_S + 4), pg = W(REC_S + R_PAGES), g[64] = { 0x32535047u, sec };
        for (uint32_t i = 0; i < sec && i < 3; i++) { g[2 + i] = W(REC_S + R_MB + 4 * i); g[5 + i] = W(REC_S + R_ORIG + 4 * i); }
        g[8] = pg; g[9] = W(REC_S + R_PAGES + 4);
        for (uint32_t k = 0; k < pg && k < 9; k++) { g[10 + k] = W(REC_S + R_VA + 4 * k); g[19 + k] = W(REC_S + R_SRAM + 4 * k); }
        for (int k = 0; k < 128; k++) Wset(REC_S + 4 * k, k < 64 ? g[k] : 0);
    }
    CHECK(sram_boot() == 2);
    CHECK(ttb_same() && W(REC_S) == 0);
    new_run();
    {
        uint32_t mb = A >> 20, r1 = TABLES + 0x800;
        Wset(r1, 0x31535047u); Wset(r1 + 4, 1); Wset(r1 + 8, mb); Wset(r1 + 16, snap_ttb[mb]);
        Wset(r1 + 24, A); Wset(r1 + 28, 2); Wset(r1 + 32, SP(0)); Wset(r1 + 36, SP(1));
        sram_sim_ttb()[mb] = TABLES | 0x11u;  /* its entry live */
        fill(A, 0x2000, 8);                   /* (the live bytes: the simulation carries them into the SRAM first) */
        uint8_t *p8 = (uint8_t *) malloc(0x2000);
        memcpy(p8, (const void *) (uintptr_t) A, 0x2000);
        CHECK(sram_boot() == 2);
        CHECK_EQ_U32(sram_sim_ttb()[mb], snap_ttb[mb]);
        CHECK_EQ_U32(W(r1), 0);
        CHECK_MEM((const void *) (uintptr_t) A, p8, 0x2000);
        free(p8);
    }

    /* 12. finding 10: a record whose page is the mover's own undo code: left on, nothing copied, said so */
    new_run();
    {
        uint32_t up = sram_test_undo_page(), mb = up >> 20;
        Wset(REC_S, NDS1); Wset(REC_S + 4, 1); Wset(REC_S + 8, mb); Wset(REC_S + 20, snap_ttb[mb]);
        Wset(REC_S + 32, 1); Wset(REC_S + 36, 0); Wset(REC_S + 40, up); Wset(REC_S + 76, SP(0));
        sram_sim_ttb()[mb] = TABLES | 0x11u;
        CHECK(sram_boot() == 4);
        CHECK(strstr(sram_state(), "reset the calculator") != 0);
        CHECK_EQ_U32(sram_sim_ttb()[mb], TABLES | 0x11u);   /* left as it was */
        CHECK(sram_enable(rg, 2) != 0);                     /* and nothing maps over it */
        sram_sim_ttb()[mb] = snap_ttb[mb];
    }

    /* 13. review-sram1 S2-2: our records are not brought back by the last put-back (a stale arena record left by a run
     * that froze); and sram_boot undoes gpSP's live mapping before it looks at our records: a stale arena record whose
     * megabyte is gpSP's third (slot 2) does nothing, gpSP's three entries all go back */
    new_run();
    Wset(REC_S, NDS1); Wset(REC_A, NDS1);   /* "NDS1" twice, their entries not live */
    snapshot();
    CHECK(sram_boot() == 0);
    CHECK(sram_enable(rg, 2) == 0);
    arena_rg = (sram_region_t) { D, 0x2000, 2, 1 };
    CHECK(sram_core_on((void *) 1) == 0 && sram_arena_on());
    sram_quit();
    CHECK(!sram_active() && !sram_arena_on());
    CHECK(W(REC_S) == 0 && W(REC_A) == 0);
    Wset(REC_S, NDS1); Wset(REC_A, NDS1);
    CHECK(sram_same() && ttb_same());   /* (and nothing else differs) */
    new_run();
    {
        uint32_t m[3] = { A >> 20, B >> 20, D >> 20 };
        Wset(REC_S, 0x32535047u); Wset(REC_S + 4, 3); Wset(REC_S + 32, 0);           /* gpSP's GPS2: 3 megabytes */
        for (int i = 0; i < 3; i++) {
            Wset(REC_S + 8 + 4 * i, m[i]); Wset(REC_S + 20 + 4 * i, snap_ttb[m[i]]);
            sram_sim_ttb()[m[i]] = (TABLES + 0x400u * i) | 0x11u;
        }
        Wset(REC_A, NDS1); Wset(REC_A + 4, 1); Wset(REC_A + 8, m[2]);       /* ours, stale, on gpSP's slot 2 */
        Wset(REC_A + 20, snap_ttb[m[2]]); Wset(REC_A + 32, 2); Wset(REC_A + 36, 3);
        Wset(REC_A + 40, D); Wset(REC_A + 44, D + 0x1000); Wset(REC_A + 76, AP(0)); Wset(REC_A + 80, AP(1));
        CHECK(sram_boot() == 2);
        CHECK(ttb_same() && W(REC_S) == 0);
        CHECK(sram_boot() == 0);
    }

    /* 14. review-sram1 S2-4: the switch proven in each megabyte that got a table: the hot stretch's second megabyte not
     * taken: undone, put back, the marker gone */
    new_run();
    sram_test_stale_mb = B >> 20;
    CHECK(sram_enable(rg, 2) != 0);
    sram_test_stale_mb = 0;
    CHECK(!sram_active() && strstr(sram_state(), "the SRAM's word not seen") != 0);
    CHECK(sram_same() && ttb_same() && !marker_on);
    CHECK(sram_enable(rg, 2) == 0);   /* (and taken in both: on) */
    sram_quit();
    CHECK(sram_same() && ttb_same());

    /* 15. review-sram1 S2-5: a dead run's record whose descriptor for its second megabyte is not that megabyte's 1:1
     * section: that entry is left (the mapping stays: said, "reset the calculator", start refused), the first one goes
     * back */
    new_run();
    CHECK(sram_enable(rg, 2) == 0);
    memcpy(live_sram, sram_sim_sram(), sizeof live_sram);
    memcpy(live_ttb, sram_sim_ttb(), sizeof live_ttb);
    sram_abort();
    memcpy(sram_sim_sram(), live_sram, sizeof live_sram);
    memcpy(sram_sim_ttb(), live_ttb, sizeof live_ttb);
    {
        uint32_t m1 = B >> 20, bad = W(REC_S + R_ORIG + 4) + 0x100000u;   /* (a section, of the next megabyte) */
        Wset(REC_S + R_ORIG + 4, bad);
        CHECK(sram_boot() == 5);
        CHECK(strstr(sram_state(), "reset the calculator") != 0);
        CHECK_EQ_U32(sram_sim_ttb()[A >> 20], snap_ttb[A >> 20]);
        CHECK_EQ_U32(sram_sim_ttb()[m1], live_ttb[m1]);   /* left as it was */
        CHECK(sram_enable(rg, 2) != 0);                   /* the start refused */
        sram_test_reset_run();
        Wset(REC_S + R_ORIG + 4, bad & 0xFFFFFFFCu);      /* not a section at all: the same */
        Wset(REC_S, NDS2); sram_sim_ttb()[A >> 20] = live_ttb[A >> 20];
        CHECK(sram_boot() == 5);
        CHECK_EQ_U32(sram_sim_ttb()[m1], live_ttb[m1]);
        sram_sim_ttb()[m1] = snap_ttb[m1];
        CHECK(ttb_same());
    }

    /* 16. level 2 (nds_sram 2): the hot stretch's plan takes level 1's 7 pages, then level 2's (0xA4008000 up) in the
     * same two table slots; the dynamic mapping (level 2 because the hot stretch is) takes the arena's 2 pages, then
     * level 2's from 0xA4011000, its megabytes' tables in slot 2 and in the second table page 0xA4022000; the records
     * are "NDS2" with each table's address; the arena's stop puts the second table page back, the quit everything */
    new_run();
    {
        uint32_t M = mem_base >> 20, E = mem_base + 0x400000, F = mem_base + 0x500000, G = mem_base + 0x600000,
                 H = mem_base + 0x700000;
        fill(A, 0xA000, 21); fill(D, 0x2000, 22); fill(E, 0x2000, 23); fill(F, 0x3000, 24); fill(G, 0x2000, 25);
        fill(H, 0x1000, 26);
        snapshot();
        nds_sram = 2;
        sram_region_t big2 = { A, 0xA000, 10, 0 };
        CHECK(sram_enable(&big2, 1) == 0 && sram_level() == 2);
        CHECK(strstr(sram_state(), "hot stretch on: 40 KB") != 0 && strstr(sram_state(), "(level 2)") != 0);
        for (int n = 0; n < 7; n++) CHECK_EQ_U32(sram_sim_lookup(A + 0x1000u * n), SP(n));
        for (int n = 7; n < 10; n++) CHECK_EQ_U32(sram_sim_lookup(A + 0x1000u * n), L2P(n - 7));
        CHECK_MEM(sram_sim_sram() + (L2P(2) - SRAM0), (const void *) (uintptr_t) (A + 0x9000), 4096);
        CHECK(entry_is(M, 0));
        CHECK_EQ_U32(W(REC_S), NDS2);
        CHECK_EQ_U32(W(REC_S + R_TAB), TABLES);
        CHECK_EQ_U32(W(REC_S + R_PAGES), 10);
        CHECK_MEM(sram_sim_sram() + (TABLES2 - SRAM0), snap_sram + (TABLES2 - SRAM0), 4096);   /* not used yet */
        arena_rgs[0] = (sram_region_t) { D, 0x2000, 2, 1 };
        arena_rgs[1] = (sram_region_t) { E, 0x2000, 2, 1 };
        arena_rgs[2] = (sram_region_t) { F, 0x3000, 3, 1 };
        arena_rgs[3] = (sram_region_t) { G, 0x2000, 2, 1 };
        arena_rgs[4] = (sram_region_t) { H, 0x1000, 1, 1 };
        arena_rgs_n = 5;
        CHECK(sram_core_on((void *) 1) == 0 && sram_arena_on() && !sram_arena_keep());
        CHECK(strstr(sram_state(), "arena on: 40 KB") != 0);
        CHECK_EQ_U32(sram_sim_lookup(D), AP(0));
        CHECK_EQ_U32(sram_sim_lookup(D + 0x1000), AP(1));
        CHECK_EQ_U32(sram_sim_lookup(E), L2P(9));
        CHECK_EQ_U32(sram_sim_lookup(E + 0x1000), L2P(10));
        CHECK_EQ_U32(sram_sim_lookup(F + 0x2000), L2P(13));
        CHECK_EQ_U32(sram_sim_lookup(H), L2P(16));
        CHECK_EQ_U32(sram_sim_lookup(H + 0x1000), H + 0x1000);
        const uint32_t *t = sram_sim_ttb();
        CHECK_EQ_U32(t[D >> 20] & 0xFFFFFC00u, TABLES + 0x800);
        CHECK_EQ_U32(t[E >> 20] & 0xFFFFFC00u, TABLES2);
        CHECK_EQ_U32(t[F >> 20] & 0xFFFFFC00u, TABLES2 + 0x400);
        CHECK_EQ_U32(t[G >> 20] & 0xFFFFFC00u, TABLES2 + 0x800);
        CHECK_EQ_U32(t[H >> 20] & 0xFFFFFC00u, TABLES2 + 0xC00);
        CHECK_EQ_U32(W(REC_A), NDS2);
        CHECK_EQ_U32(W(REC_A + 4), 5);
        CHECK_EQ_U32(W(REC_A + R_TAB + 16), TABLES2 + 0xC00);
        CHECK_EQ_U32(W(REC_A + R_PAGES), 10);
        CHECK_EQ_U32(W(REC_A + R_PAGES + 4), 0x3FF);   /* all dynamic */
        fill(F + 0x1000, 0x1000, 99);                   /* the JIT writes one */
        uint8_t *f99 = (uint8_t *) malloc(4096);
        memcpy(f99, (const void *) (uintptr_t) (F + 0x1000), 4096);
        sram_core_off();
        CHECK(!sram_arena_on() && sram_level() == 2);
        CHECK_MEM((const void *) (uintptr_t) (F + 0x1000), f99, 4096);
        CHECK_MEM(sram_sim_sram() + (TABLES2 - SRAM0), snap_sram + (TABLES2 - SRAM0), 4096);   /* back */
        CHECK_MEM(sram_sim_sram() + (L2P(9) - SRAM0), snap_sram + (L2P(9) - SRAM0), 8 * 4096);
        CHECK_EQ_U32(sram_sim_ttb()[E >> 20], snap_ttb[E >> 20]);
        free(f99);
        sram_quit();
        CHECK(!sram_active() && sram_level() == 0);
        CHECK(sram_same() && ttb_same() && !marker_on);

        /* 17. the boot loader's bytes checked (CRC-32 against the dumps', here the simulated machine's own): a level 2
         * page that differs refuses level 2 before anything is written; the second table page too (the dynamic
         * mapping then falls back to level 1's plan, said so) */
        new_run();
        sram_sim_sram()[L2P(1) - SRAM0 + 77] ^= 0x10;
        snapshot();
        CHECK(sram_enable(&big2, 1) != 0 && strstr(sram_state(), "does not hold the boot loader's bytes") != 0);
        CHECK(sram_same() && ttb_same() && marker_writes == 0);
        sram_sim_sram()[L2P(1) - SRAM0 + 77] ^= 0x10;
        sram_sim_sram()[TABLES2 - SRAM0 + 5] ^= 0x01;
        snapshot();
        CHECK(sram_enable(&big2, 1) == 0 && sram_level() == 2);   /* (the hot stretch's plan has no table there) */
        CHECK(sram_core_on((void *) 1) == 0 && sram_arena_on() && sram_arena_keep());
        CHECK(strstr(sram_state(), "arena on: 8 KB") != 0 && strstr(sram_state(), "level 2 refused") != 0 &&
              strstr(sram_state(), "level 2: arena off: level 2's page a4022000") != 0);
        sram_quit();
        CHECK(sram_same() && ttb_same());
        sram_sim_sram()[TABLES2 - SRAM0 + 5] ^= 0x01;

        /* 17b. a region in a megabyte the OS maps with small pages (0x13E on the calculator): left out alone, that
         * entry untouched; the others stay at level 2. The same for the hot stretch's megabyte. All of them: refused */
        new_run();
        sram_sim_ttb()[F >> 20] = 0x1138a011u;
        snapshot();
        CHECK(sram_enable(&big2, 1) == 0 && sram_level() == 2);
        CHECK(sram_core_on((void *) 1) == 0 && sram_arena_on() && !sram_arena_keep());
        CHECK(strstr(sram_state(), "arena on: 28 KB") != 0 && strstr(sram_state(), "12 KB left out") != 0 &&
              strstr(sram_state(), "refused") == 0);
        CHECK_EQ_U32(sram_sim_ttb()[F >> 20], 0x1138a011u);
        CHECK(sram_arena_page_on(D) && sram_arena_page_on(G + 0x1000) && sram_arena_page_on(H) && !sram_arena_page_on(F));
        CHECK_EQ_U32(sram_sim_lookup(E), L2P(9));
        CHECK_EQ_U32(sram_sim_lookup(G), L2P(11));   /* (F's slots go to the next) */
        sram_core_off();
        arena_rgs[1].va = A + 0x20000;
        CHECK(sram_core_on((void *) 1) == 0 && !sram_arena_keep() && strstr(sram_state(), "arena on: 20 KB") != 0);
        sram_core_off();
        arena_rgs[1].va = E;
        sram_sim_ttb()[D >> 20] = sram_sim_ttb()[E >> 20] = sram_sim_ttb()[G >> 20] = sram_sim_ttb()[H >> 20] = 0x1138a011u;
        CHECK(sram_core_on((void *) 1) != 0 && !sram_arena_on());
        sram_sim_ttb()[D >> 20] = snap_ttb[D >> 20];
        sram_sim_ttb()[E >> 20] = snap_ttb[E >> 20];
        sram_sim_ttb()[G >> 20] = snap_ttb[G >> 20];
        sram_sim_ttb()[H >> 20] = snap_ttb[H >> 20];
        sram_quit();
        CHECK(sram_same() && ttb_same() && !marker_on);
        sram_sim_reset();

        /* 17c. sramavoid= (measurements): the regions of its bits left out the same way; all of them: level 1, as before */
        new_run();
        CHECK(sram_enable(&big2, 1) == 0 && sram_level() == 2);
        nds_sram_avoid = 4;
        CHECK(sram_core_on((void *) 1) == 0 && !sram_arena_keep() && strstr(sram_state(), "12 KB left out") != 0);
        sram_core_off();
        nds_sram_avoid = 0xFFF;
        CHECK(sram_core_on((void *) 1) == 0 && sram_arena_keep() && strstr(sram_state(), "level 2 refused") != 0);
        nds_sram_avoid = 0;
        sram_quit();
        CHECK(sram_same() && ttb_same() && !marker_on);

        /* 18. sram_start at level 2: level 1's plan first (mapped, verified, put back), then level 2's: the marker
         * written twice, removed once in between; level 1's verification failing: nothing; someone's table in
         * level 2's pages: level 1 for this run, the reason said, and the arena's mapping at level 1 too */
        new_run();
        CHECK(sram_start() == 0 && sram_level() == 2);
        CHECK(marker_writes == 2 && marker_removes == 1 && marker_on);
        sram_quit();
        CHECK(sram_same() && ttb_same() && !marker_on);
        new_run();
        sram_test_flags = 1;
        CHECK(sram_start() != 0 && !sram_active() && sram_level() == 0);
        sram_test_flags = 0;
        CHECK(sram_same() && ttb_same() && !marker_on);
        new_run();
        sram_sim_ttb()[0x123] = 0xA4010000u | 1u;
        CHECK(sram_start() == 0 && sram_level() == 1);
        CHECK(strstr(sram_state(), "level 2 refused") != 0 && strstr(sram_state(), "has a table at a4010000") != 0);
        arena_rgs_n = 0;
        arena_rg = (sram_region_t) { D, 0x2000, 2, 1 };
        arena_n = 1;
        CHECK(sram_core_on((void *) 1) == 0 && sram_arena_keep());
        sram_quit();
        sram_sim_ttb()[0x123] = snap_ttb[0x123];
        CHECK(sram_same() && ttb_same());

        /* 18b. review-sram1 L2-4: TEST 2 (nds_sram 4): level 2's tables (the second table page used), every page its own,
         * no SRAM data page written; sram_start maps level 1's tables first */
        new_run();
        nds_sram = 4;
        CHECK(sram_enable(&big2, 1) == 0 && sram_level() == 2);
        CHECK(strstr(sram_state(), "hot stretch TEST: the tables for 10 pages (1 MB), nothing moved (level 2)") != 0);
        arena_rgs_n = 5;
        CHECK(sram_core_on((void *) 1) == 0 && sram_arena_on());
        CHECK(strstr(sram_state(), "arena TEST: the tables for 10 pages (5 MB), nothing moved (level 2)") != 0);
        CHECK_EQ_U32(sram_sim_lookup(E), E);
        CHECK_EQ_U32(sram_sim_ttb()[E >> 20] & 0xFFFFFC00u, TABLES2);
        CHECK_EQ_U32(sram_pages_on(), 0);
        for (int n = 0; n < SRAM_PAGES; n++)
            CHECK_MEM(sram_sim_sram() + (sram_test_page(n) - SRAM0), snap_sram + (sram_test_page(n) - SRAM0), 4096);
        sram_quit();
        CHECK(sram_same() && ttb_same() && !marker_on);
        new_run();
        CHECK(sram_start() == 0 && sram_level() == 2 && marker_writes == 2);
        CHECK(strstr(sram_state(), "TEST") != 0);
        sram_quit();
        CHECK(sram_same() && ttb_same());
        arena_rgs_n = 0;
        nds_sram = 2;

        /* 19. a level 2 run that died with both mappings on and the OS alive: the next start undoes both "NDS2" records
         * (the tables in both table pages) and copies every moved page back */
        new_run();
        CHECK(sram_enable(&big2, 1) == 0);
        arena_rgs_n = 5;
        CHECK(sram_core_on((void *) 1) == 0 && sram_arena_on());
        memcpy(live_sram, sram_sim_sram(), sizeof live_sram);
        memcpy(live_ttb, sram_sim_ttb(), sizeof live_ttb);
        sram_abort();
        CHECK(!sram_active() && sram_same() && ttb_same());
        memcpy(sram_sim_sram(), live_sram, sizeof live_sram);
        memcpy(sram_sim_ttb(), live_ttb, sizeof live_ttb);
        fill(G, 0x1000, 31);   /* written through the mapping still on */
        uint8_t *g31 = (uint8_t *) malloc(4096);
        memcpy(g31, (const void *) (uintptr_t) G, 4096);
        CHECK(sram_boot() == 1);
        CHECK(ttb_same() && W(REC_S) == 0 && W(REC_A) == 0);
        CHECK_MEM((const void *) (uintptr_t) G, g31, 4096);
        CHECK(sram_boot() == 0);
        free(g31);
        arena_rgs_n = 0;
    }
    level3();
    sram_test_reset_run();
    nds_sram = 0;
    free(mem);
}
