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

#include <cstring>
#include <new>
#include "../core.h"
#include "fe_api.h"
#include "../../devices.h"
#include "../../../core/sram/core_stack.h"   // perf/core-stack: the frontend's ROM reads from the OS's stack

namespace {
/* Issue #92 (B2). A game's save chip: Cartridge::saveKind has gamedb.bin's answer, one byte in the class's padding, so that
 * no member moves; on the same source lines as before, so that core.cpp keeps its profile. What finding the chip of a game
 * that is not listed takes (CartDetect) is on the heap and only made for such a game: a static table here moved the
 * globals behind it to other lines of the data cache (platinum-boot 1.5%). */
enum { KIND_SIZE = 0x1F, KIND_NONE = 0x1F, KIND_UNDECIDED = 0x40 };   // the size's log2, or no chip; 0: not listed
static const int kMaxAutoFlash = 0x80000;   // matches memory_for()'s 512 KB budget for unknown games
static const int kDetectBufCap = 260;       // 3-byte addr + 256-byte EEPROM 128 KB page = 259; byte 260 proves FRAM

struct CartDetect {
    const Cartridge *owner;
    CartDetect *next;
    uint16_t detectLen;
    uint16_t readCount;          // bytes after 0x03 in current read transaction
    uint8_t strongVotes[4];      // counts of aligned (mult-of-8, n >= 9) 0x03 reads hinting 1-, 2-, or 3-byte addr
    uint8_t weakVotes[4];        // counts of weaker hints (n == 3/4 zeros, or mult-of-4 n >= 13)
    uint8_t readHead[3];         // first 3 bytes after 0x03 while KIND_UNDECIDED
    bool readProved1Byte;        // observed a 0x03 read with n == 2 (impossible for 2- or 3-byte addr)
    bool readRuledOut3Byte;      // observed a 0x03 read with n == 3 (impossible for 3-byte addr)
    bool readZeros;              // every byte after 0x03 in the current read was 0
    bool readUse3;               // current KIND_UNDECIDED read is using 3-byte addressing from byte 4+
    int contentEnd;              // KIND_UNDECIDED, a loaded file that fits more than one chip: behind this it is 0x00 or 0xFF
    uint8_t detectBuf[kDetectBufCap];
};
CartDetect *g_detect;

void setDbSize(Cartridge *c, int size) {   // -1: not listed
    c->saveKindRef() = size < 0 ? 0 : size == 0 ? KIND_NONE : __builtin_ctz(size);
}

CartDetect *findDetect(const Cartridge *c, bool create) {
    for (CartDetect *d = g_detect; d; d = d->next) if (d->owner == c) return d;
    if (!create) return nullptr;
    CartDetect *d = new (std::nothrow) CartDetect();
    if (!d) return nullptr;
    d->owner = c;
    d->readZeros = true;
    d->next = g_detect;
    return g_detect = d;
}

// The game starts, or its save memory is another one: nothing seen yet
void dropDetect(Cartridge *c) {
    c->saveKindRef() &= ~KIND_UNDECIDED;
    for (CartDetect **p = &g_detect; *p; p = &(*p)->next)
        if ((*p)->owner == c) {
            CartDetect *d = *p;
            *p = d->next;
            delete d;
            return;
        }
}

bool canAutoGrow(const Cartridge *c) {
    return Settings::saveDb && c->getSaveDbSize() < 0;
}

// n: the bytes after 0x03 in a finished read, the address and the data. Nintendo's library starts with a read of one
// byte at address 0 (seen in 6 of 8 games traced: 3 bytes with an EEPROM of 8 KB, 4 with FLASH), which gives a weak
// hint before the game reads anything it uses; aligned block reads (mult of 8, n >= 9) give strong votes, avoiding
// misclassification on short non-multiple-of-4 reads (n = 5, 6, 7, 8) or 2-byte reads at 0 (n = 4).
void noteReadLength(CartDetect *aux, uint16_t n) {
    if (!aux || n < 2) return;
    if (n == 2) {
        aux->readProved1Byte = true;
    } else if (n == 3) {
        aux->readRuledOut3Byte = true;
        if (aux->readZeros && aux->weakVotes[2] < 255) aux->weakVotes[2]++;
    } else if (n == 4) {
        if (aux->readZeros && aux->weakVotes[3] < 255) aux->weakVotes[3]++;
    } else if (n >= 9) {
        uint16_t rem8 = n & 7u;
        if (rem8 == 1 && n <= 257) {
            if (aux->strongVotes[1] < 255) aux->strongVotes[1]++;
        } else if (rem8 == 2) {
            if (aux->strongVotes[2] < 255) aux->strongVotes[2]++;
        } else if (rem8 == 3) {
            if (aux->strongVotes[3] < 255) aux->strongVotes[3]++;
        } else if (n >= 13) {
            uint16_t rem4 = n & 3u;
            if (rem4 == 1 && n <= 257) {
                if (aux->weakVotes[1] < 255) aux->weakVotes[1]++;
            } else if (rem4 == 2) {
                if (aux->weakVotes[2] < 255) aux->weakVotes[2]++;
            } else if (rem4 == 3) {
                if (aux->weakVotes[3] < 255) aux->weakVotes[3]++;
            }
        }
    }
}

int inferredReadAddrBytes(const CartDetect *aux, bool strongOnly = false) {
    if (!aux) return 0;
    if (aux->readProved1Byte) return 1;
    uint8_t s1 = aux->strongVotes[1];
    uint8_t s2 = aux->strongVotes[2];
    uint8_t s3 = aux->readRuledOut3Byte ? 0 : aux->strongVotes[3];
    if (s1 > 0 && s2 == 0 && s3 == 0) return 1;
    if (s2 > 0 && s1 == 0 && s3 == 0) return 2;
    if (s3 > 0 && s1 == 0 && s2 == 0) return 3;
    if (strongOnly || s1 || s2 || s3) return 0;
    uint8_t w1 = aux->weakVotes[1];
    uint8_t w2 = aux->weakVotes[2];
    uint8_t w3 = aux->readRuledOut3Byte ? 0 : aux->weakVotes[3];
    if (w1 > 0 && w2 == 0 && w3 == 0) return 1;
    if (w2 > 0 && w1 == 0 && w3 == 0) return 2;
    if (w3 > 0 && w1 == 0 && w2 == 0) return 3;
    return 0;
}

// What an unlisted game's chip answers for bytes no file and no write gave it: erased. (A listed game's: 0, as NooDS.)
uint8_t pastEnd(const Cartridge *c) { return canAutoGrow(c) ? 0xFF : 0; }

// The chip of an undecided file, once the address width is known. What is cut off is 0x00 or 0xFF only.
void decideChip(Cartridge *c, const CartDetect *aux, int addrBytes, bool eepromWrite = false) {
    int size = c->getSaveSize(), chip = size;
    if (addrBytes == 1 && aux->contentEnd <= 0x200) chip = 0x200;
    else if (addrBytes == 2 && aux->contentEnd <= 0x10000 && size > 0x10000) chip = 0x10000;   // (8 to 64 KB: one protocol)
    else if (addrBytes == 3 && eepromWrite && aux->contentEnd <= 0x20000 && size > 0x20000) chip = 0x20000;
    c->saveKindRef() &= ~KIND_UNDECIDED;
    if (chip != size) {
        LOG_INFO("The save file of %d bytes is for a chip of %d\n", size, chip);
        c->resizeSave(chip, false);
    }
}
}

/* The save file of a game that is not in gamedb.bin (noods_core.cpp nds_core_backup_load_fp), 1 B to 8 MB. Cut short:
 * filled up with 0xFF to the next chip's size. Padded, as flash cards write a small chip's save to 512 KB: only the
 * game's own accesses tell which chip it is for (undecided: writeAuxSpiData), or the address width in a DeSmuME file
 * (addrBytes 1 to 3; 0: not known). False: no memory. */
bool cartLoadUnlisted(Cartridge &c, const uint8_t *data, int size, int addrBytes) {
    static const int chips[] = { 0x200, 0x2000, 0x8000, 0x10000, 0x20000, 0x40000, 0x80000, 0x100000, 0x800000 };
    int chip = 0;
    for (int s : chips) if (s >= size) { chip = s; break; }
    if (size <= 0 || !chip) return false;
    if (chip == size) {
        if (!c.loadSaveData(data, size)) return false;
    } else {
        uint8_t *full = new (std::nothrow) uint8_t[chip];
        if (!full) return false;
        memcpy(full, data, size);
        memset(full + size, 0xFF, chip - size);
        bool ok = c.loadSaveData(full, chip);
        delete[] full;
        if (!ok) return false;
    }
    int end = size;
    while (end > 0 && (data[end - 1] == 0x00 || data[end - 1] == 0xFF)) end--;
    CartDetect *aux;
    if (((chip > 0x10000 && end <= 0x10000) || (chip > 0x200 && end <= 0x200)) && (aux = findDetect(&c, true))) {
        aux->contentEnd = end;
        c.saveKindRef() |= KIND_UNDECIDED;
        if (addrBytes >= 1 && addrBytes <= 3) decideChip(&c, aux, addrBytes);
    }
    return true;
}

/* Whether that is still open: nds_core_reset gives the same bytes to a new machine */
bool cartSaveUndecided(Cartridge &c) {
    return c.saveKindRef() & KIND_UNDECIDED;
}

Cartridge::~Cartridge() {
    // Update the save file before exiting
    writeSave();
    dropDetect(this);

    // Free the ROM and save memory
    if (rom) delete[] rom;
    if (save) delete[] save;
}

bool Cartridge::setRom(std::string romPath, int romFd, int saveFd, int stateFd, int cheatFd) {
    // Derive file names with extensions based on instance ID
    std::string basePath = romPath.substr(0, romPath.rfind('.'));
    std::string savePath = basePath + (core->id ? (".sv" + std::to_string(core->id + 1)) : ".sav");
    std::string statePath = basePath + (core->id ? (".no" + std::to_string(core->id + 1)) : ".noo");
    std::string cheatPath = basePath + ".cht";

    // Relocate files to separate folders if enabled
    if (Settings::savesFolder)
        savePath = Settings::basePath + "/saves" + savePath.substr(savePath.find_last_of("/\\"));
    if (Settings::statesFolder)
        statePath = Settings::basePath + "/states" + statePath.substr(statePath.find_last_of("/\\"));
    if (Settings::cheatsFolder)
        cheatPath = Settings::basePath + "/cheats" + cheatPath.substr(cheatPath.find_last_of("/\\"));

    // Load files using paths or descriptors if provided
    bool gba = (this == &core->cartridgeGba);
    if (romFd == -1) this->romPath = romPath; else this->romFd = romFd;
    if (saveFd != -1) this->saveFd = saveFd; // else: no save file, see writeSave
    (stateFd == -1) ? core->saveStates.setPath(statePath, gba) : core->saveStates.setFd(stateFd, gba);
    if (!gba) (cheatFd == -1) ? core->actionReplay.setPath(cheatPath) : core->actionReplay.setFd(cheatFd);
    return loadRom();
}

bool Cartridge::loadRom() {
    // The ROM comes through rom_read() (fe_api.h), not a file: a flat file now, WI-5's page cache later
    romSize = (int)CS_OS0(uint32_t, rom_size); // (perf/core-stack: every frontend call on the OS's stack)
    if (romSize <= 0) return false;
    romFile = true;

    // Attempt to load the ROM's save into memory
    if (FILE *saveFile = (saveFd == -1) ? fopen(savePath.c_str(), "rb") : fdopen(dup(saveFd), "rb")) {
        fseek(saveFile, 0, SEEK_END);
        saveSize = ftell(saveFile);
        fseek(saveFile, 0, SEEK_SET);
        if (saveSize > 0) {
            save = new (std::nothrow) uint8_t[saveSize];
            if (save) fread(save, sizeof(uint8_t), saveSize, saveFile);
            else saveSize = -1;
        }
        fclose(saveFile);
    }

    // Verify the save size; invalid sizes fall back to auto-detection
    for (size_t i = 0; i < saveSizes.size(); i++)
        if (saveSize == saveSizes[i]) return true;
    saveSize = -1;
    return true;
}

void Cartridge::loadRomSection(size_t offset, size_t size) {
    // Load a section of the current ROM file into memory
    // (no exceptions: a failed allocation leaves the previous section in place)
    uint8_t *newRom = new (std::nothrow) uint8_t[size];
    if (!newRom) return;
    if (rom) delete[] rom;
    rom = newRom;
    // perf/core-stack: from a frame this runs on the core's stack; the frontend's read (its page cache, the USB drive's
    // reads, the page that waits for a pulled drive: app.c drive_lost) runs on the OS's (rom: the heap block above)
    int32_t got = CS_OS3(int32_t, rom_read, (uint32_t)offset, rom, (uint32_t)size);
    if (got < 0) got = 0;
    if ((size_t)got < size) memset(rom + got, 0, size - got); // the original left the tail uninitialised
    if (!core->dsiMode) core->dldi.patchRom(rom, offset, size);
}

int Cartridge::getSaveDbSize() const {
    const int k = saveKind & KIND_SIZE;
    return k == 0 ? -1 : k == KIND_NONE ? 0 : 1 << k;
}

bool Cartridge::loadSaveData(const uint8_t *data, int size) {
    if (size <= 0 || !isValidSaveSize(size)) return false;
    mutex.lock();
    uint8_t *newSave = new (std::nothrow) uint8_t[size];
    if (!newSave) {
        mutex.unlock();
        return false;
    }
    memcpy(newSave, data, size);
    delete[] save;
    save = newSave;
    saveSize = size;
    saveDirty = false;
    // Keep dbSize intact so unknown games (dbSize == -1) continue to grow past an initial guess after load/reset.
    dropDetect(this);
    mutex.unlock();
    return true;
}

void Cartridge::writeSave() {
    // Update the save file if the data changed (this core never names a save file: the frontend flushes the
    // backup memory through nds_core_backup_flush)
    mutex.lock();
    if (saveDirty && (saveFd != -1 || !savePath.empty())) {
        if (FILE *saveFile = (saveFd == -1) ? fopen(savePath.c_str(), "wb") : fdopen(dup(saveFd), "wb")) {
            // Overwrite and resize without closing the file descriptor
            if (saveFd != -1) {
                fseek(saveFile, 0, SEEK_SET);
                ftruncate(saveFd, saveSize);
            }

            LOG_INFO("Writing save file to disk\n");
            fwrite(save, sizeof(uint8_t), saveSize, saveFile);
            fclose(saveFile);
            saveDirty = false;
        }
    }
    mutex.unlock();
}

void Cartridge::trimRom() {
    // Starting from the end, reduce the ROM size until a non-filler word is found
    int newSize;
    for (newSize = romSize & ~3; newSize > 0; newSize -= 4) {
        if (U8TO32(rom, newSize - 4) != 0xFFFFFFFF)
            break;
    }

    if (newSize < romSize) {
        // Update the ROM in memory
        romSize = newSize;
        uint8_t *newRom = new uint8_t[newSize];
        memcpy(newRom, rom, newSize * sizeof(uint8_t));
        delete[] rom;
        rom = newRom;
    }
}

bool Cartridge::resizeSave(int newSize, bool dirty) {
    if (newSize < 0) return false;
    mutex.lock();
    uint8_t *newSave = newSize > 0 ? new (std::nothrow) uint8_t[newSize] : nullptr;
    if (newSize > 0 && !newSave) {
        mutex.unlock();
        return false;
    }

    // Resize the save
    if (newSize > 0 && saveSize < newSize) { // New save is larger
        // Copy all of the old save and fill the rest with 0xFF
        if (saveSize < 0) saveSize = 0;
        if (save && saveSize > 0) memcpy(newSave, save, saveSize * sizeof(uint8_t));
        memset(&newSave[saveSize], 0xFF, (newSize - saveSize) * sizeof(uint8_t));
    }
    else if (newSize > 0) { // New save is smaller
        // Copy as much of the old save as possible
        if (save) memcpy(newSave, save, newSize * sizeof(uint8_t));
    }

    // Swap the old save for the new one
    delete[] save;
    save = newSave;
    saveSize = newSize;
    if (dirty) saveDirty = true;
    mutex.unlock();
    return true;
}

void CartridgeNds::saveState(FILE *file) {
    // Write state data to the file
    fwrite(&saveSize, sizeof(saveSize), 1, file);
    if (saveSize > 0) fwrite(save, 1, saveSize, file);
    fwrite(&cmdMode, sizeof(cmdMode), 1, file);
    fwrite(encTable, 4, sizeof(encTable) / 4, file);
    fwrite(encCode, 4, sizeof(encCode) / 4, file);
    fwrite(romAddrReal, 4, sizeof(romAddrReal) / 4, file);
    fwrite(romAddrVirt, 4, sizeof(romAddrVirt) / 4, file);
    fwrite(blockSize, 2, sizeof(blockSize) / 2, file);
    fwrite(readCount, 2, sizeof(readCount) / 2, file);
    fwrite(wordCycles, 4, sizeof(wordCycles) / 4, file);
    fwrite(encrypted, sizeof(bool), sizeof(encrypted) / sizeof(bool), file);
    fwrite(auxCommand, 1, sizeof(auxCommand), file);
    fwrite(auxAddress, 4, sizeof(auxAddress) / 4, file);
    fwrite(auxWriteCount, 4, sizeof(auxWriteCount) / 4, file);
    fwrite(auxSpiCnt, 2, sizeof(auxSpiCnt) / 2, file);
    fwrite(auxSpiData, 1, sizeof(auxSpiData), file);
    fwrite(romCtrl, 4, sizeof(romCtrl) / 4, file);
    fwrite(romCmdOut, 8, sizeof(romCmdOut) / 8, file);
}

void CartridgeNds::loadState(FILE *file) {
    // Read state data from the file
    // Size the save buffer first: the original read into whatever buffer the cartridge happened to have, which
    // overflows (or is null) when the state's save is larger than the one loaded from a file
    int32_t stateSaveSize = 0;
    if (fread(&stateSaveSize, sizeof(stateSaveSize), 1, file) != 1) return;
    if (stateSaveSize > 0) {
        if (saveSize != stateSaveSize && !resizeSave(stateSaveSize, false))
            fseek(file, stateSaveSize, SEEK_CUR);
        else
            fread(save, 1, stateSaveSize, file);
    } else {
        saveSize = stateSaveSize;
    }
    fread(&cmdMode, sizeof(cmdMode), 1, file);
    fread(encTable, 4, sizeof(encTable) / 4, file);
    fread(encCode, 4, sizeof(encCode) / 4, file);
    fread(romAddrReal, 4, sizeof(romAddrReal) / 4, file);
    fread(romAddrVirt, 4, sizeof(romAddrVirt) / 4, file);
    fread(blockSize, 2, sizeof(blockSize) / 2, file);
    fread(readCount, 2, sizeof(readCount) / 2, file);
    fread(wordCycles, 4, sizeof(wordCycles) / 4, file);
    fread(encrypted, sizeof(bool), sizeof(encrypted) / sizeof(bool), file);
    fread(auxCommand, 1, sizeof(auxCommand), file);
    fread(auxAddress, 4, sizeof(auxAddress) / 4, file);
    fread(auxWriteCount, 4, sizeof(auxWriteCount) / 4, file);
    fread(auxSpiCnt, 2, sizeof(auxSpiCnt) / 2, file);
    fread(auxSpiData, 1, sizeof(auxSpiData), file);
    fread(romCtrl, 4, sizeof(romCtrl) / 4, file);
    fread(romCmdOut, 8, sizeof(romCmdOut) / 8, file);

    // Don't overwrite the save file right away; wait until it's modified.
    // Keep dbSize intact so unknown games (dbSize == -1) can still grow after a state load.
    saveDirty = false;
    dropDetect(this);
}

bool CartridgeNds::loadRom() {
    // Set the valid NDS save sizes
    if (saveSizes.empty()) {
        saveSizes.push_back(0x000000); // None
        saveSizes.push_back(0x000200); // EEPROM 0.5KB
        saveSizes.push_back(0x002000); // EEPROM 8KB
        saveSizes.push_back(0x008000); // FRAM 32KB
        saveSizes.push_back(0x010000); // EEPROM 64KB
        saveSizes.push_back(0x020000); // EEPROM 128KB
        saveSizes.push_back(0x040000); // FLASH 256KB
        saveSizes.push_back(0x080000); // FLASH 512KB
        saveSizes.push_back(0x100000); // FLASH 1024KB
        saveSizes.push_back(0x800000); // FLASH 8192KB
    }

    // Try to load the ROM into RAM if enabled; otherwise fall back to file-based loading
    if (!Cartridge::loadRom()) {
        return false;
    }
    else if (Settings::romInRam) {
        // Whole ROM in RAM; when the allocation fails, fall back to loading it in sections
        loadRomSection(0, romSize);
        if (rom) romFile = false;
        else loadRomSection(0, 0x5000);
    }
    else {
        loadRomSection(0, 0x5000);
    }

    // Get logo data from the ROM header
    core->memory.copyBiosLogo(&rom[0xC0]);

    // Calculate the mask for ROM mirroring
    for (romMask = 1; romMask < romSize; romMask <<= 1);
    romMask -= 1;

    // Save the ROM code, which is mainly used for encryption
    romCode = U8TO32(rom, 0x0C);

    // Check if the ROM is encrypted
    if (romSize >= 0x8000) { // ROM has secure area
        // Decrypt the 'encryObj' string
        uint64_t data = U8TO64(rom, 0x4000);
        initKeycode(2);
        data = decrypt64(data);
        initKeycode(3);
        data = decrypt64(data);

        // If decryption was successful, the ROM is encrypted
        if (data == 0x6A624F7972636E65) { // encryObj
            LOG_INFO("Detected an encrypted ROM!\n");
            romEncrypted = true;
        }
    }

    // Ask the save-type database, when enabled and the cart has no save file loaded
    setDbSize(this, -1);
    dropDetect(this);
    if (Settings::saveDb && saveSize == -1 && romSize >= 0x200) {
        int32_t type = noods_save_db_lookup(rom, (uint32_t)romSize);
        if (type >= 0 && isValidSaveSize(type)) {
            if (resizeSave(type, false)) setDbSize(this, type);
        }
    }
    return true;
}

void CartridgeNds::loadNdsCode(bool arm7) {
    // Extract information about initial NDS code from the header
    if (romFile) loadRomSection(0, 0x200);
    uint32_t offset = U8TO32(rom, arm7 ? 0x30 : 0x20);
    core->interpreter[arm7].entryAddr = U8TO32(rom, arm7 ? 0x34 : 0x24);
    uint32_t address = U8TO32(rom, arm7 ? 0x38 : 0x28);
    uint32_t size = U8TO32(rom, arm7 ? 0x3C : 0x2C);
    LOG_INFO("ARM%d code ROM offset: 0x%X\n", arm7 ? 7 : 9, offset);
    LOG_INFO("ARM%d code entry address: 0x%X\n", arm7 ? 7 : 9, core->interpreter[arm7].entryAddr);
    LOG_INFO("ARM%d RAM address: 0x%X\n", arm7 ? 7 : 9, address);
    LOG_INFO("ARM%d code size: 0x%X\n", arm7 ? 7 : 9, size);

    // Load the code data from file if needed
    uint32_t offset2 = offset;
    if (romFile) {
        loadRomSection(offset, size);
        offset = 0;
    }

    // Copy the initial NDS code into memory
    for (uint32_t i = 0; i < size && offset2 + i < romSize; i += 4) {
        if (romEncrypted && offset2 + i >= 0x4000 && offset2 + i < 0x4800) {
            if (offset2 + i < 0x4008) {
                // Overwrite the 'encryObj' string
                core->memory.write<uint32_t>(arm7, address + i, 0xE7FFDEFF);
            }
            else {
                // Decrypt the first 2KB of the secure area
                initKeycode(3);
                uint64_t data = decrypt64(U8TO64(rom, (offset + i) & ~0x7));
                core->memory.write<uint32_t>(arm7, address + i, data >> (((offset + i) & 0x4) ? 32 : 0));
            }
        }
        else {
            core->memory.write<uint32_t>(arm7, address + i, U8TO32(rom, offset + i));
        }
    }
}

void CartridgeNds::loadDsiCode(bool arm7) {
    // Extract information about initial DSi code from the header
    if (romFile) loadRomSection(0, 0x200);
    uint32_t offset = U8TO32(rom, arm7 ? 0x1D0 : 0x1C0);
    uint32_t address = U8TO32(rom, arm7 ? 0x1D8 : 0x1C8);
    uint32_t size = U8TO32(rom, arm7 ? 0x1DC : 0x1CC);
    LOG_INFO("ARM%di code ROM offset: 0x%X\n", arm7 ? 7 : 9, offset);
    LOG_INFO("ARM%di RAM address: 0x%X\n", arm7 ? 7 : 9, address);
    LOG_INFO("ARM%di code size: 0x%X\n", arm7 ? 7 : 9, size);

    // Load the code data from file if needed
    uint32_t offset2 = offset;
    if (romFile) {
        loadRomSection(offset, size);
        offset = 0;
    }

    // Copy the initial DSi code into memory
    for (uint32_t i = 0; i < size && offset2 + i < romSize; i += 4)
        core->memory.write<uint32_t>(arm7, address + i, U8TO32(rom, offset + i));
}

void CartridgeNds::directBoot() {
    // Load the ROM header and check for DSi mode
    if (romFile) loadRomSection(0, 0x1000);
    bool dsi = core->dsiMode && (rom[0x12] & BIT(1));

    // Handle the header based on DSi mode
    if (dsi) {
        // Apply the header's WRAM mappings
        core->memory.writeWramCnt(rom[0x1AF]);
        for (int i = 0; i < 4; i++) {
            core->memory.writeMbk1(i, rom[0x180 + i]);
            core->memory.writeMbk23(i + 0, rom[0x184 + i]);
            core->memory.writeMbk23(i + 4, rom[0x188 + i]);
            core->memory.writeMbk45(i + 0, rom[0x18C + i]);
            core->memory.writeMbk45(i + 4, rom[0x190 + i]);
            if (i >= 2) continue;
            core->memory.writeMbk6(i, -1, U8TO32(rom, 0x194 + i * 0xC));
            core->memory.writeMbk7(i, -1, U8TO32(rom, 0x198 + i * 0xC));
            core->memory.writeMbk8(i, -1, U8TO32(rom, 0x19C + i * 0xC));
        }

        // Copy the DSi ROM header into memory
        for (uint32_t i = 0; i < 0x1000; i += 4)
            core->memory.write<uint32_t>(0, 0x2FFE000 + i, U8TO32(rom, i));
    }
    else {
        // Copy the NDS ROM header into memory
        for (uint32_t i = 0; i < 0x170; i += 4)
            core->memory.write<uint32_t>(0, 0x2FFFE00 + i, U8TO32(rom, i));
    }

    // Load initial NDS/DSi code segments
    loadNdsCode(false);
    loadNdsCode(true);
    if (!dsi) return;
    loadDsiCode(false);
    loadDsiCode(true);
}

uint64_t CartridgeNds::encrypt64(uint64_t value) {
    // Encrypt a 64-bit value using the Blowfish algorithm
    // This is a translation of the pseudocode from GBATEK to C++

    uint32_t y = value;
    uint32_t x = value >> 32;

    for (int i = 0x00; i <= 0x0F; i++) {
        uint32_t z = encTable[i] ^ x;
        x = encTable[0x012 + ((z >> 24) & 0xFF)];
        x = encTable[0x112 + ((z >> 16) & 0xFF)] + x;
        x = encTable[0x212 + ((z >> 8) & 0xFF)] ^ x;
        x = encTable[0x312 + ((z >> 0) & 0xFF)] + x;
        x ^= y;
        y = z;
    }

    return ((uint64_t)(y ^ encTable[0x11]) << 32) | (x ^ encTable[0x10]);
}

uint64_t CartridgeNds::decrypt64(uint64_t value) {
    // Decrypt a 64-bit value using the Blowfish algorithm
    // This is a translation of the pseudocode from GBATEK to C++

    uint32_t y = value;
    uint32_t x = value >> 32;

    for (int i = 0x11; i >= 0x02; i--) {
        uint32_t z = encTable[i] ^ x;
        x = encTable[0x012 + ((z >> 24) & 0xFF)];
        x = encTable[0x112 + ((z >> 16) & 0xFF)] + x;
        x = encTable[0x212 + ((z >> 8) & 0xFF)] ^ x;
        x = encTable[0x312 + ((z >> 0) & 0xFF)] + x;
        x ^= y;
        y = z;
    }

    return ((uint64_t)(y ^ encTable[0x00]) << 32) | (x ^ encTable[0x01]);
}

void CartridgeNds::initKeycode(int level) {
    // Initialize the Blowfish encryption table
    // This is a translation of the pseudocode from GBATEK to C++

    for (int i = 0; i < 0x412; i++)
        encTable[i] = core->memory.read<uint32_t>(1, 0x30 + i * 4);

    encCode[0] = romCode;
    encCode[1] = romCode / 2;
    encCode[2] = romCode * 2;

    if (level >= 1) applyKeycode();
    if (level >= 2) applyKeycode();

    encCode[1] *= 2;
    encCode[2] /= 2;

    if (level >= 3) applyKeycode();
}

void CartridgeNds::applyKeycode() {
    // Apply a keycode to the Blowfish encryption table
    // This is a translation of the pseudocode from GBATEK to C++
    
    uint64_t enc1 = encrypt64(((uint64_t)encCode[2] << 32) | encCode[1]);
    encCode[1] = enc1;
    encCode[2] = enc1 >> 32;

    uint64_t enc2 = encrypt64(((uint64_t)encCode[1] << 32) | encCode[0]);
    encCode[0] = enc2;
    encCode[1] = enc2 >> 32;

    for (int i = 0; i <= 0x11; i++) {
        uint32_t byteReverse = 0;
        for (int j = 0; j < 4; j++)
            byteReverse |= ((encCode[i % 2] >> (j * 8)) & 0xFF) << ((3 - j) * 8);

        encTable[i] ^= byteReverse;
    }

    uint64_t scratch = 0;

    for (int i = 0; i <= 0x410; i += 2) {
        scratch = encrypt64(scratch);
        encTable[i + 0] = scratch >> 32;
        encTable[i + 1] = scratch;
    }
}

void CartridgeNds::wordReady(bool cpu) {
    // Indicate that a word is ready
    romCtrl[cpu] |= BIT(23);

    // Trigger DS cartridge DMA transfers
    core->dma[cpu].trigger((cpu == 0) ? 5 : 2);
}

// dec11 loose timing (readRomDataIn): a DS-cartridge DMA enabled while the transfer runs and a word waits ready with
// no event coming (the loose path made it ready at once after a CPU read, where exact timing has the next word's
// event still to come, and that event triggers the DMA): the word gets that event, so the DMA starts as it would.
// (BIT(23) set means nothing is queued for the word: writeRomCtrl and readRomDataIn queue only with it clear.)
void CartridgeNds::looseDmaArmed(bool cpu) {
    if ((romCtrl[cpu] & (BIT(31) | BIT(23))) == (BIT(31) | BIT(23)))
        core->schedule(SchedTask(CART9_WORD_READY + cpu), wordCycles[cpu]);
}

void CartridgeNds::writeAuxSpiCnt(bool cpu, uint16_t mask, uint16_t value) {
    // Write to one of the AUXSPICNT registers
    mask &= 0xE043;
    auxSpiCnt[cpu] = (auxSpiCnt[cpu] & ~mask) | (value & mask);
}

void CartridgeNds::writeRomCmdOutL(bool cpu, uint32_t mask, uint32_t value) {
    // Write to one of the ROMCMDOUT registers (low)
    romCmdOut[cpu] = (romCmdOut[cpu] & ~((uint64_t)mask)) | (value & mask);
}

void CartridgeNds::writeRomCmdOutH(bool cpu, uint32_t mask, uint32_t value) {
    // Write to one of the ROMCMDOUT registers (high)
    romCmdOut[cpu] = (romCmdOut[cpu] & ~((uint64_t)mask << 32)) | ((uint64_t)(value & mask) << 32);
}

void CartridgeNds::writeAuxSpiData(bool cpu, uint8_t value) {
    // Do nothing if there is no save
    if (saveSize == 0) return;

    if (auxWriteCount[cpu] == 0) {
        // On the first write, set the command byte
        if (value == 0) return;
        auxCommand[cpu] = value;
        auxAddress[cpu] = 0;
        auxSpiData[cpu] = 0;
        if (saveSize == -1 || (saveKind & KIND_UNDECIDED)) {
            if (CartDetect *aux = findDetect(this, false)) {
                aux->detectLen = 0;
                aux->readCount = 0;
                aux->readZeros = true;
            }
        }
    }
    else {
        if (saveKind & KIND_UNDECIDED) {
            // An unlisted game's file whose trailing data fits a smaller chip. During SPI address bytes the master
            // ignores MISO, so byte 2 can safely serve 1-byte chips and byte 3 can safely serve 2-byte chips. From
            // byte 4+, pick 3-byte addressing for non-pad 3-byte file sizes (128 KB / 256 KB / >= 1 MB), non-dummy
            // 3rd address bytes, 1-byte probes at 0, or prior weak 3-byte probes. Buffer first 0x02/0x0A writes
            // until the transaction length clarifies 1-, 2-, or 3-byte addressing before deciding.
            CartDetect *aux = findDetect(this, false);
            if (aux) {
                switch (auxCommand[cpu]) {
                case 0x03: {
                    bool hold = (auxSpiCnt[cpu] & BIT(6)) != 0;
                    if (aux->readCount < 0xFFFFu) aux->readCount++;
                    if (value) aux->readZeros = false;
                    if (aux->readCount == 1) {
                        aux->readHead[0] = value;
                        aux->readUse3 = false;
                        auxSpiData[cpu] = 0;
                    } else if (aux->readCount == 2) {
                        aux->readHead[1] = value;
                        uint32_t a1 = aux->readHead[0];
                        auxSpiData[cpu] = (a1 < (uint32_t)saveSize) ? save[a1] : 0xFF;
                    } else if (aux->readCount == 3) {
                        aux->readHead[2] = value;
                        uint32_t a2 = ((uint32_t)aux->readHead[0] << 8) | aux->readHead[1];
                        auxAddress[cpu] = a2 + 1;
                        auxSpiData[cpu] = (a2 < (uint32_t)saveSize) ? save[a2] : 0xFF;
                    } else if (aux->readCount == 4) {
                        bool default3 = (saveSize == 0x20000 || saveSize == 0x40000 || saveSize >= 0x100000);
                        bool addr3Byte = (aux->readHead[2] != 0 && aux->readHead[2] != 0xFF);
                        bool probe3 = (!hold && aux->readZeros);
                        bool priorWeak3 = (!aux->readRuledOut3Byte && aux->weakVotes[3] > 0 && aux->weakVotes[2] == 0);
                        if (saveSize > 0x10000 && !aux->readRuledOut3Byte &&
                            (default3 || addr3Byte || probe3 || priorWeak3)) {
                            aux->readUse3 = true;
                            auxAddress[cpu] = ((uint32_t)aux->readHead[0] << 16)
                                            | ((uint32_t)aux->readHead[1] << 8)
                                            | aux->readHead[2];
                        }
                        auxSpiData[cpu] = (auxAddress[cpu] < (uint32_t)saveSize) ? save[auxAddress[cpu]] : 0xFF;
                        auxAddress[cpu]++;
                    } else {
                        auxSpiData[cpu] = (auxAddress[cpu] < (uint32_t)saveSize) ? save[auxAddress[cpu]] : 0xFF;
                        auxAddress[cpu]++;
                    }
                    if (hold) {
                        auxWriteCount[cpu]++;
                    } else {
                        noteReadLength(aux, aux->readCount);
                        int decided = inferredReadAddrBytes(aux, true);
                        if (!decided && aux->readRuledOut3Byte && aux->contentEnd > 0x200)
                            decided = 2;
                        if ((decided == 1 && aux->contentEnd > 0x200) ||
                            (decided == 3 && saveSize <= 0x10000))
                            decided = 0;
                        if (decided) decideChip(this, aux, decided);
                        auxWriteCount[cpu] = 0;
                    }
                    return;
                }
                case 0x02: {
                    if (aux->detectLen < kDetectBufCap)
                        aux->detectBuf[aux->detectLen++] = value;
                    auxSpiData[cpu] = 0;
                    bool hold = (auxSpiCnt[cpu] & BIT(6)) != 0;
                    size_t n = aux->detectLen;
                    const uint8_t *dbuf = aux->detectBuf;
                    if (hold && n < (size_t)kDetectBufCap) {
                        auxWriteCount[cpu]++;
                        return;
                    }
                    if (!hold && n <= 1) {
                        aux->detectLen = 0;
                        auxWriteCount[cpu] = 0;
                        return;
                    }
                    int readHint = inferredReadAddrBytes(aux);
                    bool can1 = aux->contentEnd <= 0x200;
                    bool can3 = saveSize > 0x10000 && !aux->readRuledOut3Byte;
                    int addrBytes = 2;
                    if (n == 2 && can1) addrBytes = 1;
                    else if (n >= (size_t)kDetectBufCap) addrBytes = 2;
                    else if (readHint == 1 && can1 && n <= 17) addrBytes = 1;
                    else if (readHint == 3 && can3 && n >= 4) addrBytes = 3;
                    else if (readHint == 2) addrBytes = 2;
                    else if (n == 17 && can1) addrBytes = 1;
                    else if (can3 && (n == 259 || (n > 130 && (n & 3u) == 3u) || (saveSize == 0x20000 && n >= 4))) addrBytes = 3;
                    else addrBytes = 2;
                    decideChip(this, aux, addrBytes, true);
                    uint32_t addr = 0;
                    if (addrBytes == 1) addr = dbuf[0];
                    else if (addrBytes == 3) addr = ((uint32_t)dbuf[0] << 16) | ((uint32_t)dbuf[1] << 8) | dbuf[2];
                    else addr = ((uint32_t)dbuf[0] << 8) | dbuf[1];
                    mutex.lock();
                    for (size_t i = (size_t)addrBytes; i < n; i++) {
                        if (addr < (uint32_t)saveSize) {
                            save[addr] = dbuf[i];
                            saveDirty = true;
                        }
                        addr++;
                    }
                    mutex.unlock();
                    auxAddress[cpu] = addr;
                    aux->detectLen = 0;
                    if (hold) auxWriteCount[cpu]++;
                    else auxWriteCount[cpu] = 0;
                    return;
                }
                case 0x0A: {
                    if (aux->detectLen < kDetectBufCap)
                        aux->detectBuf[aux->detectLen++] = value;
                    auxSpiData[cpu] = 0;
                    int readHint = inferredReadAddrBytes(aux);
                    bool hold = (auxSpiCnt[cpu] & BIT(6)) != 0;
                    size_t n = aux->detectLen;
                    const uint8_t *dbuf = aux->detectBuf;
                    bool can1 = aux->contentEnd <= 0x200;
                    bool can3 = saveSize > 0x10000 && !aux->readRuledOut3Byte;
                    bool upperHalf = can1 && (readHint == 1 || !can3 || (readHint == 0 && n > 0 && dbuf[0] >= (kMaxAutoFlash >> 16)));
                    size_t flashEarly = upperHalf ? 18 : 4;
                    if (hold && n < flashEarly) {
                        auxWriteCount[cpu]++;
                        return;
                    }
                    if (!hold && n <= 1) {
                        aux->detectLen = 0;
                        auxWriteCount[cpu] = 0;
                        return;
                    }
                    int addrBytes = 3;
                    uint32_t addr = 0;
                    if (can1 && !hold && (n == 2 || n == 3 || (upperHalf && n <= 17))) {
                        addrBytes = 1;
                        decideChip(this, aux, 1);
                        addr = 0x100u + dbuf[0];
                    } else {
                        addrBytes = 3;
                        decideChip(this, aux, 3);
                        addr = ((uint32_t)dbuf[0] << 16) | ((uint32_t)dbuf[1] << 8) | dbuf[2];
                        if (saveSize < 0x40000 && canAutoGrow(this))
                            resizeSave(addr + (uint32_t)(n - 3) > 0x40000u ? kMaxAutoFlash : 0x40000, false);
                        else if (saveSize < kMaxAutoFlash && addr + (uint32_t)(n - 3) > (uint32_t)saveSize &&
                                 addr + (uint32_t)(n - 3) <= (uint32_t)kMaxAutoFlash && canAutoGrow(this))
                            resizeSave(kMaxAutoFlash, false);
                    }
                    mutex.lock();
                    for (size_t i = (size_t)addrBytes; i < n; i++) {
                        if (addr < (uint32_t)saveSize) {
                            save[addr] = dbuf[i];
                            saveDirty = true;
                        }
                        addr++;
                    }
                    mutex.unlock();
                    auxAddress[cpu] = addr;
                    aux->detectLen = 0;
                    if (hold) auxWriteCount[cpu]++;
                    else auxWriteCount[cpu] = 0;
                    return;
                }
                case 0x0B: decideChip(this, aux, 1); break;
                }
            }
        }
        if (saveSize == -1 && Settings::saveDb) {
            // Dynamic save type detection for games absent from gamedb.bin:
            // - Observe 0x03 read lengths to infer 1-, 2-, or 3-byte address width before the first write.
            // - On 0x0A, treat >= 4 post-command bytes as FLASH (unless prior reads proved 1-byte EEPROM),
            //   committing early so arbitrarily long writes never drop bytes; cap auto-FLASH at kMaxAutoFlash.
            // - On 0x02, buffer up to 259 bytes (EEPROM 128 KB max page) and commit FRAM 32 KB immediately on
            //   byte 260 so long FRAM writes stream without dropping any bytes past 259/512.
            CartDetect *aux = findDetect(this, true);
            switch (auxCommand[cpu]) {
            case 0x03: // Read before any write: blank erased chip; record length to infer address width
                auxSpiData[cpu] = 0xFF;
                if (aux && aux->readCount < 0xFFFFu) aux->readCount++;
                if (aux && value) aux->readZeros = false;
                if (auxSpiCnt[cpu] & BIT(6)) {
                    auxWriteCount[cpu]++;
                } else {
                    if (aux) {
                        noteReadLength(aux, aux->readCount);
                        aux->readCount = 0;
                    }
                    auxWriteCount[cpu] = 0;
                }
                return;

            case 0x05: // Read status register: ready, not busy
                auxSpiData[cpu] = 0x00;
                if (auxSpiCnt[cpu] & BIT(6)) auxWriteCount[cpu]++;
                else auxWriteCount[cpu] = 0;
                return;

            case 0x08: // IR-related (games with an 'I' game code share SPI with FLASH)
                auxSpiData[cpu] = ((romCode & 0xFF) == 'I') ? 0xAA : 0;
                if (auxSpiCnt[cpu] & BIT(6)) auxWriteCount[cpu]++;
                else auxWriteCount[cpu] = 0;
                return;

            case 0x0B: // EEPROM 0.5KB: Read from upper memory (unique to 0.5KB EEPROM)
                LOG_INFO("Detected EEPROM 0.5KB save type\n");
                if (!resizeSave(0x200, false)) {
                    if (!(auxSpiCnt[cpu] & BIT(6))) auxWriteCount[cpu] = 0;
                    return;
                }
                break;

            case 0x0A: { // FLASH page write (3-byte addr) or EEPROM 0.5KB upper write (1-byte addr)
                if (aux && aux->detectLen < kDetectBufCap)
                    aux->detectBuf[aux->detectLen++] = value;
                auxSpiData[cpu] = 0;
                int readHint = inferredReadAddrBytes(aux);
                bool hold = (auxSpiCnt[cpu] & BIT(6)) != 0;
                size_t n = aux ? aux->detectLen : 0;
                const uint8_t *dbuf = aux ? aux->detectBuf : nullptr;
                // Commit FLASH early once past any possible 1-byte-addr length so long writes never overflow detectBuf.
                // (An address of 512 KB or more, first byte 8 up, is no FLASH's that is detected here: the upper half of
                // 0.5 KB, written before anything was read.)
                bool upperHalf = readHint == 1 || (readHint == 0 && n > 0 && dbuf[0] >= kMaxAutoFlash >> 16);
                size_t flashEarly = upperHalf ? 18 : 4;
                if (hold && n < flashEarly) {
                    auxWriteCount[cpu]++;
                    return;
                }
                if (!hold && n <= 1) {
                    if (aux) aux->detectLen = 0;
                    auxWriteCount[cpu] = 0;
                    return;
                }
                int detected = 0x40000;
                int addrBytes = 3;
                uint32_t addr = 0;
                if (!hold && (n == 2 || n == 3 || (upperHalf && n <= 17))) {
                    detected = 0x200;
                    addrBytes = 1;
                    addr = 0x100u + dbuf[0];
                } else {
                    addrBytes = 3;
                    addr = ((uint32_t)dbuf[0] << 16) | ((uint32_t)dbuf[1] << 8) | dbuf[2];
                    uint32_t end = addr + (uint32_t)(n - 3);
                    detected = (end <= 0x40000u) ? 0x40000 : kMaxAutoFlash;
                }
                LOG_INFO("Auto-detected %d-byte save type (cmd 0x0A, %u bytes%s)\n",
                         detected, (unsigned)n, hold ? ", streaming" : "");
                if (resizeSave(detected, false)) {
                    mutex.lock();
                    for (size_t i = (size_t)addrBytes; i < n; i++) {
                        if (addr < (uint32_t)saveSize) {
                            save[addr] = dbuf[i];
                            saveDirty = true;
                        }
                        addr++;
                    }
                    mutex.unlock();
                    auxAddress[cpu] = addr;
                }
                if (aux) aux->detectLen = 0;
                if (hold) auxWriteCount[cpu]++;
                else auxWriteCount[cpu] = 0;
                return;
            }

            case 0x02: { // EEPROM (0.5KB / 8KB / 64KB / 128KB) or FRAM (32KB) write
                if (aux && aux->detectLen < kDetectBufCap)
                    aux->detectBuf[aux->detectLen++] = value;
                auxSpiData[cpu] = 0;
                bool hold = (auxSpiCnt[cpu] & BIT(6)) != 0;
                size_t n = aux ? aux->detectLen : 0;
                const uint8_t *dbuf = aux ? aux->detectBuf : nullptr;
                // Wait for CS deassert unless byte 260 arrives (> 256 data bytes -> only 32KB FRAM supports this).
                if (hold && n < (size_t)kDetectBufCap) {
                    auxWriteCount[cpu]++;
                    return;
                }
                if (!hold && n <= 1) {
                    if (aux) aux->detectLen = 0;
                    auxWriteCount[cpu] = 0;
                    return;
                }
                int readHint = inferredReadAddrBytes(aux);
                int addrBytes = 2;
                if (n == 2) {
                    addrBytes = 1;
                } else if (n >= (size_t)kDetectBufCap) {
                    addrBytes = 2;
                } else if (readHint == 1 && n <= 17) {
                    addrBytes = 1;
                } else if (readHint == 3 && n >= 4 && (!aux || !aux->readRuledOut3Byte)) {
                    addrBytes = 3;
                } else if (readHint == 2) {
                    addrBytes = 2;
                } else if (n == 17) {
                    addrBytes = 1;
                } else if (n == 259 || (n > 130 && (n & 3u) == 3u)) {
                    addrBytes = 3;
                } else {
                    addrBytes = 2;
                }
                int detected = 0x2000;
                uint32_t addr = 0;
                if (addrBytes == 1) {
                    detected = 0x200;
                    addr = dbuf[0];
                } else if (addrBytes == 3) {
                    detected = 0x20000;
                    addr = ((uint32_t)dbuf[0] << 16) | ((uint32_t)dbuf[1] << 8) | dbuf[2];
                } else {
                    addr = ((uint32_t)dbuf[0] << 8) | dbuf[1];
                    uint32_t end = addr + (uint32_t)(n - 2);
                    if (end > 0x8000u) detected = 0x10000;
                    else if (n > 34 || end > 0x2000u) detected = 0x8000;
                    else detected = 0x2000;
                }
                LOG_INFO("Auto-detected %d-byte save type (cmd 0x02, %u bytes%s)\n",
                         detected, (unsigned)n, hold ? ", streaming" : "");
                if (resizeSave(detected, false)) {
                    mutex.lock();
                    for (size_t i = (size_t)addrBytes; i < n; i++) {
                        if (addr < (uint32_t)saveSize) {
                            save[addr] = dbuf[i];
                            saveDirty = true;
                        }
                        addr++;
                    }
                    mutex.unlock();
                    auxAddress[cpu] = addr;
                }
                if (aux) aux->detectLen = 0;
                if (hold) auxWriteCount[cpu]++;
                else auxWriteCount[cpu] = 0;
                return;
            }

            default:
                if (!(auxSpiCnt[cpu] & BIT(6))) auxWriteCount[cpu] = 0;
                return;
            }
        }
        else if (saveSize == -1) {
            // Legacy NooDS detection when Settings::saveDb == 0 (preserves M1 golden hashes)
            switch (auxCommand[cpu]) {
            case 0x0B: // EEPROM 0.5KB: Read from upper memory
                LOG_INFO("Detected EEPROM 0.5KB save type\n");
                resizeSave(0x200, false);
                break;

            case 0x02: // EEPROM 64KB: Write to memory
                LOG_INFO("Detected EEPROM 64KB save type\n");
                resizeSave(0x10000, false);
                break;

            case 0x0A: // FLASH 512KB: Page write
                LOG_INFO("Detected FLASH 512KB save type\n");
                resizeSave(0x80000, false);
                break;

            default:
                // Deselect chip
                if (!(auxSpiCnt[cpu] & BIT(6)))
                    auxWriteCount[cpu] = 0;
                return;
            }
        }

        switch (saveSize) {
        case 0x200: // EEPROM 0.5KB
            switch (auxCommand[cpu]) {
            case 0x03: // Read from lower memory
                if (auxWriteCount[cpu] < 2) {
                    // On the second write, set the 1 byte address to read from
                    auxAddress[cpu] = value;
                    auxSpiData[cpu] = 0;
                }
                else {
                    // On writes 3+, read data from the save and send it back
                    auxSpiData[cpu] = (auxAddress[cpu] < 0x200) ? save[auxAddress[cpu]] : 0;
                    auxAddress[cpu]++;
                }
                break;

            case 0x0B: // Read from upper memory
                if (auxWriteCount[cpu] < 2) {
                    // On the second write, set the 1 byte address to read from
                    auxAddress[cpu] = 0x100 + value;
                    auxSpiData[cpu] = 0;
                }
                else {
                    // On writes 3+, read data from the save and send it back
                    auxSpiData[cpu] = (auxAddress[cpu] < 0x200) ? save[auxAddress[cpu]] : 0;
                    auxAddress[cpu]++;
                }
                break;

            case 0x02: // Write to lower memory
                if (auxWriteCount[cpu] < 2) {
                    // On the second write, set the 1 byte address to write to
                    auxAddress[cpu] = value;
                    auxSpiData[cpu] = 0;
                }
                else {
                    // On writes 3+, write data to the save
                    if (auxAddress[cpu] < 0x200) {
                        mutex.lock();
                        save[auxAddress[cpu]] = value;
                        saveDirty = true;
                        mutex.unlock();
                    }

                    auxAddress[cpu]++;
                    auxSpiData[cpu] = 0;
                }
                break;

            case 0x0A: // Write to upper memory
                if (auxWriteCount[cpu] < 2) {
                    // On the second write, set the 1 byte address to write to
                    auxAddress[cpu] = 0x100 + value;
                    auxSpiData[cpu] = 0;
                }
                else {
                    // On writes 3+, write data to the save
                    if (auxAddress[cpu] < 0x200) {
                        mutex.lock();
                        save[auxAddress[cpu]] = value;
                        saveDirty = true;
                        mutex.unlock();
                    }

                    auxAddress[cpu]++;
                    auxSpiData[cpu] = 0;
                }
                break;

            default:
                LOG_CRIT("Write to AUX SPI with unknown EEPROM 0.5KB command: 0x%X\n", auxCommand[cpu]);
                auxSpiData[cpu] = 0;
                break;
            }
            break;

        case 0x2000: case 0x8000: case 0x10000: case 0x20000: // EEPROM 8KB, 64KB, 128KB; FRAM 32KB
            switch (auxCommand[cpu]) {
            case 0x03: // Read from memory
                if (auxWriteCount[cpu] < ((saveSize == 0x20000) ? 4 : 3)) {
                    // On writes 2-3, set the 2 byte address to read from (not EEPROM 128KB)
                    // EEPROM 128KB uses a 3 byte address, so it's set on writes 2-4
                    auxAddress[cpu] |= value << ((((saveSize == 0x20000) ? 3 : 2) - auxWriteCount[cpu]) * 8);
                    auxSpiData[cpu] = 0;
                }
                else {
                    // On writes 4+, read data from the save and send it back
                    auxSpiData[cpu] = (auxAddress[cpu] < saveSize) ? save[auxAddress[cpu]] : pastEnd(this);
                    auxAddress[cpu]++;
                }
                break;

            case 0x02: // Write to memory
                if (auxWriteCount[cpu] < ((saveSize == 0x20000) ? 4 : 3)) {
                    // On writes 2-3, set the 2 byte address to write to (not EEPROM 128KB)
                    // EEPROM 128KB uses a 3 byte address, so it's set on writes 2-4
                    auxAddress[cpu] |= value << ((((saveSize == 0x20000) ? 3 : 2) - auxWriteCount[cpu]) * 8);
                    auxSpiData[cpu] = 0;
                }
                else {
                    // On writes 4+, write data to the save (dynamically grow 2-byte EEPROM/FRAM for unknown games)
                    if (saveSize < 0x10000 && auxAddress[cpu] >= (uint32_t)saveSize && auxAddress[cpu] < 0x10000) {
                        if (canAutoGrow(this))
                            resizeSave(auxAddress[cpu] < 0x8000 ? 0x8000 : 0x10000, true);
                    }
                    if (auxAddress[cpu] < saveSize) {
                        mutex.lock();
                        save[auxAddress[cpu]] = value;
                        saveDirty = true;
                        mutex.unlock();
                    }

                    auxAddress[cpu]++;
                    auxSpiData[cpu] = 0;
                }
                break;

            case 0x0A: // Cut-short unlisted FLASH (e.g. 128 KB file loaded as 0x20000): grow to 256 KB FLASH
                if (saveSize == 0x20000 && canAutoGrow(this) && resizeSave(0x40000, false)) {
                    if (auxWriteCount[cpu] < 4) {
                        auxAddress[cpu] |= value << ((3 - auxWriteCount[cpu]) * 8);
                        auxSpiData[cpu] = 0;
                    } else {
                        if (auxAddress[cpu] < (uint32_t)saveSize) {
                            mutex.lock();
                            save[auxAddress[cpu]] = value;
                            saveDirty = true;
                            mutex.unlock();
                        }
                        auxAddress[cpu]++;
                        auxSpiData[cpu] = 0;
                    }
                } else {
                    LOG_CRIT("Write to AUX SPI with unknown EEPROM/FRAM command: 0x%X\n", auxCommand[cpu]);
                    auxSpiData[cpu] = 0;
                }
                break;

            default:
                LOG_CRIT("Write to AUX SPI with unknown EEPROM/FRAM command: 0x%X\n", auxCommand[cpu]);
                auxSpiData[cpu] = 0;
                break;
            }
            break;

        case 0x40000: case 0x80000: case 0x100000: case 0x800000: // FLASH 256KB, 512KB, 1024KB, 8192KB
            switch (auxCommand[cpu]) {
            case 0x03: // Read data bytes
                if (auxWriteCount[cpu] < 4) {
                    // On writes 2-4, set the 3 byte address to read from
                    auxAddress[cpu] |= value << ((3 - auxWriteCount[cpu]) * 8);
                    auxSpiData[cpu] = 0;
                }
                else {
                    // On writes 5+, read data from the save and send it back
                    auxSpiData[cpu] = (auxAddress[cpu] < saveSize) ? save[auxAddress[cpu]] : pastEnd(this);
                    auxAddress[cpu]++;
                }
                break;

            case 0x02: case 0x0A: // Page program, page write (0x02 also: a 128 KB EEPROM whose unlisted game brought a 512 KB file)
                if (auxWriteCount[cpu] < 4) {
                    // On writes 2-4, set the 3 byte address to write to
                    auxAddress[cpu] |= value << ((3 - auxWriteCount[cpu]) * 8);
                    auxSpiData[cpu] = 0;
                }
                else {
                    // On writes 5+, write data to the save (dynamically grow FLASH up to the 512 KB budget)
                    if (saveSize < kMaxAutoFlash && auxAddress[cpu] >= (uint32_t)saveSize && auxAddress[cpu] < (uint32_t)kMaxAutoFlash) {
                        if (canAutoGrow(this))
                            resizeSave(kMaxAutoFlash, true);
                    }
                    if (auxAddress[cpu] < saveSize) {
                        mutex.lock();
                        save[auxAddress[cpu]] = value;
                        saveDirty = true;
                        mutex.unlock();
                    }

                    auxAddress[cpu]++;
                    auxSpiData[cpu] = 0;
                }
                break;

            case 0x08: // IR-related
                // If a gamecode starts with 'I', the game has an infrared port in its cartridge
                // This shares the same SPI as FLASH memory
                // Some games check this command as an anti-piracy measure
                auxSpiData[cpu] = ((romCode & 0xFF) == 'I') ? 0xAA : 0;
                break;

            default:
                LOG_CRIT("Write to AUX SPI with unknown FLASH command: 0x%X\n", auxCommand[cpu]);
                auxSpiData[cpu] = 0;
                break;
            }
            break;

        default:
            LOG_CRIT("Write to AUX SPI with unknown save size: 0x%X\n", saveSize);
            break;
        }
    }

    // Keep track of the write count
    if (auxSpiCnt[cpu] & BIT(6)) // Keep chip selected
        auxWriteCount[cpu]++;
    else // Deselect chip
        auxWriteCount[cpu] = 0;
}

void CartridgeNds::writeRomCtrl(bool cpu, uint32_t mask, uint32_t value) {
    bool transfer = false;

    // Set the release reset bit, but never clear it
    romCtrl[cpu] |= (value & BIT(29));

    // Start a transfer if the start bit changes from 0 to 1
    if (!(romCtrl[cpu] & BIT(31)) && (value & BIT(31)))
        transfer = true;

    // Write to one of the ROMCTRL registers
    mask &= 0xDF7F7FFF;
    romCtrl[cpu] = (romCtrl[cpu] & ~mask) | (value & mask);

    // Set the time to transfer a word: 4 cycles at either 4.2MHz or 6.7MHz
    wordCycles[cpu] = (romCtrl[cpu] & BIT(27)) ? (4 * 8) : (4 * 5);

    if (!transfer) return;

    // Determine the size of the block to transfer
    uint8_t size = (romCtrl[cpu] & 0x07000000) >> 24;
    switch (size) {
        case 0: blockSize[cpu] = 0; break;
        case 7: blockSize[cpu] = 4; break;
        default: blockSize[cpu] = 0x100 << size; break;
    }

    // Reverse the byte order of the ROM command
    uint64_t command = 0;
    for (int i = 0; i < 8; i++)
        command |= ((romCmdOut[cpu] >> (i * 8)) & 0xFF) << ((7 - i) * 8);

    // Decrypt the ROM command if encryption is enabled
    if (encrypted[cpu]) {
        initKeycode(2);
        command = decrypt64(command);
    }

    cmdMode = CMD_NONE;

    // Interpret the ROM command
    if (rom) {
        if (command == 0x0000000000000000) { // Get header
            cmdMode = CMD_HEADER;

            // Load the header from file if needed
            if (romFile)
                loadRomSection(0, blockSize[cpu]);
        }
        else if (command == 0x9000000000000000 || (command >> 60) == 0x1 || command == 0xB800000000000000) { // Get chip ID
            cmdMode = CMD_CHIP;
        }
        else if ((command >> 56) == 0x3C) { // Activate KEY1 encryption mode
            // Initialize KEY1 encryption
            encrypted[cpu] = true;
        }
        else if ((command >> 60) == 0x2) { // Get secure area
            cmdMode = CMD_SECURE;
            romAddrReal[cpu] = ((command & 0x0FFFF00000000000) >> 44) * 0x1000;

            // Load the secure area block from file if needed
            if (romFile) {
                loadRomSection(romAddrReal[cpu], blockSize[cpu]);
                romAddrVirt[cpu] = 0;
            }
            else {
                romAddrVirt[cpu] = romAddrReal[cpu];
            }
        }
        else if ((command >> 60) == 0xA) { // Enter main data mode
            // Disable KEY1 encryption
            // On hardware, this is where KEY2 encryption would start
            encrypted[cpu] = false;
        }
        else if ((command >> 56) == 0xB7) { // Get data
            cmdMode = CMD_DATA;
            romAddrReal[cpu] = (command >> 24) & romMask;

            // Load the ROM data from file if needed
            if (romFile) {
                if (romAddrReal[cpu] < 0x8000) {
                    // Workaround for address redirection when loading from file
                    loadRomSection(0, 0x8200 + blockSize[cpu]);
                    romAddrVirt[cpu] = romAddrReal[cpu];
                }
                else {
                    loadRomSection(romAddrReal[cpu], blockSize[cpu]);
                    romAddrVirt[cpu] = 0;
                }
            }
            else {
                romAddrVirt[cpu] = romAddrReal[cpu];
            }
        }
        else if (command != 0x9F00000000000000) { // Unknown (not dummy)
            LOG_CRIT("ROM transfer with unknown command: 0x%llX\n", command);
        }
    }

    if (blockSize[cpu] == 0) {
        // End the transfer right away if the block size is 0
        romCtrl[cpu] &= ~BIT(23); // Word not ready
        romCtrl[cpu] &= ~BIT(31); // Block ready

        // Trigger a block ready IRQ if enabled
        if (auxSpiCnt[cpu] & BIT(14))
            core->interpreter[cpu].sendInterrupt(19);
    }
    else {
        // Schedule the first word to be ready
        core->schedule(SchedTask(CART9_WORD_READY + cpu), wordCycles[cpu]);
        readCount[cpu] = 0;
    }
}

uint32_t CartridgeNds::readRomDataIn(bool cpu) {
    // Don't transfer if the word ready bit isn't set
    if (!(romCtrl[cpu] & BIT(23)))
        return 0;

    // Mark the next word as not ready
    romCtrl[cpu] &= ~BIT(23);

    // Increment the read counter
    if ((readCount[cpu] += 4) == blockSize[cpu]) {
        // End the transfer when the block size has been reached
        romCtrl[cpu] &= ~BIT(31); // Block ready

        // Trigger a block ready IRQ if enabled
        if (auxSpiCnt[cpu] & BIT(14))
            core->interpreter[cpu].sendInterrupt(19);
    }
    else if (core->loose && !core->dma[cpu].armedFor(cpu == 0 ? 5 : 2)) {
        // dec11 loose timing (core.cpp): a CPU reading the card word by word finds the next word ready at once, as
        // if the card had kept up with it: no event and no slice end a word. Not while a DS-cartridge DMA is armed:
        // its transfers stay one event a word (a transfer of more than one word would queue one more per word read)
        romCtrl[cpu] |= BIT(23);
    }
    else {
        // Schedule the next word to be ready
        core->schedule(SchedTask(CART9_WORD_READY + cpu), wordCycles[cpu]);
    }

    // Return a value from the cart depending on the current command
    switch (cmdMode) {
    case CMD_HEADER:
        // Read the ROM header, repeated every 0x1000 bytes
        return U8TO32(rom, (readCount[cpu] - 4) & 0xFFF);

    case CMD_CHIP:
        // Read the chip ID, repeated every 4 bytes
        // ROM dumps don't provide a chip ID, so use a fake one
        return 0x00001FC2;

    case CMD_SECURE:
        // Encrypt the first 2KB of the secure area
        if (!romEncrypted && romAddrReal[cpu] == 0x4000 && readCount[cpu] <= 0x800) {
            // Supply the 'encryObj' string for the first 8 bytes (overwritten during decryption)
            uint64_t data = (readCount[cpu] <= 8) ? 0x6A624F7972636E65 :
                U8TO64(rom, (romAddrVirt[cpu] + readCount[cpu] - 4) & ~7);

            // Encrypt the data
            initKeycode(3);
            data = encrypt64(data);

            // Double-encrypt the 'encryObj' string
            if (readCount[cpu] <= 8) {
                initKeycode(2);
                data = encrypt64(data);
            }

            return data >> (((romAddrReal[cpu] + readCount[cpu]) & 4) ? 0 : 32);
        }

        // Read data from the selected secure area block
        return U8TO32(rom, romAddrVirt[cpu] + readCount[cpu] - 4);

    case CMD_DATA:
        // Read ROM data from the given address
        // This command can't read the first 32KB of a ROM, so it redirects the address
        // Some games verify that the first 32KB are unreadable as an anti-piracy measure
        uint32_t address = romAddrVirt[cpu] + readCount[cpu] - 4;
        if (romAddrReal[cpu] + readCount[cpu] <= 0x8000) address = 0x8000 + (address & 0x1FF);
        if (address < romSize) return U8TO32(rom, address);
    }

    // Default to endless 0xFFs if there's no actual data to read
    return 0xFFFFFFFF;
}

void CartridgeGba::saveState(FILE *file) {
    // Write state data to the file
    fwrite(&saveSize, sizeof(saveSize), 1, file);
    if (saveSize > 0) fwrite(save, 1, saveSize, file);
    fwrite(&eepromCount, sizeof(eepromCount), 1, file);
    fwrite(&eepromCmd, sizeof(eepromCmd), 1, file);
    fwrite(&eepromData, sizeof(eepromData), 1, file);
    fwrite(&eepromDone, sizeof(eepromDone), 1, file);
    fwrite(&flashCmd, sizeof(flashCmd), 1, file);
    fwrite(&bankSwap, sizeof(bankSwap), 1, file);
    fwrite(&flashErase, sizeof(flashErase), 1, file);
}

void CartridgeGba::loadState(FILE *file) {
    // Read state data from the file
    fread(&saveSize, sizeof(saveSize), 1, file);
    if (saveSize > 0) fread(save, 1, saveSize, file);
    fread(&eepromCount, sizeof(eepromCount), 1, file);
    fread(&eepromCmd, sizeof(eepromCmd), 1, file);
    fread(&eepromData, sizeof(eepromData), 1, file);
    fread(&eepromDone, sizeof(eepromDone), 1, file);
    fread(&flashCmd, sizeof(flashCmd), 1, file);
    fread(&bankSwap, sizeof(bankSwap), 1, file);
    fread(&flashErase, sizeof(flashErase), 1, file);

    // Don't overwrite the save file right away; wait until it's modified.
    // Keep dbSize intact so unknown games (dbSize == -1) can still grow after a state load.
    saveDirty = false;
    dropDetect(this);
}

bool CartridgeGba::findString(std::string string) {
    // Scan a GBA ROM for a string and report if it was found
    for (int i = 0; i < romSize; i += 4) {
        bool found = true;

        for (size_t j = 0; j < string.length(); j++) {
            if (i + j >= romSize || rom[i + j] != string[j]) {
                found = false;
                break;
            }
        }

        if (found)
            return true;
    }

    return false;
}

bool CartridgeGba::loadRom() {
    // Set the valid GBA save sizes
    if (saveSizes.empty()) {
        saveSizes.push_back(0x00000); // None
        saveSizes.push_back(0x00200); // EEPROM 0.5KB
        saveSizes.push_back(0x02000); // EEPROM 8KB
        saveSizes.push_back(0x08000); // SRAM 32KB
        saveSizes.push_back(0x10000); // FLASH 64KB
        saveSizes.push_back(0x20000); // FLASH 128KB
    }

    // GBA carts are not supported by this core (DS games only)
    return false;
    if (!Cartridge::loadRom()) return false;
    loadRomSection(0, romSize);
    romFile = false;

    // Calculate the mask for ROM mirroring
    if (romSize > 0xAC && rom[0xAC] == 'F') { // NES classic
        // NES classic ROMs are mirrored based on their size
        for (romMask = 1; romMask < romSize; romMask <<= 1);
        romMask--;
    }
    else {
        // Most ROMs are only mirrored each 32MB wait state area
        romMask = 0x1FFFFFF;
    }

    // Detect if the cart has an RTC by searching for the relevant string
    if (findString("SIIRTC_V"))
        core->rtc.enableGpRtc();

    // Update the memory maps at the GBA ROM locations
    core->memory.updateMap9(0x08000000, 0x0A000000);
    core->memory.updateMap7(0x08000000, 0x0D000000);

    // If the save size is unknown, try to detect it
    if (saveSize == -1) {
        const std::string saveStrs[] = { "EEPROM_V", "SRAM_V", "FLASH_V", "FLASH512_V", "FLASH1M_V" };

        // Unlike the DS, a GBA cart's save type can be detected by searching for strings in the ROM
        // Search the ROM for a save string so a new save of that type can be created
        for (int i = 0; i < 5; i++) {
            if (!findString(saveStrs[i]))
                continue;

            // Create a new GBA save of the detected type
            switch (i) {
            case 0: // EEPROM
                // EEPROM can be either 0.5KB or 8KB, so it must be guessed based on how the game uses it
                return true;

            case 1: // SRAM 32KB
                LOG_INFO("Detected SRAM 32KB save type\n");
                resizeSave(0x8000, false);
                return true;

            case 2: case 3: // FLASH 64KB
                LOG_INFO("Detected FLASH 64KB save type\n");
                resizeSave(0x10000, false);
                return true;

            case 4: // FLASH 128KB
                LOG_INFO("Detected FLASH 128KB save type\n");
                resizeSave(0x20000, false);
                return true;
            }
        }
    }
    return true;
}

uint8_t CartridgeGba::eepromRead() {
    if (saveSize == -1) {
        // Detect the save size based on how many command bits were sent before reading
        if (eepromCount == 9) {
            LOG_INFO("Detected EEPROM 0.5KB save type\n");
            resizeSave(0x200, false);
        }
        else {
            LOG_INFO("Detected EEPROM 8KB save type\n");
            resizeSave(0x2000, false);
        }
    }

    // EEPROM 0.5KB uses 8-bit commands, and EEPROM 8KB uses 16-bit commands
    uint8_t length = (saveSize == 0x200) ? 8 : 16;

    if (((eepromCmd & 0xC000) >> 14) == 0x3 && eepromCount >= length + 1) { // Read
        if (++eepromCount >= length + 6) {
            // Read the data bits, MSB first
            int bit = 63 - (eepromCount - (length + 6));
            uint16_t addr = (saveSize == 0x200) ? ((eepromCmd & 0x3F00) >> 8) : (eepromCmd & 0x03FF);
            uint8_t value = (save[addr * 8 + bit / 8] & BIT(bit % 8)) >> (bit % 8);

            // Reset the transfer at the end
            if (eepromCount >= length + 69) {
                eepromCount = 0;
                eepromCmd = 0;
                eepromData = 0;
            }

            return value;
        }
    }
    else if (eepromDone) {
        // Signal that a write has finished
        return 1;
    }

    return 0;
}

void CartridgeGba::eepromWrite(uint8_t value) {
    eepromDone = false;

    // EEPROM 0.5KB uses 8-bit commands, and EEPROM 8KB uses 16-bit commands
    uint8_t length = (saveSize == 0x200) ? 8 : 16;

    if (eepromCount < length) {
        // Get the command bits
        eepromCmd |= (value & BIT(0)) << (16 - ++eepromCount);
    }
    else if (((eepromCmd & 0xC000) >> 14) == 0x3) { // Read
        // Accept the last bit to finish the read command
        if (eepromCount < length + 1)
            eepromCount++;
    }
    else if (((eepromCmd & 0xC000) >> 14) == 0x2) { // Write
        // Get the data bits, MSB first
        if (++eepromCount <= length + 64)
            eepromData |= (uint64_t)(value & BIT(0)) << (length + 64 - eepromCount);

        if (eepromCount >= length + 65) {
            // Games will probably read first, so the save size can be detected from that
            // If something decides to write first, it becomes a lot harder to detect the size
            // In this case, just assume EEPROM 8KB and create an empty save
            if (saveSize == -1) {
                LOG_INFO("Detected EEPROM 8KB save type\n");
                resizeSave(0x2000, false);
            }

            // Write the data after all the bits have been received
            mutex.lock();
            uint16_t addr = (saveSize == 0x200) ? ((eepromCmd & 0x3F00) >> 8) : (eepromCmd & 0x03FF);
            for (unsigned int i = 0; i < 8; i++)
                save[addr * 8 + i] = eepromData >> (i * 8);
            saveDirty = true;
            mutex.unlock();

            // Reset the transfer
            eepromCount = 0;
            eepromCmd = 0;
            eepromData = 0;
            eepromDone = true;
        }
    }
}

uint8_t CartridgeGba::sramRead(uint32_t address) {
    if (saveSize == 0x8000 && address < 0xE008000) { // SRAM
        // Read a single byte because the data bus is only 8 bits
        return save[address - 0xE000000];
    }
    else if ((saveSize == 0x10000 || saveSize == 0x20000) && address < 0xE010000) { // FLASH
        // Run a FLASH command
        if (flashCmd == 0x90 && address == 0xE000000) {
            // Read the chip manufacturer ID
            return 0xC2;
        }
        else if (flashCmd == 0x90 && address == 0xE000001) {
            // Read the chip device ID
            return (saveSize == 0x10000) ? 0x1C : 0x09;
        }
        else {
            // Read a single byte
            if (bankSwap) address += 0x10000;
            return save[address - 0xE000000];
        }
    }

    return 0xFF;
}

void CartridgeGba::sramWrite(uint32_t address, uint8_t value) {
    if (saveSize == 0x8000 && address < 0xE008000) { // SRAM
        // Write a single byte because the data bus is only 8 bits
        mutex.lock();
        save[address - 0xE000000] = value;
        saveDirty = true;
        mutex.unlock();
    }
    else if ((saveSize == 0x10000 || saveSize == 0x20000) && address < 0xE010000) { // FLASH
        // Run a FLASH command
        if (flashCmd == 0xA0) {
            // Write a single byte
            if (bankSwap) address += 0x10000;
            mutex.lock();
            save[address - 0xE000000] = value;
            saveDirty = true;
            mutex.unlock();
            flashCmd = 0xF0;
        }
        else if (flashErase && (address & ~0x000F000) == 0xE000000 && (value & 0xFF) == 0x30) {
            // Erase a sector
            if (bankSwap) address += 0x10000;
            mutex.lock();
            memset(&save[address - 0xE000000], 0xFF, 0x1000 * sizeof(uint8_t));
            saveDirty = true;
            mutex.unlock();
            flashErase = false;
        }
        else if (saveSize == 0x20000 && flashCmd == 0xB0 && address == 0xE000000) {
            // Swap the ROM banks on 128KB carts
            bankSwap = value;
            flashCmd = 0xF0;
        }
        else if (address == 0xE005555) {
            // Write the FLASH command byte
            flashCmd = value;

            // Handle erase commands
            if (flashCmd == 0x80) {
                flashErase = true;
            }
            else if (flashCmd != 0xAA) {
                flashErase = false;
            }
            else if (flashErase && flashCmd == 0x10) {
                mutex.lock();
                memset(save, 0xFF, saveSize * sizeof(uint8_t));
                saveDirty = true;
                mutex.unlock();
            }
        }
    }
}
