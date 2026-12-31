/* spu_pcm_games (make test-games, host): the PC build's PCM and frame hashes against NooDS's own mixer's, recorded
 * before the fast mixer (tests/suites/spu_mix/pcm_ref.txt): the three games from boot through their bench windows
 * with the noods_games key scripts and 1,500 frames of every homebrew ROM, audio=1. Read in place. The sample-by-
 * sample comparison with channel states is tools/audio/spu_check.sh (the SPU=check build). */
#include <stdio.h>
#include <string.h>
#include "check.h"

void suite_run(void)
{
    FILE *f = fopen("tests/suites/spu_mix/pcm_ref.txt", "r");
    CHECK(f != NULL);
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char name[64], rom[128], keys[128], all[16], aud[16];
        unsigned frames, sframes;
        if (line[0] == '#' || sscanf(line, "%63s %127s %u %127s %15s %15s %u", name, rom, &frames, keys, all, aud,
                &sframes) != 7) continue;
        char cmd[640], out[256];
        /* "games/NAME" is a game dump under NDSPIRE_GAMES, any other name a homebrew ROM under NDSPIRE_TESTROMS */
        int game = !strncmp(rom, "games/", 6);
        snprintf(cmd, sizeof cmd, NDSPIRE_BUILD_DIR "/pc/nds4nspire-headless %s%s %u %s%s quiet=1 "
                 "audio=1 2>/dev/null", game ? NDSPIRE_GAMES_DIR : NDSPIRE_TESTROMS_DIR, game ? rom + 6 : rom, frames, strcmp(keys, "-") ? "args=" : "", strcmp(keys, "-") ? keys : "");
        FILE *p = popen(cmd, "r");
        char got_all[16] = "", got_aud[16] = "";
        unsigned got_frames = 0;
        while (p && fgets(out, sizeof out, p)) {
            char *a = strstr(out, "all="), *u = strstr(out, "audio=");
            if (strncmp(out, "done ", 5) || !a || !u) continue;
            sscanf(a, "all=%15s", got_all);
            sscanf(u, "audio=%15s frames=%u", got_aud, &got_frames);
        }
        if (p) pclose(p);
        CHECK(!strcmp(got_all, all));
        CHECK(!strcmp(got_aud, aud));
        CHECK_EQ_U32(got_frames, sframes);
        if (strcmp(got_all, all) || strcmp(got_aud, aud))
            printf("spu_pcm_games %s: all=%s audio=%s, want all=%s audio=%s\n", name, got_all, got_aud, all, aud);
    }
    fclose(f);
}
