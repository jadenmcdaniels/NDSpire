/* Files on the USB drive that vfs.h does not cover (new on branch fe/usbdrive, DEVNOTES "Frontend: the USB drive"):
 *  - a game's file read at any offset during play (romsrc.c's ROM pages): usbfile_open / _read / _close;
 *  - a state's 6 MB copied between the calculator and the drive without holding it in memory: usbfile_put_from (the
 *    donors' safe replace made of the library's own pieces: what an earlier cut left settled, "<path>.tmp" written
 *    in 32 KB pieces and committed, a failed one discarded, then settled into the name: exactly the steps of
 *    nspire-usbms's usbms_create_safe) and usbfile_get_to;
 *  - the check gpSP r19 makes before a cut write's "<path>.tmp" may take the name (nspire_states.c states_scan: a
 *    state by its header, nspire_backup.c: a save by its size): usbfile_settle_checked.
 * Every call is inside vfs.h's bracket (vfs_drive_call_begin/end: the sound engine's), bounded by the library's
 * transfer limits, and a drive pulled out answers "gone" at its next command. Paths are "usb:/..." (vfs.h). */
#ifndef APP_USBFILE_H
#define APP_USBFILE_H
#include "state_timing.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* 1 when a drive is in, opened (one only attached is opened now: its first commands) and answering. */
int usbfile_drive_live(void);
/* 1 when a drive is in and opened now: nothing asked of it, nothing opened (for a game's frame: gpSP nspire_drive.c
 * "Only from the menus and the loader, never inside a game's frame"; review-usbdrive 11) */
int usbfile_drive_ready_now(void);

typedef struct usbfile usbfile;
usbfile *usbfile_open(const char *path);   /* NULL: no drive, no such file, or no memory */
usbfile *usbfile_open_look(const char *path);   /* for a header or a banner: the file's cluster chain followed only as far as the reads go */
/* n bytes at off into dst: 0, or -1 (a read failed: the drive gone, an error, past the end) */
int usbfile_read(usbfile *f, uint32_t off, void *dst, uint32_t n);
int usbfile_read_small(usbfile *f, uint32_t off, void *dst, uint32_t n);   /* scattered small probe without 64 KB read-ahead */
int usbfile_in(void *file, uint32_t off, void *dst, uint32_t n);   /* the same as an lz4s_in */
uint32_t usbfile_size(const usbfile *f);
void usbfile_close(usbfile *f);

/* What a "<path>.tmp" must be to be the whole new file (usbfile_settle_checked): kinds. */
enum { USBF_STATE, USBF_SAVE, USBF_ANY, USBF_ID };
/* A cut write's leftovers made one file again: a "<path>.tmp" that is whole for its kind (a state: the core's
 * "FRMS" trailer at its end; a battery save: a backup memory's size; ANY: as the library judges it) takes the name
 * (usbms_settle); one that is not is dropped without touching the file of the name (usbms_discard). 0 done or nothing
 * to do, -1 the drive failed or is gone (nothing removed). */
int usbfile_settle_checked(const char *path, int kind);
/* A state on the drive is packed (lz4s.h; "lz4 -d" on a PC gives the plain one) when there is memory for it, and plain
 * otherwise, as all were before: saves.c loads both, and a packed one copied into the calculator's folder.
 * Serialize a state into a bounded USB transaction. The serializer returns
 * zero on success and leaves the stream open. Result is a VFS_DRIVE_* reason. */
int usbfile_save_state(const char *path, int (*serialize)(FILE *), state_timing *timing);
/* calc_src (a whole file on the calculator) onto the drive as path, safely (an earlier cut's .tmp first settled as
 * usbfile_settle_checked judges it for kind); 0 ok, else the vfs.h VFS_DRIVE_* reason (the file of the name as it
 * was). */
int usbfile_put_from(const char *calc_src, const char *path, int kind);
/* path (on the drive) into calc_dst (made anew on the calculator); 0 ok, -1 failed (calc_dst removed). */
int usbfile_get_to(const char *path, const char *calc_dst);
/* 1 when path is a file on the drive (size/mtime when not NULL). */
int usbfile_stat(const char *path, uint32_t *size, uint32_t *mtime);
/* review-usbdrive 2: 1 a file (its size), 0 no such file, -1 can't tell (no drive, an error, a folder of the name) */
int usbfile_find(const char *path, uint32_t *size);
/* The file's CRC-32 (zlib's) and size, read in pieces: 1, 0 no such file, -1 can't tell. crc32: the same step. */
int usbfile_crc(const char *path, uint32_t *size, uint32_t *crc);
uint32_t usbfile_crc32(uint32_t crc, const void *data, uint32_t n);
#endif
