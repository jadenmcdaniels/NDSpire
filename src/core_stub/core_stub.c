/* A stand-in core that implements the "core provides" half of fe_api.h, so the headless runner, the
 * test runner and the three builds work before NooDS arrives (WI-2 replaces this file in CORE_SRCS).
 * Each frame is a pure function of (ROM first 4 KB, frame number, keys, touch, lid), so frame
 * hashes change when input changes and are identical on host and arm. */
#include <stdio.h>
#include <string.h>
#include "fe_api.h"

static uint32_t fbs[2][NDS_SCREEN_W * NDS_SCREEN_H];
static nds_frame_t frame;
static uint32_t frames_done, keys, touch_x, touch_y, touch_down, lid, seed;
static int opened;
static volatile int stop_req;

int nds_core_open(const nds_options_t *opt)
{
    uint8_t head[4096];
    if (!opt || opt->version != FE_API_VERSION) return -2;
    int32_t n = rom_read(0, head, sizeof head);
    if (n < 0) return -1;
    seed = 2166136261u;
    for (int32_t i = 0; i < n; i++) seed = (seed ^ head[i]) * 16777619u;
    frames_done = keys = touch_x = touch_y = touch_down = lid = 0;
    opened = 1;
    return 0;
}

void nds_core_close(void) { opened = 0; }
uint32_t nds_core_frame_count(void) { return frames_done; }
void nds_core_set_keys(uint32_t k) { keys = k & 0xFFF; }
void nds_core_touch(uint32_t x, uint32_t y, int down) { touch_x = x; touch_y = y; touch_down = down != 0; }
void nds_core_lid(int closed) { lid = closed != 0; }
int nds_core_backup_dirty(void) { return 0; }
int nds_core_backup_flush(const char *p) { (void) p; return 0; }
int nds_core_backup_load(const char *p) { (void) p; return 0; }

static void render(void)
{
    for (int s = 0; s < 2; s++) {
        uint32_t *p = fbs[s];
        uint32_t base = seed + frames_done * 0x9E3779B1u + (uint32_t) s * 0x1234567u + keys * 0x10001u + lid * 77u;
        for (uint32_t y = 0; y < NDS_SCREEN_H; y++)
            for (uint32_t x = 0; x < NDS_SCREEN_W; x++) {
                uint32_t v = base + x * 0x3F1u + y * 0x1F7Bu;
                v ^= v >> 13;
                if (s == 1 && touch_down && x + 2 >= touch_x && x <= touch_x + 2 && y + 2 >= touch_y && y <= touch_y + 2)
                    v = 0x3FFFF;
                p[y * NDS_SCREEN_W + x] = v & 0x3FFFF;
            }
    }
}

int nds_core_state_save_fp(FILE *f)
{
    if (!opened || !f) return -1;
    uint32_t st[8] = { 0x53544154u, 1, frames_done, keys, touch_x, touch_y, touch_down, lid };
    return fwrite(st, sizeof st, 1, f) == 1 && !ferror(f) ? 0 : -1;
}

int nds_core_state_load_fp(FILE *f)
{
    if (!opened || !f) return -1;
    uint32_t st[8];
    if (fseek(f, 0, SEEK_SET) || fread(st, sizeof st, 1, f) != 1 || st[0] != 0x53544154u || st[1] != 1) return -1;
    frames_done = st[2]; keys = st[3]; touch_x = st[4]; touch_y = st[5]; touch_down = st[6]; lid = st[7];
    return 0;
}

int nds_core_state_save(const char *path)
{
    if (!path) return -1;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int r = nds_core_state_save_fp(f);
    if (fclose(f) != 0) r = -1;
    return r;
}

int nds_core_state_load(const char *path)
{
    if (!path) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    int r = nds_core_state_load_fp(f);
    fclose(f);
    return r;
}

int nds_core_backup_flush_fp(FILE *f) { (void) f; return opened ? 0 : -1; }
int nds_core_backup_load_fp(FILE *f) { (void) f; return opened ? 0 : -1; }
void nds_core_request_stop(void) { stop_req = 1; }

uint32_t nds_core_run(uint32_t frames)
{
    stop_req = 0;
    while (opened && frames_done < frames && !stop_req) {
        render();
        frame.frame_no = frames_done;
        frame.strips = 0;
        frame.fb[0] = fbs[0];
        frame.fb[1] = fbs[1];
        frame.rgb565[0] = frame.rgb565[1] = NULL;
        frames_done++;
        if (fe_vblank(&frame)) break;
    }
    stop_req = 0;
    return frames_done;
}

/* FE_API 2/6/7/8: the stub mixes nothing and always draws both screens. */
uint32_t nds_core_audio_read(int16_t *dst, uint32_t max_frames) { (void) dst; (void) max_frames; return 0; }
uint32_t nds_core_audio_avail(void) { return 0; }
void nds_core_set_shown(uint32_t mask) { (void) mask; }
void nds_core_set_render(int on) { (void) on; }
void nds_core_set_strips(nds_strip_fn fn) { (void) fn; }         /* FE_API 8 */
void nds_core_set_render_ahead(uint32_t mask) { (void) mask; }   /* FE_API 6 */
int nds_core_spu_silent(int mode) { (void) mode; return 0; }     /* FE_API 7 */
int nds_core_reset(void) { return -1; }

/* FE_API 9: core-owned hooks, heap sizing, 3D/JIT status and telemetry (stub defaults). */
void nds_core_set_save_db(nds_save_db_fn fn) { (void) fn; }
void nds_core_set_log(nds_log_fn fn) { (void) fn; }
uint32_t nds_core_frame_gen(int screen) { (void) screen; return 0; }
int nds_core_set_turn(int screen, uint16_t *dst, uint32_t pitch) { (void) screen; (void) pitch; return dst ? -1 : 0; }
int nds_core_turned(int screen) { (void) screen; return 0; }
uint32_t nds_core_sizeof(void) { return 0; }
uint32_t nds_core_blk_heap_bytes_for(int jit) { (void) jit; return 0; }
uint32_t nds_core_jit_heap_bytes(void) { return 0; }
void nds_core_jit_arena_sizes(uint32_t *arm9, uint32_t *arm7, uint32_t *extra)
{
    if (arm9) *arm9 = 0;
    if (arm7) *arm7 = 0;
    if (extra) *extra = 0;
}
uint32_t nds_core_r3d_arena_bytes(void) { return 0; }
uint32_t nds_core_geom_skip_heap_bytes(void) { return 0; }
uint32_t nds_core_dl_cache_heap_bytes(void) { return 0; }
uint32_t nds_core_heap_highwater(void) { return 0; }
const char *nds_core_r3d_mode_text(void) { return "EXACT"; }
void nds_core_set_geom_lazy(int on) { (void) on; }
void nds_core_set_speedups(int on) { (void) on; }
void nds_core_set_sound_driver(int mode) { (void) mode; }
int nds_core_sound_driver(void) { return -1; }
uint32_t nds_core_sound_driver_why(uint32_t out[4]) { if (out) memset(out, 0, 4 * sizeof *out); return 0; }
int nds_core_test_no_memory(void *(*alloc)(size_t n, size_t size), int ring_fails) { (void) alloc; (void) ring_fails; return -1; }
uint32_t nds_jit_selftest_mask(void) { return NDS_JIT_NOT_BUILT; }
int nds_jit_info(nds_jit_info_t *out) { if (out) memset(out, 0, sizeof *out); return -1; }
int nds_jit_zone(uint32_t *used, uint32_t *size)
{
    if (used) used[0] = used[1] = 0;
    if (size) size[0] = size[1] = 0;
    return -1;
}
const char *nds_jit_fatal_text(void) { return ""; }
void nds_core_video_stats(nds_video_stats_t *out) { if (out) memset(out, 0, sizeof *out); }
void nds_core_geom_stats(nds_geom_stats_t *out) { if (out) memset(out, 0, sizeof *out); }
int nds_core_prof_tasks(int on) { (void) on; return -1; }
uint64_t nds_core_spu_mixed_samples(void) { return 0; }
