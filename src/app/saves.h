/* Battery saves and save states on disk. Names follow PocketSNES's files layout (DEVNOTES "Files on the
 * calculator", HANDOFF-files-layout.md): everything in the files folder (platform_files_dir:
 * /documents/znds4nspire_files), named after the game file without ".tns":
 *   <game>.sav.tns        battery save (raw backup memory)
 *   <game>.st<N>.tns      save state slot N (1..5)
 * Every write goes to NAME.part, renamed NAME.tmp once whole and checked, then replaces NAME (platform_replace_file: the old one is NAME.rollback until the
 * new one is in): DESIGN.md 2.4 "Saves", a whole temp file then a rename. */
#ifndef APP_SAVES_H
#define APP_SAVES_H
#include "state_timing.h"
#include <stdint.h>
#include <stddef.h>

#define STATE_SLOTS 5

/* game_path: the game file. Writes the battery save / state path into out. */
void saves_battery_path(const char *game_path, char *out, size_t n);
void saves_state_path(const char *game_path, int slot, char *out, size_t n);

/* After a reset in a write: a NAME.part (cut off) is removed; a NAME.tmp (whole) replaces NAME; a NAME.rollback is
 * put back when NAME is missing, else removed. Call before reading NAME. */
void saves_recover(const char *name);

/* The battery save: loaded at open, written through the core when nds_core_backup_dirty() has been quiet for 60
 * frames (saves_tick, once per frame) and on menu and quit (saves_flush). */
void saves_open(const char *game_path);
void saves_tick(void);
int  saves_flush(void);    /* 0 ok or nothing to write, -1 failed */
/* The same after waiting for a quiet USB tree (dev_quiet_wait: a menu's, the quit's; 10 s at the most). */
int  saves_flush_wait(void);
void saves_close(void);
/* The dirty sampler behind saves_tick, for tests: frames since the backup last changed while dirty. */
uint32_t saves_quiet_frames(void);
/* 1 when the open game still has unsaved battery data (dirty, failed retry, or in-flight step job). */
int saves_unsaved(void);

/* Branch fe/usbdrive: a game on the USB drive ("usb:/..."): its save and states on the drive in
 * usb:/zNDS4NSPIRE_files (saves.c says how). hold_now: the pulled drive's "leave": the core's save kept on the
 * calculator now (1 kept, 0 nothing new, -1 failed); drop: nothing more of this game is written (the game read 0xFF
 * after its drive went: romsrc_dead); held: a save of the open drive game waits on the calculator for the drive. */
int saves_hold_now(void);
/* the open game's code (cartridge header 0x0C), before saves_open: a drive game's name guard (gpSP's ".id") */
void saves_set_code(const uint8_t code[4]);
/* 1 when gamedb says the open game has no save chip (GAMEDB_NONE), before saves_open */
void saves_set_no_save(int no_save);
void saves_drop(void);
int saves_held(void);
/* why the last state save of a drive game failed (vfs.h VFS_DRIVE_*; 0 for a calculator game); after a load that
 * returned -1: STATE_EMPTY (no state in the slot) or VFS_DRIVE_FAILED / _GONE (it could not be read: review-usbdrive2
 * N15) */
#define STATE_EMPTY 100
int saves_state_reason(void);

/* States through the core with the same temp + replace. 0 ok. */
int saves_state_save(const char *game_path, int slot, state_timing *timing);
/* load: 0 loaded; -1 nothing of the machine changed (saves_state_reason: empty or not read); -2 the state's read
 * failed after the machine was partly read over: the core is dead, the game must close and nothing of it be written
 * (FE_API 5, review-usbdrive2 N2) */
int saves_state_load(const char *game_path, int slot, state_timing *timing);
/* A whole file written the way the saves are (write into NAME.part, renamed NAME.tmp when whole, then the replace):
 * the state pictures (thumbs.c). write(path) returns 0 when it wrote the file. 0 ok. */
int saves_write_file(const char *name, int (*write)(const char *path));
/* "MM-DD HH:MM" of the slot's file (UTC, the calculator's clock), or "empty". */
void saves_state_label(const char *game_path, int slot, char *out, size_t n);
/* fe/polish1 item 5, tests: 1 while an in-game battery save by steps is under way; the cut drops the job as a reset
 * would (its FILE closed, its files as they are) */
int saves_job_step_test(void);
void saves_job_cut_test(void);
#endif
