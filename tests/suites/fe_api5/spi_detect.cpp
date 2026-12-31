/* Issue #92 (B2): direct CartridgeNds dynamic SPI autodetection tests for unknown games (saveDb = 1, db = -1). */
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include "core/core.h"

extern "C" {
#include "devices.h"
}

static int32_t db_unknown(const uint8_t *, uint32_t) { return -1; }
static int32_t db_8k(const uint8_t *, uint32_t) { return 0x2000; }
static int32_t db_none(const uint8_t *, uint32_t) { return 0; }

bool cartLoadUnlisted(Cartridge &c, const uint8_t *data, int size, int addrBytes);

static void spi_tx(CartridgeNds &c, uint8_t cmd, const uint8_t *bytes, size_t n, uint8_t *out)
{
    c.writeAuxSpiCnt(0, 0xFFFF, 0xA040);   /* SPI enable + hold CS */
    c.writeAuxSpiData(0, cmd);
    for (size_t i = 0; i < n; i++) {
        if (i + 1 == n) c.writeAuxSpiCnt(0, 0xFFFF, 0xA000);   /* release CS on last byte */
        c.writeAuxSpiData(0, bytes[i]);
        if (out) out[i] = c.readAuxSpiData(0);
    }
}

extern "C" int fe_api5_test_spi_autodetect(void)
{
    int errs = 0;
    noods_set_save_db(db_unknown);
    Settings::saveDb = 1;
    Settings::romInRam = 0;

    /* 1. Read before write returns 0xFF and leaves saveSize == -1; then 32-byte 0x02 write -> 8 KB EEPROM,
     *    growing dynamically to 32 KB and 64 KB when higher addresses are written. */
    {
        std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c = core->cartridgeNds;
        if (c.getSaveSize() != -1 || c.getSaveDbSize() != -1) errs++;
        uint8_t rbuf[6] = { 0, 0, 0, 0, 0, 0 }, rout[6] = {};
        spi_tx(c, 0x03, rbuf, 6, rout);
        if (c.getSaveSize() != -1 || rout[2] != 0xFF || rout[5] != 0xFF) errs++;

        uint8_t w32[2 + 32];
        w32[0] = 0x00; w32[1] = 0x20;   /* addr 0x0020 */
        for (int i = 0; i < 32; i++) w32[2 + i] = (uint8_t) (0xA0 + i);
        spi_tx(c, 0x02, w32, sizeof w32, nullptr);
        if (c.getSaveSize() != 0x2000 || !c.isSaveDirty()) errs++;
        if (c.getSave()[0x20] != 0xA0 || c.getSave()[0x3F] != 0xBF) errs++;

        /* Write past 8 KB (at 0x2010) -> dynamically grows to 32 KB keeping earlier data */
        uint8_t wgrow1[2 + 4] = { 0x20, 0x10, 0x11, 0x22, 0x33, 0x44 };
        spi_tx(c, 0x02, wgrow1, sizeof wgrow1, nullptr);
        if (c.getSaveSize() != 0x8000 || c.getSave()[0x20] != 0xA0 || c.getSave()[0x2013] != 0x44) errs++;

        /* Write past 32 KB (at 0x9000) -> dynamically grows to 64 KB keeping earlier data */
        uint8_t wgrow2[2 + 2] = { 0x90, 0x00, 0x55, 0x66 };
        spi_tx(c, 0x02, wgrow2, sizeof wgrow2, nullptr);
        if (c.getSaveSize() != 0x10000 || c.getSave()[0x20] != 0xA0 || c.getSave()[0x2013] != 0x44 || c.getSave()[0x9001] != 0x66) errs++;
    }

    /* 2. 0x0A 256-byte page write -> 256 KB FLASH, growing dynamically to 512 KB, capped at 512 KB budget */
    {
        std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c = core->cartridgeNds;
        uint8_t w256[3 + 256];
        w256[0] = 0x00; w256[1] = 0x01; w256[2] = 0x00;   /* addr 0x000100 */
        for (int i = 0; i < 256; i++) w256[3 + i] = (uint8_t) (i ^ 0x5A);
        spi_tx(c, 0x0A, w256, sizeof w256, nullptr);
        if (c.getSaveSize() != 0x40000 || !c.isSaveDirty()) errs++;
        if (c.getSave()[0x100] != 0x5A || c.getSave()[0x1FF] != (uint8_t)(0xFF ^ 0x5A)) errs++;

        uint8_t wgrow[3 + 4] = { 0x04, 0x02, 0x00, 0xDE, 0xAD, 0xBE, 0xEF };
        spi_tx(c, 0x0A, wgrow, sizeof wgrow, nullptr);
        if (c.getSaveSize() != 0x80000 || c.getSave()[0x100] != 0x5A || c.getSave()[0x40203] != 0xEF) errs++;

        /* Writes past the 512 KB unknown-game budget must not jump to 1 MB / 8 MB */
        uint8_t whigh[3 + 4] = { 0x20, 0x00, 0x00, 0x12, 0x34, 0x56, 0x78 };
        spi_tx(c, 0x0A, whigh, sizeof whigh, nullptr);
        if (c.getSaveSize() != 0x80000 || c.getSave()[0x40203] != 0xEF) errs++;
    }

    /* 3. Short 0x0A FLASH writes (1, 4, 14 data bytes) -> 256 KB FLASH, NEVER 0.5 KB EEPROM */
    {
        static const size_t lens[3] = { 1, 4, 14 };
        for (size_t li = 0; li < 3; li++) {
            std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
            CartridgeNds &c = core->cartridgeNds;
            uint8_t w[3 + 14];
            w[0] = 0x00; w[1] = 0x02; w[2] = 0x10;   /* 3-byte addr 0x000210 */
            for (size_t i = 0; i < lens[li]; i++) w[3 + i] = (uint8_t) (0x40 + i);
            spi_tx(c, 0x0A, w, 3 + lens[li], nullptr);
            if (c.getSaveSize() != 0x40000 || !c.isSaveDirty()) errs++;
            if (c.getSave()[0x210] != 0x40 || c.getSave()[0x210 + lens[li] - 1] != (uint8_t)(0x40 + lens[li] - 1)) errs++;
        }
    }

    /* 4. 0x02 16-byte page write (1-byte addr, 17 bytes after cmd) -> 0.5 KB EEPROM */
    {
        std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c = core->cartridgeNds;
        uint8_t w16[1 + 16];
        w16[0] = 0x10;
        for (int i = 0; i < 16; i++) w16[1 + i] = (uint8_t) (0x30 + i);
        spi_tx(c, 0x02, w16, sizeof w16, nullptr);
        if (c.getSaveSize() != 0x200 || c.getSave()[0x10] != 0x30 || c.getSave()[0x1F] != 0x3F) errs++;
    }

    /* 5. 0x02 256-byte page write (3-byte addr, 259 bytes after cmd) -> 128 KB EEPROM */
    {
        std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c = core->cartridgeNds;
        uint8_t w256[3 + 256];
        w256[0] = 0x01; w256[1] = 0x00; w256[2] = 0x00;   /* addr 0x010000 */
        for (int i = 0; i < 256; i++) w256[3 + i] = (uint8_t) (i + 7);
        spi_tx(c, 0x02, w256, sizeof w256, nullptr);
        if (c.getSaveSize() != 0x20000 || c.getSave()[0x10000] != 7 || c.getSave()[0x100FF] != (uint8_t)(255 + 7)) errs++;
    }

    /* 6. Long FRAM write (> 512 bytes in one 0x02 transaction) streams completely without dropping bytes */
    {
        std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c = core->cartridgeNds;
        uint8_t w1k[2 + 1024];
        w1k[0] = 0x01; w1k[1] = 0x00;   /* addr 0x0100 */
        for (int i = 0; i < 1024; i++) w1k[2 + i] = (uint8_t) ((i * 13 + 5) & 0xFF);
        spi_tx(c, 0x02, w1k, sizeof w1k, nullptr);
        if (c.getSaveSize() != 0x8000 || !c.isSaveDirty()) errs++;
        for (int i = 0; i < 1024; i++) {
            if (c.getSave()[0x100 + i] != w1k[2 + i]) { errs++; break; }
        }
    }

    /* 7. 256-byte FRAM write (2 + 256 = 258 bytes) -> 32 KB FRAM (2-byte addr), NOT 128 KB EEPROM */
    {
        std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c = core->cartridgeNds;
        uint8_t wfram[2 + 256];
        wfram[0] = 0x02; wfram[1] = 0x00;
        for (int i = 0; i < 256; i++) wfram[2 + i] = (uint8_t) (0x90 ^ i);
        spi_tx(c, 0x02, wfram, sizeof wfram, nullptr);
        if (c.getSaveSize() != 0x8000 || c.getSave()[0x200] != 0x90 || c.getSave()[0x2FF] != (uint8_t)(0x90 ^ 0xFF)) errs++;
    }

    /* 8. Prior 0x03 reads disambiguate 1-, 2-, and 3-byte address widths for non-standard write lengths */
    {
        /* 8a: 2-byte-addr 0x03 read (n = 18) followed by 15-byte 0x02 write (n = 17) -> 8 KB EEPROM, NOT 0.5 KB */
        std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c = core->cartridgeNds;
        uint8_t r16[2 + 16] = {};
        spi_tx(c, 0x03, r16, sizeof r16, nullptr);
        uint8_t w15[2 + 15];
        w15[0] = 0x00; w15[1] = 0x40;
        for (int i = 0; i < 15; i++) w15[2 + i] = (uint8_t) (0xC0 + i);
        spi_tx(c, 0x02, w15, sizeof w15, nullptr);
        if (c.getSaveSize() != 0x2000 || c.getSave()[0x40] != 0xC0 || c.getSave()[0x4E] != 0xCE) errs++;
    }
    {
        /* 8b: 1-byte-addr 0x03 read (n = 2) followed by 4-byte 0x02 write (n = 5) -> 0.5 KB EEPROM */
        std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c = core->cartridgeNds;
        uint8_t r1[1 + 1] = {};
        spi_tx(c, 0x03, r1, sizeof r1, nullptr);
        uint8_t w4[1 + 4] = { 0x20, 0x11, 0x22, 0x33, 0x44 };
        spi_tx(c, 0x02, w4, sizeof w4, nullptr);
        if (c.getSaveSize() != 0x200 || c.getSave()[0x20] != 0x11 || c.getSave()[0x23] != 0x44) errs++;
    }
    {
        /* 8c: 3-byte-addr 0x03 read (n = 19) followed by 4-byte 0x02 write (n = 7) -> 128 KB EEPROM */
        std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c = core->cartridgeNds;
        uint8_t r16[3 + 16] = {};
        spi_tx(c, 0x03, r16, sizeof r16, nullptr);
        uint8_t w4[3 + 4] = { 0x01, 0x20, 0x00, 0xAA, 0xBB, 0xCC, 0xDD };
        spi_tx(c, 0x02, w4, sizeof w4, nullptr);
        if (c.getSaveSize() != 0x20000 || c.getSave()[0x12000] != 0xAA || c.getSave()[0x12003] != 0xDD) errs++;
    }

    {
        /* 8d: the read of one byte at address 0 that Nintendo's library begins with: 3 bytes -> 2-byte address (17 bytes
         * written are 2 + 15), 4 bytes -> 3-byte address (a short 0x02 write is the 128 KB EEPROM's) */
        std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c = core->cartridgeNds;
        uint8_t zero[4] = {}, w15[2 + 15] = { 0x00, 0x40, 0xC0 };
        spi_tx(c, 0x03, zero, 3, nullptr);
        spi_tx(c, 0x02, w15, sizeof w15, nullptr);
        if (c.getSaveSize() != 0x2000 || c.getSave()[0x40] != 0xC0) errs++;
        /* behind the 8 KB found so far: erased, not 0 */
        uint8_t far[4] = { 0x30, 0x00, 0, 0 }, got[4] = {};
        spi_tx(c, 0x03, far, 4, got);
        if (got[2] != 0xFF || got[3] != 0xFF) errs++;
        std::unique_ptr<Core> core2(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c2 = core2->cartridgeNds;
        uint8_t w4[3 + 4] = { 0x01, 0x20, 0x00, 0xAA, 0xBB, 0xCC, 0xDD };
        spi_tx(c2, 0x03, zero, 4, nullptr);
        spi_tx(c2, 0x02, w4, sizeof w4, nullptr);
        if (c2.getSaveSize() != 0x20000 || c2.getSave()[0x12003] != 0xDD) errs++;
    }
    {
        /* 8e: the upper half of 0.5 KB written before anything is read: 0x0A with a first byte no 512 KB FLASH has */
        std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c = core->cartridgeNds;
        uint8_t w16[1 + 16] = { 0x10, 0x31, 0x32 };
        spi_tx(c, 0x0A, w16, sizeof w16, nullptr);
        if (c.getSaveSize() != 0x200 || c.getSave()[0x110] != 0x31 || c.getSave()[0x111] != 0x32) errs++;
    }

    /* 9. Unknown-game saves keep growing after loadSaveData() and loadState(); known DB games stay fixed */
    {
        std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c = core->cartridgeNds;
        uint8_t init8k[0x2000];
        memset(init8k, 0x55, sizeof init8k);
        if (!c.loadSaveData(init8k, sizeof init8k) || c.getSaveSize() != 0x2000) errs++;

        /* Save state while at 8 KB, then reload state -> growth must still work */
        FILE *sf = tmpfile();
        if (!sf) { errs++; }
        else {
            c.saveState(sf);
            rewind(sf);
            c.loadState(sf);
            fclose(sf);
        }
        uint8_t wgrow1[2 + 4] = { 0x20, 0x10, 0x11, 0x22, 0x33, 0x44 };
        spi_tx(c, 0x02, wgrow1, sizeof wgrow1, nullptr);
        if (c.getSaveSize() != 0x8000 || c.getSave()[0] != 0x55 || c.getSave()[0x2013] != 0x44) errs++;

        /* Simulated nds_core_reset(): carry over 8 KB save to a fresh Core -> growth must still work */
        core.reset();
        core.reset(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c2 = core->cartridgeNds;
        if (!c2.loadSaveData(init8k, sizeof init8k) || c2.getSaveSize() != 0x2000) errs++;
        spi_tx(c2, 0x02, wgrow1, sizeof wgrow1, nullptr);
        if (c2.getSaveSize() != 0x8000 || c2.getSave()[0] != 0x55 || c2.getSave()[0x2013] != 0x44) errs++;
        uint8_t wgrow2[2 + 2] = { 0x90, 0x00, 0x77, 0x88 };
        spi_tx(c2, 0x02, wgrow2, sizeof wgrow2, nullptr);
        if (c2.getSaveSize() != 0x10000 || c2.getSave()[0x9001] != 0x88) errs++;

        /* FLASH 256 KB loaded from disk for unknown game still grows to 512 KB */
        uint8_t *init256k = new uint8_t[0x40000];
        memset(init256k, 0x77, 0x40000);
        if (!c2.loadSaveData(init256k, 0x40000) || c2.getSaveSize() != 0x40000) errs++;
        delete[] init256k;
        uint8_t wfgrow[3 + 4] = { 0x04, 0x01, 0x00, 0xAB, 0xCD, 0xEF, 0x01 };
        spi_tx(c2, 0x0A, wfgrow, sizeof wfgrow, nullptr);
        if (c2.getSaveSize() != 0x80000 || c2.getSave()[0] != 0x77 || c2.getSave()[0x40103] != 0x01) errs++;
    }
    {
        /* Known DB game (8 KB): must NOT auto-grow past DB size */
        noods_set_save_db(db_8k);
        std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c = core->cartridgeNds;
        if (c.getSaveSize() != 0x2000 || c.getSaveDbSize() != 0x2000) errs++;
        uint8_t wover[2 + 4] = { 0x20, 0x10, 0x11, 0x22, 0x33, 0x44 };
        spi_tx(c, 0x02, wover, sizeof wover, nullptr);
        if (c.getSaveSize() != 0x2000) errs++;
    }
    {
        /* 10. GAMEDB_NONE (chip == 0): resizeSave(0, false) has no UB, saveSize == 0, save == nullptr */
        noods_set_save_db(db_none);
        std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c = core->cartridgeNds;
        if (c.getSaveSize() != 0 || c.getSaveDbSize() != 0 || c.getSave() != nullptr) errs++;
        uint8_t w[2 + 4] = { 0x00, 0x00, 0xAA, 0xBB, 0xCC, 0xDD };
        spi_tx(c, 0x02, w, sizeof w, nullptr);
        if (c.getSaveSize() != 0 || c.isSaveDirty()) errs++;
    }

    noods_set_save_db(db_unknown);

    /* 11. Non-multiple-of-4 reads (3, 5, 6 data bytes on 2-byte chip) must NOT misvote 1- or 3-byte */
    {
        std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c = core->cartridgeNds;
        uint8_t r3[2 + 3] = { 0x00, 0x10, 0, 0, 0 };
        uint8_t r5[2 + 5] = { 0x00, 0x20, 0, 0, 0, 0, 0 };
        uint8_t r6[2 + 6] = { 0x00, 0x30, 0, 0, 0, 0, 0, 0 };
        spi_tx(c, 0x03, r3, sizeof r3, nullptr);
        spi_tx(c, 0x03, r5, sizeof r5, nullptr);
        spi_tx(c, 0x03, r6, sizeof r6, nullptr);
        uint8_t w8[2 + 8] = { 0x00, 0x40, 1, 2, 3, 4, 5, 6, 7, 8 };
        spi_tx(c, 0x02, w8, sizeof w8, nullptr);
        if (c.getSaveSize() != 0x2000 || c.getSave()[0x40] != 1 || c.getSave()[0x47] != 8) errs++;
    }

    /* 12. KIND_UNDECIDED first-read accuracy:
     *     - 256 KB & 512 KB nearly-empty FLASH 1-byte read at 0x000000 (n == 4) returns save[0], NOT save[1]
     *     - 256 KB nearly-empty FLASH direct 16-byte read (no probe) returns exact save[0..15]
     *     - 512 KB nearly-empty FLASH read at 0x000123 (non-zero A0) returns exact save[0x123..0x12A]
     *     - 0.5 KB EEPROM padded to 512 KB 1-byte read at 0x10 (n == 2) returns exact save[0x10] & shrinks to 0x200
     *     - 2-byte chip on padded 64 KB file doing 2-byte read at 0x0000 (n == 4) returns exact save[0], save[1] */
    {
        uint8_t *buf512 = new uint8_t[0x80000];
        memset(buf512, 0xFF, 0x80000);
        for (int i = 0; i < 3000; i++) buf512[i] = (uint8_t)(i * 11 + 3);

        /* 12a: 256 KB FLASH 1-byte read at 0x000000 returns exact save[0] */
        {
            std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
            CartridgeNds &c = core->cartridgeNds;
            if (!cartLoadUnlisted(c, buf512, 0x40000, 0)) errs++;
            uint8_t q[4] = { 0, 0, 0, 0 }, out[4] = {};
            spi_tx(c, 0x03, q, 4, out);
            if (out[3] != buf512[0]) errs++;
            uint8_t q16[3 + 16] = {}, out16[3 + 16] = {};
            spi_tx(c, 0x03, q16, sizeof q16, out16);
            if (memcmp(out16 + 3, buf512, 16) != 0 || c.getSaveSize() != 0x40000) errs++;
        }
        /* 12b: 256 KB FLASH direct 16-byte read (no 1-byte probe) returns exact save[0..15] */
        {
            std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
            CartridgeNds &c = core->cartridgeNds;
            if (!cartLoadUnlisted(c, buf512, 0x40000, 0)) errs++;
            uint8_t q16[3 + 16] = {}, out16[3 + 16] = {};
            spi_tx(c, 0x03, q16, sizeof q16, out16);
            if (memcmp(out16 + 3, buf512, 16) != 0 || c.getSaveSize() != 0x40000) errs++;
        }
        /* 12c: 512 KB FLASH 1-byte read at 0x000000 returns exact save[0]; read at 0x000123 returns exact data */
        {
            std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
            CartridgeNds &c = core->cartridgeNds;
            if (!cartLoadUnlisted(c, buf512, 0x80000, 0)) errs++;
            uint8_t q[4] = { 0, 0, 0, 0 }, out[4] = {};
            spi_tx(c, 0x03, q, 4, out);
            if (out[3] != buf512[0]) errs++;
        }
        {
            std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
            CartridgeNds &c = core->cartridgeNds;
            if (!cartLoadUnlisted(c, buf512, 0x80000, 0)) errs++;
            uint8_t q[3 + 8] = { 0x00, 0x01, 0x23 }, out[3 + 8] = {};
            spi_tx(c, 0x03, q, sizeof q, out);
            if (memcmp(out + 3, buf512 + 0x123, 8) != 0 || c.getSaveSize() != 0x80000) errs++;
        }
        /* 12d: 2-byte chip on padded 512 KB doing n == 4 all-zeros read followed by n == 18 decides 64 KB (not stuck!) */
        {
            std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
            CartridgeNds &c = core->cartridgeNds;
            if (!cartLoadUnlisted(c, buf512, 0x80000, 0)) errs++;
            uint8_t q4[4] = { 0, 0, 0, 0 };
            spi_tx(c, 0x03, q4, 4, nullptr);
            uint8_t q16[2 + 16] = {};
            spi_tx(c, 0x03, q16, sizeof q16, nullptr);
            if (c.getSaveSize() != 0x10000) errs++;
        }
        /* 12e: 2-byte chip on padded 64 KB doing n == 4 all-zeros read returns exact save[0], save[1] */
        {
            std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
            CartridgeNds &c = core->cartridgeNds;
            if (!cartLoadUnlisted(c, buf512, 0x10000, 0)) errs++;
            uint8_t q4[4] = { 0, 0, 0, 0 }, out4[4] = {};
            spi_tx(c, 0x03, q4, 4, out4);
            if (out4[2] != buf512[0] || out4[3] != buf512[1]) errs++;
        }
        /* 12f: 0.5 KB EEPROM padded to 512 KB: 1-byte read at 0x10 returns exact save[0x10] & shrinks to 0x200 */
        {
            uint8_t *buf512_small = new uint8_t[0x80000];
            memset(buf512_small, 0xFF, 0x80000);
            for (int i = 0; i < 200; i++) buf512_small[i] = (uint8_t)(0x40 + i);
            std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
            CartridgeNds &c = core->cartridgeNds;
            if (!cartLoadUnlisted(c, buf512_small, 0x80000, 0)) errs++;
            uint8_t q2[2] = { 0x10, 0x00 }, out2[2] = {};
            spi_tx(c, 0x03, q2, 2, out2);
            if (out2[1] != buf512_small[0x10] || c.getSaveSize() != 0x200) errs++;
            delete[] buf512_small;
        }

        /* 13. Write-before-read under KIND_UNDECIDED:
         *     13a: 128 KB EEPROM native file (contentEnd <= 64 KB) + short 0x02 write -> stays 128 KB (NOT shrunk!)
         *     13b: 128 KB EEPROM padded to 512 KB + 256-byte 0x02 write (n = 259) -> shrinks to 128 KB EEPROM
         *     13c: 0.5 KB EEPROM padded to 512 KB + 16-byte 0x02 write (n = 17) -> shrinks to 0.5 KB EEPROM
         *     13d: 0.5 KB EEPROM padded to 512 KB + upper-half 0x0A write (n = 17) -> shrinks to 0.5 KB EEPROM */
        {
            std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
            CartridgeNds &c = core->cartridgeNds;
            if (!cartLoadUnlisted(c, buf512, 0x20000, 0)) errs++;
            uint8_t w4[3 + 4] = { 0x01, 0x20, 0x00, 0xAA, 0xBB, 0xCC, 0xDD };
            spi_tx(c, 0x02, w4, sizeof w4, nullptr);
            if (c.getSaveSize() != 0x20000 || c.getSave()[0x12000] != 0xAA || c.getSave()[0x12003] != 0xDD) errs++;
        }
        {
            std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
            CartridgeNds &c = core->cartridgeNds;
            if (!cartLoadUnlisted(c, buf512, 0x80000, 0)) errs++;
            uint8_t w256[3 + 256];
            w256[0] = 0x01; w256[1] = 0x00; w256[2] = 0x00;
            for (int i = 0; i < 256; i++) w256[3 + i] = (uint8_t)(i + 5);
            spi_tx(c, 0x02, w256, sizeof w256, nullptr);
            if (c.getSaveSize() != 0x20000 || c.getSave()[0x10000] != 5 || c.getSave()[0x100FF] != (uint8_t)(255 + 5)) errs++;
        }
        {
            uint8_t *buf512_small = new uint8_t[0x80000];
            memset(buf512_small, 0xFF, 0x80000);
            for (int i = 0; i < 200; i++) buf512_small[i] = (uint8_t)(i + 1);
            std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
            CartridgeNds &c = core->cartridgeNds;
            if (!cartLoadUnlisted(c, buf512_small, 0x80000, 0)) errs++;
            uint8_t w16[1 + 16];
            w16[0] = 0x20;
            for (int i = 0; i < 16; i++) w16[1 + i] = (uint8_t)(0x80 + i);
            spi_tx(c, 0x02, w16, sizeof w16, nullptr);
            if (c.getSaveSize() != 0x200 || c.getSave()[0x20] != 0x80 || c.getSave()[0x2F] != 0x8F) errs++;

            std::unique_ptr<Core> core2(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
            CartridgeNds &c2 = core2->cartridgeNds;
            if (!cartLoadUnlisted(c2, buf512_small, 0x80000, 0)) errs++;
            uint8_t wu[1 + 16];
            wu[0] = 0x10;
            for (int i = 0; i < 16; i++) wu[1 + i] = (uint8_t)(0x50 + i);
            spi_tx(c2, 0x0A, wu, sizeof wu, nullptr);
            if (c2.getSaveSize() != 0x200 || c2.getSave()[0x110] != 0x50 || c2.getSave()[0x11F] != 0x5F) errs++;
            delete[] buf512_small;
        }

        /* 14. Cut-short 128 KB unlisted FLASH (non-undecided 0x20000): 0x0A write grows to 256 KB FLASH */
        {
            uint8_t *cut128 = new uint8_t[0x20000];
            for (int i = 0; i < 0x20000; i++) cut128[i] = (uint8_t)((i * 7 + 1) & 0xFF);
            cut128[0x1FFFF] = 0x5A;
            std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
            CartridgeNds &c = core->cartridgeNds;
            if (!cartLoadUnlisted(c, cut128, 0x20000, 0) || c.getSaveSize() != 0x20000) errs++;
            uint8_t wf[3 + 4] = { 0x02, 0x01, 0x00, 0xDE, 0xAD, 0xBE, 0xEF };
            spi_tx(c, 0x0A, wf, sizeof wf, nullptr);
            if (c.getSaveSize() != 0x40000 || !c.isSaveDirty() ||
                c.getSave()[0x1FFFF] != 0x5A || c.getSave()[0x20100] != 0xDE || c.getSave()[0x20103] != 0xEF) errs++;
            delete[] cut128;
        }
        delete[] buf512;
    }

    noods_set_save_db(NULL);
    Settings::saveDb = 0;
    return errs;
}
