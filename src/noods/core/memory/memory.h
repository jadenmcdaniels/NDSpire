/*
    Copyright 2019-2026 Hydr8gon

    This file is part of NooDS.

    NooDS is free software: you can redistribute it and/or modify it
    under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    NooDS is distributed in the hope that it will be useful, but
    WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
    General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with NooDS. If not, see <https://www.gnu.org/licenses/>.
*/

#pragma once

#include <cstdint>
#include "../defines.h"
#include "../../../video/geom/geom_g3probe.h"
extern "C" uint32_t nds_vram_gen[9]; // VRAMCNT_A-I: writes that changed the bank's mapping (r3df_texgen.c)
class Core;
#ifdef NDS_CPU_BLOCK
// nds4nspire M3a block interpreter hooks (src/core/cpu/interp_glue.cpp): a store into a host page that holds decoded
// code, and the lockstep store log
void blk_on_code_write(Core *core, uint8_t *data, int size, uint32_t value);
void blk_on_log(Core *core, bool arm7, uint32_t address, int size, uint32_t value);
void blk_on_map(Core *core, int end);
void blk_on_tlb(Core *core, int arm7, uint32_t start, uint32_t end); // M3b: map entries of [start, end) changed
void blk_on_vram_slot(Core *core, int arm7, uint32_t start, uint32_t end); // updateVramMaps, before it rewrites them
void blk_on_lcdc_bank(Core *core, uint32_t start); // A-D bank without TCM overlays
void blk_vram_guard(Core *core); // v2d3: Memory::g2dDue changed: the ARM9's VRAM TLB entries refill (write-slow while due)
void blk_dl_mark_pages(Core *core, uint32_t p0, uint32_t p1); // dec06-plat60: mark Main RAM pages holding cached 3D DLs
void blk_dl_clear_pages(Core *core); // dec06-plat60: clear cached 3D DL write-guard bits
#endif
// v2d3 (DEVNOTES "2D lines drawn late"): draw the 2D lines that are due (src/noods/core/gpu/gpu_2d_g2d.cpp); called
// before anything a due line reads changes, only while Memory::g2dDue is set
// cause: G2D_FL_* (counted in g2dFlushCount)
enum { G2D_FL_REG = 1, G2D_FL_PAL, G2D_FL_VRAM, G2D_FL_OAM, G2D_FL_MAP, G2D_FL_FRAME, G2D_FL_SKIP, G2D_FL_CAPTURE,
       G2D_FL_POWCNT, G2D_FL_STATE, G2D_FL_GAP, G2D_FL_N };
void g2dFlushAll(Core *core, int cause = 0);
extern uint32_t g2dFlushCount[G2D_FL_N], g2dFlushLines;   // flushes by cause, lines they drew (statistics)

struct VramMapping {
    uint8_t *mappings[7] = {};
    uint8_t count = 0;

    void add(uint8_t *mapping);
    template <typename T> T read(uint32_t address);
    template <typename T> void write(uint32_t address, T value);
};

class Memory {
#ifdef NDS_CPU_BLOCK
    friend struct BlkGlue; // M3b TLB fill: the host arrays and the high ARM9 BIOS
#endif
#ifdef GEOM3_PROBE
    friend struct G3Probe;
    friend void g3p_store(Memory *m, bool arm7, uint32_t address, int size, uint32_t value, const uint8_t *data);
#endif
    // The host memory arrays come first (nds4nspire M3b): every one is a multiple of 4KB, so each starts at a 4KB
    // offset of the object and a 4KB page of the object (the block interpreter's code bitmap, blkCodePages) never
    // holds the end of one array and the start of the next; alignas(8): the TLB keeps flags in the low 3 bits of
    // host - guest. (Moved from the private section below; state files write each array by name, so the order of
    // the members changes nothing else.)
    alignas(8) uint8_t bios9[0x10000] = {}; // 64KB ARM9 BIOS
    uint8_t bios7[0x10000] = {}; // 64KB ARM7 BIOS
    uint8_t gbaBios[0x4000] = {}; // 16KB GBA BIOS

    uint8_t ram[0x400000] = {}; // 4MB main RAM (DS; DSi's 16MB is dropped)
    uint8_t wram[0x8000] = {}; // 32KB shared WRAM
    uint8_t instrTcm[0x8000] = {}; // 32KB instruction TCM
    uint8_t dataTcm[0x4000] = {}; // 16KB data TCM
    uint8_t wram7[0x10000] = {}; // 64KB ARM7 WRAM
    uint8_t wifiRam[0x2000] {}; // 8KB WiFi RAM

    uint8_t vramA[0x20000] = {}; // 128KB VRAM block A
    uint8_t vramB[0x20000] = {}; // 128KB VRAM block B
    uint8_t vramC[0x20000] = {}; // 128KB VRAM block C
    uint8_t vramD[0x20000] = {}; // 128KB VRAM block D
    uint8_t vramE[0x10000] = {}; // 64KB VRAM block E
    uint8_t vramF[0x4000] = {}; // 16KB VRAM block F
    uint8_t vramG[0x4000] = {}; // 16KB VRAM block G
    uint8_t vramH[0x8000] = {}; // 32KB VRAM block H
    uint8_t vramI[0x4000] = {}; // 16KB VRAM block I

public:
    // The first 256MB of the address space (everything but the ARM9 BIOS at 0xFFFF0000 and a DTCM above 256MB),
    // split into 4KB blocks (original: 0x100000 entries for the whole 4GB; those two cases are in readHigh9)
    static const uint32_t MAP_ENTRIES = 0x10000;
    static const uint64_t MAP_BYTES = (uint64_t)MAP_ENTRIES << 12;
    uint8_t *readMap9A[MAP_ENTRIES] = {};
    uint8_t *readMap9B[MAP_ENTRIES] = {};
    uint8_t *readMap7[MAP_ENTRIES] = {};
    uint8_t *writeMap9A[MAP_ENTRIES] = {};
    uint8_t *writeMap9B[MAP_ENTRIES] = {};
    uint8_t *writeMap7[MAP_ENTRIES] = {};

    uint8_t palette[0x800] = {}; // 2KB palette
    uint8_t oam[0x800] = {}; // 2KB OAM
    uint8_t *engAExtPal[5] = {};
    uint8_t *engBExtPal[5] = {};
    uint8_t *tex3D[4] = {};
    uint8_t *pal3D[6] = {};
    uint32_t mapGen = 0;     // bumps whenever updateMap9 runs (g2d's VRAM page tables)
    uint32_t oamGen[2] = {}; // bumps on every write to engine A/B OAM (g2d's OBJ line lists)
    uint32_t vramWriteGen[2] = {}; // bumps on ARM9 writes/writable-TLB fills to engine A/B 2D VRAM (0x06000000..0x067FFFFF)
    __attribute__((noinline)) void onVideoWrite(bool arm7, uint32_t address);
    int vramMapCount(uint32_t address);
    // RGB6 (NooDS's rgb5ToRgb6 without the flag bits) of every palette halfword, kept on write: g2d's palettes
    uint32_t palShadow[0x400] = {};
    uint32_t palGen[2] = {}; // bumps when a shadow value of engine A/B changes (g2d's derived palettes)
    uint8_t g2dDue = 0;      // v2d3: 2D lines are due (drawn late): a palette, VRAM or OAM write flushes them first
    void palShadowUpdate(uint32_t offset) {
        uint32_t c = palette[offset] | (palette[offset + 1] << 8);
        uint32_t v = ((c << 1) & 0x3E) | ((c << 2) & 0xF80) | ((c << 3) & 0x3E000);
        if (palShadow[offset >> 1] != v) { palShadow[offset >> 1] = v; palGen[offset >> 10]++; }
    }

#ifdef NDS_CPU_BLOCK
    uint8_t *blkCodePages = nullptr; // per 4KB of this object: decoded code lives there (block interpreter)
    uint8_t blkLog = 0;              // lockstep: log every store
#endif
    Memory(Core *core): core(core) {};
    void saveState(FILE *file);
    void loadState(FILE *file);

    bool loadBios9();
    bool loadBios7();
    bool loadGbaBios();
    void copyBiosLogo(uint8_t *logo);

    void updateMap9(uint32_t start, uint32_t end, bool tcm = false);
    void updateMap7(uint32_t start, uint32_t end);
    void updateVram();
    void updateVramMaps();

    // ev1: where an ARM7 halfword store to address lands when write<uint16_t>(1, address, v) would do nothing but
    // store it there little-endian (no store log, a mapped page without decoded code), or null (then call write)
    uint8_t *storePtr7h(uint32_t address) {
#ifdef NDS_CPU_BLOCK
        if (blkLog) return nullptr;
#endif
        if (address >= MAP_BYTES) return nullptr;
        uint8_t *data = writeMap7[address >> 12];
        if (!data) return nullptr;
        data += address & 0xFFE;
#ifdef NDS_CPU_BLOCK
        if (blkCodePages && blkCodePages[(uint32_t)(data - (uint8_t*)this) >> 12]) return nullptr;
#endif
        return data;
    }
    // Opcode-fetch pointer to the 4KB block holding address, or null (fallback to read<T>)
    uint8_t *pcMap(bool arm7, uint32_t address) { return address >= MAP_BYTES ? nullptr : (arm7 ? readMap7 : readMap9A)[address >> 12]; }
    const uint8_t *mainRamBase() const { return ram; }
    template <typename T> T read(bool arm7, uint32_t address, bool tcm = true);
    template <typename T> void write(bool arm7, uint32_t address, T value, bool tcm = true);

    uint32_t readDmaFill(int channel) { return dmaFill[channel]; }
    uint8_t readVramCnt(int block) { return vramCnt[block]; } const uint8_t *vramBanks() const { return vramA; }
    uint8_t readVramStat() { return vramStat; }
    uint8_t readWramCnt() { return wramCnt; }
    uint8_t readHaltCnt() { return haltCnt; }

    uint8_t readMbk1(int i) { return mbk1[i]; }
    uint8_t readMbk23(int i) { return mbk23[i]; }
    uint8_t readMbk45(int i) { return mbk45[i]; }
    uint32_t readMbk6(bool arm7) { return mbk6[arm7]; }
    uint32_t readMbk7(bool arm7) { return mbk7[arm7]; }
    uint32_t readMbk8(bool arm7) { return mbk8[arm7]; }

    void writeDmaFill(int channel, uint32_t mask, uint32_t value);
    void writeVramCnt(int index, uint8_t value);
    void writeWramCnt(uint8_t value);
    void writeHaltCnt(uint8_t value);
    void writeGbaHaltCnt(uint8_t value);

    void writeMbk1(int i, uint8_t value);
    void writeMbk23(int i, uint8_t value);
    void writeMbk45(int i, uint8_t value);
    void writeMbk6(bool arm7, uint32_t mask, uint32_t value);
    void writeMbk7(bool arm7, uint32_t mask, uint32_t value);
    void writeMbk8(bool arm7, uint32_t mask, uint32_t value);

private:
    void updateVramLcdc(int bank);
    Core *core;
    uint32_t gbaBiosAddr = 0;



    VramMapping engABg[32];
    VramMapping engBBg[8];
    VramMapping engAObj[16];
    VramMapping engBObj[8];
    VramMapping lcdc[64];
    VramMapping vram7[2];

    uint32_t dmaFill[4] = {};
    uint8_t vramCnt[9] = {};
    // updateVramMaps: unique VRAM bases (128 ARM9 unique slots: 32 engABg + 8 engBBg + 16 engAObj + 8 engBObj +
    // 64 lcdc; 2 ARM7 unique slots); slots whose base did not change keep their mirrored map entries
    uint8_t *vramSlot9[128] = {};
    uint8_t *vramSlot7[2] = {};
    bool vramSlotsValid = false;
    uint8_t vramStat = 0;
    uint8_t wramCnt = 0;
    uint8_t haltCnt = 0;

    uint8_t mbk1[4] = {};
    uint8_t mbk23[8] = {};
    uint8_t mbk45[8] = {};
    uint32_t mbk6[2] = {};
    uint32_t mbk7[2] = {};
    uint32_t mbk8[2] = {};

    template <typename T> T readHigh9(uint32_t address, bool tcm);
    template <typename T> void writeHigh9(uint32_t address, T value, bool tcm);
    template <typename T> T readFallback(bool arm7, uint32_t address);
    template <typename T> void writeFallback(bool arm7, uint32_t address, T value);

    template <typename T> T ioRead9(uint32_t address);
    template <typename T> T ioRead7(uint32_t address);
    template <typename T> T ioReadGba(uint32_t address);
    template <typename T> void ioWrite9(uint32_t address, T value);
    template <typename T> void ioWrite7(uint32_t address, T value);
    template <typename T> void ioWriteGba(uint32_t address, T value);
};

template uint8_t Memory::read(bool arm7, uint32_t address, bool tcm);
template uint16_t Memory::read(bool arm7, uint32_t address, bool tcm);
template uint32_t Memory::read(bool arm7, uint32_t address, bool tcm);
template <typename T> FORCE_INLINE T Memory::read(bool arm7, uint32_t address, bool tcm) {
    // Look up a pointer to readable memory and read a value from it LSB-first
    if (address >= MAP_BYTES) return arm7 ? readFallback<T>(arm7, address) : readHigh9<T>(address, tcm);
    uint8_t **readMap = arm7 ? readMap7 : (tcm ? readMap9A : readMap9B);
    if (uint8_t *data = readMap[address >> 12]) {
        T value = 0;
        data += address & (0x1000 - sizeof(T));
        for (uint32_t i = 0; i < sizeof(T); i++)
            value |= data[i] << (i * 8);
        return value;
    }

    // Handle special read cases that can't be mapped
    return readFallback<T>(arm7, address);
}

template void Memory::write(bool arm7, uint32_t address, uint8_t value, bool tcm);
template void Memory::write(bool arm7, uint32_t address, uint16_t value, bool tcm);
template void Memory::write(bool arm7, uint32_t address, uint32_t value, bool tcm);
template <typename T> FORCE_INLINE void Memory::write(bool arm7, uint32_t address, T value, bool tcm) {
#ifdef NDS_CPU_BLOCK
    if (blkLog) blk_on_log(core, arm7, address, sizeof(T), value);
#endif
    // v2d3: palette (0x5), VRAM (0x6), OAM (0x7) flush due 2D lines and track 2D VRAM mutations out-of-line
    if (__builtin_expect(((address >> 24) - 5u) < 3u, 0)) onVideoWrite(arm7, address);
    // Look up a pointer to writable memory and write a value to it LSB-first
    if (address >= MAP_BYTES) return arm7 ? writeFallback<T>(arm7, address, value) : writeHigh9<T>(address, value, tcm);
    uint8_t **writeMap = arm7 ? writeMap7 : (tcm ? writeMap9A : writeMap9B);
    if (uint8_t *data = writeMap[address >> 12]) {
        data += address & (0x1000 - sizeof(T));
#ifdef GEOM3_PROBE
        if (g3p_store_on) g3p_store(this, arm7, address, sizeof(T), value, data);
#endif
#ifdef NDS_CPU_BLOCK
        if (blkCodePages && blkCodePages[(uint32_t)(data - (uint8_t*)this) >> 12])
            blk_on_code_write(core, data, sizeof(T), value);
#endif
        for (uint32_t i = 0; i < sizeof(T); i++)
            data[i] = value >> (i * 8);
        return;
    }

    // Handle special write cases that can't be mapped
    return writeFallback<T>(arm7, address, value);
}
