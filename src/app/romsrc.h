/* The frontend's rom_read()/rom_size() (fe_api.h): the open game streamed through src/rom/rom_cache (32 KB pages,
 * LRU), filled from a raw .nds file or from an .ndz (src/rom/ndz.h) whose split parts follow the calculator's
 * names: "Game.ndz.tns", "Game.ndz.1.tns", "Game.ndz.2.tns"... (only .tns files transfer), or "path.1"... as
 * tools/ndz.py writes them on the PC. */
#ifndef APP_ROMSRC_H
#define APP_ROMSRC_H
#include <stdint.h>

/* 0 = ok; -1 cannot open (on the drive: no drive, no such file, a read failed), -2 not a DS ROM / damaged .ndz, -3 out
 * of memory, -4 a split .ndz on the USB drive (not read there: pack it with tools/ndz.py --split 0). cache_kb: page
 * cache size. A path under "usb:/" (vfs.h) is a game on the USB drive, read from it during play (below). */
int romsrc_open(const char *path, uint32_t cache_kb);
void romsrc_close(void);
/* The first 0x200 bytes (cartridge header) and the 0x840-byte banner (zeros when the ROM has none); NULL when
 * nothing is open. */
const uint8_t *romsrc_header(void);
const uint8_t *romsrc_banner(void);
/* Reads only the header and banner of a game file without opening it for play (the game list). 0 = ok. */
int romsrc_peek(const char *path, uint8_t header[0x200], uint8_t banner[0x840]);
/* 1 for "Game.ndz.3.tns" / "x.ndz.3": a part of a split .ndz, not a game of its own. */
int romsrc_is_ndz_part(const char *name);
/* The ROM page cache romsrc_open took (bytes; 0 when closed). */
uint32_t romsrc_cache_bytes(void);
/* fe/polish1: the open game's ROM cache cut to at most kb KB (rom_cache_shrink; called by the memory check before
 * the core opens). Returns the cache's bytes now. */
uint32_t romsrc_cache_shrink(uint32_t kb);
/* fe/polish1, PC only (--rom-trace FILE): every rom_read as "frame offset length" (tools/rom_model.py); NULL = off */
#include <stdio.h>
extern FILE *romsrc_trace_file;

/* ---- A game on the USB drive (branch fe/usbdrive): its ROM pages are read from the drive during play ----
 * playing(1) from nds_core_run's start to its end: a read that fails then calls lost(): the game waits inside the
 * read (app.c's page) until lost() returns 1 (the drive back and romsrc_drive_reopen() said 0: the read is tried
 * again) or 0 (the player leaves: romsrc_dead() is 1 from then on, every read fails at once without a command and the
 * frontend ends the game at its next frame keeping nothing of it). Outside play a failed read just fails. */
void romsrc_set_lost(int (*lost)(void));
void romsrc_playing(int on);
int romsrc_dead(void);
int romsrc_on_drive(void);
const char *romsrc_drive_path(void);   /* "usb:/..." of the open game, "" when it is not on the drive */
/* The open game's file found again on the drive: 0 (the same size and first bytes: an .ndz's header block and page
 * table, a raw .nds's first 4 KB; reads go on through it), -1 not there (no drive yet, no such file), -2 another file. */
int romsrc_drive_reopen(void);
/* Reads from the drive during play: count, bytes, ticks inside them, the longest; all calls (also the open's) and the
 * failed ones; reopens after a replug. romsrc_drive_reads: the calls so far (the PC fake drive's "pullread"). */
typedef struct { uint32_t reads, bytes, ticks, max_ticks, max_bytes, calls, failed, reopens; } romsrc_drive_stats;
void romsrc_drive_stats_get(romsrc_drive_stats *s);

/* ---- fe/polish1 item 2: reading ahead while the game loads (a game in the calculator's files) ----
 * file calls and bytes of the game's page fills, the calls that read ahead and their extra pages, the pages served
 * from what was read ahead (no file call); since the open. romsrc_opt_ahead 0 (PC tests: --no-ahead): never. */
typedef struct { uint32_t calls, bytes, ahead_calls, ahead_pages, served; } romsrc_ahead_stats;
void romsrc_ahead_stats_get(romsrc_ahead_stats *s);
extern int romsrc_opt_ahead;
uint32_t romsrc_drive_reads(void);
#endif
