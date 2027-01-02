/* usbfile.h (new code, branch fe/usbdrive): over nspire-usbms (third_party) and gpSP's nspire_drive.c, in vfs.c's
 * bracket. The liveness test is vfs.c's drive_live (PocketSNES frontend/vfs.c:158-167); the safe replace is the
 * library's (usbms_create_safe: usbms_put in pieces). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lz4s.h"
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

static usbfile *open_as(const char *path, usbms_file_t *(*opener)(const char *))
{
    const char *r = rel(path);
    usbfile *u;
    if (!r || !(u = calloc(1, sizeof *u))) return NULL;
    vfs_drive_call_begin();
    u->f = live() ? opener(r) : NULL;
    vfs_drive_call_end();
    if (!u->f || usbms_size(u->f) > 0x7FFFFFFFu) {
        if (u->f) usbms_close(u->f);
        free(u);
        return NULL;
    }
    u->size = (uint32_t) usbms_size(u->f);
    return u;
}

usbfile *usbfile_open(const char *path) { return open_as(path, usbms_open); }
usbfile *usbfile_open_look(const char *path) { return open_as(path, usbms_open_lazy); }

static int read_as(usbfile *u, uint32_t off, void *dst, uint32_t n,
                   long (*reader)(usbms_file_t *, void *, unsigned long))
{
    int ok;
    if (!u || !u->f || off > u->size || n > u->size - off) return -1;
    vfs_drive_call_begin();
    ok = usbms_seek(u->f, off) == 0;
    uint32_t at = 0;
    /* (usbms_read may return less than asked only at the file's end or a failure: two tries of the rest at most) */
    for (int tries = 0; ok && at < n && tries < 3; tries++) {
        long got = reader(u->f, (uint8_t *) dst + at, n - at);
        if (got <= 0) { ok = 0; break; }
        at += (uint32_t) got;
    }
    vfs_drive_call_end();
    return ok && at == n ? 0 : -1;
}

int usbfile_read(usbfile *u, uint32_t off, void *dst, uint32_t n) { return read_as(u, off, dst, n, usbms_read); }
int usbfile_read_small(usbfile *u, uint32_t off, void *dst, uint32_t n) { return read_as(u, off, dst, n, usbms_read_small); }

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
        if (usbms_seek(f, size - 8) == 0 && usbms_read_small(f, t, 8) == 8) r = !memcmp(t, "FRMS", 4);
        usbms_close(f);
    }
    return r;
}

/* (inside the bracket, the drive live) the library's result */
static int settle_checked(const char *r, int kind)
{
    char tmp[800];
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
    lz4s_pack *pack;      /* NULL: written as it is */
    uint32_t size, sent;  /* of the state; of the file */
    uint8_t tail[8];
    int error;
};

static int state_send(void *ctx, const void *data, uint32_t count)
{
    struct state_writer *w = ctx;
    if (!w->error && count) {
        long put = usbms_write(w->file, data, count);
        if (put != (long) count) w->error = put < 0 ? (int) put : USBMS_E_IO;
    }
    w->sent += count;
    return w->error ? -1 : 0;
}

/* The packer (lz4s.h: a state in a third of its commands), when there is memory for it and for the library's 64 KB write
 * buffer after it: without that one every piece would be a command of its own, and the state goes as it is. */
int usbfile_test_refuse_pack;   /* (tests: no memory for the packer) */
static lz4s_pack *state_packer(struct state_writer *w)
{
    lz4s_pack *p = usbfile_test_refuse_pack ? NULL : lz4s_pack_new(state_send, w);
    void *room = p ? malloc(65536) : NULL;
    if (p && !room) { lz4s_pack_free(p); p = NULL; }
    free(room);
    return p;
}

static ssize_t state_write(void *cookie, const char *buf, size_t count)
{
    struct state_writer *w = cookie;
    if (!w->error && count > 0x7FFFFFFFu - w->size) w->error = USBMS_E_IO;
    if (w->error) ;
    else if (w->pack) (void) lz4s_pack_add(w->pack, buf, (uint32_t) count);
    else (void) state_send(w, buf, (uint32_t) count);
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
    if (!r) {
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
        if (!e && !(w.file = usbms_create_safe(r))) e = usbms_error();
        if (w.file) w.pack = state_packer(&w);
    }
    state_elapsed(timing, STATE_STAGE, start);
    start = state_now(timing);
    int ok = w.file && serialize(stream) == 0 && fflush(stream) == 0 && !ferror(stream);
    /* A close after a failed serializer may still call the cookie. Keep the
     * write failure sticky, and close the USB file handle only after checking the stream. */
    if (!ok && !w.error) w.error = USBMS_E_IO;
    if (fclose(stream)) ok = 0;
    if (ok && !w.error && w.pack) (void) lz4s_pack_end(w.pack);
    lz4s_pack_free(w.pack);
    if (w.file) state_elapsed(timing, STATE_PAYLOAD, start);
    int uncertain = 0;
    if (w.file) {
        if (!ok || w.error || w.size < 16 || usbms_size(w.file) != w.sent ||
            memcmp(w.tail, "FRMS", 4)) {
            e = w.error ? w.error : USBMS_E_IO;
            usbms_abort(w.file);
        } else {
            start = state_now(timing);
            /* Up to here the slot is as it was. The commit syncs the data, then puts it in the slot's place in one
             * write: only an error from that write on leaves it open which of the two states the drive has. */
            e = usbms_commit(w.file);   /* (0: synced and in place, whatever happens to the drive from here on) */
            if (e) uncertain = usbms_commit_unsure();
            state_elapsed(timing, STATE_COMMIT, start);
        }
    }
    vfs_drive_call_end();
    free(buf);
    return uncertain ? VFS_DRIVE_UNCERTAIN : reason_of(e);
}

int usbfile_in(void *u, uint32_t off, void *dst, uint32_t n) { return usbfile_read(u, off, dst, n); }

int usbfile_put_from(const char *calc_src, const char *path, int kind)
{
    const char *r = rel(path);
    FILE *in;
    uint8_t *buf;
    int e = USBMS_E_GONE;
    if (!r) return VFS_DRIVE_FAILED;
    if (!(in = fopen(calc_src, "rb"))) return VFS_DRIVE_FAILED;
    if (!(buf = malloc(PIECE))) { fclose(in); return VFS_DRIVE_MEMORY; }
    vfs_drive_call_begin();
    if (!live()) goto out;
    /* its folder, with the ones above it (nspire_drive_put's rule for a name whose folder is not there yet) */
    {
        char dir[800];
        const char *slash = strrchr(r, '/');
        if (slash && slash > r && (size_t) (slash - r) < sizeof dir) {
            memcpy(dir, r, (size_t) (slash - r));
            dir[slash - r] = 0;
            if ((e = usbms_mkdir(dir)) != USBMS_OK) goto out;
        }
    }
    /* review-usbdrive 14: a folder of the name is an error (usbms_put's E_EXIST), told before its leftovers are
     * settled */
    {
        usbms_entry_t de;
        if (usbms_stat(r, &de) == USBMS_OK && de.is_dir) { e = USBMS_E_EXIST; goto out; }
    }
    if ((e = settle_checked(r, kind)) != USBMS_OK) goto out;
    usbms_file_t *f = usbms_create_safe(r);
    if (!f) { e = usbms_error(); goto out; }
    size_t n;
    e = USBMS_OK;
    while (e == USBMS_OK && (n = fread(buf, 1, PIECE, in)) > 0) {
        long w = usbms_write(f, buf, (unsigned long) n);
        if (w != (long) n) e = w < 0 ? (int) w : USBMS_E_IO;
    }
    if (e == USBMS_OK && ferror(in)) e = USBMS_E_IO;
    if (e == USBMS_OK) e = usbms_commit(f);   /* (all of it on the drive, then in the old file's place) */
    else usbms_abort(f);                      /* (the part that fitted: the old file stays) */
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
    static const uint32_t tab[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu,
        0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
        0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu,
    };
    c = ~c;
    while (n--) {
        c ^= *p++;
        c = (c >> 4) ^ tab[c & 15u];
        c = (c >> 4) ^ tab[c & 15u];
    }
    return ~c;
}
uint32_t usbfile_crc32(uint32_t crc, const void *data, uint32_t n) { return crc32_step(crc, data, n); }

int usbfile_crc(const char *path, uint32_t *size, uint32_t *crc)
{
    int f = usbfile_find(path, size);
    if (f <= 0) return f;
    usbfile *u = usbfile_open(path);
    uint32_t piece = u && u->size > PIECE ? STAGE_PIECE : PIECE;
    uint8_t *buf = u ? malloc(piece) : NULL;
    if (!buf && u && piece == STAGE_PIECE) { piece = PIECE; buf = malloc(piece); }
    int ok = u && buf;
    uint32_t c = 0;
    for (uint32_t at = 0; ok && at < u->size; ) {
        uint32_t k = u->size - at < piece ? u->size - at : piece;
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
usbfile *usbfile_open_look(const char *path) { (void) path; return NULL; }
int usbfile_read(usbfile *f, uint32_t off, void *dst, uint32_t n) { (void) f; (void) off; (void) dst; (void) n; return -1; }
int usbfile_read_small(usbfile *f, uint32_t off, void *dst, uint32_t n) { (void) f; (void) off; (void) dst; (void) n; return -1; }
uint32_t usbfile_size(const usbfile *f) { (void) f; return 0; }
int usbfile_in(void *f, uint32_t off, void *dst, uint32_t n) { (void) f; (void) off; (void) dst; (void) n; return -1; }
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
    static const uint32_t tab[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu,
        0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
        0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu,
    };
    const uint8_t *p = data;
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ tab[crc & 15u];
        crc = (crc >> 4) ^ tab[crc & 15u];
    }
    return ~crc;
}
#endif
