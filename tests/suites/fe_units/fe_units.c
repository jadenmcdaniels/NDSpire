/* fe_units: the frontend's modules (src/app) on a fake platform and core (fake.c). */
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include "audio.h"
#include "banner.h"
#include "check.h"
#include "ptimer.h"
#include "config.h"
#include "fake.h"
#include "fe_api.h"
#include "gamelist.h"
#include "harvest.h"
#include "jitmode.h"
#include "keymap.h"
#include "layout.h"
#include "pacer.h"
#include "proflog.h"
#include "diag.h"
#include "romsrc.h"
#include "saves.h"
#include "selfstore.h"
#include "srammode.h"
#include "../core/sram/sram.h"
#include "clockmode.h"
#include "nspire_clock_compat.h"   /* clock1: gpSP's fake switch's knobs (NSPIRE_CLOCK_FAKE_HW) */
#include "dev_quiet.h"
#include "thumbs.h"
#include "uikit.h"

#define DIR "build/tests/fe_units"

static int exists(const char *p) { struct stat st; return stat(p, &st) == 0; }
static long fsize(const char *p) { struct stat st; return stat(p, &st) ? -1 : (long) st.st_size; }
static uint32_t rnd(void) { static uint32_t s = 12345; s = s * 1103515245u + 12345u; return s >> 8; }

/* ---------------------------------------------------------------- layouts ---- */
static int overlap(app_rect a, app_rect b)
{
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}
static int inside(app_rect a) { return a.x >= 0 && a.y >= 0 && a.x + a.w <= SCREEN_W && a.y + a.h <= SCREEN_H; }

static void test_geometry(void)
{
    static const struct { int layout, swap; int r[2][5]; uint32_t mask; } want[] = {
        { LAYOUT_SINGLE, 0, { { 32, 24, 256, 192, PLACE_1X }, { 0, 0, 0, 0, 0 } }, 1 },
        { LAYOUT_SINGLE, 1, { { 0, 0, 0, 0, 0 }, { 32, 24, 256, 192, PLACE_1X } }, 2 },
        { LAYOUT_INSET, 0, { { 0, 24, 256, 192, PLACE_1X }, { 256, 24, 64, 48, PLACE_QUARTER } }, 3 },
        { LAYOUT_INSET, 1, { { 256, 24, 64, 48, PLACE_QUARTER }, { 0, 24, 256, 192, PLACE_1X } }, 3 },
        { LAYOUT_SIDE, 0, { { 0, 60, 160, 120, PLACE_5_8 }, { 160, 60, 160, 120, PLACE_5_8 } }, 3 },
        { LAYOUT_SIDE, 1, { { 160, 60, 160, 120, PLACE_5_8 }, { 0, 60, 160, 120, PLACE_5_8 } }, 3 },
        { LAYOUT_STACKED, 0, { { 80, 0, 160, 120, PLACE_5_8 }, { 80, 120, 160, 120, PLACE_5_8 } }, 3 },
        { LAYOUT_STACKED, 1, { { 80, 120, 160, 120, PLACE_5_8 }, { 80, 0, 160, 120, PLACE_5_8 } }, 3 },
    };
    for (unsigned i = 0; i < sizeof want / sizeof *want; i++) {
        view_state v = { want[i].layout, want[i].swap, 0 };
        screen_place p[2];
        layout_places(&v, p);
        for (int s = 0; s < 2; s++) {
            CHECK_EQ_U32(p[s].r.x, want[i].r[s][0]);
            CHECK_EQ_U32(p[s].r.y, want[i].r[s][1]);
            CHECK_EQ_U32(p[s].r.w, want[i].r[s][2]);
            CHECK_EQ_U32(p[s].r.h, want[i].r[s][3]);
            CHECK_EQ_U32(p[s].kind, want[i].r[s][4]);
            if (p[s].kind) CHECK(inside(p[s].r));
        }
        CHECK_EQ_U32(layout_shown_mask(&v), want[i].mask);
        if (p[0].kind && p[1].kind) CHECK(!overlap(p[0].r, p[1].r));
        app_rect h = layout_hud_rect(&v);
        CHECK(inside(h));
        for (int s = 0; s < 2; s++) if (p[s].kind) CHECK(!overlap(h, p[s].r));
    }
    /* touch-peek: L1 with the top first shows the bottom while active */
    view_state v = { LAYOUT_SINGLE, 0, 1 };
    CHECK_EQ_U32(layout_shown_mask(&v), NDS_SHOW_BOTTOM);
}

static void test_conv(void)
{
    uint32_t src[8] = { 0x3FFFF, 2, 1, 1u << 6, 2u << 12, 63u << 12, 63u << 6, 0 };
    uint16_t out[8];
    conv_rgb6_to_565(src, out, 8);
    CHECK_EQ_U32(out[0], 0xFFFF);
    CHECK_EQ_U32(out[1], 0x0800);
    CHECK_EQ_U32(out[2], 0x0000);
    CHECK_EQ_U32(out[3], 0x0020);
    CHECK_EQ_U32(out[4], 0x0001);
    CHECK_EQ_U32(out[5], 0x001F);
    CHECK_EQ_U32(out[6], 0x07E0);
    CHECK_EQ_U32(out[7], 0);
}

static uint16_t pic[DS_W * DS_H], buf[SCREEN_W * SCREEN_H];

static void test_draw_1x(void)
{
    for (int i = 0; i < DS_W * DS_H; i++) pic[i] = (uint16_t) rnd();
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) buf[i] = 0xABCD;
    screen_place p = { { 32, 24, 256, 192 }, PLACE_1X };
    layout_draw_screen(buf, &p, pic);
    int bad = 0, outside = 0;
    for (int y = 0; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x++) {
            int in = x >= 32 && x < 288 && y >= 24 && y < 216;
            if (in) bad += buf[y * SCREEN_W + x] != pic[(y - 24) * DS_W + x - 32];
            else outside += buf[y * SCREEN_W + x] != 0xABCD;
        }
    CHECK_EQ_U32(bad, 0);
    CHECK_EQ_U32(outside, 0);
}

/* Retaining the raw game picture for a menu or thumbnail must survive both kinds of
 * later writes: a core buffer reused for the next frame and overlays on the landscape. */
static void test_blit_1x_retain(void)
{
    static uint16_t input[DS_W * DS_H + 1], saved[DS_W * DS_H + 2];
    const uint16_t guard = 0x5AA5;
    for (unsigned i = 0; i < DS_W * DS_H; i++)
        pic[i] = input[i + 1] = (uint16_t)((i * 2654435761u) >> 16);
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) buf[i] = guard;
    saved[0] = saved[DS_W * DS_H + 1] = guard;
    /* The input, retained picture and landscape origin can each be halfword-aligned. */
    blit_1x_retain(input + 1, saved + 1, buf + 23 * SCREEN_W + 31, SCREEN_W);
    memset(input, 0, sizeof input);
    int wrong = 0;
    for (int y = 0; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x++) {
            int dx = x - 31, dy = y - 23;
            uint16_t expected = dx >= 0 && dx < DS_W && dy >= 0 && dy < DS_H
                              ? pic[dy * DS_W + dx] : guard;
            wrong += buf[y * SCREEN_W + x] != expected;
        }
    CHECK_EQ_U32(wrong, 0);
    memset(buf, 0, sizeof buf);
    CHECK_MEM(saved + 1, pic, sizeof pic);
    CHECK_EQ_U32(saved[0], guard);
    CHECK_EQ_U32(saved[DS_W * DS_H + 1], guard);
}

/* The exact area average of the 8:5 box over a smooth pattern, per channel, against the integer scaler. */
static void test_scale(void)
{
    for (int y = 0; y < DS_H; y++)
        for (int x = 0; x < DS_W; x++) {
            int r = (x * 31) / 255, g = (y * 63) / 191, b = ((x + y) * 31) / 446;
            pic[y * DS_W + x] = (uint16_t) (r << 11 | g << 5 | b);
        }
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) buf[i] = 0xABCD;
    screen_place p = { { 0, 60, 160, 120 }, PLACE_5_8 };
    layout_draw_screen(buf, &p, pic);
    int maxerr = 0, outside = 0;
    for (int oy = 0; oy < 120; oy++)
        for (int ox = 0; ox < 160; ox++) {
            double acc[3] = { 0, 0, 0 };
            for (int sy = 0; sy < DS_H; sy++) {
                double wy = fmin(sy + 1, (oy + 1) * 1.6) - fmax(sy, oy * 1.6);
                if (wy <= 0) continue;
                for (int sx = 0; sx < DS_W; sx++) {
                    double wx = fmin(sx + 1, (ox + 1) * 1.6) - fmax(sx, ox * 1.6);
                    if (wx <= 0) continue;
                    uint16_t c = pic[sy * DS_W + sx];
                    acc[0] += wx * wy * (c >> 11); acc[1] += wx * wy * ((c >> 5) & 63); acc[2] += wx * wy * (c & 31);
                }
            }
            uint16_t got = buf[(60 + oy) * SCREEN_W + ox];
            int ch[3] = { got >> 11, (got >> 5) & 63, got & 31 };
            for (int k = 0; k < 3; k++) {
                int e = (int) fabs(acc[k] / 2.56 - ch[k]);
                if (e > maxerr) maxerr = e;
            }
        }
    for (int y = 0; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x++)
            if (!(x < 160 && y >= 60 && y < 180)) outside += buf[y * SCREEN_W + x] != 0xABCD;
    CHECK(maxerr <= 2);   /* two truncating 8ths: under 2 steps low at most */
    CHECK_EQ_U32(outside, 0);
    /* Both passes truncate independently. Check all RGB565 channels across tile boundaries. */
    for (unsigned i = 0; i < DS_W * DS_H; i++) pic[i] = (uint16_t)((i * 2654435761u) >> 16);
    scale_5_8(pic, buf + 1, SCREEN_W);
    uint32_t hash = 2166136261u;
    for (int y = 0; y < 120; y++)
        for (int x = 0; x < 160; x++)
            hash = (hash ^ buf[1 + y * SCREEN_W + x]) * 16777619u;
    CHECK_EQ_U32(hash, 0x883e1df7u);
    /* a flat colour stays exactly that colour, through both scalers */
    for (int i = 0; i < DS_W * DS_H; i++) pic[i] = 0x7BEF;
    scale_5_8(pic, buf, SCREEN_W);
    scale_quarter(pic, buf + 192 * SCREEN_W, SCREEN_W);
    int flat = 0;
    for (int y = 0; y < 120; y++) for (int x = 0; x < 160; x++) flat += buf[y * SCREEN_W + x] != 0x7BEF;
    for (int y = 0; y < 48; y++) for (int x = 0; x < 64; x++) flat += buf[(192 + y) * SCREEN_W + x] != 0x7BEF;
    CHECK_EQ_U32(flat, 0);
}

/* ---------------------------------------------------------------- touch ---- */
static void test_touch(void)
{
    static const int cases[][4] = {   /* pad x, pad y (y up), DS x, DS y */
        { 0, 0, 0, 191 }, { 2327, 0, 255, 191 }, { 0, 1690, 0, 0 }, { 2327, 1690, 255, 0 }, { 1164, 845, 128, 96 },
        { 20, 15, 0, 191 },   /* inside the 2% dead zone */
    };
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
        int x, y;
        CHECK(touch_map(cases[i][0], cases[i][1], 2328, 1691, &x, &y));
        CHECK_EQ_U32(x, cases[i][2]);
        CHECK_EQ_U32(y, cases[i][3]);
    }
    int x, y;
    CHECK(!touch_map(5, 5, 0, 0, &x, &y));
    /* where each layout draws the corners and the centre of the bottom screen; nothing when it is hidden */
    for (int l = 0; l < LAYOUT_COUNT; l++)
        for (int sw = 0; sw < 2; sw++) {
            view_state v = { l, sw, 0 };
            screen_place p[2];
            layout_places(&v, p);
            int sx, sy;
            if (!p[1].kind) { CHECK(!touch_to_screen(&p[1], 0, 0, &sx, &sy)); continue; }
            static const int c[][2] = { { 0, 0 }, { 255, 0 }, { 0, 191 }, { 255, 191 }, { 128, 96 } };
            for (int k = 0; k < 5; k++) {
                CHECK(touch_to_screen(&p[1], c[k][0], c[k][1], &sx, &sy));
                CHECK(sx >= p[1].r.x && sx < p[1].r.x + p[1].r.w && sy >= p[1].r.y && sy < p[1].r.y + p[1].r.h);
                if (k == 0) CHECK(sx == p[1].r.x && sy == p[1].r.y);
                if (k == 3) CHECK(sx == p[1].r.x + p[1].r.w - 1 && sy == p[1].r.y + p[1].r.h - 1);
            }
        }
}

/* ---------------------------------------------------------------- keys ---- */
static int down_key;
static int down_one(int k) { return k == down_key; }

static void test_keys(void)
{
    keymap_defaults();
    static const struct { int act; const char *key; } want[] = {
        { ACT_A, "del" }, { ACT_B, "var" }, { ACT_X, "cat" }, { ACT_Y, "frac" }, { ACT_L, "scratch" }, { ACT_R, "doc" },
        { ACT_START, "shift" }, { ACT_SELECT, "ctrl" }, { ACT_UP, "8" }, { ACT_DOWN, "5" }, { ACT_LEFT, "4" },
        { ACT_RIGHT, "6" }, { ACT_MENU, "menu" }, { ACT_SWAP, "tab" }, { ACT_LAYOUT, "=" },
    };
    for (unsigned i = 0; i < sizeof want / sizeof *want; i++) {
        CHECK(!strcmp(keymap_key_name(keymap[want[i].act][0]), want[i].key));
        down_key = keymap_key_by_name(want[i].key);
        CHECK(keymap_held(want[i].act, down_one));
        if (want[i].act < ACT_DS_COUNT) CHECK_EQ_U32(keymap_ds_keys(down_one), 1u << want[i].act);
        else CHECK_EQ_U32(keymap_ds_keys(down_one), 0);
    }
    /* no key does two jobs by default */
    int clash = 0;
    for (int a = 0; a < ACT_COUNT; a++)
        for (int s = 0; s < KEY_SLOTS; s++)
            for (int b = 0; b < ACT_COUNT; b++)
                for (int t = 0; t < KEY_SLOTS; t++)
                    if ((a != b || s != t) && keymap[a][s] && keymap[a][s] == keymap[b][t]) clash++;
    CHECK_EQ_U32(clash, 0);
    CHECK_EQ_U32(keymap_ds_keys(down_one) & ~0xFFFu, 0);
}

/* fe/polish1 item 6a: the present's rectangles each place once */
static void test_rects_cover(void)
{
    app_rect in[9] = { { 32, 24, 256, 192 }, { 0, 0, 80, 16 }, { 32, 24, 256, 192 }, { 0, 0, 80, 16 },
                       { 32, 24, 256, 192 }, { 40, 30, 10, 10 }, { 0, 0, 0, 5 }, { 280, 200, 60, 60 }, { 0, 0, 80, 16 } };
    app_rect out[9];
    int m = platform_rects_cover(in, 9, out);
    CHECK_EQ_U32(m, 3);   /* the screen once, the HUD once, the one that sticks out; the inner one and the empty one gone */
    if (m == 3) {
        CHECK(out[0].x == 32 && out[0].w == 256 && out[1].x == 0 && out[1].w == 80 && out[2].x == 280);
    }
    CHECK_EQ_U32(platform_rects_cover(in, 0, out), 0);
}

/* ---------------------------------------------------------------- pacer ---- */
/* dec12-pace: gpSP r19's rule (pacer.h). A run of synthetic costs (ms: a frame not drawn e +- es, the extra of a drawn
 * one d +- ds, uniform), on virtual ticks with a model LCD that refreshes 60 times a second and shows the newest
 * picture flipped before each refresh (fast forward: a picture waits for the LCD to take the last one, as app.c's
 * platform_flip_wait). Results over the last 40 s of 45: game frames a second, pictures drawn and shown a second.
 * Only pacer_init, pacer_frame and pacer_draw_next unless floor, fast forward or sound are asked (the old pacer.c
 * has those three: pace_old_policy.c in DEVNOTES "dec12-pace" ran the same costs on it). */
typedef struct { double fps, drawn, shown, speed; int max_run; } pace_res;
static uint32_t pace_s;
static double pace_sleep_ms;   /* a stall of this many ms in one frame in 10 (OS time, a drive read) */
static uint32_t pace_rnd(void) { pace_s = pace_s * 1103515245u + 12345u; return pace_s >> 8; }
static uint32_t pace_cost(double m, double spread)
{
    int32_t base = (int32_t) (m * 32.768 + 0.5), sp = (int32_t) (spread * 32.768 + 0.5);
    if (sp) base += (int32_t) (pace_rnd() % (uint32_t) (2 * sp + 1)) - sp;
    return base < 1 ? 1 : (uint32_t) base;
}
static uint64_t lcd_after(uint64_t t) { return ((t * 60 / TICK_HZ + 1) * TICK_HZ + 59) / 60; }
static pace_res pace_run(int manual, int floor, int ff, int sound, double e, double es, double d, double ds)
{
    pacer_t p;
    pacer_init(&p, manual);
    if (floor) p.floor = floor;
    p.sound = sound;
    pace_s = 4242;
    uint64_t now = 100000, flip = 0, seen = 0, next_ref = lcd_after(now), t0 = 0;
    if (ff) pacer_set_ff(&p, 1, (uint32_t) now);
    else pacer_resync(&p, (uint32_t) now);
    uint32_t frames = 0, drawn_n = 0, shown = 0;
    int drawn = 1, run = 0, max_run = 0;
    const uint64_t start = now + 5 * TICK_HZ, end = start + 40 * TICK_HZ;
    while (now < end) {
        if (!t0 && now >= start) { t0 = now; frames = drawn_n = shown = 0; max_run = 0; }
        now += pace_cost(e, es) + (drawn ? pace_cost(d, ds) : 0) + (pace_sleep_ms > 0 && pace_rnd() % 10 == 0 ? pace_cost(pace_sleep_ms, 1) : 0);
        for (; next_ref < now; next_ref = lcd_after(next_ref))   /* the refreshes before this picture */
            if (flip && flip != seen) { shown++; seen = flip; }
        if (drawn) {
            if (ff && flip && now < lcd_after(flip)) { pacer_ff_waited(&p, (uint32_t) (lcd_after(flip) - now)); now = lcd_after(flip); }
            flip = now;
            drawn_n++;
        }
        run = drawn ? 0 : run + 1;
        if (run > max_run) max_run = run;
        frames++;
        now = pacer_frame(&p, drawn, (uint32_t) now);
        drawn = pacer_draw_next(&p);
    }
    double s = (double) (now - t0) / TICK_HZ;
    pace_res r = { frames / s, drawn_n / s, shown / s, 100.0 * frames / s / 59.8261, max_run };
    return r;
}
static void pace_print(const char *name, pace_res r)
{
    printf("  pace %-34s %6.1f fps (%3.0f%%), %5.1f pictures a second (%5.1f drawn), most left out in a row %d\n",
           name, r.fps, r.speed, r.shown, r.drawn, r.max_run);
}
/* gpSP pace_test rule_ideal: where every frame drawn is slower than full speed but frames not drawn are faster, full
 * speed with as many pictures as the time holds: 59.83 (1 - x), x = (e + d - 16.71) / d, the share left out */
static double pace_ideal(double e, double d) { return 59.8261 * (1.0 - (e + d - 16.715) / d); }

static void test_pacer(void)
{
    pace_res r;
    /* rule-a, costs that allow 60 (gpSP pace_test town, heavier): every frame drawn at full speed */
    r = pace_run(0, 0, 0, 0, 7, 1, 3, 3);
    pace_print("a: town 7+-1 / +3+-3", r);
    CHECK(r.fps >= 59.5 && r.fps <= 60.2 && r.drawn >= 59.5);
    r = pace_run(0, 0, 0, 0, 10, 1, 6.4, 0.6);
    pace_print("a: heavier 10+-1 / +6.4+-0.6", r);
    CHECK(r.fps >= 59.5 && r.drawn >= 59.5);
    /* rule-b: drawn 17.2 ms, not drawn 10.5: full speed, a picture left out only where the time needs it: about 55.7
     * pictures a second (the old policy: 1 in 2 or 1 in 3 at its 16-frame choice: 45 or less) */
    r = pace_run(0, 0, 0, 0, 10.5, 0, 6.7, 0);
    pace_print("b: 10.5 / +6.7 (17.2 drawn)", r);
    CHECK(r.fps >= 59.5);
    CHECK(r.drawn < 59.5 && r.drawn >= pace_ideal(10.5, 6.7) - 1.5 && r.drawn <= pace_ideal(10.5, 6.7) + 1.5);
    CHECK(r.shown >= 54);
    CHECK_EQ_U32(r.max_run, 1);   /* one at a time */
    r = pace_run(0, 0, 0, 0, 10.5, 1, 6.7, 1);
    pace_print("b: 10.5+-1 / +6.7+-1", r);
    CHECK(r.fps >= 59.3 && r.drawn >= pace_ideal(10.5, 6.7) - 3);
    /* a stall of 25 ms (OS time, a drive read) in one frame in 10 on light frames (3 / +2, 7.5 ms a frame on average):
     * full speed and every picture: the frames after a late one pay its time back (pacer.c catches_up; plain LATE_SKIP
     * left the picture after each stall out). On heavier ones that do not fit with the stalls (10 / +6), rule 1. */
    pace_sleep_ms = 25;
    r = pace_run(0, 0, 0, 0, 3, 0.5, 2, 0.5);
    pace_print("stalls: 3 / +2, 25 ms in 1 of 10", r);
    CHECK(r.fps >= 59.5 && r.drawn >= 58.5);   /* (plain LATE_SKIP: 53.7; two stalls close together: over a period) */
    r = pace_run(1, 0, 0, 1, 3, 0.5, 2, 0.5);   /* (Off with sound playing: the same) */
    CHECK(r.fps >= 59.5 && r.drawn >= 58.5);
    r = pace_run(0, 0, 0, 0, 10, 0.5, 6, 0.5);
    pace_print("stalls: 10 / +6, 25 ms in 1 of 10", r);
    CHECK(r.fps >= 57 && r.drawn <= 50 && r.drawn >= r.fps / 2 - 0.5 && r.max_run == 1);   /* (stall + debt: over the
                                                                                               * bound, time lost) */
    /* frames a period each whether drawn or not, a third of a period behind for good (fe_sound's mixing run: the
     * sound's OS time sets the pace): a picture left out gives no time back: every one drawn (pacer.c skip_saves) */
    pace_sleep_ms = 0;
    {
        pacer_t q;
        pacer_init(&q, 0);
        uint32_t t = 7000;
        pacer_resync(&q, t);
        int dr = 1, nd = 0, nd_last = 0;
        t = pacer_frame(&q, 1, t + 10);
        t = pacer_frame(&q, 1, t + 3 * PACER_FRAME_TICKS);   /* (a burst: 2 periods behind, the bound) */
        for (int f = 0; f < 600; f++) {
            t = pacer_frame(&q, dr, t + PACER_FRAME_TICKS);
            dr = pacer_draw_next(&q);
            nd += dr;
            nd_last += f >= 300 && dr;
        }
        CHECK(q.late >= (int32_t) PACER_LATE_SKIP);
        CHECK(nd >= 570);       /* (the burst's frame in the drawn cost's average: a few skips while it fades) */
        CHECK_EQ_U32(nd_last, 300);
        printf("  pacer: a period a frame, behind for good: %d of 600 drawn\n", nd);
    }
    pace_sleep_ms = 0;
    /* rule-c: slower than full speed even with nothing drawn: the floor holds, one in floor + 1, never a slideshow.
     * NSMB World 1-1 on a CX II (run-dec12: about 18 ms a frame not drawn, 28 more to draw) */
    static const int floors[] = { 1, 2, 4 };
    for (int i = 0; i < 3; i++) {
        char name[48];
        r = pace_run(0, floors[i], 0, 0, 18, 1, 28, 2);
        snprintf(name, sizeof name, "c: NSMB 18+-1 / +28+-2, floor %d", floors[i]);
        pace_print(name, r);
        CHECK(r.drawn >= r.fps / (floors[i] + 1) - 0.5 && r.drawn <= r.fps / (floors[i] + 1) + 0.5);
        CHECK_EQ_U32(r.max_run, floors[i]);
    }
    r = pace_run(0, 0, 0, 0, 18, 1, 28, 2);   /* the default floor (1): one in 2, 15.6 pictures a second */
    CHECK(r.shown >= 15 && r.fps >= 30);
    CHECK(r.shown >= 10);   /* the old policy: 1 in 9 or 10 there, 4.8 a second (run-dec12: 5.5) */
    r = pace_run(1, 0, 0, 0, 18, 1, 28, 2);
    pace_print("NSMB, Off", r);
    CHECK(r.drawn >= r.fps - 0.1 && r.fps >= 21 && r.fps <= 22.5);
    r = pace_run(1, 0, 0, 1, 18, 1, 28, 2);   /* Off with USB sound playing: automatic, floor 1 (gpSP skip_for_sound) */
    pace_print("NSMB, Off, sound playing", r);
    CHECK(r.drawn >= r.fps / 2 - 0.5 && r.max_run == 1 && r.fps >= 30);
    r = pace_run(10, 0, 0, 0, 18, 1, 28, 2);
    pace_print("NSMB, manual 1 of 10", r);
    CHECK(r.drawn >= r.fps / 10 - 0.2 && r.drawn <= r.fps / 10 + 0.2);
    /* a heavy scene (gpSP heavy 14 / 9): floor 1 holds 1 in 2 */
    r = pace_run(0, 0, 0, 0, 14, 2, 9, 2);
    pace_print("c: heavy 14+-2 / +9+-2", r);
    CHECK(r.drawn >= r.fps / 2 - 0.5 && r.max_run == 1);
    /* rule-e: full speed by a hair: drawn frames over the period, the skipped ones well under (x = 4%) */
    r = pace_run(0, 0, 0, 0, 12, 0.5, 5.4, 0.5);
    pace_print("e: 12+-0.5 / +5.4+-0.5", r);
    CHECK(r.fps >= 59.3 && r.fps <= 60.5 && r.drawn >= pace_ideal(12, 5.4) - 3 && r.drawn <= pace_ideal(12, 5.4) + 3);

    /* rule 2, fast forward with time to spare: 60 pictures a second (never more), more than 60 game frames */
    r = pace_run(0, 0, 1, 0, 3, 0.5, 2, 0.5);
    pace_print("ff: light 3+-0.5 / +2+-0.5", r);
    CHECK(r.shown >= 58.5 && r.shown <= 60.5 && r.drawn <= 60.5 && r.fps >= 150);
    r = pace_run(0, 0, 1, 0, 7, 1, 3, 3);
    pace_print("ff: town 7+-1 / +3+-3", r);
    CHECK(r.shown >= 58.5 && r.drawn <= 60.5 && r.fps >= 59.5);
    r = pace_run(1, 0, 1, 0, 3, 0.5, 2, 0.5);   /* Off: the same in fast forward (the slots) */
    CHECK(r.shown >= 58.5 && r.drawn <= 60.5 && r.fps >= 150);
    r = pace_run(3, 0, 1, 0, 3, 0.5, 2, 0.5);   /* manual 1 of 3: a picture each 3 periods at the most, 20 a second */
    pace_print("ff: manual 1 of 3, light", r);
    CHECK(r.drawn <= 22 && r.drawn >= 18 && r.fps >= 200);
    /* rule 3: where 60 pictures would hold the game under 60, full speed first by rule 1 (ff heavy 9 / 8.5: a drawn
     * frame over a period), and the floor below full speed (NSMB) */
    r = pace_run(0, 0, 1, 0, 9, 1, 8.5, 1);
    pace_print("ff: heavy 9+-1 / +8.5+-1", r);
    CHECK(r.fps >= 59.3 && r.drawn >= 50 && r.max_run == 1);
    r = pace_run(0, 0, 1, 0, 18, 1, 28, 2);
    pace_print("ff: NSMB 18+-1 / +28+-2", r);
    CHECK(r.drawn >= r.fps / 2 - 0.5 && r.fps >= 30);

    /* manual 3: exactly every third frame drawn */
    pacer_t p;
    uint32_t now = 1000;
    pacer_init(&p, 3);
    pacer_resync(&p, now);
    int drawn = 1, pattern_ok = 1;
    for (int f = 0; f < 30; f++) {
        now += 10000;
        now = pacer_frame(&p, drawn, now);
        drawn = pacer_draw_next(&p);
        pattern_ok &= drawn == (f % 3 == 2);
    }
    CHECK(pattern_ok);
    CHECK_EQ_U32(p.n, 3);
    pacer_init(&p, 0);
    CHECK_EQ_U32(p.n, 0);   /* automatic: no fixed n (the HUD shows none) */
    /* a fast machine: capped at 59.83 fps, waits each frame, the HUD's speed 100% */
    pacer_init(&p, 0);
    pacer_resync(&p, now);
    uint32_t start = now;
    int waits = 0, ndrawn = 0;
    drawn = 1;
    for (int f = 0; f < 600; f++) {
        now += 100 + (drawn ? 50 : 0);
        uint32_t t = pacer_frame(&p, drawn, now);
        if (t != now) waits++;
        now = t;
        drawn = pacer_draw_next(&p);
        ndrawn += drawn;
    }
    uint32_t want = (uint32_t) (600ull * PACER_FRAME_TICKS_FP >> 16);
    CHECK(now - start >= want - 548 && now - start <= want + 548);
    CHECK(waits >= 598);
    CHECK_EQ_U32(ndrawn, 600);   /* (the pacer before: a probe skip every 120 frames) */
    CHECK(p.hud_speed >= 99 && p.hud_speed <= 101);

    /* geom2 (FE_API 6): pacer_draw_ahead's 8 frames against the decisions pacer_draw_next then makes, with forced
     * draws now and then (layout_dirty): exact for off and manual N but after a forced draw it did not know of, and
     * for automatic at full speed (every frame) and at its floor (slow, every other); where lateness decides
     * (rule-b's costs, with spread; 20% left out), every frame foreseen as drawn: never a skip foreseen wrongly */
    for (int mode = 0; mode < 9; mode++) {
        int manual = mode < 5 ? mode + 1 : 0;
        pacer_init(&p, manual);
        pacer_resync(&p, now);
        enum { FR = 2000 };
        static uint32_t pred[FR];      /* pred[f]: the mask made when frame f was decided (bits: frames f+1 .. f+8) */
        static uint8_t dec[FR + 16], forced[FR + 16];
        int wrong = 0, wrong_unforeseen = 0, compared = 0, wrong_skip = 0;
        drawn = 1;
        for (int f = 0; f < FR; f++) {
            uint32_t e = mode == 5 ? 100 : mode == 6 ? 10000 : mode == 7 ? 344 + rnd() % 33 : f < FR / 2 ? 300 : 3000;
            uint32_t d = mode == 5 ? 50 : mode == 7 ? 219 + rnd() % 33 : 2000;
            if (mode == 8 && f < FR / 2) d = 100;   /* (full speed, then slow: at the floor) */
            now += e + (drawn ? d : 0);
            now = pacer_frame(&p, drawn, now);
            forced[f] = (rnd() % 97) == 0;
            drawn = pacer_draw_next(&p) || forced[f];
            dec[f] = (uint8_t) drawn;
            pred[f] = pacer_draw_ahead(&p, drawn);
        }
        for (int f = 20; f + 9 < FR; f++)
            for (int k = 0; k < 8; k++) {
                int g = f + 1 + k, bad = (int) ((pred[f] >> k) & 1) != dec[g];
                if (mode == 8 && f + 16 > FR / 2 && f < FR / 2 + 16) continue;   /* (the costs change there) */
                compared++;
                if (!bad) continue;
                wrong++;
                wrong_skip += !((pred[f] >> k) & 1);   /* (foreseen as left out, drawn: its geometry replayed) */
                int why = 0;   /* a forced draw between f and g explains it */
                for (int h = f + 1; h <= g; h++) why |= forced[h];
                wrong_unforeseen += !why;
            }
        printf("  pacer ahead mode %d: %d of %d predictions wrong (%d a skip foreseen), %d without a forced draw\n", mode,
               wrong, compared, wrong_skip, wrong_unforeseen);
        if (mode == 7) CHECK(wrong_skip == 0 && wrong * 4 < compared);   /* rule-b: foreseen as drawn (no replay) */
        else CHECK_EQ_U32(wrong_unforeseen, 0);
        CHECK(compared > 15000);
        if (manual == 1) CHECK_EQ_U32(wrong, 0);   /* Off: every frame drawn, forced or not */
    }
}

/* dec05-pacer: the pacer before's schedule (16b60cf pacer.c pacer_frame, verbatim but for the names; dec12-pace: its
 * frameskip part, pacer_choose_h, dropped with it): behind by two periods or more, the deadline restarted at now. The
 * reference for the waits. */
static uint32_t legacy_pacer_frame(pacer_t *p, int drawn, uint32_t now)
{
    int first = !p->started;
    if (!p->started) {
        p->started = 1;
        p->deadline = now;
        p->deadline_frac = 0;
        p->hud_t0 = now;
        p->hud_frames = p->hud_drawn = 0;
    }
    p->hud_frames++;
    p->hud_drawn += drawn != 0;
    uint32_t el = now - p->hud_t0;
    if (el >= TICK_HZ) {
        p->hud_speed = (int) (((uint64_t) p->hud_frames * PACER_FRAME_TICKS_FP * 100 / el) >> 16);
        p->hud_fps10 = (int) ((uint64_t) p->hud_drawn * 10 * TICK_HZ / el);
        p->hud_t0 = now;
        p->hud_frames = p->hud_drawn = 0;
    }
    if (!first) {
        uint32_t step = PACER_FRAME_TICKS_FP + p->deadline_frac;
        p->deadline += step >> 16;
        p->deadline_frac = step & 0xFFFF;
    }
    if ((int32_t) (now - p->deadline) >= (int32_t) (2 * (PACER_FRAME_TICKS_FP >> 16))) {
        p->deadline = now;
        p->deadline_frac = 0;
    }
    uint32_t target = (int32_t) (p->deadline - now) > 0 ? p->deadline : now;
    p->last_tick = target;
    return target;
}

/* the frames' releases, 16.16 against the schedule: the k-th release at least k periods minus the bound after the
 * j-th, for every j < k (lo = the largest j * period - release_j so far) */
typedef struct { int64_t lo; int k; int ok; } burst_t;
static void burst_note(burst_t *b, uint32_t release, uint32_t t0)
{
    /* release_k - release_j >= (k - j) P - bound  <=>  x_k <= x_j + bound, x_i = i P - release_i, for all j < k:
     * against the smallest x so far (lo), +1 tick (a release is a whole tick, the schedule's fraction dropped) */
    int64_t x = (int64_t) b->k * PACER_FRAME_TICKS_FP - (int64_t) (uint32_t) (release - t0) * 65536;
    if (b->k && x > b->lo + (int64_t) PACER_DEBT_FP + 65536) b->ok = 0;
    if (!b->k || x < b->lo) b->lo = x;
    b->k++;
}

static void test_pacer_debt(void)
{
    static uint32_t ls = 777;   /* its own sequence: test_pacer's rnd() draws stay as they were */
#define LRND() (ls = ls * 1103515245u + 12345u, ls >> 8)
    const uint32_t P = PACER_FRAME_TICKS_FP >> 16;   /* 547 */
    pacer_t p, q;
    uint32_t now, t, t0;

    /* ahead of schedule: exactly one period between releases (547 or 548 ticks; 600 of them = 600 periods to the
     * tick), as before */
    pacer_init(&p, 1);
    pacer_resync(&p, now = 5000);
    t = t0 = pacer_frame(&p, 1, now += 100);
    CHECK_EQ_U32(t, now);   /* the first frame after a start is due at once */
    int steps_ok = 1;
    for (int f = 1; f <= 600; f++) {
        uint32_t prev = t;
        t = pacer_frame(&p, 1, t + 100);
        steps_ok &= t - prev == P || t - prev == P + 1;
    }
    CHECK(steps_ok);
    CHECK_EQ_U32(t - t0, (uint32_t) (600ull * PACER_FRAME_TICKS_FP >> 16));

    /* a late frame, then early ones: a frame of 6 periods (5 late: the debt capped at 2), then frames of 100 ticks:
     * the debt is paid at 447.72 a frame, so the next two run without a wait and the third is released exactly one
     * period after the late frame ended (now - 2P + 3P); then one a period. The pacer before: the late frame forgave
     * the debt, and the first early frame waited for its whole period. */
    for (int legacy = 0; legacy < 2; legacy++) {
        pacer_init(&p, 1);
        pacer_resync(&p, now = 9000);
        uint32_t (*frame)(pacer_t *, int, uint32_t) = legacy ? legacy_pacer_frame : pacer_frame;
        t = frame(&p, 1, now += 100);
        for (int f = 0; f < 10; f++) t = frame(&p, 1, t + 100);   /* on schedule */
        uint32_t late_end = t + 6 * P;
        t = frame(&p, 1, late_end);
        CHECK_EQ_U32(t, late_end);   /* late: no wait */
        uint32_t wait[4];
        for (int f = 0; f < 4; f++) { now = t + 100; t = frame(&p, 1, now); wait[f] = t - now; }
        if (!legacy) {
            CHECK_EQ_U32(wait[0], 0);
            CHECK_EQ_U32(wait[1], 0);
            CHECK(wait[2] > 0 && wait[3] > 0);
        } else
            CHECK_EQ_U32(wait[0], P - 100);   /* the pacer before: the debt forgiven, the first early frame waited */
    }
    {
        /* the new pacer's third early frame: released one period after the late frame ended, to the tick */
        pacer_init(&p, 1);
        pacer_resync(&p, now = 9000);
        t = pacer_frame(&p, 1, now += 100);
        for (int f = 0; f < 10; f++) t = pacer_frame(&p, 1, t + 100);
        uint32_t late_end = t + 6 * P;
        t = pacer_frame(&p, 1, late_end);
        t = pacer_frame(&p, 1, t + 100);
        t = pacer_frame(&p, 1, t + 100);
        t = pacer_frame(&p, 1, t + 100);
        CHECK_EQ_U32(t - late_end, P);   /* late_end - 2 periods + 3 periods, the .72 dropped */
        uint32_t prev = t;
        t = pacer_frame(&p, 1, t + 100);
        CHECK(t - prev == P || t - prev == P + 1);
    }

    /* a long stall (10 s that no resync covered), then frames of 10 ticks: the debt is two periods, not 10 s: two
     * frames run back to back, the third is released one period after the stall; from the stall on, no stretch of
     * k frames takes less than k periods minus the bound (no burst beyond it) */
    {
        pacer_init(&p, 1);
        pacer_resync(&p, now = 20000);
        t = pacer_frame(&p, 1, now += 10);
        uint32_t stall_end = t + 10 * TICK_HZ;
        t = pacer_frame(&p, 1, stall_end);
        burst_t b = { 0, 0, 1 };
        burst_note(&b, t, stall_end);
        int nowait = 0, f;
        for (f = 0; f < 200; f++) {
            now = t + 10;
            t = pacer_frame(&p, 1, now);
            burst_note(&b, t, stall_end);
            if (t != now) break;
            nowait++;
        }
        CHECK_EQ_U32(nowait, 2);
        CHECK_EQ_U32(t - stall_end, P);
        for (f++; f < 200; f++) { t = pacer_frame(&p, 1, t + 10); burst_note(&b, t, stall_end); }
        CHECK(b.ok);
        CHECK_EQ_U32(b.k, 201);
    }

    /* pacer_resync keeps its meaning: after it nothing is owed. Behind by the bound, a resync, then frames of 10
     * ticks: the first is due at once, the second waits for its period (without the resync it would not wait) */
    for (int resync = 0; resync < 2; resync++) {
        pacer_init(&p, 1);
        pacer_resync(&p, now = 30000);
        t = pacer_frame(&p, 1, now += 10);
        t = pacer_frame(&p, 1, t + 20 * P);   /* behind: the debt at the bound */
        now = t + 10;
        if (resync) pacer_resync(&p, now);
        uint32_t a = pacer_frame(&p, 1, now);
        CHECK_EQ_U32(a, now);
        uint32_t b2 = pacer_frame(&p, 1, a + 10);
        if (resync) CHECK_EQ_U32(b2, now + P);
        else CHECK_EQ_U32(b2, a + 10);
    }

    /* a 30 Hz game's pair that fits (heavy 1.5 periods, light 0.25): the light frame pays the heavy one's overrun and
     * waits for the rest, each pair takes two periods, the heavy frame starts on a deadline: as before (the debt never
     * reaches two periods). A pair that does not fit (heavy 4 periods, light 0.25): never a wait now (the pair's own
     * time, 4.25 periods); the pacer before: the light frame waited for its period after every heavy one. */
    for (int fits = 0; fits < 2; fits++) {
        uint32_t H = fits ? P * 3 / 2 : 4 * P, L = P / 4, waited[2] = { 0, 0 }, span[2] = { 0, 0 };
        for (int legacy = 0; legacy < 2; legacy++) {
            uint32_t (*frame)(pacer_t *, int, uint32_t) = legacy ? legacy_pacer_frame : pacer_frame;
            pacer_init(&p, 1);
            pacer_resync(&p, now = 40000);
            t = frame(&p, 1, now += L);
            uint32_t start = 0;
            for (int f = 0; f < 400; f++) {
                if (f == 200) start = t;
                now = t + (f & 1 ? L : H);
                t = frame(&p, 1, now);
                if (f >= 200) waited[legacy] += t - now;
            }
            span[legacy] = t - start;
        }
        if (fits) {
            CHECK_EQ_U32(span[0], span[1]);
            CHECK(span[0] >= 200 * P && span[0] <= 200 * P + 200);   /* 100 pairs of two periods */
            CHECK_EQ_U32(waited[0], waited[1]);
        } else {
            CHECK_EQ_U32(waited[0], 0);
            CHECK_EQ_U32(span[0], 100 * (H + L));
            CHECK(waited[1] >= 100 * (P - L) && span[1] == span[0] + waited[1]);
        }
    }

    /* dec12-pace: manual 1 of 3 draws the same frames, and the new pacer never releases a frame later than the pacer
     * before (it waits less, never more), and somewhere earlier; automatic on the same random heavy / light / stall
     * costs keeps the bound. (dec05-pacer compared the old automatic's choices here: gone with it.) */
    for (int manual = 0; manual <= 3; manual += 3) {
        pacer_init(&p, manual);
        pacer_init(&q, manual);
        pacer_resync(&p, now = 50000);
        pacer_resync(&q, now);
        uint32_t tp = now, tq = now, t_start = now;
        int never_later = 1, earlier = 0, drawn_p = 1, pattern = 1;
        burst_t b = { 0, 0, 1 };
        for (int f = 0; f < 6000; f++) {
            uint32_t k = LRND() % 100, e;
            e = k < 50 ? 50 + LRND() % 500 : k < 95 ? 600 + LRND() % 3500 : k < 99 ? 5000 + LRND() % 20000 : 40000;
            uint32_t d = 100 + LRND() % 900;
            tp = pacer_frame(&p, drawn_p, tp + e + (drawn_p ? d : 0));
            tq = legacy_pacer_frame(&q, drawn_p, tq + e + (drawn_p ? d : 0));
            drawn_p = pacer_draw_next(&p);
            if (manual) pattern &= drawn_p == (f % 3 == 2);
            burst_note(&b, tp, t_start);
            if (manual) {
                never_later &= (int32_t) (tp - tq) <= 0;
                earlier += (int32_t) (tp - tq) < 0;
            }
        }
        CHECK(pattern);
        if (manual) {
            CHECK(never_later);
            CHECK(earlier > 1000);
        }
        CHECK(b.ok);   /* the bound holds on any trace: no stretch of k frames under k periods minus two */
    }
#undef LRND
}

/* ---------------------------------------------------------------- config ---- */
static void test_config(void)
{
    char prog[256];
    snprintf(prog, sizeof prog, DIR "/program.tns");
    snprintf(fake_program, sizeof fake_program, "%s", prog);
    static uint8_t body[1000];
    for (int i = 0; i < 1000; i++) body[i] = (uint8_t) rnd();
    FILE *f = fopen(prog, "wb");
    fwrite(body, 1, 1000, f);
    fclose(f);
    config_defaults();
    CHECK(!config_load());   /* no area yet */
    cfg.layout = LAYOUT_STACKED; cfg.swap = 1; cfg.frameskip = 7; cfg.hud = 0; cfg.sound = 0; cfg.volume = 3;
    cfg.touch_mode = 1; cfg.touch_peek = 1; cfg.slot = 4;
    snprintf(cfg.last_game, sizeof cfg.last_game, "Some Game.nds.tns");
    keymap[ACT_X][0] = (uint8_t) keymap_key_by_name("7");
    keymap[ACT_X][1] = (uint8_t) keymap_key_by_name("9");
    app_config saved = cfg;
    uint8_t km[ACT_COUNT][KEY_SLOTS];
    memcpy(km, keymap, sizeof km);
    CHECK(config_save());
    CHECK_EQ_U32(fsize(prog), 1000 + 4096 + 16);
    config_defaults();
    CHECK(config_load());
    CHECK(!memcmp(&cfg, &saved, sizeof cfg));
    CHECK(!memcmp(keymap, km, sizeof km));
    /* the program's own bytes untouched; a second save writes in place */
    uint8_t back[1000];
    f = fopen(prog, "rb");
    CHECK(fread(back, 1, 1000, f) == 1000);
    fclose(f);
    CHECK_MEM(back, body, 1000);
    cfg.volume = 19;
    CHECK(config_save());
    CHECK_EQ_U32(fsize(prog), 1000 + 4096 + 16);
    config_defaults();
    CHECK(config_load());
    CHECK_EQ_U32(cfg.volume, 19);
    /* unknown names and values out of range are ignored */
    config_defaults();
    config_parse("nonsense=5\nlayout=9\nvolume=-1\nframeskip=4\n");
    CHECK_EQ_U32(cfg.layout, LAYOUT_SINGLE);
    CHECK_EQ_U32(cfg.volume, 14);
    CHECK_EQ_U32(cfg.frameskip, 4);
    fake_program[0] = 0;
}

/* the keys of the settings lines (#96, #115): every key that can be bound is read back from what is written, in either
 * slot, and from what the builds before the new key names wrote (up to December 2026: the names below, its comma key a
 * bare ",") */
static void test_config_keys(void)
{
    static const struct { uint8_t key; const char *old; } was[] = {
        { KEY_RETURN, "return" }, { KEY_ENTER, "enter" }, { KEY_NEG, "(-)" }, { KEY_SPACE, "space" }, { KEY_Z, "Z" },
        { KEY_Y, "Y" }, { KEY_0, "0" }, { KEY_QUESTION, "?!" }, { KEY_X, "X" }, { KEY_W, "W" }, { KEY_V, "V" },
        { KEY_3, "3" }, { KEY_U, "U" }, { KEY_T, "T" }, { KEY_S, "S" }, { KEY_1, "1" }, { KEY_PI, "pi" },
        { KEY_TRIG, "trig" }, { KEY_10X, "10^x" }, { KEY_R, "R" }, { KEY_Q, "Q" }, { KEY_P, "P" }, { KEY_6, "6" },
        { KEY_O, "O" }, { KEY_N, "N" }, { KEY_M, "M" }, { KEY_4, "4" }, { KEY_EE, "EE" }, { KEY_SQUARED, "x^2" },
        { KEY_L, "L" }, { KEY_K, "K" }, { KEY_J, "J" }, { KEY_9, "9" }, { KEY_I, "I" }, { KEY_H, "H" }, { KEY_G, "G" },
        { KEY_7, "7" }, { KEY_DIV, "/" }, { KEY_EXP, "e^x" }, { KEY_F, "F" }, { KEY_E, "E" }, { KEY_D, "D" },
        { KEY_C, "C" }, { KEY_B, "B" }, { KEY_A, "A" }, { KEY_EQUALS, "=" }, { KEY_MUL, "*" }, { KEY_CARET, "^" },
        { KEY_VAR, "var" }, { KEY_MINUS, "-" }, { KEY_RPAREN, ")" }, { KEY_DOT, "." }, { KEY_LPAREN, "(" },
        { KEY_5, "5" }, { KEY_CAT, "cat" }, { KEY_FRAC, "frac" }, { KEY_DEL, "del" }, { KEY_SCRATCHPAD, "scratch" },
        { KEY_FLAG, "flag" }, { KEY_PLUS, "+" }, { KEY_DOC, "doc" }, { KEY_2, "2" }, { KEY_MENU, "menu" }, { KEY_8, "8" },
        { KEY_TAB, "tab" }, { KEY_SHIFT, "shift" }, { KEY_CTRL, "ctrl" }, { KEY_COMMA, "," },
    };
    enum { N = sizeof was / sizeof *was };
    int bindable = 0, listed = 0;
    char text[4096], line[64];
    for (int k = 1; k <= NUM_KEYS; k++) bindable += keymap_bindable(k);
    for (int i = 0; i < N; i++) listed += keymap_bindable(was[i].key);
    CHECK_EQ_U32(listed, N);
    CHECK_EQ_U32(bindable, N);   /* (the list is complete) */
    for (int i = 0; i < N; i++) {
        uint8_t a = was[i].key, b = was[(i + 1) % N].key;
        if (a == KEY_COMMA) {
            CHECK(!strcmp(keymap_key_name(a), "comma"));
            CHECK(!strcmp(keymap_key_display(a), ","));
        } else {
            CHECK(!strcmp(keymap_key_display(a), keymap_key_name(a)));
        }
        config_defaults();
        keymap[ACT_X][0] = a;
        keymap[ACT_X][1] = 0;
        keymap[ACT_Y][0] = b;
        keymap[ACT_Y][1] = a;
        CHECK(config_format(text, sizeof text) < sizeof text);
        config_defaults();
        config_parse(text);
        CHECK(keymap[ACT_X][0] == a && keymap[ACT_X][1] == 0 && keymap[ACT_Y][0] == b && keymap[ACT_Y][1] == a);
        /* the older builds' lines */
        config_defaults();
        snprintf(line, sizeof line, "key.%d=%s\nkey.%d=%s,%s\n", ACT_X, was[i].old, ACT_Y, was[(i + 1) % N].old, was[i].old);
        config_parse(line);
        CHECK(keymap[ACT_X][0] == a && keymap[ACT_X][1] == 0 && keymap[ACT_Y][0] == b && keymap[ACT_Y][1] == a);
    }
    static const struct { const char *text; uint8_t a, b; } odd[] = {
        { "", 0, 0 }, { ",tab", KEY_TAB, 0 }, { "tab,", KEY_TAB, 0 }, { "nokey,tab", KEY_TAB, 0 }, { ",,,", KEY_COMMA, KEY_COMMA },
        { "tab,del,esc", KEY_TAB, KEY_DEL }, { "a name longer than any key has,del", KEY_DEL, 0 },
    };
    for (size_t i = 0; i < sizeof odd / sizeof *odd; i++) {
        uint8_t k[KEY_SLOTS] = { 0xEE, 0xEE };
        keymap_parse_keys(odd[i].text, k);
        CHECK(k[0] == odd[i].a && k[1] == odd[i].b);
    }
    config_defaults();
}

/* ---------------------------------------------------------------- the fast CPU (jitmode.c) ---- */
/* the settings text in the program file now */
static int prog_says(const char *line)
{
    char *t = selfstore_read(fake_program), want[256];
    snprintf(want, sizeof want, "\n%s\n", line);
    int r = t && strstr(t, want) != NULL;
    free(t);
    return r;
}
/* the text in n lines of ABOUT's width (X1 - X0 = 304) as uk_wrap breaks it: greedy at spaces, no ellipsis */
static int fits_lines(const char *text, int n)
{
    char rest[400];
    snprintf(rest, sizeof rest, "%s", text);
    for (int line = 0; line < n; line++) {
        if (uk_text_width(rest, &uk_font) <= 304) return 1;
        char *cut = NULL, *sp = rest;
        while ((sp = strchr(sp + 1, ' ')) != NULL) {
            *sp = 0;
            int w = uk_text_width(rest, &uk_font);
            *sp = ' ';
            if (w > 304) break;
            cut = sp;
        }
        if (!cut) return 0;
        memmove(rest, cut + 1, strlen(cut + 1) + 1);
    }
    return 0;
}
/* a program run's start: the settings from the file, then jit_boot (app.c app_main); esc: ESC held */
static void start_esc(int esc)
{
    config_defaults();
    config_load();
    jit_boot(esc);
}
static void start(void) { start_esc(0); }
static void test_jit(void)
{
    char st[48], d1[200], d2[200];
    const char *why;
    snprintf(fake_program, sizeof fake_program, DIR "/jit_program.tns");
    FILE *f = fopen(fake_program, "wb");
    for (int i = 0; i < 1500; i++) fputc(i * 3, f);
    fclose(f);
    fake_jit_mask = 0; fake_jit_tests = 0; fake_settings_fail = 0; fake_settings_busy = 0; fake_jit_fatal[0] = 0;
    memset(&fake_jit_info, 0, sizeof fake_jit_info);

    /* fe/trim (2026-12-13: no tile): the default is on; no test at the start (review-fejit 1), no message */
    config_defaults();
    CHECK_EQ_U32(cfg.cpu_jit, 1);
    CHECK(cfg.jit_mask == -1 && !strcmp(cfg.jit_state, "OK"));
    start();
    CHECK(fake_log_hook == jit_core_log);   /* the core's lines go to the program, not stderr */
    CHECK_EQ_U32(fake_jit_tests, 0);
    CHECK(!jit_boot_notice() && jit_ready() && cfg.cpu_jit == 1);
    jit_about_lines(st, sizeof st, d1, d2, sizeof d1);
    CHECK(!strcmp(st, "ON, NOT TESTED YET") && !d1[0] && !d2[0]);

    /* the first open tests: TESTING in the file while the test runs, cpu_jit 0 beside it (review-fejit 7), then OK with
     * cpu_jit 1; once a run */
    CHECK(jit_wanted(&why) && !why);
    CHECK_EQ_U32(fake_jit_tests, 1);
    CHECK(fake_jit_marker_at_test && !fake_jit_cpu_at_test);
    CHECK(prog_says("jit_state=OK") && prog_says("jit_mask=0") && prog_says("cpu_jit=1"));
    CHECK(cfg.cpu_jit == 1 && jit_ready());
    CHECK(jit_wanted(&why) && !why && fake_jit_tests == 1);   /* once a run */
    jit_about_lines(st, sizeof st, d1, d2, sizeof d1);
    CHECK(!strcmp(st, "ON, SELF-TEST OK"));

    /* fe/trim check (a): an older build's block with its tile Off (cpu_jit=0, here with a passed test's mask): on at the
     * start, said in the log only, nothing written there; the first open tests and writes cpu_jit 1 */
    cfg.cpu_jit = 0;
    CHECK(config_save() && prog_says("cpu_jit=0") && prog_says("jit_mask=0"));
    fake_jit_tests = 0;
    start();
    CHECK(cfg.cpu_jit == 1 && jit_ready() && !jit_boot_notice() && fake_jit_tests == 0);
    CHECK(prog_says("cpu_jit=0"));   /* (nothing written at the start) */
    jit_about_lines(st, sizeof st, d1, d2, sizeof d1);
    CHECK(!strcmp(st, "ON, NOT TESTED YET"));
    CHECK(jit_wanted(&why) && !why && fake_jit_tests == 1 && prog_says("cpu_jit=1") && prog_says("jit_state=OK"));
    /* ... and the old build's block with the reason of its last switch-off kept (jit_seen): on, the reason dropped */
    cfg.cpu_jit = 0;
    snprintf(cfg.jit_seen, sizeof cfg.jit_seen, "RUNNING Old.nds.tns");
    CHECK(config_save());
    start();
    CHECK(cfg.cpu_jit == 1 && !cfg.jit_seen[0] && !jit_boot_notice());
    CHECK(config_save() && prog_says("cpu_jit=1") && !prog_says("jit_seen=RUNNING Old.nds.tns"));

    /* review-fejit 1: the next start runs no test; the first open does (TESTING on disk, cpu_jit 0 there) */
    fake_jit_tests = 0;
    start();
    CHECK_EQ_U32(fake_jit_tests, 0);
    CHECK(jit_ready() && !jit_boot_notice());
    CHECK(jit_wanted(&why) && !why);
    CHECK(fake_jit_tests == 1 && fake_jit_marker_at_test && !fake_jit_cpu_at_test);
    CHECK(prog_says("jit_state=OK") && prog_says("cpu_jit=1"));
    CHECK(jit_wanted(&why) && fake_jit_tests == 1);   /* once a run */

    /* a game with it: RUNNING <game> in the file from before the open; the close keeps the numbers and sets OK */
    CHECK(jit_opening("Some Game.nds.tns", &why));
    CHECK(prog_says("jit_state=RUNNING Some Game.nds.tns"));
    jit_opened(1);
    CHECK(prog_says("jit_state=RUNNING Some Game.nds.tns"));
    fake_jit_info.on = 1;
    fake_jit_info.arena_used[0] = 812u << 10; fake_jit_info.arena_bytes[0] = 2048u << 10; fake_jit_info.flushes[0] = 3;
    fake_jit_info.arena_used[1] = 90u << 10; fake_jit_info.arena_bytes[1] = 512u << 10;
    jit_closing();
    jit_closed();
    CHECK(!strcmp(cfg.jit_state, "OK") && !strcmp(cfg.jit_info, "812,2048,3,90,512,0"));
    CHECK(config_save() && prog_says("jit_state=OK") && prog_says("jit_info=812,2048,3,90,512,0"));
    jit_about_lines(st, sizeof st, d1, d2, sizeof d1);
    CHECK(!strcmp(st, "ON, SELF-TEST OK"));
    CHECK(!strcmp(d1, "LAST GAME: ARM9 812 OF 2048 KB, 3 FLUSHES") && !strcmp(d2, "ARM7 90 OF 512 KB, 0 FLUSHES"));
    fake_jit_info.on = 0;

    /* the open fell back (no heap for the JIT): OK written at once */
    CHECK(jit_opening("Some Game.nds.tns", &why) && prog_says("jit_state=RUNNING Some Game.nds.tns"));
    jit_opened(0);
    CHECK(prog_says("jit_state=OK") && !strcmp(cfg.jit_state, "OK"));

    /* review-fejit 5: the USB tree stays busy: RUNNING not written (nothing forced), the game without it, a toast */
    fake_settings_busy = 1;
    why = NULL;
    CHECK(!jit_opening("Some Game.nds.tns", &why) && why && !strcmp(why, "USB BUSY: FAST CPU NOT USED"));
    CHECK(!strcmp(cfg.jit_state, "OK") && prog_says("jit_state=OK") && cfg.cpu_jit == 1);
    fake_settings_busy = 0;
    /* ... a write that fails: the same, its own toast (review-fejit 9) */
    fake_settings_fail = 1;
    CHECK(!jit_opening("Some Game.nds.tns", &why) && why && !strcmp(why, "SETTINGS NOT WRITTEN: FAST CPU NOT USED"));
    fake_settings_fail = 0;

    /* an abort in a game with it, the JIT's fatal error: the text in the file, the marker left RUNNING */
    CHECK(jit_opening("Some Game.nds.tns", &why));
    jit_opened(1);
    snprintf(fake_jit_fatal, sizeof fake_jit_fatal, "jit: ARM9 fatal: no exit at a direct exit's site (02001234), next_pc 02001238");
    jit_on_abort();
    CHECK(prog_says("jit_state=RUNNING Some Game.nds.tns"));
    CHECK(prog_says("jit_fatal=jit: ARM9 fatal: no exit at a direct exit's site (02001234), next_pc 02001238"));
    CHECK(!prog_says("jit_info=812,2048,3,90,512,0"));   /* the newest thing known is the error */
    fake_jit_fatal[0] = 0;
    /* ... so the next start switches it off for that start, says so once, and keeps what it found */
    fake_jit_tests = 0;
    start();
    CHECK_EQ_U32(fake_jit_tests, 0);
    CHECK(jit_boot_notice() == JIT_NOTICE_UNFINISHED && jit_boot_notice() == JIT_NOTICE_NONE);
    CHECK(!cfg.cpu_jit && !jit_ready());
    CHECK(!jit_wanted(&why) && !why && fake_jit_tests == 0);   /* off in this run: no test, no toast */
    CHECK(prog_says("jit_state=OK") && prog_says("cpu_jit=0") && prog_says("jit_seen=RUNNING Some Game.nds.tns"));
    jit_about_lines(st, sizeof st, d1, d2, sizeof d1);
    CHECK(!strcmp(st, "OFF: A START DID NOT END"));
    CHECK(!strcmp(d1, "ERROR ARM9: no exit at a direct exit's site (02001234), next_pc 02001238") && !d2[0]);
    /* every fatal reason of jit.c (jit_fatal's callers) fits ABOUT's two lines at the worst values */
    static const char *const whys[] = { "a block out of bl reach of its arena's stubs", "no block at a call site",
        "call site not in its block's table", "a record larger than JIT_WORST_BLOCK", "a valid block with dead code",
        "no room for a block in an empty arena", "no exit at a direct exit's site" };
    for (unsigned i = 0; i < sizeof whys / sizeof *whys; i++) {
        snprintf(cfg.jit_fatal, sizeof cfg.jit_fatal, "jit: ARM7 fatal: %s (ffffffff), next_pc ffffffff", whys[i]);
        jit_about_lines(st, sizeof st, d1, d2, sizeof d1);
        CHECK(fits_lines(d1, 2));
    }
    /* an abort without the JIT's error: what did not end */
    cfg.jit_fatal[0] = 0;
    jit_about_lines(st, sizeof st, d1, d2, sizeof d1);
    CHECK(!strcmp(d1, "NOT ENDED: Some Game.nds.tns") && !d2[0]);
    /* fe/trim: the start after it is on again (no tile), no message, the old reason dropped; its first open tests
     * again, and the next game with it clears an old error */
    fake_jit_tests = 0;
    start();
    CHECK(!jit_boot_notice() && cfg.cpu_jit == 1 && !cfg.jit_seen[0] && jit_ready());
    CHECK(jit_wanted(&why) && !why && fake_jit_tests == 1 && prog_says("cpu_jit=1"));
    snprintf(cfg.jit_fatal, sizeof cfg.jit_fatal, "jit: ARM9 fatal: old");
    CHECK(jit_opening("Some Game.nds.tns", &why) && !cfg.jit_fatal[0] && !prog_says("jit_fatal=jit: ARM9 fatal: old"));
    jit_opened(0);

    /* an abort that is not the JIT's (no fatal text, e.g. bad_alloc): nothing is written */
    CHECK(jit_opening("Other.nds.tns", &why));
    jit_opened(1);
    long before = fsize(fake_program);
    char *was = selfstore_read(fake_program);
    snprintf(cfg.jit_state, sizeof cfg.jit_state, "OK");   /* (were it written, the file would change) */
    jit_on_abort();
    char *now = selfstore_read(fake_program);
    CHECK(was && now && !strcmp(was, now) && fsize(fake_program) == before);
    free(was); free(now);
    start();
    CHECK(jit_boot_notice() == JIT_NOTICE_UNFINISHED && !cfg.cpu_jit && prog_says("jit_seen=RUNNING Other.nds.tns"));

    /* the self-test froze (TESTING in the file): off at the next start, the message once */
    snprintf(cfg.jit_state, sizeof cfg.jit_state, "TESTING");
    CHECK(config_save());
    start();
    CHECK(jit_boot_notice() == JIT_NOTICE_UNFINISHED && !cfg.cpu_jit && prog_says("jit_seen=TESTING") && prog_says("jit_state=OK"));
    jit_about_lines(st, sizeof st, d1, d2, sizeof d1);
    CHECK(!strcmp(d1, "NOT ENDED: THE SELF-TEST"));

    /* ESC held at the start: off for that start, saved, its own message; fe/trim: a start finds it on again, so ESC
     * held again switches it off again; a start without ESC: on */
    start();
    CHECK(cfg.cpu_jit == 1 && !jit_boot_notice());
    CHECK(config_save());
    start_esc(1);
    CHECK(jit_boot_notice() == JIT_NOTICE_ESC && !cfg.cpu_jit && prog_says("cpu_jit=0") && prog_says("jit_state=OK"));
    start_esc(1);
    CHECK(jit_boot_notice() == JIT_NOTICE_ESC && !cfg.cpu_jit);
    start();
    CHECK(!jit_boot_notice() && cfg.cpu_jit == 1);

    /* a failed self-test at a game's open: off for the rest of the run, the game without it, the toast; the mask
     * kept and shown */
    fake_jit_mask = 0x004;
    fake_jit_tests = 0;
    CHECK(!jit_wanted(&why) && why && !strcmp(why, "FAST CPU OFF: SELF-TEST FAILED, MASK 004"));
    CHECK(fake_jit_tests == 1 && !cfg.cpu_jit && cfg.jit_mask == 4 && !jit_ready() && prog_says("jit_mask=4") &&
          prog_says("cpu_jit=0") && prog_says("jit_state=OK"));
    jit_about_lines(st, sizeof st, d1, d2, sizeof d1);
    CHECK(!strcmp(st, "OFF, SELF-TEST MASK 004"));
    /* asked again in the same run: no second test after a failed one (review-jit2-hw finding 1), no toast */
    fake_jit_mask = 0;
    CHECK(!jit_wanted(&why) && !why && fake_jit_tests == 1 && !cfg.cpu_jit);
    /* fe/trim: the next start is on again and tests again at its first open (here failing again) */
    start();
    CHECK(cfg.cpu_jit == 1 && jit_ready() && !jit_boot_notice());
    fake_jit_mask = 0x018;
    CHECK(!jit_wanted(&why) && why && !strcmp(why, "FAST CPU OFF: SELF-TEST FAILED, MASK 018"));
    CHECK(fake_jit_tests == 2 && !cfg.cpu_jit && prog_says("cpu_jit=0") && prog_says("jit_mask=24"));
    CHECK(!jit_wanted(&why) && !why && fake_jit_tests == 2);   /* off now: no test, no toast */

    /* review-fejit 8: no memory for the test (JST_NOMEM alone) is "not run": not remembered, the game without it with
     * the memory toast, the next open tries again */
    cfg.cpu_jit = 1; cfg.jit_mask = 0;
    CHECK(config_save());
    start();
    fake_jit_mask = 0x001;
    CHECK(!jit_wanted(&why) && why && !strcmp(why, "NOT ENOUGH MEMORY FOR THE FAST CPU"));
    CHECK(cfg.cpu_jit == 1 && cfg.jit_mask == 0 && prog_says("cpu_jit=1") && prog_says("jit_state=OK") && jit_ready());
    fake_jit_mask = 0;
    CHECK(jit_wanted(&why) && !why && fake_jit_tests == 4);

    /* review-fejit 5 at the self-test: USB busy, TESTING not written: no test; an open goes on without it with the
     * toast, and tries again next time */
    start();
    fake_settings_busy = 1;
    fake_jit_tests = 0;
    CHECK(!jit_wanted(&why) && why && !strcmp(why, "USB BUSY: FAST CPU NOT USED") && cfg.cpu_jit == 1 && fake_jit_tests == 0);
    fake_settings_busy = 0;
    CHECK(jit_wanted(&why) && fake_jit_tests == 1);

    /* the marker cannot be written: no self-test; at an open the toast (review-fejit 9) */
    start();
    fake_settings_fail = 1;
    fake_jit_tests = 0;
    CHECK(!jit_wanted(&why) && why && !strcmp(why, "SETTINGS NOT WRITTEN: FAST CPU NOT USED"));
    CHECK(fake_jit_tests == 0 && cfg.cpu_jit == 1 && !strcmp(cfg.jit_state, "OK"));
    fake_settings_fail = 0;

    /* the core's log: a fatal line is kept for the abort even when nds_jit_fatal_text is empty */
    CHECK(jit_wanted(&why));
    CHECK(jit_opening("Game.nds.tns", &why));
    jit_opened(1);
    jit_core_log("jit: ARM7 fatal: a record larger than JIT_WORST_BLOCK (03800000), next_pc 03800000");
    jit_on_abort();
    CHECK(prog_says("jit_fatal=jit: ARM7 fatal: a record larger than JIT_WORST_BLOCK (03800000), next_pc 03800000"));
    CHECK(prog_says("jit_state=RUNNING Game.nds.tns"));

    /* review-fejit 9: a self-test that passed but whose OK could not be written: not on in this run (the file says
     * TESTING), said as "settings not written" at the open; the next start finds TESTING and says so */
    snprintf(cfg.jit_state, sizeof cfg.jit_state, "OK");
    CHECK(config_save());
    start();
    fake_settings_now_fail = 1;
    fake_jit_tests = 0;
    CHECK(!jit_wanted(&why) && why && !strcmp(why, JIT_TOAST_NOWRITE) && fake_jit_tests == 1 && !cfg.cpu_jit && !jit_ready());
    CHECK(prog_says("jit_state=TESTING") && prog_says("cpu_jit=0"));
    fake_settings_now_fail = 0;
    start();
    CHECK(jit_boot_notice() == JIT_NOTICE_UNFINISHED && prog_says("jit_seen=TESTING") && prog_says("jit_state=OK") && !cfg.cpu_jit);
    /* review-fejit2 N4: a build without the JIT (nds_jit_heap_bytes 0): no test, no marker write; off in memory, said
     * once at an open */
    snprintf(cfg.jit_state, sizeof cfg.jit_state, "OK");
    cfg.cpu_jit = 1;
    CHECK(config_save());
    start();
    fake_jit_heap = 0;
    fake_jit_tests = 0;
    int writes0 = fake_settings_writes;
    CHECK(!jit_wanted(&why) && why && !strcmp(why, JIT_TOAST_NOJIT) && !cfg.cpu_jit && !strcmp(cfg.jit_state, "OK"));
    cfg.cpu_jit = 1;
    CHECK(!jit_wanted(&why) && !why && !cfg.cpu_jit);   /* once */
    CHECK(fake_jit_tests == 0 && fake_settings_writes == writes0 && prog_says("jit_state=OK") && prog_says("cpu_jit=1"));
    fake_jit_heap = 2625536;
    /* the PC's --exact-cpu (suites about other things): off in that run, no message, nothing written at the start */
    jit_opt_exact = 1;
    start();
    CHECK(!cfg.cpu_jit && !jit_boot_notice() && !jit_ready() && prog_says("cpu_jit=1"));
    CHECK(!jit_wanted(&why) && !why && fake_jit_tests == 0);
    jit_opt_exact = 0;
    snprintf(cfg.jit_state, sizeof cfg.jit_state, "TESTING");
    cfg.cpu_jit = 0;
    CHECK(config_save());
    /* ... and at the start: a switch-off that cannot be written says "this start only" (JIT_NOTICE_NOWRITE) */
    config_defaults();
    config_load();
    CHECK(!strcmp(cfg.jit_state, "TESTING"));
    char prog[sizeof fake_program];
    snprintf(prog, sizeof prog, "%s", fake_program);
    snprintf(fake_program, sizeof fake_program, DIR "/no such dir/x.tns");
    jit_boot(0);
    CHECK(jit_boot_notice() == (JIT_NOTICE_UNFINISHED | JIT_NOTICE_NOWRITE) && !cfg.cpu_jit);
    snprintf(cfg.jit_state, sizeof cfg.jit_state, "OK");
    cfg.cpu_jit = 1;
    jit_boot(1);
    CHECK(jit_boot_notice() == (JIT_NOTICE_ESC | JIT_NOTICE_NOWRITE) && !cfg.cpu_jit);
    snprintf(fake_program, sizeof fake_program, "%s", prog);
    CHECK(prog_says("jit_state=TESTING"));   /* the file as it was */
    config_defaults();
    fake_program[0] = 0;
}

/* ---------------------------------------------------------------- saves ---- */
static void test_saves(void)
{
    const char *game = "somewhere/Game X.nds.tns";
    char sav[512], tmp[600], rb[600];
    saves_battery_path(game, sav, sizeof sav);
    CHECK(!strcmp(sav, DIR "/files/Game X.nds.sav.tns"));
    snprintf(tmp, sizeof tmp, "%s.tmp", sav);
    snprintf(rb, sizeof rb, "%s.rollback", sav);
    remove(sav);
    platform_files_changed = 0;
    saves_open(game);
    uint8_t want[FAKE_BACKUP];
    for (int i = 0; i < FAKE_BACKUP; i++) want[i] = fake_backup[i] = (uint8_t) rnd();
    fake_dirty = 1;
    for (int i = 0; i < 60; i++) saves_tick();
    CHECK(!exists(sav));              /* not before 60 quiet frames */
    saves_tick();                     /* fe/polish1 item 5: the save copied; then one file call a frame */
    CHECK(!fake_dirty && !exists(sav));
    int calls = 0;
    while (!exists(sav) && calls < 20) { saves_tick(); calls++; }
    CHECK_EQ_U32(calls, 5);           /* a new file: make .part, write, close, .part -> .tmp, .tmp -> NAME */
    CHECK(exists(sav));
    /* fe/polish1 item 4: a save only added (and the replaces after it) leaves every name the OS's list shows: no
     * refresh at exit */
    CHECK(platform_files_changed == 0 && platform_file_list_stale() == NULL);
    CHECK(!fake_dirty);
    CHECK(!exists(tmp));
    CHECK(!exists(rb));
    saves_close();
    /* quit, reopen: the bytes come back */
    memset(fake_backup, 0, sizeof fake_backup);
    saves_open(game);
    CHECK_MEM(fake_backup, want, FAKE_BACKUP);
    /* a second write replaces the file (the calculator's rename: via NAME.rollback) */
    fake_backup[7] ^= 0xFF;
    fake_dirty = 1;
    CHECK(saves_flush() == 0);
    CHECK(!exists(tmp) && !exists(rb));
    memset(fake_backup, 0, sizeof fake_backup);
    CHECK(nds_core_backup_load(sav) == 0);
    CHECK_EQ_U32(fake_backup[7], want[7] ^ 0xFF);
    /* review-fe-hw 10: a reset in a write. A cut-off NAME.part is removed and the save kept ... */
    char part[600];
    snprintf(part, sizeof part, "%s.part", sav);
    FILE *f = fopen(part, "wb");
    fputs("half", f);
    fclose(f);
    saves_close();
    saves_open(game);
    CHECK(exists(sav) && !exists(part) && !exists(tmp) && !exists(rb));
    CHECK_EQ_U32(fake_backup[7], want[7] ^ 0xFF);
    /* ... a reset between the two renames (NAME.rollback and a whole NAME.tmp, no NAME): the NEW save wins (it was
     * thrown away before) ... */
    fake_backup[7] ^= 0x0F;
    fake_dirty = 1;
    CHECK(nds_core_backup_flush(tmp) == 0);
    rename(sav, rb);
    saves_close();
    memset(fake_backup, 0, sizeof fake_backup);
    saves_open(game);
    CHECK(exists(sav) && !exists(rb) && !exists(tmp));
    CHECK_EQ_U32(fake_backup[7], want[7] ^ 0xF0);
    /* ... and a whole NAME.tmp beside NAME (a reset before the first rename) wins too */
    fake_backup[7] ^= 0xFF;
    CHECK(nds_core_backup_flush(tmp) == 0);
    saves_close();
    memset(fake_backup, 0, sizeof fake_backup);
    saves_open(game);
    CHECK(exists(sav) && !exists(tmp) && !exists(rb));
    CHECK_EQ_U32(fake_backup[7], (uint8_t) (want[7] ^ 0x0F));
    /* the menu/quit flush with nothing dirty writes nothing */
    CHECK(saves_flush() == 0);
    saves_close();
    /* item 4: the replaces above kept the name: still no refresh; a .tns name removed is one (until it is back); a
     * name that is no .tns (the OS lists none) is not */
    CHECK(platform_file_list_stale() == NULL);
    {
        char gone_name[600];
        snprintf(gone_name, sizeof gone_name, "%s/gone test.st4.tns", DIR "/files");
        FILE *g = fopen(gone_name, "wb"); fputs("x", g); fclose(g);
        CHECK(platform_remove(gone_name) == 0);
        const char *why = platform_file_list_stale();
        CHECK(why && !strcmp(why, "gone test.st4.tns went"));
        g = fopen(gone_name, "wb"); fputs("y", g); fclose(g);
        CHECK(platform_file_list_stale() == NULL);
        CHECK(platform_remove(gone_name) == 0);
        CHECK(platform_file_list_stale() != NULL);
        g = fopen(gone_name, "wb"); fclose(g);
        snprintf(gone_name, sizeof gone_name, "%s/x.sav.tns.part", DIR "/files");
        g = fopen(gone_name, "wb"); fclose(g);
        CHECK(platform_remove(gone_name) == 0);
        CHECK(platform_file_list_stale() == NULL);
    }
    /* states */
    char label[32];
    fake_state_value = 1234;
    CHECK(saves_state_save(game, 2, NULL) == 0);
    fake_state_value = 0;
    CHECK(saves_state_load(game, 2, NULL) == 0);
    CHECK_EQ_U32(fake_state_value, 1234);
    saves_state_label(game, 2, label, sizeof label);
    CHECK(strcmp(label, "empty") && strlen(label) == 11);
    char p3[512];
    saves_state_path(game, 3, p3, sizeof p3);
    remove(p3);
    saves_state_label(game, 3, label, sizeof label);
    CHECK(!strcmp(label, "empty"));
    CHECK(saves_state_load(game, 3, NULL) != 0);

    /* item 5: the save by steps, cut at every step (a reset: the job's memory gone, its files as they are; the FILE
     * closed by hand, as the calculator's reset leaves a short file): the next open loads the old save or the new
     * one, whole, never anything else, and leaves no .part, .tmp or .rollback; uncut, 7 calls over an old file */
    {
        uint8_t oldv[FAKE_BACKUP], newv[FAKE_BACKUP];
        for (int i = 0; i < FAKE_BACKUP; i++) oldv[i] = (uint8_t) rnd();
        for (int cut = 0; cut <= 8; cut++) {
            memcpy(fake_backup, oldv, FAKE_BACKUP);
            CHECK(nds_core_backup_flush(sav) == 0);
            saves_open(game);
            for (int i = 0; i < FAKE_BACKUP; i++) newv[i] = fake_backup[i] = (uint8_t) rnd();
            fake_dirty = 1;
            for (int i = 0; i < 61; i++) saves_tick();   /* the copy taken */
            int n = 0;
            while (n < cut && saves_job_step_test()) { saves_tick(); n++; }
            int left = saves_job_step_test();
            if (cut == 8) CHECK(!left && n == 7);        /* old file: + NAME -> .rollback, the rollback removed */
            saves_job_cut_test();
            memset(fake_backup, 0, FAKE_BACKUP);
            saves_close();
            saves_open(game);   /* (its recover) */
            int is_old = !memcmp(fake_backup, oldv, FAKE_BACKUP), is_new = !memcmp(fake_backup, newv, FAKE_BACKUP);
            CHECK(is_old || is_new);
            CHECK(!exists(tmp) && !exists(rb) && !exists(part));
            if (cut >= 6) CHECK(is_new);   /* (the new one has its name from the 6th call on) */
            if (cut <= 3) CHECK(is_old);   /* (before .part -> .tmp the new one is a cut-off write) */
            saves_close();
        }
        /* no memory for the copy: the whole write in the frame, as before */
        saves_open(game);
        fake_flush_fp_fails = 1;
        fake_backup[3] ^= 0x55;
        uint8_t w3 = fake_backup[3];
        fake_dirty = 1;
        for (int i = 0; i < 61; i++) saves_tick();
        CHECK(!fake_dirty && !saves_job_step_test());
        fake_flush_fp_fails = 0;
        memset(fake_backup, 0, FAKE_BACKUP);
        CHECK(nds_core_backup_load(sav) == 0 && fake_backup[3] == w3);
        /* a job under way when the menu opens (saves_flush): finished there, then nothing dirty */
        fake_backup[4] ^= 0x33;
        fake_dirty = 1;
        for (int i = 0; i < 63; i++) saves_tick();
        CHECK(saves_job_step_test());
        CHECK(saves_flush() == 0 && !saves_job_step_test());
        uint8_t w4 = fake_backup[4];
        memset(fake_backup, 0, FAKE_BACKUP);
        CHECK(nds_core_backup_load(sav) == 0 && fake_backup[4] == w4);
        CHECK(!exists(tmp) && !exists(rb) && !exists(part));
        saves_close();
    }

    /* Issue #91 (B1): battery save lost when calculator is full, rename fails, backoff, and cross-game isolation */
    {
        struct rlimit orig_fsize, small_fsize;
        CHECK(getrlimit(RLIMIT_FSIZE, &orig_fsize) == 0);
        void (*old_xfsz)(int) = signal(SIGXFSZ, SIG_IGN);
        small_fsize = orig_fsize;
        small_fsize.rlim_cur = 100;   /* < FAKE_BACKUP (512): causes write/fclose to fail with EFBIG */

        const char *game_a = "somewhere/FullA.nds.tns";
        const char *game_b = "somewhere/FullB.nds.tns";
        char sav_a[512], sav_b[512], tmp_a[600], blocker[640];
        saves_battery_path(game_a, sav_a, sizeof sav_a);
        saves_battery_path(game_b, sav_b, sizeof sav_b);
        snprintf(tmp_a, sizeof tmp_a, "%s.tmp", sav_a);
        snprintf(blocker, sizeof blocker, "%s/block", tmp_a);
        remove(sav_a); remove(sav_b); remove(blocker); rmdir(tmp_a);

        uint8_t old_a[FAKE_BACKUP], new_a[FAKE_BACKUP], v2_a[FAKE_BACKUP], orig_b[FAKE_BACKUP];
        for (int i = 0; i < FAKE_BACKUP; i++) {
            old_a[i] = (uint8_t) (i ^ 0x11);
            new_a[i] = (uint8_t) (i ^ 0x22);
            v2_a[i]  = (uint8_t) (i ^ 0x33);
            orig_b[i] = (uint8_t) (i ^ 0x77);
        }
        memcpy(fake_backup, old_a, FAKE_BACKUP);
        CHECK(nds_core_backup_flush(sav_a) == 0);
        memcpy(fake_backup, orig_b, FAKE_BACKUP);
        CHECK(nds_core_backup_flush(sav_b) == 0);

        /* 1. Step job fails AND whole write fails under full disk; notice once; backoff grows; room returns -> succeeds */
        fake_osd_count = 0; fake_osd_last[0] = 0;
        saves_open(game_a);
        CHECK_MEM(fake_backup, old_a, FAKE_BACKUP);
        memcpy(fake_backup, new_a, FAKE_BACKUP);
        fake_dirty = 1;
        CHECK(setrlimit(RLIMIT_FSIZE, &small_fsize) == 0);
        for (int i = 0; i < 61; i++) saves_tick();   /* bj_take clears fake_dirty */
        CHECK(!fake_dirty);
        for (int i = 0; i < 10 && saves_job_step_test(); i++) saves_tick();   /* step job fails -> bj.retry = 1 */
        CHECK(!saves_job_step_test() && saves_unsaved());
        for (int i = 0; i < 61; i++) saves_tick();   /* first whole-write retry -> fails, backoff 60 -> 120, OSD once */
        CHECK(saves_unsaved());
        CHECK_EQ_U32(fake_osd_count, 1);
        CHECK(strstr(fake_osd_last, "Calculator full") != NULL);
        /* Restore disk space immediately: 65 frames must NOT retry yet (proving backoff doubled to 120) */
        CHECK(setrlimit(RLIMIT_FSIZE, &orig_fsize) == 0);
        for (int i = 0; i < 65; i++) saves_tick();
        CHECK(saves_unsaved() && fake_osd_count == 1);
        /* 65 more frames (total 130 >= 121): retry fires at 120 and writes new_a */
        for (int i = 0; i < 65; i++) saves_tick();
        CHECK(!saves_unsaved());
        CHECK(saves_flush_wait() == 0);
        memset(fake_backup, 0, FAKE_BACKUP);
        CHECK(nds_core_backup_load(sav_a) == 0);
        CHECK_MEM(fake_backup, new_a, FAKE_BACKUP);

        /* Second consecutive failure doubles backoff again (60 -> 120 -> 240) */
        fake_osd_count = 0; fake_osd_last[0] = 0;
        memcpy(fake_backup, v2_a, FAKE_BACKUP);
        fake_dirty = 1;
        CHECK(setrlimit(RLIMIT_FSIZE, &small_fsize) == 0);
        CHECK(saves_flush_wait() != 0);              /* 1st fail: backoff 60 -> 120, OSD once */
        CHECK(saves_unsaved() && fake_osd_count == 1);
        CHECK(saves_flush_wait() != 0);              /* 2nd fail: backoff 120 -> 240, OSD still once */
        CHECK(saves_unsaved() && fake_osd_count == 1);
        CHECK(setrlimit(RLIMIT_FSIZE, &orig_fsize) == 0);
        for (int i = 0; i < 130; i++) saves_tick();  /* past 120, before 240 -> must NOT have retried yet */
        CHECK(saves_unsaved());
        for (int i = 0; i < 120; i++) saves_tick();  /* total 250 >= 241 -> retries and writes v2_a */
        CHECK(!saves_unsaved());
        memset(fake_backup, 0, FAKE_BACKUP);
        CHECK(nds_core_backup_load(sav_a) == 0);
        CHECK_MEM(fake_backup, v2_a, FAKE_BACKUP);
        /* Restore new_a on disk for test 2 below */
        memcpy(fake_backup, new_a, FAKE_BACKUP);
        fake_dirty = 1;
        CHECK(saves_flush_wait() == 0);

        /* 2. Whole write to .part succeeds (clears fake_dirty) and rename fails -> retry stays set -> succeeds once unblocked */
        CHECK(mkdir(tmp_a, 0777) == 0);
        { FILE *bf = fopen(blocker, "wb"); CHECK(bf != NULL); if (bf) { fputc('x', bf); fclose(bf); } }
        memcpy(fake_backup, v2_a, FAKE_BACKUP);
        fake_dirty = 1;
        fake_osd_count = 0;
        CHECK(saves_flush() != 0);
        CHECK(!fake_dirty && saves_unsaved());
        CHECK_EQ_U32(fake_osd_count, 1);
        memset(fake_backup, 0, FAKE_BACKUP);
        CHECK(nds_core_backup_load(sav_a) == 0);
        CHECK_MEM(fake_backup, new_a, FAKE_BACKUP);   /* old file still intact */
        memcpy(fake_backup, v2_a, FAKE_BACKUP);
        remove(blocker);
        CHECK(rmdir(tmp_a) == 0);
        CHECK(saves_flush_wait() == 0);
        CHECK(!saves_unsaved());
        memset(fake_backup, 0, FAKE_BACKUP);
        CHECK(nds_core_backup_load(sav_a) == 0);
        CHECK_MEM(fake_backup, v2_a, FAKE_BACKUP);
        saves_close();

        /* 3. Game closed while still full: next game opened must NOT overwrite its own save file */
        saves_open(game_a);
        fake_backup[0] ^= 0xFF;
        fake_dirty = 1;
        CHECK(setrlimit(RLIMIT_FSIZE, &small_fsize) == 0);
        CHECK(saves_flush_wait() != 0);
        CHECK(saves_unsaved());
        saves_close();   /* closes while full */
        CHECK(setrlimit(RLIMIT_FSIZE, &orig_fsize) == 0);
        saves_open(game_b);
        CHECK_MEM(fake_backup, orig_b, FAKE_BACKUP);
        fake_backup[0] ^= 0xAA;   /* dirty is 0: never saved in game B */
        fake_dirty = 0;
        for (int i = 0; i < 200; i++) saves_tick();
        CHECK(saves_flush_wait() == 0);
        saves_close();
        memset(fake_backup, 0, FAKE_BACKUP);
        CHECK(nds_core_backup_load(sav_b) == 0);
        CHECK_MEM(fake_backup, orig_b, FAKE_BACKUP);

        /* 4. Game dropped after a failed step job (saves_drop): next game's file stays unchanged */
        saves_open(game_a);
        fake_backup[1] ^= 0xFF;
        fake_dirty = 1;
        for (int i = 0; i < 61; i++) saves_tick();   /* bj_take started step job */
        CHECK(saves_job_step_test());
        CHECK(setrlimit(RLIMIT_FSIZE, &small_fsize) == 0);
        saves_drop();   /* bj_finish fails inside saves_drop */
        CHECK(setrlimit(RLIMIT_FSIZE, &orig_fsize) == 0);
        saves_close();
        saves_open(game_b);
        fake_backup[1] ^= 0x55;
        fake_dirty = 0;
        for (int i = 0; i < 200; i++) saves_tick();
        saves_close();
        memset(fake_backup, 0, FAKE_BACKUP);
        CHECK(nds_core_backup_load(sav_b) == 0);
        CHECK_MEM(fake_backup, orig_b, FAKE_BACKUP);

        signal(SIGXFSZ, old_xfsz);
        remove(sav_a); remove(sav_b);
    }

    /* Issue #92 (B2): unreadable calculator save stays untouched & visible; latest valid (other N) is loaded */
    {
        const char *gbad = "somewhere/BadSave.nds.tns";
        char sav0[512], oth1[600], oth2[600];
        saves_battery_path(gbad, sav0, sizeof sav0);
        snprintf(oth1, sizeof oth1, "%s/BadSave.nds (other 1).sav.tns", DIR "/files");
        snprintf(oth2, sizeof oth2, "%s/BadSave.nds (other 2).sav.tns", DIR "/files");
        remove(sav0); remove(oth1); remove(oth2);

        const char bad_bytes[] = "CORRUPT_SAVE_DATA";
        { FILE *bf = fopen(sav0, "wb"); CHECK(bf != NULL); if (bf) { fwrite(bad_bytes, 1, sizeof bad_bytes, bf); fclose(bf); } }

        /* Launch 1: primary unreadable -> untouched, new saves go to (other 1) */
        fake_osd_count = 0; fake_osd_last[0] = 0;
        saves_open(gbad);
        CHECK(fake_osd_count == 1 && strstr(fake_osd_last, "(other 1)") != NULL);
        uint8_t s1[FAKE_BACKUP], s2[FAKE_BACKUP], s3[FAKE_BACKUP];
        for (int i = 0; i < FAKE_BACKUP; i++) { s1[i] = (uint8_t) (i + 1); s2[i] = (uint8_t) (i + 2); s3[i] = (uint8_t) (i + 3); }
        memcpy(fake_backup, s1, FAKE_BACKUP);
        fake_dirty = 1;
        CHECK(saves_flush() == 0);
        saves_close();
        CHECK(exists(sav0) && fsize(sav0) == (long) sizeof bad_bytes);
        CHECK(exists(oth1));

        /* Launch 2: primary still bad & untouched -> automatically loads valid (other 1) and saves back to it */
        memset(fake_backup, 0, FAKE_BACKUP);
        fake_osd_count = 0; fake_osd_last[0] = 0;
        saves_open(gbad);
        CHECK_MEM(fake_backup, s1, FAKE_BACKUP);
        CHECK(fake_osd_count == 1 && strstr(fake_osd_last, "using (other 1)") != NULL);
        memcpy(fake_backup, s2, FAKE_BACKUP);
        fake_dirty = 1;
        CHECK(saves_flush() == 0);
        saves_close();
        CHECK(exists(sav0) && fsize(sav0) == (long) sizeof bad_bytes);

        /* Launch 3: (other 2) is also unreadable while (other 1) is valid -> loads latest non-bad (other 1) */
        { FILE *bf = fopen(oth2, "wb"); CHECK(bf != NULL); if (bf) { fwrite(bad_bytes, 1, sizeof bad_bytes, bf); fclose(bf); } }
        memset(fake_backup, 0, FAKE_BACKUP);
        fake_osd_count = 0; fake_osd_last[0] = 0;
        saves_open(gbad);
        CHECK_MEM(fake_backup, s2, FAKE_BACKUP);
        CHECK(fake_osd_count == 1 && strstr(fake_osd_last, "using (other 1)") != NULL);
        saves_close();
        CHECK(exists(oth2) && fsize(oth2) == (long) sizeof bad_bytes);

        /* Launch 4: now corrupt (other 1) too -> both bad files stay untouched, new saves go to free (other 3) */
        char oth3[600];
        snprintf(oth3, sizeof oth3, "%s/BadSave.nds (other 3).sav.tns", DIR "/files");
        remove(oth3);
        { FILE *bf = fopen(oth1, "wb"); CHECK(bf != NULL); if (bf) { fwrite(bad_bytes, 1, sizeof bad_bytes, bf); fclose(bf); } }
        fake_osd_count = 0; fake_osd_last[0] = 0;
        saves_open(gbad);
        CHECK(fake_osd_count == 1 && strstr(fake_osd_last, "(other 3)") != NULL);
        memcpy(fake_backup, s3, FAKE_BACKUP);
        fake_dirty = 1;
        CHECK(saves_flush() == 0);
        saves_close();
        CHECK(exists(sav0) && fsize(sav0) == (long) sizeof bad_bytes);
        CHECK(exists(oth1) && fsize(oth1) == (long) sizeof bad_bytes);
        CHECK(exists(oth2) && fsize(oth2) == (long) sizeof bad_bytes);
        memset(fake_backup, 0, FAKE_BACKUP);
        CHECK(nds_core_backup_load(oth3) == 0);
        CHECK_MEM(fake_backup, s3, FAKE_BACKUP);

        remove(sav0); remove(oth1); remove(oth2); remove(oth3);
    }

    /* loading a state after a failed battery write clears bj.retry so the state's older
     * backup RAM is never flushed over the newer save file on disk. */
    {
        struct rlimit orig_fsize, small_fsize;
        CHECK(getrlimit(RLIMIT_FSIZE, &orig_fsize) == 0);
        void (*old_xfsz)(int) = signal(SIGXFSZ, SIG_IGN);
        small_fsize = orig_fsize;
        small_fsize.rlim_cur = 100;

        const char *gst = "somewhere/RetryLoad.nds.tns";
        char sav[512], st1[512];
        saves_battery_path(gst, sav, sizeof sav);
        saves_state_path(gst, 1, st1, sizeof st1);
        remove(sav); remove(st1);

        uint8_t older[FAKE_BACKUP], good[FAKE_BACKUP], unsaved[FAKE_BACKUP];
        for (int i = 0; i < FAKE_BACKUP; i++) {
            older[i] = (uint8_t) (i ^ 0x10);
            good[i] = (uint8_t) (i ^ 0x50);
            unsaved[i] = (uint8_t) (i ^ 0x90);
        }
        memcpy(fake_backup, good, FAKE_BACKUP);
        CHECK(nds_core_backup_flush(sav) == 0);

        saves_open(gst);
        fake_state_value = 0x12345678u;
        CHECK(saves_state_save(gst, 1, NULL) == 0);

        /* Trigger a failed battery write so bj.retry is set */
        memcpy(fake_backup, unsaved, FAKE_BACKUP);
        fake_dirty = 1;
        CHECK(setrlimit(RLIMIT_FSIZE, &small_fsize) == 0);
        CHECK(saves_flush() == -1 && saves_unsaved());
        CHECK(setrlimit(RLIMIT_FSIZE, &orig_fsize) == 0);

        /* Load state (replaces backup RAM with older save and clears dirty) -> bj.retry must be cleared */
        memcpy(fake_state_backup, older, FAKE_BACKUP);
        fake_state_resets_backup = 1;
        CHECK(saves_state_load(gst, 1, NULL) == 0);
        fake_state_resets_backup = 0;
        CHECK(!saves_unsaved());

        /* Even after many ticks, flush, and close, the good save on disk must stay untouched */
        for (int i = 0; i < 2000; i++) saves_tick();
        CHECK(saves_flush() == 0);
        saves_close();
        memset(fake_backup, 0, FAKE_BACKUP);
        CHECK(nds_core_backup_load(sav) == 0);
        CHECK_MEM(fake_backup, good, FAKE_BACKUP);

        signal(SIGXFSZ, old_xfsz);
        remove(sav); remove(st1);
    }

    /* temporary load failures (-2 I/O, -3 OOM) do NOT divert progress into "(other N)" */
    {
        const char *gtmp = "somewhere/TempFail.nds.tns";
        char sav[512], oth1[600];
        saves_battery_path(gtmp, sav, sizeof sav);
        snprintf(oth1, sizeof oth1, "%s/TempFail.nds (other 1).sav.tns", DIR "/files");
        remove(sav); remove(oth1);

        uint8_t good[FAKE_BACKUP], newer[FAKE_BACKUP];
        for (int i = 0; i < FAKE_BACKUP; i++) { good[i] = (uint8_t) (i ^ 0x3A); newer[i] = (uint8_t) (i ^ 0xC5); }
        memcpy(fake_backup, good, FAKE_BACKUP);
        CHECK(nds_core_backup_flush(sav) == 0);

        static const int temp_errs[2] = { -2, -3 };
        for (int ei = 0; ei < 2; ei++) {
            fake_osd_count = 0; fake_osd_last[0] = 0;
            fake_load_error = temp_errs[ei];
            saves_open(gtmp);
            fake_load_error = 0;
            CHECK(fake_osd_count == 1 && strstr(fake_osd_last, "saving off") != NULL);
            memcpy(fake_backup, newer, FAKE_BACKUP);
            fake_dirty = 1;
            CHECK(saves_flush() == 0);
            saves_close();
            CHECK(!exists(oth1));
            memset(fake_backup, 0, FAKE_BACKUP);
            CHECK(nds_core_backup_load(sav) == 0);
            CHECK_MEM(fake_backup, good, FAKE_BACKUP);
        }

        remove(sav); remove(oth1);
    }

    /* GAMEDB_NONE (no save chip) with a stray non-empty .sav.tns: untouched, no misleading "(other 1)" OSD */
    {
        const char *gnone = "somewhere/NoSave.nds.tns";
        char sav[512], oth1[600];
        saves_battery_path(gnone, sav, sizeof sav);
        snprintf(oth1, sizeof oth1, "%s/NoSave.nds (other 1).sav.tns", DIR "/files");
        remove(sav); remove(oth1);

        const char stray[] = "STRAY_FILE_BYTES!";
        { FILE *bf = fopen(sav, "wb"); CHECK(bf != NULL); if (bf) { fwrite(stray, 1, sizeof stray, bf); fclose(bf); } }
        fake_osd_count = 0; fake_osd_last[0] = 0;
        saves_set_no_save(1);
        saves_open(gnone);
        CHECK_EQ_U32(fake_osd_count, 0);
        CHECK(strstr(fake_osd_last, "(other") == NULL);
        saves_close();
        CHECK(exists(sav) && fsize(sav) == (long) sizeof stray);
        CHECK(!exists(oth1));
        remove(sav);
    }
}

/* ---------------------------------------------------------------- game list ---- */
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t) v; p[1] = (uint8_t) (v >> 8); }

/* A fake DS ROM: a 0x200 header with the game code, a banner (icon pattern from seed, title lines), filler. */
static void make_rom(const char *path, const char *code, const char *title, int seed, int banner)
{
    static uint8_t rom[0x200 + 0x840 + 0x10000];
    memset(rom, 0, sizeof rom);
    memcpy(rom, "FAKEGAME", 8);
    memcpy(rom + 0x0C, code, 4);
    rom[0x80] = (uint8_t) (sizeof rom & 0xFF); rom[0x81] = (uint8_t) (sizeof rom >> 8); rom[0x82] = (uint8_t) (sizeof rom >> 16);
    if (banner) {
        rom[0x68] = 0x00; rom[0x69] = 0x02;   /* banner at 0x200 */
        uint8_t *b = rom + 0x200;
        b[0] = 1;
        for (int i = 0; i < 0x200; i++) b[0x20 + i] = (uint8_t) (i * 7 + seed);
        for (int i = 0; i < 16; i++) put16(b + 0x220 + 2 * i, (uint16_t) (i * 0x0842 + seed));
        for (int lang = 0; lang < 6; lang++)
            for (int i = 0; title[i]; i++) put16(b + 0x240 + lang * 0x100 + 2 * i, (uint16_t) (unsigned char) title[i]);
    }
    for (unsigned i = 0x200 + 0x840; i < sizeof rom; i++) rom[i] = (uint8_t) (i * 13 + seed);
    FILE *f = fopen(path, "wb");
    fwrite(rom, 1, sizeof rom, f);
    fclose(f);
}

static void test_gamelist(void)
{
    const char *g = DIR "/games";
    mkdir(g, 0777);
    static const char *const old[] = { "zeta.nds.tns", "alpha.nds.tns", "plain.nds.tns", "readme.txt.tns",
                                       "packed.ndz.tns", "packed.ndz.1.tns", "packed.nds" };
    char p[512];
    for (unsigned i = 0; i < sizeof old / sizeof *old; i++) { snprintf(p, sizeof p, "%s/%s", g, old[i]); remove(p); }
    make_rom(DIR "/games/zeta.nds.tns", "ZETA", "Zeta Game\nThe Sequel\nMaker Co", 3, 1);
    make_rom(DIR "/games/alpha.nds.tns", "ALPH", "Alpha\nAlpha Soft", 5, 1);
    make_rom(DIR "/games/plain.nds.tns", "PLAI", "", 0, 0);
    FILE *f = fopen(DIR "/games/readme.txt.tns", "w"); fputs("not a game", f); fclose(f);
    /* an .ndz made by tools/ndz.py from a fake ROM, named as on the calculator, split in 64 KB parts */
    make_rom(DIR "/packed.nds", "PACK", "Packed\nPacker", 9, 1);
    CHECK(system("python3 tools/ndz.py -o " DIR " " DIR "/packed.nds >/dev/null 2>&1") == 0);
    CHECK(rename(DIR "/packed.ndz", DIR "/games/packed.ndz.tns") == 0);
    game_entry *list;
    int n = gamelist_scan(g, &list, 0);
    CHECK_EQ_U32(n, 4);
    if (n == 4) {
        CHECK(!strcmp(list[0].title, "Alpha") && !strcmp(list[0].code, "ALPH") && !strcmp(list[0].author, "Alpha Soft"));
        CHECK(!strcmp(list[1].title, "Packed") && list[1].is_ndz);
        CHECK(!strcmp(list[2].title, "plain") && !list[2].has_icon);
        CHECK(!strcmp(list[3].title, "Zeta Game") && !strcmp(list[3].author, "Maker Co") && list[3].has_icon);
        uint8_t hdr[0x200], ban[0x840];
        uint16_t icon[32 * 32];
        CHECK(romsrc_peek(DIR "/games/zeta.nds.tns", hdr, ban) == 0);
        banner_icon_rgb565(ban, icon);
        CHECK_MEM(icon, list[3].icon, sizeof icon);
    }
    free(list);
    /* a split part next to it is not listed as a game */
    f = fopen(DIR "/games/packed.ndz.1.tns", "wb"); fputs("x", f); fclose(f);
    n = gamelist_scan(g, &list, 0);
    CHECK_EQ_U32(n, 4);
    free(list);
    remove(DIR "/games/packed.ndz.1.tns");
    /* the longest name listed, whole, its title cut at a letter of three bytes; one byte more is left out */
    for (int more = 0; more < 2; more++) {
        char name[GAME_FILE_MAX + 2] = "", path[600];
        for (int i = 0; i < 72; i++) strcat(name, "\xE6\xBC\xA2");
        strcat(name, more ? "+.nds.tns" : ".nds.tns");
        CHECK(strlen(name) == (size_t) (GAME_FILE_MAX + more));
        snprintf(path, sizeof path, DIR "/games/%s", name);
        make_rom(path, "LONG", "", 0, 0);
        n = gamelist_scan(g, &list, 0);
        CHECK_EQ_U32(n, more ? 4 : 5);
        int found = 0;
        for (int i = 0; i < n; i++)
            if (!strcmp(list[i].file, name)) {
                found = 1;
                CHECK(strlen(list[i].title) == 93 && !strncmp(list[i].title, name, 93));
            }
        CHECK(found == !more);
        free(list);
        remove(path);
    }
    CHECK(romsrc_is_ndz_part("a.ndz.1.tns") && romsrc_is_ndz_part("a.ndz.12") && !romsrc_is_ndz_part("a.ndz.tns"));

    /* rom_read through the cache equals the file, raw and .ndz */
    static uint8_t want[0x10A40], got[0x10A40];
    f = fopen(DIR "/packed.nds", "rb");
    CHECK(fread(want, 1, sizeof want, f) == sizeof want);
    fclose(f);
    const char *paths[2] = { DIR "/packed.nds", DIR "/games/packed.ndz.tns" };
    for (int k = 0; k < 2; k++) {
        CHECK(romsrc_open(paths[k], 64) == 0);
        CHECK_EQ_U32(rom_size(), sizeof want);
        memset(got, 0, sizeof got);
        CHECK(rom_read(0, got, sizeof got) == (int32_t) sizeof got);
        CHECK_MEM(got, want, sizeof want);
        CHECK(rom_read(0x8123, got, 100) == 100);
        CHECK_MEM(got, want + 0x8123, 100);
        CHECK(!memcmp(romsrc_header() + 0x0C, "PACK", 4));
        romsrc_close();
    }
    CHECK(romsrc_open(DIR "/games/readme.txt.tns", 64) != 0);

    /* fe/polish1 item 2: the read-ahead gives the file's bytes, raw and .ndz, 64 KB cache (2 pages): the cartridge's
     * 512-byte reads through a 1 MB ROM one after the other, then from random places; with it off the same bytes */
    {
        enum { BIG = 0x100000 + 0x1234 };
        static uint8_t big[BIG], rd[512];
        memset(big, 0, 0x200);
        memcpy(big, "FAKEGAME", 8);
        memcpy(big + 0x0C, "AHED", 4);
        big[0x80] = (uint8_t) (BIG & 0xFF); big[0x81] = (uint8_t) (BIG >> 8); big[0x82] = (uint8_t) (BIG >> 16);
        for (unsigned i = 0x200; i < BIG; i++) big[i] = (uint8_t) ((i / 7) ^ (i % 251 < 120 ? rnd() : 0));
        f = fopen(DIR "/ahead.nds", "wb");
        fwrite(big, 1, BIG, f);
        fclose(f);
        CHECK(system("python3 tools/ndz.py -o " DIR " --split 0 " DIR "/ahead.nds >/dev/null 2>&1") == 0);
        const char *ap[2] = { DIR "/ahead.nds", DIR "/ahead.ndz" };
        uint32_t calls[2][2];
        for (int on = 0; on < 2; on++)
            for (int k = 0; k < 2; k++) {
                romsrc_opt_ahead = on;
                CHECK(romsrc_open(ap[k], 64) == 0);
                int bad = 0;
                for (uint32_t o = 0; o + 512 <= BIG; o += 512) bad += rom_read(o, rd, 512) != 512 || memcmp(rd, big + o, 512);
                romsrc_ahead_stats sq;
                romsrc_ahead_stats_get(&sq);
                calls[on][k] = sq.calls;   /* (the reads in a row: the random ones differ run to run) */
                for (int i = 0; i < 3000; i++) {
                    uint32_t o = rnd() % (BIG - 512);
                    bad += rom_read(o, rd, 512) != 512 || memcmp(rd, big + o, 512);
                }
                CHECK_EQ_U32(bad, 0);
                romsrc_ahead_stats st;
                romsrc_ahead_stats_get(&st);
                if (on) CHECK(st.ahead_calls > 10 && st.served > 10 && st.served <= st.ahead_pages);
                else CHECK(st.ahead_calls == 0 && st.served == 0);
                romsrc_close();
            }
        romsrc_opt_ahead = 1;
        printf("  read-ahead, 1 MB ROM read in a row, 64 KB cache: file calls raw %u -> %u, ndz %u -> %u\n", calls[0][0], calls[1][0],
               calls[0][1], calls[1][1]);
        CHECK(calls[0][0] == 33 && calls[1][0] == 17 && calls[0][1] == 33 && calls[1][1] == 17);
    }
}

/* ---------------------------------------------------------------- sound ---- */
static void test_sound(void)
{
    /* the resampler on a 1 kHz sine: 32,728 -> 48,000 Hz */
    static int16_t in[2 * 3272], out[2 * 6000];
    fake_audio_left = 3272;
    fake_audio_pos = 0;
    CHECK_EQ_U32(nds_core_audio_read(in, 3272), 3272);
    resampler r;
    resampler_init(&r, 32728, 48000);
    uint32_t n = resampler_run(&r, in, 1000, out, 6000);
    n += resampler_run(&r, in + 2000, 2272, out + 2 * n, 6000 - n);
    CHECK(n >= 4797 && n <= 4800);
    int maxerr = 0;
    for (uint32_t k = 0; k < n; k++) {
        double t = (double) k * r.step / 65536.0;   /* input sample position */
        double v = 16000.0 * sin(2 * M_PI * 1000 * t / 32728.0);
        int e = (int) fabs(v - out[2 * k]), e2 = (int) fabs(-v - out[2 * k + 1]);
        if (e > maxerr) maxerr = e;
        if (e2 > maxerr) maxerr = e2;
    }
    CHECK(maxerr < 100);   /* linear interpolation of a 1 kHz sine: about 70 at most, plus rounding */
    /* same rate: the step is 1.0 */
    resampler_init(&r, 32728, 32728);
    CHECK_EQ_U32(r.step, 0x10000);
    /* volume */
    int16_t v[4] = { 1000, -1000, 32767, -32768 };
    audio_apply_volume(v, 4, 20);
    CHECK(v[0] == 1000 && v[3] == -32768);
    audio_apply_volume(v, 4, 10);
    CHECK(v[0] == 250 && v[1] == -250);
    audio_apply_volume(v, 4, 0);
    CHECK(v[0] == 0 && v[3] == 0);
    /* the pipeline with an empty ring (the core before the sound work): nothing, no harm */
    fake_audio_left = 0;
    CHECK(audio_start(&audio_out_null));
    CHECK_EQ_U32(audio_pump(), 0);
    audio_stop();
    /* the calculator's stub: "no sound device", and pump still drains */
    CHECK(!audio_start(&audio_out_nspire));
    CHECK(audio_device_name() == NULL);
    fake_audio_left = 600;
    CHECK_EQ_U32(audio_pump(), 600);
    /* one second into the WAV writer at 48 kHz, in 60 frames' chunks */
    audio_wav_path = DIR "/out.wav";
    CHECK(audio_start(&audio_out_wav));
    CHECK_EQ_U32(audio_device_rate(), 48000);
    audio_set_volume(20);
    fake_audio_pos = 0;
    uint32_t total = 0;
    for (int f = 0; f < 60; f++) {
        fake_audio_left = f < 59 ? 545 : 32728 - 59 * 545;
        total += audio_pump();
    }
    audio_stop();
    CHECK_EQ_U32(total, 32728);
    long sz = fsize(DIR "/out.wav");
    CHECK(sz >= 44 + 47990 * 4 && sz <= 44 + 48010 * 4);
}

/* ---------------------------------------------------------------- the calculator's timer (review-fe-hw 2, 7) ---- */
static void test_timer(void)
{
    /* which OS modes are followed */
    CHECK(ptimer_borrowable(0x82, 0, 12000000));                         /* free running 32-bit */
    CHECK(!ptimer_borrowable(0x83, 0, 12000000));                        /* one-shot: stops at 0 */
    CHECK(!ptimer_borrowable(0x80, 0xFFFF, 12000000));                   /* 16-bit */
    CHECK(!ptimer_borrowable(0xC2, 12000000, 12000000));                 /* periodic 1 s: wraps lost */
    CHECK(ptimer_borrowable(0xC2, 48000000, 12000000));                  /* periodic 4 s */
    CHECK(!ptimer_borrowable(0xC2, 0xFFFFFFFFu, 0));                     /* rate unknown */
    CHECK(!ptimer_borrowable(0x02, 0, 12000000));                        /* not running: not borrowed (own) */
    /* the scale: never 0 for a timer it paces with; 0 for one it can't */
    uint32_t rate;
    CHECK(ptimer_scale(500000, 384, &rate) != 0 && rate == 12000000);   /* 12 MHz: 500,000 counts in 16M cycles at 384 MHz */
    CHECK(ptimer_scale(50, 396, &rate) == 0);                            /* hardly moved */
    CHECK(ptimer_scale(500, 396, &rate) == 0);                           /* 12,375 a second: under 16384 */
    CHECK(ptimer_scale(1323, 396, &rate) != 0 && rate == 32744);         /* review-fe2 N9: a 32,768 Hz count, read low */
    CHECK(ptimer_scale(1324, 396, &rate) != 0 && rate == 32769);
    CHECK(ptimer_scale(0xFFFFFFFFu, 396, &rate) == 0);                   /* absurd */
    /* 60 s at 12 MHz in reads of 1/60 s give 60 s of ticks to the tick (the 16.16 scale gave 0.54% more) */
    uint64_t sc = ptimer_scale(500000, 384, &rate);
    uint32_t last = 0xFFFFFFFFu, frac = 0, ticks = 0, raw = last;
    for (int i = 0; i < 3600; i++) { raw -= 200000; ptimer_follow(raw, &last, 0, 0, sc, &frac, &ticks); }
    CHECK(ticks >= 60u * 32768 - 1 && ticks <= 60u * 32768 + 1);
    /* the old 16.16 factor for the same: 178 instead of 178.96 */
    CHECK_EQ_U32((uint32_t) (((uint64_t) 32768 << 16) / 12000000), 178);
    /* free-running wrap through 0, and a periodic reload (load 48M) */
    last = 100; frac = 0; ticks = 0;
    ptimer_follow(0xFFFFFFFFu - 99, &last, 0, 0, sc, &frac, &ticks);     /* 200 counts across the wrap */
    CHECK(ticks == 0 && frac != 0);
    last = 100; frac = 0; ticks = 0;
    ptimer_follow(48000000 - 99, &last, 1, 48000000, sc, &frac, &ticks); /* 100 + 100 counts through the reload */
    uint32_t last2 = 300, f2 = 0, t2 = 0;
    ptimer_follow(100, &last2, 1, 48000000, sc, &f2, &t2);               /* the same 200 counts, no reload */
    CHECK(frac == f2 && ticks == t2);
    /* the no-timer wait: 1/60 s at 396 MHz is 1.65 M cycles */
    CHECK_EQ_U32(ptimer_spin_turns(546, 396), 1649597);
}

/* review-fe2 N3: a device at 96 and 192 kHz gets the whole stream (in / 32728 * rate frames, within the resampler's
 * pending outputs after the last input frame); before the fix 96 kHz gave 57% */
static uint32_t hi_rate, hi_frames;
static uint32_t hi_open(uint32_t r) { (void) r; return hi_rate; }
static uint32_t hi_write(const int16_t *f, uint32_t n) { (void) f; hi_frames += n; return n; }
static uint32_t hi_queued(void) { return 0; }
static void hi_close(void) {}
static uint32_t hi_rate_fn(void) { return hi_rate; }
static void test_high_rates(void)
{
    static const audio_out hi = { "hi", hi_open, hi_write, hi_queued, hi_close, hi_rate_fn };
    static const uint32_t rates[] = { 48000, 96000, 192000 };
    for (int k = 0; k < 3; k++) {
        hi_rate = rates[k];
        hi_frames = 0;
        CHECK(audio_start(&hi));
        audio_set_volume(20);
        fake_audio_pos = 0;
        uint32_t in = 0;
        for (int f = 0; f < 60; f++) { fake_audio_left = f % 3 ? 547 : 548; in += fake_audio_left; audio_pump(); }
        audio_stop();
        /* (the outputs between the last input frame and the next are still to come: rate / 32728 + 1 at most) */
        uint32_t want = (uint32_t) ((uint64_t) in * rates[k] / 32728), slack = rates[k] / 32728 + 2;
        CHECK(hi_frames + slack >= want && hi_frames <= want + 2);
    }
}

/* ---------------------------------------------------------------- review F3: the harvest key ---- */
/* the core's switches (fe_api.h), here: what the frontend asked for last */
static int fake_speedups = -1, fake_sound_driver;
void nds_core_set_speedups(int on) { fake_speedups = on; }
void nds_core_set_sound_driver(int mode) { fake_sound_driver = mode; }
int nds_core_sound_driver(void) { return fake_sound_driver; }
/* perf/snd-hle: the hidden key "sndhle". integ/r3 (decision): on by default, mode 3 (any recognised
 * NitroSDK driver, every implemented path), also in a block without the line (an older saved block has none); a
 * block with sndhle=0 keeps it off; 0..3 kept in range, each written back and read again, applied at a game's start */
static void test_sndhle_key(void)
{
    char buf[SELFSTORE_SIZE];
    config_defaults();
    CHECK_EQ_U32(cfg.sndhle, CONFIG_SNDHLE_DEFAULT);
    CHECK_EQ_U32(CONFIG_SNDHLE_DEFAULT, 3);
    config_parse("nds4nspire settings 1\nlayout=2\n");   /* a block without the key: the default, on */
    CHECK_EQ_U32(cfg.sndhle, 3);
    sndhle_apply(cfg.sndhle);
    CHECK_EQ_U32(fake_sound_driver, 3);
    config_defaults();
    config_parse("nds4nspire settings 1\nlayout=2\nsndhle=0\n");   /* a block that says off: off */
    CHECK_EQ_U32(cfg.sndhle, 0);
    sndhle_apply(cfg.sndhle);
    CHECK_EQ_U32(fake_sound_driver, 0);
    for (int v = 0; v <= 3; v++) {   /* each value: parsed, written back, read again by a fresh start */
        char line[16];
        snprintf(line, sizeof line, "sndhle=%d\n", v);
        config_defaults();
        config_parse(line);
        CHECK_EQ_U32(cfg.sndhle, (uint32_t) v);
        config_format(buf, sizeof buf);
        snprintf(line, sizeof line, "\nsndhle=%d\n", v);
        CHECK(strstr(buf, line) != NULL);
        config_defaults();
        config_parse(buf);
        CHECK_EQ_U32(cfg.sndhle, (uint32_t) v);
        sndhle_apply(cfg.sndhle);
        CHECK_EQ_U32(fake_sound_driver, (uint32_t) v);
    }
    config_parse("sndhle=2\n");
    config_parse("sndhle=4\n");    /* out of range: kept */
    CHECK_EQ_U32(cfg.sndhle, 2);
    config_parse("sndhle=-1\n");
    CHECK_EQ_U32(cfg.sndhle, 2);
    sndhle_apply(0);
    CHECK_EQ_U32(fake_sound_driver, 0);
    config_defaults();
    config_format(buf, sizeof buf);
    CHECK(strstr(buf, "\nsndhle=3\n") != NULL);   /* (a fresh block writes the default) */
}
static void check_harvest(int enabled)
{
    harvest_apply(cfg.harvest);
    CHECK_EQ_U32(fake_speedups, enabled);   /* (what the core does with it: suite fe_api5) */
}

static void test_harvest(void)
{
    /* on by default and in a block without the line (an older build's: the master block below has none) */
    config_defaults();
    CHECK_EQ_U32(cfg.harvest, 1);
    config_parse("nds4nspire settings 1\nlayout=2\n");
    CHECK_EQ_U32(cfg.harvest, 1);
    check_harvest(1);
    config_parse("harvest=0\n");
    CHECK_EQ_U32(cfg.harvest, 0);
    config_parse("harvest=7\n");   /* out of range: kept */
    CHECK_EQ_U32(cfg.harvest, 0);
    char buf[SELFSTORE_SIZE];
    config_format(buf, sizeof buf);
    CHECK(strstr(buf, "\nharvest=0\n") != NULL);
    /* at a game's start (app.c, before nds_core_open): every switch of the set */
    check_harvest(0);
    config_parse("harvest=1\n");
    check_harvest(1);
    config_defaults();
}

/* ---------------------------------------------------------------- F3: the menus' pieces ---- */

/* a settings block written by master (dd739af; tests/suites/fe_units/master_settings.txt, made with master's own
 * config.c and keymap.c): it loads, every value and binding as it was, the new names at their defaults */
static void test_old_settings(void)
{
    static char text[4096];
    FILE *f = fopen("tests/suites/fe_units/master_settings.txt", "r");
    CHECK(f != NULL);
    if (!f) return;
    size_t n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = 0;
    /* through the program file, as the calculator reads it */
    snprintf(fake_program, sizeof fake_program, DIR "/old_program.tns");
    f = fopen(fake_program, "wb");
    for (int i = 0; i < 2000; i++) fputc(i * 7, f);
    fclose(f);
    CHECK(selfstore_write(fake_program, text));
    config_defaults();
    cfg.help_seen = 1;
    CHECK(config_load());
    CHECK_EQ_U32(cfg.layout, 2);
    CHECK_EQ_U32(cfg.swap, 1);
    CHECK_EQ_U32(cfg.frameskip, 3);
    CHECK_EQ_U32(cfg.hud, 0);
    CHECK_EQ_U32(cfg.sound, 0);
    CHECK_EQ_U32(cfg.volume, 7);
    CHECK_EQ_U32(cfg.touch_mode, 1);
    CHECK_EQ_U32(cfg.touch_peek, 1);
    CHECK_EQ_U32(cfg.slot, 4);
    CHECK(!strcmp(cfg.last_game, "Traffic Escape.nds.tns"));
    CHECK_EQ_U32(cfg.help_seen, 1);   /* not in the old block: as it was before the load (the defaults: 0) */
    /* the fast CPU (jitmode.h) is not in the old block: the default (fe/trim: on), the marker OK, never tested,
     * nothing kept; ON-CHIP MEMORY neither: On 2 */
    CHECK_EQ_U32(cfg.cpu_jit, 1);
    CHECK_EQ_U32(cfg.sram, 3);
    CHECK(!strcmp(cfg.jit_state, "OK"));
    CHECK(cfg.jit_mask == -1);
    CHECK(!cfg.jit_seen[0] && !cfg.jit_fatal[0] && !cfg.jit_info[0]);
    CHECK_EQ_U32(keymap[ACT_X][0], KEY_7);
    CHECK_EQ_U32(keymap[ACT_X][1], KEY_9);
    /* stored bindings stay as stored, also where today's defaults differ (master stored Y trig, layout cat) */
    CHECK_EQ_U32(keymap[ACT_Y][0], KEY_TRIG);
    CHECK_EQ_U32(keymap[ACT_LAYOUT][0], KEY_CAT);
    for (int a = 0; a < ACT_COUNT; a++)
        if (a != ACT_X && a != ACT_Y && a != ACT_LAYOUT) CHECK(!memcmp(keymap[a], keymap_default(a), KEY_SLOTS));
    /* and written again, the same values plus the new name */
    char buf[SELFSTORE_SIZE];
    config_format(buf, sizeof buf);
    CHECK(strstr(buf, "layout=2\n") && strstr(buf, "key.10=7,9\n") && strstr(buf, "help_seen=1\n"));
    CHECK(strstr(buf, "cpu_jit=1\n") && strstr(buf, "jit_mask=-1\n") && strstr(buf, "jit_state=OK\n") && strstr(buf, "sram=3\n"));
    CHECK(!strstr(buf, "jit_seen=") && !strstr(buf, "jit_fatal=") && !strstr(buf, "jit_info="));
    CHECK_EQ_U32(cfg.harvest, 1);   /* review F3: not in the old block: on */
    CHECK(strstr(buf, "harvest=1\n") != NULL);
    fake_program[0] = 0;

    /* gpSP's keys_drop_clashing_defaults: a block from a build without the HUD's key line (19) that put Swap on H:
     * the HUD's default (H) is dropped, not doubled; with no clash the default stays */
    config_defaults();
    config_parse("nds4nspire settings 1\nkey.13=H\nkey.0=del\n");
    CHECK_EQ_U32(keymap[ACT_SWAP][0], KEY_H);
    CHECK_EQ_U32(keymap[ACT_HUD][0], 0);
    CHECK_EQ_U32(keymap[ACT_LAYOUT][0], KEY_EQUALS);
    config_defaults();
}

/* nodetail (2026-12-06): the 3D DETAIL setting is gone. A settings block master f5b7b8d wrote has an "r3d_detail=N"
 * line after cpu_speed (its config.c ints table); a player's (the end of the .tns, as the calculator reads it) may hold
 * one. It must load with the line ignored and every other value and binding as stored, and the block written back has
 * no such line. Made here as f5b7b8d's config_format wrote it: today's text with the line put after cpu_speed's;
 * also the line first and last, and every level (0..2) and an out-of-range one. Fails on f5b7b8d (the key read and
 * written back) */
static void test_detail_key_ignored(void)
{
    config_defaults();
    cfg.layout = 2; cfg.swap = 1; cfg.frameskip = 3; cfg.hud = 0; cfg.sound = 1; cfg.volume = 9; cfg.touch_mode = 1;
    cfg.touch_peek = 1; cfg.slot = 5; cfg.help_seen = 1; cfg.cpu_jit = 1; cfg.jit_mask = 0x1F; cfg.sram = 3;
    cfg.cpu_speed = 2;
    snprintf(cfg.last_game, sizeof cfg.last_game, "Pokemon Platinum.nds.tns");
    snprintf(cfg.jit_state, sizeof cfg.jit_state, "OK");
    snprintf(cfg.jit_info, sizeof cfg.jit_info, "1500,2048,0,120,512,0");
    snprintf(cfg.sram_seen, sizeof cfg.sram_seen, "UNDONE");
    snprintf(cfg.cpu_seen, sizeof cfg.cpu_seen, "ESC");
    keymap[ACT_X][0] = (uint8_t) keymap_key_by_name("7");
    keymap[ACT_X][1] = (uint8_t) keymap_key_by_name("9");
    static app_config want;
    static uint8_t want_keys[ACT_COUNT][KEY_SLOTS];
    memcpy(&want, &cfg, sizeof cfg);
    memcpy(want_keys, keymap, sizeof keymap);
    static char today[SELFSTORE_SIZE], text[SELFSTORE_SIZE + 64], back[SELFSTORE_SIZE];
    CHECK(config_format(today, sizeof today) < sizeof today);
    CHECK(strstr(today, "r3d_detail") == NULL);
    const char *after = strstr(today, "\ncpu_speed=2\n");
    CHECK(after != NULL);
    if (!after) return;
    after += strlen("\ncpu_speed=2\n");
    static const char *const lines[4] = { "r3d_detail=2\n", "r3d_detail=1\n", "r3d_detail=0\n", "r3d_detail=7\n" };
    for (int k = 0; k < 6; k++) {
        const char *line = lines[k < 4 ? k : 0];   /* (k 4, 5: level 2 as the first, then the last line) */
        if (k < 4) snprintf(text, sizeof text, "%.*s%s%s", (int) (after - today), today, line, after);
        else if (k == 4) snprintf(text, sizeof text, "nds4nspire settings 1\n%s%s", line, today + strlen("nds4nspire settings 1\n"));
        else snprintf(text, sizeof text, "%s%s", today, line);
        CHECK(strstr(text, line) != NULL);
        /* through the program file, as the calculator reads it (selfstore: the NDS4NCFG area at the end of the .tns) */
        snprintf(fake_program, sizeof fake_program, DIR "/detail_program.tns");
        FILE *f = fopen(fake_program, "wb");
        CHECK(f != NULL);
        if (!f) return;
        for (int i = 0; i < 3000; i++) fputc(i * 13, f);
        fclose(f);
        CHECK(selfstore_write(fake_program, text));
        config_defaults();
        CHECK(config_load());
        CHECK(!memcmp(&cfg, &want, sizeof cfg));
        CHECK(!memcmp(keymap, want_keys, sizeof keymap));
        CHECK_EQ_U32(cfg.layout, 2);
        CHECK_EQ_U32(cfg.cpu_speed, 2);
        CHECK_EQ_U32(cfg.sram, 3);
        CHECK(!strcmp(cfg.last_game, "Pokemon Platinum.nds.tns") && !strcmp(cfg.cpu_seen, "ESC"));
        /* written back: today's block, without the line */
        CHECK(config_format(back, sizeof back) < sizeof back);
        CHECK(!strcmp(back, today));
        CHECK(config_save());
        char *stored = selfstore_read(fake_program);
        CHECK(stored && !strcmp(stored, today));
        free(stored);
    }
    fake_program[0] = 0;
    config_defaults();
}

static void test_keys_f3(void)
{
    int slot = -1;
    /* the defaults (2026-11-28): X cat, Y frac, Next layout "=", trig free; no key on two actions */
    config_defaults();
    CHECK_EQ_U32(keymap[ACT_X][0], KEY_CAT);
    CHECK_EQ_U32(keymap[ACT_Y][0], KEY_FRAC);
    CHECK_EQ_U32(keymap[ACT_LAYOUT][0], KEY_EQUALS);
    CHECK(keymap_user(KEY_TRIG, -1, &slot) < 0);
    for (int a = 0; a < ACT_COUNT; a++)
        for (int s = 0; s < KEY_SLOTS; s++)
            if (keymap[a][s]) CHECK(keymap_user(keymap[a][s], a, &slot) < 0 && keymap[a][s ^ 1] != keymap[a][s]);
    keymap_defaults();
    CHECK_EQ_U32(keymap_user(KEY_ESC, -1, &slot), ACT_MENU);
    CHECK_EQ_U32(slot, 1);
    CHECK(keymap_user(KEY_DEL, ACT_A, &slot) < 0);
    CHECK(keymap_user(KEY_7, -1, &slot) < 0);
    CHECK(keymap_bindable(KEY_7) && keymap_bindable(KEY_DEL) && keymap_bindable(KEY_ENTER));
    CHECK(!keymap_bindable(KEY_UP) && !keymap_bindable(KEY_LEFTUP) && !keymap_bindable(KEY_CLICK) &&
          !keymap_bindable(KEY_HOME) && !keymap_bindable(KEY_ESC) && !keymap_bindable(0) && !keymap_bindable(3));
    /* every named key round-trips uniquely and has no comma or space (config_format / script separator) */
    for (int k = 1; k <= NUM_KEYS; k++) {
        const char *nm = keymap_key_name(k);
        if (!nm) continue;
        CHECK(nm[0] && !strchr(nm, ',') && !strchr(nm, ' '));
        CHECK_EQ_U32(keymap_key_by_name(nm), (uint32_t) k);
    }
    CHECK(keymap_key_name(0) == NULL && keymap_key_name(NUM_KEYS + 1) == NULL);
    CHECK_EQ_U32(keymap_key_by_name(""), 0);
}

static void put_rgb(uint8_t *ban, int i, int r, int g, int b)
{
    unsigned c = (unsigned) (r >> 3) | (unsigned) (g >> 3) << 5 | (unsigned) (b >> 3) << 10;
    ban[0x220 + 2 * i] = (uint8_t) c;
    ban[0x221 + 2 * i] = (uint8_t) (c >> 8);
}

static void test_accent(void)
{
    static uint8_t ban[0x840];
    memset(ban, 0, sizeof ban);
    for (int i = 0; i < 16; i++) put_rgb(ban, i, 120, 120, 120);   /* greys: no accent */
    CHECK_EQ_U32(uk_accent_of(ban), 0);
    put_rgb(ban, 0, 255, 0, 0);                                    /* colour 0 is transparent: not taken */
    CHECK_EQ_U32(uk_accent_of(ban), 0);
    put_rgb(ban, 5, 200, 150, 150);                                /* pale pink */
    put_rgb(ban, 9, 0, 160, 0);                                    /* green: the most saturated */
    CHECK_EQ_U32(uk_accent_of(ban), UK_RGB(0, 20 * 255 / 31, 0));   /* (160 as 5 bits, back to 8: 164) */
    for (int i = 1; i < 16; i++) put_rgb(ban, i, 16, 16, 16);
    put_rgb(ban, 3, 40, 0, 80);                                    /* a dark purple: lightened until it reads */
    uint16_t a = uk_accent_of(ban);
    int r = (a >> 11) << 3, g = ((a >> 5) & 63) << 2, b = (a & 31) << 3;
    CHECK(((r * 77 + g * 150 + b * 29) >> 8) >= 80 && b > r && r > g);
    CHECK_EQ_U32(uk_ink_on(UK_RGB(250, 230, 0)), UK_TEXT);        /* yellow: black type */
    CHECK_EQ_U32(uk_ink_on(UK_RGB(0, 0, 200)), UK_INK);           /* blue: white type */
}

static void test_when(void)
{
    char t[32];
    const uint32_t now = 1795867200u;   /* Sat 2026-11-28 12:00 UTC */
    uk_when(now - 20, now, 0, t, sizeof t); CHECK(!strcmp(t, "JUST NOW"));
    uk_when(now - 300, now, 1, t, sizeof t); CHECK(!strcmp(t, "5 MIN"));
    uk_when(now - 7200, now, 0, t, sizeof t); CHECK(!strcmp(t, "2 HOURS AGO"));
    uk_when(now - 86400, now, 0, t, sizeof t); CHECK(!strcmp(t, "YESTERDAY"));
    uk_when(now - 2 * 86400, now, 1, t, sizeof t); CHECK(!strcmp(t, "THU"));
    uk_when(now - 30 * 86400, now, 0, t, sizeof t); CHECK(!strcmp(t, "OCT 29"));
    uk_when(1000, now, 0, t, sizeof t); CHECK(!t[0]);
    uk_when(now + 3600, now, 0, t, sizeof t); CHECK(!t[0]);
}

static void test_text(void)
{
    char out[64];
    /* one size, monospaced: every capital the same advance; small letters drawn (and measured) as capitals */
    CHECK_EQ_U32(uk_text_width("ABC", &uk_font), uk_text_width("abc", &uk_font));
    CHECK_EQ_U32(uk_text_width("WWWW", &uk_font_bold), uk_text_width("IIII", &uk_font_bold));
    CHECK(uk_text_width("ABCDEFGHIJKLMN", &uk_font) <= 96);   /* 14 letters fit a tile */
    uk_fit("A VERY LONG TITLE THAT DOES NOT FIT", &uk_font_bold, 96, out, sizeof out);
    CHECK(uk_text_width(out, &uk_font_bold) <= 96 && out[strlen(out) - 1] == UK_ELLIPSIS[0]);
    CHECK(!strcmp(uk_fit("SHORT", &uk_font, 96, out, sizeof out), "SHORT"));
    /* drawn capitals: "a" and "A" give the same pixels */
    uint16_t *scr = platform_screen();
    uk_fill(UK_BG);
    uk_text(10, 20, "a", &uk_font, UK_TEXT);
    static uint16_t one[SCREEN_W * 30];
    memcpy(one, scr, sizeof one);
    uk_fill(UK_BG);
    uk_text(10, 20, "A", &uk_font, UK_TEXT);
    CHECK(!memcmp(one, scr, sizeof one));
    /* the running name: still for a second, then 30 px a second, round again after its width + 24 */
    CHECK_EQ_U32(uk_scroll_after(900, 200), 0);
    CHECK_EQ_U32(uk_scroll_after(2000, 200), 30);
    CHECK_EQ_U32(uk_scroll_after(1000 + 200 * 1000 / 30 + 500, 200), 0);
}

static void fill_pic(uint16_t *p, uint16_t c) { for (int i = 0; i < DS_W * DS_H; i++) p[i] = c; }

static void test_thumbs(void)
{
    static uint16_t top[DS_W * DS_H], bottom[DS_W * DS_H], t[THUMB_W * THUMB_H];
    const uint16_t red = UK_RGB(248, 0, 0), blue = UK_RGB(0, 0, 248);
    fill_pic(top, red);
    fill_pic(bottom, blue);
    /* L1, the top shown: the whole picture is it; swapped: the bottom */
    view_state v = { LAYOUT_SINGLE, 0, 0 };
    thumb_make(&v, top, bottom, t);
    CHECK(t[0] == red && t[THUMB_W * THUMB_H - 1] == red);
    v.swap = 1;
    thumb_make(&v, top, bottom, t);
    CHECK(t[0] == blue && t[THUMB_W * THUMB_H / 2] == blue);
    /* side by side: two 48x36 in the middle band, the first at the left */
    v.layout = LAYOUT_SIDE; v.swap = 0;
    thumb_make(&v, top, bottom, t);
    CHECK(t[30 * THUMB_W + 10] == red && t[30 * THUMB_W + 80] == blue && t[5 * THUMB_W + 10] == 0);
    /* stacked: one over the other, centred */
    v.layout = LAYOUT_STACKED;
    thumb_make(&v, top, bottom, t);
    CHECK(t[10 * THUMB_W + 48] == red && t[60 * THUMB_W + 48] == blue && t[10 * THUMB_W + 5] == 0);
    /* the inset: the main screen whole, the other in the top right corner */
    v.layout = LAYOUT_INSET;
    thumb_make(&v, top, bottom, t);
    CHECK(t[60 * THUMB_W + 10] == red && t[5 * THUMB_W + 90] == blue);
    /* a real picture keeps its pixels' average (the area filter): a 2-pixel checker of black and white -> grey */
    for (int i = 0; i < DS_W * DS_H; i++) top[i] = ((i / DS_W + i) & 1) ? 0xFFFF : 0;
    v.layout = LAYOUT_SINGLE; v.swap = 0;
    thumb_make(&v, top, bottom, t);
    CHECK(((t[40 * THUMB_W + 40] >> 11) & 31) >= 13 && ((t[40 * THUMB_W + 40] >> 11) & 31) <= 18);

    /* the file: one for all slots, written beside the states, read back; a slot counts only with its state */
    const char *game = "somewhere/Pics Game.nds.tns";
    char tp[512], st[512];
    thumbs_path(game, tp, sizeof tp);
    CHECK(!strcmp(tp, DIR "/files/Pics Game.nds.thm.tns"));
    remove(tp);
    for (int s = 1; s <= STATE_SLOTS; s++) { saves_state_path(game, s, st, sizeof st); remove(st); }
    thumbs_open(game);
    const uint16_t *pic;
    uint32_t time, size;
    CHECK(!thumbs_slot(2, &pic, &time, &size));
    fake_state_value = 77;
    CHECK(saves_state_save(game, 2, NULL) == 0);
    fill_pic(top, red);
    thumb_make(&v, top, bottom, t);
    CHECK(thumbs_save(2, t, 1795860000u, 1) == 0);
    struct stat sb;
    CHECK(stat(tp, &sb) == 0 && sb.st_size == THUMB_FILE && THUMB_FILE == 69216);
    char part[600];
    snprintf(part, sizeof part, "%s.tmp", tp);
    CHECK(!exists(part));
    CHECK(thumbs_slot(2, &pic, &time, &size) && pic && pic[0] == red && time == 1795860000u && size == 4);
    CHECK(!thumbs_slot(3, &pic, &time, &size));
    thumbs_close();
    /* another session: from the file */
    thumbs_open(game);
    CHECK(thumbs_slot(2, &pic, &time, &size) && pic && pic[100] == red && time == 1795860000u);
    CHECK(thumbs_info(game, 2, &time, &size) && time == 1795860000u && size == 4);
    /* overwritten: slot 3 too, slot 2's picture kept */
    CHECK(saves_state_save(game, 3, NULL) == 0);
    fill_pic(top, blue);
    thumb_make(&v, top, bottom, t);
    CHECK(thumbs_save(3, t, 1795861000u, 1) == 0);
    CHECK(thumbs_slot(2, &pic, &time, &size) && pic && pic[0] == red);
    CHECK(thumbs_slot(3, &pic, &time, &size) && pic && pic[0] == blue && time == 1795861000u);
    /* a state replaced by another build (another size): no picture rather than a wrong one, the file's time */
    saves_state_path(game, 2, st, sizeof st);
    {
        FILE *f = fopen(st, "ab");
        fputs("more", f);
        fclose(f);
    }
    CHECK(thumbs_slot(2, &pic, &time, &size) && !pic && size == 8);
    CHECK(thumbs_info(game, 2, &time, &size) && time != 1795860000u);
    thumbs_close();
    /* review-ui U1: a game's states are all one size, so the size alone matches an old picture to a new state.
     * (a) the state written again, its picture's write failed (a folder in the way of its .part): after a restart
     * the old red picture must not show for the new state; (b) a state of the same size copied in: no picture */
    thumbs_open(game);
    fake_state_value = 11;
    CHECK(saves_state_save(game, 4, NULL) == 0);
    fill_pic(top, red);
    thumb_make(&v, top, bottom, t);
    CHECK(thumbs_save(4, t, 1795863000u, 1) == 0);
    CHECK(thumbs_slot(4, &pic, &time, &size) && pic && pic[0] == red);
    fake_state_value = 22;
    CHECK(saves_state_save(game, 4, NULL) == 0);
    char thm_part[600];
    snprintf(thm_part, sizeof thm_part, "%s.part", tp);
    CHECK(mkdir(thm_part, 0777) == 0);
    char blocker[700];
    snprintf(blocker, sizeof blocker, "%s/x", thm_part);
    FILE *bf = fopen(blocker, "w");
    if (bf) fclose(bf);
    fill_pic(top, blue);
    thumb_make(&v, top, bottom, t);
    CHECK(thumbs_save(4, t, 1795864000u, 1) != 0);
    remove(blocker);
    rmdir(thm_part);
    thumbs_close();
    thumbs_open(game);
    CHECK(thumbs_slot(4, &pic, &time, &size) && (!pic || pic[0] != red));
    CHECK(thumbs_info(game, 4, &time, &size) && time != 1795863000u);
    /* (b) */
    fake_state_value = 33;
    CHECK(saves_state_save(game, 5, NULL) == 0);
    fill_pic(top, red);
    thumb_make(&v, top, bottom, t);
    CHECK(thumbs_save(5, t, 1795865000u, 1) == 0);
    {
        char st5[512];
        saves_state_path(game, 5, st5, sizeof st5);
        FILE *f5 = fopen(st5, "wb");
        uint32_t other = 44;
        fwrite(&other, 4, 1, f5);
        fclose(f5);
    }
    CHECK(thumbs_slot(5, &pic, &time, &size) && !pic && size == 4);
    thumbs_close();

    /* review-ui U3: a picture file that is there but cannot be read at the open (here: no read permission) must not
     * be written over from an empty table at the next save (the other slots' pictures would go); once it reads
     * again, the pictures kept in memory are merged into it */
    if (geteuid() != 0) {
        const char *g3 = "somewhere/U3 Game.nds.tns";
        char t3[512];
        thumbs_path(g3, t3, sizeof t3);
        remove(t3);
        for (int sl = 1; sl <= STATE_SLOTS; sl++) { saves_state_path(g3, sl, st, sizeof st); remove(st); }
        thumbs_open(g3);
        fill_pic(top, red);
        thumb_make(&v, top, bottom, t);
        for (int sl = 1; sl <= 2; sl++) { fake_state_value = 100 + sl; CHECK(saves_state_save(g3, sl, NULL) == 0); CHECK(thumbs_save(sl, t, 1795866000u, 1) == 0); }
        thumbs_close();
        CHECK(chmod(t3, 0) == 0);
        thumbs_open(g3);
        fake_state_value = 103;
        CHECK(saves_state_save(g3, 3, NULL) == 0);
        thumbs_save(3, t, 1795866100u, 1);
        CHECK(chmod(t3, 0644) == 0);
        thumbs_close();
        thumbs_open(g3);
        CHECK(thumbs_slot(1, &pic, &time, &size) && pic && pic[0] == red);   /* not lost */
        CHECK(thumbs_slot(2, &pic, &time, &size) && pic);
        thumbs_close();
        /* merged: the file unreadable at the open, readable again by the next save */
        CHECK(chmod(t3, 0) == 0);
        thumbs_open(g3);
        CHECK(chmod(t3, 0644) == 0);
        fake_state_value = 104;
        CHECK(saves_state_save(g3, 4, NULL) == 0);
        fill_pic(top, blue);
        thumb_make(&v, top, bottom, t);
        CHECK(thumbs_save(4, t, 1795866200u, 1) == 0);
        thumbs_close();
        thumbs_open(g3);
        CHECK(thumbs_slot(1, &pic, &time, &size) && pic && pic[0] == red);
        CHECK(thumbs_slot(2, &pic, &time, &size) && pic && pic[0] == red);
        CHECK(thumbs_slot(4, &pic, &time, &size) && pic && pic[0] == blue);
        thumbs_close();
    }

    /* a broken file: empty pictures, not a crash; the next save writes a whole one */
    FILE *f = fopen(tp, "wb");
    fputs("NDS4THM1 short", f);
    fclose(f);
    thumbs_open(game);
    CHECK(thumbs_slot(3, &pic, &time, &size) && !pic);
    CHECK(thumbs_save(3, t, 1795862000u, 1) == 0);
    CHECK(stat(tp, &sb) == 0 && sb.st_size == THUMB_FILE);
    thumbs_close();
}

/* ---------------------------------------------------------------- the logger (fe/prof1) ---- */
static uint32_t pl_now, pl_reads;
static uint32_t pl_clock(void) { pl_reads++; return pl_now; }
static char *slurp(const char *path, long *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) { *len = -1; return NULL; }
    fseek(f, 0, SEEK_END);
    *len = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t) *len + 1);
    if (b && fread(b, 1, (size_t) *len, f) != (size_t) *len) *len = -1;
    if (b) b[*len > 0 ? *len : 0] = 0;
    fclose(f);
    return b;
}
static int count_of(const char *s, const char *what)
{
    int n = 0;
    for (const char *p = s; p && (p = strstr(p, what)); p++) n++;
    return n;
}
/* one run of `frames` frames, each closing its interval (2000 ms of the fake clock a frame); a menu at frame `menu_at` */
static void pl_run(const char *title, int frames, int menu_at)
{
    nds_options_t o = { FE_API_VERSION, 0, 255, 4096 };
    nds_frame_t f;
    memset(&f, 0, sizeof f);
    proflog_reset();
    pl_now = 5;
    proflog_platform(pl_clock, 1000, 396, "fake machine");
    proflog_buckets(1);   /* logger-off: these runs measure the buckets (the settings' proflog=1) */
    proflog_game_open("dir/game.nds", title, &o, 0);
    for (int i = 0; i < frames; i++) {
        pl_now += 1500;
        int pb = prof_switch(PB_PRESENT);
        pl_now += 300;
        prof_switch(PB_PACE);
        pl_now += 200;
        proflog_input_frame((uint32_t) i);
        if (i == menu_at) {
            int m = proflog_menu_open();
            pl_now += 7000;
            proflog_menu_close(m);
        }
        prof_switch(pb);
        f.frame_no = (uint32_t) i;
        fake_geom_skipped += 2;   /* geom2: two 3D frames left unbuilt and one replay an interval */
        fake_geom_replays += 1;
        proflog_frame(&f, i & 1, 2, 0, 1, 0);
    }
    proflog_game_close((uint32_t) frames);
}

static void test_proflog(void)
{
    char path[600];
    snprintf(path, sizeof path, "%s/%s", fake_files_dir, PROFLOG_FILE);
    remove(path);
    /* off: nothing measured, nothing written */
    proflog_reset();
    proflog_platform(NULL, 0, 0, "off");
    proflog_game_open("dir/game.nds", "Game", &(nds_options_t) { FE_API_VERSION, 0, 255, 4096 }, 0);
    proflog_state(0, 3, -2, 0, 0, &(state_timing) { .io = 1000 });
    CHECK_EQ_U32(proflog_lines(), 0);
    proflog_game_close(0);
    CHECK(!exists(path));

    /* a game's frames alone never write the file: only the menu, the close and the quit */
    proflog_reset();
    pl_now = 5;
    proflog_platform(pl_clock, 1000, 396, "fake machine");
    CHECK(!prof_detail);
    CHECK_EQ_U32(proflog_lines(), 4);   /* the run line, the clock, the machine, the heap at the start (fe/polish1) */
    CHECK(strncmp(proflog_line(3), "H heap at the program's start: ", 31) == 0);
    nds_options_t o = { FE_API_VERSION, 0, 255, 4096 };
    proflog_game_open("dir/game.nds", "Game", &o, 0);
    unsigned at = proflog_lines();
    proflog_input_frame(100);
    proflog_state(0, 3, -2, 0, 0, &(state_timing) { .io = 13500 });
    proflog_state(1, 5, 0, 0, 1, &(state_timing) {
        .io = 2000, .extra = 125, .deferred = 500,
        .ticks = { [STATE_WAIT] = 250, [STATE_PAYLOAD] = 1900, [STATE_COMMIT] = 100, [STATE_THUMB] = 125 },
        .ran = (1u << STATE_PAYLOAD) | (1u << STATE_COMMIT) | (1u << STATE_THUMB),
    });
    proflog_state(0, 5, 0, 0, 0, &(state_timing) { .io = 500 });
    CHECK(!strcmp(proflog_line(at), "D state load slot 3 result -2 io_ms 13500 extra_ms 0 frame 100 context input wait_ms 0 medium calc reason 0 defer_ms 0 claim_ms -1 stage_ms -1 payload_ms -1 commit_ms -1 thumb_ms -1"));
    CHECK(!strcmp(proflog_line(at + 1), "D state save slot 5 result 0 io_ms 2000 extra_ms 125 frame 100 context input wait_ms 250 medium usb reason 0 defer_ms 500 claim_ms -1 stage_ms -1 payload_ms 1900 commit_ms 100 thumb_ms 125"));
    nds_frame_t f;
    memset(&f, 0, sizeof f);
    f.frame_no = 100;
    pl_now += 10;
    proflog_frame(&f, 1, 1, 0, 0, 0);
    CHECK_EQ_U32(proflog_lines(), at + 4);   /* a successful load closes the interval before the rewind */
    CHECK(strstr(proflog_line(at + 3), "    100    1 ") != NULL);
    for (int i = 0; i < 30; i++) { pl_now += 2000; f.frame_no = (uint32_t) i; proflog_frame(&f, 1, 1, 0, 0, 0); }
    CHECK(!exists(path));
    CHECK_EQ_U32(proflog_flush("test"), 1);
    CHECK(exists(path));
    CHECK_EQ_U32(proflog_flush("test"), 0);   /* nothing new */

    /* The speed test always measures the detailed clocks, including with the default
     * cheaper game logger. Interrupting it or completing it restores game mode.
     * logger-off: with the buckets off at the open (the default) the test turns them on and off again. */
    CHECK(prof_clock == NULL && !proflog_buckets_on());
    proflog_speedtest_start(NDS_SHOW_TOP);
    CHECK(prof_detail);
    CHECK(prof_clock != NULL);
    proflog_input_frame(30);
    int old = proflog_menu_open();
    CHECK(!prof_detail);
    CHECK(prof_clock == NULL);
    proflog_speedtest_start(NDS_SHOW_TOP);
    proflog_menu_close(old);
    f.frame_no = 30;
    proflog_frame(&f, 1, 1, 0, 0, 0);
    CHECK(prof_detail);
    for (int i = 0; i < 3 * PROFLOG_ST_FRAMES; ++i) {
        pl_now += 10;
        ++f.frame_no;
        proflog_frame(&f, 1, 1, 0, 0, 0);
    }
    CHECK(!prof_detail);
    CHECK(prof_clock == NULL);   /* logger-off: off again after the test */
    CHECK(proflog_speedtest_result() != NULL);
    {   /* the test's T lines carry its buckets: way 1's cpu column is its whole time (10 ms a frame here) */
        int seen = 0;
        for (unsigned k = 0; k < proflog_lines(); k++) {
            const char *l = proflog_line(k);
            if (l && !strncmp(l, "T way 1: 600 frames, 6000 ms, 10.00 ms per game frame, largest cpu |   10.00", 64)) seen = 1;
        }
        CHECK(seen);
    }
    {   /* tools/calib/drift.py: each way's start and end say what the core ran then, and way 1 its switch ends by
         * bucket (16 numbers, adding up to an even count: two ends a sample) */
        int starts = 0, ends = 0, after_way1 = 0;
        for (unsigned k = 0; k + 1 < proflog_lines(); k++) {
            const char *l = proflog_line(k), *next = proflog_line(k + 1);
            if (!l || !next) continue;
            int settings = !strncmp(next, "T settings: cpu exact, 3d FAST, sound not mixed, clock ", 55);
            if (!strncmp(l, "T speed test way ", 17)) starts += settings;
            if (!strncmp(l, "T switch ends:", 14)) {
                ends += settings;
                unsigned v[17], sum = 0;
                int got = sscanf(l + 14, "%u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u", &v[0], &v[1], &v[2],
                                 &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9], &v[10], &v[11], &v[12], &v[13],
                                 &v[14], &v[15], &v[16]);
                CHECK_EQ_U32((uint32_t) got, PB_COUNT);
                for (int i = 0; i < got; i++) sum += v[i];
                CHECK(sum % 2 == 0);
            }
            if (!strncmp(l, "T way 1: ", 9)) after_way1 = !strncmp(next, "T switch ends:", 14);
        }
        CHECK_EQ_U32((uint32_t) starts, 3);
        CHECK_EQ_U32((uint32_t) ends, 3);
        CHECK(after_way1);
    }

    /* the ring: 500 one-frame intervals and a menu; the oldest dropped, the header written again in front */
    pl_run("Ring", 500, 250);
    long len;
    char *s = slurp(path, &len);
    CHECK(s != NULL && len > 0 && len <= (long) PROFLOG_CAP);
    CHECK(s && strstr(s, "older lines of this run dropped from the ring") != NULL);
    CHECK(s && strstr(s, "H game ---- \"?\" (Ring)") != NULL);
    CHECK(s && strstr(s, "S total: 500 game frames") != NULL);
    /* geom3: 2000 ms a game frame is 0.5 frames a second, 0.8% of 59.83 (was 0.0%: ten times too small) */
    CHECK(s && strstr(s, "2000.0 ms per game frame, speed 0.8%") != NULL);
    CHECK(s && strstr(s, "M menu 7000 ms after frame 250") != NULL);
    /* the last interval line: frame 499, 2000 ms, the buckets add up: cpu 1500 + pres 300 + pace 200 a frame */
    const char *last = NULL;
    for (unsigned k = proflog_lines(); k-- > 0;) {
        const char *l = proflog_line(k);
        if (l && l[0] == 'I') { last = l; break; }
    }
    CHECK(last != NULL);
    if (last) {
        unsigned wall, f0, frms;
        CHECK(sscanf(last, "I %u %u %u", &wall, &f0, &frms) == 3);
        CHECK_EQ_U32(wall, 2000);
        CHECK_EQ_U32(f0, 499);
        CHECK_EQ_U32(frms, 1);
        { unsigned x[4], sp0, sp1;   /* geom3: the speed column: 0.8 (%) */
          CHECK(sscanf(last, "I %u %u %u %u %u %u %u %u.%u", &wall, &f0, &frms, &x[0], &x[1], &x[2], &x[3], &sp0, &sp1) == 9);
          CHECK(sp0 == 0 && sp1 == 8); }
        /* fe/polish1 item 6: the speed column is the speed in % (1 frame in 2 s = 0.84%; it read 0.0, ten times low) */
        {
            unsigned a, b2, c, d2;
            float spd = -1;
            CHECK(sscanf(last, "I %u %u %u %u %u %u %u %f", &wall, &f0, &frms, &a, &b2, &c, &d2, &spd) == 8);
            CHECK(spd > 0.75f && spd < 0.95f);
        }
        CHECK(s && strstr(s, "game frame, speed 0.8%") != NULL);
        const char *b = strchr(last, '|');
        double v[PB_COUNT], sum = 0;
        int got = 0;
        for (int i = 0; b && i < PB_COUNT; i++) {
            int k = 0;
            if (sscanf(b + (i ? 0 : 1), " %lf%n", &v[i], &k) == 1) { got++; sum += v[i]; b += (i ? 0 : 1) + k; }
        }
        CHECK_EQ_U32(got, PB_COUNT);
        CHECK(sum > 1999.9 && sum < 2000.1);
        CHECK(v[PB_CPU] > 1499.9 && v[PB_CPU] < 1500.1);
        CHECK(v[PB_PRESENT] > 299.9 && v[PB_PRESENT] < 300.1);
        CHECK(v[PB_PACE] > 199.9 && v[PB_PACE] < 200.1);
        /* geom2: the counters, the last two the geometry skip's: 2 3D frames unbuilt, 1 replay in the interval */
        const char *c = b ? strchr(b, '|') : NULL;
        unsigned cn[11];
        CHECK(c && sscanf(c + 1, "%u %u %u %u %u %u %u %u %u %u %u", &cn[0], &cn[1], &cn[2], &cn[3], &cn[4], &cn[5], &cn[6],
                          &cn[7], &cn[8], &cn[9], &cn[10]) == 11);
        CHECK(c && cn[9] == 2 && cn[10] == 1);
    }
    CHECK(s && strstr(s, "H geometry skip: off (not in this core)") != NULL);   /* (proflog_geomskip never called) */
    CHECK(proflog_line(0) == NULL);   /* dropped from the ring */
    free(s);

    /* the cap: runs of ~100 KB each; the file stays under 256 KB, the oldest runs go first, whole */
    remove(path);
    char t[16];
    for (int r = 0; r < 6; r++) {
        snprintf(t, sizeof t, "Cap%d", r);
        pl_run(t, 380, -1);
        s = slurp(path, &len);
        CHECK(s != NULL && len > 0 && len <= (long) PROFLOG_CAP);
        CHECK(s && !strncmp(s, "==== nds4nspire run", 19));   /* a run's start, never a cut line */
        CHECK(s && strstr(s, t) != NULL);                     /* this run is in */
        free(s);
    }
    s = slurp(path, &len);
    CHECK(s && strstr(s, "(Cap0)") == NULL);   /* the oldest dropped */
    CHECK(s && strstr(s, "(Cap4)") != NULL);   /* the one before is kept */
    CHECK(s && count_of(s, "==== nds4nspire run") >= 2);
    free(s);
    proflog_reset();
}

/* ---------------------------------------------------------------- ON-CHIP MEMORY (srammode.c) ---- */
/* the marker file in the files folder */
static int sram_marker_there(void)
{
    char p[600];
    snprintf(p, sizeof p, "%s/%s", fake_files_dir, SRAM_MARKER_FILE);
    struct stat st;
    return stat(p, &st) == 0;
}
static void sram_marker_make(void)
{
    char p[600];
    snprintf(p, sizeof p, "%s/%s", fake_files_dir, SRAM_MARKER_FILE);
    FILE *f = fopen(p, "w");
    if (f) { fputs("left by a run that did not end\nstarted at clock 1 s\n", f); fclose(f); }
}
static int sram_busy(void) { return 0; }
static void sram_start_run(int esc)
{
    config_defaults();
    config_load();
    fake_sram_on = 0; fake_sram_starts = 0;
    sram_mode_boot(esc);
}
static void test_sram(void)
{
    char a[64];
    const char *t, *text;
    snprintf(fake_program, sizeof fake_program, DIR "/sram_program.tns");
    remove(fake_program);
    FILE *f = fopen(fake_program, "wb");
    if (f) { fputs("program", f); fclose(f); }
    fake_sram_boot_ret = fake_sram_refuse = fake_sram_changed = fake_sram_aborts = 0;
    {
        char p[600];
        snprintf(p, sizeof p, "%s/%s", fake_files_dir, SRAM_MARKER_FILE);
        remove(p);
    }
    /* fe/trim (2026-12-13: no tile): the default On 2 (the setting's 3, the core's level 2); a program
     * without a settings block maps at the start (gpSP's order: the marker written before), no notice, nothing written;
     * the log's header line; a clean quit removes the marker */
    config_defaults();
    CHECK_EQ_U32(cfg.sram, 3);
    sram_start_run(0);
    CHECK(cfg.sram == 3 && nds_sram == 2 && fake_sram_starts == 1 && fake_sram_on && sram_marker_there());
    CHECK(sram_mode_boot_notice(&text) == NULL);
    CHECK(!selfstore_read(fake_program));   /* (nothing to write: the default) */
    CHECK(strstr(sram_mode_log_line(), "setting On 2, 35 pages moved (hot stretch 16, arena 19)") != NULL);
    sram_mode_about_line(a, sizeof a);
    CHECK(!strcmp(a, "ON 2, 35 PAGES"));
    fake_sram_l2_refuse = 1;   /* level 2 refused by the mover (level 1 used): said */
    sram_mode_about_line(a, sizeof a);
    CHECK(!strcmp(a, "ON (ON 2 REFUSED), 35 PAGES"));
    fake_sram_l2_refuse = 0;
    /* EXP-0116: a build with level 3's pages: the same setting asks for them at the next open; refused: level 2, said */
    fake_sram_l3 = 1;
    sram_mode_before_open();
    CHECK(cfg.sram == 3 && nds_sram == 5);
    sram_mode_about_line(a, sizeof a);
    CHECK(!strcmp(a, "ON 3, 48 PAGES"));
    fake_sram_l3_refuse = 1;
    sram_mode_about_line(a, sizeof a);
    CHECK(!strcmp(a, "ON 2 (3 REFUSED), 35 PAGES"));
    fake_sram_l3 = fake_sram_l3_refuse = 0;
    sram_mode_before_open();
    CHECK(nds_sram == 2);
    sram_mode_after("open");
    sram_mode_after("close");
    CHECK(cfg.sram == 3);
    sram_mode_quit();
    CHECK(!fake_sram_on && !sram_marker_there());
    /* the settings' values as the core's switch at an open (Off 0, On 1, Test 3, On 2 2, Test 2 4) and their names */
    static const int core_of[5] = { 0, 1, 3, 2, 4 };
    static const char *const names[5] = { "Off", "On", "Test", "On 2", "Test 2" };
    for (int v = 0; v < 5; v++) {
        cfg.sram = v;
        sram_mode_before_open();
        CHECK(nds_sram == core_of[v] && !strcmp(sram_mode_value(), names[v]));
    }
    /* fe/trim check (a): an older build's block with its tile Off (sram=0) or On (level 1, sram=1): On 2 at the start,
     * written at once, mapped at level 2, no notice; other settings as they were */
    for (int v = 0; v <= 1; v++) {
        config_defaults();
        cfg.sram = v;
        cfg.volume = 9;
        CHECK(config_save() && prog_says(v ? "sram=1" : "sram=0"));
        sram_start_run(0);
        CHECK(cfg.sram == 3 && nds_sram == 2 && fake_sram_starts == 1 && fake_sram_on && sram_marker_there());
        CHECK(prog_says("sram=3") && prog_says("volume=9") && cfg.volume == 9);
        CHECK(sram_mode_boot_notice(&text) == NULL);
        sram_mode_quit();
        CHECK(!sram_marker_there());
    }
    /* the marker found at a start (the last run with it on did not end): off for that start, saved, told once, the
     * marker removed (fe/trim check (b): as before) */
    sram_marker_make();
    sram_start_run(0);
    CHECK(cfg.sram == 0 && nds_sram == 0 && fake_sram_starts == 0 && !sram_marker_there());
    CHECK(prog_says("sram=0") && prog_says("sram_seen=NOT ENDED"));
    t = sram_mode_boot_notice(&text);
    CHECK(t && !strcmp(t, "On-chip memory was switched off") && text && strstr(text, "did not end") &&
          strstr(text, "Off for this start only"));
    CHECK(sram_mode_boot_notice(&text) == NULL);   /* once */
    sram_mode_before_open();
    CHECK(nds_sram == 0);   /* (nor at the open) */
    sram_mode_about_line(a, sizeof a);
    CHECK(!strcmp(a, "OFF: A START DID NOT END"));
    /* fe/trim: the start after: On 2 again (no tile), the old reason gone, written, no notice */
    sram_start_run(0);
    CHECK(cfg.sram == 3 && nds_sram == 2 && !cfg.sram_seen[0] && fake_sram_on && sram_marker_there());
    CHECK(prog_says("sram=3") && !prog_says("sram_seen=NOT ENDED") && sram_mode_boot_notice(&text) == NULL);
    /* the abort path: the mappings off, no file call, the marker left for the next start, which is off */
    sram_mode_abort();
    CHECK(!fake_sram_on && fake_sram_aborts == 1 && sram_marker_there());
    sram_start_run(0);   /* -> found */
    CHECK(cfg.sram == 0 && !sram_marker_there() && sram_mode_boot_notice(&text) != NULL && prog_says("sram=0"));
    /* a failed marker write: nothing mapped (the mover refuses), the setting stays on, ABOUT says not mapped */
    char saved_dir[512];
    snprintf(saved_dir, sizeof saved_dir, "%s", fake_files_dir);
    snprintf(fake_files_dir, sizeof fake_files_dir, DIR "/no_such_folder");
    sram_start_run(0);
    CHECK(fake_sram_starts == 1 && !fake_sram_on && cfg.sram == 3);
    sram_mode_about_line(a, sizeof a);
    CHECK(!strcmp(a, "ON, NOT MAPPED"));
    snprintf(fake_files_dir, sizeof fake_files_dir, "%s", saved_dir);
    /* USB busy when a later map wants the marker (the core's open maps when the start did not): skipped, nothing
     * written, nothing mapped; quiet again: written, mapped */
    int (*quiet_was)(void) = sram_mode_quiet_try;
    sram_mode_quiet_try = sram_busy;
    CHECK(sram_start() != 0 && !fake_sram_on && !sram_marker_there());
    sram_mode_quiet_try = quiet_was;
    CHECK(sram_start() == 0 && fake_sram_on && sram_marker_there());
    sram_mode_quit();
    CHECK(!sram_marker_there());
    /* a page found changed after a close: off for the rest of the run, the setting off and saved, the marker kept */
    fake_settings_writes = 0;
    sram_start_run(0);
    CHECK(fake_sram_on && sram_marker_there() && cfg.sram == 3);
    fake_sram_changed = 1;
    sram_mode_after("close");
    CHECK(cfg.sram == 0 && nds_sram == 0 && prog_says("sram=0") && prog_says("sram_seen=CHANGED") && fake_settings_writes >= 1);
    sram_mode_quit();
    CHECK(sram_marker_there());   /* (the mover keeps it once a page was changed) */
    sram_mode_about_line(a, sizeof a);
    CHECK(!strcmp(a, "OFF: CHANGED IN A RUN"));
    fake_sram_changed = 0;
    sram_start_run(0);   /* the setting is already off: off for this start, the marker removed, no notice, the reason kept */
    CHECK(!sram_marker_there() && cfg.sram == 0 && nds_sram == 0 && !fake_sram_on);
    CHECK(sram_mode_boot_notice(&text) == NULL);
    CHECK(!strcmp(cfg.sram_seen, "CHANGED"));
    sram_start_run(0);   /* fe/trim: and the start after: On 2 again */
    CHECK(cfg.sram == 3 && fake_sram_on && !cfg.sram_seen[0] && sram_mode_boot_notice(&text) == NULL);
    sram_mode_quit();
    /* a mapping a run left (sram_boot bits: 1 ours undone; 2 gpSP's undone; 4 left on): ours: off, told, the reason
     * kept; the notice says what happened (review-sram1 S2-6) */
    fake_sram_boot_ret = 1;
    sram_start_run(0);
    t = sram_mode_boot_notice(&text);
    CHECK(cfg.sram == 0 && t && text && strstr(text, "put back") && !strcmp(cfg.sram_seen, "UNDONE") && fake_sram_starts == 0);
    CHECK(!strcmp(t, "On-chip memory was switched off") && strstr(text, "Off for this start only"));
    CHECK(!strstr(text, "Turn it on"));   /* (fe/trim: there is no tile to turn it on with) */
    fake_sram_boot_ret = 0;
    sram_start_run(0);   /* the start after (nothing left): On 2 again */
    CHECK(cfg.sram == 3 && fake_sram_on && !cfg.sram_seen[0]);
    sram_mode_quit();
    fake_sram_boot_ret = 4;
    sram_start_run(0);
    t = sram_mode_boot_notice(&text);
    CHECK(cfg.sram == 0 && t && text && strstr(text, "Reset the calculator") && !strcmp(cfg.sram_seen, "LEFT"));
    sram_mode_about_line(a, sizeof a);
    CHECK(!strcmp(a, "OFF: RESET FIRST"));
    /* ... still left at the next start (not reset): off again; the block's 0 says Off already, told so */
    sram_start_run(0);
    t = sram_mode_boot_notice(&text);
    CHECK(cfg.sram == 0 && fake_sram_starts == 0 && t && !strcmp(t, "On-chip memory (already Off)") && text &&
          strstr(text, "Reset the calculator") && !strcmp(cfg.sram_seen, "LEFT"));
    /* ... with the setting already Off and ours undone: told so, nothing to switch off */
    fake_sram_boot_ret = 1;
    cfg.sram = 0; cfg.sram_seen[0] = 0;
    CHECK(config_save());
    sram_start_run(0);
    t = sram_mode_boot_notice(&text);
    CHECK(cfg.sram == 0 && t && !strcmp(t, "On-chip memory (already Off)") && text && strstr(text, "put back") &&
          !strstr(text, "Turn it on") && !strcmp(cfg.sram_seen, "UNDONE"));
    /* gpSP's mapping undone: said as gpSP's; our setting stays (On 2: the start maps) */
    fake_sram_boot_ret = 2;
    sram_start_run(0);
    t = sram_mode_boot_notice(&text);
    CHECK(t && strstr(t, "gpSP's") && text && strstr(text, "gpSP's last run did not end") && cfg.sram == 3 &&
          !cfg.sram_seen[0] && fake_sram_starts == 1 && fake_sram_on);
    sram_mode_quit();
    CHECK(!sram_marker_there());
    /* the marker of a run of ours that did not end (the calculator was reset), the block's setting already Off: told so */
    cfg.sram = 0; cfg.sram_seen[0] = 0;
    CHECK(config_save());
    fake_sram_boot_ret = 0;
    sram_marker_make();
    sram_start_run(0);
    t = sram_mode_boot_notice(&text);
    CHECK(!sram_marker_there() && t && !strcmp(t, "On-chip memory (already Off)") && text &&
          !strcmp(text, "The last start with it did not end.") && !strcmp(cfg.sram_seen, "NOT ENDED") && cfg.sram == 0);
    /* ESC held at the start: off for that start, as the fast CPU; fe/trim: held again at the next start: off again (a
     * start finds it on); not held: On 2 */
    sram_start_run(0);
    CHECK(cfg.sram == 3 && fake_sram_on);
    sram_mode_quit();
    sram_start_run(1);
    t = sram_mode_boot_notice(&text);
    CHECK(cfg.sram == 0 && fake_sram_starts == 0 && t && strstr(t, "ESC was held") && text && strstr(text, "Off for this start only"));
    CHECK(prog_says("sram=0"));
    sram_start_run(1);
    CHECK(cfg.sram == 0 && fake_sram_starts == 0);
    sram_start_run(0);
    CHECK(cfg.sram == 3 && fake_sram_on && sram_mode_boot_notice(&text) == NULL);
    sram_mode_quit();
    /* the hidden test values (no tile sets them; a settings block can, for the speed test's TLB-only measurement):
     * kept at a start. TEST: the start maps (tables only), 0 pages moved */
    cfg.sram = 2;
    CHECK(config_save());
    sram_start_run(0);
    CHECK(cfg.sram == 2 && fake_sram_on && nds_sram == 3 && strstr(sram_mode_log_line(), "setting Test, 0 pages moved") != NULL);
    sram_mode_about_line(a, sizeof a);
    CHECK(!strcmp(a, "TEST, TABLES ONLY"));
    sram_mode_quit();
    CHECK(!sram_marker_there());
    /* Test 2 kept through the settings; its ABOUT line */
    cfg.sram = 4;
    CHECK(config_save() && prog_says("sram=4"));
    sram_start_run(0);
    CHECK(cfg.sram == 4 && fake_sram_on && nds_sram == 4);
    sram_mode_about_line(a, sizeof a);
    CHECK(!strcmp(a, "TEST 2, TABLES ONLY"));
    sram_mode_quit();
    /* On 2 kept through the settings */
    cfg.sram = 3;
    CHECK(config_save() && prog_says("sram=3"));
    sram_start_run(0);
    CHECK(cfg.sram == 3 && fake_sram_on && nds_sram == 2 && sram_mode_boot_notice(&text) == NULL);
    sram_mode_quit();
    config_defaults();
    nds_sram = 0;
    fake_program[0] = 0;
}

/* ---------------------------------------------------------------- CPU SPEED (clockmode.c, gpSP's nspire_clock.c) ----
 * gpSP's switch and marker protocol on gpSP's fake (nspire_clock_glue.c, NSPIRE_CLOCK_FAKE_HW): the register a
 * variable, the switch faked as gpSP's own test fakes it, plus a refusal, a step stuck on the way up, the OS at 288 */
#define CLOCK_X(m) (((m) >> 24) & 0x3F)
static char clock_marker[600];
static int clock_marker_there(void)
{
    snprintf(clock_marker, sizeof clock_marker, "%s/%s", fake_files_dir, CLOCK_MARKER_FILE);
    struct stat st;
    return stat(clock_marker, &st) == 0;
}
/* the marker's text ("" when there is none) */
static const char *clock_marker_text(void)
{
    static char t[1200];
    t[0] = 0;
    if (!clock_marker_there()) return t;
    FILE *f = fopen(clock_marker, "r");
    size_t n = f ? fread(t, 1, sizeof t - 1, f) : 0;
    t[n] = 0;
    if (f) fclose(f);
    return t;
}
/* a program run's start after a power-on (a freeze, a reset or a clean quit before): nspire_clock.c's memory as new,
 * the settings from the file, then app_main's order (clock_mode_boot after the other two) */
static void clock_start(int esc)
{
    nspire_clock_fake_power_on();
    config_defaults();
    config_load();
    clock_mode_boot(esc);
}
static int clock_busy(void) { return 0; }
static int clock_band_fits(void)
{
    char h[96];
    clock_mode_help_line(h, sizeof h);
    return uk_text_width(h, &uk_font) <= SCREEN_W - 2 * UK_MARGIN;
}
/* a game's start as app.c makes it: the setting's speed applied at once (no check) */
static void clock_open(const char *path) { clock_mode_game(path); }
static void test_clock(void)
{
    char h[96], a[64];
    const char *t, *text;
    nspire_clock_state st;
    unsigned sw;
    snprintf(fake_program, sizeof fake_program, DIR "/clock_program.tns");
    remove(fake_program);
    FILE *f = fopen(fake_program, "wb");
    if (f) { fputs("program", f); fclose(f); }
    if (clock_marker_there()) remove(clock_marker);
    memset(&nspire_clock_fake, 0, sizeof nspire_clock_fake);
    nspire_clock_fake.os_multiplier = 33;
    clock_mode_writes_abort = 0;
    /* default normal: no switch, no marker, nothing said; the HUD says nothing at 396 */
    clock_start(0);
    CHECK(cfg.cpu_speed == 0 && !strcmp(clock_mode_value(), "Normal") && !clock_marker_there());
    CHECK(clock_mode_boot_notice(&text) == NULL);
    clock_open("/documents/nds/A.nds.tns");
    nspire_clock_get(&st);
    CHECK(!st.raised && nspire_clock_fake.switches == 0 && !clock_marker_there() && clock_mode_hud() == NULL);
    CHECK(CLOCK_X(nspire_clock_fake_control) == 33);
    clock_mode_help_line(h, sizeof h);
    CHECK(!strcmp(h, "NORMAL. TOO FAST FREEZES IT; IT THEN RESETS.") && clock_band_fits());
    clock_mode_about_line(a, sizeof a);
    CHECK(!strcmp(a, "NORMAL"));
    clock_mode_normal();
    clock_mode_quit();
    CHECK(nspire_clock_fake.switches == 0 && !clock_marker_there());
    /* the tile: Normal -> 408 -> 420 -> 432 -> Normal (review 2, 8: no 444; 456 never: "only sometimes" here) */
    CHECK(!strcmp(clock_mode_switch(), "408 MHZ IN GAMES. FREEZE: NORMAL NEXT START.") && cfg.cpu_speed == 1 &&
          !strcmp(clock_mode_value(), "408 MHz"));
    clock_mode_help_line(h, sizeof h);
    CHECK(!strcmp(h, "408 MHZ IN GAMES. FREEZE: NORMAL NEXT START.") && clock_band_fits());
    CHECK(strstr(clock_mode_switch(), "420 MHZ") && !strcmp(clock_mode_value(), "420 MHz") && clock_band_fits());
    CHECK(strstr(clock_mode_switch(), "432 MHZ") && !strcmp(clock_mode_value(), "432 MHz") && clock_band_fits());
    CHECK(!strcmp(clock_mode_switch(), "NORMAL: THE CALCULATOR'S OWN SPEED.") && cfg.cpu_speed == 0);
    CHECK(uk_text_width("432 MHZ IN GAMES. FREEZE: NORMAL NEXT START.", &uk_font) <= SCREEN_W - 2 * UK_MARGIN);
    config_parse("cpu_speed=4\n");
    CHECK(cfg.cpu_speed == 0);   /* (444 not taken from a file either) */
    /* 432 chosen: the game's start raises at once (no check): the marker (gpSP's two lines) written and closed before
     * the raise; raised, measured by gpSP's timer measure, said once; the logger's line */
    cfg.cpu_speed = 3;
    CHECK(config_save() && prog_says("cpu_speed=3"));
    clock_start(0);
    clock_open("/documents/nds/A.nds.tns");
    nspire_clock_get(&st);
    CHECK(st.raised && st.mhz == 432 && CLOCK_X(nspire_clock_fake_control) == 36 && CLOCK_X(st.os_control) == 33);
    CHECK(nspire_clock_fake_pll == 36);
    CHECK(!strcmp(clock_marker_text(), "36\n/documents/nds/A.nds.tns\n"));
    CHECK(!strcmp(clock_mode_last_message(), "CPU 432 MHz"));
    CHECK(clock_mode_hud() && !strcmp(clock_mode_hud(), "432 MHZ"));
    CHECK(clock_mode_switched() == 1 && clock_mode_switched() == 0);   /* (the pacer starts over once) */
    CHECK(strstr(clock_mode_log_line(), "cpu speed: 432 MHz, raised, measured 432 MHz; clock register 24020303 (x36)") != NULL);
    clock_mode_about_line(a, sizeof a);
    CHECK(!strcmp(a, "432 MHZ IN GAMES"));
    clock_mode_help_line(h, sizeof h);
    CHECK(!strcmp(h, "432 MHZ IN GAMES. FREEZE: NORMAL NEXT START.") && clock_band_fits());
    /* the menu: normal, the marker stays (gpSP's); back in the game: raised again, the marker not rewritten */
    sw = nspire_clock_fake.switches;
    clock_mode_normal();
    nspire_clock_get(&st);
    CHECK(!st.raised && CLOCK_X(nspire_clock_fake_control) == 33 && clock_marker_there() && nspire_clock_fake.switches == sw + 1);
    CHECK(clock_mode_hud() == NULL);
    clock_mode_game("/documents/nds/A.nds.tns");
    nspire_clock_get(&st);
    CHECK(st.raised && CLOCK_X(nspire_clock_fake_control) == 36 && !strcmp(clock_mode_last_message(), "CPU 432 MHz"));
    /* a state's or the battery save's write in the game: normal around it, raised after */
    int held = clock_mode_hold();
    CHECK(held && CLOCK_X(nspire_clock_fake_control) == 33);
    clock_mode_release(held);
    CHECK(CLOCK_X(nspire_clock_fake_control) == 36 && !strcmp(clock_marker_text(), "36\n/documents/nds/A.nds.tns\n"));
    /* review 2, 2: a write while raised (a writer without its hold): the hook puts the speed back first, counted */
    unsigned rw = clock_mode_raised_writes();
    dev_quiet_note_write();
    nspire_clock_get(&st);
    CHECK(!st.raised && clock_mode_raised_writes() == rw + 1);
    dev_quiet_note_write();
    CHECK(clock_mode_raised_writes() == rw + 1);   /* (at normal: fine) */
    clock_mode_game("/documents/nds/A.nds.tns");
    /* another game from the menu (gpSP OS-2): the marker names it  */
    clock_mode_normal();
    clock_open("/documents/nds/B.nds.tns");
    CHECK(!strcmp(clock_marker_text(), "36\n/documents/nds/B.nds.tns\n"));
    /* the quit: normal, the marker removed */
    clock_mode_normal();
    clock_mode_quit();
    nspire_clock_get(&st);
    CHECK(!st.raised && CLOCK_X(nspire_clock_fake_control) == 33 && !clock_marker_there());
    /* a new run, the first game start of it: raised at once, no check (the old code stayed at normal here until a
     * replay check passed) */
    clock_start(0);
    sw = nspire_clock_fake.switches;
    clock_mode_game("/documents/nds/A.nds.tns");
    nspire_clock_get(&st);
    CHECK(st.raised && st.mhz == 432 && nspire_clock_fake_pll == 36 && nspire_clock_fake.switches == sw + 1);
    CHECK(clock_marker_there() && !strstr(clock_mode_log_line(), "check"));
    /* a freeze at 432 (the program dies raised; the calculator is reset): the next start finds the marker: normal and
     * saved at once (gpSP R3), the next game says it once, no switch */
    clock_open("/documents/nds/A.nds.tns");
    CHECK(clock_marker_there());
    clock_start(0);
    CHECK(cfg.cpu_speed == 0 && !strcmp(cfg.cpu_seen, "432") && !clock_marker_there() && clock_mode_marker_found());
    CHECK(prog_says("cpu_speed=0") && prog_says("cpu_seen=432"));
    CHECK(clock_mode_boot_notice(&text) == NULL);   /* (told in the game, gpSP's toast) */
    clock_mode_help_line(h, sizeof h);
    CHECK(!strcmp(h, "BACK TO NORMAL: 432 MHZ FROZE IT LAST TIME.") && clock_band_fits());
    clock_mode_about_line(a, sizeof a);
    CHECK(!strcmp(a, "NORMAL: 432 FROZE"));
    sw = nspire_clock_fake.switches;
    clock_open("/documents/nds/A.nds.tns");
    CHECK(!strcmp(clock_mode_last_message(), "A raised CPU speed froze it last time: back to normal"));
    CHECK(nspire_clock_fake.switches == sw && !clock_marker_there());
    snprintf(h, sizeof h, "%s", clock_mode_last_message());
    clock_mode_normal();
    clock_mode_game("/documents/nds/A.nds.tns");
    CHECK(!strcmp(clock_mode_last_message(), h));   /* once */
    clock_mode_switch(); clock_mode_switch(); clock_mode_switch();
    CHECK(cfg.cpu_speed == 3 && !cfg.cpu_seen[0]);
    CHECK(config_save());
    /* a failed marker write: no marker, no raise (gpSP), said */
    clock_start(0);
    clock_mode_fail_write = 1;
    sw = nspire_clock_fake.switches;
    clock_open("/documents/nds/A.nds.tns");
    nspire_clock_get(&st);
    CHECK(!st.raised && !clock_marker_there() && nspire_clock_fake.switches == sw);
    CHECK(!strcmp(clock_mode_last_message(), "CPU speed not raised: its marker was not written"));
    /* its close failing: the switch refuses (gpSP's "LCD reads normal memory"), gpSP's not-raised path removes the marker */
    clock_mode_fail_write = 2;
    clock_open("/documents/nds/A.nds.tns");
    nspire_clock_get(&st);
    CHECK(!st.raised && CLOCK_X(nspire_clock_fake_control) == 33 && !clock_marker_there() && st.failed == 36);
    CHECK(st.refused && !strcmp(st.refused, "LCD reads normal memory") && CLOCK_X(st.after) == 33);
    CHECK(!strcmp(clock_mode_last_message(), "CPU speed not raised: its marker was not written"));
    CHECK(!nspire_clock_fake.lcd_refused);   /* (only for that call: review 2, 9) */
    clock_mode_fail_write = 0;
    clock_start(0);
    clock_open("/documents/nds/A.nds.tns");
    nspire_clock_get(&st);
    CHECK(st.raised && st.marker && !strcmp(clock_marker_text(), "36\n/documents/nds/A.nds.tns\n"));
    clock_mode_normal();
    clock_mode_quit();
    CHECK(!clock_marker_there());
    /* the USB tree busy for the whole wait: nothing written, not raised, said */
    clock_start(0);
    int (*quiet_was)(void) = clock_mode_quiet_try;
    clock_mode_quiet_try = clock_busy;
    sw = nspire_clock_fake.switches;
    clock_open("/documents/nds/A.nds.tns");
    nspire_clock_get(&st);
    CHECK(!st.raised && !clock_marker_there() && nspire_clock_fake.switches == sw);
    CHECK(!strcmp(clock_mode_last_message(), "CPU speed not raised: USB busy"));
    clock_mode_quiet_try = quiet_was;
    /* abort() at 432: put back with no file call, the marker left: the next start sets normal */
    clock_start(0);
    clock_open("/documents/nds/A.nds.tns");
    clock_mode_abort();
    nspire_clock_get(&st);
    CHECK(!st.raised && CLOCK_X(nspire_clock_fake_control) == 33 && clock_marker_there());
    clock_start(0);
    CHECK(cfg.cpu_speed == 0 && !strcmp(cfg.cpu_seen, "432") && !clock_marker_there());
    /* a switch refused by gpSP's checks: back to normal and said (gpSP's "not raised"), not checked */
    cfg.cpu_speed = 3;
    CHECK(config_save());
    clock_start(0);
    nspire_clock_fake.refuse = 1;
    clock_open("/documents/nds/A.nds.tns");
    nspire_clock_get(&st);
    CHECK(!st.raised && st.failed == 36 && CLOCK_X(nspire_clock_fake_control) == 33 && !clock_marker_there());
    CHECK(!strcmp(clock_mode_last_message(), "CPU speed not raised (still 396 MHz)"));
    clock_mode_help_line(h, sizeof h);
    CHECK(!strcmp(h, "NOT RAISED: THE CLOCK DID NOT GET THERE.") && clock_band_fits());
    clock_mode_quit();
    /* a step stuck on the way up (a raise on a CX II that stopped at 420): measured 420, not 432: back to normal */
    clock_start(0);
    nspire_clock_fake.stuck_at = 35;
    clock_open("/documents/nds/A.nds.tns");
    nspire_clock_get(&st);
    CHECK(!st.raised && st.failed == 36 && CLOCK_X(nspire_clock_fake_control) == 33 && nspire_clock_fake_pll == 33);
    CHECK(!strcmp(clock_mode_last_message(), "CPU speed not raised (still 396 MHz)"));
    nspire_clock_fake.stuck_at = 0;
    clock_mode_quit();
    /* the lowering refused at the game's close and the quit (gpSP OS-1): still raised, the marker kept (its reason
     * line not written: no write while raised) */
    clock_start(0);
    clock_open("/documents/nds/A.nds.tns");
    nspire_clock_fake.refuse = 6;
    rw = clock_mode_raised_writes();
    clock_mode_normal();
    clock_mode_quit();
    nspire_clock_get(&st);
    CHECK(st.raised && st.lower_failed && !strcmp(clock_marker_text(), "36\n/documents/nds/A.nds.tns\n"));
    CHECK(clock_mode_raised_writes() == rw);
    clock_mode_help_line(h, sizeof h);
    CHECK(!strcmp(h, "NOT PUT BACK: THE NEXT START SETS NORMAL.") && clock_band_fits());
    nspire_clock_fake.refuse = 0;
    /* review 2, 4: the next start without a reset (the OS still at x36): put back with the same switch */
    {
        u32 keep = nspire_clock_fake_control;
        int keep_pll = nspire_clock_fake_pll;
        nspire_clock_fake_power_on();
        nspire_clock_fake_control = keep;
        nspire_clock_fake_pll = keep_pll;
        config_defaults();
        config_load();
        clock_mode_boot(0);
    }
    nspire_clock_get(&st);
    CHECK(!st.raised && CLOCK_X(nspire_clock_fake_control) == 33 && nspire_clock_fake_pll == 33 && !clock_marker_there());
    CHECK(clock_mode_boot_notice(&text) == NULL && cfg.cpu_speed == 0);
    /* S2-3: the same found by tns_main's clock_mode_early, before any file of ours is written: put back at once */
    nspire_clock_fake_power_on();
    nspire_clock_fake_os_switch(36);
    sw = nspire_clock_fake.switches;
    clock_mode_early(NULL);
    CHECK(CLOCK_X(nspire_clock_fake_control) == 33 && nspire_clock_fake_pll == 33 && nspire_clock_fake.switches == sw + 1);
    config_defaults();
    config_load();
    clock_mode_boot(0);
    CHECK(clock_mode_boot_notice(&text) == NULL && nspire_clock_fake.switches == sw + 1);
    /* ... and when it cannot be put back: the start says to reset, no raise this run */
    cfg.cpu_speed = 3;
    CHECK(config_save());
    nspire_clock_fake_power_on();
    nspire_clock_fake_os_switch(36);
    nspire_clock_fake.no_lower = 1;
    config_defaults();
    config_load();
    clock_mode_boot(0);
    t = clock_mode_boot_notice(&text);
    CHECK(t && !strcmp(t, "The CPU runs faster than normal") && text && strstr(text, "Reset the calculator"));
    clock_mode_help_line(h, sizeof h);
    CHECK(!strcmp(h, "RESET THE CALCULATOR FIRST.") && clock_band_fits());
    nspire_clock_fake.no_lower = 0;
    /* review 2, 5: the OS switches itself while raised (a cable plugged in: x24): the lowering switches nothing and the
     * OS's x24 stays */
    clock_start(0);
    clock_open("/documents/nds/A.nds.tns");
    nspire_clock_fake_os_switch(24);
    sw = nspire_clock_fake.switches;
    clock_mode_normal();
    nspire_clock_get(&st);
    CHECK(!st.raised && nspire_clock_fake.switches == sw && CLOCK_X(nspire_clock_fake_control) == 24);
    clock_mode_quit();
    CHECK(!clock_marker_there() && CLOCK_X(nspire_clock_fake_control) == 24);
    /* a marker found and the settings not writable: normal for this start only, said; the marker kept */
    nspire_clock_fake_os_switch(33);
    clock_start(0);
    clock_open("/documents/nds/A.nds.tns");
    CHECK(clock_marker_there());
    char prog_kept[512];
    snprintf(prog_kept, sizeof prog_kept, "%s", fake_program);
    nspire_clock_fake_power_on();
    config_defaults();
    config_load();
    fake_program[0] = 0;   /* (config_save fails: no program file) */
    clock_mode_boot(0);
    t = clock_mode_boot_notice(&text);
    CHECK(cfg.cpu_speed == 0 && nspire_clock_speed == 0 && clock_marker_there() && t && text &&
          !strcmp(text, "The settings could not be written: normal for this start only."));
    clock_open("/documents/nds/A.nds.tns");
    nspire_clock_get(&st);
    CHECK(!st.raised);
    snprintf(fake_program, sizeof fake_program, "%s", prog_kept);
    clock_start(0);
    CHECK(cfg.cpu_speed == 0 && prog_says("cpu_speed=0") && !clock_marker_there());
    /* ESC held at the start: normal, saved, said on the start's page (the rule of the other two) */
    cfg.cpu_speed = 3;
    CHECK(config_save());
    clock_start(1);
    t = clock_mode_boot_notice(&text);
    CHECK(cfg.cpu_speed == 0 && prog_says("cpu_speed=0") && prog_says("cpu_seen=ESC") && t &&
          !strcmp(t, "CPU speed set to normal: ESC was held.") && !text);
    CHECK(clock_mode_boot_notice(&text) == NULL);
    clock_mode_help_line(h, sizeof h);
    CHECK(!strcmp(h, "SET TO NORMAL: ESC WAS HELD AT THE START.") && clock_band_fits());
    clock_start(1);
    CHECK(clock_mode_boot_notice(&text) == NULL);
    /* review 2, 1: the USB cable (the OS at x24): no raise, said in the band, the HUD and a toast */
    nspire_clock_fake.os_multiplier = 24;
    cfg.cpu_speed = 3; cfg.cpu_seen[0] = 0;
    CHECK(config_save());
    clock_start(0);
    CHECK(clock_mode_cable() && clock_mode_hud() && !strcmp(clock_mode_hud(), "USB CABLE: 288 MHZ"));
    clock_mode_help_line(h, sizeof h);
    CHECK(!strncmp(h, "USB CABLE: 288 MHZ", 18) && clock_band_fits());
    CHECK(strstr(clock_mode_log_line(), "USB CABLE: 288 MHZ") != NULL);
    sw = nspire_clock_fake.switches;
    clock_open("/documents/nds/A.nds.tns");
    nspire_clock_get(&st);
    CHECK(!st.raised && nspire_clock_fake.switches == sw && !clock_marker_there());
    CHECK(!strcmp(clock_mode_last_message(), "USB in: CPU speed stays normal"));
    clock_mode_quit();
    nspire_clock_fake.os_multiplier = 33;
    /* ... a USB device in: the same */
    clock_start(0);
    clock_mode_test_usb = 1;
    clock_mode_help_line(h, sizeof h);
    CHECK(!strcmp(h, "USB IN: CPU SPEED STAYS NORMAL.") && clock_band_fits());
    clock_open("/documents/nds/A.nds.tns");
    nspire_clock_get(&st);
    CHECK(!st.raised && !clock_marker_there());
    clock_mode_test_usb = 0;
    /* ... a device arriving in a raised game: normal at the frame's end */
    clock_open("/documents/nds/A.nds.tns");
    nspire_clock_get(&st);
    CHECK(st.raised);
    clock_mode_frame();
    nspire_clock_get(&st);
    CHECK(st.raised);
    clock_mode_test_usb = 1;
    clock_mode_frame();
    nspire_clock_get(&st);
    CHECK(!st.raised && CLOCK_X(nspire_clock_fake_control) == 33 && !strcmp(clock_mode_last_message(), "USB in: CPU speed normal"));
    clock_mode_game("/documents/nds/A.nds.tns");
    nspire_clock_get(&st);
    CHECK(!st.raised);
    clock_mode_test_usb = 0;
    clock_mode_quit();
    CHECK(!clock_marker_there());
    /* no timer on the platform: not raised (the measured clock could not be checked), said once */
    nspire_clock_fake.no_timer = 1;
    clock_start(0);
    sw = nspire_clock_fake.switches;
    clock_open("/documents/nds/A.nds.tns");
    nspire_clock_get(&st);
    CHECK(!st.raised && nspire_clock_fake.switches == sw && !clock_marker_there());
    CHECK(!strcmp(clock_mode_last_message(), "CPU speed not raised: no timer to check it"));
    nspire_clock_fake.no_timer = 0;
    clock_mode_quit();
    /* settings: an older block has no cpu_speed (normal); one out of range is not taken */
    config_defaults();
    config_parse("nds4nspire settings 1\nlayout=1\n");
    CHECK(cfg.cpu_speed == 0 && !cfg.cpu_seen[0]);
    config_parse("cpu_speed=5\n");
    CHECK(cfg.cpu_speed == 0);
    config_parse("cpu_speed=3\ncpu_seen=432\n");
    CHECK(cfg.cpu_speed == 3 && !strcmp(cfg.cpu_seen, "432"));
    cfg.cpu_speed = 0; cfg.cpu_seen[0] = 0;
    clock_mode_writes_abort = 1;
    fake_program[0] = 0;
}

/* ---------------------------------------------------------------- logger-off: the default game logger ---- */
static const char *last_line_of(char kind, const char *prefix)
{
    for (unsigned k = proflog_lines(); k-- > 0;) {
        const char *l = proflog_line(k);
        if (l && l[0] == kind && (!prefix || !strncmp(l, prefix, strlen(prefix)))) return l;
    }
    return NULL;
}

static void test_proflog_off(void)
{
    nds_options_t o = { FE_API_VERSION, 0, 255, 4096 };
    nds_frame_t f;
    memset(&f, 0, sizeof f);
    /* the settings key: hidden, default 0, range 0..1, written back */
    config_defaults();
    CHECK_EQ_U32(cfg.proflog, 0);
    config_parse("proflog=1\n");
    CHECK_EQ_U32(cfg.proflog, 1);
    config_parse("proflog=2\n");   /* out of range: kept */
    CHECK_EQ_U32(cfg.proflog, 1);
    char buf[SELFSTORE_SIZE];
    CHECK(config_format(buf, sizeof buf) < sizeof buf);
    CHECK(strstr(buf, "\nproflog=1\n") != NULL);
    CHECK(!strncmp(buf, "nds4nspire settings 1\n", 22));   /* (the format's version unchanged) */
    config_defaults();

    /* off (the default): no buckets, the frontend's switches change nothing, one clock read a frame */
    proflog_reset();
    pl_now = 5;
    proflog_platform(pl_clock, 1000, 396, "fake machine");
    CHECK(prof_clock == NULL && !proflog_buckets_on());
    proflog_game_open("dir/game.nds", "Off", &o, 0);
    CHECK(last_line_of('H', "H profiling: buckets off") != NULL);
    CHECK(last_line_of('H', "H diagnostics:") == NULL);
    uint32_t reads0 = pl_reads;
    for (int i = 0; i < 3; i++) {
        pl_now += 70;
        int pb = prof_switch(PB_PRESENT);
        pl_now += 30;
        prof_switch(PB_PACE);
        prof_switch(pb);
        proflog_input_frame((uint32_t) i);
        f.frame_no = (uint32_t) i;
        proflog_frame(&f, 1, 1, 0, 0, 0);
        CHECK_EQ_U32(pl_reads - reads0, (uint32_t) i + 1);   /* (2000 ms not reached: no interval closed) */
    }
    pl_now += 1700;
    f.frame_no = 3;
    proflog_frame(&f, 1, 1, 0, 0, 0);   /* 2000 ms: the interval closes */
    const char *iv = last_line_of('I', NULL);
    CHECK(iv != NULL);
    if (iv) {
        unsigned wall, f0, frms;
        CHECK(sscanf(iv, "I %u %u %u", &wall, &f0, &frms) == 3);
        CHECK_EQ_U32(wall, 2000);
        CHECK_EQ_U32(f0, 0);
        CHECK_EQ_U32(frms, 4);
        const char *b = strchr(iv, '|');
        CHECK(b && !strncmp(b, "|    0.00    0.00", 17));   /* the bucket columns read 0 */
    }
    CHECK(last_line_of('D', "D usb") == NULL);   /* no diagnostic lines without the key */
    /* the key at the open: the buckets back, as before */
    proflog_game_close(4);
    proflog_buckets(1);
    CHECK(prof_clock != NULL && proflog_buckets_on() && !prof_detail);
    proflog_buckets(0);
    CHECK(prof_clock == NULL);
    proflog_reset();
}

/* sound/resume: the "D sound" line after the interval line of each change of the core's note (the fake core's
 * nds_core_sound_driver_why here: NDS_SOUND_WHY_*), with the logger off too */
static uint32_t fake_why_seq, fake_why[4];
uint32_t nds_core_sound_driver_why(uint32_t out[4])
{
    if (out) memcpy(out, fake_why, sizeof fake_why);
    return fake_why_seq;
}
static void test_proflog_sound(void)
{
    nds_options_t o = { FE_API_VERSION, 0, 255, 4096 };
    nds_frame_t f;
    memset(&f, 0, sizeof f);
    proflog_reset();
    pl_now = 5;
    proflog_platform(pl_clock, 1000, 396, "fake machine");
    proflog_game_open("dir/game.nds", "Sound", &o, 0);
    fake_sound_driver = 3;
    unsigned n0 = proflog_lines();
    /* a load's wait (inside the load: no frame), then an interval with no change, then the engage at frame 7 */
    fake_why_seq++;
    fake_why[0] = NDS_SOUND_WHY_WAIT, fake_why[1] = ~0u, fake_why[2] = fake_why[3] = 0;
    for (uint32_t i = 0; i < 12; i++) {
        pl_now += 1000;
        f.frame_no = i;
        if (i == 7) {
            fake_why_seq++;
            fake_why[0] = NDS_SOUND_WHY_RESUMED, fake_why[1] = 7, fake_why[2] = 0xA48B281Cu;
        }
        proflog_frame(&f, 1, 1, 0, 0, 0);   /* (each second frame closes an interval) */
    }
    unsigned nd = 0, ni = 0;
    const char *d[4] = { NULL, NULL, NULL, NULL };
    for (unsigned k = n0; k < proflog_lines(); k++) {
        const char *l = proflog_line(k);
        if (!l) continue;
        if (l[0] == 'I') ni++;
        if (!strncmp(l, "D sound ", 8) && nd < 4) {
            d[nd++] = l;
            CHECK(proflog_line(k - 1) && proflog_line(k - 1)[0] == 'I');   /* (after its interval line) */
        }
    }
    CHECK_EQ_U32(ni, 6);
    CHECK_EQ_U32(nd, 2);
    CHECK(d[0] && !strcmp(d[0], "D sound at the state load: the game's own driver plays until its sound is idle (no player, "
                          "track or channel on): the state has no A7S3 trailer of the new driver (key sndhle 3)"));
    CHECK(d[1] && !strcmp(d[1], "D sound frame 7: the new driver plays from here: the state loaded had no A7S3 trailer and "
                          "the game's own driver was idle here (no player, track or channel on, every list run) (driver "
                          "a48b281c, key sndhle 3)"));
    CHECK(last_line_of('H', "H profiling: buckets off") != NULL);   /* (the logger off) */
    proflog_game_close(12);
    fake_sound_driver = 0;
    proflog_reset();
}

/* part B: the diagnostic D lines after each interval with the key on */
static void test_proflog_diag(void)
{
    nds_options_t o = { FE_API_VERSION, 0, 255, 4096 };
    nds_frame_t f;
    memset(&f, 0, sizeof f);
    proflog_reset();
    pl_now = 5;
    proflog_platform(pl_clock, 32768, 396, "fake machine");
    CHECK(!diag_on);
    proflog_buckets(1);
    proflog_diag(1);
    CHECK(diag_on);
    proflog_game_open("dir/game.nds", "Diag", &o, 0);
    CHECK(last_line_of('H', "H diagnostics: on") != NULL);
    /* frames of 1640, 3280 (changed), 820 and 4100 (held) ticks; the spans as the platform would add them */
    static const uint32_t step[5] = { 100, 1640, 3280, 820, 4100 };
    static const uint32_t kind[5] = { 1, 1, 1, 0, 2 };
    for (int i = 0; i < 5; i++) {
        pl_now += step[i];
        diag.frame_kind = kind[i];
        f.frame_no = (uint32_t) i;
        proflog_frame(&f, 1, 1, 0, 0, 0);
    }
    diag.poll_t = 328; diag.snd_os_t = 656; diag.hub_t = 32768; diag.hub_n = 3; diag.wait_t = 3277;
    diag.hud_t = 33; diag.hud_n = 2; diag.rects_t = 66; diag.drain_t = 1; diag.flip_t = 99;
    diag.p_turned = 4; diag.p_same = 5; diag.p_direct = 6; diag.p_full = 7; diag.p_fallback = 8; diag.turn_refused = 9;
    diag.pad_t = 164; diag.pad_n = 5;
    pl_now += 60000;
    diag.frame_kind = 2;
    f.frame_no = 5;
    proflog_frame(&f, 1, 1, 0, 0, 0);   /* (a held frame of 60000 ticks) the interval closes: the D lines follow */
    unsigned n = proflog_lines();
    CHECK(n >= 8);
    CHECK(proflog_line(n - 8) && proflog_line(n - 8)[0] == 'I');
    CHECK(!strcmp(proflog_line(n - 7), "D usb win 0 served 0 spin_us 0 sleeps 0 sleep_us 0 comp 0 stalls 0 starve 0 core 0 "
                                       "res 0 taken 0 dev_ms 0 ringmin -1 rate 0"));
    CHECK(!strcmp(proflog_line(n - 6), "D pace poll_us 10009 snd_us 20019 hub_us 1000000 hub_n 3 wait_us 100006"));
    CHECK(!strcmp(proflog_line(n - 5), "D pres hud_us 1007 hud_n 2 rects_us 2014 drain_us 30 flip_us 3021 turned 4 "
                                       "same 5 direct 6 full 7 fallback 8 refused 9"));
    CHECK(!strcmp(proflog_line(n - 4), "D pad scan_us 5004 scans 5"));
    CHECK(!strcmp(proflog_line(n - 3), "D chg frames 2 us 150145 min_us 50048 max_us 100097"));
    CHECK(!strcmp(proflog_line(n - 2), "D held frames 3 us 1981200 min_us 25024 max_us 1831054"));
    CHECK(proflog_line(n - 1) && !strncmp(proflog_line(n - 1), "D clock mhz ", 12));
    CHECK(proflog_line(n - 1) && strstr(proflog_line(n - 1), " a7zone 0 a7zone_size 0") != NULL);
    CHECK_EQ_U32(diag.poll_t, 0);   /* zeroed for the next interval */
    CHECK_EQ_U32(diag.p_full, 0);
    /* a menu: its time is no frame's, its presents not the game's */
    proflog_input_frame(6);
    int m = proflog_menu_open();
    diag.p_full = 50;
    pl_now += 99999;
    proflog_menu_close(m);
    CHECK_EQ_U32(diag.p_full, 0);
    for (int i = 0; i < 3; i++) {   /* (the first is the menu's own frame, counted at its open) */
        pl_now += i == 2 ? 70000 : 1640;
        diag.frame_kind = 1;
        f.frame_no = (uint32_t) (6 + i);
        proflog_frame(&f, 1, 1, 0, 0, 0);
    }
    n = proflog_lines();
    CHECK(!strcmp(proflog_line(n - 3), "D chg frames 1 us 2136230 min_us 2136230 max_us 2136230"));   /* (not 99999 + 1640) */
    proflog_game_close(9);
    proflog_reset();
    CHECK(!diag_on);
}

int suite_probe(int argc, char **argv)
{
    if (argc != 2 || strcmp(argv[1], "proflog")) return -1;
    CHECK(system("mkdir -p " DIR "/files") == 0);
    test_proflog();
    test_proflog_off();
    test_proflog_sound();
    test_proflog_diag();
    return check_finish();
}

void suite_run(void)
{
    test_high_rates();
    test_timer();
    CHECK(system("mkdir -p " DIR "/files") == 0);
    test_geometry();
    test_conv();
    test_draw_1x();
    test_blit_1x_retain();
    test_scale();
    test_touch();
    test_keys();
    test_pacer();
    test_pacer_debt();
    test_rects_cover();
    test_config();
    test_config_keys();
    test_saves();
    test_gamelist();
    test_sound();
    test_old_settings();
    test_harvest();
    test_sndhle_key();
    test_detail_key_ignored();
    test_jit();
    test_sram();
    test_clock();
    test_keys_f3();
    test_accent();
    test_when();
    test_text();
    test_thumbs();
    test_proflog();
    test_proflog_off();
    test_proflog_sound();
    test_proflog_diag();
}
