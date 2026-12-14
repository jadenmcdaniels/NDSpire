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

int nds_core_state_save(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    uint32_t st[8] = { 0x53544154u, 1, frames_done, keys, touch_x, touch_y, touch_down, lid };
    int ok = fwrite(st, sizeof st, 1, f) == 1;
    fclose(f);
    return ok ? 0 : -1;
}

int nds_core_state_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    uint32_t st[8];
    int ok = fread(st, sizeof st, 1, f) == 1 && st[0] == 0x53544154u && st[1] == 1;
    fclose(f);
    if (!ok) return -1;
    frames_done = st[2]; keys = st[3]; touch_x = st[4]; touch_y = st[5]; touch_down = st[6]; lid = st[7];
    return 0;
}

uint32_t nds_core_run(uint32_t frames)
{
    while (opened && frames_done < frames) {
        render();
        frame.frame_no = frames_done;
        frame.fb[0] = fbs[0];
        frame.fb[1] = fbs[1];
        frame.rgb565[0] = frame.rgb565[1] = NULL;
        frames_done++;
        if (fe_vblank(&frame)) break;
    }
    return frames_done;
}

/* FE_API 2: the stub mixes nothing and always draws both screens. */
uint32_t nds_core_audio_read(int16_t *dst, uint32_t max_frames) { (void) dst; (void) max_frames; return 0; }
uint32_t nds_core_audio_avail(void) { return 0; }
void nds_core_set_shown(uint32_t mask) { (void) mask; }
void nds_core_set_render(int on) { (void) on; }
void nds_core_set_render_ahead(uint32_t mask) { (void) mask; }   /* FE_API 6 */
int nds_core_spu_silent(int mode) { (void) mode; return 0; }   /* FE_API 7 */
int nds_core_reset(void) { return -1; }
