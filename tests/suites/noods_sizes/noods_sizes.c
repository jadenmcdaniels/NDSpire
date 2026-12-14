/* noods_sizes: sizeof(Core) <= 12 MB on arm (DESIGN.md 13 WI-2 gate b), and the heap after opening a core and
 * running 30 frames of rockwrestler stays far below the M2 limit (18 MB with Platinum and a 4 MB cache). */
#include <stdio.h>
#include "check.h"
#include "fe_api.h"
#include "devices.h"
#include "rom_flat.h"

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"
int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }

#ifndef __arm__
/* No float or double in the core (project rule: no FPU): no undefined soft-float/libm symbol in the ARM core objects */
static void check_no_float(void)
{
    char cmd[16384];
    snprintf(cmd, sizeof cmd, "arm-none-eabi-nm %s 2>/dev/null | grep -E ' U (__aeabi_[df]|__extend|__trunc|__float|__fix|sqrt|pow|floor|ceil)' | wc -l", NOODS_ARM_OBJS);
    FILE *p = popen(cmd, "r");
    int n = -1;
    if (p) { if (fscanf(p, "%d", &n) != 1) n = -1; pclose(p); }
    CHECK_EQ_U32(n, 0);
}
#endif

void suite_run(void)
{
#ifndef __arm__
    check_no_float();
#endif
    uint32_t sz = noods_sizeof_core();
    printf("sizeof(Core) = %u\n", (unsigned) sz);
    CHECK(sz <= 12u * 1024 * 1024);
    CHECK(sz > 1024 * 1024);
    CHECK(rom_flat_open(RW) == 0);
    nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
    CHECK(nds_core_open(&opt) == 0);
    CHECK_EQ_U32(nds_core_run(30), 30);
    uint32_t hw = noods_heap_highwater();
    printf("heap high-water %u\n", (unsigned) hw);
#ifdef __arm__
    CHECK(hw > 0 && hw <= 18u * 1024 * 1024);
#endif
    nds_core_close();
    rom_flat_close();
}
