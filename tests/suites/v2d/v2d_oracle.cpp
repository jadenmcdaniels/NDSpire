/* v2d suite, C++ half: builds 2D engine states directly (VRAMCNT, VRAM, palette, OAM, 2D registers, 3D lines)
 * on a NooDS Core that never runs a guest instruction (the ROM is only there because Core's constructor wants
 * one), then draws frames line by line with both renderers through Gpu2D::g2dCheckLine and counts differing
 * pixels. Cases: v2d_case(id) for the named ones (V2D_NCASES), v2d_random(seed) for seeded random states. */
#include <cstdio>
#include <cstring>
#include <functional>
#include "core/core.h"

extern "C" {
#include "rom_flat.h"
}

static Core *C;
static uint32_t rs = 1;
static uint32_t rnd() { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static uint32_t rn(uint32_t n) { return rnd() % n; }

static void W8(uint32_t a, uint8_t v) { C->memory.write<uint8_t>(0, a, v); }
static void W16(uint32_t a, uint16_t v) { C->memory.write<uint16_t>(0, a, v); }
static void W32(uint32_t a, uint32_t v) { C->memory.write<uint32_t>(0, a, v); }

/* per-engine register set, written through the I/O bus like a game would */
struct Regs {
    uint32_t dispcnt;
    uint16_t bgcnt[4], hofs[4], vofs[4];
    int16_t pa[2], pb[2], pc[2], pd[2];
    int32_t x[2], y[2];
    uint16_t win0h, win1h, win0v, win1v, winin, winout, mosaic, bldcnt, bldalpha, bldy, mbright;
};

static void apply(int e, const Regs &r)
{
    uint32_t io = 0x4000000 + e * 0x1000;
    W32(io + 0x00, r.dispcnt);
    for (int i = 0; i < 4; i++) {
        W16(io + 0x08 + i * 2, r.bgcnt[i]);
        W16(io + 0x10 + i * 4, r.hofs[i]);
        W16(io + 0x12 + i * 4, r.vofs[i]);
    }
    for (int i = 0; i < 2; i++) {
        uint32_t b = io + 0x20 + i * 0x10;
        W16(b + 0, r.pa[i]); W16(b + 2, r.pb[i]); W16(b + 4, r.pc[i]); W16(b + 6, r.pd[i]);
        W32(b + 8, r.x[i]); W32(b + 12, r.y[i]);
    }
    W16(io + 0x40, r.win0h); W16(io + 0x42, r.win1h); W16(io + 0x44, r.win0v); W16(io + 0x46, r.win1v);
    W16(io + 0x48, r.winin); W16(io + 0x4A, r.winout); W16(io + 0x4C, r.mosaic);
    W16(io + 0x50, r.bldcnt); W16(io + 0x52, r.bldalpha); W16(io + 0x54, r.bldy);
    W16(io + 0x6C, r.mbright);
}

static int16_t rparam()
{
    switch (rn(4)) {
    case 0: return 0x100;
    case 1: return 0;
    case 2: return (int16_t) (rn(0x400) - 0x200);
    default: return (int16_t) rnd();
    }
}

/* a random register set: everything random, then nudged so that the common cases come up often */
static void rand_regs(Regs &r)
{
    r.dispcnt = rnd();
    r.dispcnt = (r.dispcnt & ~0x30000u) | ((rn(8) ? 1u : rn(4)) << 16);      /* display mode 1 mostly */
    for (int i = 0; i < 4; i++) { r.bgcnt[i] = rnd(); r.hofs[i] = rnd(); r.vofs[i] = rnd(); }
    for (int i = 0; i < 2; i++) {
        if (rn(2)) { r.pa[i] = 0x100; r.pb[i] = 0; r.pc[i] = 0; r.pd[i] = 0x100; }
        else { r.pa[i] = rparam(); r.pb[i] = rparam(); r.pc[i] = rparam(); r.pd[i] = rparam(); }
        r.x[i] = rn(2) ? (int32_t) (rn(0x40000) - 0x20000) : (int32_t) rnd();
        r.y[i] = rn(2) ? (int32_t) (rn(0x40000) - 0x20000) : (int32_t) rnd();
    }
    r.win0h = rnd(); r.win1h = rnd(); r.win0v = rnd(); r.win1v = rnd();
    r.winin = rnd(); r.winout = rnd(); r.mosaic = rn(3) ? 0 : rnd();
    r.bldcnt = rnd(); r.bldalpha = rnd(); r.bldy = rnd();
    r.mbright = rn(3) ? 0 : rnd();
}

/* plain state: everything off except what a case turns on */
static void zero_regs(Regs &r)
{
    memset(&r, 0, sizeof r);
    r.dispcnt = 0x10000;
    for (int i = 0; i < 2; i++) { r.pa[i] = 0x100; r.pd[i] = 0x100; }
}

/* VRAM bank layouts. 0: A-D engine A BG (512 KB), E A OBJ, F/G A BG ext palettes, H B BG, I B OBJ.
 * 1: A A BG, B A OBJ (128 KB), C B BG, D B OBJ, E A BG ext (4 slots), F A OBJ ext, H B BG ext, I B OBJ ext.
 * 2: as 1 with A and B both at engine A BG (overlap: g2d declines those lines). */
static void vram_layout(int l)
{
    static const uint8_t lay[3][9] = {
        { 0x81, 0x89, 0x91, 0x99, 0x82, 0x84, 0x8C, 0x81, 0x82 },
        { 0x81, 0x82, 0x84, 0x84, 0x84, 0x85, 0x00, 0x82, 0x83 },
        { 0x81, 0x81, 0x84, 0x84, 0x84, 0x85, 0x00, 0x82, 0x83 },
    };
    for (int i = 0; i < 9; i++) C->memory.writeVramCnt(i, lay[l][i]);
}

static uint32_t rword()
{
    if (!rn(4)) return 0;
    uint32_t w = 0;
    for (int k = 0; k < 4; k++) w |= (rn(4) ? (rnd() & 0xFF) : 0) << (8 * k);
    return w;
}

/* fill every bank through LCDC (0x6800000-0x68A3FFF), palettes and OAM with random data */
static void fill_memory()
{
    for (int i = 0; i < 9; i++) C->memory.writeVramCnt(i, 0x80);  /* all LCDC */
    for (uint32_t a = 0x6800000; a < 0x68A4000; a += 4) W32(a, rword());
    for (uint32_t a = 0x5000000; a < 0x5000800; a += 2) W16(a, rnd());
    for (uint32_t a = 0x7000000; a < 0x7000800; a += 2) W16(a, rnd());
}

/* OAM: n sprites per engine; kinds: bit 0 affine allowed, 1 bitmap allowed, 2 window allowed, 3 semi allowed */
static void rand_oam(int e, int n, int kinds, int onscreen)
{
    uint32_t base = 0x7000000 + e * 0x400;
    for (int i = 0; i < 128; i++) {
        uint16_t a0 = rnd(), a1 = rnd(), a2 = rnd();
        if (i >= n) { a0 = 0x200; }   /* disabled */
        else {
            uint32_t type = rn(4);
            if (type == 3 && !(kinds & 2)) type = 0;
            if (type == 2 && !(kinds & 4)) type = 0;
            if (type == 1 && !(kinds & 8)) type = 0;
            uint32_t mode = (kinds & 1) ? rn(4) : 0;
            if (mode == 2) mode = 0;
            a0 = (a0 & ~0x0F00) | (mode << 8) | (type << 10);
            if (rn(8)) a0 &= ~0xC000u | ((uint32_t) rn(3) << 14);    /* shape 3 (prohibited) now and then */
            if (onscreen) {
                a0 = (a0 & 0xFF00) | rn(192);
                a1 = (a1 & 0xFE00) | (uint16_t) ((rn(300) - 40) & 0x1FF);
            }
        }
        W16(base + i * 8, a0); W16(base + i * 8 + 2, a1); W16(base + i * 8 + 4, a2);
    }
}

/* the 3D lines (engine A BG0): random colours, alpha 0 / 31 / random */
static void fill_3d(int kind)
{
    for (int l = 0; l < 192; l++) {
        uint32_t *d = C->gpu3DRenderer.getLine(l);
        for (int x = 0; x < 256; x++) {
            uint32_t a;
            switch (kind) {
            case 0: a = rn(3) == 0 ? 0 : (rn(2) ? 63 : rn(64)); break;   /* mixed */
            case 1: a = rn(3) == 0 ? 0 : 63; break;                        /* opaque only */
            case 3: a = (l % 4 == 0 && x == (l * 7) % 256) ? 0 : (l % 3 == 0 && x == 100) ? 40 : 63;
                    break;   /* covering lines (alpha 63), some with a hole or a translucent pixel */
            case 4: a = (l % 5 == 0 && x == (l * 3) % 256) ? 0 : 1 + rn(63); break;   /* covering, any alpha */
            case 5: a = (l % 13 == 7 && x == (l * 5) % 256) ? 0 : 63; break;   /* covering, opaque, a few holes */
            default: a = 0; break;
            }
            d[x] = BIT(26) | (a << 18) | (rnd() & 0x3FFFF);
        }
    }
}

typedef std::function<void(int line)> LineHook;

struct Result { long diff, lines, fallback; };

/* draw one frame on both engines; hook runs before each line (mid-frame register writes) */
static void frame(Result &res, const LineHook &hook)
{
    C->gpu2D[0].reloadRegisters();
    C->gpu2D[1].reloadRegisters();
    for (int line = 0; line < 192; line++) {
        if (hook) hook(line);
        for (int e = 0; e < 2; e++) {
            C->gpu2D[e].updateWindows(line);
            int r = C->gpu2D[e].g2dCheckLine(line, res.diff < 3, 0);
            if (r < 0) res.fallback++;
            else { res.lines++; res.diff += r; }
        }
    }
}

/* ---- the named cases ---- */
struct Case { const char *name; std::function<void(Result &)> run; };

static void both(const Regs &r) { apply(0, r); apply(1, r); }

static Regs base_regs(uint32_t dispcnt)
{
    Regs r;
    zero_regs(r);
    r.dispcnt = dispcnt;
    for (int i = 0; i < 4; i++) { r.bgcnt[i] = rnd() & 0xFFFF; r.hofs[i] = rnd(); r.vofs[i] = rnd(); }
    return r;
}

static void setup(int layout, uint32_t seed)
{
    rs = seed * 2654435761u + 1;
    fill_memory();
    vram_layout(layout);
    rand_oam(0, 0, 0, 0);
    rand_oam(1, 0, 0, 0);
    fill_3d(2);
}

/* run f for several random register sets of one kind: frames frames each */
static void repeat(Result &res, int times, const std::function<Regs()> &mk, const LineHook &hook = nullptr)
{
    for (int t = 0; t < times; t++) {
        Regs r = mk();
        both(r);
        frame(res, hook);
    }
}

/* dec05 twod: the coverage bytes the fast 3D mode keeps per line (r3df.h: 1 a pixel of alpha 0, 2 none, some below 63,
 * 3 all 63), from the lines as they are */
static void set_cov()
{
    uint8_t *cov = const_cast<uint8_t *>(C->gpu3DRenderer.covLines());
    for (int l = 0; l < 192; l++) {
        const uint32_t *d = C->gpu3DRenderer.getLine(l);
        int any0 = 0, all63 = 1;
        for (int x = 0; x < 256; x++) {
            uint32_t a = (d[x] >> 18) & 63;
            any0 |= a == 0;
            all63 &= a == 63;
        }
        cov[l] = any0 ? 1 : all63 ? 3 : 2;
    }
}

static const Case cases[] = {
    { "dec05 twod: a 3D line again (g2d_d3_again): with the 2D the same and the 3D changed it decides a line only as g2d_draw_line does", [](Result &res) {
        setup(0, 51);
        static uint8_t was[192], uni[192];
        for (int t = 0; t < 40; t++) {
            Regs r = base_regs(0x40011F08 | rn(6) | (t % 8 >= 6 ? 0x2000 : 0) | (rn(3) ? 0 : 0x80000000u));
            int bk = (t >> 1) % 3;
            r.bldcnt = bk == 0 ? 0 : bk == 1 ? 0x3E41 | (rn(2) ? 0x100 : 0) : rnd() & 0x3FFF;
            r.bldalpha = rnd(); r.bldy = rnd();
            r.win0h = rn(2) ? 0x00FF : rnd(); r.win0v = rn(2) ? 0x00C0 : rnd(); r.winin = rnd() | (rn(2) ? 0x3F : 0); r.winout = rnd();
            r.mbright = rn(4) ? 0 : rnd();
            rand_oam(0, rn(3) ? 12 : 0, rn(2) ? 0 : 4, 1);
            for (int phase = 0; phase < 2; phase++) {
                // phase 0 the 3D lines A, phase 1 others (covering or not, uniform or not); the 2D the same
                fill_3d(phase == 0 ? 3 + (t & 1) : (t % 3 == 0 ? 0 : 3 + ((t >> 1) & 1)));
                uint32_t a = (t + phase) % 3 == 0 ? 0 : (t + phase) % 3 == 1 ? 63 : 1 + rn(62);
                for (int l = 0; l < 192; l++) uni[l] = ((t + phase) & 4) ? (uint8_t) rn(2) : 0;
                C->gpu3DRenderer.testUniform(BIT(26) | (a << 18) | (rnd() & 0x3FFFF), uni);
                if (rn(4)) set_cov();   // (now and then none: the coverage scan's case, which g2d_d3_again declines)
                both(r);
                // (the window flags a frame starts with: the same in both phases, as frameSnap's dueWin requires)
                for (int l = 0; l < 263 * 2; l++) { C->gpu2D[0].updateWindows(l % 263); C->gpu2D[1].updateWindows(l % 263); }
                C->gpu2D[0].reloadRegisters();
                C->gpu2D[1].reloadRegisters();
                for (int line = 0; line < 192; line++) {
                    C->gpu2D[0].updateWindows(line);
                    C->gpu2D[1].updateWindows(line);
                    if (phase == 0) was[line] = C->gpu2D[0].g2dD3Check(line, 0) == 3;
                    else if (was[line]) {
                        int k = C->gpu2D[0].g2dD3Check(line, 1);
                        if (k >= 1000) {
                            if (res.diff++ < 6)
                                printf("v2d: 3D again t %d line %d: %d (1 draw_line not 3, 2 row, 4 affine) uni %d cov %d "
                                       "DISPCNT %08x BLDCNT %04x MB %04x\n", t, line, k - 1000, uni[line],
                                       C->gpu3DRenderer.covLines()[line], C->gpu2D[0].readDispCnt(), r.bldcnt, r.mbright);
                        }
                        else if (k == 1) res.lines++;
                        else res.fallback++;
                    }
                    C->gpu2D[0].g2dCheckLine(line, 0, 0);   // (the line drawn: the affine points move on)
                }
            }
        }
        memset(uni, 0, sizeof uni);
        C->gpu3DRenderer.testUniform(0, uni);
    } },
    { "mode0 text 4bpp, all sizes, scroll 0-7", [](Result &res) {
        setup(0, 1);
        for (int sz = 0; sz < 4; sz++)
            for (int s = 0; s < 8; s++) {
                Regs r = base_regs(0x10F00);
                for (int i = 0; i < 4; i++) { r.bgcnt[i] = (r.bgcnt[i] & 0x3F7F) | (sz << 14); r.hofs[i] = (rnd() & ~7) | s; r.vofs[i] = (rnd() & ~7) | ((s + i) & 7); }
                both(r);
                frame(res, nullptr);
            }
    } },
    { "mode0 text 8bpp, all sizes, scroll", [](Result &res) {
        setup(0, 2);
        for (int sz = 0; sz < 4; sz++) {
            Regs r = base_regs(0x10F00);
            for (int i = 0; i < 4; i++) r.bgcnt[i] = (r.bgcnt[i] & 0x3FFF) | 0x80 | (sz << 14);
            both(r);
            frame(res, nullptr);
        }
    } },
    { "text 8bpp extended palettes, slot select bit 13", [](Result &res) {
        setup(0, 3);
        repeat(res, 4, [] { Regs r = base_regs(0x40010F00); for (int i = 0; i < 4; i++) r.bgcnt[i] |= 0x80; return r; });
    } },
    { "backmost text BG with changing backdrop and extended palette banks", [](Result &res) {
        setup(1, 83);
        Regs r = base_regs(0x40010200);
        r.bgcnt[1] = 0x1080;   // 8bpp, tiles at 0, screen block 16
        r.hofs[1] = 3;
        r.vofs[1] = 0;
        both(r);
        for (uint32_t base : { 0x6000000u, 0x6200000u }) {
            for (int i = 0; i < 64; i += 4) {
                W32(base + i, 0);
                W32(base + 64 + i, 0x34000100u);
            }
            for (int i = 0; i < 32 * 32; i++)
                W16(base + 0x8000 + i * 2, ((i & 15) << 12) | ((i & 2) << 9) | (i & 1));
        }
        frame(res, [](int line) {
            W16(0x5000000, line * 139);
            W16(0x5000400, line * 233);
        });
    } },
    { "text 8bpp ext palettes with unmapped slots (standard palette fallback)", [](Result &res) {
        setup(1, 4);
        C->memory.writeVramCnt(4, 0x80);  /* E away: engine A's BG ext slots unmapped */
        C->memory.writeVramCnt(7, 0x80);  /* H away: engine B's */
        repeat(res, 2, [] { Regs r = base_regs(0x40010F00); for (int i = 0; i < 4; i++) r.bgcnt[i] |= 0x80; return r; });
    } },
    { "text mosaic (vertical)", [](Result &res) {
        setup(0, 5);
        repeat(res, 4, [] { Regs r = base_regs(0x10F00); for (int i = 0; i < 4; i++) r.bgcnt[i] |= 0x40; r.mosaic = rnd(); return r; });
    } },
    { "text priorities (ties between BGs)", [](Result &res) {
        setup(0, 6);
        repeat(res, 4, [] { Regs r = base_regs(0x10F00); int p = rn(4); for (int i = 0; i < 4; i++) r.bgcnt[i] = (r.bgcnt[i] & ~3) | (rn(2) ? p : rn(4)); return r; });
    } },
    { "mode1: BG3 affine, rotation, wrap/no wrap", [](Result &res) {
        setup(0, 7);
        repeat(res, 6, [] { Regs r = base_regs(0x10F01); r.pa[1] = rparam(); r.pb[1] = rparam(); r.pc[1] = rparam(); r.pd[1] = rparam();
                            r.x[1] = rn(0x40000) - 0x20000; r.y[1] = rn(0x40000) - 0x20000; return r; });
    } },
    { "mode2: BG2+BG3 affine, scale, all sizes", [](Result &res) {
        setup(0, 8);
        for (int sz = 0; sz < 4; sz++) {
            Regs r = base_regs(0x10F02);
            for (int i = 2; i < 4; i++) r.bgcnt[i] = (r.bgcnt[i] & 0x3FFF) | (sz << 14);
            r.pa[0] = 0x80 + rn(0x100); r.pd[0] = 0x80 + rn(0x100); r.pa[1] = 0x100; r.pc[1] = 0; r.x[1] = rn(0x10000) - 0x8000;
            both(r);
            frame(res, nullptr);
        }
    } },
    { "mode3: BG3 extended (tile/bitmap), identity", [](Result &res) {
        setup(0, 9);
        repeat(res, 6, [] { Regs r = base_regs(0x10F03); r.x[1] = rn(0x40000) - 0x20000; r.y[1] = rn(0x40000) - 0x20000; return r; });
    } },
    { "mode4: BG3 extended + BG2 affine", [](Result &res) {
        setup(0, 10);
        repeat(res, 6, [] { Regs r = base_regs(0x10F04); for (int i = 0; i < 2; i++) { r.pa[i] = rparam(); r.pb[i] = rparam(); r.pc[i] = rparam(); r.pd[i] = rparam(); } return r; });
    } },
    { "mode5: identity extended tile BGs (NSMB), ext palettes, wrap/no wrap, x0 offsets", [](Result &res) {
        setup(0, 11);
        repeat(res, 8, [] { Regs r = base_regs(0x40010F05); for (int i = 2; i < 4; i++) r.bgcnt[i] &= ~0x84;
                            for (int i = 0; i < 2; i++) { r.x[i] = rn(0x40000) - 0x20000; r.y[i] = rn(0x40000) - 0x20000; r.pb[i] = rparam(); r.pd[i] = rparam(); }
                            return r; });
    } },
    { "mode5: extended tile, rotated", [](Result &res) {
        setup(0, 12);
        repeat(res, 6, [] { Regs r = base_regs(0x40010F05); for (int i = 2; i < 4; i++) r.bgcnt[i] &= ~0x84;
                            for (int i = 0; i < 2; i++) { r.pa[i] = rparam(); r.pb[i] = rparam(); r.pc[i] = rparam(); r.pd[i] = rparam(); } return r; });
    } },
    { "extended tile, PA = 0 (90/270 degree rotation, MKDS map), wrap/no wrap, all sizes", [](Result &res) {
        setup(0, 43);
        for (int t = 0; t < 8; t++) {
            Regs r = base_regs(0x40010F05);
            for (int i = 2; i < 4; i++) r.bgcnt[i] = (r.bgcnt[i] & ~0xC084) | ((t & 3) << 14) | ((t & 4) ? 0x2000 : 0);
            for (int i = 0; i < 2; i++) { r.pa[i] = 0; r.pb[i] = rparam(); r.pc[i] = (int16_t) (rn(600) - 300); r.pd[i] = rparam();
                                          r.x[i] = rn(0x60000) - 0x10000; r.y[i] = rn(0x60000) - 0x10000; }
            both(r); frame(res, nullptr);
        }
    } },
    { "extended tile, PC = 0 (horizontal scale), wrap/no wrap", [](Result &res) {
        setup(0, 44);
        for (int t = 0; t < 8; t++) {
            Regs r = base_regs(0x40010F05);
            for (int i = 2; i < 4; i++) r.bgcnt[i] = (r.bgcnt[i] & ~0xC084) | ((t & 3) << 14) | ((t & 4) ? 0x2000 : 0);
            for (int i = 0; i < 2; i++) { r.pa[i] = (int16_t) (rn(800) - 400); r.pb[i] = rparam(); r.pc[i] = 0; r.pd[i] = rparam();
                                          r.x[i] = rn(0x60000) - 0x10000; r.y[i] = rn(0x60000) - 0x10000; }
            both(r); frame(res, nullptr);
        }
    } },
    { "3D over the layers below: BLDCNT second targets cover them all (NSMB), any first targets", [](Result &res) {
        setup(0, 45);
        fill_3d(0);
        rand_oam(0, 60, 0, 1);
        repeat(res, 8, [] { Regs r = base_regs(0x40011F0D); r.bgcnt[0] &= ~3u; r.bgcnt[0] |= rn(4);
                            r.bldcnt = 0x3F00 | (rn(4) << 6) | (rn(2) ? 0 : rnd() & 0x3F); r.bldalpha = rnd(); r.bldy = rnd(); return r; });
    } },
    { "3D the only first target in alpha mode (NSMB's opening: BLDCNT 0x3E41), windows, semi/window OBJ", [](Result &res) {
        setup(0, 46);
        fill_3d(0);
        repeat(res, 24, [] {
            rand_oam(0, rn(4) ? 40 : 0, rn(4) ? 4 : 12, 1);   /* semi-transparent OBJ (layered) in a quarter */
            Regs r = base_regs(0x40011F08 | rn(6) | (rn(2) ? 0x2000 : 0) | (rn(3) ? 0 : 0xC000) | (rn(2) ? 0 : 0x80000000u));
            uint32_t t1 = rn(2) ? 1 : rn(2) ? 1 | (rnd() & 0x3E) : rnd() & 0x3F;   /* first targets: BG0 (3D), and more */
            r.bldcnt = (rn(4) ? 0x40 : rn(4) << 6) | t1 | (rn(4) ? 0x3E00 | (rnd() & 0x100) : rnd() & 0x3F00);
            r.bldalpha = rnd(); r.bldy = rnd();
            r.win0h = rn(2) ? 0x00FF : rnd(); r.win0v = rn(2) ? 0x00C0 : rnd(); r.win1h = rnd(); r.win1v = rnd();
            r.winin = rnd(); r.winout = rnd();
            return r; });
    } },
    { "3D line covering every pixel (alpha 63 / any alpha): the layers under it not drawn; holes, priorities, OBJ", [](Result &res) {
        setup(0, 48);
        for (int t = 0; t < 36; t++) {
            fill_3d(3 + (t & 1));
            rand_oam(0, rn(3) ? 40 : 0, rn(2) ? 0 : 4, 1);
            Regs r = base_regs(0x40011F08 | rn(6) | (t % 8 >= 6 ? 0x2000 : 0) | (t % 12 == 11 ? 0x8000 : 0) | (rn(3) ? 0 : 0x80000000u));
            int bk = (t >> 1) % 3;   /* fill kinds 3/4 x BLDCNT none / 3D-over (NSMB) / random */
            r.bldcnt = bk == 0 ? 0 : bk == 1 ? 0x3E41 | (rn(2) ? 0x100 : 0) : rnd() & 0x3FFF;
            r.bldalpha = rnd(); r.bldy = rnd();
            r.win0h = rn(2) ? 0x00FF : rnd(); r.win0v = rn(2) ? 0x00C0 : rnd(); r.winin = rnd() | (rn(2) ? 0x3F : 0); r.winout = rnd();
            r.mbright = rn(4) ? 0 : rnd();
            both(r); frame(res, nullptr);
        }
    } },
    { "uniform 3D lines (the fast 3D mode's lines no polygon drew on, g2d_engine.d3uni): alpha 0 / 63 / between, BLDCNT none / 3D-over / random, windows, OBJ", [](Result &res) {
        setup(0, 49);
        uint8_t uni[192];
        for (int t = 0; t < 48; t++) {
            fill_3d(t % 5 == 4 ? 3 : 0);
            uint32_t a = (t % 3 == 0) ? 0 : (t % 3 == 1) ? 63 : 1 + rn(62);
            for (int l = 0; l < 192; l++) uni[l] = (t & 8) ? 1 : (uint8_t) rn(2);
            C->gpu3DRenderer.testUniform(BIT(26) | (a << 18) | (rnd() & 0x3FFFF), uni);
            rand_oam(0, rn(3) ? 40 : 0, rn(2) ? 0 : 4, 1);
            Regs r = base_regs(0x40011F08 | rn(6) | (t % 8 >= 6 ? 0x2000 : 0) | (t % 12 == 11 ? 0x8000 : 0) | (rn(3) ? 0 : 0x80000000u));
            int bk = (t >> 1) % 3;
            r.bldcnt = bk == 0 ? 0 : bk == 1 ? 0x3E41 | (rn(2) ? 0x100 : 0) : rnd() & 0x3FFF;
            r.bldalpha = rnd(); r.bldy = rnd();
            r.win0h = rn(2) ? 0x00FF : rnd(); r.win0v = rn(2) ? 0x00C0 : rnd(); r.winin = rnd() | (rn(2) ? 0x3F : 0); r.winout = rnd();
            r.mbright = rn(4) ? 0 : rnd();
            both(r); frame(res, nullptr);
        }
        memset(uni, 0, sizeof uni);
        C->gpu3DRenderer.testUniform(0, uni);
    } },
    { "WIN0 + WIN1 as runs (flipped or not, overlapping), OBJ window bit with OBJ off or no window sprites", [](Result &res) {
        setup(0, 47);
        fill_3d(0);
        repeat(res, 24, [] {
            rand_oam(0, rn(3) ? 30 : 0, rn(2) ? 0 : 4, 1); rand_oam(1, rn(3) ? 30 : 0, rn(2) ? 0 : 4, 1);
            Regs r = base_regs(0x6000 | 0x10F00 | (rn(4) ? 0x1000 : 0) | (rn(3) ? 0 : 0x8000) | rn(6) | (rn(2) ? 8 : 0));
            auto wx = [] { uint32_t a = rn(270), b = rn(270); return (uint16_t) ((a << 8) | (b & 0xFF)); };
            r.win0h = wx(); r.win1h = wx(); r.win0v = rn(2) ? 0x00C0 : rnd(); r.win1v = rn(2) ? 0x00C0 : rnd();
            r.winin = rnd(); r.winout = rnd();
            r.bldcnt = rn(2) ? 0x3F40 | rn(2) : rnd() & 0x3F3F; r.bldalpha = rnd(); r.bldy = rnd();
            return r; });
    } },
    { "extended tile with ext palette slot unmapped (skipped)", [](Result &res) {
        setup(1, 13);
        C->memory.writeVramCnt(4, 0x80);
        repeat(res, 2, [] { Regs r = base_regs(0x40010F05); for (int i = 2; i < 4; i++) r.bgcnt[i] &= ~0x84; return r; });
    } },
    { "extended tile without ext palettes (standard palette)", [](Result &res) {
        setup(0, 14);
        repeat(res, 3, [] { Regs r = base_regs(0x00010F05); for (int i = 2; i < 4; i++) r.bgcnt[i] &= ~0x84; return r; });
    } },
    { "bitmap 8-bit, all sizes, identity and rotated", [](Result &res) {
        setup(0, 15);
        for (int sz = 0; sz < 4; sz++)
            for (int rot = 0; rot < 2; rot++) {
                Regs r = base_regs(0x10F05);
                for (int i = 2; i < 4; i++) r.bgcnt[i] = (r.bgcnt[i] & 0x3F7B) | 0x80 | (sz << 14);
                for (int i = 0; i < 2; i++) if (rot) { r.pa[i] = rparam(); r.pb[i] = rparam(); r.pc[i] = rparam(); r.pd[i] = rparam(); }
                for (int i = 0; i < 2; i++) { r.x[i] = rn(0x40000) - 0x20000; r.y[i] = rn(0x40000) - 0x20000; }
                both(r);
                frame(res, nullptr);
            }
    } },
    { "bitmap direct colour, all sizes, identity and rotated", [](Result &res) {
        setup(0, 16);
        for (int sz = 0; sz < 4; sz++)
            for (int rot = 0; rot < 2; rot++) {
                Regs r = base_regs(0x10F05);
                for (int i = 2; i < 4; i++) r.bgcnt[i] = (r.bgcnt[i] & 0x3F7F) | 0x84 | (sz << 14);
                for (int i = 0; i < 2; i++) if (rot) { r.pa[i] = rparam(); r.pb[i] = rparam(); r.pc[i] = rparam(); r.pd[i] = rparam(); }
                for (int i = 0; i < 2; i++) { r.x[i] = rn(0x40000) - 0x20000; r.y[i] = rn(0x40000) - 0x20000; }
                both(r);
                frame(res, nullptr);
            }
    } },
    { "mode6: large bitmap BG, both engines", [](Result &res) {
        setup(0, 17);
        repeat(res, 6, [] { Regs r = base_regs(0x10F06); r.pa[0] = rparam(); r.pb[0] = rparam(); r.pc[0] = rparam(); r.pd[0] = rparam();
                            r.x[0] = rn(0x100000) - 0x80000; r.y[0] = rn(0x100000) - 0x80000; return r; });
    } },
    { "mode7 (nothing drawn)", [](Result &res) {
        setup(0, 18);
        repeat(res, 1, [] { Regs r = base_regs(0x11F07); return r; });
    } },
    { "OBJ 4bpp, every shape and size, 1D mapping (all boundaries)", [](Result &res) {
        setup(0, 19);
        for (int b = 0; b < 4; b++) {
            rand_oam(0, 64, 0, 1); rand_oam(1, 64, 0, 1);
            for (int i = 0; i < 64; i++) for (int e = 0; e < 2; e++) {
                uint32_t a = 0x7000000 + e * 0x400 + i * 8;
                W16(a, (C->memory.read<uint16_t>(0, a) & ~0xE000) | ((i & 3) << 14));
                W16(a + 2, (C->memory.read<uint16_t>(0, a + 2) & 0x3FFF) | (((i >> 2) & 3) << 14));
            }
            Regs r = base_regs(0x11F10 | (b << 20)); both(r); frame(res, nullptr);
        }
    } },
    { "OBJ 8bpp, 2D mapping, flips", [](Result &res) {
        setup(0, 20);
        for (int t = 0; t < 3; t++) {
            rand_oam(0, 80, 0, 1); rand_oam(1, 80, 0, 1);
            for (int i = 0; i < 80; i++) for (int e = 0; e < 2; e++) { uint32_t a = 0x7000000 + e * 0x400 + i * 8; W16(a, C->memory.read<uint16_t>(0, a) | 0x2000); }
            Regs r = base_regs(0x11F00); both(r); frame(res, nullptr);
        }
    } },
    { "OBJ 8bpp extended palettes (mapped and unmapped)", [](Result &res) {
        setup(1, 21);
        for (int t = 0; t < 4; t++) {
            if (t == 2) { C->memory.writeVramCnt(5, 0x80); C->memory.writeVramCnt(8, 0x80); }
            rand_oam(0, 60, 1, 1); rand_oam(1, 60, 1, 1);
            Regs r = base_regs(0x80011F10 | (rn(4) << 20)); both(r); frame(res, nullptr);
        }
    } },
    { "OBJ affine and double size", [](Result &res) {
        setup(0, 22);
        for (int t = 0; t < 4; t++) {
            rand_oam(0, 100, 1, 1); rand_oam(1, 100, 1, 1);
            for (int i = 0; i < 100; i++) for (int e = 0; e < 2; e++) { uint32_t a = 0x7000000 + e * 0x400 + i * 8; W16(a, C->memory.read<uint16_t>(0, a) | 0x100 | (t & 1 ? 0x200 : 0)); }
            Regs r = base_regs(0x11F00 | (rn(2) << 4) | (rn(4) << 20)); both(r); frame(res, nullptr);
        }
    } },
    { "OBJ bitmap 1D (128/256) and 2D (128/256 wide), affine", [](Result &res) {
        setup(0, 23);
        for (int t = 0; t < 8; t++) {
            rand_oam(0, 90, 3, 1); rand_oam(1, 90, 3, 1);
            uint32_t dc = 0x11F00 | ((t & 1) << 6) | ((t & 2) ? 0x400000 : 0) | ((t & 4) ? 0x20 : 0);
            Regs r = base_regs(dc); both(r); frame(res, nullptr);
        }
    } },
    { "OBJ window (BIT(24) in the framebuffer), with BGs and OBJ", [](Result &res) {
        setup(0, 24);
        for (int t = 0; t < 4; t++) {
            rand_oam(0, 100, 7, 1); rand_oam(1, 100, 7, 1);
            Regs r = base_regs(0x19F00 | (rn(8) << 4)); r.winout = rnd(); r.winin = rnd(); both(r); frame(res, nullptr);
        }
    } },
    { "semi-transparent OBJ with BLDCNT (any mode, targets)", [](Result &res) {
        setup(0, 25);
        for (int t = 0; t < 6; t++) {
            rand_oam(0, 100, 9, 1); rand_oam(1, 100, 9, 1);
            Regs r = base_regs(0x11F00); r.bldcnt = rnd(); r.bldalpha = rnd(); r.bldy = rnd(); both(r); frame(res, nullptr);
        }
    } },
    { "OBJ priority ties with BGs and between sprites", [](Result &res) {
        setup(0, 26);
        for (int t = 0; t < 4; t++) {
            rand_oam(0, 128, 0, 1); rand_oam(1, 128, 0, 1);
            int p = rn(4);
            for (int i = 0; i < 128; i++) for (int e = 0; e < 2; e++) { uint32_t a = 0x7000000 + e * 0x400 + i * 8 + 4; W16(a, (C->memory.read<uint16_t>(0, a) & ~0xC00) | (p << 10)); }
            Regs r = base_regs(0x11F00); for (int i = 0; i < 4; i++) r.bgcnt[i] = (r.bgcnt[i] & ~3) | (rn(2) ? p : rn(4)); both(r); frame(res, nullptr);
        }
    } },
    { "128 sprites on one line", [](Result &res) {
        setup(0, 27);
        rand_oam(0, 128, 1, 1); rand_oam(1, 128, 1, 1);
        for (int i = 0; i < 128; i++) for (int e = 0; e < 2; e++) {
            uint32_t a = 0x7000000 + e * 0x400 + i * 8;
            W16(a, (C->memory.read<uint16_t>(0, a) & 0xFF00) | 60);
            W16(a + 2, (C->memory.read<uint16_t>(0, a + 2) & 0xFE00) | (i * 2));
        }
        Regs r = base_regs(0x11F00); both(r); frame(res, nullptr);
    } },
    { "OBJ mosaic (vertical), mosaic changes between frames", [](Result &res) {
        setup(0, 28);
        for (int t = 0; t < 4; t++) {
            rand_oam(0, 100, 1, 1); rand_oam(1, 100, 1, 1);
            for (int i = 0; i < 100; i++) for (int e = 0; e < 2; e++) { uint32_t a = 0x7000000 + e * 0x400 + i * 8; W16(a, C->memory.read<uint16_t>(0, a) | 0x1000); }
            Regs r = base_regs(0x11F00); r.mosaic = rnd(); both(r); frame(res, nullptr);
        }
    } },
    { "window 0 only, every WININ mask", [](Result &res) {
        setup(0, 29);
        rand_oam(0, 60, 0, 1); rand_oam(1, 60, 0, 1);
        for (int m = 0; m < 64; m += 1) {
            Regs r = base_regs(0x13F00); r.win0h = rnd(); r.win0v = rn(2) ? 0x20A0 : rnd(); r.winin = m | (rnd() & 0x3F00); r.winout = rnd() & 0x3F3F;
            r.bldcnt = rnd(); r.bldalpha = rnd(); r.bldy = rnd();
            both(r);
            Result tmp = { 0, 0, 0 };
            C->gpu2D[0].reloadRegisters(); C->gpu2D[1].reloadRegisters();
            for (int line = 0; line < 192; line += 3) for (int e = 0; e < 2; e++) {   /* every third line: 64 masks */
                C->gpu2D[e].updateWindows(line);
                int rr = C->gpu2D[e].g2dCheckLine(line, res.diff < 3, 0);
                if (rr >= 0) { tmp.lines++; tmp.diff += rr; }
            }
            res.diff += tmp.diff; res.lines += tmp.lines;
        }
    } },
    { "window 1 with X1 > X2 (inverted), outside mask", [](Result &res) {
        setup(0, 30);
        repeat(res, 6, [] { Regs r = base_regs(0x15F00); r.win1h = (uint16_t) ((rn(256) << 8) | rn(256)); r.win1v = rnd(); r.winin = rnd(); r.winout = rnd(); return r; });
    } },
    { "windows 0 + 1 + OBJ window + outside, with blending", [](Result &res) {
        setup(0, 31);
        for (int t = 0; t < 6; t++) {
            rand_oam(0, 100, 15, 1); rand_oam(1, 100, 15, 1);
            Regs r = base_regs(0x1FF00); rand_regs(r); r.dispcnt = (r.dispcnt & ~0x30000u) | 0x1F000 | 0x10000; both(r); frame(res, nullptr);
        }
    } },
    { "window vertical activation across the frame (WINV), mid-frame WINH writes", [](Result &res) {
        setup(0, 32);
        Regs r = base_regs(0x17F00); r.win0v = 0x1050; r.win1v = 0x8030; r.winin = 0x1F2A; r.winout = 0x0F15; both(r);
        frame(res, [](int line) { W16(0x4000040, (uint16_t) ((line << 8) | (255 - line))); W16(0x4001042, (uint16_t) (line * 0x101)); });
    } },
    { "BLDCNT alpha: first/second targets incl. backdrop and OBJ, EVA/EVB > 16", [](Result &res) {
        setup(0, 33);
        rand_oam(0, 80, 0, 1); rand_oam(1, 80, 0, 1);
        repeat(res, 8, [] { Regs r = base_regs(0x11F00 | rn(6)); r.bldcnt = 0x40 | (rnd() & 0x3F3F); r.bldalpha = rnd(); return r; });
    } },
    { "BLDCNT brighten, BLDY 0-31", [](Result &res) {
        setup(0, 34);
        rand_oam(0, 80, 8, 1); rand_oam(1, 80, 8, 1);
        repeat(res, 8, [] { Regs r = base_regs(0x11F00); r.bldcnt = 0x80 | (rnd() & 0x3F3F); r.bldy = rn(32); return r; });
    } },
    { "BLDCNT darken, BLDY 0-31", [](Result &res) {
        setup(0, 35);
        rand_oam(0, 80, 8, 1); rand_oam(1, 80, 8, 1);
        repeat(res, 8, [] { Regs r = base_regs(0x11F00); r.bldcnt = 0xC0 | (rnd() & 0x3F3F); r.bldy = rn(32); return r; });
    } },
    { "uniform brightness: every layer a first target (NSMB's bottom), OBJ of every kind, ext palettes on/off", [](Result &res) {
        setup(0, 46);
        for (int t = 0; t < 10; t++) {
            rand_oam(0, 100, 15, 1); rand_oam(1, 100, 15, 1);
            Regs r = base_regs(0x11F00 | rn(6) | ((t & 1) ? 0 : 0xC0000000u) | (rn(2) << 4) | (rn(4) << 20));
            r.bldcnt = (rn(2) ? 0x80 : 0xC0) | 0x3F | (rn(3) ? 0 : rnd() & 0x3F00); r.bldy = 1 + rn(16);
            both(r); frame(res, nullptr);
        }
    } },
    { "3D on BG0: mixed alpha, special 3D blend, BLDCNT all modes", [](Result &res) {
        setup(0, 36);
        fill_3d(0);
        rand_oam(0, 60, 9, 1);
        repeat(res, 10, [] { Regs r = base_regs(0x11F08 | rn(6)); r.bldcnt = rnd(); r.bldalpha = rnd(); r.bldy = rnd(); return r; });
    } },
    { "3D on BG0: opaque only, no blending (paint path with 3D words)", [](Result &res) {
        setup(0, 37);
        fill_3d(1);
        rand_oam(0, 60, 0, 1);
        repeat(res, 4, [] { Regs r = base_regs(0x11F08 | rn(6)); r.bldcnt = rnd() & 0x3F; return r; });
    } },
    { "display mode 0 (white), 2 (VRAM), 3 (FIFO: stale row) and back", [](Result &res) {
        setup(0, 38);
        rand_oam(0, 50, 7, 1);
        for (int m = 0; m < 4; m++) {
            Regs r = base_regs(0x9F00 | (m << 16) | (rn(4) << 18)); both(r); frame(res, nullptr);
            Regs q = base_regs(0x19F00); q.winout = rnd(); both(q); frame(res, nullptr);   /* stale BIT(24) after mode 0/3 */
        }
    } },
    { "master brightness up/down, factors 0-31, both engines", [](Result &res) {
        setup(0, 39);
        for (int t = 0; t < 8; t++) { Regs r = base_regs(0x10F00); r.mbright = (uint16_t) ((rn(4) << 14) | rn(32)); both(r); frame(res, nullptr); }
    } },
    { "forced blank bit (DISPCNT bit 7, ignored like NooDS)", [](Result &res) {
        setup(0, 40);
        repeat(res, 2, [] { Regs r = base_regs(0x10F80); return r; });
    } },
    { "BG enable/priority/scroll written mid-frame, BGX/BGY reload mid-frame", [](Result &res) {
        setup(0, 41);
        rand_oam(0, 60, 0, 1); rand_oam(1, 60, 0, 1);
        Regs r = base_regs(0x40011F05); both(r);
        frame(res, [](int line) {
            if (line % 7 == 0) W16(0x4000010, rnd());
            if (line % 11 == 0) W32(0x4000038, rn(0x40000));
            if (line % 13 == 0) W16(0x400100A, rnd());
            if (line % 17 == 0) W32(0x4000000, 0x40011F05 ^ (rn(16) << 8));
            if (line % 5 == 0) W16(0x5000000 + rn(0x400), rnd());   /* palette */
            if (line % 9 == 0) W16(0x7000000 + rn(0x400) * 2 % 0x400, rnd());   /* OAM: lists rebuilt */
        });
    } },
    { "overlapping VRAM banks (g2d declines: NooDS draws)", [](Result &res) {
        setup(2, 42);
        repeat(res, 1, [] { Regs r = base_regs(0x10F00); return r; });
    } },
};

extern "C" int v2d_ncases(void) { return (int) (sizeof cases / sizeof cases[0]); }

extern "C" int v2d_open(const char *rom)
{
    if (rom_flat_open(rom)) return -1;
    Settings::directBoot = 1;
    Settings::romInRam = 1;
    Settings::highRes3D = 0;
    Settings::ndsBios9Path = "./no-bios9.bin";
    Settings::ndsBios7Path = "./no-bios7.bin";
    Settings::ndsFirmPath = "./no-firmware.bin";
    Settings::gbaBiosPath = "./no-gba-bios.bin";
    C = new Core("/rom.nds");
    return C->error ? -2 : 0;
}

extern "C" const char *v2d_case(int id, long *diff, long *lines, long *fallback)
{
    Result res = { 0, 0, 0 };
    cases[id].run(res);
    *diff = res.diff; *lines = res.lines; *fallback = res.fallback;
    return cases[id].name;
}

/* one seeded random state: random VRAM, palettes, OAM, 3D, registers for both engines; nlines lines drawn */
extern "C" void v2d_random(uint32_t seed, int nlines, long *diff, long *lines, long *fallback)
{
    Result res = { 0, 0, 0 };
    rs = seed * 0x9E3779B9u + 7;
    if (seed % 16 == 0) fill_memory();                 /* memory refreshed every 16 states (it is slow) */
    else for (int k = 0; k < 64; k++) W32(0x6800000 + rn(0xA4000) * 4 % 0xA4000, rnd());
    vram_layout(rn(2));
    rand_oam(0, rn(129), 15, rn(4) != 0);
    rand_oam(1, rn(129), 15, rn(4) != 0);
    fill_3d(rn(3));
    for (int e = 0; e < 2; e++) { Regs r; rand_regs(r); apply(e, r); }
    C->gpu2D[0].reloadRegisters();
    C->gpu2D[1].reloadRegisters();
    int step = 192 / nlines;
    for (int line = 0; line < 192; line++) {
        for (int e = 0; e < 2; e++) {
            C->gpu2D[e].updateWindows(line);
            if (line % step) {
                /* the skip path's advance (g2d_skip_line) against NooDS's on the lines not compared */
                static g2d_engine copy;
                C->gpu2D[e].g2dSync();
                memcpy(&copy, C->gpu2D[e].g2dState(), sizeof copy);
                g2d_skip_line(&copy);
                C->gpu2D[e].drawScanlineNoods(line);
                for (int i = 0; i < 2; i++)
                    if (copy.ix[i] != C->gpu2D[e].readInternal(i) || copy.iy[i] != C->gpu2D[e].readInternal(2 + i)) res.diff++;
                continue;
            }
            int r = C->gpu2D[e].g2dCheckLine(line, res.diff < 3, seed);
            if (r < 0) res.fallback++;
            else { res.lines++; res.diff += r; }
        }
    }
    *diff = res.diff; *lines = res.lines; *fallback = res.fallback;
}

/* ---- v2d3: lines drawn late (Gpu2D::lineDue / g2dFlushAll) ----
 * One frame of both engines with a write of one kind between two lines' moments, drawn twice from the same state:
 * the lines due and drawn late (lineDue(line, false), the frame's end flush), and each line at its moment
 * (lineDue(line, true)). The two framebuffers must be the same: a write that does not flush the due lines first
 * shows up as differing pixels. */
static const char *const defer_kinds[] = { "none", "BG scroll", "palette", "VRAM (BG tiles and maps)", "OAM", "VRAMCNT",
                                           "BGX reload", "WINH", "BLDCNT", "DISPCNT", "MASTER_BRIGHT", "line not drawn",
                                           "WINV", "same-value writes", "VRAM (OBJ tiles)", "BGPA" };
static void defer_write(int kind, int line)
{
    switch (kind) {
    case 1: W16(0x4000010 + rn(4) * 4, rnd()); W16(0x4001012, rnd()); break;
    case 2: for (int k = 0; k < 8; k++) W16(0x5000000 + rn(0x400) * 2, rnd()); break;
    case 3: for (int k = 0; k < 64; k++) W32(0x6000000 + rn(0x20000) * 4, rnd()); for (int k = 0; k < 32; k++) W32(0x6200000 + rn(0x8000) * 4, rnd()); break;
    case 4: for (int k = 0; k < 16; k++) W16(0x7000000 + rn(0x400) * 2, rnd()); break;
    case 5: C->memory.writeVramCnt(rn(4), (uint8_t) (0x80 | (rnd() & 0x1F))); break;
    case 6: W32(0x4000028 + rn(2) * 0x10, rn(0x40000)); break;
    case 7: W16(0x4000040, rnd()); W16(0x4001042, rnd()); break;
    case 8: W16(0x4000050, rnd()); W16(0x4001050, rnd()); break;
    case 9: W32(0x4000000, 0x40011F00 | rn(6) | (rnd() & 0xE008)); break;
    case 10: W16(0x400006C, (uint16_t) ((rn(3) << 14) | rn(32))); W16(0x400106C, rnd()); break;
    case 12: W16(0x4000044, (uint16_t) (((line + 3) << 8) | (line + 40))); break;
    case 13: { uint16_t v = C->gpu2D[0].readBgCnt(1); W16(0x400000A, v); W16(0x4000052, C->gpu2D[0].readBldAlpha()); break; }
    case 14: for (int k = 0; k < 64; k++) W32(0x6400000 + rn(0x10000) * 4, rnd()); break;
    case 15: W16(0x4000020 + rn(2) * 0x10, rnd()); break;
    }
}
/* the frame; returns a hash of both framebuffers (and engine A's last raw line) */
static uint64_t defer_frame(int kind, uint32_t seed, int now)
{
    setup(seed & 1, seed);
    rs = seed * 7919u + 3;
    for (int e = 0; e < 2; e++) memset(C->gpu2D[e].getFramebuffer(), 0, 256 * 192 * 4);   /* (stale rows: the same) */
    fill_3d(0);
    rand_oam(0, 60, 15, 1); rand_oam(1, 60, 15, 1);
    Regs r = base_regs(0x40013F08 | rn(6) | (rn(2) ? 0x4000 : 0) | (rn(2) ? 0x8000 : 0));
    r.bldcnt = rnd(); r.bldalpha = rnd(); r.bldy = rnd(); r.win0h = rnd(); r.win0v = 0x20A0; r.win1h = rnd(); r.win1v = rnd();
    r.winin = rnd(); r.winout = rnd(); r.mbright = rn(3) ? 0 : rnd();
    for (int i = 0; i < 2; i++) { r.pa[i] = rparam(); r.pb[i] = rparam(); r.pc[i] = rparam(); r.pd[i] = rparam(); r.x[i] = rn(0x40000); r.y[i] = rn(0x40000); }
    both(r);
    for (int l = 0; l < 263; l++) { C->gpu2D[0].updateWindows(l); C->gpu2D[1].updateWindows(l); }   /* (window flags: the same) */
    C->gpu2D[0].reloadRegisters();
    C->gpu2D[1].reloadRegisters();
    for (int line = 0; line < 192; line++) {
        if (kind && line % 37 == 19) defer_write(kind, line);
        for (int e = 0; e < 2; e++) {
            C->gpu2D[e].updateWindows(line);
            if (kind == 11 && line % 29 == 7 && C->gpu2D[e].skipScanline(line)) continue;   /* a line not drawn */
            C->gpu2D[e].lineDue(line, now != 0);
        }
    }
    g2dFlushAll(C, G2D_FL_FRAME);
    uint64_t h = 1469598103934665603ull;
    for (int e = 0; e < 2; e++) {
        const uint32_t *fb = C->gpu2D[e].getFramebuffer();
        for (int i = 0; i < 256 * 192; i++) h = (h ^ fb[i]) * 1099511628211ull;
        for (int i = 0; i < 4; i++) h = (h ^ (uint32_t) C->gpu2D[e].readInternal(i)) * 1099511628211ull;
    }
    return h;
}
extern "C" int v2d_defer_nkinds(void) { return (int) (sizeof defer_kinds / sizeof defer_kinds[0]); }
/* 0 = the late and the at-the-moment frames agree; *name = the kind */
extern "C" int v2d_defer(int kind, uint32_t seed, const char **name)
{
    *name = defer_kinds[kind];
    uint64_t a = defer_frame(kind, seed, 0), b = defer_frame(kind, seed, 1);
    return a != b;
}

/* dec09-2dcache: compare g2d_batch_565 (both linear RGB565 and portrait-turned) pixel-for-pixel against
 * g2d_draw_line + g2d_row565 across NSMB-style, MKDS-style, Twinleaf-style, and random multi-line batches. */
extern "C" void v2d_batch565_check(long *diff, long *batches, long *lines)
{
    static uint32_t ref32[192][256];
    static uint16_t ref565[192][256], got565[192][256];
    static uint16_t turnbuf[256 * 240];
    static uint8_t dwin[192];
    long d = 0, nb = 0, nl = 0;

    for (unsigned s = 1; s <= 60; s++) {
        setup(s & 1, s * 31337u + 7);
        rs = s * 9973u + 11;
        fill_3d(s % 4 == 3 ? 5 : s % 3);   /* mix covering, translucent, sparse 3D; raster-census: and opaque covering
                                              * lines (pure 3D strips: g2d_turn8) */
        rand_oam(0, 64, 16, 1);
        int mode_pick = (int) (s % 4);
        uint32_t dc;
        if (mode_pick == 0) {
            /* NSMB-style: Mode 5, BG0=3D, BG1=text 8bpp ext, BG2/3=ext-tile identity, OBJ, BLDCNT 3F40 */
            dc = 0xC0011F0D;
        } else if (mode_pick == 1) {
            /* MKDS-style: Mode 0, BG0=3D, OBJ, WIN0+WIN1+OBJWIN, BLDCNT 0 */
            dc = 0x0001F108;
        } else if (mode_pick == 2) {
            /* 4bpp + 8bpp text + WIN0/WIN1 + OBJ */
            dc = 0x40017F00;
        } else {
            /* Mixed random paint-path state */
            dc = 0x40011F00 | (rn(2) ? 5 : 0) | (rn(2) ? 8 : 0) | (rn(2) ? 0xE000 : 0);
        }
        Regs r = base_regs(dc);
        if (s % 8 == 7) {   /* raster-census: Twinleaf-style, BG0 = 3D on top of BG3, no OBJ, no windows: pure 3D strips */
            r.dispcnt = 0x00010908;
            r.bgcnt[0] = (uint16_t) (r.bgcnt[0] & ~3); r.bgcnt[3] = (uint16_t) (r.bgcnt[3] | 3);
        }
        if (mode_pick == 0) {
            r.bgcnt[0] = 0x1700; r.bgcnt[1] = 0xF88B; r.bgcnt[2] = 0xB001; r.bgcnt[3] = 0xB40A;
            r.bldcnt = 0x3F40;
            for (int i = 0; i < 2; i++) { r.pa[i] = 256; r.pb[i] = 0; r.pc[i] = 0; r.pd[i] = 256; }
        } else if (mode_pick == 1) {
            r.bldcnt = 0; r.win0h = 0x10F0; r.win0v = 0x08B8; r.win1h = 0x20E0; r.win1v = 0x18A8;
            r.winin = (uint16_t) (rnd() & 0x3F3F); r.winout = (uint16_t) (rnd() & 0x3F3F);
        } else {
            r.bldcnt = 0;
            r.bgcnt[1] = (uint16_t) ((r.bgcnt[1] & ~0x80) | (rn(2) ? 0x80 : 0));
            r.bgcnt[2] = (uint16_t) ((r.bgcnt[2] & ~0x80) | ((dc & 7) == 5 ? 0 : (rn(2) ? 0x80 : 0)));
            r.bgcnt[3] = (uint16_t) ((r.bgcnt[3] & ~0x80) | ((dc & 7) == 5 ? 0 : (rn(2) ? 0x80 : 0)));
            for (int i = 0; i < 2; i++) { r.pa[i] = 256; r.pb[i] = 0; r.pc[i] = 0; r.pd[i] = 256; }
            r.win0h = rnd(); r.win0v = 0x10B0; r.win1h = rnd(); r.win1v = 0x20A0;
            r.winin = (uint16_t) (rnd() & 0x3F3F); r.winout = (uint16_t) (rnd() & 0x3F3F);
        }
        r.mbright = 0;
        for (int b = 0; b < 4; b++) { r.hofs[b] = (uint16_t) (rnd() & 0x1FF); r.vofs[b] = (uint16_t) (rnd() & 0x1FF); }
        both(r);
        for (int l = 0; l < 263; l++) C->gpu2D[0].updateWindows(l);
        C->gpu2D[0].reloadRegisters();
        for (int l = 0; l < 192; l++) {
            C->gpu2D[0].updateWindows(l);
            C->gpu2D[0].g2dSync();
            g2d_engine *e = C->gpu2D[0].g2dState();
            dwin[l] = (uint8_t) (e->winvflag[0] | (e->winvflag[1] << 1));
        }

        int y_from = (s % 3 == 0) ? (int) (rn(40) * 2) : 0;
        int n = (s % 3 == 0) ? (int) ((4 + rn(40)) * 2) : 192;
        if (y_from + n > 192) n = (192 - y_from) & ~1;

        /* Reference: per-line g2d_draw_line + g2d_row565 */
        C->gpu2D[0].reloadRegisters();
        C->gpu2D[0].g2dSync();
        g2d_engine ref_e = *C->gpu2D[0].g2dState();
        g2d_engine bat_e = ref_e;
        for (int y = y_from; y < y_from + n; y++) {
            ref_e.winvflag[0] = dwin[y] & 1;
            ref_e.winvflag[1] = (dwin[y] >> 1) & 1;
            ref_e.fbflag24 = 0;
            ref_e.allow_direct3d = 1;
            int rr = g2d_draw_line(&ref_e, y, ref32[y], nullptr);
            ref_e.allow_direct3d = 0;
            if (!rr) { n = 0; break; }
            const uint32_t *src = (rr == 3) ? ref_e.direct_row : ref32[y];
            g2d_row565(src, ref565[y]);
        }
        if (!n) continue;

        /* Test linear RGB565 output */
        g2d_batch_out bout = {};
        uint32_t d3now[6] = {};
        bout.fb565 = &got565[0][0];
        bout.due_win = dwin;
        bout.d3_now = d3now;
        int ok = g2d_batch_565(&bat_e, y_from, n, &bout);
        if (!ok) continue;
        nb++;
        nl += n;
        for (int y = y_from; y < y_from + n; y++)
            for (int x = 0; x < 256; x++)
                if (got565[y][x] != ref565[y][x]) {
                    if (d < 5) fprintf(stderr, "batch565 lin diff s=%u mode=%d y=%d x=%d got=%04X ref=%04X\n",
                                       s, mode_pick, y, x, got565[y][x], ref565[y][x]);
                    d++;
                }
        if (bat_e.ix[0] != ref_e.ix[0] || bat_e.ix[1] != ref_e.ix[1] ||
            bat_e.iy[0] != ref_e.iy[0] || bat_e.iy[1] != ref_e.iy[1]) d += 1000;

        /* Test portrait-turned output on the same state (including odd mid-frame splits via held565) */
        bat_e = *C->gpu2D[0].g2dState();
        g2d_fast_clear_held(&bat_e);
        memset(turnbuf, 0x5A, sizeof turnbuf);
        g2d_batch_out tout = {};
        tout.turn_at = turnbuf + 215;   /* pitch=240, y=0 at col+215, y=191 at col+24 (4-byte aligned at y=1!) */
        tout.turn_pitch_bytes = 240 * 2;
        tout.due_win = dwin;
        tout.d3_now = d3now;
        int ok2;
        const int turn8_was = g2d_turn8_on;
        g2d_turn8_on = 1;   /* raster-census: the turned batch with the 8-line turn; the referee below without */
        if ((s & 1) && n >= 16) {
            int split = (n / 3) | 1;   /* odd split inside [y_from .. y_from + n) */
            ok2 = g2d_batch_565(&bat_e, y_from, split, &tout);
            {   /* another engine instance of the same engine number (a second core) batches in between: the held
                 * even row belongs to bat_e, not to a static shared by the instances (out565 suite crash) */
                static uint16_t otherbuf[240 * 256];
                g2d_engine other = bat_e;
                g2d_batch_out oout = tout;
                oout.turn_at = otherbuf + 215;
                g2d_batch_565(&other, y_from, 2, &oout);
            }
            ok2 = ok2 && g2d_batch_565(&bat_e, y_from + split, n - split, &tout);
        } else {
            ok2 = g2d_batch_565(&bat_e, y_from, n, &tout);
        }
        g2d_turn8_on = turn8_was;
        g2d_fast_clear_held(&bat_e);
        if (!ok2) { d++; continue; }
        {   /* raster-census: the same batch with the 2-line turn only (g2d_turn8_on = 0, the referee): equal words */
            static uint16_t refbuf[240 * 256];
            g2d_engine r8 = *C->gpu2D[0].g2dState();
            g2d_fast_clear_held(&r8);
            memset(refbuf, 0x5A, sizeof refbuf);
            g2d_batch_out rout = tout;
            rout.turn_at = refbuf + 215;
            g2d_turn8_on = 0;
            int ok3 = g2d_batch_565(&r8, y_from, n, &rout);
            g2d_turn8_on = turn8_was;
            g2d_fast_clear_held(&r8);
            if (!ok3 || memcmp(refbuf, turnbuf, sizeof refbuf)) {
                if (d < 5) fprintf(stderr, "batch565 turn8 differs from the 2-line turn s=%u\n", s);
                d++;
            }
        }
        for (int y = y_from; y < y_from + n; y++)
            for (int x = 0; x < 256; x++) {
                uint16_t px = tout.turn_at[x * 240 - y];
                if (px != ref565[y][x]) {
                    if (d < 5) fprintf(stderr, "batch565 turn diff s=%u mode=%d y=%d x=%d got=%04X ref=%04X\n",
                                       s, mode_pick, y, x, px, ref565[y][x]);
                    d++;
                }
            }
    }
    *diff = d; *batches = nb; *lines = nl;
}

/* Issue #101 (T13): helpers for the shipped 2D strip-path fuzzer (V2DPaletteTest::fuzz below). */
static void fuzz_vram_layout(int kind)
{
    /* Each valid layout (0..4) maps disjoint banks to both Engine A and Engine B so g2d_batch_565 accepts it.
     * Layout 5 intentionally overlaps banks on both engines (A+B on engABg, C+H on engBBg, D+I on engBObj) to
     * confirm that overlapping VRAM configurations are declined. */
    static const uint8_t lay[6][9] = {
        { 0x81, 0x89, 0x91, 0x99, 0x82, 0x84, 0x8C, 0x81, 0x82 },   /* 0: 512 KB A BG, E A OBJ, F/G A ext, H/I B */
        { 0x81, 0x82, 0x84, 0x84, 0x84, 0x85, 0x00, 0x82, 0x83 },   /* 1: 128 KB A BG/OBJ, C/D B, ext palettes */
        { 0x00, 0x00, 0x00, 0x00, 0x82, 0x81, 0x89, 0x81, 0x82 },   /* 2: 32 KB A BG (F+G), 64 KB A OBJ (E), 32 KB B BG (H), 16 KB B OBJ (I) */
        { 0x89, 0x00, 0x00, 0x00, 0x00, 0x81, 0x8A, 0x81, 0x81 },   /* 3: sparse / partially unmapped banks (gaps in A BG/OBJ, H+I B BG, no B OBJ) */
        { 0x81, 0x89, 0x84, 0x84, 0x82, 0x84, 0x8C, 0x82, 0x83 },   /* 4: 256 KB A BG, E A OBJ, C/D B BG/OBJ, ext palettes on A and B */
        { 0x81, 0x81, 0x84, 0x84, 0x84, 0x85, 0x00, 0x81, 0x82 },   /* 5: overlapping banks on both A and B (must decline) */
    };
    for (int i = 0; i < 9; i++) C->memory.writeVramCnt(i, lay[kind][i]);
}

static void fuzz_rand_oam(int e, int n, int bitmap_only, int allow_semi)
{
    uint32_t base = 0x7000000 + e * 0x400;
    for (int i = 0; i < 128; i++) {
        uint16_t a0 = rnd(), a1 = rnd(), a2 = rnd();
        if (i >= n) {
            a0 = 0x200;   /* disabled */
        } else if (bitmap_only) {
            uint32_t mode = rn(3) ? 0 : (rn(2) ? 1 : 3);
            a0 = (a0 & ~0x0F00u) | (mode << 8) | (3u << 10);   /* type 3 = bitmap */
            a0 = (a0 & ~0xC000u) | ((uint32_t) rn(3) << 14);
            a0 = (a0 & 0xFF00u) | rn(192);
            a1 = (a1 & 0xFE00u) | (uint16_t) ((rn(300) - 40) & 0x1FF);
            if ((a2 & 0xF000u) == 0) a2 |= (uint16_t) ((1 + rn(15)) << 12);   /* non-zero bitmap alpha */
        } else {
            uint32_t type = rn(4);   /* normal, semi-transparent, OBJ window, bitmap */
            if (type == 1 && !allow_semi) type = 0;
            uint32_t mode = rn(4);
            if (mode == 2) mode = 0;
            a0 = (a0 & ~0x0F00u) | (mode << 8) | (type << 10);
            if (rn(8)) a0 = (a0 & ~0xC000u) | ((uint32_t) rn(3) << 14);
            a0 = (a0 & 0xFF00u) | rn(192);
            a1 = (a1 & 0xFE00u) | (uint16_t) ((rn(300) - 40) & 0x1FF);
        }
        W16(base + i * 8, a0);
        W16(base + i * 8 + 2, a1);
        W16(base + i * 8 + 4, a2);
        W16(base + i * 8 + 6, (uint16_t) rparam());   /* affine matrix params (128 params across 32 matrices) */
    }
}

/* Synthetic r3df output, with no dependency on a game's choice of textures or the
 * producer's eligibility checks. Feed identical pixels to both paths. */
struct V2DPaletteTest {
    // Modes 5, 6 and 7 are 0, 1 and 2 with the picture in the target already, as the raster leaves it (EXP-0113,
    // r3df_lcd.h); in mode 8 it went to another target, so that nothing may be left out.
    static int run(int mode) {
        const int sent = mode < 5 ? 0 : mode == 8 ? 2 : 1;
        if (sent) mode = sent == 2 ? 1 : mode - 5;
        setup(1, 12345);
        Regs r = base_regs(0x10908);
        r.bgcnt[0] = 0;
        r.bgcnt[3] = 3;
        r.bldcnt = r.mbright = 0;
        if (mode == 2) { // masked BG0, including an odd split in the window
            r.dispcnt |= BIT(13);
            r.win0h = 0x177F;
            r.winin = 8;
            r.winout = 9;
        }
        both(r);
        C->gpu2D[0].g2dSync();
        Gpu3DRenderer &gpu = C->gpu3DRenderer;
        static uint32_t rgba[256 * 192];
        static uint16_t got[256 * 240], ref[256 * 240];
        uint32_t *layer = gpu.framebuffer[0], *pal = layer + R3DF_PALETTE_OFFSET;
        r3df_out_reset(&gpu.fastOut);
        for (int i = 0; i < 1024; i++)
            pal[i] = BIT(26) | ((i == 0 ? 0 : i == 1 ? 39 : 63) << 18) | rn(1 << 18);
        uint8_t win[192];
        for (int y = 0; y < 192; y++) {
            win[y] = y > 28 && y < 99;
            int cov = y % 21 == 0 ? 1 : y % 19 == 0 ? 2 : 3;
            gpu.fastOut.cov[y] = cov;
            for (int x = 0; x < 256; x += 2) {
                unsigned a = x == 36 && cov < 3 ? cov - 1 : 2 + rn(1022);
                unsigned b = x == 100 ? 1023 : 2 + rn(1022);
                layer[y * 128 + x / 2] = a | (b << 16);
                rgba[y * 256 + x] = pal[a];
                rgba[y * 256 + x + 1] = pal[b];
            }
        }
        gpu.fastOut.palette = 1;
        if (mode == 3) {
            // Only the 126 bytes of 3D registers are part of a saved state.
#ifdef __arm__
            FILE *file = fopen("build/tests/v2d-arm-registers.bin", "w+b");
#else
            FILE *file = fopen("build/tests/v2d-host-registers.bin", "w+b");
#endif
            if (!file) return 0;
            gpu.saveState(file);
            int ok = ftell(file) == 126 && gpu.packedLayer();
            rewind(file);
            gpu.loadState(file);
            ok &= ftell(file) == 126 && !ferror(file);
            fclose(file);
            ok &= !gpu.packedLayer() && !memcmp(layer, rgba, sizeof rgba);
            r3df_out_reset(&gpu.fastOut);
            return ok;
        }
        if (mode == 4) {
            // Exact drawing can touch both 71 and 72. All other rows must survive.
            int old = gpu.modeOverride;
            gpu.modeOverride = R3D_MODE_EXACT;
            gpu.drawScanline(72);
            gpu.modeOverride = old;
            int ok = !gpu.packedLayer() && !memcmp(layer, rgba, 71 * 1024) &&
                !memcmp(layer + 73 * 256, rgba + 73 * 256, (192 - 73) * 1024);
            r3df_out_reset(&gpu.fastOut);
            return ok;
        }
        g2d_engine e = *C->gpu2D[0].g2dState();
        g2d_batch_out out = {};
        out.due_win = win;
        out.turn_pitch_bytes = 480;
        if (mode) out.turn_at = got + 215;
        else out.fb565 = got;
        memset(got, 0xA5, sizeof got);
        memset(ref, 0xA5, sizeof ref);
        static uint16_t other[256 * 240];
        const uint32_t strips = r3df_lcd.strips;
        if (sent) {
            r3df_lcd.sent = sent == 2 ? other : mode ? out.turn_at : out.fb565;
            r3df_lcd.dx = mode ? 240 : 1;
            r3df_lcd.dy = mode ? -1 : 256;
            r3df_lcd.lutless = 1024;
            for (int i = 0; sent == 1 && i < 256 * 192; i++)
                r3df_lcd.sent[(i & 255) * r3df_lcd.dx + (i >> 8) * r3df_lcd.dy] = r3df_lcd_565(rgba[i]);
        }
        uint32_t before = g2d_turn8_calls;
        int split = mode == 1 ? 192 : 65;
        int ok = g2d_batch_565_layer(&e, 0, split, &out, gpu.packedLayer());
        if (split < 192) ok &= g2d_batch_565_layer(&e, split, 192 - split, &out, gpu.packedLayer());
        if (mode == 1 && sent != 1 && g2d_turn8_calls == before) ok = 0;
        if ((sent == 1) != (r3df_lcd.strips != strips)) ok = 0;
        r3df_lcd.sent = nullptr;
        r3df_lcd.lutless = 0;

        // Capture via getLine must still see the full RGBA layer after a mixed batch.
        if (!gpu.packedLayer() || memcmp(gpu.getLine(99), rgba + 99*256, 1024) ||
            gpu.packedLayer() || memcmp(gpu.colorLayer(), rgba, sizeof rgba)) ok = 0;
        r3df_out_reset(&gpu.fastOut);
        e = *C->gpu2D[0].g2dState();
        if (mode) out.turn_at = ref + 215;
        else out.fb565 = ref;
        return ok && g2d_batch_565(&e, 0, 192, &out) && !memcmp(got, ref, sizeof got);
    }

    static void pack_3d(Gpu3DRenderer &gpu, const uint32_t *pal_src, const uint32_t *idx_src, const uint8_t *cov_src) {
        r3df_out_reset(&gpu.fastOut);
        uint32_t *layer = gpu.framebuffer[0], *pal = layer + R3DF_PALETTE_OFFSET;
        memcpy(pal, pal_src, 1024 * sizeof(uint32_t));
        memcpy(layer, idx_src, 192 * 128 * sizeof(uint32_t));
        memcpy(gpu.fastOut.cov, cov_src, 192);
        gpu.fastOut.palette = 1;
    }

    static void fuzz(int nseeds, long *diff, long *batches, long *lines, long *eng_b_batches, long lay_batches[6]) {
        static uint32_t ref32[192][256];
        static uint16_t ref565[192][256];
        static uint16_t lin_raw[(192 + 2) * 256];
        static uint16_t turn_raw[256 * 240 + 512];
        static uint8_t dwin[192];
        static uint32_t pk_pal[1024], pk_idx[192 * 128];
        static uint8_t pk_cov[192];
        long d = 0, nb = 0, nl = 0, nbb = 0;
        for (int i = 0; i < 6; i++) lay_batches[i] = 0;

        for (int s = 1; s <= nseeds; s++) {
            rs = (uint32_t) s * 2654435761u + 17u;
            int lay = (s % 19 == 0) ? 5 : (int) rn(5);
            int eng = (int) (rn(2));
            fill_memory();
            fuzz_vram_layout(lay);
            int nobj = 20 + (int) rn(100);
            int bmp_only = (s % 5 == 0);
            int allow_semi = (s % 3 == 0);
            fuzz_rand_oam(eng, nobj, bmp_only, allow_semi);

            int use_packed = (eng == 0 && (s % 4 == 0));
            Gpu3DRenderer &gpu = C->gpu3DRenderer;
            r3df_out_reset(&gpu.fastOut);
            if (use_packed) {
                uint32_t *fb = gpu.framebuffer[0];
                for (int i = 0; i < 1024; i++) {
                    uint32_t al = (i == 0) ? 0u : (i == 1) ? (1u + rn(62)) : 63u;
                    pk_pal[i] = BIT(26) | (al << 18) | (rnd() & 0x3FFFFu);
                }
                for (int y = 0; y < 192; y++) {
                    int cov = (y % 11 == 0) ? 1 : (y % 7 == 0) ? 2 : 3;
                    pk_cov[y] = (uint8_t) cov;
                    gpu.fastOut.cov[y] = (uint8_t) cov;
                    for (int x = 0; x < 256; x += 2) {
                        unsigned a = (cov == 1 && rn(16) == 0) ? 0u : (cov == 2 && rn(16) == 0) ? 1u : (2u + rn(1022));
                        unsigned b = (cov == 1 && rn(16) == 0) ? 0u : (cov == 2 && rn(16) == 0) ? 1u : (2u + rn(1022));
                        pk_idx[y * 128 + x / 2] = a | (b << 16);
                        fb[y * 256 + x] = pk_pal[a];
                        fb[y * 256 + x + 1] = pk_pal[b];
                    }
                }
            } else {
                static const int k3d[5] = { 0, 1, 3, 4, 5 };
                fill_3d(k3d[rn(5)]);
                if (rn(2)) set_cov();
            }

            Regs r;
            zero_regs(r);
            uint32_t bgmode = (s % 23 == 0) ? (6u + rn(2)) : (rn(3) ? (rn(2) ? 0u : 5u) : rn(6));
            uint32_t dispmode = (s % 29 == 0) ? rn(4) : 1u;
            uint32_t dc = (dispmode << 16) | bgmode | (rn(2) ? BIT(4) : 0u) | (rn(2) ? BIT(30) : 0u) | (rn(2) ? BIT(31) : 0u);
            dc |= (rnd() & 0x1F00u);                        /* random BG0-3 + OBJ enables */
            if ((dc & 0x1F00u) == 0) dc |= 0x1F00u;
            if (eng == 0 && rn(2)) dc |= BIT(3) | BIT(8);   /* 3D on BG0 */
            if (rn(2)) dc |= (rnd() & 0xE000u);             /* windows on in half */
            r.dispcnt = dc;
            for (int b = 0; b < 4; b++) {
                r.bgcnt[b] = (uint16_t) rnd();
                if (rn(4)) r.bgcnt[b] &= ~BIT(6);           /* mosaic off in 3/4 of BGs */
                r.hofs[b] = (uint16_t) (rnd() & 0x1FF);
                r.vofs[b] = (uint16_t) (rnd() & 0x1FF);
            }
            for (int i = 0; i < 2; i++) {
                if (rn(3)) { r.pa[i] = 0x100; r.pb[i] = 0; r.pc[i] = 0; r.pd[i] = 0x100; }
                else { r.pa[i] = rparam(); r.pb[i] = rparam(); r.pc[i] = rparam(); r.pd[i] = rparam(); }
                r.x[i] = rn(2) ? (int32_t) (rn(0x40000) - 0x20000) : (int32_t) rnd();
                r.y[i] = rn(2) ? (int32_t) (rn(0x40000) - 0x20000) : (int32_t) rnd();
            }
            r.win0h = (uint16_t) rnd(); r.win1h = (uint16_t) rnd();
            r.win0v = (uint16_t) rnd(); r.win1v = (uint16_t) rnd();
            r.winin = (uint16_t) (rnd() & 0x3F3F);
            r.winout = (uint16_t) (rnd() & 0x3F3F);
            r.mosaic = rn(3) ? 0 : (uint16_t) rnd();
            int bld_pick = (int) rn(6);
            if (bld_pick < 3) r.bldcnt = 0;
            else if (bld_pick == 3) r.bldcnt = 0x3F40;      /* 3D alpha over all second targets */
            else r.bldcnt = (uint16_t) (rnd() & 0x3FFF);
            r.bldalpha = (uint16_t) rnd();
            r.bldy = (uint16_t) rnd();
            r.mbright = rn(4) ? 0 : (uint16_t) ((rn(3) << 14) | rn(20));

            apply(eng, r);
            for (int l = 0; l < 263; l++) C->gpu2D[eng].updateWindows(l);
            C->gpu2D[eng].reloadRegisters();
            for (int l = 0; l < 192; l++) {
                C->gpu2D[eng].updateWindows(l);
                C->gpu2D[eng].g2dSync();
                g2d_engine *e = C->gpu2D[eng].g2dState();
                dwin[l] = (uint8_t) (e->winvflag[0] | (e->winvflag[1] << 1));
            }

            int y_from = (s % 3 == 0) ? 0 : (int) rn(160);
            int n = (s % 3 == 0) ? 192 : (1 + (int) rn((uint32_t) (192 - y_from)));
            int ty0 = y_from & ~1;
            int tn = ((y_from + n) - ty0) & ~1;

            /* Reference for linear [y_from, y_from + n) starting from start_e (on unpacked gpu.framebuffer[0]) */
            C->gpu2D[eng].reloadRegisters();
            C->gpu2D[eng].g2dSync();
            g2d_engine start_e = *C->gpu2D[eng].g2dState();
            g2d_engine ref_e = start_e;
            int ref_ok = 1;
            for (int y = y_from; y < y_from + n; y++) {
                ref_e.winvflag[0] = dwin[y] & 1;
                ref_e.winvflag[1] = (dwin[y] >> 1) & 1;
                ref_e.fbflag24 = 0;
                ref_e.allow_direct3d = 1;
                int rr = g2d_draw_line(&ref_e, y, ref32[y], nullptr);
                ref_e.allow_direct3d = 0;
                if (!rr) { ref_ok = 0; break; }
                const uint32_t *src = (rr == 3) ? ref_e.direct_row : ref32[y];
                g2d_row565(src, ref565[y]);
            }
            /* Reference for turned [ty0, ty0 + tn) starting from start_e (only needed if range differs) */
            static uint16_t tref565[192][256];
            g2d_engine tref_e = start_e;
            int tref_ok = ref_ok;
            if (ref_ok && tn >= 2) {
                if (ty0 == y_from && tn == n) {
                    tref_e = ref_e;
                    memcpy(&tref565[ty0][0], &ref565[ty0][0], (size_t) tn * 256 * sizeof(uint16_t));
                } else {
                    for (int y = ty0; y < ty0 + tn; y++) {
                        tref_e.winvflag[0] = dwin[y] & 1;
                        tref_e.winvflag[1] = (dwin[y] >> 1) & 1;
                        tref_e.fbflag24 = 0;
                        tref_e.allow_direct3d = 1;
                        int rr = g2d_draw_line(&tref_e, y, ref32[y], nullptr);
                        tref_e.allow_direct3d = 0;
                        if (!rr) { tref_ok = 0; break; }
                        const uint32_t *src = (rr == 3) ? tref_e.direct_row : ref32[y];
                        g2d_row565(src, tref565[y]);
                    }
                }
            }

            /* Linear output in 1..4 random pieces, with guard bands before line 0 and after line 191 */
            if (use_packed) pack_3d(gpu, pk_pal, pk_idx, pk_cov);
            g2d_engine bat_e = start_e;
            g2d_fast_clear_held(&bat_e);
            for (int i = 0; i < (192 + 2) * 256; i++) lin_raw[i] = 0xCAFEu;
            uint16_t *fb565 = lin_raw + 256;
            uint32_t d3now[6] = {};
            g2d_batch_out bout = {};
            bout.fb565 = fb565;
            bout.due_win = dwin;
            bout.d3_now = d3now;
            int npieces = 1 + (int) rn(4);
            int pos = y_from, end = y_from + n, lin_ok = 1;
            for (int p = 0; p < npieces && pos < end; p++) {
                int rem = end - pos;
                int take = (p == npieces - 1 || rem <= 1) ? rem : (1 + (int) rn((uint32_t) (rem - 1)));
                uint32_t *pk = use_packed ? gpu.packedLayer() : nullptr;
                if (!g2d_batch_565_layer(&bat_e, pos, take, &bout, pk)) { lin_ok = 0; break; }
                pos += take;
            }
            for (int i = 0; i < 256; i++) {
                if (lin_raw[i] != 0xCAFEu || lin_raw[(192 + 1) * 256 + i] != 0xCAFEu) {
                    if (d < 5) fprintf(stderr, "batch565 fuzz lin guard corrupt s=%d eng=%d i=%d\n", s, eng, i);
                    d++;
                }
            }
            if (!lin_ok && pos > y_from && ref_ok) {
                for (int y = y_from; y < pos; y++) {
                    for (int x = 0; x < 256; x++) {
                        if (fb565[y * 256 + x] != ref565[y][x]) {
                            if (d < 5) fprintf(stderr, "batch565 fuzz partial lin diff s=%d eng=%d dc=%08X y=%d x=%d got=%04X ref=%04X\n",
                                               s, eng, dc, y, x, fb565[y * 256 + x], ref565[y][x]);
                            d++;
                        }
                    }
                }
            }
            if (lin_ok) {
                if (!ref_ok) {
                    if (d < 5) fprintf(stderr, "batch565 fuzz accepted overlapping/invalid batch s=%d lay=%d\n", s, lay);
                    d++;
                } else {
                    nb++;
                    nl += n;
                    if (eng == 1) nbb++;
                    lay_batches[lay]++;
                    for (int y = 0; y < 192; y++) {
                        for (int x = 0; x < 256; x++) {
                            uint16_t want = (y >= y_from && y < end) ? ref565[y][x] : 0xCAFEu;
                            if (fb565[y * 256 + x] != want) {
                                if (d < 5) fprintf(stderr, "batch565 fuzz lin diff s=%d eng=%d dc=%08X y=%d x=%d got=%04X ref=%04X\n",
                                                   s, eng, dc, y, x, fb565[y * 256 + x], want);
                                d++;
                            }
                        }
                    }
                    if (bat_e.ix[0] != ref_e.ix[0] || bat_e.ix[1] != ref_e.ix[1] ||
                        bat_e.iy[0] != ref_e.iy[0] || bat_e.iy[1] != ref_e.iy[1]) {
                        if (d < 5) fprintf(stderr, "batch565 fuzz lin affine diff s=%d eng=%d\n", s, eng);
                        d++;
                    }
                    /* Re-run with d3_was = d3now (same 2D state, exercising g2d_f_d3_is_full via d3_was) */
                    if ((s & 1) && (d3now[0] | d3now[1] | d3now[2] | d3now[3] | d3now[4] | d3now[5])) {
                        if (use_packed) pack_3d(gpu, pk_pal, pk_idx, pk_cov);
                        g2d_engine again_e = start_e;
                        g2d_fast_clear_held(&again_e);
                        for (int i = 0; i < (192 + 2) * 256; i++) lin_raw[i] = 0xCAFEu;
                        uint32_t d3now2[6] = {}, d3again = 0;
                        g2d_batch_out bout2 = {};
                        bout2.fb565 = fb565;
                        bout2.due_win = dwin;
                        bout2.d3_was = d3now;
                        bout2.d3_now = d3now2;
                        bout2.d3_again_cnt = &d3again;
                        uint32_t *pk = use_packed ? gpu.packedLayer() : nullptr;
                        if (!g2d_batch_565_layer(&again_e, y_from, n, &bout2, pk)) {
                            if (d < 5) fprintf(stderr, "batch565 fuzz d3_was declined s=%d eng=%d\n", s, eng);
                            d++;
                        } else {
                            for (int y = y_from; y < end; y++) {
                                for (int x = 0; x < 256; x++) {
                                    if (fb565[y * 256 + x] != ref565[y][x]) {
                                        if (d < 5) fprintf(stderr, "batch565 fuzz d3_was diff s=%d eng=%d y=%d x=%d got=%04X ref=%04X\n",
                                                           s, eng, y, x, fb565[y * 256 + x], ref565[y][x]);
                                        d++;
                                    }
                                }
                            }
                        }
                    }
                    if (!use_packed && (nb % 4 == 1)) {
                        for (int y = 192; y < 263; y++) C->gpu2D[eng].updateWindows(y);
                        C->gpu2D[eng].reloadRegisters();
                        for (int y = 0; y < y_from; y++) C->gpu2D[eng].updateWindows(y);
                        for (int y = y_from; y < end; y++) {
                            C->gpu2D[eng].updateWindows(y);
                            int nd = C->gpu2D[eng].g2dCheckLine(y, d < 3, 0);
                            if (nd != 0) {
                                if (d < 5) fprintf(stderr, "batch565 fuzz NooDS diff s=%d eng=%d y=%d nd=%d\n", s, eng, y, nd);
                                d += (nd < 0) ? 1 : nd;
                            }
                        }
                    }
                }
            }

            /* Portrait-turned output in 1..4 random pieces (including odd splits exercising held565) */
            if (lin_ok && tref_ok && tn >= 2) {
                if (use_packed) pack_3d(gpu, pk_pal, pk_idx, pk_cov);
                bat_e = start_e;
                g2d_fast_clear_held(&bat_e);
                for (int i = 0; i < 256 * 240 + 512; i++) turn_raw[i] = 0x5A5Au;
                uint16_t *tbase = turn_raw + 256;
                uint32_t td3now[6] = {};
                g2d_batch_out tout = {};
                tout.turn_at = tbase + 215;
                tout.turn_pitch_bytes = 240 * 2;
                tout.due_win = dwin;
                tout.d3_now = td3now;
                if (s & 1) tout.d3_was = d3now;
                int tpos = ty0, tend = ty0 + tn, turn_ok = 1;
                int tpieces = 1 + (int) rn(4);
                for (int p = 0; p < tpieces && tpos < tend; p++) {
                    int rem = tend - tpos;
                    int take = (p == tpieces - 1 || rem <= 1) ? rem : (1 + (int) rn((uint32_t) (rem - 1)));
                    uint32_t *pk = use_packed ? gpu.packedLayer() : nullptr;
                    if (!g2d_batch_565_layer(&bat_e, tpos, take, &tout, pk)) { turn_ok = 0; break; }
                    tpos += take;
                }
                g2d_fast_clear_held(&bat_e);
                for (int i = 0; i < 256; i++) {
                    if (turn_raw[i] != 0x5A5Au || turn_raw[256 + 256 * 240 + i] != 0x5A5Au) {
                        if (d < 5) fprintf(stderr, "batch565 fuzz turn guard corrupt s=%d eng=%d i=%d\n", s, eng, i);
                        d++;
                    }
                }
                if (!turn_ok) {
                    if (d < 5) fprintf(stderr, "batch565 fuzz turn declined accepted linear batch s=%d eng=%d\n", s, eng);
                    d++;
                } else {
                    for (int x = 0; x < 256; x++) {
                        for (int coly = 0; coly < 240; coly++) {
                            int y = 215 - coly;
                            uint16_t want = (y >= ty0 && y < tend) ? tref565[y][x] : 0x5A5Au;
                            uint16_t got = tbase[x * 240 + coly];
                            if (got != want) {
                                if (d < 5) fprintf(stderr, "batch565 fuzz turn diff s=%d eng=%d y=%d x=%d got=%04X ref=%04X\n",
                                                   s, eng, y, x, got, want);
                                d++;
                            }
                        }
                    }
                    if (bat_e.ix[0] != tref_e.ix[0] || bat_e.ix[1] != tref_e.ix[1] ||
                        bat_e.iy[0] != tref_e.iy[0] || bat_e.iy[1] != tref_e.iy[1]) {
                        if (d < 5) fprintf(stderr, "batch565 fuzz turn affine diff s=%d eng=%d\n", s, eng);
                        d++;
                    }
                }
            }
            if (use_packed) r3df_out_reset(&gpu.fastOut);
        }
        *diff = d;
        *batches = nb;
        *lines = nl;
        *eng_b_batches = nbb;
    }
};

extern "C" int v2d_palette(int mode) { return V2DPaletteTest::run(mode); }
extern "C" void v2d_batch565_fuzz(int nseeds, long *diff, long *batches, long *lines, long *eng_b_batches, long lay_batches[6])
{
    V2DPaletteTest::fuzz(nseeds, diff, batches, lines, eng_b_batches, lay_batches);
}
