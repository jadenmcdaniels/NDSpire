/* nds4nspire: PocketSNES dev-ui f166d34 frontend/vfs.h (the game names below say the DS's; src/app/PROVENANCE.md).
 * File access for paths on the calculator and on a USB flash drive
 * (DEVNOTES.md "Devices (from gpSP)", T7/T8). A path under "usb:/" is a file
 * on the drive (msfs through nspire-usbms and gpSP's nspire_drive.c, routed
 * by the prefix only, as gpSP does); every other path is the calculator's
 * own file and goes to the C library as before, unchanged.
 *
 * Every call on the drive is bounded (the library's transport has time
 * limits on each command; a drive pulled out answers "gone" at the next
 * command) and none is made by anything in a game's frame: the game list,
 * the ROM loader, the menus and the saves' safe points call these. Each
 * call on the drive sits between devices_save_call_begin/end (devices.h:
 * the sound engine's bracket, T6), once for the outermost call.
 *
 * C (frontend/vfs.c, built as the device files are): the calculator's C++
 * frontend and gpSP's C device files share it. */
#ifndef VFS_H
#define VFS_H

#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The drive's top folder as the game list shows it ("usb:" and "usb://x"
 * are taken as "usb:/" and "usb:/x"). */
#define VFS_DRIVE_ROOT "usb:/"

/* 1 for a path on the drive ("usb:" first). */
int vfs_on_drive(const char *path);

/* fopen. On the drive: "r"/"rb" a read-only stream on the file itself
 * (unbuffered: nspire_drive_fopen, reads of any size, fseek/ftell; a drive
 * pulled out makes fread short with ferror set); "w"/"wb" a stream kept in
 * memory whose fclose writes the whole file at once, safely (under another
 * name, synced, then renamed: nspire_drive_put / usbms_put; the folder made
 * if it isn't there), and returns EOF when that failed (vfs_drive_error says
 * why). Other modes on the drive: NULL (EACCES). */
FILE *vfs_fopen(const char *path, const char *mode);
/* The same, for a "w" stream on the drive whose whole size is known: its
 * memory taken once at that size (no growing copy: S6). */
FILE *vfs_fopen_sized(const char *path, const char *mode, size_t size);

/* A folder's entries (".", ".." left out; the drive's "System Volume
 * Information" too). vfs_readdir: 1 one more, 0 the end, -1 an error (the
 * drive went). */
struct vfs_entry
{
    char name[768];      /* UTF-8 on the drive, as msfs gives it */
    int is_dir;
    uint64_t size;
    uint32_t mtime;      /* seconds since 1970, 0 unknown */
    uint32_t where;      /* on the drive: where the file begins (vfs_readdir; 0 unknown) */
};
typedef struct vfs_dir vfs_dir;
vfs_dir *vfs_opendir(const char *path);
int vfs_readdir(vfs_dir *dir, struct vfs_entry *entry);
void vfs_closedir(vfs_dir *dir);

/* 0 and *entry (NULL: not wanted) when the name is there (a file or a
 * folder); -1 when it isn't (errno ENOENT) or can't be told (errno EIO: the
 * drive failed or is gone). */
int vfs_stat(const char *path, struct vfs_entry *entry);
int vfs_exists(const char *path);
/* A file's size, -1 if it isn't one. */
long vfs_file_size(const char *path);

/* remove, rename (to must not exist), mkdir: 0 done, -1 not (errno). On the
 * drive a remove settles what a cut write left of the file first
 * (usbms_remove), and mkdir makes the folders above it too. */
int vfs_remove(const char *path);
int vfs_rename(const char *from, const char *to);
int vfs_mkdir(const char *path);

/* ---- The drive's safe writes (T8; paths.cpp's safe replace on the drive) ----
 * vfs_put: the whole file at once (as a "w" stream's fclose). vfs_settle:
 * what a write cut short left of path and "<path>.tmp" made one file again
 * (the new one when it was written whole); vfs_discard: the .tmp dropped,
 * the file of the name kept as it is (for a .tmp read and found not whole).
 * Never remove a drive's ".tmp" by its name: after a cut rename it can share
 * its clusters with the file (gpSP's lesson, nspire_drive.h). 1 done. */
int vfs_put(const char *path, const void *data, unsigned long size);
int vfs_settle(const char *path);
int vfs_discard(const char *path);
/* Why the drive is not usable for saves, or why its last write failed
 * (nspire_drive.h's DRIVE_E_*: 0 none, 1 gone, 2 write-protected, 3 full,
 * 4 failed, 5 no memory). */
enum { VFS_DRIVE_OK = 0, VFS_DRIVE_GONE, VFS_DRIVE_PROTECTED, VFS_DRIVE_FULL, VFS_DRIVE_FAILED, VFS_DRIVE_MEMORY,
       VFS_DRIVE_UNCERTAIN };  /* a state commit or promotion was interrupted and recovery may publish it */
int vfs_drive_error(void);
/* 1 when the drive is in, opened and not known to be write-protected (opens
 * one that is only attached: may block a few seconds; nothing written). */
int vfs_drive_writable(void);
/* 1 while a call on the drive is under way or a stream on it is open
 * (devices_drive_safe_to_remove). */
int vfs_drive_busy(void);
/* The bracket around every call of PocketSNES's that may make the drive's
 * driver wait for the OS (its transfers wait in nspire_os_sleep, IRQs
 * unmasked: usbms_nspire.c sleep_tick): vfs.c's own calls and
 * devices_nspire.c's devices_drive_open / devices_drive_free. Nests; the
 * outermost calls devices_save_call_begin/end (devices.h). The one place
 * to hook "before the OS gets time" for the drive's file calls. */
void vfs_drive_call_begin(void);
void vfs_drive_call_end(void);
/* Counts the calls that may have changed what is on the drive (a free
 * space read is stale after one). */
unsigned vfs_drive_writes(void);

/* ---- Games on the drive (the ROM loader, emu.cpp) ---- */
/* A file name the game list shows on the drive: a ROM (nds4nspire: .nds or
 * .ndz), with or without ".tns" after it. */
int vfs_drive_game_name(const char *name);
/* Around a ROM's load: the game is "from the drive" (its removal is said
 * once in the game, nspire_drive_frame); the reason a load failed, the
 * drive's when it was pulled out meanwhile (reason otherwise). */
void vfs_game_begin(const char *path);
void vfs_game_end(int loaded);
const char *vfs_game_load_error(const char *reason);

#ifdef __cplusplus
}
#endif

#endif
