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

#include "../core.h"

void Dma::saveState(FILE *file) {
    // Write state data to the file
    fwrite(srcAddrs, 4, sizeof(srcAddrs) / 4, file);
    fwrite(dstAddrs, 4, sizeof(dstAddrs) / 4, file);
    fwrite(wordCounts, 4, sizeof(wordCounts) / 4, file);
    fwrite(dmaSad, 4, sizeof(dmaSad) / 4, file);
    fwrite(dmaDad, 4, sizeof(dmaDad) / 4, file);
    fwrite(dmaCnt, 4, sizeof(dmaCnt) / 4, file);
}

void Dma::loadState(FILE *file) {
    // Read state data from the file
    fread(srcAddrs, 4, sizeof(srcAddrs) / 4, file);
    fread(dstAddrs, 4, sizeof(dstAddrs) / 4, file);
    fread(wordCounts, 4, sizeof(wordCounts) / 4, file);
    fread(dmaSad, 4, sizeof(dmaSad) / 4, file);
    fread(dmaDad, 4, sizeof(dmaDad) / 4, file);
    fread(dmaCnt, 4, sizeof(dmaCnt) / 4, file);
    updateArmed();
}

// gx1: a DMA into GXFIFO (words, source incrementing, destination fixed on a GXFIFO address; any start mode: the
// GXFIFO mode 7 with its 112-word runs, MKDS; immediate, Platinum and NSMB) without
// Memory's layers: each run of words inside one 4KB block of the ARM9's non-TCM read map (readMap9B, what
// Memory::read<uint32_t>(0, address, false) reads) goes to Gpu3D::writeGxFifoRun as a host pointer and a count;
// a word whose block is not mapped (or above the maps) is read through Memory::read as before. Every such word
// write is what Memory::write<uint32_t>(0, 0x4000400-0x400043F, value, false) does: writeMap9B never maps I/O
// (Memory::updateMap9), so writeFallback -> ioWrite9 -> writeGxFifo(0xFFFFFFFF, value); with the lockstep store
// log on (blkLog) the generic loop runs instead, which logs every store. Returns false when not taken.
extern "C" int nds_dlcache; // dec12 dlport A/B (gpu_3d.cpp)
#ifdef NDS_CPU_BLOCK
// dec06-plat60: static Main-RAM DMA3 display-list cache + AABB frustum culling. dec12-harvest: out of gxFifoFast (in
// the calculator's hot stretch, src/core/sram/hot_sections.ld: inline it grew by 280 bytes and moved every later
// function of the stretch) and called only while the cache can take a run (Gpu3D::dlWants)
__attribute__((noinline)) bool Dma::gxFifoDl(int channel, uint32_t src, uint32_t n, int &gxFifoCount) {
    Memory &memory = core->memory;
    if (!(src & 3u) && (src - 0x02000000u) < 0x01000000u && memory.blkCodePages) {
        uint32_t off = src & 0x3FFFFFu;
        const uint8_t *ramBase = memory.mainRamBase();
        if (off + (n << 2) <= 0x400000u && memory.readMap9B[src >> 12] == ramBase + (off & ~0xFFFu)) {
            if (core->gpu3D.tryDlRef(src, (const uint32_t *)(const void *)(ramBase + off), n)) {
                srcAddrs[channel] = src + (n << 2);
                gxFifoCount = n;
                fastRuns++;
                return true;
            }
        }
    }
    return false;
}
#endif
bool Dma::gxFifoFast(int channel, int mode, int srcAddrCnt, int dstAddrCnt, int &gxFifoCount) {
    if (cpu != 0 || fastOff || !(dmaCnt[channel] & BIT(26)) || srcAddrCnt != 0 || dstAddrCnt != 2 ||
        (dstAddrs[channel] & ~3u) - 0x4000400u >= 0x40u)
        return false;
    Memory &memory = core->memory;
#ifdef NDS_CPU_BLOCK
    if (memory.blkLog) return false;
#endif
    uint32_t n = wordCounts[channel];
    LZP((lzp.dmaRuns++, lzp.dmaWords += n));
#ifdef NDS_CPU_BLOCK
    // (before the GXFIFO mode's 112-word clamp below: the cache opens runs only with gxfast=2, which has none)
    if (core->gpu3D.dlWants() && nds_dlcache && n >= 8 && gxFifoDl(channel, srcAddrs[channel], n, gxFifoCount)) return true;
#endif
    if (mode == 7 && n > 112 && !core->gpu3D.gxFast) n = 112; // in GXFIFO mode, only 112 words at a time
                                                                // (gx1 phase 2, gxfast: the FIFO never fills)
    uint32_t src = srcAddrs[channel], done = 0;
    while (done < n) {
        uint8_t *p = src < Memory::MAP_BYTES ? memory.readMap9B[src >> 12] : nullptr;
        if (p && !((uintptr_t)p & 3)) {
            uint32_t k = (0x1000 - (src & 0xFFC)) >> 2; // words left in this 4KB block
            if (k > n - done) k = n - done;
            G3P(G3Probe::dmaBegin(core, src, (const uint32_t *)(p + (src & 0xFFC)), k));
            core->gpu3D.writeGxFifoRun((const uint32_t *)(p + (src & 0xFFC)), k);
            G3P(G3Probe::dmaEnd(core));
            src += k << 2;
            done += k;
        }
        else {
            core->gpu3D.writeGxFifo(0xFFFFFFFF, memory.read<uint32_t>(0, src, false));
            src += 4;
            done++;
        }
    }
    srcAddrs[channel] = src;
    gxFifoCount = done;
    fastRuns++;
    return true;
}

__attribute__((noinline, cold)) void Dma::transferGbaSound(int channel, int srcAddrCnt) {
    LOG_INFO("ARM%d DMA channel %d transferring 4 words from 0x%X to 0x%X in mode 6\n",
        cpu ? 7 : 9, channel, srcAddrs[channel], dstAddrs[channel]);
    for (unsigned int i = 0; i < 4; i++) {
        // Transfer a word
        // GBA sound DMAs always transfer 4 words and never adjust the destination address
        uint32_t value = core->memory.read<uint32_t>(cpu, srcAddrs[channel], false);
        core->memory.write<uint32_t>(cpu, dstAddrs[channel], value, false);

        // Adjust the source address
        if (srcAddrCnt == 0) // Increment
            srcAddrs[channel] += 4;
        else if (srcAddrCnt == 1) // Decrement
            srcAddrs[channel] -= 4;
    }
}

void Dma::transfer(int channel) {
    int dstAddrCnt = (dmaCnt[channel] & 0x00600000) >> 21;
    int srcAddrCnt = (dmaCnt[channel] & 0x01800000) >> 23;
    int mode = (dmaCnt[channel] & 0x38000000) >> 27;
    int gxFifoCount = 0;

    // Perform the transfer
    if (__builtin_expect(core->gbaMode && mode == 6 && (channel == 1 || channel == 2), 0)) { // GBA sound DMA
        transferGbaSound(channel, srcAddrCnt);
    }
    else if (gxFifoFast(channel, mode, srcAddrCnt, dstAddrCnt, gxFifoCount)) {
        // gx1: the GXFIFO run went straight from host memory to the geometry engine (Dma::gxFifoFast above)
    }
    else if (dmaCnt[channel] & BIT(26)) { // Whole word transfer
        LOG_INFO("ARM%d DMA channel %d transferring %d words from 0x%X to 0x%X in mode %d\n",
            cpu ? 7 : 9, channel, wordCounts[channel], srcAddrs[channel], dstAddrs[channel], mode);
        for (unsigned int i = 0; i < wordCounts[channel]; i++) {
            // Transfer a word
            uint32_t value = core->memory.read<uint32_t>(cpu, srcAddrs[channel], false);
            core->memory.write<uint32_t>(cpu, dstAddrs[channel], value, false);

            // Adjust the source address
            if (srcAddrCnt == 0) // Increment
                srcAddrs[channel] += 4;
            else if (srcAddrCnt == 1) // Decrement
                srcAddrs[channel] -= 4;

            // Adjust the destination address
            if (dstAddrCnt == 0 || dstAddrCnt == 3) // Increment
                dstAddrs[channel] += 4;
            else if (dstAddrCnt == 1) // Decrement
                dstAddrs[channel] -= 4;

            // In GXFIFO mode, only send 112 words at a time
            if (mode == 7 && ++gxFifoCount == 112)
                break;
        }
    }
    else { // Half-word transfer
        LOG_INFO("ARM%d DMA channel %d transferring %d half-words from 0x%X to 0x%X in mode %d\n",
            cpu ? 7 : 9, channel, wordCounts[channel], srcAddrs[channel], dstAddrs[channel], mode);
        for (unsigned int i = 0; i < wordCounts[channel]; i++) {
            // Transfer a half-word
            uint16_t value = core->memory.read<uint16_t>(cpu, srcAddrs[channel], false);
            core->memory.write<uint16_t>(cpu, dstAddrs[channel], value, false);

            // Adjust the source address
            if (srcAddrCnt == 0) // Increment
                srcAddrs[channel] += 2;
            else if (srcAddrCnt == 1) // Decrement
                srcAddrs[channel] -= 2;

            // Adjust the destination address
            if (dstAddrCnt == 0 || dstAddrCnt == 3) // Increment
                dstAddrs[channel] += 2;
            else if (dstAddrCnt == 1) // Decrement
                dstAddrs[channel] -= 2;

            // In GXFIFO mode, only send 112 words at a time
            if (mode == 7 && ++gxFifoCount == 112)
                break;
        }
    }

    if (mode == 7) {
        // Don't end a GXFIFO transfer if there are still words left
        wordCounts[channel] -= gxFifoCount;
        if (wordCounts[channel] > 0) {
            // Schedule another transfer immediately if the FIFO is still half empty
            if (core->gpu3D.gxStatForDma() & BIT(25))
                core->schedule(SchedTask(DMA9_TRANSFER0 + (cpu << 2) + channel), 1);
            return;
        }
    }

    if ((dmaCnt[channel] & BIT(25)) && mode != 0) { // Repeat
        // Reload the internal registers on repeat
        wordCounts[channel] = dmaCnt[channel] & 0x001FFFFF;
        if (dstAddrCnt == 3) // Increment and reload
            dstAddrs[channel] = dmaDad[channel];

        // In GXFIFO mode, schedule another transfer immediately if the FIFO is still half empty
        if (mode == 7 && core->gpu3D.gxStatForDma() & BIT(25))
            core->schedule(SchedTask(DMA9_TRANSFER0 + (cpu << 2) + channel), 1);
    }
    else {
        // End the transfer
        dmaCnt[channel] &= ~BIT(31);
        updateArmed();
    }

    // Trigger an end of transfer IRQ if enabled
    if (dmaCnt[channel] & BIT(30))
        core->interpreter[cpu].sendInterrupt(8 + channel);
}

// ev1 class S: DMA starts without the +1 (headless `dmanow=1`; effective with slices=1 only), read at core construction
extern "C" { int nds_dma_now = 0; }
#if defined(NDS_CPU_BLOCK)
#include "../../../core/cpu/cpu_select.h"
#endif
Dma::Dma(Core *core, bool cpu): core(core), cpu(cpu) {
#if defined(NDS_CPU_BLOCK)
    if ((nds_dma_now || nds_loose) && nds_cpu_slices) startDelay = 0; // dec11 loose timing too
#endif
}

// Dma::trigger is in dma.h (ev1)
__attribute__((noinline)) void Dma::scheduleTransfer(int i) {
    core->schedule(SchedTask(DMA9_TRANSFER0 + (cpu << 2) + i), startDelay);
}

void Dma::writeDmaSad(int channel, uint32_t mask, uint32_t value) {
    // Write to one of the DMASAD registers
    mask &= ((cpu == 0 || channel != 0) ? 0x0FFFFFFF : 0x07FFFFFF);
    dmaSad[channel] = (dmaSad[channel] & ~mask) | (value & mask);
}

void Dma::writeDmaDad(int channel, uint32_t mask, uint32_t value) {
    // Write to one of the DMADAD registers
    mask &= ((cpu == 0 || channel == 3) ? 0x0FFFFFFF : 0x07FFFFFF);
    dmaDad[channel] = (dmaDad[channel] & ~mask) | (value & mask);
}

void Dma::writeDmaCnt(int channel, uint32_t mask, uint32_t value) {
    uint32_t old = dmaCnt[channel];

    // Write to one of the DMACNT registers
    mask &= ((cpu == 0) ? 0xFFFFFFFF : (channel == 3 ? 0xF7E0FFFF : 0xF7E03FFF));
    // geom-lazy: the GXFIFO words the ARM9's stage holds came before GXFIFO DMA was armed (gpu_3d.cpp gxqClose)
    if (cpu == 0 && __builtin_expect(core->gpu3D.gxqOpen, 0) &&
        (((dmaCnt[channel] & ~mask) | (value & mask)) & 0xB8000000u) == 0xB8000000u)
        core->gpu3D.gxqClose();
    dmaCnt[channel] = (dmaCnt[channel] & ~mask) | (value & mask);
    updateArmed();

    // In GXFIFO mode, schedule a transfer on the channel immediately if the FIFO is already half empty
    // All other modes are only triggered at the moment when the event happens
    // For example, if a word from the DS cart is ready before starting a DMA, the DMA will not be triggered
    if ((dmaCnt[channel] & BIT(31)) && ((dmaCnt[channel] & 0x38000000) >> 27) == 7 && (core->gpu3D.gxStatForDma() & BIT(25)))
        core->schedule(SchedTask(DMA9_TRANSFER0 + (cpu << 2) + channel), startDelay);

    // Don't reload the internal registers unless the enable bit changed from 0 to 1
    if ((old & BIT(31)) || !(dmaCnt[channel] & BIT(31)))
        return;

    // Reload the internal registers
    dstAddrs[channel] = dmaDad[channel];
    srcAddrs[channel] = dmaSad[channel];
    wordCounts[channel] = dmaCnt[channel] & 0x001FFFFF;

    // Schedule a transfer on the channel if it's set to immediate mode
    // Reloading seems to be the only trigger for this, so an enabled channel changed to immediate will never transfer
    // This also means that repeating doesn't work; in this case, the enabled bit is cleared after only one transfer
    if (((dmaCnt[channel] & 0x38000000) >> 27) == 0)
        core->schedule(SchedTask(DMA9_TRANSFER0 + (cpu << 2) + channel), startDelay);

    // dec11 loose timing: a DS-cartridge channel (ARM9 mode 5, ARM7 mode 2: bits 27-29 = 4) enabled after the CPU
    // read words of the transfer itself (cartridge.cpp looseDmaArmed)
    if (core->loose && ((dmaCnt[channel] & 0x38000000) >> 27) == (cpu ? 4u : 5u))
        core->cartridgeNds.looseDmaArmed(cpu);
}

uint32_t Dma::readDmaCnt(int channel) {
    // Read from one of the DMACNT registers
    // The lower half-word isn't readable in GBA mode
    return dmaCnt[channel] & ~(core->gbaMode ? 0x0000FFFF : 0x00000000);
}
