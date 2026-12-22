/* heap_probe: the memory check's figure (heapneed.c) is at least the open's real heap and at most 1.5 MB more, on
 * arm-qemu with the arena's high-water (noods_heap_highwater), for app.c's own open: romsrc_open (4 MB ROM cache) ->
 * nds_core_open (ROM streaming, sound) -> 120 frames. Two homebrew ROMs; review-fe3 F1 (the old check asked for 13.3 MB
 * against ~21 MB used). */
#include <stdio.h>
#include <string.h>
#include "check.h"
#include "fe_api.h"
#include "devices.h"
#include "heapneed.h"
#include "romsrc.h"
#include "../video/r3d/r3df.h"
#include "../core/jit/jit_config.h"   /* JIT_ARENA_EXTRA (M7: the arenas' first pages in one megabyte) */
#include "../core/sram/sram.h"        /* M7: nds_sram, sram_open_heap_bytes, the mover's state */

int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }
/* romsrc.c's platform.h calls (its USB drive part's log and timing: none here) */
void platform_log(const char *fmt, ...) { (void) fmt; }
uint32_t platform_ticks(void) { return 0; }
int platform_remove(const char *p) { return remove(p); }   /* (usbfile.c's; platform_common.c is not linked here) */

static void one(const char *rom, int jit, int sram)
{
    nds_sram = sram;   /* (M7: Off, On or On 2 for this process's one open: the mover's copies counted in the figure) */
    uint32_t before = noods_heap_highwater();
    CHECK(romsrc_open(rom, 4096) == 0);
    heap_need h;
    /* the calculator's open (app.c run_game_body): ROM streaming, sound, the fast 3D rasteriser (FE_API 3).
 */
    heap_need_compute(&h, romsrc_cache_bytes(), 0, 1, jit);
    heap_need_add_geom(&h);   /* geom2: the geometry skip is on (app.c), its recordings taken at the first skipped frame */
    heap_need_add_dl(&h);     /* the display-list cache, taken at the first display list */
    nds_options_t opt = { FE_API_VERSION, NDS_OPT_ROM_STREAM | NDS_OPT_AUDIO | NDS_OPT_R3D_FAST | (jit ? NDS_OPT_JIT : 0), 0, 4096 };
    CHECK(nds_core_open(&opt) == 0);
    nds_core_set_render(0);          /* (nothing drawn: every 3D frame skipped from the first, no replay) */
    nds_core_set_render_ahead(0);
    CHECK_EQ_U32(nds_core_run(120), 120);
    noods_geom_stats_t g;
    noods_geom_stats(&g);
    CHECK_EQ_U32(h.geom, nds_geom_skip_heap_bytes());
    CHECK_EQ_U32(g.record_fail, 0);
    CHECK(h.dl > 400u * 1024 && h.dl == nds_dl_cache_heap_bytes());
    if (strstr(rom, "delve")) CHECK(g.skipped_swaps > 0);   /* (delve draws 3D from its first frames: the 456 KB were taken;
                                                              * traffic_escape's 3D starts later) */
    nds_core_set_render_ahead(NDS_RENDER_AHEAD_OFF);
    nds_core_set_render(1);
    if (jit) {   /* FE_API 4: the tile ON's open; the figure counts the JIT's tables and both arenas */
        nds_jit_info_t ji;
        CHECK(nds_jit_info(&ji) == 0 && ji.on && ji.blocks[0] > 0 && ji.blocks[1] > 0);
        CHECK_EQ_U32(h.jit, nds_jit_heap_bytes());
        CHECK(h.jit_largest == ji.arena_bytes[0] + JIT_ARENA_EXTRA && h.jit_second == ji.arena_bytes[1] + JIT_ARENA_EXTRA);
        /* fe/polish1: with the JIT the ARM9's block cache is smaller (interp_glue.cpp blk_maxrecs_jit9), so the open's rest
         * and a 4 MB cache fit in what a CX II had free (run3: 22,784 KB beside a 1 MB cache = 23,808 KB)
         * with 512 KB to spare (master 863c637: 20,436 KB + 4,096 = 24,532 KB, the cache cut to 1 MB) */
        CHECK_EQ_U32(h.blk, blk_heap_bytes_for(1));
        CHECK(h.rest - h.dl + 4096u * 1024 <= (23808u - 512u) * 1024);
        /* with the display-list cache's room kept too: the 4 MB still fit in the 23,808 KB, and 3.5 MB with the 512 KB
         * to spare */
        CHECK(h.rest + 4096u * 1024 <= 23808u * 1024);
        CHECK(h.rest + 3584u * 1024 <= (23808u - 512u) * 1024);
    }
    /* review-sram1 (fourth pass): the mover's copies at this open, the hot stretch made here too (the first open of the
     * process): On 7 + 2 pages and the table page, On 2 16 + 19 pages and both table pages */
    CHECK_EQ_U32(h.sram, sram == 0 ? 0u : sram == 1 ? (7u + 1u + 2u) * 4096u : (16u + 1u + 19u + 1u) * 4096u);
    if (sram) CHECK(sram_arena_on() && sram_level() == (sram == 2 ? 2 : 1));
    uint32_t hw = noods_heap_highwater() - before;
    /* the open is the calculator's: fast 3D with its arena, and the figure counts that arena */
    CHECK(nds_r3d_mode == R3D_MODE_FAST && r3df_ready());
    CHECK_EQ_U32(h.r3d, R3DF_ARENA_DEFAULT);
    printf("  %s%s%s: high-water %u (core %u extra %u blk %u jit %u r3d %u geom %u sram %u cache %u): figure %u, %+d\n", rom,
           jit ? " (JIT)" : "", sram == 2 ? " On 2" : sram ? " On" : "", hw, h.core, h.core_extra, h.blk, h.jit, h.r3d, h.geom,
           h.sram, h.cache, h.total, (int) (h.total - hw));
    CHECK(h.total >= hw);
    CHECK(h.total - hw <= 1536u * 1024);
    nds_core_close();
    romsrc_close();
    if (sram) sram_quit();
    nds_sram = 0;
}

/* one open per process (newlib's malloc reuses what a close freed: a second open's high-water says nothing):
 * delve here, traffic_escape as the probe run "te" and with NDS_OPT_JIT as "tj" (heap_probe.mk) */
void suite_run(void) { one(NDSPIRE_TESTROMS_DIR "delve.nds", 0, 0); }
int suite_probe(int argc, char **argv)
{
    if (argc < 2) return -1;
    /* (te, tj: Off; tj1, tj2: the JIT with ON-CHIP MEMORY On and On 2) */
    if (argv[1][0] == 't') one(NDSPIRE_TESTROMS_DIR "traffic_escape.nds", argv[1][1] == 'j',
                               argv[1][1] == 'j' && argv[1][2] ? argv[1][2] - '0' : 0);
    else if (argv[1][0] == '/') one(argv[1], argc > 2 && argv[2][0] == 'j', 0);   /* (by hand: any ROM, e.g. the bench games, read in place) */
    else return -1;
    return check_finish();
}
