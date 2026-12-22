#include <stdlib.h>
#include "heapneed.h"
#include "../video/r3d/r3df.h"   /* R3DF_ARENA_DEFAULT: the fast 3D mode's arena (read only) */
#include "../core/jit/jit_config.h"   /* JIT_ARENA9_KB / JIT_ARENA7_KB: the JIT's arenas (read only) */

/* the arena r3df_open takes at a fast-mode open (the header's constant, so it cannot drift from the core) */
static inline uint32_t r3df_arena_bytes(void) { return R3DF_ARENA_DEFAULT; }

uint32_t noods_sizeof_core(void);
/* the block interpreter's heap (the CPU branch's export, src/noods/devices.h on that branch; weak until merged) and
 * whether it runs (interp_glue.cpp nds_cpu_block, CPU=block builds only) */
uint32_t blk_heap_bytes(void) __attribute__((weak));
extern int nds_cpu_block __attribute__((weak));
/* the JIT (devices.h nds_jit_heap_bytes; FE_API 4 NDS_OPT_JIT): blk_heap_bytes() includes it while nds_cpu_jit is set,
 * which an open with the flag leaves set until the next open without it, so the block figure is taken without it */
uint32_t nds_jit_heap_bytes(void) __attribute__((weak));
/* fe/polish1: the interpreter's caches for an open with the JIT on or off (interp_glue.cpp; the ARM9's is smaller with
 * the JIT on), without the JIT's tables */
uint32_t blk_heap_bytes_for(int jit) __attribute__((weak));
uint32_t nds_geom_skip_heap_bytes(void) __attribute__((weak));   /* geom2 (devices.h) */
uint32_t sram_open_heap_bytes(void) __attribute__((weak));       /* M7 (src/core/sram/sram.h): the mover's copies at the open */
uint32_t nds_dl_cache_heap_bytes(void) __attribute__((weak));     /* the display-list cache (devices.h) */
extern int nds_cpu_jit __attribute__((weak));

/* Measured (tests/suites/heap_probe, arm-qemu, CPU=block, 2026-11-28; again on master ba5e353 with CPU stage 2 and
 * the fast 3D mode: at most 339,140 B over Core + block caches + ROM cache): the core's allocations beyond sizeof(Core)
 * at a game's open and first frames (firmware, the cartridge's buffers, the GPU's and SPU's tables), and the block
 * interpreter's caches (interp_glue.cpp blk_attach: ARM9 16,384 blocks + 98,304 records, ARM7 4,096 + 24,576, the
 * page tables and the context). */
#define CORE_EXTRA          450000u
#define BLK_BYTES_FALLBACK  5700000u
#define BLK_LARGEST         ((98304u + 1u) * 32u)   /* the ARM9's record array (32-byte records, CPU stage 2), its largest calloc */
#define BLK_LARGEST_JIT     ((61440u + 1u) * 32u)   /* the same with the JIT on (fe/polish1, cpu4: interp_glue.cpp blk_maxrecs_jit9) */
/* the JIT's arenas, each one calloc of its size + JIT_ARENA_EXTRA (8 KB, jit_config.h; jit.c jit_attach): one contiguous
 * block each, so the probe asks for them as such (review-jit2-hw finding 4: 1 MB pieces said yes on a heap without a
 * 2 MB run, and the open then failed with -3) */
#define JIT_ARENA9_BYTES    (JIT_ARENA9_KB * 1024u + JIT_ARENA_EXTRA)
#define JIT_ARENA7_BYTES    (JIT_ARENA7_KB * 1024u + JIT_ARENA_EXTRA)
uint32_t romsrc_cache_bytes(void);   /* romsrc.h (the model's heap is shared with the ROM cache) */
uint32_t heap_model_kb;
uint32_t heap_model_limit_kb(void)
{
    uint32_t c = romsrc_cache_bytes() >> 10;
    return !heap_model_kb ? 0 : heap_model_kb > c ? heap_model_kb - c : 1;
}
uint32_t heap_free_kb_in(uint32_t limit_kb, uint32_t piece_kb)
{
    enum { MAXP = 1024 };
    if (heap_model_kb) {
        uint32_t f = heap_model_limit_kb() / piece_kb * piece_kb;
        return f < limit_kb ? f : limit_kb;
    }
    static void *p[MAXP];
    unsigned n = 0, max = limit_kb / piece_kb + 1;
    if (max > MAXP) max = MAXP;
    while (n < max && (p[n] = malloc((size_t) piece_kb << 10))) n++;
    for (unsigned i = n; i-- > 0;) free(p[i]);
    return n * piece_kb;
}
uint32_t heap_free_kb(uint32_t limit_kb) { return heap_free_kb_in(limit_kb, 256); }
size_t heap_probe_refuse;   /* PC tests (--probe-refuse N): a probe allocation of exactly N bytes fails (a heap without such a run) */
static void *probe_alloc(size_t n) { return n == heap_probe_refuse ? NULL : malloc(n); }

void heap_need_compute(heap_need *h, uint32_t cache_bytes, uint32_t save_bytes, int r3d_fast, int jit)
{
    int block = &nds_cpu_block ? nds_cpu_block != 0 : 0;
    uint32_t jit_bytes = block && nds_jit_heap_bytes ? nds_jit_heap_bytes() : 0;
    h->core = noods_sizeof_core();
    h->core_extra = CORE_EXTRA;
    if (!block) h->blk = 0;
    else if (blk_heap_bytes_for) h->blk = blk_heap_bytes_for(jit);
    else {
        h->blk = blk_heap_bytes ? blk_heap_bytes() : BLK_BYTES_FALLBACK;
        if (blk_heap_bytes && &nds_cpu_jit && nds_cpu_jit) h->blk -= jit_bytes;   /* the last open's switch */
    }
    h->blk_largest = !block ? 0 : jit && blk_heap_bytes_for ? BLK_LARGEST_JIT : BLK_LARGEST;
    h->jit = jit ? jit_bytes : 0;
    h->jit_largest = h->jit ? JIT_ARENA9_BYTES : 0;
    h->jit_second = h->jit ? JIT_ARENA7_BYTES : 0;
    h->save = save_bytes;
    h->cache = cache_bytes;
    h->r3d = r3d_fast ? r3df_arena_bytes() : 0;
    h->drive = 0;
    h->geom = 0;
    h->dl = 0;
    /* review-sram1 (fourth pass): the mover's own copies at the open (On 8 KB, On 2 80 KB; with the hot stretch made at
     * this open 32 / 68 KB more), no longer out of CORE_EXTRA's margin */
    h->sram = sram_open_heap_bytes ? sram_open_heap_bytes() : 0;
    h->rest = h->core + h->core_extra + h->blk + h->jit + h->save + h->r3d + h->sram;
    h->total = h->rest + h->cache;
}

void heap_need_add_geom(heap_need *h)
{
    h->geom = nds_geom_skip_heap_bytes ? nds_geom_skip_heap_bytes() : 0;
    h->rest += h->geom;
    h->total += h->geom;
}

void heap_need_add_dl(heap_need *h)
{
    h->dl = nds_dl_cache_heap_bytes ? nds_dl_cache_heap_bytes() : 0;
    h->rest += h->dl;
    h->total += h->dl;
}

void heap_need_add_drive(heap_need *h, int game_on_drive, uint32_t open_room)
{
    h->drive = game_on_drive ? HEAP_DRIVE_WRITES : open_room;
    h->rest += h->drive;
    h->total += h->drive;
}

int heap_probe(const heap_need *h, uint32_t limit_kb)
{
    if (limit_kb) return h->rest <= (uint64_t) limit_kb * 1024;
    enum { PIECES = 32 };
    void *core = probe_alloc(h->core), *big = h->blk_largest ? probe_alloc(h->blk_largest) : NULL, *piece[PIECES];
    void *arena9 = h->jit_largest ? probe_alloc(h->jit_largest) : NULL, *arena7 = h->jit_second ? probe_alloc(h->jit_second) : NULL;
    void *dl = h->dl ? probe_alloc(h->dl) : NULL;
    int ok = core && (!h->blk_largest || big) && (!h->jit_largest || arena9) && (!h->jit_second || arena7) && (!h->dl || dl), n = 0;
    uint32_t left = h->rest - h->core - h->blk_largest - h->jit_largest - h->jit_second - h->dl;
    while (ok && left && n < PIECES) {
        uint32_t s = left < (1u << 20) ? left : (1u << 20);
        if (!(piece[n] = probe_alloc(s))) { ok = 0; break; }
        n++;
        left -= s;
    }
    if (left) ok = 0;
    while (n) free(piece[--n]);
    free(dl);
    free(arena7);
    free(arena9);
    free(big);
    free(core);
    return ok;
}
