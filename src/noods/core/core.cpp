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
        id(id), actionReplay(this), aes(this), cartridgeGba(this), cartridgeNds(this), cp15(this), divSqrt(this), dldi(
        this), dma { Dma(this, 0), Dma(this, 1) }, gpu(this), gpu2D { Gpu2D(this, 0), Gpu2D(this, 1) }, gpu3D(this),
        gpu3DRenderer(this), hleArm7(this), hleBios { HleBios(this, 0, HleBios::swiTable9), HleBios(this, 1, HleBios::
        swiTable7), HleBios(this, 1, HleBios::swiTableGba) }, i2c(this), input(this), interpreter { Interpreter(
        this, 0), Interpreter(this, 1) }, ipc(this), memory(this), ndma { Ndma(this, 0), Ndma(this, 1) }, rtc(this),
        saveStates(this), sdMmc(this), spi(this), wifi(this), timers { Timers(this, 0), Timers(this, 1) }, spu(this) {
#ifdef NDS_CPU_BLOCK
    loose = (nds_loose && nds_cpu_slices) ? 1 : 0; // dec11 loose timing (above)
#endif
    // Set DSi mode now and ignore changes to it later
    dsiMode = false; // DSi mode is dropped (original: Settings::dsiMode)
    updateRun();

    // Try to load BIOS and firmware; require DS files when not direct booting
    bool req = !Settings::directBoot || dsiMode || (ndsRom == "" && gbaRom == "" && ndsRomFd == -1 && gbaRomFd == -1);
    if (!memory.loadBios9() && req) { error = ERROR_NDS_BIOS; return; }
    if (!memory.loadBios7() && req) { error = ERROR_NDS_BIOS; return; }
    if (!spi.loadFirmware() && req) { error = ERROR_NDS_FIRM; return; }
    realGbaBios = memory.loadGbaBios();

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
    setTask(AES_UPDATE, [](void *o, int) { ((Aes*)o)->update(); }, &aes);
    setTask(NDMA9_UPDATE, [](void *o, int) { ((Ndma*)o)->update(); }, &ndma[0]);
    setTask(NDMA7_UPDATE, [](void *o, int) { ((Ndma*)o)->update(); }, &ndma[1]);
    setTask(SDMMC_READ_BLOCK, [](void *o, int) { ((SdMmc*)o)->readBlock(); }, &sdMmc);
    setTask(SDMMC_WRITE_BLOCK, [](void *o, int) { ((SdMmc*)o)->writeBlock(); }, &sdMmc);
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
    gpu.init();

    // HLE boot stage 1 in DSi mode since it's not easily dumpable
    if (dsiMode) {
        // Read the stage 2 header
        uint8_t header[0x200];
        FILE *nand = fopen(Settings::dsiNandPath.c_str(), "rb");
        if (!nand) { error = ERROR_DSI_NAND; return; }
        fseek(nand, 0x200, SEEK_SET);
        fread(header, sizeof(uint8_t), 0x200, nand);

        // Apply the header's WRAM mappings
        memory.writeWramCnt(header[0x1AF]);
        for (int i = 0; i < 4; i++) {
            memory.writeMbk1(i, header[0x180 + i]);
            memory.writeMbk23(i + 0, header[0x184 + i]);
            memory.writeMbk23(i + 4, header[0x188 + i]);
            memory.writeMbk45(i + 0, header[0x18C + i]);
            memory.writeMbk45(i + 4, header[0x190 + i]);
            if (i >= 2) continue;
            memory.writeMbk6(i, -1, U8TO32(header, 0x194 + i * 0xC));
            memory.writeMbk7(i, -1, U8TO32(header, 0x198 + i * 0xC));
            memory.writeMbk8(i, -1, U8TO32(header, 0x19C + i * 0xC));
        }

        // Normally, a Y-key is extracted from an RSA block and used to generate the final key
        // Just hardcode the result here instead, to avoid needing the RSA key
        aes.writeKey(0, 0, -1, 0x8080EE98);
        aes.writeKey(0, 1, -1, 0xF6B46C00);
        aes.writeKey(0, 2, -1, 0x626EC23A);
        aes.writeKey(0, 3, -1, 0xAD34ECF9);

        // Extract ARM9 code details and load the code itself
        uint32_t offset9 = U8TO32(header, 0x20);
        uint32_t size9 = U8TO32(header, 0x24);
        uint32_t entry9 = interpreter[0].entryAddr = U8TO32(header, 0x28);
        uint32_t align9 = U8TO32(header, 0x2C);
        uint8_t *code9 = new uint8_t[size9];
        fseek(nand, offset9, SEEK_SET);
        fread(code9, sizeof(uint8_t), size9, nand);

        // Configure AES for CTR decryption with IV based on aligned ARM9 code size
        aes.writeBlkcnt(-1, size9 << 12);
        aes.writeIv(0, -1, align9);
        aes.writeIv(1, -1, -align9);
        aes.writeIv(2, -1, ~align9);
        aes.writeIv(3, -1, 0);
        aes.writeCnt(-1, 0xA000C000);

        // Send ARM9 code through the AES engine and write it to memory
        for (int i = 0; i < size9 / 64; i++) {
            for (int j = 0; j < 64; j += 4)
                aes.writeWrfifo(-1, U8TO32(code9, i * 64 + j));
            aes.update();
            for (int j = 0; j < 64; j += 4)
                memory.write<uint32_t>(0, entry9 + i * 64 + j, aes.readRdfifo());
            aes.update();
        }

        // Reset the AES FIFO
        aes.writeCnt(-1, 0xC00);

        // Extract ARM7 code details and load the code itself
        uint32_t offset7 = U8TO32(header, 0x30);
        uint32_t size7 = U8TO32(header, 0x34);
        uint32_t entry7 = interpreter[1].entryAddr = U8TO32(header, 0x38);
        uint32_t align7 = U8TO32(header, 0x3C);
        uint8_t *code7 = new uint8_t[size7];
        fseek(nand, offset7, SEEK_SET);
        fread(code7, sizeof(uint8_t), size7, nand);

        // Configure AES for CTR decryption with IV based on aligned ARM7 code size
        aes.writeBlkcnt(-1, size7 << 12);
        aes.writeIv(0, -1, align7);
        aes.writeIv(1, -1, -align7);
        aes.writeIv(2, -1, ~align7);
        aes.writeIv(3, -1, 0);
        aes.writeCnt(-1, 0xA000C000);

        // Send ARM7 code through the AES engine and write it to memory
        for (int i = 0; i < size7 / 64; i++) {
            for (int j = 0; j < 64; j += 4)
                aes.writeWrfifo(-1, U8TO32(code7, i * 64 + j));
            aes.update();
            for (int j = 0; j < 64; j += 4)
                memory.write<uint32_t>(1, entry7 + i * 64 + j, aes.readRdfifo());
            aes.update();
        }

        // Clean up what was used
        delete[] code9;
        delete[] code7;
        fclose(nand);

        // Map Instruction TCM to its entire available space
        cp15.write(1, 0, 0, 0x0005707D); // Control
        cp15.write(9, 1, 1, 0x00000020); // ITCM size

        // Copy some keys from BIOS9 to ITCM
        for (int i = 0; i < 0x400; i += 4)
            memory.write<uint32_t>(0, 0x1FFC400 + i, memory.read<uint32_t>(0, 0xFFFF87F4 + i));
        for (int i = 0; i < 0x80; i += 4)
            memory.write<uint32_t>(0, 0x1FFC800 + i, memory.read<uint32_t>(0, 0xFFFF9920 + i));
        for (int i = 0; i < 0x1048; i += 4)
            memory.write<uint32_t>(0, 0x1FFC894 + i, memory.read<uint32_t>(0, 0xFFFF99A0 + i));
        for (int i = 0; i < 0x1048; i += 4)
            memory.write<uint32_t>(0, 0x1FFD8DC + i, memory.read<uint32_t>(0, 0xFFFFA9E8 + i));

        // Copy some keys from BIOS7 to WRAM
        for (int i = 0; i < 0x200; i += 4)
            memory.write<uint32_t>(1, 0x3FFC400 + i, memory.read<uint32_t>(1, 0x8188 + i));
        for (int i = 0; i < 0x40; i += 4)
            memory.write<uint32_t>(1, 0x3FFC600 + i, memory.read<uint32_t>(1, 0xB5D8 + i));
        for (int i = 0; i < 0x1048; i += 4)
            memory.write<uint32_t>(1, 0x3FFC654 + i, memory.read<uint32_t>(1, 0xC6D0 + i));
        for (int i = 0; i < 0x1048; i += 4)
            memory.write<uint32_t>(1, 0x3FFD69C + i, memory.read<uint32_t>(1, 0xD718 + i));

        // Initialize SD/MMC and fill in the info struct
        uint32_t *mmcCid = sdMmc.init();
        for (int i = 0; i < 0x10; i += 4)
            memory.write<uint32_t>(1, 0x3FFE6E4 + i, mmcCid[i / 4]);

        // Initialize string-based AES slot 0 key X values
        aes.writeKeyx(0, 0, -1, 0x746E694E); // "Nint"
        aes.writeKeyx(0, 1, -1, 0x6F646E65); // "endo"

        // Initialize console-based AES slot 1 key X values
        aes.writeKeyx(1, 0, -1, 0x4E00004A);
        aes.writeKeyx(1, 1, -1, 0x4A00004E);
        aes.writeKeyx(1, 2, -1, sdMmc.readConsoleId(1) ^ 0xC80C4B72);
        aes.writeKeyx(1, 3, -1, sdMmc.readConsoleId(0));

        // Initialize string-based AES slot 2 key X values
        aes.writeKeyx(2, 0, -1, 0x746E694E); // "Nint"
        aes.writeKeyx(2, 1, -1, 0x6F646E65); // "endo"
        aes.writeKeyx(2, 2, -1, 0x00534420); // " DS"

        // Initialize console-based AES slot 3 key X/Y values
        aes.writeKeyx(3, 0, -1, sdMmc.readConsoleId(0));
        aes.writeKeyx(3, 1, -1, sdMmc.readConsoleId(0) ^ 0x24EE6906);
        aes.writeKeyx(3, 2, -1, sdMmc.readConsoleId(1) ^ 0xE65B601D);
        aes.writeKeyx(3, 3, -1, sdMmc.readConsoleId(1));
        aes.writeKeyy(3, 0, -1, 0x0AB9DC76);
        aes.writeKeyy(3, 1, -1, 0xBD4DC4D3);
        aes.writeKeyy(3, 2, -1, 0x202DDD1D);

        interpreter[0].directBoot();
        interpreter[1].directBoot();
    }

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

void Core::saveState(FILE *file) {
    // Ensure ARM7 timers and scheduler events are saved in canonical unscaled form
    hleArm7.fastBeforeSave();

    // Write state data to the file
    fwrite(&arm7Hle, sizeof(arm7Hle), 1, file);
    fwrite(&dsiMode, sizeof(dsiMode), 1, file);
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

void Core::loadState(FILE *file) {
    hleArm7.fastDisable();

    // Read state data from the file
    fread(&arm7Hle, sizeof(arm7Hle), 1, file);
    fread(&dsiMode, sizeof(dsiMode), 1, file);
    fread(&gbaMode, sizeof(gbaMode), 1, file);
    fread(&globalCycles, sizeof(globalCycles), 1, file);

    // Reset the scheduler and refill it with loaded events
    events.clear();
    uint32_t count;
    SchedEvent event(MAX_TASKS, 0);
    fread(&count, sizeof(count), 1, file);
    for (uint32_t i = 0; i < count; i++) {
        uint32_t fields[2];
        fread(fields, 4, 2, file);
        event.task = (SchedTask)fields[0];
        event.cycles = fields[1];
        events.push_back(event);
    }

    // Update the run function pointer
    drvExit = 1;
    updateRun();
}

void Core::updateRun() {
    // Set the run function based on active CPUs and core mode
    if (interpreter[0].halted && interpreter[1].halted) {
        runFunc = &Interpreter::runCoreNone;
        runMode = (gbaMode || dsiMode) ? 4 : 3;
    }
    else if (gbaMode) {
        runFunc = &Interpreter::runCoreSingle<true, 0>;
        runMode = 4;
    }
    else if (dsiMode) {
        runFunc = &Interpreter::runCoreDsi;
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
