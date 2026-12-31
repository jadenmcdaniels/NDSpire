/* arm7_fast_input (make test-games, host; fix/touch): the player's input through the ARM7 fast path
 * (src/noods/core/hle/hle_arm7.cpp: the VCount hold, fastKeys, the manual touch poll) reaches the game on the frame it
 * does through the game's own ARM7 code. The referee is the same run with arm7fast=0 (the fast path off, the game's own
 * ARM7 code answers everything): every picture (top and bottom frame hash) of a window around the input is the
 * referee's. Through the PC headless runner (HEADLESS=... another build of it: b3491e8's fails Rhythm Heaven in five
 * configurations, NSMB and Platinum with the key on). The bench ROMs are read in place from
 * $NDSPIRE_GAMES, Rhythm Heaven from SND_GAMES_NEW (a directory, with its '/'), else build/games-new/; a
 * game that is not there is skipped. Nothing is written but under build/tests/arm7_fast_input/ (the logs and two
 * Platinum states).
 *   rhythm    the title's flick (tools/speed/games/rhythm.keys, frames 1000-1010; NSMB's alarm lines 0/65/131/197),
 *             frames 995-1100, with sndhle=0/1/3, sound on and Sound Off (spusilent=1)
 *   nsmb      a touch on "Options" in the Select a Game menu (frames 440-443), frames 430-499
 *   mkds      a touch on OPTIONS in the main menu (frames 700-703; alarm lines 10/75/141/207), frames 690-759
 *   plat-x    X opens the menu (tools/speed/games/plat-bag.keys, 19100-19103: the X/Y word at 0x02FFFFA8), frames
 *             19095-19159, from a state at frame 19050 (made here: plat-walk.keys from boot)
 *   plat-bag  X, A (the Bag), then a touch on its Mail pocket (19220-19223: the manual touch poll), frames
 *             19095-19260
 * Sound on is audio=1 sndhle=3 unless said; each in both keys (Sound Off), and (mix-gate) silent with sndhle=3: the
 * calculator with a USB drive and no adapter. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"

#define OUT "build/tests/arm7_fast_input/"
#define ROMS NDSPIRE_GAMES_DIR
#define BASE "slices=1 jit=1 quiet=1 hash=all"
#define MAXF 20000

static const char *headless(void)
{
    const char *h = getenv("HEADLESS");
    return h && *h ? h : NDSPIRE_BUILD_DIR "/pc/nds4nspire-headless";
}

static const char *games_new(void)
{
    const char *d = getenv("SND_GAMES_NEW");
    return d && *d ? d : "build/games-new/";
}

static int there(const char *rom)
{
    FILE *f = fopen(rom, "rb");
    if (f) fclose(f);
    return f != NULL;
}

/* frame hashes of one run: top and bottom of frame n at [n] */
static unsigned top_ref[MAXF], bot_ref[MAXF], top_fast[MAXF], bot_fast[MAXF];

/* Reads a log's "frame N top=X bottom=Y" lines; returns 1 when its "done frames=N" line came */
static int read_log(const char *path, unsigned frames, unsigned *top, unsigned *bot)
{
    FILE *f = fopen(path, "r");
    char line[1024];
    int done = 0;
    memset(top, 0, MAXF * sizeof *top);
    memset(bot, 0, MAXF * sizeof *bot);
    while (f && fgets(line, sizeof line, f)) {
        unsigned n, t, b;
        if (sscanf(line, "frame %u top=%x bottom=%x", &n, &t, &b) == 3 && n < MAXF) { top[n] = t; bot[n] = b; }
        if (sscanf(line, "done frames=%u", &n) == 1 && n == frames) done = 1;
    }
    if (f) fclose(f);
    return done;
}

/* The referee and the fast path side by side (two processes); returns the first frame in [lo, hi] whose pictures
 * differ, 0 when none does, -1 when a run did not finish */
static int pair(const char *name, const char *rom, unsigned frames, const char *args, int lo, int hi)
{
    char cmd[2048], ref[256], fast[256];
    snprintf(ref, sizeof ref, OUT "%s_ref.log", name);
    snprintf(fast, sizeof fast, OUT "%s_fast.log", name);
    snprintf(cmd, sizeof cmd, "(%s %s %u " BASE " %s arm7fast=0 > %s 2>&1 & %s %s %u " BASE " %s > %s 2>&1 & wait)",
             headless(), rom, frames, args, ref, headless(), rom, frames, args, fast);
    if (system(cmd) != 0) { printf("arm7_fast_input %s: the runs failed: %s\n", name, cmd); return -1; }
    int ok = read_log(ref, frames, top_ref, bot_ref);
    ok &= read_log(fast, frames, top_fast, bot_fast);
    if (!ok) { printf("arm7_fast_input %s: no done line (%s, %s)\n", name, ref, fast); return -1; }
    int first = 0, changes = 0;
    for (int n = lo; n <= hi; n++) {
        if (n > lo && (top_ref[n] != top_ref[n - 1] || bot_ref[n] != bot_ref[n - 1])) changes++;
        if (!first && (top_ref[n] != top_fast[n] || bot_ref[n] != bot_fast[n] || !top_ref[n])) first = n;
    }
    if (first)
        printf("arm7_fast_input %-14s frames %d-%d: differs from the referee from frame %d (the referee's pictures "
               "change %d times)\n", name, lo, hi, first, changes);
    else
        printf("arm7_fast_input %-14s frames %d-%d: every picture the referee's (the referee's pictures change %d "
               "times)\n", name, lo, hi, changes);
    return first;
}

void suite_run(void)
{
    /* (mix-gate: "sil3", silent with the default key: the calculator with a USB drive and no adapter) */
    static const char *keys[3] = { "on", "off", "sil3" };
    static const char *sound[3] = { "audio=1 sndhle=3", "spusilent=1", "spusilent=1 sndhle=3" };
    char rom[512], args[1024], name[64];
    if (system("mkdir -p " OUT) != 0) { CHECK(0); return; }

    /* Rhythm Heaven: the flick, sndhle 0/1/3 x sound on / Sound Off */
    snprintf(rom, sizeof rom, "%srhythm.nds", games_new());
    if (there(rom)) {
        static const char *cfg[6][2] = {
            { "rhythm-on3", "audio=1 sndhle=3" }, { "rhythm-on1", "audio=1 sndhle=1" }, { "rhythm-on0", "audio=1 sndhle=0" },
            { "rhythm-off3", "spusilent=1 sndhle=3" }, { "rhythm-off1", "spusilent=1 sndhle=1" },
            { "rhythm-off0", "spusilent=1 sndhle=0" } };
        for (int i = 0; i < 6; i++) {
            snprintf(args, sizeof args, "args=tools/speed/games/rhythm.keys %s", cfg[i][1]);
            CHECK_EQ_U32(pair(cfg[i][0], rom, 1101, args, 995, 1100), 0);
        }
    } else printf("arm7_fast_input rhythm: %s not there, skipped\n", rom);

    /* NSMB and MKDS: a menu touch on the bottom screen */
    for (int k = 0; k < 3; k++) {
        if (there(ROMS "nsmb.nds")) {
            snprintf(name, sizeof name, "nsmb-%s", keys[k]);
            snprintf(args, sizeof args, "keys=440-443:touch/150/170 %s", sound[k]);
            CHECK_EQ_U32(pair(name, ROMS "nsmb.nds", 500, args, 430, 499), 0);
        }
        if (there(ROMS "mkds.nds")) {
            snprintf(name, sizeof name, "mkds-%s", keys[k]);
            snprintf(args, sizeof args, "keys=700-703:touch/200/163 %s", sound[k]);
            CHECK_EQ_U32(pair(name, ROMS "mkds.nds", 760, args, 690, 759), 0);
        }
    }

    /* Platinum: X (the menu), then the Bag's touch screen, from a state at frame 19050 made in the same key */
    if (there(ROMS "platinum.nds")) {
        for (int k = 0; k < 3; k++) {
            char cmd[1024];
            snprintf(cmd, sizeof cmd, "%s " ROMS "platinum.nds 19051 slices=1 jit=1 quiet=1 %s "
                     "args=tools/speed/games/plat-walk.keys savestate=19050:" OUT "plat-%s.state > " OUT
                     "plat-boot-%s.log 2>&1", headless(), sound[k], keys[k], keys[k]);
            CHECK(system(cmd) == 0);
            snprintf(name, sizeof name, "plat-x-%s", keys[k]);
            snprintf(args, sizeof args, "loadstate=" OUT "plat-%s.state args=tools/speed/games/plat-bag.keys %s",
                     keys[k], sound[k]);
            CHECK_EQ_U32(pair(name, ROMS "platinum.nds", 19160, args, 19095, 19159), 0);
            snprintf(name, sizeof name, "plat-bag-%s", keys[k]);
            snprintf(args, sizeof args, "loadstate=" OUT "plat-%s.state "
                     "keys=19100-19103:x,19140-19143:a,19220-19223:touch/194/139 %s", keys[k], sound[k]);
            CHECK_EQ_U32(pair(name, ROMS "platinum.nds", 19261, args, 19095, 19260), 0);
        }
    }
}
