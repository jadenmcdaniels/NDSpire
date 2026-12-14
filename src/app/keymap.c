#include <string.h>
#include "keymap.h"
#include "platform.h"

uint8_t keymap[ACT_COUNT][KEY_SLOTS];

/* Defaults: DESIGN.md 2.5 (gpSP nspire_keys.c:99-105): D-pad 8/4/6/5 (the touchpad arrows are the touchscreen, so
 * they are not a D-pad here); A del, B var; L scratchpad, R doc; Start shift, Select ctrl. Y "frac" (the template
 * key) and X "cat" (the catalog key, the book): chosen 2026-11-28 as the keys right above x and divide,
 * Y left of X as on the DS (and as B var left of A del). Hotkeys: menu (and esc), tab swap, "=" layout (the row under
 * ctrl/shift, away from the 8/4/6/5 D-pad; it was cat), S/L save/load state, ( ) slot, H the HUD, F fast forward
 * (dec12-pace, gpSP's). trig: nothing. */
static const uint8_t defaults[ACT_COUNT][KEY_SLOTS] = {
    [ACT_A] = { KEY_DEL }, [ACT_B] = { KEY_VAR }, [ACT_SELECT] = { KEY_CTRL }, [ACT_START] = { KEY_SHIFT },
    [ACT_RIGHT] = { KEY_6 }, [ACT_LEFT] = { KEY_4 }, [ACT_UP] = { KEY_8 }, [ACT_DOWN] = { KEY_5 },
    [ACT_R] = { KEY_DOC }, [ACT_L] = { KEY_SCRATCHPAD }, [ACT_X] = { KEY_CAT }, [ACT_Y] = { KEY_FRAC },
    [ACT_MENU] = { KEY_MENU, KEY_ESC }, [ACT_SWAP] = { KEY_TAB }, [ACT_LAYOUT] = { KEY_EQUALS },
    [ACT_SAVE_STATE] = { KEY_S }, [ACT_LOAD_STATE] = { KEY_L }, [ACT_SLOT_DOWN] = { KEY_LPAREN },
    [ACT_SLOT_UP] = { KEY_RPAREN }, [ACT_HUD] = { KEY_H },
    [ACT_FFWD] = { KEY_F },   /* dec12-pace: gpSP's key (nspire_keys.c default_bindings: F), unused here before */
};

static const char *const act_names[ACT_COUNT] = {
    "A", "B", "Select", "Start", "Right", "Left", "Up", "Down", "R", "L", "X", "Y",
    "Menu", "Swap screens", "Next layout", "Save state", "Load state", "Slot -", "Slot +", "HUD", "Fast forward",
};

/* PocketSNES frontend/keys.cpp key_names (f166d34), keys 0-123 (the USB controller's left out). */
static const char *const key_names[124] = {
    "none",
    "return", "enter", NULL, "(-)", "space", "Z", "Y", "0", "?!", "home", NULL, NULL, NULL, NULL, NULL, NULL,
    "X", "W", "V", "3", "U", "T", "S", "1", "pi", "trig", "10^x", NULL, NULL, NULL, NULL, NULL,
    "R", "Q", "P", "6", "O", "N", "M", "4", "EE", "x^2", NULL, NULL, NULL, NULL, NULL, NULL,
    "L", "K", "J", "9", "I", "H", "G", "7", "/", "e^x", NULL, NULL, NULL, NULL, NULL, NULL,
    "F", "E", "D", NULL, "C", "B", "A", "=", "*", "^", NULL, NULL, NULL, NULL, NULL, NULL,
    NULL, "var", "-", ")", ".", "(", "5", "cat", "frac", "del", "scratch", NULL, NULL, NULL, NULL, NULL,
    "flag", "click", "+", "doc", "2", "menu", "8", "esc", NULL, "tab", NULL, NULL, NULL, NULL, NULL, NULL,
    "up", "up+right", "right", "right+down", "down", "down+left", "left", "left+up", "shift", "ctrl", ",",
};

void keymap_defaults(void) { memcpy(keymap, defaults, sizeof keymap); }
const char *keymap_action_name(int act) { return act >= 0 && act < ACT_COUNT ? act_names[act] : "?"; }
const char *keymap_key_name(int key) { return key >= 0 && key < 124 ? key_names[key] : NULL; }

int keymap_key_by_name(const char *name)
{
    for (int k = 1; k < 124; k++)
        if (key_names[k] && !strcmp(key_names[k], name)) return k;
    return 0;
}

int keymap_held(int act, int (*down)(int key))
{
    for (int s = 0; s < KEY_SLOTS; s++)
        if (keymap[act][s] && down(keymap[act][s])) return 1;
    return 0;
}

uint32_t keymap_ds_keys(int (*down)(int key))
{
    uint32_t bits = 0;
    for (int a = 0; a < ACT_DS_COUNT; a++)
        if (keymap_held(a, down)) bits |= 1u << a;
    return bits;
}

const uint8_t *keymap_default(int act) { return defaults[act]; }

int keymap_user(int key, int skip, int *slot)
{
    for (int a = 0; a < ACT_COUNT; a++)
        for (int s = 0; s < KEY_SLOTS; s++)
            if (a != skip && key && keymap[a][s] == key) {
                if (slot) *slot = s;
                return a;
            }
    return -1;
}

int keymap_bindable(int key)
{
    if (key <= 0 || key >= 124 || !key_names[key]) return 0;
    if (key >= KEY_UP && key <= KEY_LEFTUP) return 0;
    return key != KEY_CLICK && key != KEY_HOME && key != KEY_ESC;
}

void keymap_drop_clashing_defaults(const uint8_t seen[ACT_COUNT])
{
    for (int a = 0; a < ACT_COUNT; a++) {
        if (seen[a]) continue;
        for (int b = 0; b < ACT_COUNT; b++)
            for (int s = 0; s < KEY_SLOTS; s++)
                for (int d = 0; d < KEY_SLOTS; d++)
                    if (seen[b] && defaults[a][d] && keymap[b][s] == defaults[a][d])
                        memset(keymap[a], 0, sizeof keymap[a]);
    }
}
