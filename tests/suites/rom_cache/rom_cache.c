/* rom_cache: 10^5 random 512 B reads at 2, 4 and 16 MB cache sizes vs the flat buffer, plus LRU order,
 * sticky pages, prefetch, fill errors and the end of the ROM. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "rom_cache.h"

#define ROM_SIZE (6u * 1024 * 1024 + 12345) /* 193 pages, the last one partial */
static uint8_t *flat;
static uint32_t rng = 0x2545F491u;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

typedef struct { uint32_t fills; int32_t fail_page; uint32_t log[64]; } src_t;

static int fill(void *ctx, uint32_t page, uint8_t *dst)
{
    src_t *s = ctx;
    uint32_t off = page << ROMC_PAGE_SHIFT, n = ROM_SIZE - off;
    if (s->fills < 64) s->log[s->fills] = page;
    s->fills++;
    if ((int32_t)page == s->fail_page) return -1;
    if (n > ROMC_PAGE) n = ROMC_PAGE;
    memcpy(dst, flat + off, n);
    memset(dst + n, 0, ROMC_PAGE - n);
    return 0;
}

static int32_t next_page(void *ctx, uint32_t page) { (void)ctx; return (int32_t)page + 1; }

static void random_reads(uint32_t cache_mb, uint32_t *misses)
{
    src_t s = {0, -1, {0}};
    uint8_t buf[512];
    uint32_t i, bad = 0, cross = 0, mode;
    rom_cache *c = rom_cache_new(ROM_SIZE, cache_mb << 20, fill, &s);
    CHECK(c != NULL);
    if (!c) return;
    CHECK_EQ_U32(rom_cache_pages(c), cache_mb * 32 > 193 ? 193 : cache_mb * 32);
    for (i = 0; i < 100000; i++) {
        /* mix: uniform, a hot 1 MB region, and sequential runs, so hits and misses both happen */
        uint32_t off;
        mode = rnd() & 3;
        if (mode == 0) off = rnd() % (ROM_SIZE - 512);
        else if (mode == 1) off = 0x200000 + rnd() % 0x100000;
        else if (mode == 2) off = (rnd() % (ROM_SIZE >> 15)) * ROMC_PAGE + ROMC_PAGE - 1 - rnd() % 511; /* straddle */
        else off = (i * 512u) % (ROM_SIZE - 512);
        if ((off & (ROMC_PAGE - 1)) > ROMC_PAGE - 512) cross++;
        if (rom_cache_read(c, off, buf, 512) != 512 || memcmp(buf, flat + off, 512)) bad++;
    }
    CHECK_EQ_U32(bad, 0);
    CHECK(cross > 1000);
    *misses = rom_cache_stats(c).misses;
    CHECK_EQ_U32(rom_cache_stats(c).misses, s.fills);
    CHECK_EQ_U32(rom_cache_stats(c).hits + rom_cache_stats(c).misses >= 100000, 1);
    printf("  %u MB: %u misses, %u hits, %u evictions\n", cache_mb, (unsigned)rom_cache_stats(c).misses,
           (unsigned)rom_cache_stats(c).hits, (unsigned)rom_cache_stats(c).evictions);
    rom_cache_free(c);
}

static void lru_order(void)
{
    src_t s = {0, -1, {0}};
    uint8_t b;
    rom_cache *c = rom_cache_new(ROM_SIZE, 4 * ROMC_PAGE, fill, &s);
    CHECK_EQ_U32(rom_cache_pages(c), 4);
    rom_cache_read(c, 0 * ROMC_PAGE, &b, 1); rom_cache_read(c, 1 * ROMC_PAGE, &b, 1);
    rom_cache_read(c, 2 * ROMC_PAGE, &b, 1); rom_cache_read(c, 3 * ROMC_PAGE, &b, 1);
    CHECK_EQ_U32(s.fills, 4);
    rom_cache_read(c, 0, &b, 1);                      /* page 0 becomes the most recent: LRU is now 1 */
    rom_cache_read(c, 4 * ROMC_PAGE, &b, 1);          /* evicts page 1 */
    CHECK_EQ_U32(s.fills, 5);
    rom_cache_read(c, 0, &b, 1); rom_cache_read(c, 2 * ROMC_PAGE, &b, 1); rom_cache_read(c, 3 * ROMC_PAGE, &b, 1);
    CHECK_EQ_U32(s.fills, 5);                         /* 0, 2, 3 still resident (a FIFO would have dropped 0) */
    rom_cache_read(c, 1 * ROMC_PAGE, &b, 1);          /* 1 was evicted: refill */
    CHECK_EQ_U32(s.fills, 6);
    CHECK_EQ_U32(s.log[5], 1);
    CHECK_EQ_U32(rom_cache_stats(c).evictions, 2);
    rom_cache_free(c);
}

static void sticky(void)
{
    src_t s = {0, -1, {0}};
    uint8_t b;
    uint32_t i;
    rom_cache *c = rom_cache_new(ROM_SIZE, 4 * ROMC_PAGE, fill, &s);
    CHECK_EQ_U32(rom_cache_set_sticky(c, 0, 1), 0);   /* loads page 0 and pins it */
    CHECK_EQ_U32(rom_cache_set_sticky(c, 1, 1), 0);
    CHECK_EQ_U32(rom_cache_set_sticky(c, 2, 1), 0);
    CHECK_EQ_U32((uint32_t)rom_cache_set_sticky(c, 3, 1), 0xFFFFFFFFu); /* the last slot stays evictable */
    s.fills = 0;
    for (i = 10; i < 60; i++) rom_cache_read(c, i * ROMC_PAGE, &b, 1);
    for (i = 0; i < 3; i++) rom_cache_read(c, i * ROMC_PAGE, &b, 1);
    CHECK_EQ_U32(s.fills, 50);                        /* 50 misses for the churn, none for the sticky pages */
    CHECK_EQ_U32(rom_cache_set_sticky(c, 1, 0), 0);
    for (i = 10; i < 14; i++) rom_cache_read(c, i * ROMC_PAGE, &b, 1);
    rom_cache_read(c, 1 * ROMC_PAGE, &b, 1);
    CHECK_EQ_U32(s.fills, 55);                        /* unpinned page 1 got evicted and reloaded */
    rom_cache_free(c);
}

static void prefetch_and_errors(void)
{
    src_t s = {0, -1, {0}};
    uint8_t buf[64];
    rom_cache *c = rom_cache_new(ROM_SIZE, 8 * ROMC_PAGE, fill, &s);
    rom_cache_set_prefetch(c, next_page, NULL);
    rom_cache_read(c, 5 * ROMC_PAGE + 100, buf, 64);
    CHECK_EQ_U32(s.fills, 2);
    CHECK_EQ_U32(s.log[1], 6);
    CHECK_EQ_U32(rom_cache_stats(c).prefetches, 1);
    CHECK_MEM(buf, flat + 5 * ROMC_PAGE + 100, 64);
    rom_cache_read(c, 6 * ROMC_PAGE, buf, 64);        /* a hit on the prefetched page; no hook call for hits */
    CHECK_EQ_U32(s.fills, 2);
    CHECK_MEM(buf, flat + 6 * ROMC_PAGE, 64);
    /* end of the ROM: prefetch past the last page is dropped, bytes beyond the end read 0xFF */
    rom_cache_read(c, ROM_SIZE - 32, buf, 64);
    CHECK_MEM(buf, flat + ROM_SIZE - 32, 32);
    CHECK(buf[32] == 0xFF && buf[63] == 0xFF);
    rom_cache_read(c, ROM_SIZE + 1000, buf, 64);
    CHECK(buf[0] == 0xFF && buf[63] == 0xFF);
    CHECK(rom_cache_page(c, 193) == NULL);
    /* a failing fill reads 0xFF and is not cached: retried next time */
    s.fail_page = 40; s.fills = 0;
    memset(buf, 0, 64);
    rom_cache_read(c, 40 * ROMC_PAGE, buf, 64);
    CHECK(buf[0] == 0xFF && buf[63] == 0xFF);
    rom_cache_read(c, 40 * ROMC_PAGE, buf, 64);
    CHECK_EQ_U32(rom_cache_stats(c).fill_errors, 2);
    s.fail_page = -1;
    rom_cache_read(c, 40 * ROMC_PAGE, buf, 64);
    CHECK_MEM(buf, flat + 40 * ROMC_PAGE, 64);
    rom_cache_free(c);
    /* a cache bigger than the ROM holds exactly the ROM; a 1-page request is raised to 2 */
    c = rom_cache_new(3 * ROMC_PAGE, 64u << 20, fill, &s);
    CHECK_EQ_U32(rom_cache_pages(c), 3);
    rom_cache_free(c);
    c = rom_cache_new(ROM_SIZE, 1, fill, &s);
    CHECK_EQ_U32(rom_cache_pages(c), 2);
    rom_cache_free(c);
}

/* fe/polish1: rom_cache_shrink after reads (pages dropped, reads right after it, the LRU at its new size), to a size that
 * is not a whole MB, below 2 pages (2 stay), above what is there (no growth) */
static void shrink(void)
{
    src_t s = {0, -1, {0}};
    uint8_t buf[512];
    uint32_t i, bad = 0;
    rom_cache *c = rom_cache_new(ROM_SIZE, 4u << 20, fill, &s);
    CHECK(c && rom_cache_pages(c) == 128);
    if (!c) return;
    for (i = 0; i < 128; i++) rom_cache_read(c, i * ROMC_PAGE, buf, 16);
    CHECK_EQ_U32(s.fills, 128);
    CHECK_EQ_U32(rom_cache_shrink(c, 9u << 20), 128);            /* never grows */
    CHECK_EQ_U32(rom_cache_shrink(c, (2560u << 10) + 1000), 80);  /* 2.5 MB: 2 whole blocks and 16 pages */
    s.fills = 0;
    rom_cache_read(c, 5 * ROMC_PAGE, buf, 16);                    /* dropped: read again */
    CHECK_EQ_U32(s.fills, 1);
    for (i = 0; i < 20000; i++) {
        uint32_t off = rnd() % (ROM_SIZE - 512);
        if (rom_cache_read(c, off, buf, 512) != 512 || memcmp(buf, flat + off, 512)) bad++;
    }
    CHECK_EQ_U32(bad, 0);
    /* 80 slots in use at most: 80 distinct pages, then the 81st evicts */
    s.fills = 0;
    for (i = 100; i < 180; i++) rom_cache_read(c, i * ROMC_PAGE, buf, 16);
    for (i = 100; i < 180; i++) rom_cache_read(c, i * ROMC_PAGE, buf, 16);
    CHECK(s.fills <= 80);
    uint32_t f = s.fills;
    rom_cache_read(c, 10 * ROMC_PAGE, buf, 16);
    rom_cache_read(c, 100 * ROMC_PAGE, buf, 16);                  /* the LRU one went */
    CHECK_EQ_U32(s.fills, f + 2);
    CHECK_EQ_U32(rom_cache_shrink(c, 1000), 2);
    for (i = 0; i < 2000; i++) {
        uint32_t off = rnd() % (ROM_SIZE - 512);
        if (rom_cache_read(c, off, buf, 512) != 512 || memcmp(buf, flat + off, 512)) bad++;
    }
    CHECK_EQ_U32(bad, 0);
    rom_cache_free(c);
}

void suite_run(void)
{
    uint32_t i, m2, m4, m16;
    flat = malloc(ROM_SIZE);
    for (i = 0; i < ROM_SIZE; i++) flat[i] = (uint8_t)(rnd() >> 24);
    random_reads(2, &m2);
    random_reads(4, &m4);
    random_reads(16, &m16);
    CHECK(m2 > m4 && m4 > m16);
    CHECK_EQ_U32(m16, 193);                            /* the 16 MB cache holds the whole 6 MB ROM: one miss per page */
    lru_order();
    sticky();
    prefetch_and_errors();
    shrink();
    free(flat);
}
