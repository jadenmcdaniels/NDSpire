/* Written from scratch for NDSpire from the public LZ4 frame and block format descriptions and the XXH32 one: save
 * states on a USB drive, packed. About half of a state is empty pages, and a drive takes a command for each 64 KB, so a
 * packed one is saved and loaded in a third of them. A file is one LZ4 frame, which "lz4 -d" on a PC turns into the state
 * as the calculator's folder holds it, then a skippable frame with the state's size and its last 8 bytes, so that the
 * end of the file still says whether it is whole (usbfile.c tmp_whole). */
#ifndef APP_LZ4S_H
#define APP_LZ4S_H
#include <stdint.h>

#define LZ4S_BLOCK 32768u       /* of the state, packed at a time */
#define LZ4S_TAIL 24u           /* the skippable frame: 8 of its own, the size, 0, the state's last 8 bytes */

/* Takes n bytes of the packed file; 0 taken, else it ends there. */
typedef int (*lz4s_out)(void *ctx, const void *data, uint32_t n);
typedef struct lz4s_pack lz4s_pack;
lz4s_pack *lz4s_pack_new(lz4s_out out, void *ctx);           /* NULL: no memory (76 KB) */
int lz4s_pack_add(lz4s_pack *p, const void *data, uint32_t n);
int lz4s_pack_end(lz4s_pack *p);                             /* the frame closed, the tail written */
void lz4s_pack_free(lz4s_pack *p);

/* 1: a packed state by its first bytes (n >= 7 of them) */
int lz4s_is_packed(const uint8_t *head, uint32_t n);
/* The state's size from the file's last LZ4S_TAIL bytes; 0: not one of ours */
uint32_t lz4s_size(const uint8_t tail[LZ4S_TAIL]);

/* Reads n bytes at off of the packed file; 0 done. */
typedef int (*lz4s_in)(void *ctx, uint32_t off, void *dst, uint32_t n);
/* The whole file (file_size bytes) unpacked: into mem (size bytes: lz4s_size's), or piece by piece to out when mem is
 * NULL. 0: every block, the size and the checksum were right. Never writes past size bytes whatever the file holds.
 * LZ4S_NO_MEMORY: nothing was read (100 KB, 132 KB without mem). */
#define LZ4S_NO_MEMORY (-2)
int lz4s_unpack(lz4s_in in, void *in_ctx, uint32_t file_size, uint8_t *mem, uint32_t size, lz4s_out out, void *out_ctx);

uint32_t lz4s_xxh32(const void *data, uint32_t n);           /* (tests) */
#endif
