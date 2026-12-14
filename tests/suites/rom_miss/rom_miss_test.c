/* The ROM-miss model (tools/speed/rom_miss.c): 32 KB pages, LRU. */
#include "check.h"
uint32_t rom_miss_touch(uint32_t off, uint32_t len);
void rom_miss_config(uint32_t kb);
uint64_t rom_miss_total(void);

void suite_run(void)
{
    rom_miss_config(0);
    CHECK_EQ_U32(rom_miss_touch(0, 100), 0);            /* no cache modelled: nothing counted */
    rom_miss_config(96);                                /* 3 pages */
    CHECK_EQ_U32(rom_miss_touch(0, 100), 1);            /* first touch of page 0 */
    CHECK_EQ_U32(rom_miss_touch(32767, 2), 1);          /* pages 0 and 1: page 1 is new */
    CHECK_EQ_U32(rom_miss_touch(0, 65536), 0);          /* both cached */
    CHECK_EQ_U32(rom_miss_touch(65536, 1), 1);          /* page 2 fills the cache */
    CHECK_EQ_U32(rom_miss_touch(98304, 1), 1);          /* page 3 evicts the least recently used (page 0) */
    CHECK_EQ_U32(rom_miss_touch(32768, 1), 0);          /* page 1 was touched after page 0 in the 65536-byte read: kept */
    CHECK_EQ_U32(rom_miss_touch(0, 1), 1);              /* page 0 was the victim */
    CHECK_EQ_U32(rom_miss_touch(0, 3u * 32768u), 1);    /* cache holds 3,1,0: only page 2 misses (evicts 3) */
    CHECK(rom_miss_total() == 6);
    rom_miss_config(8192);                              /* 256 pages: a 1 MB sweep twice misses 32 once */
    CHECK_EQ_U32(rom_miss_touch(0, 1u << 20), 32);
    CHECK_EQ_U32(rom_miss_touch(0, 1u << 20), 0);
}
