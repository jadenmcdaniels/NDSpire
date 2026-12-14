/* Hardware layer of the nds4nspire frontend. Two back ends implement it: platform_nspire.c (the CX II) and
 * platform_host.c (the PC: scripted keys and touch in virtual time, PNG shots). After PocketSNES
 * frontend/platform.h (f166d34), cut down to what a CX II-only DS frontend needs: no DMA output, SRAM, clock
 * switching, USB devices or older-CX paths. Plain C. */
#ifndef APP_PLATFORM_H
#define APP_PLATFORM_H
#include <stddef.h>
#include <stdint.h>

#define SCREEN_W 320
#define SCREEN_H 240

/* Keys: PocketSNES's numbering (1 + the bit index over the four keypad words at 0x900E0010..1C, CX II layout,
 * frontend/platform.h). 0 = no key. Only the keys this frontend names are listed; keymap.c has the names. */
#define NUM_KEYS        128
#define KEY_NONE        0
#define KEY_RETURN      1
#define KEY_ENTER       2
#define KEY_NEGATIVE    4
#define KEY_SPACE       5
#define KEY_Z           6
#define KEY_Y           7
#define KEY_0           8
#define KEY_QUESTION    9
#define KEY_HOME        10
#define KEY_X           17
#define KEY_3           20
#define KEY_S           23
#define KEY_1           24
#define KEY_PI          25
#define KEY_TRIG        26
#define KEY_10X         27
#define KEY_R           33
#define KEY_Q           34
#define KEY_6           36
#define KEY_4           40
#define KEY_EE          41
#define KEY_SQUARE      42
#define KEY_L           49
#define KEY_9           52
#define KEY_H           54
#define KEY_7           56
#define KEY_DIVIDE      57
#define KEY_EX          58
#define KEY_F           65
#define KEY_EQUALS      72
#define KEY_MULTIPLY    73
#define KEY_POWER       74
#define KEY_VAR         82
#define KEY_MINUS       83
#define KEY_RPAREN      84
#define KEY_PERIOD      85
#define KEY_LPAREN      86
#define KEY_5           87
#define KEY_CAT         88
#define KEY_FRAC        89
#define KEY_DEL         90
#define KEY_SCRATCHPAD  91
#define KEY_FLAG        97
#define KEY_CLICK       98
#define KEY_PLUS        99
#define KEY_DOC         100
#define KEY_2           101
#define KEY_MENU        102
#define KEY_8           103
#define KEY_ESC         104
#define KEY_TAB         106
#define KEY_UP          113
#define KEY_UPRIGHT     114
#define KEY_RIGHT       115
#define KEY_RIGHTDOWN   116
#define KEY_DOWN        117
#define KEY_DOWNLEFT    118
#define KEY_LEFT        119
#define KEY_LEFTUP      120
#define KEY_SHIFT       121
#define KEY_CTRL        122
#define KEY_COMMA       123

/* 0 if the program can't run here (a message was shown). */
int  platform_init(int *argc, char **argv);
void platform_shutdown(void);

/* The landscape 320x240 RGB565 picture the frontend draws into. It is ONE persistent buffer: what was drawn stays
 * until drawn over. platform_present shows it: the calculator turns it into the next of three portrait buffers
 * and points the LCD at that one at its next refresh (tear-free, PocketSNES platform_nspire.cpp:878-942).
 * full_gen: a number the frontend bumps whenever it redrew the whole buffer (layout change, menu); a portrait
 * buffer last written with another number gets the whole frame, otherwise only the n dirty rectangles. So the
 * borders are turned once per portrait buffer, not every frame. */
typedef struct { int16_t x, y, w, h; } app_rect;
uint16_t *platform_screen(void);
void platform_present(const app_rect *dirty, int n, uint32_t full_gen);
/* Steady-state single-screen fast path: rotates a 256x192 RGB565 game buffer directly into the next portrait
 * buffer at rect r (skipping the intermediate blit into platform_screen()), plus optional extra dirty rects
 * (e.g. HUD) from platform_screen(). Returns 1 when handled directly, 0 to fall back to platform_present(). */
int platform_present_direct(const uint16_t *src256, app_rect r, const app_rect *extra, int n_extra, uint32_t full_gen);
/* dec05 twod (DEVNOTES "The picture turned straight into the LCD buffer"): the core writes a 256 x 192 picture shown 1:1
 * at rect r straight into the portrait buffer the next present shows (src/noods/devices.h nds_core_set_turn: DS pixel
 * (x, y) at p[x * *pitch - y]). platform_turn_target: p for that buffer, after the LCD has left it; NULL when there is
 * no such buffer (a landscape panel, the PC) or it cannot take it now (full_gen not yet in it, r not 256 x 192 inside
 * the screen). platform_present_turned: shows that buffer as platform_present_direct would after turning src256 into
 * it (the extra rectangles and the history from platform_screen()); 0 when p is no longer in the next buffer or its
 * generation changed (nothing done: the caller takes the picture back with platform_turn_read and presents the usual
 * way). platform_present_again: the picture at p (a buffer shown before) copied into the next buffer, then shown so;
 * returns its place there, or NULL (nothing done). platform_turn_read: the picture at p as a 256 x 192 RGB565 picture
 * (pic256), the buffer's lines it read dropped from the data cache again (the LCD reads memory: a later store into a
 * cached line would stay in the cache). platform_turn_abandon: the next buffer's rectangle at r holds something not
 * to be shown (a picture the core did not finish): it gets the whole frame at its next present. */
uint16_t *platform_turn_target(app_rect r, uint32_t full_gen, uint32_t *pitch);
int platform_present_turned(const uint16_t *p, app_rect r, const app_rect *extra, int n_extra, uint32_t full_gen);
const uint16_t *platform_present_again(const uint16_t *p, app_rect r, const app_rect *extra, int n_extra,
                                       uint32_t full_gen);
void platform_turn_read(const uint16_t *p, uint16_t *pic256);
void platform_turn_abandon(void);
/* fe/polish1 (item 6a): the rectangles of in[0..n) without those inside another one (a duplicate kept once), into out
 * (n at most); returns how many. The calculator's present turns the last 3 presents' rectangles into the buffer it
 * writes: in a game the same screen rectangle 3 times, 2 of them for nothing. */
int platform_rects_cover(const app_rect *in, int n, app_rect *out);

/* Keys: sampled by platform_poll(); the others report that sample. On the PC every poll also runs the script and
 * moves virtual time on (see platform_host.c). */
void platform_poll(void);
int  platform_key_down(int key);
int  platform_key_pressed(int key);   /* went down at the last poll */
int  platform_any_key_down(void);

/* The touchpad at the last poll: contact (finger on the pad), x 0..width-1 (left to right), y 0..height-1 (BOTTOM
 * to top, as libndls reports it, Ndless touchpad.c), click (the pad pressed down). width/height 0: no touchpad. */
typedef struct { int contact, click; int x, y; int width, height; } pad_state;
void platform_touchpad(pad_state *out);

/* 32768 ticks a second, free running (wraps). wait_until never waits more than a second. */
#define TICK_HZ 32768u
uint32_t platform_ticks(void);
void platform_wait_until(uint32_t tick);
/* dec12-pace, fast forward (gpSP ff_wait_taken): wait until the LCD has taken the last picture shown (begun reading
 * the buffer last flipped to), at most two DS periods, so that a picture never replaces one never shown. The
 * calculator reads its LCD's place (LCD_CURRENT, read only); the PC models an LCD refreshing 60 times a second. */
void platform_flip_wait(void);
/* The same for a menu's or a message's pacing: without a running timer the calculator spins the asked time here
 * (review-fe2 N8), where platform_wait_until only moves the ticks (a game frame never waits for nothing). */
void platform_wait_ui(uint32_t tick);

/* Seconds since 1970 (UTC): the state pictures' times and the menus' "2 HOURS AGO". The calculator: time(), the
 * clock gpSP r19's menus use on the same calculators (platform_nspire_ui.c; nothing else of the hardware is read). The
 * PC: 2026-11-28 12:00 UTC plus the virtual time, so the tests repeat. */
uint32_t platform_time(void);

/* Where things are (no trailing slash): the folder with the games (the program's own folder on the calculator,
 * /documents/nds), the folder for saves and states (/documents/znds4nspire_files), the program file for selfstore
 * (NULL: no settings kept). */
const char *platform_games_dir(void);
const char *platform_files_dir(void);
const char *platform_program_path(void);
/* Rename that works where the target exists (the calculator's rename doesn't replace: PocketSNES DEVNOTES
 * "Saving"): the old file goes to NAME.rollback first. 0 on success. */
int platform_replace_file(const char *tmp, const char *name);
/* 1 once the program made a folder the OS lists (the files folder): the OS's file list is read again at exit. */
extern int platform_files_changed;
/* fe/polish1 item 4 (platform_common.c): the OS's file list is a copy the OS keeps; reading it again at exit
 * (refresh_osscr, review-fe-hw 9) takes many seconds with many files (a CX II: ~10 s), so only when it would
 * show a name that is gone: platform_remove / platform_rename note a .tns name going (the OS lists only those), and
 * platform_file_list_stale() at exit says why the list must be read again (a noted name still missing, a new
 * folder), or NULL. A battery save's replace leaves its name there; files only added wait for the OS's next read. */
void platform_file_gone(const char *path);
int platform_remove(const char *path);
int platform_rename(const char *from, const char *to);
const char *platform_file_list_stale(void);

/* A line for the PC test log (--log FILE); nothing on the calculator. */
void platform_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* For scripted PC runs: what the frontend shows ("list", "game", "menu") and the label of the selected row, so a
 * script can wait for a screen or select a row by name; the emulated frame number about to be presented (shots
 * of a given frame). Nothing on the calculator. */
void platform_note_screen(const char *name, const char *selected);
void platform_note_frame(uint32_t frame_no);
/* PC scripted runs: DS input from a headless-runner keys= script by emulated frame (tests that compare with the
 * headless runner). Returns 1 and fills keys/touch when a script is loaded. Always 0 on the calculator. */
int platform_script_ds_input(uint32_t frame_no, uint32_t *keys, int *touch, uint32_t *tx, uint32_t *ty);
/* PC: 1 once the window was closed or the script ended. */
int platform_quit_requested(void);
#endif
