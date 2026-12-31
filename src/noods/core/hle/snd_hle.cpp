/* snd_hle: the audible ARM7 SND HLE's layer (snd_hle.h): SndDrv's port on the machine, its scheduler task, the engage,
 * the lists, the handoff to the real driver, the 'A7S3' state trailer, and sndScanDriver. Linked after every other
 * object (Makefile SND_COLD_SRCS, src/core/sram/cold_tail_*.ld), compiled without unwind tables: with the key off
 * none of it runs and nothing else moves for it. */
#include <cstdlib>
#include <cstring>
#include <new>
#include "snd_hle.h"
#include "../../../prof/prof.h"
#include "../../../common/code_hash.h"

extern "C" {
int nds_snd_hle = 0; // the audible SND HLE (hle_arm7.h): off unless the settings' hidden key or sndhle= turns it on
SndHleStats nds_snd_hle_stats;
#ifndef __arm__
extern int32_t (*nds_snd_phase)(void); // snd_shadow.cpp
#endif
}

// "A7S3": the audible layer's state trailer (Arm7SndAud + SndDrvState), before the A7S2 one; state version 14
static const uint32_t k_aud_magic = 0x33533741u;
static const int32_t k_snd_period = 2728 * 64; // SND_PROC_INTERVAL: 2,728 OS ticks of 64 cycles (192 Hz)
// The real driver's timing as the ARM9 and the speakers see it (perf/snd-hle2 3, FINDINGS Part 53; scheduler cycles,
// measured on the PC build against the real driver): from its interval alarm's tick to SND_SeqMain's entry 4,625
// (MKDS), 4,636 (NSMB), 4,802 (Platinum), its register writes 1-3 samples (1,024 cycles each) after that: the HLE's
// iteration comes k_snd_iter_lag after the tick (PCM lag 0-1 sample). An SND alarm's PXI word reaches the ARM9
// 10,196 cycles after that tick + the alarm's own ticks (OS_GetTick in SND_StartTimer, the OS alarm's IRQ and
// handler): k_snd_alarm_lag after the HLE's iteration.
static const int32_t k_snd_iter_lag = 5650;
static const int32_t k_snd_alarm_lag = 10196 - k_snd_iter_lag;
// (sound/resume) of those 10,196 cycles the part from the OS alarm's tick to the PXI word: at most from SND_SeqMain's
// entry (SND_CommandProc's SND_StartTimer runs before it)
static const int32_t k_snd_alarm_irq = 10196 - 4625;
// The driver builds the shadow gate (tests/suites/snd_shadow_games) found write-identical: sndScanDriver's hash.
// A game whose driver is not here keeps the real ARM7 (sndhle=3 runs it anyway: the gate's way to verify one).
static const uint32_t k_snd_known[] = {
    0xF6C22F9Eu, // New Super Mario Bros. (11,812 iterations, 44,456 writes)
    0x89E715AAu, // Mario Kart DS (decibel table entry 0 = -723; 7,769 iterations, 36,012 writes)
    0xA48B281Cu, // Pokemon Platinum (62,156 iterations, 432,755 writes)
};
// A test's switch (headless sndfail=N): the audible driver's Nth periodic iteration meets "something it does not do"
uint32_t nds_snd_hle_failat = 0;
// A test's switch (headless sndforget=1): no driver is a known one (a game whose driver k_snd_known does not list)
int nds_snd_hle_forget = 0;
// A test's switch (headless sndunseen=KIND:VALUE): strict mode with one item of k_seen taken out (a game's own use of
// it then meets the refusal a never-compared item meets)
static SndDrvAllow g_allow_test;
static bool g_allow_test_on;

static inline bool inMainRam(uint32_t a, uint32_t size) {
    return a >= 0x02000000u && a < 0x02400000u && size <= 0x02400000u - a;
}

// (sound/resume) Which driver plays and why (nds_snd_hle_why, the frontend's "D sound" line): the last change's kind
// {kind, frame (~0 inside a state's load), two numbers}; g_note_seq counts the changes
enum { NOTE_INIT = SND_WHY_INIT, NOTE_RESUMED = SND_WHY_RESUMED, NOTE_TRAILER = SND_WHY_TRAILER, NOTE_WAIT = SND_WHY_WAIT,
       NOTE_UNKNOWN = SND_WHY_UNKNOWN, NOTE_NO_RESUME = SND_WHY_NO_RESUME, NOTE_FAIL = SND_WHY_FAIL,
       NOTE_HANDOFF = SND_WHY_HANDOFF, NOTE_NO_FAST = SND_WHY_NO_FAST };
static uint32_t g_note_seq, g_note[4];
static uint8_t g_note_load; // (inside a state's load: the frame counter is the one before it; the note's frame ~0)
static uint32_t frameNow();
static void note(uint32_t kind, uint32_t a = 0, uint32_t b = 0) __attribute__((noinline, cold));
static void note(uint32_t kind, uint32_t a, uint32_t b) {
    g_note[0] = kind;
    g_note[1] = g_note_load ? ~0u : frameNow();
    g_note[2] = a;
    g_note[3] = b;
    g_note_seq++;
}
extern "C" uint32_t nds_core_frame_count(void) __attribute__((weak)); // (noods_core.cpp; none in the unit suites)
static uint32_t frameNow() { return nds_core_frame_count ? nds_core_frame_count() : 0u; }
static uint32_t rd7(void *ctx, uint32_t a) __attribute__((noinline));

// zone14 (src/core/jit/jit.c "lent zone pages"): while the audible driver answers with the key on, the ARM7 runs
// little guest code and the JIT's ARM7 zone bytes go to the ARM9's zone; told at every change of aud.audible (engage,
// the handoff's toSilent, disable, a state's loadBegin and loadTrailer). The JIT does it at its next driver entry, at
// the top level; with the key off the wish is 0 (a version-14 state (or 12) loaded with the key off hands its sound back).
extern "C" void jit_zone_lend(void *ctx, int want) __attribute__((weak));
static void sndHleZone(Core *c, bool audible) {
    int want = nds_snd_hle != 0 && audible;
    nds_snd_hle_stats.zone = (uint32_t)want;
    nds_snd_hle_stats.zoneTold++;
    if (jit_zone_lend && c->blk) jit_zone_lend(c->blk, want);
}

SndHle::SndHle(Core *c): core(c) {
    drv.port = this;
    drv.reset(-32768);
}

// The one SndHle, built in place when a Core first needs it (no static constructor, no heap: a Core that goes leaves
// nothing behind, and the next Core's layer is built anew here)
alignas(8) static unsigned char g_hle_mem[sizeof(SndHle)];
static bool g_hle_built;

SndHle *sndHleGet(Core *c) {
    if (SndHle *h = sndHleOf(c)) return h;
    SndHle *h = (SndHle *)g_hle_mem;
    if (g_hle_built) h->~SndHle();
    h = new (g_hle_mem) SndHle(c);
    g_hle_built = true;
    c->sndHle = h;
    return h;
}

uint32_t HleArm7::stateVersion() const {
    SndHle *h = sndHleOf(core);
    return h && h->aud.audible ? 14u : 13u;
}

// ---------------------------------------------------------------- the port
uint8_t SndHle::rd8(uint32_t a) { return core->memory.read<uint8_t>(1, a); }
uint16_t SndHle::rd16(uint32_t a) { return core->memory.read<uint16_t>(1, a); }
uint32_t SndHle::rd32(uint32_t a) { return core->memory.read<uint32_t>(1, a); }
void SndHle::wr16(uint32_t a, uint16_t v) { core->memory.write<uint16_t>(1, a, v); }
void SndHle::wr32(uint32_t a, uint32_t v) { core->memory.write<uint32_t>(1, a, v); }
// (sound/r4) READ_DRIVER_INFO's 1,138 words: a page at a time straight into the ARM7's view of main RAM where a store
// would do nothing but store (Memory::storePtr7h: no store log, no decoded code there), else word by word as wr32.
// Word by word through the store path the block cost 55,320 host instructions (qemu, Rhythm Heaven, about one a frame)
void SndHle::infoWrite(uint32_t a, const uint32_t *w, uint32_t n) {
    while (n) {
        uint32_t k = (0x1000u - (a & 0xFFFu)) >> 2;
        if (k > n) k = n;
        if (uint8_t *p = (a & 3u) ? nullptr : core->memory.storePtr7h(a)) memcpy(p, w, 4u * k);
        else for (uint32_t i = 0; i < k; i++) wr32(a + 4u * i, w[i]);
        a += 4u * k;
        w += k;
        n -= k;
    }
}

// The channels' registers straight at the Spu's functions, with the masks and data Memory::ioRead7 / ioWrite7 give
// them for the driver's stores (one aligned register a store): the generic path's cost off every driver iteration
bool SndHle::chanActive(int ch, int) { return (core->spu.readSoundCnt(ch) & 0x80000000u) != 0; }
uint32_t SndHle::activeMask(int) {
    Spu &spu = core->spu;
    uint32_t m = 0;
#pragma GCC unroll 1
    for (int i = 15; i >= 0; i--) m = m << 1 | spu.readSoundCnt(i) >> 31; // (one loop: 84 bytes, not 1.5 KB unrolled)
    return m;
}
bool SndHle::capActive(int unit) { return (core->spu.readSndCapCnt(unit) & 0x80u) != 0; }

uint32_t SndHle::ioRead(uint32_t a, int size) {
    uint32_t o = a - 0x04000400u, r = o & 0xFu;
    if (o < 0x100u && r + (uint32_t)size <= 4u) {
        uint32_t v = core->spu.readSoundCnt((int)(o >> 4)) >> (8u * r);
        return size == 4 ? v : v & ((1u << (8 * size)) - 1u);
    }
    if (size == 1) return core->memory.read<uint8_t>(1, a);
    if (size == 2) return core->memory.read<uint16_t>(1, a);
    return core->memory.read<uint32_t>(1, a);
}

void SndHle::ioWrite(uint32_t a, int size, uint32_t v) {
    uint32_t o = a - 0x04000400u, r = o & 0xFu;
    if (o < 0x100u) {
        int ch = (int)(o >> 4);
        if (r + (uint32_t)size <= 4u) {
            uint32_t m = size == 4 ? 0xFFFFFFFFu : (1u << (8 * size)) - 1u;
            core->spu.writeSoundCnt(ch, m << (8u * r), (v & m) << (8u * r));
            return;
        }
        if (r == 4 && size == 4) { core->spu.writeSoundSad(ch, 0xFFFFFFFFu, v); return; }
        if (r == 8 && size == 2) { core->spu.writeSoundTmr(ch, 0xFFFFu, (uint16_t)v); return; }
        if (r == 10 && size == 2) { core->spu.writeSoundPnt(ch, 0xFFFFu, (uint16_t)v); return; }
        if (r == 12 && size == 4) { core->spu.writeSoundLen(ch, 0xFFFFFFFFu, v); return; }
    }
    if (size == 1) core->memory.write<uint8_t>(1, a, (uint8_t)v);
    else if (size == 2) core->memory.write<uint16_t>(1, a, (uint16_t)v);
    else core->memory.write<uint32_t>(1, a, v);
}

// ---------------------------------------------------------------- the scheduler task
// The ARM7_SND_HLE slot (snd_hle.h) holds eventTask while the audible driver plays, and what it held otherwise. The
// profiler's wrapper (prof_core.cpp) is not in the way: its count and, in its detailed mode, the events bucket here.
void SndHle::taskSet(bool on) {
    SchedTaskFn &t = core->tasks[ARM7_SND_HLE];
    if (on && !taskOn) {
        savedFn = t.fn;
        savedObj = t.obj;
        savedArg = t.arg;
        t.fn = &SndHle::eventTask;
        t.obj = this;
        t.arg = 0;
        taskOn = true;
    }
    else if (!on && taskOn) {
        while (core->events.remove(ARM7_SND_HLE)) {}
        t.fn = savedFn;
        t.obj = savedObj;
        t.arg = savedArg;
        taskOn = false;
    }
}

void SndHle::eventTask(void *obj, int arg) {
    SndHle *h = (SndHle *)obj;
    if (h->core->gbaMode) { // (never: enterGbaMode gave the slot back; a GBA sample's task as it would have run)
        void (*fn)(void *, int) = h->savedFn;
        void *o = h->savedObj;
        int a = h->savedArg;
        h->taskSet(false);
        return fn(o, a);
    }
    prof_n[PC_TASKS]++;
    int old = prof_detail ? prof_switch(PB_EVENTS) : -1;
    h->event();
    if (old >= 0) prof_switch(old);
    (void)arg;
}

// The time since the pending event was scheduled goes off every countdown (a command that changes one comes between
// two events: SND_StartAlarm, SND_SkipSeq)
void SndHle::advance(uint32_t elapsed) {
    aud.tickLeft -= (int32_t)elapsed;
    if (!aud.alarmOn) return;
    for (int i = 0; i < 8; i++)
        if (aud.alarmOn >> i & 1u) aud.alarmLeft[i] -= (int32_t)elapsed;
}

void SndHle::now() {
    if (inEvent) return; // (event() took the event's time off already)
    for (size_t i = 0; i < core->events.size(); i++)
        if (core->events[i].task == ARM7_SND_HLE) {
            uint32_t left = core->events[i].cycles - core->globalCycles;
            advance(left < aud.evLeft ? aud.evLeft - left : 0);
            aud.evLeft = left < aud.evLeft ? left : aud.evLeft;
            return;
        }
    aud.evLeft = 0;
}

// (Inside the event nothing is queued or removed: the scheduler's loop takes the running event off the queue's head
// after the task returns, and event() queues the next one itself)
void SndHle::schedule() {
    if (inEvent) return;
    now();
    int32_t next = aud.tickLeft;
    for (int i = 0; aud.alarmOn && i < 8; i++)
        if ((aud.alarmOn >> i & 1u) && aud.alarmLeft[i] < next) next = aud.alarmLeft[i];
    if (next < 1) next = 1;
    taskSet(true);
    while (core->events.remove(ARM7_SND_HLE)) {}
    core->schedule(ARM7_SND_HLE, (uint32_t)next);
    aud.evLeft = (uint32_t)next;
}

void SndHle::event() {
    if (!aud.audible) return;
    advance(aud.evLeft);
    aud.evLeft = 0;
    inEvent = true;
    // SND alarms (AlarmHandler: the PXI word alarm | id << 8, tag 7)
    for (int i = 0; aud.alarmOn && i < 8; i++) {
        for (int guard = 0; (aud.alarmOn >> i & 1u) && aud.alarmLeft[i] <= 0; guard++) {
            if (core->ipc.fifoCount(1) >= 16u) { aud.alarmLeft[i] = 2048; break; } // (full: the real handler waits too)
            core->ipc.writeIpcFifoSend(1, -1, ((uint32_t)aud.alarmIdv[i] << 14) | ((uint32_t)i << 6) | 7u);
            if (!aud.alarmPeriod[i]) { aud.alarmOn &= (uint8_t)~(1u << i); break; }
            aud.alarmLeft[i] += (int32_t)aud.alarmPeriod[i];
            if (guard >= 3 && aud.alarmLeft[i] <= 0) aud.alarmLeft[i] = (int32_t)aud.alarmPeriod[i]; // (missed periods dropped)
        }
    }
    if (aud.tickLeft <= 0) {
        aud.tickLeft += k_snd_period;
        if (aud.tickLeft <= 0) aud.tickLeft = k_snd_period;
        iterate(true);
    }
    inEvent = false;
    if (aud.audible) {
        int32_t next = aud.tickLeft;
        for (int i = 0; aud.alarmOn && i < 8; i++)
            if ((aud.alarmOn >> i & 1u) && aud.alarmLeft[i] < next) next = aud.alarmLeft[i];
        if (next < 1) next = 1;
        core->schedule(ARM7_SND_HLE, (uint32_t)next);
        aud.evLeft = (uint32_t)next;
    }
}

void SndHle::alarmStart(int i, uint32_t tick, uint32_t period, uint8_t id) {
    now();
    aud.alarmLeft[i] = (int32_t)((tick < 0x01000000u ? tick : 0x01000000u) * 64u) + k_snd_alarm_lag;
    aud.alarmPeriod[i] = (period < 0x01000000u ? period : 0x01000000u) * 64u;
    aud.alarmIdv[i] = id;
    aud.alarmOn |= (uint8_t)(1u << i);
    schedule();
}

void SndHle::alarmStop(int i) { aud.alarmOn &= (uint8_t)~(1u << i); }

void SndHle::intervalRestart() {
    now();
    aud.tickLeft = 0x10000 * 64;
    schedule();
}

// ---------------------------------------------------------------- the engage, the lists
static bool sndKnown(uint32_t hash) {
    for (size_t i = 0; i < sizeof(k_snd_known) / sizeof(k_snd_known[0]); i++)
        if (hash && k_snd_known[i] == hash && !nds_snd_hle_forget) return true;
    return false;
}

// SND_Init's list is going to the real driver: is this a driver SndDrv stands in for?
void SndHle::begin(uint32_t work, bool load) {
    bool gave = aud.gaveUp != 0;
    taskSet(false);
    memset(&aud, 0, sizeof(aud));
    aud.gaveUp = gave;
    seedAddr = 0;
    loadWrong = false;
    resume = 0; // (sound/resume: SND_Init's lists again: as from boot)
    if (gave || !nds_snd_hle) return; // (the key off: nothing is looked at, nothing follows the lists)
    SndScan sc;
    bool found = sndScanDriver(core, &sc);
    nds_snd_hle_stats.hash = found ? sc.hash : 0;
    if (!found || (nds_snd_hle != 3 && !sndKnown(sc.hash))) {
        // (sound/resume: at a load no driver found is a state from before it was in memory: SND_Init's list decides)
        aud.gaveUp = !(load && !found);
        nds_snd_hle_stats.unknownDriver += aud.gaveUp;
        note(NOTE_UNKNOWN, found ? sc.hash : 0, (uint32_t)nds_snd_hle);
        return;
    }
    aud.hash = sc.hash;
    aud.lockAddr = sc.lockAddr;
    aud.weakAddr = sc.weakAddr;
    aud.restoreG = 2;
    seedAddr = sc.seedAddr;
    alarmAddr = sc.alarmAddr;
    drv.port = this;
    drv.reset(sc.dbsq0);
    setInfo(sc);
    strict();
    drv.st.quiet = 1;
    aud.mirror = 1;
    // (sound/resume) what resumeCheck reads, for a state without 'A7S3' loaded later (resumeBegin)
    if (!info.work || !sndResumeScan(rd7, core, sc.sharedFn, sc.cmdProc, &rs)) rs.sharedVar = 0;
    (void)work;
}

// A list the real driver answers: SndDrv keeps what it leaves in the driver (locks, master pan, surround, alarms)
void SndHle::mirror(uint32_t list) {
    if (!aud.mirror) return;
    drv.steps = 0; // (review 5: a list on its own has its own budget)
    drv.commandList(list);
    if (drv.st.fail) {
        aud.mirror = 0;
        aud.gaveUp = 1;
        resume = 0;
        note(NOTE_FAIL, drv.st.fail, drv.st.failInfo);
    }
}

// Cycles to the real driver's next periodic iteration's alarm tick, or -1: its interval alarm's next tick (OSAlarm.fire,
// the 2005-2007 SDKs' layout without 64-bit alignment: fire +0x0C, period +0x1C) on the ARM7's OS tick (timer 0 at
// f/64; OS_GetTick's low 16 bits are its counter), to the cycle from the timer's own overflow time
int32_t SndHle::realPhase() {
    if (!alarmAddr || core->memory.read<uint32_t>(1, alarmAddr + 0x1Cu) != 2728u) return -1;
    return tickIn(alarmAddr + 0x0Cu);
}
// (and sound/resume's SND alarms) cycles to the OS tick whose low 16 bits are at fire, or -1
int32_t SndHle::tickIn(uint32_t fire) {
    Timers &t = core->timers[1];
    if ((t.readTmCntH(0) & 0x87u) != 0x81u || t.shiftOf(0) != 6) return -1; // (running, f/64, not count-up)
    return sndTickIn(core->globalCycles, t.endCycle(0), t.reloadOf(0), (uint16_t)core->memory.read<uint32_t>(1, fire));
}

// (snd_hle.h) The tick's next time on a 16-bit f/64 counter that overflows at end and reloads from reload
int32_t sndTickIn(uint32_t now, uint32_t end, uint16_t reload, uint16_t tick) {
    uint32_t c = 0x10000u - ((end - now) >> 6), x = tick;
    uint32_t in = x > c ? (end - ((0x10000u - x) << 6)) - now : x == c ? 0 : (end + ((x - reload) << 6)) - now;
    // The next tick can lie several periods ahead: before the driver's first periodic iteration (snd-games: TWEWY engages
    // at its second list, frame 8, 18,422 ticks = 6.75 periods before the first one; the real driver runs no periodic
    // iteration until then; it was refused as more than one period ahead, and the HLE ran its first iteration one
    // period after the engage, 5.75 periods early). A tick at most half the counter's range ahead is that; one just
    // behind (in close to 0x10000 ticks: passed, its IRQ not taken yet) stays unknown.
    return in <= 0x8000u * 64u ? (int32_t)in : -1;
}

// The silent HLE engages (it answers from this list on): the audible driver begins if it followed every list so far
void SndHle::engage() {
    if (!(aud.mirror && nds_snd_hle && !aud.gaveUp && !drv.st.fail)) { aud.mirror = 0; return; }
    aud.mirror = 0;
    aud.audible = 1;
    sndHleZone(core, true);
    aud.listN = 0;
    aud.alarmOn = 0;
    // the first iteration where the real driver's next one would be (its interval alarm's grid goes on): else one
    // period from here (82b2356: 0-5.33 ms off the real grid, PCM 29-30 samples late in the bench windows)
    int32_t ph = realPhase();
    aud.tickLeft = ph >= 0 ? ph + k_snd_iter_lag : k_snd_period;
    if (ph >= 0) nds_snd_hle_stats.phased++;
#ifndef __arm__
    if (nds_snd_phase && nds_snd_phase() > 0) aud.tickLeft = nds_snd_phase(); // (a test's switch: snd_shadow.cpp)
#endif
    drv.st.quiet = 0;
    if (seedAddr) drv.st.rng = core->memory.read<uint32_t>(1, seedAddr); // SND_CalcRandom's seed goes on
    schedule();
    nds_snd_hle_stats.engaged++;
    engaged();
}

// (sound/resume) the note of an engage, and the frame of one after a state without 'A7S3'
// (sound/resume) After a state without 'A7S3' the real driver's SND alarms that run go on here: each one SndDrv has
// on (resumeTake, or a list since) whose OSAlarm (+0x14: fire +0x20) is in the ARM7 OS's queue, from its next fire
// (its PXI word k_snd_alarm_irq after it), with its period
__attribute__((noinline, cold)) void SndHle::engaged() {
    if (resume) {
        nds_snd_hle_stats.resumed++;
        nds_snd_hle_stats.resumeAt = frameNow();
#pragma GCC unroll 1
        for (int i = 0; i < 8; i++) {
            uint32_t a = info.work + SNDI_ALARM + 0x40u * (uint32_t)i;
            int32_t in = drv.st.alarm[i].enable && rd7(core, a + 0x14u) ? tickIn(a + 0x20u) : -1;
            if (in < 0) continue;
            aud.alarmLeft[i] = in + k_snd_alarm_irq;
            aud.alarmPeriod[i] = drv.st.alarm[i].period * 64u;
            aud.alarmIdv[i] = drv.st.alarm[i].id;
            aud.alarmOn |= (uint8_t)(1u << i);
        }
        if (aud.alarmOn) schedule();
    }
    note(resume ? NOTE_RESUMED : NOTE_INIT, aud.hash, (uint32_t)nds_snd_hle);
    resume = 0;
}

// ---------------------------------------------------------------- (sound/resume) a state without 'A7S3'
// The real driver keeps the sound (as at a load before) until it is idle; then SndDrv takes what the lists before the
// load left in the driver and the HLE engages as from SND_Init (DEVNOTES "sound/resume"). Here at the load's end, with
// sound on: the key on, nothing audible, and the silent HLE not answering (an A7S2 state whose HLE answered goes to the
// real driver by the handoff, as before). A driver this mode does not take, or whose addresses are not found, stays
// the real driver's for the session (aud.gaveUp, as before); a state from before SND_Init's lists waits for them
// (sndHleBegin). While it waits the ARM7's fast path is off (sndHleAllow) and Arm7SndState::work is 0: the machine
// runs as with the key off, and sndHleAllow (each frame's end, HleArm7::fastFrame's fastSync) looks for the idle point.
__attribute__((cold)) void SndHle::resumeBegin() {
    Arm7SndState &s = core->arm7Fast.snd;
    resume = 0;
    if (aud.audible || core->gbaMode || core->spu.silentMode()) return;
    if (s.active) { note(NOTE_NO_RESUME, 1); return; }
    aud.gaveUp = 0;
    begin(0, true);
    if (aud.gaveUp || !aud.mirror) return; // (a driver not taken; or none in memory yet: SND_Init's list decides)
    uint32_t work = rs.sharedVar ? rd7(core, rs.sharedVar) : 1u;
    if (!work) { aud.mirror = 0; return; } // (SND_Init's lists still to come: sndHleBegin there)
    if (!inMainRam(work, 0x280) || (work & 3u)) {
        aud.mirror = 0;
        aud.gaveUp = 1;
        nds_snd_hle_stats.resumeNo++;
        note(NOTE_NO_RESUME, 2);
        return;
    }
    // (an A7S2 state's count of the lists the real driver answered goes: resumeTake starts it again)
    s.work = s.tag0 = 0;
    s.fwdLists = 0;
    s.noEngage = 0;
    resumeWork = work;
    resume = 1;
    nds_snd_hle_stats.resumeWait++;
    note(NOTE_WAIT);
}

__attribute__((cold)) void SndHle::resumeCheck(uint32_t list) {
    Arm7SndState &s = core->arm7Fast.snd;
    if (!aud.mirror || aud.gaveUp || aud.audible || s.active) { resume = 0; return; }
    if (resume == 2) {
        if (!s.noEngage) { mirror(list); return; } // SndDrv follows the lists to the engage, as from SND_Init
        resume = 1; // (a list started something before the engage: the next idle point, the fast path on now)
    }
    if (!list && resumeIdle()) resumeTake();
}

// At a frame's end: the real driver has started nothing that plays or waits (players active, tracks, channels in use
// or with a change pending, a one-shot alarm pending, a periodic one whose next tick is not known; a periodic one goes on
// in the HLE: engaged), the hardware channels that sound are the ones the game locked, and every
// list sent before has run: none in the IPC FIFO, none in SND_CommandProc's queue, and the ARM7 halted (no thread is
// inside SND_CommandProc: the idle thread halts only when every thread waits). (A finished player keeps its prepared
// flag in NitroSDK: a prepared one not started yet holds its tracks.)
__attribute__((cold)) bool SndHle::resumeIdle() {
    Core *c = core;
    if (!(c->interpreter[1].halted & 1u) || c->ipc.fifoCount(0) || rd7(c, rs.queueUsed) || rd7(c, rs.sharedVar) != resumeWork)
        return false;
    // SNDi_Work's flag bytes: {offset of the first, stride, count, the bits that are not idle}
    static const uint16_t k[3][4] = { { SNDI_PLY, 0x24, 16, SNDP_ACTIVE }, { SNDI_TRK, 0x40, 32, SNDK_ACTIVE },
                                      { 3, SNDI_CH, 16, 0xFB } };
#pragma GCC unroll 1
    for (int t = 0; t < 3; t++) {
        uint32_t a = info.work + k[t][0];
#pragma GCC unroll 1
        for (uint32_t i = 0; i < k[t][2]; i++, a += k[t][1])
            if (rd7(c, a & ~3u) >> (8u * (a & 3u)) & k[t][3]) return false;
    }
    // an alarm on goes on in the HLE (engaged) when it is periodic and its next tick is known; a one-shot one still
    // in the OS's queue (OSAlarm.handler set) waits
#pragma GCC unroll 1
    for (uint32_t i = 0, a = info.work + SNDI_ALARM; i < 8; i++, a += 0x40u)
        if ((rd7(c, a) & 0xFFu) && rd7(c, a + 0x14u) && (!rd7(c, a + 0xCu) || tickIn(a + 0x20u) < 0)) return false;
    return !(activeMask(0) & ~(rd7(c, aud.lockAddr) | rd7(c, aud.weakAddr)));
}

// SndDrv as begin() left it, with what the lists before the load left in the driver: the lock masks, the master pan,
// the surround decay, each channel's priority and volume (SND_AllocExChannel's choice among free channels), the
// alarms' set-up (SETUP_ALARM before a START_TIMER), and each channel's pan and volume before those two act on them
// (sOrgPan / sOrgVolume: the registers', exact with no master pan and no surround decay). The next list engages it
// (HleArm7's block, the fast path on: sndHleAllow), counted from here.
__attribute__((cold)) void SndHle::resumeTake() {
    Core *c = core;
    Arm7SndState &s = c->arm7Fast.snd;
    uint32_t w = info.work;
    int32_t pan = (int32_t)rd7(c, rs.panVar), sur = (int32_t)rd7(c, rs.surroundVar);
    if (pan < -1 || pan > 127 || sur < 0 || sur > 0x7FFF) {
        aud.mirror = 0;
        aud.gaveUp = 1;
        resume = 0;
        nds_snd_hle_stats.resumeNo++;
        note(NOTE_NO_RESUME, 3, (uint32_t)pan);
        return;
    }
    drv.reset(drv.st.dbsq0);
    SndDrvState &d = drv.st;
    d.work = resumeWork;
    d.quiet = 1;
    d.lockMask = rd7(c, aud.lockAddr);
    d.weakLockMask = rd7(c, aud.weakAddr);
    d.masterPan = pan;
    d.surroundDecay = sur;
#pragma GCC unroll 1
    for (uint32_t i = 0; i < 16; i++) {
        uint32_t cnt = c->spu.readSoundCnt((int)i), x = rd7(c, w + SNDI_CH * i + 32u); // (release, prio, pan; volume)
        d.ch[i].prio = (uint8_t)(x >> 16);
        d.ch[i].volume = (uint16_t)rd7(c, w + SNDI_CH * i + 36u);
        d.orgVol[i] = (uint8_t)(cnt & 0x7Fu);
        d.orgPan[i] = (uint8_t)((cnt >> 16) & 0x7Fu);
    }
#pragma GCC unroll 1
    for (uint32_t i = 0; i < 8; i++) {
        uint32_t a = w + SNDI_ALARM + 0x40u * i;
        d.alarm[i].id = (uint8_t)(rd7(c, a) >> 8);
        d.alarm[i].tick = rd7(c, a + 4);
        d.alarm[i].period = rd7(c, a + 0xC);
        d.alarm[i].enable = (uint8_t)rd7(c, a);
    }
    s.work = resumeWork;
    s.noEngage = 0;
    s.tag0 = rd7(c, s.work);
    s.fwdLists = 0;
    resume = 2;
}

// What a handoff gives the real driver again (as the silent HLE keeps it): each player's sequence, bank, parameters
void SndHle::book(uint32_t cur) {
    Arm7SndState &s = core->arm7Fast.snd;
    for (int n = 0; cur && n < 256 && !(cur & 3u) && inMainRam(cur, 24); n++) {
        uint32_t cid = core->memory.read<uint32_t>(1, cur + 4), a0 = core->memory.read<uint32_t>(1, cur + 8);
        uint32_t a1 = core->memory.read<uint32_t>(1, cur + 12), a2 = core->memory.read<uint32_t>(1, cur + 16);
        uint32_t a3 = core->memory.read<uint32_t>(1, cur + 20), p = a0 & 15u;
        if (cid == 0u || cid == 2u) {
            s.seqBase[p] = a1;
            s.seqAddr[p] = a1 + a2;
            s.seqBank[p] = a3;
            memset(s.paramOff[p], 0xFF, sizeof(s.paramOff[p]));
            s.allocTracks[p] = 0;
        }
        else if (cid == 6u) {
            uint32_t slot = 4;
            for (uint32_t i = 0; i < 4 && slot == 4; i++)
                if (s.paramOff[p][i] == (uint8_t)a1 || s.paramOff[p][i] == 0xFFu) slot = i;
            if (slot < 4) { s.paramOff[p][slot] = (uint8_t)a1; s.paramVal[p][slot] = a2; s.paramSize[p][slot] = (uint8_t)a3; }
        }
        else if (cid == 9u) { s.allocTracks[p] = (uint16_t)a1; s.allocChannels[p] = (uint16_t)a2; }
        cur = core->memory.read<uint32_t>(1, cur);
    }
}

void SndHle::queue(uint32_t list) {
    book(list);
    if (aud.listN < 8) aud.listQ[aud.listN++] = list;
}

// The audible driver runs a list where the real one does: at the wake word after it, or the next periodic iteration
int SndHle::answer(uint32_t list) {
    strict();
    if (uint32_t bad = drv.listRefused(list)) {
        // a command the gate never compared (strict mode): the real driver takes the sound before this list, which
        // the silent HLE then answers as it does during any handoff (what it books reaches the real driver)
        if (!drv.st.fail) { drv.st.fail = SNDF_UNSEEN; drv.st.failInfo = bad; }
        refuse();
        return core->arm7Fast.snd.active ? -1 : 0;
    }
    if (aud.listN >= 8) iterate(false); // (the real queue holds 8)
    if (aud.audible) { queue(list); return 1; }
    return core->arm7Fast.snd.active ? -1 : 0; // (that iteration handed the sound back at once: the real driver's list)
}

void SndHle::iterate(bool periodic) {
    sndHleSpuSync(core); // (integ/r2: the samples due mixed before the driver reads or writes a sound register)
    uint32_t lists[8], n = aud.listN;
    memcpy(lists, aud.listQ, sizeof(lists));
    aud.listN = 0;
    strict();
    drv.iterate(periodic, lists, n);
    followWork();
    if (periodic) nds_snd_hle_stats.periodic++;
    else nds_snd_hle_stats.wake++;
    nds_snd_hle_stats.lists += n;
    if (periodic && nds_snd_hle_failat && nds_snd_hle_stats.periodic == nds_snd_hle_failat && !drv.st.fail) {
        drv.st.fail = SNDF_TEST;
        drv.st.failInfo = nds_snd_hle_failat;
    }
    if (drv.st.fail) refuse(); // something SndDrv does not do (or, strict, may not): the real driver takes the sound
}

// (integ/r2 review 2) SHARED_WORK while the audible driver answers: the silent HLE, which every list skips while it
// plays (sndHleAnswer before hle_arm7.cpp's case 29), takes the new address as its own case 29 would, so a handoff
// finishes the command tags in the area the ARM9 reads and a state's A7S2 work (loadTrailer's check) is the driver's.
// SndDrv takes only an address that case takes (snd_drv.cpp case 29: aligned, 0x280 bytes in main RAM).
void SndHle::followWork() {
    Arm7SndState &s = core->arm7Fast.snd;
    if (drv.st.work && drv.st.work != s.work && s.active) s.work = drv.st.work;
}

// (sound/r4) READ_DRIVER_INFO's addresses from the driver's code (none: SndDrv refuses the command; never in a state)
void SndHle::setInfo(const SndScan &sc) {
    info.work = sc.infoWork;
    info.seqCallback = sc.infoCallback;
    drv.info = info.work ? &info : nullptr;
}

void SndHle::strict() {
    drv.allow = nds_snd_hle != 1 ? nullptr : g_allow_test_on ? &g_allow_test : &SndDrv::k_seen;
}

void SndHle::refuse() {
    nds_snd_hle_stats.failWhy = drv.st.fail;
    nds_snd_hle_stats.failInfo = drv.st.failInfo;
    core->hleArm7.sndHandoff();
    core->hleArm7.applyFastState(core->arm7Fast.active, core->arm7Fast.mode);
}

// ---------------------------------------------------------------- the handoff
void SndHle::onHandoff(bool restoring) {
    if (aud.audible || aud.mirror) note(NOTE_HANDOFF, nds_snd_hle_stats.failWhy, nds_snd_hle_stats.failInfo);
    if (aud.audible) toSilent(); // (its notes stop; its players go to the real driver as the silent HLE's do)
    else if (!restoring) aud.restoreG = 2;
    aud.mirror = 0;
    aud.gaveUp = 1;
    resume = 0;
}

// After the audible driver, before the players: what the lists it answered left in the driver (the surround decay, a
// master pan). False: a part was sent (or could not be yet), the step ends here.
bool SndHle::restoreStep() {
    Arm7SndState &s = core->arm7Fast.snd;
    while (aud.restoreG < 2 && s.restoreFrames < 120) {
        bool need = aud.restoreG == 0 ? drv.st.surroundDecay != 0 : drv.st.masterPan >= 0;
        if (need) {
            if (core->hleArm7.sndInject(0x08u, aud.restoreG == 0 ? 22u : 24u,
                                         (uint32_t)(aud.restoreG == 0 ? drv.st.surroundDecay : drv.st.masterPan), 0, 0, 0)) {
                aud.restoreG++;
                s.restoreWait = 1;
            }
            return false;
        }
        aud.restoreG++;
    }
    return true;
}

void SndHle::disable() {
    memset(&aud, 0, sizeof(aud));
    sndHleZone(core, false);
    taskSet(false);
}

// The audible driver stops and the silent HLE's handoff takes its place: lists still queued are run, every note a
// sequence plays stops (no channel stays on that the real driver knows nothing of; channels and capture units the
// game set up itself play on: they are register state), the players it plays start again in the silent sequencer
// (as they will on the real driver: START_SEQ), and the running alarms go on frame by frame (fastSndFrame).
void SndHle::toSilent() {
    sndHleSpuSync(core); // (integ/r2: as iterate: its lists, the notes it stops, the channel status it reads)
    Arm7SndState &s = core->arm7Fast.snd;
    if (aud.listN) {
        uint32_t lists[8], n = aud.listN;
        memcpy(lists, aud.listQ, sizeof(lists));
        aud.listN = 0;
        drv.steps = 0; // (review 5: as mirror)
        for (uint32_t i = 0; i < n; i++) drv.commandList(lists[i]);
        followWork();
    }
    now();
    aud.audible = 0;
    sndHleZone(core, false);
    if (!inEvent) taskSet(false); // (inside the event the scheduler's loop still holds it: no new one is queued)
    drv.stopSeqChannels();
    uint16_t paused = 0;
    s.playerStatus = 0;
    for (uint32_t p = 0; p < 16; p++) {
        const SndDrvPlayer &ply = drv.st.ply[p];
        if ((ply.flags & (SNDP_ACTIVE | SNDP_PREPARED)) != (SNDP_ACTIVE | SNDP_PREPARED)) continue;
        core->hleArm7.sndStartPlayer(p);
        if (ply.flags & SNDP_PAUSED) paused |= (uint16_t)(1u << p);
    }
    s.playerPaused = paused;
    s.channelStatus = 0;
    for (int c = 0; c < 16; c++) {
        s.chFrames[c] = 0;
        if (core->spu.readSoundCnt(c) & 0x80000000u) { s.channelStatus |= (uint16_t)(1u << c); s.chFrames[c] = 0xFFFFu; }
    }
    s.captureStatus = (uint16_t)(((core->spu.readSndCapCnt(0) >> 7) & 1u) | ((core->spu.readSndCapCnt(1) >> 6) & 2u));
    s.alarmActive = aud.alarmOn;
    for (int i = 0; i < 8; i++) {
        if (!(aud.alarmOn >> i & 1u)) continue;
        s.alarmAcc[i] = aud.alarmLeft[i] / 64;
        s.alarmTick[i] = (uint32_t)(aud.alarmLeft[i] > 0 ? aud.alarmLeft[i] / 64 : 0);
        s.alarmPeriod[i] = aud.alarmPeriod[i] / 64u;
        s.alarmId[i] = aud.alarmIdv[i];
    }
    aud.alarmOn = 0;
    // The real driver's own lock masks (SND_LockChannel's two variables): the channels the game plays itself (its
    // output effect's, a stream's) stay the game's when the real driver allocates notes again. Written, not sent as
    // LOCK_CHANNEL: that command stops the channels it locks, and they play on here.
    if (aud.lockAddr && aud.weakAddr) {
        core->memory.write<uint32_t>(1, aud.lockAddr, drv.st.lockMask);
        core->memory.write<uint32_t>(1, aud.weakAddr, drv.st.weakLockMask);
    }
    aud.restoreG = 0; // sndRestoreStep: SURROUND_DECAY and MASTER_PAN first
    nds_snd_hle_stats.handoffs++;
    if (s.work) {
        core->memory.write<uint32_t>(1, s.work + 0x04u, s.playerStatus);
        core->memory.write<uint16_t>(1, s.work + 0x08u, s.channelStatus);
        core->memory.write<uint16_t>(1, s.work + 0x0Au, s.captureStatus);
    }
}

// ---------------------------------------------------------------- the state trailer
void SndHle::saveTrailer(FILE *file) {
    if (!aud.audible) return;
    Arm7SndAud aout = aud;
    aout.magic = k_aud_magic;
    aout.size = (uint32_t)(sizeof(Arm7SndAud) + sizeof(SndDrvState));
    fwrite(&aout, sizeof(aout), 1, file);
    fwrite(&drv.st, sizeof(SndDrvState), 1, file);
}

void SndHle::loadBegin() {
    // (integ/r2 review 3) the event queue is the loaded state's now: its ARM7_SND_HLE event (a version-14 state (or 12)'s, at
    // the cycle its iteration is due) stays for loadTrailer; only the slot's task goes back. (taskSet(false) took it
    // off the queue, and loadTrailer queued a new one from aud.tickLeft, which counts from the event's last schedule:
    // a load during play moved the next iteration late by the time since then.) sndHleLoadEnd drops it when no
    // trailer is taken.
    if (taskOn) {
        SchedTaskFn &t = core->tasks[ARM7_SND_HLE];
        t.fn = savedFn;
        t.obj = savedObj;
        t.arg = savedArg;
        taskOn = false;
    }
    memset(&aud, 0, sizeof(aud));
    sndHleZone(core, false);
    aud.gaveUp = 1; // (a state without the audible trailer: the real driver, or the silent HLE, has the sound;
    resume = 0;     // sound/resume: until resumeBegin at the load's end takes it over at its first idle point)
}

// The audible layer's trailer (state version 14), before the A7S2 one (s: what that one gave)
void SndHle::loadTrailer(FILE *file, const Arm7SndState &s) {
    Arm7SndAud ain;
    static SndDrvState dst; // (4.9 KB: not on the calculator's stack)
    long off = (long)(8 + sizeof(Arm7SndState) + sizeof(SndDrvState) + sizeof(Arm7SndAud));
    if (s.active && fseek(file, -off, SEEK_END) == 0 && fread(&ain, sizeof(ain), 1, file) == 1 &&
        ain.magic == k_aud_magic && ain.size == sizeof(Arm7SndAud) + sizeof(SndDrvState) &&
        fread(&dst, sizeof(dst), 1, file) == 1 && ain.audible == 1 && ain.listN <= 8 && dst.work == s.work) {
        aud = ain;
        aud.magic = aud.size = 0;
        aud.mirror = aud.gaveUp = 0;
        // (integ/r3, review note 11) the file's fingerprint and lock addresses are checked against the running
        // binary (the state's memory is loaded): a different driver, or one this mode does not take, is handed off
        // at the next fastSync with nothing written to the file's addresses
        loadWrong = false;
        if (nds_snd_hle) {
            SndScan sc;
            bool found = sndScanDriver(core, &sc);
            loadWrong = !found || sc.hash != aud.hash || sc.lockAddr != aud.lockAddr || sc.weakAddr != aud.weakAddr ||
                        (nds_snd_hle != 3 && !sndKnown(sc.hash));
            if (found && !loadWrong) setInfo(sc);
            else setInfo(SndScan());
            if (loadWrong) {
                aud.lockAddr = aud.weakAddr = 0;
                nds_snd_hle_stats.loadWrong++;
            }
        }
        sndHleZone(core, true);
        drv.port = this;
        drv.st = dst;
        drv.lookAll();
        drv.st.quiet = 0;
        for (int i = 0; i < 32; i++)
            if (drv.st.trk[i].depth > 3) drv.st.trk[i].depth = 3;
        // (a state of 82b2356 holds this event under task 37, which no longer exists: it is dropped and queued anew)
        for (bool again = true; again;) {
            again = false;
            for (size_t i = 0; i < core->events.size() && !again; i++)
                if ((int)core->events[i].task >= (int)MAX_TASKS) again = core->events.remove(core->events[i].task);
        }
        bool queued = false;
        for (size_t i = 0; i < core->events.size(); i++) queued = queued || core->events[i].task == ARM7_SND_HLE;
        taskSet(true);
        if (!queued) schedule();
        note(NOTE_TRAILER, aud.hash, loadWrong);
    }
}

// Whether the file holds an 'A7S3' trailer before the A7S2 one (a version-14 state, or a 12): with the key off too, its
// audible driver must be stopped by a handoff, so its SndHle is made
static bool trailerIn(FILE *file) {
    uint32_t magic = 0;
    long off = (long)(8 + sizeof(Arm7SndState) + sizeof(SndDrvState) + sizeof(Arm7SndAud));
    return fseek(file, -off, SEEK_END) == 0 && fread(&magic, 4, 1, file) == 1 && magic == k_aud_magic;
}

// ---------------------------------------------------------------- HleArm7's hooks (snd_hle.h)
// (integ/r2 review 12) With the key off and no SndHle (Core::sndHle null) none of these runs: hle_arm7.cpp tests the
// pointer before its per-frame and per-list calls (sndHleAllow, sndHleWrong, sndHleWake, sndHleAnswer, sndHleMirror,
// sndHleAudible); the rest run at a SHARED_WORK list, a handoff or a state's save and load. (perf/snd-hle2 4 gave
// sndHleAllow and nds_snd_hle e2d6124's addresses instead; integ/r2 dropped those pins with the re-rank.)
bool sndHleAllow(Core *c) {
    // (integ/r2 review 4) only while the audible driver follows a known driver's lists (mirror) or plays: before
    // SND_Init and for a driver it does not know, the fast path with sound on is off, as with the key off
    SndHle *h = sndHleOf(c);
    if (!h) return false;
    // (sound/resume) after a state without 'A7S3': each frame's end (fastFrame's fastSync) looks for the idle point;
    // until it is found the fast path stays off (the real driver plays as before the load)
    if (h->resume == 1) h->resumeCheck(0);
    return nds_snd_hle != 0 && !h->aud.gaveUp && (h->aud.mirror || h->aud.audible) &&
           !(h->resume == 1 && !c->arm7Fast.snd.work);
}
bool sndHleWrong(Core *c, bool silent) {
    SndHle *h = sndHleOf(c);
    return h && h->aud.audible ? nds_snd_hle == 0 || h->loadWrong : !silent;
}
void sndHleDisable(Core *c) { if (SndHle *h = sndHleOf(c)) h->disable(); }
void sndHleHandoff(Core *c) {
    if (SndHle *h = nds_snd_hle ? sndHleGet(c) : sndHleOf(c)) h->onHandoff(c->arm7Fast.snd.restoring != 0);
}
bool sndHleRestoreStep(Core *c) { SndHle *h = sndHleOf(c); return !h || h->restoreStep(); }
void sndHleSaveTrailer(Core *c, FILE *file) { if (SndHle *h = sndHleOf(c)) h->saveTrailer(file); }
void sndHleLoadBegin(Core *c) {
    g_note_load = 1;
    if (SndHle *h = nds_snd_hle ? sndHleGet(c) : sndHleOf(c)) h->loadBegin();
}
void sndHleLoadTrailer(Core *c, FILE *file) {
    const Arm7SndState &s = c->arm7Fast.snd;
    if (s.active && trailerIn(file)) sndHleGet(c)->loadTrailer(file, s);
}
// (integ/r2 review 3) After a load: in NDS mode an ARM7_SND_HLE event is the audible driver's only if its trailer was
// taken. Otherwise (a truncated or corrupt 'A7S3', its A7S2 rejected, the key off without a SndHle) the event left in
// the queue would run the slot's own task, Spu::runGbaSample, in NDS mode and be written into every later state.
void sndHleLoadEnd(Core *c) {
    SndHle *h = sndHleOf(c);
    if (!c->gbaMode && !(h && h->aud.audible)) {
        while (c->events.remove(ARM7_SND_HLE)) {}
        if (h && nds_snd_hle) h->resumeBegin(); // (sound/resume: the key on, no 'A7S3' taken)
    }
    g_note_load = 0;
}
// integ/r2 (DEVNOTES "Integration r2: deferred samples and the audible HLE"). spu-late defers samples only while the
// ARM7 is halted, and the real ARM7 reaches the sound registers only awake: nothing is ever deferred at its accesses,
// and they come after the events of its slice's start. The audible driver reads and writes them while the ARM7 stays
// halted, at two kinds of time: inside its own scheduler event (a sample's event at the same cycle may be queued after
// it) and at the ARM9's wake word, inside an ARM9 slice (a sample due inside the ARM9's current block has not had its
// event yet: the event runs at the next block boundary). There one event a sample left such a sample for after the
// access while Spu::syncLate (spudefer=N) mixed it first. Here both mix every sample whose time is <= now: the
// deferred ones (spu_defer_wake: Spu::deferExit), then any sample event due by now, run at its own time. Afterwards
// the two queues are alike (the SPU's event at the first sample after now) and so is the SPU. Only while the ARM7 is
// halted (awake, nothing is deferred, and running a sample before an ARM7 access due earlier would reorder them).
uint32_t sndHleSpuSync(Core *c) {
    Spu &spu = c->spu;
    if (spu.silentMode() || spu.lateEvents() || !c->interpreter[1].halted) return 0;
    uint32_t now = c->globalCycles, early = 0;
    for (int guard = 0; guard < 8; guard++) {
        spu_defer_wake(c);
        size_t i = 0, n = c->events.size();
        while (i < n && c->events[i].task != NDS_SPU_SAMPLE) i++;
        if (i == n || (int32_t)(c->events[i].cycles - now) > 0) break;
        c->globalCycles = c->events[i].cycles; // (the sample's own time: its successor is queued from there)
        c->unschedule(NDS_SPU_SAMPLE);
        c->tasks[NDS_SPU_SAMPLE]();
        c->globalCycles = now;
        early++;
    }
    nds_snd_hle_stats.spuSync += early;
    return early;
}
bool sndHleWake(Core *c) {
    SndHle *h = sndHleOf(c);
    if (!h || !h->aud.audible || c->arm7Fast.snd.restoring) return false;
    h->iterate(false);
    return true;
}
bool sndHleBegin(Core *c, uint32_t list) {
    if (!nds_snd_hle) return false;
    SndHle *h = sndHleGet(c);
    h->begin(c->arm7Fast.snd.work);
    h->mirror(list);
    if (!c->spu.silentMode()) {
        // (integ/r2 review 4) sound on: the fast path runs only while the audible driver follows (sndHleAllow). A
        // driver it does not know turns it off here (not at the next frame: a list before that would engage the
        // silent HLE with sound on); one it knows turns it on, and if the fast path cannot take the sound lists the
        // driver gives up (nothing would ever engage it)
        c->hleArm7.fastSync();
        if (!h->aud.gaveUp && !(c->arm7Fast.active && (c->arm7Fast.mode & ARM7F_IPC_SND))) {
            h->aud.mirror = 0;
            h->aud.gaveUp = 1;
            note(NOTE_NO_FAST);
            c->hleArm7.fastSync();
        }
    }
    return !h->aud.gaveUp;
}
void sndHleEngage(Core *c) { if (SndHle *h = sndHleOf(c)) h->engage(); }
void sndHleMirror(Core *c, uint32_t list) {
    SndHle *h = sndHleOf(c);
    if (!h) return;
    if (h->resume) h->resumeCheck(list); // (sound/resume: the real driver's lists until it is idle)
    else h->mirror(list);
    if (h->aud.gaveUp && !c->spu.silentMode()) c->hleArm7.fastSync(); // (review 4: as sndHleBegin)
}
int sndHleAnswer(Core *c, uint32_t list) {
    SndHle *h = sndHleOf(c);
    if (!h || !h->aud.audible || c->arm7Fast.snd.restoring) return 0;
    int r = h->answer(list);
    return r > 0 ? 1 : r == 0 ? -1 : 0;
}
bool sndHleAudible(Core *c) {
    SndHle *h = sndHleOf(c);
    return h && h->aud.audible && !c->arm7Fast.snd.restoring;
}
// (mix-gate) Silent too: a list that holds command 33 is answered by the audible driver whenever it plays or follows
// (mirror: engage() at this list makes it audible; a failed mirror has cleared mirror and set gaveUp, and mirror needs
// the key, sndHleBegin), and its SNDDriverInfo block reads only what silent mode keeps exact (its own state and
// SOUNDxCNT's readable bits). With `!silentMode()` here a silent game that sends 33 (Resident Evil, Rhythm Heaven)
// never engaged (noEngage at the first such list: the game's own ARM7 driver for the session; calib model RE +2.42 ms,
// Rhythm Heaven +1.05 ms a frame against mixing), and a Sound Off while engaged handed the sound to it at that list.
bool sndHleInfo(Core *c) {
    SndHle *h = sndHleOf(c);
    return h && !h->aud.gaveUp && (h->aud.mirror || h->aud.audible) && h->drv.info &&
           (!h->drv.allow || SndDrv::allowed(h->drv.allow, SNDU_CMD, 33));
}

static uint32_t rd7(void *ctx, uint32_t a) { return ((Core *)ctx)->memory.read<uint32_t>(1, a); }

// SND_LockChannel's end (hle_arm7.h): "ands / tst rX, #1", then the flags & 1 branch on sWeakLockChannel and the
// other on sLockChannel, each a conditional load, orr with the mask and store. Two forms:
//  (a) NSMB, MKDS, Platinum, RE, Rhythm Heaven, TWEWY: each branch loads its variable's address from the literal pool
//      (ldrne r0, =v; ldrne r1, [r0, #i]; orrne r1, r1, rM; strne r1, [r0, #i]; the same with eq; the 2007 driver
//      reaches both variables through one pointer, at +0 and +4);
//  (b) Golden Sun: Dark Dawn (2010): the pointer is in a register loaded at the function's start, which only the
//      loop's reads use (ldrne rA, [rB, #i]; orrne rA, rA, rM; strne rA, [rB, #i]; ldreq rA, [rB, #j]; orreq; streq;
//      "ldr rB, =v" between the function's stmdb and here, rB not written in between).
__attribute__((cold)) bool sndLockVars(SndRd32 rd, void *ctx, uint32_t c, uint32_t lo, uint32_t *weak, uint32_t *lock) {
    uint32_t w[9];
    w[0] = rd(ctx, c);
    if ((w[0] & 0xFEF0FFFFu) != 0xE2100001u) return false;
    for (int i = 1; i < 9; i++) w[i] = rd(ctx, c + 4u * (uint32_t)i);
    if ((w[1] & 0xFFFFF000u) == 0x159F0000u && (w[2] & 0xFFFFF000u) == 0x15901000u &&
        (w[3] & 0xFFFFFFF0u) == 0x11811000u && w[4] == (0x15801000u | (w[2] & 0xFFFu)) &&
        (w[5] & 0xFFFFF000u) == 0x059F0000u && (w[6] & 0xFFFFF000u) == 0x05901000u &&
        (w[7] & 0xFFFFFFF0u) == 0x01811000u && w[8] == (0x05801000u | (w[6] & 0xFFFu))) {
        *weak = rd(ctx, c + 12u + (w[1] & 0xFFFu)) + (w[2] & 0xFFFu);
        *lock = rd(ctx, c + 28u + (w[5] & 0xFFFu)) + (w[6] & 0xFFFu);
        return true;
    }
    // (b)
    uint32_t b = (w[1] >> 16) & 15u, a = (w[1] >> 12) & 15u, a2 = (w[4] >> 12) & 15u;
    if ((w[1] & 0xFFF00000u) != 0x15900000u || b == 15u || b == 13u ||
        (w[2] & 0xFFFFFFF0u) != (0x11800000u | a << 16 | a << 12) || w[3] != (0x15800000u | b << 16 | (w[1] & 0xFFFFu)) ||
        (w[4] & 0xFFFF0000u) != (0x05900000u | b << 16) || (w[5] & 0xFFFFFFF0u) != (0x01800000u | a2 << 16 | a2 << 12) ||
        w[6] != (0x05800000u | b << 16 | (w[4] & 0xFFFFu)) || (w[2] & 15u) != (w[5] & 15u) || a == b || a2 == b)
        return false;
    for (uint32_t d = c - 4u; d >= lo && d + 0x200u > c; d -= 4u) {
        uint32_t x = rd(ctx, d);
        if ((x & 0xFFFF0000u) == 0xE92D0000u) return false;          // stmdb sp!: the function's entry, no load seen
        if ((x & 0x0F7F0000u) == 0x051F0000u && ((x >> 12) & 15u) == b && (x >> 28) == 0xEu) { // ldr rB, [pc, #+-imm]
            uint32_t v = rd(ctx, (x & 0x00800000u) ? d + 8u + (x & 0xFFFu) : d + 8u - (x & 0xFFFu));
            *weak = v + (w[1] & 0xFFFu);
            *lock = v + (w[4] & 0xFFFu);
            return true;
        }
        // anything else that writes rB on the way (a data-processing result, a load, a multiply, an ldm, a call for a
        // caller-saved register; a halfword access counts as a write either way: fail closed): not the form known
        uint32_t rd12 = (x >> 12) & 15u, rd16 = (x >> 16) & 15u;
        bool mul = (x & 0x0FC000F0u) == 0x90u, mull = (x & 0x0F8000F0u) == 0x00800090u;
        bool dp = (x & 0x0C000000u) == 0 && !mul && !mull && ((x >> 21) & 0xCu) != 0x8u; // (not tst/teq/cmp/cmn, bx)
        if ((dp && rd12 == b) || ((x & 0x0C100000u) == 0x04100000u && rd12 == b) || (mul && rd16 == b) ||
            (mull && (rd16 == b || rd12 == b)) || ((x & 0x0E100000u) == 0x08100000u && (x >> b & 1u)) ||
            ((x & 0x0F000000u) == 0x0B000000u && (b < 4u || b == 12u)))
            return false;
    }
    return false;
}

// NitroSDK's sound driver in the ARM7's memory. SND_CalcRandom is the function with the generator's two constants in
// its literal pool; the thread's loop is the one place that calls it right before an unconditional branch back, and
// the calls before that one are, last to first, SND_UpdateSharedWork, SND_ExChannelMain, SND_SeqMain, SND_CommandProc
// and SND_UpdateExChannel. The fingerprint is an FNV-1a hash over the words from the lowest of these six functions to
// 0x100 bytes past the highest one's entry, with what the link moves taken out (call targets, RAM addresses in
// literal pools), and over the driver's tables (sine, decibel-square without its entry 0, shift, channel order,
// attack), which must be the ones SndDrv has. ARM code only (a Thumb driver is not recognised: the real ARM7 plays).
__attribute__((cold)) bool sndScanDriver(Core *core, SndScan *out) {
    static const uint32_t regions[2][2] = { { 0x037F8000u, 0x03810000u }, { 0x02380000u, 0x023C0000u } };
    memset(out, 0, sizeof(*out));
    for (int r = 0; r < 2; r++) {
        uint32_t lo = regions[r][0], hi = regions[r][1], lit = 0, sin = 0;
        for (uint32_t a = lo; a + 8 <= hi; a += 4) {
            uint32_t w = core->memory.read<uint32_t>(1, a);
            if (w == 0x0019660Du && core->memory.read<uint32_t>(1, a + 4) == 0x3C6EF35Fu) lit = a;
            else if (w == 0x130C0600u && !sin) sin = a; // the sine table's first bytes
        }
        if (!lit || !sin) continue;
        // the tables
        for (uint32_t i = 0; i < 33; i++)
            if ((int8_t)core->memory.read<uint8_t>(1, sin + i) != SndDrv::sinTable[i]) return false;
        uint32_t t = sin + 0x24u;
        for (uint32_t i = 1; i < 128; i++)
            if ((int16_t)core->memory.read<uint16_t>(1, t + i * 2u) != SndDrv::dbSquare[i]) return false;
        int32_t dbsq0 = (int16_t)core->memory.read<uint16_t>(1, t);
        if (dbsq0 != -32768 && dbsq0 != -723) return false;
        // (the shift table, the channel order and the attack table follow, in the 2007 driver after a second
        // decibel table of 0x100 bytes)
        static const uint8_t shiftTab[4] = { 0, 1, 2, 4 };
        bool tabs = false;
        for (uint32_t u = t + 0x100u; u <= t + 0x200u && !tabs; u += 0x100u) {
            tabs = true;
            for (uint32_t i = 0; i < 4; i++) tabs = tabs && core->memory.read<uint8_t>(1, u + i) == shiftTab[i];
            for (uint32_t i = 0; i < 16; i++) tabs = tabs && core->memory.read<uint8_t>(1, u + 4u + i) == SndDrv::allocOrder[i];
            for (uint32_t i = 0; i < 19; i++) tabs = tabs && core->memory.read<uint8_t>(1, u + 0x14u + i) == SndDrv::attackTable[i];
        }
        if (!tabs) return false;
        // the loop
        for (uint32_t b = lo + 0x40u; b + 8 <= hi; b += 4) {
            uint32_t w = core->memory.read<uint32_t>(1, b);
            if ((w & 0xFF000000u) != 0xEB000000u) continue;
            uint32_t target = b + 8u + (uint32_t)(((int32_t)(w << 8) >> 8) * 4);
            if (target < lit - 0x40u || target >= lit) continue;
            if ((core->memory.read<uint32_t>(1, b + 4) & 0xFF800000u) != 0xEA800000u) continue; // b <back>
            uint32_t fn[6] = { target, 0, 0, 0, 0, 0 };
            int n = 1;
            for (uint32_t c = b - 4; c >= b - 0x40u && n < 6; c -= 4) {
                uint32_t x = core->memory.read<uint32_t>(1, c);
                if ((x & 0xFF000000u) == 0xEB000000u) fn[n++] = c + 8u + (uint32_t)(((int32_t)(x << 8) >> 8) * 4);
            }
            if (n < 6) continue;
            uint32_t flo = fn[0], fhi = fn[0];
            for (int i = 1; i < 6; i++) {
                if (fn[i] < flo) flo = fn[i];
                if (fn[i] > fhi) fhi = fn[i];
            }
            if (flo < lo || fhi + 0x100u > hi || fhi - flo > 0x10000u) continue;
            uint32_t h = 0x811C9DC5u;
            auto mix = [&h](uint32_t v) { for (int i = 0; i < 4; i++) { h = (h ^ (v & 0xFFu)) * 0x01000193u; v >>= 8; } };
            for (uint32_t c = flo; c < fhi + 0x100u; c += 4) {
                uint32_t x = core->memory.read<uint32_t>(1, c);
                if ((x & 0x0F000000u) == 0x0B000000u) x &= 0xFF000000u;       // bl: the target is the link's
                else if ((x >> 24) == 0x02u || (x >> 24) == 0x03u) x = 0x02000000u; // an address (or andeq-moveq #imm)
                mix(x);
            }
            mix((uint32_t)dbsq0);
            // SND_LockChannel's end: "if (flags & 1) sWeakLockChannel |= mask; else sLockChannel |= mask", in
            // either compiled form (sndLockVars; snd-games: Golden Sun: Dark Dawn's was not known, unknown_driver=1):
            // the two variables' addresses
            uint32_t slo = flo - lo > 0x2000u ? flo - 0x2000u : lo, shi = hi - fhi > 0x2000u ? fhi + 0x2000u : hi;
            for (uint32_t c = slo; c + 36 <= shi && !out->lockAddr; c += 4)
                sndLockVars(rd7, core, c, slo, &out->weakAddr, &out->lockAddr);
            auto ram = [](uint32_t a) { return (a >> 24) == 0x02u || (a >> 24) == 0x03u; };
            if (!ram(out->lockAddr) || !ram(out->weakAddr) || out->lockAddr == out->weakAddr) return false;
            // the interval alarm: SND_StartIntervalTimer's (OS_SetPeriodicAlarm(&alarm, OS_GetTick() + period,
            // period = 2728, ...)) right before the loop; its OSAlarm is the literal-pool address, in the thread's
            // code (the 2007 driver inlines the call) or in a function called there, whose period word is 2,728
            // (snd-games: Golden Sun: Dark Dawn's thread loads it 0x70 bytes before the loop's head, ahead of the
            // OS_GetTick and the call: 0x80 bytes are looked at)
            uint32_t head = b + 12u + (uint32_t)(((int32_t)(core->memory.read<uint32_t>(1, b + 4) << 8) >> 8) * 4);
            for (uint32_t c = head - 4u; c >= head - 0x80u && c > lo && !out->alarmAddr; c -= 4) {
                uint32_t x = core->memory.read<uint32_t>(1, c);
                bool call = (x & 0xFF000000u) == 0xEB000000u;
                uint32_t f = call ? c + 8u + (uint32_t)(((int32_t)(x << 8) >> 8) * 4) : c;
                for (uint32_t d = f; d < f + (call ? 0x60u : 4u) && d >= lo && d + 4 <= hi && !out->alarmAddr; d += 4) {
                    uint32_t w = core->memory.read<uint32_t>(1, d); // ldr rX, [pc, #+-imm]
                    if ((w & 0x0F7F0000u) != 0x051F0000u) continue;
                    uint32_t p = core->memory.read<uint32_t>(1, (w & 0x00800000u) ? d + 8u + (w & 0xFFFu) : d + 8u - (w & 0xFFFu));
                    if (ram(p) && core->memory.read<uint32_t>(1, p + 0x1Cu) == 2728u && core->memory.read<uint32_t>(1, p + 0x20u) == 0)
                        out->alarmAddr = p;
                }
            }
            // (integ/r3) the shape the HLE relies on, in this binary (sndDriverShapeOk): else the real driver plays
            uint32_t w4[0x60], w1[0x60];
            for (uint32_t i = 0; i < 0x60u; i++) {
                w4[i] = core->memory.read<uint32_t>(1, fn[4] + 4u * i);
                w1[i] = core->memory.read<uint32_t>(1, fn[1] + 4u * i);
            }
            uint32_t seed = core->memory.read<uint32_t>(1, lit - 4);
            if (!sndDriverShapeOk(w4, 0x60u, w1, 0x60u, out->alarmAddr, seed)) return false;
            out->seqMain = fn[3];
    out->sharedFn = fn[1];
    out->cmdProc = fn[4];
            out->seedAddr = core->memory.read<uint32_t>(1, lit - 4);
            // (sound/r4) READ_DRIVER_INFO's addresses, when the code is the SDK's (else 0: the real driver answers it)
            if (!sndInfoScan(rd7, core, fn[4], fn[3], slo, shi, out->weakAddr, out->lockAddr, &out->infoWork, &out->infoCallback))
                out->infoWork = out->infoCallback = 0;
            out->hash = h;
            out->dbsq0 = dbsq0;
            return true;
        }
    }
    return false;
}

// (integ/r3, hle_arm7.h) the matched driver's shape: what a different SDK revision could change under the same tables
// and loop and the HLE would read wrong (the command numbering, SNDSharedWork's status fields), and the two addresses
// the engage and the phase read (the seed, the interval alarm), found in RAM
__attribute__((cold)) bool sndDriverShapeOk(const uint32_t *cmdProc, uint32_t n4, const uint32_t *sharedWork, uint32_t n1, uint32_t alarmAddr,
                      uint32_t seedAddr) {
    auto ram = [](uint32_t a) { return (a >> 24) == 0x02u || (a >> 24) == 0x03u; };
    if (!ram(alarmAddr) || !ram(seedAddr)) return false;
    bool dispatch = false;
    for (uint32_t i = 0; i + 2 < n4 && !dispatch; i++) {
        uint32_t c = cmdProc[i], r = (c >> 16) & 15u;   // cmp rX, #0x21 (always)
        if ((c & 0xFFF0FFFFu) != 0xE3500021u) continue;
        if (cmdProc[i + 1] == (0x908FF100u | r)) {      // (a) addls pc,pc,rX,lsl #2: the default, then 34 branches
            uint32_t nb = 0;
            while (i + 2 + nb < n4 && (cmdProc[i + 2 + nb] >> 24) == 0xEAu) nb++;
            dispatch = nb == 35;
            continue;
        }
        // (b) (sound/r4: Golden Sun: Dark Dawn's 2010 driver) a halfword table: "bhi default; add rY,pc,rX,lsl #1;
        // ldrh rY,[rY,#4]; add pc,pc,rY", then 34 offsets (17 words) from the "add pc"'s pc. Each lands on a word
        // after the table and before the default's target, which lies past the table: else not this form
        int32_t off = ((int32_t)(cmdProc[i + 1] << 8) >> 8) * 4;
        if (i + 5 + 17 > n4 || (cmdProc[i + 1] >> 24) != 0x8Au || off <= 0) continue;
        uint32_t y = (cmdProc[i + 2] >> 12) & 15u;
        if (y == 15u || cmdProc[i + 2] != (0xE08F0080u | y << 12 | r) || cmdProc[i + 3] != (0xE1D000B4u | y << 16 | y << 12) ||
            cmdProc[i + 4] != (0xE08FF000u | y))
            continue;
        uint32_t def = 4u * (i + 1) + 8u + (uint32_t)off;                       // the default's offset in the function
        uint32_t pc = 4u * (i + 4) + 8u, end = 4u * (i + 5 + 17);              // ("add pc"'s pc, the table's end)
        bool ok = def > end;
        for (uint32_t k = 0; k < 34 && ok; k++) {
            uint32_t h = (cmdProc[i + 5 + k / 2] >> (16 * (k & 1))) & 0xFFFFu;
            ok = (h & 3u) == 0 && pc + h >= end && pc + h < def;
        }
        dispatch = ok;
    }
    bool st8 = false, stA = false;   // strh rX, [rY, #8] / #0xA (pre-indexed, immediate offset, no write-back)
    for (uint32_t i = 0; i < n1; i++) {
        uint32_t x = sharedWork[i];
        if ((x & 0x0FF00FFFu) == 0x01C000B8u) st8 = true;
        if ((x & 0x0FF00FFFu) == 0x01C000BAu) stA = true;
    }
    return dispatch && st8 && stA;
}

// ---------------------------------------------------------------- (sound/r4) READ_DRIVER_INFO in the driver's code
namespace {
struct InfoRd {
    SndRd32 rd;
    void *ctx;
    uint32_t operator()(uint32_t a) const { return rd(ctx, a); }
    // "bl t" at a: t, else 0
    uint32_t bl(uint32_t a) const {
        uint32_t x = rd(ctx, a);
        return (x & 0xFF000000u) == 0xEB000000u ? a + 8u + (uint32_t)(((int32_t)(x << 8) >> 8) * 4) : 0u;
    }
    // "ldr rX, [pc, #+-imm]" (always) at a: the literal, rX in *r; else false
    bool lit(uint32_t a, uint32_t *r, uint32_t *v) const {
        uint32_t x = rd(ctx, a);
        if ((x & 0xFF7F0000u) != 0xE51F0000u) return false;
        *r = (x >> 12) & 15u;
        *v = rd(ctx, (x & 0x00800000u) ? a + 8u + (x & 0xFFFu) : a + 8u - (x & 0xFFFu));
        return true;
    }
};
}

// SND_CommandProc's case id: its first instruction, from either dispatch form (sndDriverShapeOk), or 0
__attribute__((cold)) static uint32_t infoCase(const InfoRd &rd, uint32_t cmdProc, uint32_t id) {
    for (uint32_t a = cmdProc; a < cmdProc + 0x180u; a += 4) {
        uint32_t c = rd(a), r = (c >> 16) & 15u;
        if ((c & 0xFFF0FFFFu) != 0xE3500021u) continue; // cmp rX, #0x21
        uint32_t n = rd(a + 4);
        if (n == (0x908FF100u | r)) { // (a) addls pc, pc, rX, lsl #2: the default at a + 8, a branch per id after it
            uint32_t b = a + 12u + 4u * id, x = rd(b);
            return (x >> 24) == 0xEAu ? b + 8u + (uint32_t)(((int32_t)(x << 8) >> 8) * 4) : 0u;
        }
        uint32_t y = (rd(a + 8) >> 12) & 15u; // (b) bhi; add rY, pc, rX, lsl #1; ldrh rY, [rY, #4]; add pc, pc, rY
        if ((n >> 24) != 0x8Au || y == 15u || rd(a + 8) != (0xE08F0080u | y << 12 | r) ||
            rd(a + 12) != (0xE1D000B4u | y << 16 | y << 12) || rd(a + 16) != (0xE08FF000u | y))
            return 0;
        uint32_t h = (rd(a + 20u + 4u * (id >> 1)) >> (16u * (id & 1u))) & 0xFFFFu;
        return (h & 3u) ? 0u : a + 24u + h;
    }
    return 0;
}

// (sound/resume, hle_arm7.h) sndResumeScan's parts: the first of n words from a with (word & mask) == val, or 0;
// the literal of "ldr rX, [pc, #+imm]" at a
__attribute__((noinline, cold)) static uint32_t findWord(const InfoRd &rd, uint32_t a, uint32_t n, uint32_t mask, uint32_t val) {
    for (; a && n; n--, a += 4) if ((rd(a) & mask) == val) return a;
    return 0;
}
__attribute__((noinline, cold)) static uint32_t litAt(const InfoRd &rd, uint32_t a) { return rd(a + 8u + (rd(a) & 0xFFFu)); }
// The case's function (its "bl f" in the case's first three words): the variable of its first literal load "ldr r1,
// =var", stored to by "str r0, [r1]" with nothing but other literal loads and "cmp r0, #imm" between
__attribute__((noinline, cold)) static uint32_t resumeVar(const InfoRd &rd, uint32_t cmdProc, uint32_t id) {
    uint32_t c = findWord(rd, infoCase(rd, cmdProc, id), 3, 0xFF000000u, 0xEB000000u);
    uint32_t l = findWord(rd, c ? rd.bl(c) : 0u, 6, 0xFFFF0000u, 0xE59F0000u);
    if (!l || (rd(l) & 0xF000u) != 0x1000u) return 0;
    for (uint32_t a = l + 4; a < l + 20; a += 4) {
        uint32_t x = rd(a);
        if (x == 0xE5810000u) return litAt(rd, l);
        if ((x & 0xFFFFF000u) != 0xE3500000u && ((x & 0xFFFF0000u) != 0xE59F0000u || (x & 0xF000u) == 0x1000u)) return 0;
    }
    return 0;
}

__attribute__((cold)) bool sndResumeScan(SndRd32 rdf, void *ctx, uint32_t sharedFn, uint32_t cmdProc, SndResumeScan *out) {
    const InfoRd rd = { rdf, ctx };
    auto ram = [](uint32_t a) { return ((a >> 24) == 0x02u || (a >> 24) == 0x03u) && !(a & 3u); };
    memset(out, 0, sizeof(*out));
    // SND_UpdateSharedWork: "ldr rA, =SNDi_SharedWork" (its first literal load), "ldr rA, [rA]" within two words,
    // "cmp rA, #0" within two more, "beq"
    uint32_t l = findWord(rd, sharedFn, 8, 0xFFFF0000u, 0xE59F0000u), r = l ? (rd(l) >> 12) & 15u : 0u;
    uint32_t k = findWord(rd, l ? l + 4 : 0u, 2, ~0u, 0xE5900000u | r << 16 | r << 12);
    k = findWord(rd, k ? k + 4 : 0u, 2, ~0u, 0xE3500000u | r << 16);
    if (k && (rd(k + 4) >> 24) == 0x0Au) out->sharedVar = litAt(rd, l);
    // SND_CommandProc's loop test (its first "b", within 12 words): "mov r0, rQ" (rQ a literal loaded before the b)
    // or "ldr r0, =queue"; "bl OS_ReceiveMessage; cmp r0, #0; bne" within four words
    uint32_t b = findWord(rd, cmdProc, 12, 0xFF000000u, 0xEA000000u), q = 0;
    uint32_t t = b ? b + 8u + (uint32_t)(((int32_t)(rd(b) << 8) >> 8) * 4) : 0u, x = t ? rd(t) : 0u;
    if ((x & 0xFFFFFFF0u) == 0xE1A00000u) l = findWord(rd, cmdProc, (b - cmdProc) >> 2, 0xFFFFF000u, 0xE59F0000u | (x & 15u) << 12);
    else l = (x & 0xFFFFF000u) == 0xE59F0000u ? t : 0u;
    q = l ? litAt(rd, l) : 0u;
    k = findWord(rd, t ? t + 4 : 0u, 4, ~0u, 0xE3500000u);
    if (!k || (rd(k - 4) >> 24) != 0xEBu || (rd(k + 4) >> 24) != 0x1Au || !ram(q)) return false;
    // OSMessageQueue's last four words: msgArray (the array right after the queue), msgCount, firstIndex, usedCount
    for (uint32_t a = q; a < q + 0x14u && !out->queueUsed; a += 4) {
        uint32_t n = rd(a + 4);
        if (rd(a) == a + 0x10u && n - 1u < 64u && rd(a + 8) < n && rd(a + 12) <= n) out->queueUsed = a + 12u;
    }
    out->panVar = resumeVar(rd, cmdProc, 24);       // MASTER_PAN: SND_SetMasterPan's sMasterPan
    out->surroundVar = resumeVar(rd, cmdProc, 22);  // SURROUND_DECAY: SND_SetSurroundDecay's sSurroundDecay
    return ram(out->sharedVar) && out->queueUsed && ram(out->panVar) && ram(out->surroundVar) &&
           out->panVar != out->surroundVar;
}

// ARMv5 instruction encodings from ARM DDI 0100 (A3.4 data processing, A3.11 load/store, A3.14 branch)
static constexpr uint32_t armCond(uint32_t c) { return c << 28; }
static constexpr uint32_t armMovReg(uint32_t rd, uint32_t rm) { return armCond(14u) | 13u << 21 | rd << 12 | rm; }
static constexpr uint32_t armMovImm(uint32_t rd, uint32_t rot, uint32_t imm8) { return armCond(14u) | 1u << 25 | 13u << 21 | rd << 12 | rot << 8 | imm8; }
static constexpr uint32_t armAddImm(uint32_t rd, uint32_t rn, uint32_t rot, uint32_t imm8) { return armCond(14u) | 1u << 25 | 4u << 21 | rn << 16 | rd << 12 | rot << 8 | imm8; }
static constexpr uint32_t armAddLsl(uint32_t rd, uint32_t rn, uint32_t rm, uint32_t sh) { return armCond(14u) | 4u << 21 | rn << 16 | rd << 12 | sh << 7 | rm; }
static constexpr uint32_t armCmpImm(uint32_t rn, uint32_t imm8) { return armCond(14u) | 1u << 25 | 10u << 21 | 1u << 20 | rn << 16 | imm8; }
static constexpr uint32_t armStrImm(uint32_t rd, uint32_t rn, uint32_t imm12) { return armCond(14u) | 1u << 26 | 1u << 24 | 1u << 23 | rn << 16 | rd << 12 | imm12; }
static constexpr uint32_t armLdrPc(uint32_t cond, uint32_t rd) { return armCond(cond) | 1u << 26 | 1u << 24 | 1u << 23 | 1u << 20 | 15u << 16 | rd << 12; }
static constexpr uint32_t armBranch(uint32_t cond, int32_t words) { return armCond(cond) | 5u << 25 | ((uint32_t) words & 0xFFFFFFu); }

// The handler's body at c, the destination in rD (a register the calls keep: r4-r11): the copy, the address, the 16
// channel words, the lock mask (hle_arm7.h sndInfoScan). SNDi_Work in *work, the three functions it calls in fn.
__attribute__((cold)) static bool infoBody(const InfoRd &rd, uint32_t c, uint32_t d, uint32_t *work, uint32_t fn[3]) {
    uint32_t r0, w0, rB, w1;
    if (d < 4u || d > 11u || !rd.lit(c, &r0, &w0) || r0 != 0 || rd(c + 4) != armMovReg(1u, d) || rd(c + 8) != armMovImm(2u, 13u, 0x46u) ||
        !(fn[0] = rd.bl(c + 12)) || !rd.lit(c + 16, &rB, &w1) || w1 != w0)
        return false;
    uint32_t x = rd(c + 20), rC = (x >> 12) & 15u, i = rd(c + 28) >> 12 & 15u;
    if (x != armAddImm(rC, d, 10u, 1u) || rd(c + 24) != armStrImm(rB, rC, 0x1C0u) ||
        rd(c + 28) != armMovImm(i, 0u, 0u) || i < 4u || i > 11u || i == d ||           // mov rI, #0
        rd(c + 32) != armMovReg(0u, i) || !(fn[1] = rd.bl(c + 36)) ||                  // mov r0, rI; bl ctrl
        rd(c + 40) != armAddLsl(1u, d, i, 2u) || rd(c + 44) != armAddImm(1u, 1u, 10u, 1u) || // add r1, rD, rI, lsl #2; +0x1000
        rd(c + 48) != armStrImm(0u, 1u, 0x180u) || rd(c + 52) != armAddImm(i, i, 0u, 1u) ||  // str r0, [r1, #0x180]; rI++
        rd(c + 56) != armCmpImm(i, 16u) || rd(c + 60) != armBranch(11u, -9) ||         // cmp rI, #16; blt
        rd(c + 64) != armMovImm(0u, 0u, 0u) || !(fn[2] = rd.bl(c + 68)) ||             // mov r0, #0; bl lock
        rd(c + 72) != armAddImm(1u, d, 10u, 1u) || rd(c + 76) != armStrImm(0u, 1u, 0x1C4u)) // str r0, [rD + 0x11C4]
        return false;
    *work = w0;
    return true;
}

// SNDi_Work's alarms in the code between lo and hi: SND_AlarmInit (8 SNDAlarms 0x40 bytes apart at +0xF80: enable +0
// and id +1 cleared; "add rX, rW, rN, lsl #6" with rW = SNDi_Work, "strb rZ, [rX, #0xF80]", "#0xF81", "cmp rN, #8")
// and SND_SetupAlarm (rW = SNDi_Work + 0xF80, rN = r0 the alarm: the OSAlarm at +0x14 cancelled, "add r0, rX, #0x14";
// tick +4 and +8, period +0xC and +0x10 as words, id +1 as a byte)
__attribute__((cold)) static bool infoAlarms(const InfoRd &rd, uint32_t lo, uint32_t hi, uint32_t work) {
    bool init = false, setup = false;
    for (uint32_t a = lo + 0x20u; a + 0x44u <= hi && !(init && setup); a += 4) {
        uint32_t x = rd(a);
        if ((x & 0xFFF00FF0u) != 0xE0800300u) continue;
        uint32_t rX = x >> 12 & 15u, rW = x >> 16 & 15u, rN = x & 15u, v = 0, r = 16;
        for (uint32_t k = 1; k <= 8 && r != rW; k++) if (!rd.lit(a - 4u * k, &r, &v)) r = 16;
        if (r != rW || rX == rW || rX == 15u) continue;
        uint32_t m = 0;
        for (uint32_t k = 1; k <= 16; k++) {
            uint32_t y = rd(a + 4u * k), b = y & 0xFFFF0FFFu;
            m |= b == (0xE5C00F80u | rX << 16) ? 1u : b == (0xE5C00F81u | rX << 16) ? 2u : y == (0xE3500008u | rN << 16) ? 4u :
                 b == (0xE5800004u | rX << 16) ? 8u : b == (0xE5800008u | rX << 16) ? 16u : b == (0xE580000Cu | rX << 16) ? 32u :
                 b == (0xE5800010u | rX << 16) ? 64u : b == (0xE5C00001u | rX << 16) ? 128u : y == (0xE2800014u | rX << 16) ? 256u : 0u;
        }
        init = init || (v == work && (m & 7u) == 7u);
        setup = setup || (v == work + 0xF80u && rN == 0 && (m & 0x1F8u) == 0x1F8u);
    }
    return init && setup;
}

// The sequencer's SNDExChannel callback (seq.c ChannelCallback): the function whose address SND_SeqMain's note-on code
// passes to SND_AllocExChannel ("ldr r3, =cb", the call within 12 words with nothing on the way writing r3: the 2007
// driver computes the other arguments in between, 9 words), the callee storing the callback and its data at +0x48 and
// +0x4C of the channel in its first 0x200 bytes (2007: at +0x130) or in the first 0x80 of a function it calls there
// (2005-2006: ExChannelSetup); and which is the SDK's: "cmp r1, #1" (SND_EX_CHANNEL_CALLBACK_FINISH), the channel (r0,
// moved) its prio +0x22 cleared and its nextLink +0x50 read, the track (r2, moved) its channel_list +0x3C read. One
// such address in the code around SND_SeqMain (+-0x4000), else 0.
__attribute__((cold)) static uint32_t infoCallback(const InfoRd &rd, uint32_t seqMain, uint32_t lo, uint32_t hi) {
    uint32_t found = 0;
    uint32_t a0 = seqMain - lo > 0x4000u ? seqMain - 0x4000u : lo, a1 = hi - seqMain > 0x4000u ? seqMain + 0x4000u : hi;
    for (uint32_t a = a0; a + 0x1Cu <= a1; a += 4) {
        uint32_t r, v, al = 0;
        if (!rd.lit(a, &r, &v) || r != 3u || v < lo || v + 0x60u > hi || (v & 3u) || v == found) continue;
        for (uint32_t k = 1; k <= 12 && !al; k++) {
            uint32_t y = rd(a + 4u * k);
            al = rd.bl(a + 4u * k);
            bool mul = (y & 0x0FC000F0u) == 0x90u || (y & 0x0F8000F0u) == 0x00800090u;
            bool dp = (y & 0x0C000000u) == 0 && !mul && ((y >> 21) & 0xCu) != 0x8u; // (not tst/teq/cmp/cmn)
            if (!al && (((dp || (y & 0x0C100000u) == 0x04100000u) && (y >> 12 & 15u) == 3u) || mul ||
                        ((y & 0x0E100000u) == 0x08100000u && (y & 8u)) || (y & 0x0E000000u) == 0x0A000000u))
                break; // (r3 written, a multiply, an ldm with r3, a branch: not the call's argument)
        }
        if (al < lo || al + 0x200u > hi) continue;
        bool s48 = false, s4c = false;
        auto stores = [&](uint32_t f, uint32_t n) {
            for (uint32_t c = f; c < f + n; c += 4) {
                uint32_t y = rd(c) & 0xFFF00FFFu;
                s48 = s48 || y == 0xE5800048u;
                s4c = s4c || y == 0xE580004Cu;
            }
        };
        stores(al, 0x200u); // (the 2007 driver's stores: +0x130, +0x134)
        for (uint32_t c = al; c < al + 0x200u && !(s48 && s4c); c += 4) { // (2005-2006: in ExChannelSetup, called)
            uint32_t f = rd.bl(c);
            if (f >= lo && f + 0x80u <= hi) { s48 = s4c = false; stores(f, 0x80u); }
        }
        if (!s48 || !s4c) continue;
        uint32_t ch = 16, tr = 16, m = 0;
        for (uint32_t c = v; c < v + 0x60u; c += 4) {
            uint32_t y = rd(c), rn = y >> 16 & 15u;
            if ((y & 0xFFFF0FFFu) == 0xE1A00000u) ch = y >> 12 & 15u;            // mov rC, r0
            else if ((y & 0xFFFF0FFFu) == 0xE1A00002u) tr = y >> 12 & 15u;       // mov rT, r2
            else if (y == 0xE3510001u) m |= 1u;                                  // cmp r1, #1
            else if ((y & 0xFFF00FFFu) == 0xE5C00022u && rn == ch) m |= 2u;      // strb rZ, [rC, #0x22]
            else if ((y & 0x0FF00FFFu) == 0x0590003Cu && rn == tr) m |= 4u;      // ldr rL, [rT, #0x3C]
            else if ((y & 0x0FF00FFFu) == 0x05900050u && rn == ch) m |= 8u;      // ldr rN, [rC, #0x50]
        }
        if (m != 15u) continue;
        if (found) return 0; // (two: not the SDK's code as known)
        found = v;
    }
    return found;
}

// The n words from a are the routine whose hash is want (anyMask leaves literal-pool loads out; src/common/code_hash.h)
__attribute__((noinline, cold)) static bool isRoutine(const InfoRd &rd, uint32_t a, uint32_t n, const uint32_t want[4], uint64_t anyMask = 0) {
    uint32_t w[10], h[4];
    if (n > sizeof(w) / 4) return false;
    for (uint32_t i = 0; i < n; i++) w[i] = rd(a + 4u * i);
    code_hash128(w, n, anyMask, CODE_HASH_NO_POS, h);
    return h[0] == want[0] && h[1] == want[1] && h[2] == want[2] && h[3] == want[3];
}

__attribute__((cold)) bool sndInfoScan(SndRd32 rdf, void *ctx, uint32_t cmdProc, uint32_t seqMain, uint32_t lo, uint32_t hi, uint32_t weakAddr,
                 uint32_t lockAddr, uint32_t *workOut, uint32_t *callbackOut) {
    const InfoRd rd = { rdf, ctx };
    *workOut = *callbackOut = 0;
    uint32_t t = infoCase(rd, cmdProc, 33), work = 0, fn[3] = {}, x = rd(t);
    if (!t) return false;
    // inline (Platinum's build, Golden Sun's): ldr rD, [sp, #i]; the body. A call (MKDS's, NSMB's): ldr r0, [sp, #i];
    // bl f; f: stmdb sp!, {.., rD, .., lr}; (sub sp, sp, #n); mov rD, r0; the body
    if ((x & 0xFFFF0000u) != 0xE59D0000u) return false;
    uint32_t d = (x >> 12) & 15u;
    if (d) { if (!infoBody(rd, t + 4, d, &work, fn)) return false; }
    else {
        uint32_t f = rd.bl(t + 4), p = f + 4;
        if (!f || (rd(f) & 0xFFFF4000u) != 0xE92D4000u) return false;
        if ((rd(p) & 0xFFFFFF00u) == 0xE24DD000u) p += 4;
        d = (rd(p) >> 12) & 15u;
        if (rd(p) != (0xE1A00000u | d << 12) || !(rd(f) >> d & 1u) || !infoBody(rd, p + 4, d, &work, fn)) return false;
    }
    // MI_CpuCopy32, in the form of the 2005-2006 SDKs or the 2007 one's (Platinum's build: each conditional transfer behind
    // two branches), and SND_GetChannelControl (the channel's SOUNDxCNT word)
    static const uint32_t copy[4] = { 0x4ABD00A6u, 0x44760DEAu, 0x4FB55F04u, 0xCA2A8E91u }, copy2[4] = { 0xA5F29F45u, 0x5706BEC0u, 0x4DD14419u, 0x3445C635u };
    static const uint32_t ctrl[4] = { 0x40CBDDA0u, 0x0F21F07Eu, 0x8CD7081Cu, 0x161467FAu };
    if (!isRoutine(rd, fn[0], 6, copy) && !isRoutine(rd, fn[0], 10, copy2)) return false;
    if (!isRoutine(rd, fn[1], 4, ctrl)) return false;
    // SND_GetLockedChannel(flags): flags & 1 ? sWeakLockChannel : sLockChannel (two SDK builds, hashed with the two
    // PC-relative literal loads wildcarded and their targets checked against weakAddr / lockAddr).
    static const uint32_t lockA[4] = { 0x3EF5FD0Eu, 0xFE224391u, 0x357FCB91u, 0x3ADFE555u };
    static const uint32_t lockB[4] = { 0x20299208u, 0xDCC6BAC6u, 0x698DD297u, 0x644B7C00u };
    uint32_t g = fn[2], y = rd(g + 4), z = rd(g + 12);
    bool la = (y & 0xFFFFF000u) == armLdrPc(1u, 0u) && (z & 0xFFFFF000u) == armLdrPc(0u, 0u);
    uint32_t va = rd(g + 12u + (y & 0xFFFu)), vb = rd(g + 20u + (z & 0xFFFu));
    if (!la || va != weakAddr) return false;
    if (isRoutine(rd, g, 6, lockA, (1u << 1) | (1u << 3))) { if (vb != lockAddr) return false; }
    else if (isRoutine(rd, g, 6, lockB, (1u << 1) | (1u << 3))) { if (vb != weakAddr || lockAddr != weakAddr + 4u) return false; }
    else return false;
    *workOut = work;
    if (!infoAlarms(rd, lo, hi, work)) return false;
    uint32_t cb = infoCallback(rd, seqMain, lo, hi);
    *callbackOut = cb;
    return cb != 0;
}

// ---------------------------------------------------------------- the headless runner's switches (headless_main.c)
// sndhle=0|1|2|3, sndfail=N, sndforget=1, sndunseen=c<id>|s<hex byte>|p<hex prefix>|w<format>|i<type>|f<set-up format>|l<set-up loop mode>; after the run a "sndhle ..." line when sndhle= was given. Here rather than in
// the runner's main(): its code stays the base's but for the two calls.
static int g_cli_given, g_shadow;
extern "C" void nds_snd_shadow_begin(void) __attribute__((weak));   // snd_shadow.cpp (PC builds)
extern "C" int nds_snd_shadow_report(void) __attribute__((weak));
extern "C" void nds_snd_phase_begin(void) __attribute__((weak));
extern "C" int nds_snd_hle_cli(const char *a) {
    if (!strncmp(a, "sndhle=", 7)) { nds_snd_hle = atoi(a + 7); g_cli_given = 1; return 1; }
    if (!strncmp(a, "sndfail=", 8)) { nds_snd_hle_failat = (uint32_t)strtoul(a + 8, 0, 0); return 1; }
    if (!strncmp(a, "sndforget=", 10)) { nds_snd_hle_forget = atoi(a + 10); return 1; }
    if (!strncmp(a, "sndunseen=", 10)) {
        const char *v = a + 11;
        uint32_t n = (uint32_t)strtoul(v, 0, a[10] == 's' || a[10] == 'p' ? 16 : 10);
        g_allow_test = SndDrv::k_seen;
        g_allow_test_on = true;
        switch (a[10]) {
        case 'c': g_allow_test.cmd &= ~(1ull << (n & 63)); break;
        case 's': if (n >= 0x80 && n < 0x100) g_allow_test.op[(n >> 5) & 3] &= ~(1u << (n & 31)); break;
        case 'p': if (n >= 0xA0 && n <= 0xA2) g_allow_test.prefix &= (uint8_t)~(1u << (n - 0xA0)); break;
        case 'w': g_allow_test.wave &= (uint8_t)~(1u << (n & 7)); break;
        case 'i': g_allow_test.inst &= (uint8_t)~(1u << (n & 7)); break;
        case 'f': g_allow_test.setup &= (uint8_t)~(1u << (n & 7)); break;   // (integ/r3) SETUP_CHANNEL_PCM's format
        case 'l': g_allow_test.loop &= (uint8_t)~(1u << (n & 7)); break;    // and loop mode
        default: return 0;
        }
        return 1;
    }
    if (!strncmp(a, "sndphase=", 9) && nds_snd_phase_begin) { if (atoi(a + 9)) nds_snd_phase_begin(); return 1; }
    if (!strncmp(a, "sndshadow=", 10) && nds_snd_shadow_begin) {
        g_shadow = atoi(a + 10);
        if (g_shadow) nds_snd_shadow_begin();
        return 1;
    }
    return 0;
}
// A channel whose sound runs (SOUNDxCNT bit 31) though SndDrv let it go and the game has not locked it: a stuck note
// (only while the audible driver plays; 0 otherwise)
int SndHle::stuckChannels() {
    if (!aud.audible || core->arm7Fast.snd.restoring) return 0;
    uint32_t held = drv.st.lockMask | drv.st.weakLockMask;
    int n = 0;
    for (uint32_t i = 0; i < 16; i++)
        if ((ioRead(0x04000403u + 16u * i, 1) & 0x80u) && !(drv.st.ch[i].flags & SNDC_ACTIVE) && !(held >> i & 1u)) n++;
    return n;
}

extern "C" void nds_snd_hle_report(void) {
    const SndHleStats &t = nds_snd_hle_stats;
    SndHle *h = g_hle_built ? (SndHle *)g_hle_mem : nullptr;
    if (g_cli_given)
        printf("sndhle engaged=%u periodic=%u wake=%u lists=%u fail=%u:%08x handoffs=%u unknown_driver=%u hash=%08x "
               "phased=%u stuck=%d spusync=%u stepsmax=%u zone=%u zone_told=%u load_wrong=%u resume_wait=%u resumed=%u "
               "resume_at=%u resume_no=%u why=%u:%u\n", (unsigned)t.engaged, (unsigned)t.periodic, (unsigned)t.wake, (unsigned)t.lists,
               (unsigned)t.failWhy, (unsigned)t.failInfo, (unsigned)t.handoffs, (unsigned)t.unknownDriver,
               (unsigned)t.hash, (unsigned)t.phased, h ? h->stuckChannels() : 0, (unsigned)t.spuSync,
               h ? (unsigned)(h->drv.steps > h->drv.stepsMax ? h->drv.steps : h->drv.stepsMax) : 0u, (unsigned)t.zone,
               (unsigned)t.zoneTold, (unsigned)t.loadWrong, (unsigned)t.resumeWait, (unsigned)t.resumed,
               (unsigned)t.resumeAt, (unsigned)t.resumeNo, (unsigned)g_note[0], (unsigned)g_note[2]);
    if (g_shadow && nds_snd_shadow_report) nds_snd_shadow_report();
}

// (sound/resume, snd_hle.h) the last change of driver: its kind and numbers (the frontend's text)
extern "C" uint32_t nds_snd_hle_why(uint32_t out[4]) {
    if (out) memcpy(out, g_note, sizeof(g_note));
    return g_note_seq;
}
