/* gamedb: data/gamedb.bin (tools/gamedb.py from SeedlessDS game_database.xml). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "gamedb.h"

static gamedb_save L(const uint8_t *d, uint32_t n, const char *code) { return gamedb_lookup(d, n, (const uint8_t *)code); }

void suite_run(void)
{
    uint8_t *d;
    uint32_t n = gamedb_load_file("data/gamedb.bin", &d), i, cnt[5] = {0}, unsorted = 0, nfound = 0;
    gamedb_save s;
    CHECK_EQ_U32(n, 6775);
    CHECK(d != NULL);
    if (!d) return;
    s = L(d, n, "AMCE");
    CHECK(s.found && s.type == GAMEDB_FLASH && s.size == 0x40000 && s.chip_id == 0x204013);
    s = L(d, n, "A2DE");
    CHECK(s.found && s.type == GAMEDB_EEPROM && s.size == 0x2000 && s.chip_id == 0);
    s = L(d, n, "CPUE");
    CHECK(s.found && s.type == GAMEDB_FLASH && s.size == 0x80000 && s.chip_id == 0x204013);
    s = L(d, n, "ZZZZ");
    CHECK(!s.found && s.type == GAMEDB_FLASH && s.size == 0x80000 && s.chip_id == 0);
    s = L(d, n, "\0\0\0\0");
    CHECK(!s.found);
    s = L(d, n, "~~~~");
    CHECK(!s.found);
    for (i = 0; i < n; i++) {
        const uint8_t *e = d + i * 8;
        if (i && memcmp(e - 8, e, 4) >= 0) unsorted++;
        s = gamedb_lookup(d, n, e);              /* every entry finds itself */
        nfound += s.found && s.type == (e[4] >> 5);
        if (s.type < 5) cnt[s.type]++;
    }
    CHECK_EQ_U32(unsorted, 0);
    CHECK_EQ_U32(nfound, n);
    CHECK_EQ_U32(cnt[GAMEDB_NONE], 50);
    CHECK_EQ_U32(cnt[GAMEDB_NAND], 130);
    CHECK_EQ_U32(cnt[GAMEDB_EEPROM], 5955);
    CHECK_EQ_U32(cnt[GAMEDB_FLASH], 640);
    CHECK_EQ_U32(cnt[GAMEDB_FRAM], 0);
    for (i = 0; i < n; i++) {                    /* a none entry has size 0, others a power of two >= 128 */
        gamedb_save t = gamedb_lookup(d, n, d + i * 8);
        if (t.type == GAMEDB_NONE ? t.size != 0 : t.size < 128) { CHECK(0); break; }
    }
    /* binary search edge cases on tiny tables */
    CHECK(!gamedb_lookup(d, 0, (const uint8_t *)"AMCE").found);
    CHECK(gamedb_lookup(d, 1, d).found);
    CHECK(gamedb_lookup(d + (n - 1) * 8, 1, d + (n - 1) * 8).found);
    uint8_t *missing = NULL;
    CHECK_EQ_U32(gamedb_load_file("data/does_not_exist.bin", &missing), 0);
    free(d);
#ifndef __arm__
    CHECK_EQ_U32(system("python3 tools/gamedb.py --check data/gamedb.bin >/dev/null"), 0); /* up to date vs the XML */
#endif
}
