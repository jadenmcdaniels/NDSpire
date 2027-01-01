/* The game list: every "*.nds.tns" and "*.ndz.tns" in the games folder (plain "*.nds" / "*.ndz" too on the PC),
 * parts of split .ndz files left out, each with its banner icon and English title (src/rom/banner.h).
 * Branch fe/usbdrive, gpSP r19's GAMES (docs/ui/r19.txt section 1: "after the games, the folders as items too (this
 * folder's, "USB DRIVE" when there is one, "BACK" the way up, last)"): the calculator's list ends with the USB DRIVE
 * item when the drive's driver runs; a folder on the drive ("usb:/...") lists its games (by file name, as r19's
 * drive page sorts them), then its folders, then BACK. A drive game's banner is read later, one file a UI frame
 * (gamelist_banner_step: gpSP's deferred reads, gui.c:355-371), so a big folder opens at once. */
#ifndef APP_GAMELIST_H
#define APP_GAMELIST_H
#include <stdint.h>

/* The longest file name listed, in bytes: 74 letters of a script that takes three each (the list held 42). What is made
 * of it must fit a name of 255 on the calculator and the drive: "<name>.CODE.sav.usb.tns.rollback" is the longest. */
#define GAME_FILE_MAX 224

typedef struct {
    char file[GAME_FILE_MAX + 1];   /* file name in the games folder */
    char title[96];          /* English banner title, or the file name without extensions */
    char code[5];            /* game code (header 0x0C) */
    char author[64];         /* the title's last line (publisher), "" when it has one line */
    uint8_t is_ndz, has_icon;
    uint16_t accent;
    uint8_t facts_ok;        /* the menus' band for it ("2 SAVES . MON") was read (review-ui U4: deferred, cached) */
    char facts[40];         /* the icon's accent colour (uk_accent_of), 0 for none: the menus' picked block */
    uint16_t icon[32 * 32];  /* RGB565 */
    uint8_t kind;            /* GE_* below */
    uint8_t banner_due;      /* a drive game whose header and banner were not read yet */
    uint32_t where;          /* a drive game: where its file begins */
} game_entry;
enum { GE_GAME, GE_FOLDER, GE_DRIVE, GE_BACK };

/* Scans dir (the calculator's games folder, or a folder on the drive: "usb:/..."); returns the count, entries
 * malloc'd into *out (free it). The calculator's: the games sorted by title, then the USB DRIVE item when
 * with_drive. The drive's: its games sorted by file name, its folders, BACK; NULL/0 never (BACK at least). */
int gamelist_scan(const char *dir, game_entry **out, int with_drive);
/* A drive game's header and banner: the first one due among [first, first+n), else the next due one in the order the
 * files lie on the drive, which reads its FAT and folder once (one file read);
 * 1 when one was read (redraw). */
int gamelist_banner_step(const char *dir, game_entry *list, int count, int first, int n);
/* The games are shown by the menus (menu.c, the GAMES grid). */
#endif
