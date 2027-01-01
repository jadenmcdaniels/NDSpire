/* Written for NDSpire (#115) from src/core/jit/jit_tpl.h and src/fe/fe_api.h.
 * jit_tpl_games (make test-games): verifies hashed NitroSDK templates (src/core/jit/jit_tpl_arm.S, jit_tpl.c) on
 * real commercial games (mkds, nsmb, platinum) under arm-qemu JIT:
 *   1. sdkleaf=JSDK_ALL vs sdkleaf=0 produces bit-for-bit identical frame hashes across all frames;
 *   2. Hashed templates actually match and emit in live ARM9 RAM (tracked via jit_tpl_test_on_emit);
 *   3. sdkleaf=0 emits zero templates. */
#include <stdio.h>
#include <string.h>
#include "check.h"
#include "fe_api.h"
#include "rom_flat.h"
#include "cpu_select.h"
#include "jit.h"
#include "jit_tpl.h"

#define NTPL 17
static const char *const tpl_names[NTPL] = {
    "cpsr_dis", "cpsr_res", "gxsend", "copy16", "getirq",
    "ie_set_a", "if_ack_a", "ie_or_a", "ie_andn_a",
    "ie_set_b", "if_ack_b", "ie_or_b", "irqend_a",
    "ie_andn_b", "irq_a", "dma_a", "setirq",
};

static uint32_t g_hits[NTPL];
static uint32_t g_all_hash, g_last_top, g_last_bot;
extern int nds_gx_fast;

void jit_tpl_test_on_emit(int idx)
{
    if (idx >= 0 && idx < NTPL) g_hits[idx]++;
}

static uint32_t fnv32(const uint32_t *p, size_t n, uint32_t h)
{
    for (size_t i = 0; i < n; i++) {
        uint32_t v = p[i];
        h = (h ^ (v & 0xFFu)) * 16777619u;
        h = (h ^ ((v >> 8) & 0xFFu)) * 16777619u;
        h = (h ^ ((v >> 16) & 0xFFu)) * 16777619u;
        h = (h ^ ((v >> 24) & 0xFFu)) * 16777619u;
    }
    return h;
}

int fe_vblank(const nds_frame_t *f)
{
    for (int s = 0; s < 2; s++) {
        if (!f->fb[s]) continue;
        uint32_t h = fnv32(f->fb[s], (size_t) NDS_SCREEN_W * NDS_SCREEN_H, 2166136261u);
        if (s) g_last_bot = h; else g_last_top = h;
        g_all_hash = (g_all_hash ^ h) * 16777619u;
    }
    /* Tap A every 60 frames after frame 180 to advance title/boot screens into gameplay/menus */
    uint32_t n = f->frame_no + 1u;
    nds_core_set_keys(n >= 180u && (n % 60u) < 5u ? NDS_KEY_A : 0u);
    nds_core_touch(0, 0, 0);
    return 0;
}

typedef struct {
    uint32_t all, top, bot, done;
    uint32_t hits[NTPL];
} run_res_t;

static int run_game(const char *path, uint32_t frames, int sdk_mask, run_res_t *out)
{
    memset(out, 0, sizeof *out);
    memset(g_hits, 0, sizeof g_hits);
    g_all_hash = 2166136261u;
    g_last_top = g_last_bot = 0;

    if (rom_flat_open(path) != 0) return -1;
    int keep_sdk = nds_jit_sdk, keep_gx = nds_gx_fast;
    nds_cpu_block = 1;
    nds_cpu_slices = 1;
    nds_cpu_jit = 1;
    nds_jit_link = 1;
    nds_jit_lookaside = 1;
    nds_jit_max_recs = 0;
    nds_jit_sdk = sdk_mask;
    nds_gx_fast = 2;

    nds_options_t opt = { FE_API_VERSION, NDS_OPT_ROM_STREAM, 2048, 0 };
    if (nds_core_open(&opt) != 0) {
        nds_jit_sdk = keep_sdk; nds_gx_fast = keep_gx;
        rom_flat_close();
        return -1;
    }
    nds_core_set_keys(0);
    nds_core_touch(0, 0, 0);
    out->done = nds_core_run(frames);
    out->all = g_all_hash;
    out->top = g_last_top;
    out->bot = g_last_bot;
    memcpy(out->hits, g_hits, sizeof g_hits);
    nds_core_close();
    nds_jit_sdk = keep_sdk;
    nds_gx_fast = keep_gx;
    rom_flat_close();
    return 0;
}

void suite_run(void)
{
    static const struct { const char *name, *rom; uint32_t frames, min_matched; } games[] = {
        { "mkds",     NDSPIRE_GAMES_DIR "mkds.nds",     400, 6 },
        { "nsmb",     NDSPIRE_GAMES_DIR "nsmb.nds",     400, 7 },
        { "platinum", NDSPIRE_GAMES_DIR "platinum.nds", 1000, 12 },
    };
    uint32_t union_mask = 0;
    for (unsigned g = 0; g < sizeof games / sizeof games[0]; g++) {
        run_res_t on, off;
        CHECK(run_game(games[g].rom, games[g].frames, JSDK_ALL, &on) == 0);
        CHECK(run_game(games[g].rom, games[g].frames, 0, &off) == 0);
        CHECK_EQ_U32(on.done, games[g].frames);
        CHECK_EQ_U32(off.done, games[g].frames);
        CHECK_EQ_U32(on.all, off.all);
        CHECK_EQ_U32(on.top, off.top);
        CHECK_EQ_U32(on.bot, off.bot);

        uint32_t matched = 0, total_hits = 0, off_hits = 0;
        for (int i = 0; i < NTPL; i++) {
            if (on.hits[i]) { matched++; total_hits += on.hits[i]; union_mask |= 1u << i; }
            off_hits += off.hits[i];
        }
        CHECK_EQ_U32(off_hits, 0);
        CHECK(matched >= games[g].min_matched);
        printf("  %-10s %u frames: hash %08x (top %08x bot %08x), %u/%u templates matched (%u emits):",
               games[g].name, games[g].frames, on.all, on.top, on.bot, matched, NTPL, total_hits);
        for (int i = 0; i < NTPL; i++)
            if (on.hits[i]) printf(" %s=%u", tpl_names[i], on.hits[i]);
        printf("\n");
    }
    uint32_t union_cnt = 0;
    for (int i = 0; i < NTPL; i++) if ((union_mask >> i) & 1u) union_cnt++;
    printf("  union across 3 games: %u/%u templates matched", union_cnt, NTPL);
    if (union_cnt < NTPL) {
        printf(" (unseen in boot window:");
        for (int i = 0; i < NTPL; i++) if (!((union_mask >> i) & 1u)) printf(" %s", tpl_names[i]);
        printf(")");
    }
    printf("\n");
    CHECK_EQ_U32(union_cnt, NTPL);
}
