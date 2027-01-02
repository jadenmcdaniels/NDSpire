#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "banner.h"
#include "gamelist.h"
#include "romsrc.h"
#include "uikit.h"
#include "vfs.h"

static int ends_with(const char *s, const char *suffix)
{
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && !strcasecmp(s + a - b, suffix);
}

static int is_game(const char *name)
{
    if (name[0] == '.' || romsrc_is_ndz_part(name)) return 0;
    return ends_with(name, ".nds.tns") || ends_with(name, ".ndz.tns") || ends_with(name, ".nds") || ends_with(name, ".ndz");
}

/* Line `line` (0-based) of the English title (banner 0x340, UTF-16, lines split by '\n'), ASCII. */
static int banner_line(const uint8_t *banner, int line, char *out, int n)
{
    const uint8_t *t = banner + 0x340;
    int cur = 0, k = 0;
    for (int i = 0; i < 128; i++) {
        unsigned c = t[2 * i] | t[2 * i + 1] << 8;
        if (!c) break;
        if (c == '\n') { if (cur == line) break; cur++; continue; }
        if (cur == line && k < n - 1) out[k++] = c >= 0x20 && c <= 0x7E ? (char) c : c == 0xE9 ? 'e' : '?';
    }
    out[k] = 0;
    return k > 0;
}

static int by_title(const void *a, const void *b)
{
    return strcasecmp(((const game_entry *) a)->title, ((const game_entry *) b)->title);
}

static int by_file(const void *a, const void *b)
{
    const game_entry *x = a, *y = b;
    if (x->kind != y->kind) return x->kind - y->kind;   /* games, then folders (GE_GAME < GE_FOLDER) */
    return strcasecmp(x->file, y->file);
}

/* the header and banner into g (romsrc_peek; the title the file's name without its extensions when there is none) */
static void fill_from_banner(game_entry *g, const uint8_t *hdr, const uint8_t *ban)
{
    memcpy(g->code, hdr + 0x0C, 4);
    for (int i = 0; i < 4; i++) if (g->code[i] < 0x20 || g->code[i] > 0x7E) g->code[i] = '?';
    int has_banner = 0;
    for (int i = 0; i < 0x840 && !has_banner; i++) has_banner = ban[i] != 0;
    if (has_banner && banner_line(ban, 0, g->title, sizeof g->title)) {
        banner_icon_rgb565(ban, g->icon);
        g->accent = uk_accent_of(ban);
        for (int l = 2; l >= 1; l--)
            if (banner_line(ban, l, g->author, sizeof g->author)) break;
        g->has_icon = 1;
    }
}

static void title_of_file(game_entry *g)
{
    size_t n = (size_t) snprintf(g->title, sizeof g->title, "%s", g->file);
    if (n >= sizeof g->title) {   /* (cut at a whole letter) */
        n = sizeof g->title - 1;
        while (n && (g->file[n] & 0xC0) == 0x80) n--;
        g->title[n] = 0;
    }
    char *dot;
    while ((dot = strrchr(g->title, '.')) && (!strcasecmp(dot, ".tns") || !strcasecmp(dot, ".nds") || !strcasecmp(dot, ".ndz")))
        *dot = 0;
}

static game_entry *grow(game_entry **list, int *n, int *cap)
{
    if (*n == *cap) {
        game_entry *nl = realloc(*list, (size_t) (*cap = *cap ? *cap * 2 : 16) * sizeof **list);
        if (!nl) return NULL;
        *list = nl;
    }
    game_entry *g = &(*list)[(*n)++];
    memset(g, 0, sizeof *g);
    return g;
}

#define DRIVE_LIST_MAX 4096   /* gpSP nspire_drive_list: an enormous or damaged listing is cut there */

static int scan_drive(const char *dir, game_entry **out)
{
    game_entry *list = NULL, *g;
    int n = 0, cap = 0;
    vfs_dir *d = vfs_opendir(dir);
    struct vfs_entry e;
    while (d && n < DRIVE_LIST_MAX && vfs_readdir(d, &e) == 1) {
        if (e.name[0] == '.') continue;
        if (!e.is_dir && (!vfs_drive_game_name(e.name) || romsrc_is_ndz_part(e.name))) continue;
        if (strlen(e.name) > GAME_FILE_MAX) { platform_log("list: not shown, its name is over %d bytes: %s", GAME_FILE_MAX, e.name); continue; }
        if (!(g = grow(&list, &n, &cap))) break;
        snprintf(g->file, sizeof g->file, "%s", e.name);
        if (e.is_dir) {
            g->kind = GE_FOLDER;
            snprintf(g->title, sizeof g->title, "%.94s/", e.name);
        } else {
            g->kind = GE_GAME;
            g->is_ndz = strstr(e.name, ".ndz") != NULL || strstr(e.name, ".NDZ") != NULL;
            g->banner_due = 1;
            g->where = e.where;
            title_of_file(g);
        }
    }
    vfs_closedir(d);
    if (n) qsort(list, (size_t) n, sizeof *list, by_file);
    if ((g = grow(&list, &n, &cap))) {
        g->kind = GE_BACK;
        snprintf(g->file, sizeof g->file, "..");
        snprintf(g->title, sizeof g->title, "Back");
    }
    *out = list;
    return list ? n : 0;
}

int gamelist_banner_step(const char *dir, game_entry *list, int count, int first, int n)
{
    int k = -1;
    for (int i = first; i < first + n && i < count && k < 0; i++) if (i >= 0 && list[i].banner_due) k = i;
    static uint32_t last;         /* where the last one read begins: on from there, then from the drive's start */
    for (int turn = 0; turn < 2 && k < 0; turn++)
        for (int i = 0; i < count; i++)
            if (list[i].banner_due && (turn || list[i].where > last) && (k < 0 || list[i].where < list[k].where)) k = i;
    if (k < 0) return 0;
    game_entry *g = &list[k];
    last = g->where;
    static uint8_t hdr[0x200], ban[0x840];
    char path[600];
    g->banner_due = 0;
    snprintf(path, sizeof path, "%s%s%s", dir, dir[strlen(dir) - 1] == '/' ? "" : "/", g->file);
    if (!romsrc_peek(path, hdr, ban)) fill_from_banner(g, hdr, ban);
    else snprintf(g->facts, sizeof g->facts, "NOT A DS GAME, OR A SPLIT .NDZ"), g->facts_ok = 1;
    return 1;
}

int gamelist_scan(const char *dir, game_entry **out, int with_drive)
{
    if (vfs_on_drive(dir)) return scan_drive(dir, out);
    DIR *d = opendir(dir);
    game_entry *list = NULL;
    int n = 0, cap = 0;
    *out = NULL;
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (!is_game(e->d_name)) continue;
        if (strlen(e->d_name) > GAME_FILE_MAX) { platform_log("list: not shown, its name is over %d bytes: %s", GAME_FILE_MAX, e->d_name); continue; }
        if (n == cap) {
            game_entry *nl = realloc(list, (size_t) (cap = cap ? cap * 2 : 16) * sizeof *list);
            if (!nl) break;
            list = nl;
        }
        game_entry *g = &list[n];
        memset(g, 0, sizeof *g);
        snprintf(g->file, sizeof g->file, "%s", e->d_name);
        g->is_ndz = strstr(e->d_name, ".ndz") != NULL;
        char path[512];
        static uint8_t hdr[0x200], ban[0x840];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        if (romsrc_peek(path, hdr, ban)) continue;   /* not readable as a DS ROM: not listed */
        fill_from_banner(g, hdr, ban);
        if (!g->has_icon) title_of_file(g);   /* the file name without .tns / .nds / .ndz */
        n++;
    }
    if (d) closedir(d);
    if (n) qsort(list, (size_t) n, sizeof *list, by_title);
    game_entry *u;
    if (with_drive && (u = grow(&list, &n, &cap))) {
        u->kind = GE_DRIVE;
        snprintf(u->file, sizeof u->file, "usb:/");
        snprintf(u->title, sizeof u->title, "USB drive");   /* (r19: "usb drive instead of usb drive/") */
    }
    *out = list;
    return n;
}
