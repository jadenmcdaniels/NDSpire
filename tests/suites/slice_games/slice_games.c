/* slice_games (make test-games): the slice-mode goldens (M3c-2, slices=1 with the default quantum; docs/GOLDEN.md
 * "Slice mode"). The three bench games (your own dumps) with the noods_games key scripts, frames MEASURE-1 and FRAMES-1, and the eight
 * homebrew ROMs with the tools/speed/scenes.txt key scripts, last frame, on the PC build; hashes in slice_frames.txt.
 * Exact mode's goldens (noods_games, ref_frames.txt) are untouched by slice mode. Each scene runs twice: loose=0, the
 * exact slice timing (names as they were), and loose=1, dec11's loose timing, the calculator's default (core.cpp
 * nds_loose; names NAME_loose). Regenerate after a deliberate change:
 * SLICE_GOLDEN_WRITE=1 build/tests/host/slice_games/slice_games > tests/suites/slice_games/slice_frames.txt */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"

#define G NDSPIRE_TESTROMS_DIR
static const struct { const char *name, *rom; unsigned frames, a, b; const char *args; } scenes[] = {
    { "mkds", NDSPIRE_GAMES_DIR "mkds.nds", 2460, 2159, 2459, "args=tests/suites/noods_games/mkds.keys" },
    { "nsmb", NDSPIRE_GAMES_DIR "nsmb.nds", 3700, 3399, 3699, "args=tests/suites/noods_games/nsmb.keys" },
    { "platinum", NDSPIRE_GAMES_DIR "platinum.nds", 19360, 19059, 19359, "args=tests/suites/noods_games/platinum.keys" },
    { "rockwrestler", G "rockwrestler.nds", 1000, 999, 999, "" },
    { "jamclown", G "jamclown.nds", 1000, 999, 999, "keys=200-204:touch/216/94,240-244:touch/40/94,280-284:touch/128/94,320-324:touch/216/94,360-364:touch/40/94,400-404:touch/128/94,440-444:touch/216/94,480-484:touch/40/94,520-524:touch/128/94,560-564:touch/216/94,600-604:touch/40/94,640-644:touch/128/94,680-684:touch/216/94" },
    { "delve", G "delve.nds", 1300, 1299, 1299, "keys=200-205:start,300-305:a,400-405:a,500-505:a,600-605:a,700-760:right,760-820:down,820-880:left,880-940:up,940-1000:right,1000-1004:a,1050-1110:down,1110-1170:right,1170-1230:up,1230-1290:left,1290-1294:a" },
    { "spirits_ds", G "spirits_ds.nds", 1700, 1699, 1699, "keys=700-705:a,800-805:a,900-905:a,1000-1005:a,1100-1105:a,1200-1205:a,1300-1305:a,1400-1700:right" },
    { "speedtrap", G "speedtrap.nds", 2700, 2699, 2699, "keys=1450-1460:a,1620-1625:a,1720-1725:a,1820-1825:a,1920-1925:a,2000-2700:a" },
    { "nmap", G "nmap.nds", 1000, 999, 999, "" },
    { "minecraftds", G "minecraftds.nds", 1000, 999, 999, "keys=300-500:right,500-700:up" },
    { "traffic_escape", G "traffic_escape.nds", 1000, 999, 999, "keys=300-305:touch/37/39" },
};

static int golden(const char *name, unsigned frame, char *out, size_t n)
{
    FILE *f = fopen("tests/suites/slice_games/slice_frames.txt", "r");
    char line[160], nm[32];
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
    int write = getenv("SLICE_GOLDEN_WRITE") != 0;
    for (unsigned v = 0; v < 2 * (sizeof scenes / sizeof scenes[0]); v++) {
        unsigned s = v >> 1, loose = v & 1;
        char cmd[1024], line[256], want[80], name[48];
        FILE *r = fopen(scenes[s].rom, "rb");
        if (!r) { if (!write && !loose) printf("  %s: ROM not found, skipped\n", scenes[s].name); continue; }
        fclose(r);
        snprintf(name, sizeof name, "%s%s", scenes[s].name, loose ? "_loose" : "");
        snprintf(cmd, sizeof cmd, NDSPIRE_BUILD_DIR "/pc/nds4nspire-headless %s %u %s slices=1 loose=%u dump=%u+%u out=build/tests/slice_%s 2>/dev/null",
                 scenes[s].rom, scenes[s].frames, scenes[s].args, loose, scenes[s].a, scenes[s].b, name);
        FILE *p = popen(cmd, "r");
        int seen = 0;
        while (p && fgets(line, sizeof line, p)) {
            unsigned fr;
            char got[80];
            if (sscanf(line, "frame %u %79[^\n]", &fr, got) != 2) continue;
            if (write) { printf("%s %u %s\n", name, fr, got); continue; }
            CHECK(golden(name, fr, want, sizeof want));
            CHECK(!strcmp(got, want));
            seen++;
        }
        if (p) pclose(p);
        if (!write) CHECK(seen >= 1);
    }
}
