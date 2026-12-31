/* arm7_fast_games (make test-games, host): the silent ARM7 fast path (src/noods/core/hle/hle_arm7.cpp) on the three
 * games, through the PC headless runner (HEADLESS=... another build of it; the ROMs read in place, the WAVs and
 * states under build/tests/arm7_fast_games/):
 *   unmute   muted boot with the HLE answering the sound lists, nds_core_spu_silent(0) at frame 1200 (spumix=):
 *            the real ARM7 takes over (the HLE's players started again on it), the game runs on to frame 1800 and
 *            its sound comes out (mean |sample| of the 10 s after the switch, and of its last 5 s, over 100)
 *   stateup  a state saved muted with the HLE engaged (frame 1200), loaded with sound (wav=): sound comes out
 *   mute     sound from boot, nds_core_spu_silent(1) at frame 1200 (spumute=, the calculator's Sound Off): the
 *            real driver keeps playing on an ARM7 that is not slowed: its instructions in frames 1201-1800 with
 *            arm7fast=1 are at least half those with arm7fast=0
 *   statedn  a state saved with sound (frame 1200) loaded muted: the same ARM7 check
 *   v10      that state in the layout before version 13 (stateold=1) with its version word set to 10 (the format before
 *            the A7S2 trailer, which it does not carry) loads and runs the same frames
 *   v12      the same for a state saved while the audible HLE plays (sndhle=3), whose A7S3 trailer comes with it: a
 *            version 12 in that layout and this build's 14 run on to the same frames and the same sound */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"

#define ROMS NDSPIRE_GAMES_DIR
#define OUT "build/tests/arm7_fast_games/"
#define BASE "slices=1 jit=1 quiet=1"

static const char *headless(void)
{
    const char *h = getenv("HEADLESS");
    return h && *h ? h : NDSPIRE_BUILD_DIR "/pc/nds4nspire-headless";
}

/* Runs the headless; returns 1 when its "done frames=N" line came. insns7: the "cpu: block" line's ARM7 count. */
static char last_all[16];   /* the last run's "done ... all=" frame hash */
static int run(const char *args, unsigned frames, unsigned long long *insns7)
{
    char cmd[1024], line[1024];
    snprintf(cmd, sizeof cmd, "%s %s 2>&1", headless(), args);
    FILE *p = popen(cmd, "r");
    int done = 0;
    if (insns7) *insns7 = 0;
    last_all[0] = 0;
    while (p && fgets(line, sizeof line, p)) {
        unsigned n;
        char *a = strstr(line, "all=");
        if (sscanf(line, "done frames=%u", &n) == 1 && n == frames) { done = 1; if (a) sscanf(a, "all=%15s", last_all); }
        char *c = strstr(line, "insns7 ");
        if (insns7 && !strncmp(line, "cpu: block", 10) && c) *insns7 = strtoull(c + 7, 0, 10);
    }
    if (!p || pclose(p) != 0) done = 0;
    if (!done) printf("arm7_fast_games: no done line from: %s\n", cmd);
    return done;
}

/* mean |sample| of a 32728 Hz stereo s16 WAV from second `from` on (all of it: from = 0) */
static unsigned wav_level(const char *path, unsigned from)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 44 + (long) from * 32728 * 4, SEEK_SET);
    short buf[4096];
    unsigned long long sum = 0, n = 0;
    size_t got;
    while ((got = fread(buf, 2, 4096, f)) > 0)
        for (size_t i = 0; i < got; i++) { sum += (unsigned) (buf[i] < 0 ? -buf[i] : buf[i]); n++; }
    fclose(f);
    return n ? (unsigned) (sum / n) : 0;
}

static unsigned version_of(const char *state)
{
    unsigned char h[8] = { 0 };
    FILE *f = fopen(state, "rb");
    size_t n = f ? fread(h, 1, 8, f) : 0;
    if (f) fclose(f);
    return n == 8 && !memcmp(h, "NOOD", 4) ? h[4] : 0;
}

static int same_file(const char *a, const char *b)
{
    char cmd[600];
    snprintf(cmd, sizeof cmd, "cmp -s %s %s", a, b);
    return system(cmd) == 0;
}

void suite_run(void)
{
    static const char *games[3] = { "platinum", "nsmb", "mkds" };
    char args[768], wav[256], st[256];
    if (system("mkdir -p " OUT) != 0) { CHECK(0); return; }
    for (int g = 0; g < 3; g++) {
        const char *n = games[g];
        unsigned lvl, tail;
        unsigned long long i0, i1;

        /* unmute */
        snprintf(wav, sizeof wav, OUT "%s_unmute.wav", n);
        snprintf(args, sizeof args, ROMS "%s.nds 1800 " BASE " spusilent=1 arm7fast=1 spumix=1200 wav=%s", n, wav);
        CHECK(run(args, 1800, 0));
        lvl = wav_level(wav, 0);
        tail = wav_level(wav, 5);
        printf("arm7_fast_games %s unmute: mean |sample| %u, last 5 s %u\n", n, lvl, tail);
        CHECK(lvl > 100);
        CHECK(tail > 100);

        /* stateup */
        snprintf(st, sizeof st, OUT "%s_muted.state", n);
        snprintf(args, sizeof args, ROMS "%s.nds 1201 " BASE " spusilent=1 arm7fast=1 savestate=1200:%s", n, st);
        CHECK(run(args, 1201, 0));
        snprintf(wav, sizeof wav, OUT "%s_stateup.wav", n);
        snprintf(args, sizeof args, ROMS "%s.nds 1800 " BASE " arm7fast=1 loadstate=%s wav=%s", n, st, wav);
        CHECK(run(args, 1800, 0));
        lvl = wav_level(wav, 0);
        printf("arm7_fast_games %s stateup: mean |sample| %u\n", n, lvl);
        CHECK(lvl > 100);

        /* mute (the counts are whole runs: the first 1200 frames, the same in both, are taken off) */
        unsigned long long ic;
        snprintf(args, sizeof args, ROMS "%s.nds 1200 " BASE " audio=1 arm7fast=0", n);
        CHECK(run(args, 1200, &ic));
        snprintf(args, sizeof args, ROMS "%s.nds 1800 " BASE " audio=1 arm7fast=1 spumute=1200", n);
        CHECK(run(args, 1800, &i1));
        snprintf(args, sizeof args, ROMS "%s.nds 1800 " BASE " audio=1 arm7fast=0 spumute=1200", n);
        CHECK(run(args, 1800, &i0));
        i1 = i1 > ic ? i1 - ic : 0;
        i0 = i0 > ic ? i0 - ic : 0;
        printf("arm7_fast_games %s mute: ARM7 instructions %llu (arm7fast=1) / %llu (arm7fast=0)\n", n, i1, i0);
        CHECK(i0 > 0 && i1 * 2 >= i0);

        /* statedn */
        snprintf(st, sizeof st, OUT "%s_audio.state", n);
        snprintf(args, sizeof args, ROMS "%s.nds 1201 " BASE " audio=1 arm7fast=1 savestate=1200:%s", n, st);
        CHECK(run(args, 1201, 0));
        snprintf(args, sizeof args, ROMS "%s.nds 1800 " BASE " spusilent=1 arm7fast=1 loadstate=%s", n, st);
        CHECK(run(args, 1800, &i1));
        snprintf(args, sizeof args, ROMS "%s.nds 1800 " BASE " spusilent=1 arm7fast=0 loadstate=%s", n, st);
        CHECK(run(args, 1800, &i0));
        printf("arm7_fast_games %s statedn: ARM7 instructions %llu (arm7fast=1) / %llu (arm7fast=0)\n", n, i1, i0);
        CHECK(i0 > 0 && i1 * 2 >= i0);

        /* v10 */
        char want_all[16], old[256], v10[256];
        snprintf(old, sizeof old, OUT "%s_old.state", n);
        snprintf(args, sizeof args, ROMS "%s.nds 1201 " BASE " audio=1 arm7fast=1 stateold=1 savestate=1200:%s", n, old);
        CHECK(run(args, 1201, 0));
        snprintf(args, sizeof args, ROMS "%s.nds 1500 " BASE " audio=1 loadstate=%s", n, st);
        CHECK(run(args, 1500, 0));
        memcpy(want_all, last_all, sizeof want_all);
        snprintf(v10, sizeof v10, OUT "%s_v10.state", n);
        FILE *in = fopen(old, "rb"), *out = fopen(v10, "wb");
        CHECK(in && out);
        if (in && out) {
            static unsigned char buf[1 << 16];
            size_t got, total = 0;
            while ((got = fread(buf, 1, sizeof buf, in)) > 0) {
                if (total == 0 && got >= 8) { CHECK_EQ_U32(buf[4], 11); buf[4] = 10; buf[5] = buf[6] = buf[7] = 0; }
                fwrite(buf, 1, got, out);
                total += got;
            }
        }
        if (in) fclose(in);
        if (out) fclose(out);
        snprintf(args, sizeof args, ROMS "%s.nds 1500 " BASE " audio=1 loadstate=%s", n, v10);
        CHECK(run(args, 1500, 0));
        CHECK(want_all[0] && !strcmp(last_all, want_all));

        /* v12 */
        char wav2[2][256];
        for (int k = 0; k < 2; k++) {
            snprintf(st, sizeof st, OUT "%s_%s.state", n, k ? "v14" : "v12");
            snprintf(args, sizeof args, ROMS "%s.nds 1201 " BASE " audio=1 sndhle=3 stateold=%d savestate=1200:%s", n, !k, st);
            CHECK(run(args, 1201, 0));
            CHECK_EQ_U32(version_of(st), k ? 14 : 12);
            snprintf(wav2[k], sizeof wav2[k], OUT "%s_%s.wav", n, k ? "v14" : "v12");
            snprintf(args, sizeof args, ROMS "%s.nds 1500 " BASE " sndhle=3 loadstate=%s wav=%s", n, st, wav2[k]);
            CHECK(run(args, 1500, 0));
            if (!k) memcpy(want_all, last_all, sizeof want_all);
        }
        CHECK(want_all[0] && !strcmp(last_all, want_all));
        CHECK(wav_level(wav2[0], 0) > 100 && same_file(wav2[0], wav2[1]));
    }
}
