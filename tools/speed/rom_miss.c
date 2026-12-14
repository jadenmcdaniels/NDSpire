/* ROM-miss counter for the fe_api runner (WI-3): models the page cache WI-5 will build (32 KB pages, LRU, SIZE KB
 * of them) behind rom_read() and counts the misses; each one costs 9.5 ms on the calculator (FINDINGS.md).
 * Link it into the runner with -Wl,--wrap=rom_read and -DROM_CACHE_KB=2048 (or 8192; the PC build also reads the
 * environment variable ROM_CACHE_KB): at exit it prints
 *   rom_misses PAGES cache_kb KB reads N ms 9.5*PAGES
 * ROM_CACHE_KB unset or 0: no model, nothing printed. The count includes the first touch of every page. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROM_PAGE 32768u

#ifndef ROM_CACHE_KB
#define ROM_CACHE_KB 0     /* compile with -DROM_CACHE_KB=2048: qemu-arm semihosting has no environment */
#endif
static uint32_t cache_pages;
static uint32_t *tag;           /* page number, ~0 = empty */
static uint64_t *stamp;
static uint64_t tick, misses, reads;

void rom_miss_config(uint32_t kb)
{
    free(tag);
    free(stamp);
    cache_pages = kb * 1024u / ROM_PAGE;
    tag = malloc(cache_pages * sizeof *tag + 1);
    stamp = calloc(cache_pages + 1, sizeof *stamp);
    memset(tag, 0xFF, cache_pages * sizeof *tag);
    tick = misses = reads = 0;
}

/* A read of LEN bytes at OFF: returns the number of pages that missed */
uint32_t rom_miss_touch(uint32_t off, uint32_t len)
{
    uint32_t missed = 0;
    if (!cache_pages || !len)
        return 0;
    reads++;
    for (uint32_t p = off / ROM_PAGE; p <= (off + len - 1) / ROM_PAGE; p++) {
        uint32_t victim = 0;
        int hit = 0;
        for (uint32_t i = 0; i < cache_pages; i++) {
            if (tag[i] == p) { stamp[i] = ++tick; hit = 1; break; }
            if (stamp[i] < stamp[victim]) victim = i;
        }
        if (!hit) {
            tag[victim] = p;
            stamp[victim] = ++tick;
            misses++;
            missed++;
        }
    }
    return missed;
}

uint64_t rom_miss_total(void) { return misses; }

#ifndef ROM_MISS_NO_WRAP
int32_t __real_rom_read(uint32_t off, void *dst, uint32_t len);
int32_t __wrap_rom_read(uint32_t off, void *dst, uint32_t len)
{
    static int init;
    if (!init) {
        const char *e = getenv("ROM_CACHE_KB");
        rom_miss_config(e ? (uint32_t) atoi(e) : ROM_CACHE_KB);
        init = 1;
    }
    rom_miss_touch(off, len);
    return __real_rom_read(off, dst, len);
}

__attribute__((destructor)) static void rom_miss_report(void)
{
    if (cache_pages)
        printf("rom_misses %llu cache_kb %u reads %llu ms %.1f\n", (unsigned long long) misses,
               cache_pages * ROM_PAGE / 1024u, (unsigned long long) reads, misses * 9.5);
}
#endif
