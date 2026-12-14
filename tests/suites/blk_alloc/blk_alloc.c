/* blk_alloc: allocation failures in blk_attach are reported, not dereferenced (calculator safety). A counting
 * allocator is hooked into interp_calloc/interp_free; open and reset are tried with the k-th allocation failing for
 * every k; each must return -3 with no interpreter bytes left allocated, and a successful open must allocate exactly
 * blk_heap_bytes(). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "rom_flat.h"
#include "fe_api.h"
#include "devices.h"
#include "interp.h"
#include "cpu_select.h"
#include "sram.h"

int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }
#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"
static int fail_at = -1, calls;
static size_t live, total;
static struct { void *p; size_t n; } tab[64];
static void *hook_calloc(size_t n, size_t sz)
{
    if (calls++ == fail_at) return 0;
    void *p = calloc(n, sz);
    for (int i = 0; p && i < 64; i++) if (!tab[i].p) { tab[i].p = p; tab[i].n = n * sz; live += n * sz; total += n * sz; break; }
    return p;
}
static void hook_free(void *p)
{
    for (int i = 0; i < 64; i++) if (tab[i].p == p) { live -= tab[i].n; tab[i].p = 0; break; }
    free(p);
}
void suite_run(void)
{
    interp_calloc_hook = hook_calloc;
    interp_free_hook = hook_free;
    nds_cpu_block = 1;
    CHECK(rom_flat_open(RW) == 0);
    nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
    /* pass 1 (M4): with the JIT attached (jit=1 slices=1): its tables are 5 more allocations per CPU */
    for (int pass = 0; pass < 2; pass++) {
    nds_cpu_slices = nds_cpu_jit = pass;
    calls = 0; total = live = 0; fail_at = -1;
    CHECK(nds_core_open(&opt) == 0);
    int nalloc = calls;
    printf("  %s%d allocations, %zu bytes, blk_heap_bytes %u\n", pass ? "with the JIT: " : "", nalloc, total, blk_heap_bytes());
    CHECK(nalloc >= (pass ? 20 : 10));
    CHECK_EQ_U32((uint32_t) total, blk_heap_bytes());
    if (pass) {
        /* cpu4: the JIT's site / exit tables must outlast the record cache they describe. The games' compiled code
         * takes 1.18-1.30 table words a record (FINDINGS Part 37); with less than that for every record the tables
         * fill first and each fill flushes the whole arena (3/4 a record did: NSMB 9 arena flushes from boot to
         * frame 3,700, MKDS 10 to 2,460). And the JIT-on caches with their tables must not take more heap than
         * fe/polish1's did (ARM9 65,536 records + 49,152 words, ARM7 24,576 + 18,432): the ROM cache lives beside them. */
        extern uint32_t blk_jit_sizes(int c, uint32_t *maxrecs);
        extern uint32_t jit_meta_words(uint32_t recs);
        uint32_t bytes = 0, before = (65536u + 24576u) * 32u + (49152u + 18432u) * 4u;
        for (int c = 0; c < 2; c++) {
            uint32_t recs = 0, blocks = blk_jit_sizes(c, &recs);
            CHECK(blocks > 0 && recs >= (c ? 16718u : 45043u) * 6 / 5);   /* (the most the bench runs compiled between two flushes: MKDS from boot, NSMB 1-1; + 20%) */
            CHECK(jit_meta_words(recs) >= recs + recs * 3 / 10);
            bytes += recs * 32u + jit_meta_words(recs) * 4u;
            printf("  ARM%d with the JIT: %u records, %u table words (%u.%02u a record)\n", c ? 7 : 9, recs, jit_meta_words(recs),
                   jit_meta_words(recs) / recs, jit_meta_words(recs) % recs * 100 / recs);
        }
        CHECK(bytes <= before);
    }
    CHECK_EQ_U32(nds_core_run(2), 2);
    nds_core_close();
    CHECK_EQ_U32((uint32_t) live, 0);
    for (int k = 0; k < nalloc; k++) {                 /* open with allocation k failing */
        calls = 0; live = 0; fail_at = k;
        CHECK(nds_core_open(&opt) == -3);
        CHECK_EQ_U32((uint32_t) live, 0);
        nds_core_close();                              /* no core: a no-op */
    }
    for (int k = 0; k < nalloc; k++) {                 /* reset with allocation k failing */
        fail_at = -1; calls = 0; live = 0;
        CHECK(nds_core_open(&opt) == 0);
        calls = 0; fail_at = k;
        CHECK(nds_core_reset() == -3);
        CHECK_EQ_U32((uint32_t) live, 0);
        nds_core_close();
    }
    }
    nds_cpu_slices = nds_cpu_jit = 0;
    /* FE_API 4 NDS_OPT_JIT with the switches at 0: the same allocations as pass 1; each failing makes the open -3 with
     * nothing left (the frontend then opens without the flag, and that open puts the switches back) */
    {
        nds_options_t jo = { FE_API_VERSION, NDS_OPT_JIT, 0, 0 };
        calls = 0; total = live = 0; fail_at = -1;
        CHECK(nds_core_open(&jo) == 0);
        int nalloc = calls;
        CHECK(nalloc >= 20 && nds_cpu_jit == 1 && nds_cpu_slices == 1);
        CHECK_EQ_U32((uint32_t) total, blk_heap_bytes());
        nds_core_close();
        int bad = 0;
        for (int k = 0; k < nalloc; k++) {
            calls = 0; live = 0; fail_at = k;
            if (nds_core_open(&jo) != -3 || live) bad++;
            fail_at = -1; calls = 0;
            if (nds_core_open(&opt) != 0 || nds_cpu_jit || nds_cpu_slices) bad++;   /* the retry without the flag */
            nds_core_close();
            if (live) bad++;
        }
        CHECK_EQ_U32(bad, 0);
        printf("  NDS_OPT_JIT: %d allocations, each failing: -3, nothing left, the open without the flag works\n", nalloc);
    }
    /* M7 (review-sram1 S2-1): the SRAM mover on (a 32-bit build maps the ARM9 arena's first pages; nds_core_reset keeps
     * that arena and its mapping): a reset with each of its allocations failing in turn returns -3 with the arena's
     * mapping taken down before the arena is freed, and nothing left allocated */
    /* (M7 level 2, the second pass: sram=2: its dynamic mapping holds the context's and the Core's pages too, so the
     * reset takes it down before it frees them, whatever fails after) */
    for (int lv = 1; lv <= 2; lv++) {
        int bit32 = sizeof(void *) == 4, bad = 0;
        nds_sram = lv;
        nds_cpu_slices = nds_cpu_jit = 1;
        calls = 0; total = live = 0; fail_at = -1;
        CHECK(nds_core_open(&opt) == 0);
        CHECK(!bit32 || sram_arena_on());
        calls = 0;
        CHECK(nds_core_reset() == 0);
        int nres = calls;
        CHECK(!bit32 || sram_arena_on());   /* (kept: the reset took no new arena) */
        nds_core_close();
        CHECK(!sram_arena_on());
        CHECK_EQ_U32((uint32_t) live, 0);
        for (int k = 0; k < nres; k++) {
            fail_at = -1; calls = 0; live = 0;
            if (nds_core_open(&opt) != 0 || (bit32 && !sram_arena_on())) bad++;
            calls = 0; fail_at = k;
            if (nds_core_reset() != -3) bad++;
            if (sram_arena_on()) { bad++; printf("  reset with allocation %d failing: the arena's mapping stayed on\n", k); }
            if (live) bad++;
            nds_core_close();
        }
        CHECK_EQ_U32(bad, 0);
        printf("  sram=%d: the reset's %d allocations, each failing: -3, the arena's mapping off, nothing left (%s)\n", lv,
               nres, bit32 ? "mapped" : "64-bit: nothing mapped");
        CHECK(!bit32 || lv == 1 || strstr(sram_state(), "level 2") != 0);
        sram_quit();
        nds_sram = 0;
    }
    nds_cpu_slices = nds_cpu_jit = 0;
    fail_at = -1;
    interp_calloc_hook = 0;
    interp_free_hook = 0;
    rom_flat_close();
}
