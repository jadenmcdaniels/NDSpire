/* fe_ui: the menus in gpSP r19's look (DEVNOTES "Frontend F3") through the PC frontend, scripted, the picked thing
 * checked after every key (the script's "expect"): the games grid with 1, 5, 6 and 40 generated games (fake ROMs
 * with distinct banner icons, one with a long title), the top row, every settings tile and its value after a
 * restart, KEYS (bind, the clash question, a key that can't be bound, a second key, clear, reset), the help page
 * once, the saves grid with pictures on a free homebrew ROM (jamclown.nds, read in place), the menus while the fake
 * USB adapter is set up (SOUND=1 builds). Shots in build/shots/fe_ui/. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "check.h"

#define D "build/tests/fe_ui"
#define S "tests/suites/fe_ui/"
#define FE NDSPIRE_BUILD_DIR "/pc/nds4nspire --files " D "/files --shots build/shots/fe_ui "

static int run(const char *cmd) { int r = system(cmd); return r == -1 ? -1 : WEXITSTATUS(r); }
static int fe(const char *name, const char *games, const char *args);
/* the fast CPU's runs: their pictures in build/shots/fejit */
static int fej(const char *name, const char *games, const char *args)
{
    char a[512];
    snprintf(a, sizeof a, "%s --shots build/shots/fejit", args);
    return fe(name, games, a);
}
/* clock1: CPU SPEED's runs: their pictures in build/shots/clock1 */
static int fec(const char *name, const char *games, const char *args)
{
    char a[512];
    snprintf(a, sizeof a, "%s --shots build/shots/clock1", args);
    return fe(name, games, a);
}
/* the settings text in a program file's selfstore area with `from` replaced by `to` (the footer's length too): a
 * marker as a frozen start leaves it */
static int plant(const char *prog, const char *from, const char *to)
{
    char p[256];
    static unsigned char buf[1 << 16];
    snprintf(p, sizeof p, "build/tests/fe_ui/%s", prog);
    FILE *f = fopen(p, "rb");
    size_t n = f ? fread(buf, 1, sizeof buf, f) : 0;
    if (f) fclose(f);
    if (n < 4096 + 16 || memcmp(buf + n - 16, "NDS4NCFG", 8)) return 0;
    unsigned char *area = buf + n - 16 - 4096;
    char text[4097];
    memcpy(text, area, 4096);
    text[4096] = 0;
    char *at = strstr(text, from);
    if (!at) return 0;
    char out[4200];
    snprintf(out, sizeof out, "%.*s%s%s", (int) (at - text), text, to, at + strlen(from));
    size_t len = strlen(out);
    if (len >= 4096) return 0;
    memset(area, 0, 4096);
    memcpy(area, out, len);
    unsigned char *ft = buf + n - 16;
    ft[8] = (unsigned char) len; ft[9] = (unsigned char) (len >> 8); ft[10] = 0; ft[11] = 0;
    f = fopen(p, "wb");
    int ok = f && fwrite(buf, 1, n, f) == n;
    if (f) ok = fclose(f) == 0 && ok;
    return ok;
}

/* one run with a fresh log D/name.log */
static int fe(const char *name, const char *games, const char *args)
{
    char cmd[1024];
    snprintf(cmd, sizeof cmd, ": > " D "/%s.log && " FE "--games " D "/%s %s --log " D "/%s.log --script " S "%s.script "
             ">/dev/null 2>&1", name, games, args, name, name);
    return run(cmd);
}
static int has(const char *log, const char *text)
{
    char cmd[600];
    snprintf(cmd, sizeof cmd, "grep -qF -- '%s' " D "/%s.log", text, log);
    return run(cmd) == 0;
}
static int count(const char *log, const char *text)
{
    char cmd[600], line[32];
    snprintf(cmd, sizeof cmd, "grep -cF -- '%s' " D "/%s.log", text, log);
    FILE *p = popen(cmd, "r");
    int n = p && fgets(line, sizeof line, p) ? atoi(line) : -1;
    if (p) pclose(p);
    return n;
}
/* a line of the settings text in a program file's selfstore area */
static int prog_has(const char *prog, const char *line)
{
    char cmd[600];
    snprintf(cmd, sizeof cmd, "grep -aqx -- '%s' " D "/%s", line, prog);
    return run(cmd) == 0;
}
static void ok_run(const char *log)
{
    CHECK(!has(log, "script: FAILED"));
    CHECK(has(log, "exit after"));
    CHECK(!has(log, "ui: text cut short"));   /* every sentence fits the band (r19's rule) */
}
/* every "expect" line of the script passed */
static int all_expects(const char *name)
{
    char p[256], line[256];
    int n = 0;
    snprintf(p, sizeof p, S "%s.script", name);
    FILE *f = fopen(p, "r");
    while (f && fgets(line, sizeof line, f)) n += !strncmp(line, "expect ", 7);
    if (f) fclose(f);
    return n > 0 && count(name, "expect ok") == n;
}
/* a program file of 3000 bytes without settings */
static void new_program(const char *name)
{
    char p[256];
    snprintf(p, sizeof p, D "/%s", name);
    FILE *f = fopen(p, "wb");
    for (int i = 0; i < 3000; i++) fputc((i * 131 + 7) & 0xFF, f);
    fclose(f);
}

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t) v; p[1] = (uint8_t) (v >> 8); }

/* A fake DS ROM (never a real one): the header with a game code, a banner with an icon of its own (seed: rings or
 * stripes of a width and colours of a hue no other one has) and the title. */
static void make_rom(const char *path, const char *code, const char *title, int seed)
{
    static uint8_t rom[0x200 + 0x840 + 0x4000];
    memset(rom, 0, sizeof rom);
    memcpy(rom, "FAKEGAME", 8);
    memcpy(rom + 0x0C, code, 4);
    rom[0x80] = (uint8_t) (sizeof rom & 0xFF); rom[0x81] = (uint8_t) (sizeof rom >> 8); rom[0x82] = (uint8_t) (sizeof rom >> 16);
    rom[0x68] = 0x00; rom[0x69] = 0x02;   /* the banner at 0x200 */
    uint8_t *b = rom + 0x200;
    b[0] = 1;
    int w = 2 + seed % 5;
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) {
            int dx = x - 16, dy = y - 16, ring = (dx * dx + dy * dy) / (w * 12);
            int c = 1 + ((seed % 2 ? (x + y) / w : ring) + seed) % 15;
            uint8_t *p = b + 0x20 + ((y / 8) * 4 + x / 8) * 32 + (y % 8) * 4 + (x % 8) / 2;
            *p |= (uint8_t) (x % 2 ? c << 4 : c);
        }
    for (int i = 0; i < 16; i++) {
        /* colour i: a hue turned by the seed, darker for the higher indices */
        int h = (seed * 47 + i * 9) % 96, v = 31 - i, r, g, bl;
        if (h < 32) { r = v; g = v * h / 32; bl = 0; }
        else if (h < 64) { r = v * (63 - h) / 32; g = v; bl = v * (h - 32) / 32; }
        else { r = v * (h - 64) / 32; g = 0; bl = v; }
        put16(b + 0x220 + 2 * i, (unsigned) (r | g << 5 | bl << 10));
    }
    for (int lang = 0; lang < 6; lang++)
        for (int i = 0; title[i]; i++) put16(b + 0x240 + lang * 0x100 + 2 * i, (unsigned char) title[i]);
    FILE *f = fopen(path, "wb");
    fwrite(rom, 1, sizeof rom, f);
    fclose(f);
}

/* games game01.nds.tns .. gameNN.nds.tns in D/dir (written over each run; none other is ever put there) */
static void make_games(const char *dir, int n, int long_title)
{
    char cmd[256], path[256], title[64], code[5];
    snprintf(cmd, sizeof cmd, "mkdir -p " D "/%s", dir);
    run(cmd);
    for (int i = 1; i <= n; i++) {
        int last = long_title && i == n;
        snprintf(title, sizeof title, last ? "Zelda-like Adventure With A Very Long Title" : "Game %02d", i);
        snprintf(code, sizeof code, "G%03d", i);
        snprintf(path, sizeof path, D "/%s/game%02d.nds.tns", dir, i);
        make_rom(path, code, title, i);
    }
}

static int sound_build(void) { return run("grep -q 'SOUND=1' " NDSPIRE_BUILD_DIR "/pc/app/.sound") == 0; }

void suite_run(void)
{
    CHECK(run("mkdir -p " D "/files build/shots/fe_ui") == 0);
    /* jamclown's saves from an earlier run, one name at a time */
    static const char *const old[] = { "st1", "st2", "st3", "st4", "st5", "thm", "sav" };
    for (unsigned i = 0; i < sizeof old / sizeof *old; i++) {
        char p[256];
        snprintf(p, sizeof p, D "/files/jamclown.nds.%s.tns", old[i]);
        remove(p);
    }
    make_games("g1", 1, 0);
    make_games("g5", 5, 0);
    make_games("g6", 6, 0);
    make_games("g40", 40, 1);
    CHECK(run("mkdir -p " D "/jam && ln -sf " NDSPIRE_TESTROMS_DIR "jamclown.nds " D "/jam/jamclown.nds.tns") == 0);

    /* ---- the grid and the top row ---- */
    CHECK(fe("grid1", "g1", "--seen-help") == 0);
    ok_run("grid1");
    CHECK(all_expects("grid1"));
    CHECK(fe("grid5", "g5", "--seen-help") == 0);
    ok_run("grid5");
    CHECK(all_expects("grid5"));
    CHECK(fe("grid6", "g6", "--seen-help") == 0);
    ok_run("grid6");
    CHECK(all_expects("grid6"));
    CHECK(fe("grid40", "g40", "--seen-help") == 0);
    ok_run("grid40");
    CHECK(all_expects("grid40"));
    CHECK(has("grid40", "list: 40 games"));
    /* review-ui U4: the band's facts are read only once the pick has rested (gpSP r19: a sixth of a second), one file
     * a frame: no read for a game passed over on the way down, never two in one frame */
    CHECK(!has("grid40", "for Game 16"));
    CHECK(!has("grid40", "for Game 22"));
    CHECK(has("grid40", "for Game 10"));
    CHECK(run("grep 'facts: op at frame' " D "/grid40.log | awk '{print $5}' | sort | uniq -d | grep -q . ") != 0);

    /* ---- every settings tile, and the values after a restart (the program file) ---- */
    new_program("prog_set.tns");
    CHECK(fe("settings", "g1", "--seen-help --program " D "/prog_set.tns") == 0);
    ok_run("settings");
    CHECK(all_expects("settings"));
    CHECK(has("settings", "settings: layout 0 swap 0 frameskip 0 hud 1 sound 2 volume 14 touch 0 peek 0"));
    static const char *const want[] = { "layout=3", "swap=1", "frameskip=2", "hud=0", "sound=0", "volume=12",
                                        "touch_mode=1", "touch_peek=1", "help_seen=1" };
    for (unsigned i = 0; i < sizeof want / sizeof *want; i++) CHECK(prog_has("prog_set.tns", want[i]));
    CHECK(fe("settings2", "g1", "--program " D "/prog_set.tns") == 0);
    ok_run("settings2");
    CHECK(has("settings2", "settings: layout 3 swap 1 frameskip 2 hud 0 sound 0 volume 12 touch 1 peek 1"));
    /* fe/trim: no tile for either; the defaults written as they are: the fast CPU on, on-chip memory On 2 */
    CHECK(prog_has("prog_set.tns", "cpu_jit=1") && prog_has("prog_set.tns", "jit_state=OK") && prog_has("prog_set.tns", "sram=3"));

    /* ---- fe/trim (2026-12-13: the on-chip memory and JIT settings were never turned off, so their switches are
     * gone): no Fast CPU tile, no On-chip memory tile; both on at every start. SETTINGS nine tiles, MORE five without
     * a game (the pictures: build/shots/fejit); a block from an older build with both Off; ESC held; a failed self-test
     * at a game's open; a start that finds the marker not OK (the message once); the start after ---- */
    CHECK(run("mkdir -p build/shots/fejit") == 0);
    new_program("prog_jit.tns");
    CHECK(fej("jit_start", "g1", "--seen-help --program " D "/prog_jit.tns") == 0);
    ok_run("jit_start");
    CHECK(all_expects("jit_start"));
    CHECK(!has("jit_start", "message:"));
    CHECK(has("jit_start", "jit: at the start: cpu_jit 1 marker OK mask -1 esc 0"));
    CHECK(has("jit_start", "sram: at the start: setting 3 seen \"\" esc 0"));
    CHECK(!has("jit_start", "jit: on at the start") && !has("jit_start", "sram: On 2 at the start"));   /* (the defaults) */
    CHECK(!has("jit_start", "self-test mask"));   /* no game: no test (review-fejit 1) */
    CHECK(has("jit_start", "about: fast cpu ON, NOT TESTED YET |  | "));
    CHECK(has("jit_start", "about: on-chip ON, NOT ON THIS MACHINE"));   /* (the PC: 64-bit, nothing mapped) */
    CHECK(prog_has("prog_jit.tns", "cpu_jit=1") && prog_has("prog_jit.tns", "sram=3") && prog_has("prog_jit.tns", "jit_state=OK"));
    /* fe/trim check (c): the pages as drawn, without the tiles (SETTINGS' fourth row and MORE's sixth place empty) */
    CHECK(run("python3 -I " S "tiles_check.py build/shots/fejit/settings_no_cpu_tile.png build/shots/fejit/more_no_sram_tile.png") == 0);
    /* fe/trim check (a): a block from an older build with both tiles Off: both on at the start, said in the log only,
     * written */
    CHECK(plant("prog_jit.tns", "cpu_jit=1", "cpu_jit=0") && plant("prog_jit.tns", "sram=3", "sram=0"));
    CHECK(prog_has("prog_jit.tns", "cpu_jit=0") && prog_has("prog_jit.tns", "sram=0"));
    CHECK(fej("jit_again", "g1", "--seen-help --program " D "/prog_jit.tns") == 0);
    ok_run("jit_again");
    CHECK(all_expects("jit_again"));
    CHECK(!has("jit_again", "message:"));
    CHECK(has("jit_again", "jit: at the start: cpu_jit 0 marker OK mask -1 esc 0"));
    CHECK(has("jit_again", "jit: on at the start (no switch since fe/trim; the settings said cpu_jit 0)"));
    CHECK(has("jit_again", "sram: On 2 at the start (no switch since fe/trim; the settings said 0)"));
    CHECK(has("jit_again", "about: fast cpu ON, NOT TESTED YET"));
    CHECK(has("jit_again", "about: on-chip ON, NOT ON THIS MACHINE"));
    CHECK(prog_has("prog_jit.tns", "cpu_jit=1") && prog_has("prog_jit.tns", "sram=3"));
    /* ESC held at the start: both off for this start, a page each, written as 0 (an older build reading the block keeps
     * them off, as its own ESC did) */
    CHECK(fej("jit_esc", "g1", "--seen-help --program " D "/prog_jit.tns") == 0);
    ok_run("jit_esc");
    CHECK(all_expects("jit_esc"));
    CHECK(has("jit_esc", "jit: switched off: ESC held at the start"));
    CHECK(has("jit_esc", "message: The fast CPU was switched off: ESC was held. Off for this start only."));
    CHECK(has("jit_esc", "message: On-chip memory was switched off: ESC was held. Off for this start only."));
    CHECK(prog_has("prog_jit.tns", "cpu_jit=0") && prog_has("prog_jit.tns", "sram=0") && prog_has("prog_jit.tns", "jit_state=OK"));
    /* the start after, without ESC: both on again, no message */
    CHECK(fej("jit_again2", "g1", "--seen-help --program " D "/prog_jit.tns") == 0);
    ok_run("jit_again2");
    CHECK(!has("jit_again2", "message:"));
    CHECK(has("jit_again2", "jit: on at the start") && has("jit_again2", "sram: On 2 at the start"));
    CHECK(prog_has("prog_jit.tns", "cpu_jit=1") && prog_has("prog_jit.tns", "sram=3"));
    /* the self-test fails (--jit-mask 4) before the first game with it: the game without it, the toast; the mask kept
     * (jamclown, its saves in a folder of their own) */
    CHECK(fej("jit_failed", "jam", "--seen-help --jit-mask 4 --files " D "/files_jit --program " D "/prog_jit.tns") == 0);
    ok_run("jit_failed");
    CHECK(has("jit_failed", "jit: self-test mask 004: the fast cpu stays off"));
    CHECK(has("jit_failed", "osd: FAST CPU OFF: SELF-TEST FAILED, MASK 004"));
    CHECK(has("jit_failed", "jit: the game runs without the fast cpu"));
    CHECK(has("jit_failed", "about: fast cpu OFF, SELF-TEST MASK 004"));
    CHECK(prog_has("prog_jit.tns", "cpu_jit=0") && prog_has("prog_jit.tns", "jit_mask=4"));
    /* a start that finds TESTING (the self-test froze): off for that start, the message once, what it found kept */
    CHECK(plant("prog_jit.tns", "cpu_jit=0", "cpu_jit=1") && plant("prog_jit.tns", "jit_state=OK", "jit_state=TESTING"));
    CHECK(prog_has("prog_jit.tns", "jit_state=TESTING"));
    CHECK(fej("jit_unfinished", "g1", "--seen-help --program " D "/prog_jit.tns") == 0);
    ok_run("jit_unfinished");
    CHECK(all_expects("jit_unfinished"));
    CHECK(has("jit_unfinished", "jit: switched off: the last start did not finish (TESTING)"));
    CHECK(has("jit_unfinished", "message: The fast CPU was switched off The last start with it did not finish. Off for this "
              "start only; holding ESC while ndspire starts also switches it off."));
    CHECK(has("jit_unfinished", "about: fast cpu OFF: A START DID NOT END | NOT ENDED: THE SELF-TEST | "));
    CHECK(!has("jit_unfinished", "self-test mask"));   /* no test: it is off */
    CHECK(prog_has("prog_jit.tns", "cpu_jit=0") && prog_has("prog_jit.tns", "jit_state=OK") &&
          prog_has("prog_jit.tns", "jit_seen=TESTING"));
    /* the start after: no message, on again, the reason dropped */
    CHECK(fej("jit_after", "g1", "--seen-help --program " D "/prog_jit.tns") == 0);
    ok_run("jit_after");
    CHECK(all_expects("jit_after"));
    CHECK(!has("jit_after", "message:"));
    CHECK(has("jit_after", "jit: on at the start (no switch since fe/trim; the settings said cpu_jit 0)"));
    CHECK(prog_has("prog_jit.tns", "cpu_jit=1") && !prog_has("prog_jit.tns", "jit_seen=TESTING"));

    /* ---- CPU SPEED (clockmode.h, gpSP's nspire_clock.c on its fake): the tile's five values, the start with ESC held,
     * the start after a freeze (the marker left), the USB cable (the OS at 288 MHz) ---- */
    CHECK(run("mkdir -p build/shots/clock1 && rm -f " D "/files/nds4nspire_clock.run") == 0);
    new_program("prog_clock.tns");
    CHECK(fec("clock_tile", "g1", "--seen-help --program " D "/prog_clock.tns") == 0);
    ok_run("clock_tile");
    CHECK(all_expects("clock_tile"));
    CHECK(has("clock_tile", "clock: at the start: setting 0 seen \"\" esc 0"));
    CHECK(has("clock_tile", "menu status: 408 MHZ IN GAMES. FREEZE: NORMAL NEXT START."));
    CHECK(has("clock_tile", "menu status: 420 MHZ IN GAMES. FREEZE: NORMAL NEXT START."));
    CHECK(has("clock_tile", "menu status: 432 MHZ IN GAMES. FREEZE: NORMAL NEXT START."));
    CHECK(has("clock_tile", "menu status: NORMAL: THE CALCULATOR"));
    CHECK(has("clock_tile", "about: cpu speed 432 MHZ IN GAMES"));
    CHECK(!has("clock_tile", "444") && !has("clock_tile", "456"));   /* not offered (review 2 of clock1, 8) */
    CHECK(prog_has("prog_clock.tns", "cpu_speed=3"));
    CHECK(!has("clock_tile", "clock fake: the calculator") && !has("clock_tile", "clock: the marker opened"));   /* no game: no switch */
    CHECK(fec("clock_esc", "g1", "--seen-help --program " D "/prog_clock.tns") == 0);
    ok_run("clock_esc");
    CHECK(all_expects("clock_esc"));
    CHECK(has("clock_esc", "message: CPU speed set to normal: ESC was held."));
    CHECK(prog_has("prog_clock.tns", "cpu_speed=0") && prog_has("prog_clock.tns", "cpu_seen=ESC"));
    /* a freeze at 432: the marker (gpSP's two lines) left, the setting 432 in the file */
    CHECK(plant("prog_clock.tns", "cpu_speed=0", "cpu_speed=3"));
    CHECK(run("printf '36\\n/documents/nds/A.nds.tns\\n' > " D "/files/nds4nspire_clock.run") == 0);
    CHECK(fec("clock_froze", "g1", "--seen-help --program " D "/prog_clock.tns") == 0);
    ok_run("clock_froze");
    CHECK(has("clock_froze", "clock: the marker was there (x36, /documents/nds/A.nds.tns): the speed back to normal"));
    CHECK(!has("clock_froze", "message:"));   /* (no page: gpSP's toast comes with the next game) */
    CHECK(has("clock_froze", "about: cpu speed NORMAL: 432 FROZE"));
    CHECK(prog_has("prog_clock.tns", "cpu_speed=0") && prog_has("prog_clock.tns", "cpu_seen=432"));
    CHECK(run("test ! -e " D "/files/nds4nspire_clock.run") == 0);
    CHECK(fec("clock_cable", "g1", "--seen-help --clock-fake cable --program " D "/prog_clock.tns") == 0);
    ok_run("clock_cable");
    CHECK(has("clock_cable", "clock: start: setting 0, raised 0, measured 0 MHz, marker 0 (x0); clock register 18020303 (x24)"));

    /* ---- KEYS ---- */
    new_program("prog_keys.tns");
    CHECK(fe("keys", "g1", "--seen-help --program " D "/prog_keys.tns") == 0);
    ok_run("keys");
    CHECK(all_expects("keys"));
    CHECK(has("keys", "keys: X on 7"));
    CHECK(has("keys", "keys: del clashes with A"));
    CHECK(has("keys", "keys: Y on del"));
    CHECK(has("keys", "keys: L on 9"));
    CHECK(has("keys", "menu status: THE TOUCHPAD IS THE TOUCHSCREEN: PICK A KEY."));
    CHECK(!has("keys", "keys: B on"));
    CHECK(prog_has("prog_keys.tns", "key.10=7"));         /* X: 7 in place of =, nothing second */
    CHECK(prog_has("prog_keys.tns", "key.11=del"));       /* Y on A's key ... */
    CHECK(prog_has("prog_keys.tns", "key.0="));           /* ... and A without it */
    CHECK(prog_has("prog_keys.tns", "key.9=scratch,9"));  /* L: a second key */
    CHECK(prog_has("prog_keys.tns", "key.8="));           /* R cleared */
    CHECK(prog_has("prog_keys.tns", "key.1=var"));        /* B as it was */
    CHECK(fe("keys2", "g1", "--program " D "/prog_keys.tns") == 0);
    ok_run("keys2");
    CHECK(has("keys2", "keys: reset"));
    CHECK(prog_has("prog_keys.tns", "key.0=del") && prog_has("prog_keys.tns", "key.10=cat") &&
          prog_has("prog_keys.tns", "key.11=frac") && prog_has("prog_keys.tns", "key.14==") && prog_has("prog_keys.tns", "key.9=scratch") &&
          prog_has("prog_keys.tns", "key.8=doc"));

    /* ---- the help page: once before the first game, from ABOUT after ---- */
    new_program("prog_help.tns");
    CHECK(fe("help", "jam", "--exact-cpu --program " D "/prog_help.tns") == 0);
    ok_run("help");
    CHECK(all_expects("help"));
    CHECK(has("help", "help page (first run 1)"));
    CHECK(has("help", "open " D "/jam/jamclown.nds.tns"));
    CHECK(prog_has("prog_help.tns", "help_seen=1"));
    CHECK(fe("help2", "jam", "--exact-cpu --program " D "/prog_help.tns") == 0);
    CHECK(!has("help2", "script: FAILED"));
    CHECK(!has("help2", "help page (first run 1)"));
    CHECK(has("help2", "help page (first run 0)"));
    CHECK(has("help2", "open " D "/jam/jamclown.nds.tns"));

    /* ---- fe/polish2: the toasts at the bottom, timed in real time, every layout and the swap (build/shots/polish2) ---- */
    CHECK(run("mkdir -p build/shots/polish2 && : > " D "/toast.log && " NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --files " D "/files_toast --shots "
              "build/shots/polish2 --games " D "/jam --seen-help --log " D "/toast.log --script " S "toast.script >/dev/null 2>&1") == 0);
    CHECK(!has("toast", "script: FAILED") && !has("toast", "ui: text cut short"));
    CHECK(has("toast", "osd: SAVED TO SLOT 1 (1200 ms)") && has("toast", "osd: SLOT 2 (1200 ms)"));
    CHECK(has("toast", "osd: LOADED SLOT 2 (1200 ms)") && has("toast", "osd: SLOT 4 IS EMPTY (3000 ms)"));
    {
        static const char *const shots[] = { "p2_L1_saved", "p2_L1_slot2_replaces", "p2_L1_gone", "p2_L1_swap_saved", "p2_L2_loaded",
                                             "p2_L2_swap_saved", "p2_L3_slot3", "p2_L3_swap_slot4", "p2_L4_notice_empty",
                                             "p2_L4_notice_still", "p2_L4_notice_gone", "p2_L4_swap_slot2", "p2_L4_swap_nohud_loaded" };
        char c[256];
        for (unsigned i = 0; i < sizeof shots / sizeof shots[0]; i++) {
            snprintf(c, sizeof c, "test -s build/shots/polish2/%s.png", shots[i]);
            CHECK(run(c) == 0);
        }
        /* the band at y 216-239: the toast's dark band in the shot with it, the picture's black margin once it is gone
         * (L1); the HUD's band at the top the same in both (never covered) */
        CHECK(run("python3 -I tests/suites/fe_ui/toast_check.py build/shots/polish2") == 0);
    }

    /* ---- SAVES: pictures, save, load, save over, empty slots ---- */
    CHECK(fe("states", "jam", "--seen-help --exact-cpu") == 0);
    ok_run("states");
    CHECK(all_expects("states"));
    CHECK(count("states", "state save slot 2: 0") == 2);
    CHECK(count("states", "state save slot 3: 0") == 2);   /* the menu's, then the S key's (the slot last used) */
    CHECK(has("states", "state load slot 3: 0"));
    CHECK(count("states", "thumbs: slot 2 to " D "/files/jamclown.nds.thm.tns: 0") == 2);
    CHECK(has("states", "osd: SAVED TO SLOT 2"));
    CHECK(has("states", "osd: LOADED SLOT 3"));
    CHECK(has("states", "osd: SAVED TO SLOT 3"));
    CHECK(run("test -s " D "/files/jamclown.nds.st2.tns && test -s " D "/files/jamclown.nds.st3.tns && ! test -e " D
              "/files/jamclown.nds.st1.tns && ! test -e " D "/files/jamclown.nds.st5.tns") == 0);
    /* the pictures' file: slots 2 and 3 used, 1, 4, 5 not; the times; slot 2's state size */
    CHECK(run("python3 -I -c \"import struct,os; d=open('" D "/files/jamclown.nds.thm.tns','rb').read(); "
              "assert len(d)==69216 and d[:8]==b'NDS4THM1'; R=13840; "
              "u=[struct.unpack_from('<I',d,16+i*R)[0] for i in range(5)]; assert u==[0,1,1,0,0], u; "
              "t=[struct.unpack_from('<I',d,20+i*R)[0] for i in range(5)]; assert t[1]>=1795867200 and t[2]>=t[1], t; "
              "sz=struct.unpack_from('<I',d,24+R)[0]; assert sz==os.path.getsize('" D "/files/jamclown.nds.st2.tns')\"") == 0);
    CHECK(run("! ls " D "/files | grep -q -e '[.]tmp$' -e '[.]part$' -e '[.]rollback$'") == 0);

    /* ---- review-ui U2: a failed hotkey save's toast has no picture (a folder with a file in it where the core writes
     * slot 2's .part: the write fails) ---- */
    remove(D "/files/jamclown.nds.st1.tns");
    remove(D "/files/jamclown.nds.st2.tns");
    remove(D "/files/nds4nspire_log.txt.tns");
    CHECK(run("mkdir -p " D "/files/jamclown.nds.st2.tns.part && touch " D "/files/jamclown.nds.st2.tns.part/x") == 0);
    CHECK(fe("statefail", "jam", "--seen-help --exact-cpu") == 0);
    ok_run("statefail");
    CHECK(has("statefail", "osd: SAVED TO SLOT 1"));
    CHECK(has("statefail", "osd: SAVE FAILED. SLOT 2 IS AS IT WAS."));
    CHECK(run("grep -A1 'osd: SAVE FAILED' " D "/statefail.log | grep -q 'osd picture: no'") == 0);
    CHECK(run("python3 " S "state_times.py " D "/files/nds4nspire_log.txt.tns") == 0);
    remove(D "/files/jamclown.nds.st2.tns.part/x");
    rmdir(D "/files/jamclown.nds.st2.tns.part");

    /* ---- USB set-up while in the menus (the fake adapter: SOUND=1 builds) ---- */
    if (sound_build()) {
        CHECK(fe("usb", "g6", "--seen-help") == 0);
        ok_run("usb");
        CHECK(all_expects("usb"));
        CHECK(has("usb", "fake usb: adapter plugged in, 48000 Hz"));
        CHECK(has("usb", "setup -> streaming"));
        CHECK(has("usb", "writes while busy 0"));
        /* (and the facts' reads wait for a quiet USB tree too, though gpSP's rule covers writes only) */
        CHECK(run("awk '/^usb quiet: busy/ {b=1} /^usb quiet: quiet after/ {b=0} b && /facts: op/ {bad=1} END {exit bad}' "
                  D "/usb.log") == 0);
        CHECK(has("usb", "facts: op"));
    }
}
