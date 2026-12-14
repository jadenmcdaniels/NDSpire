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

#include "core.h"

const char *SaveStates::stateTag = "NOOD";
// 11 (dec09 arm7hle): the parts are those of 10; a state of 11 may have a real ARM7 whose sound driver was sent
// SHARED_WORK(NULL) while the silent SND HLE answered (its 'A7S2' trailer says so), which only this HLE gives back:
// builds before it must not load one. 10 still loads.
const uint32_t SaveStates::stateVersion = 11;

void SaveStates::setPath(std::string path, bool gba) {
    // Set the NDS or GBA state path
    (gba ? gbaPath : ndsPath) = path;
}

void SaveStates::setFd(int fd, bool gba) {
    // Set the NDS or GBA state descriptor
    (gba ? gbaFd : ndsFd) = fd;
}

FILE *SaveStates::openFile(const char *mode) {
    // Open the NDS or GBA state file based on what's running
    if (gbaFd != -1 && (core->gbaMode || ndsFd == -1))
        return fdopen(dup(gbaFd), mode);
    else if (ndsFd != -1)
        return fdopen(dup(ndsFd), mode);
    else if (gbaPath != "" && (core->gbaMode || ndsPath == ""))
        return fopen(gbaPath.c_str(), mode);
    else if (ndsPath != "")
        return fopen(ndsPath.c_str(), mode);
    return nullptr;
}

StateResult SaveStates::checkState() {
    // Try to open the state file, if it exists
    FILE *file = openFile("rb");
    if (!file) return STATE_FILE_FAIL;
    fseek(file, 0, SEEK_END);
    uint32_t size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if (size == 0) { fclose(file); return STATE_FILE_FAIL; } // nds4nspire (review-fe-hw 3): the handle was leaked

    // Get header values from the file for comparison
    uint8_t tag[4];
    uint32_t version;
    fread(tag, sizeof(uint8_t), 4, file);
    fread(&version, sizeof(uint32_t), 1, file);
    fclose(file);

    // Check if the format tag matches
    for (int i = 0; i < 4; i++)
        if (tag[i] != stateTag[i])
            return STATE_FORMAT_FAIL;

    // Check if the state version matches
    if (version != stateVersion && version != 10 && version != 12) // (12: HleArm7::stateVersion)
        return STATE_VERSION_FAIL;
    return STATE_SUCCESS;
}

bool SaveStates::saveState() {
    // Open the state file and write the header
    FILE *file = openFile("wb");
    if (!file) return false;
    fwrite(stateTag, sizeof(uint8_t), 4, file);
    // (integ/r2 review 3: this form writes no trailers, so never 12, whose 'A7S3' trailer a load would look for;
    // nds_core_state_save_fp writes them)
    uint32_t version = stateVersion;
    fwrite(&version, sizeof(uint32_t), 1, file);

    // Save the state of every component (ev1 spuev: the samples due mixed first: their capture stores are in RAM)
    core->spu.syncLate();
    if (core->gpu3D.gxqOpen) core->gpu3D.gxqClose(); // (geom-lazy: the stage's words before any part is written)
    core->saveState(file);
    core->aes.saveState(file);
    core->cartridgeGba.saveState(file);
    core->cartridgeNds.saveState(file);
    core->cp15.saveState(file);
    core->divSqrt.saveState(file);
    core->dma[0].saveState(file);
    core->dma[1].saveState(file);
    core->gpu.saveState(file);
    core->gpu2D[0].saveState(file);
    core->gpu2D[1].saveState(file);
    core->gpu3D.saveState(file);
    core->gpu3DRenderer.saveState(file);
    core->hleArm7.saveState(file);
    core->hleBios[0].saveState(file);
    core->hleBios[1].saveState(file);
    core->hleBios[2].saveState(file);
    core->i2c.saveState(file);
    core->interpreter[0].saveState(file);
    core->interpreter[1].saveState(file);
    core->ipc.saveState(file);
    core->memory.saveState(file);
    core->ndma[0].saveState(file);
    core->ndma[1].saveState(file);
    core->rtc.saveState(file);
    core->sdMmc.saveState(file);
    core->spi.saveState(file);
    core->spu.saveState(file);
    core->timers[0].saveState(file);
    core->timers[1].saveState(file);
    core->wifi.saveState(file);
    // nds4nspire (review-fe-hw 3): a write error (a full disk) or a failed close is a failed save
    bool ok = !ferror(file);
    ok = (fclose(file) == 0) && ok;
    return ok;
}

bool SaveStates::loadState() {
    // Open the state file and read past the header
    FILE *file = openFile("rb");
    if (!file) return false;
    fseek(file, 8, SEEK_SET);

    // dec13 spu-late: the samples deferred so far (their times are past) go out before the clock is replaced, as one
    // event a sample would have mixed them by now (the ring the frontend drains keeps them across the load)
    spu_defer_wake(core); // (also clears unhaltAct's wake flag: noods_core.cpp state_body does the same)
    if (core->gpu3D.gxqOpen) core->gpu3D.gxqClose(); // (geom-lazy: the stage's words, before the state replaces any part)

    // Load the state of every component
    core->loadState(file);
    core->aes.loadState(file);
    core->cartridgeGba.loadState(file);
    core->cartridgeNds.loadState(file);
    core->cp15.loadState(file);
    core->divSqrt.loadState(file);
    core->dma[0].loadState(file);
    core->dma[1].loadState(file);
    core->gpu.loadState(file);
    core->gpu2D[0].loadState(file);
    core->gpu2D[1].loadState(file);
    core->gpu3D.loadState(file);
    core->gpu3DRenderer.loadState(file);
    core->hleArm7.loadState(file);
    core->hleBios[0].loadState(file);
    core->hleBios[1].loadState(file);
    core->hleBios[2].loadState(file);
    core->i2c.loadState(file);
    core->interpreter[0].loadState(file);
    core->interpreter[1].loadState(file);
    core->ipc.loadState(file);
    core->memory.loadState(file);
    core->ndma[0].loadState(file);
    core->ndma[1].loadState(file);
    core->rtc.loadState(file);
    core->sdMmc.loadState(file);
    core->spi.loadState(file);
    core->spu.loadState(file);
    core->timers[0].loadState(file);
    core->timers[1].loadState(file);
    core->wifi.loadState(file);
    fclose(file);
    return true;
}
