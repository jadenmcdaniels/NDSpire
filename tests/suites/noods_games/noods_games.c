/* noods_games (make test-games): the three bench games (your own dumps) boot on the PC build with the key scripts and their
 * internal RGB6 frames at MEASURE-1 and FRAMES-1 hash identically to unmodified NooDS's frames
 * (ref_frames.txt, made from nds-nspire's pc_f*.ppm by tools/noods/ref_hashes.py). DESIGN.md 13 WI-2 gate (a).
 * The arm-qemu half is tools/noods/gate_arm.sh (minutes under qemu). The same frames drawn with the fast 3D
 * rasteriser (r3d=fast) against their own goldens, ref_frames_fast.txt (docs/GOLDEN.md; ref_frames_half.txt, half-line
 * 3D's, went with the mode on 2026-12-06, DEVNOTES "3D detail removed"). */
#include <stdio.h>
#include <string.h>
#include "check.h"

static const struct { const char *name; unsigned frames, a, b; } scenes[] = {
    { "mkds", 2460, 2159, 2459 }, { "nsmb", 3700, 3399, 3699 }, { "platinum", 19360, 19059, 19359 }
};

static int golden(const char *ref, const char *name, unsigned frame, char *out, size_t n)
{
    FILE *f = fopen(ref, "r");
    char line[128], nm[32];
    unsigned fr;
    if (!f) return 0;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "%31s %u", nm, &fr) == 2 && !strcmp(nm, name) && fr == frame) {
            fclose(f);
            snprintf(out, n, "%s", strchr(strchr(line, ' ') + 1, ' ') + 1);
            out[strcspn(out, "\n")] = 0;
            return 1;
        }
    fclose(f);
    return 0;
}

void suite_run(void)
{
    static const char *const refs[2] = { "tests/suites/noods_games/ref_frames.txt", "tests/suites/noods_games/ref_frames_fast.txt" };
    static const char *const modeArgs[2] = { "", "_fast r3d=fast" };
    for (unsigned m = 0; m < 2; m++)
    for (unsigned s = 0; s < 3; s++) {
        char cmd[512], line[256], want[64];
        snprintf(cmd, sizeof cmd, NDSPIRE_BUILD_DIR "/pc/nds4nspire-headless " NDSPIRE_GAMES_DIR "%s.nds %u "
                 "args=tests/suites/noods_games/%s.keys dump=%u+%u out=build/tests/%s%s 2>/dev/null",
                 scenes[s].name, scenes[s].frames, scenes[s].name, scenes[s].a, scenes[s].b, scenes[s].name,
                 modeArgs[m]);
        FILE *p = popen(cmd, "r");
        int seen = 0;
        while (p && fgets(line, sizeof line, p)) {
            unsigned fr;
            char got[64];
            if (sscanf(line, "frame %u %63[^\n]", &fr, got) != 2) continue;
            CHECK(golden(refs[m], scenes[s].name, fr, want, sizeof want));
            CHECK(!strcmp(got, want));
            seen++;
        }
        if (p) pclose(p);
        CHECK_EQ_U32(seen, 2);
    }
}
