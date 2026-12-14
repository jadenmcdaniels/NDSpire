/* analyze_records: the analyzer on 30 hand-assembled blocks (encodings from arm-none-eabi-as -march=armv5te).
 * Checks block ends, record counts, kinds, DraStic cycles (analyze.c:165, 356, 387, 686-699, 824-827), register and
 * flag liveness, Thumb BL pair fusion and the loop-head cut (SDS analyze.c:1004-1057). */
#include <string.h>
#include "check.h"
#include "analyze.h"

#define BASE 0x02000000u
static uint8_t mem[0x4000];
struct fetch_trace {
    uint32_t addr[AN_MAX_INSNS];
    int size[AN_MAX_INSNS];
    int count;
};

static uint32_t fetch(void *ctx, uint32_t a, int size)
{
    struct fetch_trace *trace = ctx;
    if (trace->count < AN_MAX_INSNS) {
        trace->addr[trace->count] = a;
        trace->size[trace->count] = size;
    }
    trace->count++;
    uint32_t o = a - BASE, v = 0;
    if (o > sizeof mem - 4) return 0;
    for (int i = 0; i < size; i++) v |= (uint32_t) mem[o + i] << (8 * i);
    return v;
}
static uint32_t put32(uint32_t at, const uint32_t *w, int n)
{
    for (int i = 0; i < n; i++)
        for (int b = 0; b < 4; b++) mem[at - BASE + 4 * i + b] = (uint8_t) (w[i] >> (8 * b));
    return at;
}
static uint32_t put16(uint32_t at, const uint16_t *h, int n)
{
    for (int i = 0; i < n; i++) { mem[at - BASE + 2 * i] = (uint8_t) h[i]; mem[at - BASE + 2 * i + 1] = (uint8_t) (h[i] >> 8); }
    return at;
}
static an_rec_t buf[AN_MAX_INSNS];
static an_block_t blk;
static int ana(uint32_t pc, int thumb, int arm9)
{
    struct fetch_trace full_trace = {0}, scan_trace = {0};
    an_rec_t scan[AN_MAX_INSNS];
    an_block_t block = { .idle = 0xaa, .cycles = 0xaaaa };
    memset(buf, 0xaa, sizeof buf);
    memset(scan, 0xaa, sizeof scan);
    int n = an_analyze(&blk, buf, pc, thumb, arm9, fetch, &full_trace);
    CHECK_EQ_U32(an_scan_block(&block, scan, pc, thumb, arm9, fetch, &scan_trace), n);
    CHECK_EQ_U32(block.pc, blk.pc);
    CHECK_EQ_U32(block.next_pc, blk.next_pc);
    CHECK_EQ_U32(block.count, blk.count);
    CHECK_EQ_U32(block.end, blk.end);
    CHECK_EQ_U32(block.thumb, blk.thumb);
    CHECK_EQ_U32(block.arm9, blk.arm9);
    CHECK(block.rec == scan);
    CHECK_EQ_U32(block.idle, 0xaa);
    CHECK_EQ_U32(block.cycles, 0xaaaa);
    CHECK_EQ_U32(scan_trace.count, full_trace.count);
    CHECK(!memcmp(scan_trace.addr, full_trace.addr, sizeof scan_trace.addr));
    CHECK(!memcmp(scan_trace.size, full_trace.size, sizeof scan_trace.size));
    for (int i = 0; i < AN_MAX_INSNS; i++) {
        an_rec_t full;
        memcpy(&full, &buf[i], sizeof full);
        full.cycles = full.nzcv_live = 0xaa;
        full.live = 0xaaaa;
        CHECK(!memcmp(&full, &scan[i], sizeof full));
    }
    return n;
}
#define R(i) (1u << (i))

void suite_run(void)
{
    int n;
    memset(mem, 0, sizeof mem);
    /* 1: mov r0,#1; add r1,r0,r2; bx lr */
    { uint32_t w[] = { 0xe3a00001, 0xe0801002, 0xe12fff1e }; uint32_t a = put32(BASE + 0x100, w, 3);
      n = ana(a, 0, 1);
      CHECK_EQ_U32(n, 3); CHECK_EQ_U32(blk.end, AN_END_BRANCH); CHECK_EQ_U32(blk.next_pc, a + 12);
      CHECK_EQ_U32(buf[0].kind, AK_ALU); CHECK_EQ_U32(buf[0].writes, R(0)); CHECK_EQ_U32(buf[0].reads, 0);
      CHECK_EQ_U32(buf[1].reads, R(0) | R(2)); CHECK_EQ_U32(buf[1].writes, R(1));
      CHECK_EQ_U32(buf[2].kind, AK_BX); CHECK(buf[2].flags & AF_INDIRECT); CHECK_EQ_U32(buf[2].reads, R(14));
      CHECK_EQ_U32(buf[0].pc_value, a + 8); CHECK_EQ_U32(blk.cycles, 3); }
    /* 2: a conditional branch does not end the block; b ends it */
    { uint32_t w[] = { 0xe3500000, 0x0a000001, 0xe3a01002, 0xeafffffb }; uint32_t a = put32(BASE + 0x200, w, 4);
      n = ana(a, 0, 1);
      CHECK_EQ_U32(n, 4); CHECK_EQ_U32(blk.end, AN_END_BRANCH);
      CHECK(buf[1].flags & AF_COND); CHECK_EQ_U32(buf[1].target, a + 0x10); CHECK_EQ_U32(buf[1].nzcv_read, AN_Z);
      CHECK_EQ_U32(buf[3].target, a); CHECK_EQ_U32(buf[0].nzcv_write, AN_N | AN_Z | AN_C | AN_V); }
    /* 3: loop-head cut: mov r0,#0; L: add; cmp; bne L; bx lr -> the block stops before L */
    { uint32_t w[] = { 0xe3a00000, 0xe2800001, 0xe350000a, 0x1afffffc, 0xe12fff1e }; uint32_t a = put32(BASE + 0x300, w, 5);
      n = ana(a, 0, 1);
      CHECK_EQ_U32(n, 1); CHECK_EQ_U32(blk.end, AN_END_LOOPHEAD); CHECK_EQ_U32(blk.next_pc, a + 4);
      CHECK_EQ_U32(buf[4].cycles, 1); CHECK_EQ_U32(buf[4].live, 0xaaaa);
      n = ana(a + 4, 0, 1);              /* from the loop head: the loop is the block, not idle (r0 carried) */
      CHECK_EQ_U32(n, 4); CHECK_EQ_U32(blk.end, AN_END_BRANCH); CHECK_EQ_U32(blk.idle, 0); }
    /* 4: L: ldr r0,[r1]; cmp r0,#0; beq L; bx lr: branch to the entry is no cut; idle */
    { uint32_t w[] = { 0xe5910000, 0xe3500000, 0x0afffffc, 0xe12fff1e }; uint32_t a = put32(BASE + 0x400, w, 4);
      n = ana(a, 0, 1);
      CHECK_EQ_U32(n, 4); CHECK_EQ_U32(blk.end, AN_END_BRANCH); CHECK_EQ_U32(blk.idle, 1);
      CHECK_EQ_U32(buf[0].kind, AK_LDR); CHECK(buf[0].flags & AF_MEM_R);
      CHECK_EQ_U32(buf[1].cycles, 2);    /* cmp reads r0 right after the load: interlock */ }
    /* 5: L: str r0,[r1]; b L: not idle */
    { uint32_t w[] = { 0xe5810000, 0xeafffffd }; uint32_t a = put32(BASE + 0x500, w, 2);
      n = ana(a, 0, 1); CHECK_EQ_U32(n, 2); CHECK_EQ_U32(blk.idle, 0); CHECK(buf[0].flags & AF_MEM_W); }
    /* 6: four zero words end the block (data) */
    { uint32_t w[] = { 0xe3a00001, 0, 0, 0, 0, 0xe12fff1e }; uint32_t a = put32(BASE + 0x600, w, 6);
      n = ana(a, 0, 1); CHECK_EQ_U32(n, 5); CHECK_EQ_U32(blk.end, AN_END_ZEROS); }
    /* 7: page boundary: 2 instructions before 0x02001000 */
    { uint32_t w[] = { 0xe3a00001, 0xe3a00002, 0xe3a00003 }; uint32_t a = put32(BASE + 0xFF8, w, 3);
      n = ana(a, 0, 1); CHECK_EQ_U32(n, 2); CHECK_EQ_U32(blk.end, AN_END_PAGE); CHECK_EQ_U32(blk.next_pc, BASE + 0x1000); }
    /* 8: 64-instruction cap */
    { uint32_t w[70]; for (int i = 0; i < 70; i++) w[i] = 0xe3a00001; uint32_t a = put32(BASE + 0x1100, w, 70);
      n = ana(a, 0, 1); CHECK_EQ_U32(n, 64); CHECK_EQ_U32(blk.end, AN_END_CAP); CHECK_EQ_U32(buf[62].live & R(0), 0); }
    /* 9-11: SWI, MSR, MCR end the block */
    { uint32_t w[] = { 0xe3a00000, 0xef050000, 0xe3a00001 }; uint32_t a = put32(BASE + 0x1300, w, 3);
      n = ana(a, 0, 1); CHECK_EQ_U32(n, 2); CHECK_EQ_U32(blk.end, AN_END_SYSTEM); CHECK_EQ_U32(buf[1].kind, AK_SWI); }
    { uint32_t w[] = { 0xe321f01f, 0xe3a00001 }; uint32_t a = put32(BASE + 0x1400, w, 2);
      n = ana(a, 0, 1); CHECK_EQ_U32(n, 1); CHECK_EQ_U32(buf[0].kind, AK_MSR); CHECK_EQ_U32(blk.end, AN_END_SYSTEM); }
    { uint32_t w[] = { 0xee070f90, 0xe3a00001 }; uint32_t a = put32(BASE + 0x1500, w, 2);
      n = ana(a, 0, 1); CHECK_EQ_U32(n, 1); CHECK_EQ_U32(buf[0].kind, AK_MCR); CHECK_EQ_U32(buf[0].reads, R(0));
      n = ana(a, 0, 0); CHECK_EQ_U32(buf[0].kind, AK_COP);   /* ARM7: no CP15 */ }
    /* 12: pop {r4-r6,pc}: branch, cycles 4 regs + 1 */
    { uint32_t w[] = { 0xe8bd8070 }; uint32_t a = put32(BASE + 0x1600, w, 1);
      n = ana(a, 0, 1); CHECK_EQ_U32(n, 1); CHECK_EQ_U32(buf[0].kind, AK_LDM); CHECK_EQ_U32(buf[0].cycles, 5);
      CHECK_EQ_U32(buf[0].writes, R(4) | R(5) | R(6) | R(15) | R(13)); CHECK(buf[0].flags & AF_INDIRECT); }
    /* 13: ldr pc,[r0,#4]: 3 cycles, ends */
    { uint32_t w[] = { 0xe590f004, 0xe3a00001 }; uint32_t a = put32(BASE + 0x1700, w, 2);
      n = ana(a, 0, 1); CHECK_EQ_U32(n, 1); CHECK_EQ_U32(buf[0].cycles, 3); CHECK_EQ_U32(blk.end, AN_END_BRANCH); }
    /* 14: load-use interlock */
    { uint32_t w[] = { 0xe5910000, 0xe2802001, 0xe12fff1e }; uint32_t a = put32(BASE + 0x1800, w, 3);
      n = ana(a, 0, 1); CHECK_EQ_U32(buf[0].cycles, 1); CHECK_EQ_U32(buf[1].cycles, 2); CHECK_EQ_U32(buf[2].cycles, 1); }
    /* 15: mul 2, umull 3 */
    { uint32_t w[] = { 0xe0000291, 0xe0810392, 0xe12fff1e }; uint32_t a = put32(BASE + 0x1900, w, 3);
      n = ana(a, 0, 1); CHECK_EQ_U32(buf[0].kind, AK_MUL); CHECK_EQ_U32(buf[0].cycles, 2); CHECK_EQ_U32(buf[0].writes, R(0));
      CHECK_EQ_U32(buf[1].kind, AK_MULL); CHECK_EQ_U32(buf[1].cycles, 3); CHECK_EQ_U32(buf[1].writes, R(0) | R(1));
      CHECK_EQ_U32(buf[1].reads, R(2) | R(3)); }
    /* 16: register-shifted ALU 2, stm 1 reg 2, stmdb 4 regs 4 */
    { uint32_t w[] = { 0xe0810312, 0xe8800002, 0xe92d000f, 0xe12fff1e }; uint32_t a = put32(BASE + 0x1A00, w, 4);
      n = ana(a, 0, 1); CHECK_EQ_U32(buf[0].cycles, 2); CHECK_EQ_U32(buf[0].reads, R(1) | R(2) | R(3));
      CHECK_EQ_U32(buf[1].cycles, 2); CHECK_EQ_U32(buf[2].cycles, 4); CHECK_EQ_U32(buf[2].writes, R(13));
      CHECK_EQ_U32(buf[2].reads, R(13) | 0xF); }
    /* 17: liveness: mov r0,#1; mov r0,#2; bx lr -> r0 dead after the first, lr live */
    { uint32_t w[] = { 0xe3a00001, 0xe3a00002, 0xe12fff1e }; uint32_t a = put32(BASE + 0x1B00, w, 3);
      n = ana(a, 0, 1); CHECK_EQ_U32(buf[0].live & R(0), 0); CHECK(buf[0].live & R(14)); CHECK(buf[1].live & R(0)); }
    /* 18: flag liveness: cmp r0,#0; movs r2,r1; bx lr -> NZ dead after cmp, C and V live */
    { uint32_t w[] = { 0xe3500000, 0xe1b02001, 0xe12fff1e }; uint32_t a = put32(BASE + 0x1C00, w, 3);
      n = ana(a, 0, 1); CHECK_EQ_U32(buf[0].nzcv_live & 0xF, AN_C | AN_V); CHECK_EQ_U32(buf[1].nzcv_write, AN_N | AN_Z); }
    /* 19: ARM9 clz vs ARM7 undefined */
    { uint32_t w[] = { 0xe16f0f11, 0xe12fff1e }; uint32_t a = put32(BASE + 0x1D00, w, 2);
      n = ana(a, 0, 1); CHECK_EQ_U32(buf[0].kind, AK_CLZ); CHECK_EQ_U32(n, 2);
      n = ana(a, 0, 0); CHECK_EQ_U32(buf[0].kind, AK_UNDEF); CHECK_EQ_U32(n, 1); CHECK_EQ_U32(blk.end, AN_END_SYSTEM); }
    /* 20: Thumb movs; adds; bx lr */
    { uint16_t h[] = { 0x2001, 0x1c81, 0x4770 }; uint32_t a = put16(BASE + 0x2000, h, 3);
      n = ana(a, 1, 1); CHECK_EQ_U32(n, 3); CHECK_EQ_U32(blk.end, AN_END_BRANCH); CHECK_EQ_U32(blk.next_pc, a + 6);
      CHECK(buf[0].flags & AF_THUMB); CHECK_EQ_U32(buf[0].pc_value, a + 4); CHECK_EQ_U32(buf[1].reads, R(0));
      CHECK_EQ_U32(buf[2].kind, AK_BX); }
    /* 21: Thumb BL pair fused: bl +0x22a from 0x2100 */
    { uint16_t h[] = { 0xf000, 0xf915, 0x46c0 }; uint32_t a = put16(BASE + 0x2100, h, 3);
      n = ana(a, 1, 1); CHECK_EQ_U32(n, 2); CHECK_EQ_U32(buf[0].kind, AK_BL_PREFIX); CHECK(buf[0].flags & AF_FUSED_HEAD);
      CHECK_EQ_U32(buf[1].kind, AK_BL); CHECK(buf[1].flags & AF_FUSED); CHECK_EQ_U32(buf[1].target, (a + 4 + 0x22a) | 1);
      CHECK_EQ_U32(blk.end, AN_END_BRANCH); }
    /* 22: Thumb BLX pair (ARM9): target word aligned, ARM state */
    { uint16_t h[] = { 0xf000, 0xe810 }; uint32_t a = put16(BASE + 0x2202, h, 2);
      n = ana(a, 1, 1); CHECK_EQ_U32(buf[1].kind, AK_BLX_IMM); CHECK_EQ_U32(buf[1].target, (a + 4 + 0x20) & ~3u);
      n = ana(a, 1, 0); CHECK_EQ_U32(buf[1].kind, AK_UNDEF);   /* ARMv4T */ }
    /* 23: lone BL suffix: an indirect call through LR */
    { uint16_t h[] = { 0xf915 }; uint32_t a = put16(BASE + 0x2300, h, 1);
      n = ana(a, 1, 1); CHECK_EQ_U32(n, 1); CHECK_EQ_U32(buf[0].kind, AK_BL_SUFFIX); CHECK(buf[0].flags & AF_INDIRECT);
      CHECK_EQ_U32(buf[0].reads, R(14)); }
    /* 24: Thumb cmp; beq (continues); b (ends); targets in halfword units */
    { uint16_t h[] = { 0x2801, 0xd000, 0xe7fc }; uint32_t a = put16(BASE + 0x2400, h, 3);
      n = ana(a, 1, 1); CHECK_EQ_U32(n, 3); CHECK_EQ_U32(buf[1].target, (a + 6) | 1); CHECK_EQ_U32(buf[2].target, a | 1);
      CHECK(buf[1].flags & AF_COND); }
    /* 25: Thumb loop-head cut */
    { uint16_t h[] = { 0x2000, 0x3001, 0x2809, 0xd1fc, 0x4770 }; uint32_t a = put16(BASE + 0x2500, h, 5);
      n = ana(a, 1, 1); CHECK_EQ_U32(n, 1); CHECK_EQ_U32(blk.end, AN_END_LOOPHEAD); CHECK_EQ_U32(blk.next_pc, a + 2); }
    /* 26: Thumb PC-relative forms read Align(PC,4) */
    { uint16_t h[] = { 0x46c0, 0x4802, 0xa101, 0x4770 }; uint32_t a = put16(BASE + 0x2600, h, 4);
      n = ana(a, 1, 1); CHECK_EQ_U32(buf[1].pc_value, (a + 2 + 4) & ~3u); CHECK_EQ_U32(buf[2].pc_value, (a + 4 + 4) & ~3u);
      CHECK_EQ_U32(buf[0].pc_value, a + 4); }
    /* 27: Thumb SWI and undefined end the block */
    { uint16_t h[] = { 0x2000, 0xdf05, 0x2001 }; uint32_t a = put16(BASE + 0x2700, h, 3);
      n = ana(a, 1, 1); CHECK_EQ_U32(n, 2); CHECK_EQ_U32(buf[1].kind, AK_SWI); CHECK_EQ_U32(blk.end, AN_END_SYSTEM); }
    { uint16_t h[] = { 0xde00, 0x2001 }; uint32_t a = put16(BASE + 0x2800, h, 2);
      n = ana(a, 1, 1); CHECK_EQ_U32(n, 1); CHECK_EQ_U32(buf[0].kind, AK_UNDEF); }
    /* 28: Thumb idle loop (ldrh; cmp; bne) and a counting loop */
    { uint16_t h[] = { 0x8808, 0x4290, 0xd1fc }; uint32_t a = put16(BASE + 0x2900, h, 3);
      n = ana(a, 1, 1); CHECK_EQ_U32(blk.idle, 1); }
    { uint16_t h[] = { 0x3001, 0x4288, 0xd1fc }; uint32_t a = put16(BASE + 0x2A00, h, 3);
      n = ana(a, 1, 1); CHECK_EQ_U32(blk.idle, 0); }
    /* 29: LDM ^ without PC uses user registers; with PC restores CPSR */
    { uint32_t w[] = { 0xe8d00006, 0xe8fd8000 }; uint32_t a = put32(BASE + 0x2B00, w, 2);
      n = ana(a, 0, 1); CHECK(buf[0].flags & AF_USER_REGS); CHECK(buf[1].flags & AF_SETS_PC_MODE); CHECK_EQ_U32(n, 2); }
    /* 30: subs pc,lr,#4 (IRQ return) restores CPSR, ends the block */
    { uint32_t w[] = { 0xe25ef004, 0xe3a00001 }; uint32_t a = put32(BASE + 0x2C00, w, 2);
      n = ana(a, 0, 1); CHECK_EQ_U32(n, 1); CHECK(buf[0].flags & AF_SETS_PC_MODE); CHECK_EQ_U32(buf[0].reads, R(14)); }
    /* A prefix at the end of a page cannot fuse with the suffix on the next page. */
    { uint16_t h[] = { 0xf000, 0xf915 }; uint32_t a = put16(BASE + 0x2FFE, h, 2);
      n = ana(a, 1, 1); CHECK_EQ_U32(n, 1); CHECK_EQ_U32(blk.end, AN_END_PAGE);
      CHECK_EQ_U32(buf[0].flags, AF_THUMB);
      n = ana(a + 2, 1, 1); CHECK_EQ_U32(n, 1); CHECK_EQ_U32(buf[0].kind, AK_BL_SUFFIX); }
    /* A later branch can move the cut earlier without shortening the fetch span. */
    { uint16_t h[] = { 0x2000, 0x3001, 0x2809, 0xd1fd, 0xd1fb, 0x4770 }; uint32_t a = put16(BASE + 0x3100, h, 6);
      n = ana(a, 1, 1); CHECK_EQ_U32(n, 1); CHECK_EQ_U32(blk.next_pc, a + 2);
      CHECK_EQ_U32(buf[3].target, (a + 4) | 1); CHECK_EQ_U32(buf[4].target, (a + 2) | 1);
      CHECK_EQ_U32(buf[5].kind, AK_BX); }
}
