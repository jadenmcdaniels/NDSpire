/* gamedb.bin reader: 8-byte entries sorted by game code (tools/gamedb.py has the layout). */
#ifndef ROM_GAMEDB_H
#define ROM_GAMEDB_H
#include <stdint.h>

enum { GAMEDB_NONE = 0, GAMEDB_EEPROM = 1, GAMEDB_FLASH = 2, GAMEDB_FRAM = 3, GAMEDB_NAND = 4 };

typedef struct {
    uint8_t  type;     /* GAMEDB_* */
    uint32_t size;     /* save bytes, 0 for none */
    uint32_t chip_id;  /* FLASH JEDEC id, 0 when the database has none */
    uint8_t  found;    /* 0 = the code is not in the database (then the numbers are a guess) */
} gamedb_save;

/* Looks code[0..3] up in n entries of data (n * 8 bytes). An unknown code gives FLASH 512 KB, found 0. */
gamedb_save gamedb_lookup(const uint8_t *data, uint32_t n, const uint8_t code[4]);
/* Reads a whole gamedb.bin into malloc memory; returns the entry count (0 on failure); free(*out). */
uint32_t gamedb_load_file(const char *path, uint8_t **out);
#endif
