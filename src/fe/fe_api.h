/* The core <-> frontend contract (DESIGN.md 2.5 "Core-UI contract"). One C API, from M1 on.
 * The frontend (headless runner, SDL window, calculator UI) implements the "frontend provides" half;
 * the core (NooDS wrapper now, DraStic-style core later) implements the "core provides" half.
 * Plain C, fixed-width fields only, no float. Owned by WI-1; change it only with a version bump
 * of FE_API_VERSION and a note in DEVNOTES.md. */
#ifndef FE_API_H
#define FE_API_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>   /* FILE: FE_API 5 */

#ifdef __cplusplus
extern "C" {
#endif

#define FE_API_VERSION 9   /* 9 (2026-12-31): core-owned frontend queries/hooks moved into fe_api.h (save DB, log hook,
                            *   turn-to-LCD, frame gen, heap sizing, 3D mode text, geom lazy, JIT status/selftest,
                            *   video/geom/SPU stats, prof tasks, the speed-up and sound driver switches) so that fe_api.h is
                            *   src/app's only way into the core (tests/check_fe_api.sh);
                            * 8 (2026-11-30, m5/draw5b): NDS_OPT_RGB565, nds_frame_t.strips, nds_core_set_strips;
                            * 2 (2026-11-28): sound out, shown-screen mask, render on/off; 3: NDS_OPT_R3D_FAST; 4: NDS_OPT_JIT;
                            * 5 (2026-11-29, fe/usbdrive): the stream forms of the saves and states, nds_core_request_stop;
                            * 6 (2026-11-29, m6/geom2): nds_core_set_render_ahead;
                            * 7 (2026-11-29, m6/spu3): NDS_OPT_SPU_SILENT, nds_core_spu_silent */

#define NDS_SCREEN_W 256
#define NDS_SCREEN_H 192

/* Key bits, in DS KEYINPUT order (set = held). */
enum {
    NDS_KEY_A = 1u << 0,  NDS_KEY_B = 1u << 1,     NDS_KEY_SELECT = 1u << 2, NDS_KEY_START = 1u << 3,
    NDS_KEY_RIGHT = 1u << 4, NDS_KEY_LEFT = 1u << 5, NDS_KEY_UP = 1u << 6,   NDS_KEY_DOWN = 1u << 7,
    NDS_KEY_R = 1u << 8,  NDS_KEY_L = 1u << 9,     NDS_KEY_X = 1u << 10,     NDS_KEY_Y = 1u << 11
};

/* One finished frame, handed to fe_vblank. Pointers are valid until fe_vblank returns.
 * fb[0] is the top screen, fb[1] the bottom, as the core's internal framebuffers: 256 x 192,
 * one uint32_t per pixel, 6 bits per channel in the low 18 bits (R bits 0-5, G 6-11, B 12-17).
 * These are what the golden hashes cover. fb[i] is NULL when that screen was not drawn this frame
 * (nds_core_set_shown without it, or nds_core_set_render(0)); the frontend then keeps its last picture.
 * rgb565 is the frontend-ready picture of the same screen (256 x 192, stride 256, R in the top 5 bits),
 * or NULL when the core does not produce it; a frontend must accept either form. With NDS_OPT_RGB565 (FE_API 8)
 * fb[] is always NULL and a drawn screen comes as rgb565, or, when a strip sink is set (nds_core_set_strips), not
 * in this struct at all: bit s of strips then says that screen s's 192 lines went to the sink during this frame.
 * Without that option nothing here differs from FE_API 7 (strips is 0, as reserved was). */
typedef struct nds_frame_t {
    uint32_t frame_no;              /* 0 for the first frame */
    uint32_t strips;                /* FE_API 8 (was reserved, 0): NDS_SHOW_* bits of the screens the sink got */
    const uint32_t *fb[2];
    const uint16_t *rgb565[2];
} nds_frame_t;

/* Options, set before nds_core_open and readable by the core at any time. */
typedef struct nds_options_t {
    uint32_t version;               /* FE_API_VERSION */
    uint32_t flags;                 /* NDS_OPT_* */
    uint32_t frameskip;             /* 0 = none, 1..8 = show 1 of n, 255 = auto */
    uint32_t rom_cache_kb;          /* page cache size for rom_read in stream mode; 0 = ROM fully in RAM */
} nds_options_t;
enum {
    NDS_OPT_ROM_STREAM = 1u << 0,   /* read the ROM through rom_read(), not a RAM copy */
    NDS_OPT_SAVE_DB    = 1u << 1,   /* gamedb save-type hook (off in M1) */
    NDS_OPT_HLE_ARM7   = 1u << 2,
    NDS_OPT_AUDIO      = 1u << 3,   /* mix sound into the ring nds_core_audio_read drains. Without it the SPU
                                     * still runs exactly as before (channel state, busy bits), nothing is kept. */
    NDS_OPT_R3D_FAST   = 1u << 4,   /* FE_API 3: the fast 3D rasteriser (src/video/r3d/r3df_*): the whole 3D frame
                                     * drawn in one batch, no anti-aliasing, otherwise pixel-identical to the exact
                                     * one (docs/GOLDEN.md); takes a 640 KB texture arena at open and falls back to
                                     * the exact rasteriser without it. The flag selects fast mode for this open and
                                     * later ones; without it the core's mode is left as it is (the test harnesses
                                     * set nds_r3d_mode directly). The calculator frontend passes it. */
    NDS_OPT_JIT        = 1u << 5,   /* FE_API 4: the JIT runs both CPUs (slice timing, DEVNOTES "CPU track: M4 JIT"). Sets
                                     * nds_cpu_slices and nds_cpu_jit for this open; an open without the flag puts both back to
                                     * what they were before the first open with it (the test harnesses set the switches
                                     * directly and never pass the flag). The frontend calls nds_jit_selftest_mask() first and
                                     * passes the flag only after it returned 0. When the JIT's heap cannot be had the open
                                     * fails with -3 and leaves nothing allocated; the frontend then opens without the flag. */
    NDS_OPT_RGB565     = 1u << 7,   /* FE_API 8: the shown screens leave the core as RGB565 (rgb565[] or the strip
                                     * sink; fb[] NULL: no golden hashes), each line converted with the frontend's
                                     * formula as it is drawn; the core then writes neither the framebuffer row of a
                                     * line drawn late nor the copy at the frame's end. The picture is the framebuffer's
                                     * converted, except in display mode 3 (DEVNOTES "The picture as RGB565"). Emulated
                                     * state never depends on it. The flag selects the mode for this open; without it
                                     * the core's mode is left as it is (the test harnesses set nds_out565 directly). */
    NDS_OPT_SPU_SILENT = 1u << 6    /* FE_API 7: with no NDS_OPT_AUDIO: the sound unit decodes, mixes and captures nothing;
                                     * everything the game can read from it stays exact (the busy bits at their own
                                     * sample, the registers); capture buffers in guest memory are left unwritten, so a
                                     * game's timing can differ where its own code depends on captured data (DEVNOTES "No
                                     * sound device: no mixing": MKDS's race start). Ignored with NDS_OPT_AUDIO. A reset
                                     * keeps the mode the core is in (see nds_core_spu_silent). */
};

/* Sound: the DS mixer's own rate, 33,513,982 Hz / 1024 = 32,728.5 Hz, stereo, signed 16 bit. */
#define NDS_AUDIO_RATE 32728

/* Screens for nds_core_set_shown. */
enum { NDS_SHOW_TOP = 1u << 0, NDS_SHOW_BOTTOM = 1u << 1, NDS_SHOW_BOTH = 3u };

/* ------------------------- frontend provides ------------------------- */

/* Called by the core once per frame at line 192 (during the NooDS phase: by a wrapper loop after each
 * completed frame). The frontend latches input (nds_core_set_keys / nds_core_touch / nds_core_lid),
 * presents, paces and handles hotkeys. May run a nested menu loop. Returns 0 to continue, nonzero to quit
 * (the core then returns from nds_core_run). */
int fe_vblank(const nds_frame_t *frame);

/* ROM bytes: copies len bytes at byte offset off into dst. Returns len, or fewer at end of ROM (never
 * more), or -1 on error. Backend: flat file now; WI-5's page cache and .ndz later. */
int32_t rom_read(uint32_t off, void *dst, uint32_t len);
uint32_t rom_size(void);

/* ---------------------------- core provides ---------------------------- */

/* Open the machine for the ROM behind rom_read(). Returns 0 or a negative error. */
int nds_core_open(const nds_options_t *opt);
void nds_core_close(void);

/* Run until nds_core_frame_count() reaches `frames` or fe_vblank asks to quit. Calls fe_vblank after
 * every completed frame. Returns the number of frames completed in total. */
uint32_t nds_core_run(uint32_t frames);
uint32_t nds_core_frame_count(void);

/* Input, called from fe_vblank. keys: NDS_KEY_* bits. touch: x 0..255, y 0..191, down 0/1. lid: 1 = closed. */
void nds_core_set_keys(uint32_t keys);
void nds_core_touch(uint32_t x, uint32_t y, int down);
void nds_core_lid(int closed);

/* Sound (FE_API 2). The core appends every mixed stereo frame to a ring of at least 4,096 frames when
 * NDS_OPT_AUDIO is set; when the ring is full the oldest frames are dropped. audio_read copies up to
 * max_frames frames (interleaved L, R) into dst and returns how many; audio_avail is the count waiting.
 * Mixing must not change emulation: frame hashes are identical with and without NDS_OPT_AUDIO. */
uint32_t nds_core_audio_read(int16_t *dst, uint32_t max_frames);
uint32_t nds_core_audio_avail(void);
/* FE_API 7: the sound unit's mode in a running game, between frames (from fe_vblank or a menu). 0: mix from the next
 * sample on into the ring above (allocated now when the open had no NDS_OPT_AUDIO), exactly as a core that mixed all
 * along would from there (the channels go on where they are; a game's capture buffers fill again from then on);
 * 1: silent, as NDS_OPT_SPU_SILENT. Returns 0, or -3 when the ring cannot be had (the core stays silent), -1 without a
 * game. nds_core_reset keeps the mode last set (by the open or here). */
int nds_core_spu_silent(int mode);

/* Video (FE_API 2). set_shown: NDS_SHOW_* mask of the screens the frontend will draw; the core may skip
 * drawing the other one (its fb is then NULL), except where the game itself reads the picture back
 * (display capture). set_render(0): emulate the next frames without drawing anything (frameskip); 1: draw.
 * Both default to "everything drawn" and take effect from the next frame. Emulated state (CPU, memory,
 * timing) must not depend on either setting, so a frame drawn after skipped ones equals the same frame
 * of a run that drew every frame. */
void nds_core_set_shown(uint32_t mask);
void nds_core_set_render(int on);

/* FE_API 8 (with NDS_OPT_RGB565): the shown screens' lines handed over while the core draws them, so that a
 * frontend can put them on its display without a 256 x 192 picture in between. fn(screen, y, lines, pix): lines
 * y .. y+lines-1 of screen (0 top, 1 bottom) of the frame being run, pix = lines rows of 256 RGB565 pixels (R in
 * the top 5 bits), 4-byte aligned, valid during the call only. A frame's lines come in order, 8 at a time, y = 0
 * first, before that frame's fe_vblank; nds_frame_t.strips then names the screens that are complete (a screen whose
 * bit is clear was not finished: what was sent of it must not be shown). fn = NULL: rgb565[] again. Takes effect at
 * the next frame's first line; call it between frames (from fe_vblank or outside nds_core_run). */
typedef void (*nds_strip_fn)(int screen, int y, int lines, const uint16_t *pix);
void nds_core_set_strips(nds_strip_fn fn);

/* FE_API 6: the frontend's draw decisions further ahead, so the core skips the 3D geometry no shown frame needs. Called
 * from fe_vblank(N) right after nds_core_set_render (which covers frame N+1): bit k of mask = frame N+2+k will be drawn,
 * k = 0..7 (the bits above are ignored; a frontend that knows only one frame ahead sets bit 0 and its best guess for the
 * rest). The core then leaves undone the geometry work only the picture needs (vertex transforms, lighting, culling,
 * clipping, the polygon lists) for 3D frames that none of the frames drawn will show (with the screens of
 * nds_core_set_shown, and the game's own swap rate), and does it after all the moment the picture is needed (the
 * rasteriser, a display capture, a state save, RAM_COUNT): a wrong guess costs time, never a pixel. Nothing the game can
 * observe changes (every register, RAM_COUNT included, the timing). A state file saved after skipped frames has the
 * same polygon and vertex lists within their counts; values the run never reads before writing them may differ (list
 * entries past the counts, a clip matrix not yet computed, the last polygon's size and first vertex), and a loaded state
 * goes on exactly as the saving run did. NDS_RENDER_AHEAD_OFF (the default) changes nothing: no skip, not even for a
 * hidden screen. Kept across opens, as set_render and set_shown are. The core allocates 456 KB at the first skipped frame
 * (nds_core_geom_skip_heap_bytes; 464 KB before geom3) and skips nothing if it cannot. */
#define NDS_RENDER_AHEAD_OFF 0xFFFFFFFFu
void nds_core_set_render_ahead(uint32_t mask);

/* Soft reset: the same ROM from power-on, battery save kept. Returns 0 or negative. */
int nds_core_reset(void);

/* Battery save (backup memory). dirty: nonzero when changed since the last flush. flush: write it to path (and clear
 * dirty). load: a save of any kind (noods_core.cpp); 0, -1 no save this game can use, -2 not read, -3 no memory. */
int nds_core_backup_dirty(void);
int nds_core_backup_flush(const char *path);
int nds_core_backup_load(const char *path);

/* Save states by path. Fixed-width fields only; the format is versioned (DESIGN.md 3). */
int nds_core_state_save(const char *path);
int nds_core_state_load(const char *path);

/* FE_API 5: the same four on a stream the caller opened and closes (a file on the USB drive through the frontend's
 * vfs.h, or memory): the same bytes and the same return values as the path forms. save_fp writes from the stream's
 * position (a state: header, every part, the "FRMS" frame-counter trailer; a save: the backup memory) and returns 0
 * only when nothing failed (ferror); it does not close or flush past what fwrite did, so the caller's fclose result
 * is part of the outcome. load_fp needs a seekable stream: a state is read from offset 0 (its trailer from 8 before
 * the end), a save's size is the stream's size. A state load (either form) returns -1 with the machine untouched
 * (no state: too short, another tag or version), or -2 when a read failed after the machine was partly read over:
 * the core is then dead (nds_core_run runs no frame) until the next open, reset or whole load; the caller closes the
 * game and writes nothing of it (review-usbdrive2 N2). */
int nds_core_state_save_fp(FILE *f);
int nds_core_state_load_fp(FILE *f);
int nds_core_backup_flush_fp(FILE *f);
int nds_core_backup_load_fp(FILE *f);

/* FE_API 5: from inside a frame (a ROM read that failed for good: rom_read, the frontend's): nds_core_run returns at
 * the next safe point without calling fe_vblank for the frame it was in. The safe point is where the core's run loop
 * looks at its `running` flag: the end of the scheduler task the CPUs are in (Interpreter::runCoreNds and the block
 * interpreter / JIT drivers check it between tasks: interp.c interp_g_running), so the CPUs run on at most to the next
 * scheduled event (a scanline's events: a few thousand cycles), never to the frame's end. Cleared by the return. */
void nds_core_request_stop(void);

/* ---- FE_API 9: core-owned frontend hooks, heap sizing, 3D/JIT status and telemetry ---- */

/* Save-type database callback (used when NDS_OPT_SAVE_DB is set). header: first 0x200 ROM bytes.
 * Returns backup memory size in bytes (0, 0x200, 0x2000, ...), or -1 for "unknown, let the core detect it".
 * NULL clears the hook. */
typedef int32_t (*nds_save_db_fn)(const uint8_t *header, uint32_t rom_size);
void nds_core_set_save_db(nds_save_db_fn fn);

/* Core log callback: each call gets one line of text without a trailing newline. NULL (default) = stderr. */
typedef void (*nds_log_fn)(const char *line);
void nds_core_set_log(nds_log_fn fn);

/* Monotonic generation counter for the RGB565 framebuffer of screen (0=top, 1=bottom). Unchanged between frames
 * only when the screen's RGB565 pixels are bit-identical and untouched; 0 means unknown/always redraw. */
uint32_t nds_core_frame_gen(int screen);

/* Direct portrait turn into the frontend's LCD buffer (with NDS_OPT_RGB565 and no strip sink, single shown screen):
 * pixel (x, y) of screen (0 top, 1 bottom) goes to dst[x * pitch - y] (pitch even, dst - 1 4-byte aligned).
 * dst NULL disables (default; reset by open/reset/close). Returns 0, or -1 on bad args or unsupported core. */
int nds_core_set_turn(int screen, uint16_t *dst, uint32_t pitch);
/* Turn state of the frame just handed to fe_vblank: NDS_TURNED = written into the target; NDS_TURN_SAME = unchanged
 * from the last turned frame; 0 = not turned (use rgb565[] or skip). */
enum { NDS_TURN_SAME = 1, NDS_TURNED = 2 };
int nds_core_turned(int screen);

/* Pre-open heap sizing queries for the frontend's memory probe (0 when a subsystem is absent or disabled). */
uint32_t nds_core_sizeof(void);
uint32_t nds_core_blk_heap_bytes_for(int jit);
uint32_t nds_core_jit_heap_bytes(void);
void     nds_core_jit_arena_sizes(uint32_t *arm9, uint32_t *arm7, uint32_t *extra);
uint32_t nds_core_r3d_arena_bytes(void);
uint32_t nds_core_geom_skip_heap_bytes(void);
uint32_t nds_core_dl_cache_heap_bytes(void);
uint32_t nds_core_heap_highwater(void);

/* 3D rasteriser mode active after nds_core_open ("FAST", "FAST (NO ARENA: EXACT)", "EXACT", "ORACLE"). */
const char *nds_core_r3d_mode_text(void);
/* Enable/disable lazy geometry recording before nds_core_open (matches whether geom skip heap was reserved). */
void nds_core_set_geom_lazy(int on);

/* The core's speed-ups that a player can switch off when a game draws wrong with them (the settings' hidden key harvest):
 * 1 = on (what a core starts with), 0 = off. Before nds_core_open. They change no picture and no sound; a core without
 * such switches ignores the call. */
void nds_core_set_speedups(int on);

/* Which sound driver plays for the game about to open: 0 the game's own; 1 to 3 the core's replacement (1 strict, 2 known
 * builds of the driver, 3 any it recognises). -1 = this core has no replacement (the call is ignored). */
void nds_core_set_sound_driver(int mode);
int nds_core_sound_driver(void);
/* The last change of the sound driver that plays: returns a number that moves with each change (0 = none yet), and in out
 * (may be NULL) its kind, one of NDS_SOUND_WHY_*, the frame (~0: inside a state's load) and two numbers for the log. */
enum { NDS_SOUND_WHY_NONE, NDS_SOUND_WHY_INIT, NDS_SOUND_WHY_RESUMED, NDS_SOUND_WHY_TRAILER, NDS_SOUND_WHY_WAIT,
       NDS_SOUND_WHY_UNKNOWN, NDS_SOUND_WHY_NO_RESUME, NDS_SOUND_WHY_FAIL, NDS_SOUND_WHY_HANDOFF, NDS_SOUND_WHY_NO_FAST };
uint32_t nds_core_sound_driver_why(uint32_t out[4]);

/* Tests: make the core's memory run out. alloc (NULL = calloc again) serves the interpreter's and the JIT's blocks;
 * ring_fails = 1 refuses the sound ring. Returns 0, or -1 when this core has neither. */
int nds_core_test_no_memory(void *(*alloc)(size_t n, size_t size), int ring_fails);

/* JIT start-up self-test and open-core status. NDS_JIT_NOT_BUILT = no JIT in this build (not a JST_* bit). */
#define NDS_JIT_NOT_BUILT 0x80000000u
uint32_t nds_jit_selftest_mask(void);

typedef struct nds_jit_info_t {
    uint32_t on;                         /* 1 = the JIT runs this core's slices */
    uint32_t arena[2], arena_bytes[2];   /* host address and size of the ARM9 / ARM7 arena (heap) */
    uint32_t arena_used[2];              /* bytes in use now */
    uint32_t stub_bytes;                 /* the stubs' copy at each arena's start */
    uint32_t image_stubs;                /* the stubs' original in the program image (never run) */
    uint32_t reach_margin;               /* bytes of the +-32 MB bl reach left over the widest branch in an arena */
    uint32_t heap_bytes;                 /* the JIT's part of the heap */
    uint32_t blocks[2], flushes[2], fallbacks[2], helpers[2], interp[2], compiles_failed[2], invals[2];
    char fatal[160];                     /* the last jit fatal error's text, "" = none */
} nds_jit_info_t;
int nds_jit_info(nds_jit_info_t *out);
int nds_jit_zone(uint32_t *used, uint32_t *size);
const char *nds_jit_fatal_text(void);

/* Video, 3D geometry, SPU and profiler-task stats/hooks since open. */
typedef struct nds_video_stats_t {
    uint32_t frames, capture_frames, capture_lines, late_3d_lines;
    uint32_t lines_2d[2], lines_3d, partial;
} nds_video_stats_t;
void nds_core_video_stats(nds_video_stats_t *out);

typedef struct nds_geom_stats_t {
    uint32_t swaps, skipped_swaps, replays_in, replays_out, replay_cmds, ramcount_reads, ramcount_replays;
    uint32_t record_full, snapshots, record_fail, record_max, replays;
    uint32_t skip_tests, skip_mtx_reads, catch_ups, catch_up_ops, compactions, compact_run, compact_full, stat_clears;
} nds_geom_stats_t;
void nds_core_geom_stats(nds_geom_stats_t *out);

/* Wrap (1) or unwrap (0) the open core's scheduler tasks in profiler buckets; returns wrapped count or -1. */
int nds_core_prof_tasks(int on);

/* Cumulative SPU samples mixed (0 when untracked or silent). */
uint64_t nds_core_spu_mixed_samples(void);

#ifdef __cplusplus
}
#endif
#endif
