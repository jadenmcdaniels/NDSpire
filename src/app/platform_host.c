/* PC back end of platform.h: no window (no SDL here), keys and touch from a script, virtual time, PNG shots of the
 * 320x240 picture. The idea and the script language follow PocketSNES frontend/platform_host.cpp (f166d34):
 *
 *   build/pc/nds4nspire [--games DIR] [--files DIR] [--program FILE] [--script FILE] [--shots DIR] [--log FILE]
 *                       [--game FILE] [--no-savedb] [--wav FILE] [--cost T] [--drawcost T] [--cache KB] [--frameskip N]
 *
 * --games: the games folder (default "."); --files: saves and states (default GAMES/../znds4nspire_files, made if
 * missing); --program: the file whose selfstore area holds the settings (as the calculator's nds4nspire.tns);
 * --game: open this game directly, no list; --no-savedb: NooDS's own save detection (as the headless runner);
 * --wav: sound to a WAV file (else a null sink); --cost T: an emulated frame takes T ticks of virtual time
 * (32768 = 1 s; default 547, a real-time machine), --drawcost T: a presented frame T more (default 0); --padcost T:
 * each input poll's touchpad scan T more (default 0; logger-off part B's pad span);
 * --frameskip N: 0 auto, 1..10 over the settings (tests); --frameskip-max N: automatic's floor, 1..9 (pacer.h); --seen-help: as if the keys' help page had been shown
 * once (suites about other things); --heap-kb N: the heap's size for the memory check (what is left after the ROM
 * cache); --free-kb N: the heap after the program, which the ROM cache and the open share (fe/polish1: the cache is
 * then cut to what leaves the open its room, as on the calculator); --prof-virtual: the logger's clock is the
 * virtual one (32768 Hz: a machine of --cost / --drawcost, the pacer's model); --no-ahead: romsrc never reads
 * ahead; --rom-trace FILE: every ROM read of the game as
 * "frame offset length" (tools/rom_model.py); --jit-mask N: the fast CPU's
 * self-test reports N (jitmode.h; 0 = the core's own); --exact-cpu: the fast CPU off in this run (fe/trim: it is on at
 * every start; the suites about other things keep their exact-mode frames, memory and timing); --fail-alloc N: every block-interpreter/JIT allocation of
 * exactly N bytes fails (interp_calloc_hook; 2101248 = the JIT's ARM9 arena: an open with NDS_OPT_JIT returns -3);
 * --probe-refuse N: the memory check's allocation of exactly N bytes fails (a heap without a run that long: 2101248 /
 * 528384 = the JIT's ARM9 / ARM7 arena); --no-geomskip: the geometry skip (FE_API 6) never asked for; --hashes: a "fhash N top=H bottom=H" line per frame handed to fe_vblank (the headless runner's FNV-1a, "-" = not
 * drawn); --fail-ring: the core's sound ring cannot be had (nds_core_spu_silent(0) returns -3); --usb PATH: a USB drive (a disk image, or a folder made into one at PATH.img) plugged in once the drive's
 * driver registered, --usb-before PATH: plugged in before the start (TI's OS never offers it); the script's "drive ..."
 * lines and the fake drive: src/app/dev/dev_host.c. --sleepy: TI's suspend of what nobody uses modelled from the start
 * (before --usb-before), --hub-before: a hub with an adapter in before the start, --awake-unknown: not the OS build
 * whose code usbshim knows (dev_host.c's "os ..." lines; review-usbdrive 9). --clock-fake SPEC: the CPU SPEED switch's
 * fake (gpSP's NSPIRE_CLOCK_FAKE_HW; clockmode.h): "cable" (the OS at 288 MHz), "refuse=N", "stuck=M", "nolower", "freeze=M" (a
 * raise to multiplier M or above ends the program there, as a frozen calculator: nothing put back, exit code 86).
 *
 * Script, one command per poll (the game polls once per emulated frame, the menus and the list 60 times a
 * virtual second):
 *   wait N              nothing for N polls
 *   press KEY [N]       hold KEY for N polls (default 2), then let go for a poll
 *   down KEY / up KEY
 *   touch X Y           finger on the pad at X Y (pad units 0..2327 x 0..1690, y upward); "untouch" lifts it
 *   click 0|1           the pad pressed down (precise mode's pen)
 *   shot NAME           NAME.png of the last presented picture, in --shots DIR
 *   shotscreen S NAME   NAME.png when the frontend next shows screen S (a page drawn once while it works: "page")
 *   shotframe N NAME    NAME.png of the picture presented for emulated frame N (when it is presented)
 *   waitframe N [MAX]   until emulated frame N was presented (at most MAX polls, default 200000)
 *   screen NAME [N]     until the frontend shows NAME (main: the menus' top row; games, saves, settings, more,
 *                       layout, keys, keys_capture, help, about, device, dialog, message, game; at most N polls,
 *                       default 600)
 *   select LABEL        until the picked thing is LABEL (any case): the grids walked as a snake (right while it
 *                       moves, then down, then left ...), at most 80 presses
 *   nav WORD            up until the menus' top row, then right until WORD (SETTINGS, SAVES, GAMES, QUIT) is on
 *   expect NAME [LABEL] the frontend shows NAME and (when given) LABEL is picked (any case); else FAILED
 *   gamekeys FILE       DS input by emulated frame from a headless-runner keys= script (bypasses the key map)
 *   cost T / drawcost T the virtual machine's speed from now on
 *   echo TEXT           TEXT to the log
 *   abort               abort() here (the PC's SIGABRT handler runs app_on_abort first, as __wrap_abort does)
 *   jitfatal            a JIT fatal error as the core reports it (its log line, then abort())
 *   quit
 * A "screen", "select" or "waitframe" that does not get there logs "script: FAILED ..." and quits. KEY is a name
 * from keymap.c ("menu", "tab", "=", "cat", "frac", "del", "8", "enter", ...). The run quits when the script ends. */
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <zlib.h>
#include "app.h"
#include "srammode.h"   /* M7: sram_mode_abort on SIGABRT */
#include "clockmode.h"  /* clock1: clock_mode_abort on SIGABRT, --clock-fake */
#include "heapneed.h"
#include "jitmode.h"
#include "keymap.h"
#include "platform.h"
#include "diag.h"   /* logger-off part B: the calculator's spans over the virtual clock (--padcost, --drawcost) */
#include "proflog.h"
#include "romsrc.h"
#include <time.h>
#ifdef APP_SOUND
void dev_host_wait(uint32_t t);
int dev_host_script(const char *cmd, const char *a, const char *b);
void dev_host_exit_report(void);
void dev_host_usb(const char *path, int before_start);
void dev_host_sleepy(void);
void dev_host_hub_before(void);
void dev_host_awake_unknown(void);
void dev_host_port_flap(void);
#endif

#define PAD_W 2328
#define PAD_H 1691

static uint16_t screen[SCREEN_W * SCREEN_H], shown[SCREEN_W * SCREEN_H];
static uint8_t keys_now[NUM_KEYS + 1], keys_old[NUM_KEYS + 1];
static int release_in[NUM_KEYS + 1];
static pad_state pad = { 0, 0, 0, 0, PAD_W, PAD_H };
static uint64_t vticks;
static uint32_t cost = 547, drawcost, padcost;   /* (logger-off part B: --padcost T, the touchpad scan's ticks) */
static char games_dir[512] = ".", files_dir[600], program_path[512], shots_dir[512] = ".";
static int have_program;
static FILE *logf, *script;
static int quit;
static char cur_screen[32], cur_selected[128];
static uint32_t last_presented_frame = 0xFFFFFFFFu, noted_frame;
static int presented_any;
static struct { uint32_t frame; char name[128]; } shotat[32];
static int nshotat;
static uint32_t presents;

/* blocking script commands */
enum { B_NONE, B_WAIT, B_SCREEN, B_SELECT, B_FRAME, B_NAV };
static int block, block_left, select_phase, select_key, select_dir;
static char select_before[128];
static char block_arg[128];
static uint32_t block_frame;

/* gamekeys */
typedef struct { uint32_t from, to, key; int touch; uint32_t x, y; } range_t;
static range_t *ranges;
static int nranges, have_gamekeys;

void platform_log(const char *fmt, ...)
{
    if (!logf) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(logf, fmt, ap);
    va_end(ap);
    fputc('\n', logf);
    fflush(logf);
}

static void write_png(const char *path, const uint16_t *px)
{
    static uint8_t raw[SCREEN_H * (1 + SCREEN_W * 3)];
    uint8_t *p = raw;
    for (int y = 0; y < SCREEN_H; y++) {
        *p++ = 0;
        for (int x = 0; x < SCREEN_W; x++) {
            uint16_t c = px[y * SCREEN_W + x];
            uint32_t r = c >> 11, g = (c >> 5) & 63, b = c & 31;
            *p++ = (uint8_t) (r << 3 | r >> 2);
            *p++ = (uint8_t) (g << 2 | g >> 4);
            *p++ = (uint8_t) (b << 3 | b >> 2);
        }
    }
    uLongf zl = compressBound(sizeof raw);
    uint8_t *z = malloc(zl);
    if (!z || compress2(z, &zl, raw, sizeof raw, 6) != Z_OK) { free(z); return; }
    FILE *f = fopen(path, "wb");
    if (!f) { free(z); return; }
    static const uint8_t sig[8] = { 137, 'P', 'N', 'G', 13, 10, 26, 10 };
    fwrite(sig, 1, 8, f);
    uint8_t ihdr[13] = { 0, 0, SCREEN_W >> 8, SCREEN_W & 255, 0, 0, SCREEN_H >> 8, SCREEN_H & 255, 8, 2, 0, 0, 0 };
    struct { const char *t; const uint8_t *d; uint32_t n; } ch[3] = { { "IHDR", ihdr, 13 }, { "IDAT", z, (uint32_t) zl }, { "IEND", NULL, 0 } };
    for (int i = 0; i < 3; i++) {
        uint8_t len[4] = { (uint8_t) (ch[i].n >> 24), (uint8_t) (ch[i].n >> 16), (uint8_t) (ch[i].n >> 8), (uint8_t) ch[i].n };
        fwrite(len, 1, 4, f);
        fwrite(ch[i].t, 1, 4, f);
        if (ch[i].n) fwrite(ch[i].d, 1, ch[i].n, f);
        uLong crc = crc32(0, (const Bytef *) ch[i].t, 4);
        if (ch[i].n) crc = crc32(crc, ch[i].d, ch[i].n);
        uint8_t cb[4] = { (uint8_t) (crc >> 24), (uint8_t) (crc >> 16), (uint8_t) (crc >> 8), (uint8_t) crc };
        fwrite(cb, 1, 4, f);
    }
    fclose(f);
    free(z);
}

static char shot_on_screen[32], shot_on_name[128];   /* "shotscreen SCREEN NAME" */
static void shot(const char *name)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s.png", shots_dir, name);
    write_png(path, shown);
    platform_log("shot %s", name);
}

/* ---- gamekeys: the headless runner's keys= syntax (src/fe/headless_main.c parse_keys) ---- */
static const struct { const char *n; uint32_t bit; } dsnames[] = {
    { "a", 1 }, { "b", 2 }, { "select", 4 }, { "start", 8 }, { "right", 16 }, { "left", 32 }, { "up", 64 },
    { "down", 128 }, { "r", 256 }, { "l", 512 }, { "x", 1024 }, { "y", 2048 } };

static int add_range(range_t r)
{
    range_t *nr = realloc(ranges, (size_t) (nranges + 1) * sizeof *ranges);
    if (!nr) return 0;
    ranges = nr;
    ranges[nranges++] = r;
    return 1;
}

static int parse_gamekeys(const char *spec)
{
    char *copy = strdup(spec), *save = NULL;
    int ok = 1;
    for (char *item = strtok_r(copy, ",", &save); item && ok; item = strtok_r(NULL, ",", &save)) {
        unsigned from, to, period = 0, length = 0;
        char rest[128];
        if (sscanf(item, "%u-%u:%127s", &from, &to, rest) != 3) {
            if (sscanf(item, "%u:%127s", &from, rest) != 2) { ok = 0; break; }
            to = from;
        }
        char *at = strchr(rest, '@');
        if (at) { if (sscanf(at + 1, "%u/%u", &period, &length) != 2 || !period || !length) { ok = 0; break; } *at = 0; }
        char *ks = NULL;
        for (char *k = strtok_r(rest, "+", &ks); k && ok; k = strtok_r(NULL, "+", &ks)) {
            range_t r = { from, to, 0, 0, 0, 0 };
            if (!strncmp(k, "touch/", 6)) { r.touch = 1; if (sscanf(k + 6, "%u/%u", &r.x, &r.y) != 2) ok = 0; }
            else {
                size_t i;
                for (i = 0; i < sizeof dsnames / sizeof *dsnames; i++) if (!strcmp(k, dsnames[i].n)) { r.key = dsnames[i].bit; break; }
                if (i == sizeof dsnames / sizeof *dsnames) ok = 0;
            }
            if (!ok) break;
            if (!period) { ok = add_range(r); continue; }
            for (unsigned f = from; f <= to; f += period) {
                r.from = f;
                r.to = f + length - 1 < to ? f + length - 1 : to;
                ok = ok && add_range(r);
            }
        }
    }
    free(copy);
    return ok;
}

static int load_gamekeys(const char *path)
{
    FILE *f = fopen(path, "r");
    char w[8192];
    if (!f) return 0;
    while (fscanf(f, "%8191s", w) == 1)
        if (!strncmp(w, "keys=", 5) && !parse_gamekeys(w + 5)) { fclose(f); return 0; }
    fclose(f);
    have_gamekeys = 1;
    return 1;
}

int platform_script_ds_input(uint32_t n, uint32_t *keys, int *touch, uint32_t *tx, uint32_t *ty)
{
    if (!have_gamekeys) return 0;
    *keys = 0;
    *touch = 0;
    for (int i = 0; i < nranges; i++) {
        if (n < ranges[i].from || n > ranges[i].to) continue;
        if (ranges[i].touch) { *touch = 1; *tx = ranges[i].x; *ty = ranges[i].y; }
        else *keys |= ranges[i].key;
    }
    return 1;
}

/* ---- the script ---- */
static int key_arg(const char *name)
{
    int k = keymap_key_by_name(name);
    if (!k) k = atoi(name);
    if (k <= 0 || k > NUM_KEYS) { platform_log("script: unknown key %s", name); return 0; }
    return k;
}

static void fail(const char *what)
{
    platform_log("script: FAILED %s", what);
    fprintf(stderr, "script: FAILED %s\n", what);
    quit = 1;
}

static void run_script(void)
{
    char line[512];
    switch (block) {
    case B_WAIT: if (--block_left > 0) return; break;
    case B_SCREEN:
        if (strcmp(cur_screen, block_arg)) { if (--block_left > 0) return; fail(block_arg); return; }
        break;
    case B_FRAME:
        if (!presented_any || last_presented_frame < block_frame || last_presented_frame == 0xFFFFFFFFu) {
            if (--block_left > 0) return;
            snprintf(line, sizeof line, "waitframe %u", (unsigned) block_frame);
            fail(line);
            return;
        }
        break;
    case B_SELECT:
    case B_NAV:
        /* select: the menus' grids and lists walked as a snake (right while it moves, then down, then left ...), the
         * labels compared without case; nav: up until the top row, then select its word */
        if (select_phase) {
            keys_now[select_key] = 0;
            select_phase = 0;
            if (block == B_NAV && strcmp(cur_screen, "main")) return;
            if (!strcmp(cur_selected, select_before) && select_key != KEY_UP) {
                /* it did not move: across -> down (and turn); down -> across */
                if (select_key == KEY_DOWN) select_key = select_dir;
                else { select_dir = select_dir == KEY_RIGHT ? KEY_LEFT : KEY_RIGHT; select_key = KEY_DOWN; }
            } else if (select_key == KEY_DOWN) select_key = select_dir;
            return;
        }
        if (block == B_NAV && strcmp(cur_screen, "main")) {
            if (--block_left <= 0) { snprintf(line, sizeof line, "nav %s (at %s)", block_arg, cur_screen); fail(line); return; }
            select_key = KEY_UP;
            keys_now[KEY_UP] = 1;
            select_phase = 1;
            return;
        }
        if (block == B_NAV && select_key == KEY_UP) { select_key = KEY_RIGHT; select_dir = KEY_RIGHT; }
        if (!strcasecmp(cur_selected, block_arg)) break;
        if (--block_left <= 0) { snprintf(line, sizeof line, "select %s (at %s)", block_arg, cur_selected); fail(line); return; }
        snprintf(select_before, sizeof select_before, "%s", cur_selected);
        keys_now[select_key] = 1;
        select_phase = 1;
        return;
    }
    block = B_NONE;
    while (script && !quit) {
        if (!fgets(line, sizeof line, script)) { fclose(script); script = NULL; quit = 1; return; }
        line[strcspn(line, "\r\n")] = 0;
        char cmd[32] = "", a[256] = "", b[256] = "";
        int n = sscanf(line, "%31s %255s %255s", cmd, a, b);
        if (n < 1 || cmd[0] == '#') continue;
        if (!strcmp(cmd, "wait")) { block = B_WAIT; block_left = atoi(a); if (block_left > 0) return; block = B_NONE; }
        else if (!strcmp(cmd, "press")) {
            int k = key_arg(a);
            if (k) {
                keys_now[k] = 1;
                release_in[k] = n >= 3 ? atoi(b) : 2;
                block = B_WAIT;
                block_left = release_in[k] + 1;
                return;
            }
        }
        else if (!strcmp(cmd, "down")) { int k = key_arg(a); if (k) keys_now[k] = 1; return; }
        else if (!strcmp(cmd, "up")) { int k = key_arg(a); if (k) keys_now[k] = 0; return; }
        else if (!strcmp(cmd, "touch")) { pad.contact = 1; pad.x = atoi(a); pad.y = atoi(b); return; }
        else if (!strcmp(cmd, "untouch")) { pad.contact = 0; pad.click = 0; return; }
        else if (!strcmp(cmd, "click")) { pad.click = atoi(a); return; }
        else if (!strcmp(cmd, "shot")) shot(a);
        else if (!strcmp(cmd, "shotscreen")) { snprintf(shot_on_screen, sizeof shot_on_screen, "%s", a); snprintf(shot_on_name, sizeof shot_on_name, "%s", b); }
        else if (!strcmp(cmd, "shotframe")) {
            if (nshotat < 32) { shotat[nshotat].frame = (uint32_t) strtoul(a, NULL, 10); snprintf(shotat[nshotat].name, 128, "%s", b); nshotat++; }
        }
        else if (!strcmp(cmd, "waitframe")) { block = B_FRAME; block_frame = (uint32_t) strtoul(a, NULL, 10); block_left = n >= 3 ? atoi(b) : 200000; return; }
        else if (!strcmp(cmd, "screen")) { block = B_SCREEN; snprintf(block_arg, sizeof block_arg, "%s", a); block_left = n >= 3 ? atoi(b) : 600; return; }
        else if (!strcmp(cmd, "select")) {
            block = B_SELECT; snprintf(block_arg, sizeof block_arg, "%.127s", line + 7); block_left = 80; select_phase = 0;
            select_key = select_dir = KEY_RIGHT;
            return;
        }
        else if (!strcmp(cmd, "nav")) {
            block = B_NAV; snprintf(block_arg, sizeof block_arg, "%.127s", line + 4); block_left = 40; select_phase = 0;
            select_key = KEY_UP;
            return;
        }
        else if (!strcmp(cmd, "expect")) {
            /* the frontend shows screen a, and (when given) b is picked (any case) */
            const char *label = n >= 3 ? line + 7 + strlen(a) + 1 : NULL;
            if (strcmp(cur_screen, a) || (label && strcasecmp(cur_selected, label))) {
                char t[600];
                snprintf(t, sizeof t, "expect %s %s (at %s %s)", a, label ? label : "", cur_screen, cur_selected);
                fail(t);
                return;
            }
            platform_log("expect ok: %s %s", a, label ? label : "");
        }
        else if (!strcmp(cmd, "gamekeys")) { if (!load_gamekeys(a)) fail(line); }
        else if (!strcmp(cmd, "cost")) cost = (uint32_t) atoi(a);
        else if (!strcmp(cmd, "drawcost")) drawcost = (uint32_t) atoi(a);
        else if (!strcmp(cmd, "echo")) platform_log("%s", line + 5);
        else if (!strcmp(cmd, "abort")) { platform_log("script: abort"); abort(); }
        else if (!strcmp(cmd, "jitfatal")) {
            jit_core_log("jit: ARM9 fatal: a test of the abort path (00000000), next_pc 02000000");
            abort();
        }
        else if (!strcmp(cmd, "quit")) { quit = 1; return; }
#ifdef APP_SOUND
        else if (dev_host_script(cmd, a, b)) {}
#endif
        else { fail(line); return; }
    }
}

/* ---- platform.h ---- */
uint16_t *platform_screen(void) { return screen; }

/* dec12-pace: a model LCD that refreshes 60 times a second (at virtual ticks k * 32768 / 60) and takes the picture last
 * flipped at the refresh after the flip (platform_flip_wait) */
static uint64_t flip_at;
static uint64_t lcd_next_refresh(uint64_t t) { return ((t * 60 / TICK_HZ + 1) * TICK_HZ + 59) / 60; }
void platform_flip_wait(void)
{
    uint64_t taken = lcd_next_refresh(flip_at);
    if (flip_at && vticks < taken) vticks = taken;
}

void platform_present(const app_rect *dirty, int n, uint32_t full_gen)
{
    (void) dirty; (void) n; (void) full_gen;
    memcpy(shown, screen, sizeof shown);
    uint32_t dt = DIAG_T0();   /* (the calculator's flip and drain: here the virtual --drawcost and nothing) */
    vticks += drawcost;
    DIAG_ADD(flip_t, dt);
    dt = DIAG_T0();
    DIAG_ADD(drain_t, dt);
    flip_at = vticks;
    presents++;
    if (!strcmp(cur_screen, "game") || !strcmp(cur_screen, "")) {
        last_presented_frame = noted_frame;
        presented_any = 1;
        for (int i = 0; i < nshotat; i++)
            if (shotat[i].frame == noted_frame && shotat[i].name[0]) { shot(shotat[i].name); shotat[i].name[0] = 0; }
    }
}

int platform_present_direct(const uint16_t *src256, app_rect r, const app_rect *extra, int n_extra, uint32_t full_gen)
{
    (void) src256; (void) r; (void) extra; (void) n_extra; (void) full_gen;
    return 0;
}

/* dec05 twod: a landscape window: the core never turns into it */
uint16_t *platform_turn_target(app_rect r, uint32_t full_gen, uint32_t *pitch)
{
    (void) r; (void) full_gen; (void) pitch;
    return NULL;
}
int platform_present_turned(const uint16_t *p, app_rect r, const app_rect *extra, int n_extra, uint32_t full_gen)
{
    (void) p; (void) r; (void) extra; (void) n_extra; (void) full_gen;
    return 0;
}
const uint16_t *platform_present_again(const uint16_t *p, app_rect r, const app_rect *extra, int n_extra,
                                       uint32_t full_gen)
{
    (void) p; (void) r; (void) extra; (void) n_extra; (void) full_gen;
    return NULL;
}
void platform_turn_read(const uint16_t *p, uint16_t *pic256) { (void) p; (void) pic256; }
void platform_turn_abandon(void) {}

void platform_note_frame(uint32_t f) { noted_frame = f; }

void platform_note_screen(const char *name, const char *selected)
{
    snprintf(cur_screen, sizeof cur_screen, "%s", name);
    snprintf(cur_selected, sizeof cur_selected, "%s", selected ? selected : "");
    if (shot_on_screen[0] && !strcmp(name, shot_on_screen)) { shot_on_screen[0] = 0; shot(shot_on_name); }
}

void platform_poll(void)
{
    vticks += !strcmp(cur_screen, "game") ? cost : 0;
    uint32_t dt = DIAG_T0();   /* (the calculator's touchpad scan: here the virtual --padcost) */
    vticks += padcost;
    DIAG_ADD(pad_t, dt);
    DIAG_COUNT(pad_n);
    memcpy(keys_old, keys_now, sizeof keys_now);
    for (int k = 1; k <= NUM_KEYS; k++)
        if (release_in[k] && --release_in[k] == 0) keys_now[k] = 0;
    run_script();
}

int platform_key_down(int k) { return k > 0 && k <= NUM_KEYS && keys_now[k]; }
int platform_key_pressed(int k) { return k > 0 && k <= NUM_KEYS && keys_now[k] && !keys_old[k]; }
int platform_any_key_down(void) { for (int k = 1; k <= NUM_KEYS; k++) if (keys_now[k]) return 1; return 0; }
void platform_touchpad(pad_state *out) { *out = pad; }

extern uint64_t nds_spu_mixed_samples __attribute__((weak));   /* spu3 (fast-model): see the exit log line */
uint32_t platform_ticks(void) { return (uint32_t) vticks; }
uint32_t platform_time(void) { return 1795867200u + (uint32_t) (vticks / TICK_HZ); }   /* 2026-11-28 12:00 UTC */
void platform_host_advance(uint32_t t) { vticks += t; }
void platform_wait_ui(uint32_t t) { platform_wait_until(t); }
void platform_wait_until(uint32_t t)
{
    int32_t d = (int32_t) (t - (uint32_t) vticks);
    if (d <= 0 || d > (int32_t) TICK_HZ) return;
#ifdef APP_SOUND
    dev_host_wait(t);   /* the OS's sleeps in the spare time while a device wants it (the calculator's rule) */
#endif
    d = (int32_t) (t - (uint32_t) vticks);
    if (d > 0) vticks += (uint32_t) d;
}

const char *platform_games_dir(void) { return games_dir; }
const char *platform_files_dir(void) { return files_dir; }
const char *platform_program_path(void) { return have_program ? program_path : NULL; }
int platform_quit_requested(void) { return quit; }

extern int nds_spu_ring_fail __attribute__((weak));   /* spu3 (spu.cpp): --fail-ring */
/* --fail-alloc: the core's allocation hook (src/core/cpu/interp.h; CPU=block builds) */
extern void *(*interp_calloc_hook)(size_t n, size_t size) __attribute__((weak));
static size_t fail_alloc;
static void *calloc_failing(size_t n, size_t size)
{
    if (n * size == fail_alloc) { platform_log("fail-alloc: %zu bytes refused", n * size); return NULL; }
    return calloc(n, size);
}
/* abort(): what __wrap_abort does last on the calculator (app_on_abort), then the default action */
static void on_sigabrt(int sig)
{
    (void) sig;
    platform_log("abort: app_on_abort");
    clock_mode_abort();  /* clock1: as __wrap_abort (first) */
    sram_mode_abort();   /* M7: as __wrap_abort (right after the devices' stop) */
    app_on_abort();
    signal(SIGABRT, SIG_DFL);
}

/* fe/prof1 (proflog.h): the time buckets on the monotonic clock in us (--no-prof: off) */
static uint32_t host_clock_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t) ((uint64_t) ts.tv_sec * 1000000u + (uint64_t) ts.tv_nsec / 1000u);
}

int platform_init(int *argc, char **argv)
{
    int files_set = 0, no_prof = 0, prof_virtual = 0;
    for (int i = 1; i < *argc; i++) {
        const char *a = argv[i], *v = i + 1 < *argc ? argv[i + 1] : NULL;
#define OPT(name) (!strcmp(a, name) && v && (i++, 1))
        if (OPT("--games")) snprintf(games_dir, sizeof games_dir, "%s", v);
        else if (OPT("--files")) { snprintf(files_dir, sizeof files_dir, "%s", v); files_set = 1; }
        else if (OPT("--program")) { snprintf(program_path, sizeof program_path, "%s", v); have_program = 1; }
        else if (OPT("--script")) { if (!(script = fopen(v, "r"))) { fprintf(stderr, "cannot read %s\n", v); return 0; } }
        else if (OPT("--shots")) snprintf(shots_dir, sizeof shots_dir, "%s", v);
        else if (OPT("--log")) logf = fopen(v, "a");
        else if (OPT("--game")) app_opt_game = v;
        else if (OPT("--wav")) audio_wav_path = v;
        else if (OPT("--cost")) cost = (uint32_t) atoi(v);
        else if (OPT("--drawcost")) drawcost = (uint32_t) atoi(v);
        else if (OPT("--padcost")) padcost = (uint32_t) atoi(v);
        else if (OPT("--cache")) app_opt_cache_kb = (uint32_t) atoi(v);
        else if (OPT("--heap-kb")) app_opt_heap_kb = (uint32_t) atoi(v);
        else if (OPT("--free-kb")) heap_model_kb = (uint32_t) atoi(v);   /* fe/polish1: the heap the cache and the open share */
        else if (OPT("--rom-trace")) romsrc_trace_file = fopen(v, "w");   /* fe/polish1: tools/rom_model.py's input */
        else if (OPT("--frameskip")) app_opt_frameskip = atoi(v);
        else if (OPT("--frameskip-max")) app_opt_skip_max = atoi(v);
        else if (OPT("--jit-mask")) jit_opt_fake_mask = (uint32_t) strtoul(v, NULL, 0);
        else if (!strcmp(a, "--exact-cpu")) jit_opt_exact = 1;   /* fe/trim (jitmode.h) */
        else if (OPT("--fail-alloc")) {
            fail_alloc = (size_t) strtoul(v, NULL, 0);
            if (&interp_calloc_hook) interp_calloc_hook = calloc_failing;
        }
        else if (!strcmp(a, "--hashes")) app_opt_hashes = 1;
        else if (!strcmp(a, "--no-rgb565")) app_opt_rgb565 = 0;   /* draw5: the picture as framebuffers, converted here */
        else if (!strcmp(a, "--fail-ring")) { if (&nds_spu_ring_fail) nds_spu_ring_fail = 1; }   /* spu3: the core's sound ring cannot be had */
        else if (!strcmp(a, "--no-geomskip")) app_opt_geomskip = 0;
        else if (OPT("--probe-refuse")) heap_probe_refuse = (size_t) strtoul(v, NULL, 0);
        else if (!strcmp(a, "--no-savedb")) app_opt_save_db = 0;
        else if (!strcmp(a, "--seen-help")) app_opt_help_seen = 1;
#ifdef APP_SOUND
        else if (OPT("--usb")) dev_host_usb(v, 0);
        else if (OPT("--usb-before")) dev_host_usb(v, 1);
        else if (!strcmp(a, "--sleepy")) dev_host_sleepy();          /* review-usbdrive 9: TI's suspend (dev_host.c) */
        else if (!strcmp(a, "--hub-before")) dev_host_hub_before();
        else if (!strcmp(a, "--awake-unknown")) dev_host_awake_unknown();
        else if (!strcmp(a, "--port-flap")) dev_host_port_flap();   /* fe/usbfix: the controller unreadable every other 133 ms */
#endif
        else if (!strcmp(a, "--no-prof")) no_prof = 1;
        else if (!strcmp(a, "--prof-virtual")) prof_virtual = 1;
        else if (!strcmp(a, "--no-ahead")) romsrc_opt_ahead = 0;   /* fe/polish1: romsrc's read-ahead off */   /* fe/polish1: the logger on the virtual clock */
        else if (OPT("--clock-fake")) clock_mode_fake(v);   /* clock1: gpSP's fake switch's knobs (clockmode.h) */
        else { fprintf(stderr, "unknown argument %s\n", a); return 0; }
#undef OPT
    }
    if (!files_set) snprintf(files_dir, sizeof files_dir, "%s/../znds4nspire_files", games_dir);
    mkdir(files_dir, 0777);
    mkdir(shots_dir, 0777);
#ifdef APP_SOUND
    app_audio_dev = audio_wav_path ? &audio_out_wav : &audio_out_usb;   /* the fake USB adapter (dev_host.c) */
#else
    app_audio_dev = audio_wav_path ? &audio_out_wav : &audio_out_null;
#endif
    if (!script) quit = 0;   /* no script: runs until the list's esc (stdin is not read) */
    signal(SIGABRT, on_sigabrt);
    if (prof_virtual) proflog_platform(no_prof ? NULL : platform_ticks, TICK_HZ, 0, "PC (the host program, its virtual clock: --cost / --drawcost)");
    else proflog_platform(no_prof ? NULL : host_clock_us, 1000000u, 0, "PC (the host program, CLOCK_MONOTONIC)");
    return 1;
}

/* fe/polish1 item 4: the calculator's refresh_osscr at the exit, modelled (a CX II: 10.3 s and 12.0 s) */
#define HOST_FILE_LIST_MS 10300u
void platform_shutdown(void)
{
    const char *why = platform_file_list_stale();
    uint64_t t0 = vticks;
    if (why) {
        vticks += (uint64_t) HOST_FILE_LIST_MS * TICK_HZ / 1000;
        platform_log("exit: the OS's file list read again (%s): %u ms (the calculator's, modelled)", why, HOST_FILE_LIST_MS);
    } else
        platform_log("exit: the OS's file list kept (no name it shows went)");
    platform_log("exit: the program's last steps %u virtual ms", (unsigned) ((vticks - t0) * 1000 / TICK_HZ));
    platform_log("exit after %u presents, %u virtual ms", (unsigned) presents, (unsigned) (vticks * 1000 / TICK_HZ));
    /* spu3 (fast-model): the core's mixed samples (src/noods/core/io/spu.cpp; weak: programs with the core stub) */
    if (&nds_spu_mixed_samples) platform_log("sound: the core mixed %llu samples", (unsigned long long) nds_spu_mixed_samples);
    if (logf) fclose(logf);
    logf = NULL;
}

int main(int argc, char **argv)
{
    if (!platform_init(&argc, argv)) return 2;
    int r = app_main();
#ifdef APP_SOUND
    dev_host_exit_report();
#endif
    platform_shutdown();
    return r;
}
