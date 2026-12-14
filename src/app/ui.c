#include "usbdev.h"
#include "ui.h"

uint32_t ui_gen = 1;
static uint32_t next_tick;
static int held_key, held_for;

void ui_present_full(void)
{
    ui_gen++;
    platform_present(NULL, 0, ui_gen);
}

static int dir_key(int k)
{
    switch (k) {
    case KEY_UP: case KEY_8: return UI_UP;
    case KEY_DOWN: case KEY_2: case KEY_5: return UI_DOWN;
    case KEY_LEFT: case KEY_4: return UI_LEFT;
    case KEY_RIGHT: case KEY_6: return UI_RIGHT;
    }
    return UI_NONE;
}

int ui_event(void)
{
    static const int dirs[] = { KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_8, KEY_2, KEY_5, KEY_4, KEY_6 };
    uint32_t now = platform_ticks();
    if ((int32_t) (next_tick - now) > 0 && (int32_t) (next_tick - now) < (int32_t) (TICK_HZ / 30))
        platform_wait_ui(next_tick);
    next_tick = platform_ticks() + TICK_HZ / 60;
    devices_menu_tick();   /* the device layer's poll and the OS's time while a device wants it (gpSP's keys_poll) */
    platform_poll();
    if (platform_key_pressed(KEY_ENTER) || platform_key_pressed(KEY_CLICK) || platform_key_pressed(KEY_RETURN))
        return UI_OK;
    if (platform_key_pressed(KEY_HOME)) return UI_HOME;   /* on (home): back, and on the menus without a game, leave */
    if (platform_key_pressed(KEY_ESC)) return UI_BACK;
    if (platform_key_pressed(KEY_MENU)) return UI_MENU;
    for (unsigned i = 0; i < sizeof dirs / sizeof *dirs; i++)
        if (platform_key_pressed(dirs[i])) { held_key = dirs[i]; held_for = 0; return dir_key(dirs[i]); }
    if (held_key && platform_key_down(held_key)) {
        if (++held_for >= 14 && (held_for - 14) % 4 == 0) return dir_key(held_key);
    } else
        held_key = 0;
    return UI_NONE;
}
