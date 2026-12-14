/* line_quick (ev1, DEVNOTES "The event diet"): the scanline events' quick paths (Gpu::scanline256 / scanline355 on
 * the usual lines) against NooDS's full functions on the same inputs. Two cores boot rockwrestler.nds (direct boot)
 * side by side: A with the quick paths off (Gpu::lineQuickOff: every line through scanline256Full / scanline355Full),
 * B with them on. Each scenario writes the same register settings into both (DISPSTAT of both CPUs with the H-blank,
 * V-blank and V-counter IRQ enables and match lines, DISPCNT of both engines: display mode 0-3, BG mode 0-7, BG2/BG3
 * on, 3D on; the affine BG2/BG3 parameters, master brightness, the window lines, DMA channels in H-blank and V-blank
 * mode, DISPCAPCNT and the VRAM bank it writes, POWCNT1's swap; the frontend's shown screens and frameskip; a 3D
 * invalidate), then runs the same scheduler events on both (no CPU runs: Interpreter::runCoreNone's loop) and
 * compares the whole state files (registers, the event queue, IF, DMA), the 2D engines' internal affine registers
 * and framebuffers, the GPU's line bookkeeping that is not in the state file (Gpu::lineFields: the frame's latch,
 * the skipped 2D lines, the 3D lines recorded as missed, dirty3D, stale3D, draw3D) and the video counters, after
 * every scenario, and that the masks the quick paths read are up to date (Dma::armed, Gpu2D::skipPlan). B's quick
 * paths must have run (Gpu::quickLines) and A's never. Every loop is bounded; a state is
 * never saved past a bound (tests/suites/gx_dma's guards: the runaway of 2026-11-29). */
extern "C" {
#include "check.h"
#include "rom_flat.h"
#include "fe_api.h"
int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }
}
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include "core/core.h"

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"

static Core *A, *B;
static uint32_t rng = 777;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

static Core *make_core() {
    void *mem = ::operator new(sizeof(Core), std::nothrow);
    if (!mem) return nullptr;
    memset(mem, 0, sizeof(Core));
    return new (mem) Core("/rom.nds");
}

static void io16(uint32_t a, uint16_t v) { A->memory.write<uint16_t>(0, a, v); B->memory.write<uint16_t>(0, a, v); }
static void io32(uint32_t a, uint32_t v) { A->memory.write<uint32_t>(0, a, v); B->memory.write<uint32_t>(0, a, v); }
static void io8(uint32_t a, uint8_t v) { A->memory.write<uint8_t>(0, a, v); B->memory.write<uint8_t>(0, a, v); }
static void io16_7(uint32_t a, uint16_t v) { A->memory.write<uint16_t>(1, a, v); B->memory.write<uint16_t>(1, a, v); }

static const uint32_t MAX_EVENTS = 64, MAX_TASKS_AT_ONE_TIME = 4096;
static int broken;
static int sane(Core *c, const char *what) {
    if (c->events.size() <= MAX_EVENTS) return 1;
    printf("line_quick: %s: core %c runaway: %u events\n", what, c == A ? 'A' : 'B', (unsigned) c->events.size());
    return 0;
}

// the scheduler's events due next, n times, as Interpreter::runCoreNone runs them
static void events(Core *c, int n) {
    for (int k = 0; k < n && !broken; k++) {
        c->globalCycles = c->events[0].cycles;
        uint32_t tasks = 0;
        while (c->events[0].cycles <= c->globalCycles) {
            c->tasks[c->events[0].task]();
            c->events.erase(c->events.begin());
            if (++tasks > MAX_TASKS_AT_ONE_TIME || !sane(c, "events")) {
                printf("line_quick: events: %u tasks at cycle %u\n", tasks, c->globalCycles);
                CHECK(0);
                broken = 1;
                return;
            }
        }
    }
}
static void run_events(int n) { events(A, n); events(B, n); }

// one emulated frame with the CPUs running, bounded (10,000 runCore calls means it never ends)
static int frame(Core *c) {
    const uint32_t *fb[2];
    for (int k = 0; k < 10000; k++) {
        c->runCore();
        if (c->gpu.takeFrame(fb)) return sane(c, "frame");
    }
    printf("line_quick: core %c: no frame in 10,000 runCore calls\n", c == A ? 'A' : 'B');
    CHECK(0);
    return 0;
}

static uint8_t *save(Core *c, const char *path, long *size) {
    c->saveStates.setPath(path, false);
    if (!c->saveStates.saveState()) return nullptr;
    FILE *f = fopen(path, "rb");
    if (!f) return nullptr;
    fseek(f, 0, SEEK_END);
    *size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc(*size);
    if (buf && fread(buf, 1, *size, f) != (size_t)*size) { free(buf); buf = nullptr; }
    fclose(f);
    return buf;
}

static int compares, differs;
static void compare(const char *what) {
    CHECK(!broken && sane(A, what) && sane(B, what));
    if (broken || !sane(A, what) || !sane(B, what)) { broken = 1; return; } // never save a runaway state
    int bad = 0;
    long na = 0, nb = 0;
    uint8_t *a = save(A, "build/tests/line_quick.A.state", &na), *b = save(B, "build/tests/line_quick.B.state", &nb);
    CHECK(a && b);
    CHECK_EQ_U32(na, nb);
    if (a && b && na == nb) {
        long at = -1;
        for (long i = 0; i < na; i++) if (a[i] != b[i]) { at = i; break; }
        if (at >= 0) { printf("line_quick: %s: states differ at byte %ld of %ld\n", what, at, na); bad = 1; }
    }
    free(a);
    free(b);
    for (int e = 0; e < 2; e++) {
        for (int i = 0; i < 4; i++)
            if (A->gpu2D[e].readInternal(i) != B->gpu2D[e].readInternal(i)) {
                printf("line_quick: %s: engine %d internal register %d %d / %d\n", what, e, i, A->gpu2D[e].readInternal(i),
                       B->gpu2D[e].readInternal(i));
                bad = 1;
            }
        if (memcmp(A->gpu2D[e].getFramebuffer(), B->gpu2D[e].getFramebuffer(), 256 * 192 * 4)) {
            printf("line_quick: %s: engine %d framebuffers differ\n", what, e);
            bad = 1;
        }
    }
    uint32_t fa[Gpu::LINE_FIELDS], fb[Gpu::LINE_FIELDS];
    A->gpu.lineFields(fa);
    B->gpu.lineFields(fb);
    for (int i = 0; i < Gpu::LINE_FIELDS; i++)
        if (fa[i] != fb[i]) { printf("line_quick: %s: line field %d %08x / %08x\n", what, i, fa[i], fb[i]); bad = 1; }
    for (Core *c : { A, B }) // the derived masks that the quick paths read (Dma::armed, Gpu2D::skipPlan) up to date
        for (int k = 0; k < 2; k++)
            if (!c->dma[k].armedOk() || !c->gpu2D[k].skipPlanOk()) {
                printf("line_quick: %s: core %c: DMA %d armed mask or engine %d skip plan stale\n", what, c == A ? 'A' : 'B', k, k);
                bad = 1;
            }
    const Gpu::VideoStats &va = A->gpu.videoStats(), &vb = B->gpu.videoStats();
    if (memcmp(&va, &vb, sizeof va)) { printf("line_quick: %s: video counters differ\n", what); bad = 1; }
    CHECK(!bad);
    differs += bad;
    compares++;
}

// a random setting of everything the scanline events read
static void settings(int flavour) {
    uint32_t r = rnd();
    // DISPSTAT, both CPUs: IRQ enables (bits 3-5) now and then, the V-count match line (bits 7-15)
    for (int c = 0; c < 2; c++) {
        uint32_t s = 0;
        if ((r >> (c * 4)) & 1) s |= BIT(4);           // H-blank IRQ
        if ((r >> (c * 4 + 1)) & 1) s |= BIT(3);       // V-blank IRQ
        if ((r >> (c * 4 + 2)) & 1) s |= BIT(5);       // V-count IRQ
        uint32_t line = rnd() % 263;
        s |= ((line & 0xFF) << 8) | ((line & 0x100) >> 1);
        if (c == 0) io16(0x4000004, s); else io16_7(0x4000004, s);
    }
    // DISPCNT of both engines: display mode (3 rarely), BG mode, BG2/BG3 on, 3D on (engine A)
    for (int e = 0; e < 2; e++) {
        uint32_t d = rnd();
        uint32_t mode = (d & 15) == 0 ? 3 : (d & 15) < 3 ? 0 : (d & 15) < 5 ? 2 : 1;
        uint32_t v = (mode << 16) | ((d >> 4) & 7) | (d & (BIT(10) | BIT(11) | BIT(8) | BIT(9) | BIT(12)));
        if (e == 0 && (d & BIT(20))) v |= BIT(3);
        io32(e ? 0x4001000 : 0x4000000, v);
        // affine BG2/BG3: PA-PD, X, Y
        uint32_t base = e ? 0x4001000 : 0x4000000;
        for (int bg = 0; bg < 2; bg++) {
            for (int k = 0; k < 4; k++) io16(base + 0x20 + bg * 0x10 + k * 2, (uint16_t)(rnd() & 0x3FF) - 0x200);
            if (rnd() & 1) { io32(base + 0x28 + bg * 0x10, rnd() & 0x0FFFFFFF); io32(base + 0x2C + bg * 0x10, rnd() & 0x0FFFFFFF); }
        }
        // master brightness (now and then on), window lines
        io16(base + 0x6C, (rnd() & 3) ? 0 : (uint16_t)((rnd() & 0xC01F)));
        io16(base + 0x44, (uint16_t)(rnd() & 0xFFFF));
        io16(base + 0x46, (uint16_t)(rnd() & 0xFFFF));
    }
    // DMAs of the ARM9 in H-blank (2) and V-blank (1) mode, from RAM into RAM, repeating now and then
    for (int ch = 1; ch < 3; ch++) {
        uint32_t mode = (rnd() % 3); // 0: off, 1: V-blank, 2: H-blank
        uint32_t cnt = mode ? (BIT(31) | (mode << 27) | ((rnd() & 1) ? BIT(25) : 0) | (1 + rnd() % 8)) : 0;
        io32(0x40000B0 + ch * 12, 0x02100000 + (rnd() & 0xFFC));
        io32(0x40000B4 + ch * 12, 0x02110000 + ch * 0x1000 + (rnd() & 0xFFC));
        io32(0x40000B8 + ch * 12, 0);
        io32(0x40000B8 + ch * 12, cnt);
    }
    // display capture: requested now and then, into bank A or B, mapped to LCDC or not
    if (flavour == 1 || (rnd() & 7) == 0) {
        io8(0x4000240, (rnd() & 1) ? 0x80 : 0x81);
        io32(0x4000064, BIT(31) | ((rnd() & 1) << 16) | (rnd() & 0x3F1F1F) | ((rnd() & 3) << 29) | ((rnd() & 1) << 24));
    }
    io16(0x4000304, (uint16_t)(0x020F | ((rnd() & 1) << 15))); // POWCNT1: LCDs, engines, the swap bit
    // the frontend: shown screens and frameskip (read at line 0 and 215)
    uint32_t sh = rnd() % 4;
    bool render = flavour != 2 && (rnd() % 3) != 0;
    A->gpu.setVideo(sh, render);
    B->gpu.setVideo(sh, render);
    if (rnd() & 1) { A->gpu.invalidate3D(); B->gpu.invalidate3D(); }
}

void suite_run(void) {
    setvbuf(stdout, nullptr, _IONBF, 0); // a killed run still shows how far it got
    CHECK(rom_flat_open(RW) == 0);
    nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
    CHECK(nds_core_open(&opt) == 0); // the Settings of a frontend core
    nds_core_close();
    A = make_core();
    B = make_core();
    CHECK(A && B && !A->error && !B->error);
    if (!A || !B) return;
    A->gpu.lineQuickOff = true;
    for (int f = 0; f < 20; f++) {
        if (!frame(A) || !frame(B)) break;
    }
    compare("boot");
    io32(0x4000208, 0); // IME off on both CPUs: the IRQ requests stay in IF (compared), no handler runs
    A->memory.write<uint32_t>(1, 0x4000208, 0);
    B->memory.write<uint32_t>(1, 0x4000208, 0);

    char what[64];
    for (int s = 0; s < 120 && !broken; s++) {
        settings(s % 7 == 3 ? 1 : s % 5 == 4 ? 2 : 0);
        int evs = 40 + rnd() % 900; // up to about a frame and a half of line and sample events
        run_events(evs);
        snprintf(what, sizeof what, "scenario %d (%d events)", s, evs);
        compare(what);
    }
    // a few frames with the CPUs running again
    for (int f = 0; f < 6 && !broken; f++) {
        if (!frame(A) || !frame(B)) break;
    }
    compare("frames after");
    CHECK_EQ_U32(A->gpu.quickLines, 0);
    CHECK(B->gpu.quickLines > 0);
    printf("line_quick: %d comparisons, %d differing; B took the quick paths %u times (A %u)\n", compares, differs,
           B->gpu.quickLines, A->gpu.quickLines);
}
