/* platform_abi: the facts every other suite and the core rely on, on the host and on arm
 * (qemu-arm -cpu arm926): type sizes, little endian, uint32_t identity, the ARM9 rotated
 * word load as one LDR, and that qemu rejects a Thumb-2 instruction. */
#include <stddef.h>
#include <stdint.h>
#include <stdalign.h>
#include <string.h>
#include <stdlib.h>
#include "check.h"
#include "nds_types.h"

#if defined(__arm__)
#define IS_ARM 1
#else
#define IS_ARM 0
#endif

void probe_thumb2(void);
void probe_thumb1(void);

int suite_probe(int argc, char **argv)
{
    if (!IS_ARM || argc < 2) return -1;
    if (!strcmp(argv[1], "thumb2")) {
        probe_thumb2();
        return 0;           /* reached only if the CPU executed the Thumb-2 halfword */
    }
    if (!strcmp(argv[1], "thumb1")) {
        probe_thumb1();
        return 0;
    }
    return -1;
}

__attribute__((noinline)) uint32_t abi_ld32(const uint32_t *p) { return nds_ld32_rot(p); }

struct s1 { uint8_t a; uint32_t b; };
struct s2 { uint8_t a; uint16_t b; uint8_t c; };
struct s3 { uint8_t a; uint64_t b; };

void suite_run(void)
{
    /* fixed-width sizes and alignment */
    CHECK_EQ_U32(sizeof(int8_t), 1);
    CHECK_EQ_U32(sizeof(int16_t), 2);
    CHECK_EQ_U32(sizeof(int32_t), 4);
    CHECK_EQ_U32(sizeof(uint64_t), 8);
    CHECK_EQ_U32(sizeof(int), 4);
    CHECK_EQ_U32(sizeof(short), 2);
    CHECK_EQ_U32(sizeof(long long), 8);
    CHECK_EQ_U32(sizeof(void *), IS_ARM ? 4 : 8);
    CHECK_EQ_U32(sizeof(size_t), sizeof(void *));
    CHECK_EQ_U32(alignof(uint16_t), 2);
    CHECK_EQ_U32(alignof(uint32_t), 4);
    CHECK_EQ_U32(alignof(uint64_t), 8);   /* EABI and x86-64 both align 64-bit to 8 */
    CHECK_EQ_U32(sizeof(struct s1), 8);
    CHECK_EQ_U32(offsetof(struct s2, b), 2);
    CHECK_EQ_U32(sizeof(struct s2), 6);
    CHECK_EQ_U32(offsetof(struct s3, b), 8);

    /* signedness of plain char differs between ARM (unsigned) and x86 (signed): the core never relies on it */
    CHECK_EQ_U32((char) 0xFF == (char) -1, 1);

    /* little endian */
    uint32_t w = 0x04030201;
    uint8_t bytes[4];
    memcpy(bytes, &w, 4);
    CHECK_EQ_U32(bytes[0], 1);
    CHECK_EQ_U32(bytes[3], 4);
    uint16_t h = 0xBEEF;
    CHECK_EQ_U32(((uint8_t *) &h)[0], 0xEF);

    /* uint32_t / int32_t are unsigned int / int on every build (NooDS's std::min/max need it; the arm
     * toolchain's newlib says long without -D__INT32_TYPE__=int, mk/arm-qemu.mk) */
    CHECK_EQ_U32(_Generic((uint32_t) 0, unsigned int: 1, default: 0), 1);
    CHECK_EQ_U32(_Generic((int32_t) 0, int: 1, default: 0), 1);
    CHECK_EQ_U32(_Generic((uint16_t) 0, unsigned short: 1, default: 0), 1);
    CHECK_EQ_U32(_Generic((uint64_t) 0, unsigned long long: 1, unsigned long: 1, default: 0), 1);
    CHECK_EQ_U32((uint32_t) -1 > 0, 1);
    CHECK_EQ_U32((uint32_t) 0x80000000 >> 31, 1);
    CHECK_EQ_U32((int32_t) 0x80000000 >> 31, 0xFFFFFFFFu);   /* arithmetic shift of a negative int */

    /* the word load helper: aligned word as is; misaligned rotated right by 8 * (addr & 3) on the host */
    static uint32_t buf[2] __attribute__((aligned(8))) = { 0x44332211, 0x88776655 };
    const uint8_t *b = (const uint8_t *) buf;
    CHECK_EQ_U32(nds_ld32_rot(b + 0), 0x44332211);
#if !IS_ARM
    CHECK_EQ_U32(nds_ld32_rot(b + 1), 0x11443322);
    CHECK_EQ_U32(nds_ld32_rot(b + 2), 0x22114433);
    CHECK_EQ_U32(nds_ld32_rot(b + 3), 0x33221144);
    CHECK_EQ_U32(nds_ld32_rot(b + 5), 0x55887766);
#else
    /* qemu-user's arm926 does a plain unaligned load, no rotation (the calculator rotates): pinned so a
     * qemu change that alters it is noticed */
    CHECK_EQ_U32(nds_ld32_rot(b + 1), 0x55443322);
#endif

#if IS_ARM
    /* the helper is one LDR then a return: read the function's machine code */
    const uint32_t *code = (const uint32_t *) (void *) abi_ld32;
    CHECK_EQ_U32(code[0], 0xE5900000u);   /* ldr r0, [r0] */
    CHECK_EQ_U32(code[1], 0xE12FFF1Eu);                 /* bx lr */
#else
    CHECK_EQ_U32(abi_ld32(&buf[0]), 0x44332211);
#endif
}
