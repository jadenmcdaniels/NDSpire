/* ROM page cache: 32 KB pages held in 1 MB blocks, true LRU with sticky pages and a prefetch hook.
 * After gpSP gba_memory.c:2333-2428 (page queue, sticky set, 1 MB blocks), with LRU promotion on a hit. */
#ifndef ROM_CACHE_H
#define ROM_CACHE_H
#include <stdint.h>

#define ROMC_PAGE_SHIFT 15
#define ROMC_PAGE       (1u << ROMC_PAGE_SHIFT)
#define ROMC_BLOCK      0x100000u /* allocation unit: 32 pages */

typedef struct rom_cache rom_cache;
/* Fills one page (ROMC_PAGE bytes; the last is zero padded). Returns 0, or -1 when the page cannot be read. */
typedef int (*romc_fill_fn)(void *ctx, uint32_t page, uint8_t *dst);
/* Called after a demand miss on `page`: returns a page to load next, or -1. The prefetched page does not
 * displace the demanded one in the LRU order. */
typedef int32_t (*romc_prefetch_fn)(void *ctx, uint32_t page);

/* rom_size bytes behind fill(); cache_bytes of page memory (rounded down to whole pages, at least 2 pages,
 * at most the whole ROM). If malloc runs short the cache shrinks to what it got (rom_cache_pages()). */
rom_cache *rom_cache_new(uint32_t rom_size, uint32_t cache_bytes, romc_fill_fn fill, void *ctx);
void rom_cache_free(rom_cache *c);

/* rom_read() shape of fe_api.h: copies len bytes at off; bytes past the end read 0xFF; a failed fill reads
 * 0xFF. Returns len (or the count before the end of the ROM is not distinguished: always len), -1 on bad args. */
int32_t rom_cache_read(rom_cache *c, uint32_t off, void *dst, uint32_t len);
/* The resident page (loading it on a miss), or NULL if it cannot be loaded or every slot is sticky. */
const uint8_t *rom_cache_page(rom_cache *c, uint32_t page);
/* Sticky pages are never evicted. Marking loads the page. Returns 0, or -1 when no slot is free to hold it. */
int rom_cache_set_sticky(rom_cache *c, uint32_t page, int on);
void rom_cache_set_prefetch(rom_cache *c, romc_prefetch_fn fn, void *ctx);

uint32_t rom_cache_pages(const rom_cache *c);   /* slots actually allocated */
int rom_cache_has(const rom_cache *c, uint32_t page);   /* fe/polish1: 1 when the page is resident (no load, no LRU move) */
/* fe/polish1: gives memory back: at most cache_bytes of page memory stay (whole pages, at least 2, never more than
 * now); every page in the cache is dropped (read again on demand) and sticky marks are cleared. The frontend's memory
 * check calls it right after the open, before anything was read through the cache. Returns the slots left. */
uint32_t rom_cache_shrink(rom_cache *c, uint32_t cache_bytes);
typedef struct { uint32_t hits, misses, evictions, prefetches, fill_errors; } romc_stats;
romc_stats rom_cache_stats(const rom_cache *c);
#endif
