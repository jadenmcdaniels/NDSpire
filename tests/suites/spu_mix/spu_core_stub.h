/* spu_mix: the stand-in Core that src/noods/core/io/spu.cpp includes when built with -DSPU_UNIT_CORE (instead of
 * ../core.h): a flat RAM mirrored over the whole address space (so the ARM7 address of any channel or capture unit
 * lands in it), the Settings and SaveStates names spu.cpp uses, a counting schedule(). Spu and SpuRef each get their
 * own StubCore, so the oracle's and the fast path's channel reads and capture stores never meet. */
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include "spu.h"

#define BIT(i) (1U << (i))
#define SPU_STUB_MIRROR 0x10000 // spu.cpp's window conflict test: the size of the one block mirrored everywhere
#define SWAP(a, b) { auto c = a; a = b; b = c; }

enum SchedTask { NDS_SPU_SAMPLE, GBA_SPU_SAMPLE };

struct Settings {
    static int emulateAudio, audio16Bit, fpsLimiter;
};

struct SaveStates {
    template <typename T> static void writeFifo(std::deque<T> &fifo, FILE *file) {
        uint32_t n = fifo.size();
        fwrite(&n, 4, 1, file);
        for (uint32_t i = 0; i < n; i++) fwrite(&fifo[i], sizeof(T), 1, file);
    }
    template <typename T> static void readFifo(std::deque<T> &fifo, FILE *file) {
        uint32_t n = 0;
        fread(&n, 4, 1, file);
        fifo.clear();
        for (uint32_t i = 0; i < n; i++) { T v; fread(&v, sizeof(T), 1, file); fifo.push_back(v); }
    }
};

struct StubMemory {
    // As NooDS's Memory (memory.h): 4 KB pages through readMap7 (all of them onto the 64 KB below, mirrored), so the
    // bench's instruction counts for a read are NooDS's
    static const uint32_t MAP_ENTRIES = 0x10000;
    static const uint64_t MAP_BYTES = (uint64_t)MAP_ENTRIES << 12;
    enum { SIZE = 1 << 16 };
    uint8_t ram[SIZE];
    uint8_t *readMap7[MAP_ENTRIES];
    uint32_t writes = 0;
    bool dropWrites = false; // spu3: the capture stores dropped (what silent mode does), for the oracle beside it
    StubMemory() { for (uint32_t i = 0; i < MAP_ENTRIES; i++) readMap7[i] = &ram[(i & 15) << 12]; }
    template <typename T> T read(bool arm7, uint32_t address) {
        (void)arm7;
        if (address >= MAP_BYTES) return 0;
        uint8_t *data = readMap7[address >> 12] + (address & (0x1000 - sizeof(T)));
        T v = 0;
        for (uint32_t i = 0; i < sizeof(T); i++) v |= (T)(data[i] << (8 * i));
        return v;
    }
    uint8_t *storePtr7h(uint32_t address) { // memory.h's: here every page is mapped (counted as a write)
        if (address >= MAP_BYTES || dropWrites) return nullptr;
        writes++;
        return readMap7[address >> 12] + (address & 0xFFE);
    }
    template <typename T> void write(bool arm7, uint32_t address, T value) {
        (void)arm7;
        if (address >= MAP_BYTES || dropWrites) return;
        uint8_t *data = readMap7[address >> 12] + (address & (0x1000 - sizeof(T)));
        for (uint32_t i = 0; i < sizeof(T); i++) data[i] = (uint8_t)(value >> (8 * i));
        writes++;
    }
};

struct StubDma { void trigger(int, int) {} };

class Core {
public:
    StubMemory memory;
    StubDma dma[2];
    struct { uint8_t halted = 0, spuWake = 0; } interpreter[2]; // dec13 spu-late: the ARM7's halt bits (Spu::deferAhead reads them)
    uint32_t scheduled = 0;
    // spu3 (silent mode 2): the one queued SPU event's time on the suite's clock (the Spu's setClock)
    const uint32_t *clock = nullptr;
    uint32_t spuEventAt = 0;
    bool spuEventQueued = false;
    // p60/A3: the audible SND HLE's queued event (Spu::hleWindow ends a window by its time on the suite's clock)
    uint32_t hleEventAt = 0;
    bool hleEventQueued = false;
    void schedule(SchedTask t, uint32_t cycles) {
        scheduled++;
        if (t == NDS_SPU_SAMPLE && clock) { spuEventAt = *clock + cycles; spuEventQueued = true; }
    }
    bool unschedule(SchedTask t) { bool q = t == NDS_SPU_SAMPLE && spuEventQueued; if (q) spuEventQueued = false; return q; }
};
