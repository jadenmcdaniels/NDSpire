/* nds4nspire: PocketSNES dev-ui f166d34 frontend/vfs.c; its changes are marked "nds4nspire:" (src/app/PROVENANCE.md).
 * vfs.h: a path under "usb:/" to the USB drive (nspire-usbms and its msfs,
 * through gpSP's nspire_drive.c), any other to the C library. DEVNOTES.md
 * "Devices (from gpSP)", T7 (reading) and T8 (the saves' writes).
 *
 * The drive's side, as gpSP's (nspire_drive.c, nspire_drive.h): a drive that
 * is attached and not opened yet is opened by the first call that needs it
 * (its first commands; up to a few seconds for a drive that spins up, its
 * memory taken then: nspire-usbms ms17); nothing is asked of a drive on a hub
 * whose devices may be dead (nspire_usbhub_doubtful, Hub 5); a drive pulled
 * out ends every call at its next command ("gone": usbms's epoch). Reads are
 * read-only streams over usbms_open/read/seek (gpSP's nspire_drive_fopen,
 * with each call bracketed); writes are whole files (nspire_drive_put). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "vfs.h"
#include "usbdev.h"   /* nds4nspire: devices_call_begin/end */

#define DRIVE_PATH_MAX 800   /* usbms's own limit for a path (usbms.c's part[800]) */

int vfs_on_drive(const char *path)
{
    return path && !strncmp(path, "usb:", 4);
}

static int has_suffix(const char *name, size_t len, const char *suffix)
{
    size_t n = strlen(suffix);
    return len >= n && !strncasecmp(name + len - n, suffix, n);
}

int vfs_drive_game_name(const char *name)
{
    size_t len = strlen(name);
    if (has_suffix(name, len, ".tns"))
        len -= 4;
    /* nds4nspire: the DS's games (PocketSNES: .sfc .smc .swc .fig .zip) */
    return len > 4 && (has_suffix(name, len, ".nds") || has_suffix(name, len, ".ndz"));
}

/* ---- The calculator's own files: the C library ---- */

struct vfs_dir
{
    DIR *dir;            /* the calculator's, or NULL */
    void *drive;         /* usbms_dir_t */
};

static int plain_stat(const char *path, struct vfs_entry *e)
{
    struct stat st;
    if (stat(path, &st) != 0)
        return -1;
    if (e)
    {
        const char *slash = strrchr(path, '/');
        snprintf(e->name, sizeof(e->name), "%s", slash ? slash + 1 : path);
        e->is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
        e->size = (uint64_t) st.st_size;
        e->mtime = (uint32_t) st.st_mtim.tv_sec;
    }
    return 0;
}

#ifndef NSPIRE_NO_USBMS
#include "nspire_drive.h"
#include "usbms.h"
#include "usbms_platform.h"   /* usbms_platform_stalled */

/* ---- The drive ---- */

/* (weak: a build without the pad glue's hub watch) */
int nspire_usbhub_doubtful(void) __attribute__((weak));

/* devices.h's bracket around the drive's file calls (the sound's, T6):
 * the outermost call only. */
static int depth;
static int open_files, open_writes;   /* streams on the drive open now (vfs_drive_busy) */
static unsigned writes;               /* calls that may have changed the drive (vfs_drive_writes) */
static int last_error;                /* vfs_drive_error */
static void call_begin(void)
{
    if (!depth++)
        devices_call_begin();   /* nds4nspire: PocketSNES's devices_save_call_begin */
}
static void call_end(void)
{
    if (depth && !--depth)
        devices_call_end();     /* nds4nspire: PocketSNES's devices_save_call_end */
}

/* vfs.h: the one bracket every drive call of PocketSNES's goes through */
void vfs_drive_call_begin(void)
{
    call_begin();
}

void vfs_drive_call_end(void)
{
    call_end();
}

/* "usb:", "usb:x", "usb://x//y/" -> "/", "/x", "/x/y" (the drive's own
 * path, usbms's); 0 when it doesn't fit. */
static int drive_rel(const char *path, char *out, size_t size)
{
    const char *p = path + 4;
    size_t n = 0;
    if (size < 2)
        return 0;
    out[n++] = '/';
    while (*p)
    {
        while (*p == '/')
            p++;
        if (!*p)
            break;
        if (n > 1)
        {
            if (n + 1 >= size)
                return 0;
            out[n++] = '/';
        }
        while (*p && *p != '/')
        {
            if (n + 1 >= size)
                return 0;
            out[n++] = *p++;
        }
    }
    out[n] = 0;
    return 1;
}

/* The same as "usb:/x/y", nspire_drive.c's form. */
static int drive_full(const char *path, char *out, size_t size)
{
    char rel[DRIVE_PATH_MAX];
    if (!drive_rel(path, rel, sizeof(rel)))
        return 0;
    int n = snprintf(out, size, "usb:%s", rel);
    return n > 0 && (size_t) n < size;
}

/* In and opened: one that is attached and not opened yet is opened now
 * (nspire_drive_usable(1): its first commands, nothing written). */
static int drive_live(void)
{
    nspire_drive_poll();
    /* nds4nspire (review-usbdrive 10, PocketSNES review-drive S7: "open an ATTACHED drive at most once per epoch and
     * never retry automatically"): one that could not be opened for lack of memory is tried again only on the
     * player's word (devices_drive_open), never by every call: each retry bumped the epoch and the list refreshed
     * without end */
    if (nspire_drive_state() == DRIVE_ATTACHED)
        (void) nspire_drive_usable(1);
    /* (a drive that stopped answering, not pulled out: no drive, its saves
     * on the calculator, until it is plugged in again) */
    return nspire_drive_state() == DRIVE_READY && !(nspire_usbhub_doubtful && nspire_usbhub_doubtful()) &&
           !usbms_platform_stalled();
}

/* Why a call that wanted the drive got nowhere (not live), or what the
 * last write of nspire_drive.c said. */
static void note_error(int live)
{
    last_error = !live ? (nspire_drive_state() == DRIVE_NOMEM ? VFS_DRIVE_MEMORY : VFS_DRIVE_GONE) : nspire_drive_error();
}

int vfs_drive_writable(void)
{
    int live, ok;
    call_begin();
    live = drive_live();
    ok = live && nspire_drive_usable(0);
    note_error(live);
    call_end();
    return ok;
}

int vfs_drive_error(void)
{
    return last_error;
}

/* -- reading: gpSP's nspire_drive_fopen (nspire_drive.c:344-388), each
 * call bracketed -- */
#if defined(__GLIBC__)
typedef off64_t vfs_off;
#elif defined(__LARGE64_FILES)
typedef _off64_t vfs_off;
#else
typedef off_t vfs_off;
#endif

static ssize_t read_cookie(void *cookie, char *buf, size_t count)
{
    long got;
    if (count > INT_MAX)
        count = INT_MAX;
    call_begin();
    got = usbms_read((usbms_file_t *) cookie, buf, (unsigned long) count);
    call_end();
    if (got < 0)
        errno = EIO;
    return got;
}

static int seek_cookie(void *cookie, vfs_off *offset, int whence)
{
    usbms_file_t *f = (usbms_file_t *) cookie;
    uint64_t size = usbms_size(f), at;
    int r;
    if (whence == SEEK_SET)
        at = 0;
    else if (whence == SEEK_CUR)
        at = usbms_tell(f);
    else if (whence == SEEK_END)
        at = size;
    else
    {
        errno = EINVAL;
        return -1;
    }
    if ((int64_t) *offset < -(int64_t) at || (int64_t) *offset > (int64_t) size - (int64_t) at)
    {
        errno = EINVAL;
        return -1;
    }
    call_begin();
    r = usbms_seek(f, (uint64_t) ((int64_t) at + (int64_t) *offset));
    call_end();
    if (r)
    {
        errno = EIO;
        return -1;
    }
    *offset = (vfs_off) usbms_tell(f);
    return 0;
}

static int close_cookie(void *cookie)
{
    usbms_close((usbms_file_t *) cookie);
    open_files--;
    return 0;
}

static FILE *drive_read_stream(const char *full)
{
    usbms_file_t *file;
    FILE *stream;
    call_begin();
    file = drive_live() ? usbms_open(full + 4) : NULL;
    call_end();
    if (!file)
    {
        errno = nspire_drive_state() == DRIVE_READY ? ENOENT : EIO;
        return NULL;
    }
    /* (newlib's fseek/ftell and the zip reader use signed 32-bit longs) */
    if (usbms_size(file) > INT32_MAX)
    {
        usbms_close(file);
        errno = EFBIG;
        return NULL;
    }
    {
        cookie_io_functions_t io = { read_cookie, NULL, seek_cookie, close_cookie };
        stream = fopencookie(file, "rb", io);
    }
    if (!stream)
    {
        usbms_close(file);
        return NULL;
    }
    setvbuf(stream, NULL, _IONBF, 0);
    open_files++;
    return stream;
}

/* -- writing: the whole file in memory, put at fclose -- */
struct write_cookie
{
    char path[DRIVE_PATH_MAX + 8];
    unsigned char *data;
    size_t size, capacity;
    int failed;
};

static ssize_t write_cookie_write(void *cookie, const char *buf, size_t count)
{
    struct write_cookie *w = (struct write_cookie *) cookie;
    if (w->failed)
    {
        errno = ENOMEM;
        return -1;
    }
    if (w->size + count > w->capacity)
    {
        /* (sized streams never come here; others grow by half: S6) */
        size_t capacity = w->size + count + (w->size + count) / 2 + 4096;
        unsigned char *grown = (unsigned char *) realloc(w->data, capacity);
        if (!grown)
        {
            w->failed = 1;
            errno = ENOMEM;
            return -1;
        }
        w->data = grown;
        w->capacity = capacity;
    }
    memcpy(w->data + w->size, buf, count);
    w->size += count;
    return (ssize_t) count;
}

static int write_cookie_close(void *cookie)
{
    struct write_cookie *w = (struct write_cookie *) cookie;
    int ok = !w->failed && vfs_put(w->path, w->data, (unsigned long) w->size);
    if (w->failed)
        last_error = VFS_DRIVE_MEMORY;   /* (said as that, not as "no drive": S6) */
    free(w->data);
    free(w);
    open_writes--;
    if (!ok)
    {
        errno = EIO;
        return -1;
    }
    return 0;
}

static FILE *drive_write_stream(const char *full, size_t size)
{
    struct write_cookie *w = (struct write_cookie *) calloc(1, sizeof(*w));
    FILE *stream;
    if (!w || (size && !(w->data = (unsigned char *) malloc(size))))
    {
        free(w);
        last_error = VFS_DRIVE_MEMORY;
        errno = ENOMEM;
        return NULL;
    }
    w->capacity = size;
    snprintf(w->path, sizeof(w->path), "%s", full);
    {
        cookie_io_functions_t io = { NULL, write_cookie_write, NULL, write_cookie_close };
        stream = fopencookie(w, "wb", io);
    }
    if (!stream)
    {
        free(w->data);
        free(w);
    }
    else
        open_writes++;
    return stream;
}

int vfs_drive_busy(void)
{
    return depth > 0 || open_files > 0 || open_writes > 0;
}

unsigned vfs_drive_writes(void)
{
    return writes;
}

int vfs_put(const char *path, const void *data, unsigned long size)
{
    char full[DRIVE_PATH_MAX + 8];
    int ok;
    if (!drive_full(path, full, sizeof(full)))
        return 0;
    int live;
    call_begin();
    writes++;
    live = drive_live();
    ok = live && nspire_drive_put(full, data ? data : "", size);
    note_error(live);
    call_end();
    return ok;
}

static int settle(const char *path, int keep_new)
{
    char full[DRIVE_PATH_MAX + 8];
    int ok;
    if (!drive_full(path, full, sizeof(full)))
        return 0;
    int live;
    call_begin();
    writes++;
    live = drive_live();
    ok = live && (keep_new ? nspire_drive_settle(full) : nspire_drive_discard(full));
    note_error(live);
    call_end();
    return ok;
}

int vfs_settle(const char *path)
{
    return settle(path, 1);
}

int vfs_discard(const char *path)
{
    return settle(path, 0);
}

static int drive_stat(const char *path, struct vfs_entry *e)
{
    char rel[DRIVE_PATH_MAX];
    usbms_entry_t u;
    int r;
    if (!drive_rel(path, rel, sizeof(rel)))
    {
        errno = ENAMETOOLONG;
        return -1;
    }
    call_begin();
    if (!drive_live())
    {
        call_end();
        errno = EIO;
        return -1;
    }
    if (!strcmp(rel, "/"))
    {
        call_end();
        if (e)
        {
            memset(e, 0, sizeof(*e));
            e->is_dir = 1;
        }
        return 0;
    }
    r = usbms_stat(rel, &u);
    call_end();
    if (r != USBMS_OK)
    {
        errno = r == USBMS_E_NOENT ? ENOENT : EIO;
        return -1;
    }
    if (e)
    {
        snprintf(e->name, sizeof(e->name), "%s", u.name);
        e->is_dir = u.is_dir != 0;
        e->size = u.size;
        e->mtime = u.mtime;
    }
    return 0;
}

static int drive_result(int e)
{
    if (e == USBMS_OK)
        return 0;
    errno = e == USBMS_E_NOENT ? ENOENT : e == USBMS_E_EXIST ? EEXIST : e == USBMS_E_FULL ? ENOSPC :
            e == USBMS_E_PROTECTED ? EROFS : e == USBMS_E_MEMORY ? ENOMEM : EIO;
    return -1;
}

void vfs_game_begin(const char *path)
{
    nspire_drive_game_begin(path);
}

void vfs_game_end(int loaded)
{
    nspire_drive_game_end(loaded);
}

const char *vfs_game_load_error(const char *reason)
{
    return nspire_drive_load_error(reason);
}
#else
/* ---- A build without the drive (USBMS=0, the unit tests): no "usb:" file ---- */
int vfs_drive_busy(void) { return 0; }
void vfs_drive_call_begin(void) { }
void vfs_drive_call_end(void) { }
unsigned vfs_drive_writes(void) { return 0; }
int vfs_drive_writable(void) { return 0; }
int vfs_drive_error(void) { return VFS_DRIVE_GONE; }
int vfs_put(const char *path, const void *data, unsigned long size) { (void) path; (void) data; (void) size; return 0; }
int vfs_settle(const char *path) { (void) path; return 0; }
int vfs_discard(const char *path) { (void) path; return 0; }
void vfs_game_begin(const char *path) { (void) path; }
void vfs_game_end(int loaded) { (void) loaded; }
const char *vfs_game_load_error(const char *reason) { return reason; }
#endif

/* ---- vfs.h ---- */

FILE *vfs_fopen(const char *path, const char *mode)
{
    return vfs_fopen_sized(path, mode, 0);
}

FILE *vfs_fopen_sized(const char *path, const char *mode, size_t size)
{
    if (!vfs_on_drive(path))
        return fopen(path, mode);
#ifndef NSPIRE_NO_USBMS
    {
        char full[DRIVE_PATH_MAX + 8];
        if (!mode || !drive_full(path, full, sizeof(full)))
        {
            errno = ENAMETOOLONG;
            return NULL;
        }
        if (!strcmp(mode, "r") || !strcmp(mode, "rb"))
            return drive_read_stream(full);
        if (!strcmp(mode, "w") || !strcmp(mode, "wb"))
            return drive_write_stream(full, size);
    }
#endif
    errno = EACCES;
    return NULL;
}

vfs_dir *vfs_opendir(const char *path)
{
    vfs_dir *d = (vfs_dir *) calloc(1, sizeof(*d));
    if (!d)
        return NULL;
    if (!vfs_on_drive(path))
    {
        if (!(d->dir = opendir(path)))
        {
            free(d);
            return NULL;
        }
        return d;
    }
#ifndef NSPIRE_NO_USBMS
    {
        char rel[DRIVE_PATH_MAX];
        if (drive_rel(path, rel, sizeof(rel)))
        {
            call_begin();
            if (drive_live())
                d->drive = usbms_opendir(rel);
            call_end();
        }
        if (d->drive)
            return d;
    }
#endif
    free(d);
    errno = ENOENT;
    return NULL;
}

int vfs_readdir(vfs_dir *d, struct vfs_entry *e)
{
    if (!d)
        return -1;
    if (d->dir)
    {
        struct dirent *entry;
        while ((entry = readdir(d->dir)) != NULL)
        {
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."))
                continue;
            /* the calculator's: the name only (vfs_stat tells the rest) */
            snprintf(e->name, sizeof(e->name), "%s", entry->d_name);
            e->is_dir = -1;
            e->size = 0;
            e->mtime = 0;
            e->where = 0;
            return 1;
        }
        return 0;
    }
#ifndef NSPIRE_NO_USBMS
    if (d->drive)
    {
        usbms_entry_t u;
        int r;
        for (;;)
        {
            call_begin();
            r = usbms_readdir((usbms_dir_t *) d->drive, &u);
            call_end();
            if (r != 1)
                return r < 0 ? -1 : 0;
            if (!strcmp(u.name, ".") || !strcmp(u.name, "..") || !strcasecmp(u.name, "System Volume Information"))
                continue;
            snprintf(e->name, sizeof(e->name), "%s", u.name);
            e->is_dir = u.is_dir != 0;
            e->size = u.size;
            e->mtime = u.mtime;
            e->where = u.where;
            return 1;
        }
    }
#endif
    return -1;
}

void vfs_closedir(vfs_dir *d)
{
    if (!d)
        return;
    if (d->dir)
        closedir(d->dir);
#ifndef NSPIRE_NO_USBMS
    if (d->drive)
        usbms_closedir((usbms_dir_t *) d->drive);
#endif
    free(d);
}

int vfs_stat(const char *path, struct vfs_entry *e)
{
    if (!vfs_on_drive(path))
        return plain_stat(path, e);
#ifndef NSPIRE_NO_USBMS
    return drive_stat(path, e);
#else
    errno = ENOENT;
    return -1;
#endif
}

int vfs_exists(const char *path)
{
    return vfs_stat(path, NULL) == 0;
}

long vfs_file_size(const char *path)
{
    struct vfs_entry e;
    if (vfs_stat(path, &e) != 0 || e.is_dir || e.size > LONG_MAX)
        return -1;
    return (long) e.size;
}

int platform_remove(const char *path);   /* platform.h (fe/polish1 item 4: a .tns name going is noted) */
int platform_rename(const char *from, const char *to);

int vfs_remove(const char *path)
{
    if (!vfs_on_drive(path))
        return platform_remove(path);
#ifndef NSPIRE_NO_USBMS
    {
        char full[DRIVE_PATH_MAX + 8];
        int ok;
        if (!drive_full(path, full, sizeof(full)))
            return -1;
        int live;
        call_begin();
        writes++;
        live = drive_live();
        ok = live && nspire_drive_remove(full);
        note_error(live);
        call_end();
        return ok ? 0 : drive_result(nspire_drive_state() == DRIVE_READY ? USBMS_E_IO : USBMS_E_GONE);
    }
#else
    errno = ENOENT;
    return -1;
#endif
}

int vfs_rename(const char *from, const char *to)
{
    if (!vfs_on_drive(from) && !vfs_on_drive(to))
        return platform_rename(from, to);
#ifndef NSPIRE_NO_USBMS
    if (vfs_on_drive(from) && vfs_on_drive(to))
    {
        char a[DRIVE_PATH_MAX + 8], b[DRIVE_PATH_MAX + 8];
        int ok;
        if (!drive_full(from, a, sizeof(a)) || !drive_full(to, b, sizeof(b)))
            return -1;
        int live;
        call_begin();
        writes++;
        live = drive_live();
        ok = live && nspire_drive_rename(a, b);
        note_error(live);
        call_end();
        return ok ? 0 : drive_result(USBMS_E_IO);
    }
#endif
    errno = EXDEV;
    return -1;
}

int vfs_mkdir(const char *path)
{
    if (!vfs_on_drive(path))
        return mkdir(path, 0755);
#ifndef NSPIRE_NO_USBMS
    {
        char rel[DRIVE_PATH_MAX];
        int e;
        if (!drive_rel(path, rel, sizeof(rel)))
        {
            errno = ENAMETOOLONG;
            return -1;
        }
        call_begin();
        writes++;
        e = drive_live() ? usbms_mkdir(rel) : USBMS_E_GONE;
        call_end();
        return drive_result(e);
    }
#else
    errno = ENOENT;
    return -1;
#endif
}
