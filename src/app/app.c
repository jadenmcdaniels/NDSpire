/* The frontend program (app.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app.h"
#include "clockmode.h"   /* clock1: CPU SPEED (gpSP r19's switch) */
#include "config.h"
#include "devices.h"   /* src/noods/devices.h: noods_set_save_db */
#include "dev_quiet.h"
#include "usbdev.h"
#include "draw.h"
#include "fe_api.h"
#include "gamedb.h"
#include "gamelist.h"
#include "heapneed.h"
#include "jitmode.h"
#include "keymap.h"
#include "layout.h"
#include "menu.h"
#include "pacer.h"
#include "platform.h"
#include "proflog.h"   /* fe/prof1: the logger */
#include "romsrc.h"
#include "saves.h"
#include "srammode.h"   /* M7: ON-CHIP MEMORY */
#include "thumbs.h"
#include "ui.h"
#include "../video/r3d/r3df.h"   /* the 3D mode after the open (FE_API 3), read only */
#include "harvest.h"
#include "diag.h"   /* logger-off part B: the settings key proflog=1's counters */
#include "uikit.h"
#include "vfs.h"

int app_opt_save_db = 1;
const char *app_opt_game;
const audio_out *app_audio_dev = &audio_out_nspire;
uint32_t app_opt_cache_kb = 4096;
int app_opt_frameskip = -1;
int app_opt_skip_max = -1;        /* dec12-pace: --frameskip-max N over the settings (PC) */
int app_opt_help_seen;
int app_opt_hashes;
int app_opt_rgb565 = 1;           /* draw5: NDS_OPT_RGB565 (FE_API 8) for every open (the PC's --no-rgb565: 0) */
int app_opt_turn = 1;             /* dec05 twod: the core turns the 1:1 picture straight into the LCD buffer (devices.h) */

static nds_options_t opt;
static char game_path[512], game_title[96];
static view_state view;
static uint16_t pic[2][DS_W * DS_H];
static int pic_deferred[2];        /* 1: lives in platform_screen(); 2: lives in pic_def_src (direct rotation); 3: lives
                                    * in the portrait buffer shown last, at pic_def_src (the core turned it there) */
static app_rect pic_def_rect[2];
static const uint16_t *pic_def_src[2];
static int layout_dirty;          /* the background must be redrawn (layout, swap, menu) */
static uint32_t shown_mask = 0xFFFFFFFFu;
static pacer_t pacer;
static int quit_game, reopen_game;
static int hud_last_speed = -2, hud_last_fps = -2, hud_last_n = -1;   /* (hud_last_n: pacer.n, + 100 in fast forward) */
/* touch */
static int cur_x = 128, cur_y = 96, pen, cursor_show, cursor_idle, peek_hold, last_contact;
static int render_next = 1, last_n_logged, last_pen;
/* geom2 (FE_API 6): the open game's geometry skip, on when its heap was there (memory_for); app_opt_geomskip 0 (PC tests:
 * --no-geomskip) never asks for it */
static int geom_skip;
int app_opt_geomskip = 1;
/* (weak: a core without the skip) */
uint32_t nds_geom_skip_heap_bytes(void) __attribute__((weak));
extern int nds_geom_lazy __attribute__((weak));   /* dec05-geom round 2 (gpu_3d.cpp): 0 off, 1 by its policy */
void noods_geom_stats(noods_geom_stats_t *out) __attribute__((weak));
uint32_t nds_core_frame_gen(int screen) __attribute__((weak));
/* dec05 twod (devices.h): the core's turn into the LCD buffer; the target given for the frame being run (turn_at: NULL
 * none, turn_si its screen) */
int nds_core_set_turn(int screen, uint16_t *dst, uint32_t pitch) __attribute__((weak));
int nds_core_turned(int screen) __attribute__((weak));
static uint16_t *turn_at;
/* review-dec05-B F1: pages were presented while the core was turning a frame (drive_lost, called from inside a ROM
 * read): what that frame left in its target is not its picture; the next frame runs without a target, so the core
 * draws its picture whole again */
static int turn_void;
static int turn_si;
static int last_cursor_show;   /* the cursor's state at the last present (present, turn_next) */
static uint32_t geom_heap_bytes(void) { return nds_geom_skip_heap_bytes ? nds_geom_skip_heap_bytes() : 0; }

/* After every nds_core_set_render: the frames after the next one as the pacer will decide them (the speed test's own
 * while it runs), so the core does not build the 3D of frames that will not be drawn; a wrong guess costs time only */
static void set_ahead(void)
{
    nds_core_set_render_ahead(geom_skip ? proflog_speedtest_ahead(pacer_draw_ahead(&pacer, render_next)) : NDS_RENDER_AHEAD_OFF);
}
/* sound: Auto's decision (cfg.sound 2) and the message line */
static uint32_t opened_flags;    /* the options the core was opened with */
static int auto_play, sound_playing = -1, in_menu;
/* review-fe2 N2: a save state the USB rule holds back keeps the slot chosen at the key (the core's machine is this
 * game's until run_game's end); it is written as soon as the tree is quiet, or finished (waiting in place) before
 * anything that would change what it saves: the menu, a state load, the game's end */
static int pending_slot;
static uint32_t pending_since;
static char osd_text[96];
static int osd_on, osd_new;          /* fe/polish2: a toast up (until osd_until, ticks), drawn at the next present */
static uint32_t osd_until;
#define OSD_SHORT_MS 1200            /* a plain confirmation: saved, loaded, the slot */
#define OSD_NOTICE_MS 3000           /* a notice to read once (no memory for the fast CPU, USB cable: CPU speed normal) */
/* the toast's picture (a state saved or loaded): 32x24, a third of the state's */
static uint16_t osd_pic[32 * 24];
static int osd_has_pic;
/* the games (the menus' GAMES), the one running (-1: none or not in the list), what comes after it */
static game_entry *games;
static int ngames, cur_index = -1, next_game = -1, quit_program;
/* the folder GAMES shows (branch fe/usbdrive): "" the calculator's games folder, else a folder on the USB drive */
static char list_dir[512];
static unsigned list_epoch;   /* the drive's epoch when the list was read, + 1 (menu_ctx.list_epoch) */
static uint16_t cur_accent;
static uint16_t thumb_now[THUMB_W * THUMB_H];

int32_t app_save_db(const uint8_t *header, uint32_t rom_size)
{
    (void) rom_size;
    gamedb_save s = gamedb_lookup(gamedb_bin, gamedb_bin_size / 8, header + 0x0C);
    if (!s.found || s.type == GAMEDB_NAND) return -1;
    return s.type == GAMEDB_NONE ? 0 : (int32_t) s.size;
}

/* ---------------------------------------------------------------- picture ---- */

static void cursor_draw(uint16_t *screen, const screen_place *bottom)
{
    int sx, sy;
    if (!cursor_show || !touch_to_screen(bottom, cur_x, cur_y, &sx, &sy)) return;
    const app_rect *r = &bottom->r;
    for (int dy = -4; dy <= 4; dy++)
        for (int dx = -4; dx <= 4; dx++) {
            int x = sx + dx, y = sy + dy, d2 = dx * dx + dy * dy;
            if (x < r->x || y < r->y || x >= r->x + r->w || y >= r->y + r->h) continue;
            uint16_t *p = &screen[y * SCREEN_W + x];
            if (pen) {
                if (dx >= -2 && dx <= 2 && dy >= -2 && dy <= 2) *p = COLOR_WHITE;
                else if (dx >= -3 && dx <= 3 && dy >= -3 && dy <= 3) *p = COLOR_BLACK;
            } else if (d2 >= 9 && d2 <= 16) *p = COLOR_WHITE;          /* the ring */
            else if (d2 == 8 || (d2 >= 17 && d2 <= 20)) *p = COLOR_BLACK; /* its outline */
        }
}

/* The message line (nspire_osd_message from the device layer, the waits for USB, the states' toasts): in a menu its
 * band; in the game a toast in the band at the bottom of the screen (layout_toast_rect: below the picture where the
 * layout has room, over its bottom edge where it has none; never over the HUD), for ms of real time (fe/polish2: the
 * slot toast stayed far too long on screen and covered the fps: it took the HUD's place for 180 presented frames,
 * three minutes at one picture a second). A second toast replaces the first at once. */
static void osd_for(const char *text, uint32_t ms)
{
    snprintf(osd_text, sizeof osd_text, "%s", text);
    osd_on = 1;
    osd_until = platform_ticks() + (uint32_t) ((uint64_t) ms * TICK_HZ / 1000);
    osd_has_pic = 0;
    if (in_menu) menu_note(text);
    else { layout_dirty = 1; osd_new = 1; }   /* review-fe3 F6: presented at the next frame whatever the frameskip (a burst follows it) */
    platform_log("osd: %s (%u ms)", text, (unsigned) ms);
}
void app_osd(const char *text) { osd_for(text, OSD_NOTICE_MS); }

/* a state's toast: the text and a third of its picture; a confirmation is short, a failure a notice */
static void osd_state(const char *text, const uint16_t *pic)
{
    osd_for(text, pic ? OSD_SHORT_MS : OSD_NOTICE_MS);
    platform_log("osd picture: %s", pic ? "yes" : "no");
    if (pic) { uk_scale(osd_pic, 32, 24, pic, THUMB_W, THUMB_H, THUMB_W); osd_has_pic = 1; }
}

/* dev_quiet_wait's card: the text and a mark moving along under it (step), over whatever is on the screen; the game's
 * picture is drawn again after it (layout_dirty) */
static void pic_materialize(void);

void app_busy_draw(const char *text, unsigned step)
{
    pic_materialize();
    if (!step) platform_log("busy screen: %s", text);
    uk_rect(40, 92, 240, 56, UK_BG);
    uk_frame(40, 92, 240, 56, UK_TEXT);
    uk_text_center(SCREEN_W / 2, 114, text, &uk_font_bold, UK_TEXT);
    for (int i = 0; i < 12; i++)
        uk_rect(76 + i * 14, 128, 10, 6, (unsigned) i == step % 12 ? UK_TEXT : UK_RGB(0xC8, 0xC8, 0xC8));
    ui_present_full();
    layout_dirty = 1;
}

#define HUD_INK UK_RGB(0x9A, 0x9A, 0x9A)
/* The toast's band (layout_toast_rect): the text, with its state's picture at the left */
static void toast_draw(app_rect r)
{
    uk_rect(r.x, r.y, r.w, r.h, UK_TEXT);
    int x = r.x + 4;
    if (osd_has_pic && r.h >= 24 && r.w >= 120) {
        uk_blit(r.x + 8, r.y, osd_pic, 32, 24, 32);
        x = r.x + 48;
    }
    /* clock1: a toast longer than the line on two (gpSP's "A raised CPU speed froze it last time: back to normal" was
     * cut at "back to") */
    if (uk_text_width(osd_text, &uk_font) > r.x + r.w - x - 4)
        uk_wrap(x, r.y + 10, 11, r.x + r.w - x - 4, 2, osd_text, &uk_font, UK_INK);
    else uk_line_text(x, r.y + (r.h + 9) / 2, r.x + r.w - x - 4, osd_text, &uk_font, UK_INK, 0, 0);
}

/* The HUD in the margin the layout leaves (layout_hud_rect: never over a screen), in the menus' type. fe/polish2: the
 * two numbers labelled so they cannot be mixed up: "5.3 FPS" = pictures shown a second (the pacer's hud_fps10, frames
 * presented), "SPEED 27%" = the game's speed in % of the DS's 59.83 frames a second (hud_speed), "1/3" = a manual
 * frameskip in force (pacer.n: one frame drawn in n; dec12-pace: automatic has no fixed n, nothing is shown), "FF" =
 * fast forward; where the margin is narrow two lines, "5.3 FPS" and "27% 1/3". */
static void hud_draw(uint16_t *screen, app_rect r, int clear_only)
{
    (void) screen;
    uk_rect(r.x, r.y, r.w, r.h, UK_TEXT);
    if (clear_only) return;
    int one = r.y + (r.h + 9) / 2;   /* one line's baseline: capitals 9 high, in the middle */
    char a[24], b[24], t[64];
    if (pacer.hud_speed < 0) { snprintf(a, sizeof a, "-- FPS"); b[0] = 0; }
    else {
        snprintf(a, sizeof a, "%d.%d FPS", pacer.hud_fps10 / 10, pacer.hud_fps10 % 10);
        char k[8] = "";
        if (pacer.ff) snprintf(k, sizeof k, "FF");
        else if (pacer.n) snprintf(k, sizeof k, "1/%d", pacer.n);
        snprintf(b, sizeof b, r.w < 100 ? "%d%% %s" : "SPEED %d%%  %s", pacer.hud_speed, k);
    }
    if (r.w < 100) {   /* a narrow margin: two lines (clock1: a third for the clock when it is not 396) */
        const char *ck = clock_mode_hud();
        uk_text(r.x + 2, r.y + 10, a, &uk_font, HUD_INK);
        uk_text(r.x + 2, r.y + 21, b, &uk_font, HUD_INK);
        if (ck && r.h >= 34) uk_text(r.x + 2, r.y + 32, ck, &uk_font, HUD_INK);
        return;
    }
    const char *ck = clock_mode_hud();   /* clock1: "432 MHZ", "USB CABLE: 288 MHZ"; nothing at the OS's 396 */
    snprintf(t, sizeof t, ck ? "%s  %s  %s" : "%s  %s", a, b, ck ? ck : "");
    uk_text(r.x + UK_MARGIN, one, t, &uk_font, HUD_INK);
}

static void pic_materialize(void)
{
    if (!pic_deferred[0] && !pic_deferred[1]) return;
    uint16_t *screen = platform_screen();
    for (int i = 0; i < 2; i++) {
        if (!pic_deferred[i]) continue;
        if (pic_deferred[i] == 2 && pic_def_src[i]) {
            memcpy(pic[i], pic_def_src[i], sizeof pic[i]);
            blit_1x(pic_def_src[i], screen + pic_def_rect[i].y * SCREEN_W + pic_def_rect[i].x, SCREEN_W);
        } else if (pic_deferred[i] == 3 && pic_def_src[i]) {   /* dec05 twod: back from the portrait buffer */
            platform_turn_read(pic_def_src[i], pic[i]);
            blit_1x(pic[i], screen + pic_def_rect[i].y * SCREEN_W + pic_def_rect[i].x, SCREEN_W);
        } else {
            const uint16_t *src = screen + pic_def_rect[i].y * SCREEN_W + pic_def_rect[i].x;
            for (int y = 0; y < DS_H; y++)
                memcpy(pic[i] + y * DS_W, src + y * SCREEN_W, DS_W * sizeof(uint16_t));
        }
        pic_deferred[i] = 0;
        pic_def_src[i] = NULL;
    }
}

/* A fresh single-screen RGB565 picture can rotate straight from frame565 into portrait (or blit directly
 * into platform_screen) and defer copying to pic[] until needed by menus/saves/busy screens.
 * dec05 twod: turned = nds_core_turned of the screen the core turned for (turn_si): NDS_TURNED, the picture is at
 * turn_at in the next portrait buffer; NDS_TURN_SAME, it is the last one handed out turned (pic_deferred 3, or
 * wherever pic_materialize finds it after a present that could not show it where it was). */
static void present(const uint16_t *single_rgb565, int turned)
{
    static uint32_t last_presented_gen[2];
    static const uint16_t *last_presented_ptr[2];
    uint16_t *screen = platform_screen();
    screen_place pl[2];
    app_rect dirty[4], extra[2];
    int nd = 0, ne = 0;
    layout_places(&view, pl);
    int one = (pl[0].kind != 0) + (pl[1].kind != 0) == 1, si = pl[0].kind ? 0 : 1;
    int direct_ok = !layout_dirty && !osd_on && one && pl[si].r.w == DS_W && pl[si].r.h == DS_H &&
                    !(si == 1 && (cursor_show || last_cursor_show));
    if (turned && (!direct_ok || si != turn_si)) {
        /* dec05 twod: the turned picture cannot be shown where the core put it (the layout changed, a toast): taken back
         * before anything writes that buffer, then the usual way from pic[]; the unchanged one from wherever it is */
        DIAG_COUNT(p_fallback);
        if (turned == NDS_TURNED) {
            platform_turn_read(turn_at, pic[turn_si]);
            pic_deferred[turn_si] = 0;
            pic_def_src[turn_si] = NULL;
        }
        turned = 0;
    }
    if (!single_rgb565 && turned != NDS_TURNED) {
        if (turned == NDS_TURN_SAME && pic_deferred[si] == 3 && pic_def_src[si]) {
            /* dec05 twod: the picture unchanged: nothing to show unless the HUD changed (below), then copied over */
        } else {
            pic_materialize();
            turned = 0;
        }
    }
    if (layout_dirty) {
        draw_fill(COLOR_BLACK);
        /* a thin frame round each screen, once per layout (the portrait buffers get it with the full generation) */
        for (int i = 0; i < 2; i++)
            if (pl[i].kind && (pl[i].r.w < SCREEN_W || pl[i].r.h < SCREEN_H))
                draw_rect(pl[i].r.x - (pl[i].r.x > 0), pl[i].r.y - (pl[i].r.y > 0),
                          pl[i].r.w + (pl[i].r.x > 0) + (pl[i].r.x + pl[i].r.w < SCREEN_W),
                          pl[i].r.h + (pl[i].r.y > 0) + (pl[i].r.y + pl[i].r.h < SCREEN_H), COLOR_CARD_EDGE);
        ui_gen++;
        hud_last_speed = -2;
        last_presented_gen[0] = last_presented_gen[1] = 0;
        last_presented_ptr[0] = last_presented_ptr[1] = NULL;
    }
    app_rect hr = layout_hud_rect(&view);
    static char hud_last_clock[24];   /* clock1: the HUD again when its clock part changes */
    const char *clock_now = clock_mode_hud();
    if (strcmp(clock_now ? clock_now : "", hud_last_clock)) {
        snprintf(hud_last_clock, sizeof hud_last_clock, "%s", clock_now ? clock_now : "");
        hud_last_speed = -4;
    }
    int hud_n = pacer.n + (pacer.ff ? 100 : 0);
    if (cfg.hud && (layout_dirty || pacer.hud_speed != hud_last_speed || pacer.hud_fps10 != hud_last_fps || hud_n != hud_last_n)) {
        uint32_t dt = DIAG_T0();
        hud_draw(screen, hr, 0);
        DIAG_ADD(hud_t, dt);
        DIAG_COUNT(hud_n);
        hud_last_speed = pacer.hud_speed;
        hud_last_fps = pacer.hud_fps10;
        hud_last_n = hud_n;
        extra[ne++] = hr;
    } else if (!cfg.hud && hud_last_speed != -3) {
        hud_draw(screen, hr, 1);
        hud_last_speed = -3;
        extra[ne++] = hr;
    }
    if (turned && direct_ok) {
        /* dec05 twod: the core put the picture into the next portrait buffer (NDS_TURNED), or it is the one shown */
        uint32_t gen = nds_core_frame_gen ? nds_core_frame_gen(si) : 0;
        if (turned == NDS_TURN_SAME && gen != 0 && gen == last_presented_gen[si] && ne == 0) {
            last_cursor_show = cursor_show;
            platform_present(extra, 0, ui_gen);
            DIAG_COUNT(p_same);
            if (diag_on) diag.frame_kind = 2;
            return;
        }
        const uint16_t *at = NULL;
        if (turned == NDS_TURNED) at = platform_present_turned(turn_at, pl[si].r, extra, ne, ui_gen) ? turn_at : NULL;
        else at = platform_present_again(pic_def_src[si], pl[si].r, extra, ne, ui_gen);
        if (at) {
            if (diag_on) {
                if (turned == NDS_TURNED) diag.p_turned++;
                else diag.p_same++;
                diag.frame_kind = turned == NDS_TURNED ? 1 : 2;
            }
            pic_deferred[si] = 3;
            pic_def_rect[si] = pl[si].r;
            pic_def_src[si] = at;
            last_presented_gen[si] = gen;
            last_presented_ptr[si] = at;
            last_cursor_show = cursor_show;
            return;
        }
        /* (the buffer is no longer the next one: the picture back into pic[], the usual way) */
        DIAG_COUNT(p_fallback);
        if (turned == NDS_TURNED) platform_turn_read(turn_at, pic[si]);
        else platform_turn_read(pic_def_src[si], pic[si]);
        pic_deferred[si] = 0;
        pic_def_src[si] = NULL;
        turned = 0;
    }
    if (single_rgb565 && !layout_dirty && !osd_on && ((pl[0].kind != 0) + (pl[1].kind != 0) == 1)) {
        if (pl[si].r.w == DS_W && pl[si].r.h == DS_H && !(si == 1 && (cursor_show || last_cursor_show))) {
            uint32_t gen = nds_core_frame_gen ? nds_core_frame_gen(si) : 0;
            int same = gen != 0 && gen == last_presented_gen[si] && single_rgb565 == last_presented_ptr[si];
            if (same && ne == 0) {
                last_cursor_show = cursor_show;
                platform_present(extra, 0, ui_gen);
                DIAG_COUNT(p_same);
                if (diag_on) diag.frame_kind = 2;
                return;
            }
            if (platform_present_direct(single_rgb565, pl[si].r, extra, ne, ui_gen)) {
                DIAG_COUNT(p_direct);
                if (diag_on) diag.frame_kind = same ? 2 : 1;
                pic_deferred[si] = 2;
                pic_def_rect[si] = pl[si].r;
                pic_def_src[si] = single_rgb565;
                last_presented_gen[si] = gen;
                last_presented_ptr[si] = single_rgb565;
                last_cursor_show = cursor_show;
                return;
            }
        }
    }
    for (int i = 0; i < 2; i++)
        if (pl[i].kind) {
            uint32_t gen = (single_rgb565 && nds_core_frame_gen) ? nds_core_frame_gen(i) : 0;
            int same = !layout_dirty && !osd_on && !(i == 1 && (cursor_show || last_cursor_show)) &&
                       pic_deferred[i] != 2 &&
                       gen != 0 && gen == last_presented_gen[i] && single_rgb565 == last_presented_ptr[i];
            if (!same) {
                if (single_rgb565) {
                    uint16_t *dst = screen + pl[i].r.y * SCREEN_W + pl[i].r.x;
                    if (!osd_on && !(i == 1 && cursor_show)) {
                        blit_1x(single_rgb565, dst, SCREEN_W);
                        pic_deferred[i] = 1;
                        pic_def_rect[i] = pl[i].r;
                        pic_def_src[i] = NULL;
                    } else {
                        blit_1x_retain(single_rgb565, pic[i], dst, SCREEN_W);
                        pic_deferred[i] = 0;
                        pic_def_src[i] = NULL;
                    }
                } else {
                    layout_draw_screen(screen, &pl[i], pic[i]);
                }
                if (i == 1) cursor_draw(screen, &pl[1]);
                dirty[nd++] = pl[i].r;
                if (single_rgb565 && !osd_on && !(i == 1 && cursor_show)) {
                    last_presented_gen[i] = gen;
                    last_presented_ptr[i] = single_rgb565;
                } else {
                    last_presented_gen[i] = 0;
                    last_presented_ptr[i] = NULL;
                }
            }
        }
    last_cursor_show = cursor_show;
    for (int i = 0; i < ne; i++) dirty[nd++] = extra[i];
    /* the toast over everything else, every present while it is up (the screens under it are drawn again first) */
    if (osd_on) {
        app_rect tr = layout_toast_rect(&view);
        toast_draw(tr);
        dirty[nd++] = tr;
    }
    layout_dirty = 0;
    platform_present(dirty, nd, ui_gen);
    if (diag_on) {   /* (a screen drawn again: changed; only the HUD or nothing: the same picture) */
        int drew = nd > ne + (osd_on != 0);
        if (drew) diag.p_full++;
        else diag.p_same++;
        diag.frame_kind = drew ? 1 : 2;
    }
}

static void apply_shown(void)
{
    uint32_t m = layout_shown_mask(&view);
    if (m != shown_mask) {
        shown_mask = m;
        nds_core_set_shown(m);
        platform_log("shown %u", (unsigned) m);
    }
}

static void set_view(void)
{
    view.layout = cfg.layout;
    view.swap = cfg.swap;
    layout_dirty = 1;
    apply_shown();
    platform_log("layout %d swap %d", view.layout, view.swap);
}

/* ---------------------------------------------------------------- the list's folder ---- */

/* an entry's path: the list's folder and its file */
static void list_path(int i, char *out, size_t n)
{
    const char *d = list_dir[0] ? list_dir : platform_games_dir();
    size_t l = strlen(d);
    snprintf(out, n, "%s%s%s", d, l && d[l - 1] == '/' ? "" : "/", games[i].file);
}

/* dir's games (gamelist.h), the one named pick_file picked (else *pick kept within the list) */
static void list_load(const char *dir, const char *pick_file, int *pick)
{
    char d[512];
    snprintf(d, sizeof d, "%s", dir);
    free(games);
    games = NULL;
    snprintf(list_dir, sizeof list_dir, "%s", d);
    ngames = gamelist_scan(d[0] ? d : platform_games_dir(), &games, devices_drive_state() != DEV_DRIVE_OFF);
    /* (+1: 0 means "now" to the menus; after the scan, review-usbdrive 10: its own opening of the drive is no change) */
    list_epoch = devices_drive_epoch() + 1;
    int n = 0;
    for (int i = 0; i < ngames; i++) n += games[i].kind == GE_GAME;
    platform_log("list: %d games in %s (%d items)", n, d[0] ? d : platform_games_dir(), ngames);
    if (pick_file)
        for (int i = 0; i < ngames; i++)
            if (!strcmp(games[i].file, pick_file)) *pick = i;
    if (*pick >= ngames) *pick = ngames ? ngames - 1 : 0;
    if (*pick < 0) *pick = 0;
}

/* The running game's place in the list shown (-1 when it is not in it) */
static int index_of_game(void)
{
    char p[600];
    for (int i = 0; game_path[0] && i < ngames; i++) {
        if (games[i].kind != GE_GAME) continue;
        list_path(i, p, sizeof p);
        if (!strcmp(p, game_path)) return i;
    }
    return -1;
}

/* MENU_FOLDER (enter on a folder, the USB DRIVE item or BACK) and MENU_REFRESH (the drive came, went or was opened):
 * the folder opened or read again; *pick what is to be picked in it. r19's drive page (nspire_drive_page.c): a folder
 * that is gone once the drive is back: the drive's top; ".." from the drive's top: the calculator's list, on USB DRIVE */
static void list_follow(int r, int *pick)
{
    char dir[512], name[160] = "";
    snprintf(dir, sizeof dir, "%s", list_dir);
    if (r == MENU_FOLDER && *pick >= 0 && *pick < ngames) {
        const game_entry *g = &games[*pick];
        if (g->kind == GE_DRIVE) {
            if (devices_drive_state() == DEV_DRIVE_OPENING || devices_drive_state() == DEV_DRIVE_ERROR ||
                devices_drive_state() == DEV_DRIVE_NOMEM) {
                app_busy_draw("Opening USB drive...", 0);
                devices_drive_open();   /* (its first commands, or another try: gpSP's drive page's enter) */
            }
            snprintf(dir, sizeof dir, "usb:/");
        } else if (g->kind == GE_FOLDER) {
            size_t l = strlen(dir);
            if (l + strlen(g->file) + 2 < sizeof dir) snprintf(dir + l, sizeof dir - l, "%s%s", dir[l - 1] == '/' ? "" : "/", g->file);
        } else if (g->kind == GE_BACK) {
            char *slash = strrchr(dir, '/');
            if (!strcmp(dir, "usb:/") || !slash) { dir[0] = 0; snprintf(name, sizeof name, "usb:/"); }
            else {
                snprintf(name, sizeof name, "%s", slash + 1);
                if (slash == dir + 4) slash[1] = 0;   /* "usb:/x" -> "usb:/" */
                else *slash = 0;
            }
        }
        if (r == MENU_FOLDER && g->kind != GE_BACK) *pick = 0;
    } else if (*pick >= 0 && *pick < ngames)
        snprintf(name, sizeof name, "%s", games[*pick].file);
    if (vfs_on_drive(dir) && strcmp(dir, "usb:/") && devices_drive_state() == DEV_DRIVE_READY) {
        struct vfs_entry e;
        if (vfs_stat(dir, &e) || !e.is_dir) { platform_log("list: %s is gone: the drive's top", dir); snprintf(dir, sizeof dir, "usb:/"); name[0] = 0; *pick = 0; }
    }
    list_load(dir, name[0] ? name : NULL, pick);
}

/* ---------------------------------------------------------------- menu ---- */

/* review-fe2 N6: the core mixes (NDS_OPT_AUDIO) only with Sound On/Auto and something that can play: a fixed sink
 * (the PC's WAV), or for the USB device an adapter the sound driver has set up (devices_sound_ready, mix-gate: not a
 * drive or hub on the port); else it is silent (FE_API 7 NDS_OPT_SPU_SILENT: nothing decoded or mixed). spu3: in a
 * game the core follows (core_sound, from fe_vblank and the Sound setting): an adapter that comes mixes from the
 * frame after its set-up, one that leaves silences it from the next frame, Sound Off silences it. Not
 * Auto's mute below 85% speed (sound_gate): silence would speed the game up and turn the sound on again, a loop; the
 * core keeps mixing there. A ring that cannot be had (-3) leaves the game silent, said once. */
#define SOUND_FLAGS (NDS_OPT_AUDIO | NDS_OPT_SPU_SILENT)
static uint32_t audio_flag(void)
{
    if (!cfg.sound) return NDS_OPT_SPU_SILENT;
    if (!app_audio_dev->rate) return NDS_OPT_AUDIO;
    return devices_sound_ready() ? NDS_OPT_AUDIO : NDS_OPT_SPU_SILENT;
}
static int told_mixing;   /* spu3: the -3 said this game */
static int core_sound(void)
{
    uint32_t want = audio_flag();
    if (!((want ^ opened_flags) & NDS_OPT_AUDIO) || ((want & NDS_OPT_AUDIO) && told_mixing)) return 0;
    int r = nds_core_spu_silent(!(want & NDS_OPT_AUDIO));
    platform_log("sound: the core %s after frame %u (%d)", want & NDS_OPT_AUDIO ? "mixes" : "is silent",
                 (unsigned) nds_core_frame_count() - 1, r);   /* (the frame just run: headless spumix=F) */
    if (r) { told_mixing = 1; app_osd("No memory for sound: this game stays silent"); return r; }
    opened_flags = (opened_flags & ~SOUND_FLAGS) | want;
    return 0;
}

static void restart_audio(void)
{
    audio_stop();
    devices_sound_enable(cfg.sound != 0);
    opt.flags = (opt.flags & ~SOUND_FLAGS) | audio_flag();
    if (cfg.sound) {
        if (!audio_start(app_audio_dev)) platform_log("sound: no sound device");
    }
    audio_set_volume(cfg.volume);
    sound_playing = -1;
}

/* Off / On / Auto (cfg.sound 0 / 1 / 2). Auto plays while the measured emulated speed (the pacer's, over the last
 * second) is 90% or more, and stops below 85% (stuttering fragments are worse than silence); On plays whatever there
 * is. Not in a menu, not in fast forward (gpSP: the sound is paused there; the ring would drop most of it). The
 * device plays only what is primed; silence otherwise (usbsound.c). */
static void sound_gate(void)
{
    if (pacer.hud_speed >= 90) auto_play = 1;
    else if (pacer.hud_speed < 85) auto_play = 0;
    int play = !in_menu && !pacer.ff && (cfg.sound == 1 || (cfg.sound == 2 && auto_play));
    if (play != sound_playing) {
        sound_playing = play;
        devices_sound_play(play);
        platform_log("sound: %s (setting %d, speed %d%%)", play ? "playing" : "silent", cfg.sound, pacer.hud_speed);
    }
}

static int state_read_slot(int slot, state_timing *timing)
{
    *timing = proflog_state_begin();
    uint32_t start = state_now(timing);
    int r = saves_state_load(game_path, slot, timing);
    timing->io = state_now(timing) - start;
    return r;
}

static const uint16_t *state_load_thumbnail(int slot, state_timing *timing)
{
    const uint16_t *pic;
    uint32_t time, size;
    uint32_t start = state_now(timing);
    thumbs_slot(slot, &pic, &time, &size);
    state_elapsed(timing, STATE_THUMB, start);
    timing->extra = timing->ticks[STATE_THUMB];
    return pic;
}

static void state_log_load(int slot, int result, const state_timing *timing)
{
    proflog_state(0, slot, result, saves_state_reason(), romsrc_on_drive(), timing);
}

/* The writes the USB rule may hold (dev_quiet.h): in the game they wait for a later frame (a part a frame, as
 * gpSP's), in a menu or at the quit here (giving the OS its time), QUIET_ACT_MAX_MS at the most either way. */
static int state_write(int slot, int wait_for_quiet)
{
    state_timing timing = proflog_state_begin();
    uint32_t start = state_now(&timing);
    if (pending_slot && timing.clock) timing.deferred = start - pending_since;
    if (wait_for_quiet) {
        dev_quiet_wait(QW_STATE);
        state_elapsed(&timing, STATE_WAIT, start);
    }
    /* the sound engine's bracket around the write (gpSP final/pace6, PocketSNES devices_save_call_begin: "the file
     * calls inside os_call_begin/end, in a game only"): the adapter plays on through it from what it has */
    int held = clock_mode_hold();   /* clock1: a state's file write at the OS's speed (gpSP save_job_frame) */
    devices_call_begin();
    start = state_now(&timing);
    int r = saves_state_save(game_path, slot, &timing);
    uint32_t end = state_now(&timing);
    devices_call_end();
    if (!r) {
        /* its picture: what the screen shows now, the time; in the same quiet window (thumbs.h) */
        uint32_t thumb_start = state_now(&timing);
        pic_materialize();
        thumb_make(&view, pic[0], pic[1], thumb_now);
        thumbs_save(slot, thumb_now, platform_time(), dev_quiet_why() == NULL);   /* U5: never forced with the state */
        state_elapsed(&timing, STATE_THUMB, thumb_start);
    }
    timing.io = end - start;
    timing.extra = state_now(&timing) - end;
    clock_mode_release(held);
    proflog_state(1, slot, r, saves_state_reason(), romsrc_on_drive(), &timing);
    dev_quiet_done(QW_STATE);
    pending_slot = 0;
    return r;
}

static void state_save_finish(const char *why);
/* in the game: the key (key = 1) or each frame while one is held back (key = 0) */
static void state_save_game(int key)
{
    if (key) {
        /* review-fe3 F5: a second key on another slot while one is held: the held one is written first (in place,
         * 10 s at the most), then the new one is held; none is dropped */
        if (pending_slot && pending_slot != cfg.slot) state_save_finish("a second save");
        if (!pending_slot) {
            state_timing timing = proflog_state_begin();
            pending_since = state_now(&timing);
        }
        pending_slot = cfg.slot;
    }
    if (!pending_slot) return;
    if (dev_quiet_ready(QW_STATE)) {
        int slot = pending_slot;
        char t[40];
        int bad = state_write(slot, 0);
        snprintf(t, sizeof t, bad ? "SAVE FAILED. SLOT %d IS AS IT WAS." : "SAVED TO SLOT %d", slot);
        osd_state(t, bad ? NULL : thumb_now);   /* review-ui U2: no picture for a save that did not happen */
        return;
    }
    if (key) app_osd("Save state: waiting for USB to settle");
}

/* before the menu, a load and the game's end: a held one written now (waiting in place, 10 s at the most) */
static void state_save_finish(const char *why)
{
    if (!pending_slot) return;
    platform_log("state save: the held one for slot %d finished before %s", pending_slot, why);
    state_write(pending_slot, 1);
}

static int settings_save(void)
{
    if (!platform_program_path()) return 0;
    dev_quiet_wait(QW_SETTINGS);
    dev_quiet_note_write();
    int ok = config_save();
    dev_quiet_done(QW_SETTINGS);
    return ok;
}
/* jitmode.c's marker: written now, in place, never held for a later frame. app_settings_now (the OK writes: the
 * marker must not stay TESTING/RUNNING) waits while the USB tree is busy like every menu's write, then writes.
 * app_settings_try (TESTING before the self-test, RUNNING before an open with the JIT) waits the same way but never
 * makes the forced write review-fe2 N1 / r19-quiet warn about: when the wait runs out it writes nothing (-1) and the
 * step it guards is skipped (review-fejit 5). */
int app_settings_now(void) { return settings_save(); }
int app_settings_try(void)
{
    if (!platform_program_path()) return 0;
    if (!dev_quiet_wait_skip(QW_SETTINGS)) {
        platform_log("jit: the USB tree stayed busy: the marker not written");
        return -1;
    }
    dev_quiet_note_write();
    int ok = config_save();
    dev_quiet_done(QW_SETTINGS);
    return ok;
}
/* __wrap_abort (platform_nspire.c, right after the USB stop, before the keypad hand-back) and the PC's SIGABRT */
void app_on_abort(void) { jit_on_abort(); }

/* the core's 3D mode after the open (src/video/r3d/r3df.h: nds_r3d_mode, r3df_ready): "FAST", or "EXACT" when the
 * fast mode's arena could not be had */
const char *app_r3d_text(void)
{
    if (nds_r3d_mode == R3D_MODE_FAST) return r3df_ready() ? "FAST" : "FAST (NO ARENA: EXACT)";
    return nds_r3d_mode == R3D_MODE_EXACT ? "EXACT" : "ORACLE";
}

/* the options the core runs with now (proflog.c's speed test: core_sound changes the sound mode in a game) */
uint32_t app_core_flags(void) { return opened_flags; }

static void game_reset(void)
{
    saves_flush_wait();
    /* nds_core_reset keeps the core's sound mode (core_sound keeps opened_flags in step); only a ring that could not be
     * had in the game (-3) opens it again */
    opt.flags = (opt.flags & ~SOUND_FLAGS) | audio_flag();
    /* review-fejit 3: the fast CPU wanted and the running core never disagree: a reset keeps the open's mode, so a JIT
     * open that fell back (no room for it; fe/trim: no tile any more to change it) opens the game again, through the
     * marker protocol */
    int jit_differs = !!(opened_flags & NDS_OPT_JIT) != !!jit_ready();
    sram_mode_before_open();
    int r = (opt.flags & NDS_OPT_AUDIO) != (opened_flags & NDS_OPT_AUDIO) || jit_differs ? -100 : nds_core_reset();
    sram_mode_after("reset");
    if (jit_differs) platform_log("reset: the fast cpu wanted differs from the running core");
    platform_log("reset: %d%s", r, r < 0 ? " (reopening)" : "");
    if (r < 0) { reopen_game = 1; quit_game = 1; }
    else {
        /* the new machine: the shown screens and the render flag again, the old sound gone */
        nds_core_set_shown(shown_mask);
        render_next = 1;
        nds_core_set_render(1);
        set_ahead();
        restart_audio();
    }
}

/* the menus' calls into the game (menu_ctx) */
static int menu_save(int slot)
{
    int r = state_write(slot, 1);
    char t[40];
    if (!r) { snprintf(t, sizeof t, "SAVED TO SLOT %d", slot); osd_state(t, thumb_now); }
    return r;
}

/* review-usbdrive2 N2 and N15: a load that did not load. -2 (the state's read failed after the machine was partly
 * read over, FE_API 5): the core is dead; the game closes and nothing of it is written (its battery save as it was
 * before the load: saves_drop, no state, no picture). -1: the slot empty, or not read (said as such) */
static int state_dead;
static void state_load_failed(int r, int slot)
{
    char t[64];
    if (r == -2) {
        state_dead = 1;
        quit_game = 1;
        saves_drop();
        platform_log("state load slot %d: the read failed part-way: the core is dead, the game closes, nothing written", slot);
        app_osd("State not read: game closed, save untouched");
        return;
    }
    int why = saves_state_reason();
    snprintf(t, sizeof t, why == STATE_EMPTY ? "SLOT %d IS EMPTY" : romsrc_on_drive() ? "USB DRIVE: SLOT %d NOT READ"
                                                                    : "SLOT %d NOT READ", slot);
    app_osd(t);
}

static int menu_load(int slot)
{
    state_timing timing;
    int r = state_read_slot(slot, &timing);
    if (!r) {
        char text[40];
        restart_audio();
        const uint16_t *p = state_load_thumbnail(slot, &timing);
        snprintf(text, sizeof text, "LOADED SLOT %d", slot);
        osd_state(text, p);
    }
    state_log_load(slot, r, &timing);
    if (r == -2) { state_load_failed(r, slot); return 0; }   /* (the menu resumes into the game's end) */
    return r;
}

static const char *menu_apply(int what)
{
    int game = in_menu && game_path[0];
    switch (what) {
    case APPLY_VIEW:
        if (game && (cfg.layout != view.layout || cfg.swap != view.swap)) set_view();
        break;
    case APPLY_SOUND:
        if (!game) { devices_sound_enable(cfg.sound != 0); break; }
        restart_audio();
        platform_log("menu: sound %d, device: %s", cfg.sound, devices_sound_text());
        if (core_sound()) return "NO MEMORY FOR SOUND: THIS GAME STAYS SILENT.";   /* spu3 */
        break;
    case APPLY_VOLUME: audio_set_volume(cfg.volume); break;
    case APPLY_SKIP:
        if (!game) break;
        pacer.manual = cfg.frameskip;
        pacer.n = cfg.frameskip;   /* (automatic: 0, no fixed n) */
        break;
    }
    return NULL;
}

/* The menus over the paused game. Returns 1 to resume the game, 0 when the game ends (quit / reopen / another game). */
static int menu_run(void)
{
    static uint16_t resume[THUMB_W * THUMB_H];
    uint8_t keys_before[ACT_COUNT][KEY_SLOTS];
    state_save_finish("the menu");
    app_config before = cfg;
    memcpy(keys_before, keymap, sizeof keymap);
    in_menu = 1;
    devices_in_game(0);
    sound_gate();
    clock_mode_normal();   /* clock1: the menus at the OS's speed, after the sound is gated (review 2 of clock1, 1) */
    platform_log("menu: sound device: %s", devices_sound_text());
    saves_flush_wait();
    if (thumbs_pending() && !dev_quiet_why()) thumbs_flush();   /* (a drive game's held pictures: here, not in a frame) */
    devices_log_flush();   /* the device log's new lines, when the USB tree is quiet (dev_log.c) */
    int prof_was = proflog_menu_open();   /* fe/prof1: the interval closed, the log written (a safe point) */
    pic_materialize();
    thumb_make(&view, pic[0], pic[1], resume);
    int pick = index_of_game(), r;
    if (pick < 0) pick = 0;
    for (;;) {
        cur_index = index_of_game();
        menu_ctx c = { game_path, game_title, cur_index, cur_accent, resume, pacer.n, menu_save, menu_load, menu_apply,
                       list_dir, 0, list_epoch };
        static int again;
        c.open_games = again;
        again = 0;
        r = menu_main(games, ngames, &c, &pick);
        if (r == MENU_FOLDER || r == MENU_REFRESH) {
            list_follow(r, &pick);
            again = 1;
            continue;
        }
        /* Issue #91 (B1): before leaving or reopening a game whose battery save failed to write, try once more;
         * if it still fails, warn the player and let them go back so the in-RAM save is not lost silently. */
        int discards_save = (r == MENU_PLAY || r == MENU_QUIT);
        if (r == MENU_RESET) {
            int jit_differs = !!(opened_flags & NDS_OPT_JIT) != !!jit_ready();
            int audio_differs = (audio_flag() & NDS_OPT_AUDIO) != (opened_flags & NDS_OPT_AUDIO);
            discards_save = jit_differs || audio_differs;
        }
        if (discards_save && !platform_quit_requested() && !romsrc_dead() && !state_dead && saves_flush_wait() != 0) {
            if (!menu_ask("The game's save was not written",
                          "Calculator full: the save is not written. Leave anyway and lose it, or go back to the game.",
                          "Go back", "Leave"))
                continue;
        }
        break;
    }
    switch (r) {
    case MENU_PLAY: next_game = pick; quit_game = 1; break;
    case MENU_QUIT: quit_game = 1; quit_program = 1; break;
    case MENU_RESET: game_reset(); break;
    case MENU_SPEEDTEST: proflog_speedtest_start(shown_mask); break;   /* fe/prof1 */
    }
    if (platform_quit_requested()) quit_game = 1;
    if (memcmp(&before, &cfg, sizeof cfg) || memcmp(keys_before, keymap, sizeof keymap)) settings_save();
    if (!quit_game) clock_mode_game(game_path);   /* clock1: the setting's speed again (gpSP open_menu's end) */
    layout_dirty = 1;
    pacer_resync(&pacer, platform_ticks());
    in_menu = 0;
    devices_in_game(!quit_game);
    proflog_menu_close(prof_was);
    return !quit_game;
}

/* ---------------------------------------------------------------- vblank ---- */

static void input(uint32_t next_frame)
{
    pad_state pad;
    uint32_t keys = keymap_ds_keys(platform_key_down), sx = 0, sy = 0;
    int touch = 0;
    platform_touchpad(&pad);
    int bottom_shown = (layout_shown_mask(&view) & NDS_SHOW_BOTTOM) != 0;

    /* touch-peek (L1, top shown): a touch shows the bottom screen, back 30 frames (0.5 s) after release */
    if (cfg.touch_peek && view.layout == LAYOUT_SINGLE && view.swap == 0) {
        if (pad.contact) peek_hold = 30;
        else if (peek_hold) peek_hold--;
        int want = peek_hold > 0;
        if (want != view.peek) { view.peek = want; layout_dirty = 1; apply_shown(); }
        bottom_shown = 1;
    } else if (view.peek) { view.peek = 0; layout_dirty = 1; apply_shown(); }

    int dsx, dsy;
    if (pad.contact && touch_map(pad.x, pad.y, pad.width, pad.height, &dsx, &dsy)) {
        cur_x = dsx;
        cur_y = dsy;
        cursor_idle = 0;
    } else if (cursor_idle < 1000)
        cursor_idle++;
    if (cfg.touch_mode == 1) pen = pad.contact;
    else pen = pad.contact && (pad.click || platform_key_down(KEY_CLICK));
    if (pen && bottom_shown) { touch = 1; sx = (uint32_t) cur_x; sy = (uint32_t) cur_y; }
    cursor_show = bottom_shown && (pad.contact || cursor_idle < 120) && pad.width > 0;
    if (pad.contact != last_contact) platform_log("pad contact %d -> ds %d,%d pen %d", pad.contact, cur_x, cur_y, touch);
    last_contact = pad.contact;

    if (touch != last_pen) platform_log("pen %d at %u,%u", touch, (unsigned) sx, (unsigned) sy);
    last_pen = touch;
    if (platform_script_ds_input(next_frame, &keys, &touch, &sx, &sy)) {}
    nds_core_set_keys(keys);
    nds_core_touch(sx, sy, touch);
}

/* review-usbdrive 1 and 8 (decided after the review): a game on the USB drive writes and reads its states only on
 * a page of their own, the game paused ("SAVING SLOT n" / "LOADING SLOT n", r19's page look), as the menu does: no
 * drive write and no calculator write in a game's frame, the USB-quiet wait first, the sound's bracket around the
 * work (paused sound: nothing to keep playing), the pictures file written there too. Then the game goes on with its
 * pacing reset (the page took seconds). */
static void drive_state_page(int slot, int save)
{
    char a[40];
    int held = clock_mode_hold();   /* clock1: the page and its files at the OS's speed (gpSP: menus normal) */
    in_menu = 1;
    devices_in_game(0);
    sound_gate();
    snprintf(a, sizeof a, save ? "Saving slot %d" : "Loading slot %d", slot);
    menu_page(a, save ? "To the USB drive. Leave the drive in until the game goes on."
                      : "From the USB drive. Leave the drive in until the game goes on.");
    platform_log("drive state page: %s", a);
    int r;
    state_timing timing;
    if (save) {
        r = state_write(slot, 1);
        if (!r) cfg.slot = slot;
    } else {
        /* (review-usbdrive3 R3: saves_state_load makes its own quiet wait and ends it) */
        devices_call_begin();
        r = state_read_slot(slot, &timing);
        devices_call_end();
    }
    char t[48];
    if (save) {
        int why = saves_state_reason();
        snprintf(t, sizeof t, !r ? "SAVED TO SLOT %d" : why == VFS_DRIVE_GONE ? "NO USB DRIVE: SLOT %d NOT SAVED"
                 : why == VFS_DRIVE_UNCERTAIN ? "SAVE INTERRUPTED. CHECK SLOT %d."
                 : why == VFS_DRIVE_FULL ? "USB DRIVE FULL: SLOT %d AS IT WAS" : "SAVE FAILED. SLOT %d IS AS IT WAS.", slot);
        osd_state(t, r ? NULL : thumb_now);
    } else if (r) {
        state_load_failed(r, slot);
    } else {
        const uint16_t *p = state_load_thumbnail(slot, &timing);
        snprintf(t, sizeof t, "LOADED SLOT %d", slot);
        osd_state(t, p);
        restart_audio();
    }
    if (!save) state_log_load(slot, r, &timing);
    in_menu = 0;
    if (!quit_game) clock_mode_release(held);
    layout_dirty = 1;
    pacer_resync(&pacer, platform_ticks());
    devices_in_game(1);
    sound_gate();
}

static void hotkeys(void)
{
    if (keymap_held(ACT_SWAP, platform_key_pressed)) {
        cfg.swap ^= 1;
        set_view();
    }
    if (keymap_held(ACT_LAYOUT, platform_key_pressed)) {
        cfg.layout = (cfg.layout + 1) % LAYOUT_COUNT;
        set_view();
    }
    if (keymap_held(ACT_HUD, platform_key_pressed)) { cfg.hud ^= 1; layout_dirty = 1; }
    if (keymap_held(ACT_FFWD, platform_key_pressed)) {
        /* dec12-pace: gpSP's Fast forward key (nspire_host_main.c do_hotkeys: a toggle, "Fast forward on/off", the
         * timing started over) */
        static uint32_t ff_frames, ff_drawn;
        static uint64_t ff_ticks;
        if (pacer.ff) {
            uint32_t fr = pacer.tot_frames - ff_frames, dr = pacer.tot_drawn - ff_drawn;
            uint32_t ms = (uint32_t) ((pacer.tot_ticks - ff_ticks) * 1000 / TICK_HZ);
            platform_log("fast forward off: %u frames, %u drawn, %u ms", (unsigned) fr, (unsigned) dr, (unsigned) ms);
        } else {
            ff_frames = pacer.tot_frames;
            ff_drawn = pacer.tot_drawn;
            ff_ticks = pacer.tot_ticks;
            platform_log("fast forward on");
        }
        pacer_set_ff(&pacer, !pacer.ff, platform_ticks());
        osd_for(pacer.ff ? "FAST FORWARD ON" : "FAST FORWARD OFF", OSD_SHORT_MS);
        if (cfg.sound) sound_gate();
    }
    int slot_was = cfg.slot;
    if (keymap_held(ACT_SLOT_UP, platform_key_pressed)) cfg.slot = cfg.slot % STATE_SLOTS + 1;
    if (keymap_held(ACT_SLOT_DOWN, platform_key_pressed)) cfg.slot = (cfg.slot + STATE_SLOTS - 2) % STATE_SLOTS + 1;
    if (cfg.slot != slot_was) {   /* fe/polish2: the slot changed, a short toast */
        char st[16];
        snprintf(st, sizeof st, "SLOT %d", cfg.slot);
        osd_for(st, OSD_SHORT_MS);
    }
    if (romsrc_on_drive()) {   /* (review-usbdrive 1, 8: a drive game's states on their page only) */
        if (keymap_held(ACT_SAVE_STATE, platform_key_pressed)) drive_state_page(cfg.slot, 1);
        else if (keymap_held(ACT_LOAD_STATE, platform_key_pressed)) drive_state_page(cfg.slot, 0);
    } else state_save_game(keymap_held(ACT_SAVE_STATE, platform_key_pressed));
    if (!romsrc_on_drive() && keymap_held(ACT_LOAD_STATE, platform_key_pressed)) {
        state_save_finish("a state load");
        char t[40];
        state_timing timing;
        int r = state_read_slot(cfg.slot, &timing);
        if (r) {
            state_load_failed(r, cfg.slot);
        } else {
            const uint16_t *p = state_load_thumbnail(cfg.slot, &timing);
            snprintf(t, sizeof t, "LOADED SLOT %d", cfg.slot);
            osd_state(t, p);
        }
        state_log_load(cfg.slot, r, &timing);
        restart_audio();
    }
    /* the home (on) key in the game: the menu, as menu and esc (its esc/home there goes back, and on the list the
     * program ends: the device layer's quit in order, wherever it is pressed) */
    if (keymap_held(ACT_MENU, platform_key_pressed) || platform_key_pressed(KEY_HOME)) menu_run();
}

/* The PC log's measure of a drive game (branch fe/usbdrive, the brief's point 4): each 60 emulated frames, the ROM
 * reads from the drive in them, their bytes and time, and the sound bracket's calls and the ones its ring ran dry in */
static void drive_second_log(uint32_t frame)
{
    static romsrc_drive_stats last;
    static uint32_t last_calls, last_dry;
    romsrc_drive_stats d;
    uint32_t calls, br, dry, ticks;
    romsrc_drive_stats_get(&d);
    devices_call_counts(&calls, &br, &dry, &ticks);
    if (frame < 60 || d.reads < last.reads) { last = d; last_calls = calls; last_dry = dry; }
    platform_log("drive second %u: %u reads, %u bytes, %u ms inside; bracket calls %u, ring dry %u", (unsigned) (frame / 60),
                 (unsigned) (d.reads - last.reads), (unsigned) (d.bytes - last.bytes),
                 (unsigned) ((uint64_t) (d.ticks - last.ticks) * 1000 / TICK_HZ), (unsigned) (calls - last_calls),
                 (unsigned) (dry - last_dry));
    last = d;
    last_calls = calls;
    last_dry = dry;
}

/* dec05 twod (DEVNOTES "The picture turned straight into the LCD buffer"): when the next frame will be drawn and shown
 * 1:1 by itself in the single layout (what present's direct path takes), the core writes its picture straight into the
 * portrait buffer the next present shows (no 256 x 192 picture, no turn of it); else no target (rgb565 as before). The
 * conditions are present's at the next frame unless something changes them in between (a toast running out): present
 * then takes the picture back (platform_turn_read). */
static void turn_next(void)
{
    uint16_t *at = NULL;
    uint32_t pitch = 0;
    int si = shown_mask == 1u ? 0 : shown_mask == 2u ? 1 : -1;
    if (app_opt_turn && nds_core_set_turn && nds_core_turned && render_next && !layout_dirty && !osd_on && si >= 0 &&
        view.layout == LAYOUT_SINGLE && !(si == 1 && (cursor_show || last_cursor_show))) {
        screen_place pl[2];
        layout_places(&view, pl);
        if (pl[si].kind && !pl[!si].kind && pl[si].r.w == DS_W && pl[si].r.h == DS_H) {
            at = platform_turn_target(pl[si].r, ui_gen, &pitch);
            if (!at) DIAG_COUNT(turn_refused);
        }
    }
    turn_at = NULL;
    if (!nds_core_set_turn) return;
    for (int s = 0; s < 2; s++)
        if (nds_core_set_turn(s, s == si ? at : NULL, pitch)) at = NULL;
    turn_at = at;
    turn_si = si;
}

/* the next frame without a target (after turn_next gave it one, or instead of it) */
static void turn_none(void)
{
    if (nds_core_set_turn) { nds_core_set_turn(0, NULL, 0); nds_core_set_turn(1, NULL, 0); }
    turn_at = NULL;
}

int fe_vblank(const nds_frame_t *f)
{
    int got = 0;
    /* the player left after a failed drive read (drive_lost): this frame ran on reads of 0xFF: nothing of it shown,
     * no input, no save (before the logger's bucket switch: nothing of this frame is the frontend's) */
    if (romsrc_dead()) { quit_game = 1; return 1; }
    int prof_was = prof_switch(PB_PRESENT);   /* fe/prof1: the frontend's buckets (proflog.h) */
    const uint16_t *single_rgb565 = NULL;
    /* dec05 twod: the frame ran with a turn target (turn_next): its picture may be in the next portrait buffer already */
    int turned = turn_at && nds_core_turned ? nds_core_turned(turn_si) : 0;
    int turn_was_void = turn_void;
    if (turn_void) { turn_void = 0; turned = 0; }   /* (F1: not shown; the last picture shown is in pic[], drive_lost) */
    /* (no picture of it at all: what the core wrote there, if anything, is not to be shown) */
    if (turn_at && !turned && !f->rgb565[turn_si]) platform_turn_abandon();
    if (turned) got = 1;
    for (int i = 0; i < 2; i++) {
        if (f->rgb565[i]) {
            /* The single layout may be swapped or peeking. A speed test can also deliver its hidden screen. */
            if (render_next && view.layout == LAYOUT_SINGLE && shown_mask == (1u << i))
                single_rgb565 = f->rgb565[i];
            else {
                memcpy(pic[i], f->rgb565[i], sizeof pic[i]);
                pic_deferred[i] = 0;
            }
            got = 1;
        } else if (f->fb[i]) {
            conv_rgb6_to_565(f->fb[i], pic[i], DS_W * DS_H);
            pic_deferred[i] = 0;
            got = 1;
        }
    }
    platform_note_frame(f->frame_no);
    if (app_opt_hashes) {   /* PC tests: the headless runner's FNV-1a 32 over the internal framebuffer words */
        uint32_t h[2] = { 2166136261u, 2166136261u };
        for (int i = 0; i < 2; i++) {
            const uint8_t *b = (const uint8_t *) f->fb[i];
            for (size_t k = 0; b && k < (size_t) DS_W * DS_H * 4; k++) h[i] = (h[i] ^ b[k]) * 16777619u;
        }
        char t[2][12];
        for (int i = 0; i < 2; i++) snprintf(t[i], sizeof t[i], f->fb[i] ? "%08x" : "-", (unsigned) h[i]);
        platform_log("fhash %u top=%s bottom=%s", (unsigned) f->frame_no, t[0], t[1]);
    }
    /* a skipped frame (render off) is not shown even when the core drew it anyway: the turn costs too */
    int drawn = got && render_next;
    /* fe/polish2: a toast whose time ran out goes at once (the whole picture again: the band under it) */
    if (osd_on && (int32_t) (platform_ticks() - osd_until) >= 0) { osd_on = 0; layout_dirty = 1; }
    int layout_dirty_was = layout_dirty;
    if (drawn && pacer.ff) {
        /* dec12-pace, gpSP ff_wait_taken: in fast forward a picture never replaces one the LCD has not taken yet (it
         * takes the newest at each refresh: two close together, then a gap); the wait is idle, not the frame's cost */
        uint32_t t0 = platform_ticks();
        platform_flip_wait();
        pacer_ff_waited(&pacer, platform_ticks() - t0);
    }
    if (drawn || layout_dirty) present(single_rgb565, drawn ? turned : 0);
    else if (turned == NDS_TURNED) {   /* (not shown: kept, as an rgb565 picture would be) */
        platform_turn_read(turn_at, pic[turn_si]);
        pic_deferred[turn_si] = 0;
        pic_def_src[turn_si] = NULL;
    }
    turn_at = NULL;
    if (osd_new && (drawn || layout_dirty_was)) { osd_new = 0; platform_log("osd shown at frame %u", (unsigned) f->frame_no); }

    if (clock_mode_switched()) pacer_resync(&pacer, platform_ticks());   /* clock1 (review 2, 10): a switch's ~0.1 s */
    uint32_t now = platform_ticks();
    /* dec12-pace: the floor (frameskip_max) and the USB sound for the rule (pacer.h); Off with sound playing is
     * automatic with a floor of 1 (gpSP skip_for_sound) */
    pacer.floor = cfg.skip_max;
    pacer.sound = sound_playing > 0 && devices_sound_state() == DEV_SOUND_PLAYING;
    uint32_t target = pacer_frame(&pacer, drawn, now);
    if (proflog_speedtest_unpaced()) target = now;   /* fe/prof1: the speed test runs flat out */
    /* the sound's frame: the core's samples to the device first (before anything yields to USB), then the OS's
     * time for the device's queue, then the wait (which sleeps in the OS while a device wants it) */
    prof_switch(PB_AUDIO);
    if (cfg.sound) { sound_gate(); audio_pump(); }
    core_sound();   /* spu3: an adapter that came mixes from the next frame */
    prof_switch(PB_PACE);
    uint32_t pace_t = DIAG_T0();   /* logger-off part B: pace split into polls, the sound's and hub's OS time, the wait */
    clock_mode_frame();   /* clock1 (review-clock1 S2-1): the port read live, before any driver of ours is polled */
    devices_poll();
    clock_mode_frame();   /* clock1: a USB device arriving in a raised game -> normal before the OS's time; the watch */
    DIAG_ADD(poll_t, pace_t);
    if (devices_os_time(target)) {
        /* review-fe3 F6 (the donor's nspire_reset_timing after a burst): the stop is not lag, so no frameskip change */
        pacer_resync(&pacer, platform_ticks());
        platform_log("pacer: resync after a USB burst at frame %u", (unsigned) f->frame_no);
    } else if (target != now) {
        uint32_t wait_t = DIAG_T0();
        platform_wait_until(target);
        DIAG_ADD(wait_t, wait_t);
    }

    prof_switch(PB_INPUT);
    proflog_input_frame(f->frame_no);
    platform_poll();
    platform_note_screen("game", NULL);
    input(f->frame_no + 1);
    hotkeys();
    saves_tick();
    /* review-ui U5: a held picture, once USB is quiet; a drive game's only at its page or the menu (review-usbdrive 8) */
    if (thumbs_pending() && !dev_quiet_why() && !romsrc_on_drive()) {
        int held = clock_mode_hold();   /* clock1: a state's picture is a state's write: at the OS's speed */
        thumbs_flush();
        clock_mode_release(held);
    }
    if (platform_quit_requested()) quit_game = 1;

    if (romsrc_on_drive() && f->frame_no % 60 == 59) drive_second_log(f->frame_no);
    if (pacer.n != last_n_logged) {
        if (pacer.n) platform_log("frameskip 1/%d at frame %u", pacer.n, (unsigned) f->frame_no);
        else platform_log("frameskip auto at frame %u", (unsigned) f->frame_no);
        last_n_logged = pacer.n;
    }
    render_next = proflog_speedtest_render(pacer_draw_next(&pacer) || layout_dirty);   /* fe/prof1: the test's own */
    nds_core_set_render(render_next);
    set_ahead();   /* geom2 */
    turn_next();   /* dec05 twod */
    if (turn_was_void) turn_none();   /* (F1) */
    prof_switch(prof_was);
    proflog_frame(f, drawn, pacer.n, view.layout, sound_playing, quit_game);
    const char *st = proflog_speedtest_result();   /* fe/prof1: the speed test's page, then the game where it was */
    /* (review-dec05-B F2: the page's present went into the buffer just given to the core: no target for the next frame) */
    if (st) { menu_message("SPEED TEST", st, 60 * 60); layout_dirty = 1; turn_none(); pacer_resync(&pacer, platform_ticks()); }
    return quit_game;
}

/* ---------------------------------------------------------------- program ---- */

static void message(const char *a, const char *b) { menu_message(a, b, 600); }

/* review-fe3 F1: is there heap for the open? After romsrc_open (its ROM cache is taken first, so nothing large is
 * grabbed after the check), heapneed.c computes the rest (Core, the core's own allocations, the block interpreter's
 * caches, the JIT, the save, the geometry skip) and probes it: the Core's 9.2 MB, the interpreter's largest block and
 * the JIT's arenas each in one piece, the rest in 1 MB pieces, all freed again. app_opt_heap_kb (PC tests): the heap
 * left after the cache, instead of malloc; heap_model_kb (--free-kb): the heap the cache and the open share.
 * fe/polish1: when the rest does not fit beside the cache asked for (4 MB), the cache is cut to what leaves the rest its
 * room (the free heap measured with the cache held: the shortfall in 256 KB steps, then 256 KB at a time) down to
 * MEM_CACHE_MIN_KB, first with the geometry skip and then without it (the skip is worth more than ROM cache above
 * 1 MB: it saves the geometry of every frame not drawn, the cache only file reads while a game loads); before, the
 * cache went from 4 MB to 1 MB at once (a calculator run: 1 MB where 3.7 MB fitted). Then "Not enough memory".
 * Before those two, the 3D engine's display-list cache as well (443 KB in one block, taken at the first display list):
 * uncounted, the ROM cache could take its room, and 3D games ran about 2 ms a frame slower without a word. It is given
 * up before the ROM cache goes under MEM_CACHE_DL_KB. */
uint32_t app_opt_heap_kb;
#define MEM_CACHE_MIN_KB 1024u
#define MEM_CACHE_STEP_KB 256u
#define MEM_CACHE_DL_KB 2048u
uint32_t nds_dl_cache_heap_bytes(void) __attribute__((weak));
static uint32_t mem_limit_kb(void) { return app_opt_heap_kb ? app_opt_heap_kb : heap_model_limit_kb(); }
static int memory_for(const char *path, int jit)
{
    const uint8_t *hdr = romsrc_header();
    uint32_t save = 0;
    if (hdr && app_opt_save_db) {
        int32_t s = app_save_db(hdr, 0);
        save = s > 0 ? (uint32_t) s : s < 0 ? 0x80000u : 0u;
    }
    uint32_t asked = romsrc_cache_bytes() >> 10;
    /* 2: the skip (when asked for) and the display-list cache, 1: the skip, 0: neither */
    for (int stage = nds_dl_cache_heap_bytes ? 2 : app_opt_geomskip != 0; stage >= 0; stage--) {
        int with_geom = stage && app_opt_geomskip;
        uint32_t least = stage < 2 ? MEM_CACHE_MIN_KB : asked < MEM_CACHE_DL_KB ? asked : MEM_CACHE_DL_KB;
        if (stage == 1 && !app_opt_geomskip) continue;
        if (!with_geom && geom_heap_bytes() == 0 && app_opt_geomskip) break;   /* (no skip in this core: tried once) */
        for (int tries = 0; tries < 32; tries++) {
            heap_need h;
            heap_need_compute(&h, romsrc_cache_bytes(), save, 1, jit);   /* every open is a fast-3D one (run_game_body) */
            heap_need_add_drive(&h, romsrc_on_drive(), devices_drive_open_room());
            if (with_geom) heap_need_add_geom(&h);   /* geom2: with the geometry skip's heap first */
            if (stage == 2) heap_need_add_dl(&h);
            platform_log("memory: the open needs %u KB more (core %u, extra %u, block caches %u, jit %u, 3d arena %u, save %u, "
                         "usb drive %u; geometry skip %u; display lists %u; cache %u KB taken; the drive's driver holds %u)", (unsigned) (h.rest >> 10),
                         (unsigned) h.core, (unsigned) h.core_extra, (unsigned) h.blk, (unsigned) h.jit, (unsigned) h.r3d,
                         (unsigned) save, (unsigned) h.drive, (unsigned) h.geom, (unsigned) h.dl, (unsigned) (h.cache >> 10),
                         (unsigned) devices_drive_mem_held());
            int ok = heap_probe(&h, mem_limit_kb());
            uint32_t cache_kb = h.cache >> 10;
            if (ok) {
                if (!with_geom && app_opt_geomskip) platform_log("memory: no room for the geometry skip: it is off for this game");
                if (stage < 2 && nds_dl_cache_heap_bytes) platform_log("memory: no room kept for the display-list cache");
                if (cache_kb < asked) platform_log("memory: the ROM cache is %u KB (%u asked)", (unsigned) cache_kb, (unsigned) asked);
                proflog_memory(h.rest >> 10, cache_kb, 1);   /* fe/prof1 */
                geom_skip = h.geom != 0;
                return 1;
            }
            if (cache_kb <= least) break;
            /* how much is missing with the cache held (the free heap in 32 KB pieces): the cut is that, in 256 KB steps;
             * when the open's large blocks still do not fit, the next round cuts on (by the new shortfall or a step) */
            uint32_t need_kb = (h.rest + 1023) >> 10;
            uint32_t free_kb = app_opt_heap_kb ? app_opt_heap_kb : heap_free_kb_in(need_kb + MEM_CACHE_STEP_KB, 32);
            uint32_t cut = free_kb < need_kb ? need_kb - free_kb : MEM_CACHE_STEP_KB;
            cut = (cut + MEM_CACHE_STEP_KB - 1) / MEM_CACHE_STEP_KB * MEM_CACHE_STEP_KB;
            uint32_t next = cache_kb > least + cut ? cache_kb - cut : least;
            next = next / MEM_CACHE_STEP_KB * MEM_CACHE_STEP_KB;
            if (next < least) next = least;
            uint32_t got = romsrc_cache_shrink(next) >> 10;
            platform_log("memory: the ROM cache cut to %u KB (%u KB free with %u held, %u needed)", (unsigned) got,
                         (unsigned) free_kb, (unsigned) cache_kb, (unsigned) need_kb);
            if (got >= cache_kb) break;   /* (could not give memory back) */
        }
        if (!stage) break;
        /* with less: the cache as asked again, cut again from there */
        romsrc_close();
        if (romsrc_open(path, asked)) return 0;
    }
    proflog_memory(0, romsrc_cache_bytes() >> 10, 0);
    romsrc_close();
    return 0;
}

/* romsrc.h's lost(): a ROM read from the drive failed in play (the drive pulled out, failing). The game stands inside
 * that read: its sound off, the menus' state (no bracket, the OS's time every UI frame), menu.c's page until the
 * file is found again (1: the read is tried again, the game goes on with its pacing reset) or the player leaves (0:
 * its battery save goes to the calculator now, while the core's save memory is still the game's own, and romsrc
 * reads nothing more: fe_vblank ends the game at the next frame keeping nothing of it). */
static int drive_lost(void)
{
    int was = in_menu;
    /* review-dec05-B F1: the core is in mid-frame. The last picture shown into pic[] before the page overwrites where
     * it lives (a portrait buffer when it was turned; the screen buffer when it was drawn there: second pass L1), as
     * menu_run does; the frame being turned is void (fe_vblank) */
    pic_materialize();
    int held = clock_mode_hold();   /* clock1: a page (and maybe the battery save's write): at the OS's speed */
    in_menu = 1;
    devices_in_game(0);
    sound_gate();
    platform_log("drive: a ROM read failed in play at frame %u", (unsigned) nds_core_frame_count());
    int go_on, r = 0;
    for (;;) {
        go_on = menu_drive_lost(romsrc_drive_reopen, game_title);
        if (go_on) break;
        r = saves_hold_now();
        /* review-usbdrive 5: the page promised the save is kept; when it can't be (the calculator full), ask again */
        if (r >= 0 || platform_quit_requested()) break;
        platform_log("drive: the battery save could not be kept on the calculator: asked again");
        if (menu_ask("The game's save could not be kept", "The calculator has no room for it. Leave anyway and lose "
                     "it, or wait: plug the drive back in to go on.", "Wait", "Leave")) break;
    }
    if (!go_on) {
        platform_log("drive: the player left the game; its battery save %s", r < 0 ? "could not be kept (lost, said)" : r ? "kept on the calculator" : "had nothing new");
        quit_game = 1;
        /* FE_API 5: the core stops at the end of the scheduler task it is in, without the rest of the frame on 0xFF
         * reads (romsrc dead) and without handing that frame over (review-usbdrive's Leave) */
        nds_core_request_stop();
    }
    in_menu = was;
    if (go_on && turn_at) turn_void = 1;   /* (F1; a game that is left hands no frame over) */
    if (go_on) clock_mode_release(held);
    layout_dirty = 1;
    pacer_resync(&pacer, platform_ticks());
    if (go_on && !in_menu) { devices_in_game(1); sound_gate(); }
    return go_on;
}

static void run_game_body(const char *path)
{
    const char *file = strrchr(path, '/');
    file = file ? file + 1 : path;
    do {
        reopen_game = quit_game = state_dead = 0;
        pic_deferred[0] = pic_deferred[1] = 0;
        turn_void = 0;   /* (second pass N1: a game left in a void frame never handed that frame over) */
        turn_at = NULL;
        /* the fast CPU (jitmode.h): its self-test once a run, here before the ROM cache takes the heap (review-fejit
         * 1); jit_why: the toast when it is on but this game runs without it (review-fejit 9) */
        const char *jit_why = NULL;
        int jit = jit_wanted(&jit_why);
        int r = romsrc_open(path, app_opt_cache_kb);
        if (r) {
            if (vfs_on_drive(path))   /* (the drive's reasons: gone, split, unreadable) */
                message("Can't open this game", r == -3 ? "Not enough memory for the ROM cache"
                        : r == -4 ? "A split .ndz on the USB drive: pack it again as one file (tools/ndz.py --split 0)"
                        : r == -2 ? "This file on the USB drive is not a DS game, or it is damaged"
                        : devices_drive_state() != DEV_DRIVE_READY ? devices_drive_text() : "The USB drive could not read it");
            else message("Can't open this game", r == -3 ? "Not enough memory for the ROM cache" : path);
            return;
        }
        /* the probe counts the JIT's heap; a game that fits only without it opens without it */
        if (!memory_for(path, jit)) {
            if (!jit || romsrc_open(path, app_opt_cache_kb) || !memory_for(path, 0)) {
                message("Not enough memory for this game", "Close other documents first, then start ndspire again");
                return;
            }
            platform_log("memory: this game opens without the fast cpu");
            jit = 0;
            jit_why = JIT_TOAST_MEMORY;
        }
        noods_set_save_db(app_save_db);
        opt.version = FE_API_VERSION;
        /* FE_API 3: the calculator draws 3D with the fast rasteriser (no setting: decided for the player; it falls back
         * to the exact one by itself when its 640 KB arena is not there). nds_core_reset keeps the open's options. */
        opt.flags = NDS_OPT_ROM_STREAM | NDS_OPT_R3D_FAST | (app_opt_save_db ? NDS_OPT_SAVE_DB : 0) | audio_flag();
        /* FE_API 8 (draw5): the picture handed over as RGB565 (fe_vblank's rgb565 branch): no setting, decided for
         * the player. Not with --hashes: those are over the framebuffers */
        if (app_opt_rgb565 && !app_opt_hashes) opt.flags |= NDS_OPT_RGB565;
        told_mixing = 0;
        opt.frameskip = cfg.frameskip ? (uint32_t) cfg.frameskip - 1 : 255;
        opt.rom_cache_kb = app_opt_cache_kb;
        /* FE_API 4: the marker RUNNING <game> in the program file before an open with the JIT (jitmode.h) */
        if (jit && jit_opening(file, &jit_why)) opt.flags |= NDS_OPT_JIT;
        sram_mode_before_open();   /* M7: the setting takes effect at this open */
        /* review-dec05-C F1: the lazy geometry path takes the same 456 KB recording as the skip: only when memory_for
         * kept the heap for it (read when the core is built; nds_core_reset builds it with the same value) */
        if (&nds_geom_lazy) nds_geom_lazy = geom_skip ? 1 : 0;
        harvest_apply(cfg.harvest);   /* review F3: the dec12-harvest set as the settings say (harvest.h) */
        proflog_buckets(cfg.proflog);   /* logger-off: the buckets (and the core's wrapped tasks) only when asked */
        proflog_diag(cfg.proflog);      /* logger-off part B: and the diagnostic D lines (diag.h) */
        sndhle_apply(cfg.sndhle);     /* perf/snd-hle: the audible ARM7 sound-driver HLE as the settings say */
        r = nds_core_open(&opt);
        if (r == -3 && (opt.flags & NDS_OPT_JIT)) {
            /* the JIT's heap was not there after all (the core freed everything): once more without it */
            platform_log("open with the fast cpu: %d: again without it", r);
            opt.flags &= ~NDS_OPT_JIT;
            jit_why = JIT_TOAST_MEMORY;
            r = nds_core_open(&opt);
        }
        nds_jit_info_t ji;
        int jit_on = !r && (opt.flags & NDS_OPT_JIT) && !nds_jit_info(&ji) && ji.on;
        if (!r && (opt.flags & NDS_OPT_JIT) && !jit_on) jit_why = JIT_TOAST_NOJIT;
        jit_opened(jit_on);   /* the marker OK again unless it runs */
        sram_mode_after("open");
        if (!jit_on) opt.flags &= ~NDS_OPT_JIT;   /* (opened_flags: what the core really runs, for Restart game) */
        if (r) {
            romsrc_close();
            char e[48];
            snprintf(e, sizeof e, "error %d (memory or ROM)", r);
            message("The emulator could not start", e);
            return;
        }
        platform_log("open %s (save db %d)", path, app_opt_save_db);
        platform_log("core mixing %d", (opt.flags & NDS_OPT_AUDIO) != 0);
        platform_log("3d: %s", app_r3d_text());
        opened_flags = opt.flags;
        pending_slot = 0;
        audio_new_game();
        if (romsrc_header()) saves_set_code(romsrc_header() + 0x0C);
        saves_set_no_save(app_opt_save_db && romsrc_header() && app_save_db(romsrc_header(), 0) == 0);
        saves_open(path);
        thumbs_open(path);
        restart_audio();
        shown_mask = 0xFFFFFFFFu;
        view.peek = 0;
        peek_hold = 0;
        set_view();
        if (jit_why) app_osd(jit_why);   /* a toast in the game, not a page: the game starts all the same */
        /* clock1: the setting's speed for the game, applied at once as gpSP does before emulation_loop (no check) */
        clock_mode_game(path);
        pacer_init(&pacer, cfg.frameskip);
        last_n_logged = -1;   /* (dec12-pace: automatic's n is 0: logged too) */
        pacer_resync(&pacer, platform_ticks());
        render_next = 1;
        nds_core_set_render(1);
        set_ahead();   /* geom2: on or off for this open (the core keeps the last mask across opens) */
        platform_log("geometry skip: %s", geom_skip ? "on" : !app_opt_geomskip ? "off (not asked)" : "off (no heap)");
        proflog_geomskip(geom_skip ? PROFLOG_GEOM_ON : !geom_heap_bytes() ? PROFLOG_GEOM_NONE : !app_opt_geomskip ?
                         PROFLOG_GEOM_NOT_ASKED : PROFLOG_GEOM_NO_HEAP, geom_heap_bytes() >> 10);
        input(nds_core_frame_count());
        romsrc_set_lost(drive_lost);
        romsrc_playing(1);
        devices_in_game(1);
        proflog_game_open(path, game_title, &opt, jit_on);   /* fe/prof1: the header; the cpu bucket from here */
        uint32_t frames = nds_core_run(0xFFFFFFFFu);
        if (noods_geom_stats) {
            noods_geom_stats_t g;
            noods_geom_stats(&g);
            platform_log("geometry skip: %u of %u 3D frames left unbuilt, %u replays (%u commands), %u RAM_COUNT reads",
                         (unsigned) g.skipped_swaps, (unsigned) g.swaps, (unsigned) g.replays, (unsigned) g.replay_cmds,
                         (unsigned) g.ramcount_reads);
        }
        devices_in_game(0);
        romsrc_playing(0);
        {   /* dec12-pace: the game's pace in all (tests: fe_e2e) */
            uint32_t ms = (uint32_t) (pacer.tot_ticks * 1000 / TICK_HZ), d = ms ? ms : 1;
            platform_log("pacer: %u frames, %u drawn, %u ms: %u.%u game fps, %u.%u pictures a second", (unsigned) pacer.tot_frames,
                         (unsigned) pacer.tot_drawn, (unsigned) ms, (unsigned) (pacer.tot_frames * 10000ull / d / 10),
                         (unsigned) (pacer.tot_frames * 10000ull / d % 10), (unsigned) (pacer.tot_drawn * 10000ull / d / 10),
                         (unsigned) (pacer.tot_drawn * 10000ull / d % 10));
        }
        platform_log("game ended at frame %u", (unsigned) frames);
        /* left after a failed drive read, or a state whose read failed part-way (review-usbdrive2 N2): nothing of the
         * game after that is kept */
        int dead = romsrc_dead() || state_dead;
        if (dead) { pending_slot = 0; saves_drop(); thumbs_drop(); }
        if (romsrc_on_drive()) {
            romsrc_drive_stats ds;
            romsrc_drive_stats_get(&ds);
            platform_log("drive reads in play: %u reads, %u bytes, %u ms inside, longest %u ms, failed %u, reopened %u, "
                         "over %u frames", (unsigned) ds.reads, (unsigned) ds.bytes,
                         (unsigned) ((uint64_t) ds.ticks * 1000 / TICK_HZ), (unsigned) ((uint64_t) ds.max_ticks * 1000 / TICK_HZ),
                         (unsigned) ds.failed, (unsigned) ds.reopens, (unsigned) frames);
            uint32_t calls, br, dry, ticks;
            devices_call_counts(&calls, &br, &dry, &ticks);
            platform_log("drive bracket: %u calls, %u with the adapter streaming, its ring dry in %u, %u ms in them",
                         (unsigned) calls, (unsigned) br, (unsigned) dry, (unsigned) ((uint64_t) ticks * 1000 / TICK_HZ));
        }
        state_save_finish("the game's end");
        in_menu = 1;
        sound_gate();
        clock_mode_normal();   /* clock1: the OS's speed after the sound is gated, before the files (gpSP leave_game) */
        saves_flush_wait();
        proflog_game_close(frames);   /* fe/prof1: the summary, the log written */
        saves_close();
        thumbs_close();
        audio_stop();
        jit_closing();   /* nds_jit_info's numbers, while the core is open */
        pic_deferred[0] = pic_deferred[1] = 0;
        pic_def_src[0] = pic_def_src[1] = NULL;
        nds_core_close();
        sram_mode_after("close");
        jit_closed();    /* the marker OK, written just below */
        romsrc_close();
        settings_save();
        in_menu = 0;
    } while (reopen_game && !platform_quit_requested());
}

/* The accent of a game that is not in the list (--game): from its banner. */
static uint16_t accent_of_file(const char *path)
{
    static uint8_t hdr[0x200], ban[0x840];
    return romsrc_peek(path, hdr, ban) ? 0 : uk_accent_of(ban);
}

static void run_game(const char *path, const char *title, int index)
{
    snprintf(game_path, sizeof game_path, "%s", path);
    snprintf(game_title, sizeof game_title, "%s", title);
    cur_index = index;
    cur_accent = index >= 0 ? games[index].accent : accent_of_file(path);
    next_game = -1;
    quit_program = 0;
    run_game_body(path);
    game_path[0] = 0;
    cur_index = -1;
}

int app_main(void)
{
    config_defaults();
    config_load();
    /* the fast CPU's marker (jitmode.h), before USB starts; ESC held at the start switches it off (review-fejit 1) */
    platform_poll();
    jit_boot(platform_key_down(KEY_ESC));
    sram_mode_boot(platform_key_down(KEY_ESC));   /* M7: its marker, a run's mapping undone, the hot code mapped */
    clock_mode_boot(platform_key_down(KEY_ESC));  /* clock1: gpSP's freeze marker, ESC: CPU SPEED normal */
    if (app_opt_frameskip >= 0) cfg.frameskip = app_opt_frameskip;
    if (app_opt_skip_max >= 1 && app_opt_skip_max <= PACER_FLOOR_MAX) cfg.skip_max = app_opt_skip_max;
    if (app_opt_help_seen) cfg.help_seen = 1;
    platform_log("settings: layout %d swap %d frameskip %d hud %d sound %d volume %d touch %d peek %d slot %d help %d",
                 cfg.layout, cfg.swap, cfg.frameskip, cfg.hud, cfg.sound, cfg.volume, cfg.touch_mode, cfg.touch_peek,
                 cfg.slot, cfg.help_seen);
    const char *last = devices_start(cfg.sound != 0);
    if (last) message(last, "If it froze: send nds4nspire_usb.txt.tns from znds4nspire_files");
    /* jitmode.h: the fast CPU was switched off at this start (NOWRITE: in this start only, the file could not be
     * written; the next start finds the same and says it again) */
    int jn = jit_boot_notice();
    const char *sram_text, *sram_title = sram_mode_boot_notice(&sram_text);
    /* clock1 (review 2 of clock1, 7): a start that found the raised speed's marker and another one: one page first that
     * names all that was switched off (the raised speed the likely cause), then each setting's own */
    if (clock_mode_marker_found() && ((jn & JIT_NOTICE_UNFINISHED) || sram_title)) {
        char t[200];
        /* (fe/trim: the fast CPU and on-chip memory have no tile: they are on again at the next start) */
        snprintf(t, sizeof t, "CPU speed set to normal%s%s. The raised speed is the likely cause; the others are on again "
                 "at the next start.", (jn & JIT_NOTICE_UNFINISHED) ? ", the fast CPU switched off" : "",
                 sram_title ? ", on-chip memory switched off" : "");
        message("A run at a raised CPU speed did not end", t);
    }
    if (jn & JIT_NOTICE_UNFINISHED)
        message("The fast CPU was switched off", jn & JIT_NOTICE_NOWRITE
                ? "The last start with it did not finish. The settings could not be written: off for this start only."
                : "The last start with it did not finish. Off for this start only; holding ESC while ndspire starts "
                  "also switches it off.");
    else if (jn & JIT_NOTICE_ESC)   /* (fe/trim: no tile: on again at the next start, written or not) */
        message("The fast CPU was switched off: ESC was held.", "Off for this start only.");
    if (sram_title) message(sram_title, sram_text);
    const char *clock_text, *clock_title = clock_mode_boot_notice(&clock_text);
    if (clock_title) message(clock_title, clock_text);
    int pick = 0;
    /* the last game: a file of the calculator's list, or one on the drive ("usb:/..."): the USB DRIVE item then */
    list_load("", vfs_on_drive(cfg.last_game) ? "usb:/" : cfg.last_game, &pick);
    int play = -1;
    if (app_opt_game) {
        /* the PC's --game: this game at once, no menu before it (and no help page); the program ends with it unless
         * its menu picked another game */
        const char *t = strrchr(app_opt_game, '/');
        /* a game on the drive: the drive offered and opened first (the menus' OS time, 10 s at the most) */
        for (int i = 0; vfs_on_drive(app_opt_game) && i < 600 && devices_drive_state() != DEV_DRIVE_READY &&
                        !platform_quit_requested(); i++) {
            devices_menu_tick();
            if (devices_drive_state() == DEV_DRIVE_OPENING) devices_drive_open();
            platform_wait_ui(platform_ticks() + TICK_HZ / 60);
        }
        run_game(app_opt_game, t ? t + 1 : app_opt_game, -1);
        play = quit_program ? -1 : next_game;
        if (play < 0) goto out;
    }
    int again = 0;
    while (!platform_quit_requested()) {
        if (play < 0) {
            menu_ctx c = { NULL, NULL, -1, 0, NULL, 0, NULL, NULL, menu_apply, list_dir, again, list_epoch };
            uint8_t keys_before[ACT_COUNT][KEY_SLOTS];
            app_config before = cfg;
            memcpy(keys_before, keymap, sizeof keymap);
            int r = menu_main(games, ngames, &c, &pick);
            if (memcmp(&before, &cfg, sizeof cfg) || memcmp(keys_before, keymap, sizeof keymap)) settings_save();
            again = 0;
            if (r == MENU_FOLDER || r == MENU_REFRESH) { list_follow(r, &pick); again = 1; continue; }
            if (r != MENU_PLAY) break;
            play = pick;
        }
        if (play < 0 || play >= ngames || games[play].kind != GE_GAME) { play = -1; continue; }
        if (!cfg.help_seen) {   /* the first game: the keys first (shown once) */
            menu_help(1);
            settings_save();
        }
        char path[600];
        list_path(play, path, sizeof path);
        /* (a game on the drive: its whole path, "usb:/nds/x.ndz", when it fits the settings' 127 characters) */
        snprintf(cfg.last_game, sizeof cfg.last_game, "%s", list_dir[0] && strlen(path) < sizeof cfg.last_game ? path : games[play].file);
        pick = play;
        run_game(path, games[play].title, play);
        if (quit_program) break;
        play = next_game;
        if (play >= 0) again = 1;
    }
out:
    free(games);
    clock_mode_quit();  /* clock1: gpSP's quit(): the clock normal and its marker gone, before the SRAM's stop */
    if (clock_mode_raised())   /* (gpSP's four tries failed: the marker kept with why; the OS would run raised) */
        message("The CPU speed could not be put back", "Reset the calculator before using it. The next start of ndspire "
                "sets CPU speed to normal.");
    sram_mode_quit();   /* M7: gpSP's quit order: the mappings off before the last writes and the USB shutdowns */
    settings_save();
    devices_quit();
    proflog_quit();   /* fe/prof1: after the USB shutdowns */
    return 0;
}
