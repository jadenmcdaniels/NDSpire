/* layout_sim (tools/speed/layout_sim.c, perf/layout): the plugin's instruction cache (16 KB, 4 ways, 32-byte lines,
 * round-robin) and TLB (32 sets x 2 ways) replayed from a hand-made itrace stream, at the traced layout and moved. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include "check.h"

#define DIR "build/tests/layout_sim"
static int run(const char *cmd) { int r = system(cmd); return r == -1 ? -1 : WEXITSTATUS(r); }

static FILE *tr;
static void put(uint32_t a, uint32_t b) { uint32_t w[2] = { a, b }; fwrite(w, 4, 2, tr); }
static void mark(uint32_t k) { put(0xFFFFFFFFu, k); put(0, 0); put(0, 0); }

/* the totals line of one replay: slow, fast, tlbi, tlbd */
static long cycles;
static int sim(const char *reloc, const char *fast, long v[4])
{
    char cmd[512], line[256];
    snprintf(cmd, sizeof cmd, NDSPIRE_BUILD_DIR "/sim/layout_sim " DIR "/t.bin " DIR "/%s %s 8000 200000", reloc, fast);
    FILE *p = popen(cmd, "r");
    int ok = -1;
    while (p && fgets(line, sizeof line, p))
        if (sscanf(line, "total frames %*d slow %ld fast %ld tlbi %ld tlbd %ld cycles %ld", &v[0], &v[1], &v[2], &v[3], &cycles) == 5)
            ok = 0;
    if (p) pclose(p);
    return ok;
}

void suite_run(void)
{
    CHECK(run("make -s BUILD=" NDSPIRE_BUILD_DIR " layout-sim >/dev/null && mkdir -p " DIR) == 0);
    /* five lines 4 KB apart (one cache set, five tags) fetched in turn, twice: round-robin with 4 ways misses all 10;
     * moved 32 bytes on (RELOC), the fifth line has its own set: 5 misses. A data access in another megabyte, twice:
     * one TLB miss; the code's megabyte: one more. */
    tr = fopen(DIR "/t.bin", "wb");
    CHECK(tr != NULL);
    if (!tr) return;
    mark(0);
    for (int r = 0; r < 2; r++)
        for (int k = 0; k < 5; k++)
            put(0x10000u + k * 0x1000u, 0x10000u + k * 0x1000u + 28);
    put(0xFFFFFFFEu, 0x300000);
    put(0xFFFFFFFEu, 0x300010);
    mark(1);
    mark(0xFFFFFFFFu);
    fclose(tr);
    FILE *f = fopen(DIR "/none.txt", "w"); if (f) fclose(f);
    f = fopen(DIR "/move.txt", "w");
    if (f) { fprintf(f, "14000 14020 14020\n"); fclose(f); }
    long v[4];
    CHECK(sim("none.txt", "0 0", v) == 0);
    CHECK(v[0] == 10 && v[1] == 0);
    CHECK(v[2] == 1 && v[3] == 1);
    CHECK(sim("move.txt", "0 0", v) == 0);
    CHECK(v[0] == 5 && v[1] == 0);
    /* the hot stretch at the new addresses: fills from [0x12000, 0x14040) are fast */
    CHECK(sim("move.txt", "12000 14040", v) == 0);
    CHECK(v[0] == 2 && v[1] == 3);
    /* a megabyte split into 64 KB pages with its table in SRAM: chunk 1 (0x10000) and chunk 0 differ, chunk 1's
     * 4 KB pages (mask bit 1) are five TLB entries in five sets */
    tr = fopen(DIR "/t.bin", "wb");
    CHECK(tr != NULL);
    if (!tr) return;
    mark(0);
    put(0xFFFFFFFDu, 0u << 20 | 1u << 17 | 1u << 16 | 0x2u);
    for (int r = 0; r < 2; r++)
        for (int k = 0; k < 5; k++)
            put(0x10000u + k * 0x1000u, 0x10000u + k * 0x1000u + 28);
    mark(1);
    mark(0xFFFFFFFFu);
    fclose(tr);
    CHECK(sim("none.txt", "0 0", v) == 0);
    CHECK(v[2] == 5 && v[3] == 0);
    /* EXP-0101: 8 megabytes of code in turn, four times: the main TLB misses each once and its own 8 entries hold them
     * after that; 9 in turn miss there every time (10 cycles each, the main TLB has them) */
    for (int mbs = 8; mbs <= 9; mbs++) {
        tr = fopen(DIR "/t.bin", "wb");
        CHECK(tr != NULL);
        if (!tr) return;
        mark(0);
        for (int r = 0; r < 4; r++)
            for (uint32_t k = 0; k < (uint32_t) mbs; k++)
                put(0x1000000u + k * 0x100020u, 0x1000000u + k * 0x100020u + 28);
        mark(1);
        mark(0xFFFFFFFFu);
        fclose(tr);
        CHECK(sim("none.txt", "0 0", v) == 0);
        CHECK(v[0] == mbs && v[2] == mbs);
        CHECK(cycles == mbs * 110 + (mbs == 8 ? 8 : 36) * 10);
    }
}
