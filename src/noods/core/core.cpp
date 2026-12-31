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

#include <algorithm>
#include <cstring>
#include <thread>

#include "core.h"
#ifdef NDS_CPU_BLOCK
#include "../../core/cpu/cpu_select.h"
#endif

// ev1 measurement build (make EVPROBE=1, build/evprobe; FINDINGS Part 24): headless evprobe=N adds no-op events to price
// one: 1 = one a line 777 cycles after the line start, 2 = two a line (+777, +1777), 3 = one a line at the HBlank time
// right after NDS_SCANLINE256 (no new deadline: the queue's cost alone). The PC build also counts the events by task,
// those run while both CPUs are halted (runCoreNone) apart, and prints the running totals on stderr at the frames
// listed in the environment variable EVSTAT (e.g. EVSTAT=3399,3699). Other builds have none of it.
extern "C" { int nds_ev_probe = 0; }
#ifdef NDS_EV_PROBE
static int probeTog;
#ifndef __arm__
static unsigned long long evsSched[MAX_TASKS], evsNone[MAX_TASKS];
static unsigned evsFrame;
extern "C" void nds_evstat_none(int task) { if ((unsigned) task < MAX_TASKS) evsNone[task]++; }
extern "C" void nds_evstat_frame()
{
    const char *e = getenv("EVSTAT");
    if (e) {
        char buf[32];
        snprintf(buf, sizeof buf, ",%u,", evsFrame);
        std::string l = std::string(",") + e + ",";
        if (l.find(buf) != std::string::npos)
            for (int t = 0; t < MAX_TASKS; t++)
                if (evsSched[t]) fprintf(stderr, "EVSTAT %u task %d sched %llu none %llu\n", evsFrame, t, evsSched[t], evsNone[t]);
    }
    evsFrame++;
}
#endif
#endif

// dec11 loose timing (DEVNOTES "dec11-cputime"; headless loose=0|1, default 1): DraStic-style relaxed device timing,
// the calculator's one fast mode. Read when a core is built and effective in slice mode only (nds_cpu_slices; the
// exact NooDS mode never changes). What it switches, each a timing relaxation that no guest can rely on more than on
// real hardware's own variation:
//   - the geometry engine's batched lazy drain (gpu_3d.cpp gxFast 2, the old headless gxfast=2) unless gxfast=1;
//   - with no sound device, the SPU's sparse event (spu.cpp silent mode 2, the old spusilent=2) instead of one event
//     a sample (mode 1); mixing (a sound device) is untouched;
//   - DMA starts at their trigger's time instead of one cycle later (dma.cpp startDelay 0, the old dmanow=1);
//   - the cartridge's next word ready as soon as the last one is read (cartridge.cpp readRomDataIn), not one event
//     20 / 32 cycles later (wordCycles), while no DS-cartridge DMA is armed; the first word of a block keeps its delay.
// Nothing is game-specific; nothing changes a state file's format (a state saved either way loads either way).
extern "C" { int nds_loose = 1; }

Core::Core(std::string ndsRom, std::string gbaRom, int id, int ndsRomFd, int gbaRomFd,
    int ndsSaveFd, int gbaSaveFd, int ndsStateFd, int gbaStateFd, int ndsCheatFd):
        id(id), actionReplay(this), cartridgeGba(this), cartridgeNds(this), cp15(this), divSqrt(this), dldi(
        this), dma { Dma(this, 0), Dma(this, 1) }, gpu(this), gpu2D { Gpu2D(this, 0), Gpu2D(this, 1) }, gpu3D(this),
        gpu3DRenderer(this), hleArm7(this), hleBios { HleBios(this, 0, HleBios::swiTable9), HleBios(this, 1, HleBios::
        swiTable7), HleBios(this, 1, HleBios::swiTableGba) }, input(this), interpreter { Interpreter(
        this, 0), Interpreter(this, 1) }, ipc(this), memory(this), rtc(this),
        saveStates(this), spi(this), wifi(this), timers { Timers(this, 0), Timers(this, 1) }, spu(this) {
#ifdef NDS_CPU_BLOCK
    loose = (nds_loose && nds_cpu_slices) ? 1 : 0; // dec11 loose timing (above)
#endif
    updateRun();

    // Try to load BIOS and firmware; require DS files when not direct booting
    bool req = !Settings::directBoot || (ndsRom == "" && gbaRom == "" && ndsRomFd == -1 && gbaRomFd == -1);
    if (!memory.loadBios9() && req) { error = ERROR_NDS_BIOS; return; }
    if (!memory.loadBios7() && req) { error = ERROR_NDS_BIOS; return; }
    if (!spi.loadFirmware() && req) { error = ERROR_NDS_FIRM; return; }
    realGbaBios = memory.loadGbaBios();

#line 92 // (issue #115: the line pgo/ knows what follows by)
    // Define the tasks that can be scheduled
    // (gx1: plain function, object and argument per task; same functions and arguments as NooDS's std::bind table)
    setTask(UPDATE_RUN, [](void *o, int) { ((Core*)o)->updateRun(); }, this);
    setTask(RESET_CYCLES, [](void *o, int) { ((Core*)o)->resetCycles(); }, this);
    setTask(CART9_WORD_READY, [](void *o, int a) { ((CartridgeNds*)o)->wordReady(a); }, &cartridgeNds, 0);
    setTask(CART7_WORD_READY, [](void *o, int a) { ((CartridgeNds*)o)->wordReady(a); }, &cartridgeNds, 1);
    for (int i = 0; i < 4; i++) {
        setTask(SchedTask(DMA9_TRANSFER0 + i), [](void *o, int a) { ((Dma*)o)->transfer(a); }, &dma[0], i);
        setTask(SchedTask(DMA7_TRANSFER0 + i), [](void *o, int a) { ((Dma*)o)->transfer(a); }, &dma[1], i);
        setTask(SchedTask(TIMER9_OVERFLOW0 + i), [](void *o, int a) { ((Timers*)o)->overflow(a); }, &timers[0], i);
        setTask(SchedTask(TIMER7_OVERFLOW0 + i), [](void *o, int a) { ((Timers*)o)->overflow(a); }, &timers[1], i);
    }
    setTask(NDS_SCANLINE256, [](void *o, int) { ((Gpu*)o)->scanline256(); }, &gpu);
    setTask(NDS_SCANLINE355, [](void *o, int) { ((Gpu*)o)->scanline355(); }, &gpu);
    setTask(GBA_SCANLINE240, [](void *o, int) { ((Gpu*)o)->gbaScanline240(); }, &gpu);
    setTask(GBA_SCANLINE308, [](void *o, int) { ((Gpu*)o)->gbaScanline308(); }, &gpu);
    setTask(GPU3D_COMMANDS, [](void *o, int) { Gpu3D *g = (Gpu3D*)o; g->runCommands(); if (g->gxPending) g->gxDrain(); }, &gpu3D);
    setTask(ARM9_INTERRUPT, [](void *o, int) { ((Interpreter*)o)->interrupt(); }, &interpreter[0]);
    setTask(ARM7_INTERRUPT, [](void *o, int) { ((Interpreter*)o)->interrupt(); }, &interpreter[1]);
    setTask(NDS_SPU_SAMPLE, [](void *o, int) { ((Spu*)o)->runSample(); }, &spu);
    setTask(GBA_SPU_SAMPLE, [](void *o, int) { ((Spu*)o)->runGbaSample(); }, &spu);
    setTask(WIFI_COUNT_MS, [](void *o, int) { ((Wifi*)o)->countMs(); }, &wifi);
    setTask(WIFI_TRANS_REPLY, [](void *o, int) { ((Wifi*)o)->transmitPacket(CMD_REPLY); }, &wifi);
    setTask(WIFI_TRANS_ACK, [](void *o, int) { ((Wifi*)o)->transmitPacket(CMD_ACK); }, &wifi);
#ifdef NDS_EV_PROBE
    setTask(EV_PROBE, [](void *o, int) { if (nds_ev_probe == 2 && (probeTog ^= 1)) ((Core*)o)->schedule(EV_PROBE, 1000); }, this);
#endif

    // Schedule initial tasks for NDS mode
    schedule(RESET_CYCLES, 0x7FFFFFFF);
    schedule(NDS_SCANLINE256, 256 * 6);
    schedule(NDS_SCANLINE355, 355 * 6);
    schedule(NDS_SPU_SAMPLE, 512 * 2);

    // Initialize memory maps and anything else that needs it
    memory.updateMap9(0x00000000, 0xFFFFFFFF);
    memory.updateMap7(0x00000000, 0xFFFFFFFF);
    interpreter[0].init();
    interpreter[1].init();

    if (gbaRom != "" || gbaRomFd != -1) {
        // Load a GBA ROM
        if (!cartridgeGba.setRom(gbaRom, gbaRomFd, gbaSaveFd, gbaStateFd, -1)) {
            error = ERROR_ROM;
            return;
        }

        // Enable GBA mode right away if direct boot is enabled
        if (Settings::directBoot && ndsRom == "" && ndsRomFd == -1) {
            memory.write<uint16_t>(0, 0x4000304, 0x8003); // POWCNT1
            enterGbaMode();
        }
    }

    if (ndsRom != "" || ndsRomFd != -1) {
        // Load an NDS ROM
        if (!cartridgeNds.setRom(ndsRom, ndsRomFd, ndsSaveFd, ndsStateFd, ndsCheatFd)) {
            error = ERROR_ROM;
            return;
        }

        // Load cheats if any exist
        actionReplay.loadCheats();

        // Prepare to boot the NDS ROM directly if direct boot is enabled
        if (Settings::directBoot) {
            // Set some registers as the BIOS/firmware would
            cp15.write(1, 0, 0, 0x0005707D); // CP15 Control
            cp15.write(9, 1, 0, 0x0300000A); // Data TCM base/size
            cp15.write(9, 1, 1, 0x00000020); // Instruction TCM size
            memory.write<uint8_t>(0, 0x4000247, 0x03); // WRAMCNT
            memory.write<uint8_t>(0, 0x4000300, 0x01); // POSTFLG (ARM9)
            memory.write<uint8_t>(1, 0x4000300, 0x01); // POSTFLG (ARM7)
            memory.write<uint16_t>(0, 0x4000304, 0x0001); // POWCNT1
            memory.write<uint16_t>(1, 0x4000504, 0x0200); // SOUNDBIAS

            // Set some memory values as the BIOS/firmware would
            memory.write<uint32_t>(0, 0x2FFF800, 0x00001FC2); // Chip ID 1
            memory.write<uint32_t>(0, 0x2FFF804, 0x00001FC2); // Chip ID 2
            memory.write<uint16_t>(0, 0x2FFF850, 0x5835); // ARM7 BIOS CRC
            memory.write<uint16_t>(0, 0x2FFF880, 0x0007); // Message from ARM9 to ARM7
            memory.write<uint16_t>(0, 0x2FFF884, 0x0006); // ARM7 boot task
            memory.write<uint32_t>(0, 0x2FFFC00, 0x00001FC2); // Copy of chip ID 1
            memory.write<uint32_t>(0, 0x2FFFC04, 0x00001FC2); // Copy of chip ID 2
            memory.write<uint16_t>(0, 0x2FFFC10, 0x5835); // Copy of ARM7 BIOS CRC
            memory.write<uint16_t>(0, 0x2FFFC40, 0x0001); // Boot indicator

            cartridgeNds.directBoot();
            interpreter[0].directBoot();
            interpreter[1].directBoot();
            spi.directBoot();
        }
    }

    // Initialize HLE ARM7 if enabled in DS mode
    if (!gbaMode && Settings::arm7Hle) {
        arm7Hle = true;
        hleArm7.init();
    }

    // Let the core run
    running.store(true);
}

#line 351 // (issue #115: the line pgo/ knows what follows by)
void Core::saveState(FILE *file) {
    // Ensure ARM7 timers and scheduler events are saved in canonical unscaled form
    hleArm7.fastBeforeSave();

    // Write state data to the file
    fwrite(&arm7Hle, sizeof(arm7Hle), 1, file);
    fwrite(&gbaMode, sizeof(gbaMode), 1, file);
    fwrite(&globalCycles, sizeof(globalCycles), 1, file);

    // Parse the scheduler and save its events
    uint32_t count = events.size();
    fwrite(&count, sizeof(count), 1, file);
    for (uint32_t i = 0; i < count; i++) {
        // Two 32-bit fields: SchedTask is a short enum on ARM, so the struct's padding differs between builds
        uint32_t fields[2] = { (uint32_t)events[i].task, events[i].cycles };
        fwrite(fields, 4, 2, file);
    }
}

#line 371 // (issue #115: the line pgo/ knows what follows by)
void Core::loadState(FILE *file) {
    hleArm7.fastDisable();

    // Read state data from the file
    fread(&arm7Hle, sizeof(arm7Hle), 1, file);
    uint8_t skipped;
    if (saveStates.dsiFields()) fread(&skipped, 1, 1, file); // (dsiMode, in a state from before version 13)
    fread(&gbaMode, sizeof(gbaMode), 1, file);
    fread(&globalCycles, sizeof(globalCycles), 1, file);

    // Reset the scheduler and refill it with loaded events
    events.clear();
    uint32_t count = 0;
    SchedEvent event(MAX_TASKS, 0);
    fread(&count, sizeof(count), 1, file);
    for (uint32_t i = 0; i < count; i++) {
        uint32_t fields[2];
        if (fread(fields, 4, 2, file) != 2) break; // (a file cut short here: the load fails at its end)
        if (fields[0] >= MAX_TASKS) continue; // (no task of this build: the DSi's, or 82b2356's 37, snd_hle.cpp loadTrailer)
        event.task = (SchedTask)fields[0];
        event.cycles = fields[1];
        events.push_back(event);
    }

    // Update the run function pointer
    drvExit = 1;
    updateRun();
}

#line 398 // (issue #115: the line pgo/ knows what follows by)
void Core::updateRun() {
    // Set the run function based on active CPUs and core mode
    if (interpreter[0].halted && interpreter[1].halted) {
        runFunc = &Interpreter::runCoreNone;
        runMode = gbaMode ? 4 : 3;
    }
    else if (gbaMode) {
        runFunc = &Interpreter::runCoreSingle<true, 0>;
        runMode = 4;
    }
    else if (!interpreter[0].halted && !interpreter[1].halted) {
        runFunc = &Interpreter::runCoreNds;
        runMode = 0;
    }
    else if (interpreter[0].halted) {
        runFunc = &Interpreter::runCoreSingle<true, 1>;
        runMode = 2;
    }
    else {
        runFunc = &Interpreter::runCoreSingle<false, 0>;
        runMode = 1;
    }
    running.store(false);
}

#line 427 // (issue #115: the line pgo/ knows what follows by)
void Core::resetCycles() {
    // Reset the global cycle count periodically to prevent overflow
    for (size_t i = 0; i < events.size(); i++)
        events[i].cycles -= globalCycles;
    for (int i = 0; i < 2; i++)
        interpreter[i].resetCycles(), timers[i].resetCycles();
    spu.lateShift(globalCycles); // ev1 spuev
    globalCycles -= globalCycles;
    schedule(RESET_CYCLES, 0x7FFFFFFF);
}

void Core::schedule(SchedTask task, uint32_t cycles) {
    // Add a task to the scheduler, sorted by least to most cycles until execution
    SchedEvent event(task, globalCycles + cycles);
    events.insertSorted(event);
#if defined(NDS_EV_PROBE) && !defined(__arm__)
    evsSched[task]++;
#endif
}

void Core::enterGbaMode() {
    hleArm7.fastDisable();

    // Switch to GBA mode
    gbaMode = true;
    drvExit = 1;
    interpreter[0].halt(2);
    updateRun();

    // Reset the scheduler and schedule initial tasks for GBA mode
    events.clear();
    schedule(RESET_CYCLES, 1);
    schedule(GBA_SCANLINE240, 240 * 4);
    schedule(GBA_SCANLINE308, 308 * 4);
    schedule(GBA_SPU_SAMPLE, 512);

    // Reset the system for GBA mode
    memory.updateMap7(0x00000000, 0xFFFFFFFF);
    interpreter[1].init();
    rtc.reset();

    // Set VRAM blocks A and B to plain access mode
    // This is used by the GPU to access the VRAM borders
    memory.write<uint8_t>(0, 0x4000240, 0x80); // VRAMCNT_A
    memory.write<uint8_t>(0, 0x4000241, 0x80); // VRAMCNT_B

    // Disable HLE BIOS if a real one was loaded
    if (realGbaBios) {
        interpreter[1].bios = nullptr;
        return;
    }

    // Enable HLE BIOS and boot the GBA ROM directly
    interpreter[1].bios = &hleBios[2];
    interpreter[1].directBoot();
    memory.write<uint16_t>(1, 0x4000088, 0x200); // SOUNDBIAS
}

void Core::endFrame() {
    // Break execution at the end of a frame and count it
    drvExit = 1;
    running.store(false);

    // Run HLE ARM7 per-frame tasks if enabled, or update silent ARM7 fast-path
    if (arm7Hle)
        hleArm7.runFrame();
    else
        hleArm7.fastFrame();

    // The once-a-second FPS counter (double, std::chrono) is dropped; the frontend counts frames

    // Schedule WiFi updates only when needed
    if (wifi.shouldSchedule())
        wifi.scheduleInit();
}
