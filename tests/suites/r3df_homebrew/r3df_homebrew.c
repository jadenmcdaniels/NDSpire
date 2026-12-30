/* r3df_homebrew: the fast 3D rasteriser's 3D layer against the exact one with anti-aliasing masked, on the 3D
 * homebrew ROMs' bench windows (tools/speed/scenes.txt), through tools/r3dcmp.sh with LIMITS=1: per scene MAE <= 0.5
 * per 5-bit channel, >= 99% of drawn pixels within +-2, coverage difference <= 0.3% (DESIGN 7, M5). Every 10th frame
 * of each window. TESTING.md "M5: the fast 3D rasteriser". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"

void suite_run(void) {
    const char *scenes[] = { "jamclown", "delve", "nmap", "minecraftds", "traffic_escape" };
    for (unsigned i = 0; i < sizeof scenes / sizeof *scenes; i++) {
        char cmd[512];
        snprintf(cmd, sizeof cmd, "BUILD=" NDSPIRE_BUILD_DIR " BIN=" NDSPIRE_BUILD_DIR "/pc/nds4nspire-headless STEP=10 LIMITS=1 tools/r3dcmp.sh %s > build/tests/r3df_%s.txt 2>&1", scenes[i], scenes[i]);
        int rc = system(cmd);
        if (rc) printf("  r3df_homebrew %s: over the limits or failed (build/tests/r3df_%s.txt)\n", scenes[i], scenes[i]);
        CHECK(rc == 0);
        char path[256], line[512];
        snprintf(path, sizeof path, "build/tests/r3df_%s.txt", scenes[i]);
        FILE *f = fopen(path, "r");
        int rows = 0;
        while (f && fgets(line, sizeof line, f))
            if (!strncmp(line, scenes[i], strlen(scenes[i])) && line[strlen(scenes[i])] == ' ') { printf("  %s", line); rows++; }
        if (f) fclose(f);
        CHECK(rows == 1);
    }
}
