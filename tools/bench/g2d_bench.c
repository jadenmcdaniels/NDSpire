/* g2d kernel bench: instructions per pixel of src/video's kernels and of whole lines, under the ARM926 plugin
 * (tools/bench/g2d_bench.sh; marks as bench_main.c). Each item runs one 256 x 192 frame's worth (49,152 px) on
 * synthetic VRAM: tiles with a quarter of the rows all transparent and 1 texel in 8 transparent otherwise.
 * No NooDS: the engine's page tables point at a fake 512 KB VRAM. Prints "KERNEL name checksum". */
#include <stdio.h>
#include <string.h>
#include "g2d_int.h"

void __attribute__((noinline)) bench_mark(void) { __asm__ volatile("" ::: "memory"); }

static uint8_t vram[512 * 1024] __attribute__((aligned(32)));
static uint32_t pal[512], line3d[256], out[256 + 16];
static uint8_t *map9[0x10000];
static g2d_engine eng;
static uint32_t ls = 1;
static uint32_t lcg(void) { ls = ls * 1664525u + 1013904223u; return ls >> 8; }

static int vcount(void *c, uint32_t a) { (void) c; (void) a; return 1; }
static const uint32_t *get3d(void *c, int l) { (void) c; (void) l; return line3d; }
static void vdisp(void *c, int l, uint32_t *f) { (void) c; (void) l; (void) f; }

static uint32_t fbrow[256];
static uint32_t sum(void)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < 256; i++) h = (h ^ out[i] ^ fbrow[i]) * 16777619u;
    return h;
}

static void setup(void)
{
    for (uint32_t i = 0; i < sizeof vram; i += 4) {
        uint32_t w = lcg() | (lcg() << 24);
        for (int k = 0; k < 8; k++) if (!(lcg() & 7)) w &= ~(0xFu << (4 * k));   /* 4 bpp transparent texels */
        if (!(lcg() & 3)) w = 0;
        memcpy(vram + i, &w, 4);
    }
    for (int i = 0; i < 512; i++) pal[i] = lcg() & 0x3FFFF;
    for (int i = 0; i < 256; i++) line3d[i] = (lcg() % 10 < 3) ? (1u << 26) | (((lcg() & 1) ? 63u : lcg() % 64) << 18) | (lcg() & 0x3FFFF) : 0;
    for (int i = 0; i < 128; i++) map9[(0x6000000 >> 12) + i] = vram + i * 4096;
    for (int i = 0; i < 64; i++) map9[(0x6400000 >> 12) + i] = vram + i * 4096;
    eng.map9 = map9;
    eng.vram_count = vcount;
    eng.get3d = get3d;
    eng.vram_display = vdisp;
    eng.pal = (const uint8_t *) pal;
    eng.palsh = pal;
    eng.oam = vram + 0x7F000;          /* sprites off: attr0 bit 9 set below */
    for (int i = 0; i < 128; i++) { vram[0x7F000 + i * 8] = 0; vram[0x7F000 + i * 8 + 1] = 0x02; }
}

typedef struct { const char *name; void (*run)(void); } item;

static g2d_runctx rc4, rc8, rc4f, rc8f;
static uint16_t maprow[32];
static void k_run4(void) { for (int y = 0; y < 192; y++) g2d_run4(out, maprow, 32, &rc4); }
static void k_run8(void) { for (int y = 0; y < 192; y++) g2d_run8(out, maprow, 32, &rc8); }
static void k_run4f(void) { for (int y = 0; y < 192; y++) g2d_run4f(out, maprow, 32, &rc4f); }
static void k_run8f(void) { for (int y = 0; y < 192; y++) g2d_run8f(out, maprow, 32, &rc8f); }
static void k_3d(void) { for (int y = 0; y < 192; y++) g2d_bg_3d(line3d, out); }
static void k_3dover(void) { for (int y = 0; y < 192; y++) g2d_bg_3d_over(line3d, out); }
static void k_3dcopy(void) { for (int y = 0; y < 192; y++) g2d_bg_3d_copy(line3d, out); }
static void k_fill(void) { for (int y = 0; y < 192; y++) g2d_fill(out, 0x1234, 256); }

/* whole lines through g2d_draw_line: DISPCNT and BGCNTs set, all else zero */
static void lines(uint32_t dc, uint16_t c0, uint16_t c1, uint16_t c2, uint16_t c3)
{
    eng.dispcnt = dc;
    eng.bgcnt[0] = c0; eng.bgcnt[1] = c1; eng.bgcnt[2] = c2; eng.bgcnt[3] = c3;
    for (int i = 0; i < 4; i++) { eng.hofs[i] = (uint16_t) (i * 37); eng.vofs[i] = (uint16_t) (i * 11); }
    for (int i = 0; i < 2; i++) { eng.pa[i] = 0x100; eng.pd[i] = 0x100; eng.pb[i] = eng.pc[i] = 0; eng.ix[i] = eng.iy[i] = 0; }
    for (int y = 0; y < 192; y++) g2d_draw_line(&eng, y, fbrow, out);
}
/* NSMB-like: 4 text BGs, 4 bpp, priorities 3..0 */
static void k_line_text4(void) { lines(0x10F00, 0x0B03, 0x0A02, 0x0901, 0x0800); }
/* mode 5 with two identity extended-tile BGs and a text BG (NSMB's top without 3D) */
static void k_line_mode5(void) { lines(0x10E05, 0, 0x0B83, 0x0A01, 0x0802); }
/* the same with BLDCNT alpha on every layer: the layered path */
static void k_line_layered(void) { eng.bldcnt = 0x3F7F; eng.bldalpha = 0x0808; lines(0x10F00, 0x0B03, 0x0A02, 0x0901, 0x0800); eng.bldcnt = 0; }
/* MKDS's map: extended tile, PA = 0 (90 degree walk) */
static void k_line_ext90(void)
{
    eng.dispcnt = 0x10C05; eng.bgcnt[2] = 0x8000; eng.bgcnt[3] = 0x8102;
    for (int y = 0; y < 192; y++) {
        for (int i = 0; i < 2; i++) { eng.pa[i] = 0; eng.pb[i] = -131; eng.pc[i] = 130; eng.pd[i] = 0; eng.ix[i] = 0x10000 - y * 131; eng.iy[i] = 0; }
        g2d_draw_line(&eng, y, fbrow, out);
    }
}

static const item items[] = {
    { "run4", k_run4 }, { "run8", k_run8 }, { "run4f", k_run4f }, { "run8f", k_run8f },
    { "3d", k_3d }, { "3dover", k_3dover }, { "3dcopy", k_3dcopy }, { "fill", k_fill },
    { "l_text4", k_line_text4 }, { "l_mode5", k_line_mode5 }, { "l_layer", k_line_layered }, { "l_ext90", k_line_ext90 },
};

int main(void)
{
    setup();
    for (int i = 0; i < 32; i++) maprow[i] = (uint16_t) lcg();
    rc4.pg = rc8.pg = (const uint8_t *const *) &map9[0x6000000 >> 12];
    rc4.brow = 0x10000 + 3 * 4; rc4.bflip = 0x10000 + 4 * 4; rc4.pal = pal; rc4.palmask = 0x3C0;
    rc8.brow = 0x20000 + 3 * 8; rc8.bflip = 0x20000 + 4 * 8; rc8.pal = pal; rc8.palmask = 0;
    rc4f = rc4; rc4f.brow = (uintptr_t) (vram + rc4.brow); rc4f.bflip = (uintptr_t) (vram + rc4.bflip);
    rc8f = rc8; rc8f.brow = (uintptr_t) (vram + rc8.brow); rc8f.bflip = (uintptr_t) (vram + rc8.bflip);
    g2d_draw_line(&eng, 0, fbrow, out);   /* page tables built outside the counts */
    for (unsigned i = 0; i < sizeof items / sizeof items[0]; i++) {
        memset(out, 0, sizeof out);
        bench_mark();
        items[i].run();
        bench_mark();
        printf("KERNEL %s %08x\n", items[i].name, (unsigned) sum());
        bench_mark();
    }
    bench_mark();
    return 0;
}
