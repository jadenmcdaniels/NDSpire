/* The menus (menu.h), after gpSP r19's gui.c (what the keys do) and nspire_ui_screens.c (what is drawn), 70e9ce2.
 * The look and the keys are r19.txt's; the DS's own: pictures 96x72, the games as their banner icons, the saves a
 * fixed RESUME + five slots, the settings this program has, the layouts' pictures, the keys of a DS. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "audio.h"
#include "config.h"
#include "dev_quiet.h"
#include "jitmode.h"
#include "keymap.h"
#include "layout.h"
#include "menu.h"
#include "platform.h"
#include "saves.h"
#include "srammode.h"   /* M7: ON-CHIP MEMORY (ABOUT's line; fe/trim: no tile) */
#include "clockmode.h"  /* clock1: CPU SPEED */
#include "../core/sram/sram.h"   /* sram_state for the log */
#include "thumbs.h"
#include "ui.h"
#include "uikit.h"
#include "usbdev.h"
#include "vfs.h"

#define X0 UK_MARGIN
#define X1 (SCREEN_W - UK_MARGIN)
#define LINE_Y(n) (UK_TOP + (n) * UK_LINE_H)
#define LINE_BASE(n) (LINE_Y(n) + UK_LINE_BASE)

static const menu_ctx *ctx;
static unsigned pick_frames;          /* UI frames since the picked thing changed (a long name runs after 1 s) */
static char status[96];               /* what just happened: the band, 3 s */
static int status_frames;

#define MS() (pick_frames * 50u / 3u)

static void set_status(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void set_status(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(status, sizeof status, fmt, ap);
    va_end(ap);
    status_frames = 180;
    platform_log("menu status: %s", status);
}

static int status_keep;   /* a note posted just before the menus opened (the drive's "kept on the calculator"): shown */
void menu_note(const char *text) { set_status("%s", text); status_keep = 1; }

/* one UI frame: the poll and an event; the status runs out */
static unsigned ui_frame_no;   /* the menus' frames, for the log */
static int frame(int *dirty)
{
    int ev = ui_event();
    pick_frames++;
    ui_frame_no++;
    if (status_frames && !--status_frames) { status[0] = 0; *dirty = 1; }
    return ev;
}

static const char *apply(int what) { return ctx && ctx->apply ? ctx->apply(what) : NULL; }

/* ---------------------------------------------------------------- the dialog, a message ---- */

int menu_ask(const char *question, const char *text, const char *no, const char *yes)
{
    int choice = 0, dirty = 1;
    for (;;) {
        if (dirty) {
            uk_fill(UK_BG);
            uk_wrap(X0, LINE_BASE(1), UK_LINE_H, X1 - X0, 2, question, &uk_font_bold, UK_TEXT);
            if (text) uk_wrap(X0, LINE_BASE(4), UK_LINE_H, X1 - X0, 4, text, &uk_font, UK_TEXT);
            const char *answers[2] = { no, yes };
            int x = X0;
            for (int k = 0; k < 2; k++) {
                int aw = uk_text_width(answers[k], &uk_font_bold);
                if (k == choice) uk_rect(x - 4, UK_FOOT_Y, aw + 7, SCREEN_H - UK_FOOT_Y, UK_TEXT);
                x = uk_text(x, UK_FOOT_BASE, answers[k], &uk_font_bold, k == choice ? UK_INK : UK_TEXT) + 16;
            }
            ui_present_full();
            dirty = 0;
        }
        platform_note_screen("dialog", choice ? yes : no);
        if (platform_quit_requested()) return 0;
        int ev = frame(&dirty);
        if (ev == UI_LEFT || ev == UI_RIGHT) { choice ^= 1; dirty = 1; }
        else if (ev == UI_OK) return choice;
        else if (ev == UI_BACK || ev == UI_MENU || ev == UI_HOME) return 0;
    }
}

/* A page that stays while the caller works (the drive's SAVING / LOADING SLOT n): drawn and presented once */
void menu_page(const char *a, const char *b)
{
    uk_fill(UK_BG);
    uk_path("NDSPIRE", NULL);
    int n = uk_wrap(X0, LINE_BASE(1), UK_LINE_H, X1 - X0, 2, a, &uk_font_bold, UK_TEXT);
    if (b) uk_wrap(X0, LINE_BASE(2 + n), UK_LINE_H, X1 - X0, 4, b, &uk_font, UK_TEXT);
    ui_present_full();
    platform_note_screen("page", a);
}

void menu_message(const char *a, const char *b, int frames)
{
    uk_fill(UK_BG);
    uk_path("NDSPIRE", NULL);
    int n = uk_wrap(X0, LINE_BASE(1), UK_LINE_H, X1 - X0, 3, a, &uk_font_bold, UK_TEXT);
    if (b) uk_wrap(X0, LINE_BASE(2 + n), UK_LINE_H, X1 - X0, 5, b, &uk_font, UK_TEXT);
    uk_status("ANY KEY GOES BACK");
    ui_present_full();
    platform_note_screen("message", a);
    platform_log("message: %s %s", a, b ? b : "");
    int dirty = 0;
    for (int i = 0; i < frames && !platform_quit_requested(); i++)
        if (frame(&dirty) != UI_NONE) break;
}

/* ---------------------------------------------------------------- the drive pulled out in a game ---- */

/* Branch fe/usbdrive (new: the donors keep a drive game whole in memory). The game waits here, inside the ROM read
 * that failed, until its file is found again on a drive or the player leaves. r19's look: a page (path NDSPIRE),
 * what happened in the bold weight, what to do under it, the drive's own status line in the band (its words:
 * "OPENING USB DRIVE...", "UNPLUG THE USB DRIVE AND PLUG IT IN AGAIN", ...), the keys at the band's right. Each UI
 * frame gives the OS its time (ui_event -> devices_menu_tick: the replugged drive is enumerated and opened there);
 * once a drive is ready with a new epoch, or on enter, reopen() is asked: 0 the same file (back to the game), -2
 * another file (said; plug in the right one). esc / menu / home: "LEAVE THE GAME?" (its answer 1: leave). Returns 1 to
 * go on, 0 to leave. */
int menu_drive_lost(int (*reopen)(void), const char *title)
{
    static const char *const keys[] = { "ESC", "LEAVE" };
    static const char *const keys_retry[] = { "ENTER", "TRY AGAIN", "ESC", "LEAVE" };
    int dirty = 1, other = 0, still_in = devices_drive_state() == DEV_DRIVE_READY;
    unsigned epoch = devices_drive_epoch();
    char line[96] = "";
    platform_log("drive lost: the game waits (%s)", title ? title : "");
    for (;;) {
        int st = devices_drive_state();
        const char *now = devices_drive_text();
        if (strcmp(now, line)) { snprintf(line, sizeof line, "%s", now); dirty = 1; }
        if (dirty) {
            uk_fill(UK_BG);
            uk_path("NDSPIRE", NULL);
            int nomem = st == DEV_DRIVE_NOMEM;
            const char *a = other ? "This is not the same game file" : nomem ? "Not enough memory for the USB drive"
                          : still_in ? "The USB drive could not be read" : "The USB drive is out";
            const char *b = other ? "Plug in the USB drive the game came from. The game waits here."
                          : nomem ? "Press enter to try again, or leave the game to free memory. The game waits here."
                          : still_in ? "Press enter to try again, or unplug the drive and plug it back in. The game waits here."
                                     : "Plug it back in to go on. The game waits here.";
            if (nomem) still_in = 1;   /* (enter is said and works: review-usbdrive 13) */
            int n = uk_wrap(X0, LINE_BASE(1), UK_LINE_H, X1 - X0, 2, a, &uk_font_bold, UK_TEXT);
            n += uk_wrap(X0, LINE_BASE(2 + n), UK_LINE_H, X1 - X0, 3, b, &uk_font, UK_TEXT);
            /* the drive's own line (what the player is to do now), then the game */
            if (!nomem) n += uk_wrap(X0, LINE_BASE(3 + n), UK_LINE_H, X1 - X0, 2, line, &uk_font, UK_TEXT);
            if (title && title[0]) uk_wrap(X0, LINE_BASE(4 + n), UK_LINE_H, X1 - X0, 2, title, &uk_font, UK_MUTED);
            uk_footer(still_in || other ? keys_retry : keys, still_in || other ? 2 : 1);
            ui_present_full();
            dirty = 0;
        }
        platform_note_screen("drive_lost", other ? "other" : still_in ? "unread" : "out");
        if (platform_quit_requested()) return 0;
        int ev = frame(&dirty);
        unsigned e = devices_drive_epoch();
        st = devices_drive_state();   /* (after the frame: its OS time may have attached and opened the drive) */
        /* review-usbdrive 13: enter on a drive that could not be opened for lack of memory tries again (a pull in the
         * middle of a transfer keeps that transfer's 64 KB for good: the next opening may come short) */
        if (ev == UI_OK && st == DEV_DRIVE_NOMEM) {
            devices_drive_open();
            st = devices_drive_state();
            e = devices_drive_epoch();
            dirty = 1;
        }
        int try_now = (st == DEV_DRIVE_READY && e != epoch) || (ev == UI_OK && (still_in || other || st == DEV_DRIVE_READY));
        if (e != epoch) { epoch = e; dirty = 1; }
        if (st != DEV_DRIVE_READY && st != DEV_DRIVE_NOMEM && still_in) { still_in = 0; dirty = 1; }
        if (try_now) {
            int r = reopen();
            platform_log("drive lost: the game's file looked for: %d", r);
            if (!r) return 1;
            other = r == -2;
            still_in = r == -1 && devices_drive_state() == DEV_DRIVE_READY;
            dirty = 1;
        }
        if (ev == UI_BACK || ev == UI_MENU || ev == UI_HOME) {
            int leave = menu_ask("Leave the game?", "The game's own save is kept on the calculator and written to the "
                                 "USB drive when it is back. Play since the game last saved is lost.", "Wait", "Leave");
            if (leave) return 0;
            dirty = 1;
        }
    }
}

/* ---------------------------------------------------------------- the keypad (KEYS, help) ---- */

/* The calculator's keypad drawn in type at the right (r19 kp_keys / kp_letters, nspire_ui_screens.c:1040-1181): a key
 * that does nothing is its own name in grey, a bound key says what it does in black, the picked line's key is the
 * block. Keys are platform.h's KEY_* constants. The touchpad in its middle is the DS's touchscreen. */
#define KP_W 168
#define KP_X (X1 - KP_W)
#define KP_Y UK_TOP
#define KL_W (KP_X - 12)

struct kp_key { uint8_t key, x, y, w, h; const char *cap; };
static const struct kp_key kp_keys[] = {
    { KEY_ESC, 0, 0, 24, 13, "esc" }, { KEY_SCRATCHPAD, 0, 15, 24, 13, "pad" }, { KEY_TAB, 0, 30, 24, 13, "tab" },
    { KEY_HOME, 144, 0, 24, 13, "on" }, { KEY_DOC, 144, 15, 24, 13, "doc" }, { KEY_MENU, 144, 30, 24, 13, "menu" },
    { KEY_CTRL, 0, 46, 24, 13, "ctrl" }, { KEY_SHIFT, 30, 46, 32, 13, "shift" }, { KEY_VAR, 106, 46, 32, 13, "var" },
    { KEY_DEL, 144, 46, 24, 13, "del" },
    { KEY_EQUALS, 0, 62, 11, 13, "=" }, { KEY_TRIG, 13, 62, 11, 13, NULL }, { KEY_CARET, 0, 77, 11, 13, "^" },
    { KEY_SQUARED, 13, 77, 11, 13, NULL }, { KEY_EXP, 0, 92, 11, 13, NULL }, { KEY_10X, 13, 92, 11, 13, NULL },
    { KEY_LPAREN, 0, 107, 11, 13, "(" }, { KEY_RPAREN, 13, 107, 11, 13, ")" },
    { KEY_FRAC, 144, 62, 11, 13, NULL }, { KEY_CAT, 157, 62, 11, 13, NULL }, { KEY_MUL, 144, 77, 11, 13, "*" },
    { KEY_DIV, 157, 77, 11, 13, "/" }, { KEY_PLUS, 144, 92, 11, 13, "+" }, { KEY_MINUS, 157, 92, 11, 13, "-" },
    { KEY_ENTER, 144, 107, 24, 13, "ent" },
    { KEY_7, 30, 62, 32, 13, "7" }, { KEY_8, 68, 62, 32, 13, "8" }, { KEY_9, 106, 62, 32, 13, "9" },
    { KEY_4, 30, 77, 32, 13, "4" }, { KEY_5, 68, 77, 32, 13, "5" }, { KEY_6, 106, 77, 32, 13, "6" },
    { KEY_1, 30, 92, 32, 13, "1" }, { KEY_2, 68, 92, 32, 13, "2" }, { KEY_3, 106, 92, 32, 13, "3" },
    { KEY_0, 30, 107, 32, 13, "0" }, { KEY_DOT, 68, 107, 32, 13, "." }, { KEY_NEG, 106, 107, 32, 13, "-" },
};
static const uint8_t kp_letters[4][9] = {
    { KEY_EE, KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_QUESTION },
    { KEY_PI, KEY_H, KEY_I, KEY_J, KEY_K, KEY_L, KEY_M, KEY_N, KEY_FLAG },
    { KEY_COMMA, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T, KEY_U, KEY_RETURN },
    { KEY_NONE, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z, KEY_SPACE, KEY_SPACE, KEY_NONE },
};
static const char *const kp_letter_caps[4][9] = {
    { "EE", "A", "B", "C", "D", "E", "F", "G", "?" },
    { NULL, "H", "I", "J", "K", "L", "M", "N", NULL },
    { ",", "O", "P", "Q", "R", "S", "T", "U", NULL },
    { NULL, "V", "W", "X", "Y", "Z", "space", NULL, NULL },
};

/* the lines of the KEYS page: the DS's buttons, then the program's keys */
struct key_row { int act; const char *name, *mark, *mark_short; };
static const struct key_row key_rows[] = {
    { ACT_UP, "Up", UK_ARROW_U, NULL }, { ACT_DOWN, "Down", UK_ARROW_D, NULL }, { ACT_LEFT, "Left", UK_ARROW_L, NULL },
    { ACT_RIGHT, "Right", UK_ARROW_R, NULL }, { ACT_A, "A", "A", NULL }, { ACT_B, "B", "B", NULL },
    { ACT_X, "X", "X", NULL }, { ACT_Y, "Y", "Y", NULL }, { ACT_L, "L", "L", NULL }, { ACT_R, "R", "R", NULL },
    { ACT_START, "Start", "START", "ST" }, { ACT_SELECT, "Select", "SEL", "SE" },
    { ACT_MENU, "Menu", "MENU", "MN" }, { ACT_SWAP, "Swap screens", "SWAP", "SW" },
    { ACT_LAYOUT, "Next layout", "LAYOUT", "LY" }, { ACT_FFWD, "Fast forward", "FF", NULL },
    { ACT_SAVE_STATE, "Save state", "SAVE", "SV" },
    { ACT_LOAD_STATE, "Load state", "LOAD", "LD" }, { ACT_SLOT_DOWN, "Slot -", "S-", NULL },
    { ACT_SLOT_UP, "Slot +", "S+", NULL }, { ACT_HUD, "FPS counter", "FPS", "FP" },
};
#define KEY_ROWS ((int) (sizeof key_rows / sizeof *key_rows))
#define KEY_BASIC 16   /* the help page marks the DS's buttons, the menu, swap, layout and fast forward */

enum { KS_NONE, KS_MARK, KS_LIT };

static void kp_draw_key(int x, int y, int w, int h, int state, const struct key_row *row, const char *cap)
{
    x += KP_X;
    y += KP_Y;
    if (state == KS_LIT) uk_rect(x, y, w, h, uk_accent);
    if (row && state != KS_NONE) {
        const char *m = row->mark;
        /* (r19 lets a mark run 2 px past its key; on the 11 px keys that runs into the next one: "S-S+") */
        if (uk_text_width(m, &uk_font_bold) > (w < 16 ? w : w + 2)) {
            m = row->mark_short ? row->mark_short : m;
            if (uk_text_width(m, &uk_font_bold) > w && cap) m = cap;
        }
        uk_text_center(x + w / 2 + (w & 1), y + 10, m, &uk_font_bold, state == KS_LIT ? uk_accent_ink : UK_TEXT);
    } else if (cap && uk_text_width(cap, &uk_font) <= w + 6)
        uk_text_center(x + w / 2 + (w & 1), y + 10, cap, &uk_font, UK_MUTED);
}

/* the row bound to key k (the picked one first): its state */
static int key_state(int k, int picked, int basic_only, const struct key_row **row)
{
    *row = NULL;
    if (!k) return KS_NONE;
    if (picked >= 0 && picked < KEY_ROWS) {
        const struct key_row *r = &key_rows[picked];
        if (keymap[r->act][0] == k || keymap[r->act][1] == k) { *row = r; return KS_LIT; }
    }
    for (int i = 0; i < (basic_only ? KEY_BASIC : KEY_ROWS); i++)
        if (keymap[key_rows[i].act][0] == k || keymap[key_rows[i].act][1] == k) { *row = &key_rows[i]; return KS_MARK; }
    return KS_NONE;
}

static void kp_draw(int picked, int basic_only)
{
    const struct key_row *row;
    /* the touchpad: the DS's touchscreen, never a key */
    uk_text_center(KP_X + 84, KP_Y + 18, "TOUCH", &uk_font_bold, UK_TEXT);
    uk_text_center(KP_X + 84, KP_Y + 33, "SCREEN", &uk_font_bold, UK_TEXT);
    for (size_t i = 0; i < sizeof kp_keys / sizeof *kp_keys; i++) {
        const struct kp_key *k = &kp_keys[i];
        int st = key_state(k->key, picked, basic_only, &row);
        kp_draw_key(k->x, k->y, k->w, k->h, st, row, k->cap);
    }
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 9; c++) {
            int k = kp_letters[r][c], w = 16;
            if (!k || (c == 7 && r == 3)) continue;
            if (c == 6 && r == 3) w = 35;
            int st = key_state(k, picked, basic_only, &row);
            kp_draw_key(c * 19, 123 + r * 14, w, 13, st, row, kp_letter_caps[r][c]);
        }
}

static void keys_text(int act, char *out, size_t n)
{
    const char *a = keymap[act][0] ? keymap_key_display(keymap[act][0]) : NULL;
    const char *b = keymap[act][1] ? keymap_key_display(keymap[act][1]) : NULL;
    if (a && b) snprintf(out, n, "%s / %s", a, b);
    else if (a || b) snprintf(out, n, "%s", a ? a : b);
    else snprintf(out, n, "No key");
}

/* a line of the list at y, w wide: the name, its keys at the right */
static void keys_line(const char *name, const char *keys, int y, int w, int picked, int none)
{
    char fit[64];
    uint16_t fg = UK_TEXT;
    if (picked) { uk_rect(4, y, w, UK_LINE_H, uk_accent); fg = uk_accent_ink; }
    int rw = uk_text_width(keys, &uk_font);
    uk_text(4 + w - 4 - rw, y + UK_LINE_BASE, keys, &uk_font, none && !picked ? UK_MUTED : fg);
    uk_text(X0, y + UK_LINE_BASE, uk_fit(name, &uk_font_bold, w - 8 - rw - 6, fit, sizeof fit), &uk_font_bold, fg);
}

/* ---------------------------------------------------------------- help ---- */

void menu_help(int first_run)
{
    static const char *const play[] = { "ENTER", "PLAY" };
    char k[64];
    int dirty = 1;
    platform_log("help page (first run %d)", first_run);
    for (;;) {
        if (dirty) {
            uk_fill(UK_BG);
            uk_path(first_run ? "HOW TO PLAY" : "SETTINGS/MORE/HOW TO PLAY", NULL);
            int y = UK_TOP;
#define NAME(a) (keymap[a][0] ? keymap_key_display(keymap[a][0]) : "-")
            snprintf(k, sizeof k, "%s %s %s %s", NAME(ACT_UP), NAME(ACT_LEFT), NAME(ACT_DOWN), NAME(ACT_RIGHT));
            keys_line("D-pad", k, y, KL_W, 0, 0); y += UK_LINE_H;
            snprintf(k, sizeof k, "%s %s", NAME(ACT_A), NAME(ACT_B));
            keys_line("A B", k, y, KL_W, 0, 0); y += UK_LINE_H;
            snprintf(k, sizeof k, "%s %s", NAME(ACT_X), NAME(ACT_Y));
            keys_line("X Y", k, y, KL_W, 0, 0); y += UK_LINE_H;
            snprintf(k, sizeof k, "%s %s", NAME(ACT_L), NAME(ACT_R));
            keys_line("L R", k, y, KL_W, 0, 0); y += UK_LINE_H;
            keys_line("Start", NAME(ACT_START), y, KL_W, 0, 0); y += UK_LINE_H;
            keys_line("Select", NAME(ACT_SELECT), y, KL_W, 0, 0); y += UK_LINE_H;
            keys_line("Touch", "touchpad", y, KL_W, 0, 0); y += UK_LINE_H;
            /* (dec12-pace: swap and layout on one line, for fast forward's below: the page has UK_LINES) */
            snprintf(k, sizeof k, "%s %s", NAME(ACT_SWAP), NAME(ACT_LAYOUT));
            keys_line("Swap, layout", k, y, KL_W, 0, 0); y += UK_LINE_H;
            keys_line("Fast forward", NAME(ACT_FFWD), y, KL_W, 0, 0); y += UK_LINE_H;
            keys_line("Menu", NAME(ACT_MENU), y, KL_W, 0, 0);
#undef NAME
            uk_set_accent(0);
            kp_draw(-1, 1);
            if (first_run) uk_footer(play, 1);
            else uk_status("SLIDE TO MOVE THE POINTER, CLICK TO TAP.");
            ui_present_full();
            dirty = 0;
        }
        platform_note_screen("help", NULL);
        if (platform_quit_requested()) return;
        int ev = frame(&dirty);
        if (ev == UI_OK || ev == UI_BACK || ev == UI_MENU || ev == UI_HOME) break;
    }
    if (!cfg.help_seen) cfg.help_seen = 1;
}

/* ---------------------------------------------------------------- KEYS ---- */

static void bind(int act, int slot, int key)
{
    int other_slot;
    int other = keymap_user(key, act, &other_slot);
    if (other >= 0) {
        char q[64], t[128], yes[48];
        const char *on = keymap_action_name(other), *me = keymap_action_name(act);
        snprintf(q, sizeof q, "%s is %s.", keymap_key_display(key), on);
        int keeps = keymap[other][other_slot ^ 1];
        if (keeps) snprintf(t, sizeof t, "Use it for %s? %s keeps %s.", me, on, keymap_key_display(keeps));
        else snprintf(t, sizeof t, "Use it for %s? %s will have no key.", me, on);
        snprintf(yes, sizeof yes, "Use for %s", me);
        platform_log("keys: %s clashes with %s", keymap_key_name(key), on);
        if (!menu_ask(q, t, "Keep", yes)) { set_status("%s STAYS ON %s.", keymap_key_display(key), on); return; }
        keymap[other][other_slot] = 0;
        if (!keymap[other][0] && keymap[other][1]) { keymap[other][0] = keymap[other][1]; keymap[other][1] = 0; }
    }
    if (keymap[act][slot ^ 1] == key) keymap[act][slot ^ 1] = 0;
    keymap[act][slot] = (uint8_t) key;
    if (!keymap[act][0] && keymap[act][1]) { keymap[act][0] = keymap[act][1]; keymap[act][1] = 0; }
    platform_log("keys: %s on %s", keymap_action_name(act), keymap_key_name(key));
    set_status("%s IS ON %s.", keymap_action_name(act), keymap_key_display(key));
    apply(APPLY_KEYS);
}

static void keys_page(void)
{
    status[0] = 0;   /* what just happened belongs to the screen it happened on */
    static const char *const pairs[] = { "ENTER", "SET", "TAB", "2ND KEY", "DEL", "CLEAR" };
    int picked = 0, first = 0, capturing = -1, dirty = 1;
    const int shown = UK_LINES;
    uk_set_accent(ctx && ctx->game_path ? ctx->accent : 0);
    for (;;) {
        if (picked < first) first = picked;
        if (picked >= first + shown) first = picked - shown + 1;
        if (dirty) {
            uk_fill(UK_BG);
            uk_path("SETTINGS/KEYS", NULL);
            for (int i = first; i <= KEY_ROWS && i < first + shown; i++) {
                int y = UK_TOP + (i - first) * UK_LINE_H;
                if (i == KEY_ROWS) {
                    uint16_t fg = UK_TEXT;
                    if (i == picked) { uk_rect(4, y, KL_W, UK_LINE_H, uk_accent); fg = uk_accent_ink; }
                    uk_text(X0, y + UK_LINE_BASE, "Reset keys", &uk_font_bold, fg);
                    continue;
                }
                char k[48];
                if (i == picked && capturing >= 0) snprintf(k, sizeof k, capturing ? "Press 2nd key" : "Press key");
                else keys_text(key_rows[i].act, k, sizeof k);
                keys_line(key_rows[i].name, k, y, KL_W, i == picked, !keymap[key_rows[i].act][0]);
            }
            uk_scrollbar(4 + KL_W + 2, UK_TOP, UK_TOP + shown * UK_LINE_H, first, shown, KEY_ROWS + 1);
            kp_draw(picked, 0);
            if (capturing >= 0) {
                char t[64];
                snprintf(t, sizeof t, "PRESS A KEY FOR %s%s", key_rows[picked].name, capturing ? " (ITS 2ND)" : "");
                uk_status(status[0] ? status : t);
            } else if (status[0]) uk_status(status);
            else uk_footer(pairs, picked < KEY_ROWS ? 3 : 0);
            ui_present_full();
            dirty = 0;
        }
        platform_note_screen(capturing >= 0 ? "keys_capture" : "keys", picked < KEY_ROWS ? key_rows[picked].name : "Reset keys");
        if (platform_quit_requested()) return;
        int ev = frame(&dirty);
        if (capturing >= 0) {
            if (platform_key_pressed(KEY_ESC)) { capturing = -1; status[0] = 0; dirty = 1; continue; }
            for (int k = 1; k < NUM_KEYS; k++)
                if (platform_key_pressed(k)) {
                    if (!keymap_bindable(k)) {
                        set_status(k >= KEY_UP && k <= KEY_LEFTUP ? "THE TOUCHPAD IS THE TOUCHSCREEN: PICK A KEY."
                                                                  : "THAT KEY CAN'T BE SET: PICK ANOTHER.");
                        dirty = 1;
                        break;
                    }
                    int slot = capturing;
                    capturing = -1;
                    status[0] = 0;
                    bind(key_rows[picked].act, slot, k);
                    dirty = 1;
                    break;
                }
            continue;
        }
        if (ev == UI_NONE) {
            if (picked < KEY_ROWS && platform_key_pressed(KEY_TAB)) { capturing = 1; status[0] = 0; dirty = 1; }
            else if (picked < KEY_ROWS && platform_key_pressed(KEY_DEL)) {
                memset(keymap[key_rows[picked].act], 0, KEY_SLOTS);
                set_status("%s HAS NO KEY.", key_rows[picked].name);
                apply(APPLY_KEYS);
                dirty = 1;
            }
            continue;
        }
        dirty = 1;
        if (ev == UI_UP) { picked = picked ? picked - 1 : KEY_ROWS; pick_frames = 0; }
        else if (ev == UI_DOWN) { picked = picked < KEY_ROWS ? picked + 1 : 0; pick_frames = 0; }
        else if (ev == UI_OK) {
            if (picked == KEY_ROWS) {
                keymap_defaults();
                set_status("THE KEYS ARE AS THEY CAME.");
                platform_log("keys: reset");
                apply(APPLY_KEYS);
            } else { capturing = 0; status[0] = 0; }
        } else if (ev == UI_BACK || ev == UI_MENU || ev == UI_HOME) return;
    }
}

/* ---------------------------------------------------------------- LAYOUT ---- */

static const char *const layout_names[LAYOUT_COUNT] = { "Single", "With inset", "Side by side", "Stacked" };
static const char *const layout_help[LAYOUT_COUNT] = {
    "ONE SCREEN AT ITS SIZE. TAB SHOWS THE OTHER.", "ONE SCREEN AT ITS SIZE, THE OTHER SMALL.",
    "BOTH SCREENS AT 5/8, SIDE BY SIDE.", "BOTH AT 5/8, ONE OVER THE OTHER, AS ON A DS." };

/* a layout's picture: the calculator's screen, 96x72 (3/10 of 320x240), the DS's top screen black, its bottom grey */
static void layout_picture(int x, int y, int layout)
{
    view_state v = { layout, cfg.swap, 0 };
    screen_place pl[2];
    layout_places(&v, pl);
    uk_rect(x, y, UK_PIC_W, UK_PIC_H, UK_BG);
    for (int i = 0; i < 2; i++)
        if (pl[i].kind) {
            const app_rect *r = &pl[i].r;
            int x0 = x + (r->x * 3 + 5) / 10, y0 = y + (r->y * 3 + 5) / 10;
            int x1 = x + ((r->x + r->w) * 3 + 5) / 10, y1 = y + ((r->y + r->h) * 3 + 5) / 10;
            uk_rect(x0, y0, x1 - x0, y1 - y0, i == 0 ? UK_TEXT : UK_RGB(0xA8, 0xA8, 0xA8));
            uk_text_center((x0 + x1) / 2, (y0 + y1) / 2 + 4, i == 0 ? "1" : "2", &uk_font_bold, i == 0 ? UK_INK : UK_TEXT);
        }
    uk_frame(x, y, UK_PIC_W, UK_PIC_H, UK_TEXT);
}

static void layout_page(void)
{
    status[0] = 0;   /* what just happened belongs to the screen it happened on */
    int picked = cfg.layout, dirty = 1;
    for (;;) {
        if (dirty) {
            uk_fill(UK_BG);
            uk_path("SETTINGS/LAYOUT", NULL);
            for (int i = 0; i < LAYOUT_COUNT; i++) {
                int x = UK_G_X(i % 3), y = UK_G_Y0 + (i / 3) * UK_G_RSTEP;
                layout_picture(x, y, i);
                uk_item_name(x, y, layout_names[i], i == picked, MS());
            }
            uk_status(layout_help[picked]);
            ui_present_full();
            dirty = 0;
        }
        platform_note_screen("layout", layout_names[picked]);
        if (platform_quit_requested()) return;
        int ev = frame(&dirty);
        if (ev == UI_NONE) continue;
        dirty = 1;
        int col = picked % 3, row = picked / 3;
        if (ev == UI_LEFT && col > 0) picked--;
        else if (ev == UI_RIGHT && col < 2 && picked + 1 < LAYOUT_COUNT) picked++;
        else if (ev == UI_DOWN) picked = row == 0 ? (picked + 3 < LAYOUT_COUNT ? picked + 3 : LAYOUT_COUNT - 1) : picked % 3;
        else if (ev == UI_UP && row > 0) picked -= 3;
        else if (ev == UI_OK) {
            cfg.layout = picked;
            apply(APPLY_VIEW);
            return;
        } else if (ev == UI_BACK || ev == UI_MENU || ev == UI_HOME) return;
        pick_frames = 0;
    }
}

/* ---------------------------------------------------------------- pages behind MORE ---- */

static void device_page(void)
{
    status[0] = 0;   /* what just happened belongs to the screen it happened on */
    int dirty = 1;
    for (;;) {
        if (dirty || 1) {   /* the counters move: drawn each frame while shown */
            uk_fill(UK_BG);
            uk_path("SETTINGS/MORE/SOUND DEVICE", NULL);
            char t[128], fit[128];
            uk_text(X0, LINE_BASE(0), uk_fit(devices_sound_text(), &uk_font_bold, X1 - X0, fit, sizeof fit), &uk_font_bold, UK_TEXT);
            audio_counts c;
            audio_get_counts(&c);
            snprintf(t, sizeof t, "%u HZ " UK_DOT " RING %u " UK_DOT " CORE %llu OUT %llu TAKEN %llu", (unsigned) devices_sound_rate(),
                     (unsigned) devices_sound_queued(), (unsigned long long) c.core_frames, (unsigned long long) c.out_frames,
                     (unsigned long long) c.taken_frames);
            uk_text(X0, LINE_BASE(1), uk_fit(t, &uk_font, X1 - X0, fit, sizeof fit), &uk_font, UK_TEXT);
            for (unsigned i = 0; i < 8; i++) {
                const char *l = devices_log_line(i);
                if (!l) break;
                uk_text(X0, LINE_BASE(2 + (int) i), uk_fit(l, &uk_font, X1 - X0, fit, sizeof fit), &uk_font, i ? UK_MUTED : UK_TEXT);
            }
            uk_status("THE DEVICE'S LOG, THE NEWEST LINE FIRST.");
            ui_present_full();
            dirty = 0;
        }
        platform_note_screen("device", NULL);
        if (platform_quit_requested()) return;
        if (frame(&dirty) != UI_NONE) return;
    }
}

static void about_page(void)
{
    status[0] = 0;   /* what just happened belongs to the screen it happened on */
    static const char *const lines[][2] = {
        { "NDSPIRE", "DS EMULATOR, TI-NSPIRE CX II" }, { "BY", "JADENMCDANIELS" },   /* (credits live in
        LICENSING.md; the owner, 2026-12-15) */
        { "FILES", "/DOCUMENTS/ZNDS4NSPIRE_FILES" },
    };
    /* then the fast CPU (jitmode.h): its state, and up to two lines of what is known about its last start: what did
     * not finish, the last error, the last game's arena use and flushes. They are meant to be read out as they are. */
    enum { CPU_LINE = sizeof lines / sizeof *lines };
    char st[48], d1[200], d2[200], fit[200];
    jit_about_lines(st, sizeof st, d1, d2, sizeof d1);
    platform_log("about: fast cpu %s | %s | %s", st, d1, d2);
    char so[48];
    sram_mode_about_line(so, sizeof so);   /* M7: ON-CHIP MEMORY's state (srammode.h) */
    platform_log("about: on-chip %s | %s", so, sram_state());
    char sc[48];
    clock_mode_about_line(sc, sizeof sc);   /* clock1: CPU SPEED's state (clockmode.h) */
    platform_log("about: cpu speed %s", sc);
    static const char *const pairs[] = { "ENTER", "HOW TO PLAY" };
    int dirty = 1;
    for (;;) {
        if (dirty) {
            uk_fill(UK_BG);
            uk_path("SETTINGS/MORE/ABOUT", NULL);
            for (size_t i = 0; i < sizeof lines / sizeof *lines; i++) {
                uk_text(X0, LINE_BASE((int) i), lines[i][0], &uk_font, UK_TEXT);
                uk_text(X0 + 80, LINE_BASE((int) i), lines[i][1], &uk_font, UK_TEXT);
            }
            uk_text(X0, LINE_BASE(CPU_LINE), "FAST CPU", &uk_font, UK_TEXT);
            uk_text(X0 + 80, LINE_BASE(CPU_LINE), st, &uk_font, UK_TEXT);
            if (d1[0] && !d2[0]) uk_wrap(X0, LINE_BASE(CPU_LINE + 1), UK_LINE_H, X1 - X0, 2, d1, &uk_font, UK_TEXT);
            else for (int k = 0; k < 2; k++)
                uk_text(X0, LINE_BASE(CPU_LINE + 1 + k), uk_fit(k ? d2 : d1, &uk_font, X1 - X0, fit, sizeof fit), &uk_font, UK_TEXT);
            uk_text(X0, LINE_BASE(CPU_LINE + 3), "ON-CHIP", &uk_font, UK_TEXT);   /* M7: ON-CHIP MEMORY */
            uk_text(X0 + 80, LINE_BASE(CPU_LINE + 3), uk_fit(so, &uk_font, X1 - X0 - 80, fit, sizeof fit), &uk_font, UK_TEXT);
            uk_text(X0, LINE_BASE(CPU_LINE + 4), "CPU SPEED", &uk_font, UK_TEXT);   /* clock1 */
            uk_text(X0 + 80, LINE_BASE(CPU_LINE + 4), uk_fit(sc, &uk_font, X1 - X0 - 80, fit, sizeof fit), &uk_font, UK_TEXT);
            uk_footer(pairs, 1);
            ui_present_full();
            dirty = 0;
        }
        platform_note_screen("about", NULL);
        if (platform_quit_requested()) return;
        int ev = frame(&dirty);
        if (ev == UI_OK) { menu_help(0); dirty = 1; }
        else if (ev == UI_BACK || ev == UI_MENU || ev == UI_HOME) return;
    }
}

/* (fe/trim, 2026-12-13: the on-chip memory and JIT settings were never turned off, so their switches are gone: the
 * On-chip memory tile is gone, On 2 at every start, srammode.c; ABOUT still says its state) */
enum { MO_PEEK, MO_DEVICE, MO_RESTART, MO_HELP, MO_ABOUT, MO_SPEED, MO_CLOCK, MO_COUNT };
static const char *const more_names[MO_COUNT] = { "Touch peek", "Sound device", "Restart game", "How to play", "About",
                                                  "Speed test",   /* fe/prof1: the logger's speed test (proflog.h) */
                                                  "CPU speed" };        /* clock1 (clockmode.h), gpSP's name */

/* returns MENU_RESET, MENU_SPEEDTEST, or -1 */
static int more_page(void)
{
    status[0] = 0;   /* what just happened belongs to the screen it happened on */
    int list[MO_COUNT], n = 0, picked = 0, dirty = 1;
    char clock_help[64];
    for (int i = 0; i < MO_COUNT; i++)
        if ((i != MO_RESTART && i != MO_SPEED) || (ctx && ctx->game_path)) list[n++] = i;
    for (;;) {
        uk_set_accent(ctx && ctx->game_path ? ctx->accent : 0);
        if (dirty) {
            uk_fill(UK_BG);
            uk_path("SETTINGS/MORE", NULL);
            int run = 0;
            for (int i = 0; i < n; i++) {
                const char *v = list[i] == MO_PEEK ? (cfg.touch_peek ? "On" : "Off") : list[i] == MO_CLOCK ? clock_mode_value() : "";
                run |= uk_tile(uk_tile_x(3, i % 3), UK_TOP + (i / 3) * UK_TILE_PITCH, uk_tile_w(3), more_names[list[i]], v,
                               i == picked, 0, MS());
            }
            (void) run;
            const char *help = list[picked] == MO_PEEK ? "IN SINGLE, A TOUCH SHOWS THE BOTTOM SCREEN." :
                               list[picked] == MO_DEVICE ? devices_sound_text() :
                               list[picked] == MO_RESTART ? "THE GAME STARTS OVER. ITS OWN SAVE STAYS." :
                               list[picked] == MO_SPEED ? (clock_mode_cable() ? "USB CABLE: 288 MHZ. UNPLUG IT FIRST."
                                                                              : "3 x 600 FRAMES FLAT OUT; TIMES TO THE LOG.") :
                               list[picked] == MO_CLOCK ? (clock_mode_help_line(clock_help, sizeof clock_help), clock_help) : "";
            uk_status(status[0] ? status : help);
            ui_present_full();
            dirty = 0;
        }
        platform_note_screen("more", more_names[list[picked]]);
        if (platform_quit_requested()) return -1;
        int ev = frame(&dirty);
        if (ev == UI_NONE) continue;
        dirty = 1;
        if (ev == UI_LEFT) picked = (picked + n - 1) % n;
        else if (ev == UI_RIGHT) picked = (picked + 1) % n;
        else if (ev == UI_DOWN) picked = picked + 3 < n ? picked + 3 : picked % 3;
        else if (ev == UI_UP) picked = picked >= 3 ? picked - 3 : picked;
        else if (ev == UI_OK) {
            switch (list[picked]) {
            case MO_PEEK: cfg.touch_peek ^= 1; break;
            case MO_DEVICE: device_page(); status[0] = 0; break;
            case MO_RESTART:
                if (menu_ask("Restart the game?", "It starts over from its title. Its in-game save stays as it is; "
                             "save a state first to keep where you are.", "No", "Restart")) return MENU_RESET;
                break;
            case MO_HELP: menu_help(0); break;
            case MO_ABOUT: about_page(); status[0] = 0; break;
            case MO_SPEED: return MENU_SPEEDTEST;
            case MO_CLOCK: set_status("%s", clock_mode_switch()); break;
            }
        } else if (ev == UI_BACK || ev == UI_MENU || ev == UI_HOME) return -1;
        pick_frames = 0;
    }
}

/* ---------------------------------------------------------------- SETTINGS ---- */

/* (fe/trim: the Fast CPU tile is gone, the fast CPU on at every start, jitmode.c; ABOUT still says its state) */
enum { T_LAYOUT, T_SWAP, T_SKIP, T_SOUND, T_VOLUME, T_HUD, T_TOUCH, T_KEYS, T_MORE, T_COUNT };
static const char *const tile_names[T_COUNT] = { "Layout", "Swap", "Frame skip", "Sound", "Volume", "FPS counter",
                                                 "Touch", "Keys", "More" };

static void tile_value(int t, char *v, size_t n)
{
    v[0] = 0;
    switch (t) {
    case T_LAYOUT: snprintf(v, n, "%s", layout_names[cfg.layout]); break;
    case T_SWAP: snprintf(v, n, cfg.swap ? "Bottom first" : "Top first"); break;
    case T_SKIP:
        if (!cfg.frameskip) snprintf(v, n, "Auto");
        else if (cfg.frameskip == 1) snprintf(v, n, "Off");
        else snprintf(v, n, "1 of %d", cfg.frameskip);
        break;
    case T_SOUND: snprintf(v, n, cfg.sound == 2 ? "Auto" : cfg.sound ? "On" : "Off"); break;
    case T_VOLUME: snprintf(v, n, "%d/20", cfg.volume); break;
    case T_HUD: snprintf(v, n, cfg.hud ? "On" : "Off"); break;
    case T_TOUCH: snprintf(v, n, cfg.touch_mode ? "Tap" : "Precise"); break;
    }
}

static void tile_help(int t, char *h, size_t n)
{
    h[0] = 0;
    switch (t) {
    case T_LAYOUT: snprintf(h, n, "= CHANGES IT IN A GAME."); break;
    case T_SWAP: snprintf(h, n, "WHICH SCREEN COMES FIRST. TAB IN A GAME."); break;
    case T_SKIP:
        /* dec12-pace: gpSP's rule (pacer.h) */
        if (!cfg.frameskip) snprintf(h, n, "ALL ON TIME; AT LEAST 1 OF %d WHEN LATE.", cfg.skip_max + 1);
        else if (cfg.frameskip == 1) snprintf(h, n, "EVERY FRAME IS DRAWN, AT ANY SPEED.");
        else snprintf(h, n, "1 FRAME OF EVERY %d IS DRAWN.", cfg.frameskip);
        break;
    case T_SOUND: case T_VOLUME: snprintf(h, n, "%s", devices_sound_text()); break;
    case T_HUD: snprintf(h, n, "SPEED IN THE MARGIN: FPS, %%, FRAMES DRAWN."); break;
    case T_TOUCH: snprintf(h, n, cfg.touch_mode ? "TOUCH THE PAD TO TAP THE SCREEN." : "SLIDE TO MOVE THE POINTER, CLICK TO TAP."); break;
    }
}

/* ---------------------------------------------------------------- the top row and its bodies ---- */

enum { WD_SETTINGS, WD_SAVES, WD_GAMES, WD_QUIT };
static const char *const word_names[4] = { "SETTINGS", "SAVES", "GAMES", "QUIT" };

typedef struct {
    game_entry *games;
    int count;
    const char *dir;                          /* the games' folder (menu_ctx.list_dir; "" the calculator's) */
    int on_drive;                             /* it is a folder on the drive */
    unsigned drive_epoch;                     /* the drive's epoch at the menus' start (MENU_REFRESH) */
    char drive_text[96];                      /* the USB DRIVE item's status line as last drawn */
    int words[4], nwords, word, nav;          /* the top row; nav: the arrows are on it */
    int gp, gfirst;                           /* GAMES: the picked game, the first shown (a row's first) */
    int sp;                                   /* SAVES: 0 RESUME, 1..5 the slots */
    int tp, editing, edit_before;             /* SETTINGS */
    struct { int exists; const uint16_t *pic; uint32_t time, size; } slots[STATE_SLOTS + 1];
} menu_state;

static menu_state m;

static int has_game(void) { return ctx && ctx->game_path; }
static int word_of(int w) { for (int i = 0; i < m.nwords; i++) if (m.words[i] == w) return i; return 0; }

static void load_slots(void)
{
    for (int s = 1; s <= STATE_SLOTS; s++)
        m.slots[s].exists = has_game() ? thumbs_slot(s, &m.slots[s].pic, &m.slots[s].time, &m.slots[s].size) : 0;
}

static void size_text(uint32_t size, char *out, size_t n)
{
    if (size >= 1024 * 1024) snprintf(out, n, "%u.%u MB", (unsigned) (size >> 20), (unsigned) ((size & 0xFFFFF) * 10 >> 20));
    else snprintf(out, n, "%u KB", (unsigned) ((size + 1023) >> 10));
}

/* review-ui U4: the band's facts for the picked game ("2 SAVES . MON", "IN-GAME SAVE . OCT 3", "NOT PLAYED") as gpSP
 * r19 reads them (gui.c:355-371): only once the pick has rested a sixth of a second (10 UI frames; a held arrow
 * reads nothing), ONE file a frame (the picture file's heads, then each slot's state, then the in-game save),
 * cached in the game's entry. They also wait while the USB tree is busy (dev_quiet_why): gpSP's quiet rule
 * covers writes only (nspire_usbquiet.h:14-26), this is the cautious side of it. */
/* an entry's file with the list's folder */
static void game_path_of(const game_entry *g, char *out, size_t n)
{
    const char *d = m.dir && m.dir[0] ? m.dir : platform_games_dir();
    size_t l = strlen(d);
    snprintf(out, n, "%s%s%s", d, l && d[l - 1] == '/' ? "" : "/", g->file);
}

static struct { int game, step, n, heads_ok; uint32_t newest; uint32_t heads[STATE_SLOTS][4]; } look = { -1, 0, 0, 0, 0, { { 0 } } };

static int facts_step(void)
{
    if (m.words[m.word] != WD_GAMES || !m.count) return 0;
    game_entry *g = &m.games[m.gp];
    if (g->kind != GE_GAME || g->banner_due || g->facts_ok || pick_frames < 10 || dev_quiet_why()) return 0;
    if (look.game != m.gp) { look.game = m.gp; look.step = 0; look.n = 0; look.newest = 0; }
    char path[600], when[24];
    game_path_of(g, path, sizeof path);
    platform_log("facts: op at frame %u for %s", ui_frame_no, g->title);
    if (look.step == 0) look.heads_ok = thumbs_heads(path, look.heads);
    else if (look.step <= STATE_SLOTS) {
        uint32_t t;
        if (thumbs_slot_time(path, look.step, look.heads_ok ? look.heads[look.step - 1] : NULL, &t)) {
            look.n++;
            if (t > look.newest) look.newest = t;
        }
    } else {
        if (look.n) {
            uk_when(look.newest, platform_time(), 1, when, sizeof when);
            snprintf(g->facts, sizeof g->facts, "%d SAVE%s%s%s", look.n, look.n == 1 ? "" : "S", when[0] ? " " UK_DOT " " : "", when);
        } else {
            char sav[512];
            struct vfs_entry st;
            saves_battery_path(path, sav, sizeof sav);
            if (!vfs_stat(sav, &st)) {   /* (a game on the drive: its save on the drive, vfs.h) */
                uk_when(st.mtime, platform_time(), 1, when, sizeof when);
                snprintf(g->facts, sizeof g->facts, "IN-GAME SAVE%s%s", when[0] ? " " UK_DOT " " : "", when);
            } else snprintf(g->facts, sizeof g->facts, "NOT PLAYED");
        }
        g->facts_ok = 1;
        look.game = -1;
        return 1;
    }
    look.step++;
    return 0;
}

/* ---- drawing ---- */

static int draw_games(void)
{
    int run = 0;
    uk_set_accent(m.count ? m.games[m.gp].accent : 0);
    for (int r = 0; r < UK_GRID_ITEMS && m.gfirst + r < m.count; r++) {
        const game_entry *g = &m.games[m.gfirst + r];
        int here = m.gfirst + r == m.gp, x = UK_G_X(r % 3), y = UK_G_Y0 + (r / 3) * UK_G_RSTEP;
        /* r19 (nspire_ui_screens.c grid_cell): a folder, USB DRIVE and BACK are their names alone, no picture */
        if (g->kind == GE_GAME) {
            if (g->has_icon) uk_icon_2x(x + (UK_PIC_W - 64) / 2, y + (UK_PIC_H - 64) / 2, g->icon, !here);
            else {
                char s[2] = { g->title[0], 0 };
                uk_text_center(x + UK_PIC_W / 2, y + UK_PIC_H / 2 + 4, s, &uk_font_bold, UK_TEXT);
            }
        }
        run |= uk_item_name(x, y, g->title, here && !m.nav, MS());
    }
    uk_scrollbar(SCREEN_W - 2, UK_G_Y0, UK_G_Y0 + UK_G_RSTEP + UK_G_BLOCK + UK_LINE_H, m.gfirst / 3, 2, (m.count + 2) / 3);
    int games_n = 0;
    for (int i = 0; i < m.count; i++) games_n += m.games[i].kind == GE_GAME || m.games[i].kind == GE_FOLDER;
    if (m.on_drive && !games_n) {
        /* r19's drive page: v.empty = the drive ready ? "No GBA games or folders here" : nspire_drive_summary() */
        int ready = devices_drive_state() == DEV_DRIVE_READY;
        uk_wrap_center(SCREEN_W / 2, LINE_BASE(6), UK_LINE_H, X1 - X0, 3,   /* (the second row's place: BACK is in the first) */
                       ready ? "No DS games or folders here" : devices_drive_text(), &uk_font_bold, UK_TEXT);
    } else if (!m.count) {
        uk_text_center(SCREEN_W / 2, LINE_BASE(4), "No games here", &uk_font_bold, UK_TEXT);
        uk_text_center(SCREEN_W / 2, LINE_BASE(5), "Put Game.nds.tns in the folder of ndspire", &uk_font, UK_TEXT);
    }
    if (status[0]) uk_status(status);
    else if (m.count) {
        /* r19.txt section 2: a folder "FOLDER", the way up "UP FROM <path>"; the USB DRIVE item: the drive's line */
        const game_entry *g = &m.games[m.gp];
        char t[128];
        if (g->kind == GE_FOLDER) uk_band("Folder", NULL, 0);
        else if (g->kind == GE_BACK) { snprintf(t, sizeof t, "Up from %s", m.dir); uk_band(t, NULL, 0); }
        else if (g->kind == GE_DRIVE) {
            if (strcmp(m.drive_text, devices_drive_band())) platform_log("menu drive line: %s", devices_drive_band());
            snprintf(m.drive_text, sizeof m.drive_text, "%s", devices_drive_band());
            uk_status(m.drive_text);
        } else uk_band(g->facts_ok ? g->facts : "", NULL, 0);
    } else uk_band("", NULL, 0);
    return run;
}

static int draw_saves(void)
{
    int run = 0;
    static const char *const keys_full[] = { "ENTER", "LOAD", "S", "SAVE" };
    char band[64] = "", name[16];
    uk_set_accent(ctx->accent);
    for (int i = 0; i <= STATE_SLOTS; i++) {
        int here = i == m.sp, x = UK_G_X(i % 3), y = UK_G_Y0 + (i / 3) * UK_G_RSTEP;
        if (i == 0) {
            if (ctx->resume_pic) uk_picture(x, y, ctx->resume_pic, THUMB_W, THUMB_H, THUMB_W, !here);
            run |= uk_item_name(x, y, "Resume", here && !m.nav, MS());
            continue;
        }
        if (m.slots[i].pic) uk_picture(x, y, m.slots[i].pic, THUMB_W, THUMB_H, THUMB_W, !here);
        else if (!m.slots[i].exists) uk_text_center(x + UK_PIC_W / 2, y + UK_PIC_H / 2 + 4, "+", &uk_font_bold, UK_TEXT);
        else uk_frame(x, y, UK_PIC_W, UK_PIC_H, UK_MUTED);   /* a state without a picture (another build's) */
        snprintf(name, sizeof name, "Slot %d", i);
        run |= uk_item_name(x, y, name, here && !m.nav, MS());
    }
    if (status[0]) { uk_status(status); return run; }
    if (m.nav) { uk_band("", NULL, 0); return run; }
    if (m.sp == 0) { uk_band(ctx->game_title, NULL, 0); return run; }
    if (!m.slots[m.sp].exists) { uk_band("EMPTY. ENTER SAVES HERE.", NULL, 0); return run; }
    char when[24], sz[16];
    uk_when(m.slots[m.sp].time, platform_time(), 0, when, sizeof when);
    size_text(m.slots[m.sp].size, sz, sizeof sz);
    snprintf(band, sizeof band, "%s%s%s", when, when[0] ? " " UK_DOT " " : "", sz);
    uk_band(band, keys_full, 2);
    return run;
}

static int draw_settings(void)
{
    int run = 0;
    char v[32], h[96];
    uk_set_accent(has_game() ? ctx->accent : 0);
    for (int i = 0; i < T_COUNT; i++) {
        tile_value(i, v, sizeof v);
        run |= uk_tile(uk_tile_x(3, i % 3), UK_TOP + (i / 3) * UK_TILE_PITCH, uk_tile_w(3), tile_names[i], v,
                       i == m.tp && !m.nav, i == m.tp && m.editing, MS());
    }
    if (status[0]) uk_status(status);
    else if (!m.nav) { tile_help(m.tp, h, sizeof h); uk_status(h); }
    else uk_band("", NULL, 0);
    return run;
}

static int draw_main(void)
{
    const char *names[4];
    for (int i = 0; i < m.nwords; i++) names[i] = word_names[m.words[i]];
    uk_fill(UK_BG);
    int run = 0;
    switch (m.words[m.word]) {
    case WD_GAMES: run = draw_games(); break;
    case WD_SAVES: run = draw_saves(); break;
    case WD_SETTINGS: run = draw_settings(); break;
    case WD_QUIT:
        uk_text_center(SCREEN_W / 2, LINE_BASE(5), has_game() ? "THE IN-GAME SAVE IS WRITTEN FIRST." : "BACK TO THE CALCULATOR.",
                       &uk_font, UK_TEXT);
        if (status[0]) uk_status(status);
        break;
    }
    uk_nav(names, m.nwords, m.word, m.nav);
    ui_present_full();
    return run;
}

static void note_main(void)
{
    char sel[128];
    const char *screen = "main";
    if (m.nav) snprintf(sel, sizeof sel, "%s", word_names[m.words[m.word]]);
    else switch (m.words[m.word]) {
    case WD_GAMES: screen = "games"; snprintf(sel, sizeof sel, "%s", m.count ? m.games[m.gp].title : ""); break;
    case WD_SAVES: screen = "saves"; if (m.sp) snprintf(sel, sizeof sel, "Slot %d", m.sp); else snprintf(sel, sizeof sel, "Resume"); break;
    case WD_SETTINGS: screen = m.editing ? "settings_edit" : "settings"; snprintf(sel, sizeof sel, "%s", tile_names[m.tp]); break;
    default: sel[0] = 0;
    }
    platform_note_screen(screen, sel);
}

/* ---- the bodies' keys: each returns a MENU_* or -1 (stay) ---- */

static void games_scroll(void)
{
    int row = m.gp / 3, first = m.gfirst / 3;
    if (row < first) first = row;
    if (row > first + 1) first = row - 1;
    m.gfirst = first * 3;
}

static int games_key(int ev, int *pick)
{
    int col = m.gp % 3, row = m.gp / 3, rows = (m.count + 2) / 3;
    switch (ev) {
    case UI_LEFT: if (col > 0) m.gp--; break;
    case UI_RIGHT: if (col < 2 && m.gp + 1 < m.count) m.gp++; break;
    case UI_DOWN:
        if (row + 1 < rows) m.gp = m.gp + 3 < m.count ? m.gp + 3 : m.count - 1;
        else m.gp = col < m.count ? col : 0;   /* round to the first row */
        break;
    case UI_UP: if (row == 0) m.nav = 1; else m.gp -= 3; break;
    case UI_OK:
        if (!m.count) break;
        if (m.games[m.gp].kind != GE_GAME) { *pick = m.gp; return MENU_FOLDER; }
        if (has_game() && m.gp == ctx->game_index) return MENU_RESUME;
        *pick = m.gp;
        return MENU_PLAY;
    }
    games_scroll();
    return -1;
}

static int save_to(int slot)
{
    int r = ctx->save_state(slot);
    if (r) {
        /* (a game on the drive: why, in the band's few words) */
        int why = saves_state_reason();
        if (why == VFS_DRIVE_GONE) set_status("NO USB DRIVE: SLOT %d NOT SAVED.", slot);
        else if (why == VFS_DRIVE_UNCERTAIN) set_status("SAVE INTERRUPTED. CHECK SLOT %d.", slot);
        else if (why == VFS_DRIVE_FULL) set_status("USB DRIVE FULL: SLOT %d AS IT WAS.", slot);
        else if (why == VFS_DRIVE_PROTECTED) set_status("USB DRIVE READ-ONLY: SLOT %d AS IT WAS.", slot);
        else set_status("SAVE FAILED. SLOT %d IS AS IT WAS.", slot);
        load_slots();
        return -1;
    }
    cfg.slot = slot;
    return MENU_RESUME;
}

static int saves_key(int ev)
{
    int col = m.sp % 3, row = m.sp / 3;
    switch (ev) {
    case UI_LEFT: if (col > 0) m.sp--; break;
    case UI_RIGHT: if (col < 2) m.sp++; break;
    case UI_DOWN: if (row == 0) m.sp += 3; break;
    case UI_UP: if (row == 0) m.nav = 1; else m.sp -= 3; break;
    case UI_OK:
        if (m.sp == 0) return MENU_RESUME;
        if (!m.slots[m.sp].exists) return save_to(m.sp);
        if (ctx->load_state(m.sp)) { set_status("SLOT %d DID NOT LOAD.", m.sp); return -1; }
        cfg.slot = m.sp;
        return MENU_RESUME;
    }
    return -1;
}

/* S on a slot: save there (over a state: after a question) */
static int saves_s(void)
{
    if (m.sp == 0) return -1;
    if (m.slots[m.sp].exists) {
        char q[32];
        snprintf(q, sizeof q, "Replace slot %d?", m.sp);
        if (!menu_ask(q, "The save in it is lost. You can't undo this.", "No, keep it", "Replace")) return -1;
    }
    return save_to(m.sp);
}

static void settings_change(int t)
{
    switch (t) {
    case T_SWAP: cfg.swap ^= 1; apply(APPLY_VIEW); break;
    case T_SOUND: {
        cfg.sound = (cfg.sound + 1) % 3;   /* Off -> On -> Auto */
        const char *s = apply(APPLY_SOUND);
        if (s) set_status("%s", s);
        break;
    }
    case T_HUD: cfg.hud ^= 1; break;
    case T_TOUCH: cfg.touch_mode ^= 1; break;
    }
}

static int settings_key(int ev)
{
    if (m.editing) {
        int *v = m.tp == T_VOLUME ? &cfg.volume : &cfg.frameskip;
        int hi = m.tp == T_VOLUME ? 20 : 10;
        if (ev == UI_LEFT && *v > 0) (*v)--;
        else if (ev == UI_RIGHT && *v < hi) (*v)++;
        else if (ev == UI_OK) m.editing = 0;
        else if (ev == UI_BACK || ev == UI_MENU || ev == UI_HOME) { *v = m.edit_before; m.editing = 0; }
        else return -1;
        apply(m.tp == T_VOLUME ? APPLY_VOLUME : APPLY_SKIP);
        return -1;
    }
    int row = m.tp / 3, rows = (T_COUNT + 2) / 3;
    switch (ev) {
    case UI_LEFT: m.tp = (m.tp + T_COUNT - 1) % T_COUNT; break;
    case UI_RIGHT: m.tp = (m.tp + 1) % T_COUNT; break;
    case UI_DOWN: m.tp = row + 1 < rows && m.tp + 3 < T_COUNT ? m.tp + 3 : m.tp % 3; break;
    case UI_UP: if (row == 0) m.nav = 1; else m.tp -= 3; break;
    case UI_OK:
        switch (m.tp) {
        case T_LAYOUT: layout_page(); status[0] = 0; break;
        case T_KEYS: keys_page(); status[0] = 0; break;
        case T_MORE: { int r = more_page(); status[0] = 0; if (r >= 0) return r; break; }
        case T_SKIP: m.editing = 1; m.edit_before = cfg.frameskip; break;
        case T_VOLUME: m.editing = 1; m.edit_before = cfg.volume; break;
        default: settings_change(m.tp);
        }
        break;
    }
    return -1;
}

int menu_main(game_entry *games, int count, const menu_ctx *c, int *pick)
{
    ctx = c;
    memset(&m, 0, sizeof m);
    m.games = games;
    m.count = count;
    m.dir = c && c->list_dir ? c->list_dir : "";
    m.on_drive = vfs_on_drive(m.dir);
    /* (the drive's epoch when the list was read: a change since, during a game too, reads it again at once) */
    m.drive_epoch = c && c->list_epoch ? c->list_epoch - 1 : devices_drive_epoch();
    m.drive_text[0] = 0;
    /* the running game's (or the last one's) facts changed with its saves */
    if (*pick >= 0 && *pick < count) games[*pick].facts_ok = 0;
    if (c && c->game_index >= 0 && c->game_index < count) games[c->game_index].facts_ok = 0;
    look.game = -1;
    m.words[m.nwords++] = WD_SETTINGS;
    if (has_game()) m.words[m.nwords++] = WD_SAVES;
    m.words[m.nwords++] = WD_GAMES;
    m.words[m.nwords++] = WD_QUIT;
    m.word = word_of(has_game() && !(c && c->open_games) ? WD_SAVES : WD_GAMES);
    m.gp = *pick >= 0 && *pick < count ? *pick : 0;
    games_scroll();
    load_slots();
    if (!status_keep) { status[0] = 0; status_frames = 0; }
    status_keep = 0;
    pick_frames = 0;
    int dirty = 1, run = 0;
    platform_log("menu: %s", has_game() ? "paused game" : "no game");
    for (;;) {
        if (dirty || run) { run = draw_main(); dirty = 0; }
        note_main();
        if (platform_quit_requested()) return MENU_QUIT;
        int ev = frame(&dirty), r = -1;
        if (facts_step()) dirty = 1;
        int w = m.words[m.word];
        /* the drive (branch fe/usbdrive): drive game banners batched within an 8 ms UI budget once the pick rested
         * (gpSP's deferred reads); its folder read again when the drive came, went or was opened (its epoch); the
         * USB DRIVE item's line drawn again when it changed */
        if (w == WD_GAMES && pick_frames >= 10 && m.on_drive && !dev_quiet_why()) {
            uint32_t t0 = platform_ticks(), budget = TICK_HZ / 125u;
            for (int steps = 0; steps < 8 && gamelist_banner_step(m.dir, m.games, m.count, m.gfirst, UK_GRID_ITEMS); steps++) {
                dirty = 1;
                if (platform_ticks() - t0 >= budget) break;
            }
        }
        if (w == WD_GAMES && (m.on_drive || (m.count && m.games[m.count - 1].kind == GE_DRIVE)) &&
            devices_drive_epoch() != m.drive_epoch) {
            platform_log("menu: the drive's epoch changed: the list again");
            *pick = m.gp;
            return MENU_REFRESH;
        }
        if (w == WD_GAMES && !m.nav && m.count && m.games[m.gp].kind == GE_DRIVE && strcmp(m.drive_text, devices_drive_band()))
            dirty = 1;
        if (ev == UI_NONE) {
            if (!m.nav && w == WD_SAVES && platform_key_pressed(KEY_S)) { r = saves_s(); dirty = 1; }
            if (r >= 0) return r;
            continue;
        }
        dirty = 1;
        int before = m.nav * 1000 + m.word * 100 + m.gp + m.sp * 7 + m.tp * 13;
        if (m.nav) {
            if (ev == UI_LEFT) m.word = (m.word + m.nwords - 1) % m.nwords;
            else if (ev == UI_RIGHT) m.word = (m.word + 1) % m.nwords;
            else if (ev == UI_DOWN || ev == UI_OK) {
                if (w == WD_QUIT) { if (ev == UI_OK) return MENU_QUIT; }
                else if (w != WD_GAMES || m.count) m.nav = 0;
            } else if (ev == UI_HOME && !has_game()) return MENU_QUIT;
            else if (ev == UI_BACK || ev == UI_MENU || ev == UI_HOME) {
                if (has_game()) return MENU_RESUME;
                m.word = word_of(WD_QUIT);
            }
        } else if (ev == UI_HOME && !has_game()) return MENU_QUIT;
        else if ((ev == UI_BACK || ev == UI_MENU || ev == UI_HOME) && !(w == WD_SETTINGS && m.editing)) {
            if (w == WD_SAVES) return MENU_RESUME;
            m.nav = 1;
        } else if (w == WD_GAMES) r = games_key(ev, pick);
        else if (w == WD_SAVES) r = saves_key(ev);
        else if (w == WD_SETTINGS) r = settings_key(ev);
        if (r >= 0) return r;
        if (m.nav * 1000 + m.word * 100 + m.gp + m.sp * 7 + m.tp * 13 != before) pick_frames = 0;
    }
}
