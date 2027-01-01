/* Written for NDSpire (#115) from RFC 1951 (DEFLATE Compressed Data Format Specification version 1.3). */
#ifndef ROM_INFLATE_H
#define ROM_INFLATE_H
#include <stdint.h>

/* Decodes the raw DEFLATE stream at the start of src[0..srclen) into dst[0..dstlen). Returns 0 if the stream is complete and
 * valid and gives exactly dstlen bytes, otherwise -1 (dst then holds nothing of use). Bytes behind the stream are ignored.
 * src may hold anything: nothing outside the two buffers is touched. Any alignment will do, but they must not overlap. */
int rom_inflate(const uint8_t *src, uint32_t srclen, uint8_t *dst, uint32_t dstlen);

#endif
