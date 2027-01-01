/* A fake platform (platform.h) and a fake core (fe_api.h's core half) for fe_units. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "fake.h"
#include "platform.h"

static uint16_t scr[SCREEN_W * SCREEN_H];
char fake_files_dir[512] = "build/tests/fe_units/files", fake_program[512];
uint32_t fake_ticks;
uint16_t *platform_screen(void) { return scr; }
void platform_present(const app_rect *d, int n, uint32_t g) { (void) d; (void) n; (void) g; }
int platform_present_direct(const uint16_t *s, app_rect r, const app_rect *e, int n, uint32_t g) { (void) s; (void) r; (void) e; (void) n; (void) g; return 0; }
void platform_poll(void) {}
int platform_key_down(int k) { (void) k; return 0; }
int platform_key_pressed(int k) { (void) k; return 0; }
int platform_any_key_down(void) { return 0; }
void platform_touchpad(pad_state *o) { memset(o, 0, sizeof *o); }
uint32_t platform_ticks(void) { return fake_ticks; }
uint32_t platform_time(void) { return 1795867200u + fake_ticks / TICK_HZ; }
void platform_wait_until(uint32_t t) { if ((int32_t) (t - fake_ticks) > 0) fake_ticks = t; }
void platform_wait_ui(uint32_t t) { platform_wait_until(t); }
const char *platform_games_dir(void) { return "."; }
const char *platform_files_dir(void) { return fake_files_dir; }
const char *platform_program_path(void) { return fake_program[0] ? fake_program : NULL; }
void platform_log(const char *fmt, ...) { (void) fmt; }
void platform_note_screen(const char *a, const char *b) { (void) a; (void) b; }
void platform_note_frame(uint32_t f) { (void) f; }
int platform_script_ds_input(uint32_t n, uint32_t *k, int *t, uint32_t *x, uint32_t *y) { (void) n; (void) k; (void) t; (void) x; (void) y; return 0; }
int platform_quit_requested(void) { return 1; }

/* ---- the core ---- */
uint8_t fake_backup[FAKE_BACKUP];
int fake_dirty;
uint32_t fake_audio_left;      /* frames the ring still holds */
uint32_t fake_audio_pos;       /* sample index of the sine */
int fake_audio_hz = 1000;

uint32_t nds_core_audio_read(int16_t *dst, uint32_t max)
{
    uint32_t n = max < fake_audio_left ? max : fake_audio_left;
    for (uint32_t i = 0; i < n; i++, fake_audio_pos++) {
        int16_t v = (int16_t) lround(16000.0 * sin(2 * M_PI * fake_audio_hz * fake_audio_pos / 32728.0));
        dst[2 * i] = v;
        dst[2 * i + 1] = (int16_t) -v;
    }
    fake_audio_left -= n;
    return n;
}
uint32_t nds_core_audio_avail(void) { return fake_audio_left; }
int nds_core_backup_dirty(void) { return fake_dirty; }
int nds_core_backup_flush(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int ok = fwrite(fake_backup, 1, FAKE_BACKUP, f) == FAKE_BACKUP;
    ok = (fclose(f) == 0) && ok;
    if (ok) fake_dirty = 0;
    return ok ? 0 : -1;
}
int fake_load_error;
int fake_state_resets_backup;
uint8_t fake_state_backup[FAKE_BACKUP];
int nds_core_backup_load(const char *path)
{
    if (fake_load_error) return fake_load_error;
    FILE *f = fopen(path, "rb");
    if (!f) return -2;
    if (fseek(f, 0, SEEK_END) != 0 || ftell(f) != FAKE_BACKUP || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return -1;
    }
    int ok = fread(fake_backup, 1, FAKE_BACKUP, f) == FAKE_BACKUP;
    fclose(f);
    return ok ? 0 : -2;
}
static uint32_t state_value;
uint32_t fake_state_value;
int nds_core_state_save(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fwrite(&fake_state_value, 4, 1, f);
    fclose(f);
    return 0;
}
int nds_core_state_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    int ok = fread(&state_value, 4, 1, f) == 1;
    fclose(f);
    if (ok) {
        fake_state_value = state_value;
        if (fake_state_resets_backup) {
            memcpy(fake_backup, fake_state_backup, FAKE_BACKUP);
            fake_dirty = 0;
        }
    }
    return ok ? 0 : -1;
}

void app_busy_draw(const char *text, unsigned step) { (void) text; (void) step; }

/* ---- the JIT's calls (jitmode.c) ---- */
uint32_t fake_jit_mask, fake_jit_tests;
nds_jit_info_t fake_jit_info;
char fake_jit_fatal[160];
nds_log_fn fake_log_hook;
int fake_settings_writes, fake_settings_fail;
int fake_jit_marker_at_test;   /* the program file said jit_state=TESTING when the self-test ran */
int fake_jit_cpu_at_test;      /* ... and cpu_jit=1 (review-fejit 7: never) */
char *selfstore_read(const char *program_path);
uint32_t nds_jit_selftest_mask(void)
{
    char *t = fake_program[0] ? selfstore_read(fake_program) : NULL;
    fake_jit_marker_at_test = t && strstr(t, "\njit_state=TESTING\n") != NULL;
    fake_jit_cpu_at_test = t && strstr(t, "\ncpu_jit=1\n") != NULL;
    free(t);
    fake_jit_tests++;
    return fake_jit_mask;
}
void nds_core_set_log(nds_log_fn fn) { fake_log_hook = fn; }
uint32_t fake_jit_heap = 2625536;   /* 0: a build without the JIT (CPU=noods), review-fejit2 N4 */
uint32_t nds_core_jit_heap_bytes(void) { return fake_jit_heap; }
int nds_jit_info(nds_jit_info_t *out) { *out = fake_jit_info; return fake_jit_info.on ? 0 : -1; }
int nds_jit_zone(uint32_t *used, uint32_t *size) { used[0] = used[1] = size[0] = size[1] = 0; return -1; }
const char *nds_jit_fatal_text(void) { return fake_jit_fatal; }
int config_save(void);
int fake_settings_busy;       /* app_settings_try: the USB tree stays busy (nothing written) */
int fake_settings_now_fail;   /* only app_settings_now fails (the OK writes) */
int app_settings_now(void) { fake_settings_writes++; return fake_settings_fail || fake_settings_now_fail ? 0 : config_save(); }
int app_settings_try(void)
{
    if (fake_settings_busy) return -1;
    fake_settings_writes++;
    return fake_settings_fail ? 0 : config_save();
}
/* ---- M7: the SRAM mover's calls (srammode.c; the real one is src/core/sram/sram.c) ---- */
int nds_sram;
uint32_t nds_sram_plan = 3;
int fake_sram_boot_ret, fake_sram_refuse, fake_sram_changed, fake_sram_on, fake_sram_starts, fake_sram_aborts;
int fake_sram_l2_refuse, fake_sram_l3, fake_sram_l3_refuse;   /* (l3: the build has level 3's pages) */
int sram_has_level3(void) { return fake_sram_l3; }
static int (*fake_sram_marker)(int on);
void sram_set_marker(int (*fn)(int on)) { fake_sram_marker = fn; }
int sram_boot(void) { return fake_sram_boot_ret; }
int sram_start(void)
{
    if (fake_sram_on) return 0;
    fake_sram_starts++;
    if (fake_sram_refuse || fake_sram_changed || !fake_sram_marker || !fake_sram_marker(1)) return -1;
    fake_sram_on = 1;
    return 0;
}
void sram_quit(void) { if (!fake_sram_on) return; fake_sram_on = 0; if (!fake_sram_changed) fake_sram_marker(0); }
void sram_abort(void) { fake_sram_on = 0; fake_sram_aborts++; }
int sram_active(void) { return fake_sram_on; }
uint32_t sram_pages_on(void) { return fake_sram_on && nds_sram == 1 ? 9 : fake_sram_on && nds_sram == 2 ? 35 : fake_sram_on && nds_sram == 5 ? (fake_sram_l3_refuse ? 35 : 48) : 0; }
uint32_t sram_pages_arena(void) { return fake_sram_on && nds_sram == 1 ? 2 : fake_sram_on && nds_sram == 2 ? 19 : 0; }
int sram_level(void) { return fake_sram_on ? (nds_sram == 5 && !fake_sram_l3_refuse && !fake_sram_l2_refuse ? 3 : (nds_sram == 2 || nds_sram == 5 || nds_sram == 4) && !fake_sram_l2_refuse ? 2 : 1) : 0; }
int sram_was_changed(void) { return fake_sram_changed; }
const char *sram_state(void) { return fake_sram_on ? "sram: fake on" : "sram: fake off"; }
char fake_osd_last[128];
int fake_osd_count;
void app_osd(const char *text)
{
    snprintf(fake_osd_last, sizeof fake_osd_last, "%s", text ? text : "");
    fake_osd_count++;
}
/* FE_API 5's stream forms (a drive game's saves: none in these tests) */
int nds_core_state_save_fp(FILE *f) { (void) f; return -1; }
int nds_core_state_load_fp(FILE *f) { (void) f; return -1; }
int fake_flush_fp_fails;   /* fe/polish1: 1 = nds_core_backup_flush_fp fails (no memory for the save's copy) */
int nds_core_backup_flush_fp(FILE *f)
{
    if (fake_flush_fp_fails || fwrite(fake_backup, 1, FAKE_BACKUP, f) != FAKE_BACKUP || fflush(f)) return -1;
    fake_dirty = 0;
    return 0;
}
int nds_core_backup_load_fp(FILE *f) { (void) f; return -1; }
void nds_core_request_stop(void) {}
/* fe/prof1: what proflog.c reads of the core and app.c */
void nds_core_video_stats(nds_video_stats_t *out) { memset(out, 0, sizeof *out); }
/* geom2: the geometry skip's counters (the logger's gskip / grepl columns) */
uint32_t fake_geom_skipped, fake_geom_replays;
void nds_core_geom_stats(nds_geom_stats_t *out)
{
    memset(out, 0, sizeof *out);
    out->skipped_swaps = fake_geom_skipped;
    out->replays = fake_geom_replays;
}
uint32_t nds_core_heap_highwater(void) { return 0; }
int nds_core_prof_tasks(int on) { (void) on; return -1; }
uint32_t nds_core_frame_count(void) { return 0; }
const char *nds_core_r3d_mode_text(void) { return "FAST"; }
uint32_t app_core_flags(void) { return 0; }
void nds_core_set_shown(uint32_t mask) { (void) mask; }
