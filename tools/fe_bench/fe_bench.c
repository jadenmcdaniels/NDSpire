/* Instruction counts of the frontend's per-frame picture work (layout.c, rotate.c) under qemu-arm and the ARM926
 * plugin: each kernel between two bench_mark calls, as tools/bench/bench_main.c. tools/fe_bench/fe_bench.sh runs it. */
#include <stdio.h>
#include <string.h>
#include "layout.h"
#include "rotate.h"
#include "uikit.h"

void __attribute__((noinline)) bench_mark(void) { __asm__ volatile("" ::: "memory"); }

static uint32_t fb[DS_W * DS_H];
static uint16_t pic[DS_W * DS_H] __attribute__((aligned(32)));
static uint16_t retained[DS_W * DS_H] __attribute__((aligned(32)));
static uint16_t screen[SCREEN_W * SCREEN_H] __attribute__((aligned(32)));
static uint16_t portrait[SCREEN_W * SCREEN_H] __attribute__((aligned(32)));
static uint16_t icon[32 * 32], thumb[96 * 72];
uint16_t *platform_screen(void) { return screen; }
void platform_log(const char *fmt, ...) { (void) fmt; }

/* The menus' frames (F3) as menu.c draws them, from the kit's calls: the games grid (six banner icons at 2x, five
 * of them grey, the names, the top row, the band), the saves grid (six 96x72 pictures, five grey), the settings'
 * nine tiles. A UI frame on the calculator is one of these plus rotate_frame (the whole screen turned). */
static void ui_grid(void)
{
    static const char *const words[3] = { "SETTINGS", "GAMES", "QUIT" };
    uk_fill(UK_BG);
    for (int i = 0; i < 6; i++) {
        int x = UK_G_X(i % 3), y = UK_G_Y0 + (i / 3) * UK_G_RSTEP;
        uk_icon_2x(x + 16, y + 4, icon, i != 0);
        uk_item_name(x, y, i ? "MARIO KART DS" : "NEW SUPER MARIO BROS.", i == 0, 0);
    }
    uk_nav(words, 3, 1, 0);
    uk_band("3 SAVES " UK_DOT " 2 H", 0, 0);
}
static void ui_saves(void)
{
    static const char *const words[4] = { "SETTINGS", "SAVES", "GAMES", "QUIT" };
    uk_fill(UK_BG);
    for (int i = 0; i < 6; i++) {
        int x = UK_G_X(i % 3), y = UK_G_Y0 + (i / 3) * UK_G_RSTEP;
        uk_picture(x, y, thumb, 96, 72, 96, i != 0);
        uk_item_name(x, y, i ? "SLOT 1" : "RESUME", i == 0, 0);
    }
    uk_nav(words, 4, 1, 0);
    uk_band("JUST NOW " UK_DOT " 5.7 MB", 0, 0);
}
static void ui_tiles(void)
{
    static const char *const words[4] = { "SETTINGS", "SAVES", "GAMES", "QUIT" };
    static const char *const names[9] = { "LAYOUT", "SWAP", "FRAME SKIP", "SOUND", "VOLUME", "FPS COUNTER", "TOUCH", "KEYS", "MORE" };
    static const char *const values[9] = { "SINGLE", "TOP FIRST", "AUTO", "AUTO", "14/20", "ON", "PRECISE", "", "" };
    uk_fill(UK_BG);
    for (int i = 0; i < 9; i++)
        uk_tile(uk_tile_x(3, i % 3), UK_TOP + (i / 3) * UK_TILE_PITCH, uk_tile_w(3), names[i], values[i], i == 0, 0, 0);
    uk_nav(words, 4, 0, 0);
    uk_status("CAT CHANGES IT IN A GAME.");
}

int main(void)
{
    for (int i = 0; i < DS_W * DS_H; i++) fb[i] = (uint32_t) (i * 2654435761u) & 0x3FFFF;
    conv_rgb6_to_565(fb, pic, DS_W * DS_H);
    for (int i = 0; i < 32 * 32; i++) icon[i] = (uint16_t) (i * 2654435761u >> 16);
    uk_scale(thumb, 96, 72, pic, DS_W, DS_H, DS_W);
    const char *names[] = { "conv_rgb6_565", "blit_1x", "scale_5_8", "scale_quarter", "rotate_frame", "rotate_block_256x192",
                            "rotate_block_160x120", "ui_games_grid", "ui_saves_grid", "ui_settings_tiles", "thumb_256x192_96x72",
                            "retain_then_blit_1x", "blit_1x_retain" };
    for (unsigned k = 0; k < sizeof names / sizeof *names; k++) {
        bench_mark();
        switch (k) {
        case 0: conv_rgb6_to_565(fb, pic, DS_W * DS_H); break;
        case 1: blit_1x(pic, screen + 24 * SCREEN_W + 32, SCREEN_W); break;
        case 2: scale_5_8(pic, screen + 60 * SCREEN_W, SCREEN_W); break;
        case 3: scale_quarter(pic, screen + 24 * SCREEN_W + 256, SCREEN_W); break;
        case 4: rotate_frame(screen, portrait, ROTATE_FLIP_COLUMNS); break;
        case 5: rotate_block(screen + 24 * SCREEN_W + 32, SCREEN_W, 32, 24, 256, 192, portrait); break;
        case 6: rotate_block(screen + 60 * SCREEN_W, SCREEN_W, 0, 60, 160, 120, portrait); break;
        case 7: ui_grid(); break;
        case 8: ui_saves(); break;
        case 9: ui_tiles(); break;
        case 10: uk_scale(thumb, 96, 72, pic, DS_W, DS_H, DS_W); break;
        case 11:
            memcpy(retained, pic, sizeof retained);
            blit_1x(retained, screen + 24 * SCREEN_W + 32, SCREEN_W);
            break;
        case 12: blit_1x_retain(pic, retained, screen + 24 * SCREEN_W + 32, SCREEN_W); break;
        }
        bench_mark();
        printf("KERNEL %s\n", names[k]);
        bench_mark();
    }
    bench_mark();
    return 0;
}
