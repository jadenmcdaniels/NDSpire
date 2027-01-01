/* The key map: DS buttons and frontend hotkeys on calculator keys, as data (two keys per action). Defaults per
 * DESIGN.md 2.5 (gpSP nspire_keys.c:99-105) with X on cat and Y on frac (chosen 2026-11-28; keymap.c).
 * The KEYS screen (menu.c) edits the table. */
#ifndef APP_KEYMAP_H
#define APP_KEYMAP_H
#include <stdint.h>

enum {
    /* DS buttons, in NDS_KEY_* bit order */
    ACT_A, ACT_B, ACT_SELECT, ACT_START, ACT_RIGHT, ACT_LEFT, ACT_UP, ACT_DOWN, ACT_R, ACT_L, ACT_X, ACT_Y,
    ACT_DS_COUNT,
    /* hotkeys */
    ACT_MENU = ACT_DS_COUNT, ACT_SWAP, ACT_LAYOUT, ACT_SAVE_STATE, ACT_LOAD_STATE, ACT_SLOT_DOWN, ACT_SLOT_UP,
    ACT_HUD,
    ACT_FFWD,   /* dec12-pace: fast forward (a toggle, gpSP's; appended: the stored "key.N" lines keep their N) */
    ACT_COUNT
};
#define KEY_SLOTS 2

extern uint8_t keymap[ACT_COUNT][KEY_SLOTS];
void keymap_defaults(void);
const char *keymap_action_name(int act);
const char *keymap_key_name(int key);    /* settings name; NULL for a key without a name */
const char *keymap_key_display(int key); /* display label ("," for KEY_COMMA, else keymap_key_name) */
int keymap_key_by_name(const char *name); /* 0 when unknown; the names of older builds' settings are known too */
/* The keys of a settings line, "name" or "name,name", an older build's too (its comma key is a bare ","). Unknown names are
 * left out. */
void keymap_parse_keys(const char *text, uint8_t keys[KEY_SLOTS]);
/* NDS_KEY_* bits of the DS buttons whose keys are held, from a key-down predicate. */
uint32_t keymap_ds_keys(int (*down)(int key));
int keymap_held(int act, int (*down)(int key));
/* An action's keys as they come (KEY_SLOTS of them, 0 for none). */
const uint8_t *keymap_default(int act);
/* The action (and *slot) that has key, other than skip; -1 when none. */
int keymap_user(int key, int skip, int *slot);
/* 0 for keys that cannot be bound: the touchpad's arrows and click (the touchpad is the touchscreen), on (home: it
 * leaves the program from the menus), esc (it cancels a binding). */
int keymap_bindable(int key);
/* gpSP's keys_drop_clashing_defaults (nspire_keys.c:192-202, r19): after settings that did not name every action
 * (an older build's: seen[a] 0 for an action it had no line for) were read, an unnamed action keeps its keys as they
 * come only where none of them is a key a named action now uses; otherwise it has no key. */
void keymap_drop_clashing_defaults(const uint8_t seen[ACT_COUNT]);
#endif
