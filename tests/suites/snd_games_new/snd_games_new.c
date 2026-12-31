/* snd_games_new (make test-games, host): the audible ARM7 sound-driver HLE (src/noods/core/hle/snd_drv.cpp,
 * snd_hle.cpp) on four games beyond the bench three, through the PC headless runner (HEADLESS=... another build of
 * it). The ROMs are read in place from SND_GAMES_NEW (a directory, with its '/'), else
 * build/games-new/; a game that is not there is skipped. Nothing is written but under build/tests/snd_games_new/.
 *   shadow   sndshadow=1 over the game's key script (tools/speed/games/NAME.keys, 6,000 frames): the driver is
 *            recognised (its fingerprint), and SndDrv's register writes are the real driver's, write for write, in
 *            every iteration (snd_shadow.cpp; snd-games: the lists as the ARM7 received them; Golden Sun with
 *            SND_SHADOW_SEQ_NOW). Every iteration SndDrv's whole SNDi_Work image (channels, players, tracks,
 *            alarms) equals the real driver's (image_bad_iters 0). Resident Evil and Rhythm Heaven send
 *            READ_DRIVER_INFO (command 33) from their second list on: (sound/r4) SndDrv answers it, and its
 *            SNDDriverInfo blocks are the real driver's, word for word (the OSAlarm parts, the ARM7 OS's, read
 *            through; snd_shadow.cpp compareInfo)
 *   play     sndhle=3 on all four: Golden Sun: Dark Dawn (its SND_LockChannel form: sndLockVars, its dispatch form),
 *            The World Ends with You (its first interval tick 6.75 periods after the engage: sndTickIn), Resident
 *            Evil and Rhythm Heaven (command 33: sndInfoScan): the HLE engages, never hands back, starts on the real
 *            driver's grid (phased), leaves no channel playing that nobody holds
 *   silent   (mix-gate) the same with spusilent=1 (no USB audio adapter, or Sound Off): the HLE engages as with sound;
 *            Resident Evil and Rhythm Heaven too (command 33 answered silent: snd_hle.cpp sndHleInfo)
 *   off/on   (mix-gate) sound on, the core silent from 2,000 to 2,500 (Sound Off, or an adapter pulled and back): the
 *            HLE keeps the sound, no handoff */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"

#define OUT "build/tests/snd_games_new/"
#define BASE "slices=1 jit=1 quiet=1 audio=1"

static const char *headless(void)
{
    const char *h = getenv("HEADLESS");
    return h && *h ? h : NDSPIRE_BUILD_DIR "/pc/nds4nspire-headless";
}

static const char *games_dir(void)
{
    const char *d = getenv("SND_GAMES_NEW");
    return d && *d ? d : "build/games-new/";
}

struct result {
    int done, shadow;
    unsigned engaged, periodic, fail, failinfo, handoffs, unknown, phased, stuck;
    unsigned hash, iters, writes_real, writes_hle, bad_iters, mismatches, sfail, sinfo, info_lists;
    int info_line;
    unsigned long long blocks, words, img_iters, img_bad;
};

static int run(const char *env, const char *args, unsigned frames, struct result *r)
{
    char cmd[1280], line[2048];
    memset(r, 0, sizeof *r);
    snprintf(cmd, sizeof cmd, "%s%s %s 2>&1", env, headless(), args);
    FILE *p = popen(cmd, "r");
    while (p && fgets(line, sizeof line, p)) {
        unsigned n, w, l;
        char *a;
        if (sscanf(line, "done frames=%u", &n) == 1 && n == frames) r->done = 1;
        if (!strncmp(line, "sndhle ", 7))
            sscanf(line, "sndhle engaged=%u periodic=%u wake=%u lists=%u fail=%u:%x handoffs=%u unknown_driver=%u",
                   &r->engaged, &r->periodic, &w, &l, &r->fail, &r->failinfo, &r->handoffs, &r->unknown);
        if (!strncmp(line, "sndhle ", 7) && (a = strstr(line, " phased=")) != NULL) sscanf(a, " phased=%u stuck=%u", &r->phased, &r->stuck);
        if (!strncmp(line, "snd_shadow driver=sdk", 21)) {
            int dbsq0;
            unsigned per, wake, lists, first, mt, mv, at;
            r->shadow = sscanf(line, "snd_shadow driver=sdk hash=%x dbsq0=%d iters=%u periodic=%u wake=%u lists=%u writes_real=%u "
                               "writes_hle=%u bad_iters=%u first_bad=%u mismatches=%u max_tmr=%u max_vol=%u fail=%u:%x@%u",
                               &r->hash, &dbsq0, &r->iters, &per, &wake, &lists, &r->writes_real, &r->writes_hle,
                               &r->bad_iters, &first, &r->mismatches, &mt, &mv, &r->sfail, &r->sinfo, &at) >= 15;
        }
        sscanf(line, "snd_shadow read_driver_info lists=%u", &r->info_lists);
        if (!strncmp(line, "snd_shadow info ", 16)) {
            char *b = strstr(line, " blocks="), *i = strstr(line, " image_iters=");
            r->info_line = b && i && sscanf(b, " blocks=%llu words=%llu", &r->blocks, &r->words) == 2 &&
                           sscanf(i, " image_iters=%llu image_bad_iters=%llu", &r->img_iters, &r->img_bad) == 2;
        }
    }
    if (!p || pclose(p) != 0) r->done = 0;
    if (!r->done) printf("snd_games_new: no done line from: %s\n", cmd);
    return r->done;
}

void suite_run(void)
{
    /* info: READ_DRIVER_INFO in every list after SND_Init's; play: the HLE plays it (sndhle=3) */
    /* seqnow: the shadow replays SND_SeqMain at its entry (SND_SHADOW_SEQ_NOW, snd_shadow.cpp: Golden Sun clears a
     * bank's wave-archive link after the real driver's read and before the default replay's) */
    static const struct { const char *name; unsigned hash, min_iters, min_writes; int info, play, seqnow; } games[4] = {
        { "goldensun", 0x155703C1u, 19000, 40000, 0, 1, 1 },
        { "re", 0x89E715AAu, 19000, 1200, 1, 1, 0 },
        { "rhythm", 0xA48B281Cu, 19000, 30000, 1, 1, 0 },
        { "twewy", 0xA48B281Cu, 19000, 500, 0, 1, 0 },
    };
    const unsigned frames = 6000;
    char args[1024], rom[512];
    struct result r;
    int ran = 0;
    if (system("mkdir -p " OUT) != 0) { CHECK(0); return; }
    for (int g = 0; g < 4; g++) {
        const char *n = games[g].name;
        snprintf(rom, sizeof rom, "%s%s.nds", games_dir(), n);
        FILE *f = fopen(rom, "rb");
        if (!f) { printf("snd_games_new %s: %s not there, skipped\n", n, rom); continue; }
        fclose(f);
        ran++;

        snprintf(args, sizeof args, "%s %u args=tools/speed/games/%s.keys " BASE " sndshadow=1", rom, frames, n);
        CHECK(run(games[g].seqnow ? "SND_SHADOW_SEQ_NOW=1 " : "", args, frames, &r));
        printf("snd_games_new %s shadow: hash %08x, %u iterations, writes %u real / %u hle, %u bad iterations, %u mismatches, "
               "fail %u:%x, info blocks %llu (%llu words), image %llu iterations %llu bad\n", n, r.hash, r.iters,
               r.writes_real, r.writes_hle, r.bad_iters, r.mismatches, r.sfail, r.sinfo, r.blocks, r.words, r.img_iters,
               r.img_bad);
        CHECK(r.shadow);
        CHECK_EQ_U32(r.hash, games[g].hash);
        CHECK(r.iters >= games[g].min_iters);
        CHECK(r.writes_real >= games[g].min_writes);
        CHECK_EQ_U32(r.writes_hle, r.writes_real);
        CHECK_EQ_U32(r.bad_iters, 0);
        CHECK_EQ_U32(r.mismatches, 0);
        CHECK_EQ_U32(r.sfail, 0);
        CHECK_EQ_U32(r.info_lists, 0);
        CHECK(r.info_line);
        CHECK(r.img_iters == r.iters);
        CHECK(r.img_bad == 0);
        if (games[g].info) CHECK(r.blocks > 1000 && r.words == r.blocks * 1050u);
        else CHECK(r.blocks == 0);

        snprintf(args, sizeof args, "%s %u args=tools/speed/games/%s.keys " BASE " sndhle=3", rom, frames, n);
        CHECK(run("", args, frames, &r));
        printf("snd_games_new %s play: engaged %u, periodic %u, handoffs %u, fail %u:%x, unknown %u, phased %u, stuck %u\n", n,
               r.engaged, r.periodic, r.handoffs, r.fail, r.failinfo, r.unknown, r.phased, r.stuck);
        CHECK_EQ_U32(r.unknown, 0);
        CHECK_EQ_U32(r.handoffs, 0);
        CHECK_EQ_U32(r.fail, 0);
        CHECK_EQ_U32(r.stuck, 0);
        if (games[g].play) {
            CHECK_EQ_U32(r.engaged, 1);
            CHECK_EQ_U32(r.phased, 1);
            CHECK(r.periodic > frames * 3);
        }
        else CHECK_EQ_U32(r.engaged + r.periodic, 0);

        /* mix-gate: silent (the core mixes nothing: no USB audio adapter, or Sound Off) with the same key: the new driver
         * engages as with sound (before: Resident Evil and Rhythm Heaven, whose lists hold command 33, never engaged
         * silent and the game's own ARM7 driver ran for the session) */
        snprintf(args, sizeof args, "%s %u args=tools/speed/games/%s.keys " BASE " spusilent=1 sndhle=3", rom, frames, n);
        CHECK(run("", args, frames, &r));
        printf("snd_games_new %s silent: engaged %u, periodic %u, handoffs %u, fail %u:%x, unknown %u, phased %u, stuck %u\n",
               n, r.engaged, r.periodic, r.handoffs, r.fail, r.failinfo, r.unknown, r.phased, r.stuck);
        CHECK_EQ_U32(r.unknown, 0);
        CHECK_EQ_U32(r.handoffs, 0);
        CHECK_EQ_U32(r.fail, 0);
        CHECK_EQ_U32(r.stuck, 0);
        if (games[g].play) {
            CHECK_EQ_U32(r.engaged, 1);
            CHECK_EQ_U32(r.phased, 1);
            CHECK(r.periodic > frames * 3);
        }

        /* mix-gate: sound on, Sound Off at 2,000 (the core silent), on again at 2,500: the new driver keeps the sound,
         * no handoff (before: Resident Evil's and Rhythm Heaven's first list with command 33 after the switch was
         * unknown, a handoff to their own driver for the session) */
        snprintf(args, sizeof args, "%s %u args=tools/speed/games/%s.keys " BASE " sndhle=3 spumute=2000 spumix=2500", rom,
                 frames, n);
        CHECK(run("", args, frames, &r));
        printf("snd_games_new %s off/on: engaged %u, periodic %u, handoffs %u, fail %u:%x, unknown %u\n", n, r.engaged,
               r.periodic, r.handoffs, r.fail, r.failinfo, r.unknown);
        CHECK_EQ_U32(r.handoffs, 0);
        CHECK_EQ_U32(r.fail, 0);
        if (games[g].play) {
            CHECK_EQ_U32(r.engaged, 1);
            CHECK(r.periodic > frames * 3);
        }
    }
    printf("snd_games_new: %d of 4 games there (%s)\n", ran, games_dir());
}
