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
#include <cstdio>

class Core;

class Dma {
public:
    Dma(Core *core, bool cpu); // dma.cpp: reads nds_dma_now
    void saveState(FILE *file);
    void loadState(FILE *file);

    void transfer(int channel);
    __attribute__((noinline, cold)) void transferGbaSound(int channel, int srcAddrCnt);
    // Schedule a transfer on the channels given that are enabled and set to the triggered mode (ARM7 DMAs don't use
    // the lowest mode bit). ev1: inline (the scanline events call it every line), the schedule call out of line
    void trigger(int mode, uint8_t channels = 0xF) {
        if (cpu == 1) mode <<= 1;
        if (!((armed >> mode) & 1)) return; // no enabled channel in this mode
        for (int i = 0; i < 4; i++)
            if ((channels & (1u << i)) && (dmaCnt[i] & (1u << 31)) && (int)((dmaCnt[i] & 0x38000000) >> 27) == mode)
                scheduleTransfer(i);
    }

    uint32_t readDmaSad(int channel) { return dmaSad[channel]; }
    uint32_t readDmaDad(int channel) { return dmaDad[channel]; }
    uint32_t readDmaCnt(int channel);

    void writeDmaSad(int channel, uint32_t mask, uint32_t value);
    void writeDmaDad(int channel, uint32_t mask, uint32_t value);
    void writeDmaCnt(int channel, uint32_t mask, uint32_t value);

    // gx1 (not in the state file): fastOff = 1 forces the generic word loop (tests/suites/gx_dma drives both ways),
    // fastRuns counts the transfers the GXFIFO fast path served
    bool fastOff = false;
    uint32_t fastRuns = 0;
    // ev1 class S (headless dmanow=1, slice mode only, default off): a DMA's start (a trigger, or a DMACNT write in
    // immediate or GXFIFO mode) is scheduled for the time it is triggered (+0: it runs in the same task loop, after the
    // events already due then) instead of one cycle later; the GXFIFO DMA's runs after the first keep +1
    uint32_t startDelay = 1;
    // dec05-geom round 2: an enabled channel waits in GXFIFO start mode (the geometry engine's batch ends trigger it)
    bool gxArmed() const { return (armed >> 7) & 1; }
    bool hblankArmed() const { return (armed >> 2) & 1; } // dec12-harvest: Gpu::batchIdleLines (from perf/dec06-plat60)
    // dec11 loose timing (cartridge.cpp): an enabled channel waits in start mode `mode` (trigger()'s numbering)
    bool armedFor(int mode) const { return (armed >> (cpu ? mode << 1 : mode)) & 1; }
    bool armedOk() { uint32_t a = armed; updateArmed(); bool ok = a == armed; armed = a; return ok; } // ev1 (tests)

private: friend struct JitTplDev; // (EXP-0117: src/core/jit/jit_tpl_dev.cpp)
    Core *core;
    bool cpu;

    uint32_t srcAddrs[4] = {};
    uint32_t dstAddrs[4] = {};
    uint32_t wordCounts[4] = {};

    uint32_t dmaSad[4] = {};
    uint32_t dmaDad[4] = {};
    uint32_t dmaCnt[4] = {};
    uint32_t armed = 0; // ev1: bit m set when an enabled channel has start mode m (DMACNT bits 27-29); not state
    void updateArmed() {
        armed = 0;
        for (int i = 0; i < 4; i++)
            if (dmaCnt[i] & (1u << 31)) armed |= 1u << ((dmaCnt[i] & 0x38000000) >> 27);
    }

    bool gxFifoFast(int channel, int mode, int srcAddrCnt, int dstAddrCnt, int &gxFifoCount);
    bool gxFifoDl(int channel, uint32_t src, uint32_t n, int &gxFifoCount); // dec12-harvest: the display-list cache's DMA hook
    void scheduleTransfer(int channel);
};
