/* The menus' frame loop: poll, key repeat, 60 Hz (the drawing is uikit.h's, the screens menu.c's). */
#ifndef APP_UI_H
#define APP_UI_H
#include <stdint.h>
#include "platform.h"

enum { UI_NONE, UI_UP, UI_DOWN, UI_LEFT, UI_RIGHT, UI_OK, UI_BACK, UI_MENU, UI_HOME };

/* Polls (waiting for the next 1/60 s) and returns one UI_* event, with key repeat for the arrows. */
int ui_event(void);
/* Present the whole screen (the full generation bumps: every portrait buffer gets the whole frame). */
void ui_present_full(void);
/* The full-redraw generation for platform_present. */
extern uint32_t ui_gen;
#endif
