/* ev_switch (ev1, DEVNOTES "The event diet"): the mechanics of the class S switches, which change slice-mode timing
 * and so have no oracle to be equal to. A core boots rockwrestler.nds (direct boot); the scheduler's events then run
 * with no CPU (Interpreter::runCoreNone's loop, bounded as in tests/suites/gx_dma).
 *  - dmanow (Dma::startDelay 0): an H-blank DMA's transfer is queued for the H-blank event's own cycle and runs in the
 *    same task loop; an immediate DMA started by a DMACNT write is queued for the write's cycle; with the default (1)
 *    both one cycle later. The transfers move the same words.
 *  - spuev (Spu::setLate): one NDS_SPU_SAMPLE event every N samples, N samples mixed at each (the tap ring grows by N),
 *    a SOUNDCNT read between two events mixes the samples due first, the event queue never holds more than one SPU
 *    event, a state saved and loaded goes on with the same events and samples.
 *  - dec13 spu-late (Spu::setDefer): with the ARM7 halted the SPU event is queued after the samples it may defer;
 *    drains, register accesses (a DMA's), a capture unit switched on, the ARM7 woken and state saves in the middle
 *    give the same samples, RAM and state bytes as one event a sample.
 *  - dec11 loose timing (core.cpp nds_loose): what a core built with it switches (gxFast 2, DMA starts at +0, silent
 *    mode 2), and the cartridge: a CPU reading a block word by word finds each next word ready at once (one event
 *    for the block's first word, not one a word), the same data; an armed DS-cartridge DMA keeps one event a word, and
 *    one enabled after the CPU read words itself still starts (Dma::writeDmaCnt -> CartridgeNds::looseDmaArmed). */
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
#include "../../../src/core/cpu/cpu_select.h"
#include "core/hle/snd_hle.h"
extern "C" uint32_t nds_spu_silent_open; // spu.cpp (FE_API 7: the open's NDS_OPT_SPU_SILENT)
extern "C" int noods_test_state_body(void *core, FILE *f); // noods_core.cpp: nds_core_state_load_fp's parts

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"

static Core *make_core() {
    void *mem = ::operator new(sizeof(Core), std::nothrow);
    if (!mem) return nullptr;
    memset(mem, 0, sizeof(Core));
    return new (mem) Core("/rom.nds");
}

static const uint32_t MAX_EVENTS = 64, MAX_TASKS_AT_ONE_TIME = 4096;
static int broken;

// the next event time's tasks, as Interpreter::runCoreNone runs them; returns the task of the last one run
static int next_time(Core *c, uint32_t *at, int *sawDma, int dmaTask) {
    c->globalCycles = c->events[0].cycles;
    if (at) *at = c->globalCycles;
    uint32_t tasks = 0;
    int last = -1;
    while (c->events[0].cycles <= c->globalCycles) {
        last = c->events[0].task;
        if (sawDma && last == dmaTask) *sawDma = 1;
        c->tasks[c->events[0].task]();
        c->events.erase(c->events.begin());
        if (++tasks > MAX_TASKS_AT_ONE_TIME || c->events.size() > MAX_EVENTS) {
            printf("ev_switch: runaway: %u tasks, %u events at cycle %u\n", tasks, (unsigned) c->events.size(), c->globalCycles);
            CHECK(0);
            broken = 1;
            return -1;
        }
    }
    return last;
}

static int frame(Core *c) {
    const uint32_t *fb[2];
    for (int k = 0; k < 10000; k++) {
        c->runCore();
        if (c->gpu.takeFrame(fb)) return 1;
    }
    CHECK(0);
    return 0;
}

static uint32_t queued(Core *c, int task) { // events of a task in the queue
    uint32_t n = 0;
    for (size_t i = 0; i < c->events.size(); i++) n += c->events[i].task == task;
    return n;
}
static uint32_t when(Core *c, int task) {
    for (size_t i = 0; i < c->events.size(); i++) if (c->events[i].task == task) return c->events[i].cycles;
    return 0xFFFFFFFF;
}

// dmanow: the H-blank DMA of channel 1 (RAM -> RAM, 4 words, repeating) and an immediate DMA on channel 2
static void test_dma(Core *c, uint32_t delay) {
    c->dma[0].startDelay = delay;
    c->memory.write<uint32_t>(0, 0x4000208, 0); // IME off
    for (uint32_t i = 0; i < 16; i++) c->memory.write<uint32_t>(0, 0x02100000 + i * 4, 0x11110000 + i);
    c->memory.write<uint32_t>(0, 0x40000BC, 0x02100000);
    c->memory.write<uint32_t>(0, 0x40000C0, 0x02110000);
    c->memory.write<uint32_t>(0, 0x40000C4, BIT(31) | (2u << 27) | BIT(25) | BIT(26) | 4); // H-blank, repeat, words
    int hblanks = 0, ok = 0;
    for (int k = 0; k < 4000 && hblanks < 20 && !broken; k++) {
        // stop at an H-blank of a visible line: its DMA must be queued for this cycle (dmanow) or the next
        bool hb = c->events[0].task == NDS_SCANLINE256 && c->gpu.readVCount() < 192;
        uint32_t t = c->events[0].cycles;
        int saw = 0;
        next_time(c, nullptr, &saw, DMA9_TRANSFER1);
        if (!hb) continue;
        hblanks++;
        if (delay == 0) ok += saw && !queued(c, DMA9_TRANSFER1);             // ran in the same task loop
        else ok += !saw && when(c, DMA9_TRANSFER1) == t + 1;                // queued one cycle on
    }
    CHECK_EQ_U32(hblanks, 20);
    CHECK_EQ_U32(ok, 20);
    c->memory.write<uint32_t>(0, 0x40000C4, 0);
    while (queued(c, DMA9_TRANSFER1) && !broken) next_time(c, nullptr, nullptr, 0);
    CHECK_EQ_U32(c->memory.read<uint32_t>(0, 0x02110008), 0x11110002); // the words moved
    // an immediate DMA from a DMACNT write: queued for the write's cycle (+0) or the next
    c->memory.write<uint32_t>(0, 0x40000C8, 0x02100020);
    c->memory.write<uint32_t>(0, 0x40000CC, 0x02120000);
    uint32_t g = c->globalCycles;
    c->memory.write<uint32_t>(0, 0x40000D0, BIT(31) | BIT(26) | 8);
    CHECK_EQ_U32(when(c, DMA9_TRANSFER2), g + delay);
    while (queued(c, DMA9_TRANSFER2) && !broken) next_time(c, nullptr, nullptr, 0);
    CHECK_EQ_U32(c->memory.read<uint32_t>(0, 0x0212001C), 0x1111000F);
    printf("ev_switch: dma start delay %u: %d of 20 H-blank DMAs where expected\n", delay, ok);
    c->dma[0].startDelay = 1;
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

// spuev: N samples an event; a read catches up; save/load goes on the same way
static void test_spu(Core *c, Core *d, uint32_t n) {
    c->spu.tapEnable();
    c->spu.setLate(n, &c->globalCycles);
    // the queued per-sample event becomes the first late one: run to it
    int events = 0;
    uint32_t avail0 = c->spu.tapAvail(), spuEvents = 0;
    for (int k = 0; k < 20000 && spuEvents < 40 && !broken; k++) {
        bool spu = c->events[0].task == NDS_SPU_SAMPLE;
        uint32_t t = c->events[0].cycles;
        next_time(c, nullptr, nullptr, 0);
        CHECK(queued(c, NDS_SPU_SAMPLE) == 1);
        if (!spu) continue;
        spuEvents++;
        if (spuEvents > 1) CHECK_EQ_U32(when(c, NDS_SPU_SAMPLE), t + 1024 * n); // the next one N samples on
        events++;
    }
    uint32_t got = c->spu.tapAvail() - avail0;
    // the first event mixed 1 sample (it was due at a sample's time), each later one N
    CHECK_EQ_U32(got, 1 + (spuEvents - 1) * n);
    // a SOUNDCNT read in between: the samples due mixed first (time half way to the next event; the save below is
    // made at that time too, as a frontend's between two events)
    uint32_t next = when(c, NDS_SPU_SAMPLE), before = c->spu.tapAvail();
    c->globalCycles = next - 1024 * n / 2;
    (void) c->memory.read<uint32_t>(1, 0x4000400);
    uint32_t due = (c->globalCycles - (next - 1024 * n)) / 1024; // samples after the last event up to now
    CHECK_EQ_U32(c->spu.tapAvail() - before, due);
    // save here, load into a second core, both go on: the same events and samples (the load finds the next sample
    // from the queued event and the time)
    long na = 0, nb = 0;
    uint8_t *a = save(c, "build/tests/ev_switch.A.state", &na);
    CHECK(a != nullptr);
    d->spu.tapEnable();
    d->spu.setLate(n, &d->globalCycles);
    d->saveStates.setPath("build/tests/ev_switch.A.state", false);
    CHECK(d->saveStates.loadState());
    uint8_t *b = save(d, "build/tests/ev_switch.B.state", &nb);
    CHECK(b && na == nb && !memcmp(a, b, na));
    free(a);
    free(b);
    for (int k = 0; k < 3000 && !broken; k++) {
        next_time(c, nullptr, nullptr, 0);
        next_time(d, nullptr, nullptr, 0);
    }
    a = save(c, "build/tests/ev_switch.A.state", &na);
    b = save(d, "build/tests/ev_switch.B.state", &nb);
    CHECK(a && b && na == nb && !memcmp(a, b, na));
    free(a);
    free(b);
    printf("ev_switch: spuev=%u: %u SPU events, %u samples, %u mixed by a read\n", n, spuEvents, got, due);
    c->spu.setLate(0, nullptr);
    d->spu.setLate(0, nullptr);
}

// dec13 spu-late (Spu::setDefer): two cores from the same state, c with one SPU event a sample, d deferring; a looping
// channel on main RAM, the ARM7 halted (its run function is not used here: events only), then at times between
// events on both: drains of the ring (the same samples, the same count), register writes and reads (a DMA's: the
// samples due mixed first), a capture unit switched on and off, the ARM7 woken (Interpreter::unhaltAct: nothing may
// stay deferred) and halted again, state saves (the same bytes). d's queue must hold its SPU event further on while
// the ARM7 is halted (fewer events) and at the next sample while it runs.
static uint32_t run_until(Core *c, uint32_t t, uint32_t *spuEvents) {
    uint32_t n = 0;
    while (!broken && (int32_t)(c->events[0].cycles - t) <= 0) {
        if (c->events[0].task == NDS_SPU_SAMPLE) n++;
        next_time(c, nullptr, nullptr, 0);
    }
    c->globalCycles = t;
    if (spuEvents) *spuEvents += n;
    return n;
}
static void test_defer(Core *c, Core *d) {
    long na = 0, nb = 0;
    uint8_t *a = save(c, "build/tests/ev_switch.A.state", &na), *b = nullptr;
    CHECK(a != nullptr);
    free(a);
    for (Core *k : { c, d }) { // both from the same bytes (the load puts test_spu's late event back at the next sample)
        k->saveStates.setPath("build/tests/ev_switch.A.state", false);
        CHECK(k->saveStates.loadState());
        k->spu.tapEnable();
        k->spu.setLazy(33); // the slice mode's windows (spu2; this suite's cores are built in exact mode)
    }
    c->spu.setDefer(0, &c->globalCycles);
    d->spu.setDefer(32, &d->globalCycles);
    Core *cs[2] = { c, d };
    for (Core *k : cs) { // a looping PCM16 channel and a one-shot PCM8 one on main RAM, the master volume
        for (uint32_t i = 0; i < 0x2000; i += 4) k->memory.write<uint32_t>(0, 0x02300000 + i, i * 0x9E3779B9u);
        for (uint32_t ch = 0; ch < 16; ch++) k->memory.write<uint32_t>(1, 0x4000400 + 16 * ch, 0); // the game's off
        k->memory.write<uint16_t>(1, 0x4000508, 0);
        k->memory.write<uint32_t>(1, 0x4000504, 0x200);       // SOUNDBIAS
        k->memory.write<uint32_t>(1, 0x4000500, 0x807F);      // SOUNDCNT: on, volume 127
        k->memory.write<uint32_t>(1, 0x4000404, 0x02300000);  // SOUND0SAD
        k->memory.write<uint32_t>(1, 0x4000408, 0x0000FD08);  // SOUND0TMR, PNT 0
        k->memory.write<uint32_t>(1, 0x400040C, 0x200);       // SOUND0LEN (words)
        k->memory.write<uint32_t>(1, 0x4000400, 0xA840407F);  // PCM16, looping, pan 64, volume 127, start
        k->interpreter[1].halt(0);
    }
    a = save(c, "build/tests/ev_switch.L.state", &na); // the state loaded by both at act 8 (the channel playing)
    CHECK(a != nullptr);
    free(a);
    uint32_t t = c->globalCycles, evC = 0, evD = 0, drains = 0, pendingSeen = 0, mixedByAccess = 0, saves = 0;
    uint32_t loads = 0, loads8 = 0, streamLoads = 0;
    int16_t ra[2 * 1024], rb[2 * 1024];
    uint32_t rnd = 12345;
    bool capOn = false;
    for (int step = 0; step < 1500 && !broken; step++) {
        rnd = rnd * 1103515245u + 12345u;
        t += 700 + (rnd >> 16) % 24000; // between events
        run_until(c, t, &evC);
        run_until(d, t, &evD);
        if (d->spu.deferPending()) pendingSeen++;
        bool pend = d->spu.deferPending();
        uint32_t act = (rnd >> 8) % 40; // 9..39: nothing (runs of deferred samples)
        if (!d->interpreter[1].halted) act = 4; // (the ARM7 woken by the last step halts again)
        else if (capOn) act = 3;                // (a capture unit switched on: off again; no read here, it would sync)
        if (act == 3) capOn = !capOn;
        for (Core *k : cs) {
            switch (act) {
            case 0: k->memory.write<uint32_t>(1, 0x4000408, 0xFD08 + ((rnd >> 4) & 0xFF)); break; // a timer reload
            case 1: (void) k->memory.read<uint32_t>(1, 0x4000400); break;                      // SOUND0CNT's busy bit
            case 2: k->memory.write<uint32_t>(1, 0x4000500, 0x8040 | ((rnd >> 3) & 0x3F)); break; // master volume
            case 3: // capture unit 0 on (into main RAM, mixer), or off
                k->memory.write<uint32_t>(1, 0x4000510, 0x02310000);
                k->memory.write<uint32_t>(1, 0x4000514, 0x100);
                k->memory.write<uint8_t>(1, 0x4000508, capOn ? 0x80 : 0x00);
                break;
            case 4: if (k->interpreter[1].halted) k->interpreter[1].unhalt(0); else k->interpreter[1].halt(0); break;
            case 5: k->memory.write<uint32_t>(1, 0x4000414, 0x02300800); // a one-shot PCM8 channel 1 from here
                    k->memory.write<uint32_t>(1, 0x4000418, 0xFE00);
                    k->memory.write<uint32_t>(1, 0x400041C, 0x20);
                    k->memory.write<uint32_t>(1, 0x4000410, 0x9040207F); break;
            case 8: // a state load: the samples deferred before it reach the ring first
                if (loads8 & 1) { // the frontend's stream load (nds_core_state_load_fp's state_body)
                    FILE *f = fopen("build/tests/ev_switch.L.state", "rb");
                    CHECK(f != nullptr);
                    if (f) {
                        CHECK_EQ_U32((uint32_t) noods_test_state_body(k, f), 0);
                        fclose(f);
                    }
                } else { // SaveStates::loadState (the path the tests' own saves use)
                    k->saveStates.setPath("build/tests/ev_switch.L.state", false);
                    CHECK(k->saveStates.loadState());
                }
                CHECK_EQ_U32(k->interpreter[1].spuWake, 0); // (no stale wake flag after either load)
                break;
            default: break;
            }
        }
        if (act == 8) {
            CHECK_EQ_U32(d->globalCycles, c->globalCycles);
            t = c->globalCycles;
            capOn = false;
            loads += pend;
            streamLoads += pend && (loads8 & 1);
            loads8++;
        }
        if (pend && act != 4 && act < 6) mixedByAccess++;
        if (!d->interpreter[1].halted) CHECK(!d->spu.deferPending()); // nothing deferred while the ARM7 runs
        if (act == 6 || act == 8 || step % 23 == 0) { // the frontend's drain
            uint32_t ga = c->spu.tapRead(ra, 1024), gb = d->spu.tapRead(rb, 1024);
            CHECK_EQ_U32(gb, ga);
            CHECK(ga == gb && !memcmp(ra, rb, ga * 4));
            drains++;
        }
        if (act == 7 || step % 97 == 0) { // a state save on both at this time: the same bytes
            a = save(c, "build/tests/ev_switch.A.state", &na);
            b = save(d, "build/tests/ev_switch.B.state", &nb);
            CHECK(a && b && na == nb && !memcmp(a, b, na));
            free(a);
            free(b);
            saves++;
        }
    }
    uint32_t ga = c->spu.tapRead(ra, 1024), gb = d->spu.tapRead(rb, 1024);
    CHECK(ga == gb && !memcmp(ra, rb, ga * 4));
    uint32_t ramDiff = 0; // the data and the capture buffer (0x02310000..)
    for (uint32_t i = 0; i < 0x12000; i += 4) ramDiff += c->memory.read<uint32_t>(0, 0x02300000 + i) != d->memory.read<uint32_t>(0, 0x02300000 + i);
    CHECK_EQ_U32(ramDiff, 0);
    printf("ev_switch: spudefer=32: %u SPU events against %u, %u times with samples deferred, %u accesses among them, "
        "%u loads among them (%u stream loads), %u drains, %u saves compared\n", evD, evC, pendingSeen, mixedByAccess, loads,
        streamLoads, drains, saves);
    CHECK(evD * 2 < evC && pendingSeen > 50 && mixedByAccess > 20 && loads > 5 && streamLoads > 2);
    for (Core *k : cs) {
        if (k->interpreter[1].halted) k->interpreter[1].unhalt(0);
        k->spu.setDefer(0, nullptr);
    }
}

// integ/r2 (snd_hle.cpp sndHleSpuSync): the audible SND HLE writes the sound registers while the ARM7 stays halted, at
// the ARM9's wake word (inside an ARM9 slice: a sample due inside the ARM9's block has not had its event yet) and
// inside its own event (a sample's event at the same cycle may be queued after it). Two cores from test_defer's state
// (a channel playing, the ARM7 halted), c one event a sample, d spudefer=32: the events run to a time b on both, then
// the access comes at a time a >= the next sample's (its event not run), as the HLE's does; then 64 samples more and
// the ring, RAM and state compared. Without the sync the cores part on most trials (d mixed that sample before the
// write, c after); with it never.
static uint32_t hle_trial(Core *c, Core *d, uint32_t rnd, bool sync) {
    Core *cs[2] = { c, d };
    for (Core *k : cs) {
        k->saveStates.setPath("build/tests/ev_switch.L.state", false);
        CHECK(k->saveStates.loadState());
        k->spu.tapEnable();
        k->spu.setLazy(33);
        if (!k->interpreter[1].halted) k->interpreter[1].halt(0);
    }
    c->spu.setDefer(0, &c->globalCycles);
    d->spu.setDefer(32, &d->globalCycles);
    uint32_t b = c->globalCycles + 40000 + rnd % 30000;
    run_until(c, b, nullptr);
    run_until(d, b, nullptr);
    uint32_t a = when(c, NDS_SPU_SAMPLE) + (rnd >> 8) % 3 * ((rnd >> 12) % 300); // (0: exactly the sample's cycle)
    for (Core *k : cs) {
        k->globalCycles = a; // the access's time; c's sample event at or before it not run (an ARM9 block's overshoot)
        if (sync) sndHleSpuSync(k);
        k->memory.write<uint32_t>(1, 0x4000408, 0xFD08 + ((rnd >> 4) & 0x3FF)); // what a driver iteration writes
        (void) k->memory.read<uint32_t>(1, 0x4000400);
    }
    uint32_t t = a + 64 * 1024;
    run_until(c, t, nullptr);
    run_until(d, t, nullptr);
    int16_t ra[2 * 1024], rb[2 * 1024];
    uint32_t ga = c->spu.tapRead(ra, 1024), gb = d->spu.tapRead(rb, 1024), bad = 0;
    bad += ga != gb || memcmp(ra, rb, ga * 4) != 0;
    long na = 0, nb = 0;
    uint8_t *x = save(c, "build/tests/ev_switch.A.state", &na), *y = save(d, "build/tests/ev_switch.B.state", &nb);
    CHECK(x && y);
    bad += !x || !y || na != nb || memcmp(x, y, na) != 0;
    free(x);
    free(y);
    return bad != 0;
}
static void test_defer_hle(Core *c, Core *d) {
    uint32_t rnd = 777, partedRaw = 0, partedSync = 0, early = nds_snd_hle_stats.spuSync, trials = 60;
    for (uint32_t i = 0; i < trials && !broken; i++) {
        rnd = rnd * 1103515245u + 12345u;
        partedRaw += hle_trial(c, d, rnd, false);
        partedSync += hle_trial(c, d, rnd, true);
    }
    early = nds_snd_hle_stats.spuSync - early;
    printf("ev_switch: HLE-time accesses with the ARM7 halted: %u of %u trials part without the sync, %u with it; %u "
           "sample events run ahead by the sync\n", partedRaw, trials, partedSync, early);
    CHECK(partedRaw > trials / 4); // (the hazard is there: the check below has teeth)
    CHECK_EQ_U32(partedSync, 0);
    CHECK(early >= trials);
    for (Core *k : { c, d }) {
        if (k->interpreter[1].halted) k->interpreter[1].unhalt(0);
        k->spu.setDefer(0, nullptr);
    }
}

// dec11 loose timing (core.cpp nds_loose): a core built with it in slice mode gets the batched lazy geometry drain,
// DMA starts at +0, silent mode 2 when built silent; without slice mode, or with loose=0, none of them
static void test_loose_build(void) {
    int slices0 = nds_cpu_slices, loose0 = nds_loose;
    uint32_t open0 = nds_spu_silent_open;
    for (int loose = 0; loose < 2; loose++)
        for (int slices = 0; slices < 2; slices++) {
            nds_cpu_slices = slices;
            nds_loose = loose;
            nds_spu_silent_open = 1; // the open's NDS_OPT_SPU_SILENT (no sound device)
            Core *c = make_core();
            CHECK(c && !c->error);
            if (!c) continue;
            uint32_t on = loose && slices;
            CHECK_EQ_U32(c->loose, on);
            CHECK_EQ_U32(c->gpu3D.gxFast, on ? 2 : 0);
            CHECK_EQ_U32(c->dma[0].startDelay, on ? 0 : 1);
            CHECK_EQ_U32(c->dma[1].startDelay, on ? 0 : 1);
            CHECK_EQ_U32(c->spu.silentMode(), on ? 2 : 1);
            c->~Core();
            ::operator delete(c);
        }
    nds_cpu_slices = slices0;
    nds_loose = loose0;
    nds_spu_silent_open = open0;
}

// dec11 loose timing, the cartridge: one 0x200-byte block of ROM data from `addr`. dma 0: "the CPU" reads every word
// (readRomDataIn, as a load of 0x4100010); 1: a DS-cartridge DMA (channel 0, 1 word a request, repeating) armed before
// the start reads them; 2: the CPU reads the first 4, then arms the DMA for the rest. Counts the CART9_WORD_READY
// events and the words the CPU found ready at once after a read of its own.
static void card_dma(Core *c, uint32_t word) {
    c->memory.write<uint32_t>(0, 0x40000B0, 0x04100010);
    c->memory.write<uint32_t>(0, 0x40000B4, 0x02130000 + 4 * word);
    // enabled, DS-cartridge start mode, 32-bit, repeat, source fixed, destination increment, 1 word
    c->memory.write<uint32_t>(0, 0x40000B8, BIT(31) | (5u << 27) | BIT(26) | BIT(25) | (2u << 23) | 1);
}
static void card_block(Core *c, uint32_t addr, uint32_t *out, int loose, int dma, uint32_t *events, uint32_t *atOnce) {
    CartridgeNds &cart = c->cartridgeNds;
    c->loose = (uint8_t)loose;
    c->dma[0].startDelay = loose ? 0 : 1;
    *events = *atOnce = 0;
    uint32_t cpuWords = dma == 0 ? 128 : dma == 1 ? 0 : 4, w = 0;
    for (uint32_t i = 0; i < 128; i++) c->memory.write<uint32_t>(0, 0x02130000 + 4 * i, 0);
    if (dma == 1) card_dma(c, 0);
    cart.writeRomCmdOutL(0, 0xFFFFFFFF, 0xB7u | ((addr >> 24) << 8) | (((addr >> 16) & 0xFF) << 16) | (((addr >> 8) & 0xFF) << 24));
    cart.writeRomCmdOutH(0, 0xFFFFFFFF, addr & 0xFF);
    cart.writeRomCtrl(0, 0xFFFFFFFF, BIT(31) | BIT(29) | (1u << 24)); // start, 0x200 bytes
    for (int k = 0; k < 20000 && (cart.readRomCtrl(0) & BIT(31)) && !broken; k++) {
        if (w < cpuWords && (cart.readRomCtrl(0) & BIT(23))) {
            out[w++] = cart.readRomDataIn(0);
            if (w == cpuWords && dma == 2) card_dma(c, w); // the rest by a DMA, enabled now
            else if (w < 128) *atOnce += (cart.readRomCtrl(0) & BIT(23)) != 0;
            continue;
        }
        if (c->events[0].task == CART9_WORD_READY) (*events)++;
        next_time(c, nullptr, nullptr, 0); // the scheduler's next event (the DMA, when armed, reads the word in its own)
    }
    CHECK(!(cart.readRomCtrl(0) & BIT(31))); // the block is done
    if (dma) {
        while (queued(c, DMA9_TRANSFER0) && !broken) next_time(c, nullptr, nullptr, 0);
        for (uint32_t i = cpuWords; i < 128; i++) out[i] = c->memory.read<uint32_t>(0, 0x02130000 + 4 * i);
        c->memory.write<uint32_t>(0, 0x40000B8, 0);
    }
    CHECK_EQ_U32(queued(c, CART9_WORD_READY), 0);
    c->loose = 0;
    c->dma[0].startDelay = 1;
}

static void test_card(Core *c) {
    static uint32_t a[128], b[128], d0[128], d1[128], m0[128], m1[128], rom[128];
    const uint32_t addr = 0x8400;
    memset(rom, 0xEE, sizeof rom);
    FILE *f = fopen(RW, "rb");
    CHECK(f && fseek(f, addr, SEEK_SET) == 0 && fread(rom, 4, 128, f) == 128);
    if (f) fclose(f);
    uint32_t ev0, on0, ev1, on1, evd0, ond0, evd1, ond1, evm0, onm0, evm1, onm1;
    card_block(c, addr, a, 0, 0, &ev0, &on0);
    card_block(c, addr, b, 1, 0, &ev1, &on1);
    card_block(c, addr, d0, 0, 1, &evd0, &ond0);
    card_block(c, addr, d1, 1, 1, &evd1, &ond1);
    card_block(c, addr, m0, 0, 2, &evm0, &onm0);
    card_block(c, addr, m1, 1, 2, &evm1, &onm1);
    CHECK(!memcmp(a, rom, sizeof rom));
    CHECK(!memcmp(b, rom, sizeof rom));
    CHECK(!memcmp(d0, rom, sizeof rom));
    CHECK(!memcmp(d1, rom, sizeof rom));
    CHECK(!memcmp(m0, rom, sizeof rom));
    CHECK(!memcmp(m1, rom, sizeof rom)); // (without Dma's looseDmaArmed call the DMA never starts: the block never ends)
    CHECK_EQ_U32(evm0, 128);
    CHECK_EQ_U32(onm0, 0);
    CHECK_EQ_U32(evm1, 1 + 124); // the first word's event, words 2-4 at once, then one a word from the DMA's enable on
    CHECK_EQ_U32(onm1, 3);
    CHECK_EQ_U32(ev0, 128); // exact: one event a word
    CHECK_EQ_U32(on0, 0);
    CHECK_EQ_U32(ev1, 1);   // loose: the first word's event only, the next one ready as soon as one is read
    CHECK_EQ_U32(on1, 127);
    CHECK_EQ_U32(evd0, 128); // an armed DS-cartridge DMA: one event a word either way
    CHECK_EQ_U32(evd1, 128);
    printf("ev_switch: card block: exact %u events / %u at once, loose %u / %u; with a cartridge DMA %u / %u; the DMA "
        "enabled after 4 words %u / %u\n", ev0, on0, ev1, on1, evd0, evd1, evm0, evm1);
}

void suite_run(void) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    CHECK(rom_flat_open(RW) == 0);
    nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
    CHECK(nds_core_open(&opt) == 0);
    nds_core_close();
    Core *c = make_core(), *d = make_core();
    CHECK(c && d && !c->error && !d->error);
    if (!c || !d) return;
    for (int f = 0; f < 20; f++) { if (!frame(c) || !frame(d)) break; }
    test_dma(c, 1);
    test_dma(c, 0);
    test_spu(c, d, 16);
    test_card(c);
    test_defer(c, d); // (after test_card: it leaves the SPU in windows of 33 and channels playing)
    test_defer_hle(c, d);
    test_loose_build();
    delete c;
    delete d;
}
