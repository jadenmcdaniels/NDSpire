/* bounds: the core's own objects (bounds.c calls these; each returns the number of things that were wrong) */
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#define private public
#define protected public
#include "core/core.h"
#undef private
#undef protected
extern "C" {
extern uint8_t bounds_rom[];
extern uint32_t bounds_romn;
int bounds_dldi(void);
int bounds_tables(void);
int bounds_mic(void);
int bounds_corners(const int32_t *q);
}
#define MUST(x) do { if (!(x)) { bad++; printf("  bounds_core.cpp:%d: %s\n", __LINE__, #x); } } while (0)

static void w32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t r32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
/* a DLDI driver's header, as homebrew has it linked in: the mark, the text, room for 1 << 15 bytes, its address */
static void driver(uint8_t *p, size_t room, uint32_t address) {
    uint8_t h[0x98] = {};
    w32(h, 0xBF8DA5ED);
    memcpy(h + 4, " Chishm", 8);
    h[0x0D] = 8; h[0x0F] = 15;
    w32(h + 0x40, address);
    memcpy(p, h, room < sizeof h ? room : sizeof h);
}

/* the scan in a buffer of exactly SIZE bytes with 256 marked ones behind it: patched or not, nothing else touched */
static int scan(uint32_t size, uint32_t at, bool patched) {
    int bad = 0;
    std::vector<uint8_t> b(size + 256, 0xA5), was;
    memset(b.data(), 0, size);
    driver(&b[at], size - at, 0x02004000);
    was = b;
    Dldi d(nullptr);
    d.patchRom(b.data(), 0, size);
    MUST(d.isPatched() == patched);
    MUST(!memcmp(&b[size], &was[size], 256));
    MUST(!memcmp(b.data(), was.data(), at));
    if (patched) MUST(r32(&b[at + 0x68]) == 0x02004080 && r32(&b[at + 0x80]) == DLDI_START && r32(&b[at + 0x94]) == DLDI_STOP);
    else MUST(b == was);
    /* the same without the marked bytes: the sanitizers' turn */
    std::unique_ptr<uint8_t[]> tight(new uint8_t[size]);
    memcpy(tight.get(), was.data(), size);
    Dldi(nullptr).patchRom(tight.get(), 0, size);
    return bad;
}

/* a ROM with the program at 0x4000 and a driver at AT in it, opened as the app does (streamed): patched in main RAM? */
static int boot(uint32_t at, uint32_t arm9_size, bool patched) {
    int bad = 0;
    memset(bounds_rom, 0, 0x10000);
    bounds_romn = 0x10000;
    memcpy(bounds_rom + 0x0C, "ZZZZ", 4);
    w32(bounds_rom + 0x20, 0x4000); w32(bounds_rom + 0x24, 0x02000000); w32(bounds_rom + 0x28, 0x02000000); w32(bounds_rom + 0x2C, arm9_size);
    w32(bounds_rom + 0x30, 0xF000); w32(bounds_rom + 0x34, 0x02380000); w32(bounds_rom + 0x38, 0x02380000); w32(bounds_rom + 0x3C, 4);
    w32(bounds_rom + 0x80, 0x10000); w32(bounds_rom + 0x84, 0x4000);
    w32(bounds_rom + 0x4000, 0xEAFFFFFEu); w32(bounds_rom + 0xF000, 0xEAFFFFFEu);
    const uint32_t ram = 0x02000000 + at - 0x4000;
    driver(bounds_rom + at, 0x98, ram);
    Settings::romInRam = 0;
    std::unique_ptr<Core> core(new (std::nothrow) Core("./bounds.nds", "", 0, -1, -1, -1, -1, -1));
    MUST(core && !core->error);
    if (!core || core->error) return bad;
    MUST(core->dldi.isPatched() == patched);
    if (patched) MUST(core->memory.read<uint32_t>(0, ram + 0x80) == DLDI_START && core->memory.read<uint32_t>(0, ram + 0x94) == DLDI_STOP);
    return bad;
}

int bounds_dldi(void) {
    int bad = 0;
    bad += scan(0x5000, 0x4F68, true);    /* the last that fits */
    bad += scan(0x5000, 0x4F6C, false);
    bad += scan(0x5000, 0x4F98, false);
    bad += scan(0x5000, 0x4FE0, false);
    bad += scan(0x5000, 0x4FFC, false);
    bad += scan(0x5003, 0x4F68, true);    /* sizes that are no multiple of 4 */
    bad += scan(0x5003, 0x5000, false);
    bad += scan(0x5001, 0x4F6C, false);
    for (uint32_t n = 1; n < 0x98; n++) { /* sections shorter than a header */
        std::unique_ptr<uint8_t[]> t(new uint8_t[n]);
        memset(t.get(), 0, n);
        driver(t.get(), n, 0);
        Dldi d(nullptr);
        d.patchRom(t.get(), 0, n);
        MUST(!d.isPatched());
    }
    bad += boot(0x4800, 0x8000, true);
    bad += boot(0x4FE0, 0x8000, true);    /* across the end of the ROM's first 0x5000 bytes */
    bad += boot(0x9000, 0x8000, true);    /* behind them */
    bad += boot(0xBFE0, 0x8000, false);   /* cut off by the end of the ARM9 program */
    return bad;
}

/* GetSineTable, GetPitchTable, GetVolumeTable: an index behind the table gives its last entry */
int bounds_tables(void) {
    int bad = 0;
    static const uint32_t last[3] = { 0x3F, 0x2FF, 0x2D3 }, value[3] = { 0x7FF5, 0xFF8A, 0x7F };
    std::unique_ptr<Core> core(new (std::nothrow) Core("./bounds.nds", "", 0, -1, -1, -1, -1, -1));
    MUST(core && !core->error);
    if (!core || core->error) return bad;
    HleBios *b = core->interpreter[1].bios;
    for (int t = 0; t < 3; t++) {
        const uint32_t ask[4] = { last[t], last[t] + 1, last[t] + 2, 0xFFFFFFFFu };
        for (uint32_t a : ask) {
            uint32_t r[16] = {}, *regs[16];
            for (int i = 0; i < 16; i++) regs[i] = &r[i];
            r[0] = a;
            (b->*HleBios::swiTable7[0x1A + t])(regs);
            if (r[0] != value[t]) { bad++; printf("  SWI %02X, index %X: %X, not %X\n", 0x1A + t, a, r[0], value[t]); }
        }
    }
    return bad;
}

/* the microphone's samples: none (nothing calls sendMicData in this program), then a buffer read past its end */
int bounds_mic(void) {
    int bad = 0;
    std::unique_ptr<Core> core(new (std::nothrow) Core("./bounds.nds", "", 0, -1, -1, -1, -1, -1));
    MUST(core && !core->error);
    if (!core || core->error) return bad;
    Spi &s = core->spi;
    auto sample = [&]() {
        s.writeSpiCnt(0xFFFF, 0x8A00);    /* on, touchscreen, kept selected */
        s.writeSpiData(0xE4);             /* channel 6 */
        s.writeSpiData(0);
        uint32_t v = s.readSpiData() << 5;
        s.writeSpiCnt(0xFFFF, 0x8200);
        s.writeSpiData(0);
        return v | s.readSpiData() >> 3;
    };
    MUST(sample() == 0);
    const int16_t mic[3] = { 0x1000, 0x2000, 0x3000 };
    s.sendMicData(mic, 3, 16000);
    MUST(sample() == 0x900);
    core->globalCycles += s.micStep;
    MUST(sample() == 0xA00);
    core->globalCycles += s.micStep * 2;  /* one sample behind the last */
    MUST(sample() == 0xB00);
    core->globalCycles += s.micStep * 1000;
    MUST(sample() == 0xB00);
    return bad;
}

/* the corners of a quad (matrix, x y z of four corners) after the clipping */
int bounds_corners(const int32_t *q) {
    alignas(Vertex) char in[4 * sizeof(Vertex)] = {}, out[GEOM_CLIP_MAX * sizeof(Vertex)];
    Vertex *u = (Vertex*)in;
    for (int i = 0; i < 4; i++) {
        int32_t w[4];
        for (int j = 0; j < 4; j++)
            w[j] = (int32_t)(((int64_t)q[16 + i * 3] * q[j] + (int64_t)q[17 + i * 3] * q[4 + j] + (int64_t)q[18 + i * 3] * q[8 + j] +
                              (int64_t)q[12 + j] * 4096) >> 12);
        u[i].x = w[0]; u[i].y = w[1]; u[i].z = w[2]; u[i].w = w[3];
    }
    uint8_t size = 4;
    Gpu3D::clipPolygon(u, (Vertex*)out, &size);
    return size;
}
