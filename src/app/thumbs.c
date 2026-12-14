/* Save states' pictures (thumbs.h). Branch fe/usbdrive: every file call through vfs.h, so a game on the USB drive keeps
 * its pictures file beside its states on the drive (saves.c's paths); written there whole with the donors' safe
 * replace (vfs_put: nspire-usbms usbms_put, from this table in memory). */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "dev_quiet.h"
#include "platform.h"
#include "thumbs.h"
#include "uikit.h"
#include "vfs.h"

static uint8_t file[THUMB_FILE];   /* the running game's file as it is on disk */
static char path[512], game[512];
static int have;

static uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t) p[3] << 24; }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t) v; p[1] = (uint8_t) (v >> 8); p[2] = (uint8_t) (v >> 16); p[3] = (uint8_t) (v >> 24); }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t) v; p[1] = (uint8_t) (v >> 8); }

/* screen pic (256x192) into a w x h place of out at x, y */
static void put_screen(uint16_t *out, int x, int y, int w, int h, const uint16_t *pic)
{
    static uint16_t tmp[THUMB_W * THUMB_H];
    uk_scale(tmp, w, h, pic, DS_W, DS_H, DS_W);
    for (int j = 0; j < h; j++) memcpy(out + (y + j) * THUMB_W + x, tmp + j * w, (size_t) w * 2);
}

void thumb_make(const view_state *v, const uint16_t *top, const uint16_t *bottom, uint16_t out[THUMB_W * THUMB_H])
{
    screen_place pl[2];
    const uint16_t *pics[2] = { top, bottom };
    layout_places(v, pl);
    memset(out, 0, THUMB_W * THUMB_H * 2);
    int n = (pl[0].kind != 0) + (pl[1].kind != 0);
    if (n == 1 || v->layout == LAYOUT_INSET) {
        int main = pl[0].kind == PLACE_1X ? 0 : pl[1].kind == PLACE_1X ? 1 : pl[0].kind ? 0 : 1;
        put_screen(out, 0, 0, THUMB_W, THUMB_H, pics[main]);
        if (n == 2) put_screen(out, THUMB_W - 24, 0, 24, 18, pics[main ^ 1]);   /* the inset, top right */
        return;
    }
    int first = v->swap ? 1 : 0;
    if (v->layout == LAYOUT_STACKED) {
        put_screen(out, 24, 0, 48, 36, pics[first]);
        put_screen(out, 24, 36, 48, 36, pics[first ^ 1]);
    } else {
        put_screen(out, 0, 18, 48, 36, pics[first]);
        put_screen(out, 48, 18, 48, 36, pics[first ^ 1]);
    }
}

static void base_path(const char *game_path, char *out, size_t n)
{
    char sav[512];
    saves_battery_path(game_path, sav, sizeof sav);   /* <files>/<game>.sav.tns */
    size_t len = strlen(sav);
    if (len > 8) sav[len - 8] = 0;
    snprintf(out, n, "%s.thm.tns", sav);
}

void thumbs_path(const char *game_path, char *out, size_t n) { base_path(game_path, out, n); }

static int valid_header(const uint8_t *h)
{
    return !memcmp(h, "NDS4THM1", 8) && h[8] == THUMB_W && h[9] == 0 && h[10] == THUMB_H && h[11] == 0 &&
           h[12] == STATE_SLOTS;
}

static void empty_file(void)
{
    memset(file, 0, sizeof file);
    memcpy(file, "NDS4THM1", 8);
    put16(file + 8, THUMB_W);
    put16(file + 10, THUMB_H);
    put16(file + 12, STATE_SLOTS);
}

/* review-ui U3: the table in memory is the file's only once the file was read (or is absent or broken: then there is
 * nothing to keep). A file that is there but could not be read (no file slot, no heap, a read error) leaves
 * `loaded` 0: no save writes the file from an empty table; the next save reads it again and merges into it the
 * records saved since (`dirty`), which a read never overwrites. */
static int loaded;
static uint8_t dirty[STATE_SLOTS + 1];
static int held;   /* review-ui U5: records kept back from a write while the USB tree was busy */
static int write_file(const char *p);
/* the whole table: on the drive with its safe replace (vfs_put), on the calculator through saves.c's */
static int write_whole(void) { return vfs_on_drive(path) ? (vfs_put(path, file, sizeof file) ? 0 : -1) : saves_write_file(path, write_file); }

static void read_table(void)
{
    struct vfs_entry st;
    loaded = 0;
    if (vfs_stat(path, &st)) {   /* absent: nothing to keep */
        for (int s = 1; s <= STATE_SLOTS; s++)
            if (!dirty[s]) memset(file + 16 + (s - 1) * THUMB_REC, 0, THUMB_REC);
        loaded = 1;
        return;
    }
    FILE *f = vfs_fopen(path, "rb");
    if (!f) { platform_log("thumbs: %s is there but did not open: kept as it is", path); return; }
    uint8_t h[16];
    int broken = fread(h, 1, 16, f) != 16 || !valid_header(h);
    for (int s = 1; s <= STATE_SLOTS && !broken; s++) {
        uint8_t *r = file + 16 + (s - 1) * THUMB_REC;
        if (dirty[s]) { if (fseek(f, THUMB_REC, SEEK_CUR)) broken = 1; continue; }
        if (fread(r, 1, THUMB_REC, f) != THUMB_REC) broken = 1;
    }
    int error = ferror(f);
    fclose(f);
    if (error) { platform_log("thumbs: %s did not read: kept as it is", path); return; }
    if (broken)   /* a short or foreign file: nothing in it to keep */
        for (int s = 1; s <= STATE_SLOTS; s++)
            if (!dirty[s]) memset(file + 16 + (s - 1) * THUMB_REC, 0, THUMB_REC);
    loaded = 1;
}

void thumbs_open(const char *game_path)
{
    snprintf(game, sizeof game, "%s", game_path);
    base_path(game_path, path, sizeof path);
    saves_recover(path);
    memset(dirty, 0, sizeof dirty);
    empty_file();
    read_table();
    have = 1;
}

int thumbs_pending(void) { return have && held; }

int thumbs_flush(void)
{
    if (!thumbs_pending()) return 0;
    held = 0;   /* one try (a file that does not read stays in memory: U3) */
    if (!loaded) read_table();
    if (!loaded) return -1;
    dev_quiet_note_write();
    int res = write_whole();
    platform_log("thumbs: the held pictures to %s: %d", path, res);
    if (!res) memset(dirty, 0, sizeof dirty);
    return res;
}

void thumbs_close(void)
{
    if (thumbs_pending()) {
        if (!dev_quiet_why()) thumbs_flush();
        else platform_log("thumbs: the held pictures dropped (USB still busy at the game's end)");
    }
    held = 0;
    have = 0;
}

void thumbs_drop(void) { held = 0; }

static int write_file(const char *p)
{
    FILE *f = fopen(p, "wb");
    if (!f) return -1;
    int ok = fwrite(file, 1, sizeof file, f) == sizeof file;
    if (fclose(f)) ok = 0;
    return ok ? 0 : -1;
}

static long state_size(const char *game_path, int slot, uint32_t *mtime)
{
    char st[512];
    struct vfs_entry s;
    saves_state_path(game_path, slot, st, sizeof st);
    if (vfs_stat(st, &s) || s.is_dir) return -1;
    if (mtime) *mtime = s.mtime;
    return (long) s.size;
}

/* review-ui U1: what ties a picture to its state besides the size (a game's states are all one size): FNV-1a over
 * the state's first 4 KB and its last 8 bytes (the core's frame-counter trailer, which every save changes). Never 0
 * for a state that was read (0: the record of an older picture file, or no state). Ours, not the file system's
 * times (stat's times on Ndless are unproven). */
static uint32_t state_sig(const char *game_path, int slot)
{
    char st[512];
    static uint8_t buf[4096];
    saves_state_path(game_path, slot, st, sizeof st);
    FILE *f = vfs_fopen(st, "rb");
    if (!f) return 0;
    uint32_t h = 2166136261u;
    size_t n = fread(buf, 1, sizeof buf, f);
    for (size_t i = 0; i < n; i++) h = (h ^ buf[i]) * 16777619u;
    if (n == sizeof buf && !fseek(f, -8, SEEK_END) && fread(buf, 1, 8, f) == 8)
        for (int i = 0; i < 8; i++) h = (h ^ buf[i]) * 16777619u;
    fclose(f);
    return h | 1;
}

int thumbs_save(int slot, const uint16_t *pic, uint32_t time, int write_now)
{
    if (!have || slot < 1 || slot > STATE_SLOTS) return -1;
    long size = state_size(game, slot, NULL);
    if (size < 0) return -1;
    uint32_t sig = state_sig(game, slot);
    uint8_t *r = file + 16 + (slot - 1) * THUMB_REC;
    put32(r, 1);
    put32(r + 4, time);
    put32(r + 8, (uint32_t) size);
    put32(r + 12, sig);
    for (int i = 0; i < THUMB_W * THUMB_H; i++) put16(r + 16 + 2 * i, pic[i]);
    dirty[slot] = 1;
    if (!write_now) {
        held = 1;
        platform_log("thumbs: slot %d held until USB is quiet", slot);
        return 0;
    }
    held = 0;
    if (!loaded) read_table();
    if (!loaded) {
        platform_log("thumbs: slot %d kept in memory (%s could not be read)", slot, path);
        return -1;
    }
    dev_quiet_note_write();
    int res = write_whole();
    platform_log("thumbs: slot %d to %s: %d", slot, path, res);
    if (!res) memset(dirty, 0, sizeof dirty);
    return res;
}

int thumbs_slot(int slot, const uint16_t **pic, uint32_t *time, uint32_t *size)
{
    uint32_t mtime = 0;
    *pic = NULL;
    if (!have || slot < 1 || slot > STATE_SLOTS) return 0;
    long sz = state_size(game, slot, &mtime);
    if (sz < 0) return 0;
    *size = (uint32_t) sz;
    *time = mtime;
    const uint8_t *r = file + 16 + (slot - 1) * THUMB_REC;
    if (get32(r) == 1 && get32(r + 8) == (uint32_t) sz && get32(r + 12) == state_sig(game, slot)) {
        *time = get32(r + 4);
        *pic = (const uint16_t *) (r + 16);   /* little-endian RGB565 in place (both builds are little-endian) */
    }
    return 1;
}

int thumbs_heads(const char *game_path, uint32_t heads[STATE_SLOTS][4])
{
    char p[512];
    uint8_t h[16];
    int ok = 0;
    memset(heads, 0, sizeof(uint32_t) * STATE_SLOTS * 4);
    base_path(game_path, p, sizeof p);
    FILE *f = vfs_fopen(p, "rb");
    if (!f) return 0;
    if (fread(h, 1, 16, f) == 16 && valid_header(h)) {
        ok = 1;
        for (int s = 0; s < STATE_SLOTS && ok; s++) {
            uint8_t r[16];
            ok = !fseek(f, 16 + (long) s * THUMB_REC, SEEK_SET) && fread(r, 1, 16, f) == 16;
            for (int k = 0; ok && k < 4; k++) heads[s][k] = get32(r + 4 * k);
        }
    }
    fclose(f);
    return ok;
}

int thumbs_slot_time(const char *game_path, int slot, const uint32_t *head, uint32_t *time)
{
    uint32_t mtime = 0;
    long sz = state_size(game_path, slot, &mtime);
    if (sz < 0) return 0;
    *time = mtime;
    if (head && head[0] == 1 && head[2] == (uint32_t) sz && head[3] == state_sig(game_path, slot)) *time = head[1];
    return 1;
}

int thumbs_info(const char *game_path, int slot, uint32_t *time, uint32_t *size)
{
    uint32_t heads[STATE_SLOTS][4], mtime;
    long sz = state_size(game_path, slot, &mtime);
    if (sz < 0) return 0;
    *size = (uint32_t) sz;
    int ok = thumbs_heads(game_path, heads);
    return thumbs_slot_time(game_path, slot, ok ? heads[slot - 1] : NULL, time);
}
