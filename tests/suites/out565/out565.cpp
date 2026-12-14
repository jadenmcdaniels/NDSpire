/* out565 (draw5, DEVNOTES "The picture as RGB565"): the shown screens handed over as RGB565 (Gpu::out565) against the
 * framebuffers. Two cores boot rockwrestler.nds side by side: A hands out its framebuffers as before, C its screens
 * as RGB565, as pictures and, every other scenario, through the strip sink. Both get the same video memory (random
 * tiles, maps, bitmaps, palettes, extended palettes, sprites) and the same writes at the same scheduler events, in
 * mid-frame and at every line: the 2D registers of both engines (display and BG modes, scroll, the affine parameters
 * and reference points, windows, mosaic, blending, master brightness), palette and OAM words, VRAM bytes, VRAM bank
 * mappings, immediate and H-blank DMAs into BG and OBJ VRAM, display captures, POWCNT1's swap, the frontend's shown
 * screens and frameskip. At every frame end C's picture of each screen must be A's framebuffer converted with the
 * frontend's formula (the same screens drawn, the strips complete, in order and 4-byte aligned even across visible
 * screen swaps), and the affine registers must agree
 * after every scenario, as must the VRAM banks the captures wrote. The conversion kernel (g2d_row565, the ARM one on ARM) is checked against the formula on
 * random words first. Every loop is bounded (tests/suites/gx_dma's guards).
 * dec05 twod (DEVNOTES "The picture turned straight into the LCD buffer"): a third core T, out565 with a turn target for
 * each screen (Core::gpuTurn, as nds_core_set_turn gives it: pixel (x, y) at want[x * pitch - y], a pitch that is not
 * the calculator's) gets the same writes; at every frame end its picture (TURNED: taken back from the target; TURN_SAME:
 * the one it last turned; else frame565Of) must be A's converted whenever C's is, nothing where A has nothing, and the
 * target's columns outside the picture untouched; some scenarios show one screen only (the turn's case). The turn
 * kernel (g2d_turn2) against the formula first, on rows with equal neighbours (its two-pixel shortcut) and without.
 * half2 (integrator update 2, notes/brief-dec05-half2.md): last, the 3D layer through the turn: the fast 3D mode,
 * polygon lists put into each core's output list in V-blank (as a SWAP_BUFFERS leaves them), mid-frame DISP3DCNT /
 * CLEAR_COLOR / CLEAR_DEPTH / EDGE_COLOR / fog writes (re-renders from a later band, frames that go from straight into
 * the output to through the ring and back); A draws its 3D with one r3ddirect setting, C and T with the other, so T's
 * turned picture (and C's RGB565 one) against A's converted is r3ddirect 0 against 1 through the 2D turn. (Its frames
 * were mostly half-line until the 3D detail setting went, 2026-12-06: all full now.) */
extern "C" {
#include "check.h"
#include "rom_flat.h"
#include "fe_api.h"
/* fast-gates: the ARM run's fixture files carry an "arm-" prefix, so the host and ARM targets can run at the same
 * time (SUITE_<name>_SPLIT in the .mk; the host's paths are unchanged) */
#ifdef __arm__
#define TGT "arm-"
#else
#define TGT ""
#endif
int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }
}
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include "core/core.h"

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"

static Core *A, *C, *T;
static uint32_t rng = 20261130;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

static Core *make_core() {
    void *mem = ::operator new(sizeof(Core), std::nothrow);
    if (!mem) return nullptr;
    memset(mem, 0, sizeof(Core));
    return new (mem) Core("/rom.nds");
}

static void io16(uint32_t a, uint16_t v) { for (Core *c : { A, C, T }) c->memory.write<uint16_t>(0, a, v); }
static void io32(uint32_t a, uint32_t v) { for (Core *c : { A, C, T }) c->memory.write<uint32_t>(0, a, v); }
static void io8(uint32_t a, uint8_t v) { for (Core *c : { A, C, T }) c->memory.write<uint8_t>(0, a, v); }
static void set_video(uint32_t shown, bool render) { for (Core *c : { A, C, T }) c->gpu.setVideo(shown, render); }

static const uint32_t MAX_EVENTS = 64, MAX_TASKS_AT_ONE_TIME = 4096;
static int broken;
static int sane(Core *c, const char *what) {
    if (c->events.size() <= MAX_EVENTS) return 1;
    printf("out565: %s: core %c runaway: %u events\n", what, c == A ? 'A' : c == C ? 'C' : 'T', (unsigned) c->events.size());
    return 0;
}

// the scheduler's events due next, once, as Interpreter::runCoreNone runs them
static void event(Core *c) {
    if (broken) return;
    c->globalCycles = c->events[0].cycles;
    uint32_t tasks = 0;
    while (c->events[0].cycles <= c->globalCycles) {
        c->tasks[c->events[0].task]();
        c->events.erase(c->events.begin());
        if (++tasks > MAX_TASKS_AT_ONE_TIME || !sane(c, "events")) {
            printf("out565: events: %u tasks at cycle %u\n", tasks, c->globalCycles);
            CHECK(0);
            broken = 1;
            return;
        }
    }
}

static int frame(Core *c) {
    const uint32_t *fb[2];
    for (int k = 0; k < 10000; k++) {
        c->runCore();
        if (c->gpu.takeFrame(fb)) return sane(c, "frame");
    }
    printf("out565: core %c: no frame in 10,000 runCore calls\n", c == A ? 'A' : c == C ? 'C' : 'T');
    CHECK(0);
    return 0;
}

static int compares, differs, printed;
static char cur_what[96] = "boot";

// ---- step 2: C's RGB565 pictures against A's framebuffers, at every frame end ----
static uint16_t sink_pic[2][256 * 192], want565[256 * 192];
static uint8_t sink_next[2], sink_bad;
static bool sink_want;      // the sink C gets at its next V-blank
static uint32_t frames565, screens565, sink_screens, exchanged, bad565, mode3_skipped;
// Display mode 3 (main memory display) is not drawn by NooDS: the line keeps what the framebuffer row held. With
// out565 the rows of lines drawn late are not written (gpu_2d_g2d.cpp drawScanline), so such a line shows an older picture
// than A's: the one documented difference (DEVNOTES "The picture as RGB565"). A screen is not compared in a frame during which
// its engine was in display mode 3.
static uint8_t mode3_seen[2];
static void mode3_watch() {
    for (int e = 0; e < 2; e++)
        if (((A->gpu2D[e].readDispCnt() >> 16) & 3) == 3) mode3_seen[e] = 1;
}
static void sink(int screen, int y, int lines, const uint16_t *pix) {
    // a frame's strips come in order, 8 lines at a time, from line 0
    if (screen < 0 || screen > 1 || lines != 8 || (y & 7) || y > 184 || ((uintptr_t)pix & 3)) { sink_bad = 1; return; }
    if (y != 0 && y != sink_next[screen]) sink_bad = 1;
    sink_next[screen] = (uint8_t)(y + 8);
    memcpy(sink_pic[screen] + y * 256, pix, 8 * 256 * 2);
}
static void conv565(const uint32_t *src) { // src/app/layout.c conv_rgb6_to_565, pixel by pixel
    for (int i = 0; i < 256 * 192; i++) {
        uint32_t a = src[i];
        want565[i] = (uint16_t)(((a << 10) & 0xF800) | ((a & 0x0FC0) >> 1) | ((a >> 13) & 0x1F));
    }
}
// ---- dec05 twod: T's targets: column x of screen s's picture at tgt[s] + TGT_OFS + x * TGT_PITCH - 191 .. + 0 ----
static const int TGT_PITCH = 198, TGT_OFS = 2 + 191, TGT_WORDS = (TGT_OFS + 255 * TGT_PITCH + 2) / 2 + 1;
static uint32_t tgt_words[2][TGT_WORDS];
static uint16_t turned_pic[2][256 * 192], last_turned[2][256 * 192];
static uint8_t have_turned[2];
static uint32_t turned_n, turn_same_n, turn_565_n, turn_none_n, turn_cmp, bad_turn;
static const uint16_t GUARD = 0xBEEF;
static uint16_t *tgt(int s) { return (uint16_t *)(void *)tgt_words[s] + TGT_OFS; }
static void tgt_guard() {
    for (int s = 0; s < 2; s++) {
        uint16_t *t = (uint16_t *)(void *)tgt_words[s];
        for (int i = 0; i < TGT_WORDS * 2; i++) t[i] = GUARD;
        T->gpuTurn.want[s] = tgt(s);
        T->gpuTurn.pitch[s] = TGT_PITCH;
    }
}
// the target's halfwords outside the picture: still the guard
static int tgt_outside_ok(int s) {
    const uint16_t *t = (const uint16_t *)(const void *)tgt_words[s];
    for (int i = 0; i < TGT_WORDS * 2; i++) {
        int k = i - TGT_OFS + 191; // offset from the top of column 0 (line 191's pixel)
        bool in = k >= 0 && k < 255 * TGT_PITCH + 192 && k % TGT_PITCH < 192;
        if (!in && t[i] != GUARD) return 0;
    }
    return 1;
}
// (skip: a frame not compared (display mode 3): only T's turned picture recorded)
static void frame_end_turn(int s, const uint32_t *fa, bool c_has, bool strips_c, bool skip = false) {
    const uint16_t *got = T->gpu.frame565Of(s);
    int st = T->gpu.turnStateOf(s);
    if (st == Gpu::TURNED) {
        const uint16_t *p = tgt(s);
        for (int y = 0; y < 192; y++)
            for (int x = 0; x < 256; x++) turned_pic[s][y * 256 + x] = p[x * TGT_PITCH - y];
        memcpy(last_turned[s], turned_pic[s], sizeof turned_pic[s]);
        have_turned[s] = 1;
        if (got) { bad_turn++; if (printed++ < 20) printf("out565: turn: screen %d turned and a picture too\n", s); }
        if (!tgt_outside_ok(s)) { bad_turn++; if (printed++ < 20) printf("out565: turn: screen %d: written outside\n", s); }
        got = turned_pic[s];
        turned_n++;
    } else if (st == Gpu::TURN_SAME) {
        if (!have_turned[s] || T->gpu.frame565Of(s)) { bad_turn++; if (printed++ < 20) printf("out565: turn: SAME without one\n"); }
        got = last_turned[s];
        turn_same_n++;
    } else if (st) {
        bad_turn++;
        return;
    } else if (got) turn_565_n++;
    else turn_none_n++;
    if (skip) return;
    if (!fa) {
        if (got) { bad_turn++; if (printed++ < 20) printf("out565: turn: screen %d: T has a picture, A none (state %d)\n", s, st); }
        return;
    }
    // C hands out a picture of A's whenever its engine drew the whole frame; T must too (a sink's rules differ: C with
    // strips is not the yardstick, A's picture is)
    if (!got) {
        if (c_has && !strips_c) { bad_turn++; if (printed++ < 20) printf("out565: turn: screen %d: C has a picture, T none\n", s); }
        return;
    }
    turn_cmp++;
    if (memcmp(want565, got, sizeof want565)) {
        bad_turn++;
        if (printed++ < 20) {
            int n = 0, first = -1;
            for (int i = 0; i < 256 * 192; i++) if (want565[i] != got[i]) { if (first < 0) first = i; n++; }
            printf("out565: %s: turn: screen %d state %d: %d pixels differ from A's converted, first at line %d x %d\n",
                   cur_what, s, st, n, first / 256, first % 256);
        }
    }
}

static void frame_ends() {
    const uint32_t *fa[2], *fc[2], *ft[2];
    bool a = A->gpu.takeFrame(fa), c = C->gpu.takeFrame(fc), t = T->gpu.takeFrame(ft);
    if (a != c || a != t) { if (printed++ < 20) printf("out565: a frame ended on %d / %d / %d\n", a, c, t); CHECK(0); bad565++; return; }
    if (!a) return;
    frames565++;
    static uint32_t swappedSeen;
    bool swapped = C->gpu.swapped565 != swappedSeen;
    swappedSeen = C->gpu.swapped565;
    exchanged += swapped;
    uint32_t mask = C->gpu.frameStripsMask();
    for (int s = 0; s < 2; s++) {
        if (fc[s]) { bad565++; if (printed++ < 20) printf("out565: screen %d: C hands out a framebuffer\n", s); continue; }
        const uint16_t *got = C->gpu.frame565Of(s);
        bool strips = (mask >> s) & 1;
        if (strips && got) { bad565++; continue; }
        if (strips) { got = sink_pic[s]; sink_screens++; if (sink_next[s] != 192) sink_bad = 1; }
        if (mode3_seen[0] || mode3_seen[1]) { mode3_skipped++; frame_end_turn(s, nullptr, false, true, true); continue; }
        if (!fa[s]) {
            // not handed out by A: C hands out nothing either (a sink may have been sent a screen whose engine A hid)
            if (got && !strips) { bad565++; if (printed++ < 20) printf("out565: screen %d: C has a picture, A none\n", s); }
            frame_end_turn(s, nullptr, false, strips);
            continue;
        }
        if (!got) { bad565++; if (printed++ < 20) printf("out565: screen %d: A has a picture, C none (strips %x)\n", s, mask); continue; }
        conv565(fa[s]);
        frame_end_turn(s, fa[s], true, strips);
        screens565++;
        if (memcmp(want565, got, sizeof want565)) {
            int n = 0, first = -1;
            for (int i = 0; i < 256 * 192; i++) if (want565[i] != got[i]) { if (first < 0) first = i; n++; }
            if (printed++ < 20) {
                int lines = 0, lastl = -1;
                for (int y = 0; y < 192; y++) if (memcmp(want565 + y * 256, got + y * 256, 512)) { lines++; lastl = y; }
                printf("out565: %s: screen %d (%s): %d pixels on %d lines (last %d) differ from A's converted, first at line %d x %d "
                       "(%04x / %04x); DISPCNT %08x / %08x, captures %u, powcnt %04x\n", cur_what,
                       s, strips ? "strips" : "picture", n, lines, lastl, first / 256, first % 256, want565[first], got[first],
                       A->gpu2D[0].readDispCnt(), A->gpu2D[1].readDispCnt(), (unsigned) A->gpu.videoStats().captureFrames,
                       A->gpu.readPowCnt1());
            }
            bad565++;
        }
    }
    sink_next[0] = sink_next[1] = 0;
    mode3_seen[0] = mode3_seen[1] = 0;
    mode3_watch();
}

static void compare(const char *what) {
    CHECK(!broken && sane(A, what) && sane(C, what) && sane(T, what));
    if (broken || !sane(A, what) || !sane(C, what) || !sane(T, what)) { broken = 1; return; }
    int bad = 0;
    for (Core *X : { C, T })
        for (int e = 0; e < 2; e++)
            for (int i = 0; i < 4; i++)
                if (A->gpu2D[e].readInternal(i) != X->gpu2D[e].readInternal(i)) {
                    if (printed++ < 20) printf("out565: %s: engine %d internal register %d %d / %d (core %c)\n", what, e, i,
                                               A->gpu2D[e].readInternal(i), X->gpu2D[e].readInternal(i), X == C ? 'C' : 'T');
                    bad = 1;
                }
    // what the display captures wrote (banks C and D while they are in LCDC): the lines they read back are the same
    for (Core *X : { C, T })
        for (uint32_t a = 0x6840000; a < 0x6880000 && !bad; a += 4)
            if (A->memory.read<uint32_t>(0, a) != X->memory.read<uint32_t>(0, a)) {
                if (printed++ < 20) printf("out565: %s: VRAM at %08x differs (a captured line, core %c)\n", what, a, X == C ? 'C' : 'T');
                bad = 1;
            }
    CHECK(!bad);
    differs += bad;
    compares++;
}

// random words into a range of both cores' memory
static void fill(uint32_t a, uint32_t bytes, int sparse) {
    for (uint32_t i = 0; i < bytes; i += 4) {
        uint32_t v = rnd();
        if (sparse && (rnd() & 3)) v &= rnd() & rnd();   // more zero (transparent) texels and low palette indices
        io32(a + i, v);
    }
}

// the banks as BG / OBJ memory of both engines, with new contents; palettes; OAM
static void video_memory() {
    io8(0x4000240, 0x81); // A: engine A BG
    io8(0x4000241, 0x82); // B: engine A OBJ
    io8(0x4000242, 0x84); // C: engine B BG
    io8(0x4000243, 0x84); // D: engine B OBJ
    fill(0x6000000, 0x20000, 1);
    fill(0x6400000, 0x20000, 1);
    fill(0x6200000, 0x20000, 1);
    fill(0x6600000, 0x20000, 1);
    io8(0x4000244, 0x80); // E in LCDC, filled, then engine A's BG extended palettes
    fill(0x6880000, 0x8000, 0);
    io8(0x4000244, 0x84);
    io8(0x4000245, 0x80); // F in LCDC, filled, then engine A's OBJ extended palette
    fill(0x6890000, 0x2000, 0);
    io8(0x4000245, 0x85);
    fill(0x5000000, 0x800, 0);
    fill(0x7000000, 0x800, 0);
    // sprites on the screen more often than random coordinates give: small y, x within the line
    for (int i = 0; i < 256; i++) {
        uint32_t a = 0x7000000 + i * 8;
        if (rnd() & 1) continue;
        io16(a, (uint16_t)((rnd() % 192) | (rnd() & 0xFF00 & ~0x0200) | ((rnd() & 3) ? 0 : 0x0200)));
        io16(a + 2, (uint16_t)((rnd() % 256) | (rnd() & 0xFE00)));
    }
}

// one 2D register of one engine, a new value
static void reg_write(int e) {
    uint32_t base = e ? 0x4001000 : 0x4000000;
    switch (rnd() % 16) {
    case 0: { // DISPCNT: display mode 1 mostly; any BG mode, layers, windows, extended palettes; engine A's 3D bit
        uint32_t d = rnd(), m = d & 15;
        uint32_t mode = m == 0 ? 0 : m == 1 ? 2 : (m == 2 && !(d & 0x3000000)) ? 3 : 1; // (3 rarely: see mode3_watch)
        uint32_t v = (mode << 16) | (d & 0xC0F1FF70) | ((d >> 4) % 7);
        if (e == 0 && (d & BIT(21))) v |= BIT(3);
        io32(base, v);
        break;
    }
    case 1: case 2: io16(base + 0x08 + (rnd() & 3) * 2, (uint16_t)rnd()); break;              // BGxCNT
    case 3: case 4: case 5: io16(base + 0x10 + (rnd() & 7) * 2, (uint16_t)(rnd() & 0x1FF)); break; // scroll
    case 6: io16(base + 0x20 + (rnd() & 1) * 0x10 + (rnd() & 3) * 2, (uint16_t)((rnd() & 0x3FF) - 0x200)); break; // PA-PD
    case 7: io32(base + 0x28 + (rnd() & 1) * 0x10 + (rnd() & 1) * 4, rnd() & 0x0FFFFFFF); break; // BGxX / BGxY
    case 8: io16(base + 0x40 + (rnd() & 1) * 2, (uint16_t)rnd()); break;                      // WINxH
    case 9: io16(base + 0x44 + (rnd() & 1) * 2, (uint16_t)rnd()); break;                      // WINxV
    case 10: io16(base + 0x48 + (rnd() & 1) * 2, (uint16_t)rnd()); break;                     // WININ / WINOUT
    case 11: io16(base + 0x4C, (rnd() & 3) ? 0 : (uint16_t)rnd()); break;                     // MOSAIC
    case 12: io16(base + 0x50, (uint16_t)rnd()); break;                                       // BLDCNT
    case 13: io16(base + 0x52, (uint16_t)rnd()); break;                                       // BLDALPHA
    case 14: io8(base + 0x54, (uint8_t)(rnd() & 0x1F)); break;                                // BLDY
    default: io16(base + 0x6C, (rnd() & 3) ? 0 : (uint16_t)(rnd() & 0xC01F)); break;          // MASTER_BRIGHT
    }
}

// a display capture of the whole screen into bank C or D as LCDC (it starts at the next line 0): from engine A's
// 2D line mostly (the line a due line has not drawn yet), now and then the 3D line or a blend with the bank
static void capture() {
    int bank = 2 + (rnd() & 1);
    io8(0x4000240 + bank, 0x80);
    uint32_t src = (rnd() & 7) == 0 ? 2u : 0u, from3d = (rnd() & 7) == 1 ? BIT(24) : 0;
    io32(0x4000064, BIT(31) | (src << 29) | from3d | (3u << 20) | ((uint32_t) bank << 16) | (rnd() & 0x1F1F));
}

static int vblank_now() { return A->gpu.readVCount() >= 193 && A->gpu.readVCount() < 262; }

// something a due line reads changes, on both cores at the same point
static void mutate(int flavour) {
    switch (rnd() % 12) {
    case 0: case 1: case 2: case 3: case 4: reg_write(rnd() & 1); break;
    case 5: io16(0x5000000 + (rnd() & 0x7FE), (uint16_t)rnd()); break;                        // a palette colour
    case 6: {                                                                                 // a sprite
        uint32_t a = 0x7000000 + (rnd() & 0x7F8);
        if (rnd() & 1) io16(a + (rnd() & 6), (uint16_t)rnd());
        else { io16(a, (uint16_t)((rnd() % 192) | (rnd() & 0xFC00))); io16(a + 2, (uint16_t)((rnd() % 256) | (rnd() & 0xFE00))); }
        break;
    }
    case 7: // a bank mapped elsewhere, away, or back (A-D: BG or OBJ of an engine, LCDC, off)
        if (flavour != 3 && (rnd() & 3)) break;
        switch (rnd() % 4) {
        case 0: io8(0x4000240, (rnd() & 1) ? 0x81 : (rnd() & 1) ? 0x80 : 0x00); break;
        case 1: io8(0x4000241, (rnd() & 1) ? 0x82 : (rnd() & 1) ? 0x81 : 0x00); break;
        case 2: io8(0x4000242, (rnd() & 1) ? 0x84 : 0x80); break;
        default: io8(0x4000243, (rnd() & 1) ? 0x84 : 0x00); break;
        }
        break;
    case 8: { // an immediate DMA from RAM into BG or OBJ VRAM of an engine
        static const uint32_t bases[4] = { 0x6000000, 0x6400000, 0x6200000, 0x6600000 };
        int ch = rnd() & 3;
        io32(0x40000B0 + ch * 12, 0x02100000 + (rnd() & 0xFFFC));
        io32(0x40000B4 + ch * 12, bases[rnd() & 3] + (rnd() & 0x1FFFC));
        io32(0x40000B8 + ch * 12, 0);
        io32(0x40000B8 + ch * 12, BIT(31) | ((rnd() & 1) ? BIT(26) : 0) | (1 + rnd() % 64));
        break;
    }
    case 9: // direct stores into BG / OBJ VRAM, at any time (v2d3 draws the due lines first)
        {
            for (int k = 0; k < 64; k++) io16((rnd() & 1 ? 0x6000000 : 0x6400000) + (rnd() & 1) * 0x200000 + (rnd() & 0x1FFFE), (uint16_t)rnd());
        }
        // ... and into the LCDC banks a VRAM display (display mode 2) shows
        if (flavour == 3)
            for (int k = 0; k < 256; k++) io16(0x6840000 + (rnd() & 0x3FFFE), (uint16_t)rnd());
        break;
    case 10: // the frontend: shown screens and frameskip (read at line 0)
        if ((rnd() & 3) == 0) {
            uint32_t sh = rnd() % 4;
            bool render = (rnd() % 4) != 0;
            set_video(sh, render);
        }
        break;
    default:
        if ((rnd() & 7) == 0) io16(0x4000304, (uint16_t)(0x020F | ((rnd() & 1) << 15))); // POWCNT1's swap
        if (flavour == 1) capture();
        break;
    }
}

// the H-blank DMAs of a scenario: into the 2D registers (a scroll at every line), now and then into VRAM
static void hdma(int flavour) {
    for (int ch = 1; ch < 3; ch++) {
        uint32_t on = flavour == 2 ? 1 : (rnd() & 3) == 0;
        uint32_t dst = (rnd() & 3) == 0 ? 0x6000000 + (rnd() & 0x7FFC) : 0x4000010 + (rnd() & 1) * 0x1000 + (rnd() & 0xC);
        io32(0x40000B0 + ch * 12, 0x02100000 + (rnd() & 0xFFFC));
        io32(0x40000B4 + ch * 12, dst);
        io32(0x40000B8 + ch * 12, 0);
        // H-blank start (mode 2), repeating, the destination fixed (2) or going up, 1-4 halfwords
        if (on) io32(0x40000B8 + ch * 12, BIT(31) | (2u << 27) | BIT(25) | ((rnd() & 1) ? (2u << 21) : 0) | (1 + rnd() % 4));
    }
}

// dec05 twod: frames without writes until n more frames ended (frame_ends checks each)
static void still(int n) {
    uint32_t until = frames565 + n;
    for (int k = 0; k < 40000 && frames565 < until && !broken; k++) {
        event(A);
        event(C);
        event(T);
        frame_ends();
    }
}

// ---- half2: the 3D layer through the turn (see the header) ----
static _Polygon p3d[48];
static Vertex v3d[48 * 6];
static int dirk3[3];  // per core (A, C, T): r3df_direct while it runs
static uint32_t h3_events, h3_writes, h3_lists, h3_batchT, h3_directT, h3_directA;
// per frame of T (between frame ends): a batch drawn straight into the output; a 3D write after a batch
static bool h3_fDirect, h3_fBatch, h3_fWriteAfter;
static uint32_t h3_cmpFrames, h3_cmpDirectWrite;
static int r3(int lo, int hi) { return lo + (int)(rnd() % (uint32_t)(hi - lo + 1)); }
static void use3(int k) { r3df_direct = dirk3[k]; }
static void io3d16(uint32_t a, uint16_t v) { int k = 0; for (Core *c : { A, C, T }) { use3(k++); c->memory.write<uint16_t>(0, a, v); } }
static void io3d32(uint32_t a, uint32_t v) { int k = 0; for (Core *c : { A, C, T }) { use3(k++); c->memory.write<uint32_t>(0, a, v); } }
static void events3() {
    use3(0);
    uint32_t f0 = r3df_st.frames;
    event(A);
    if (r3df_st.frames != f0) { int d = 0; r3df_test_last_out(&d); h3_directA += d != 0; }
    use3(1);
    event(C);
    use3(2);
    f0 = r3df_st.frames;
    event(T);
    if (r3df_st.frames != f0) {
        int d = 0;
        r3df_test_last_out(&d);
        h3_batchT++; h3_directT += d != 0;
        h3_fBatch = true; h3_fDirect |= d != 0;
    }
    h3_events++;
}
// a list of untextured convex polygons (r3d_test.c's convex(): the directions of 16 steps, clockwise on the screen),
// opaque, translucent and wire-frame, with polygon IDs (edge marking), fog bits, the four modes, Z- and W-buffered
static void list3d() {
    static const int dirs[16][2] = { {1024, 0}, {946, 392}, {724, 724}, {392, 946}, {0, 1024}, {-392, 946}, {-724, 724},
        {-946, 392}, {-1024, 0}, {-946, -392}, {-724, -724}, {-392, -946}, {0, -1024}, {392, -946}, {724, -724}, {946, -392} };
    int np = (rnd() % 9 == 0) ? 0 : r3(1, 48), nv = 0;
    for (int k = 0; k < np; k++) {
        _Polygon &p = p3d[k];
        p = _Polygon();
        const int n = r3(3, 6);
        int used[16] = { 0 }, got = 0;
        while (got < n) { int a = r3(0, 15); if (!used[a]) { used[a] = 1; got++; } }
        const int cx = r3(-20, 275), cy = r3(-20, 211), rad = r3(2, 80), zb = r3(0, 0xFFFFFF), wb = r3(1, 0xFFFF);
        const uint32_t col = rnd() & 0x3FFFF;
        const bool gour = rnd() & 1;
        p.vertices = (uint16_t)nv;
        uint32_t mx = 0;
        for (int a = 0; a < 16; a++) {
            if (!used[a]) continue;
            Vertex &v = v3d[nv++];
            v = Vertex();
            const int rr0 = rad * r3(768, 1024) / 1024;
            v.x = cx + dirs[a][0] * rr0 / 1024; v.y = cy + dirs[a][1] * rr0 / 1024;
            int z = zb + r3(-0x40000, 0x40000); v.z = z < 0 ? 0 : z > 0xFFFFFF ? 0xFFFFFF : z;
            int w = wb + r3(-wb / 2, wb / 2); v.w = w < 1 ? 1 : w;
            v.color = gour ? rnd() & 0x3FFFF : col;
            if ((uint32_t)v.w > mx) mx = (uint32_t)v.w;
        }
        p.size = (uint8_t)n;
        int sh = 0; // wShift as Gpu3D derives it (r3d_test.c set_wshift)
        while ((mx >> sh) > 0xFFFF) sh += 4;
        if (sh == 0) while (sh > -12 && mx && (mx << -(sh - 4)) <= 0xFFFF) sh -= 4;
        p.wShift = (int8_t)sh;
        p.clockwise = true;
        p.mode = (uint8_t)r3(0, 3);
        const int ac = r3(0, 9);
        p.alpha = (uint8_t)(ac < 5 ? 0x3F : ac < 8 ? r3(1, 62) : ac < 9 ? 0 : r3(0, 63));
        p.id = (uint8_t)((rnd() & 3) ? r3(0, 63) : 0);
        p.transNewDepth = rnd() & 1;
        p.depthTestEqual = (rnd() % 8) == 0;
        p.fog = rnd() & 1;
        p.wBuffer = rnd() & 1;
    }
    for (Core *c : { A, C, T }) {
        c->gpu3D.polygonsOut = p3d; c->gpu3D.verticesOut = v3d; c->gpu3D.polygonCountOut = (uint16_t)np;
        c->gpu3D.geomListGen++;
    }
    h3_lists++;
}
// DISP3DCNT: edge marking and blending without fog (straight into the output) most of the time
static uint16_t d3cnt() { return (uint16_t)((rnd() % 4) ? 0x0028 | (rnd() & 0x0004) : (rnd() & 0x00AC)); }
static void write3d() {
    switch (rnd() % 8) {
    case 0: case 1: { const int ca = r3(0, 3); // CLEAR_COLOR: alpha 0, 31 or between; the fog bit
        io3d32(0x4000350, (rnd() & 0x3F007FFF) | ((uint32_t)(ca == 0 ? 0 : ca == 1 ? 31 : r3(1, 30)) << 16) | ((rnd() & 1) ? 0x8000 : 0));
        break; }
    case 2: case 3: io3d16(0x4000060, d3cnt()); break;                                     // DISP3DCNT
    case 4: io3d16(0x4000354, (rnd() & 1) ? 0x7FFF : (uint16_t)(rnd() & 0x7FFF)); break; // CLEAR_DEPTH
    case 5: io3d16(0x4000330 + 2 * r3(0, 7), (uint16_t)(rnd() & 0x7FFF)); break;           // EDGE_COLOR
    case 6: if (rnd() & 1) io3d32(0x4000358, rnd() & 0x001F7FFF); else io3d16(0x400035C, (uint16_t)(rnd() & 0x7FFF)); break; // fog
    default: // the 2D side of the 3D layer: blending with it, BG0's priority
        if (rnd() & 1) { io3d16(0x4000050, (uint16_t)(rnd() & 0x3FFF)); io3d16(0x4000052, (uint16_t)(rnd() & 0x1F1F)); }
        else io3d16(0x4000008, (uint16_t)(rnd() & 3));
        break;
    }
    h3_writes++;
    h3_fWriteAfter |= h3_fBatch;
}
static void turn3d() {
    const int saveMode = nds_r3d_mode, saveDir = r3df_direct, saveSp = r3df_sparse;
    _Polygon *pOut[3]; Vertex *vOut[3]; uint16_t nOut[3];
    { int k = 0; for (Core *c : { A, C, T }) { pOut[k] = c->gpu3D.polygonsOut; vOut[k] = c->gpu3D.verticesOut; nOut[k] = c->gpu3D.polygonCountOut; k++; } }
    nds_r3d_mode = R3D_MODE_FAST;
    io32(0x4000208, 0); // the CPUs stopped again: only the test's writes
    for (Core *c : { A, C, T }) c->memory.write<uint32_t>(1, 0x4000208, 0);
    for (int ch = 0; ch < 4; ch++) io32(0x40000B8 + ch * 12, 0);
    io32(0x4000064, 0);
    for (int i = 0; i < 32; i++) { io16(0x4000380 + 2 * i, (uint16_t)(rnd() & 0x7FFF)); io8(0x4000360 + i, (uint8_t)(i * 4)); } // toon, fog
    const uint32_t cmp0 = turn_cmp, turned0 = turned_n, scr0 = screens565, bad0 = bad_turn, bad565_0 = bad565, rr0 = r3df_st.rerenders;
    snprintf(cur_what, sizeof cur_what, "half2 3D through the turn");
    for (int s = 0; s < 96 && !broken; s++) {
        // A one setting, C and T the other: r3ddirect 0 against 1, 1 against 0
        dirk3[0] = s & 1;
        dirk3[1] = dirk3[2] = !dirk3[0];
        r3df_sparse = (s % 5) != 4;
        // engine A (BG0 = the 3D layer) on the one shown screen (the turn's case), now and then both shown
        const bool top = (s % 3) != 1;
        io16(0x4000304, (uint16_t)(0x020F | (top ? 0x8000 : 0)));
        set_video((s % 6) == 5 ? 3 : top ? 1 : 2, true);
        io32(0x4000000, 0x00010000 | BIT(3) | 0x0100 | ((s % 4) == 2 ? (rnd() & 0x1E00) : 0));
        io16(0x4000008, (uint16_t)(rnd() & 3));
        io16(0x4000050, 0); io16(0x400006C, 0);
        io3d16(0x4000060, d3cnt());
        io3d32(0x4000350, (rnd() & 0x3F007FFF) | (31u << 16));
        io3d16(0x4000354, 0x7FFF);
        for (int i = 0; i < 8; i++) io3d16(0x4000330 + 2 * i, (uint16_t)(rnd() & 0x7FFF));
        list3d();
        const int evs = 1200 + rnd() % 1400, every = 8 + rnd() % 120; // two to five frames, writes at any VCOUNT
        for (int k = 0; k < evs && !broken; k++) {
            events3();
            const uint32_t fe0 = frames565, tc0 = turn_cmp;
            frame_ends();
            if (turn_cmp != tc0) { h3_cmpFrames++; h3_cmpDirectWrite += h3_fDirect && h3_fWriteAfter; }
            if (frames565 != fe0) h3_fDirect = h3_fBatch = h3_fWriteAfter = false;
            const int vc = A->gpu.readVCount();
            if (vc >= 192 && vc < 214 && (rnd() % 24) == 0) list3d(); // a new list in V-blank, before line 0 is drawn
            if (rnd() % every == 0) write3d();
        }
    }
    // back as it was: the cores' own lists, the 3D switches
    { int k = 0; for (Core *c : { A, C, T }) { c->gpu3D.polygonsOut = pOut[k]; c->gpu3D.verticesOut = vOut[k]; c->gpu3D.polygonCountOut = nOut[k]; c->gpu3D.geomListGen++; k++; } }
    nds_r3d_mode = saveMode; r3df_direct = saveDir; r3df_sparse = saveSp;
    printf("out565: half2 3D through the turn: %u events, %u polygon lists, %u mid-frame 3D / blending writes, %u bands "
           "re-rendered; T drew %u batches (%u straight into the output; A %u straight); %u screens turned, %u turned "
           "pictures and %u RGB565 screens compared with A's converted: %u / %u bad; %u of the turned pictures compared "
           "are of frames T drew straight into the output with a 3D write after the batch\n",
           h3_events, h3_lists, h3_writes, r3df_st.rerenders - rr0, h3_batchT, h3_directT, h3_directA,
           turned_n - turned0, turn_cmp - cmp0, screens565 - scr0, bad_turn - bad0, bad565 - bad565_0, h3_cmpDirectWrite);
    CHECK(h3_directT > 100 && h3_directA > 40 && turn_cmp - cmp0 > 100 && r3df_st.rerenders - rr0 > 40);
    CHECK(h3_cmpDirectWrite > 20);
}

void suite_run(void) {
    setvbuf(stdout, nullptr, _IONBF, 0); // a killed run still shows how far it got
    CHECK(rom_flat_open(RW) == 0);
    nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
    CHECK(nds_core_open(&opt) == 0); // the Settings of a frontend core
    nds_core_close();
    // the conversion kernel against the formula: random words, the flag bits above bit 17 set at random
    {
        static uint32_t row[256];
        static uint32_t out[128];
        int kbad = 0;
        for (int t = 0; t < 2000; t++) {
            for (int i = 0; i < 256; i++) row[i] = t < 4 ? (t & 1 ? 0xFFFFFFFFu : 0) ^ (t & 2 ? 0x2AAAAu : 0) : rnd();
            g2d_row565(row, (uint16_t *)out);
            for (int i = 0; i < 256; i++) {
                uint32_t a = row[i];
                uint16_t w = (uint16_t)(((a << 10) & 0xF800) | ((a & 0x0FC0) >> 1) | ((a >> 13) & 0x1F));
                if (((uint16_t *)out)[i] != w) kbad++;
            }
        }
        CHECK_EQ_U32(kbad, 0);
    }
    // dec05 twod: the turn kernel against the formula: two rows (lines y and y + 1) into words of two pixels, low half
    // line y + 1, column x at d + x * pitch; rows with runs of equal pixels (the kernel's pair shortcut) and without
    {
        static uint32_t ra[256], rb[256], d[256 * 3 + 2];
        int kbad = 0;
        for (int t = 0; t < 3000; t++) {
            for (int i = 0; i < 256; i++) {
                bool run = (t & 1) && i > 0 && (rnd() & 3);
                ra[i] = run ? ra[i - 1] : rnd();
                rb[i] = run && (rnd() & 7) ? rb[i - 1] : rnd();
            }
            int pitch = 4 * (1 + (t % 3)); // bytes: words 1, 2 or 3 apart
            for (unsigned i = 0; i < sizeof d / 4; i++) d[i] = 0xA5A5A5A5u;
            g2d_turn2(ra, rb, d, pitch);
            for (int i = 0; i < 256; i++) {
                uint32_t a = ra[i], b = rb[i];
                uint32_t w = (uint32_t)(((b << 10) & 0xF800) | ((b & 0x0FC0) >> 1) | ((b >> 13) & 0x1F)) |
                             (uint32_t)(((a << 10) & 0xF800) | ((a & 0x0FC0) >> 1) | ((a >> 13) & 0x1F)) << 16;
                if (d[i * pitch / 4] != w) kbad++;
            }
            for (unsigned i = 0; i < sizeof d / 4; i++) // nothing between the columns, nothing after the last
                if ((i % (pitch / 4)) || i >= 256u * (pitch / 4)) kbad += d[i] != 0xA5A5A5A5u;
        }
        CHECK_EQ_U32(kbad, 0);
    }
    A = make_core();
    C = make_core();
    T = make_core();
    CHECK(A && C && T && !A->error && !C->error && !T->error);
    if (!A || !C || !T) return;
    C->gpu.out565 = true;
    T->gpu.out565 = true;
    tgt_guard();
    for (int f = 0; f < 20; f++) {
        if (!frame(A) || !frame(C) || !frame(T)) break;
    }
    compare("boot");
    io32(0x4000208, 0); // IME off on both CPUs: no handler runs, the cores do only what the test writes
    for (Core *c : { A, C, T }) c->memory.write<uint32_t>(1, 0x4000208, 0);
    // Pure red A and blue B. Check every output pixel independently of the RGB6 referee.
    for (int e = 0; e < 2; e++) {
        io32(0x4000000 + e * 0x1000, 0x10000);
        io16(0x400006C + e * 0x1000, 0);
        io16(0x5000000 + e * 0x400, e ? 0x7C00 : 0x001F);
    }
    for (int shown : {1, 2, 3}) for (int split : {115, 156, 1, 191}) {
        set_video(shown, true);
        C->gpu.stripFn = split < 100 || split == 191 ? sink : nullptr;
        io16(0x4000304, 0x820F);
        bool changed = false;
        uint32_t start = frames565;
        for (int k = 0; k < 10000 && frames565 == start && !broken; k++) {
            event(A); event(C); event(T);
            if (!changed && A->gpu.readVCount() == split && !(A->gpu.readDispStat(0) & 2)) {
                io16(0x4000304, 0x020F);
                changed = true;
            }
            frame_ends();
        }
        CHECK(changed && frames565 == start + 1);
        for (int s = 0; s < 2; s++) if (shown & BIT(s)) {
            const uint16_t *pic = C->gpu.stripFn ? sink_pic[s] : C->gpu.frame565Of(s);
            CHECK(pic && (!C->gpu.stripFn || (C->gpu.frameStripsMask() & BIT(s))));
            if (shown != 3) CHECK(T->gpu.turnStateOf(s) == Gpu::TURNED);
            int errors = 0;
            for (int y = 0; y < 192; y++) for (int x = 0; x < 256; x++) {
                uint16_t expected = ((y < split) != (s != 0)) ? 0xF800 : 0x001F;
                errors += !pic || pic[y * 256 + x] != expected;
                if (shown != 3) errors += tgt(s)[x * TGT_PITCH - y] != expected;
            }
            CHECK_EQ_U32(errors, 0);
        }
    }
    // Save both LCDs at line 100, then leave a different routing and
    // completed prefix behind. Replay with and without further swaps.
    A->gpu.setVideo(3, true);
    A->gpu.writePowCnt1(0xFFFF, 0x820F);
    for (int k = 0; k < 10000 && A->gpu.readVCount() != 100; k++) event(A);
    CHECK_EQ_U32(A->gpu.readVCount(), 100);
    A->saveStates.setPath("build/tests/" TGT "out565-restore.bin", false);
    CHECK(A->saveStates.saveState());
    for (int pass = 0; pass < 3; pass++) {
        if (pass) CHECK(A->saveStates.loadState());
        const uint32_t *fb[2] = {};
        bool done = false;
        for (int k = 0; k < 10000 && !done; k++) {
            int y = A->gpu.readVCount();
            if (!pass && y == 149) A->gpu.writePowCnt1(0x8000, 0);
            if (pass == 2 && (y == 113 || y == 161)) A->gpu.writePowCnt1(0x8000, y == 113 ? 0 : 0x8000);
            event(A);
            done = A->gpu.takeFrame(fb);
        }
        CHECK(done && fb[0] && fb[1]);
        int wrong = 0;
        for (int y = 0; y < 192; y++) {
            bool blue = pass == 0 ? y >= 149 : pass == 2 && y >= 113 && y < 161;
            for (int x = 0; x < 256; x++) for (int s = 0; s < 2; s++)
                wrong += !fb[s] || fb[s][y * 256 + x] != ((blue ^ s) ? 62u << 12 : 62u);
        }
        CHECK_EQ_U32(wrong, 0);
    }
    // Bring the other two schedulers to the same VBlank.
    for (Core *c : {C, T}) {
        const uint32_t *fb[2];
        for (int k = 0; k < 10000; k++) { event(c); if (c->gpu.takeFrame(fb)) break; }
    }
    C->gpu.stripFn = nullptr;
    set_video(3, true);
    fill(0x02100000, 0x10000, 0); // what the DMAs copy

    char what[80];
    for (int s = 0; s < 160 && !broken; s++) {
        int flavour = s % 8 == 5 ? 1 : s % 8 == 6 ? 2 : s % 8 == 7 ? 3 : 0;
        if (s % 16 == 0) video_memory();
        // a display that shows something: both engines in graphics display with layers on, then the random writes
        for (int e = 0; e < 2; e++) {
            uint32_t base = e ? 0x4001000 : 0x4000000;
            io32(base, 0x00010000 | (rnd() & 0xC0F1FF70) | (rnd() % 6) | 0x1F00);
            for (int k = 0; k < 24; k++) reg_write(e);
            if (rnd() & 3) io16(base + 0x6C, 0);
        }
        io16(0x4000304, 0x020F);
        if (s % 3 != 2) set_video(3, true); // both screens drawn again (a scenario's writes hide them now and then)
        if (s % 4 == 1) set_video(1 + (s / 4) % 2, true); // dec05 twod: one screen only (T turns it)
        hdma(flavour);
        if (flavour == 1) capture();
        if (flavour == 3) { // banks C and D in LCDC with something to show, engine A showing one of them (mode 2)
            io8(0x4000242, 0x80);
            io8(0x4000243, 0x80);
            fill(0x6840000, 0x40000, 0);
            io32(0x4000000, 0x00020000 | ((2 + (rnd() & 1)) << 18) | (rnd() & 0xFF70) | 0x1F00);
        }
        int evs = 300 + rnd() % 900; // about half a frame to two frames of line and sample events
        int every = flavour == 2 ? 1 : 2 + rnd() % 40;
        mode3_watch();
        sink_want = (s & 1) != 0;
        snprintf(cur_what, sizeof cur_what, "scenario %d (flavour %d)", s, flavour);
        for (int k = 0; k < evs && !broken; k++) {
            event(A);
            event(C);
            event(T);
            frame_ends();
            // the sink comes and goes between frames only (fe_api.h): in V-blank, after the frame was taken
            if (vblank_now() && (C->gpu.stripFn != nullptr) != sink_want) C->gpu.stripFn = sink_want ? sink : nullptr;
            mode3_watch();
            if (rnd() % every == 0) { mutate(flavour); mode3_watch(); }
        }
        snprintf(what, sizeof what, "scenario %d (flavour %d, %d events, a write every %d)", s, flavour, evs, every);
        compare(what);
    }
    // dec05 twod: still pictures, one screen shown: the first frame turned, the next ones the last picture again
    // (TURN_SAME), until something they show changes (a palette word, a scroll register, OAM, VRAM, both screens shown
    // for a frame) or the other screen is shown: then turned again (and A's converted at every frame end, as always)
    for (int ch = 0; ch < 4; ch++) io32(0x40000B8 + ch * 12, 0); // no DMA, no capture: whole frames in one batch
    io32(0x4000064, 0);
    for (int e = 0; e < 2; e++) io32(e ? 0x4001000 : 0x4000000, 0x00011F00);
    io16(0x4000304, 0x020F);
    snprintf(cur_what, sizeof cur_what, "still pictures");
    uint32_t still_bad = 0;
    for (int r = 0; r < 12 && !broken; r++) {
        set_video(1 + (r & 1), true);
        still(2);
        // unchanged: not drawn again (the turned picture again, or frameBuf's when a frame that showed both screens
        // left it there)
        uint32_t same0 = turn_same_n + turn_565_n, turned0 = turned_n;
        still(3);
        if (turned_n != turned0 || turn_same_n + turn_565_n != same0 + 3) {
            still_bad++;
            if (printed++ < 20) printf("out565: still %d: %u turned, %u not drawn of 3\n", r, turned_n - turned0,
                                       turn_same_n + turn_565_n - same0);
        }
        switch (r % 6) {                                     // ... until an input changes: turned again
        case 0: io16(0x5000000 + 2 * (1 + rnd() % 255), (uint16_t)(rnd() | 1)); io16(0x5000400 + 2 * (1 + rnd() % 255), (uint16_t)(rnd() | 1)); break;
        case 1: io16(0x4000010 + (rnd() & 3) * 4, (uint16_t)(rnd() & 0x1FF)); io16(0x4001010, (uint16_t)(rnd() & 0x1FF)); break;
        case 2: io16(0x7000002 + 8 * (rnd() & 0x7F), (uint16_t)rnd()); io16(0x7000402 + 8 * (rnd() & 0x7F), (uint16_t)rnd()); break;
        case 3: io16(0x6000000 + (rnd() & 0xFFFE), (uint16_t)rnd()); io16(0x6200000 + (rnd() & 0xFFFE), (uint16_t)rnd()); break;
        case 4: set_video(3, true); still(1); set_video(1 + (r & 1), true); break;
        default: io16(0x400006C, (uint16_t)(0x4001 + r)); io16(0x400106C, (uint16_t)(0x8001 + r)); break; // master brightness
        }
        turned0 = turned_n;
        still(1);
        if (turned_n == turned0 && r % 6 != 4) {            // (case 4: frameBuf's picture, handed out as RGB565)
            still_bad++;
            if (printed++ < 20) printf("out565: still %d: not turned again after a change (same %u)\n", r, turn_same_n);
        }
    }
    CHECK_EQ_U32(still_bad, 0);
    // frames with the CPUs running again (the game's own code: rockwrestler writes VRAM only in V-blank)
    io32(0x4000208, 1);
    for (Core *c : { A, C, T }) c->memory.write<uint32_t>(1, 0x4000208, 1);
    for (int f = 0; f < 6 && !broken; f++) {
        if (!frame(A) || !frame(C) || !frame(T)) break;
    }
    compare("frames after");
    turn3d();
    CHECK_EQ_U32(bad565, 0);
    CHECK_EQ_U32(sink_bad, 0);
    CHECK(frames565 > 80 && screens565 > 80 && sink_screens > 40 && exchanged == 0);
    printf("out565: RGB565: %u frame ends, %u screens equal to A's converted (%u bad), %u through the sink, %u frames "
           "exchanged after a swap, %u screens not compared (display mode 3)\n", frames565, screens565, bad565, sink_screens,
           exchanged, mode3_skipped);
    printf("out565: %d comparisons of the affine registers and the captured banks, %d differing; C sent %u strips\n", compares, differs, C->gpu.strips565);
    CHECK_EQ_U32(bad_turn, 0);
    CHECK(turned_n > 20 && turn_same_n > 0 && turn_cmp > 20);
    printf("out565: turn: %u turned, %u the last again, %u as RGB565, %u none; %u compared with A's converted (%u bad)\n",
           turned_n, turn_same_n, turn_565_n, turn_none_n, turn_cmp, bad_turn);
}
