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

/* Key names written from the TI-Nspire CX II keypad hardware matrix (0x900E0010..0x900E001C, platform.h). */
static const char *const key_names[NUM_KEYS + 1] = {
    /* Navigation, modifiers, and edit keys */
    [KEY_ESC]        = "esc",
    [KEY_SCRATCHPAD] = "scratch",
    [KEY_TAB]        = "tab",
    [KEY_HOME]       = "on",
    [KEY_DOC]        = "doc",
    [KEY_MENU]       = "menu",
    [KEY_CTRL]       = "ctrl",
    [KEY_SHIFT]      = "shift",
    [KEY_VAR]        = "var",
    [KEY_DEL]        = "del",
    [KEY_ENTER]      = "enter",
    [KEY_RETURN]     = "ret",
    [KEY_SPACE]      = "space",

    /* Touchpad (not bindable; named for host test scripts) */
    [KEY_CLICK]      = "click",
    [KEY_UP]         = "up",
    [KEY_UPRIGHT]    = "upright",
    [KEY_RIGHT]      = "right",
    [KEY_RIGHTDOWN]  = "rightdown",
    [KEY_DOWN]       = "down",
    [KEY_DOWNLEFT]   = "downleft",
    [KEY_LEFT]       = "left",
    [KEY_LEFTUP]     = "leftup",

    /* Math and symbol keys */
    [KEY_EQUALS]     = "=",
    [KEY_TRIG]       = "trig",
    [KEY_CARET]      = "^",
    [KEY_SQUARED]    = "x^2",
    [KEY_EXP]        = "e^x",
    [KEY_10X]        = "10^x",
    [KEY_LPAREN]     = "(",
    [KEY_RPAREN]     = ")",
    [KEY_FRAC]       = "frac",
    [KEY_CAT]        = "cat",
    [KEY_MUL]        = "*",
    [KEY_DIV]        = "/",
    [KEY_PLUS]       = "+",
    [KEY_MINUS]      = "-",
    [KEY_NEG]        = "neg",
    [KEY_DOT]        = ".",
    [KEY_EE]         = "EE",
    [KEY_PI]         = "pi",
    [KEY_COMMA]      = "comma",
    [KEY_QUESTION]   = "?",
    [KEY_FLAG]       = "flag",

    /* Digits */
    [KEY_0] = "0", [KEY_1] = "1", [KEY_2] = "2", [KEY_3] = "3", [KEY_4] = "4",
    [KEY_5] = "5", [KEY_6] = "6", [KEY_7] = "7", [KEY_8] = "8", [KEY_9] = "9",

    /* Letters */
    [KEY_A] = "A", [KEY_B] = "B", [KEY_C] = "C", [KEY_D] = "D", [KEY_E] = "E",
    [KEY_F] = "F", [KEY_G] = "G", [KEY_H] = "H", [KEY_I] = "I", [KEY_J] = "J",
    [KEY_K] = "K", [KEY_L] = "L", [KEY_M] = "M", [KEY_N] = "N", [KEY_O] = "O",
    [KEY_P] = "P", [KEY_Q] = "Q", [KEY_R] = "R", [KEY_S] = "S", [KEY_T] = "T",
    [KEY_U] = "U", [KEY_V] = "V", [KEY_W] = "W", [KEY_X] = "X", [KEY_Y] = "Y",
    [KEY_Z] = "Z",
};

void keymap_defaults(void) { memcpy(keymap, defaults, sizeof keymap); }

const char *keymap_action_name(int act) { return act >= 0 && act < ACT_COUNT ? act_names[act] : ""; }

const char *keymap_key_name(int key) { return key > 0 && key <= NUM_KEYS ? key_names[key] : NULL; }

const char *keymap_key_display(int key) { return key == KEY_COMMA ? "," : keymap_key_name(key); }

/* What builds up to December 2026 called the keys that have another name above. Settings they saved hold these names, so
 * they are read for good; nothing writes them. */
static const struct { const char *name; uint8_t key; } old_names[] = {
    { "return", KEY_RETURN }, { "(-)", KEY_NEG }, { "?!", KEY_QUESTION }, { ",", KEY_COMMA }, { "home", KEY_HOME },
    { "up+right", KEY_UPRIGHT }, { "right+down", KEY_RIGHTDOWN }, { "down+left", KEY_DOWNLEFT }, { "left+up", KEY_LEFTUP },
};

int keymap_key_by_name(const char *name)
{
    if (!name || !name[0]) return 0;
    for (int k = 1; k <= NUM_KEYS; k++)
        if (key_names[k] && !strcmp(key_names[k], name)) return k;
    for (size_t i = 0; i < sizeof old_names / sizeof *old_names; i++)
        if (!strcmp(old_names[i].name, name)) return old_names[i].key;
    return 0;
}

void keymap_parse_keys(const char *text, uint8_t keys[KEY_SLOTS])
{
    int n = 0;
    memset(keys, 0, KEY_SLOTS);
    while (*text && n < KEY_SLOTS) {
        size_t len = strcspn(text, ",");
        char name[16];
        /* a comma where a name should be is the comma key's old name, when a separator or the end follows it (",", "tab,,",
         * ",,tab"); else it only separates (",tab": the first slot was empty) */
        if (len == 0 && (text[1] == ',' || !text[1])) len = 1;
        if (len && len < sizeof name) {
            memcpy(name, text, len);
            name[len] = 0;
            int key = keymap_key_by_name(name);
            if (key) keys[n++] = (uint8_t) key;
        }
        text += len;
        if (*text == ',') text++;
    }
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
    if (key <= 0 || key > NUM_KEYS || !key_names[key]) return 0;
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
