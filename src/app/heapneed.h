/* What a game's open takes from the heap, and the check that it is there before the open (review-fe3 F1). The figure
 * is computed, not a constant: sizeof(Core) (noods_sizeof_core), the core's own allocations after construction
 * (CORE_EXTRA, measured), the block interpreter's caches (blk_heap_bytes when the core exports it, else
 * BLK_BYTES_FALLBACK, measured; 0 with CPU=noods), the save (the gamedb's size) and the ROM cache romsrc actually took
 * (it is allocated first, so the check is about the rest). tests/suites/heap_probe keeps the figure honest against the
 * arena's high-water on arm-qemu (>= it, within 1.5 MB). */
#ifndef APP_HEAPNEED_H
#define APP_HEAPNEED_H
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t core, core_extra, blk, blk_largest, save, cache;
    uint32_t jit, jit_largest, jit_second;   /* the JIT's tables and arenas (FE_API 4 NDS_OPT_JIT: nds_jit_heap_bytes); its ARM9
                                              * and ARM7 arenas, each probed as one block */
    uint32_t r3d;     /* the fast 3D rasteriser's texture arena (FE_API 3 NDS_OPT_R3D_FAST: r3df_open at the open) */
    uint32_t drive;   /* the USB drive's driver during the game (heap_need_add_drive; 0 without one) */
    uint32_t geom;    /* geom2: the geometry skip's recordings, taken at the first skipped frame (heap_need_add_geom) */
    uint32_t dl;      /* the 3D engine's display-list cache, one block at the first display list (heap_need_add_dl) */
    uint32_t sram;    /* M7: the on-chip SRAM mover's copies at the open, for the setting in force (sram.c sram_open_heap_bytes) */
    uint32_t rest;    /* what the open still needs: everything but the cache */
    uint32_t total;   /* the open's whole heap: rest + cache */
} heap_need;

/* r3d_fast: the open passes NDS_OPT_R3D_FAST (its arena is then taken at the open); jit: it passes NDS_OPT_JIT. */
void heap_need_compute(heap_need *h, uint32_t cache_bytes, uint32_t save_bytes, int r3d_fast, int jit);
/* Branch fe/usbdrive: what the drive's driver may still take while the game runs, added to rest and total. game_on_drive:
 * the game's drive is open (its read cache and transfer memory are taken already: the probe sees them gone), so its
 * writes' memory: the library's 64 KB write buffer (usbms.h), the copy's 32 KB piece (usbfile.c) and two file handles
 * (msfs_file_t with its sector buffer and extent map: 16 KB); else open_room: what opening a drive takes (gpSP ms17's 389 KB,
 * nspire_drive_open_room; 0 when no driver runs or one is open), as the player may open the drive from the game's menu. */
#define HEAP_DRIVE_WRITES (64u * 1024u + 32u * 1024u + 16u * 1024u)
void heap_need_add_drive(heap_need *h, int game_on_drive, uint32_t open_room);
/* geom2: the geometry skip's heap (fe_api.h nds_core_geom_skip_heap_bytes, 456 KB; 0 in a core without it), added to rest
 * and total. The frontend probes with it first and, when that fails, without it and the skip off (FE_API 6). */
void heap_need_add_geom(heap_need *h);
/* the display-list cache (fe_api.h nds_core_dl_cache_heap_bytes, 443 KB; 0 in a core without it), the same way */
void heap_need_add_dl(heap_need *h);
/* 1 when the rest is there now: the Core's one block, the interpreter's largest one and the JIT's ARM9 arena held together with the
 * remainder in 1 MB pieces (as the core allocates), all freed again. limit_kb != 0 (PC tests): the heap's size
 * instead of malloc. */
int heap_probe(const heap_need *h, uint32_t limit_kb);
extern size_t heap_probe_refuse;   /* PC tests: a probe allocation of exactly this many bytes fails */
/* fe/polish1: the free heap in 256 KB pieces (all freed again at once), at most limit_kb (never the whole heap when
 * there is more: the OS's USB callbacks may allocate meanwhile). heap_model_kb != 0 (PC tests, --free-kb): the heap
 * after the program is that many KB, shared by the ROM cache and the open; the figure is then that minus the cache
 * romsrc holds, and heap_model_limit_kb() what heap_probe's limit_kb is for it. */
extern uint32_t heap_model_kb;
uint32_t heap_free_kb(uint32_t limit_kb);
/* the same in pieces of piece_kb (a power of two, 16..256; smaller pieces count the heap's smaller holes too) */
uint32_t heap_free_kb_in(uint32_t limit_kb, uint32_t piece_kb);
uint32_t heap_model_limit_kb(void);
#endif
