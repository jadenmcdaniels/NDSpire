/* usbfile.h (new code, branch fe/usbdrive): over nspire-usbms (third_party) and gpSP's nspire_drive.c, in vfs.c's
 * bracket. The liveness test is vfs.c's drive_live (PocketSNES frontend/vfs.c:158-167); the safe replace is the
 * library's usbms_put (usbms.c:789-835) step for step, in pieces. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "platform.h"
#include "usbfile.h"
#include "vfs.h"

#ifndef NSPIRE_NO_USBMS
#include "nspire_drive.h"
#include "usbms.h"
#include "usbms_platform.h"

#define PIECE 32768u
#define STAGE_PIECE (2u * PIECE)  /* one mass-storage transfer at most */

struct usbfile { usbms_file_t *f; uint32_t size; };

/* vfs.c drive_live: one that is attached and not opened yet is opened now (nspire_drive_usable(1)) */
static int live(void)
{
    nspire_drive_poll();
    /* (review-usbdrive 10: an attached one opened, once an epoch; no memory: retried only by devices_drive_open) */
    if (nspire_drive_state() == DRIVE_ATTACHED) (void) nspire_drive_usable(1);
    return nspire_drive_state() == DRIVE_READY && !usbms_platform_stalled();
}

/* review-usbdrive 11: ready now, asking nothing of the drive and opening nothing (a game's frame) */
int usbfile_drive_ready_now(void)
{
    nspire_drive_poll();
    return nspire_drive_state() == DRIVE_READY && !usbms_platform_stalled();
}

int usbfile_drive_live(void)
{
    vfs_drive_call_begin();
    int r = live();
    vfs_drive_call_end();
    return r;
}

/* "usb:/a/b" -> "/a/b" (usbms's form); NULL when it is not a drive path */
static const char *rel(const char *path)
{
    if (!vfs_on_drive(path)) return NULL;
    return path[4] == '/' ? path + 4 : NULL;
}

usbfile *usbfile_open(const char *path)
{
    const char *r = rel(path);
    usbfile *u;
    if (!r || !(u = calloc(1, sizeof *u))) return NULL;
    vfs_drive_call_begin();
    u->f = live() ? usbms_open(r) : NULL;
    vfs_drive_call_end();
    if (!u->f || usbms_size(u->f) > 0x7FFFFFFFu) {
        if (u->f) usbms_close(u->f);
        free(u);
        return NULL;
    }
    u->size = (uint32_t) usbms_size(u->f);
    return u;
}

int usbfile_read(usbfile *u, uint32_t off, void *dst, uint32_t n)
{
    int ok;
    if (!u || !u->f || off > u->size || n > u->size - off) return -1;
    vfs_drive_call_begin();
    ok = usbms_seek(u->f, off) == 0;
    uint32_t at = 0;
    /* (usbms_read may return less than asked only at the file's end or a failure: two tries of the rest at most) */
    for (int tries = 0; ok && at < n && tries < 3; tries++) {
        long got = usbms_read(u->f, (uint8_t *) dst + at, n - at);
        if (got <= 0) { ok = 0; break; }
        at += (uint32_t) got;
    }
    vfs_drive_call_end();
    return ok && at == n ? 0 : -1;
}

uint32_t usbfile_size(const usbfile *u) { return u ? u->size : 0; }

void usbfile_close(usbfile *u)
{
    if (!u) return;
    if (u->f) usbms_close(u->f);   /* (a dead handle: freed without a command, usbms.c usbms_close) */
    free(u);
}

static int reason_of(int e)
{
    return e == USBMS_OK ? VFS_DRIVE_OK : e == USBMS_E_GONE ? VFS_DRIVE_GONE : e == USBMS_E_PROTECTED ? VFS_DRIVE_PROTECTED :
           e == USBMS_E_FULL ? VFS_DRIVE_FULL : e == USBMS_E_MEMORY ? VFS_DRIVE_MEMORY : VFS_DRIVE_FAILED;
}

/* the .tmp beside path: whole for its kind? 1 yes, 0 no, -1 can't be told (a read failed) */
static int tmp_whole(const char *tmp, int kind, uint32_t size)
{
    if (kind == USBF_ANY) return 1;
    if (kind == USBF_ID) return size == 4;
    if (kind == USBF_SAVE) {
        static const uint32_t sizes[] = { 0x200, 0x2000, 0x8000, 0x10000, 0x20000, 0x40000, 0x80000, 0x100000, 0x800000 };
        for (unsigned i = 0; i < sizeof sizes / sizeof *sizes; i++)
            if (size == sizes[i]) return 1;
        return 0;
    }
    /* a state: the core's trailer "FRMS" + its frame count are its last 8 bytes (noods_core.cpp nds_core_state_save) */
    if (size < 16) return 0;
    usbms_file_t *f = usbms_open(tmp);
    uint8_t t[8];
    int r = -1;
    if (f) {
        if (usbms_seek(f, size - 8) == 0 && usbms_read(f, t, 8) == 8) r = !memcmp(t, "FRMS", 4);
        usbms_close(f);
    }
    return r;
}

/* (inside the bracket, the drive live) the library's result */
static int settle_checked(const char *r, int kind)
{
    char tmp[320];
    usbms_entry_t e;
    if (snprintf(tmp, sizeof tmp, "%s.tmp", r) >= (int) sizeof tmp) return USBMS_E_NAME;
    int s = usbms_stat(tmp, &e);
    if (s == USBMS_E_NOENT) return USBMS_OK;
    if (s != USBMS_OK) return s;
    if (e.is_dir) return USBMS_OK;
    /* an empty .tmp is the library's to drop (usbms_settle); one with a size must be whole for our kind */
    int w = e.size == 0 ? 1 : tmp_whole(tmp, kind, (uint32_t) e.size);
    if (w < 0) return USBMS_E_IO;   /* (can't be told: nothing removed, the next call tries again) */
    s = w ? usbms_settle(r) : usbms_discard(r);
    if (!w) platform_log("drive: %s.tmp is not a whole file: dropped (%s)", r, s ? usbms_strerror(s) : "done");
    return s;
}

int usbfile_settle_checked(const char *path, int kind)
{
    const char *r = rel(path);
    int res = -1;
    if (!r) return -1;
    vfs_drive_call_begin();
    if (live()) res = settle_checked(r, kind) == USBMS_OK ? 0 : -1;
    vfs_drive_call_end();
    return res;
}

struct state_writer {
    usbms_file_t *file;
    uint32_t size;
    uint8_t tail[8];
    int error;
};

static ssize_t state_write(void *cookie, const char *buf, size_t count)
{
    struct state_writer *w = cookie;
    if (!w->error && count > 0x7FFFFFFFu - w->size) w->error = USBMS_E_IO;
    for (size_t at = 0; !w->error && at < count; ) {
        size_t n = count - at < PIECE ? count - at : PIECE;
        long put = usbms_write(w->file, buf + at, n);
        if (put != (long) n) w->error = put < 0 ? (int) put : USBMS_E_IO;
        at += n;
    }
    if (w->error) { errno = EIO; return -1; }
    if (count >= sizeof w->tail) {
        memcpy(w->tail, buf + count - sizeof w->tail, sizeof w->tail);
    } else {
        memmove(w->tail, w->tail + count, sizeof w->tail - count);
        memcpy(w->tail + sizeof w->tail - count, buf, count);
    }
    w->size += (uint32_t) count;
    return (ssize_t) count;
}

int usbfile_save_state(const char *path, int (*serialize)(FILE *), state_timing *timing)
{
    uint32_t start = state_now(timing);
    const char *r = rel(path);
    char tmp[300];
    if (!r || snprintf(tmp, sizeof tmp, "%s.tmp", r) >= (int) sizeof tmp) {
        state_elapsed(timing, STATE_STAGE, start);
        return VFS_DRIVE_FAILED;
    }
    char *buf = malloc(PIECE);
    if (!buf) {
        state_elapsed(timing, STATE_STAGE, start);
        return VFS_DRIVE_MEMORY;
    }
    struct state_writer w = {0};
    cookie_io_functions_t io = { NULL, state_write, NULL, NULL };
    FILE *stream = fopencookie(&w, "wb", io);
    if (!stream || setvbuf(stream, buf, _IOFBF, PIECE)) {
        if (stream) fclose(stream);
        free(buf);
        state_elapsed(timing, STATE_STAGE, start);
        return VFS_DRIVE_MEMORY;
    }
    vfs_drive_call_begin();
    int e = USBMS_E_GONE;
    usbms_entry_t entry;
    if (live()) {
        e = usbms_stat(r, &entry);
        if (e == USBMS_OK && entry.is_dir) e = USBMS_E_EXIST;
        else if (e == USBMS_OK || e == USBMS_E_NOENT) e = settle_checked(r, USBF_STATE);
        if (!e && !(w.file = usbms_create(tmp))) e = usbms_error();
    }
    state_elapsed(timing, STATE_STAGE, start);
    start = state_now(timing);
    int ok = w.file && serialize(stream) == 0 && fflush(stream) == 0 && !ferror(stream);
    /* A close after a failed serializer may still call the cookie. Keep the
     * write failure sticky, and close the USB file handle only after checking the stream. */
    if (!ok && !w.error) w.error = USBMS_E_IO;
    if (fclose(stream)) ok = 0;
    if (w.file) state_elapsed(timing, STATE_PAYLOAD, start);
    int uncertain = 0;
    if (w.file) {
        if (!ok || w.error || w.size < 16 || usbms_size(w.file) != w.size ||
            memcmp(w.tail, "FRMS", 4)) {
            e = w.error ? w.error : USBMS_E_IO;
            usbms_abort(w.file);
        } else {
            start = state_now(timing);
            e = usbms_commit(w.file);
            if (!e) {
                e = usbms_stat(tmp, &entry);
                if (!e && (entry.is_dir || entry.size != w.size)) e = USBMS_E_IO;
            }
            if (e) {
                /* The close may have published the length before sync failed.
                 * Discard only before promotion and only on the same mount's
                 * attachment. This call does not reopen a removed drive. */
                uncertain = usbms_discard(r) != USBMS_OK;
            } else {
                /* A failed settle may already have removed the old entry.
                 * Keep the checked temp for recovery. */
                uncertain = usbms_settle(r) != USBMS_OK;
            }
            state_elapsed(timing, STATE_COMMIT, start);
        }
    }
    vfs_drive_call_end();
    free(buf);
    return uncertain ? VFS_DRIVE_UNCERTAIN : reason_of(e);
}

int usbfile_put_from(const char *calc_src, const char *path, int kind)
{
    const char *r = rel(path);
    char tmp[320];
    FILE *in;
    uint8_t *buf;
    int e = USBMS_E_GONE;
    if (!r || snprintf(tmp, sizeof tmp, "%s.tmp", r) >= (int) sizeof tmp) return VFS_DRIVE_FAILED;
    if (!(in = fopen(calc_src, "rb"))) return VFS_DRIVE_FAILED;
    if (!(buf = malloc(PIECE))) { fclose(in); return VFS_DRIVE_MEMORY; }
    vfs_drive_call_begin();
    if (!live()) goto out;
    /* its folder, with the ones above it (nspire_drive_put's rule for a name whose folder is not there yet) */
    {
        char dir[320];
        const char *slash = strrchr(r, '/');
        if (slash && slash > r && (size_t) (slash - r) < sizeof dir) {
            memcpy(dir, r, (size_t) (slash - r));
            dir[slash - r] = 0;
            if ((e = usbms_mkdir(dir)) != USBMS_OK) goto out;
        }
    }
    /* usbms_put: what an earlier put cut short left of this file, first (a .tmp that shares its clusters with the
     * file must not be written over) */
    /* review-usbdrive 14: a folder of the name is an error (usbms_put's E_EXIST, usbms.c:802-803): settle() leaves a
     * folder alone and reports OK, so without this the copy would end as the .tmp with "done" said */
    {
        usbms_entry_t de;
        if (usbms_stat(r, &de) == USBMS_OK && de.is_dir) { e = USBMS_E_EXIST; goto out; }
    }
    if ((e = settle_checked(r, kind)) != USBMS_OK) goto out;
    usbms_file_t *f = usbms_create(tmp);
    if (!f) { e = usbms_error(); goto out; }
    size_t n;
    e = USBMS_OK;
    while (e == USBMS_OK && (n = fread(buf, 1, PIECE, in)) > 0) {
        long w = usbms_write(f, buf, (unsigned long) n);
        if (w != (long) n) e = w < 0 ? (int) w : USBMS_E_IO;
    }
    if (e == USBMS_OK && ferror(in)) e = USBMS_E_IO;
    int c = usbms_commit(f);   /* (its close: the data and its folder entry on the drive, synced) */
    if (e == USBMS_OK) e = c;
    if (e != USBMS_OK) {
        /* usbms_put's "the part that fitted" removed: dropped without the name's clusters (usbms_discard) */
        (void) usbms_discard(r);
        goto out;
    }
    /* the whole .tmp takes the name (the old file removed first): usbms_settle's case "two files", which is
     * usbms_put's f_unlink + f_rename */
    e = usbms_settle(r);
out:
    vfs_drive_call_end();
    free(buf);
    fclose(in);
    return reason_of(e);
}

int usbfile_get_to(const char *path, const char *calc_dst)
{
    usbfile *u = usbfile_open(path);
    FILE *out;
    int ok = 0;
    if (!u) return -1;
    uint32_t piece = u->size > PIECE ? STAGE_PIECE : PIECE;
    uint8_t *buf = malloc(piece);
    if (!buf && piece == STAGE_PIECE) {
        piece = PIECE;
        buf = malloc(piece);
    }
    if (!buf) { usbfile_close(u); return -1; }
    char *outbuf = malloc(PIECE);
    if ((out = fopen(calc_dst, "wb"))) {
        if (outbuf) (void) setvbuf(out, outbuf, _IOFBF, PIECE);
        ok = 1;
        for (uint32_t at = 0; ok && at < u->size; ) {
            uint32_t n = u->size - at < piece ? u->size - at : piece;
            /* Copy from a fresh handle's current position. Each chunk must
             * arrive whole before writing it to the calculator. */
            vfs_drive_call_begin();
            long got = usbms_read(u->f, buf, n);
            vfs_drive_call_end();
            ok = got == (long) n && fwrite(buf, 1, n, out) == n;
            at += n;
        }
        if (ok) ok = fflush(out) == 0 && !ferror(out);
        ok = fclose(out) == 0 && ok;
        if (!ok) platform_remove(calc_dst);
    }
    free(outbuf);
    free(buf);
    usbfile_close(u);
    return ok ? 0 : -1;
}

/* review-usbdrive 2: "no such file" told from "can't tell" */
int usbfile_find(const char *path, uint32_t *size)
{
    const char *r = rel(path);
    usbms_entry_t e;
    int res = -1;
    if (!r) return -1;
    vfs_drive_call_begin();
    if (live()) {
        int s = usbms_stat(r, &e);
        res = s == USBMS_E_NOENT ? 0 : s == USBMS_OK && !e.is_dir ? 1 : -1;   /* (a folder of the name: an error) */
    }
    vfs_drive_call_end();
    if (res == 1 && size) *size = (uint32_t) e.size;
    return res;
}

static uint32_t crc32_step(uint32_t c, const uint8_t *p, uint32_t n)
{
    c = ~c;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & -(c & 1u));
    }
    return ~c;
}
uint32_t usbfile_crc32(uint32_t crc, const void *data, uint32_t n) { return crc32_step(crc, data, n); }

int usbfile_crc(const char *path, uint32_t *size, uint32_t *crc)
{
    int f = usbfile_find(path, size);
    if (f <= 0) return f;
    usbfile *u = usbfile_open(path);
    uint8_t *buf = malloc(PIECE);
    int ok = u && buf;
    uint32_t c = 0;
    for (uint32_t at = 0; ok && at < u->size; ) {
        uint32_t k = u->size - at < PIECE ? u->size - at : PIECE;
        ok = usbfile_read(u, at, buf, k) == 0;
        if (ok) c = crc32_step(c, buf, k);
        at += k;
    }
    if (u) *size = u->size;
    free(buf);
    usbfile_close(u);
    if (!ok) return -1;
    *crc = c;
    return 1;
}

int usbfile_stat(const char *path, uint32_t *size, uint32_t *mtime)
{
    const char *r = rel(path);
    usbms_entry_t e;
    int ok = 0;
    if (!r) return 0;
    vfs_drive_call_begin();
    ok = live() && usbms_stat(r, &e) == USBMS_OK && !e.is_dir;
    vfs_drive_call_end();
    if (ok && size) *size = (uint32_t) e.size;
    if (ok && mtime) *mtime = e.mtime;
    return ok;
}
#else
/* a build without the drive (SOUND=0): no "usb:" file */
int usbfile_drive_live(void) { return 0; }
int usbfile_drive_ready_now(void) { return 0; }
usbfile *usbfile_open(const char *path) { (void) path; return NULL; }
int usbfile_read(usbfile *f, uint32_t off, void *dst, uint32_t n) { (void) f; (void) off; (void) dst; (void) n; return -1; }
uint32_t usbfile_size(const usbfile *f) { (void) f; return 0; }
void usbfile_close(usbfile *f) { (void) f; }
int usbfile_settle_checked(const char *path, int kind) { (void) path; (void) kind; return -1; }
int usbfile_save_state(const char *path, int (*serialize)(FILE *), state_timing *timing) { (void) path; (void) serialize; (void) timing; return VFS_DRIVE_GONE; }
int usbfile_put_from(const char *calc_src, const char *path, int kind) { (void) calc_src; (void) path; (void) kind; return VFS_DRIVE_GONE; }
int usbfile_get_to(const char *path, const char *calc_dst) { (void) path; (void) calc_dst; return -1; }
int usbfile_stat(const char *path, uint32_t *size, uint32_t *mtime) { (void) path; (void) size; (void) mtime; return 0; }
int usbfile_find(const char *path, uint32_t *size) { (void) path; (void) size; return -1; }
int usbfile_crc(const char *path, uint32_t *size, uint32_t *crc) { (void) path; (void) size; (void) crc; return -1; }
uint32_t usbfile_crc32(uint32_t crc, const void *data, uint32_t n)
{
    const uint8_t *p = data;
    crc = ~crc;
    while (n--) { crc ^= *p++; for (int k = 0; k < 8; k++) crc = crc >> 1 ^ (0xEDB88320u & -(crc & 1u)); }
    return ~crc;
}
#endif
