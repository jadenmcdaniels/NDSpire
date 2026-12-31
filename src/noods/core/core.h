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
#include <functional>
#include <string>
#include <vector>

#include "defines.h"
#include "save_states.h"
#include "settings.h"
#include "arm/cp15.h"
#include "arm/interpreter.h"
#include "arm/timers.h"
#include "gpu/gpu.h"
#include "gpu/gpu_2d.h"
#include "gpu/gpu_3d.h"
#include "gpu/gpu_3d_renderer.h"
#include "hle/action_replay.h"
#include "hle/dldi.h"
#include "hle/hle_arm7.h"
#include "hle/hle_bios.h"
#include "io/div_sqrt.h"
#include "io/input.h"
#include "io/ipc.h"
#include "io/rtc.h"
#include "io/spi.h"
#include "io/spu.h"
#include "io/wifi.h"
#include "memory/cartridge.h"
#include "memory/dma.h"
#include "memory/memory.h"

// dec11 loose timing (core.cpp): 1 = the calculator's one fast mode (default), 0 = the exact slice timing
extern "C" int nds_loose;

enum CoreError {
    ERROR_NDS_BIOS = 1,
    ERROR_NDS_FIRM,
    ERROR_ROM
};

// Issue #115: what stands in Core for the DSi's parts of NooDS: AES before cartridgeGba, I2C behind hleBios, NDMA and
// SD/MMC behind Memory, and five tasks. On the 32-bit builds every member keeps its offset, main RAM and what lies behind
// it less the 64 KB that the BIOS arrays gave back (Memory::padBios makes the 80 KB 64): the data cache's sets, the
// on-chip pages (`events` begins one, noods_core.cpp new_core), main RAM at the start of a cache line, and the offsets
// that the code adds as one or two immediates were all measured with them (noods_core.cpp checks the offsets)
enum { CORE_PAD_AES = 3104, CORE_PAD_I2C = 12, CORE_PAD_NDMA = 536, CORE_PAD_TASKS = 60 };

// (A state file holds these numbers, Core::saveState: a task that goes must not give its number to another. The DSi's
// were the last five, 32 to 36)

enum SchedTask {
    UPDATE_RUN,
    RESET_CYCLES,
    CART9_WORD_READY,
    CART7_WORD_READY,
    DMA9_TRANSFER0,
    DMA9_TRANSFER1,
    DMA9_TRANSFER2,
    DMA9_TRANSFER3,
    DMA7_TRANSFER0,
    DMA7_TRANSFER1,
    DMA7_TRANSFER2,
    DMA7_TRANSFER3,
    NDS_SCANLINE256,
    NDS_SCANLINE355,
    GBA_SCANLINE240,
    GBA_SCANLINE308,
    GPU3D_COMMANDS,
    ARM9_INTERRUPT,
    ARM7_INTERRUPT,
    NDS_SPU_SAMPLE,
    GBA_SPU_SAMPLE,
    TIMER9_OVERFLOW0,
    TIMER9_OVERFLOW1,
    TIMER9_OVERFLOW2,
    TIMER9_OVERFLOW3,
    TIMER7_OVERFLOW0,
    TIMER7_OVERFLOW1,
    TIMER7_OVERFLOW2,
    TIMER7_OVERFLOW3,
    WIFI_COUNT_MS,
    WIFI_TRANS_REPLY,
    WIFI_TRANS_ACK,
#ifdef NDS_EV_PROBE
    EV_PROBE, // ev1's measurement build only (make EVPROBE=1; core.cpp nds_ev_probe): a no-op event
#endif
    MAX_TASKS
};

struct SchedEvent {
    SchedTask task;
    uint32_t cycles;

#line 116 // (issue #115: the line pgo/ knows what follows by)
    SchedEvent(SchedTask task, uint32_t cycles): task(task), cycles(cycles) {}
    SchedEvent(): task(MAX_TASKS), cycles(0) {}
    bool operator<(const SchedEvent &event) const { return cycles < event.cycles; }
};

// The scheduler's sorted event list (M2: was a std::vector, whose erase of the first event and insert in the middle
// were memmove calls). Same order as NooDS's: sorted by cycles, a new event after every event with the same or fewer
// cycles (std::upper_bound + insert). gx1: kept in descending order, the next event last (data[n - 1]): taking it is
// n--, and a new event, which is nearly always one of the soonest (a DMA at +1, the geometry batch, an IRQ), walks
// back only over the events due before it (M2's ascending array walked over every later one: 8.5 moves per insert
// on MKDS). An inline array of 64 events (MKDS/NSMB/Platinum have 8-13 pending); more grow onto the heap.
// nds4nspire M3c: headCycles mirrors the first event's cycles (0xFFFFFFFF when empty) at a fixed address, for the
// block interpreter's driver in C (src/core/cpu/interp.c); every method that changes the head updates it (resetCycles
// subtracts from the events through operator[] and then schedules, which updates it)
class EventQueue {
public:
    uint32_t headCycles = 0xFFFFFFFF;
    size_t size() const { return n; }
    SchedEvent &operator[](size_t i) { return data[n - 1 - i]; } // i = 0: the next event
    SchedEvent *begin() { return data + n - 1; }
    void erase(SchedEvent *first) { // the first event only (the interpreter's loops)
        (void)first;
        n--;
        updateHead();
    }
    void clear() { n = 0; updateHead(); }
    bool remove(SchedTask task) { // spu3: the soonest event of this task, the others' order kept
        for (uint32_t i = n; i-- > 0;)
            if (data[i].task == task) {
                for (; i + 1 < n; i++) data[i] = data[i + 1];
                n--;
                updateHead();
                return true;
            }
        return false;
    }
    void push_back(const SchedEvent &event) { // after every event (loadState refills in order)
        if (n == cap) grow();
        for (uint32_t i = n; i > 0; i--) data[i] = data[i - 1];
        data[0] = event;
        n++;
        updateHead();
    }
    void insertSorted(const SchedEvent &event) {
        // Equivalent to inserting at std::upper_bound: the events due no later than it stay before it
        if (n == cap) grow();
        SchedEvent *d = data;
        uint32_t i = n, c = event.cycles;
        while (i > 0 && d[i - 1].cycles <= c) {
            d[i] = d[i - 1];
            i--;
        }
        d[i] = event;
        n++;
        headCycles = d[n - 1].cycles;
    }
    EventQueue() {}
    ~EventQueue() { if (data != inl) delete[] data; }
    EventQueue(const EventQueue &) = delete;
    EventQueue &operator=(const EventQueue &) = delete;

private:
    uint32_t n = 0, cap = 64;
    SchedEvent *data = inl;
    SchedEvent inl[64];
    void updateHead() { headCycles = n ? data[n - 1].cycles : 0xFFFFFFFF; }
    void grow() {
        SchedEvent *nd = new SchedEvent[cap * 2];
        for (uint32_t i = 0; i < n; i++) nd[i] = data[i];
        if (data != inl) delete[] data;
        data = nd;
        cap *= 2;
    }
};

// A scheduled task: a plain function and its object and argument (gx1: was std::function<void()> over std::bind,
// two indirect calls and a member-pointer adjustment per event); called as before, tasks[task]()
struct SchedTaskFn {
    void (*fn)(void *obj, int arg) = nullptr;
    void *obj = nullptr;
    int arg = 0;
    void operator()() const { fn(obj, arg); }
};

class Core {
public:
    int id = 0;
    int error = 0; // CoreError, set by the constructor instead of throwing (0 = ok)
    int fps = 0;
    bool arm7Hle = false;
    bool gbaMode = false;

    ActionReplay actionReplay;
    // A block that a card read brings, 512 bytes as the DS's SDK reads them (Cartridge::loadRomSection), in a part of the
    // pad: it lies beside the card's registers, which the loop that reads it goes through as well. Each read allocated
    // one before, wherever the heap had a hole
    uint8_t padAes[CORE_PAD_AES - 0x200], cardBlock[0x200];
#line 210 // (issue #115: the line pgo/ knows what follows by)
    CartridgeGba cartridgeGba;
    CartridgeNds cartridgeNds;
    Cp15 cp15;
    DivSqrt divSqrt;
    Dldi dldi;
    Dma dma[2];
    Gpu gpu;
    Gpu2D gpu2D[2];
    Gpu3D gpu3D;
    Gpu3DRenderer gpu3DRenderer;
    HleArm7 hleArm7;
    HleBios hleBios[3];
    // (issue #115: the pads, see CORE_PAD_AES above)
    uint8_t padI2c[CORE_PAD_I2C];
    Input input;
    Interpreter interpreter[2];
    Ipc ipc;
    Memory memory;
    uint8_t padNdma[CORE_PAD_NDMA];
    Rtc rtc;
    SaveStates saveStates;
    Spi spi;
    Wifi wifi;

    // perf/core-stack (after perf/sram-rank a67b2a9): the scheduler's members, then the CPU-side flags, the ARM timers
    // and the sound unit, in one run that starts at a 4 KB page boundary (noods_core.cpp new_core places g_core so that
    // `events` does): events to Spu's first 0xb68 bytes (its registers, the mixer's channel records, the window state)
    // share one page, a level-2 data page of the on-chip SRAM mover (interp_glue.cpp sram_regions2 bit 4), which frees
    // the page the sound unit had for the core's own stack's top page (bit 1024). noods_core.cpp checks the fit at
    // compile time. Before: spu, timers, wifi, then blk, the flags, events, tasks, globalCycles.
    EventQueue events;
    SchedTaskFn tasks[MAX_TASKS];
    uint8_t padTasks[CORE_PAD_TASKS];
    uint32_t globalCycles = 0;

#ifdef NDS_CPU_BLOCK
    void *blk = nullptr; // nds4nspire M3a block interpreter context (src/core/cpu/interp_glue.cpp), null = NooDS's
    friend struct BlkGlue;
#endif
#ifdef NO_THREADS
    // Single-threaded build: 1-byte non-atomic flag avoids cold __sync_synchronize / __atomic_exchange_1 libcalls on ARMv5
    struct PlainAtomicBool {
        bool v = false;
        PlainAtomicBool(bool x = false): v(x) {}
        bool load() const { return v; }
        void store(bool x) { v = x; }
        bool exchange(bool x) { bool old = v; v = x; return old; }
        operator bool() const { return v; }
    };
    static_assert(sizeof(PlainAtomicBool) == 1, "Core::running byte size");
    PlainAtomicBool running;
#else
    std::atomic<bool> running;
#endif
    uint8_t runMode = 0; // 0 = both (NDS), 1 = ARM9 only, 2 = ARM7 only, 3 = both halted, 4 = other (GBA)
    uint8_t drvExit = 0; // 1 = endFrame / request_stop / mode exit must return to caller
    // dec11 loose timing (nds_loose, read at construction; slice mode only): DraStic-style relaxed device timing, the
    // calculator's one fast mode (core.cpp "loose")
    uint8_t loose = 0;
    Timers timers[2];
    Spu spu;

    Core(std::string ndsRom = "", std::string gbaRom = "", int id = 0, int ndsRomFd = -1, int gbaRomFd = -1,
        int ndsSaveFd = -1, int gbaSaveFd = -1, int ndsStateFd = -1, int gbaStateFd = -1, int ndsCheatFd = -1);
    void saveState(FILE *file);
    void loadState(FILE *file);

    void runCore() { (*runFunc)(*this); }
    void schedule(SchedTask task, uint32_t cycles);
    bool unschedule(SchedTask task) { return events.remove(task); } // spu3: the SPU's sparse event (silent mode 2)
    void enterGbaMode();
    void endFrame();

private:
    bool realGbaBios;
    void (*runFunc)(Core&) = &Interpreter::runCoreNds;

    void updateRun();
    void resetCycles();
    void setTask(SchedTask t, void (*fn)(void *, int), void *obj, int arg = 0) { tasks[t].fn = fn; tasks[t].obj = obj; tasks[t].arg = arg; }

public:
    GpuTurn gpuTurn; // dec05 twod (gpu.h): last, so that no other member moves
    Arm7FastState arm7Fast; // dec09 arm7hle: after gpuTurn so no earlier member shifts
    // perf/snd-hle2: the audible ARM7 SND HLE of this Core (hle/snd_hle.h; null with the key off). In the Core's 4 bytes
    // of tail padding: sizeof(Core) and every member's offset are the base's
    class SndHle *sndHle = nullptr;
};

// dec05 twod: Gpu's helpers that read Core::gpuTurn (gpu.h)
inline bool Gpu::canSkipFullFrame(int e) const {
    if (!out565 || stripFn || stripScreen[e] < 0 || stripNext[e] != 0) return false;
    int s = stripScreen[e];
    const GpuTurn &t = core->gpuTurn;
    return frameBufOwner[s] == e || (t.at[s] && t.owner[s] == e);
}
inline void Gpu::skipStripFrame(int e) {
    stripNext[e] = 192;
    int s = stripScreen[e];
    GpuTurn &t = core->gpuTurn;
    t.skipped[e] = (s >= 0 && t.at[s] && frameBufOwner[s] != e) ? 1 : 2;
}
inline void Gpu::markFrameBufOwner(int e) {
    int s = stripScreen[e];
    if (s < 0 || stripNext[e] != 192) return;
    if (core->gpuTurn.at[s]) core->gpuTurn.claim[e] = 1; // a whole frame went into the target: its own once handed out
    else frameBufOwner[s] = (int8_t)e;
}
inline uint32_t *Gpu::scratchRowFor(int e, int line) {
    GpuTurn &t = core->gpuTurn;
    return (stripScreen[e] >= 0 && t.at[stripScreen[e]]) ? t.rows[e][line & 1] : scratchRow;
}
inline uint8_t Gpu::turnStateOf(int s) const { return core->gpuTurn.state[s]; }
inline bool Gpu::stripBatchTarget(int e, int y_from, uint16_t *&fb565, uint16_t *&turn_at, int &turn_pitch_bytes) const {
    if (!out565 || stripFn) return false;
    int s = stripScreen[e];
    if (s < 0 || y_from != stripNext[e]) return false;
    const GpuTurn &t = core->gpuTurn;
    if (t.at[s]) {
        fb565 = nullptr;
        turn_at = t.at[s];
        turn_pitch_bytes = (int)(t.atPitch[s] * 2);
    } else {
        fb565 = (uint16_t *)frameBuf[s];
        turn_at = nullptr;
        turn_pitch_bytes = 0;
    }
    return true;
}
