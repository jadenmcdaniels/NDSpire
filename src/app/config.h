/* Settings for all games, stored as "name=value" lines in the program's own .tns (selfstore.h). Unknown names are
 * ignored and missing ones keep their defaults, so the text format can grow without a version bump; key bindings
 * are lines "key.<action>=<key>[,<key>]". */
#ifndef APP_CONFIG_H
#define APP_CONFIG_H
#include <stddef.h>

/* perf/snd-hle: the default of the hidden key "sndhle" (this one line turns the audible SND HLE on for everybody).
 * integ/r3, decided December 13 (all games go to the new driver): 3, every game whose ARM7 sound
 * driver is recognised as NitroSDK's gets the new driver on every implemented path (hle_arm7.cpp nds_snd_hle 3). This
 * is the calculator's (and the PC frontend's) default only: the core's own default, which the headless runner and
 * every unit and game suite use unless they pass sndhle=, stays 0 (snd_hle.cpp nds_snd_hle), so goldens do not move */
#define CONFIG_SNDHLE_DEFAULT 3

typedef struct {
    int layout;        /* LAYOUT_* */
    int swap;          /* 0 top first, 1 bottom first */
    int frameskip;     /* 0 auto, 1 off (every frame), 2..10 draw 1 of n */
    int skip_max;      /* dec12-pace: auto's floor, the most pictures left out in a row (pacer.h; key frameskip_max) */
    int hud;           /* 0/1 */
    int sound;         /* 0 off, 1 on (plays what there is), 2 auto (plays at >= 90% speed; default) */
    int volume;        /* 0..20 */
    int touch_mode;    /* 0 precise (contact moves the cursor, click = pen down), 1 tap (contact = pen down) */
    int touch_peek;    /* 0/1: L1 shows the bottom screen while the pad is touched */
    int slot;          /* 1..5 */
    int help_seen;     /* 0/1: the keys' page shown before the first game (F3) */
    char last_game[128];
    /* the fast CPU (the JIT, jitmode.h): whether it is used in this run, then what the program keeps about it (all in
     * the settings text, so they survive a freeze or a reset) */
    int cpu_jit;       /* 0/1: default 1 and 1 at every start (fe/trim: no tile); 0 for the rest of a run after a failed
                        * self-test, and for the start that found an unfinished one or ESC held */
    int jit_mask;      /* the last self-test's JST_* mask, -1 = never run */
    char jit_state[64];   /* the crash marker: "OK", "TESTING" (the self-test), "RUNNING <game file>" (a game with it) */
    char jit_seen[64];    /* the marker found at a start that was not OK (it switched the fast CPU off); "" = none */
    char jit_fatal[160];  /* the JIT's last fatal error (nds_jit_fatal_text), "" = none */
    char jit_info[64];    /* nds_jit_info at the last close of a game with it: "u9,size9,flush9,u7,size7,flush7" (KB) */
    /* ON-CHIP MEMORY (M7, srammode.h): 0 off, 1 on, 2 test (the tables only), 3 on 2 (level 2; the default, and at
     * every start since fe/trim: no tile), 4 test 2 (level 2's tables only; a level-1 build reads 3 and 4 as out of
     * its range and keeps Off). 0 now only for the start that found a crash's leftovers or ESC held, and for the rest
     * of a run that found a page changed; 2 and 4 hidden values (srammode.c sram_mode_boot). What a start found that
     * turned it off ("NOT ENDED", "UNDONE", "LEFT", "CHANGED"; "" = none) */
    int sram;
    char sram_seen[16];
    /* CPU SPEED (clockmode.h): gpSP's index (0 normal, default; 1-4: 408, 420, 432, 444 MHz); what a start found that
     * set it to normal ("432": that speed's marker was there, "RAISED", "ESC"; "" = none) */
    int cpu_speed;
    char cpu_seen[16];
    /* hidden (no menu line): 1 (default) the dec12-harvest set on at a game's start, 0 off (harvest.h) */
    int harvest;
    /* hidden (no menu line; logger-off): 0 (default) the logger's time buckets off in a game (one clock read a frame for
     * the log's intervals), 1 on with the diagnostic lines (proflog.h proflog_buckets; read at a game's open) */
    int proflog;
    /* hidden (no menu line): the ARM7's sound driver answered by the audible HLE at a game's start (harvest.h
     * sndhle_apply, snd_hle.cpp nds_snd_hle; config.c holds it to 0..3): 0 the game's own driver, 1 strict (known
     * driver builds, only what the shadow gate compared), 2 known builds on every implemented path, 3 (default since
     * integ/r3: CONFIG_SNDHLE_DEFAULT) any recognised NitroSDK driver on every implemented path */
    int sndhle;
} app_config;

extern app_config cfg;
void config_defaults(void);
/* Writes the text form (keys included) into buf; returns its length (or the length needed, as snprintf). */
size_t config_format(char *buf, size_t size);
void config_parse(const char *text);
/* From / to the program file (platform_program_path); 0 when there is none or it failed. */
int config_load(void);
int config_save(void);
#endif
