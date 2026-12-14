/* cpu_xstate: NooDS-interpreter states load into the block interpreter and the reverse (see cpu_xstate.mk). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "rom_flat.h"
#include "fe_api.h"
#include "cpu_select.h"

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"
#define N 240
static uint32_t hashes[N], *cur;
int fe_vblank(const nds_frame_t *f)
{
    uint32_t h = 2166136261u;
    for (int s = 0; s < 2; s++)
        for (int i = 0; i < 256 * 192; i++) h = (h ^ f->fb[s][i]) * 16777619u;
    if (f->frame_no < N) cur[f->frame_no] = h;
    nds_core_set_keys(f->frame_no / 20 % 2 ? NDS_KEY_A : 0);
    return 0;
}
static long fsize(const char *p, unsigned char **buf)
{
    FILE *f = fopen(p, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    *buf = malloc((size_t) n);
    if (fread(*buf, 1, (size_t) n, f) != (size_t) n) n = -1;
    fclose(f);
    return n;
}
static int open_core(int block)
{
    nds_cpu_block = block;
    nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
    return nds_core_open(&opt);
}
void suite_run(void)
{
    static uint32_t ref[N], x[N];
    CHECK(rom_flat_open(RW) == 0);
    cur = ref;
    CHECK(open_core(0) == 0);
    CHECK_EQ_U32(nds_core_run(N), N);
    nds_core_close();
    const char *sa = "build/tests/cpu_xstate_noods.state", *sb = "build/tests/cpu_xstate_block.state";
    for (int dir = 0; dir < 2; dir++) {
        memset(x, 0, sizeof x);
        cur = x;
        CHECK(open_core(dir) == 0);                 /* dir 0: NooDS saves, block loads; dir 1: the reverse */
        CHECK_EQ_U32(nds_core_run(N / 3), N / 3);
        CHECK(nds_core_state_save(dir ? sb : sa) == 0);
        nds_core_close();
        CHECK(open_core(!dir) == 0);
        CHECK(nds_core_state_load(dir ? sb : sa) == 0);
        CHECK_EQ_U32(nds_core_run(N), N);
        nds_core_close();
        int same = 1;
        for (int i = N / 3; i < N; i++) same &= x[i] == ref[i];
        CHECK(same);
        printf("  %s -> %s: frames %d-%d %s\n", dir ? "block" : "noods", dir ? "noods" : "block", N / 3, N - 1, same ? "identical" : "DIFFER");
    }
    unsigned char *a = 0, *b = 0;
    long na = fsize(sa, &a), nb = fsize(sb, &b);
    CHECK(na > 0 && na == nb);
    CHECK(na > 0 && na == nb && !memcmp(a, b, (size_t) na));
    printf("  state files at frame %d: %ld and %ld bytes, %s\n", N / 3, na, nb, na == nb && !memcmp(a, b, (size_t) na) ? "byte-identical" : "differ");
    free(a); free(b);
    rom_flat_close();
}
