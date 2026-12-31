/* noods_audio_games (make test-games): sound of the three bench games (your own dumps) on the PC build, read in place. Each game runs
 * twice through the headless runner with audio=1 and its key script (tests/suites/noods_games/*.keys): the PCM hash and
 * frame count must be identical (deterministic), the PCM must swing (not silence), the stereo frame count must be the
 * scheduler's (floor((N-1)*560190 + 192*2130) / 1024), and the picture hash must equal the run without audio. */
#include <stdio.h>
#include <string.h>
#include "check.h"

static const struct { const char *name; unsigned frames; } games[] = {
    { "nsmb", 1100 }, { "mkds", 1100 }, { "platinum", 1300 }
};

static int run(const char *g, unsigned frames, int audio, char *pic, char *aud, unsigned *nframes, int *swing)
{
    char cmd[512], line[256];
    snprintf(cmd, sizeof cmd, NDSPIRE_BUILD_DIR "/pc/nds4nspire-headless " NDSPIRE_GAMES_DIR "%s.nds %u "
             "args=tests/suites/noods_games/%s.keys quiet=1 %s 2>/dev/null", g, frames, g,
             audio ? "wav=build/tests/noods_audio_games.wav" : "");
    FILE *p = popen(cmd, "r");
    int ok = 0;
    pic[0] = aud[0] = 0;
    *nframes = 0;
    while (p && fgets(line, sizeof line, p)) {
        char *a = strstr(line, "all=");
        if (strncmp(line, "done ", 5) || !a) continue;
        sscanf(a, "all=%15s", pic);
        char *u = strstr(line, "audio=");
        if (u) sscanf(u, "audio=%15s frames=%u", aud, nframes);
        ok = 1;
    }
    if (p) pclose(p);
    *swing = 0;
    if (audio) {
        FILE *w = fopen("build/tests/noods_audio_games.wav", "rb");
        if (w) {
            int16_t mn = 32767, mx = -32768, s[2048];
            fseek(w, 44, SEEK_SET);
            size_t n;
            while ((n = fread(s, 2, 2048, w)) > 0)
                for (size_t i = 0; i < n; i++) { if (s[i] < mn) mn = s[i]; if (s[i] > mx) mx = s[i]; }
            fclose(w);
            *swing = mx - mn;
        }
    }
    return ok;
}

void suite_run(void)
{
    for (unsigned g = 0; g < 3; g++) {
        char pic1[16], aud1[16], pic2[16], aud2[16], pic0[16], none[16];
        unsigned n1, n2, n0;
        int sw1, sw2, sw0;
        CHECK(run(games[g].name, games[g].frames, 1, pic1, aud1, &n1, &sw1));
        CHECK(run(games[g].name, games[g].frames, 1, pic2, aud2, &n2, &sw2));
        CHECK(run(games[g].name, games[g].frames, 0, pic0, none, &n0, &sw0));
        CHECK(!strcmp(aud1, aud2));
        CHECK_EQ_U32(n1, n2);
        CHECK(!strcmp(pic1, pic0));
        CHECK(!strcmp(pic1, pic2));
        CHECK(sw1 > 4000);
        unsigned want = (unsigned) (((unsigned long long) (games[g].frames - 1) * 560190ull + 192ull * 355 * 6) / 1024);
        CHECK(n1 + 1 >= want && n1 <= want + 1);
        CHECK(n0 == 0);
    }
}
