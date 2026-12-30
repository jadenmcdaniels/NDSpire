/* The frontend program: game list -> game (fe_vblank: show, pace, input, hotkeys, menu, saves, sound) -> list.
 * One source for the calculator (tns_main.c calls app_main after the CX II check) and the PC (platform_host.c's
 * main). */
#ifndef APP_APP_H
#define APP_APP_H
#include <stdint.h>
#include "audio.h"

/* Knobs the PC back end sets from its command line (defaults are the calculator's). */
extern int app_opt_save_db;          /* 1: NDS_OPT_SAVE_DB with the embedded gamedb (default) */
extern const char *app_opt_game;     /* open this game directly (no list); quit to the program's end after */
extern const audio_out *app_audio_dev;
extern uint32_t app_opt_cache_kb;    /* ROM page cache, default 4096 */
extern uint32_t app_opt_heap_kb;     /* PC tests: the heap's size for the memory check before an open (0: malloc) */
extern int app_opt_frameskip;
extern int app_opt_skip_max;   /* dec12-pace: auto's floor over the settings (PC --frameskip-max) */
extern int app_opt_rgb565;           /* 1 (default): NDS_OPT_RGB565, the picture comes as RGB565; 0: as framebuffers */
extern int app_opt_hashes;           /* PC tests: log each frame's hashes ("fhash N top=H bottom=H") */
extern int app_opt_geomskip;         /* PC tests: 0 = the geometry skip never asked for (--no-geomskip) */
extern int app_opt_help_seen;        /* 1: as if the keys' help page had been shown (tests about other things) */        /* -1: the settings' value; else 0 auto, 1..10 (for tests) */

int app_main(void);
void app_on_abort(void);   /* the abort path (right after the USB stop): the JIT's fatal text into the settings */

/* The save-type hook (noods_set_save_db): the embedded gamedb.bin's size for the header's game code; 0 for "no
 * save", -1 for a game that is not in it, whose chip the core finds (cartridge.cpp), and for NAND (unsupported). */
int32_t app_save_db(const uint8_t *header, uint32_t rom_size);

/* gamedb.bin, embedded (build/gen/gamedb_data.c from data/gamedb.bin by tools/bin2c.py). */
extern const uint8_t gamedb_bin[];
extern const uint32_t gamedb_bin_size;
#endif
