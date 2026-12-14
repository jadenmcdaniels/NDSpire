/* noods_memmap: 10^5 random accesses per CPU (ARM7, ARM9 with TCM, ARM9 without) per scenario through the shrunk
 * memory maps (0x10000 entries + the high-address path) against UNMODIFIED NooDS's full 4 GB maps, compiled
 * side by side as build/ref/probe (tests/suites/noods_memmap/ref_probe.cpp). Scenarios move WRAM, VRAM banks and the
 * DTCM (below and above 256 MB, at 0xFFFF0000). Compares the hash of every read value, per (scenario, cpu).
 * The access script is probe_common.h. */
#include <stdio.h>
#include <string.h>
#include "check.h"
#include "fe_api.h"
#include "devices.h"
#include "rom_flat.h"
#include "../../../tests/suites/noods_memmap/probe_common.h"

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"
int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }

static uint32_t dtcm_base;
static void w8(uint32_t a, uint32_t v) { noods_dbg_write(0, a, 1, v, 1); }

static void scenario(int s)
{
    switch (s) {
    case 0: dtcm_base = 0x027C0000; noods_dbg_cp15(9, 1, 0, dtcm_base | 0xA); noods_dbg_cp15(1, 0, 0, 0x0005707D); break;
    case 1: dtcm_base = 0x027C0000; w8(0x4000247, 1); for (int i = 0; i < 7; i++) w8(0x4000240 + i, 0x81 + i); w8(0x4000248, 0x82); w8(0x4000249, 0x83); break;
    case 2: w8(0x4000247, 2); w8(0x4000240, 0x89); w8(0x4000241, 0x91); w8(0x4000242, 0x8A); break;
    case 3: w8(0x4000247, 3); dtcm_base = 0x20000000; noods_dbg_cp15(9, 1, 0, dtcm_base | 0xA); break;
    case 4: dtcm_base = 0xFFFF0000; noods_dbg_cp15(9, 1, 0, dtcm_base | 0xA); break;
    case 5: dtcm_base = 0x0F000000; noods_dbg_cp15(9, 1, 0, dtcm_base | 0x1A); noods_dbg_cp15(9, 1, 1, 0x28); break;
    case 6: dtcm_base = 0x0B000000; noods_dbg_cp15(9, 1, 0, dtcm_base | 0xE); noods_dbg_cp15(1, 0, 0, 0x0005507D); break;
    }
}

static uint32_t run(int arm7, int tcm, uint32_t seed)
{
    uint32_t x = seed, h = 2166136261u;
    for (int i = 0; i < PROBE_OPS; i++) {
        probe_op_t o = probe_gen(&x, dtcm_base);
        if (o.write) noods_dbg_write(arm7, o.addr, o.size, o.value, tcm);
        else h = probe_fnv(h, noods_dbg_read(arm7, o.addr, o.size, tcm));
    }
    return h;
}

void suite_run(void)
{
    char want[PROBE_SCENARIOS * 3][32];
    FILE *p = popen("build/ref/probe " RW " 2>/dev/null", "r");
    int n = 0;
    char line[64];
    while (p && n < PROBE_SCENARIOS * 3 && fgets(line, sizeof line, p)) {
        line[strcspn(line, "\n")] = 0;
        strcpy(want[n++], line);
    }
    if (p) pclose(p);
    CHECK_EQ_U32(n, PROBE_SCENARIOS * 3);
    CHECK(rom_flat_open(RW) == 0);
    nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
    CHECK(nds_core_open(&opt) == 0);
    CHECK_EQ_U32(nds_core_run(60), 60);
    int i = 0;
    for (int s = 0; s < PROBE_SCENARIOS; s++) {
        scenario(s);
        static const struct { const char *name; int arm7, tcm; uint32_t seed; } cfg[3] = { { "7", 1, 0, 1000 }, { "9t", 0, 1, 2000 }, { "9n", 0, 0, 3000 } };
        for (int c = 0; c < 3; c++, i++) {
            char got[32];
            snprintf(got, sizeof got, "%d %s %08x", s, cfg[c].name, (unsigned) run(cfg[c].arm7, cfg[c].tcm, cfg[c].seed + s));
            if (i < n && strcmp(got, want[i])) printf("scenario %d cpu %s: ours '%s' ref '%s'\n", s, cfg[c].name, got, want[i]);
            CHECK(i < n && !strcmp(got, want[i]));
        }
    }
    nds_core_close();
    rom_flat_close();
}
