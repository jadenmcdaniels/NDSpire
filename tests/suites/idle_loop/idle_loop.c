/* idle_loop: the analyzer's idle-loop flag on loops that wait (VCOUNT, IPC) and on loops that do something: a store, MRS or MSR,
 * SWI, a branch before the back edge, a register that one turn hands to the next (analyze.h an_is_idle_loop).
 * Encodings from arm-none-eabi-as -march=armv5te. */
#include <string.h>
#include "check.h"
#include "analyze.h"

#define BASE 0x02000000u
static uint8_t mem[0x1000];
static uint32_t fetch(void *ctx, uint32_t a, int size)
{
    (void) ctx;
    uint32_t o = a - BASE, v = 0;
    for (int i = 0; i < size; i++) v |= (uint32_t) mem[(o + i) & 0xFFF] << (8 * i);
    return v;
}
static an_rec_t buf[AN_MAX_INSNS];
static int idle_arm(const uint32_t *w, int n)
{
    an_block_t b;
    memset(mem, 0, sizeof mem);
    for (int i = 0; i < n; i++) for (int k = 0; k < 4; k++) mem[0x100 + 4 * i + k] = (uint8_t) (w[i] >> (8 * k));
    an_analyze(&b, buf, BASE + 0x100, 0, 1, fetch, 0);
    return b.idle;
}
static int idle_thumb(const uint16_t *h, int n)
{
    an_block_t b;
    memset(mem, 0, sizeof mem);
    for (int i = 0; i < n; i++) { mem[0x100 + 2 * i] = (uint8_t) h[i]; mem[0x101 + 2 * i] = (uint8_t) (h[i] >> 8); }
    an_analyze(&b, buf, BASE + 0x100, 1, 1, fetch, 0);
    return b.idle;
}

void suite_run(void)
{
    /* idle */
    { uint32_t w[] = { 0xe1d100b6, 0xe1500002, 0x1afffffc }; CHECK(idle_arm(w, 3)); }               /* VCOUNT poll */
    { uint32_t w[] = { 0xe5910000, 0xe3100c01, 0x0afffffc }; CHECK(idle_arm(w, 3)); }               /* IPC poll */
    { uint32_t w[] = { 0xe3a00005, 0xe7921000, 0xe3510000, 0x0afffffb }; CHECK(idle_arm(w, 4)); }   /* r0 set before use */
    { uint32_t w[] = { 0xe8900006, 0xe1510002, 0x1afffffc }; CHECK(idle_arm(w, 3)); }               /* LDM poll */
    { uint32_t w[] = { 0xe5910000, 0x03a00001, 0xe3500002, 0x1afffffb }; CHECK(idle_arm(w, 4)); }   /* r0 killed uncond before cond write */
    { uint32_t w[] = { 0xe5910000, 0x03a02001, 0xe3500000, 0x0afffffb }; CHECK(idle_arm(w, 4)); }   /* cond write to unread r2 */
    { uint16_t h[] = { 0x8808, 0x4290, 0xd1fc }; CHECK(idle_thumb(h, 3)); }                          /* Thumb VCOUNT */
    /* not idle */
    { uint32_t w[] = { 0xe5810000, 0xeafffffd }; CHECK(!idle_arm(w, 2)); }                           /* store */
    { uint32_t w[] = { 0xe2500001, 0x1afffffd }; CHECK(!idle_arm(w, 2)); }                           /* counter */
    { uint32_t w[] = { 0x03a01000, 0xe2811001, 0xe351000a, 0x1afffffb }; CHECK(!idle_arm(w, 4)); }   /* cond write then count r1 */
    { uint32_t w[] = { 0x03a01000, 0xe351000a, 0x1afffffc }; CHECK(!idle_arm(w, 3)); }               /* cond write then read r1 */
    { uint32_t w[] = { 0xe10f0000, 0xe3100080, 0x1afffffc }; CHECK(!idle_arm(w, 3)); }               /* MRS */
    { uint32_t w[] = { 0xe5910000, 0xe3500000, 0x1a000000, 0xeafffffb, 0xe1a00000 }; CHECK(!idle_arm(w, 5)); } /* inner branch */
    { uint32_t w[] = { 0xe5921000, 0xe1a02001, 0xe3510000, 0x0afffffb }; CHECK(!idle_arm(w, 4)); }   /* r2 read, then written */
    { uint32_t w[] = { 0xef060000, 0xeafffffd }; CHECK(!idle_arm(w, 2)); }                           /* SWI */
    { uint32_t w[] = { 0xe8800006, 0xeafffffd }; CHECK(!idle_arm(w, 2)); }                           /* STM */
    { uint16_t h[] = { 0x3001, 0x4288, 0xd1fc }; CHECK(!idle_thumb(h, 3)); }                         /* Thumb counter */
    /* the rule itself on records */
    {
        an_rec_t r[3];
        an_decode_arm(&r[0], 0xe5910000, BASE, 1);     /* ldr r0,[r1] */
        an_decode_arm(&r[1], 0xe3500000, BASE + 4, 1); /* cmp r0,#0 */
        an_decode_arm(&r[2], 0x0afffffc, BASE + 8, 1); /* beq */
        CHECK(an_is_idle_loop(r, 3));
        an_decode_arm(&r[1], 0xe2811004, BASE + 4, 1); /* add r1,r1,#4: base advances: not idle */
        CHECK(!an_is_idle_loop(r, 3));
        an_decode_arm(&r[1], 0xe321f01f, BASE + 4, 1); /* msr: not idle */
        CHECK(!an_is_idle_loop(r, 3));
    }
}
