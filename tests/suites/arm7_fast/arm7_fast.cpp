/* arm7_fast: unit tests for the silent ARM7 fast path (src/noods/core/hle/hle_arm7.cpp: HleArm7, Timers::setScale,
 * Ipc): the gate, timer scaling only while the SND HLE answers, IRQ/IPC gating, the SND HLE's SHARED_WORK forwarding,
 * detach and handoff (restore) to the real ARM7, the silent sequencer (SSAR seqOffset, loops, variables, tickCounter,
 * note tails), alarms, the A7S2 / A7SN trailers. The ARM7 is not run: the test plays the real driver's part (it
 * reads the ARM9->ARM7 FIFO and counts finishCommandTag where the driver would). */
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
#include "core/cpu/cpu_select.h"

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"

static Core *make_core() {
    void *mem = ::operator new(sizeof(Core), std::nothrow);
    if (!mem) return nullptr;
    memset(mem, 0, sizeof(Core));
    return new (mem) Core("/rom.nds");
}

static uint32_t queued(Core *c, SchedTask task) {
    uint32_t n = 0;
    for (size_t i = 0; i < c->events.size(); i++) n += (c->events[i].task == task);
    return n;
}

static uint32_t when(Core *c, SchedTask task) {
    for (size_t i = 0; i < c->events.size(); i++)
        if (c->events[i].task == task) return c->events[i].cycles;
    return 0xFFFFFFFFu;
}

static void write_cmd(Core *c, uint32_t addr, uint32_t nxt, uint32_t cid,
                      uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    c->memory.write<uint32_t>(1, addr + 0, nxt);
    c->memory.write<uint32_t>(1, addr + 4, cid);
    c->memory.write<uint32_t>(1, addr + 8, a0);
    c->memory.write<uint32_t>(1, addr + 12, a1);
    c->memory.write<uint32_t>(1, addr + 16, a2);
    c->memory.write<uint32_t>(1, addr + 20, a3);
}


// The real ARM7's side of the FIFO: every word queued for it, in order (n at most 32)
static int drain7(Core *c, uint32_t *w, int n) {
    int k = 0;
    while (!(c->ipc.readIpcFifoCnt(1) & BIT(8))) {
        uint32_t v = c->ipc.readIpcFifoRecv(1);
        if (k < n) w[k] = v;
        k++;
    }
    return k;
}

static void drain9(Core *c) {
    while (!(c->ipc.readIpcFifoCnt(0) & BIT(8))) c->ipc.readIpcFifoRecv(0);
}

static void send_list(Core *c, uint32_t cmd) { c->ipc.writeIpcFifoSend(0, 0xFFFFFFFFu, (cmd << 6) | 7u); }

static void put(Core *c, uint32_t a, const uint8_t *b, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) c->memory.write<uint8_t>(1, a + i, b[i]);
}

// fix/touch: NitroSDK's touch-sampling chain across frame edges. The ARM7 OS's V-alarm handler is played by the test:
// at each alarm it takes a sample and sets DISPSTAT7's compare to the next alarm, IRQ on. The frame edge is line 192
// as in the core: Core::endFrame's fastFrame, then the frame's input (noods_core.cpp apply_input_to). The ARM7 waits
// halted in system mode with IRQs on (the msr at its entry that section 4 put there). The referee is the game's own
// ARM7, which samples at every alarm
struct ChainRun {
    int runs[48];         // the handler's runs per frame
    int firstDown[2];     // frame * 263 + line of the first sample with the pen down after each press (-1: none)
    int downSamples[2];   // samples taken with the pen down, per press
    uint32_t cmp;         // the compare at the end
};

static void set_compare(Core *c, uint32_t line) {
    c->gpu.writeDispStat(1, 0xFFFF, (uint16_t)(((line & 0xFF) << 8) | ((line & 0x100) >> 1) | BIT(5)));
}

static void arm7_wait(Core *c) {
    c->interpreter[1].directBoot();
    c->interpreter[1].stepOpcode();   // msr cpsr_c, #0x1f
    c->interpreter[1].halt(0);
}

// alarms: n lines; the chain is started at frame 0 line 30 with the compare at alarms[start]; the pen goes down at the
// edges of frames 12 and 30 (2 frames each); loadAt: the frame (its line 100) where a state load's fastDisable comes
static void run_chain(Core *c, const uint32_t *alarms, int n, int start, int loadAt, ChainRun *r) {
    memset(r, 0, sizeof *r);
    r->firstDown[0] = r->firstDown[1] = -1;
    uint32_t cmp = 0x1FF;
    int press = -1;
    for (int f = 0; f < 48; f++) {
        for (uint32_t line = 0; line < 263; line++) {
            if (f == 0 && line == 30) { cmp = alarms[start]; set_compare(c, cmp); }
            if (f == loadAt && line == 100) { c->hleArm7.fastDisable(); c->hleArm7.fastSync(); }
            if (line == 192) {
                c->hleArm7.fastFrame();
                bool down = (f >= 12 && f < 14) || (f >= 30 && f < 32);
                if (f == 12) press = 0;
                if (f == 30) press = 1;
                if (down) c->input.pressScreen(); else c->input.releaseScreen();
                c->hleArm7.fastKeys();
            }
            if (line != cmp) continue;
            c->interpreter[1].sendInterrupt(2);
            c->tasks[ARM7_INTERRUPT]();
            if (c->interpreter[1].halted) continue;   // held: the fast path cleared it
            r->runs[f]++;
            bool penDown = !(c->input.readExtKeyIn() & BIT(6));
            if (penDown && press >= 0) {
                if (r->firstDown[press] < 0) r->firstDown[press] = f * 263 + (int) line;
                r->downSamples[press]++;
            }
            c->interpreter[1].writeIrf(0, BIT(2), BIT(2));
            int k = 0;
            while (alarms[k] != cmp) k++;
            cmp = alarms[(k + 1) % n];
            set_compare(c, cmp);
            arm7_wait(c);
        }
    }
    r->cmp = cmp;
}

// The referee's first pen-down sample after the edge of frame f: the first alarm after line 192
static int first_after_edge(const uint32_t *alarms, int n, int f) {
    int best = 0x7FFFFFFF;
    for (int k = 0; k < n; k++) {
        int at = (alarms[k] > 192) ? f * 263 + (int) alarms[k] : (f + 1) * 263 + (int) alarms[k];
        if (at < best) best = at;
    }
    return best;
}

void suite_run(void) {
    CHECK(rom_flat_open(RW) == 0);
    Settings::directBoot = 1;
    Settings::romInRam = 1;
    Settings::emulateAudio = 1;
    Settings::arm7Hle = 0;

    int saved_slices = nds_cpu_slices;
    int saved_fast = nds_arm7_fast;
    nds_cpu_slices = 1;
    nds_arm7_fast = 1;

    Core *c = make_core();
    CHECK(c != nullptr && c->error == 0);

    // 1. The gate: NitroSDK's ARM7 tags (0x02FFFF8C), a muted SPU, no USER_0/USER_1 handler
    c->memory.write<uint32_t>(1, 0x02FFFF8C, 0);
    c->spu.setSilent(1);
    c->hleArm7.fastSync();
    CHECK(!c->hleArm7.isFastActive());
    c->memory.write<uint32_t>(1, 0x02FFFF8C, 0x0003FFF0u);
    c->spu.setSilent(0);
    c->hleArm7.fastSync();
    CHECK(!c->hleArm7.isFastActive());
    c->spu.setSilent(1);
    c->memory.write<uint32_t>(1, 0x02FFFF8C, 0x0003FFF2u); // USER_0 registered: a game with ARM7 code of its own
    c->hleArm7.fastSync();
    CHECK(!c->hleArm7.isFastActive());
    c->memory.write<uint32_t>(1, 0x02FFFF8C, 0x0003FFF0u);
    c->hleArm7.fastSync();
    CHECK(c->hleArm7.isFastActive());

    // 2. No timer scaling without the SND HLE answering, even with a channel playing (the real sequencer runs on
    //    the ARM7's timers: Sound Off mid-game, an audio-on state loaded muted)
    c->timers[1].writeTmCntL(0, 0xFFFF, 0xFC00); // 0x400 ticks
    c->timers[1].writeTmCntH(0, 0xFFFF, 0x00C1); // /64 prescaler (shift 6), IRQ on, enable
    CHECK_EQ_U32(when(c, TIMER7_OVERFLOW0) - c->globalCycles, 0x400u << 6);
    c->spu.writeSoundCnt(4, 0xFFFFFFFFu, 0x8000007Fu);
    c->hleArm7.fastSync();
    CHECK_EQ_U32(c->timers[1].getScale(), 0);
    CHECK_EQ_U32(when(c, TIMER7_OVERFLOW0) - c->globalCycles, 0x400u << 6);
    // Timers::setScale keeps a running timer's count and stretches what is left
    c->timers[1].setScale(6);
    CHECK_EQ_U32(queued(c, TIMER7_OVERFLOW0), 1);
    CHECK_EQ_U32(when(c, TIMER7_OVERFLOW0) - c->globalCycles, 0x400u << 12);
    CHECK_EQ_U32(c->timers[1].readTmCntL(0), 0xFC00);
    c->timers[1].setScale(0);
    CHECK_EQ_U32(queued(c, TIMER7_OVERFLOW0), 1);
    CHECK_EQ_U32(when(c, TIMER7_OVERFLOW0) - c->globalCycles, 0x400u << 6);
    CHECK_EQ_U32(c->timers[1].readTmCntL(0), 0xFC00);
    c->spu.writeSoundCnt(4, 0xFFFFFFFFu, 0);

    // 3. X/Y button sync at 0x02FFFFA8 while the ARM7's timers run slowed (the game's own alarm 64 times less often),
    //    written when the frame's input is applied (fix/touch: it was written at the frame's end, from the input of the
    //    frame that ended: a frame late). The frame edge first, then the input. At full speed the game's alarm keeps it
    c->input.releaseScreen();
    c->input.releaseKey(10); c->input.releaseKey(11);
    c->memory.write<uint16_t>(1, 0x02FFFFA8, 0x1234);
    c->hleArm7.fastFrame();
    CHECK_EQ_U32(c->timers[1].getScale(), 0);
    c->input.pressKey(10); // X pressed (active low)
    c->hleArm7.fastKeys();
    CHECK_EQ_U32(c->memory.read<uint16_t>(1, 0x02FFFFA8), 0x1234);   // full speed: the game's own alarm's word
    c->input.releaseKey(10);
    c->hleArm7.fastFrame();
    c->timers[1].setScale(6);                                         // (as with the HLE answering)
    c->hleArm7.fastKeys();
    CHECK_EQ_U32(c->memory.read<uint16_t>(1, 0x02FFFFA8), 0x2C00);
    c->input.pressKey(10);
    c->hleArm7.fastKeys();
    CHECK_EQ_U32(c->memory.read<uint16_t>(1, 0x02FFFFA8), 0x2800);   // from the frame's first line
    c->input.releaseKey(10);
    c->hleArm7.fastKeys();
    CHECK_EQ_U32(c->memory.read<uint16_t>(1, 0x02FFFFA8), 0x2C00);
    c->timers[1].setScale(0);

    // 4. VCount & VBlank IRQ gating while ARM7 halted with CPSR.I=0 and IME=1
    uint32_t entry7 = c->interpreter[1].entryAddr;
    c->memory.write<uint32_t>(1, entry7, 0xE321F01Fu); // msr cpsr_c, #0x1f
    c->interpreter[1].directBoot();
    c->interpreter[1].stepOpcode();
    c->interpreter[1].halt(0);
    c->interpreter[1].writeIme(1);
    c->interpreter[1].writeIe(0, 0xFFFFFFFFu, BIT(0) | BIT(2) | BIT(18));
    c->interpreter[1].writeIrf(0, 0xFFFFFFFFu, 0xFFFFFFFFu);
    // (fix/touch) Nothing is known of the chain (no compare set before a frame edge): the VCount IRQ runs
    c->interpreter[1].sendInterrupt(2);
    c->tasks[ARM7_INTERRUPT]();
    CHECK(c->interpreter[1].halted == 0);
    c->interpreter[1].writeIrf(0, BIT(2), BIT(2));
    c->interpreter[1].directBoot();
    c->interpreter[1].stepOpcode();
    c->interpreter[1].halt(0);
    // The compare set before the edge and not changed since: the first alarm after the edge, held with the pen up
    set_compare(c, 197);
    c->hleArm7.fastFrame();
    c->interpreter[1].sendInterrupt(2);
    CHECK(c->interpreter[1].readIrf(0) & BIT(2));
    c->tasks[ARM7_INTERRUPT]();
    CHECK(c->interpreter[1].halted != 0);
    CHECK(!(c->interpreter[1].readIrf(0) & BIT(2)));
    c->interpreter[1].sendInterrupt(0);
    c->tasks[ARM7_INTERRUPT]();
    CHECK(c->interpreter[1].halted != 0);
    CHECK(!(c->interpreter[1].readIrf(0) & BIT(0)));
    c->input.pressScreen();
    c->interpreter[1].sendInterrupt(2);
    c->tasks[ARM7_INTERRUPT]();
    CHECK(c->interpreter[1].halted == 0);
    c->input.releaseScreen();
    c->interpreter[1].halt(0);
    c->interpreter[1].writeIrf(0, 0xFFFFFFFFu, 0xFFFFFFFFu);
    for (int i = 0; i < 10; i++) c->hleArm7.fastFrame();

    // 4b. fix/touch: the touch-sampling chain across frame edges, against the game's own ARM7 (it samples at every
    //     alarm). Held while the pen is up only at the first alarm after the edge, so a press is sampled from there,
    //     at every alarm, as by the game's own code. Before the fix the chain stood where the pen-up gating first
    //     cleared it (NSMB's and Rhythm Heaven's at line 65): the first pen-down sample a frame late at 65, 6 of 8
    //     samples (Rhythm Heaven's title flick not taken). Alarms: NSMB and Rhythm Heaven; MKDS; one in the next frame
    {
        static const uint32_t A0[4] = { 0, 65, 131, 197 }, A1[4] = { 10, 75, 141, 207 }, A2[2] = { 0, 100 };
        static const uint32_t *alarms[3] = { A0, A1, A2 };
        static const int nal[3] = { 4, 4, 2 }, start[3] = { 1, 1, 1 };
        c->interpreter[1].writeIrf(0, 0xFFFFFFFFu, 0xFFFFFFFFu);
        arm7_wait(c);
        for (int a = 0; a < 3; a++) {
            ChainRun r;
            for (int load = 0; load < 2; load++) {
                run_chain(c, alarms[a], nal[a], start[a], load ? 26 : -1, &r);
                printf("arm7_fast chain %u..: first pen-down samples at %d:%d and %d:%d (referee %d:%d), %d + %d "
                       "pen-down samples (referee %d), runs in frames 2-11 %d, 24-29 %d, %s\n", alarms[a][0],
                       r.firstDown[0] / 263, r.firstDown[0] % 263, r.firstDown[1] / 263, r.firstDown[1] % 263,
                       first_after_edge(alarms[a], nal[a], 12) / 263, first_after_edge(alarms[a], nal[a], 12) % 263,
                       r.downSamples[0], r.downSamples[1], 2 * nal[a],
                       r.runs[2] + r.runs[3] + r.runs[4] + r.runs[5] + r.runs[6] + r.runs[7] + r.runs[8] + r.runs[9]
                           + r.runs[10] + r.runs[11],
                       r.runs[24] + r.runs[25] + r.runs[26] + r.runs[27] + r.runs[28] + r.runs[29],
                       load ? "a state load at frame 26" : "no load");
                CHECK_EQ_U32(r.firstDown[0], first_after_edge(alarms[a], nal[a], 12));
                CHECK_EQ_U32(r.firstDown[1], first_after_edge(alarms[a], nal[a], 30));
                CHECK_EQ_U32(r.downSamples[0], 2 * nal[a]);
                CHECK_EQ_U32(r.downSamples[1], 2 * nal[a]);
                // idle, the chain costs nothing: no run from frame 2 to the press, none from the end of the grace
                // (8 frames after the release at the edge of 14) to the next press, but the lap after a load
                for (int f = 2; f < 12; f++) CHECK_EQ_U32(r.runs[f], 0);
                for (int f = 24; f < 30; f++) if (!load || f < 26 || f > 27) CHECK_EQ_U32(r.runs[f], 0);
                for (int f = 42; f < 48; f++) CHECK_EQ_U32(r.runs[f], 0);
                // held at the first alarm after the edge, as the game's own chain stands at every edge
                CHECK_EQ_U32(r.cmp, (uint32_t) (first_after_edge(alarms[a], nal[a], 47) % 263));
            }
        }
        c->interpreter[1].writeIrf(0, 0xFFFFFFFFu, 0xFFFFFFFFu);
        c->gpu.writeDispStat(1, 0xFFFF, 0);
        c->input.releaseScreen();
        for (int i = 0; i < 10; i++) c->hleArm7.fastFrame();
    }

    // 5. IPC fast replies: touch (0xC0000006), PMIC (0xC0194008, 0x8018C008+0x40400248)
    c->ipc.writeIpcFifoCnt(0, 0xFFFF, 0x8008);
    c->ipc.writeIpcFifoCnt(1, 0xFFFF, 0x8008);
    c->ipc.writeIpcFifoSend(0, 0xFFFFFFFFu, 0xC0000006u);
    CHECK_EQ_U32(c->ipc.readIpcFifoRecv(0), 0xC0200006u);
    CHECK_EQ_U32(c->memory.read<uint16_t>(1, 0x02FFFFAA), 0x0000);
    CHECK_EQ_U32(c->memory.read<uint16_t>(1, 0x02FFFFAC), 0x0600);
    c->ipc.writeIpcFifoSend(0, 0xFFFFFFFFu, 0xC0194008u);
    CHECK_EQ_U32(c->ipc.readIpcFifoRecv(0), 0xC03C0008u);
    c->ipc.writeIpcFifoSend(0, 0xFFFFFFFFu, 0x8018C008u);
    c->ipc.writeIpcFifoSend(0, 0xFFFFFFFFu, 0x40400248u);
    CHECK_EQ_U32(c->ipc.readIpcFifoRecv(0), 0xC038C008u);
    c->ipc.writeIpcFifoSend(0, 0xFFFFFFFFu, 0x8018C008u);
    c->ipc.writeIpcFifoSend(0, 0xFFFFFFFFu, 0x40000008u);
    CHECK_EQ_U32(c->ipc.readIpcFifoRecv(1), 0x8018C008u);
    CHECK_EQ_U32(c->ipc.readIpcFifoRecv(1), 0x40000008u);

    // 6. NitroSDK SND: SHARED_WORK reaches the real ARM7; the HLE begins at the next list (detaching the driver)
    const uint32_t WORK = 0x02100000u;
    const uint32_t CMD  = 0x02100400u;
    const uint32_t LOOP_SEQ = 0x02100800u;
    const uint32_t ONE_SEQ  = 0x02100900u;
    const uint32_t SSAR = 0x02101000u;   // an SSAR's data block: seqBase; its sequences at seqOffset != 0
    const uint32_t VAR_SEQ = 0x02100A00u;
    uint32_t w[32];
    for (uint32_t i = 0; i < 0x280; i += 4) c->memory.write<uint32_t>(1, WORK + i, 0);
    for (uint32_t i = 0x20; i < 0x280; i += 4) if ((i - 0x20) % 0x24 != 0x20 || i >= 0x260) c->memory.write<uint32_t>(1, WORK + i, 0xFFFFFFFFu);
    const uint8_t loop_seq[] = { 0x80, 0x30, 0x94, 0x00, 0x00, 0x00 };          // WAIT 48, JUMP base+0
    const uint8_t one_seq[]  = { 0xE1, 120, 0, 0x80, 16, 0xFF };               // TEMPO 120, WAIT 16, FIN
    put(c, LOOP_SEQ, loop_seq, sizeof loop_seq);
    put(c, ONE_SEQ, one_seq, sizeof one_seq);
    // SSAR: sequence A at offset 0 (WAIT 16, FIN); sequence B at offset 0x40 (WAIT 16, JUMP base+0: into A)
    const uint8_t ssar_a[] = { 0x80, 16, 0xFF };
    const uint8_t ssar_b[] = { 0x80, 16, 0x94, 0x00, 0x00, 0x00 };
    put(c, SSAR, ssar_a, sizeof ssar_a);
    put(c, SSAR + 0x40, ssar_b, sizeof ssar_b);
    // variables: TEMPO 150, SET var 0 = 5, ADD var 0 += 2, SET global 16 = 9, WAIT 30, FIN
    const uint8_t var_seq[] = { 0xE1, 150, 0, 0xB0, 0, 5, 0, 0xB1, 0, 2, 0, 0xB0, 16, 9, 0, 0x80, 30, 0xFF };
    put(c, VAR_SEQ, var_seq, sizeof var_seq);

    drain7(c, w, 32);
    write_cmd(c, CMD, 0, 29, WORK, 0, 0, 0);
    send_list(c, CMD);
    bool newFlow = !c->arm7Fast.snd.active;
    CHECK(newFlow); // SHARED_WORK is not swallowed
    CHECK_EQ_U32(drain7(c, w, 32), 1);
    CHECK_EQ_U32(w[0], (CMD << 6) | 7u);
    // the real driver runs it: finishCommandTag 0 -> 1
    if (newFlow) c->memory.write<uint32_t>(1, WORK + 0, 1);

    // The next list (a harmless STOP_TIMER) begins the HLE: the detach, SHARED_WORK(NULL) in the work's padding,
    // then the wake word
    write_cmd(c, CMD, 0, 13, 0, 0, 0, 0);
    c->memory.write<uint16_t>(1, 0x02FFFFA8, 0x1234);   // (fix/touch: the X/Y word when the timers slow, below)
    c->input.pressKey(11);                              // Y held
    send_list(c, CMD);
    CHECK_EQ_U32(c->arm7Fast.snd.active, 1);
    CHECK_EQ_U32(c->memory.read<uint32_t>(1, WORK + 0), 2);
    CHECK_EQ_U32(drain7(c, w, 32), 2);
    CHECK_EQ_U32(w[0], ((WORK + 0x0C) << 6) | 7u);
    CHECK_EQ_U32(w[1], 7u);
    CHECK_EQ_U32(c->memory.read<uint32_t>(1, WORK + 0x0C), 0);
    CHECK_EQ_U32(c->memory.read<uint32_t>(1, WORK + 0x10), 29);
    CHECK_EQ_U32(c->memory.read<uint32_t>(1, WORK + 0x14), 0);
    CHECK_EQ_U32(c->arm7Fast.snd.detached, 1);
    // ARM7 timers slow now (the HLE answers)
    CHECK_EQ_U32(c->timers[1].getScale(), 6);
    // (fix/touch) and the X/Y word is the fast path's from that moment: Y held
    CHECK_EQ_U32(c->memory.read<uint16_t>(1, 0x02FFFFA8), 0x2400);
    c->input.releaseKey(11);

    // WM (10) and FS/CARD (11) unthrottle the ARM7 for 8 frames (MIC, 9: for good since integ/r3, below)
    static const uint32_t tags[2] = { 10, 11 };
    for (int t = 0; t < 2; t++) {
        c->ipc.writeIpcFifoSend(0, 0xFFFFFFFFu, 0x40u | tags[t]);
        CHECK_EQ_U32(c->timers[1].getScale(), 0);
        drain7(c, w, 32);
        for (int i = 0; i < 9; i++) c->hleArm7.fastFrame();
        CHECK_EQ_U32(c->timers[1].getScale(), 6);
    }
    drain9(c);

    // Start looping BGM on player 0, the one-shot on player 2, the SSAR sequence B on player 3, the variables on
    // player 4, SND_Alarm 0 with a period shorter than a frame, channels 1+3, captures
    write_cmd(c, CMD + 0x00, CMD + 0x18, 0, 0, LOOP_SEQ, 0, 0);
    write_cmd(c, CMD + 0x18, CMD + 0x30, 0, 2, ONE_SEQ, 0, 0);
    write_cmd(c, CMD + 0x30, CMD + 0x48, 0, 3, SSAR, 0x40, 0);
    write_cmd(c, CMD + 0x48, CMD + 0x60, 0, 4, VAR_SEQ, 0, 0);
    write_cmd(c, CMD + 0x60, CMD + 0x78, 18, 0, 0x2000, 1000, 1);
    write_cmd(c, CMD + 0x78, 0,          12, 0x0A, 0x03, 0x01, 0);
    send_list(c, CMD);
    CHECK_EQ_U32(c->memory.read<uint32_t>(1, WORK + 0), 3);
    CHECK_EQ_U32(c->memory.read<uint32_t>(1, WORK + 4), BIT(0) | BIT(2) | BIT(3) | BIT(4));
    CHECK_EQ_U32(c->memory.read<uint16_t>(1, WORK + 8), 0x000A);
    CHECK_EQ_U32(drain7(c, w, 32), 0);

    // 7. The sequencer, 40 frames: player 2 (16 ticks) and player 3 (SSAR B: 16 + 16 ticks, jump into A relative to
    //    seqBase) end; player 0 loops; player 4's variables; tickCounter at the tempo; alarm callbacks bounded
    int alarmHits = 0;
    uint32_t p3end = 0;
    for (int i = 0; i < 40; i++) {
        c->hleArm7.fastFrame();
        while (!(c->ipc.readIpcFifoCnt(0) & BIT(8)))
            if (c->ipc.readIpcFifoRecv(0) == 0x00004007u) alarmHits++;
        if (!p3end && !(c->memory.read<uint32_t>(1, WORK + 4) & BIT(3))) p3end = (uint32_t)i + 1;
    }
    CHECK_EQ_U32(c->memory.read<uint32_t>(1, WORK + 4), BIT(0));
    CHECK(p3end >= 18 && p3end <= 22); // 32 ticks at 120 BPM: 20 frames
    CHECK_EQ_U32(c->memory.read<uint16_t>(1, WORK + 0x20 + 4 * 0x24 + 0), 7);  // player 4 var 0: 5 + 2
    CHECK_EQ_U32(c->memory.read<uint16_t>(1, WORK + 0x260), 9);                // global var 16
    uint32_t tick0 = c->memory.read<uint32_t>(1, WORK + 0x20 + 0 * 0x24 + 0x20);
    CHECK(tick0 >= 62 && tick0 <= 66);   // 120 BPM: 1.6 ticks a frame
    CHECK(alarmHits >= 40 * 4 - 8 && alarmHits <= 40 * 4); // (at most 4 a frame)
    CHECK(c->arm7Fast.snd.alarmAcc[0] > 0 && c->arm7Fast.snd.alarmAcc[0] <= 1000);
    // a looping player only ends on STOP_SEQ (the loop: a clean backward jump)
    for (int i = 0; i < 200; i++) { c->hleArm7.fastFrame(); drain9(c); }
    CHECK_EQ_U32(c->memory.read<uint32_t>(1, WORK + 4), BIT(0));

    // (integ/r3, review note 9) MIC (9) unthrottles the ARM7 from then on, not for 8 frames: auto-sampling runs on
    // its timers (HleArm7::micOn; fastDisable clears it)
    CHECK_EQ_U32(c->timers[1].getScale(), 6);
    c->ipc.writeIpcFifoSend(0, 0xFFFFFFFFu, 0x40u | 9u);
    CHECK_EQ_U32(c->timers[1].getScale(), 0);
    drain7(c, w, 32);
    for (int i = 0; i < 20; i++) { c->hleArm7.fastFrame(); drain9(c); }
    CHECK_EQ_U32(c->timers[1].getScale(), 0);

    // 8. Handoff when the sound comes on: the HLE keeps answering while the detached driver gets START_SEQ for
    //    player 0, then SHARED_WORK(work) with finishCommandTag one lower; then every list goes to the real ARM7
    uint32_t tagBefore = c->memory.read<uint32_t>(1, WORK + 0);
    c->spu.setSilent(0);
    c->hleArm7.fastSync();
    CHECK_EQ_U32(c->timers[1].getScale(), 0);
    CHECK_EQ_U32(c->arm7Fast.irqHooked, 0);
    CHECK_EQ_U32(c->arm7Fast.snd.restoring, 1);
    int got = 0, startSeen = 0, workSeen = 0;
    for (int i = 0; i < 20 && c->arm7Fast.snd.active; i++) {
        c->hleArm7.fastFrame();
        drain9(c);
        int k = drain7(c, w, 32);
        if (k >= 1) {
            got++;
            uint32_t node = (w[0] & ~0x3Fu) >> 6;
            uint32_t id = c->memory.read<uint32_t>(1, node + 4);
            if (id == 0 && c->memory.read<uint32_t>(1, node + 8) == 0 &&
                c->memory.read<uint32_t>(1, node + 12) == LOOP_SEQ) startSeen = 1;
            if (id == 29 && c->memory.read<uint32_t>(1, node + 8) == WORK) {
                workSeen = 1;
                CHECK_EQ_U32(c->memory.read<uint32_t>(1, WORK + 0), tagBefore - 1);
                c->memory.write<uint32_t>(1, WORK + 0, tagBefore); // the real driver runs it
            }
        }
    }
    CHECK(startSeen);
    CHECK(workSeen);
    CHECK_EQ_U32(c->arm7Fast.snd.active, 0);
    CHECK(!c->hleArm7.isFastActive());
    // the next list reaches the real ARM7, untouched
    write_cmd(c, CMD, 0, 1, 0, 0, 0, 0);
    send_list(c, CMD);
    CHECK_EQ_U32(drain7(c, w, 32), 1);
    CHECK_EQ_U32(w[0], (CMD << 6) | 7u);
    CHECK_EQ_U32(c->memory.read<uint32_t>(1, WORK + 0), tagBefore);
    // muted again (Sound Off): the HLE does not begin again (no SHARED_WORK), the timers stay at full speed
    c->spu.setSilent(1);
    c->hleArm7.fastSync();
    send_list(c, CMD);
    drain7(c, w, 32);
    for (int i = 0; i < 4; i++) c->hleArm7.fastFrame();
    CHECK_EQ_U32(c->arm7Fast.snd.active, 0);
    CHECK_EQ_U32(c->timers[1].getScale(), 0);

    // 9. A7S2 trailer: a state saved with the HLE engaged and detached loads with it; loaded with sound it hands off
    c->hleArm7.fastDisable();
    c->spu.setSilent(1);
    c->hleArm7.fastSync();
    write_cmd(c, CMD, 0, 29, WORK, 0, 0, 0);
    c->memory.write<uint32_t>(1, WORK + 0, 0);
    send_list(c, CMD);
    drain7(c, w, 32);
    c->memory.write<uint32_t>(1, WORK + 0, 1);
    write_cmd(c, CMD, 0, 0, 0, LOOP_SEQ, 0, 0);
    send_list(c, CMD);
    drain7(c, w, 32);
    CHECK_EQ_U32(c->arm7Fast.snd.active, 1);
    FILE *tf = fopen("build/tests/arm7_fast_trailer.bin", "w+b");
    CHECK(tf != nullptr);
    if (tf) {
        fwrite("state", 1, 5, tf);
        c->hleArm7.fastSaveTrailer(tf);
        uint32_t frms[2] = { 0x534D5246u, 123 };
        fwrite(frms, 4, 2, tf);
        Arm7SndState orig = c->arm7Fast.snd;
        c->hleArm7.fastDisable();
        c->hleArm7.fastLoadTrailer(tf);
        CHECK_EQ_U32(c->arm7Fast.snd.active, 1);
        CHECK_EQ_U32(c->arm7Fast.snd.detached, 1);
        CHECK_EQ_U32(c->arm7Fast.snd.work, orig.work);
        CHECK_EQ_U32(c->arm7Fast.snd.playerStatus, BIT(0));
        CHECK_EQ_U32(c->arm7Fast.snd.track[0].pos, orig.track[0].pos);
        fclose(tf);
        c->spu.setSilent(0);
        c->hleArm7.fastSync();
        CHECK_EQ_U32(c->arm7Fast.snd.restoring, 1);
        workSeen = 0;
        for (int i = 0; i < 20 && c->arm7Fast.snd.active; i++) {
            c->hleArm7.fastFrame();
            int k = drain7(c, w, 32);
            if (k >= 1 && c->memory.read<uint32_t>(1, ((w[0] & ~0x3Fu) >> 6) + 4) == 29) workSeen = 1;
        }
        CHECK(workSeen);
        CHECK_EQ_U32(c->arm7Fast.snd.active, 0);
    }

    // 10. 23476e5's A7SN trailer (its real ARM7 never got SHARED_WORK): loaded as a detached HLE
    tf = fopen("build/tests/arm7_fast_trailer.bin", "w+b");
    CHECK(tf != nullptr);
    if (tf) {
        uint8_t legacy[292] = {};
        uint32_t magic = 0x4E533741u, work = WORK;
        memcpy(legacy, &magic, 4);
        memcpy(legacy + 4, &work, 4);
        legacy[289] = 1; // active
        fwrite(legacy, 1, sizeof legacy, tf);
        uint32_t frms[2] = { 0x534D5246u, 123 };
        fwrite(frms, 4, 2, tf);
        c->hleArm7.fastLoadTrailer(tf);
        CHECK_EQ_U32(c->arm7Fast.snd.active, 1);
        CHECK_EQ_U32(c->arm7Fast.snd.detached, 1);
        CHECK_EQ_U32(c->arm7Fast.snd.work, WORK);
        fclose(tf);
        c->hleArm7.fastDisable();
    }

    // 11. A command the HLE cannot answer (READ_DRIVER_INFO, 33): answered (its tag comes), then the handoff
    c->spu.setSilent(1);
    c->hleArm7.fastSync();
    write_cmd(c, CMD, 0, 29, WORK, 0, 0, 0);
    c->memory.write<uint32_t>(1, WORK + 0, 0);
    send_list(c, CMD);
    drain7(c, w, 32);
    c->memory.write<uint32_t>(1, WORK + 0, 1);
    write_cmd(c, CMD, 0, 13, 0, 0, 0, 0);
    send_list(c, CMD);
    drain7(c, w, 32);
    CHECK_EQ_U32(c->arm7Fast.snd.active, 1);
    write_cmd(c, CMD, 0, 33, 0x02102000u, 0, 0, 0);
    send_list(c, CMD);
    CHECK_EQ_U32(c->memory.read<uint32_t>(1, WORK + 0), 3);
    CHECK_EQ_U32(c->arm7Fast.snd.restoring, 1);

    c->~Core();
    ::operator delete((void *)c);
    nds_cpu_slices = saved_slices;
    nds_arm7_fast = saved_fast;
    rom_flat_close();
}
