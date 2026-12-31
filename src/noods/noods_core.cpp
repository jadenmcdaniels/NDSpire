/* The "core provides" half of fe_api.h on top of NooDS (WI-2). One Core object, heap allocated, no exceptions.
 * Frame loop: runCore() until the GPU reports a finished frame (runCore also returns on halt/unhalt, core.cpp
 * updateRun), then fe_vblank. Output M1: the internal RGB6 frames; rgb565 stays NULL. */
#include <new>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "core/core.h"
#include "fe_api.h"
#include "devices.h"
#include "core/hle/snd_hle.h"
#include "../prof/prof.h"
#include "../core/sram/core_stack.h"   /* perf/core-stack: the core's own stack */

#ifdef V35_POOL
#include "../core/jit/v35_pool.h"
#endif

static Core *g_core;
#ifdef NDS_CPU_BLOCK
#include "../core/cpu/cpu_select.h"
// nds4nspire M3a block interpreter (src/core/cpu/interp_glue.cpp); lockstep runs NooDS's interpreter on g_shadow
int blk_attach(Core *core);
void blk_detach(Core *core);
void blk_sync_out(Core *core);
void blk_sync_in(Core *core);
int blk_lockstep_runcore(Core *blk, Core *ref);
int blk_jit_lockstep_runcore(Core *jit, Core *shadow);   /* M4 JIT lockstep (jitlock=1) */
void blk_jit_summary(Core *core);
extern int nds_mem_log;                                 /* M7 sram1: headless memlog=1 */
extern "C" void nds_mem_map_log(void *core);
int blk_jit_info(Core *core, nds_jit_info_t *out);
int blk_jit_zone(Core *core, uint32_t *used, uint32_t *size);
#include "../core/jit/jit.h"
#include "../core/jit/jit_config.h"
#include "../core/sram/sram.h"
static Core *g_shadow;
static int g_lockstep_failed;
static uint32_t g_frames_start;
#endif
/* FE_API 5 (review-usbdrive2 N2): a state load whose read failed after the machine was partly read over: the core is
 * dead (nds_core_run runs nothing) until the next open, reset or whole load */
static int g_damaged;
static uint32_t g_frames;
static uint32_t g_keys, g_touch_x, g_touch_y;
static int g_touch_down;
static noods_save_db_fn g_save_db;
static uint32_t g_opt_flags; /* the options of nds_core_open, for nds_core_reset */
/* dec05 twod: the turn targets (devices.h nds_core_set_turn), handed to the Gpu with the video settings before each
 * frame (push_video); off again at every open, reset and close */
static uint16_t *g_turn[2];
static uint32_t g_turn_pitch[2];
#ifdef NDS_CPU_BLOCK
/* FE_API 4 NDS_OPT_JIT: nds_cpu_slices / nds_cpu_jit as they were before the first open with the flag (g_jit_saved
 * 0: none such open since the last one without it); an open without the flag puts them back */
static int g_jit_saved, g_jit_was, g_slices_was;
#endif

extern "C" size_t arena_used_bytes(void) __attribute__((weak));

extern "C" void nds_core_set_save_db(nds_save_db_fn fn) { g_save_db = fn; }
extern "C" void noods_set_save_db(noods_save_db_fn fn) { nds_core_set_save_db(fn); }
extern "C" int32_t noods_save_db_lookup(const uint8_t *header, uint32_t rom_size)
{
    /* (perf/core-stack: a frontend callback, on the OS's stack when the core's runs; the open calls it, from there) */
    return g_save_db ? CS_OS2(int32_t, g_save_db, header, rom_size) : -1; /* the stub until WI-5 */
}
/* integ/r7: g_core's tail, exactly: the rows block at the first page boundary after the machine (devices.h
 * noods_rows_block), then the stack. new_core puts `events` at a page boundary, so the machine ends
 * (sizeof(Core) - offsetof(Core, events)) % 4096 bytes into its page in every build; the 4 KB the tail kept for any
 * position (NOODS_CORE_TAIL) is cut to the bytes up to the next boundary (528 on the ARM builds of integ/r7) */
static constexpr size_t kCoreTail = (4096u - (sizeof(Core) - offsetof(Core, events)) % 4096u) % 4096u + NOODS_ROWS_BYTES +
                                    NOODS_STACK_BYTES;
static_assert(kCoreTail <= NOODS_CORE_TAIL && kCoreTail >= NOODS_ROWS_BYTES + NOODS_STACK_BYTES, "g_core's tail");
extern "C" uint32_t noods_sizeof_core(void) { return (uint32_t) (sizeof(Core) + kCoreTail + NOODS_CORE_ALIGN); }
extern "C" uint32_t nds_core_sizeof(void) { return noods_sizeof_core(); }
extern "C" uint32_t nds_core_blk_heap_bytes_for(int jit)
{
#ifdef NDS_CPU_BLOCK
    return nds_cpu_block ? blk_heap_bytes_for(jit) : 0;
#else
    (void) jit;
    return 0;
#endif
}
extern "C" uint32_t nds_core_jit_heap_bytes(void)
{
#ifdef NDS_CPU_BLOCK
    return nds_cpu_block ? nds_jit_heap_bytes() : 0;
#else
    return 0;
#endif
}
extern "C" void nds_core_jit_arena_sizes(uint32_t *arm9, uint32_t *arm7, uint32_t *extra)
{
#ifdef NDS_CPU_BLOCK
    if (arm9) *arm9 = JIT_ARENA9_KB * 1024u;
    if (arm7) *arm7 = JIT_ARENA7_KB * 1024u;
    if (extra) *extra = JIT_ARENA_EXTRA;
#else
    if (arm9) *arm9 = 0;
    if (arm7) *arm7 = 0;
    if (extra) *extra = 0;
#endif
}
extern "C" uint32_t nds_core_r3d_arena_bytes(void) { return R3DF_ARENA_DEFAULT; }
extern "C" const char *nds_core_r3d_mode_text(void)
{
    if (nds_r3d_mode == R3D_MODE_FAST) return r3df_ready() ? "FAST" : "FAST (NO ARENA: EXACT)";
    return nds_r3d_mode == R3D_MODE_EXACT ? "EXACT" : "ORACLE";
}
extern "C" int nds_geom_lazy __attribute__((weak));
extern "C" void nds_core_set_geom_lazy(int on)
{
    if (&nds_geom_lazy) nds_geom_lazy = on ? 1 : 0;
}
/* dec12-harvest: the display-list cache with its culling, joining and write watch (gpu_3d.cpp), the JIT's one-call GXFIFO
 * store (nds_gx32), and the idle and running H-blank replay (irq_memo_glue.h: a build without the block interpreter has
 * none) */
extern "C" { extern int nds_dlcache, nds_dlcull, nds_gx32, nds_dlcoal, nds_dlwatch, nds_memo_x __attribute__((weak)); }
extern "C" void nds_core_set_speedups(int on)
{
    nds_dlcache = nds_dlcull = nds_gx32 = nds_dlcoal = nds_dlwatch = on ? 1 : 0;
    if (&nds_memo_x) nds_memo_x = on ? 7 : 0;
}
extern "C" void nds_core_set_sound_driver(int mode) { nds_snd_hle = mode; }
extern "C" int nds_core_sound_driver(void) { return nds_snd_hle; }
static_assert((int) NDS_SOUND_WHY_NONE == (int) SND_WHY_NONE &&
              (int) NDS_SOUND_WHY_INIT == (int) SND_WHY_INIT &&
              (int) NDS_SOUND_WHY_RESUMED == (int) SND_WHY_RESUMED &&
              (int) NDS_SOUND_WHY_TRAILER == (int) SND_WHY_TRAILER &&
              (int) NDS_SOUND_WHY_WAIT == (int) SND_WHY_WAIT &&
              (int) NDS_SOUND_WHY_UNKNOWN == (int) SND_WHY_UNKNOWN &&
              (int) NDS_SOUND_WHY_NO_RESUME == (int) SND_WHY_NO_RESUME &&
              (int) NDS_SOUND_WHY_FAIL == (int) SND_WHY_FAIL &&
              (int) NDS_SOUND_WHY_HANDOFF == (int) SND_WHY_HANDOFF &&
              (int) NDS_SOUND_WHY_NO_FAST == (int) SND_WHY_NO_FAST,
              "the kinds of nds_core_sound_driver_why are snd_hle.h's, in its order");
extern "C" uint32_t nds_core_sound_driver_why(uint32_t out[4]) { return nds_snd_hle_why(out); }
extern "C" int nds_spu_ring_fail;
extern "C" void *(*interp_calloc_hook)(size_t n, size_t size) __attribute__((weak));
extern "C" int nds_core_test_no_memory(void *(*alloc)(size_t n, size_t size), int ring_fails)
{
    if (&interp_calloc_hook) interp_calloc_hook = alloc;
    nds_spu_ring_fail = ring_fails;
    return 0;
}
extern "C" uint64_t nds_spu_mixed_samples __attribute__((weak));
extern "C" uint64_t nds_core_spu_mixed_samples(void)
{
    return &nds_spu_mixed_samples ? nds_spu_mixed_samples : 0;
}
#ifndef NDS_CPU_BLOCK
extern "C" uint32_t blk_heap_bytes(void) { return 0; }   /* no block interpreter in CPU=noods builds */
extern "C" uint32_t blk_heap_bytes_for(int jit) { (void) jit; return 0; }
extern "C" int nds_jit_selftest(void) { return 0; }
extern "C" uint32_t nds_jit_selftest_mask(void) { return NDS_JIT_NOT_BUILT; }   /* no JIT in this build (review-fejit2 N4) */
extern "C" uint32_t nds_jit_heap_bytes(void) { return 0; }
extern "C" void nds_core_set_log(nds_log_fn fn) { (void) fn; }
extern "C" int nds_jit_info(nds_jit_info_t *out) { memset(out, 0, sizeof *out); return -1; }
extern "C" int nds_jit_zone(uint32_t *used, uint32_t *size) { used[0] = used[1] = size[0] = size[1] = 0; return -1; }
extern "C" const char *nds_jit_fatal_text(void) { return ""; }
#endif
extern "C" uint32_t noods_heap_highwater(void) { return arena_used_bytes ? (uint32_t) arena_used_bytes() : 0; }
extern "C" uint32_t nds_core_heap_highwater(void) { return noods_heap_highwater(); }

extern "C" uint32_t noods_dbg_read(int arm7, uint32_t address, int size, int tcm)
{
    if (!g_core) return 0xFFFFFFFFu;
    switch (size) {
    case 1: return g_core->memory.read<uint8_t>(arm7 != 0, address, tcm != 0);
    case 2: return g_core->memory.read<uint16_t>(arm7 != 0, address, tcm != 0);
    case 4: return g_core->memory.read<uint32_t>(arm7 != 0, address, tcm != 0);
    }
    return 0xFFFFFFFFu;
}

extern "C" void noods_dbg_write(int arm7, uint32_t address, int size, uint32_t value, int tcm)
{
    if (!g_core) return;
    switch (size) {
    case 1: g_core->memory.write<uint8_t>(arm7 != 0, address, (uint8_t) value, tcm != 0); break;
    case 2: g_core->memory.write<uint16_t>(arm7 != 0, address, (uint16_t) value, tcm != 0); break;
    case 4: g_core->memory.write<uint32_t>(arm7 != 0, address, value, tcm != 0); break;
    }
}

extern "C" void noods_dbg_cp15(int cn, int cm, int cp, uint32_t value)
{
    if (g_core) g_core->cp15.write((uint8_t) cn, (uint8_t) cm, (uint8_t) cp, value);
}

/* A Core on zeroed memory (see nds_core_open); nullptr when the heap has no room for it. */
extern int nds_out565;                 /* gpu.cpp (draw5): FE_API 8 NDS_OPT_RGB565 for the cores built next */
extern "C" uint32_t nds_spu_silent_open; /* spu.cpp: FE_API 7 NDS_OPT_SPU_SILENT for the cores built next */
/* tail: bytes after the machine in its allocation (g_core: kCoreTail, freed with del_core; the shadows: 0, freed with
 * delete as before) */
/* raster-mem: 1 = the 3D raster's packed rows in the machine's rows block (devices.h noods_rows_block; r3df.h
 * r3df_set_rows), 0 = in the raster's line ring as before (headless r3drows=0, measurements: the picture is the same) */
extern "C" { int nds_r3d_rows = 1; }
static_assert(NOODS_ROWS_BYTES == R3DF_ROWS_BYTES, "the core's rows block is the raster's");
/* integ/r4 (raster-mem review note 1): the one Core with a tail and its length (devices.h noods_core_tail) */
static const void *g_tail_core;
static uint32_t g_tail_bytes;
extern "C" uint32_t noods_core_tail(const void *core) { return core && core == g_tail_core ? g_tail_bytes : 0u; }
/* perf/core-stack (measurements): headless corepad=N, the open machine's allocation N bytes longer (N rounded up to 8)
 * with the Core N bytes in, so the Core and its tail lie N bytes further on (the model's layout noise: DEVNOTES
 * "core-stack"); 0, the default, is the layout as before */
extern "C" { uint32_t nds_core_pad; }
static void *g_tail_raw;
/* perf/core-stack (after perf/sram-rank a67b2a9): g_core lies in its allocation (NOODS_CORE_ALIGN bytes longer; the
 * allocation's start kept for the free) so that its member `events` starts a 4 KB page: core.h's run from the
 * scheduler's members to Spu's first 0xb68 bytes is that one page (a level-2 data page of the on-chip SRAM mover); the
 * shadows (no tail) are allocated as before and freed with delete */
static_assert(sizeof(void *) != 4 || (offsetof(Core, globalCycles) < offsetof(Core, spu) &&
              offsetof(Core, events) < offsetof(Core, spu) && offsetof(Core, spu) + 0xb68u - offsetof(Core, events) <= 4096u),
              "32-bit builds (the mover's): from the scheduler's members to Spu's first 0xb68 bytes in one 4 KB page "
              "(core.h, perf/core-stack)");
/* Memory::ram (and VRAM/WRAM/BIOS) are at 4 KB offsets inside Memory, and new_core aligns `events` to 4 KB: keep
 * Memory aligned to a 32-byte ARM926 cache line relative to `events` (also satisfies the TLB's 8-byte alignment). */
static_assert(sizeof(void *) != 4 || (offsetof(Core, events) - offsetof(Core, memory)) % 32u == 0u,
              "32-bit builds: Memory must start on a 32-byte cache line relative to page-aligned events");
/* EXP-0116: what level 3 adds to the dynamic mapping (sram.c core_regions, after level 2's): the rows block's second page
 * (interp_glue.cpp sram_regions2 has the first), in the megabyte of the scheduler's page, which has its table already. Only
 * the open machine's (its tail). */
extern "C" int noods_sram_regions3(sram_region_t *out, int max)
{
    if (!g_core || !noods_core_tail(g_core) || max < 1) return 0;
    out[0] = { (uint32_t) (uintptr_t) noods_rows_block(g_core, sizeof(Core)) + 4096u, 4096u, 1u, 1u };
    return 1;
}
static Core *new_core(size_t tail = 0)
{
    const size_t pad = tail ? ((size_t) nds_core_pad + 7u) & ~(size_t) 7u : 0u;   /* (perf/core-stack: corepad) */
    void *raw = ::operator new(sizeof(Core) + tail + pad + (tail ? NOODS_CORE_ALIGN : 0u), std::nothrow);
    if (!raw) return nullptr;
    const uintptr_t ev = offsetof(Core, events);
    void *mem = tail ? (void *) ((((uintptr_t) raw + pad + ev + 4095u) & ~(uintptr_t) 4095u) - ev) : raw;
    memset(mem, 0, sizeof(Core) + tail);
    Core *c = new (mem) Core("/rom.nds");
    prof_wrap_tasks(c); /* fe/prof1: the tasks in their time buckets (nothing when profiling is off) */
    if (tail) { g_tail_core = c; g_tail_bytes = (uint32_t) tail; g_tail_raw = raw; }   /* (integ/r4: recorded, not assumed) */
    /* raster-mem: g_core's tail holds the rows block (the shadows have none and leave the raster's choice alone) */
    if (tail) {   /* (g_core: the only Core with a tail) */
        r3df_set_rows(nds_r3d_rows ? (void *) noods_rows_block(c, sizeof(Core)) : nullptr);
        /* perf/core-stack: the core's own stack (core_stack.h), painted; nds_core_run runs its frames on it
         * (integ/r7: unless headless corestack=0, nds_core_stack: then nothing is registered and the frames run on
         * the OS's stack) */
        if (nds_core_stack) cs_set((void *) noods_core_stack(c, sizeof(Core)), NOODS_STACK_BYTES);
    }
    return c;
}
static void del_core(Core *c)
{
    if (!c) return;
    /* raster-mem: the raster never draws into a freed block (back to its line ring until the next g_core) */
    if (r3df_rows() == (void *) noods_rows_block(c, sizeof(Core)))
        r3df_set_rows(nullptr);
    void *raw = c == g_tail_core ? g_tail_raw : (void *) c;   /* (perf/core-stack: corepad's allocation starts before it) */
    if (c == g_tail_core) { g_tail_core = nullptr; g_tail_bytes = 0; g_tail_raw = nullptr; }
    /* perf/core-stack: its stack unregistered before the allocation goes (never while a frame runs on it: open, close
     * and reset run between frames, on the OS's stack) */
    if (cs_lo == noods_core_stack(c, sizeof(Core))) cs_set(nullptr, 0);
    c->~Core();
    ::operator delete(raw);
}

extern "C" int nds_core_open(const nds_options_t *opt)
{
    if (!opt || opt->version != FE_API_VERSION) return -2;
    if (g_core) nds_core_close();
    g_damaged = 0;
    g_turn[0] = g_turn[1] = nullptr;   /* dec05 twod: no turn target until the frontend gives one */
#ifdef NDS_CPU_BLOCK
    /* FE_API 4: the JIT for this open (read by blk_attach here and at nds_core_reset, which so keeps the mode) */
    if (opt->flags & NDS_OPT_JIT) {
        if (!g_jit_saved) { g_jit_saved = 1; g_jit_was = nds_cpu_jit; g_slices_was = nds_cpu_slices; }
        nds_cpu_slices = 1;
        nds_cpu_jit = 1;
    } else if (g_jit_saved) {
        g_jit_saved = 0;
        nds_cpu_jit = g_jit_was;
        nds_cpu_slices = g_slices_was;
    }
#endif

    /* A single-threaded run with nothing to wait for, no files, no BIOS (HLE BIOS and generated firmware) */
    Settings::basePath = ".";
    Settings::directBoot = 1;
    Settings::romInRam = (opt->flags & NDS_OPT_ROM_STREAM) ? 0 : 1;
    Settings::fpsLimiter = 0;
    Settings::frameskip = 0;
    Settings::threaded2D = 0;
    Settings::threaded3D = 0;
    Settings::highRes3D = 0;
    Settings::screenGhost = 0;
    Settings::screenFilter = 0;
    Settings::emulateAudio = 1; /* as the baseline: with 0 the SPU never starts channels and games behave differently (frames diverge at MKDS frame 2091); Spu::getSamples is never called, so no buffer fills */
    Settings::audio16Bit = 1;
    Settings::arm7Hle = (opt->flags & NDS_OPT_HLE_ARM7) ? 1 : 0;
    Settings::saveDb = (opt->flags & NDS_OPT_SAVE_DB) ? 1 : 0;
    Settings::savesFolder = 0;
    Settings::statesFolder = 0;
    Settings::cheatsFolder = 0;
    Settings::ndsBios9Path = "./no-bios9.bin";
    Settings::ndsBios7Path = "./no-bios7.bin";
    Settings::ndsFirmPath = "./no-firmware.bin";
    Settings::gbaBiosPath = "./no-gba-bios.bin";

    /* Zeroed before construction: struct padding in the state (e.g. Gpu3D::savedPolygon's last byte) then never
     * carries what an earlier core left on the heap, so two runs' states compare byte for byte */
    if (opt->flags & NDS_OPT_R3D_FAST) nds_r3d_mode = R3D_MODE_FAST; /* FE_API 3; read by Gpu3DRenderer's constructor */
    if (opt->flags & NDS_OPT_RGB565) nds_out565 = 1;                  /* FE_API 8; read by Gpu's constructor */
    /* FE_API 7: the sound unit silent from construction (Spu::Spu reads it; the shadow cores built below too) */
    nds_spu_silent_open = (opt->flags & NDS_OPT_SPU_SILENT) && !(opt->flags & NDS_OPT_AUDIO) ? 1 : 0;
    g_core = new_core(kCoreTail);
    if (!g_core) return -3;
    if (g_core->error) {
        int err = g_core->error;
        del_core(g_core);
        g_core = nullptr;
        return -10 - err;
    }
    g_frames = g_keys = g_touch_x = g_touch_y = 0;
    g_touch_down = 0;
    g_opt_flags = opt->flags;
    if ((opt->flags & NDS_OPT_AUDIO) && !g_core->spu.tapEnable()) {
        del_core(g_core);
        g_core = nullptr;
        return -3;
    }

#ifdef NDS_CPU_BLOCK
    if (nds_cpu_block && blk_attach(g_core)) { del_core(g_core); g_core = nullptr; return -3; }   /* out of memory */
    if (nds_cpu_block && nds_lockstep) {
        g_shadow = new (std::nothrow) Core("/rom.nds");
        if (!g_shadow || g_shadow->error) { delete g_shadow; g_shadow = nullptr; return -4; }
    }
    if (nds_cpu_block && !nds_lockstep && nds_jit_lockstep && nds_cpu_jit) {   /* M4 JIT: the shadow runs the slice interpreter */
        g_shadow = new_core();
        int j = nds_cpu_jit;
        nds_cpu_jit = 0;
        int bad = !g_shadow || g_shadow->error || blk_attach(g_shadow);
        nds_cpu_jit = j;
        if (bad) { delete g_shadow; g_shadow = nullptr; return -4; }
    }
    g_lockstep_failed = 0;
    if (nds_mem_log) nds_mem_map_log(g_core);   /* M7 sram1: the objects' addresses for the miss ranking */
    /* M7: the hot stretch as the switch says (mapped once, left until the program quits), then the ARM9 JIT arena's
     * first pages onto the on-chip SRAM (off unless nds_sram; a refusal leaves everything as it was and says why in
     * sram_state()) */
    if (nds_sram || sram_active()) { sram_core_on(g_core->blk); jit_logf("%s", sram_state()); }
#endif
    return 0;
}

extern "C" void nds_core_close(void)
{
    if (!g_core) return;
    g_turn[0] = g_turn[1] = nullptr;   /* dec05 twod */
    fprintf(stderr, "noods: sizeof(Core) %u heap_highwater %u\n", (unsigned) sizeof(Core), noods_heap_highwater());
#if CS_SWITCH && defined(NDS_CPU_BLOCK)
    /* perf/core-stack: the deepest use of the core's stack in this open (its painted words; the calculator's log too) */
    jit_logf("core stack: deepest %u of %u bytes, %u frames, %u OS calls", (unsigned) cs_deepest(), (unsigned) cs_len,
             (unsigned) cs_runs, (unsigned) cs_os_calls);
#endif
#ifdef NDS_CPU_BLOCK
    if (nds_cpu_stats_path) nds_cpu_stats_dump(nds_cpu_stats_path, g_frames - g_frames_start);
    blk_jit_summary(g_core);   /* M4 JIT: the "jit:" counter lines */
    if (sram_arena_on()) { sram_core_off(); jit_logf("%s", sram_state()); }   /* M7: before the arena is freed */
    blk_detach(g_core);
    if (g_shadow) blk_detach(g_shadow);
    delete g_shadow;
    g_shadow = nullptr;
    if (nds_cpu_block) {
        nds_cpu_counters_t k;
        nds_cpu_counters(&k);
        fprintf(stderr, "cpu: block insns9 %llu insns7 %llu blocks %llu/%llu invalidations %llu (%llu blocks) flushes %llu "
                "snapshots %llu", (unsigned long long) k.insns[0], (unsigned long long) k.insns[1],
                (unsigned long long) k.blocks_decoded[0], (unsigned long long) k.blocks_decoded[1],
                (unsigned long long) (k.invalidations[0] + k.invalidations[1]),
                (unsigned long long) (k.invalidated_blocks[0] + k.invalidated_blocks[1]),
                (unsigned long long) (k.flushes[0] + k.flushes[1]), (unsigned long long) (k.snapshots[0] + k.snapshots[1]));
        if (nds_lockstep) fprintf(stderr, " lockstep compared %llu divergences %llu", (unsigned long long) k.lockstep_compared,
                                  (unsigned long long) k.lockstep_divergences);
        fprintf(stderr, "\n");
    }
#endif
    del_core(g_core);
    g_core = nullptr;
}

#ifdef NDS_CPU_BLOCK
extern "C" int nds_jit_info(nds_jit_info_t *out) { return blk_jit_info(g_core, out); }   /* M4 JIT (devices.h) */
extern "C" int nds_jit_zone(uint32_t *used, uint32_t *size) { return blk_jit_zone(g_core, used, size); }
#endif
extern "C" uint32_t nds_core_frame_count(void) { return g_frames; }

static void apply_input_to(Core *core)
{
    /* The order the baseline harness used: release all keys, press the held ones, then the pen */
    for (int k = 0; k < 12; k++) core->input.releaseKey(k);
    for (int k = 0; k < 12; k++)
        if (g_keys & (1u << k)) core->input.pressKey(k);
    if (g_touch_down) {
        core->spi.setTouch((int) g_touch_x, (int) g_touch_y);
        core->input.pressScreen();
    } else {
        core->input.releaseScreen();
        core->spi.clearTouch();
    }
    core->hleArm7.fastKeys();   /* fix/touch: X/Y/Lid for the ARM9 from this frame's first line (hle_arm7.cpp) */
}

static void apply_input(void)
{
    apply_input_to(g_core);
#ifdef NDS_CPU_BLOCK
    if (g_shadow) apply_input_to(g_shadow);
#endif
}
static void push_video(void);

/* FE_API 5: nds_core_request_stop's flag (and NooDS's own running flag, which ends the run loop after its task) */
static volatile int g_stop;
extern "C" void nds_core_request_stop(void)
{
    g_stop = 1;
    if (g_core) { g_core->drvExit = 1; g_core->running.store(false); }
#ifdef NDS_CPU_BLOCK
    if (g_shadow) { g_shadow->drvExit = 1; g_shadow->running.store(false); }   /* (review-usbdrive2 N17: the JIT lockstep compares the two flags) */
#endif
}

/* perf/core-stack: one frame's scheduler loop, run on the core's own stack (cs_run): everything Core::runCore calls,
 * the JIT's translated code included. Returns 1 when the lockstep failed (the frame loop stops). fe_vblank and
 * everything else of nds_core_run stays on the OS's stack. */
struct FrameRun { const uint32_t *fb[2]; };
static uint32_t run_frame(void *p)
{
    FrameRun *f = (FrameRun *) p;
#ifdef NDS_CPU_BLOCK
    if (g_shadow) {
        int r;
        do r = nds_jit_lockstep && !nds_lockstep ? blk_jit_lockstep_runcore(g_core, g_shadow) : blk_lockstep_runcore(g_core, g_shadow);
        while (!r && !g_core->gpu.takeFrame(f->fb));
        const uint32_t *fb2[2];
        if (r || !g_shadow->gpu.takeFrame(fb2)) {
            if (!r) fprintf(stderr, "lockstep: the NooDS core has no frame at frame %u\n", (unsigned) g_frames);
            g_lockstep_failed = 1;
            return 1;
        }
        return 0;
    }
#endif
    do g_core->runCore(); while (!g_stop && !g_core->gpu.takeFrame(f->fb));
    return 0;
}

extern "C" uint32_t nds_core_run(uint32_t frames)
{
    static nds_frame_t frame;
    static FrameRun run;   /* (static: the frame's pointers are not on either stack) */
    g_stop = 0;
    while (g_core && !g_damaged && g_frames < frames && !g_stop) {
        apply_input();
        push_video(); /* read by the GPU from line 215 / line 0 on */
        if (cs_run(run_frame, &run)) break;   /* (the lockstep failed) */
        const uint32_t *const *fb = run.fb;
        if (g_stop) break;   /* FE_API 5: the frame is not finished and not handed over */
        frame.frame_no = g_frames;
        frame.fb[0] = fb[0];
        frame.fb[1] = fb[1];
        frame.rgb565[0] = g_core->gpu.frame565Of(0); /* FE_API 8: NDS_OPT_RGB565's picture (else NULL) */
        frame.rgb565[1] = g_core->gpu.frame565Of(1);
        frame.strips = g_core->gpu.frameStripsMask();
        g_frames++;
        if (fe_vblank(&frame)) break;
    }
    g_stop = 0;
    return g_frames;
}

extern "C" void nds_core_set_keys(uint32_t keys) { g_keys = keys & 0xFFF; }
extern "C" void nds_core_touch(uint32_t x, uint32_t y, int down)
{
    g_touch_x = x;
    g_touch_y = y;
    g_touch_down = down != 0;
}
extern "C" void nds_core_lid(int closed) { (void) closed; /* M1: the lid is not emulated */ }

/* ---- FE_API 2: stubs until the sound and video work lands (see fe_api.h for the contract) ---- */
static uint32_t g_shown = NDS_SHOW_BOTH;
static int g_render = 1;
extern "C" uint32_t nds_core_audio_read(int16_t *dst, uint32_t max_frames)
{
    return g_core && dst ? g_core->spu.tapRead(dst, max_frames) : 0;
}
extern "C" uint32_t nds_core_audio_avail(void) { return g_core ? g_core->spu.tapAvail() : 0; }
/* FE_API 7 (spu3): the sound unit's mode (fe_api.h). Values above 1: mode 2 (the sparse SPU event, slice mode only,
 * else 1; the test runners' spusilent=2), not part of the contract. The shadow core of a lockstep run follows (its
 * capture stores must be the same). g_opt_flags remembers it for nds_core_reset. */
extern "C" int nds_core_spu_silent(int mode)
{
    if (!g_core) return -1;
    if (!mode) {
        if (!g_core->spu.silentMode() && (g_opt_flags & NDS_OPT_AUDIO)) return 0; /* (mixing already: the ring kept) */
        if (!g_core->spu.tapEnable()) return -3;
        g_core->hleArm7.fastSync();
        if (g_shadow) g_shadow->spu.setSilent(0);
        g_opt_flags = (g_opt_flags & ~NDS_OPT_SPU_SILENT) | NDS_OPT_AUDIO;
        return 0;
    }
    uint32_t m = mode >= 2 || g_core->loose ? 2 : 1; /* dec11 loose timing: the sparse event (core.cpp) */
#ifdef NDS_CPU_BLOCK
    if (!nds_cpu_slices) m = 1;
#else
    m = 1;
#endif
    g_core->spu.setSilent(m);
    g_core->hleArm7.fastSync();
    if (g_shadow) g_shadow->spu.setSilent(m);
    g_opt_flags = (g_opt_flags & ~NDS_OPT_AUDIO) | NDS_OPT_SPU_SILENT;
    return 0;
}
extern "C" void nds_core_set_shown(uint32_t mask) { g_shown = mask & NDS_SHOW_BOTH; }
extern "C" void nds_core_set_render(int on) { g_render = on != 0; }
/* FE_API 8: the strip sink, kept across opens and resets (the Gpu reads it at each frame's first line) */
static nds_strip_fn g_strips;
extern "C" void nds_core_set_strips(nds_strip_fn fn) { g_strips = fn; }
extern "C" uint32_t nds_core_frame_gen(int screen)
{
    return (g_core && (unsigned) screen < 2u) ? g_core->gpu.frame565GenOf(screen) : 0;
}
extern "C" int nds_core_set_turn(int screen, uint16_t *dst, uint32_t pitch)
{
    if ((unsigned) screen >= 2u) return -1;
    g_turn[screen] = nullptr;
    if (!g_core) return dst ? -1 : 0;
    if (!dst) return 0;
    if ((pitch & 1) || pitch < 192 || (((uintptr_t) (dst - 1)) & 3)) return -1;
    g_turn[screen] = dst;
    g_turn_pitch[screen] = pitch;
    return 0;
}
extern "C" int nds_core_turned(int screen)
{
    return (g_core && (unsigned) screen < 2u) ? g_core->gpu.turnStateOf(screen) : 0;
}
/* dec05 twod (headless): the lines decided again as the 3D line (Gpu2D::flushDue, DEVNOTES "A 3D line again") */
extern "C" uint32_t nds_core_d3_again(void) { return g_core ? g_core->gpuTurn.d3Again : 0; }
/* core/memory/cartridge.cpp: the save file of a game that is not in gamedb.bin */
bool cartLoadUnlisted(Cartridge &c, const uint8_t *data, int size, int addrBytes);
bool cartSaveUndecided(Cartridge &c);

extern "C" int nds_core_reset(void)
{
    /* Power-on again with the same ROM and options; the battery save (bytes and dirty flag) is carried over. The
     * old Core is freed before the new one is built, so the heap never holds two machines. */
    if (!g_core) return -1;
    g_damaged = 0;   /* (power-on again: whatever a failed load left is gone) */
    g_turn[0] = g_turn[1] = nullptr;   /* dec05 twod */
    int size = g_core->cartridgeNds.getSaveSize();
    bool dirty = g_core->cartridgeNds.isSaveDirty(), undecided = cartSaveUndecided(g_core->cartridgeNds);
    uint8_t *save = nullptr;
    if (size > 0) {
        save = new (std::nothrow) uint8_t[size];
        if (!save) return -3;
        memcpy(save, g_core->cartridgeNds.getSave(), (size_t) size);
    }
#ifdef NDS_CPU_BLOCK
    /* M7: the ARM9 arena (and its on-chip SRAM mapping) is kept for the new machine's attach (jit.c jit_park); the
     * switch stays set through that attach (review-sram1 S2-1): an attach that fails after it took the kept arena
     * parks it again (jit_detach), so the branch below takes the mapping down before it is freed. Level 2's dynamic
     * mapping also holds pages of the context and the Core, which this frees: taken down first, made again below. */
    if (sram_arena_on() && !sram_arena_keep()) { sram_core_off(); jit_logf("%s", sram_state()); }
    nds_jit_park = sram_arena_keep();
    blk_detach(g_core);
#endif
    del_core(g_core);
    nds_spu_silent_open = (g_opt_flags & NDS_OPT_SPU_SILENT) && !(g_opt_flags & NDS_OPT_AUDIO) ? 1 : 0; /* FE_API 7 */
    g_core = new_core(kCoreTail); /* zeroed like the first one, so a reset machine's states compare byte for byte too */
    int ret = 0;
    if (!g_core) ret = -3;
    else if (g_core->error) { ret = -10 - g_core->error; del_core(g_core); g_core = nullptr; }
    else if ((g_opt_flags & NDS_OPT_AUDIO) && !g_core->spu.tapEnable()) { ret = -3; del_core(g_core); g_core = nullptr; }
    if (g_core) {
        if (save) {
            if (!(undecided ? cartLoadUnlisted(g_core->cartridgeNds, save, size, 0) : g_core->cartridgeNds.loadSaveData(save, size))) {
                ret = -3;
                del_core(g_core);
                g_core = nullptr;
            } else if (dirty) {
                g_core->cartridgeNds.setSaveDirty();
            }
        }
        if (g_core) {
            g_frames = g_keys = g_touch_x = g_touch_y = 0;
            g_touch_down = 0;
#ifdef NDS_CPU_BLOCK
            /* the new machine needs the block interpreter attached again */
            if (nds_cpu_block && blk_attach(g_core)) { ret = -3; del_core(g_core); g_core = nullptr; }
#endif
        }
    }
#ifdef NDS_CPU_BLOCK
    nds_jit_park = 0;
    /* M7: a kept arena nobody took (the attach failed, the JIT is off now, another size): its mapping off before it is
     * freed; then the new machine's arena mapped if it is a new one */
    if (jit_parked()) { sram_core_off(); jit_unpark(); jit_logf("%s", sram_state()); }
    if (g_core && (nds_sram || sram_active())) { sram_core_on(g_core->blk); jit_logf("%s", sram_state()); }   /* (the switch as it is now) */
#endif
    delete[] save;
    return ret;
}

extern "C" int nds_core_backup_dirty(void) { return g_core && g_core->cartridgeNds.isSaveDirty(); }

extern "C" int nds_core_backup_flush(const char *path)
{
    if (!g_core) return -1;
    int size = g_core->cartridgeNds.getSaveSize();
    if (size <= 0) return 0;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int ok = fwrite(g_core->cartridgeNds.getSave(), 1, (size_t) size, f) == (size_t) size;
    ok = (fclose(f) == 0) && ok;   /* review-fe-hw 4: the last buffered block reaches the disk only in fclose */
    if (!ok) return -1;
    g_core->cartridgeNds.clearSaveDirty();
    return 0;
}

extern "C" int nds_core_backup_load(const char *path)
{
    if (!g_core || !path) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -2;   /* temporary open / I/O failure (not an invalid save format) */
    int ret = nds_core_backup_load_fp(f);
    fclose(f);
    return ret;
}

/* M7 level 2 (review-sram1 L2-1): no OS call is ever handed an address inside a moved page. Level 2's dynamic mapping
 * holds pages of the Core whose members the state's parts write and read straight through stdio (a write or read
 * larger than newlib's buffer hands the OS the member's own address, and the OS's file layer may move file data by
 * DMA at the physical address: the SDRAM copy, stale while mapped). So every state save and load, the path and the
 * stream forms, runs with that mapping taken down (its pages copied back) and makes it again after: two short windows.
 * Level 1's dynamic mapping is the ARM9 arena's code only, never I/O: kept. (nds_sram_io_hold 0: tests, the old way.) */
extern "C" int nds_sram_io_hold;
int nds_sram_io_hold = 1;
struct SramIoHold {
    int held;
    SramIoHold() : held(0)
    {
#ifdef NDS_CPU_BLOCK
        if (nds_sram_io_hold && sram_arena_on() && !sram_arena_keep()) { sram_core_off(); held = 1; }
#endif
    }
    ~SramIoHold()
    {
#ifdef NDS_CPU_BLOCK
        if (held && g_core) sram_core_on(g_core->blk);
#endif
    }
};

/* Newlib otherwise refills 1 KiB at a time. Keep this optional and local to
 * path I/O. The caller's FILE in the stream API may already be in use. */
static char *state_buffer(FILE *f)
{
    const size_t size = 32 * 1024;
    char *buf = new (std::nothrow) char[size];
    if (buf) (void) setvbuf(f, buf, _IOFBF, size);
    return buf;   /* kept until fclose, even if setvbuf declines */
}

extern "C" int nds_core_state_save(const char *path)
{
    if (!g_core || !path) return -1;
    SramIoHold hold;   /* include the final flush and close */
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    char *buf = state_buffer(f);
    /* One checked stream for the body, optional HLE data and FRMS.
     * Avoid reopening the calculator file in append mode. */
    bool ok = nds_core_state_save_fp(f) == 0 && !fflush(f) && !ferror(f);
    long size = ok ? ftell(f) : -1;
    ok = fclose(f) == 0 && size >= 16;
    delete[] buf;
    if (ok) {
        FILE *c = fopen(path, "rb");
        ok = c && fseek(c, 0, SEEK_END) == 0 && ftell(c) == size;
        if (c && fclose(c)) ok = false;
    }
    return ok ? 0 : -1;
}

/* review-usbdrive2 N2: the path form is the stream form on the file (the same parts in SaveStates' order, fe_api5
 * checks the bytes), so a read that fails part-way is told (-2, the core dead) here too: NooDS's own loadState does
 * not check its reads */
extern "C" int nds_core_state_load(const char *path)
{
    if (!g_core || !path) return -1;
    SramIoHold hold;   /* (review-sram1 L2-1) */
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    char *buf = state_buffer(f);
    int r = nds_core_state_load_fp(f);
    fclose(f);
    delete[] buf;
    return r;
}

/* ---- FE_API 5: the stream forms. A state's parts in SaveStates::saveState's / loadState's order
 * (src/noods/core/save_states.cpp): tests/suites/fe_api5 checks that the path form and this one write the same bytes and
 * that a state loads the same either way. What versions load, and what a part skips of an old one, is SaveStates's
 * (checkHeader, dsiFields); the version written is HleArm7::stateVersion: 14 while the audible ARM7 SND HLE answers,
 * whose 'A7S3' trailer follows, else 13. ---- */
static const char k_state_tag[4] = { 'N', 'O', 'O', 'D' };
struct StateSaver { FILE *f; template <typename P> void operator()(P &part) const { part.saveState(f); } };
struct StateLoader { FILE *f; template <typename P> void operator()(P &part) const { part.loadState(f); } };
template <typename F> static void state_parts(Core *c, const F &each)
{
    each(*c);
    each(c->cartridgeGba); each(c->cartridgeNds); each(c->cp15); each(c->divSqrt);
    each(c->dma[0]); each(c->dma[1]); each(c->gpu); each(c->gpu2D[0]); each(c->gpu2D[1]); each(c->gpu3D);
    each(c->gpu3DRenderer); each(c->hleArm7); each(c->hleBios[0]); each(c->hleBios[1]); each(c->hleBios[2]);
    each(c->interpreter[0]); each(c->interpreter[1]); each(c->ipc); each(c->memory);
    each(c->rtc); each(c->spi); each(c->spu);
    each(c->timers[0]); each(c->timers[1]); each(c->wifi);
}
#ifndef _TINSPIRE
/* tests (noods_state; headless stateold=1): a state is written as the builds before version 13 wrote it, 11 or 12, with
 * the bytes a load skips now (save_states.cpp): Core::dsiMode behind the first byte, each Interpreter's dsiCycle behind
 * halted, IE2 and IF2 behind IE and IF, all 0 */
extern "C" { int nds_state_old = 0; }
#ifdef __arm__
extern "C" FILE *open_memstream(char **, size_t *);   /* (newlib has it, and declares it for POSIX 2008 only) */
#endif
struct StateSaverOld {
    FILE *f;
    template <typename P> void operator()(P &part) const { part.saveState(f); }
    void operator()(Core &c) const { static const size_t at[2] = { 1, 1 }; put(c, at, 1); }
    void operator()(Interpreter &i) const { static const size_t at[6] = { 161, 1, 166, 4, 170, 4 }; put(i, at, 3); }
    template <typename P> void put(P &part, const size_t *at, int n) const   /* at: n times {where, how many 0 bytes} */
    {
        static const char zero[4] = {};
        char *buf = nullptr;
        size_t size = 0, done = 0;
        FILE *m = open_memstream(&buf, &size);
        if (!m) return;
        part.saveState(m);
        fclose(m);
        for (int k = 0; k < n; k++) {
            fwrite(buf + done, 1, at[2 * k] - done, f);
            fwrite(zero, 1, at[2 * k + 1], f);
            done = at[2 * k];
        }
        fwrite(buf + done, 1, size - done, f);
        free(buf);
    }
};
#endif
static void state_write(Core *c, FILE *f)
{
    uint32_t version = c->hleArm7.stateVersion();
#ifndef _TINSPIRE
    if (nds_state_old) version -= 2;
#endif
    /* geom3 (review-usbdrive3 R9): the samples due mixed first, as SaveStates::saveState does (save_states.cpp:83):
     * with spuev=N their capture stores are in the RAM the state writes */
    c->spu.syncLate();
    LZP(c->gpu3D.gxqOpen && *c->gpu3D.gxqP != c->gpu3D.gxqBuf ? lzp.gxqHeldAtSave++ : 0);
    if (c->gpu3D.gxqOpen) c->gpu3D.gxqClose(); // (geom-lazy: the stage's words before any part is written)
    fwrite(k_state_tag, 1, 4, f);
    fwrite(&version, sizeof version, 1, f);
#ifndef _TINSPIRE
    if (nds_state_old) { state_parts(c, StateSaverOld{ f }); return; }
#endif
    state_parts(c, StateSaver{ f });
}
static int state_header(Core *c, FILE *f) { return c->saveStates.checkHeader(f) == STATE_SUCCESS ? 0 : -1; }
static int state_body(Core *c, FILE *f)
{
    /* dec13 spu-late (integ/r1, review): the samples deferred so far (their times are past) reach the ring before the
     * state replaces the clock, and unhaltAct's wake flag is cleared, as SaveStates::loadState does
     * (save_states.cpp:132): without it a load made while the ARM7 is halted with samples pending drops up to
     * nds_spu_defer - 1 stereo frames from the ring the frontend drains (ev_switch test_defer, the stream loads) */
    spu_defer_wake(c);
    LZP(c->gpu3D.gxqOpen && *c->gpu3D.gxqP != c->gpu3D.gxqBuf ? lzp.gxqHeldAtLoad++ : 0);
    if (c->gpu3D.gxqOpen) c->gpu3D.gxqClose(); // (geom-lazy: the stage's words, delivered before the state replaces any part)
#ifdef V35_POOL
    v35_revoke();
#endif
    state_parts(c, StateLoader{ f });
    /* (the parts' freads are not checked by NooDS: a short or failed read shows here, the trailer still unread) */
    return ferror(f) || feof(f) ? -2 : 0;
}

#ifndef _TINSPIRE
/* tests (ev_switch test_defer): nds_core_state_load_fp's header check and parts on a given core (no trailers, no
 * block-interpreter sync): the stream load's own path, which the frontend uses, on a test core */
extern "C" int noods_test_state_body(void *core, FILE *f)
{
    return state_header((Core *) core, f) ? -1 : state_body((Core *) core, f);
}
/* zone14 (jit_determinism): the open core's JIT told the sound HLE's wish (src/core/jit/jit.c jit_zone_lend), as
 * snd_hle.cpp sndHleZone tells it: done at the next driver entry */
extern "C" void nds_core_test_zone_lend(int want)
{
#ifdef NDS_CPU_BLOCK
    if (g_core && g_core->blk) jit_zone_lend(g_core->blk, want);
#else
    (void) want;
#endif
}
/* cpu-stubs P4 (jit_determinism): the open core's first-level lookaside emptied (src/core/jit/jit.c jit_test_la_drop) */
extern "C" void nds_core_test_la_drop(void)
{
#ifdef NDS_CPU_BLOCK
    if (g_core && g_core->blk) jit_test_la_drop(g_core->blk);
#endif
}
#endif

extern "C" int nds_core_state_save_fp(FILE *f)
{
    if (!g_core || !f) return -1;
    SramIoHold hold;   /* (review-sram1 L2-1) */
#ifdef NDS_CPU_BLOCK
    blk_sync_out(g_core);
#endif
    /* integ/r2 (review 3): a handoff fastSync would make (the key turned off, the sound muted) happens before the
     * version is chosen, so a version-14 header always has its 'A7S3' trailer; fastSync after the parts gives the
     * ARM7 timers their scale again (Core::saveState's fastBeforeSave set it to 0) and changes nothing else. Should it
     * change the version anyway, the save fails rather than write a header without its trailer. */
    g_core->hleArm7.fastSync();
    uint32_t version = g_core->hleArm7.stateVersion();
    state_write(g_core, f);
    g_core->hleArm7.fastSync();
    if (g_core->hleArm7.stateVersion() != version) return -1;
    g_core->hleArm7.fastSaveTrailer(f);
    uint32_t trailer[2] = { 0x534D5246u, g_frames };
    fwrite(trailer, 4, 2, f);
    return ferror(f) ? -1 : 0;
}

extern "C" int nds_core_state_load_fp(FILE *f)
{
    if (!g_core || !f) return -1;
    SramIoHold hold;   /* (review-sram1 L2-1) */
    uint32_t trailer[2] = { 0, 0 };
    if (fseek(f, 0, SEEK_END)) return -1;
    long size = ftell(f);
    if (size < 16) return -1;   /* (the path form's checkState: an empty file is no state) */
    if (fseek(f, -8, SEEK_END) == 0 && fread(trailer, 4, 2, f) != 2) trailer[0] = 0;
    if (state_header(g_core, f)) return -1;
    /* from here the machine is read over: a failed read leaves it dead (-2) */
    if (state_body(g_core, f)) { g_damaged = 1; return -2; }
#ifdef NDS_CPU_BLOCK
    blk_sync_in(g_core);
    if (g_shadow) {
        if (state_header(g_shadow, f) || state_body(g_shadow, f)) { g_damaged = 1; return -2; }
        blk_sync_in(g_shadow);
    }
#endif
    g_core->hleArm7.fastLoadTrailer(f);
    g_core->hleArm7.fastSync();
    g_damaged = 0;
    if (trailer[0] == 0x534D5246u) g_frames = trailer[1];
#ifdef NDS_CPU_BLOCK
    g_frames_start = g_frames;
#endif
    return 0;
}

extern "C" int nds_core_backup_flush_fp(FILE *f)
{
    if (!g_core || !f) return -1;
    int size = g_core->cartridgeNds.getSaveSize();
    if (size <= 0) return 0;
    if (fwrite(g_core->cartridgeNds.getSave(), 1, (size_t) size, f) != (size_t) size || fflush(f) || ferror(f)) return -1;
    g_core->cartridgeNds.clearSaveDirty();   /* (after its writes and an fflush: a later fclose's failure is the caller's) */
    return 0;
}

/* Issue #92 (B2): a battery save from the calculator or the USB drive, made by this program or by another. 0: loaded; -1:
 * not a save this game can use; -2: not read (an I/O error); -3: no memory. After -2 and -3 the file may be a good one:
 * the caller must not treat it as a bad save.
 *   - DeSmuME's footer (.dsv: 122 bytes, "|-DESMUME SAVE-|" at the end) is taken off.
 *   - The game's chip is known (gamedb.bin): a longer file is cut to it when all behind is 0x00 or 0xFF (flash cards pad to
 *     512 KB), a shorter or empty one is filled up with 0xFF. Real data behind the chip's end and the size of another chip:
 *     the file is right and the database wrong (some hacks have a larger chip), so the game gets that chip.
 *   - The game is not in gamedb.bin: cartLoadUnlisted finds the chip. An empty file is no save: the chip is found when the
 *     game first writes. A file cut short to 64 KB or less may be any chip's: it is filled up to 512 KB, as a flash card
 *     pads it, and the game's own accesses tell the chip. Above 512 KB, only an exact chip size is accepted (refusing
 *     unrecognised wrapped formats or large non-save files instead of rounding them up to 1 MB / 8 MB).
 *   - The game has no save chip: only an empty file is right. */
extern "C" int nds_core_backup_load_fp(FILE *f)
{
    static const long kMaxSave = 0x800000L, kFooter = 122L;
    static const char kMagic[] = "|-DESMUME SAVE-|";
    if (!g_core || !f) return -1;
    if (fseek(f, 0, SEEK_END)) return -2;
    long size = ftell(f);
    if (size < 0) return -2;
    if (size > kMaxSave + kFooter) return -1;
    if (fseek(f, 0, SEEK_SET)) return -2;

    CartridgeNds &cart = g_core->cartridgeNds;
    const long chip = cart.getSaveDbSize();
    const long pad_room = (chip < 0 && size > 0 && size <= 0x10000L + kFooter && !cart.isValidSaveSize((int) size)) ? 0x80000L : 0L;
    const long room = std::max(std::max(size, std::max(chip, pad_room)), 1L);
    uint8_t *buf = new (std::nothrow) uint8_t[(size_t) room];
    if (!buf) return -3;
    if (fread(buf, 1, (size_t) size, f) != (size_t) size) { delete[] buf; return -2; }

    int addr_bytes = 0;
    if (size >= kFooter && !memcmp(buf + size - 16, kMagic, 16)) {
        /* (its numbers, 32 bits each, begin 40 bytes before the end: bytes written, padded to, type, address bytes, ...) */
        const uint8_t *p = buf + size - 40 + 12;
        uint32_t ab = (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
        if (ab >= 1 && ab <= 3) addr_bytes = (int) ab;
        size -= kFooter;
    }

    int ret = -1;
    if (size > kMaxSave) {
        ret = -1;
    } else if (chip == 0) {
        if (size == 0) ret = 0;
    } else if (chip > 0) {
        long end = size;
        while (end > chip && (buf[end - 1] == 0x00 || buf[end - 1] == 0xFF)) end--;
        if (size < chip) memset(buf + size, 0xFF, (size_t) (chip - size));
        if (end <= chip) ret = cart.loadSaveData(buf, (int) chip) ? 0 : -3;
        else if (cart.isValidSaveSize((int) size)) ret = cart.loadSaveData(buf, (int) size) ? 0 : -3;
    } else if (size == 0) {
        ret = 0;
    } else if (cart.isValidSaveSize((int) size) || (size > 0x10000L && size <= 0x80000L)) {
        ret = cartLoadUnlisted(cart, buf, (int) size, addr_bytes) ? 0 : -3;
    } else if (size <= 0x10000L) {
        memset(buf + size, 0xFF, (size_t) (0x80000L - size));
        ret = cartLoadUnlisted(cart, buf, 0x80000, addr_bytes) ? 0 : -3;
    }

    delete[] buf;
    return ret;
}

/* Video: the mask and the render switch go to the GPU before each frame (nds_core_run); Gpu::scanline256 maps the
 * screens to engines (POWCNT1 bit 15) and keeps drawing what a display capture reads back (gpu.cpp). */
static uint32_t g_ahead = NDS_RENDER_AHEAD_OFF;
static void push_video(void)
{
    g_core->gpu.setVideo((uint8_t) g_shown, g_render != 0);
    g_core->gpu.stripFn = g_strips;        /* FE_API 8 (read at each strip of the frame about to run) */
    for (int s = 0; s < 2; s++) {          /* dec05 twod (read at the next line 0) */
        g_core->gpuTurn.want[s] = g_turn[s];
        g_core->gpuTurn.pitch[s] = g_turn_pitch[s];
    }
    g_core->gpu.setRenderAhead(g_ahead);   /* geom2 */
    g_core->gpu.planGeometry();
    g_core->gpu.emit3D();                  /* W1.3 */
}
extern "C" void nds_core_set_render_ahead(uint32_t mask) { g_ahead = mask; }
/* draw5: strips sent to the sink, frames whose screens went out as latched after a swap in mid-frame */
extern "C" void noods_draw_stats(uint32_t *out)
{
    out[0] = out[1] = 0;
    if (!g_core) return;
    out[0] = g_core->gpu.strips565; out[1] = g_core->gpu.swapped565;
}
extern "C" uint32_t nds_core_geom_skip_heap_bytes(void) { return GEOM_REC_BYTES; }
extern "C" uint32_t nds_geom_skip_heap_bytes(void) { return nds_core_geom_skip_heap_bytes(); }
extern "C" uint32_t nds_core_dl_cache_heap_bytes(void) { return (uint32_t) Gpu3D::dlHeapBytes(); }
extern "C" uint32_t nds_dl_cache_heap_bytes(void) { return nds_core_dl_cache_heap_bytes(); }
extern "C" void nds_core_geom_stats(nds_geom_stats_t *out)
{
    memset(out, 0, sizeof *out);
    if (!g_core) return;
    const Gpu3D::SkipStats &k = g_core->gpu3D.skipStats;
    out->swaps = k.swaps;
    out->skipped_swaps = k.skippedSwaps;
    out->replays_in = k.replaysIn;
    out->replays_out = k.replaysOut;
    out->replay_cmds = k.replayCmds;
    out->ramcount_reads = k.ramReads;
    out->ramcount_replays = k.ramReplays;
    out->record_full = k.recordFull;
    out->snapshots = k.snaps;
    out->record_fail = k.recordFail;
    out->record_max = k.recordMax;
    out->replays = k.replays;
    out->skip_tests = k.skipTests;
    out->skip_mtx_reads = k.skipMtxReads;
    out->catch_ups = k.catchUps;
    out->catch_up_ops = k.catchUpOps;
    out->compactions = k.compactions;
    out->compact_run = k.compactRun;
    out->compact_full = k.compactFull;
    out->stat_clears = k.statClrs;
}
extern "C" void noods_geom_stats(noods_geom_stats_t *out) { nds_core_geom_stats(out); }
/* the 3D layer as the 2D engine reads it (Gpu3DRenderer::framebuffer[0]); headless layer3d=1 */
extern "C" const uint32_t *noods_3d_layer(void) { return g_core ? g_core->gpu3DRenderer.colorLayer() : nullptr; }
extern "C" int nds_core_prof_tasks(int on)
{
    if (!g_core) return -1;
    if (on) prof_tasks_wrap(g_core);
    else prof_tasks_unwrap(g_core);
    return prof_tasks_wrapped(g_core);
}
extern "C" int noods_prof_tasks(int on) { return nds_core_prof_tasks(on); }
extern "C" void nds_core_video_stats(nds_video_stats_t *out)
{
    memset(out, 0, sizeof *out);
    if (!g_core) return;
    const Gpu::VideoStats &v = g_core->gpu.videoStats();
    out->frames = v.frames;
    out->capture_frames = v.captureFrames;
    out->capture_lines = v.captureLines;
    out->late_3d_lines = v.late3D;
    out->lines_2d[0] = v.lines2D[0];
    out->lines_2d[1] = v.lines2D[1];
    out->lines_3d = v.lines3D;
    out->partial = v.partial;
}
extern "C" void noods_video_stats(noods_video_stats_t *out) { nds_core_video_stats(out); }
