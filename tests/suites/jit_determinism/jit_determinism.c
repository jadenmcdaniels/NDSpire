/* jit_determinism (M4, DESIGN 2.1 "Cycles and checks", section 9): what the JIT does to the machine depends only on
 * the guest code and the emulated times, never on its own caches. Per homebrew ROM, against the slice-mode
 * interpreter's run (every frame of both screens and the mixed PCM):
 *   1. the JIT as it ships;                         2. a 64 KB arena (flushes: counted, must be > 0);
 *   3. the lookaside off;                           4. linking off;
 *   5. blocks cut to 3 records;                     6. a 64-block interpreter cache under it (both caches flush);
 *   7. states saved by the JIT run at two frames: byte-identical to the interpreter run's, and a JIT run loaded
 *      from each gives the frames and PCM of an interpreter run loaded from the same state. (Whether those equal the
 *      uninterrupted run's is NooDS's state format, not the JIT: reported, not checked; traffic_escape loaded at
 *      frame 100 differs with the interpreter too, as minecraftds does in slice_det.)
 * ARM (translated code under qemu-arm -cpu arm926) and host (the PC build's JIT: everything but the emitted code). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "fe_api.h"
#include "rom_flat.h"
#include "cpu_select.h"
#include "devices.h"
#include "../jit/jit_int.h"   /* JS_MEM, JM_LD32 (the self-test checks) */
#include "../sram/sram.h"     /* M7: nds_sram, sram_state */
#include "../jit/jit_config.h"   /* JIT_ARENA_EXTRA */

#define ROMS NDSPIRE_TESTROMS_DIR
#define MAXF 700
/* fast-gates: the ARM run's fixture files carry an "arm-" prefix, so the host and ARM targets can run at the same
 * time (SUITE_<name>_SPLIT in the .mk; the host's paths are unchanged) */
#ifdef __arm__
#define TGT "arm-"
#else
#define TGT ""
#endif
static struct { const char *rom; uint32_t frames; const char *keys; } scenes[] = {
    { "rockwrestler.nds", 100, "" },
    { "delve.nds", 420, "200-205:start,300-305:a,400-405:a" },
    { "traffic_escape.nds", 300, "" },
};
extern const uint64_t *jit_totals(void);   /* src/core/jit/jit.c: counters summed at every detach */
enum { JT_BLOCKS, JT_FLUSHES, JT_LINKS, JT_INVALS, JT_INDIRECT_MISS, JT_FALLBACKS, JT_ENTERS, JT_HITS, JT_COUNTS9, JT_COUNTS7,
       JT_FRAME_READS, JT_LENDS = 18, JT_UNLENDS = 19, JT_SDK = 20, JT_SDK_DROPPED = 21, JT_LA2 = 22 };

static uint32_t hashes[MAXF][2], ref[MAXF][2];
static uint32_t audio_h, audio_n, save_at[2];
static const char *save_path[2];
/* zone14: the sound HLE's wish told the JIT every lend_period frames, alternately 1 and 0 (noods_core.cpp
 * nds_core_test_zone_lend: what snd_hle.cpp sndHleZone does when the audible driver engages or hands back); and the
 * on-chip SRAM mover's work seen at every frame: its map / unmap calls so far (sram_map_gen) and which pages of the two
 * arenas' first 64 KB are moved and the physical page the (simulated) tables give each (trace[f]: a hash of all) */
extern void nds_core_test_zone_lend(int want);
/* cpu-stubs P4: the first-level lookaside emptied at every frame's end (src/core/jit/jit.c jit_test_la_drop), so the
 * misses after it meet stub_ind_walk's second level (configs 13 and 14) */
extern void nds_core_test_la_drop(void);
static int la_drop;
static uint32_t lend_period, trace[MAXF], lend_told, gen_base;
static uint32_t fnv(const void *p, size_t n, uint32_t h);
static uint32_t sram_trace(void)
{
    nds_jit_info_t ji;
    uint32_t h = 2166136261u;
    if (sizeof(void *) != 4 || nds_jit_info(&ji) || !ji.on) return 0;
    uint32_t calls = sram_map_gen - gen_base;   /* (since this run's open) */
    h = fnv(&calls, 4, h);
    for (int c = 0; c < 2; c++)
        for (uint32_t p = 0; p < 16; p++) {
            uint32_t va = ji.arena[c] + 4096u * p, on = (uint32_t) sram_arena_page_on(va), pa = sram_sim_lookup(va);   /* (the
                                                                                         * simulated tables' page) */
            h = fnv(&on, 4, h);
            h = fnv(&pa, 4, h);
        }
    return h;
}
static struct { uint32_t from, to, key; } kr[16];
static int nkr;

static uint32_t fnv(const void *p, size_t n, uint32_t h)
{
    const uint8_t *b = (const uint8_t *) p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
    return h;
}
static void keys_parse(const char *s)
{
    nkr = 0;
    while (s && *s && nkr < 16) {
        unsigned a, b; char k[16];
        if (sscanf(s, "%u-%u:%15[a-z]", &a, &b, k) != 3) break;
        kr[nkr].from = a; kr[nkr].to = b;
        kr[nkr].key = !strcmp(k, "a") ? NDS_KEY_A : !strcmp(k, "start") ? NDS_KEY_START : 0;
        nkr++;
        s = strchr(s, ',');
        if (s) s++;
    }
}
static void latch(uint32_t n)
{
    uint32_t keys = 0;
    for (int i = 0; i < nkr; i++) if (n >= kr[i].from && n <= kr[i].to) keys |= kr[i].key;
    nds_core_set_keys(keys);
}
static void rows_hook(uint32_t n);
int fe_vblank(const nds_frame_t *f)
{
    uint32_t n = f->frame_no;
    if (n < MAXF) for (int s = 0; s < 2; s++) hashes[n][s] = f->fb[s] ? fnv(f->fb[s], NDS_SCREEN_W * NDS_SCREEN_H * 4, 2166136261u) : 0;
    int16_t buf[2 * 1024];
    uint32_t got;
    while ((got = nds_core_audio_read(buf, 1024))) { audio_h = fnv(buf, got * 4, audio_h); audio_n += got; }
    for (int k = 0; k < 2; k++) if (save_path[k] && n == save_at[k]) CHECK(nds_core_state_save(save_path[k]) == 0);
    if (n < MAXF) trace[n] = sram_trace();
    if (lend_period && (n + 1) % lend_period == 0) { nds_core_test_zone_lend((int) (((n + 1) / lend_period) & 1u)); lend_told++; }
    if (la_drop) nds_core_test_la_drop();
    rows_hook(n);
    latch(n + 1);
    return 0;
}
static int run(uint32_t frames, const char *state)
{
    nds_options_t opt = { FE_API_VERSION, NDS_OPT_AUDIO, 0, 0 };
    memset(hashes, 0, sizeof hashes);
    audio_h = 2166136261u; audio_n = 0;
    gen_base = sram_map_gen;
    if (nds_core_open(&opt)) return -1;
    if (state && nds_core_state_load(state)) { nds_core_close(); return -1; }
    latch(nds_core_frame_count());
    uint32_t done = nds_core_run(frames);
    nds_core_close();
    return done == frames ? 0 : -1;
}
/* run() with these options (FE_API 4: NDS_OPT_JIT), from power-on or after a reset of the open core (reset_at > 0) */
static int run_opt(uint32_t frames, uint32_t flags, uint32_t reset_at)
{
    nds_options_t opt = { FE_API_VERSION, flags, 0, 0 };
    memset(hashes, 0, sizeof hashes);
    audio_h = 2166136261u; audio_n = 0;
    if (nds_core_open(&opt)) return -1;
    latch(0);
    if (reset_at) {
        if (nds_core_run(reset_at) != reset_at || nds_core_reset()) { nds_core_close(); return -1; }
        memset(hashes, 0, sizeof hashes);
        audio_h = 2166136261u; audio_n = 0;
        latch(0);
    }
    uint32_t done = nds_core_run(frames);
    nds_jit_info_t ji;
    int on = nds_jit_info(&ji) == 0 && ji.on && ji.blocks[0] > 0 && ji.blocks[1] > 0;
    nds_core_close();
    return done != frames ? -1 : on;
}
static int same(uint32_t from, uint32_t to)
{
    for (uint32_t f = from; f < to; f++) if (hashes[f][0] != ref[f][0] || hashes[f][1] != ref[f][1]) return 0;
    return 1;
}
static int files_equal(const char *a, const char *b)
{
    FILE *fa = fopen(a, "rb"), *fb = fopen(b, "rb");
    int eq = fa && fb, n = 0;
    while (eq) {
        static char x[4096], y[4096];
        size_t ka = fread(x, 1, sizeof x, fa), kb = fread(y, 1, sizeof y, fb);
        if (ka != kb || memcmp(x, y, ka)) eq = 0;
        if (!ka) break;
        n++;
    }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    return eq && n > 0;
}
/* M7: the core's log lines about the arena's mapping */
static int sram_reset_seen, sram_arena_maps, sram_arena_offs;
static void sram_log_hook(const char *line)
{
    if (strstr(line, "sram: ")) {
        sram_reset_seen++;
        /* (transitions: a reset that kept the arena logs "arena on" again without an "arena was on" before it) */
        static int on;
        if (strstr(line, "arena on: ") && !on) { sram_arena_maps++; on = 1; }
        if (strstr(line, "arena was on")) { sram_arena_offs++; on = 0; }
    }
}
static void defaults(void)
{
    nds_cpu_block = 1; nds_cpu_slices = 1; nds_cpu_quantum = 128; nds_cpu_cache_blocks = 0;
    nds_cpu_jit = 1; nds_jit_arena_kb = 0; nds_jit_lookaside = 1; nds_jit_link = 1; nds_jit_max_recs = 0; nds_jit_drv = 1;
    nds_jit_zone_pages[0] = 2; nds_jit_zone_pages[1] = 1;
    nds_jit_sdk = JSDK_ALL;   /* (integ/r3: sdk-leaf's intrinsics on in every config, the lent-zone ones too) */
    nds_jit_la2 = 1; la_drop = 0;   /* (cpu-stubs P4: the second-level lookaside as it ships) */
}

/* review-jit-hw finding 5 and the frontend's calls (devices.h): the log hook gets the self-test's and the attach's
 * lines, nds_jit_info describes the open core's JIT, nds_jit_heap_bytes is what the JIT adds to blk_heap_bytes */
static char log_lines[8][192];
static int log_n;
static void log_hook(const char *line) { if (log_n < 8) snprintf(log_lines[log_n], sizeof log_lines[0], "%s", line); log_n++; }
/* Exercise the actual open and failure cleanup with both the native stub copy and the PC stand-in. */
static void arena_cap_checks(void)
{
    nds_options_t opt = { FE_API_VERSION, NDS_OPT_JIT, 0, 0 };
    nds_jit_info_t ji;
    nds_cpu_jit = 0;
    nds_jit_zone_pages[0] = nds_jit_zone_pages[1] = 0;
    nds_jit_arena_kb = (1u << 22) + 19;   /* converting to bytes first would wrap to 19 KiB */
    int rc = nds_core_open(&opt);
    CHECK(rc == 0);
    if (rc) { defaults(); return; }
    CHECK(nds_jit_info(&ji) == 0);
    CHECK_EQ_U32(ji.arena_bytes[0], JIT_ARENA9_KB * 1024u);
    CHECK_EQ_U32(ji.arena_bytes[1], JIT_ARENA7_KB * 1024u);
    uint32_t prefix = ji.arena_used[0], prefix7 = ji.arena_used[1];
    CHECK(prefix7 == 0 || prefix7 == prefix);
    uint32_t min_kb = (prefix + JIT_WORST_BLOCK + 1023u) / 1024u;
    nds_core_close();

    /* Reject one KiB below the stub minimum and the old seven-KiB request. At 19 KiB the ARM7
     * two-page zone exceeds the limit on PC, while the native ARM9 stubs alone already exceed it. */
    const uint32_t short_kb[] = { min_kb - 1, 7, 19 };
    for (unsigned i = 0; i < sizeof short_kb / sizeof short_kb[0]; i++) {
        nds_jit_arena_kb = short_kb[i];
        nds_jit_zone_pages[1] = i == 2 ? 2 : 0;
        CHECK(nds_core_open(&opt) == -3);
        CHECK(nds_jit_info(&ji) == -1 && !ji.on);
        nds_core_close();
    }
    nds_jit_arena_kb = min_kb;
    nds_jit_zone_pages[1] = 0;
    rc = nds_core_open(&opt);
    CHECK(rc == 0);
    if (!rc) {
        CHECK(nds_jit_info(&ji) == 0 && ji.arena_used[0] == prefix && ji.arena_used[1] == prefix7);
        CHECK_EQ_U32(nds_core_run(1), 1);
        nds_core_close();
    }

    /* A page count whose byte conversion would wrap still clamps to half the arena, before the first compile. */
    nds_jit_arena_kb = 24;
    nds_jit_zone_pages[0] = nds_jit_zone_pages[1] = 1u << 20;
    rc = nds_core_open(&opt);
    CHECK(rc == 0);
    if (!rc) {
        CHECK(nds_jit_info(&ji) == 0 && ji.arena_used[0] == 12288 && ji.arena_used[1] == 12288);
        nds_core_close();
    }
    opt.flags = 0;                        /* the interpreter can open even with a tiny diagnostic cap */
    nds_jit_arena_kb = 7;
    CHECK(nds_core_open(&opt) == 0);
    CHECK(nds_jit_info(&ji) == -1 && !ji.on);
    nds_core_close();
    defaults();
}

static void api_checks(const char *rom)
{
    nds_core_set_log(log_hook);
    log_n = 0;
    CHECK_EQ_U32(nds_jit_selftest_mask(), 0);
    CHECK(log_n == 1 && !strcmp(log_lines[0], "jit: self-test mask 000 (passed)"));
    if (rom_flat_open(rom)) { nds_core_set_log(0); return; }
    nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
    defaults(); nds_cpu_jit = 0;
    uint32_t without = blk_heap_bytes();
    CHECK_EQ_U32(without, blk_heap_bytes_for(0));
    nds_cpu_jit = 1;
    /* fe/polish1, cpu4: with the JIT the ARM9's block cache is 61,440 records and 12,288 blocks, the ARM7's 20,480 records
     * (interp_glue.cpp blk_maxrecs_jit9 / blk_maxrecs_jit7; without it 98,304 + 16,384 and 24,576) */
    CHECK_EQ_U32(blk_heap_bytes(), blk_heap_bytes_for(1) + nds_jit_heap_bytes());
    CHECK_EQ_U32(without - blk_heap_bytes_for(1), (36864u + 4096u) * (uint32_t) sizeof(interp_rec_t) + 4096u * (uint32_t) sizeof(interp_blk_t));
    log_n = 0;
    CHECK(nds_core_open(&opt) == 0);
    CHECK(log_n == 1 && !strncmp(log_lines[0], "jit: on: ARM9 arena ", 20));
    nds_jit_info_t ji;
    CHECK(nds_jit_info(&ji) == 0);
    CHECK(ji.on == 1 && ji.arena[0] && ji.arena[1] && ji.arena_bytes[0] == 2048u * 1024 && ji.arena_bytes[1] == 512u * 1024);
    CHECK(ji.heap_bytes == nds_jit_heap_bytes() && ji.stub_bytes >= 1024 && ji.reach_margin == (32u << 20) - 2048u * 1024);
    CHECK(ji.fatal[0] == 0 && nds_jit_fatal_text()[0] == 0);
    char want[64];
    snprintf(want, sizeof want, "jit: on: ARM9 arena %08x (2048 KB)", (unsigned) ji.arena[0]);
    CHECK(!strncmp(log_lines[0], want, strlen(want)));
    CHECK_EQ_U32(nds_core_run(30), 30);
    CHECK(nds_jit_info(&ji) == 0 && ji.blocks[0] > 0 && ji.arena_used[0] > ji.stub_bytes);
    nds_core_close();
    CHECK(nds_jit_info(&ji) == -1 && ji.on == 0);
    arena_cap_checks();
    rom_flat_close();
    nds_core_set_log(0);
}

/* FE_API 4 NDS_OPT_JIT (the frontend's way in): with the switches at 0 the flag alone runs the JIT (translated code on
 * ARM: nds_jit_info on, blocks on both CPUs) and the frames and PCM are the switches' (slices=1 jit=1) run's; a reset
 * keeps it; an open without the flag puts the switches back (exact mode: spirits_ds's frames tell the two apart) */
static void flag_checks(void)
{
    const char *rom = ROMS "spirits_ds.nds";
    const uint32_t F = 150;
    if (rom_flat_open(rom)) { printf("  spirits_ds.nds: not found, skipped\n"); return; }
    keys_parse("");
    defaults(); nds_cpu_quantum = 0;   /* the headless runner's slices=1 jit=1 (quantum 512) */
    CHECK(run_opt(F, NDS_OPT_AUDIO, 0) == 1);
    static uint32_t jit_ref[MAXF][2];
    memcpy(jit_ref, hashes, sizeof jit_ref);
    uint32_t a_h = audio_h, a_n = audio_n;
    nds_cpu_slices = 0; nds_cpu_jit = 0;
    CHECK(run_opt(F, 0, 0) == 0);   /* exact mode, no JIT */
    static uint32_t exact[MAXF][2];
    memcpy(exact, hashes, sizeof exact);
    int differ = 0;
    for (uint32_t f = 0; f < F; f++) differ += exact[f][0] != jit_ref[f][0] || exact[f][1] != jit_ref[f][1];
    CHECK(differ > 0);
    memcpy(ref, jit_ref, sizeof ref);
    CHECK(run_opt(F, NDS_OPT_AUDIO | NDS_OPT_JIT, 0) == 1);   /* the flag alone */
    int f_same = same(0, F) && audio_h == a_h && audio_n == a_n;
    CHECK(f_same);
    CHECK(nds_cpu_jit == 1 && nds_cpu_slices == 1);   /* (set for this open, until an open without the flag) */
    CHECK(run_opt(F, NDS_OPT_AUDIO | NDS_OPT_JIT, 40) == 1);   /* nds_core_reset keeps the JIT */
    int r_same = same(0, F);
    CHECK(r_same);
    /* M7: the same with the SRAM mover on: nds_core_reset keeps the ARM9 arena and its mapping (no second mapping of
     * it: jit.c jit_park), the frames as without it; the 64-bit PC build says it is off */
    nds_sram = 1;
    sram_reset_seen = 0;
    nds_core_set_log(sram_log_hook);
    CHECK(run_opt(F, NDS_OPT_AUDIO | NDS_OPT_JIT, 40) == 1);
    nds_core_set_log(0);
    int s_same = same(0, F);
    CHECK(s_same);
    CHECK(sizeof(void *) != 4 || (sram_arena_maps == 1 && sram_arena_offs == 1));
    sram_quit();
    /* M7 level 2: its dynamic mapping also holds the context's and the Core's pages, which the reset frees: taken down
     * before and made again after it (mapped twice, off twice), the frames the same */
    nds_sram = 2;
    sram_arena_maps = sram_arena_offs = 0;
    nds_core_set_log(sram_log_hook);
    CHECK(run_opt(F, NDS_OPT_AUDIO | NDS_OPT_JIT, 40) == 1);
    nds_core_set_log(0);
    int s2_same = same(0, F);
    CHECK(s2_same);
    CHECK(sizeof(void *) != 4 || (sram_arena_maps == 2 && sram_arena_offs == 2));
    CHECK(sizeof(void *) != 4 || strstr(sram_state(), "level 2") != 0);
    sram_quit();
    nds_sram = 0;
    CHECK(run_opt(F, 0, 0) == 0);   /* without the flag: the switches as they were (0, 0): exact mode again */
    CHECK(nds_cpu_jit == 0 && nds_cpu_slices == 0);
    memcpy(ref, exact, sizeof ref);
    int e_same = same(0, F);
    CHECK(e_same);
    nds_cpu_slices = 1; nds_cpu_jit = 0;   /* switches set by hand survive a flag open and come back */
    CHECK(run_opt(20, NDS_OPT_JIT, 0) == 1);
    CHECK(run_opt(20, 0, 0) == 0 && nds_cpu_slices == 1 && nds_cpu_jit == 0);
    printf("  NDS_OPT_JIT: spirits_ds %u frames: %s the switches' run (%d frames differ from exact mode); after a reset %s; "
           "without the flag %s exact mode; sram=1 with the reset %s; sram=2 with the reset %s (arena mapped %d time(s), "
           "off %d)\n", F, f_same ? "equal to" : "DIFFERS from", differ, r_same ? "equal" : "DIFFERS",
           e_same ? "equal to" : "DIFFERS from", s_same ? "equal" : "DIFFERS", s2_same ? "equal" : "DIFFERS",
           sram_arena_maps, sram_arena_offs);
    rom_flat_close();
    nds_cpu_slices = 0; nds_cpu_jit = 0;
}

/* M7 (the frontend polish track's finding): an arena's first two pages, the ones the on-chip SRAM mover takes, lie in
 * one megabyte wherever the heap puts its allocation; it starts on a page, at most JIT_ARENA_EXTRA in */
uintptr_t jit_test_arena_start(uintptr_t raw);   /* src/core/jit/jit.c */
static void arena_start_checks(void)
{
    uint32_t bad = 0, n = 0;
    for (uint32_t mb = 0x100; mb < 0x104; mb++)
        for (uint32_t off = 0xF0000; off < 0x110000; off += 0x10 + (off & 0x100))
            for (uint32_t d = 0; d < 0x1000; d += 0x7F1) {
                uintptr_t raw = ((uintptr_t) mb << 20) + off + d, a = jit_test_arena_start(raw);
                n++;
                if ((a & 0xFFF) || a < raw || a - raw > JIT_ARENA_EXTRA || (a >> 20) != ((a + 8191) >> 20)) bad++;
            }
    CHECK(n > 1000);
    CHECK_EQ_U32(bad, 0);
    CHECK_EQ_U32((uint32_t) jit_test_arena_start(0x100FF000u), 0x10100000u);   /* the last page of a megabyte: the next */
    CHECK_EQ_U32((uint32_t) jit_test_arena_start(0x100FE001u), 0x10100000u);   /* (rounded to that last page first) */
    CHECK_EQ_U32((uint32_t) jit_test_arena_start(0x100FE000u), 0x100FE000u);   /* (two pages left: kept) */
}

/* M7 level 2 (review-sram1 L2-1): no file call is handed an address inside a moved page. At level 2 the dynamic mapping
 * holds Core pages whose members the state's parts fwrite/fread: every state save and load runs with that mapping taken
 * down (noods_core.cpp SramIoHold) and makes it again after. Checked with sram.c's fwrite/fread check (this suite links
 * with -Wl,--wrap=fwrite,--wrap=fread): a save and a load at level 2 find no moved page and leave the mapping on, the
 * run after the load as after the save; without the hold the same save is caught (32-bit builds: the mover maps).
 * integ/r5: the save's file calls that land in a moved page are the sound unit's (Spu's registers and buffers: all 48
 * of master 1508916's in its page). sram_pick (sram.c) leaves a region out when its megabyte would need one more table
 * than the plan has, so with some heap placements the default list's Spu page is not taken (integ/r5's ELF: arena 60
 * KB instead of 64) and no call of the save touches a moved page, hold or not. The check without the hold then runs on
 * a second open whose data list is the Spu page alone (sramdata 0x100: the arenas' zones and one more megabyte) */
extern int nds_sram_io_hold;
extern uint32_t nds_sram_data;
void *blk_test_current(void);
uintptr_t blk_test_spu(void *p);
static int spu_page_on(void)
{
    return sram_arena_page_on(sram_region_page((uint32_t) blk_test_spu(blk_test_current()), 0x600u));
}
static void sram_io_checks(void)
{
    const char *rom = ROMS "rockwrestler.nds";
    if (sizeof(void *) != 4) return;
    if (rom_flat_open(rom)) { printf("  rockwrestler.nds: not found, skipped\n"); return; }
    keys_parse("");
    defaults();
    nds_sram = 2;
    sram_io_abort = 0;
    sram_io_bad = 0;
    nds_options_t opt = { FE_API_VERSION, NDS_OPT_AUDIO | NDS_OPT_JIT, 0, 0 };
    CHECK(nds_core_open(&opt) == 0);
    latch(0);
    CHECK(nds_core_run(40) == 40);
    CHECK(sram_arena_on() && !sram_arena_keep() && sram_level() == 2);
    CHECK(nds_core_state_save("build/tests/" TGT "jit_det_io_a.state") == 0);
    CHECK(sram_arena_on() && sram_pages_arena() >= 11);   /* (made again) */
    CHECK(nds_core_run(50) == 50);   /* (nds_core_run's argument is the frame to reach) */
    CHECK(nds_core_state_save("build/tests/" TGT "jit_det_io_b.state") == 0);
    CHECK(nds_core_state_load("build/tests/" TGT "jit_det_io_a.state") == 0);
    CHECK(sram_arena_on() && nds_core_frame_count() == 40);
    CHECK(nds_core_run(50) == 50);
    CHECK(nds_core_state_save("build/tests/" TGT "jit_det_io_c.state") == 0);
    CHECK_EQ_U32(sram_io_bad, 0);
    CHECK(files_equal("build/tests/" TGT "jit_det_io_b.state", "build/tests/" TGT "jit_det_io_c.state"));
    {   /* the stream forms */
        FILE *f = fopen("build/tests/" TGT "jit_det_io_d.state", "w+b");
        CHECK(f && nds_core_state_save_fp(f) == 0 && nds_core_state_load_fp(f) == 0);
        if (f) fclose(f);
        CHECK_EQ_U32(sram_io_bad, 0);
        CHECK(sram_arena_on());
    }
    nds_sram_io_hold = 0;   /* the old way: the check catches the Core's members handed to fwrite */
    const int spu_on = spu_page_on();
    CHECK(nds_core_state_save("build/tests/" TGT "jit_det_io_e.state") == 0);
    if (spu_on) CHECK(sram_io_bad > 0);
    printf("  sram=2 state save/load: the dynamic mapping down and up again around each, no file call on a moved page; "
           "without that %u calls were (the sound unit's page %s)\n", (unsigned) sram_io_bad,
           spu_on ? "taken" : "not taken: its megabyte would need one more table");
    nds_sram_io_hold = 1;
    if (!spu_on) {   /* (integ/r5) the same save without the hold, the Spu page the only data region */
        const uint32_t dflt = nds_sram_data;
        nds_core_close();
        nds_sram_data = 0x100;
        sram_io_bad = 0;
        CHECK(nds_core_open(&opt) == 0);
        latch(0);
        CHECK(nds_core_run(40) == 40);
        CHECK(spu_page_on());
        nds_sram_io_hold = 0;
        CHECK(nds_core_state_save("build/tests/" TGT "jit_det_io_f.state") == 0);
        CHECK(sram_io_bad > 0);
        printf("  sram=2 sramdata 0x100: without the hold the save handed a moved page %u times\n", (unsigned) sram_io_bad);
        nds_sram_io_hold = 1;
        nds_sram_data = dflt;
    }
    nds_core_close();
    sram_quit();
    sram_io_abort = 1;
    sram_io_bad = 0;
    nds_sram = 0;
    rom_flat_close();
}

/* raster-mem: the 3D raster's rows block (devices.h noods_rows_block, r3df.h r3df_set_rows) and level 2's data regions
 * (interp_glue.cpp sram_regions2, nds_sram_data). The block lies page-aligned inside the Core's allocation and is the
 * raster's while a core is open (none after the close); the region list the mover is given has the same number of pages
 * as before raster-mem (sramdata=0x1f: the ARM9 state's two pages and three one-page regions, the divider's sixth and
 * never mapped; 0xa6: the ARM9 state's first page, two one-page regions and the block's two pages),
 * and the mover makes and takes down its mappings at the same moments for both lists (sram_map_gen and the moved page
 * count at every frame, through a state save and load (SramIoHold), a reset, a level change and the quit), the five
 * data pages on the same five SRAM pages in the list's order (the simulated MMU: sram_sim_lookup), the block's first
 * page and the sound unit's with the default (0x1c6, integ/r4); frames and PCM the same in every case. 32-bit builds (the mover maps).
 * integ/r7: the default is 0x5c6 (perf/core-stack option B): the core's own stack's top page first (bit 1024, while
 * that stack is registered), then the ARM9 state's first page, the 3D engine's, the scheduler's (core.h's run from
 * `events`, which starts a page: Spu's first 0xb68 bytes lie in it), the block's first page and the sound unit's region,
 * which names the scheduler's page again (taken once): five pages, as before, on the same five SRAM pages. */
extern uint32_t nds_sram_data;
extern int nds_r3d_rows;
void *r3df_rows(void);
void *blk_test_current(void);
int blk_test_sram_regions2(void *p, sram_region_t *out, int max);
uint32_t blk_test_core_bytes(void);
uintptr_t blk_test_rows_block(void *p);
int blk_test_ctx_span(void *p, uintptr_t *lo, uintptr_t *hi);
uintptr_t blk_test_spu(void *p);
static uint32_t rows_trace[MAXF][3], rows_tracing;
static void rows_hook(uint32_t n)
{
    if (!rows_tracing || n >= MAXF) return;
    rows_trace[n][0] = sram_map_gen; rows_trace[n][1] = sram_pages_arena(); rows_trace[n][2] = sram_level();
}
/* the SRAM page each of the regions' pages has now (0: not moved), in the list's order, as "va>pa" pairs */
static int rows_pages(void *core, uint32_t *va, uint32_t *pa, int max)
{
    sram_region_t rg[12];
    int n = blk_test_sram_regions2(core, rg, 12), k = 0;
    for (int i = 0; i < n; i++)
        for (uint32_t a = rg[i].va, m = 0; a < rg[i].va + rg[i].len && m < rg[i].max_pages && k < max; a += 4096, k++, m++) {
            va[k] = a;
            pa[k] = sram_arena_page_on(a) ? sram_sim_lookup(a) : 0;
        }
    return k;
}
static void sram_rows_checks(void)
{
    const char *rom = ROMS "rockwrestler.nds";
    if (sizeof(void *) != 4) return;
    if (rom_flat_open(rom)) { printf("  rockwrestler.nds: not found, skipped\n"); return; }
    keys_parse("");
    const uint32_t F = 90, masks[3] = { 0x1fu, 0xa6u, nds_sram_data };
    static uint32_t trace[3][MAXF][3], fr[3][MAXF][2];
    uint32_t va[3][24], pa[3][24], np[3], ah[3], an[3], dflt = nds_sram_data;
    uintptr_t rows_at[3] = { 0, 0, 0 };
    int same_frames = 1;
    CHECK(dflt == 0x5c6u);   /* (integ/r4: the ARM9 state's first page, the 3D engine's, the scheduler's, the block's
                                * first page and the sound unit's first lines; integ/r7: the core's stack's top page
                                * first, the sound unit's lines on the scheduler's page) */
    for (int v = 0; v < 3; v++) {
        defaults();
        nds_sram = 2;
        nds_sram_data = masks[v];
        memset(rows_trace, 0, sizeof rows_trace);
        rows_tracing = 1;
        nds_options_t opt = { FE_API_VERSION, NDS_OPT_AUDIO | NDS_OPT_JIT, 0, 0 };
        memset(hashes, 0, sizeof hashes);
        audio_h = 2166136261u; audio_n = 0;
        const uint32_t gen0 = sram_map_gen;
        CHECK(nds_core_open(&opt) == 0);
        latch(0);
        void *core = blk_test_current();
        uintptr_t rows = blk_test_rows_block(core);
        /* the block: page-aligned, its 8 KB inside the Core's allocation, after the machine, the raster's */
        CHECK(core && rows && (rows & 0xFFF) == 0);
        CHECK(rows > (uintptr_t) core && rows + 8192u <= (uintptr_t) core + blk_test_core_bytes());
        CHECK(rows - ((uintptr_t) core + blk_test_core_bytes() - NOODS_CORE_TAIL) < 4096u);   /* (the machine's first page boundary) */
        CHECK(r3df_rows() == (void *) rows);
        sram_region_t rg[12];
        int n = blk_test_sram_regions2(core, rg, 12);
        uint32_t pages = 0;
        for (int i = 0; i < n; i++) pages += (rg[i].len + 4095u) / 4096u < rg[i].max_pages ? (rg[i].len + 4095u) / 4096u : rg[i].max_pages;
        /* (before raster-mem the divider's page came sixth: never mapped; integ/r7: the default's sixth region is the
         * sound unit's, the scheduler's page again) */
        CHECK_EQ_U32(pages, (v == 1 ? 5u : 6u));
        CHECK(n == (v == 0 ? 5 : v == 1 ? 4 : 6));
        const int s0 = v == 2;   /* (integ/r7: the default's first region is the core's stack's page) */
        const uintptr_t stk = rows + NOODS_ROWS_BYTES + NOODS_STACK_BYTES - 4096u;   /* (devices.h noods_core_stack's top page) */
        if (v == 1) CHECK(rg[3].va == (uint32_t) rows && rg[3].len == 8192u && rg[3].max_pages == 2 && rg[3].dynamic == 1);
        if (v == 2) {
            CHECK(rg[0].va == (uint32_t) stk && rg[0].len == 4096u && rg[0].max_pages == 1 && rg[0].dynamic == 1);
            CHECK(stk + 4096u <= (uintptr_t) core + blk_test_core_bytes());   /* (inside the Core's allocation) */
            CHECK(rg[4].va == (uint32_t) rows && rg[4].len == 4096u && rg[4].max_pages == 1 && rg[4].dynamic == 1);
            /* the sound unit's region: one page, inside the Core, holding most of Spu's first 0x600 bytes; integ/r7:
             * the scheduler's page (`events` starts it), with all of Spu's first 0xb68 bytes */
            uintptr_t spu = blk_test_spu(core);
            uint32_t in = 0, a = rg[5].va;
            for (uintptr_t b = spu; b < spu + 0x600u; b++) in += b >= a && b < a + 4096u;
            CHECK(rg[5].len == 4096u && rg[5].max_pages == 1 && rg[5].dynamic == 1 && (rg[5].va & 0xFFFu) == 0);
            CHECK(in * 2 >= 0x600u && rg[5].va >= (uintptr_t) core && rg[5].va + 4096u <= rows);
            CHECK(rg[5].va == rg[3].va && spu >= rg[3].va && spu + 0xb68u <= rg[3].va + 4096u);
        }
        CHECK(rg[s0].max_pages == (v == 0 ? 2u : 1u));   /* (the ARM9 state's two pages, or its first) */
        CHECK(sram_level() == 2 && sram_arena_on());
        CHECK(sram_arena_page_on((uint32_t) rows) == (v != 0));
        CHECK(sram_arena_page_on((uint32_t) rows + 4096u) == (v == 1));
        CHECK(sram_arena_page_on((uint32_t) stk) == (v == 2));   /* (integ/r7: the core's stack's page, the default's) */
        np[v] = (uint32_t) rows_pages(core, va[v], pa[v], 24);
        rows_at[v] = rows;
        CHECK(nds_core_run(30) == 30);
        CHECK(nds_core_state_save("build/tests/" TGT "jit_det_rows.state") == 0);   /* (SramIoHold: down and up) */
        CHECK(sram_arena_page_on((uint32_t) rows) == (v != 0));
        CHECK(nds_core_run(45) == 45);
        CHECK(nds_core_state_load("build/tests/" TGT "jit_det_rows.state") == 0);
        CHECK(nds_core_frame_count() == 30 && sram_arena_page_on((uint32_t) rows) == (v != 0));
        CHECK(nds_core_run(60) == 60);
        CHECK(nds_core_reset() == 0);   /* a new Core: its own block, mapped again */
        latch(0);
        core = blk_test_current();
        uintptr_t rows2 = blk_test_rows_block(core);
        CHECK(rows2 && (rows2 & 0xFFF) == 0 && r3df_rows() == (void *) rows2);
        CHECK(sram_arena_page_on((uint32_t) rows2) == (v != 0) && sram_arena_page_on((uint32_t) rows2 + 4096u) == (v == 1));
        CHECK(nds_core_run(F) == F);
        nds_core_close();
        CHECK(r3df_rows() == 0 && !sram_arena_on());
        sram_quit();   /* (each list from the same start: the hot stretch made again at the next open) */
        CHECK(!sram_active());
        rows_tracing = 0;
        for (uint32_t f = 0; f < MAXF; f++) {
            trace[v][f][0] = rows_trace[f][0] ? rows_trace[f][0] - gen0 : 0;
            trace[v][f][1] = rows_trace[f][1]; trace[v][f][2] = rows_trace[f][2];
        }
        memcpy(fr[v], hashes, sizeof fr[v]);
        ah[v] = audio_h; an[v] = audio_n;
        if (v) same_frames &= !memcmp(fr[v], fr[0], sizeof fr[0]) && ah[v] == ah[0] && an[v] == an[0];
    }
    /* the mover's calls at the same moments, the same pages moved, for every list */
    int same_trace = !memcmp(trace[0], trace[1], sizeof trace[0]) && !memcmp(trace[0], trace[2], sizeof trace[0]);
    CHECK(same_trace);
    for (uint32_t f = 0; f < MAXF && !same_trace; f++)
        if (memcmp(trace[0][f], trace[1][f], sizeof trace[0][f]) || memcmp(trace[0][f], trace[2][f], sizeof trace[0][f]))
        { printf("  frame %u: %u/%u/%u %u/%u/%u %u/%u/%u\n", (unsigned) f, (unsigned) trace[0][f][0], (unsigned) trace[0][f][1],
                 (unsigned) trace[0][f][2], (unsigned) trace[1][f][0], (unsigned) trace[1][f][1], (unsigned) trace[1][f][2],
                 (unsigned) trace[2][f][0], (unsigned) trace[2][f][1], (unsigned) trace[2][f][2]); break; }
    CHECK(same_frames);
    CHECK(trace[0][40][1] >= 15 && trace[0][40][2] == 2);
    /* the pages: before, the ARM9 state's two, the 3D engine's, the scheduler's and the ARM7 state's moved and the
     * divider's not; now the ARM9 state's first, the 3D engine's, the scheduler's and the block's two (or, the default,
     * integ/r7: the core's stack's page, the ARM9 state's first, the 3D engine's, the scheduler's with the sound unit's
     * lines and the block's first): every one moved, onto the same five SRAM pages, in the list's order */
    CHECK(np[0] == 6 && np[1] == 5 && np[2] == 6);
    int same_pages = pa[0][5] == 0 && va[0][0] == va[1][0] && va[0][0] == va[2][1] && va[1][3] == (uint32_t) rows_at[1] &&
                     va[1][4] == va[1][3] + 4096u && va[2][4] == (uint32_t) rows_at[2] &&
                     va[2][0] == (uint32_t) rows_at[2] + NOODS_ROWS_BYTES + NOODS_STACK_BYTES - 4096u &&
                     va[2][5] == va[2][3] && pa[2][5] == pa[2][3] && va[2][3] < (uint32_t) rows_at[2];
    for (int k = 0; k < 5; k++)
        same_pages &= pa[0][k] != 0 && pa[1][k] == pa[0][k] && pa[2][k] == pa[0][k];
    CHECK(same_pages);
    /* a level change: level 1 (the hot stretch's 16 pages and the arena's 2) moves no data page; off moves nothing; the
     * raster keeps its block (in normal memory) */
    for (int lv = 1; lv >= 0; lv--) {
        defaults();
        nds_sram = lv;
        nds_sram_data = dflt;
        nds_options_t opt = { FE_API_VERSION, NDS_OPT_AUDIO | NDS_OPT_JIT, 0, 0 };
        CHECK(nds_core_open(&opt) == 0);
        uintptr_t rows = blk_test_rows_block(blk_test_current());
        CHECK(r3df_rows() == (void *) rows && !sram_arena_page_on((uint32_t) rows) && sram_level() == lv);
        CHECK(nds_core_run(10) == 10);
        nds_core_close();
        sram_quit();
        CHECK(!sram_active());
    }
    /* r3drows=0: the raster's rows in its line ring; the block still mapped (it is the region list's) */
    nds_r3d_rows = 0;
    nds_sram = 2;
    {
        nds_options_t opt = { FE_API_VERSION, NDS_OPT_AUDIO | NDS_OPT_JIT, 0, 0 };
        CHECK(nds_core_open(&opt) == 0);
        CHECK(r3df_rows() == 0 && sram_arena_page_on((uint32_t) blk_test_rows_block(blk_test_current())));
        nds_core_close();
    }
    nds_r3d_rows = 1;
    sram_quit();
    CHECK(!sram_active());
    nds_sram = 0;
    nds_sram_data = dflt;
    printf("  sram=2 rows block: page-aligned in the Core's tail, the raster's; sramdata 0x1f / 0xa6 / 0x%02x: the "
           "mover's calls at every frame %s, the data pages on the same SRAM pages %s, frames and PCM %s\n", (unsigned) dflt, same_trace ? "the same" : "DIFFER", same_pages ? "yes" : "NO",
           same_frames ? "equal" : "DIFFER");
    rom_flat_close();
}

/* integ/r4 (raster-mem review note 1): level 2's region list bounds a Core's pages by the tail new_core recorded for it
 * (devices.h noods_core_tail), not by NOODS_CORE_TAIL. The open machine keeps its tail and its list (sram_rows_checks);
 * a tail-less Core with a context (the JIT lockstep shadow, new_core() with no tail, attached after g_core: the
 * context blk_test_current names) gets no page past sizeof(Core): neither the rows block (outside its allocation)
 * nor any other. Before the hardening the shadow's list held the block's first page, past its allocation. */
static void core_tail_checks(void)
{
    const char *rom = ROMS "rockwrestler.nds";
    if (sizeof(void *) != 4) return;
    if (rom_flat_open(rom)) { printf("  rockwrestler.nds: not found, skipped\n"); return; }
    const uint32_t dflt = nds_sram_data, masks[3] = { 0x1fu, 0xa6u, dflt };
    const uint32_t core_bytes = blk_test_core_bytes() - NOODS_CORE_TAIL;   /* sizeof(Core) */
    int bad = 0, regions = 0;
    for (int v = 0; v < 3; v++) {
        defaults();
        nds_sram = 0;
        nds_sram_data = masks[v];
        nds_options_t opt = { FE_API_VERSION, NDS_OPT_AUDIO | NDS_OPT_JIT, 0, 0 };
        /* the open machine: its tail recorded, its block the raster's */
        CHECK(nds_core_open(&opt) == 0);
        void *core = blk_test_current();
        CHECK(core && noods_core_tail(core) && r3df_rows() == (void *) blk_test_rows_block(core));
        /* integ/r7: g_core's tail exactly up to its stack's end (noods_core.cpp kCoreTail), at most NOODS_CORE_TAIL */
        CHECK(core && noods_core_tail(core) <= NOODS_CORE_TAIL &&
              blk_test_rows_block(core) + NOODS_ROWS_BYTES + NOODS_STACK_BYTES == (uintptr_t) core + core_bytes + noods_core_tail(core));
        CHECK(noods_core_tail(0) == 0 && noods_core_tail((const char *) core + 4096) == 0);
        nds_core_close();
        CHECK(noods_core_tail(core) == 0);   /* (freed: forgotten) */
        /* the JIT lockstep shadow: a Core without a tail, attached last */
        nds_jit_lockstep = 1;
        CHECK(nds_core_open(&opt) == 0);
        void *sh = blk_test_current();
        CHECK(sh && sh != core && noods_core_tail(sh) == 0);
        CHECK(r3df_rows() != 0 && r3df_rows() != (void *) blk_test_rows_block(sh));   /* (the raster has g_core's) */
        sram_region_t rg[12];
        int n = blk_test_sram_regions2(sh, rg, 12);
        uintptr_t lo = (uintptr_t) sh, hi = lo + core_bytes, xlo = 0, xhi = 0;
        CHECK(blk_test_ctx_span(sh, &xlo, &xhi) == 0 && xlo < xhi);
        for (int i = 0; i < n; i++) {
            uintptr_t a = rg[i].va, e = a + rg[i].len;
            regions++;
            /* every region wholly inside the Core (sizeof(Core), no tail: so never its rows block) or wholly inside its
             * context (whose first page may be the one the block would start at: the context is often the next chunk) */
            if (!((a >= lo && e <= hi) || (a >= xlo && e <= xhi))) {
                bad++;
                printf("  sramdata 0x%02x region %d: %08x+%x, the Core %08x..%08x, its context %08x..%08x\n", (unsigned) masks[v],
                       i, (unsigned) a, (unsigned) rg[i].len, (unsigned) lo, (unsigned) hi, (unsigned) xlo, (unsigned) xhi);
            }
        }
        nds_core_close();
        nds_jit_lockstep = 0;
    }
    CHECK(bad == 0);
    CHECK(regions > 0);   /* (the shadow's context pages and the Core pages that lie inside it are still listed) */
    nds_sram_data = dflt;
    printf("  a tail-less Core (JIT lockstep shadow): %d regions over sramdata 0x1f / 0xa6 / 0x%02x, %d past its "
           "allocation\n", regions, (unsigned) dflt, bad);
    rom_flat_close();
}

/* cpu-census / integ/r6: a count by visits (jit_int.h jit_heat_visit, the default jitheatvisit=16). Fixed cases (a
 * loop's passes count once, a block back after D - 1 other entries does not count, after D it does, the saturation,
 * the history's restart), then random entry streams against the prototype's per-block stamps (0c085d4: an entry
 * counts when the block was never entered in this count or its entry number is more than D past its last one) */
static uint32_t heat_ref_seen[64], heat_ref_n;
static void heat_ref_visit(jit_blk_t *blk, uint32_t bi, uint32_t d)
{
    uint32_t n = ++heat_ref_n;
    if ((!heat_ref_seen[bi] || n - heat_ref_seen[bi] > d) && blk[bi].heat != 0xFFFFu) blk[bi].heat++;
    heat_ref_seen[bi] = n;
}
static void heat_visit_checks(void)
{
    static struct jit_cpu j;
    static jit_blk_t blk[64], ref[64];
    CHECK_EQ_U32(nds_jit_heat_visit, 16u);   /* (the calculator's and the model's default) */
    memset(blk, 0, sizeof blk);
    j.heat_n = 0;
    for (int i = 0; i < 100; i++) jit_heat_visit(&j, &blk[3], 3, 16);   /* a loop: one visit */
    CHECK_EQ_U32(blk[3].heat, 1);
    for (uint32_t k = 0; k < 15; k++) jit_heat_visit(&j, &blk[10 + k], 10 + k, 16);
    jit_heat_visit(&j, &blk[3], 3, 16);   /* 15 others since its last entry (it is among the last 16): not a visit */
    CHECK_EQ_U32(blk[3].heat, 1);
    for (uint32_t k = 0; k < 16; k++) jit_heat_visit(&j, &blk[30 + k], 30 + k, 16);
    jit_heat_visit(&j, &blk[3], 3, 16);   /* 16 others: a new visit */
    CHECK_EQ_U32(blk[3].heat, 2);
    blk[5].heat = 0xFFFFu;
    jit_heat_visit(&j, &blk[5], 5, 16);   /* saturated */
    CHECK_EQ_U32(blk[5].heat, 0xFFFFu);
    j.heat_n = 0;   /* (jit_heat_start) the history restarts: the next entry is a visit */
    jit_heat_visit(&j, &blk[3], 3, 16);
    CHECK_EQ_U32(blk[3].heat, 3);
    /* random streams: 1..64 blocks, D in {1, 16, 64, 255, 256, 300 (acts as 256)}, runs of the same block (loops) */
    static const uint32_t ds[] = { 1, 16, 64, 255, 256, 300 };
    uint32_t seed = 12345u, bad = 0, entries = 0;
    for (unsigned t = 0; t < 60; t++) {
        uint32_t d = ds[t % 6], nb = 1u + t % 64u, de = d > JIT_HEAT_HIST ? JIT_HEAT_HIST : d;
        memset(blk, 0, sizeof blk); memset(ref, 0, sizeof ref); memset(heat_ref_seen, 0, sizeof heat_ref_seen);
        j.heat_n = 0; heat_ref_n = 0;
        for (uint32_t e = 0; e < 20000u; ) {
            seed = seed * 1103515245u + 12345u;
            uint32_t bi = (seed >> 8) % nb, run = 1u + ((seed >> 24) & 7u);
            for (uint32_t r = 0; r < run && e < 20000u; r++, e++) {
                jit_heat_visit(&j, &blk[bi], bi, d);
                heat_ref_visit(ref, bi, de);
            }
        }
        entries += 20000u;
        for (uint32_t b = 0; b < 64; b++) bad += blk[b].heat != ref[b].heat;
    }
    CHECK_EQ_U32(bad, 0);
    printf("  heat by visits: 60 random streams, %u entries, %u blocks' counts differ from per-block stamps\n",
           (unsigned) entries, (unsigned) bad);
}

static void heat_policy_checks(void)
{
    static struct jit_cpu j;
    CHECK(jit_heat_needed(&j, 3840));       /* initial fill even without dispatches */
    j.heat_gap = 480;
    CHECK(!jit_heat_needed(&j, 3840));      /* idle CPU */
    CHECK(jit_heat_needed(&j, 60));         /* explicit stress cadence */
    j.heat_sample[0] = 127;
    CHECK(!jit_heat_needed(&j, 3840));      /* sparse misses */
    j.heat_sample[0] = 128;
    j.heat_sample[1] = 384;
    CHECK(!jit_heat_needed(&j, 3840));      /* exactly 75% covered */
    j.heat_sample[1]--;
    CHECK(jit_heat_needed(&j, 3840));       /* previously stable, now below threshold */
    j.heat_gap = 3840;
    j.heat_sample[1] = 0;
    CHECK(jit_heat_needed(&j, 3840));       /* lost all coverage after a flush */
    /* zone14 change 2 (integ/r3): the score (jit_int.h jit_heat_score): entries per byte as before, or entries x the
     * 32-byte I-cache lines the copy spans per byte; the same 32 bytes over one line or two rank the same by bytes and
     * twice as high by lines; the most entries and the largest block do not overflow */
    CHECK_EQ_U32(jit_heat_score(100, 0x1000, 32, 0), 12800);
    CHECK_EQ_U32(jit_heat_score(100, 0x1010, 32, 0), 12800);
    CHECK_EQ_U32(jit_heat_score(100, 0x1000, 32, 1), 200);
    CHECK_EQ_U32(jit_heat_score(100, 0x1010, 32, 1), 400);
    CHECK_EQ_U32(jit_heat_score(7, 0x101C, 8, 1), 112);     /* (2 lines, 8 bytes) */
    CHECK(jit_heat_score(7, 0x101C, 8, 1) > jit_heat_score(7, 0x1000, 8, 1));
    CHECK_EQ_U32(jit_heat_score(0xFFFFu, 0x1000, JIT_WORST_BLOCK, 1),
                 (uint32_t) (((uint64_t) 0xFFFFu * (JIT_WORST_BLOCK / 32u) << 6) / JIT_WORST_BLOCK));
    CHECK_EQ_U32(jit_heat_score(0xFFFFu, 0x1000, 4, 0), (0xFFFFu << 12) / 4u);
    heat_visit_checks();
}

/* integ/r3 (zone14 risk 1): the count's ranking as a bounded heap (jit_int.h jit_rank_push / jit_rank_finish) against
 * the insertion ranking it replaced (copied here as it was in jit.c jit_heat_end): the same {score, block} list, entry
 * for entry, on random inputs (candidate counts up to 4,000, caps 1..768, scores from small ranges so that most tie,
 * keys from small ranges so that equal (score, key) pairs occur, blocks in a shuffled arena order, gaps of candidates
 * the count skips) */
static uint32_t rk_rand(uint32_t *s) { *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s; }
static uint32_t rank_old(uint32_t *top, uint32_t cap, uint32_t n, const uint32_t *scs, const uint8_t *skip,
                         const uint16_t *order_bi, const interp_blk_t *blocks)
{
    uint32_t nt = 0;
    for (uint32_t k = 0; k < n; k++) {
        if (skip[k]) continue;
        uint32_t bi = order_bi[k], sc = scs[k], key = blocks[bi].key, i = nt;
        if (nt == cap) {
            uint32_t lb = top[2 * nt - 1];
            if (sc < top[2 * nt - 2] || (sc == top[2 * nt - 2] && key > blocks[lb].key)) continue;
            i = --nt;
        }
        while (i > 0 && (top[2 * i - 2] < sc || (top[2 * i - 2] == sc && blocks[top[2 * i - 1]].key > key))) {
            top[2 * i] = top[2 * i - 2];
            top[2 * i + 1] = top[2 * i - 1];
            i--;
        }
        top[2 * i] = sc;
        top[2 * i + 1] = bi;
        nt++;
    }
    return nt;
}
static void heat_rank_checks(void)
{
    enum { N = 4000 };
    static interp_blk_t blocks[N];
    static uint16_t order_bi[N];
    static uint32_t scs[N], a[2 * JIT_HEAT_TOP_MAX], b[2 * JIT_HEAT_TOP_MAX];
    static uint8_t skip[N];
    static const uint32_t caps[] = { 1, 2, 7, 64, JIT_HEAT_TOP, JIT_HEAT_TOP_MAX };
    uint32_t seed = 0x9E3779B9u, trials = 0, bad = 0, full = 0, dup_pairs = 0;
    for (uint32_t t = 0; t < 600; t++) {
        uint32_t n = 1 + rk_rand(&seed) % (t < 300 ? 1200u : (uint32_t) N);
        uint32_t srange = 1 + rk_rand(&seed) % (t & 1 ? 8u : 5000u), krange = 1 + rk_rand(&seed) % (t & 2 ? 16u : 1000000u);
        for (uint32_t i = 0; i < n; i++) {
            order_bi[i] = (uint16_t) i;
            blocks[i].key = (rk_rand(&seed) % krange) * 2u | (rk_rand(&seed) & 1u);
            scs[i] = rk_rand(&seed) % srange;
            skip[i] = (uint8_t) (rk_rand(&seed) % 8u == 0);
        }
        for (uint32_t i = n; i > 1; i--) {   /* (the arena's order is not the blocks' order) */
            uint32_t r = rk_rand(&seed) % i;
            uint16_t s = order_bi[i - 1]; order_bi[i - 1] = order_bi[r]; order_bi[r] = s;
        }
        uint32_t cap = caps[t % (sizeof caps / sizeof caps[0])];
        uint32_t na = rank_old(a, cap, n, scs, skip, order_bi, blocks), nb = 0;
        for (uint32_t k = 0; k < n; k++)
            if (!skip[k]) jit_rank_push(b, &nb, cap, scs[k], k, order_bi, blocks);
        jit_rank_finish(b, nb, order_bi, blocks);
        trials++;
        full += na == cap;
        for (uint32_t i = 1; i < na; i++)
            dup_pairs += a[2 * i] == a[2 * i - 2] && blocks[a[2 * i + 1]].key == blocks[a[2 * i - 1]].key;
        if (na != nb || memcmp(a, b, 8u * na)) {
            bad++;
            if (bad < 4) printf("    rank differs: trial %u n %u cap %u: %u / %u entries\n", t, n, cap, na, nb);
        }
    }
    CHECK_EQ_U32(bad, 0);
    CHECK(full >= 300);
    CHECK(dup_pairs > 0);   /* (equal (score, key) pairs were in the lists: their order is the old one's too) */
    printf("  count ranking: bounded heap against the insertion ranking: %u random inputs (%u full), equal (score, key) "
           "neighbours %u, differ %u\n", trials, full, dup_pairs, bad);
}

/* boot-heat: jit.c jit_heat_tick's per-CPU part (jit_heat_poll, jit_heat_due_of) for two CPUs, no count started:
 * frames from..to, a tick whenever a CPU is due (and at least every 60 frames), per[c] unseen C dispatches a frame;
 * returns the frame CPU 0 decided to count at (0 = none) and its sample then */
static uint32_t heat_two(struct jit_cpu *j, uint32_t from, uint32_t to, const uint32_t per[2], uint32_t *unseen)
{
    uint32_t due = from;
    for (uint32_t f = from; f <= to; f++) {
        if ((int32_t) (f - due) >= 0) {
            due = f + 60u;
            for (int c = 0; c < 2; c++) {
                uint32_t u = (j[c].heat_held ? j[c].heat_frz : j[c].heat_sample)[0];
                if (jit_heat_poll(&j[c], f, 3840)) {
                    if (c == 0) { *unseen = u; return f; }
                    j[c].heat_next = f + 960u;   /* (stands for CPU 1's count: its next decision later) */
                    jit_heat_window(&j[c], f);
                }
                uint32_t d = jit_heat_due_of(&j[c]);
                if ((int32_t) (d - due) < 0) due = d;
            }
        }
        for (int c = 0; c < 2; c++) j[c].heat_sample[0] += per[c];
    }
    return 0;
}

static void heat_boot_checks(void)
{
    static struct jit_cpu j[2];
    /* 1. The window is the CPU's own. From boot Platinum's ARM7 polled at frames 4 mod 60, its ARM9 decided at
     * 1446, 1506, ... (6 mod 60): every ARM7 tick reset both samples, so the ARM9 decided on 2 frames of dispatches
     * (15 unseen at 1506) and a refresh of the ARM7 that moved its ticks to 6 mod 60 gave the ARM9 60 frames (199) and
     * an extra count. Now CPU 0 decides on the same 60 frames whatever CPU 1's phase. */
    static const uint32_t per[2] = { 3u, 1u };
    uint32_t first = 0, first_u = 0;
    for (uint32_t ph = 0; ph < 60; ph += 7) {
        memset(j, 0, sizeof j);
        j[0].heat_gap = 960; j[0].heat_next = 1446; jit_heat_window(&j[0], 486);
        j[1].heat_gap = 480; j[1].heat_next = 1384 + ph; jit_heat_window(&j[1], 1324 + ph);
        uint32_t u = 0, at = heat_two(j, 486, 2000, per, &u);
        if (!ph) { first = at; first_u = u; }
        CHECK(at == first && u == first_u);
    }
    CHECK(first == 1446 && first_u == 180);   /* 60 frames x 3 (the old reset at every tick: 6 at phase 2, no count) */
    /* 2. A stable CPU (fewer than 128 unseen a window) is not counted, whatever the other's schedule */
    static const uint32_t few[2] = { 2u, 50u };
    for (uint32_t ph = 0; ph < 60; ph += 11) {
        memset(j, 0, sizeof j);
        j[0].heat_gap = 960; j[0].heat_next = 1446; jit_heat_window(&j[0], 486);
        j[1].heat_gap = 480; j[1].heat_next = 1384 + ph; jit_heat_window(&j[1], 1324 + ph);
        uint32_t u = 0;
        CHECK(heat_two(j, 486, 4000, few, &u) == 0);
        CHECK(j[0].heat_gap == 960);   /* (a deferral never doubles the gap) */
    }
    /* 3. The other CPU's count: its C driver's dispatches are not this CPU's sample, and its end leaves this CPU's
     * zone, schedule and arming as they were */
    memset(j, 0, sizeof j);
    j[0].zone_base = 0x1000; j[0].zone_end = 0x1000 + 32960; j[0].zone_used = 30892; j[0].norder = 4021;
    j[0].heat_gap = 480; j[0].heat_next = 964; jit_heat_window(&j[0], 486);
    j[0].heat_sample[0] = 40; j[0].heat_sample[1] = 900;
    static struct jit_cpu before;
    before = j[0];
    jit_heat_hold(&j[0]);                       /* CPU 1's count starts */
    j[0].heat_sample[0] += 5000;                /* ARM9 through the C driver for two frames */
    CHECK(!jit_heat_needed(&j[0], 3840));       /* (5,040 unseen would have counted) */
    jit_heat_release(&j[0]);                    /* CPU 1's count ends */
    CHECK(!memcmp(&before, &j[0], sizeof before));
    jit_heat_hold(&j[0]);
    jit_heat_window(&j[0], 500);                /* a window that opens during the other's count starts at its end */
    j[0].heat_sample[1] += 77;
    jit_heat_release(&j[0]);
    CHECK(j[0].heat_sample[0] == 0 && j[0].heat_sample[1] == 0 && !j[0].heat_held);
    j[1].heat_on = 1;                           /* a CPU counting itself is not held (its union is the ranking) */
    jit_heat_hold(&j[1]);
    CHECK(!j[1].heat_held);
    /* 4. A sparse count followed by growth: one refresh (Platinum's ARM7: 1,732 of 16,384 bytes at frame 4, 1,334
     * blocks and 1,192 links by frame 544), none without growth or for a zone a quarter full, none after the refresh */
    struct jit_cpu *a = &j[1];
    memset(a, 0, sizeof *a);
    a->zone_base = 0x1000; a->zone_end = 0x1000 + 16384; a->zone_used = 1732;
    a->norder = 20; a->s.links = 26; a->heat_sparse = 1; a->heat_order = 20; a->heat_links = 26;
    a->heat_gap = 480; a->heat_next = 484; jit_heat_window(a, 4);
    CHECK(jit_heat_poll(a, 484, 3840) == 0 && a->heat_next == 544);   /* no growth yet: deferred */
    a->norder = 1334; a->s.links = 147;
    CHECK(jit_heat_poll(a, 544, 3840) == 0);                          /* blocks without links: not yet */
    a->s.links = 1192;
    a->zone_used = 4096;
    CHECK(jit_heat_poll(a, 604, 3840) == 0);                          /* a quarter full: not sparse */
    a->zone_used = 1732;
    CHECK(jit_heat_poll(a, 664, 3840) == 1 && a->heat_sparse == 2);   /* the refresh */
    a->heat_sparse = 0;                                               /* (jit_heat_end after a refresh) */
    a->heat_next = 1626; jit_heat_window(a, 666); a->norder = 3000; a->s.links = 3000;
    CHECK(jit_heat_poll(a, 1626, 3840) == 0);                         /* never a second one */
}

/* review-sram1 N4: the JIT asks whether its zone is moved again after every change of the mappings. At sram=2 a state
 * save whose map-up afterwards is refused (sram_test_flags 1: the verification fails) leaves both zones in normal
 * memory: no count after it. Three runs of rockwrestler with a count every 60 frames: to frame 100 (A); to 100, that
 * save, to 400 (B); the same save made again without the refusal (C). B counts what A counts; C counts more. */
static void sram_heat_checks(void)
{
    extern uint32_t nds_jit_heat_maxgap;
    const char *rom = ROMS "rockwrestler.nds";
    uint64_t c[3][3];
    if (sizeof(void *) != 4) return;
    if (rom_flat_open(rom)) { printf("  rockwrestler.nds: not found, skipped\n"); return; }
    for (int r = 0; r < 3; r++) {
        keys_parse("");
        defaults();
        nds_sram = 2;
        nds_jit_heat_maxgap = 60;
        uint64_t c9 = jit_totals()[JT_COUNTS9], c7 = jit_totals()[JT_COUNTS7], fr = jit_totals()[JT_FRAME_READS];
        nds_options_t opt = { FE_API_VERSION, NDS_OPT_AUDIO | NDS_OPT_JIT, 0, 0 };
        CHECK(nds_core_open(&opt) == 0);
        latch(0);
        CHECK(nds_core_run(100) == 100);
        CHECK(sram_arena_on() && sram_level() == 2);
        if (r) {
            sram_test_flags = r == 1 ? 1u : 0u;
            CHECK(nds_core_state_save("build/tests/" TGT "jit_det_heat.state") == 0);
            sram_test_flags = 0;
            CHECK(r == 1 ? !sram_arena_on() : sram_arena_on());
            CHECK(nds_core_run(400) == 400);
        }
        nds_core_close();
        sram_quit();
        sram_test_reset_run();
        c[r][0] = jit_totals()[JT_COUNTS9] - c9;
        c[r][1] = jit_totals()[JT_COUNTS7] - c7;
        c[r][2] = jit_totals()[JT_FRAME_READS] - fr;
    }
    printf("  sram=2 counts ARM9 / ARM7 / frame reads: to frame 100 %llu / %llu / %llu; a refused remap there, to 400 "
           "%llu / %llu / %llu; the remap made, to 400 %llu / %llu / %llu\n",
           (unsigned long long) c[0][0], (unsigned long long) c[0][1], (unsigned long long) c[0][2],
           (unsigned long long) c[1][0], (unsigned long long) c[1][1], (unsigned long long) c[1][2],
           (unsigned long long) c[2][0], (unsigned long long) c[2][1], (unsigned long long) c[2][2]);
    CHECK(c[0][0] >= 1 && c[0][1] >= 1);              /* (level 2 moves both zones: both count) */
    CHECK(c[1][0] == c[0][0] && c[1][1] == c[0][1]);   /* no count after the refused remap */
    CHECK(c[1][2] <= c[0][2] + 2);                     /* and the frame is not read for the schedule any more */
    CHECK(c[2][0] > c[0][0] && c[2][1] > c[0][1]);     /* (with the remap made the counts go on) */
    nds_jit_heat_maxgap = 3840;
    nds_sram = 0;
    rom_flat_close();
}

void suite_run(void)
{
    extern int jit_selftest(void);
    extern uint32_t jit_selftest_mask(void);
    arena_start_checks();
    sram_io_checks();
    sram_rows_checks();
    core_tail_checks();
    heat_policy_checks();
    heat_rank_checks();
    heat_boot_checks();
    sram_heat_checks();
    CHECK(jit_selftest() == 1);   /* the calculator's start-up check: code runs from the arena, patches are seen */
    /* review-jit-hw finding 3: the mask (0 = every check held: per-line and whole-cache rewrites, the stubs' copy
     * entered, a TLB stub, the exit and the hit with registers, flags, CPSR bits 26:24 and the budget kept) */
    for (int k = 0; k < 3; k++) CHECK_EQ_U32(jit_selftest_mask(), 0);
#ifdef __arm__
    {   /* and it sees what it is there to see: each injected fault sets its bit (under qemu the caches cannot fail,
         * so the faults are made in the words themselves) */
        extern uint32_t jit_selftest_inject;
        static const uint32_t inj[6] = { 1, 2, 4, 8, 16, 32 }, want[6] = { 0x002, 0x018, 0x080, 0x400, 0x800, 0x1000 };   /* (2: the
                                                       * guard then the new second word: wrong, or stale; 16: stage 3's
                                                       * patch; 32: stage 4, a C path reached in part 3: before
                                                       * review-jit3-hw finding 2's fix a call through 0, SIGSEGV) */
        extern uint32_t jit_selftest_stale, jit_selftest_part3;
        for (int k = 0; k < 6; k++) {
            jit_selftest_inject = inj[k];
            uint32_t p3 = jit_selftest_part3, m = jit_selftest_mask();
            CHECK((m & want[k]) != 0);
            if (!(m & want[k])) printf("  self-test inject %u: mask %04x\n", inj[k], m);
            /* review-jit2-hw finding 1: after a failed round A or B the stub round trip (part 3) does not run */
            CHECK_EQ_U32(jit_selftest_part3 - p3, k < 2 ? 0u : 1u);
        }
        jit_selftest_inject = 0;
        CHECK_EQ_U32(jit_selftest_mask(), 0);
        /* ... and no stale half line of part 3 can hang it: each half line of the stubs' copy and of the window in turn
         * keeps its guard words (for the window also round B's `bx lr` guards: the refill did not reach the fetch
         * either); the test must come back each time, with a mask where the line runs on the way */
        uint32_t nst = ((jit_stubs_bytes + 31) & ~31u) / 16, nwin = 80 / 4, ran = 0, bad = 0;
        uint32_t ld = (uint32_t) ((uintptr_t) &stub9_ld32_load - (uintptr_t) stub_enter) / 16;
        for (uint32_t h = 0; h < nst + nwin; h++)
            for (uint32_t v = 0; v < (h < nst ? 1u : 2u); v++) {
                jit_selftest_stale = (h + 1) | v << 16;
                uint32_t m = jit_selftest_mask();
                ran++;
                int must = h < 3 || h == ld || h == nst + 1 || h == nst + 2;   /* stub_enter, the load, the block */
                if (must && !m) { bad++; printf("  self-test stale half line %u (%u): mask 0\n", h, v); }
            }
        jit_selftest_stale = 0;
        CHECK(bad == 0);
        CHECK(ran == nst + 2 * nwin);
        CHECK_EQ_U32(jit_selftest_mask(), 0);
        printf("  self-test: %u stale half lines of part 3 returned\n", ran);
    }
#endif
    {
        char path[256];
        snprintf(path, sizeof path, ROMS "%s", scenes[0].rom);
        api_checks(path);
    }
    if (check_argc <= 1) flag_checks();   /* (not in the plugin's short/selftest runs) */
    /* `short` (tools/cpu/jit_stale.sh under the ARM926 plugin, where the whole suite takes hours): rockwrestler only */
    unsigned nsc = check_argc > 1 && !strcmp(check_argv[1], "short") ? 1 : sizeof scenes / sizeof scenes[0];
    if (check_argc > 1 && !strcmp(check_argv[1], "selftest")) nsc = 0;   /* the self-test and the API checks alone */
    for (unsigned i = 0; i < nsc; i++) {
        char path[256];
        snprintf(path, sizeof path, ROMS "%s", scenes[i].rom);
        if (rom_flat_open(path)) { printf("  %s: not found, skipped\n", scenes[i].rom); continue; }
        keys_parse(scenes[i].keys);
        uint32_t F = scenes[i].frames;
        save_at[0] = F / 3; save_at[1] = 2 * F / 3 + 7;
        /* the oracle: the slice-mode interpreter */
        defaults(); nds_cpu_jit = 0;
        save_path[0] = "build/tests/" TGT "jit_det_i0.state"; save_path[1] = "build/tests/" TGT "jit_det_i1.state";
        CHECK(run(F, 0) == 0);
        memcpy(ref, hashes, sizeof ref);
        uint32_t a_h = audio_h, a_n = audio_n;
        /* (M7: 7 and 8 with the SRAM mover on, the ARM9 arena's first pages and the hot stretch remapped: on the simulated
         * MMU under qemu, off on the 64-bit PC build; 8 with the 64 KB arena, so flushes rewrite the mapped pages) */
        /* (M7 level 2: 9 and 10 the same at level 2: 35 pages, the dynamic mapping in 5 megabytes) */
        /* (zone14: 11 and 12 as 9 and 10 with a count every 60 frames and the ARM7's zone lent to the ARM9's and taken
         * back every 25 frames (on the ARM build; the PC build never lends): the same frames and PCM, and the mover's
         * calls and pages at every frame those of 9 and 10, which never lend) */
        /* (cpu-stubs P4: 13 and 14 as 9 (sram=2) with a count every 60 frames and the first-level lookaside emptied at
         * every frame's end, 13 with the second level, 14 without: the same frames and PCM; 13's misses served by the
         * second level on the ARM build, none in 14 and 2) */
        static const char *const names[15] = { "jit", "64 KB arena", "no lookaside", "no links", "3-record blocks", "64-block cache",
                                               "C slice loops", "sram=1", "sram=1 64 KB arena", "sram=2", "sram=2 64 KB arena",
                                               "sram=2 lent zone", "sram=2 64 KB arena lent zone", "lookaside dropped",
                                               "lookaside dropped, no second level" };
        int ok[15], st_ok = 1, st_same = 1;
        uint64_t la2[15];
        uint64_t flushes = 0, blocks = 0, lends[2] = { 0, 0 }, unlends[2] = { 0, 0 };
        uint64_t sdk[2] = { 0, 0 };   /* (integ/r3: intrinsic blocks made in the lent-zone configs) */
        static uint32_t tref[2][MAXF];
        int trace_same[2] = { 1, 1 };
        for (int k = 0; k < 15; k++) {
            defaults();
            if (k >= 13) la_drop = 1;
            if (k == 14) nds_jit_la2 = 0;
            nds_jit_drv = k == 6 ? 0 : 1;   /* stage 2: the slice loops in assembler (k < 6) against the C ones */
            if (k == 1 || k == 8 || k == 10 || k == 12) nds_jit_arena_kb = 64;
            if (k >= 11) nds_jit_heat_maxgap = 60;
            if (k == 11 || k == 12) lend_period = 25;
            nds_sram = k >= 9 ? 2 : k >= 7;
            if (k == 9) sram_quit();   /* (the hot stretch's level follows the switch at the next start) */
            if (k == 2) nds_jit_lookaside = 0;
            if (k == 3) nds_jit_link = 0;
            if (k == 4) nds_jit_max_recs = 3;
            if (k == 5) nds_cpu_cache_blocks = 64;
            /* stage 6 (review-jit6-hw findings 1 and 2): with sram=1 both arenas get a zone, but the mover (level 1) moves
             * the ARM9 arena's pages alone: only the ARM9 counts; with the mover off no CPU may count, and the frame
             * counter is never read for the counts' schedule */
            if (k == 7) nds_jit_zone_pages[1] = 2;
            save_path[0] = k ? 0 : "build/tests/" TGT "jit_det_j0.state"; save_path[1] = k ? 0 : "build/tests/" TGT "jit_det_j1.state";
            uint64_t f0 = jit_totals()[JT_FLUSHES], b0 = jit_totals()[JT_BLOCKS], c90 = jit_totals()[JT_COUNTS9],
                     c70 = jit_totals()[JT_COUNTS7], fr0 = jit_totals()[JT_FRAME_READS];
            uint64_t l0 = jit_totals()[JT_LENDS], u0 = jit_totals()[JT_UNLENDS];
            uint64_t s0 = jit_totals()[JT_SDK], q0 = jit_totals()[JT_LA2];
            memset(trace, 0, sizeof trace);
            lend_told = 0;
            CHECK(run(F, 0) == 0);
            ok[k] = same(0, F) && audio_h == a_h && audio_n == a_n;
            CHECK(ok[k]);
            la2[k] = jit_totals()[JT_LA2] - q0;
            if (k == 2 || k == 14) CHECK(la2[k] == 0);   /* (no lookaside; the second level switched off) */
            if (k == 13) CHECK(sizeof(void *) != 4 || la2[k] > 0);
            if (k == 9 || k == 10) memcpy(tref[k - 9], trace, sizeof trace);
            if (k >= 13) nds_jit_heat_maxgap = 3840;
            if (k == 11 || k == 12) {
                lends[k - 11] = jit_totals()[JT_LENDS] - l0; unlends[k - 11] = jit_totals()[JT_UNLENDS] - u0;
                sdk[k - 11] = jit_totals()[JT_SDK] - s0;
                CHECK(nds_jit_sdk == JSDK_ALL);
                trace_same[k - 11] = !memcmp(trace, tref[k - 11], sizeof trace) && (sizeof(void *) != 4 || trace[F - 1] != 0);
                CHECK(trace_same[k - 11]);
                CHECK(lend_told >= F / 25 - 1);
                /* (the ARM build lends at every wish of 1 and takes back at every 0 after it; the PC build never) */
                CHECK(sizeof(void *) != 4 ? lends[k - 11] == 0 : lends[k - 11] >= 2 && unlends[k - 11] >= 1 && lends[k - 11] - unlends[k - 11] <= 1);
                /* (the 2 MB arena: the ARM9 counts again while lent; the 64 KB one flushes about every frame on delve,
                 * each flush cutting a count short) */
                CHECK(jit_totals()[JT_COUNTS9] - c90 >= (sizeof(void *) == 4 && F >= 200 && k == 11 ? 2u : 0u));
                lend_period = 0;
                nds_jit_heat_maxgap = 3840;
            }
            if (k >= 7) {
                /* the mover ran and put everything back (the 64-bit PC build: it said why it did not) */
                /* (the arena's mapping went with the close; the hot stretch's stays until the program quits) */
                /* (fe/polish1 found the arena's mapping refused when its first 8 KB lay across a megabyte; jit.c
                 * jit_arena_start now keeps them in one: the mapping is required again) */
                if (k == 7) {
                    uint64_t c9 = jit_totals()[JT_COUNTS9] - c90, c7 = jit_totals()[JT_COUNTS7] - c70;
                    printf("  %s sram=1: hot-zone counts ARM9 %llu, ARM7 %llu\n", scenes[i].rom, (unsigned long long) c9,
                           (unsigned long long) c7);
                    CHECK_EQ_U32((uint32_t) c7, 0);   /* (its zone is in normal memory) */
                    CHECK(sizeof(void *) != 4 || F < 40 || c9 >= 1);
                }
                CHECK(sizeof(void *) != 4 ? strstr(sram_state(), "off (not a 32-bit build)") != 0
                      : k < 9 ? strstr(sram_state(), "hot stretch on: 28 KB") != 0 && strstr(sram_state(), "arena was on (8 KB") != 0
                              : strstr(sram_state(), "hot stretch on: ") != 0 &&
                                atoi(strstr(sram_state(), "hot stretch on: ") + 16) >= 56 &&   /* (up to 64 KB: hot_sections.ld
                                * is 64 KB at the calculator build's sizes; this build's code is a little smaller) */
                                strstr(sram_state(), "(level 2)") != 0 && strstr(sram_state(), ", level 2), put back") != 0);
                if (sizeof(void *) == 4 && k >= 9) {   /* level 2's dynamic mapping: at least 14 of its 19 pages taken */
                    const char *w = strstr(sram_state(), "arena was on (");
                    CHECK(w && atoi(w + 14) >= (k == 10 || k == 12 ? 40 : 56));   /* (a 64 KB arena: its zone is at most half) */
                }
                CHECK(!sram_arena_on());
                if (k == 8 || k == 10 || k == 12 || k == 14) {   /* (cpu-stubs P4: 14 the last, as 12 was) */
                    sram_quit();
                    CHECK(sizeof(void *) != 4 || strstr(sram_state(), k == 8 ? "hot stretch was on (28 KB" : ", level 2), put back") != 0);
                    CHECK(!sram_active());
                }
                nds_sram = 0;
            }
            CHECK(jit_totals()[JT_BLOCKS] > b0);            /* the JIT did run */
            if (k < 7) CHECK(jit_totals()[JT_FRAME_READS] == fr0);   /* (no CPU may count: the frame is not read) */
            if (k == 0) blocks = jit_totals()[JT_BLOCKS] - b0;
            if (k == 1) { flushes = jit_totals()[JT_FLUSHES] - f0; CHECK(flushes > 0 || blocks < 1500); }   /* (rockwrestler's code fits) */
        }
        save_path[0] = save_path[1] = 0;
        st_same = files_equal("build/tests/" TGT "jit_det_i0.state", "build/tests/" TGT "jit_det_j0.state") &&
                  files_equal("build/tests/" TGT "jit_det_i1.state", "build/tests/" TGT "jit_det_j1.state");
        CHECK(st_same);
        int st_unint = 1;
        static uint32_t ref0[MAXF][2];
        memcpy(ref0, ref, sizeof ref0);
        for (int k = 0; k < 2; k++) {
            const char *sf = k ? "build/tests/" TGT "jit_det_j1.state" : "build/tests/" TGT "jit_det_j0.state";
            defaults(); nds_cpu_jit = 0;
            CHECK(run(F, sf) == 0);
            st_unint &= same(save_at[k] + 1, F);
            memcpy(ref, hashes, sizeof ref);
            uint32_t l_h = audio_h, l_n = audio_n;
            defaults();
            CHECK(run(F, sf) == 0);
            st_ok &= same(save_at[k] + 1, F) && audio_h == l_h && audio_n == l_n;
            memcpy(ref, ref0, sizeof ref);
        }
        CHECK(st_ok);
        printf("  %-18s %u frames, %llu blocks:", scenes[i].rom, F, (unsigned long long) blocks);
        for (int k = 0; k < 15; k++) printf(" %s %s;", names[k], ok[k] ? "equal" : "DIFFERS");
        printf(" second-level hits: jit %llu, lookaside dropped %llu, switched off %llu;", (unsigned long long) la2[0],
               (unsigned long long) la2[13], (unsigned long long) la2[14]);
        printf(" lent zone: lends %llu / %llu, returns %llu / %llu, the mover's calls and pages %s / %s;",
               (unsigned long long) lends[0], (unsigned long long) lends[1], (unsigned long long) unlends[0],
               (unsigned long long) unlends[1], trace_same[0] ? "the same" : "DIFFER", trace_same[1] ? "the same" : "DIFFER");
        printf(" sdk-leaf on, intrinsic blocks %llu / %llu;", (unsigned long long) sdk[0], (unsigned long long) sdk[1]);
        printf(" (%s)", sram_state());
        printf(" %llu flushes with 64 KB; states at %u/%u %s, runs from them %s the interpreter's (%s the uninterrupted run)\n",
               (unsigned long long) flushes, save_at[0], save_at[1], st_same ? "byte-identical" : "DIFFER", st_ok ? "equal" : "DIFFER from",
               st_unint ? "and" : "which differ from");
        rom_flat_close();
    }
    nds_cpu_jit = 0; nds_cpu_slices = 0;
}
