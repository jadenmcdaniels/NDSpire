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

    /* 2. 0x0A 256-byte page write -> 256 KB FLASH, growing dynamically to 512 KB */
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
    }

    /* 3. 0x02 16-byte page write (1-byte addr, 17 bytes after cmd) -> 0.5 KB EEPROM */
    {
        std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c = core->cartridgeNds;
        uint8_t w16[1 + 16];
        w16[0] = 0x10;
        for (int i = 0; i < 16; i++) w16[1 + i] = (uint8_t) (0x30 + i);
        spi_tx(c, 0x02, w16, sizeof w16, nullptr);
        if (c.getSaveSize() != 0x200 || c.getSave()[0x10] != 0x30 || c.getSave()[0x1F] != 0x3F) errs++;
    }

    /* 4. 0x02 256-byte page write (3-byte addr, 259 bytes after cmd) -> 128 KB EEPROM */
    {
        std::unique_ptr<Core> core(new Core("test.nds", "", 0, -1, -1, -1, -1, -1));
        CartridgeNds &c = core->cartridgeNds;
        uint8_t w256[3 + 256];
        w256[0] = 0x01; w256[1] = 0x00; w256[2] = 0x00;   /* addr 0x010000 */
        for (int i = 0; i < 256; i++) w256[3 + i] = (uint8_t) (i + 7);
        spi_tx(c, 0x02, w256, sizeof w256, nullptr);
        if (c.getSaveSize() != 0x20000 || c.getSave()[0x10000] != 7 || c.getSave()[0x100FF] != (uint8_t)(255 + 7)) errs++;
    }

    noods_set_save_db(NULL);
    Settings::saveDb = 0;
    return errs;
}
