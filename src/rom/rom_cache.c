#include "rom_cache.h"
#include <stdlib.h>
#include <string.h>
#include "../prof/prof.h"   /* fe/prof1: the cart and ROM file buckets */

#define NONE 0xFFFFu /* slot / page index sentinel */

typedef struct { uint16_t prev, next; uint32_t page; uint8_t sticky; } slot_t; /* page 0xFFFFFFFF = free */

struct rom_cache {
    uint32_t rom_size, npages, nslots;
    romc_fill_fn fill; void *ctx;
    romc_prefetch_fn pf; void *pf_ctx;
    uint8_t **blocks; uint32_t nblocks;
    uint16_t *map;     /* page -> slot or NONE */
    slot_t *slots;
    uint16_t mru, lru; /* list ends; free slots sit at the LRU end with page == FREE */
    romc_stats st;
};
#define FREE 0xFFFFFFFFu

static uint8_t *slot_mem(const rom_cache *c, uint32_t s) { return c->blocks[s >> 5] + ((s & 31) << ROMC_PAGE_SHIFT); }

static void unlink_slot(rom_cache *c, uint16_t s)
{
    slot_t *e = &c->slots[s];
    if (e->prev != NONE) c->slots[e->prev].next = e->next; else c->mru = e->next;
    if (e->next != NONE) c->slots[e->next].prev = e->prev; else c->lru = e->prev;
}
static void push_mru(rom_cache *c, uint16_t s)
{
    slot_t *e = &c->slots[s];
    e->prev = NONE; e->next = c->mru;
    if (c->mru != NONE) c->slots[c->mru].prev = s; else c->lru = s;
    c->mru = s;
}

rom_cache *rom_cache_new(uint32_t rom_size, uint32_t cache_bytes, romc_fill_fn fill, void *ctx)
{
    rom_cache *c = calloc(1, sizeof *c);
    uint32_t want, i, left;
    if (!c) return NULL;
    c->rom_size = rom_size; c->fill = fill; c->ctx = ctx;
    c->npages = (rom_size + ROMC_PAGE - 1) >> ROMC_PAGE_SHIFT;
    if (c->npages > 0xFFFE) goto fail; /* 2 GB */
    want = cache_bytes >> ROMC_PAGE_SHIFT;
    if (want < 2) want = 2;
    if (want > c->npages) want = c->npages;
    if (!want) goto fail;
    c->blocks = calloc((want + 31) / 32, sizeof *c->blocks);
    c->map = malloc(c->npages * sizeof *c->map);
    if (!c->blocks || !c->map) goto fail;
    for (left = want; left; ) { /* whole 1 MB blocks, the last one only as big as needed */
        uint32_t n = left < 32 ? left : 32;
        uint8_t *b = malloc(n << ROMC_PAGE_SHIFT);
        if (!b) break;
        c->blocks[c->nblocks++] = b; c->nslots += n; left -= n;
        if (n < 32) break;
    }
    if (c->nslots < 2 && c->nslots < c->npages) goto fail;
    c->slots = malloc(c->nslots * sizeof *c->slots);
    if (!c->slots) goto fail;
    memset(c->map, 0xFF, c->npages * sizeof *c->map);
    c->mru = c->lru = NONE;
    for (i = c->nslots; i--; ) { c->slots[i].page = FREE; c->slots[i].sticky = 0; push_mru(c, (uint16_t)i); }
    return c;
fail:
    rom_cache_free(c);
    return NULL;
}

void rom_cache_free(rom_cache *c)
{
    uint32_t i;
    if (!c) return;
    for (i = 0; c->blocks && i < c->nblocks; i++) free(c->blocks[i]);
    free(c->blocks); free(c->map); free(c->slots); free(c);
}

/* Picks the least recently used non-sticky slot, drops its page. NONE if all are sticky. */
static uint16_t take_slot(rom_cache *c)
{
    uint16_t s = c->lru;
    while (s != NONE && c->slots[s].sticky) s = c->slots[s].prev;
    if (s == NONE) return NONE;
    if (c->slots[s].page != FREE) { c->map[c->slots[s].page] = NONE; c->st.evictions++; }
    c->slots[s].page = FREE;
    return s;
}

static uint16_t load(rom_cache *c, uint32_t page)
{
    uint16_t s = take_slot(c);
    if (s == NONE) return NONE;
    int pb = prof_switch(PB_ROMFILE);
    prof_count(PC_ROM_MISS, 1);
    prof_count(PC_ROM_KB, ROMC_PAGE >> 10);
    int bad = c->fill(c->ctx, page, slot_mem(c, s));
    prof_switch(pb);
    if (bad) {
        c->st.fill_errors++; /* a failed page is not cached: the slot stays free */
        return NONE;
    }
    c->slots[s].page = page; c->map[page] = s;
    unlink_slot(c, s); push_mru(c, s);
    return s;
}

const uint8_t *rom_cache_page(rom_cache *c, uint32_t page)
{
    uint16_t s;
    if (page >= c->npages) return NULL;
    s = c->map[page];
    if (s != NONE) {
        c->st.hits++;
        if (c->mru != s) { unlink_slot(c, s); push_mru(c, s); }
        return slot_mem(c, s);
    }
    c->st.misses++;
    s = load(c, page);
    if (s == NONE) return NULL;
    if (c->pf) {
        int32_t q = c->pf(c->pf_ctx, page);
        if (q >= 0 && (uint32_t)q < c->npages && c->map[q] == NONE) {
            uint16_t t = load(c, (uint32_t)q);
            if (t != NONE) { /* keep the demanded page most recent */
                c->st.prefetches++;
                if (c->map[page] == NONE) { /* the prefetch evicted it: all other slots are sticky */
                    return NULL;
                }
                unlink_slot(c, s); push_mru(c, s);
            }
        }
    }
    return slot_mem(c, c->map[page]);
}

int rom_cache_set_sticky(rom_cache *c, uint32_t page, int on)
{
    uint16_t s;
    if (page >= c->npages) return -1;
    s = c->map[page];
    if (s == NONE) {
        if (!on) return 0;
        if (!rom_cache_page(c, page)) return -1;
        s = c->map[page];
    }
    if (on) {
        uint32_t n = 0, i;
        for (i = 0; i < c->nslots; i++) n += c->slots[i].sticky;
        if (!c->slots[s].sticky && n + 1 >= c->nslots) return -1; /* keep one slot evictable */
    }
    c->slots[s].sticky = on != 0;
    return 0;
}

void rom_cache_set_prefetch(rom_cache *c, romc_prefetch_fn fn, void *ctx) { c->pf = fn; c->pf_ctx = ctx; }

int32_t rom_cache_read(rom_cache *c, uint32_t off, void *dst, uint32_t len)
{
    PROF_SCOPE(PB_CART);
    prof_count(PC_ROM_READS, 1);
    uint8_t *d = dst;
    uint32_t n = len;
    while (n) {
        uint32_t page = off >> ROMC_PAGE_SHIFT, po = off & (ROMC_PAGE - 1), k;
        const uint8_t *p;
        if (off >= c->rom_size) { memset(d, 0xFF, n); break; }
        p = rom_cache_page(c, page);
        k = ROMC_PAGE - po;
        if (k > n) k = n;
        if (off + k > c->rom_size) k = c->rom_size - off;
        if (p) memcpy(d, p + po, k); else memset(d, 0xFF, k);
        d += k; off += k; n -= k;
    }
    return (int32_t)len;
}

uint32_t rom_cache_pages(const rom_cache *c) { return c->nslots; }
int rom_cache_has(const rom_cache *c, uint32_t page) { return page < c->npages && c->map[page] != NONE; }

uint32_t rom_cache_shrink(rom_cache *c, uint32_t cache_bytes)
{
    uint32_t want = cache_bytes >> ROMC_PAGE_SHIFT, i;
    if (want < 2) want = 2;
    if (want >= c->nslots) want = c->nslots;
    /* the blocks past want, then the last one cut to its pages (a fresh malloc, so its memory really goes back) */
    uint32_t keep_blocks = (want + 31) / 32, last = want - (keep_blocks - 1) * 32;
    while (c->nblocks > keep_blocks) free(c->blocks[--c->nblocks]);
    uint32_t have_last = c->nslots - (c->nblocks - 1) * 32;
    if (have_last > 32) have_last = 32;
    if (last < have_last) {
        uint8_t *b = realloc(c->blocks[c->nblocks - 1], last << ROMC_PAGE_SHIFT);   /* (a failure keeps it whole) */
        if (b) c->blocks[c->nblocks - 1] = b;
        else want = (c->nblocks - 1) * 32 + have_last;
    }
    c->nslots = want;
    memset(c->map, 0xFF, c->npages * sizeof *c->map);
    c->mru = c->lru = NONE;
    for (i = c->nslots; i--; ) { c->slots[i].page = FREE; c->slots[i].sticky = 0; push_mru(c, (uint16_t)i); }
    return c->nslots;
}
romc_stats rom_cache_stats(const rom_cache *c) { return c->st; }
