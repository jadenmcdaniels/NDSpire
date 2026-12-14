/* dev_compat.h's names that are the same on the calculator and the PC (the timer's, the keys' and the hardware's
 * are platform_nspire.c's / dev_host.c's). */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "dev_compat.h"
#include "draw.h"
#include "platform.h"
#include "ui.h"

void app_osd(const char *text);   /* app.c: the message line (the game's bottom line, the menu's toast) */

void nspire_osd_message(const char *format, ...)
{
    char t[96];
    va_list ap;
    va_start(ap, format);
    vsnprintf(t, sizeof t, format, ap);
    va_end(ap);
    nspire_link_log("message: %s", t);
    app_osd(t);
}

void nspire_osd_withdraw(const char *text) { (void) text; }

void nspire_save_file(char *out, size_t size, const char *name)
{
    snprintf(out, size, "%s/%s", platform_files_dir(), name);
}

void nspire_padlog_exit_mark(int what, u32 value) { nspire_link_log("exit mark %d: %u", what, (unsigned) value); }
void nspire_padlog_exit_timeout(const char *step, u32 ms) { nspire_link_log("exit: timed out at %s after %u ms", step, (unsigned) ms); }
void nspire_picture_log_text(char *text, u32 size) { if (size) text[0] = 0; }

/* the exit's "USB did not shut down" panel (nspire_exit.c restart_message) on draw.c */
struct ui_theme ui_theme = { HEX(0x232934), HEX(0xE6E9EF), HEX(0x4C8DF0), HEX(0xFFFFFF) };
const struct ui_font ui_font_small_strong = { 16 };
void ui_clip(int x0, int x1) { (void) x0; (void) x1; }
void ui_rect(int x, int y, int w, int h, u16 color) { draw_rect(x, y, w, h, color); }
int ui_text_center(int center, int y, const char *s, const struct ui_font *f, u16 color)
{
    (void) f;
    draw_string_center(FONT_MEDIUM, s, center, y - 12, color);
    return 0;
}
void ui_present(void) { ui_present_full(); }

const char *nspire_usb_role_text(uint32_t bits)
{
    static char t[24];
    snprintf(t, sizeof t, "bits %08lx", (unsigned long) bits);
    return t;
}
