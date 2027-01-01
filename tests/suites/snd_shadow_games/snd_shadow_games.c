/* snd_shadow_games (make test-games, host): the audible ARM7 sound-driver HLE (src/noods/core/hle/snd_drv.cpp,
 * hle_arm7.cpp) on the three games through the PC headless runner (HEADLESS=... another build of it; the ROMs read
 * in place, WAVs and states only under build/tests/snd_shadow_games/).
 *   shadow   sndshadow=1: the real driver plays; a second SndDrv gets the same command lists at the same driver
 *            iterations and its register writes (SOUNDxCNT, SAD, TMR, PNT, LEN, SOUNDCNT, SNDCAPxCNT, DAD, LEN) and
 *            shared-work words are compared with the real driver's, iteration by iteration (snd_shadow.cpp). From
 *            boot through the bench window of each game (Platinum: the walking route, NSMB: 1-1, MKDS: Figure-8):
 *            no mismatch of any kind, the driver's fingerprint is the one hle_arm7.cpp k_snd_known lists.
 *   play     sndhle=1 (the key on): the HLE engages, never hands back, the real ARM7 runs under half of its
 *            instructions, the level of the PCM is within 10% of the real driver's; NSMB: every frame's two
 *            pictures are the real driver's run's but for at most 2 boot frames (the ARM7 fast path's boot, as
 *            with Sound Off: frame 21). MKDS's count is printed, not checked: the fast path's IRQ gating and
 *            timer scaling move its menus and race start by frames, as they do with Sound Off (DEVNOTES).
 *   mode3    integ/r3: sndhle=3 (the calculator's default) on NSMB and MKDS: every frame's pictures and the PCM are
 *            mode 1's (these known drivers, no handoff in mode 1)
 *   setup    integ/r3: the shadow runs' census of SETUP_CHANNEL_PCM (formats, loop modes): what strict mode lets through
 *   v14      a state saved while the HLE plays carries version 14; loaded, the PCM to the end is sample for sample
 *            the unbroken run's
 *   keyoff   that state loaded with the key off: the real driver takes over (one handoff), sound goes on
 *   v13      a state saved with the key off (version 13) loaded with the key on: the real driver goes on, sample
 *            for sample the unbroken key-off run (the HLE does not take a running driver over)
 *   unknown  sndforget=1 (a driver k_snd_known does not list): the HLE never engages, the real driver plays; the
 *            PCM, every frame's pictures and the state are the key-off run's (integ/r2 review 4)
 *   fail     sndfail=N: the HLE's Nth periodic iteration refuses: one handoff, the game runs on with sound
 *   strict   sndunseen=ITEM (strict mode with one item the gate did compare taken out of SndDrv::k_seen): the
 *            game's first use of it after the engage is refused before it runs: one handoff, the sound goes on; and
 *            the shadow runs' "snd_strict" line: no never-compared item came up in these windows (else the table is
 *            stale: widen it, snd_drv.cpp k_seen)
 *   defer    integ/r2: the key on, spudefer=32 (spu-late's default) against spudefer=0 (one SPU event a sample), from
 *            boot for at least 3,000 frames (Platinum: through the bench walk): the same PCM byte for byte, the same
 *            pictures every frame, the same state at the end (snd_hle.cpp sndHleSpuSync: the samples due before the
 *            HLE's register accesses, whichever way they were left) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"

#define ROMS NDSPIRE_GAMES_DIR
#define OUT "build/tests/snd_shadow_games/"
#define BASE "slices=1 jit=1 quiet=1 audio=1"   /* (hash=all prints every frame even so) */

static const char *headless(void)
{
    const char *h = getenv("HEADLESS");
    return h && *h ? h : NDSPIRE_BUILD_DIR "/pc/nds4nspire-headless";
}

struct result {
    int done;
    char all[16], top[16];
    unsigned long long insns7;
    /* "sndhle ..." */
    unsigned engaged, periodic, wake, lists, fail, failinfo, handoffs, unknown, phased, stuck, spusync;
    unsigned resume_wait, resumed, resume_at;   /* (sound/resume) */
    /* "snd_strict ..." */
    int strict;
    unsigned covered;
    char unseen[1024];
    /* "snd_shadow ..." */
    int shadow;
    unsigned hash, iters, wperiodic, writes_real, writes_hle, bad_iters, mismatches, sfail;
    char kinds[256];
    /* "snd_census setup ..." (integ/r3): SETUP_CHANNEL_PCM's formats and loop modes */
    int setup;
    unsigned sfmt[4], sloop[4];
};

/* frames: with hash=all among the args, every "frame N top= bottom=" line goes to that file */
static int run_to(const char *args, unsigned frames, struct result *r, const char *frames_path)
{
    char cmd[1280], line[2048];
    memset(r, 0, sizeof *r);
    snprintf(cmd, sizeof cmd, "%s %s 2>&1", headless(), args);
    FILE *p = popen(cmd, "r"), *fr = frames_path ? fopen(frames_path, "w") : NULL;
    while (p && fgets(line, sizeof line, p)) {
        unsigned n;
        char *a;
        if (!strncmp(line, "frame ", 6)) { if (fr) fputs(line, fr); continue; }
        if (sscanf(line, "done frames=%u", &n) == 1 && n == frames) {
            r->done = 1;
            if ((a = strstr(line, "all=")) != NULL) sscanf(a, "all=%15s", r->all);
            if ((a = strstr(line, "top=")) != NULL) sscanf(a, "top=%15s", r->top);
        }
        if (!strncmp(line, "cpu: block", 10) && (a = strstr(line, "insns7 ")) != NULL) r->insns7 = strtoull(a + 7, 0, 10);
        if (!strncmp(line, "sndhle ", 7))
            sscanf(line, "sndhle engaged=%u periodic=%u wake=%u lists=%u fail=%u:%x handoffs=%u unknown_driver=%u",
                   &r->engaged, &r->periodic, &r->wake, &r->lists, &r->fail, &r->failinfo, &r->handoffs, &r->unknown);
        if (!strncmp(line, "sndhle ", 7) && (a = strstr(line, " phased=")) != NULL) sscanf(a, " phased=%u stuck=%u spusync=%u", &r->phased, &r->stuck, &r->spusync);
        if (!strncmp(line, "sndhle ", 7) && (a = strstr(line, " resume_wait=")) != NULL)
            sscanf(a, " resume_wait=%u resumed=%u resume_at=%u", &r->resume_wait, &r->resumed, &r->resume_at);
        if (!strncmp(line, "snd_strict unseen", 17)) { snprintf(r->unseen, sizeof r->unseen, "%s", line + 17); r->unseen[strcspn(r->unseen, "\n")] = 0; }
        if (sscanf(line, "snd_strict covered=%u", &r->covered) == 1) r->strict = 1;
        if (!strncmp(line, "snd_shadow driver=sdk", 21)) {
            int dbsq0;
            unsigned wake, lists, first, mt, mv, info, at;
            r->shadow = sscanf(line, "snd_shadow driver=sdk hash=%x dbsq0=%d iters=%u periodic=%u wake=%u lists=%u writes_real=%u "
                               "writes_hle=%u bad_iters=%u first_bad=%u mismatches=%u max_tmr=%u max_vol=%u fail=%u:%x@%u",
                               &r->hash, &dbsq0, &r->iters, &r->wperiodic, &wake, &lists, &r->writes_real, &r->writes_hle,
                               &r->bad_iters, &first, &r->mismatches, &mt, &mv, &r->sfail, &info, &at) >= 14;
        }
        if (!strncmp(line, "snd_census setup ", 17))
            r->setup = sscanf(line, "snd_census setup pcm8=%u pcm16=%u adpcm=%u fmt3=%u loop0=%u loop1=%u loop2=%u loop3=%u",
                              &r->sfmt[0], &r->sfmt[1], &r->sfmt[2], &r->sfmt[3], &r->sloop[0], &r->sloop[1], &r->sloop[2],
                              &r->sloop[3]) == 8;
        if (!strncmp(line, "snd_shadow kinds", 16)) { snprintf(r->kinds, sizeof r->kinds, "%s", line + 16); r->kinds[strcspn(r->kinds, "\n")] = 0; }
    }
    if (fr) fclose(fr);
    if (!p || pclose(p) != 0) r->done = 0;
    if (!r->done) printf("snd_shadow_games: no done line from: %s\n", cmd);
    return r->done;
}
static int run(const char *args, unsigned frames, struct result *r) { return run_to(args, frames, r, NULL); }

/* The frames whose hash lines differ between two runs' frame files; first: the first such frame (-1: none). */
static unsigned frame_diffs(const char *pa, const char *pb, unsigned *total, int *first)
{
    FILE *a = fopen(pa, "r"), *b = fopen(pb, "r");
    char la[256], lb[256];
    unsigned n = 0;
    *total = 0;
    *first = -1;
    while (a && b && fgets(la, sizeof la, a) && fgets(lb, sizeof lb, b)) {
        if (strcmp(la, lb)) { if (!n) sscanf(la, "frame %d", first); n++; }
        (*total)++;
    }
    if (a) fclose(a);
    if (b) fclose(b);
    return n;
}

/* mean |sample| of the last `secs` seconds of a 32728 Hz stereo s16 WAV (all of it: secs = 0) */
static unsigned wav_level(const char *path, unsigned secs)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long size = ftell(f), from = 44;
    if (secs && size - 44 > (long) secs * 32728 * 4) from = size - (long) secs * 32728 * 4;
    fseek(f, from, SEEK_SET);
    short buf[4096];
    unsigned long long sum = 0, n = 0;
    size_t got;
    while ((got = fread(buf, 2, 4096, f)) > 0)
        for (size_t i = 0; i < got; i++) { sum += (unsigned) (buf[i] < 0 ? -buf[i] : buf[i]); n++; }
    fclose(f);
    return n ? (unsigned) (sum / n) : 0;
}

/* Seconds of `run` that are silent where `real` plays: mean |sample| under a quarter of the real run's in a second
 * whose real level is above 800 (snd-hle2 2: a handoff from a refusal inside a sequence once dropped the tune and
 * left 3.7 s of silence; the level of the last 5 s did not show it) */
static unsigned wav_gaps(const char *real, const char *run)
{
    FILE *a = fopen(real, "rb"), *b = fopen(run, "rb");
    unsigned gaps = 0;
    static short ba[32728 * 2], bb[32728 * 2];
    if (a && b) {
        /* (sound/resume: a shorter run, from a load, lines up with the end of `real`) */
        fseek(a, 0, SEEK_END);
        fseek(b, 0, SEEK_END);
        long la = ftell(a), lb = ftell(b);
        fseek(a, la > lb ? la - lb + 44 : 44, SEEK_SET);
        fseek(b, 44, SEEK_SET);
        for (;;) {
            size_t na = fread(ba, 4, 32728, a), nb = fread(bb, 4, 32728, b);
            if (na < 32728 || nb < 32728) break;
            unsigned long long sa = 0, sb = 0;
            for (size_t i = 0; i < 2 * 32728; i++) {
                sa += (unsigned) (ba[i] < 0 ? -ba[i] : ba[i]);
                sb += (unsigned) (bb[i] < 0 ? -bb[i] : bb[i]);
            }
            sa /= 2 * 32728;
            sb /= 2 * 32728;
            if (sa > 800 && sb * 4 < sa) gaps++;
        }
    }
    if (a) fclose(a);
    if (b) fclose(b);
    return gaps;
}

/* snd-hle2 3: how many samples `run`'s sound lags `real`'s (positive: later): the median over the seconds 2 to
 * `last_sec` (at most 40) where `real`'s left channel is above 800, each searched within +-64 samples (least sum of
 * |difference|). 82b2356 started the HLE's iterations one period after its engage: NSMB 30, MKDS 13-17 samples late;
 * on the real driver's grid: 0 +-2 (MKDS -4 to 0 by second). 1000: no such second. */
static int wav_lag(const char *real, const char *run, unsigned last_sec)
{
    enum { S = 32728, M = 64 };
    static short a[S * 2], b[(S + 2 * M) * 2];
    FILE *fa = fopen(real, "rb"), *fb = fopen(run, "rb");
    int lags[40], n = 0;
    for (unsigned sec = 2; fa && fb && sec < last_sec && sec < 40; sec++) {
        fseek(fa, 44 + (long) sec * S * 4, SEEK_SET);
        fseek(fb, 44 + ((long) sec * S - M) * 4, SEEK_SET);
        if (fread(a, 4, S, fa) != S || fread(b, 4, S + 2 * M, fb) != S + 2 * M) break;
        unsigned long long level = 0, least = ~0ull;
        for (int i = 0; i < S; i++) level += (unsigned) (a[2 * i] < 0 ? -a[2 * i] : a[2 * i]);
        if (level / S <= 800) continue;
        int best = 0;
        for (int lag = -M; lag <= M; lag++) {
            unsigned long long d = 0;
            for (int i = 0; i < S; i++) {
                int x = a[2 * i] - b[2 * (i + M + lag)];
                d += (unsigned) (x < 0 ? -x : x);
            }
            if (d < least) { least = d; best = lag; }
        }
        int j = n++;
        for (; j > 0 && lags[j - 1] > best; j--) lags[j] = lags[j - 1];
        lags[j] = best;
    }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    return n ? lags[n / 2] : 1000;
}

/* The samples of `part` (a run from a state) are the last ones of `whole` (the unbroken run): 1, and their count. */
static int wav_tail_same(const char *whole, const char *part, unsigned long *samples)
{
    FILE *a = fopen(whole, "rb"), *b = fopen(part, "rb");
    int same = 0;
    *samples = 0;
    if (a && b) {
        fseek(a, 0, SEEK_END);
        fseek(b, 0, SEEK_END);
        long na = ftell(a) - 44, nb = ftell(b) - 44;
        if (nb > 0 && na >= nb) {
            static unsigned char x[1 << 16], y[1 << 16];
            fseek(a, 44 + na - nb, SEEK_SET);
            fseek(b, 44, SEEK_SET);
            same = 1;
            size_t got;
            while (same && (got = fread(y, 1, sizeof y, b)) > 0)
                same = fread(x, 1, got, a) == got && !memcmp(x, y, got);
            *samples = (unsigned long) nb / 4;
        }
    }
    if (a) fclose(a);
    if (b) fclose(b);
    return same;
}

/* (sound/resume) the stereo samples `part` (a run from a load) has the same as the end of `whole` from its start on */
static unsigned long wav_tail_lead(const char *whole, const char *part)
{
    FILE *a = fopen(whole, "rb"), *b = fopen(part, "rb");
    unsigned long n = 0;
    if (a && b) {
        fseek(a, 0, SEEK_END);
        fseek(b, 0, SEEK_END);
        long na = ftell(a) - 44, nb = ftell(b) - 44;
        if (nb > 0 && na >= nb) {
            uint32_t x, y;
            fseek(a, 44 + na - nb, SEEK_SET);
            fseek(b, 44, SEEK_SET);
            while (fread(&x, 4, 1, a) == 1 && fread(&y, 4, 1, b) == 1 && x == y) n++;
        }
    }
    if (a) fclose(a);
    if (b) fclose(b);
    return n;
}

static int same_file(const char *a, const char *b)
{
    FILE *x = fopen(a, "rb"), *y = fopen(b, "rb");
    int same = x && y;
    static unsigned char bx[1 << 16], by[1 << 16];
    while (same) {
        size_t na = fread(bx, 1, sizeof bx, x), nb = fread(by, 1, sizeof by, y);
        if (na != nb || memcmp(bx, by, na)) same = 0;
        if (!na) break;
    }
    if (x) fclose(x);
    if (y) fclose(y);
    return same;
}

static unsigned state_version(const char *path)
{
    unsigned char h[8] = { 0 };
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t got = fread(h, 1, 8, f);
    fclose(f);
    return got == 8 ? h[4] | (unsigned) h[5] << 8 | (unsigned) h[6] << 16 | (unsigned) h[7] << 24 : 0;
}

void suite_run(void)
{
    /* the bench windows' ends and keys (tools/calib/run.sh), the fingerprints of hle_arm7.cpp k_snd_known */
    static const struct { const char *name, *keys; unsigned frames, hash, min_iters; int full; } games[3] = {
        { "nsmb", "tools/speed/games/nsmb.keys", 3700, 0xF6C22F9Eu, 11000, 1 },
        { "mkds", "tools/speed/games/mkds.keys", 2460, 0x89E715AAu, 7000, 0 },
        { "platinum", "tools/speed/games/plat-walk.keys", 19460, 0xA48B281Cu, 60000, 0 },
    };
    char args[1024], wa[256], wb[256], wr[256], s14[256], s13[256], fa[256], fb[256];
    struct result r, real, hle;
    if (system("mkdir -p " OUT) != 0) { CHECK(0); return; }
    for (int g = 0; g < 3; g++) {
        const char *n = games[g].name;
        unsigned frames = games[g].frames;

        /* shadow */
        snprintf(args, sizeof args, ROMS "%s.nds %u args=%s " BASE " sndshadow=1", n, frames, games[g].keys);
        CHECK(run(args, frames, &r));
        printf("snd_shadow_games %s shadow: hash %08x, %u iterations (%u periodic), writes %u real / %u hle, %u bad iterations, "
               "%u mismatches%s%s\n", n, r.hash, r.iters, r.wperiodic, r.writes_real, r.writes_hle, r.bad_iters, r.mismatches,
               r.kinds[0] ? ":" : "", r.kinds);
        CHECK(r.shadow);
        CHECK_EQ_U32(r.hash, games[g].hash);
        CHECK(r.iters >= games[g].min_iters);
        CHECK(r.writes_real > 20000);
        CHECK_EQ_U32(r.writes_hle, r.writes_real);
        CHECK_EQ_U32(r.bad_iters, 0);
        CHECK_EQ_U32(r.mismatches, 0);
        CHECK_EQ_U32(r.sfail, 0);
        printf("snd_shadow_games %s strict: never-compared items met %u:%s\n", n, r.covered, r.unseen);
        CHECK(r.strict);
        CHECK_EQ_U32(r.covered, 0);
        /* (integ/r3) the channel set-up path's census: compared with 0 mismatches above, it is what strict mode lets
         * through (snd_drv.cpp k_seen: PCM16, loop mode 1); each game used it */
        printf("snd_shadow_games %s setup: SETUP_CHANNEL_PCM pcm8 %u pcm16 %u adpcm %u fmt3 %u; loop modes %u %u %u %u\n", n,
               r.sfmt[0], r.sfmt[1], r.sfmt[2], r.sfmt[3], r.sloop[0], r.sloop[1], r.sloop[2], r.sloop[3]);
        CHECK(r.setup);
        CHECK(r.sfmt[1] >= 2 && r.sloop[1] == r.sfmt[1]);
        if (g == 2) continue; /* (Platinum's 19,460 frames once: the HLE playing is the two shorter games') */

        /* play: the real driver, the HLE, the Sound Off HLE's pictures */
        unsigned at = frames - 700;
        snprintf(wr, sizeof wr, OUT "%s_real.wav", n);
        snprintf(s13, sizeof s13, OUT "%s_v13.state", n);
        snprintf(args, sizeof args, ROMS "%s.nds %u args=%s " BASE " sndhle=0 hash=all savestate=%u:%s wav=%s", n, frames, games[g].keys, at, s13, wr);
        snprintf(fa, sizeof fa, OUT "%s_real.frames", n);
        CHECK(run_to(args, frames, &real, fa));
        snprintf(wa, sizeof wa, OUT "%s_hle.wav", n);
        snprintf(s14, sizeof s14, OUT "%s_v14.state", n);
        snprintf(args, sizeof args, ROMS "%s.nds %u args=%s " BASE " sndhle=1 hash=all savestate=%u:%s wav=%s", n, frames, games[g].keys, at, s14, wa);
        snprintf(fb, sizeof fb, OUT "%s_hle.frames", n);
        CHECK(run_to(args, frames, &hle, fb));
        unsigned lr = wav_level(wr, 0), lh = wav_level(wa, 0);
        printf("snd_shadow_games %s play: engaged %u, %u periodic + %u wake iterations, %u lists, handoffs %u, fail %u; ARM7 "
               "instructions %llu (HLE) / %llu (real); mean |sample| %u (HLE) / %u (real)\n", n, hle.engaged, hle.periodic,
               hle.wake, hle.lists, hle.handoffs, hle.fail, hle.insns7, real.insns7, lh, lr);
        /* (snd-hle2 2, at 82b2356's driver timing: MKDS's key-on race met the prefix a1, one strict handoff; on the
         * real driver's grid (snd-hle2 3) the race is another again and meets no unseen item to frame 6,000) */
        CHECK_EQ_U32(hle.engaged, 1);
        CHECK_EQ_U32(hle.handoffs, 0);
        CHECK_EQ_U32(hle.fail, 0);
        CHECK_EQ_U32(hle.unknown, 0);
        CHECK(hle.periodic > frames * 3);
        CHECK(real.insns7 > 0 && hle.insns7 * 2 < real.insns7);
        CHECK(lr > 100 && lh * 10 > lr * 9 && lh * 10 < lr * 11);
        CHECK_EQ_U32(real.engaged + real.periodic + real.handoffs, 0);
        /* the first iteration on the real driver's grid (snd_hle.cpp realPhase); MKDS: before its race (frame 1,651) */
        int lag = wav_lag(wr, wa, games[g].full ? frames / 60 : 25);
        printf("snd_shadow_games %s play: the HLE's sound lags the real driver's by %d samples; phased %u\n", n, lag,
               hle.phased);
        CHECK(lag >= -2 && lag <= 2);
        CHECK_EQ_U32(hle.phased, 1);
        CHECK_EQ_U32(hle.stuck, 0);
        unsigned ftotal, fdiff;
        int ffirst;
        fdiff = frame_diffs(fa, fb, &ftotal, &ffirst);
        printf("snd_shadow_games %s play: %u of %u frames differ from the real driver's run (first: %d)\n", n, fdiff, ftotal, ffirst);
        CHECK_EQ_U32(ftotal, frames);
        if (games[g].full) { /* (MKDS: the ARM7 fast path moves its menus and race start by frames, as with Sound Off) */
            CHECK(fdiff <= 2 && ffirst < 600);
            CHECK(!strcmp(real.top, hle.top));
        }
        /* (integ/r3) mode 3, the calculator's default (any recognised driver, every implemented path), on these
         * known drivers with no handoff in mode 1: every frame's pictures and the PCM byte for byte mode 1's */
        {
            struct result m3;
            char w3[256], f3[256];
            snprintf(w3, sizeof w3, OUT "%s_mode3.wav", n);
            snprintf(f3, sizeof f3, OUT "%s_mode3.frames", n);
            snprintf(args, sizeof args, ROMS "%s.nds %u args=%s " BASE " sndhle=3 hash=all wav=%s", n, frames, games[g].keys, w3);
            CHECK(run_to(args, frames, &m3, f3));
            unsigned t3;
            int first3;
            unsigned d3 = frame_diffs(fb, f3, &t3, &first3);
            int same_pcm = same_file(wa, w3);
            printf("snd_shadow_games %s mode 3: engaged %u, handoffs %u, periodic %u (mode 1: %u); %u of %u frames differ from "
                   "mode 1's; PCM %s\n", n, m3.engaged, m3.handoffs, m3.periodic, hle.periodic, d3, t3, same_pcm ? "the same" : "DIFFERS");
            CHECK_EQ_U32(m3.engaged, 1);
            CHECK_EQ_U32(m3.handoffs, 0);
            CHECK_EQ_U32(m3.periodic, hle.periodic);
            CHECK_EQ_U32(t3, frames);
            CHECK_EQ_U32(d3, 0);
            CHECK(same_pcm);
        }
        if (!games[g].full) continue;

        /* v12 */
        unsigned long same_n;
        CHECK_EQ_U32(state_version(s14), 14);
        CHECK_EQ_U32(state_version(s13), 13);
        snprintf(wb, sizeof wb, OUT "%s_v12.wav", n);
        snprintf(args, sizeof args, ROMS "%s.nds %u args=%s " BASE " sndhle=1 loadstate=%s wav=%s", n, frames, games[g].keys, s14, wb);
        CHECK(run(args, frames, &r));
        int same = wav_tail_same(wa, wb, &same_n);
        printf("snd_shadow_games %s v14: %lu samples after the load %s the unbroken run's; %u periodic iterations, handoffs %u\n",
               n, same_n, same ? "are" : "ARE NOT", r.periodic, r.handoffs);
        CHECK(same && same_n > 300000);
        CHECK(r.periodic > 2000);
        CHECK_EQ_U32(r.handoffs + r.fail, 0);
        CHECK(!strcmp(r.top, hle.top));

        /* keyoff */
        snprintf(wb, sizeof wb, OUT "%s_keyoff.wav", n);
        snprintf(args, sizeof args, ROMS "%s.nds %u args=%s " BASE " sndhle=0 loadstate=%s wav=%s", n, frames, games[g].keys, s14, wb);
        CHECK(run(args, frames, &r));
        unsigned lk = wav_level(wb, 5), lr5 = wav_level(wr, 5);
        printf("snd_shadow_games %s keyoff: handoffs %u, periodic %u; last 5 s mean |sample| %u (real driver unbroken: %u)\n",
               n, r.handoffs, r.periodic, lk, lr5);
        CHECK_EQ_U32(r.handoffs, 1);
        CHECK_EQ_U32(r.periodic, 0);
        CHECK(lk * 4 > lr5 * 3 && lk * 3 < lr5 * 4); /* (before the lock masks went to the real driver: a twelfth) */
        CHECK(!strcmp(r.top, hle.top));

        /* v11 */
        snprintf(wb, sizeof wb, OUT "%s_v11.wav", n);
        snprintf(args, sizeof args, ROMS "%s.nds %u args=%s " BASE " sndhle=1 loadstate=%s wav=%s", n, frames, games[g].keys, s13, wb);
        CHECK(run(args, frames, &r));
        same = wav_tail_same(wr, wb, &same_n);
        /* (sound/resume) the real driver plays (the fast path off: the key-off run's samples) until it is idle, then
         * the HLE engages: the samples to the engage's frame are the key-off run's, the level after it the real
         * driver's, no second of silence, no handoff (before, the real driver kept the sound for the session) */
        unsigned long lead = wav_tail_lead(wr, wb);
        unsigned lv = wav_level(wb, 5), gaps = wav_gaps(wr, wb);
        printf("snd_shadow_games %s v13: %lu samples after the load %s the unbroken key-off run's, the first %lu the same; "
               "waited %u, engaged %u (resumed %u at frame %u, %u after the load), periodic %u, handoffs %u; last 5 s mean "
               "|sample| %u (key off: %u), %u silent seconds\n", n, same_n, same ? "are" : "ARE NOT", lead, r.resume_wait,
               r.engaged, r.resumed, r.resume_at, r.resume_at - at, r.periodic, r.handoffs, lv, lr5, gaps);
        CHECK_EQ_U32(r.resume_wait, 1);
        CHECK_EQ_U32(r.handoffs + r.fail, 0);
        if (!r.resumed) {
            CHECK(same && same_n > 300000);
            CHECK_EQ_U32(r.engaged + r.periodic, 0);
        } else {
            CHECK_EQ_U32(r.engaged, 1);
            CHECK(r.resume_at > at && r.resume_at < frames);
            CHECK(lead >= (unsigned long) (r.resume_at - at - 1) * 547u);   /* (32,728 Hz / 59.83 frames a second) */
            CHECK(r.periodic > (frames - r.resume_at) * 3);
            CHECK(lv * 10 > lr5 * 9 && lv * 10 < lr5 * 11);
            CHECK_EQ_U32(gaps, 0);
        }

        /* unknown */
        snprintf(wb, sizeof wb, OUT "%s_unknown.wav", n);
        {
            char su[256], fu[256];
            snprintf(su, sizeof su, OUT "%s_unknown.state", n);
            snprintf(fu, sizeof fu, OUT "%s_unknown.frames", n);
            snprintf(args, sizeof args, ROMS "%s.nds %u args=%s " BASE " sndhle=1 sndforget=1 hash=all savestate=%u:%s wav=%s", n,
                     frames, games[g].keys, at, su, wb);
            CHECK(run_to(args, frames, &r, fu));
            /* integ/r2 review 4: a driver the HLE does not know runs exactly as with the key off (the fast path stays
             * off with sound on until a known driver's SND_Init, and a driver it does not know never turns it on) */
            unsigned ut, ud;
            int uf;
            ud = frame_diffs(fa, fu, &ut, &uf);
            int uw = same_file(wr, wb), us = same_file(s13, su);
            printf("snd_shadow_games %s unknown: against the key off: PCM %s, %u of %u frames differ (first %d), state at %u %s\n",
                   n, uw ? "identical" : "DIFFERS", ud, ut, uf, at, us ? "identical" : "DIFFERS");
            CHECK(uw);
            CHECK(us);
            CHECK_EQ_U32(ud, 0);
            CHECK_EQ_U32(ut, frames);
        }
        lk = wav_level(wb, 0);
        printf("snd_shadow_games %s unknown: unknown_driver %u, engaged %u, periodic %u; ARM7 instructions %llu (real: %llu); "
               "mean |sample| %u (real %u)\n", n, r.unknown, r.engaged, r.periodic, r.insns7, real.insns7, lk, lr);
        CHECK_EQ_U32(r.unknown, 1);
        CHECK_EQ_U32(r.engaged + r.periodic, 0);
        CHECK(r.insns7 * 10 > real.insns7 * 9);
        CHECK(lk * 10 > lr * 9 && lk * 10 < lr * 11);
        CHECK(!strcmp(r.top, hle.top));

        /* fail */
        snprintf(wb, sizeof wb, OUT "%s_fail.wav", n);
        snprintf(args, sizeof args, ROMS "%s.nds %u args=%s " BASE " sndhle=1 sndfail=%u wav=%s", n, frames, games[g].keys, at * 3, wb);
        CHECK(run(args, frames, &r));
        lk = wav_level(wb, 5);
        printf("snd_shadow_games %s fail: handoffs %u, fail %u, periodic %u; last 5 s mean |sample| %u (real driver unbroken: %u)\n",
               n, r.handoffs, r.fail, r.periodic, lk, lr5);
        CHECK_EQ_U32(r.handoffs, 1);
        CHECK_EQ_U32(r.fail, 5);
        CHECK_EQ_U32(r.periodic, at * 3);
        CHECK(lk * 4 > lr5 * 3 && lk * 3 < lr5 * 4); /* (before the lock masks went to the real driver: a twelfth) */
        CHECK_EQ_U32(wav_gaps(wr, wb), 0);
        CHECK(!strcmp(r.top, hle.top));

        /* strict: commands (PLAYER_PARAM: in the engage's own list; TRACK_PARAM), a sequence byte (c1, track
         * volume), a wave format (ADPCM) taken out of the table: each is refused once, where the game first uses it
         * after the engage */
        /* (integ/r3) and SETUP_CHANNEL_PCM's format (f1: PCM16) and loop mode (l1): refused at the engage, where the
         * game's own channel set-up list is the first to come */
        static const struct { const char *item; unsigned info; } items[6] = {
            { "c6", 0x01000006u }, { "c7", 0x01000007u }, { "sc1", 0x020000C1u }, { "w2", 0x04000002u },
            { "f1", 0x07000001u }, { "l1", 0x06000001u } };
        for (int i = 0; i < 6; i++) {
            snprintf(wb, sizeof wb, OUT "%s_strict_%s.wav", n, items[i].item);
            snprintf(args, sizeof args, ROMS "%s.nds %u args=%s " BASE " sndhle=1 sndunseen=%s wav=%s", n, frames,
                     games[g].keys, items[i].item, wb);
            CHECK(run(args, frames, &r));
            lk = wav_level(wb, 5);
            unsigned gaps = wav_gaps(wr, wb);
            printf("snd_shadow_games %s strict %s: engaged %u, handoffs %u, fail %u:%08x, periodic %u; last 5 s mean |sample| "
                   "%u (real driver unbroken: %u); silent seconds %u\n", n, items[i].item, r.engaged, r.handoffs, r.fail,
                   r.failinfo, r.periodic, lk, lr5, gaps);
            CHECK_EQ_U32(gaps, 0);
            CHECK_EQ_U32(r.engaged, 1);
            CHECK_EQ_U32(r.handoffs, 1);
            CHECK_EQ_U32(r.fail, 6);
            CHECK_EQ_U32(r.failinfo, items[i].info);
            CHECK(r.periodic < hle.periodic);
            CHECK(lk * 4 > lr5 * 3 && lk * 3 < lr5 * 4);
        }
    }
    /* defer (integ/r2): spudefer=32 against spudefer=0 with the key on, from boot */
    static const unsigned dframes[3] = { 3700, 3000, 19460 };
    for (int g = 0; g < 3; g++) {
        const char *n = games[g].name;
        struct result d[2];
        char w[2][256], st[2][256], fr[2][256];
        for (int k = 0; k < 2; k++) {
            const char *v = k ? "0" : "32";
            snprintf(w[k], sizeof w[k], OUT "%s_defer%s.wav", n, v);
            snprintf(st[k], sizeof st[k], OUT "%s_defer%s.state", n, v);
            snprintf(fr[k], sizeof fr[k], OUT "%s_defer%s.frames", n, v);
            snprintf(args, sizeof args, ROMS "%s.nds %u args=%s " BASE " sndhle=1 spudefer=%s hash=all savestate=%u:%s wav=%s",
                     n, dframes[g], games[g].keys, v, dframes[g] - 1, st[k], w[k]);
            CHECK(run_to(args, dframes[g], &d[k], fr[k]));
        }
        unsigned ftotal, fdiff;
        int ffirst;
        fdiff = frame_diffs(fr[0], fr[1], &ftotal, &ffirst);
        int wsame = same_file(w[0], w[1]), ssame = same_file(st[0], st[1]);
        printf("snd_shadow_games %s defer: spudefer=32 against 0, key on, %u frames from boot: PCM %s, %u of %u frames "
               "differ, end state %s; engaged %u/%u, handoffs %u/%u, samples run ahead by the HLE's sync %u/%u\n", n,
               dframes[g], wsame ? "identical" : "DIFFERS", fdiff, ftotal, ssame ? "identical" : "DIFFERS", d[0].engaged,
               d[1].engaged, d[0].handoffs, d[1].handoffs, d[0].spusync, d[1].spusync);
        CHECK(wsame);
        CHECK(ssame);
        CHECK_EQ_U32(fdiff, 0);
        CHECK_EQ_U32(ftotal, dframes[g]);
        CHECK_EQ_U32(d[0].engaged, 1);
        CHECK_EQ_U32(d[1].engaged, 1);
        CHECK_EQ_U32(d[0].handoffs + d[1].handoffs, 0);
    }
}
