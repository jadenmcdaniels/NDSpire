/* Compare repeated LCDC/texture changes with the full rebuild, including all
 * mirrors, overlaps, TCM overlays and save/load. Synthetic ROM only. */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

extern "C" {
#include "check.h"
#include "fe_api.h"
int fe_vblank(const nds_frame_t *f) { (void)f; return 0; }
extern int nds_vram_fast;
static uint8_t s_rom[0x4000];
uint32_t rom_size(void) { return sizeof(s_rom); }
int32_t rom_read(uint32_t off, void *dst, uint32_t len) {
    if (off >= sizeof(s_rom)) return 0;
    if (len > sizeof(s_rom) - off) len = sizeof(s_rom) - off;
    memcpy(dst, s_rom + off, len);
    return (int32_t)len;
}
}

#include "core/core.h"
#ifdef NDS_CPU_BLOCK
#include "core/cpu/interp.h"
int blk_attach(Core *core);
void blk_detach(Core *core);
#endif

static void put32(uint32_t off, uint32_t v) {
    for (int k = 0; k < 4; k++) s_rom[off + k] = (uint8_t)(v >> (8 * k));
}

static void init_rom() {
    memset(s_rom, 0, sizeof(s_rom));
    memcpy(s_rom, "VRAMTEST", 8);
    memcpy(s_rom + 0x0C, "VRAM", 4);
    put32(0x20, 0x200); put32(0x24, 0x02000000u); put32(0x28, 0x02000000u); put32(0x2C, 4);
    put32(0x30, 0x800); put32(0x34, 0x02380000u); put32(0x38, 0x02380000u); put32(0x3C, 4);
    put32(0x80, sizeof(s_rom)); put32(0x84, 0x4000);
    put32(0x200, 0xEAFFFFFEu); // b .
    put32(0x800, 0xEAFFFFFEu); // b .
}

static Core *make_core() {
    void *mem = ::operator new(sizeof(Core), std::nothrow);
    if (!mem) return nullptr;
    memset(mem, 0, sizeof(Core));
    return new (mem) Core("/rom.nds");
}

static uint32_t rng = 0x12345678u;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

static ptrdiff_t rel(const Memory &m, const uint8_t *p) {
    return p ? (ptrdiff_t)((uintptr_t)p - (uintptr_t)&m) : (ptrdiff_t)-1;
}

static void seed_vram(Core *c) {
    // Map all 9 banks A..I to LCDC (MST=0) and fill distinct deterministic patterns per bank & 16 KB page
    for (int b = 0; b < 9; b++) c->memory.writeVramCnt(b, 0x80);
    static const uint32_t bases[9] = {
        0x6800000u, 0x6820000u, 0x6840000u, 0x6860000u,
        0x6880000u, 0x6890000u, 0x6894000u, 0x6898000u, 0x68A0000u
    };
    static const uint32_t sizes[9] = {
        0x20000u, 0x20000u, 0x20000u, 0x20000u,
        0x10000u, 0x04000u, 0x04000u, 0x08000u, 0x04000u
    };
    for (int b = 0; b < 9; b++) {
        for (uint32_t o = 0; o < sizes[b]; o += 0x400u) {
            uint32_t pat = (uint32_t)((b + 1) * 0x11000000u) | ((o >> 10) * 0x0101u) | (1u << b);
            c->memory.write<uint32_t>(0, bases[b] + o, pat);
        }
    }
    for (int b = 0; b < 9; b++) c->memory.writeVramCnt(b, 0x00);
}

static int compare_vram_state(Core *a, Core *b, const char *ctx) {
    Memory &ma = a->memory, &mb = b->memory;
    // Compare all 4096 4KB entries in 0x06000000..0x06FFFFFF for every map array
    for (uint32_t idx = 0x6000u; idx < 0x7000u; idx++) {
        if (rel(ma, ma.readMap9A[idx]) != rel(mb, mb.readMap9A[idx]) ||
            rel(ma, ma.readMap9B[idx]) != rel(mb, mb.readMap9B[idx]) ||
            rel(ma, ma.writeMap9A[idx]) != rel(mb, mb.writeMap9A[idx]) ||
            rel(ma, ma.writeMap9B[idx]) != rel(mb, mb.writeMap9B[idx]) ||
            rel(ma, ma.readMap7[idx]) != rel(mb, mb.readMap7[idx]) ||
            rel(ma, ma.writeMap7[idx]) != rel(mb, mb.writeMap7[idx])) {
            printf("vramcnt: map mismatch at %s idx=0x%04x\n", ctx, idx);
            return 0;
        }
    }
    for (int i = 0; i < 5; i++) {
        if (rel(ma, ma.engAExtPal[i]) != rel(mb, mb.engAExtPal[i]) ||
            rel(ma, ma.engBExtPal[i]) != rel(mb, mb.engBExtPal[i])) {
            printf("vramcnt: extPal mismatch at %s slot=%d\n", ctx, i);
            return 0;
        }
    }
    for (int i = 0; i < 4; i++) {
        if (rel(ma, ma.tex3D[i]) != rel(mb, mb.tex3D[i])) {
            printf("vramcnt: tex3D mismatch at %s slot=%d\n", ctx, i);
            return 0;
        }
    }
    for (int i = 0; i < 6; i++) {
        if (rel(ma, ma.pal3D[i]) != rel(mb, mb.pal3D[i])) {
            printf("vramcnt: pal3D mismatch at %s slot=%d\n", ctx, i);
            return 0;
        }
    }
    if (ma.readVramStat() != mb.readVramStat()) {
        printf("vramcnt: vramStat mismatch at %s (%02x vs %02x)\n", ctx, ma.readVramStat(), mb.readVramStat());
        return 0;
    }
    // Check vramMapCount and actual reads across every unique 16 KB slot (ARM9) and 128 KB slot (ARM7)
    static const uint32_t rbase[5] = { 0x6000000u, 0x6200000u, 0x6400000u, 0x6600000u, 0x6800000u };
    static const uint32_t rcnt[5]  = { 32, 8, 16, 8, 64 };
    for (int r = 0; r < 5; r++) {
        for (uint32_t i = 0; i < rcnt[r]; i++) {
            uint32_t addr = rbase[r] + (i << 14);
            if (ma.vramMapCount(addr) != mb.vramMapCount(addr)) {
                printf("vramcnt: count mismatch at %s addr=0x%08x (%d vs %d)\n",
                       ctx, addr, ma.vramMapCount(addr), mb.vramMapCount(addr));
                return 0;
            }
            if (ma.read<uint32_t>(0, addr) != mb.read<uint32_t>(0, addr) ||
                ma.read<uint16_t>(0, addr + 0x400u) != mb.read<uint16_t>(0, addr + 0x400u) ||
                ma.read<uint8_t>(0, addr + 0x800u) != mb.read<uint8_t>(0, addr + 0x800u)) {
                printf("vramcnt: ARM9 read mismatch at %s addr=0x%08x\n", ctx, addr);
                return 0;
            }
        }
    }
    for (uint32_t i = 0; i < 2; i++) {
        uint32_t addr = 0x6000000u + (i << 17);
        if (ma.read<uint32_t>(1, addr) != mb.read<uint32_t>(1, addr) ||
            ma.read<uint32_t>(1, addr + 0x10000u) != mb.read<uint32_t>(1, addr + 0x10000u)) {
            printf("vramcnt: ARM7 read mismatch at %s slot=%u\n", ctx, i);
            return 0;
        }
    }
    return 1;
}

static void apply_step(Core *a, Core *b, int bank, uint8_t val) {
    uint32_t gen = a->memory.mapGen, refGen = b->memory.mapGen;
    a->memory.writeVramCnt(bank, val);
    nds_vram_fast = 0;
    b->memory.writeVramCnt(bank, val);
    nds_vram_fast = 1;
    CHECK_EQ_U32(a->memory.mapGen - gen, b->memory.mapGen - refGen);
    b->memory.updateMap9(0x6000000u, 0x7000000u);
    b->memory.updateMap7(0x6000000u, 0x7000000u);
}

extern "C" void suite_run(void) {
    init_rom();
    Core *a = make_core();
    Core *b = make_core();
    CHECK(a != nullptr && b != nullptr);
    if (!a || !b) return;

    seed_vram(a);
    seed_vram(b);
    b->memory.updateVram();
    b->memory.updateMap9(0x6000000u, 0x7000000u);
    b->memory.updateMap7(0x6000000u, 0x7000000u);
    CHECK(compare_vram_state(a, b, "init"));

    // 1. Directed overlapping tests: 3D tex priority A < B < C < D, 3D pal priority E < F < G,
    //    extPal priority E < F < G, ARM7 C+D overlap, 2D multi-bank overlap
    const uint8_t directed[][2] = {
        {0, 0x83}, {1, 0x83}, {2, 0x83}, {3, 0x83}, // A,B,C,D all -> tex3D[0] (D wins)
        {3, 0x80},                                   // D -> LCDC (C must win tex3D[0]!)
        {1, 0x00},                                   // B off (C still wins tex3D[0])
        {2, 0x8B},                                   // C -> tex3D[1] (A must win tex3D[0], C wins tex3D[1]!)
        {0, 0x81}, {1, 0x81}, {2, 0x81}, {4, 0x81}, // A,B,C,E all -> engABg[0..3] (4-way overlap!)
        {1, 0x82},                                   // remove middle bank B from 4-way overlap
        {0, 0x00},                                   // remove first bank A
        {4, 0x83}, {5, 0x83}, {6, 0x83},             // E,F,G all -> pal3D[0] (G wins)
        {6, 0x8B},                                   // G -> pal3D[1] (F wins pal3D[0], G wins pal3D[1])
        {5, 0x84}, {6, 0x8C}, {4, 0x84},             // E,F,G -> engAExtPal overlap
        {5, 0x85}, {6, 0x85}, {6, 0x00},             // engAExtPal[4] F+G overlap, G leaves -> F remains
        {2, 0x82}, {3, 0x82}, {2, 0x8A}, {3, 0x00},  // ARM7 vram7 overlap & split
        {7, 0x81}, {8, 0x81}, {2, 0x84}, {7, 0x82}, {8, 0x83}, {8, 0x82}, {3, 0x84}, // Eng B BG/OBJ/extPal
        {0, 0x92}, {1, 0x9A}, {0, 0x82}, {1, 0x8A},  // Eng A OBJ ofs bit 1 edge cases
    };
    for (size_t k = 0; k < sizeof(directed) / sizeof(directed[0]); k++) {
        apply_step(a, b, directed[k][0], directed[k][1]);
        char buf[32];
        snprintf(buf, sizeof(buf), "dir_%u", (unsigned)k);
        CHECK(compare_vram_state(a, b, buf));
    }

    // Both OBJ banks ignore OFS bit 1. Check independently of the reference implementation.
    for (int bank = 0; bank < 2; ++bank) {
        for (int k = 0; k < 9; ++k) apply_step(a, b, k, 0);
        for (int ofs = 2; ofs <= 3; ++ofs) {
            apply_step(a, b, bank, 0x82 | (ofs << 3));
            CHECK_EQ_U32(a->memory.vramMapCount(0x6400000u + ((ofs & 1) << 17)), 1);
            CHECK_EQ_U32(a->memory.vramMapCount(0x6600000u), 0);
        }
    }

    for (int bank = 0; bank < 4; ++bank) {
        for (int ofs = 0; ofs < 4; ++ofs) {
            apply_step(a, b, bank, 0x80);
            CHECK(compare_vram_state(a, b, "to LCDC"));
            apply_step(a, b, bank, 0x83 | (ofs << 3));
            CHECK(compare_vram_state(a, b, "to texture"));
        }
    }

    // 2. Random sequences of 400 VRAMCNT writes across all 9 banks + overlapping writes & reads
    for (int step = 0; step < 400; step++) {
        int bank = (int)(rnd() % 9u);
        uint8_t val = (uint8_t)(rnd() & 0xFFu);
        // Bias toward enabled writes (75%) so lots of remaps and overlaps happen
        if ((rnd() & 3u) != 0) val |= 0x80u;
        apply_step(a, b, bank, val);
        if ((step & 7) == 0) {
            // Exercise overlapping write broadcast on ARM9 and ARM7
            uint32_t addr9 = 0x6000000u + ((rnd() & 0x1FFu) << 12) + 0x400u;
            uint32_t wv = rnd();
            a->memory.write<uint32_t>(0, addr9, wv);
            b->memory.write<uint32_t>(0, addr9, wv);
            uint32_t addr7 = 0x6000000u + ((rnd() & 1u) << 17) + 0x10000u;
            uint16_t wv7 = (uint16_t)rnd();
            a->memory.write<uint16_t>(1, addr7, wv7);
            b->memory.write<uint16_t>(1, addr7, wv7);
        }
        char buf[32];
        snprintf(buf, sizeof(buf), "rnd_%d", step);
        CHECK(compare_vram_state(a, b, buf));
    }

    // 3. TCM overlapping VRAM in the last LCDC mirror
    a->cp15.write(9, 1, 0, 0x06F04000u | (0x5u << 1)); // DTCM at 0x06F04000, 16 KB
    b->cp15.write(9, 1, 0, 0x06F04000u | (0x5u << 1));
    a->cp15.write(1, 0, 0, 0x0005707Du);
    b->cp15.write(1, 0, 0, 0x0005707Du);
    apply_step(a, b, 0, 0x83);
    apply_step(a, b, 0, 0x80);
    CHECK(compare_vram_state(a, b, "LCDC under DTCM"));
    apply_step(a, b, 0, 0x83);
    CHECK(compare_vram_state(a, b, "texture under DTCM"));
    for (int step = 0; step < 40; step++) {
        int bank = (int)(rnd() % 9u);
        uint8_t val = (uint8_t)((rnd() & 0x9Fu) | ((rnd() & 3u) ? 0x80u : 0u));
        apply_step(a, b, bank, val);
        CHECK(compare_vram_state(a, b, "tcm"));
    }
    // Move DTCM back out of VRAM
    a->cp15.write(9, 1, 0, 0x027C0000u | (0x5u << 1));
    b->cp15.write(9, 1, 0, 0x027C0000u | (0x5u << 1));

    // 4. saveState / loadState keeps incremental updates exact afterwards
    FILE *fp = tmpfile();
    CHECK(fp != nullptr);
    if (fp) {
        a->memory.saveState(fp);
        rewind(fp);
        b->memory.loadState(fp);
        fclose(fp);
        CHECK(compare_vram_state(a, b, "loadState"));
        for (int step = 0; step < 30; step++) {
            int bank = (int)(rnd() % 9u);
            uint8_t val = (uint8_t)((rnd() & 0x9Fu) | 0x80u);
            apply_step(a, b, bank, val);
            CHECK(compare_vram_state(a, b, "post_load"));
        }
    }

#ifdef NDS_CPU_BLOCK
    // 5. The last physical page holds code. All 64 aliases must refill.
    CHECK(blk_attach(a) == 0);
    interp_ctx_t *ctx = (interp_ctx_t *)a->blk;
    if (ctx) {
        a->memory.writeVramCnt(3, 0x80);
        uint8_t *pa = a->memory.readMap9A[0x687f];
        CHECK(pa != nullptr);
        if (pa) {
            uint32_t hp = ((uintptr_t)pa - (uintptr_t)&a->memory) >> 12;
            ctx->codepages[hp] = 1;
            interp_g_code_page(ctx, hp);
            for (int dir = 0; dir < 2; ++dir) {
                for (unsigned i = 0x6860000 >> 14; i < (0x7000000 >> 14); i += 64)
                    for (unsigned j = i; j < i + 8; ++j) interp_g_tlb_fill(&ctx->cpu[0], j);
                uint32_t epoch = ctx->epoch;
                a->memory.writeVramCnt(3, dir ? 0x80 : 0x83);
                CHECK(dir ? ctx->epoch == epoch : ctx->epoch > epoch);
                for (unsigned i = 0x6860000 >> 14; i < (0x7000000 >> 14); i += 64)
                    for (unsigned j = i; j < i + 8; ++j) CHECK(ctx->cpu[0].tlb[j] == TLB_UNFILLED);
            }
            ctx->codepages[hp] = 0;
            interp_g_code_page(ctx, hp);
        }
        blk_detach(a);
    }
#endif

    a->~Core(); ::operator delete(a);
    b->~Core(); ::operator delete(b);
}
