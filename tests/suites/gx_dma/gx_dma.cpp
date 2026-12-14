/* gx_dma (gx1, DEVNOTES "Device traffic and the scheduler"): the fast paths of the device-traffic track against the
 * generic code on the same inputs. Two cores boot rockwrestler.nds (direct boot) side by side: A with the fast paths
 * off (Dma::fastOff: NooDS's word loop through Memory::read/write -> writeFallback -> ioWrite9 -> writeGxFifo), B
 * with them on. Each scenario writes the same random geometry command stream into both cores' memory, programs the
 * same DMA, then runs the same scheduler events on both (no CPU runs: the event loop of Interpreter::runCoreNone),
 * and the whole state files are compared byte for byte (memory, FIFO, geometry engine, GXSTAT, DMA registers, the
 * event queue, the interrupt flags). B's fastRuns must move where the fast path applies and stay where it does not
 * (fallbacks: the destination incrementing or not GXFIFO, the source decrementing or fixed, half-words, the store
 * log); sources cross 4KB blocks, run from RAM into unmapped space, read I/O, palette, OAM, VRAM (mapped and not),
 * the GBA slot and addresses above the maps. */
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
#include <vector>
#include <algorithm>
#include "core/core.h"

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"

static Core *A, *B;
static uint32_t rng = 12345;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

static Core *make_core() {
    void *mem = ::operator new(sizeof(Core), std::nothrow);
    if (!mem) return nullptr;
    memset(mem, 0, sizeof(Core));
    return new (mem) Core("/rom.nds");
}

static void w32(uint32_t a, uint32_t v) { A->memory.write<uint32_t>(0, a, v, false); B->memory.write<uint32_t>(0, a, v, false); }
static void io32(uint32_t a, uint32_t v) { A->memory.write<uint32_t>(0, a, v); B->memory.write<uint32_t>(0, a, v); }
static void io8(uint32_t a, uint8_t v) { A->memory.write<uint8_t>(0, a, v); B->memory.write<uint8_t>(0, a, v); }

// Bounds that turn a runaway into a failed check (2026-11-29: an underflowed FIFO count made the state save write
// tens of GB, and the session went down twice): the event queue and the GX FIFO stay small in every scenario, and one
// event time runs a bounded number of tasks (a task that re-inserts itself at the same time would spin forever)
static const uint32_t MAX_EVENTS = 64, MAX_FIFO = 1024, MAX_TASKS_AT_ONE_TIME = 4096;
static int sane(Core *c, const char *what) {
    uint32_t ev = c->events.size(), ff = c->gpu3D.fifoSize();
    if (ev <= MAX_EVENTS && ff <= MAX_FIFO) return 1;
    printf("gx_dma: %s: core %c runaway: %u events, %u FIFO entries\n", what, c == A ? 'A' : 'B', ev, ff);
    return 0;
}
static int broken; // set once a bound failed: the remaining scenarios are skipped

// the scheduler's events due next, n times, as Interpreter::runCoreNone runs them
static void events(Core *c, int n) {
    for (int k = 0; k < n && !broken; k++) {
        c->globalCycles = c->events[0].cycles;
        uint32_t tasks = 0;
        while (c->events[0].cycles <= c->globalCycles) {
            c->tasks[c->events[0].task]();
            c->events.erase(c->events.begin());
            if (++tasks > MAX_TASKS_AT_ONE_TIME || !sane(c, "events")) {
                printf("gx_dma: events: %u tasks at cycle %u\n", tasks, c->globalCycles);
                CHECK(0);
                broken = 1;
                return;
            }
        }
    }
}
static void run_events(int n) { events(A, n); events(B, n); }

// one emulated frame with the CPUs running, bounded (a frame is a few runCore calls; 10,000 means it never ends)
static int frame(Core *c) {
    const uint32_t *fb[2];
    for (int k = 0; k < 10000; k++) {
        c->runCore();
        if (c->gpu.takeFrame(fb)) return sane(c, "frame");
    }
    printf("gx_dma: core %c: no frame in 10,000 runCore calls\n", c == A ? 'A' : 'B');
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

static int compares;
static void compare(const char *what) {
    CHECK(!broken && sane(A, what) && sane(B, what));
    if (broken || !sane(A, what) || !sane(B, what)) { broken = 1; return; } // never save a runaway state
    long na = 0, nb = 0;
    uint8_t *a = save(A, "build/tests/gx_dma.A.state", &na), *b = save(B, "build/tests/gx_dma.B.state", &nb);
    CHECK(a && b);
    CHECK_EQ_U32(na, nb);
    if (a && b && na == nb) {
        long at = -1;
        for (long i = 0; i < na; i++) if (a[i] != b[i]) { at = i; break; }
        if (at >= 0) printf("gx_dma: %s: states differ at byte %ld of %ld\n", what, at, na);
        CHECK(at < 0);
    }
    free(a);
    free(b);
    compares++;
}

// A random geometry command stream of about n words: packed command words (1-4 commands, now and then a 0x00 or
// an unknown command among them) and the parameters of each command
static const uint8_t counts[0x80] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 16, 12, 16, 12, 9, 3, 3, 0, 0, 0,
    1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 32, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};
static uint8_t pick(int flavour) {
    static const uint8_t common[] = { 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x22, 0x21, 0x24, 0x23,
                                      0x10, 0x15, 0x11, 0x13, 0x14, 0x17, 0x19, 0x1A, 0x1B, 0x1C, 0x29, 0x2A, 0x2B,
                                      0x40, 0x41, 0x40, 0x41, 0x30, 0x31, 0x32, 0x33, 0x60, 0x16, 0x18 };
    static const uint8_t rare[] = { 0x12, 0x70, 0x71, 0x72, 0x34, 0x00, 0x05, 0x45, 0x7F, 0x50 };
    uint32_t r = rnd();
    if (flavour && (r & 15) == 0) return rare[(r >> 4) % sizeof(rare)];
    if (!flavour && (r & 63) == 0) return rare[(r >> 6) % 4]; // pop / tests, no swap
    return common[(r >> 8) % sizeof(common)];
}
static uint32_t stream(uint32_t *out, uint32_t n, int flavour) {
    uint32_t k = 0;
    while (k + 40 < n) {
        int m = 1 + rnd() % 4;
        uint8_t c[4] = {};
        for (int i = 0; i < m; i++) c[i] = pick(flavour);
        out[k++] = c[0] | c[1] << 8 | c[2] << 16 | (uint32_t)c[3] << 24;
        for (int i = 0; i < m; i++) {
            if (!c[i]) break; // the packed word ends at a 0x00 (NooDS reads no further commands)
            for (int j = 0; j < counts[c[i] & 0x7F]; j++) {
                uint32_t v = rnd();
                if (c[i] == 0x40) v &= 3;                  // BEGIN_VTXS: the polygon type
                else if (c[i] >= 0x23 && c[i] <= 0x28) v &= 0x0FFF0FFF; // small coordinates
                else if (c[i] == 0x10) v &= 3;
                else if (c[i] == 0x12 || c[i] == 0x13 || c[i] == 0x14) v &= 0x3F;
                out[k++] = v;
            }
        }
    }
    while (k < n) out[k++] = 0; // padding: zero words with no packed command pending start nothing
    return k;
}

static uint32_t buf[8192];
static void put_stream(uint32_t addr, uint32_t n, int flavour, int stride = 4) {
    stream(buf, n, flavour);
    for (uint32_t i = 0; i < n; i++) w32(addr + i * stride, buf[i]);
}

// DMA3 of the ARM9: source, destination, control (enable set by the caller's cnt)
static void dma3(uint32_t src, uint32_t dst, uint32_t cnt) {
    io32(0x40000D4, src);
    io32(0x40000D8, dst);
    io32(0x40000DC, cnt);
}

#define EN BIT(31)
#define WORDS BIT(26)
#define DST_FIX (2u << 21)
#define DST_INC (0u << 21)
#define SRC_DEC (1u << 23)
#define SRC_FIX (2u << 23)
#define MODE_GX (7u << 27)
#define IRQ BIT(30)

// one scenario: the DMA, events until its runs are done (and the FIFO drains some), then the comparison
static void scenario(const char *what, uint32_t src, uint32_t dst, uint32_t cnt, int evs, int wantFast) {
    uint32_t f0 = B->dma[0].fastRuns;
    dma3(src, dst, cnt);
    run_events(evs);
    uint32_t runs = B->dma[0].fastRuns - f0;
    CHECK_EQ_U32(A->dma[0].fastRuns, 0);
    if (wantFast) CHECK(runs > 0); else CHECK_EQ_U32(runs, 0);
    if (wantFast ? runs == 0 : runs != 0) printf("gx_dma: %s: %u fast runs\n", what, runs);
    compare(what);
    // stop the channel (a repeating one keeps going) and let the engine drain
    io32(0x40000DC, 0);
    run_events(400);
    compare(what);
}

// gx1 step 5: EventQueue (descending array, the next event last) against NooDS's std::vector with upper_bound +
// insert, on random schedules: near and far events, equal times (the tie order), pops, the refill of a state load,
// clear, and more than the 64 inline events (the heap growth); every event compared in order after every operation
static void testEventQueue() {
    uint32_t bad = 0, ops = 0;
    for (int round = 0; round < 40; round++) {
        EventQueue q;
        std::vector<SchedEvent> ref;
        uint32_t now = 0, cap = round < 20 ? 24 : 300;
        for (int k = 0; k < 4000; k++) {
            uint32_t r = rnd() % 100;
            if (r < 55 && ref.size() < cap) {
                uint32_t d;
                switch (rnd() % 5) {
                    case 0: d = 1; break;
                    case 1: d = rnd() % 8; break;           // ties with the soonest
                    case 2: d = 2 * (rnd() % 64); break;
                    case 3: d = rnd() % 4096; break;
                    default: d = rnd() % 0x80000; break;
                }
                SchedEvent e(SchedTask(rnd() % MAX_TASKS), now + d);
                q.insertSorted(e);
                ref.insert(std::upper_bound(ref.begin(), ref.end(), e), e);
            }
            else if (r < 95 && !ref.empty()) {
                now = ref[0].cycles;
                q.erase(q.begin());
                ref.erase(ref.begin());
            }
            else if (r < 98) { // a state load's refill: clear, then push_back in order
                std::vector<SchedEvent> keep = ref;
                q.clear();
                for (auto &e : keep) q.push_back(e);
            }
            else { q.clear(); ref.clear(); }
            ops++;
            bad += q.size() != ref.size();
            for (size_t i = 0; i < ref.size() && i < q.size(); i++)
                bad += q[i].task != ref[i].task || q[i].cycles != ref[i].cycles;
            bad += q.headCycles != (ref.empty() ? 0xFFFFFFFFu : ref[0].cycles);
        }
    }
    CHECK_EQ_U32(bad, 0);
    printf("gx_dma: EventQueue %u operations against std::vector + upper_bound\n", ops);
}


// gx1 phase 2 (gxfast=1): B runs geometry commands when written. After the same DMAs, B's FIFO is empty and no
// GPU3D_COMMANDS event is pending as soon as the transfer is done; once A's FIFO has drained the geometry state
// (matrices, stacks, lists, registers: Gpu3D::saveState) must be the same. Then the GXFIFO IRQ against B's
// always-empty FIFO: level-triggered, an acknowledged request comes back while GXSTAT's mode asks for it.
static long gx_state(Core *c, uint8_t *buf, long max) {
    FILE *f = tmpfile();
    if (!f) return -1;
    c->gpu3D.saveState(f);
    long n = ftell(f);
    rewind(f);
    if (n > max || fread(buf, 1, n, f) != (size_t)n) n = -1;
    fclose(f);
    return n;
}
static int dma_busy(Core *c) { return (c->memory.read<uint32_t>(0, 0x40000DC) & EN) != 0; }
static int gx_pending(Core *c) {
    for (size_t i = 0; i < c->events.size(); i++) if (c->events[i].task == GPU3D_COMMANDS) return 1;
    return 0;
}
static void testGxFast(uint32_t R) {
    if (broken) return;
    io32(0x4000208, 0); // IME off
    io32(0x4000600, 0); // FIFO IRQ off
    events(A, 3000); events(B, 3000); // both FIFOs drained, the frames' DMAs done
    B->gpu3D.gxFast = true;
    static uint8_t sa[1 << 20], sb[1 << 20];
    struct { uint32_t n, cnt; } runs[] = {
        { 118, EN | WORDS | DST_FIX | 118 }, { 900, EN | WORDS | DST_FIX | 900 },
        { 6000, EN | WORDS | DST_FIX | MODE_GX | 6000 }, { 3000, EN | WORDS | DST_FIX | MODE_GX | 3000 },
    };
    int same = 0, emptyAfter = 0;
    for (auto &r : runs) {
        put_stream(R + 0x10000, r.n, 0);
        dma3(R + 0x10000, 0x4000400, r.cnt);
        int k = 0;
        while (dma_busy(B) && k++ < 100) events(B, 1);
        emptyAfter += !dma_busy(B) && B->gpu3D.fifoSize() == 0 && !gx_pending(B);
        k = 0;
        while ((dma_busy(A) || A->gpu3D.fifoSize() != 0) && k++ < 20000) events(A, 1);
        long na = gx_state(A, sa, sizeof sa), nb = gx_state(B, sb, sizeof sb);
        same += na > 0 && na == nb && !memcmp(sa, sb, na);
        if (broken) return;
    }
    CHECK_EQ_U32(emptyAfter, 4);
    CHECK_EQ_U32(same, 4);
    // the IRQ: mode 2 (FIFO empty) raises IF bit 21 at the GXSTAT write; an acknowledge brings it straight back;
    // mode 0 and an acknowledge clear it
    B->memory.write<uint32_t>(0, 0x4000214, BIT(21));
    B->memory.write<uint32_t>(0, 0x4000600, 2u << 30);
    uint32_t if1 = B->interpreter[0].readIrf(0) & BIT(21);
    B->memory.write<uint32_t>(0, 0x4000214, BIT(21));
    uint32_t if2 = B->interpreter[0].readIrf(0) & BIT(21);
    B->memory.write<uint32_t>(0, 0x4000600, 0);
    B->memory.write<uint32_t>(0, 0x4000214, BIT(21));
    uint32_t if3 = B->interpreter[0].readIrf(0) & BIT(21);
    CHECK(if1 && if2 && !if3);
    printf("gx_dma: gxfast: %d of 4 DMAs left an empty FIFO, %d of 4 geometry states equal; IRQ level %u %u %u\n",
           emptyAfter, same, !!if1, !!if2, !!if3);

    // gxfast=2 (batched lazy drain): zero GPU3D_COMMANDS scheduled; observer readGxStat() drains to empty and
    // matches A's exact geometry state across all 4 DMAs; GXFIFO IRQ triggers identically.
    B->gpu3D.gxFast = 2;
    int same2 = 0, empty2 = 0, noEv2 = 0;
    for (auto &r : runs) {
        put_stream(R + 0x10000, r.n, 0);
        dma3(R + 0x10000, 0x4000400, r.cnt);
        int k = 0;
        while (dma_busy(B) && k++ < 100) events(B, 1);
        noEv2 += !dma_busy(B) && !gx_pending(B);
        (void)B->gpu3D.readGxStat(); // observer drains any remaining batched commands
        empty2 += B->gpu3D.fifoSize() == 0;
        k = 0;
        while ((dma_busy(A) || A->gpu3D.fifoSize() != 0) && k++ < 20000) events(A, 1);
        long na = gx_state(A, sa, sizeof sa), nb = gx_state(B, sb, sizeof sb);
        same2 += na > 0 && na == nb && !memcmp(sa, sb, na);
        if (broken) return;
    }
    CHECK_EQ_U32(noEv2, 4);
    CHECK_EQ_U32(empty2, 4);
    CHECK_EQ_U32(same2, 4);
    B->memory.write<uint32_t>(0, 0x4000214, BIT(21));
    B->memory.write<uint32_t>(0, 0x4000600, 2u << 30);
    uint32_t if2_1 = B->interpreter[0].readIrf(0) & BIT(21);
    B->memory.write<uint32_t>(0, 0x4000214, BIT(21));
    uint32_t if2_2 = B->interpreter[0].readIrf(0) & BIT(21);
    B->memory.write<uint32_t>(0, 0x4000600, 0);
    B->memory.write<uint32_t>(0, 0x4000214, BIT(21));
    uint32_t if2_3 = B->interpreter[0].readIrf(0) & BIT(21);
    CHECK(if2_1 && if2_2 && !if2_3);
    printf("gx_dma: gxfast=2: %d of 4 DMAs scheduled 0 events, %d empty after readGxStat, %d equal; IRQ level %u %u %u\n",
           noEv2, empty2, same2, !!if2_1, !!if2_2, !!if2_3);
    B->gpu3D.gxFast = 0;
}

void suite_run(void) {
    setvbuf(stdout, nullptr, _IONBF, 0); // a killed run still shows how far it got
    testEventQueue();
    CHECK(rom_flat_open(RW) == 0);
    nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
    CHECK(nds_core_open(&opt) == 0); // the Settings of a frontend core
    nds_core_close();
    A = make_core();
    B = make_core();
    CHECK(A && B && !A->error && !B->error);
    if (!A || !B) return;
    A->dma[0].fastOff = true;
    for (int f = 0; f < 20; f++) {
        if (!frame(A) || !frame(B)) break;
    }
    compare("boot");
    io32(0x4000208, 0); // IME off: the IRQ requests stay in IF (compared), no handler runs
    io32(0x4000600, 0); // GXSTAT: FIFO IRQ off

    const uint32_t R = 0x02100000; // main RAM, away from the DTCM (0x027C0000) and the game's code
    // immediate DMAs into GXFIFO as Platinum and NSMB make them, from the FIFO idle and from a busy FIFO
    put_stream(R, 118, 0);
    scenario("immediate 118 words, idle FIFO", R, 0x4000400, EN | WORDS | DST_FIX | 118, 8, 1);
    for (int i = 0; i < 6; i++) {
        put_stream(R + 0x800, 118, 0);
        dma3(R + 0x800, 0x4000400, EN | WORDS | DST_FIX | 118);
        run_events(1 + i);
        put_stream(R + 0x2000, 200, 0);
        scenario("immediate on a busy FIFO", R + 0x2000, 0x4000400, EN | WORDS | DST_FIX | IRQ | 200, 3, 1);
    }
    // a run across 4KB blocks, an unaligned source, the GXFIFO mirrors 0x4000404-0x400043F
    put_stream(R + 0x3000 - 40, 300, 0);
    scenario("across a 4KB block", R + 0x3000 - 40, 0x4000400, EN | WORDS | DST_FIX | 300, 6, 1);
    put_stream(R + 0x5000, 200, 0);
    scenario("unaligned source", R + 0x5002, 0x4000400, EN | WORDS | DST_FIX | 199, 6, 1);
    put_stream(R + 0x6000, 150, 0);
    scenario("GXFIFO mirror 0x404", R + 0x6000, 0x4000404, EN | WORDS | DST_FIX | 150, 6, 1);
    put_stream(R + 0x7000, 150, 0);
    scenario("GXFIFO mirror 0x43E", R + 0x7000, 0x400043E, EN | WORDS | DST_FIX | 150, 6, 1);
    // mode 7 (GXFIFO DMA, MKDS): 112-word runs, retriggered as the FIFO drains; long, repeating, with the rare
    // commands (matrix pop, tests, swap, unknown and 0x00 commands)
    for (int fl = 0; fl < 2; fl++) {
        put_stream(R + 0x10000, 6000, fl);
        scenario(fl ? "GXFIFO DMA 6000 words, rare commands" : "GXFIFO DMA 6000 words", R + 0x10000, 0x4000400,
                 EN | WORDS | DST_FIX | MODE_GX | IRQ | 6000, 3000, 1);
    }
    put_stream(R + 0x20000, 4000, 0);
    scenario("GXFIFO DMA repeating", R + 0x20000, 0x4000400, EN | WORDS | DST_FIX | MODE_GX | BIT(25) | 400, 1500, 1);
    // an overfull FIFO: 900 words at once (the CPU halt at 256 entries, the ring past 512)
    put_stream(R + 0x30000, 900, 0);
    scenario("immediate 900 words", R + 0x30000, 0x4000400, EN | WORDS | DST_FIX | 900, 4, 1);
    // sources the fast path reads through Memory::read: from the end of RAM on into shared WRAM (unmapped for
    // the ARM9 at WRAMCNT 3), I/O, palette, VRAM (LCDC-mapped bank A, then unmapped), OAM, the GBA slot, above
    // the maps (0x10000000, the BIOS at 0xFFFF0000)
    put_stream(0x02FFFF00, 64, 0);
    scenario("RAM end into WRAM", 0x02FFFF00, 0x4000400, EN | WORDS | DST_FIX | 200, 6, 1);
    scenario("I/O source", 0x04000000, 0x4000400, EN | WORDS | DST_FIX | 64, 6, 1);
    stream(buf, 256, 0);
    for (int i = 0; i < 256; i++) w32(0x05000000 + i * 4, buf[i]);
    scenario("palette source", 0x05000000, 0x4000400, EN | WORDS | DST_FIX | 256, 6, 1);
    io8(0x4000240, 0x80); // VRAM A at LCDC 0x06800000
    put_stream(0x06800000 + 0xFF00, 200, 0);
    scenario("VRAM (LCDC) source", 0x06800000 + 0xFF00, 0x4000400, EN | WORDS | DST_FIX | 200, 6, 1);
    io8(0x4000240, 0x00);
    scenario("VRAM unmapped source", 0x06800000 + 0xFF00, 0x4000400, EN | WORDS | DST_FIX | 100, 6, 1);
    scenario("OAM source", 0x07000000, 0x4000400, EN | WORDS | DST_FIX | 128, 6, 1);
    scenario("GBA slot source", 0x08000000, 0x4000400, EN | WORDS | DST_FIX | 64, 6, 1);
    scenario("above the maps", 0x0FFFFF80, 0x4000400, EN | WORDS | DST_FIX | 64, 6, 1);
    scenario("BIOS", 0xFFFF0000, 0x4000400, EN | WORDS | DST_FIX | 64, 6, 1);
    // the fallbacks: the generic loop on both cores
    put_stream(R + 0x40000, 600, 0);
    scenario("destination incrementing", R + 0x40000, 0x4000400, EN | WORDS | DST_INC | 16, 6, 0);
    scenario("destination MTX_MODE", R + 0x40000, 0x4000440, EN | WORDS | DST_FIX | 16, 6, 0);
    scenario("source decrementing", R + 0x40000 + 2000, 0x4000400, EN | WORDS | DST_FIX | SRC_DEC | 300, 6, 0);
    scenario("source fixed", R + 0x40000, 0x4000400, EN | WORDS | DST_FIX | SRC_FIX | 40, 6, 0);
    scenario("half-words", R + 0x40000, 0x4000400, EN | DST_FIX | 200, 6, 0);
    scenario("into RAM", R + 0x40000, R + 0x50000, EN | WORDS | DST_INC | 300, 6, 0);
    A->memory.blkLog = B->memory.blkLog = 1;
    scenario("store log on", R + 0x40000, 0x4000400, EN | WORDS | DST_FIX | 300, 6, 0);
    A->memory.blkLog = B->memory.blkLog = 0;
    // and the frames on from here, both cores running their CPUs again
    for (int f = 0; f < 10; f++) {
        if (!frame(A) || !frame(B)) break;
    }
    compare("frames after");
    testGxFast(R);
    printf("gx_dma: %d state comparisons, %u fast transfers\n", compares, B->dma[0].fastRuns);
}
