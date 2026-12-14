/* .ndz reader: per-32 KB-page raw-deflate compressed Nintendo DS ROM. Format: DEVNOTES.md "ROM pipeline". */
#ifndef ROM_NDZ_H
#define ROM_NDZ_H
#include <stdint.h>

#define NDZ_PAGE      0x8000u
#define NDZ_HDR_FIXED 0x40u
#define NDZ_CART_HDR  0x200u
#define NDZ_BANNER    0x840u
#define NDZ_TABLE_OFF (NDZ_HDR_FIXED + NDZ_CART_HDR + NDZ_BANNER)

/* Byte source over the logical stream (all parts concatenated). Returns 0 when n bytes were read. */
typedef struct {
    int (*read)(void *ctx, uint32_t off, void *dst, uint32_t n);
    void *ctx;
} ndz_io;

typedef struct ndz ndz;

typedef struct {
    uint32_t rom_size;       /* trimmed ROM bytes (the cartridge header's used size, or the file size) */
    uint32_t orig_size;      /* size of the dump that was packed */
    uint32_t pages;
    uint32_t crc32;          /* of the trimmed ROM */
    uint32_t part_size;      /* 0 = one file */
    uint8_t  game_code[4];
    uint8_t  save_type;      /* gamedb.h GAMEDB_* */
    uint8_t  save_log2;      /* log2 of the save size, 0 for none */
    uint32_t chip_id;        /* 24 bits */
    const uint8_t *cart_header;  /* first 0x200 ROM bytes */
    const uint8_t *banner;       /* NDZ_BANNER bytes, zeros when the ROM has none */
} ndz_info;

/* Parses the header block and page table; NULL on a damaged file or when memory is short. Allocates
 * about 4 * pages + 0xA80 bytes (13 KB for Platinum). The io must stay valid. */
ndz *ndz_open(ndz_io io);
void ndz_close(ndz *z);
const ndz_info *ndz_get_info(const ndz *z);
/* Page i, inflated, to dst (NDZ_PAGE bytes; the last page is zero padded). 0 or -1 (dst then reads 0xFF). */
int ndz_read_page(ndz *z, uint32_t page, uint8_t *dst);
/* fe/polish1 (romsrc's read-ahead): page i's bytes in the stream, [*off, *off + *len) (len NDZ_PAGE: stored); 0 or -1.
 * ndz_read_raw: n bytes of the stream at off through the io, one call. ndz_page_from: page i from those bytes (src,
 * len as ndz_page_span gave them): 0 or -1 (dst then reads 0xFF). The same bytes ndz_read_page gives. */
int ndz_page_span(const ndz *z, uint32_t page, uint32_t *off, uint32_t *len);
int ndz_read_raw(ndz *z, uint32_t off, void *dst, uint32_t n);
int ndz_page_from(ndz *z, uint32_t page, const uint8_t *src, uint32_t len, uint8_t *dst);

/* stdio backend: opens path and, for a split file, its parts next to it: "Game.ndz.1.tns" ... for a path ending in
 * ".tns" (the calculator's names), else "path.1" ...; one part file open at a time. NULL on failure, also when a
 * part the stream needs is missing or short. */
ndz *ndz_open_file(const char *path);
/* Frees what ndz_open_file allocated, then the ndz itself. */
void ndz_close_file(ndz *z);

uint32_t rom_crc32(const void *data, uint32_t n);
#endif
