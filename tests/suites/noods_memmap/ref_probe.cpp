/* Reference side of noods_memmap: UNMODIFIED NooDS (build/ref/src/core, a git archive of nds-nspire 1ee2cbf) boots
 * rockwrestler for 60 frames, then runs probe_common.h's scenarios through its full 4 GB memory maps and prints one hash
 * per (scenario, cpu). Built by make build/ref/probe; not part of the product. */
#include <stdio.h>
#include "core/core.h"
#include "probe_common.h"

static Core *core;
static uint32_t dtcm_base;

static void scenario(int s)
{
    switch (s) {
    case 0: dtcm_base = 0x027C0000; core->cp15.write(9, 1, 0, dtcm_base | 0xA); core->cp15.write(1, 0, 0, 0x0005707D); break;
    case 1: dtcm_base = 0x027C0000; core->memory.write<uint8_t>(0, 0x4000247, 1); for (int i = 0; i < 7; i++) core->memory.write<uint8_t>(0, 0x4000240 + i, 0x81 + i); core->memory.write<uint8_t>(0, 0x4000248, 0x82); core->memory.write<uint8_t>(0, 0x4000249, 0x83); break;
    case 2: core->memory.write<uint8_t>(0, 0x4000247, 2); core->memory.write<uint8_t>(0, 0x4000240, 0x89); core->memory.write<uint8_t>(0, 0x4000241, 0x91); core->memory.write<uint8_t>(0, 0x4000242, 0x8A); break;
    case 3: core->memory.write<uint8_t>(0, 0x4000247, 3); dtcm_base = 0x20000000; core->cp15.write(9, 1, 0, dtcm_base | 0xA); break;
    case 4: dtcm_base = 0xFFFF0000; core->cp15.write(9, 1, 0, dtcm_base | 0xA); break;
    case 5: dtcm_base = 0x0F000000; core->cp15.write(9, 1, 0, dtcm_base | 0x1A); core->cp15.write(9, 1, 1, 0x28); break;
    case 6: dtcm_base = 0x0B000000; core->cp15.write(9, 1, 0, dtcm_base | 0xE); core->cp15.write(1, 0, 0, 0x0005507D); break;
    }
}

static uint32_t run(bool arm7, bool tcm, uint32_t seed)
{
    uint32_t x = seed, h = 2166136261u;
    for (int i = 0; i < PROBE_OPS; i++) {
        probe_op_t o = probe_gen(&x, dtcm_base);
        if (o.write) {
            switch (o.size) {
            case 1: core->memory.write<uint8_t>(arm7, o.addr, o.value, tcm); break;
            case 2: core->memory.write<uint16_t>(arm7, o.addr, o.value, tcm); break;
            default: core->memory.write<uint32_t>(arm7, o.addr, o.value, tcm); break;
            }
        } else {
            uint32_t v;
            switch (o.size) {
            case 1: v = core->memory.read<uint8_t>(arm7, o.addr, tcm); break;
            case 2: v = core->memory.read<uint16_t>(arm7, o.addr, tcm); break;
            default: v = core->memory.read<uint32_t>(arm7, o.addr, tcm); break;
            }
            h = probe_fnv(h, v);
        }
    }
    return h;
}

extern "C" time_t __wrap_time(time_t *t) { if (t) *t = 1767268800; return 1767268800; }
extern "C" struct tm *__wrap_localtime(const time_t *t) { return gmtime(t); }

int main(int argc, char **argv)
{
    Settings::directBoot = 1; Settings::romInRam = 1; Settings::fpsLimiter = 0; Settings::threaded2D = 0;
    Settings::threaded3D = 0; Settings::highRes3D = 0; Settings::screenFilter = 0; Settings::emulateAudio = 1;
    Settings::savesFolder = Settings::statesFolder = Settings::cheatsFolder = 0; Settings::basePath = ".";
    Settings::ndsBios9Path = "./none9"; Settings::ndsBios7Path = "./none7"; Settings::ndsFirmPath = "./nonef";
    core = new Core(argc > 1 ? argv[1] : "rockwrestler.nds");
    static uint32_t fb[256 * 192 * 2];
    for (int f = 0; f < 60; f++) do core->runCore(); while (!core->gpu.getFrame(fb, false));
    for (int s = 0; s < PROBE_SCENARIOS; s++) {
        scenario(s);
        printf("%d 7 %08x\n", s, run(true, false, 1000 + s));
        printf("%d 9t %08x\n", s, run(false, true, 2000 + s));
        printf("%d 9n %08x\n", s, run(false, false, 3000 + s));
    }
    return 0;
}
