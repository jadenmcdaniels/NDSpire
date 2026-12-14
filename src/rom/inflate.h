/* Raw DEFLATE (RFC 1951) decoder for .ndz pages: no zlib dependency, ~6 KB of stack, no heap. */
#ifndef ROM_INFLATE_H
#define ROM_INFLATE_H
#include <stdint.h>
/* Inflates src[0..srclen) into dst; the stream must produce exactly dstlen bytes. 0 on success, -1 on a
 * damaged stream, a short or long output or a read past the end of src. */
int rom_inflate(const uint8_t *src, uint32_t srclen, uint8_t *dst, uint32_t dstlen);
#endif
