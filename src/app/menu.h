/* The menus, in gpSP r19's look (docs/ui/r19.txt in the gpSP tree; DEVNOTES "Frontend F3"): one screen with a top
 * row of words, SETTINGS / GAMES / QUIT, and SAVES with a game paused; under the picked word its things as a grid
 * (the games as their banner icons, the saves as pictures, the settings as tiles); pages behind a few tiles (the
 * layouts with their pictures, MORE, KEYS, ABOUT, the sound device, the keys' help). */
#ifndef APP_MENU_H
#define APP_MENU_H
#include <stdint.h>
#include "gamelist.h"

/* what the program does after the menus. MENU_FOLDER: enter on a folder, the USB DRIVE item or BACK in GAMES (*pick
 * is it: app.c opens that folder and the menus again on GAMES); MENU_REFRESH: the drive came, went or was opened while
 * GAMES showed one of its folders or the USB DRIVE item (app.c reads the list again); MENU_SPEEDTEST (fe/prof1) */
enum { MENU_RESUME, MENU_PLAY, MENU_QUIT, MENU_RESET, MENU_FOLDER, MENU_REFRESH, MENU_SPEEDTEST };
/* what changed, for app.c to apply (menu_ctx.apply) */
enum { APPLY_VIEW, APPLY_SOUND, APPLY_VOLUME, APPLY_SKIP, APPLY_KEYS };

typedef struct {
    /* the paused game; NULL: none (the menus at the program's start or after a game) */
    const char *game_path, *game_title;
    int game_index;                 /* its place in the games, -1 when not there */
    uint16_t accent;                /* its accent (0: black) */
    const uint16_t *resume_pic;     /* THUMB_W x THUMB_H: the game as it stands */
    int skip_n;                     /* the frames drawn now: 1 of skip_n (Auto's value) */
    /* with a game: a state to / from slot 1..5, 0 ok (app.c writes the state and its picture) */
    int (*save_state)(int slot);
    int (*load_state)(int slot);
    /* a setting changed (APPLY_*); returns a sentence for the band, or NULL */
    const char *(*apply)(int what);
    /* the folder the games are from: NULL / "" the calculator's games folder, else "usb:/..." (a folder on the drive) */
    const char *list_dir;
    int open_games;                 /* 1: open on GAMES' body with *pick picked (after a folder was opened) */
    unsigned list_epoch;            /* the drive's epoch when the games were read, + 1 (0: now) */
} menu_ctx;

/* The menus until a game is to be played or resumed or the program is to end. *pick: in, the game to have picked
 * in GAMES; out, the game to play (MENU_PLAY). The menu key in a game opens it on SAVES with RESUME picked; without
 * a game it opens on GAMES. */
int menu_main(game_entry *games, int count, const menu_ctx *ctx, int *pick);
/* The keys' page as help (before the first game, and from ABOUT): the keys to play with and where they are.
 * first_run: its band says ENTER PLAY. */
void menu_help(int first_run);
/* One question over the whole screen, its two answers in the band (r19's dialog): 1 for yes. */
int menu_ask(const char *question, const char *text, const char *no, const char *yes);
/* A message for the band while a menu is shown (the device layer's, app_osd): 3 s. */
void menu_note(const char *text);
/* The USB drive pulled out (or failing) while a game reads from it: the game waits on this page (r19's look) until
 * reopen() finds its file again (returns 1: go on) or the player leaves (0). menu.c says what reopen()'s -1 / -2 mean. */
int menu_drive_lost(int (*reopen)(void), const char *title);
/* A page drawn once while the caller works (path NDS4NSPIRE, a, b): the drive's states (app.c) */
void menu_page(const char *a, const char *b);
/* A message page (path NDSPIRE): text, the band "ANY KEY GOES BACK"; at most `frames` UI frames. */
void menu_message(const char *a, const char *b, int frames);
#endif
