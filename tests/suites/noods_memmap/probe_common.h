/* The access script shared by the reference probe (original NooDS, C++) and the noods_memmap suite (our core): the same
 * LCG, the same scenarios, so the printed hashes are comparable. Header-only, plain C subset. */
#ifndef PROBE_COMMON_H
#define PROBE_COMMON_H
#include <stdint.h>

#define PROBE_OPS 100000
#define PROBE_SCENARIOS 7

static inline uint32_t probe_next(uint32_t *x) { *x = *x * 1664525u + 1013904223u; return *x >> 3 | *x << 29; }

typedef struct { uint32_t addr, value; int size, write; } probe_op_t;

/* dtcm: the DTCM base of the scenario (random addresses are also placed near it) */
static inline probe_op_t probe_gen(uint32_t *x, uint32_t dtcm)
{
    static const uint32_t regions[8] = { 2, 3, 5, 6, 7, 8, 0, 1 };
    probe_op_t o;
    uint32_t k = probe_next(x) & 7, r = probe_next(x);
    switch (k) {
    case 0: case 1: case 2: case 3: o.addr = regions[r & 7] << 24 | (probe_next(x) & 0x00FFFFFF); break;
    case 4: o.addr = 0xFFFF0000u | (probe_next(x) & 0xFFFF); break;
    case 5: o.addr = 0xFFFE0000u + (probe_next(x) & 0x3FFFF); break;
    case 6: o.addr = dtcm + (probe_next(x) & 0xFFFF) - 0x2000; break;
    default: o.addr = probe_next(x); break;
    }
    if ((o.addr >> 24) == 4) o.addr ^= 0x06000000u; /* no I/O: reads and writes there have side effects of their own */
    o.size = 1 << (probe_next(x) % 3);
    o.write = probe_next(x) % 5 == 0;
    o.value = probe_next(x);
    return o;
}

static inline uint32_t probe_fnv(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }
#endif
