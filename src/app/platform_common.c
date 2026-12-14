/* platform.h calls that are the same on both back ends. */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "platform.h"

/* The calculator's rename does not replace an existing name (PocketSNES DEVNOTES "Saving"), and the PC build acts
 * the same way so the tests see the calculator's order: NAME -> NAME.rollback, tmp -> NAME, the rollback removed.
 * A reset in between leaves NAME.rollback, which saves_recover puts back. */
int platform_files_changed;

int platform_replace_file(const char *tmp, const char *name)
{
    char rb[600];
    struct stat st;
    snprintf(rb, sizeof rb, "%s.rollback", name);
    if (stat(rb, &st) == 0) remove(rb);
    if (stat(name, &st) == 0 && platform_rename(name, rb)) return -1;
    if (rename(tmp, name)) {
        rename(rb, name);
        return -1;
    }
    remove(rb);
    return 0;
}

/* fe/polish1 item 4: the OS's file list (gpSP r19 nspire_paths.h:91-103, nspire.c:1290-1300 fast17). The OS keeps a
 * copy of the documents' list and does not see what a program adds, removes or renames; refresh_osscr at the exit
 * reads it all again, which takes many seconds with many files (a CX II: the exit's "gpSP's other exit
 * handlers" step 10,300 / 11,980 ms in the two runs that wrote a battery save, 0 in the one that wrote none). It is
 * needed only when the list would show a name that is not there any more: a .tns name (the OS lists only those) this
 * program removed or renamed away, still missing at the exit; or a new folder (platform_files_changed). Files only
 * added (a new state, the first save, a log) are left for the OS's next refresh, as gpSP does; a battery save's replace
 * (NAME -> .rollback, .tmp -> NAME) leaves NAME there and needs none. */
#define GONE_MAX 24
static char gone[GONE_MAX][300];
static int ngone, gone_full;
static int is_tns(const char *p)
{
    size_t n = strlen(p);
    return n >= 4 && !strcasecmp(p + n - 4, ".tns");
}
void platform_file_gone(const char *path)
{
    if (!path || !is_tns(path)) return;
    for (int i = 0; i < ngone; i++) if (!strcmp(gone[i], path)) return;
    if (ngone < GONE_MAX && strlen(path) < sizeof gone[0]) snprintf(gone[ngone++], sizeof gone[0], "%s", path);
    else gone_full = 1;
}
int platform_remove(const char *path) { platform_file_gone(path); return remove(path); }
int platform_rename(const char *from, const char *to) { platform_file_gone(from); return rename(from, to); }
const char *platform_file_list_stale(void)
{
    static char why[360];
    struct stat st;
    if (platform_files_changed) return "a new folder";
    if (gone_full) return "more names went than are kept";
    for (int i = 0; i < ngone; i++)
        if (stat(gone[i], &st) != 0) {
            const char *b = strrchr(gone[i], '/');
            snprintf(why, sizeof why, "%s went", b ? b + 1 : gone[i]);
            return why;
        }
    return NULL;
}

static int rect_inside(const app_rect *a, const app_rect *b)
{
    return a->x >= b->x && a->y >= b->y && a->x + a->w <= b->x + b->w && a->y + a->h <= b->y + b->h;
}
int platform_rects_cover(const app_rect *in, int n, app_rect *out)
{
    int m = 0;
    for (int i = 0; i < n; i++) {
        if (in[i].w <= 0 || in[i].h <= 0) continue;
        int drop = 0;
        for (int j = 0; j < n && !drop; j++)
            if (j != i && in[j].w > 0 && in[j].h > 0 && rect_inside(&in[i], &in[j]))
                drop = !rect_inside(&in[j], &in[i]) || j < i;   /* (of two equal ones the first stays) */
        if (!drop) out[m++] = in[i];
    }
    return m;
}
