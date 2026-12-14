/* snd_drv: unit tests for SndDrv (src/noods/core/hle/snd_drv.cpp), the audible ARM7 sound-driver HLE's own driver.
 * A fake SndPort holds the game's memory (one flat block), the sound registers and a log of every register write.
 * What the real drivers do with the same lists is the shadow gate's business (tests/suites/snd_shadow_games: write
 * for write on the three games); here: the tables and formulas against their definitions, each command's effect,
 * the sequencer's events on small hand-made sequences and banks, and what must hand the sound back. */
extern "C" {
#include "check.h"
#include "fe_api.h"
#include "rom_flat.h"
int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }
}
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>
#include "noods/core/hle/snd_drv.h"
#include "core/core.h"
#include "core/cpu/cpu_select.h"
#include "core/hle/snd_hle.h"

extern const uint16_t nds_bios_pitch_table[0x301];
extern const uint8_t nds_bios_volume_table[0x2D5];

namespace {

const uint32_t MEM = 0x02100000u, MEMSZ = 0x10000u, WORK = MEM + 0x8000u, LIST = MEM + 0x9000u;
const uint32_t BANK = MEM + 0x1000u, ARC = MEM + 0x2000u, SEQ = MEM + 0x3000u;

struct W { uint32_t a; int size; uint32_t v; };

struct Fake final : SndPort {
    uint8_t mem[MEMSZ];
    uint8_t io[0x120];
    std::vector<W> log;
    int alarmStarts = 0, alarmStops = 0, restarts = 0;
    uint32_t alarmTick = 0, alarmPeriod = 0;
    uint8_t alarmId = 0;
    uint32_t nlist = 0;
    Fake() { memset(mem, 0, sizeof(mem)); memset(io, 0, sizeof(io)); }
    uint8_t *at(uint32_t a) { static uint8_t zero[4]; return a >= MEM && a + 4 <= MEM + MEMSZ ? mem + (a - MEM) : (memset(zero, 0, 4), zero); }
    uint8_t rd8(uint32_t a) override { return *at(a); }
    uint16_t rd16(uint32_t a) override { uint16_t v; memcpy(&v, at(a), 2); return v; }
    uint32_t rd32(uint32_t a) override { uint32_t v; memcpy(&v, at(a), 4); return v; }
    void wr16(uint32_t a, uint16_t v) override { memcpy(at(a), &v, 2); }
    void wr32(uint32_t a, uint32_t v) override { memcpy(at(a), &v, 4); }
    void w8(uint32_t a, uint8_t v) { *at(a) = v; }
    uint32_t ioRead(uint32_t a, int size) override {
        uint32_t v = 0, o = a - 0x04000400u;
        if (o + (uint32_t)size <= sizeof(io)) memcpy(&v, io + o, (size_t)size);
        return v;
    }
    void ioWrite(uint32_t a, int size, uint32_t v) override {
        uint32_t o = a - 0x04000400u;
        if (o + (uint32_t)size <= sizeof(io)) memcpy(io + o, &v, (size_t)size);
        W w = { a, size, v };
        log.push_back(w);
    }
    void alarmStart(int, uint32_t tick, uint32_t period, uint8_t id) override { alarmStarts++; alarmTick = tick; alarmPeriod = period; alarmId = id; }
    void alarmStop(int) override { alarmStops++; }
    void intervalRestart() override { restarts++; }
    uint32_t cnt(int c) { return ioRead(0x04000400u + (uint32_t)c * 16u, 4); }
    uint32_t reg(int c, uint32_t off, int size) { return ioRead(0x04000400u + (uint32_t)c * 16u + off, size); }
    // the SPU's part: a channel whose start bit the test clears has played out
    void finish(int c) { io[c * 16 + 3] &= 0x7F; }
    // one command as its own list
    uint32_t cmd(uint32_t id, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0) {
        uint32_t l = LIST + (nlist++ & 63u) * 0x18u;
        wr32(l, 0); wr32(l + 4, id); wr32(l + 8, a0); wr32(l + 12, a1); wr32(l + 16, a2); wr32(l + 20, a3);
        return l;
    }
};

struct Rig {
    Fake f;
    SndDrv d;
    Rig(int32_t dbsq0 = -32768) {
        d.port = &f;
        d.reset(dbsq0);
        run(29, WORK); // SHARED_WORK
    }
    void run(uint32_t id, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0) {
        uint32_t l = f.cmd(id, a0, a1, a2, a3);
        d.iterate(false, &l, 1);
    }
    void tick(int n = 1) { for (int i = 0; i < n; i++) d.iterate(true, nullptr, 0); }
    uint32_t tag() { return f.rd32(WORK); }
    uint32_t players() { return f.rd32(WORK + 4); }
    uint16_t channels() { return f.rd16(WORK + 8); }
    uint16_t captures() { return f.rd16(WORK + 10); }
    // a bank with one instrument per entry of `types` (PCM: wave 0 of arc 0; PSG: duty 2; noise), all with
    // attack 127, decay 127, sustain 127, release `rel`, pan 64, root key 60; and the wave archive
    void bank(const uint8_t *types, uint32_t n, uint8_t rel = 127, uint8_t attack = 127, uint8_t decay = 127, uint8_t sustain = 127) {
        f.wr32(BANK + 0x18, ARC); // the first wave archive's link
        f.wr32(BANK + 0x38, n);
        for (uint32_t i = 0; i < n; i++) {
            uint32_t inst = BANK + 0x100u + i * 16u;
            f.wr32(BANK + 0x3Cu + i * 4u, types[i] | ((inst - BANK) << 8));
            f.wr16(inst, types[i] == 2 ? 2 : 0); f.wr16(inst + 2, 0);
            f.w8(inst + 4, 60); f.w8(inst + 5, attack); f.w8(inst + 6, decay); f.w8(inst + 7, sustain); f.w8(inst + 8, rel); f.w8(inst + 9, 64);
        }
        f.wr32(ARC + 0x38, 1);
        f.wr32(ARC + 0x3C, 0x100);
        uint32_t w = ARC + 0x100;
        f.w8(w, 2); f.w8(w + 1, 1);          // ADPCM, looped
        f.wr16(w + 2, 16000); f.wr16(w + 4, 1047); // rate, timer
        f.wr16(w + 6, 5); f.wr32(w + 8, 300);      // loop start, loop length (words)
    }
    // a sequence: `bytes` at SEQ, prepared on player `p` and started
    void seq(const uint8_t *bytes, size_t n, uint32_t p = 0) {
        for (size_t i = 0; i < n; i++) f.w8(SEQ + (uint32_t)i, bytes[i]);
        run(2, p, SEQ, 0, BANK); // PREPARE_SEQ
        run(3, p);               // START_PREPARED_SEQ
    }
};

int find_on(Fake &f) { for (int c = 0; c < 16; c++) if (f.cnt(c) & 0x80000000u) return c; return -1; }

/* ------------------------------------------------------------------------------- tables and formulas ---- */
void test_tables() {
    // SNDi_DecibelSquareTable: 400 * log10(i / 127) rounded to nearest, [1] = -722, [127] = 0 (spot values of the formula)
    CHECK_EQ_U32(SndDrv::dbSquare[127], 0);
    CHECK_EQ_U32((uint32_t)SndDrv::dbSquare[1], (uint32_t)-722);
    CHECK_EQ_U32((uint32_t)SndDrv::dbSquare[64], (uint32_t)-119);  // 400*log10(64/127) = -119.06
    CHECK_EQ_U32((uint32_t)SndDrv::dbSquare[100], (uint32_t)-42);  // -41.5... (the table's value: -42)
    CHECK_EQ_U32((uint32_t)SndDrv::dbSquare[2], (uint32_t)-721);   // -721.1
    for (int i = 2; i < 128; i++) CHECK(SndDrv::dbSquare[i] >= SndDrv::dbSquare[i - 1]);
    // the quarter sine: 127 * sin(i * pi / 64) rounded
    CHECK_EQ_U32(SndDrv::sinTable[0], 0);
    CHECK_EQ_U32(SndDrv::sinTable[16], 90);
    CHECK_EQ_U32(SndDrv::sinTable[32], 127);
    for (int i = 1; i < 33; i++) CHECK(SndDrv::sinTable[i] >= SndDrv::sinTable[i - 1]);
    // SND_SinIdx: the four quarters
    CHECK_EQ_U32((uint32_t)SndDrv::sinIdx(0), 0);
    CHECK_EQ_U32((uint32_t)SndDrv::sinIdx(32), 127);
    CHECK_EQ_U32((uint32_t)SndDrv::sinIdx(48), 90);
    CHECK_EQ_U32((uint32_t)SndDrv::sinIdx(64), 0);
    CHECK_EQ_U32((uint32_t)SndDrv::sinIdx(96), (uint32_t)-127);
    CHECK_EQ_U32((uint32_t)SndDrv::sinIdx(112), (uint32_t)-90);
    for (int i = 0; i < 64; i++) CHECK_EQ_U32((uint32_t)SndDrv::sinIdx(i + 64), (uint32_t)-SndDrv::sinIdx(i));
    CHECK_EQ_U32((uint32_t)SndDrv::sinIdx(128 + 32), 127); // (a counter past the table: its low 7 bits)
    // the channel order of SND_AllocExChannel: every channel once, the PCM-only ones first
    uint32_t seen = 0;
    for (int i = 0; i < 16; i++) seen |= 1u << SndDrv::allocOrder[i];
    CHECK_EQ_U32(seen, 0xFFFF);
    CHECK_EQ_U32(SndDrv::allocOrder[0], 4);
    CHECK_EQ_U32(SndDrv::allocOrder[15], 13);
    // the attack table and SND_CalcAttack (below 109: 255 - a)
    CHECK_EQ_U32(SndDrv::calcAttack(0), 255);
    CHECK_EQ_U32(SndDrv::calcAttack(108), 147);
    CHECK_EQ_U32(SndDrv::calcAttack(127), 0);
    CHECK_EQ_U32(SndDrv::calcAttack(109), SndDrv::attackTable[18]);
    CHECK_EQ_U32(SndDrv::calcAttack(126), SndDrv::attackTable[1]);
    for (int a = 1; a < 128; a++) CHECK(SndDrv::calcAttack(a) <= SndDrv::calcAttack(a - 1));
    // SND_CalcDecayCoeff: 127 -> 0xFFFF, 126 -> 0x3C00, below 50 -> 2v+1, else 0x1E00 / (126 - v)
    CHECK_EQ_U32(SndDrv::calcDecayCoeff(127), 0xFFFF);
    CHECK_EQ_U32(SndDrv::calcDecayCoeff(126), 0x3C00);
    CHECK_EQ_U32(SndDrv::calcDecayCoeff(0), 1);
    CHECK_EQ_U32(SndDrv::calcDecayCoeff(49), 99);
    CHECK_EQ_U32(SndDrv::calcDecayCoeff(50), 0x1E00 / 76);
    CHECK_EQ_U32(SndDrv::calcDecayCoeff(125), 0x1E00);
    // SND_CalcChannelVolume: the BIOS volume table at dB + 723, the divider in bits 8-9 below -60 / -120 / -240
    CHECK_EQ_U32(SndDrv::calcChannelVolume(0), 127);
    CHECK_EQ_U32(SndDrv::calcChannelVolume(100), 127);
    CHECK_EQ_U32(SndDrv::calcChannelVolume(-59), nds_bios_volume_table[723 - 59]);
    CHECK_EQ_U32(SndDrv::calcChannelVolume(-60), nds_bios_volume_table[723 - 60]);
    CHECK_EQ_U32(SndDrv::calcChannelVolume(-61), nds_bios_volume_table[723 - 61] | 0x100u);
    CHECK_EQ_U32(SndDrv::calcChannelVolume(-121), nds_bios_volume_table[723 - 121] | 0x200u);
    CHECK_EQ_U32(SndDrv::calcChannelVolume(-241), nds_bios_volume_table[723 - 241] | 0x300u);
    CHECK_EQ_U32(SndDrv::calcChannelVolume(-723), nds_bios_volume_table[0] | 0x300u);
    CHECK_EQ_U32(SndDrv::calcChannelVolume(-30000), nds_bios_volume_table[0] | 0x300u);
    // SND_CalcTimer: an octave (768) halves or doubles, 0 keeps; in between the BIOS pitch table; clamped to 16 bits
    CHECK_EQ_U32(SndDrv::calcTimer(1000, 0), 1000);
    CHECK_EQ_U32(SndDrv::calcTimer(1000, 768), 500);
    CHECK_EQ_U32(SndDrv::calcTimer(1000, -768), 2000);
    CHECK_EQ_U32(SndDrv::calcTimer(1000, 2 * 768), 250);
    CHECK(SndDrv::calcTimer(1000, 64) > 940 && SndDrv::calcTimer(1000, 64) < 948); // a semitone up: 1000 / 1.05946 = 943.9
    CHECK_EQ_U32(SndDrv::calcTimer(0x8000, -10 * 768), 0xFFFF);
    CHECK_EQ_U32(SndDrv::calcTimer(4, 10 * 768), 0x10);
    // the sweep: pitch * (length - counter) / length
    CHECK_EQ_U32((uint32_t)SndDrv::sweepValue(-640, 10, 0), (uint32_t)-640);
    CHECK_EQ_U32((uint32_t)SndDrv::sweepValue(-640, 10, 5), (uint32_t)-320);
    CHECK_EQ_U32((uint32_t)SndDrv::sweepValue(-640, 10, 10), 0);
    CHECK_EQ_U32((uint32_t)SndDrv::sweepValue(7, 3, 1), 4); // 14 / 3, toward zero
    CHECK_EQ_U32((uint32_t)SndDrv::sweepValue(-7, 3, 1), (uint32_t)-4);
    // the BIOS tables the driver reads through the SWIs
    CHECK_EQ_U32(nds_bios_pitch_table[0], 0);
    CHECK_EQ_U32(nds_bios_volume_table[723], 127);
}

/* ---------------------------------------------------------------------------------------- commands ---- */
void test_commands() {
    Rig r;
    CHECK_EQ_U32(r.d.st.work, WORK);
    CHECK_EQ_U32(r.tag(), 1); // finishCommandTag: one list so far
    // SETUP_CHANNEL_PCM: ch 5, timer 0x200; data; volume 100, shift 1, length 0x1234; loop 1, format 2, pan 30, loop start 7
    r.f.log.clear();
    r.run(14, 5u | (0x200u << 16), MEM + 0x4000u, (100u << 24) | (1u << 22) | 0x1234u, (1u << 26) | (2u << 24) | (30u << 16) | 7u);
    CHECK_EQ_U32(r.f.cnt(5), (2u << 29) | (1u << 27) | (30u << 16) | (1u << 8) | 100u);
    CHECK_EQ_U32(r.f.reg(5, 4, 4), MEM + 0x4000u);
    CHECK_EQ_U32(r.f.reg(5, 8, 2), 0x10000u - 0x200u);
    CHECK_EQ_U32(r.f.reg(5, 10, 2), 7);
    CHECK_EQ_U32(r.f.reg(5, 12, 4), 0x1234);
    CHECK_EQ_U32(r.f.log.size(), 5);
    CHECK_EQ_U32(r.f.log[0].a, 0x04000450u); // the driver's order: CNT, TMR, PNT, LEN, SAD
    CHECK_EQ_U32(r.f.log[1].a, 0x04000458u);
    CHECK_EQ_U32(r.f.log[2].a, 0x0400045Au);
    CHECK_EQ_U32(r.f.log[3].a, 0x0400045Cu);
    CHECK_EQ_U32(r.f.log[4].a, 0x04000454u);
    CHECK_EQ_U32(r.tag(), 2);
    // START_TIMER: channels 5, no capture, no alarm
    r.run(12, 1u << 5, 0, 0, 0);
    CHECK(r.f.cnt(5) & 0x80000000u);
    r.tick();
    CHECK_EQ_U32(r.channels(), 1u << 5); // SND_UpdateSharedWork: the channel plays
    // CHANNEL_VOLUME (ch mask, volume, shift), CHANNEL_TIMER (mask, timer), CHANNEL_PAN (mask, pan)
    r.run(20, 1u << 5, 64, 2);
    CHECK_EQ_U32(r.f.cnt(5) & 0x37Fu, (2u << 8) | 64u);
    r.run(19, 1u << 5, 0x400);
    CHECK_EQ_U32(r.f.reg(5, 8, 2), 0x10000u - 0x400u);
    r.run(21, 1u << 5, 99);
    CHECK_EQ_U32((r.f.cnt(5) >> 16) & 0x7Fu, 99);
    // STOP_TIMER (channels, capture, alarm, hold)
    r.run(13, 1u << 5, 0, 0, 0);
    CHECK(!(r.f.cnt(5) & 0x80000000u));
    r.tick();
    CHECK_EQ_U32(r.channels(), 0);
    // SETUP_CHANNEL_PSG: ch 8; volume 90 | shift 0 << 8; timer << 8 | pan 64; duty 3 (the packing read from the
    // three games' SND_CommandProc: no bench window sends this command, nor NOISE)
    r.run(15, 8u, 90u | (0u << 8), (0x300u << 8) | 64u, 3u);
    CHECK_EQ_U32(r.f.cnt(8) >> 29, 3);
    CHECK_EQ_U32((r.f.cnt(8) >> 24) & 7u, 3);
    CHECK_EQ_U32(r.f.cnt(8) & 0x7Fu, 90);
    CHECK_EQ_U32((r.f.cnt(8) >> 16) & 0x7Fu, 64);
    CHECK_EQ_U32(r.f.reg(8, 8, 2), 0x10000u - 0x300u);
    // SETUP_CHANNEL_NOISE: ch 14
    r.run(16, 14u, 80u | (0u << 8), (0x500u << 8) | 20u);
    CHECK_EQ_U32(r.f.cnt(14) >> 29, 3);
    CHECK_EQ_U32(r.f.cnt(14) & 0x7Fu, 80);
    CHECK_EQ_U32((r.f.cnt(14) >> 16) & 0x7Fu, 20);
    CHECK_EQ_U32(r.f.reg(14, 8, 2), 0x10000u - 0x500u);
    // MASTER_VOLUME: SOUNDCNT's low byte; OUTPUT_SELECTOR: its bits 8-13
    r.run(23, 100);
    CHECK_EQ_U32(r.f.ioRead(0x04000500u, 1), 100);
    r.f.io[0x101] = 0x80; // (the master enable: SND_Enable's)
    r.run(25, 1, 2, 1, 0); // left from ch1, right from ch3 (2), ch1 not to the mixer, ch3 to it
    uint32_t sc = r.f.ioRead(0x04000500u, 2);
    CHECK_EQ_U32((sc >> 8) & 3u, 1);
    CHECK_EQ_U32((sc >> 10) & 3u, 2);
    CHECK_EQ_U32((sc >> 12) & 1u, 1);
    CHECK_EQ_U32((sc >> 13) & 1u, 0);
    CHECK(sc & 0x8000u); // the master enable stays
    // SETUP_CAPTURE: buffer, length, unit 1 << 31 | format << 30 | loop << 29 | in << 28 | out << 27
    r.run(17, MEM + 0x5000u, 0x80, (1u << 31) | (0u << 30) | (1u << 29) | (0u << 28) | (1u << 27));
    CHECK_EQ_U32(r.f.ioRead(0x04000518u, 4), MEM + 0x5000u);
    CHECK_EQ_U32(r.f.ioRead(0x0400051Cu, 2), 0x80);
    r.run(12, 0, 2, 0, 0); // START_TIMER: capture 1
    CHECK(r.f.ioRead(0x04000509u, 1) & 0x80u);
    r.tick();
    CHECK_EQ_U32(r.captures(), 2);
    r.run(13, 0, 2, 0, 0);
    CHECK(!(r.f.ioRead(0x04000509u, 1) & 0x80u));
    // SETUP_ALARM (alarm 3: tick, period, id) and START_TIMER / STOP_TIMER with its bit
    r.run(18, 3, 1000, 500, 0x21);
    CHECK_EQ_U32(r.f.alarmStarts, 0);
    r.run(12, 0, 0, 1u << 3, 0);
    CHECK_EQ_U32(r.f.alarmStarts, 1);
    CHECK_EQ_U32(r.f.alarmTick, 1000);
    CHECK_EQ_U32(r.f.alarmPeriod, 500);
    CHECK_EQ_U32(r.f.alarmId, 0x21);
    r.run(13, 0, 0, 1u << 3, 0);
    CHECK_EQ_U32(r.f.alarmStops, 1);
    // MASTER_PAN, SURROUND_DECAY: the driver's own state
    r.run(24, 40);
    CHECK_EQ_U32((uint32_t)r.d.st.masterPan, 40);
    r.run(22, 0x4000);
    CHECK_EQ_U32((uint32_t)r.d.st.surroundDecay, 0x4000);
    // LOCK_CHANNEL (mask, weak flag), UNLOCK_CHANNEL
    r.run(26, 0x00F0, 0);
    CHECK_EQ_U32(r.d.st.lockMask, 0x00F0);
    r.run(26, 0x0F00, 1);
    CHECK_EQ_U32(r.d.st.weakLockMask, 0x0F00);
    r.run(27, 0x0030, 0);
    CHECK_EQ_U32(r.d.st.lockMask, 0x00C0);
    r.run(27, 0x0300, 1);
    CHECK_EQ_U32(r.d.st.weakLockMask, 0x0C00);
    // PLAYER_LOCAL_VAR / GLOBAL_VAR: the shared work's variables
    r.run(10, 2, 5, 0x1234);
    CHECK_EQ_U32(r.f.rd16(WORK + 0x20u + 2u * 0x24u + 5u * 2u), 0x1234);
    r.run(11, 7, 0x4321);
    CHECK_EQ_U32(r.f.rd16(WORK + 0x260u + 7u * 2u), 0x4321);
    CHECK_EQ_U32(r.d.st.fail, 0);
    // a list of two commands counts once
    uint32_t before = r.tag(), l1 = r.f.cmd(24, 64), l2 = r.f.cmd(22, 0);
    r.f.wr32(l1, l2);
    r.d.iterate(false, &l1, 1);
    CHECK_EQ_U32(r.tag(), before + 1);
    CHECK_EQ_U32((uint32_t)r.d.st.masterPan, 64);
    CHECK_EQ_U32((uint32_t)r.d.st.surroundDecay, 0);
}

/* what the driver refuses: the host hands the sound back to the real ARM7 */
void test_refused() {
    { Rig r; r.run(33, MEM); CHECK_EQ_U32(r.d.st.fail, SNDF_CMD); CHECK_EQ_U32(r.d.st.failInfo, 33); } // READ_DRIVER_INFO
                                                                       // without the driver's addresses (SndDrv::info)
    { Rig r; r.run(34); CHECK_EQ_U32(r.d.st.fail, SNDF_CMD); }
    { Rig r; r.run(200); CHECK_EQ_U32(r.d.st.fail, SNDF_CMD); }
    { Rig r; r.run(6, 0, 0x30, 1, 1); CHECK_EQ_U32(r.d.st.fail, SNDF_PARAM); }  // PLAYER_PARAM past SNDPlayer
    { Rig r; r.run(7, 0, 1, 0x50, 1); CHECK_EQ_U32(r.d.st.fail, SNDF_PARAM); }  // TRACK_PARAM past SNDTrack
    { // a list that never ends
        Rig r;
        uint32_t l = r.f.cmd(24, 1);
        r.f.wr32(l, l);
        r.d.iterate(false, &l, 1);
        CHECK_EQ_U32(r.d.st.fail, SNDF_LIST);
    }
    // sequence bytes NitroSDK's SND_SeqMain has no case for
    static const uint8_t bad[] = { 0x82, 0x8F, 0x90, 0x92, 0x96, 0x9F, 0xA3, 0xAF, 0xB7, 0xBE, 0xBF, 0xD7, 0xDF, 0xE2, 0xE4, 0xEF, 0xF0, 0xFB };
    for (size_t i = 0; i < sizeof(bad); i++) {
        Rig r;
        static const uint8_t types[] = { 2 };
        r.bank(types, 1);
        uint8_t s[4] = { bad[i], 0, 0, 0xFF };
        r.seq(s, sizeof(s));
        r.tick(2);
        CHECK_EQ_U32(r.d.st.fail, SNDF_SEQ);
        if (r.d.st.fail != SNDF_SEQ) printf("  (sequence byte %02x)\n", bad[i]);
    }
    // and the ones it has a case for do not fail (one argument byte, or the var-length / 16-bit kinds, then the end)
    static const uint8_t ok8[] = { 0xC0, 0xC1, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xCB, 0xCC, 0xCD, 0xCE, 0xCF,
                                   0xD0, 0xD1, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6 };
    for (size_t i = 0; i < sizeof(ok8); i++) {
        Rig r;
        static const uint8_t types[] = { 2 };
        r.bank(types, 1);
        uint8_t s[3] = { ok8[i], 1, 0xFF };
        r.seq(s, sizeof(s));
        r.tick(2);
        CHECK_EQ_U32(r.d.st.fail, 0);
        CHECK_EQ_U32(r.players(), 0); // the sequence ended
    }
    static const uint8_t ok16[] = { 0xE0, 0xE1, 0xE3 };
    for (size_t i = 0; i < sizeof(ok16); i++) {
        Rig r;
        uint8_t s[4] = { ok16[i], 120, 0, 0xFF };
        r.seq(s, sizeof(s));
        r.tick(2);
        CHECK_EQ_U32(r.d.st.fail, 0);
        CHECK_EQ_U32(r.players(), 0);
    }
}

/* ------------------------------------------------------------------------------------ the sequencer ---- */
void test_psg_note() {
    Rig r;
    static const uint8_t types[] = { 2 };
    r.bank(types, 1, 127);
    // program 0; note 60 velocity 127 for 4 ticks; end
    static const uint8_t s[] = { 0x81, 0x00, 60, 127, 4, 0xFF };
    r.seq(s, sizeof(s));
    CHECK_EQ_U32(r.players(), 1);
    CHECK_EQ_U32(find_on(r.f), -1); // nothing before the first periodic iteration
    r.tick(2); // (SND_ExChannelMain sets the channel up, the next iteration's SND_UpdateExChannel writes it)
    int c = find_on(r.f);
    CHECK(c >= 8 && c <= 13); // a PSG channel
    if (c < 0) return;
    CHECK_EQ_U32((r.f.cnt(c) >> 29) & 3u, 3);
    CHECK_EQ_U32((r.f.cnt(c) >> 24) & 7u, 2);              // the instrument's duty
    CHECK_EQ_U32(r.f.reg(c, 8, 2), 0x10000u - (8006u & 0xFFFCu)); // the PSG's timer at its root key (its low 2 bits off)
    CHECK_EQ_U32(r.f.cnt(c) & 0x7Fu, 127);                 // full velocity, attack 127: at once
    CHECK_EQ_U32((r.f.cnt(c) >> 16) & 0x7Fu, 64);
    r.tick();
    CHECK_EQ_U32(r.channels(), 1u << c);
    CHECK_EQ_U32(r.f.rd32(WORK + 0x20u + 0x20u), 2);       // player 0's tick counter (tempo 120: a tick per 2 iterations)
    // the note's 4 ticks are 8 iterations from its first; then release 127: the channel stops within two more
    r.tick(4);
    CHECK(r.f.cnt(c) & 0x80000000u);
    r.tick(4);
    CHECK(!(r.f.cnt(c) & 0x80000000u));
    r.tick(2);
    CHECK_EQ_U32(r.players(), 0);
    CHECK_EQ_U32(r.channels(), 0);
    CHECK_EQ_U32(r.d.st.fail, 0);
}

void test_pcm_note_and_pitch() {
    Rig r;
    static const uint8_t types[] = { 1, 3 };
    r.bank(types, 2, 127);
    // program 0 (PCM); note 72 (an octave above the root) for 2 ticks; program 1 (noise); note 60 for 2 ticks
    static const uint8_t s[] = { 0x81, 0x00, 72, 100, 2, 0x81, 0x01, 60, 127, 2, 0xFF };
    r.seq(s, sizeof(s));
    r.tick(2); // (SND_ExChannelMain sets the channel up, the next iteration's SND_UpdateExChannel writes it)
    int c = find_on(r.f);
    CHECK(c >= 0);
    if (c < 0) return;
    CHECK_EQ_U32(c, 4); // the first channel of the driver's order
    CHECK_EQ_U32((r.f.cnt(c) >> 29) & 3u, 2);                  // ADPCM
    CHECK_EQ_U32((r.f.cnt(c) >> 27) & 3u, 1);                  // looped
    CHECK_EQ_U32(r.f.reg(c, 4, 4), ARC + 0x100u + 12u);        // the samples after SNDWaveParam
    CHECK_EQ_U32(r.f.reg(c, 10, 2), 5);
    CHECK_EQ_U32(r.f.reg(c, 12, 4), 300);
    CHECK_EQ_U32(r.f.reg(c, 8, 2), 0x10000u - SndDrv::calcTimer(1047, 768)); // an octave up
    // velocity 100: SNDi_DecibelSquareTable[100] = -42 -> the volume table
    CHECK_EQ_U32(r.f.cnt(c) & 0x37Fu, SndDrv::calcChannelVolume(SndDrv::dbSquare[100]));
    r.tick(6);
    CHECK(!(r.f.cnt(c) & 0x80000000u));
    int n = find_on(r.f);
    CHECK(n == 14 || n == 15); // a noise channel
    if (n >= 0) {
        CHECK_EQ_U32((r.f.cnt(n) >> 29) & 3u, 3);
        CHECK_EQ_U32(r.f.reg(n, 8, 2), 0x10000u - 8006u); // (only the PSG's timer loses its low bits)
    }
    CHECK_EQ_U32(r.d.st.fail, 0);
}

void test_envelope_release() {
    Rig r;
    static const uint8_t types[] = { 2 };
    r.bank(types, 1, 100); // release 100: a tail
    static const uint8_t s[] = { 0x81, 0x00, 60, 127, 2, 0xFF };
    r.seq(s, sizeof(s));
    r.tick(2); // (SND_ExChannelMain sets the channel up, the next iteration's SND_UpdateExChannel writes it)
    int c = find_on(r.f);
    CHECK(c >= 0);
    if (c < 0) return;
    r.tick(4);
    // released: the volume falls step by step until the channel stops; the divider never goes back
    uint32_t last = 0x7Fu, steps = 0, prevDb = 0;
    bool mono = true;
    for (int i = 0; i < 400 && (r.f.cnt(c) & 0x80000000u); i++) {
        uint32_t v = r.f.cnt(c) & 0x37Fu, db = (v >> 8) * 1000u + (127u - (v & 0x7Fu));
        if (i && db < prevDb) mono = false;
        prevDb = db;
        if (v != last) steps++;
        last = v;
        r.tick();
    }
    CHECK(mono);
    CHECK(steps > 5);
    CHECK(!(r.f.cnt(c) & 0x80000000u)); // -723 dB reached: stopped
    r.tick(2);
    CHECK_EQ_U32(r.channels(), 0);
    CHECK_EQ_U32(r.players(), 0);
}

void test_attack_decay_sustain() {
    Rig r;
    static const uint8_t types[] = { 2 };
    r.bank(types, 1, 127, 100, 110, 80); // attack 100, decay 110, sustain 80
    static const uint8_t s[] = { 0x81, 0x00, 60, 127, 96, 0xFF };
    r.seq(s, sizeof(s));
    r.tick(2); // (SND_ExChannelMain sets the channel up, the next iteration's SND_UpdateExChannel writes it)
    int c = find_on(r.f);
    CHECK(c >= 0);
    if (c < 0) return;
    uint32_t first = r.f.cnt(c) & 0x37Fu;
    CHECK(first != 127u); // not at full volume at once
    int peak = -1;
    for (int i = 0; i < 100 && peak < 0; i++) { r.tick(); if ((r.f.cnt(c) & 0x37Fu) == 127u) peak = i; }
    CHECK(peak >= 0);     // the attack reaches 0 dB
    for (int i = 0; i < 150; i++) r.tick();
    // decayed to the sustain level: SNDi_DecibelSquareTable[80] (in 1/128 dB steps the envelope holds there)
    CHECK_EQ_U32(r.f.cnt(c) & 0x37Fu, SndDrv::calcChannelVolume(SndDrv::dbSquare[80]));
    CHECK(r.f.cnt(c) & 0x80000000u);
}

void test_track_params() {
    Rig r;
    static const uint8_t types[] = { 2 };
    r.bank(types, 1, 127);
    // pan 0 (hard left), volume 64, pitch bend +127 of range 2, tempo 240, note
    static const uint8_t s[] = { 0x81, 0x00, 0xC0, 0, 0xC1, 64, 0xC5, 2, 0xC4, 127, 0xE1, 240, 0, 60, 127, 8, 0xFF };
    r.seq(s, sizeof(s));
    r.tick(2); // (SND_ExChannelMain sets the channel up, the next iteration's SND_UpdateExChannel writes it)
    int c = find_on(r.f);
    CHECK(c >= 0);
    if (c < 0) return;
    CHECK_EQ_U32((r.f.cnt(c) >> 16) & 0x7Fu, 0);
    CHECK_EQ_U32(r.f.cnt(c) & 0x37Fu, SndDrv::calcChannelVolume(SndDrv::dbSquare[64]));
    // the bend: 127 * (2 << 6) / 128 = 127 pitch units of 1/64 semitone
    CHECK_EQ_U32(r.f.reg(c, 8, 2), 0x10000u - (SndDrv::calcTimer(8006, 127) & 0xFFFCu));
    // tempo 240: a tick per iteration from the next one on
    uint32_t t0 = r.f.rd32(WORK + 0x40u);
    r.tick(4);
    CHECK_EQ_U32(r.f.rd32(WORK + 0x40u), t0 + 4);
    // PLAYER_PARAM: the player's volume (offset 5, 1 byte) to 0 dB-square 32 -> quieter
    uint32_t v0 = r.f.cnt(c) & 0x37Fu;
    r.run(6, 0, 5, 32, 1);
    r.tick();
    CHECK((r.f.cnt(c) & 0x37Fu) != v0);
    CHECK_EQ_U32(r.d.st.ply[0].volume, 32);
    // TRACK_PARAM (player | size << 24, track mask, offset, value): the track's pan (offset 8) -> right
    r.run(7, 0u | (1u << 24), 1, 8, 63);
    r.tick();
    CHECK_EQ_U32((r.f.cnt(c) >> 16) & 0x7Fu, 127);
    CHECK_EQ_U32(r.d.st.fail, 0);
}

void test_loop_call_jump_tie() {
    Rig r;
    static const uint8_t types[] = { 2 };
    r.bank(types, 1, 127);
    // loop 3 times { note 1 tick }, call sub (note 1 tick, return), jump to the end
    //   0: 81 00        program
    //   2: D4 03        loop start, 3
    //   4: 3C 7F 01     note
    //   7: FC           loop end
    //   8: 95 10 00 00  call 0x10
    //  12: 94 14 00 00  jump 0x14
    //  16: 3E 7F 01 FD  sub: note, return
    //  20: FF
    static const uint8_t s[] = { 0x81, 0x00, 0xD4, 3, 60, 127, 1, 0xFC, 0x95, 0x10, 0, 0, 0x94, 0x14, 0, 0, 62, 127, 1, 0xFD, 0xFF };
    SndDrvStats st;
    memset(&st, 0, sizeof(st));
    r.d.stats = &st;
    r.seq(s, sizeof(s));
    for (int i = 0; i < 40 && r.players(); i++) r.tick();
    CHECK_EQ_U32(r.players(), 0);
    CHECK_EQ_U32(st.noteOn, 4);   // three in the loop and the sub's
    CHECK_EQ_U32(st.op[0xFC], 3);
    CHECK_EQ_U32(st.op[0x95], 1);
    CHECK_EQ_U32(st.op[0xFD], 1);
    CHECK_EQ_U32(st.op[0x94], 1);
    CHECK_EQ_U32(r.d.st.fail, 0);
    r.d.stats = nullptr;
}

void test_open_track_and_stop() {
    Rig r;
    static const uint8_t types[] = { 2 };
    r.bank(types, 1, 127);
    //  0: FE 03 00      tracks 0 and 1
    //  3: 93 01 0C 00 00  open track 1 at 12
    //  8: 3C 7F 60 FF   track 0: a long note
    // 12: 40 7F 60 FF   track 1: another
    static const uint8_t s[] = { 0xFE, 0x03, 0x00, 0x93, 0x01, 0x0C, 0, 0, 60, 127, 0x60, 0xFF, 64, 127, 0x60, 0xFF };
    r.seq(s, sizeof(s));
    r.tick(2);
    int on = 0;
    for (int c = 0; c < 16; c++) on += (r.f.cnt(c) >> 31);
    CHECK_EQ_U32(on, 2);
    r.tick();
    CHECK_EQ_U32(__builtin_popcount(r.channels()), 2);
    // PAUSE_SEQ: no ticks while paused
    r.run(4, 0, 1);
    uint32_t t0 = r.f.rd32(WORK + 0x40u);
    r.tick(6);
    CHECK_EQ_U32(r.f.rd32(WORK + 0x40u), t0);
    r.run(4, 0, 0);
    r.tick(4);
    CHECK(r.f.rd32(WORK + 0x40u) > t0);
    // STOP_SEQ: both notes stop (release 127), the player's bit goes
    r.run(1, 0);
    r.tick(2);
    on = 0;
    for (int c = 0; c < 16; c++) on += (r.f.cnt(c) >> 31);
    CHECK_EQ_U32(on, 0);
    CHECK_EQ_U32(r.players(), 0);
    CHECK_EQ_U32(r.channels(), 0);
    CHECK_EQ_U32(r.d.st.fail, 0);
}

/* the commands no bench window sends: START_SEQ, SKIP_SEQ, MUTE_TRACK, STOP_UNLOCKED_CHANNEL (their arguments go
 * to the driver's functions as they come: SND_CommandProc of the three games, read in memory) */
void test_unseen_commands() {
    Rig r;
    static const uint8_t types[] = { 2 };
    r.bank(types, 1, 127);
    static const uint8_t s[] = { 0x81, 0x00, 0x80, 20, 60, 127, 0x60, 0xFF };
    for (size_t i = 0; i < sizeof(s); i++) r.f.w8(SEQ + (uint32_t)i, s[i]);
    r.run(0, 0, SEQ, 0, BANK); // START_SEQ: prepared and started at once
    CHECK_EQ_U32(r.players(), 1);
    r.tick(2);
    CHECK_EQ_U32(find_on(r.f), -1); // in the rest
    // SKIP_SEQ: 12 ticks without sound, the periodic timer starts again
    r.run(5, 0, 12);
    CHECK_EQ_U32(r.f.restarts, 1);
    CHECK_EQ_U32(r.f.rd32(WORK + 0x40u), 13);
    r.tick(14);
    CHECK_EQ_U32(find_on(r.f), -1); // 8 ticks of the rest are left
    r.tick(4);
    int c = find_on(r.f);
    CHECK(c >= 8 && c <= 13);
    // MUTE_TRACK (player, track mask, mode 3: stop its notes now), then off (0)
    r.run(8, 0, 1, 3);
    r.tick(3); // (released at 127: under -723 dB at the second SND_ExChannelMain, the stop written by the iteration after)
    CHECK_EQ_U32(find_on(r.f), -1);
    CHECK(r.d.st.trk[r.d.st.ply[0].tracks[0]].flags & SNDK_MUTED);
    r.run(8, 0, 1, 0);
    CHECK(!(r.d.st.trk[r.d.st.ply[0].tracks[0]].flags & SNDK_MUTED));
    // STOP_UNLOCKED_CHANNEL (mask, hold): a channel the game started itself stops unless it is locked
    r.run(14, 1u | (0x200u << 16), MEM + 0x4000u, (100u << 24) | 0x100u, 1u << 26);
    r.run(26, 1u << 2, 0); // (locking a channel stops it: before its start)
    r.run(14, 2u | (0x200u << 16), MEM + 0x4000u, (100u << 24) | 0x100u, 1u << 26);
    r.run(12, 6);
    r.run(28, 6, 0);
    CHECK(!(r.f.cnt(1) & 0x80000000u));
    CHECK(r.f.cnt(2) & 0x80000000u);
    CHECK_EQ_U32(r.d.st.fail, 0);
}

/* a locked channel is not the sequencer's; a note with no channel left is dropped */
void test_alloc_and_lock() {
    Rig r;
    static const uint8_t types[] = { 2 };
    r.bank(types, 1, 127);
    r.run(26, 0x3F00, 0); // every PSG channel locked
    static const uint8_t s[] = { 0x81, 0x00, 60, 127, 4, 0xFF };
    SndDrvStats st;
    memset(&st, 0, sizeof(st));
    r.d.stats = &st;
    r.seq(s, sizeof(s));
    r.tick(2);
    CHECK_EQ_U32(find_on(r.f), -1);
    CHECK_EQ_U32(st.allocFail, 1);
    r.d.stats = nullptr;
    // six notes at once on six PSG channels, the seventh steals the lowest priority's
    Rig q;
    q.bank(types, 1, 127);
    // note-wait off (C7 00): notes do not wait; 7 notes; then a long rest
    static const uint8_t m[] = { 0x81, 0x00, 0xC7, 0, 60, 127, 0x60, 61, 127, 0x60, 62, 127, 0x60, 63, 127, 0x60, 64, 127, 0x60, 65, 127, 0x60,
                                 66, 127, 0x60, 0x80, 0x60, 0xFF };
    memset(&st, 0, sizeof(st));
    q.d.stats = &st;
    q.seq(m, sizeof(m));
    q.tick(2);
    int on = 0;
    for (int c = 8; c < 14; c++) on += (q.f.cnt(c) >> 31);
    CHECK_EQ_U32(on, 6);
    CHECK_EQ_U32(st.noteOn, 7);
    CHECK_EQ_U32(st.steal, 1);
    CHECK_EQ_U32(q.d.st.fail, 0);
    q.d.stats = nullptr;
}

/* quiet mode: lists the real driver still answers change the state only */
void test_quiet() {
    Rig r;
    r.d.st.quiet = 1;
    size_t n = r.f.log.size();
    uint32_t tag = r.tag();
    r.run(26, 0x00F0, 0);
    r.run(24, 12);
    r.run(23, 77);
    r.run(14, 5u | (0x200u << 16), MEM + 0x4000u, (100u << 24) | 0x100u, 0);
    CHECK_EQ_U32(r.f.log.size(), n);
    CHECK_EQ_U32(r.d.st.lockMask, 0x00F0);
    CHECK_EQ_U32((uint32_t)r.d.st.masterPan, 12);
    CHECK_EQ_U32(r.tag(), tag); // (the real driver counts those lists)
}

/* the state is plain data: a copy taken mid-tune goes on write for write */
void test_state_roundtrip() {
    Rig r;
    static const uint8_t types[] = { 2, 1 };
    r.bank(types, 2, 110, 120, 100, 90);
    static const uint8_t s[] = { 0x81, 0x00, 0xCA, 20, 0xCB, 30, 0xD4, 0, 60, 100, 3, 0x81, 0x01, 67, 90, 5, 0x81, 0x00, 0xFC, 0xFF };
    r.seq(s, sizeof(s));
    r.tick(37);
    SndDrvState snap = r.d.st;
    uint8_t io[sizeof(r.f.io)], work[0x280];
    memcpy(io, r.f.io, sizeof(io));
    memcpy(work, r.f.at(WORK), sizeof(work));
    r.f.log.clear();
    r.tick(200);
    std::vector<W> a = r.f.log;
    CHECK(a.size() > 50);
    r.d.st = snap;
    memcpy(r.f.io, io, sizeof(io));
    memcpy(r.f.at(WORK), work, sizeof(work));
    r.f.log.clear();
    r.tick(200);
    CHECK_EQ_U32(r.f.log.size(), a.size());
    bool same = r.f.log.size() == a.size();
    for (size_t i = 0; same && i < a.size(); i++) same = a[i].a == r.f.log[i].a && a[i].size == r.f.log[i].size && a[i].v == r.f.log[i].v;
    CHECK(same);
    CHECK_EQ_U32(r.d.st.fail, 0);
}

/* a handoff: every note a sequence plays stops, a channel the game set up itself plays on */
void test_stop_seq_channels() {
    Rig r;
    static const uint8_t types[] = { 2 };
    r.bank(types, 1, 127);
    static const uint8_t s[] = { 0x81, 0x00, 60, 127, 0x60, 0xFF };
    r.seq(s, sizeof(s));
    r.run(14, 0u | (0x200u << 16), MEM + 0x4000u, (100u << 24) | 0x100u, 1u << 26);
    r.run(12, 1u << 0);
    r.tick(2);
    int on = 0;
    for (int c = 0; c < 16; c++) on += (r.f.cnt(c) >> 31);
    CHECK_EQ_U32(on, 2);
    r.d.stopSeqChannels();
    CHECK(r.f.cnt(0) & 0x80000000u);
    on = 0;
    for (int c = 1; c < 16; c++) on += (r.f.cnt(c) >> 31);
    CHECK_EQ_U32(on, 0);
}

/* SND_CalcRandom: the generator and one step per iteration */
void test_random() {
    Rig r;
    r.d.st.rng = 0x12345678u;
    uint32_t v = r.d.calcRandom();
    CHECK_EQ_U32(r.d.st.rng, 0x12345678u * 1664525u + 1013904223u);
    CHECK_EQ_U32(v, (r.d.st.rng >> 16) & 0xFFFFu);
    uint32_t s0 = r.d.st.rng;
    r.tick();
    CHECK_EQ_U32(r.d.st.rng, s0 * 1664525u + 1013904223u);
}

/* the 2005 driver's table: entry 0 is -723 (Mario Kart DS), velocity 0 plays at the floor either way */
void test_dbsq0() {
    Rig a(-32768), b(-723);
    CHECK_EQ_U32((uint32_t)a.d.st.dbsq0, (uint32_t)-32768);
    CHECK_EQ_U32((uint32_t)b.d.st.dbsq0, (uint32_t)-723);
}

/* snd-games: the scan's SND_LockChannel end (snd_hle.cpp sndLockVars), on hand-written code in a word array: the
 * literal-pool form of the three bench games, RE, Rhythm Heaven and TWEWY, and the base-register form of Golden Sun:
 * Dark Dawn (2010), which the scan did not know (unknown_driver=1: the real ARM7 played) */
struct Code { uint32_t base; uint32_t w[64]; };
uint32_t code_rd(void *ctx, uint32_t a) {
    Code *k = (Code *)ctx;
    uint32_t i = (a - k->base) >> 2;
    return i < 64 ? k->w[i] : 0;
}
// the base-register form: stmdb at 0, "ldr rB, =0x038085d4" at 1 (literal at 40), `mid` at 2..5, the tail at 6
void lock_b(Code &k, uint32_t b, const uint32_t *mid) {
    memset(&k, 0, sizeof(k));
    k.base = 0x02388000u;
    k.w[0] = 0xE92D47F0u;                                     // stmdb sp!, {r4-r10, lr}
    k.w[1] = 0xE59F0000u | b << 12 | (40u * 4u - 1u * 4u - 8u); // ldr rB, [pc, #..] (the literal at word 40)
    for (int i = 0; i < 4; i++) k.w[2 + i] = mid[i];
    const uint32_t tail[7] = { 0xE3190001u,                   // tst r9, #1
                               0x15900000u | b << 16,         // ldrne r0, [rB, #0]
                               0x1180000Au,                   // orrne r0, r0, r10
                               0x15800000u | b << 16,         // strne r0, [rB, #0]
                               0x05900004u | b << 16,         // ldreq r0, [rB, #4]
                               0x0180000Au,                   // orreq r0, r0, r10
                               0x05800004u | b << 16 };       // streq r0, [rB, #4]
    for (int i = 0; i < 7; i++) k.w[6 + i] = tail[i];
    k.w[13] = 0xE8BD87F0u;                                    // ldmia sp!, {r4-r10, pc}
    k.w[40] = 0x038085D4u;
}
void test_lock_vars() {
    Code k;
    uint32_t weak = 0, lock = 0;
    // (a): the literal-pool form; the two variables 8 bytes apart (the 2005 driver's two literals)
    memset(&k, 0, sizeof(k));
    k.base = 0x02380000u;
    const uint32_t a[9] = { 0xE2100001u, 0x159F0018u, 0x15901000u, 0x11811004u, 0x15801000u,
                            0x059F000Cu, 0x05901000u, 0x01811004u, 0x05801000u };
    for (int i = 0; i < 9; i++) k.w[i] = a[i];
    k.w[(12 + 0x18) / 4] = 0x03807CF0u;                      // weak's literal (pc = c + 12)
    k.w[(28 + 0x0C) / 4] = 0x03807CF8u;                      // lock's (pc = c + 28)
    CHECK(sndLockVars(code_rd, &k, k.base, k.base, &weak, &lock));
    CHECK_EQ_U32(weak, 0x03807CF0u);
    CHECK_EQ_U32(lock, 0x03807CF8u);
    // (b): the base register r4, loaded at the function's start; what lies between reads it or writes other registers
    const uint32_t ok[4] = { 0xE1A09001u, 0xE1A0A000u, 0xEB000010u, 0xE5940008u }; // mov r9,r1; mov r10,r0; bl; ldr r0,[r4,#8]
    lock_b(k, 4, ok);
    weak = lock = 0;
    CHECK(sndLockVars(code_rd, &k, k.base + 24u, k.base, &weak, &lock));
    CHECK_EQ_U32(weak, 0x038085D4u);
    CHECK_EQ_U32(lock, 0x038085D8u);
    // not the form: r4 written on the way (add r4, r4, #8; ldr r4, [r0]; ldmia r0, {r4}), a call with the base in r3
    // (caller-saved), the load before the function's entry, an orr with another mask on the eq side, a store elsewhere
    const uint32_t wr[3] = { 0xE2844008u, 0xE5904000u, 0xE8900010u };
    for (int i = 0; i < 3; i++) {
        uint32_t mid[4] = { ok[0], ok[1], wr[i], ok[1] };
        lock_b(k, 4, mid);
        CHECK(!sndLockVars(code_rd, &k, k.base + 24u, k.base, &weak, &lock));
    }
    lock_b(k, 3, ok);
    CHECK(!sndLockVars(code_rd, &k, k.base + 24u, k.base, &weak, &lock));
    const uint32_t nobl[4] = { 0xE1A09001u, 0xE1A0A000u, 0xE1A00000u, 0xE5930008u };
    lock_b(k, 3, nobl);
    CHECK(sndLockVars(code_rd, &k, k.base + 24u, k.base, &weak, &lock));
    lock_b(k, 4, ok);
    k.w[2] = 0xE92D4010u;                                     // another function's entry after the load
    CHECK(!sndLockVars(code_rd, &k, k.base + 24u, k.base, &weak, &lock));
    lock_b(k, 4, ok);
    k.w[11] = 0x0180000Bu;                                    // orreq r0, r0, r11
    CHECK(!sndLockVars(code_rd, &k, k.base + 24u, k.base, &weak, &lock));
    lock_b(k, 4, ok);
    k.w[12] = 0x05850004u;                                    // streq r0, [r5, #4]
    CHECK(!sndLockVars(code_rd, &k, k.base + 24u, k.base, &weak, &lock));
    lock_b(k, 4, ok);
    k.w[6] = 0xE3190002u;                                     // tst r9, #2
    CHECK(!sndLockVars(code_rd, &k, k.base + 24u, k.base, &weak, &lock));
}

/* snd-games: the real driver's next interval tick on the OS tick (snd_hle.cpp sndTickIn, SndHle::realPhase). TWEWY's
 * engage: counter 0xbdbd, the alarm at 0x05b3 after the overflow, 18,422 ticks (6.75 periods) ahead: taken (it
 * was refused as more than one period ahead, and the HLE's first iteration came 5.75 periods early) */
void test_tick_in() {
    CHECK_EQ_U32((uint32_t)sndTickIn(4716564u, 5802252u, 0, 0x05B3u), 1179064u);
    uint32_t end = 1000000u + 0x4000u * 64u, c = 0xC000u; // (the counter reads 0xc000 at cycle 1,000,000)
    CHECK_EQ_U32((uint32_t)sndTickIn(1000000u, end, 0, (uint16_t)c), 0);
    CHECK_EQ_U32((uint32_t)sndTickIn(1000000u, end, 0, (uint16_t)(c + 10u)), 640);
    CHECK_EQ_U32((uint32_t)sndTickIn(1000000u, end, 0, (uint16_t)(c - 1u)), (uint32_t)-1); // (just passed)
    CHECK_EQ_U32((uint32_t)sndTickIn(1000000u, end, 0, 0x3FFFu), 0x7FFFu * 64u);           // (half the range)
    CHECK_EQ_U32((uint32_t)sndTickIn(1000000u, end, 0, 0x4001u), (uint32_t)-1);
    CHECK_EQ_U32((uint32_t)sndTickIn(0xFFFFFF00u, 0xFFFFFF00u + 64u, 0, 0x0001u), 128);    // (the cycle count wraps)
}

} // namespace

/* ------------------------------------------------------------------------------------- strict mode ---- */
/* SndDrv::allow = &k_seen (the key's strict mode): what the shadow gate never compared is refused before it runs
 * (SNDF_UNSEEN, the first one kept), the host then hands the sound back; the handoff's stopSeqChannels leaves no
 * note playing. Permissive (allow null, sndhle=2/3) the same items run. */
static const uint32_t k_unseen_cmd[] = { 0, 5, 8, 15, 16, 19, 28 }; // (sound/r4: 11, 20, 21 and 33 seen)
static const uint8_t k_unseen_op[] = { 0xB1, 0xB2, 0xB3, 0xB4, 0xB5, 0xB9, 0xBA, 0xBC, 0xBD, 0xD5, 0xD6 }; // (sound/r4: cf seen)

void no_note_after_handoff(Rig &r) {
    r.d.stopSeqChannels();
    CHECK_EQ_U32(find_on(r.f), (uint32_t)-1);
    for (int c = 0; c < 16; c++) CHECK_EQ_U32(r.d.st.ch[c].flags & SNDC_ACTIVE, 0);
}

// a PSG note that plays on (note-wait off, 200 ticks), a rest of 4 ticks, then `n` bytes, a rest of 100 ticks, the
// end: two iterations in the note sounds, ten in the bytes have run
void strict_seq(Rig &r, const uint8_t *b, size_t n) {
    static const uint8_t types[] = { 2 };
    r.bank(types, 1);
    uint8_t s[32] = { 0xC7, 0x00, 0x81, 0x00, 60, 127, 0x81, 0x48, 0x80, 4 }; // (200 as a variable-length value: 81 48)
    size_t k = 10;
    for (size_t i = 0; i < n && k < sizeof(s) - 3; i++) s[k++] = b[i];
    s[k++] = 0x80;
    s[k++] = 100;
    s[k++] = 0xFF;
    r.seq(s, k);
}

void test_strict() {
    const SndDrvAllow *seen = &SndDrv::k_seen, *all = &SndDrv::k_all;
    // the table: inside what SndDrv implements; its holes are FINDINGS Part 51's never-seen list
    uint32_t ncmd = 0, nop = 0;
    for (uint32_t i = 0; i < 64; i++) {
        if (SndDrv::allowed(seen, SNDU_CMD, i)) CHECK(SndDrv::allowed(all, SNDU_CMD, i));
        if (SndDrv::allowed(all, SNDU_CMD, i) && !SndDrv::allowed(seen, SNDU_CMD, i)) {
            CHECK(ncmd < 7 && k_unseen_cmd[ncmd] == i);
            ncmd++;
        }
    }
    CHECK_EQ_U32(ncmd, 7);
    for (uint32_t i = 0; i < 0x100; i++) {
        if (SndDrv::allowed(seen, SNDU_OP, i)) CHECK(SndDrv::allowed(all, SNDU_OP, i));
        if (SndDrv::allowed(all, SNDU_OP, i) && !SndDrv::allowed(seen, SNDU_OP, i)) {
            CHECK(nop < sizeof(k_unseen_op) && k_unseen_op[nop] == i);
            nop++;
        }
    }
    CHECK_EQ_U32(nop, sizeof(k_unseen_op));
    CHECK(SndDrv::allowed(seen, SNDU_OP, 0x00) && SndDrv::allowed(seen, SNDU_OP, 0x7F)); // the notes
    CHECK(SndDrv::allowed(seen, SNDU_OP, 0xCF) && SndDrv::allowed(seen, SNDU_OP, 0xCE) && !SndDrv::allowed(seen, SNDU_OP, 0xD5));
    CHECK(!SndDrv::allowed(all, SNDU_OP, 0xB7) && !SndDrv::allowed(all, SNDU_OP, 0xFE) && !SndDrv::allowed(all, SNDU_CMD, 34));
    CHECK(SndDrv::allowed(all, SNDU_CMD, 33) && SndDrv::allowed(seen, SNDU_CMD, 33)); // (sound/r4 3: seen)
    CHECK(SndDrv::allowed(seen, SNDU_CMD, 11) && !SndDrv::allowed(seen, SNDU_CMD, 8)); // (sound/r4 3: 11 seen)
    CHECK(SndDrv::allowed(seen, SNDU_CMD, 20) && SndDrv::allowed(seen, SNDU_CMD, 21) && !SndDrv::allowed(seen, SNDU_CMD, 19));
    CHECK(SndDrv::allowed(seen, SNDU_PREFIX, 0xA0) && !SndDrv::allowed(seen, SNDU_PREFIX, 0xA1) && SndDrv::allowed(seen, SNDU_PREFIX, 0xA2));
    CHECK(SndDrv::allowed(seen, SNDU_WAVE, 0) && SndDrv::allowed(seen, SNDU_WAVE, 1) && SndDrv::allowed(seen, SNDU_WAVE, 2));
    CHECK(!SndDrv::allowed(seen, SNDU_WAVE, 3)); // (sound/r4: PCM16 seen; format 3 stays out)
    CHECK(SndDrv::allowed(seen, SNDU_INST, 1) && SndDrv::allowed(seen, SNDU_INST, 2) && SndDrv::allowed(seen, SNDU_INST, 3));
    CHECK(!SndDrv::allowed(seen, SNDU_INST, 4) && !SndDrv::allowed(seen, SNDU_INST, 5));
    CHECK(SndDrv::allowed(nullptr, SNDU_CMD, 5)); // (no table: everything)

    // each unseen command: the list is refused as a whole (the host's check before it queues one), and SndDrv
    // itself refuses it once, before it runs, with a note playing; permissive, the command runs
    // (sound/r4) CHANNEL_VOLUME and CHANNEL_PAN seen: strict mode takes the list and runs it (the volume and shift,
    // the pan, in SOUNDxCNT)
    {
        Rig r;
        r.d.allow = seen;
        uint32_t l1 = r.f.cmd(20, (1u << 5) | (1u << 9), 100, 1), l2 = r.f.cmd(21, (1u << 5) | (1u << 6), 17);
        r.f.wr32(l1, l2);
        CHECK_EQ_U32(r.d.listRefused(l1), 0);
        r.d.iterate(false, &l1, 1);
        CHECK_EQ_U32(r.d.st.fail, 0);
        CHECK_EQ_U32(r.f.cnt(5) & 0x7F037Fu, (17u << 16) | (1u << 8) | 100u);
        CHECK_EQ_U32(r.f.cnt(9) & 0x7F037Fu, (1u << 8) | 100u);
        CHECK_EQ_U32(r.f.cnt(6) & 0x7F037Fu, 17u << 16);
        // PLAYER_GLOBAL_VAR seen too: the shared work's global variable 3
        uint32_t l3 = r.f.cmd(11, 3, 0xBEEF);
        CHECK_EQ_U32(r.d.listRefused(l3), 0);
        r.d.iterate(false, &l3, 1);
        CHECK_EQ_U32(r.d.st.fail, 0);
        CHECK_EQ_U32(r.f.rd16(WORK + 0x260u + 3u * 2u), 0xBEEF);
    }
    for (uint32_t i = 0; i < 7; i++) {
        uint32_t id = k_unseen_cmd[i];
        Rig r;
        r.d.allow = seen;
        strict_seq(r, nullptr, 0);
        r.tick(2);
        CHECK(find_on(r.f) >= 8);
        uint32_t l1 = r.f.cmd(24, 64), l2 = r.f.cmd(id, 0, 0, 0, 0), l3 = r.f.cmd(22, 0);
        r.f.wr32(l1, l2);
        r.f.wr32(l2, l3);
        CHECK_EQ_U32(r.d.listRefused(l1), SNDU_CMD | id);
        CHECK_EQ_U32(r.d.listRefused(l3), 0);
        uint8_t ply = r.d.st.ply[0].flags;
        r.d.iterate(false, &l1, 1);
        CHECK_EQ_U32(r.d.st.fail, SNDF_UNSEEN);
        CHECK_EQ_U32(r.d.st.failInfo, SNDU_CMD | id);
        CHECK_EQ_U32(r.d.st.ply[0].flags, ply); // (START_SEQ / SKIP_SEQ did not run)
        CHECK_EQ_U32((uint32_t)r.d.st.masterPan, 64); // (the list's seen commands did)
        uint32_t l4 = r.f.cmd(8, 0, 1, 1);
        r.d.iterate(false, &l4, 1);
        CHECK_EQ_U32(r.d.st.failInfo, SNDU_CMD | id); // (the first refusal kept)
        no_note_after_handoff(r);
        Rig q;
        CHECK_EQ_U32(q.d.listRefused(l1), 0);
        q.run(id, 0, 0, 0, 0);
        CHECK(q.d.st.fail != SNDF_UNSEEN);
        q.d.allow = all;
        q.run(id, 0, 0, 0, 0);
        CHECK(q.d.st.fail != SNDF_UNSEEN);
    }
    // each unseen sequence byte (with its arguments: b0-bd a variable and an s16, the others one byte)
    for (size_t i = 0; i < sizeof(k_unseen_op); i++) {
        uint8_t op = k_unseen_op[i], b[4] = { op, 0, 1, 0 };
        size_t n = (op & 0xF0) == 0xB0 ? 4 : 2;
        Rig r;
        r.d.allow = seen;
        strict_seq(r, b, n);
        r.tick(2);
        CHECK(find_on(r.f) >= 8);
        CHECK_EQ_U32(r.d.st.fail, 0);
        r.tick(8);
        CHECK_EQ_U32(r.d.st.fail, SNDF_UNSEEN);
        CHECK_EQ_U32(r.d.st.failInfo, SNDU_OP | op);
        if (r.d.st.failInfo != (SNDU_OP | op)) printf("  (sequence byte %02x)\n", op);
        // the refusing track and its player stay as they were (the handoff starts the player on the real driver:
        // before snd-hle2 2 the track ended and a lone track's player stopped, so the tune was not restarted)
        CHECK(r.d.st.ply[0].flags & SNDP_ACTIVE);
        CHECK(r.d.st.ply[0].tracks[0] < 32 && r.d.st.trk[r.d.st.ply[0].tracks[0] & 31].cur);
        no_note_after_handoff(r);
        Rig q;
        strict_seq(q, b, n);
        q.tick(12);
        CHECK_EQ_U32(q.d.st.fail, 0);
        CHECK(find_on(q.f) >= 8); // (the note plays on)
    }
    // (sound/r4) 0xCF seen: strict mode runs it (the track's portamento time) and the note plays on
    {
        Rig r;
        r.d.allow = seen;
        static const uint8_t b[] = { 0xCF, 37 };
        strict_seq(r, b, sizeof(b));
        r.tick(12);
        CHECK_EQ_U32(r.d.st.fail, 0);
        CHECK(find_on(r.f) >= 8);
        uint32_t ti = r.d.st.ply[0].tracks[0];
        CHECK(ti < 32 && r.d.st.trk[ti & 31].portaTime == 37);
    }
    // the prefixes: a1 refused, a0 and a2 run
    {
        Rig r;
        r.d.allow = seen;
        static const uint8_t b[] = { 0xA1, 0xC1, 0x00 };
        strict_seq(r, b, sizeof(b));
        r.tick(10);
        CHECK_EQ_U32(r.d.st.fail, SNDF_UNSEEN);
        CHECK_EQ_U32(r.d.st.failInfo, SNDU_PREFIX | 0xA1u);
        CHECK(r.d.st.ply[0].flags & SNDP_ACTIVE);
        no_note_after_handoff(r);
        Rig q, w;
        q.d.allow = w.d.allow = seen;
        static const uint8_t b0[] = { 0xA0, 0xC1, 10, 0, 20, 0 }, b2[] = { 0xA2, 0xC1, 5 };
        strict_seq(q, b0, sizeof(b0));
        strict_seq(w, b2, sizeof(b2));
        q.tick(10);
        w.tick(10);
        CHECK_EQ_U32(q.d.st.fail + w.d.st.fail, 0);
        Rig a, c;
        a.d.allow = c.d.allow = seen;
        static const uint8_t b01[] = { 0xA0, 0xA1, 0xC1, 0x00 }, b21[] = { 0xA2, 0xA1, 0xC1, 0x00 };
        strict_seq(a, b01, sizeof(b01));
        strict_seq(c, b21, sizeof(b21));
        a.tick(10);
        c.tick(10);
        CHECK_EQ_U32(a.d.st.failInfo, SNDU_PREFIX | 0xA1u);
        CHECK_EQ_U32(c.d.st.failInfo, SNDU_PREFIX | 0xA1u);
    }
    // a PCM8 and (sound/r4: seen) a PCM16 wave play; the refusal before a channel starts: test_review_refuse_early
    for (uint8_t fmt = 0; fmt < 2; fmt++) {
        Rig r;
        r.d.allow = seen;
        static const uint8_t types[] = { 1 };
        r.bank(types, 1);
        r.f.w8(ARC + 0x100, fmt);
        static const uint8_t s[] = { 0x81, 0x00, 60, 127, 4, 0xFF };
        r.seq(s, sizeof(s));
        r.tick(2);
        CHECK_EQ_U32(r.d.st.fail, 0);
        CHECK_EQ_U32(r.d.st.failInfo, 0);
        CHECK_EQ_U32(find_on(r.f), 4);
        CHECK_EQ_U32(r.f.cnt(4) >> 29 & 3u, fmt); // (SOUNDxCNT's format: PCM8 0, PCM16 1)
        no_note_after_handoff(r);
    }
    // a direct-PCM instrument: refused before a channel is taken
    {
        Rig r;
        r.d.allow = seen;
        static const uint8_t types[] = { 4 };
        r.bank(types, 1);
        static const uint8_t s[] = { 0x81, 0x00, 60, 127, 4, 0xFF };
        r.seq(s, sizeof(s));
        r.tick(2);
        CHECK_EQ_U32(r.d.st.fail, SNDF_UNSEEN);
        CHECK_EQ_U32(r.d.st.failInfo, SNDU_INST | 4u);
        no_note_after_handoff(r);
    }
}

/* perf/snd-hle2 4: the iteration looks only at the channels and players in chLook / plyLook (a superset of the busy
 * ones). Against a twin that looks at all 16 of each every iteration (lookAll, the full scans before the masks):
 * the same state and the same register writes, iteration by iteration, with notes that end, are released, stop
 * on the SPU's side, and a second sequence started late on another player. */
void test_look_masks() {
    Rig a, b;
    static const uint8_t types[] = { 1, 2, 3 };
    a.bank(types, 3, 100);
    b.bank(types, 3, 100);
    static const uint8_t s0[] = { 0x81, 0x00, 60, 127, 2, 0x80, 3, 64, 100, 6, 0x80, 10, 0x81, 0x01, 67, 90, 1,
                                  0x80, 20, 0x81, 0x02, 72, 120, 30, 0x80, 40, 0xFF };
    static const uint8_t s1[] = { 0x81, 0x01, 48, 110, 12, 0x80, 15, 0x81, 0x00, 50, 80, 4, 0x80, 8, 0xFF };
    a.seq(s0, sizeof(s0));
    b.seq(s0, sizeof(s0));
    bool same = true, shrank = false;
    for (int i = 0; i < 400 && same; i++) {
        if (i == 50) {
            for (size_t k = 0; k < sizeof(s1); k++) { a.f.w8(SEQ + 0x200u + (uint32_t)k, s1[k]); b.f.w8(SEQ + 0x200u + (uint32_t)k, s1[k]); }
            a.run(2, 3, SEQ + 0x200u, 0, BANK); a.run(3, 3);
            b.run(2, 3, SEQ + 0x200u, 0, BANK); b.run(3, 3);
        }
        if (i == 30 || i == 70) { int c = find_on(a.f); if (c >= 0) { a.f.finish(c); b.f.finish(c); } }
        a.tick();
        b.d.lookAll();
        b.tick();
        same = !memcmp(&a.d.st, &b.d.st, sizeof(SndDrvState)) && a.f.log.size() == b.f.log.size() &&
               !memcmp(a.f.io, b.f.io, sizeof(a.f.io));
        for (size_t k = 0; same && k < a.f.log.size(); k++)
            same = a.f.log[k].a == b.f.log[k].a && a.f.log[k].size == b.f.log[k].size && a.f.log[k].v == b.f.log[k].v;
        shrank = shrank || (a.d.chLook != 0xFFFF && a.d.plyLook != 0xFFFF);
    }
    CHECK(same);
    CHECK(shrank);
    CHECK(a.f.log.size() > 20);
    CHECK_EQ_U32(a.players(), 0);     // both sequences ended
    CHECK_EQ_U32(a.d.plyLook, 0);     // and no player is looked at
    CHECK_EQ_U32(a.d.chLook & ~a.channels(), 0);
}

/* ------------------------------------------------------------------- integ/r2 review: what must be refused ---- */
// 1, 7: TRACK_PARAM stops before the call stack (stack 0x2C, loopCount 0x38, depth 0x3B); no offset wraps around
void test_review_params() {
    static const uint8_t types[] = { 2 };
    static const uint8_t wait[] = { 0x80, 0x7F, 0xFF };
    struct { uint32_t off, size; bool ok; } cases[] = {
        { 0x3B, 1, false }, { 0x38, 1, false }, { 0x2C, 4, false }, { 0x2A, 4, false }, { 0x2B, 1, true },
        { 0x28, 4, true }, { 0xFFFFFFFEu, 2, false }, { 0xFFFFFFFFu, 1, false }, { 0x08, 3, false },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        Rig r;
        r.bank(types, 1);
        r.seq(wait, sizeof(wait));
        uint32_t ti = r.d.st.ply[0].tracks[0];
        CHECK(ti < 32);
        if (ti >= 32) continue;
        SndDrvState before = r.d.st;
        r.run(7, 0u | (cases[i].size << 24), 1, cases[i].off, 0xC8C8C8C8u);
        CHECK_EQ_U32(r.d.st.fail, cases[i].ok ? 0u : (uint32_t)SNDF_PARAM);
        if (!cases[i].ok) {
            // nothing written in the tracks or players (the iteration itself moves the random generator)
            CHECK(!memcmp(before.trk, r.d.st.trk, sizeof(before.trk)) && !memcmp(before.ply, r.d.st.ply, sizeof(before.ply)));
            CHECK(r.d.st.trk[ti].depth <= 3);
            if (r.d.st.fail != SNDF_PARAM) printf("  (TRACK_PARAM %08x size %u)\n", cases[i].off, cases[i].size);
        }
    }
    // PLAYER_PARAM: no wrap-around either
    { Rig r; SndDrvState b = r.d.st; r.run(6, 1, 0xFFFFFFFFu, 0x55, 1); CHECK_EQ_U32(r.d.st.fail, SNDF_PARAM);
      CHECK(!memcmp(b.ch, r.d.st.ch, sizeof(b.ch)) && !memcmp(b.ply, r.d.st.ply, sizeof(b.ply))); }
    { Rig r; r.run(6, 1, 0xFFFFFFFEu, 0x55, 4); CHECK_EQ_U32(r.d.st.fail, SNDF_PARAM); }
    { Rig r; r.run(6, 1, 0x20, 0x55, 4); CHECK_EQ_U32(r.d.st.fail, 0); CHECK_EQ_U32(r.d.st.ply[1].bank, 0x55); }
    { Rig r; r.run(6, 1, 0x21, 0x55, 4); CHECK_EQ_U32(r.d.st.fail, SNDF_PARAM); }
    // a depth past 3 (only from outside: a state SndHle::loadTrailer clamps): loop end, return and call refuse
    static const uint8_t ops[] = { 0xFC, 0xFD, 0x95 };
    for (size_t i = 0; i < sizeof(ops); i++) {
        Rig r;
        r.bank(types, 1);
        uint8_t sq[] = { 0x80, 1, ops[i], 0, 0, 0, 0x80, 0x7F, 0xFF };
        r.seq(sq, sizeof(sq));
        r.tick();
        uint32_t ti = r.d.st.ply[0].tracks[0];
        if (ti >= 32) { CHECK(ti < 32); continue; }
        r.d.st.trk[ti].depth = 200;
        r.tick(4);
        CHECK_EQ_U32(r.d.st.fail, SNDF_SEQ);
    }
}

// 13: an attack past 127 (an instrument's, or the track's from 0xD0 / TRACK_PARAM, 0xFF: the instrument's) is refused
// before a channel is taken; calcAttack itself never reads past its table
void test_review_attack() {
    CHECK_EQ_U32(SndDrv::calcAttack(128), 0);
    CHECK_EQ_U32(SndDrv::calcAttack(200), 0);
    CHECK_EQ_U32(SndDrv::calcAttack(237), 0);
    CHECK_EQ_U32(SndDrv::calcAttack(254), 0);
    static const uint8_t types[] = { 2 };
    static const uint8_t note[] = { 60, 100, 16, 0x80, 0x7F, 0xFF };
    {
        Rig r;
        r.bank(types, 1, 127, 200);
        SndDrvChannel ch0[16];
        memcpy(ch0, r.d.st.ch, sizeof(ch0));
        r.f.log.clear();
        r.seq(note, sizeof(note));
        r.tick(3);
        CHECK_EQ_U32(r.d.st.fail, SNDF_PARAM);
        CHECK_EQ_U32(find_on(r.f), (uint32_t)-1);
        CHECK(!memcmp(ch0, r.d.st.ch, sizeof(ch0)));   // no channel taken
    }
    {
        Rig r;
        r.bank(types, 1);
        static const uint8_t s[] = { 0xD0, 200, 60, 100, 16, 0x80, 0x7F, 0xFF };
        r.seq(s, sizeof(s));
        r.tick(3);
        CHECK_EQ_U32(r.d.st.fail, SNDF_PARAM);
        CHECK_EQ_U32(find_on(r.f), (uint32_t)-1);
    }
    {
        Rig r;
        r.bank(types, 1);
        static const uint8_t s[] = { 0xD0, 0xFF, 60, 100, 16, 0x80, 0x7F, 0xFF };   // 0xFF: the instrument's own
        r.seq(s, sizeof(s));
        r.tick(3);
        CHECK_EQ_U32(r.d.st.fail, 0);
        CHECK(find_on(r.f) >= 0);
    }
}

// 6: strict mode refuses an instrument type or wave format before a channel is taken, and the track runs nothing
// after the refused byte
void test_review_refuse_early() {
    SndDrvAllow noAdpcm = SndDrv::k_all;
    noAdpcm.wave = 1;              // PCM8 only (the rig's wave is ADPCM)
    {
        Rig r;
        static const uint8_t types[] = { 1 };
        r.bank(types, 1);
        r.d.allow = &noAdpcm;
        SndDrvChannel ch0[16];
        memcpy(ch0, r.d.st.ch, sizeof(ch0));
        static const uint8_t s[] = { 0xC7, 0, 60, 100, 16, 0xC1, 50, 0x80, 0x7F, 0xFF };
        r.seq(s, sizeof(s));
        r.tick(3);
        CHECK_EQ_U32(r.d.st.fail, SNDF_UNSEEN);
        CHECK_EQ_U32(r.d.st.failInfo, SNDU_WAVE | 2u);
        CHECK(!memcmp(ch0, r.d.st.ch, sizeof(ch0)));   // no channel taken
        uint32_t ti = r.d.st.ply[0].tracks[0];
        CHECK(ti < 32 && r.d.st.trk[ti].volume != 50);  // 0xC1 50 after the note did not run
    }
    {
        SndDrvAllow noPsg = SndDrv::k_all;
        noPsg.inst = (uint8_t)(noPsg.inst & ~(1u << 2));
        Rig r;
        static const uint8_t types[] = { 2 };
        r.bank(types, 1);
        r.d.allow = &noPsg;
        static const uint8_t s[] = { 0xC7, 0, 60, 100, 16, 0xC1, 50, 0x80, 0x7F, 0xFF };
        r.seq(s, sizeof(s));
        r.tick(3);
        CHECK_EQ_U32(r.d.st.fail, SNDF_UNSEEN);
        CHECK_EQ_U32(r.d.st.failInfo, SNDU_INST | 2u);
        uint32_t ti = r.d.st.ply[0].tracks[0];
        CHECK(ti < 32 && r.d.st.trk[ti].volume != 50);
    }
}

// 5: one step budget an iteration (sequence bytes and player ticks), SKIP_SEQ bounded by it
void test_review_budget() {
    // each player: 5 x { 200 x volume } in one tick (2,011 bytes, under the 4,096 a track may run), then a long wait
    static const uint8_t s[] = { 0xD4, 5, 0xD4, 200, 0xC1, 1, 0xFC, 0xFC, 0x80, 0x7F, 0xFF };
    for (int players = 4; players <= 5; players++) {
        Rig r;
        for (size_t i = 0; i < sizeof(s); i++) r.f.w8(SEQ + (uint32_t)i, s[i]);
        for (int p = 0; p < players; p++) { r.run(2, (uint32_t)p, SEQ, 0, BANK); r.run(3, (uint32_t)p); }
        r.tick(4);
        if (players == 4) {
            CHECK_EQ_U32(r.d.st.fail, 0);
            CHECK(r.d.stepsMax > 8000 && r.d.stepsMax <= SndDrv::k_step_budget);
        }
        else CHECK_EQ_U32(r.d.st.fail, SNDF_SEQ);
    }
    { // SKIP_SEQ: more ticks than the budget is refused before anything changes
        Rig r;
        static const uint8_t w[] = { 0x80, 1, 0x94, 0, 0, 0 };
        r.seq(w, sizeof(w));
        SndDrvState b = r.d.st;
        r.run(5, 0, 100000);
        CHECK_EQ_U32(r.d.st.fail, SNDF_PARAM);
        CHECK(!memcmp(b.trk, r.d.st.trk, sizeof(b.trk)) && !memcmp(b.ply, r.d.st.ply, sizeof(b.ply)));
    }
    { Rig r; static const uint8_t w[] = { 0x80, 1, 0x94, 0, 0, 0 }; r.seq(w, sizeof(w)); r.run(5, 0, 1000); CHECK_EQ_U32(r.d.st.fail, 0); }
}

// 2: SHARED_WORK only where the silent HLE takes it too (aligned, 0x280 bytes of main RAM)
void test_review_work() {
    { Rig r; r.run(29, 0x01000000u); CHECK_EQ_U32(r.d.st.fail, SNDF_PARAM); CHECK_EQ_U32(r.d.st.work, WORK); }
    { Rig r; r.run(29, WORK + 2); CHECK_EQ_U32(r.d.st.fail, SNDF_PARAM); }
    { Rig r; r.run(29, 0x02400000u - 0x27Cu); CHECK_EQ_U32(r.d.st.fail, SNDF_PARAM); }
    { Rig r; r.run(29, 0); CHECK_EQ_U32(r.d.st.fail, SNDF_PARAM); }
    { Rig r; r.run(29, WORK + 0x400u); CHECK_EQ_U32(r.d.st.fail, 0); CHECK_EQ_U32(r.d.st.work, WORK + 0x400u); }
}

/* ---------------------------------------- integ/r2 review 2, 3, 4: SndHle on a Core (rockwrestler: no SDK driver) ---- */
#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"

Core *make_core() {
    void *mem = ::operator new(sizeof(Core), std::nothrow);
    if (!mem) return nullptr;
    memset(mem, 0, sizeof(Core));
    return new (mem) Core("/rom.nds");
}
void cmd_at(Core *c, uint32_t a, uint32_t nxt, uint32_t id, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0) {
    uint32_t v[6] = { nxt, id, a0, a1, a2, a3 };
    for (int i = 0; i < 6; i++) c->memory.write<uint32_t>(1, a + 4u * (uint32_t)i, v[i]);
}
void send(Core *c, uint32_t list) { c->ipc.writeIpcFifoSend(0, 0xFFFFFFFFu, (list << 6) | 7u); }
int drain7(Core *c) { int k = 0; while (!(c->ipc.readIpcFifoCnt(1) & BIT(8))) { c->ipc.readIpcFifoRecv(1); k++; } return k; }
uint32_t queued(Core *c, SchedTask t) { uint32_t n = 0; for (size_t i = 0; i < c->events.size(); i++) n += c->events[i].task == t; return n; }
uint32_t when(Core *c, SchedTask t) { for (size_t i = 0; i < c->events.size(); i++) if (c->events[i].task == t) return c->events[i].cycles; return 0; }
// a trailer file: "state", the HLE's trailers, the frame count (as nds_core_state_save_fp ends one)
void save_trailers(Core *c, const char *path) {
    FILE *f = fopen(path, "wb");
    CHECK(f != nullptr);
    if (!f) return;
    fwrite("state", 1, 5, f);
    c->hleArm7.fastSaveTrailer(f);
    uint32_t fr[2] = { 0x534D5246u, 7 };
    fwrite(fr, 4, 2, f);
    fclose(f);
}
void load_trailers(Core *c, const char *path) {
    FILE *f = fopen(path, "rb");
    CHECK(f != nullptr);
    if (!f) return;
    c->hleArm7.fastLoadTrailer(f);
    fclose(f);
}

void test_review_core() {
    if (rom_flat_open(RW)) { CHECK(!"rockwrestler.nds"); return; }
    Settings::directBoot = 1;
    Settings::romInRam = 1;
    Settings::emulateAudio = 1;
    Settings::arm7Hle = 0;
    int saved_slices = nds_cpu_slices, saved_fast = nds_arm7_fast, saved_key = nds_snd_hle;
    nds_cpu_slices = 1;
    nds_arm7_fast = 1;
    nds_snd_hle = 2;
    Core *c = make_core();
    CHECK(c != nullptr && c->error == 0);
    if (!c) { rom_flat_close(); return; }
    const uint32_t W1 = 0x02100000u, W2 = 0x02108000u, CMD = 0x02100400u, CMD2 = 0x02100500u;
    for (uint32_t i = 0; i < 0x280; i += 4) { c->memory.write<uint32_t>(1, W1 + i, 0); c->memory.write<uint32_t>(1, W2 + i, 0); }
    c->ipc.writeIpcFifoCnt(0, 0xFFFF, 0x8008);              // the FIFOs on (both sides)
    c->ipc.writeIpcFifoCnt(1, 0xFFFF, 0x8008);
    c->memory.write<uint32_t>(1, 0x02FFFF8C, 0x0003FFF0u); // NitroSDK's ARM7 tags
    c->spu.setSilent(0);                                    // sound on

    // 4: the key on, sound on, before SND_Init: the fast path is off, as with the key off
    c->hleArm7.fastSync();
    CHECK(!c->hleArm7.isFastActive());
    // SND_Init's list with a driver the HLE does not know: forwarded, nothing follows; the next list too
    cmd_at(c, CMD, 0, 29, W1);
    send(c, CMD);
    CHECK_EQ_U32(drain7(c), 1);
    c->memory.write<uint32_t>(1, W1, 1);                    // (the real driver ran it)
    CHECK(!c->hleArm7.isFastActive());
    CHECK_EQ_U32(c->arm7Fast.snd.work, 0);
    cmd_at(c, CMD, 0, 13);
    send(c, CMD);
    CHECK_EQ_U32(drain7(c), 1);
    CHECK_EQ_U32(c->arm7Fast.snd.active, 0);               // (the silent HLE never engages with sound on)
    CHECK(!c->hleArm7.isFastActive());
    SndHle *h = sndHleOf(c);
    CHECK(h != nullptr && h->aud.gaveUp);

    // a driver it follows (made by hand: begin()'s scan finds no SDK driver in this ROM): the fast path comes on,
    // the next list engages the audible driver
    if (h) {
        h->aud.gaveUp = 0;
        h->aud.mirror = 1;
        h->drv.port = h;
        h->drv.reset(-32768);
        h->drv.st.quiet = 1;
        h->drv.st.work = W1;
        c->hleArm7.fastSync();
        CHECK(c->hleArm7.isFastActive());
        Arm7SndState &s = c->arm7Fast.snd;
        s.work = W1;
        s.tag0 = 0;
        s.fwdLists = 1;
        cmd_at(c, CMD, 0, 13);
        uint32_t told = nds_snd_hle_stats.zoneTold;
        CHECK_EQ_U32(nds_snd_hle_stats.zone, 0);
        send(c, CMD);
        drain7(c);
        CHECK_EQ_U32(s.active, 1);
        CHECK_EQ_U32(h->aud.audible, 1);
        // zone14: the audible driver answers: the JIT is told to lend the ARM7's zone to the ARM9's (jit.c
        // jit_zone_lend; this core has no JIT: nothing more happens)
        CHECK_EQ_U32(nds_snd_hle_stats.zone, 1);
        CHECK_EQ_U32(nds_snd_hle_stats.zoneTold, told + 1);
        c->ipc.writeIpcFifoSend(0, 0xFFFFFFFFu, 7u);        // the wake word: the list runs
        drain7(c);
        uint32_t tag1 = c->memory.read<uint32_t>(1, W1);
        CHECK(tag1 >= 2);
        // (integ/r3, review note 9) the ARM7's timers run 64 times slow while the HLE answers the sound; a MIC
        // message (tag 9) turns that off for good, not for 8 frames (auto-sampling runs on them)
        c->hleArm7.fastFrame();
        CHECK_EQ_U32(c->timers[1].getScale(), 6);
        c->ipc.writeIpcFifoSend(0, 0xFFFFFFFFu, (1u << 6) | 9u);
        drain7(c);
        for (int i = 0; i < 9; i++) c->hleArm7.fastFrame();
        CHECK_EQ_U32(c->timers[1].getScale(), 0);

        // (sound/r4) READ_DRIVER_INFO: without the driver's addresses (sndInfoScan found none) a list with id 33 is
        // the real driver's (the host pre-scan: unknown, a handoff); with them the audible driver answers it: the
        // block at the list's address, SNDi_Work's address at +0x11C0, no handoff
        CHECK(!sndHleInfo(c));
        SndScan isc = {};
        isc.infoWork = 0x03807D18u;
        isc.infoCallback = 0x03800B38u;
        h->setInfo(isc);
        CHECK(sndHleInfo(c));
        const uint32_t INFO = 0x02110000u;
        for (uint32_t i = 0; i < 0x11E0u; i += 4) c->memory.write<uint32_t>(1, INFO + i, 0xEEEEEEEEu);
        uint32_t hand0 = nds_arm7_fast_stats.handoffs, unk0 = nds_arm7_fast_stats.unknownIds;
        cmd_at(c, CMD, 0, 33, INFO);
        send(c, CMD);
        c->ipc.writeIpcFifoSend(0, 0xFFFFFFFFu, 7u);
        drain7(c);
        CHECK_EQ_U32(c->memory.read<uint32_t>(1, INFO + 0x11C0u), 0x03807D18u);
        CHECK_EQ_U32(c->memory.read<uint32_t>(1, INFO + 0x11C4u), h->drv.st.lockMask);
        CHECK_EQ_U32(c->memory.read<uint32_t>(1, INFO + 0x11C8u), 0xEEEEEEEEu);   // (the padding is not written)
        {   // the SNDi_Work copy is SndDrv's image, across the page the block crosses (SndHle::infoWrite, a page at a time)
            static uint32_t img[0x1180 / 4];
            h->drv.workImage(img);
            uint32_t bad = 0;
            for (uint32_t i = 0; i < 0x1180u / 4u; i++) bad += c->memory.read<uint32_t>(1, INFO + 4u * i) != img[i];
            CHECK_EQ_U32(bad, 0);
            for (uint32_t i = 0; i < 16; i++)
                CHECK_EQ_U32(c->memory.read<uint32_t>(1, INFO + 0x1180u + 4u * i), c->spu.readSoundCnt((int)i));
        }
        CHECK_EQ_U32(nds_arm7_fast_stats.handoffs, hand0);
        CHECK_EQ_U32(nds_arm7_fast_stats.unknownIds, unk0);
        CHECK_EQ_U32(h->aud.audible, 1);
        CHECK_EQ_U32(h->aud.gaveUp, 0);
        CHECK(c->memory.read<uint32_t>(1, W1) > tag1);                 // (finished)
        tag1 = c->memory.read<uint32_t>(1, W1);
        // (mix-gate) silent (Sound Off, no adapter): the audible driver answers on, the block as with sound, no handoff
        // (before: the real driver's; while engaged that list was unknown, a handoff for the session)
        c->spu.setSilent(1);
        CHECK(sndHleInfo(c));
        for (uint32_t i = 0; i < 0x11E0u; i += 4) c->memory.write<uint32_t>(1, INFO + i, 0xEEEEEEEEu);
        cmd_at(c, CMD, 0, 33, INFO);
        send(c, CMD);
        c->ipc.writeIpcFifoSend(0, 0xFFFFFFFFu, 7u);
        drain7(c);
        CHECK_EQ_U32(c->memory.read<uint32_t>(1, INFO + 0x11C0u), 0x03807D18u);
        CHECK_EQ_U32(c->memory.read<uint32_t>(1, INFO + 0x11C8u), 0xEEEEEEEEu);
        for (uint32_t i = 0; i < 16; i++)
            CHECK_EQ_U32(c->memory.read<uint32_t>(1, INFO + 0x1180u + 4u * i), c->spu.readSoundCnt((int)i));
        CHECK_EQ_U32(nds_arm7_fast_stats.handoffs, hand0);
        CHECK_EQ_U32(nds_arm7_fast_stats.unknownIds, unk0);
        CHECK_EQ_U32(h->aud.audible, 1);
        CHECK(c->memory.read<uint32_t>(1, W1) > tag1);                 // (finished)
        tag1 = c->memory.read<uint32_t>(1, W1);
        c->spu.setSilent(0);
        {   // strict mode (sound/r4 3): 33 in k_seen, answered; a table without it leaves 33 to the real driver
            const SndDrvAllow *a0 = h->drv.allow;
            h->drv.allow = &SndDrv::k_seen;
            CHECK(sndHleInfo(c));
            SndDrvAllow no33 = SndDrv::k_seen;
            no33.cmd &= ~(1ull << 33);
            h->drv.allow = &no33;
            CHECK(!sndHleInfo(c));
            h->drv.allow = a0;
        }

        // 2: SHARED_WORK to a new area while the audible driver answers: the silent HLE's work follows
        cmd_at(c, CMD2, 0, 29, W2);
        send(c, CMD2);
        c->ipc.writeIpcFifoSend(0, 0xFFFFFFFFu, 7u);
        drain7(c);
        CHECK_EQ_U32(h->drv.st.work, W2);
        CHECK_EQ_U32(s.work, W2);
        CHECK_EQ_U32(c->memory.read<uint32_t>(1, W2), 1);   // its finishCommandTag in the new area
        CHECK_EQ_U32(c->memory.read<uint32_t>(1, W1), tag1);

        // 3 (and 2): the trailers' round trip is taken, and the event keeps its cycle (a load during play)
        CHECK_EQ_U32(queued(c, ARM7_SND_HLE), 1);
        uint32_t due = when(c, ARM7_SND_HLE);
        c->globalCycles += 1000;                            // (time since the event was queued)
        // (integ/r3, review note 11) the file's lock addresses (here: two words of this test's) are not trusted: this
        // ROM has no SDK driver, so the loaded audible driver is not this binary's: lock addresses cleared, handed
        // off at the next fastSync (sndHleWrong), and the handoff writes nothing to the file's addresses
        const uint32_t LK = W1 + 0x1000u, WK = W1 + 0x1004u;
        c->memory.write<uint32_t>(1, LK, 0x5A5A5A5Au);
        c->memory.write<uint32_t>(1, WK, 0xA5A5A5A5u);
        h->aud.lockAddr = LK;
        h->aud.weakAddr = WK;
        h->drv.st.lockMask = 0x0003u;
        uint32_t wrong0 = nds_snd_hle_stats.loadWrong;
        save_trailers(c, "build/tests/snd_drv_trailer.bin");
        CHECK(!h->loadWrong);
        load_trailers(c, "build/tests/snd_drv_trailer.bin");
        CHECK(h->loadWrong);
        CHECK(h->drv.info == nullptr);                       // (sound/r4: a wrong driver's info addresses not kept)
        CHECK_EQ_U32(nds_snd_hle_stats.loadWrong, wrong0 + 1);
        CHECK_EQ_U32(h->aud.lockAddr, 0);
        CHECK_EQ_U32(h->aud.weakAddr, 0);
        CHECK(sndHleWrong(c, false));
        CHECK_EQ_U32(h->aud.audible, 1);
        CHECK_EQ_U32(c->arm7Fast.snd.work, W2);
        CHECK_EQ_U32(queued(c, ARM7_SND_HLE), 1);
        CHECK_EQ_U32(when(c, ARM7_SND_HLE), due);
        // zone14: a version-12 state: lend (its loadBegin said 0 first); the same state with the key off: its driver
        // is taken (to be handed back) but no lending is wished; a handoff (the real driver's turn): 0
        CHECK_EQ_U32(nds_snd_hle_stats.zone, 1);
        told = nds_snd_hle_stats.zoneTold;
        nds_snd_hle = 0;
        load_trailers(c, "build/tests/snd_drv_trailer.bin");
        CHECK_EQ_U32(h->aud.audible, 1);
        CHECK_EQ_U32(nds_snd_hle_stats.zone, 0);
        CHECK_EQ_U32(nds_snd_hle_stats.zoneTold, told + 2);   // (loadBegin, loadTrailer)
        nds_snd_hle = 2;
        load_trailers(c, "build/tests/snd_drv_trailer.bin");
        CHECK_EQ_U32(nds_snd_hle_stats.zone, 1);
        sndHleHandoff(c);
        CHECK_EQ_U32(h->aud.audible, 0);
        CHECK_EQ_U32(h->aud.gaveUp, 1);
        CHECK_EQ_U32(c->memory.read<uint32_t>(1, LK), 0x5A5A5A5Au);   // (integ/r3: the file's addresses untouched)
        CHECK_EQ_U32(c->memory.read<uint32_t>(1, WK), 0xA5A5A5A5u);
        CHECK_EQ_U32(nds_snd_hle_stats.zone, 0);
        load_trailers(c, "build/tests/snd_drv_trailer.bin");   // (the state again: lent again)
        CHECK_EQ_U32(nds_snd_hle_stats.zone, 1);
        // a corrupt 'A7S3' (its magic) and a truncated one (no 'A7S3' before the A7S2): not taken, and the event a
        // loaded body would hold goes (the slot's own task is Spu::runGbaSample)
        FILE *f = fopen("build/tests/snd_drv_trailer.bin", "r+b");
        CHECK(f != nullptr);
        long full = 0;
        if (f) {
            fseek(f, 0, SEEK_END);
            full = ftell(f);
            fseek(f, 5, SEEK_SET);
            fputc('X', f);
            fclose(f);
        }
        for (int k = 0; k < 2; k++) {
            if (k == 1) { // the truncated form: "state" + A7S2 + frames
                FILE *in = fopen("build/tests/snd_drv_trailer.bin", "rb"), *out = fopen("build/tests/snd_drv_trailer2.bin", "wb");
                CHECK(in && out);
                if (!in || !out) { if (in) fclose(in); if (out) fclose(out); break; }
                std::vector<uint8_t> b((size_t)full);
                CHECK_EQ_U32(fread(b.data(), 1, b.size(), in), (uint32_t)full);
                size_t aud = sizeof(Arm7SndAud) + sizeof(SndDrvState);
                fwrite(b.data(), 1, 5, out);
                fwrite(b.data() + 5 + aud, 1, b.size() - 5 - aud, out);
                fclose(in); fclose(out);
            }
            c->hleArm7.fastDisable();                       // (as a fresh Core: nothing in the slot)
            CHECK_EQ_U32(nds_snd_hle_stats.zone, 0);       // (zone14: a reset's disable: the zone back)
            CHECK_EQ_U32(queued(c, ARM7_SND_HLE), 0);
            c->schedule(ARM7_SND_HLE, 5000);                // what the loaded body's queue holds
            load_trailers(c, k ? "build/tests/snd_drv_trailer2.bin" : "build/tests/snd_drv_trailer.bin");
            CHECK_EQ_U32(h->aud.audible, 0);
            CHECK_EQ_U32(nds_snd_hle_stats.zone, 0);       // (zone14: a version-11 state: not lent)
            CHECK_EQ_U32(queued(c, ARM7_SND_HLE), 0);
        }
        // 3: the NooDS form writes no trailers: never version 12
        c->saveStates.setPath("build/tests/snd_drv_state.bin", false);
        h->aud.audible = 1;                                 // (as while the audible driver plays)
        CHECK_EQ_U32(c->hleArm7.stateVersion(), 12);
        CHECK(c->saveStates.saveState());
        h->aud.audible = 0;
        FILE *sf = fopen("build/tests/snd_drv_state.bin", "rb");
        uint32_t hdr[2] = { 0, 0 };
        CHECK(sf && fread(hdr, 4, 2, sf) == 2);
        if (sf) fclose(sf);
        CHECK_EQ_U32(hdr[1], 11);
    }
    c->~Core();
    ::operator delete((void *)c);
    nds_cpu_slices = saved_slices;
    nds_arm7_fast = saved_fast;
    nds_snd_hle = saved_key;
    rom_flat_close();
}

/* ---------------------------------------- (sound/resume) a state without 'A7S3' with the key on ---------------------- */
// The waiting state as resumeBegin leaves it for a driver it takes (made by hand: rockwrestler has no SDK driver, so
// its own scan gives up, as the first part checks): the real driver keeps the sound with the fast path off until it is
// idle and every list sent before has run; then SndDrv takes what the lists before left in the driver, the fast path
// comes on and the next list engages it.
void test_resume_core() {
    if (rom_flat_open(RW)) { CHECK(!"rockwrestler.nds"); return; }
    Settings::directBoot = 1;
    Settings::romInRam = 1;
    Settings::emulateAudio = 1;
    Settings::arm7Hle = 0;
    int saved_slices = nds_cpu_slices, saved_fast = nds_arm7_fast, saved_key = nds_snd_hle;
    nds_cpu_slices = 1;
    nds_arm7_fast = 1;
    nds_snd_hle = 3;
    Core *c = make_core();
    CHECK(c != nullptr && c->error == 0);
    if (!c) { rom_flat_close(); return; }
    const uint32_t W = 0x02100000u, SW = 0x02110000u, V = 0x02120000u, CMD = 0x02100400u;
    for (uint32_t i = 0; i < 0x1200u; i += 4) c->memory.write<uint32_t>(1, SW + i, 0);
    for (uint32_t i = 0; i < 0x280u; i += 4) c->memory.write<uint32_t>(1, W + i, 0);
    for (uint32_t i = 0; i < 0x20u; i += 4) c->memory.write<uint32_t>(1, V + i, 0);
    c->ipc.writeIpcFifoCnt(0, 0xFFFF, 0x8008);
    c->ipc.writeIpcFifoCnt(1, 0xFFFF, 0x8008);
    c->memory.write<uint32_t>(1, 0x02FFFF8C, 0x0003FFF0u);
    c->spu.setSilent(0);
    Arm7SndState &s = c->arm7Fast.snd;
    SndHle *h = sndHleGet(c);
    CHECK(h != nullptr);
    if (h) {
        // a state with no 'A7S3' (the A7S2 alone): the key on, no SDK driver in memory (a state from before it): the
        // real driver's, the fast path off, until an SND_Init list (sndHleBegin)
        save_trailers(c, "build/tests/snd_drv_resume.bin");
        uint32_t why[4], seq0 = nds_snd_hle_why(nullptr);
        load_trailers(c, "build/tests/snd_drv_resume.bin");
        CHECK_EQ_U32(h->aud.gaveUp, 0);
        CHECK_EQ_U32(h->aud.mirror, 0);
        CHECK(!c->hleArm7.isFastActive());
        CHECK_EQ_U32(h->resume, 0);
        CHECK(nds_snd_hle_why(why) != seq0);
        CHECK_EQ_U32(why[0], SND_WHY_UNKNOWN);
        CHECK_EQ_U32(why[1], ~0u);                                      // (inside the load)
        CHECK_EQ_U32(why[2], 0);                                        // (no driver found)

        // the waiting state: SNDi_SharedWork's variable, the queue's usedCount, sMasterPan, sSurroundDecay, the locks
        h->aud.gaveUp = 0;
        h->aud.mirror = 1;
        h->aud.lockAddr = V + 16;
        h->aud.weakAddr = V + 20;
        h->drv.port = h;
        h->drv.reset(-32768);
        h->drv.st.quiet = 1;
        SndScan isc = {};
        isc.infoWork = SW;
        h->setInfo(isc);
        h->rs.sharedVar = V;
        h->rs.queueUsed = V + 4;
        h->rs.panVar = V + 8;
        h->rs.surroundVar = V + 12;
        h->resumeWork = W;
        h->resume = 1;
        c->memory.write<uint32_t>(1, V, W);
        c->memory.write<uint32_t>(1, V + 8, 64u);                       // master pan 64
        c->memory.write<uint32_t>(1, V + 12, 0x10u);                    // surround decay
        c->memory.write<uint32_t>(1, V + 16, 1u << 14);                 // sLockChannel
        c->memory.write<uint32_t>(1, V + 20, 1u << 15);                 // sWeakLockChannel
        c->memory.write<uint8_t>(1, SW + 2u * 0x54u + 34u, 0x40u);      // channel 2: priority, volume
        c->memory.write<uint16_t>(1, SW + 2u * 0x54u + 36u, 0x17Fu);
        c->memory.write<uint8_t>(1, SW + 0xF80u + 0x40u + 1u, 5u);      // alarm 1: id 5, tick 100, period 50
        c->memory.write<uint32_t>(1, SW + 0xF80u + 0x40u + 4u, 100u);
        c->memory.write<uint32_t>(1, SW + 0xF80u + 0x40u + 0xCu, 50u);
        c->memory.write<uint8_t>(1, SW + 0x540u + 3u * 0x24u, 3u);      // player 3 plays (active, prepared)
        c->memory.write<uint8_t>(1, SW + 0x780u + 4u * 0x40u, 1u);      // its track
        c->interpreter[1].halt(0);
        uint32_t wait0 = nds_snd_hle_stats.resumed;

        // a player plays: the fast path stays off, a list goes to the real driver, nothing is taken
        c->hleArm7.fastFrame();
        CHECK(!c->hleArm7.isFastActive());
        CHECK_EQ_U32(s.work, 0);
        cmd_at(c, CMD, 0, 13);
        send(c, CMD);
        CHECK_EQ_U32(drain7(c), 1);
        CHECK_EQ_U32(s.active, 0);
        CHECK_EQ_U32(h->resume, 1);
        // it ends (prepared stays set, as NitroSDK leaves it): the idle point once the lists before have run
        c->memory.write<uint8_t>(1, SW + 0x540u + 3u * 0x24u, 2u);
        c->memory.write<uint8_t>(1, SW + 0x780u + 4u * 0x40u, 0u);
        c->memory.write<uint32_t>(1, V + 4, 1u);                        // a list in SND_CommandProc's queue
        c->hleArm7.fastFrame();
        CHECK_EQ_U32(h->resume, 1);
        c->memory.write<uint32_t>(1, V + 4, 0u);
        c->ipc.writeIpcFifoSend(0, 0xFFFFFFFFu, (0x123u << 6) | 4u);    // a word in the ARM7's FIFO
        c->hleArm7.fastFrame();
        CHECK_EQ_U32(h->resume, 1);
        drain7(c);
        c->interpreter[1].halted = 0;                                   // the ARM7 awake (a thread may be in the driver)
        c->hleArm7.fastFrame();
        CHECK_EQ_U32(h->resume, 1);
        c->memory.write<uint8_t>(1, SW + 5u * 0x54u + 3u, 0x10u);       // a channel with a change pending
        c->interpreter[1].halt(0);
        c->hleArm7.fastFrame();
        CHECK_EQ_U32(h->resume, 1);
        CHECK(!c->hleArm7.isFastActive());
        c->memory.write<uint8_t>(1, SW + 5u * 0x54u + 3u, 0x04u);       // (auto-sweep alone: free)
        // the alarms: 2 on, a one-shot the OS has run (OSAlarm.handler 0): free; 3 on and periodic (id 7, 0x2000
        // ticks) with the ARM7's OS timer stopped (its next tick unknown): the wait goes on; the timer running: free
        const uint32_t A2 = SW + 0xF80u + 2u * 0x40u, A3 = SW + 0xF80u + 3u * 0x40u;
        c->memory.write<uint8_t>(1, A2, 1u);
        c->memory.write<uint8_t>(1, A3, 1u);
        c->memory.write<uint8_t>(1, A3 + 1u, 7u);
        c->memory.write<uint32_t>(1, A3 + 0xCu, 0x2000u);
        c->memory.write<uint32_t>(1, A3 + 0x14u, 0x037F0000u);
        c->memory.write<uint32_t>(1, A3 + 0x20u, 0x0100u);              // (OSAlarm.fire's low half)
        c->hleArm7.fastFrame();
        CHECK_EQ_U32(h->resume, 1);
        c->memory.write<uint16_t>(1, 0x04000100u, 0);                   // TM0: f/64, running
        c->memory.write<uint16_t>(1, 0x04000102u, 0x81u);
        // a master pan out of SND_SetMasterPan's range at the idle point (not the driver's variable): the real
        // driver's for the session
        c->memory.write<uint32_t>(1, V + 8, 200u);
        uint32_t no0 = nds_snd_hle_stats.resumeNo;
        c->hleArm7.fastFrame();
        CHECK_EQ_U32(h->resume, 0);
        CHECK_EQ_U32(h->aud.gaveUp, 1);
        CHECK_EQ_U32(nds_snd_hle_stats.resumeNo, no0 + 1);
        CHECK(!c->hleArm7.isFastActive());
        CHECK_EQ_U32(s.work, 0);
        nds_snd_hle_why(why);
        CHECK_EQ_U32(why[0], SND_WHY_NO_RESUME);
        CHECK_EQ_U32(why[2], 3);
        h->aud.gaveUp = 0;                                              // (the waiting state again)
        h->aud.mirror = 1;
        h->resume = 1;
        c->memory.write<uint32_t>(1, V + 8, 64u);
        // taken: what the lists before the load left, the fast path on, the count of lists from here
        c->memory.write<uint32_t>(1, W, 77u);
        c->hleArm7.fastFrame();
        CHECK_EQ_U32(h->resume, 2);
        CHECK(c->hleArm7.isFastActive());
        CHECK_EQ_U32(s.work, W);
        CHECK_EQ_U32(s.noEngage, 0);
        CHECK_EQ_U32(s.tag0, 77);
        CHECK_EQ_U32(s.fwdLists, 0);
        CHECK_EQ_U32(h->drv.st.work, W);
        CHECK_EQ_U32(h->drv.st.lockMask, 1u << 14);
        CHECK_EQ_U32(h->drv.st.weakLockMask, 1u << 15);
        CHECK_EQ_U32((uint32_t)h->drv.st.masterPan, 64);
        CHECK_EQ_U32((uint32_t)h->drv.st.surroundDecay, 0x10);
        CHECK_EQ_U32(h->drv.st.ch[2].prio, 0x40);
        CHECK_EQ_U32(h->drv.st.ch[2].volume, 0x17F);
        CHECK_EQ_U32(h->drv.st.alarm[1].id, 5);
        CHECK_EQ_U32(h->drv.st.alarm[1].tick, 100);
        CHECK_EQ_U32(h->drv.st.alarm[1].period, 50);
        CHECK_EQ_U32(h->drv.st.alarm[1].enable, 0);
        CHECK_EQ_U32(h->drv.st.alarm[2].enable, 1);
        CHECK_EQ_U32(h->drv.st.alarm[3].enable, 1);
        CHECK_EQ_U32(h->drv.st.alarm[3].id, 7);
        CHECK_EQ_U32(h->drv.st.quiet, 1);
        CHECK_EQ_U32(h->aud.audible, 0);
        // a list with a start before the real driver's count caught up: forwarded, the wait again (the fast path on)
        c->memory.write<uint32_t>(1, W, 78u);
        cmd_at(c, CMD, 0, 0, 1, 0x02130000u, 0, 0x02131000u);         // START_SEQ
        send(c, CMD);
        CHECK_EQ_U32(drain7(c), 1);
        CHECK_EQ_U32(s.active, 0);
        CHECK_EQ_U32(h->resume, 1);
        CHECK_EQ_U32(s.noEngage, 1);
        CHECK(c->hleArm7.isFastActive());
        c->hleArm7.fastFrame();                                         // (idle again: taken again)
        CHECK_EQ_U32(h->resume, 2);
        CHECK_EQ_U32(s.tag0, 78);
        // the next list engages the audible driver
        cmd_at(c, CMD, 0, 13);
        send(c, CMD);
        drain7(c);
        CHECK_EQ_U32(s.active, 1);
        CHECK_EQ_U32(h->aud.audible, 1);
        CHECK_EQ_U32(h->resume, 0);
        CHECK_EQ_U32(nds_snd_hle_stats.resumed, wait0 + 1);
        nds_snd_hle_why(why);
        CHECK_EQ_U32(why[0], SND_WHY_RESUMED);
        // the periodic alarm goes on in the HLE from its next tick, the one-shot one not
        CHECK_EQ_U32(h->aud.alarmOn, 1u << 3);
        CHECK_EQ_U32(h->aud.alarmIdv[3], 7);
        CHECK_EQ_U32(h->aud.alarmPeriod[3], 0x2000u * 64u);
        CHECK(h->aud.alarmLeft[3] > 0 && h->aud.alarmLeft[3] < 0x8000 * 64);
        // a state with 'A7S3' (saved now): taken as before, no wait
        save_trailers(c, "build/tests/snd_drv_resume.bin");
        load_trailers(c, "build/tests/snd_drv_resume.bin");
        CHECK_EQ_U32(h->aud.audible, 1);
        CHECK_EQ_U32(h->resume, 0);
        nds_snd_hle_why(why);
        CHECK_EQ_U32(why[0], SND_WHY_TRAILER);
        sndHleHandoff(c);

    }
    c->~Core();
    ::operator delete((void *)c);
    nds_cpu_slices = saved_slices;
    nds_arm7_fast = saved_fast;
    nds_snd_hle = saved_key;
    rom_flat_close();
}

// sndResumeScan on the two compiled forms of the three games' drivers (NSMB and MKDS's 2005-2006 driver, Platinum's
// 2007 one: the shapes as dumped from their ARM7 memory), and one change at a time that it must refuse
namespace {
struct ScanMem {
    std::vector<uint32_t> w = std::vector<uint32_t>(0x4000u);       // 0x03800000-0x0380FFFF
    uint32_t &at(uint32_t a) { return w[(a - 0x03800000u) >> 2]; }
    static uint32_t rd(void *ctx, uint32_t a) {
        ScanMem *m = (ScanMem *)ctx;
        return a >= 0x03800000u && a < 0x03810000u ? m->w[(a - 0x03800000u) >> 2] : 0u;
    }
};
uint32_t br(uint32_t op, uint32_t from, uint32_t to) { return op << 24 | (((to - from - 8u) >> 2) & 0xFFFFFFu); }
uint32_t ldrpc(uint32_t r, uint32_t at, uint32_t lit) { return 0xE59F0000u | r << 12 | (lit - at - 8u); }
}

void test_resume_scan() {
    // (each literal pool within the 4 KB an "ldr rX, [pc, #imm]" reaches)
    const uint32_t SH = 0x03800000u, CP = 0x03801000u, SURF = 0x03802000u, PANF = 0x03802100u;
    const uint32_t SHP = SH + 0x100u, CPP = CP + 0x800u, FP = SURF + 0x200u;
    const uint32_t SHV = 0x03807EC8u, PANV = 0x03807500u, SURV = 0x03807504u;
    for (int form = 0; form < 2; form++)
        for (int qform = 0; qform < 2; qform++)
            for (int bad = 0; bad <= 7; bad++) {
                ScanMem m;
                const uint32_t Q = 0x03809C14u, ARR = qform ? Q + 0x14u : Q + 0x20u;
                // SND_UpdateSharedWork
                if (!form) {
                    uint32_t c[] = { 0xE92D4030u, 0xE24DD004u, 0xE3A05000u, 0xE1A04005u, ldrpc(0, SH + 16, SHP), 0xE5900000u, 0xE3500000u, 0x0A00001Bu };
                    for (uint32_t i = 0; i < 8; i++) m.at(SH + 4 * i) = c[i];
                }
                else {
                    uint32_t c[] = { 0xE92D4030u, ldrpc(0, SH + 4, SHP), 0xE3A04000u, 0xE5900000u, 0xE1A05004u, 0xE3500000u, 0x0A00001Bu };
                    for (uint32_t i = 0; i < 7; i++) m.at(SH + 4 * i) = c[i];
                }
                m.at(SHP) = SHV;
                if (bad == 1) m.at(SH + (form ? 20u : 24u)) = 0xE3500001u;      // cmp r0, #1
                // SND_CommandProc: the loop test, then the dispatch
                uint32_t T = CP + 0x400u;
                if (!form) {
                    uint32_t c[] = { 0xE92D43F0u, 0xE24DD034u, ldrpc(7, CP + 8, CPP + 4), ldrpc(9, CP + 12, CPP + 8), 0xE28D8018u, 0xE3A04000u };
                    for (uint32_t i = 0; i < 6; i++) m.at(CP + 4 * i) = c[i];
                    m.at(CP + 24) = br(0xEA, CP + 24, T);
                    m.at(CPP + 4) = 0x03808A90u;
                    m.at(CPP + 8) = Q;
                    uint32_t t[] = { 0xE1A00009u, 0xE1A01008u, 0xE1A02004u, br(0xEB, T + 12, 0x03804000u), 0xE3500000u, 0x1AFFFEF1u };
                    for (uint32_t i = 0; i < 6; i++) m.at(T + 4 * i) = t[i];
                    if (bad == 2) m.at(T) = 0xE1A00008u;                         // mov r0, r8: no literal for it
                }
                else {
                    m.at(CP) = 0xE92D4FF0u;
                    m.at(CP + 4) = 0xE24DD034u;
                    m.at(CP + 8) = br(0xEA, CP + 8, T);
                    uint32_t t[] = { ldrpc(0, T, CPP + 8), 0xE28D1018u, 0xE3A02000u, br(0xEB, T + 12, 0x03804000u), 0xE3500000u, 0x1AFFFE5Eu };
                    for (uint32_t i = 0; i < 6; i++) m.at(T + 4 * i) = t[i];
                    m.at(CPP + 8) = Q;
                    if (bad == 2) m.at(T + 20) = 0x0AFFFE5Eu;                    // beq: not the loop
                }
                // the queue: msgArray (right after it), msgCount, firstIndex, usedCount
                m.at(ARR - 0x10u) = bad == 3 ? ARR + 4u : ARR;
                m.at(ARR - 0x0Cu) = 8;
                // the dispatch (cmp r0, #0x21; addls pc, pc, r0, lsl #2; the default; a branch per id) and the cases
                uint32_t D = CP + 0x40u;
                m.at(D) = 0xE3500021u;
                m.at(D + 4) = 0x908FF100u;
                for (uint32_t id = 0; id <= 34; id++) m.at(D + 8 + 4 * id) = br(0xEA, D + 8 + 4 * id, CP + 0x200u + 0x10u * id);
                for (uint32_t id = 22; id <= 24; id += 2) {
                    m.at(CP + 0x200u + 0x10u * (id + 1)) = 0xE59D0024u;
                    m.at(CP + 0x204u + 0x10u * (id + 1)) = br(0xEB, CP + 0x204u + 0x10u * (id + 1), id == 22 ? SURF : PANF);
                }
                // SND_SetSurroundDecay, SND_SetMasterPan
                m.at(SURF) = 0xE92D41F0u;
                m.at(SURF + 4) = ldrpc(1, SURF + 4, FP + 12);
                if (form) { m.at(SURF + 8) = ldrpc(5, SURF + 8, FP + 20); m.at(SURF + 12) = ldrpc(4, SURF + 12, FP + 20); }
                m.at(SURF + (form ? 16u : 8u)) = 0xE5810000u;
                m.at(PANF) = ldrpc(1, PANF, FP + 16);
                m.at(PANF + 4) = form ? 0xE3500000u : 0xE5810000u;
                m.at(PANF + 8) = form ? 0xE5810000u : 0xE3500000u;
                m.at(FP + 12) = SURV;
                m.at(FP + 16) = PANV;
                m.at(FP + 20) = 0x03807600u;
                if (bad == 4) m.at(PANF + 4) = 0xE1A01002u;                      // mov r1, r2 before the store
                if (bad == 5) m.at(SURF + 4) = ldrpc(2, SURF + 4, FP + 12);   // the first literal not to r1
                if (bad == 6) m.at(FP + 16) = SURV;                            // the same variable twice
                if (bad == 7) m.at(SHP) = 0x01000000u;                          // not in RAM
                SndResumeScan rs;
                bool ok = sndResumeScan(ScanMem::rd, &m, SH, CP, &rs);
                if (bad) { CHECK(!ok); if (ok) printf("  sndResumeScan form %d queue %d case %d taken\n", form, qform, bad); continue; }
                CHECK(ok);
                if (!ok) printf("  sndResumeScan form %d queue %d refused\n", form, qform);
                CHECK_EQ_U32(rs.sharedVar, SHV);
                CHECK_EQ_U32(rs.queueUsed, ARR - 4u);
                CHECK_EQ_U32(rs.panVar, PANV);
                CHECK_EQ_U32(rs.surroundVar, SURV);
            }
}

/* (integ/r3) the structural check sndScanDriver makes of every driver (mode 3 takes any it recognises): the command
 * dispatch with ids 0-33, SNDSharedWork's two status stores, the seed and the interval alarm in RAM; each missing
 * or different piece: the game's own driver. (The three games' drivers pass it: snd_shadow_games engages on each.) */
/* (integ/r3) strict mode judges SETUP_CHANNEL_PCM's own wave format and loop mode (arg[3] bits 24-25, 26-27) by what
 * the shadow census compared (PCM16 with loop mode 1 on the three games), before the list runs and in SndDrv itself;
 * permissive (modes 2 and 3), every format and loop mode runs */
void test_strict_setup() {
    const SndDrvAllow *seen = &SndDrv::k_seen, *all = &SndDrv::k_all;
    CHECK(SndDrv::allowed(seen, SNDU_SETUP, 1) && SndDrv::allowed(seen, SNDU_LOOP, 1));
    for (uint32_t v = 0; v < 4; v++) {
        if (v != 1) CHECK(!SndDrv::allowed(seen, SNDU_SETUP, v) && !SndDrv::allowed(seen, SNDU_LOOP, v));
        CHECK(SndDrv::allowed(all, SNDU_SETUP, v) && SndDrv::allowed(all, SNDU_LOOP, v));
    }
    static const struct { uint32_t fmt, loop, why; } cases[5] = {
        { 1, 1, 0 }, { 0, 1, SNDU_SETUP | 0 }, { 2, 1, SNDU_SETUP | 2 }, { 1, 2, SNDU_LOOP | 2 }, { 1, 0, SNDU_LOOP | 0 } };
    for (int k = 0; k < 5; k++) {
        uint32_t a3 = cases[k].fmt << 24 | cases[k].loop << 26 | 64u << 16 | 0x10u;
        Rig r;
        r.d.allow = seen;
        uint32_t l1 = r.f.cmd(24, 64), l2 = r.f.cmd(14, 3u | 0xFE00u << 16, MEM + 0x4000u, 127u | 0x100u, a3);
        r.f.wr32(l1, l2);
        CHECK_EQ_U32(r.d.listRefused(l1), cases[k].why);
        r.d.iterate(false, &l1, 1);
        if (cases[k].why) {
            CHECK_EQ_U32(r.d.st.fail, SNDF_UNSEEN);
            CHECK_EQ_U32(r.d.st.failInfo, cases[k].why);
            CHECK_EQ_U32(r.f.reg(3, 4, 4), 0);           // (refused before it ran: channel 3's source not written)
        } else {
            CHECK_EQ_U32(r.d.st.fail, 0);
            CHECK((r.f.cnt(3) >> 29 & 3u) == 1u);        // (PCM16 in SOUNDxCNT: it ran)
            CHECK_EQ_U32(r.f.reg(3, 4, 4), MEM + 0x4000u);
        }
        Rig q;                                           // permissive: runs
        uint32_t m1 = q.f.cmd(14, 3u | 0xFE00u << 16, MEM + 0x4000u, 127u | 0x100u, a3);
        CHECK_EQ_U32(q.d.listRefused(m1), 0);
        q.d.iterate(false, &m1, 1);
        CHECK_EQ_U32(q.d.st.fail, 0);
        CHECK_EQ_U32(q.f.cnt(3) >> 29 & 3u, cases[k].fmt);
    }
}

void test_driver_shape() {
    uint32_t cp[0x60], sw[0x60];
    auto build = [&](uint32_t cmpImm, uint32_t addReg, uint32_t branches, bool a8, bool aA) {
        for (uint32_t i = 0; i < 0x60u; i++) cp[i] = sw[i] = 0xE1A00000u; // nop
        cp[13] = 0xE3500000u | cmpImm;                   // cmp r0, #imm
        cp[14] = 0x908FF100u | addReg;                   // addls pc, pc, rN, lsl #2
        for (uint32_t i = 0; i < branches; i++) cp[15 + i] = 0xEA000000u | i;
        if (a8) sw[32] = 0xE1C140B8u;                    // strh r4, [r1, #8]
        if (aA) sw[34] = 0xE1C050BAu;                    // strh r5, [r0, #0xA]
    };
    const uint32_t AL = 0x03807004u, SD = 0x03806BE8u;
    build(0x21, 0, 35, true, true);
    CHECK(sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, 0, SD));             // no interval alarm found
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, 0x04100000u));   // the seed pointer in I/O (IPCFIFORECV)
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, 0));
    CHECK(!sndDriverShapeOk(cp, 40u, sw, 0x60u, AL, SD));               // (the table past the words read)
    build(0x20, 0, 35, true, true);                                     // ids 0-32: another numbering
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build(0x22, 0, 35, true, true);
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build(0x21, 1, 35, true, true);                                     // the jump on another register
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build(0x21, 0, 34, true, true);                                     // a branch short
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build(0x21, 0, 36, true, true);                                     // one more
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build(0x21, 0, 35, true, false);                                    // SNDSharedWork's layout differs
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build(0x21, 0, 35, false, true);
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    // the three games' own words (NSMB / MKDS: r0, cmp at word 17; Platinum at 13; build/tmp scan dumps): the shape
    build(0x21, 0, 35, true, true);
    sw[32] = 0xE1C150B8u; sw[34] = 0xE1C040BAu;                         // (NSMB's and MKDS's registers)
    CHECK(sndDriverShapeOk(cp, 0x60u, sw, 0x60u, 0x0380859Cu, 0x0380818Cu));

    // (sound/r4) the halfword-table dispatch (Golden Sun: Dark Dawn's 2010 driver, which the check above refused:
    // unknown_driver=1 after the merge): cmp rX,#0x21; bhi default; add rY,pc,rX,lsl #1; ldrh rY,[rY,#4];
    // add pc,pc,rY; 34 halfword offsets from the "add pc"'s pc (synthetic offsets here)
    auto build_b = [&](uint32_t x, uint32_t y, uint32_t cmpImm, int32_t bhiWords, uint32_t first, uint32_t step) {
        build(0x21, 0, 0, true, true);
        cp[13] = 0xE3500000u | x << 16 | cmpImm;                        // cmp rX, #imm
        cp[14] = 0x8A000000u | ((uint32_t)bhiWords & 0xFFFFFFu);        // bhi default
        cp[15] = 0xE08F0080u | y << 12 | x;                             // add rY, pc, rX, lsl #1
        cp[16] = 0xE1D000B4u | y << 16 | y << 12;                       // ldrh rY, [rY, #4]
        cp[17] = 0xE08FF000u | y;                                       // add pc, pc, rY
        for (uint32_t k = 0; k < 34; k++) {
            uint32_t h = first + step * k;
            cp[18 + k / 2] = (k & 1) ? (cp[18 + k / 2] & 0xFFFFu) | h << 16 : h;
        }
    };
    // function offsets: "add pc" at 0x44 (its pc 0x4C), the table 0x48-0x8B, the default 0x40 + 8 + 4 * 0x175 = 0x614
    build_b(0, 0, 0x21, 0x175, 0x40, 0x24);
    CHECK(sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build_b(1, 2, 0x21, 0x175, 0x40, 0x24);                             // other registers
    CHECK(sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build_b(0, 0, 0x21, 0x175, 0x40, 0x24);
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, 0, SD));             // no interval alarm
    CHECK(!sndDriverShapeOk(cp, 30u, sw, 0x60u, AL, SD));               // the table past the words read
    sw[34] = 0xE1A00000u;                                               // SNDSharedWork's layout differs
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build_b(0, 0, 0x20, 0x175, 0x40, 0x24);                             // ids 0-32
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build_b(0, 0, 0x21, -0x20, 0x40, 0x24);                             // the default behind
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build_b(0, 0, 0x21, 0x10, 0x40, 0x24);                              // the default inside the table
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build_b(0, 0, 0x21, 0x175, 0x42, 0x24);                             // an entry off a word
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build_b(0, 0, 0x21, 0x175, 0x3C, 0x24);                             // an entry inside the table
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build_b(0, 0, 0x21, 0x175, 0x40, 0x2C);                             // the last entries at or past the default
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build_b(0, 0, 0x21, 0x175, 0x40, 0x24);
    cp[15] = 0xE08F0100u;                                               // add r0, pc, r0, lsl #2 (a word table)
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build_b(0, 0, 0x21, 0x175, 0x40, 0x24);
    cp[16] = 0xE1D000B6u;                                               // ldrh r0, [r0, #6]
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build_b(0, 0, 0x21, 0x175, 0x40, 0x24);
    cp[17] = 0xE08FF001u;                                               // add pc, pc, r1
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build_b(0, 0, 0x21, 0x175, 0x40, 0x24);
    cp[14] = 0x9A000175u;                                               // bls: not the default
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
    build_b(0, 15, 0x21, 0x175, 0x40, 0x24);                            // rY = pc
    CHECK(!sndDriverShapeOk(cp, 0x60u, sw, 0x60u, AL, SD));
}

/* (sound/r4) READ_DRIVER_INFO: SNDDriverInfo written from SndDrv's state in SNDi_Work's layout (NitroSDK's
 * SNDExChannel / SNDPlayer / SNDTrack / SNDAlarm), the channels' SOUNDxCNT, SNDi_Work's address, the lock mask */
static uint32_t rd32m(Fake &f, uint32_t a) { return f.rd32(a); }

void test_driver_info() {
    const uint32_t DST = MEM + 0xA000u, SW = MEM + 0xC000u, CB = 0x037F1234u;
    SndDrvInfo inf = { SW, CB };
    // the channel's fields at SNDExChannel's offsets
    {
        Rig r;
        r.d.info = &inf;
        SndDrvChannel &c = r.d.st.ch[5];
        c.type = 1; c.envStatus = 3; c.flags = SNDC_ACTIVE | SNDC_AUTOSWEEP; c.sync = SNDS_TIMER | SNDS_PAN;
        c.panRange = 0x7F; c.rootKey = 61; c.userDecay2 = -3; c.midiKey = 62; c.velocity = 100; c.initPan = -5; c.userPan = 7;
        c.userDecay = -9; c.userPitch = -300; c.envAtten = -92544; c.sweepCounter = 0x1234; c.sweepLength = 0x5678;
        c.envAttack = 0x11; c.envSustain = 0x22; c.envDecay = 0x3344; c.envRelease = 0x5566; c.prio = 0x40; c.pan = 0x41;
        c.volume = 0x1FF; c.timer = 0xFC00; c.lfo.target = 1; c.lfo.speed = 16; c.lfo.depth = 3; c.lfo.range = 1;
        c.lfo.delay = 0x99; c.lfoDelayCounter = 0x12; c.lfoCounter = 0x3456; c.sweepPitch = -64; c.length = -1;
        c.waveFormat = 2; c.waveLoop = 1; c.waveRate = 32000; c.waveTimer = 0x20C; c.waveLoopStart = 5; c.waveLoopLen = 300;
        c.data = 0x02345678u; c.cbTrack = 9; c.next = 12;
        uint32_t w[21];
        r.d.chImage(5, w);
        const uint8_t *b = (const uint8_t *)w;
        auto h = [&](int o) { return (uint32_t)(b[o] | b[o + 1] << 8); };
        CHECK_EQ_U32(b[0], 5); CHECK_EQ_U32(b[1], 1); CHECK_EQ_U32(b[2], 3);
        CHECK_EQ_U32(b[3], 1u | 4u | (SNDS_TIMER | SNDS_PAN) << 3);               // active:1 start:1 auto_sweep:1 sync:5
        CHECK_EQ_U32(b[4], 0x7F); CHECK_EQ_U32(b[5], 61); CHECK_EQ_U32(h(6), 0xFFFD);
        CHECK_EQ_U32(b[8], 62); CHECK_EQ_U32(b[9], 100); CHECK_EQ_U32(b[10], 0xFB); CHECK_EQ_U32(b[11], 7);
        CHECK_EQ_U32(h(12), 0xFFF7); CHECK_EQ_U32(h(14), (uint32_t)(uint16_t)-300);
        CHECK_EQ_U32(w[4], (uint32_t)-92544); CHECK_EQ_U32(w[5], 0x1234); CHECK_EQ_U32(w[6], 0x5678);
        CHECK_EQ_U32(b[28], 0x11); CHECK_EQ_U32(b[29], 0x22); CHECK_EQ_U32(h(30), 0x3344); CHECK_EQ_U32(h(32), 0x5566);
        CHECK_EQ_U32(b[34], 0x40); CHECK_EQ_U32(b[35], 0x41); CHECK_EQ_U32(h(36), 0x1FF); CHECK_EQ_U32(h(38), 0xFC00);
        CHECK_EQ_U32(w[10], 1u | 16u << 8 | 3u << 16 | 1u << 24); CHECK_EQ_U32(h(44), 0x99);
        CHECK_EQ_U32(h(46), 0x12); CHECK_EQ_U32(h(48), 0x3456); CHECK_EQ_U32(h(50), 0xFFC0); CHECK_EQ_U32(w[13], 0xFFFFFFFFu);
        CHECK_EQ_U32(w[14], 2u | 1u << 8 | 32000u << 16); CHECK_EQ_U32(w[15], 0x20Cu | 5u << 16); CHECK_EQ_U32(w[16], 300);
        CHECK_EQ_U32(w[17], 0x02345678u);
        CHECK_EQ_U32(w[18], CB); CHECK_EQ_U32(w[19], SW + 0x780u + 9u * 0x40u); CHECK_EQ_U32(w[20], SW + 12u * 0x54u);
        c.cbTrack = 0xFF; c.next = 0xFF; // freed: no callback, no data; the end of a list
        r.d.chImage(5, w);
        CHECK_EQ_U32(w[18], 0); CHECK_EQ_U32(w[19], 0); CHECK_EQ_U32(w[20], 0);
    }
    // the block after a note, a lock, an alarm's set-up
    {
        Rig r;
        r.d.info = &inf;
        for (uint32_t i = 0; i < 0x11E0u; i += 4) r.f.wr32(DST + i, 0xA5A5A5A5u);
        for (uint32_t k = 0; k < 8; k++)
            for (uint32_t i = 0x10u; i < 0x40u; i += 4) r.f.wr32(SW + 0xF80u + k * 0x40u + i, 0x5A000000u | k << 8 | i);
        r.f.wr32(SW + 0xF80u + 2u * 0x40u, 0x77660000u); // (the head word's two bytes after enable and id)
        strict_seq(r, nullptr, 0);
        r.tick(2);
        int ch = find_on(r.f);
        CHECK(ch >= 0);
        if (ch < 0) return;
        r.run(26, 1u << 14, 0);     // LOCK_CHANNEL 14
        r.run(18, 2, 100, 50, 7);   // SETUP_ALARM 2: tick 100, period 50, id 7
        r.run(33, DST);
        CHECK_EQ_U32(r.d.st.fail, 0);
        const SndDrvChannel &c = r.d.st.ch[ch];
        CHECK(c.cbTrack < 32);
        uint32_t cb = DST + (uint32_t)ch * 0x54u;
        CHECK_EQ_U32(r.f.rd8(cb), (uint32_t)ch);
        CHECK_EQ_U32(r.f.rd8(cb + 1), 1);                               // PSG
        CHECK_EQ_U32(r.f.rd8(cb + 3) & 1u, 1);                          // active
        CHECK_EQ_U32(rd32m(r.f, cb + 0x48), CB);
        CHECK_EQ_U32(rd32m(r.f, cb + 0x4C), SW + 0x780u + c.cbTrack * 0x40u);
        for (int i = 0; i < 16; i++) {
            CHECK_EQ_U32(r.f.rd8(DST + (uint32_t)i * 0x54u), (uint32_t)i);
            if (i != ch) CHECK_EQ_U32(rd32m(r.f, DST + (uint32_t)i * 0x54u + 0x48u), 0);
        }
        CHECK(!memcmp(r.f.at(DST + 0x540u), r.d.st.ply, 16 * 0x24));
        const SndDrvTrack &t = r.d.st.trk[c.cbTrack];
        CHECK(!memcmp(r.f.at(DST + 0x780u + c.cbTrack * 0x40u), &t, 0x3C));
        CHECK_EQ_U32(rd32m(r.f, DST + 0x780u + c.cbTrack * 0x40u + 0x3Cu), SW + (uint32_t)ch * 0x54u);
        uint32_t al = DST + 0xF80u + 2u * 0x40u;
        CHECK_EQ_U32(rd32m(r.f, al), 0x77660000u | 7u << 8);              // enable 0 (set up, not started), id 7
        CHECK_EQ_U32(rd32m(r.f, al + 4), 100); CHECK_EQ_U32(rd32m(r.f, al + 8), 0);
        CHECK_EQ_U32(rd32m(r.f, al + 12), 50); CHECK_EQ_U32(rd32m(r.f, al + 16), 0);
        for (uint32_t i = 0x14u; i < 0x40u; i += 4) CHECK_EQ_U32(rd32m(r.f, al + i), 0x5A000200u | i); // (the machine's)
        for (int i = 0; i < 16; i++) CHECK_EQ_U32(rd32m(r.f, DST + 0x1180u + 4u * (uint32_t)i), r.f.cnt(i));
        CHECK_EQ_U32(rd32m(r.f, DST + 0x11C0u), SW);
        CHECK_EQ_U32(rd32m(r.f, DST + 0x11C4u), 1u << 14);
        for (uint32_t i = 0x11C8u; i < 0x11E0u; i += 4) CHECK_EQ_U32(rd32m(r.f, DST + i), 0xA5A5A5A5u); // (padding)
        // the whole image (SndDrv::workImage) is the block's first 0x1180 bytes
        static uint32_t img[0x1180 / 4];
        r.d.workImage(img);
        CHECK(!memcmp(img, r.f.at(DST), 0x1180));
        // not answered: mirroring a list the real driver answers; a block not aligned or not in main RAM
        r.f.wr32(DST, 0xA5A5A5A5u);
        r.d.st.quiet = 1;
        r.run(33, DST);
        CHECK_EQ_U32(rd32m(r.f, DST), 0xA5A5A5A5u);
        CHECK_EQ_U32(r.d.st.fail, 0);
        r.d.st.quiet = 0;
    }
    { Rig r; r.d.info = &inf; r.run(33, MEM + 2); CHECK_EQ_U32(r.d.st.fail, SNDF_PARAM); }
    { Rig r; r.d.info = &inf; r.run(33, 0x03800000u); CHECK_EQ_U32(r.d.st.fail, SNDF_PARAM); }
    { Rig r; r.d.info = &inf; r.run(33, 0x02400000u - 0x11C4u); CHECK_EQ_U32(r.d.st.fail, SNDF_PARAM); }
    { SndDrvInfo none = { 0, CB }; Rig r; r.d.info = &none; r.run(33, MEM); CHECK_EQ_U32(r.d.st.fail, SNDF_CMD); }
}

/* (sound/r4) sndInfoScan on hand-made code in the SDK's forms (addresses made up): SND_CommandProc's case 33 inline
 * or as a call, MI_CpuCopy32, SND_GetChannelControl, SND_GetLockedChannel (both forms), SND_AlarmInit,
 * SND_SetupAlarm, the sequencer's channel callback and SND_AllocExChannel; then one thing changed at a time */
struct Img { uint32_t base; uint32_t w[0x800]; };
uint32_t img_rd(void *ctx, uint32_t a) {
    Img *k = (Img *)ctx;
    uint32_t i = (a - k->base) >> 2;
    return i < 0x800 ? k->w[i] : 0;
}
struct InfoCode {
    Img m;
    static const uint32_t B = 0x037F8000u, W = 0x03807D18u, WEAK = 0x03807CF0u, LOCK = 0x03807CF4u;
    static const uint32_t CMD = B + 0x100u, CASE = B + 0x400u, FN = B + 0x500u, COPY = B + 0x800u, CTRL = B + 0x830u,
                          LCK = B + 0x840u, AINIT = B + 0x900u, ASET = B + 0x940u, CB = B + 0xA00u, ALLOC = B + 0xB00u,
                          SEQ = B + 0xC00u, FREE = B + 0xD00u, SETUP = B + 0xE00u;
    void at(uint32_t a, uint32_t v) { m.w[(a - B) >> 2] = v; }
    uint32_t get(uint32_t a) { return m.w[(a - B) >> 2]; }
    static uint32_t bl(uint32_t from, uint32_t to) { return 0xEB000000u | (((to - from - 8u) >> 2) & 0xFFFFFFu); }
    static uint32_t b(uint32_t from, uint32_t to, uint32_t cond = 0xEA000000u) { return cond | (((to - from - 8u) >> 2) & 0xFFFFFFu); }
    // ldr rX, [pc, #lit - (a + 8)]
    void ldr(uint32_t a, uint32_t r, uint32_t lit, uint32_t v) { at(a, 0xE59F0000u | r << 12 | (lit - a - 8u)); at(lit, v); }
    // the handler's body at c (destination in r5, the loop in r6), its literal at pool
    void body(uint32_t c, uint32_t pool) {
        ldr(c, 0, pool, W);
        at(c + 4, 0xE1A01005u); at(c + 8, 0xE3A02D46u); at(c + 12, bl(c + 12, COPY));
        ldr(c + 16, 0, pool, W);
        at(c + 20, 0xE2851A01u); at(c + 24, 0xE58101C0u);
        at(c + 28, 0xE3A06000u); at(c + 32, 0xE1A00006u); at(c + 36, bl(c + 36, CTRL));
        at(c + 40, 0xE0851106u); at(c + 44, 0xE2811A01u); at(c + 48, 0xE5810180u); at(c + 52, 0xE2866001u);
        at(c + 56, 0xE3560010u); at(c + 60, 0xBAFFFFF7u); at(c + 64, 0xE3A00000u); at(c + 68, bl(c + 68, LCK));
        at(c + 72, 0xE2851A01u); at(c + 76, 0xE58101C4u);
    }
    void build(bool call, bool lockB) {
        memset(&m, 0, sizeof(m));
        m.base = B;
        // SND_CommandProc: cmp r0, #0x21; addls pc, pc, r0, lsl #2; b default; b case 0 .. case 33
        at(CMD, 0xE3500021u); at(CMD + 4, 0x908FF100u); at(CMD + 8, b(CMD + 8, CMD + 0x200u));
        for (uint32_t i = 0; i < 34; i++) at(CMD + 12u + 4u * i, b(CMD + 12u + 4u * i, i == 33 ? CASE : CMD + 0x200u));
        if (!call) { at(CASE, 0xE59D5024u); body(CASE + 4, CASE + 0x60u); }
        else {
            at(CASE, 0xE59D0024u); at(CASE + 4, bl(CASE + 4, FN)); at(CASE + 8, b(CASE + 8, CMD + 0x200u));
            at(FN, 0xE92D4070u); at(FN + 4, 0xE24DD004u); at(FN + 8, 0xE1A05000u); body(FN + 12, FN + 0x80u);
        }
        static const uint32_t copy[6] = { 0xE081C002u, 0xE151000Cu, 0xB8B00004u, 0xB8A10004u, 0xBAFFFFFBu, 0xE12FFF1Eu };
        for (uint32_t i = 0; i < 6; i++) at(COPY + 4u * i, copy[i]);
        static const uint32_t ctrl[4] = { 0xE1A00200u, 0xE2800301u, 0xE5900400u, 0xE12FFF1Eu };
        for (uint32_t i = 0; i < 4; i++) at(CTRL + 4u * i, ctrl[i]);
        at(LCK, lockB ? 0xE3100001u : 0xE2100001u);
        ldr(LCK + 4, 0, LCK + 0x18u, WEAK);
        at(LCK + 4, (get(LCK + 4) & 0x0FFFFFFFu) | 0x10000000u);       // ldrne
        at(LCK + 8, 0x15900000u);
        ldr(LCK + 12, 0, LCK + 0x1Cu, lockB ? WEAK : LOCK);
        at(LCK + 12, get(LCK + 12) & 0x0FFFFFFFu);                      // ldreq
        at(LCK + 16, lockB ? 0x05900004u : 0x05900000u);
        at(LCK + 20, 0xE12FFF1Eu);
        // SND_AlarmInit
        ldr(AINIT, 1, AINIT + 0x30u, W);
        static const uint32_t ai[9] = { 0xE3A03000u, 0xE1A02003u, 0xE0810303u, 0xE5C02F80u, 0xE2833001u, 0xE5C02F81u,
                                        0xE3530008u, 0xBAFFFFF9u, 0xE12FFF1Eu };
        for (uint32_t i = 0; i < 9; i++) at(AINIT + 4u + 4u * i, ai[i]);
        // SND_SetupAlarm
        at(ASET, 0xE92D41F0u);
        ldr(ASET + 4, 14, ASET + 0x60u, W + 0xF80u);
        static const uint32_t as[17] = { 0xE59D4018u, 0xE7DEC300u, 0xE1A07001u, 0xE1A06002u, 0xE1A05003u, 0xE35C0000u,
                                         0xE08E8300u, 0x0A000003u, 0xE2880014u, 0, 0xE3A00000u, 0xE5C80000u, 0xE5887004u,
                                         0xE5886008u, 0xE588500Cu, 0xE59D001Cu, 0xE5884010u };
        for (uint32_t i = 0; i < 17; i++) at(ASET + 8u + 4u * i, as[i]);
        at(ASET + 8u + 4u * 9u, bl(ASET + 8u + 4u * 9u, FREE));
        at(ASET + 8u + 4u * 17u, 0xE5C80001u);
        // the sequencer's callback
        static const uint32_t cb[14] = { 0xE92D4070u, 0xE1A06000u, 0xE1A05002u, 0xE3510001u, 0x1A000003u, 0xE3A00000u,
                                         0xE5C60022u, 0xE1A00006u, 0, 0xE595003Cu, 0xE1500006u, 0x05960050u, 0x0585003Cu,
                                         0x08BD8070u };
        for (uint32_t i = 0; i < 14; i++) at(CB + 4u * i, cb[i]);
        at(CB + 32, bl(CB + 32, FREE));
        // SND_AllocExChannel stores the callback and its data
        at(ALLOC, 0xE92D4FF0u); at(ALLOC + 0x40u, 0xE5843048u); at(ALLOC + 0x44u, 0xE584104Cu);
        // the note-on: ldr r3, =cb; str r5, [sp]; bl SND_AllocExChannel
        ldr(SEQ, 3, SEQ + 0x40u, CB);
        at(SEQ + 4, 0xE58D5000u); at(SEQ + 8, bl(SEQ + 8, ALLOC));
        at(FREE, 0xE12FFF1Eu);
    }
    bool scan(uint32_t *w, uint32_t *c) { return sndInfoScan(img_rd, &m, CMD, SEQ, B, B + 0x2000u, WEAK, LOCK, w, c); }
};
const uint32_t InfoCode::B, InfoCode::W, InfoCode::WEAK, InfoCode::LOCK, InfoCode::CMD, InfoCode::CASE, InfoCode::FN,
    InfoCode::COPY, InfoCode::CTRL, InfoCode::LCK, InfoCode::AINIT, InfoCode::ASET, InfoCode::CB, InfoCode::ALLOC,
    InfoCode::SEQ, InfoCode::FREE, InfoCode::SETUP;

void test_info_scan() {
    static InfoCode k;
    uint32_t w = 0, c = 0;
    for (int form = 0; form < 4; form++) {
        k.build(form & 1, form >> 1 & 1);
        w = c = 0;
        CHECK(k.scan(&w, &c));
        CHECK_EQ_U32(w, InfoCode::W);
        CHECK_EQ_U32(c, InfoCode::CB);
    }
    // one change at a time: each refused
    struct Change { uint32_t a, v; } ch[] = {
        { InfoCode::CASE + 4 + 8, 0xE3A02D45u },          // mov r2, #0x1140: another size
        { InfoCode::CASE + 4 + 24, 0xE58101C8u },         // the address at +0x11C8
        { InfoCode::CASE + 4 + 48, 0xE5810184u },         // the channel words at +0x1184
        { InfoCode::CASE + 4 + 56, 0xE356000Fu },         // 15 channels
        { InfoCode::CASE + 4 + 76, 0xE58101C0u },         // the lock mask over the address
        { InfoCode::CASE + 4 + 64, 0xE3A00001u },         // SND_GetLockedChannel(1): the weak one
        { InfoCode::COPY + 8, 0xB8B00008u },              // not the word copy
        { InfoCode::CTRL + 8, 0xE5900404u },              // SOUNDxSAD, not SOUNDxCNT
        { InfoCode::LCK + 8, 0x15900004u },               // another variable
        { InfoCode::AINIT + 4 + 12, 0xE5C02F00u },        // the alarms at +0xF00
        { InfoCode::AINIT + 4 + 24, 0xE3530010u },        // 16 alarms
        { InfoCode::ASET + 8 + 4 * 12, 0xE5887008u },     // the tick at +8
        { InfoCode::ASET + 8 + 4 * 8, 0xE2880018u },      // the OSAlarm at +0x18
        { InfoCode::CB + 24, 0xE5C60023u },               // prio at +0x23
        { InfoCode::CB + 36, 0xE5950038u },               // channel_list at +0x38
        { InfoCode::CB + 44, 0x05960054u },               // nextLink at +0x54
        { InfoCode::CB + 12, 0xE3510000u },               // cmp r1, #0: the drop, not the finish
        { InfoCode::ALLOC + 0x40u, 0xE5843044u },         // the callback at +0x44
        { InfoCode::SEQ + 8, 0xE1A00000u },               // no call after the load
        { InfoCode::CMD, 0xE3500020u },                   // ids 0-32
    };
    for (size_t i = 0; i < sizeof(ch) / sizeof(ch[0]); i++) {
        k.build(false, false);
        k.at(ch[i].a, ch[i].v);
        w = c = 1;
        CHECK(!k.scan(&w, &c));
    }
    // the lock variables not the ones sndScanDriver found; SNDi_Work's two literals apart; two callbacks
    k.build(false, true);
    CHECK(!sndInfoScan(img_rd, &k.m, InfoCode::CMD, InfoCode::SEQ, InfoCode::B, InfoCode::B + 0x2000u, InfoCode::WEAK,
                       InfoCode::WEAK + 8u, &w, &c));
    k.build(false, false);
    k.at(InfoCode::CASE + 0x60u + 4u, InfoCode::W + 4u);
    k.at(InfoCode::CASE + 4 + 16, 0xE59F0000u | (InfoCode::CASE + 0x64u - InfoCode::CASE - 4u - 16u - 8u));
    CHECK(!k.scan(&w, &c));
    k.build(true, false);
    for (uint32_t i = 0; i < 14; i++) k.at(InfoCode::CB + 0x80u + 4u * i, k.get(InfoCode::CB + 4u * i));
    k.at(InfoCode::CB + 0x80u + 32u, InfoCode::bl(InfoCode::CB + 0xA0u, InfoCode::FREE));
    k.ldr(InfoCode::SEQ + 0x80u, 3, InfoCode::SEQ + 0xC0u, InfoCode::CB + 0x80u);
    k.at(InfoCode::SEQ + 0x84u, InfoCode::bl(InfoCode::SEQ + 0x84u, InfoCode::ALLOC));
    CHECK(!k.scan(&w, &c));

    // The forms the seven games' drivers showed beyond the first three (each refused by the scan before them):
    // MI_CpuCopy32 with each transfer behind "blt +0; b +0" (Platinum's build)
    static const uint32_t copy2[10] = { 0xE081C002u, 0xE151000Cu, 0xBA000000u, 0xEA000000u, 0xE8B00004u, 0xBA000000u,
                                        0xEA000000u, 0xE8A10004u, 0xBAFFFFF7u, 0xE12FFF1Eu };
    k.build(false, false);
    for (uint32_t i = 0; i < 10; i++) k.at(InfoCode::COPY + 4u * i, copy2[i]);
    w = c = 0;
    CHECK(k.scan(&w, &c));
    CHECK_EQ_U32(c, InfoCode::CB);
    k.at(InfoCode::COPY + 16u, 0xE8B00008u);                       // (its load of r3: not the word copy)
    CHECK(!k.scan(&w, &c));
    // the 2007 note-on: the call 9 words after "ldr r3, =cb", the other arguments computed in between
    auto late_call = [&](uint32_t mid) {
        k.build(false, false);
        static const uint32_t args[8] = { 0xE1A00004u, 0xE58D5000u, 0xE1A01006u, 0xE0822001u, 0xE59D2010u, 0xE1A0C00Eu,
                                          0xE3A01000u, 0xE58D7004u };
        for (uint32_t i = 0; i < 8; i++) k.at(InfoCode::SEQ + 4u + 4u * i, i == 3 && mid ? mid : args[i]);
        k.at(InfoCode::SEQ + 36u, InfoCode::bl(InfoCode::SEQ + 36u, InfoCode::ALLOC));
        w = c = 0;
        return k.scan(&w, &c);
    };
    CHECK(late_call(0));
    CHECK_EQ_U32(c, InfoCode::CB);
    CHECK(!late_call(0xE3A03000u));                                 // mov r3, #0 on the way: not the callback
    CHECK(!late_call(0xE5913000u));                                 // ldr r3, [r1]
    CHECK(!late_call(0x1A000000u));                                 // a branch on the way
    k.build(false, false);                                          // the call 13 words after: too far
    for (uint32_t i = 1; i <= 12; i++) k.at(InfoCode::SEQ + 4u * i, 0xE1A00000u);
    k.at(InfoCode::SEQ + 52u, InfoCode::bl(InfoCode::SEQ + 52u, InfoCode::ALLOC));
    CHECK(!k.scan(&w, &c));
    // the 2007 SND_AllocExChannel: the stores 0x130 bytes in (the window is 0x200)
    k.build(false, false);
    k.at(InfoCode::ALLOC + 0x40u, 0); k.at(InfoCode::ALLOC + 0x44u, 0);
    k.at(InfoCode::ALLOC + 0x130u, 0xE5843048u); k.at(InfoCode::ALLOC + 0x134u, 0xE584104Cu);
    w = c = 0;
    CHECK(k.scan(&w, &c));
    k.at(InfoCode::ALLOC + 0x130u, 0); k.at(InfoCode::ALLOC + 0x134u, 0);
    k.at(InfoCode::ALLOC + 0x200u, 0xE5843048u); k.at(InfoCode::ALLOC + 0x204u, 0xE584104Cu);
    CHECK(!k.scan(&w, &c));
    // 2005-2006: the stores in ExChannelSetup, which SND_AllocExChannel calls
    auto setup = [&](uint32_t at) {
        k.build(false, false);
        k.at(InfoCode::ALLOC + 0x40u, 0); k.at(InfoCode::ALLOC + 0x44u, 0);
        k.at(InfoCode::ALLOC + 0x60u, InfoCode::bl(InfoCode::ALLOC + 0x60u, InfoCode::SETUP));
        k.at(InfoCode::SETUP, 0xE92D4010u);
        k.at(InfoCode::SETUP + at, 0xE5803048u); k.at(InfoCode::SETUP + at + 4u, 0xE580104Cu);
        w = c = 0;
        return k.scan(&w, &c);
    };
    CHECK(setup(0x20u));
    CHECK_EQ_U32(c, InfoCode::CB);
    CHECK(!setup(0x80u));                                           // past the called function's first 0x80 bytes
}

void suite_run(void) {
    test_tables();
    test_commands();
    test_refused();
    test_psg_note();
    test_pcm_note_and_pitch();
    test_envelope_release();
    test_attack_decay_sustain();
    test_track_params();
    test_loop_call_jump_tie();
    test_open_track_and_stop();
    test_unseen_commands();
    test_alloc_and_lock();
    test_quiet();
    test_state_roundtrip();
    test_stop_seq_channels();
    test_random();
    test_dbsq0();
    test_lock_vars();
    test_tick_in();
    test_strict();
    test_look_masks();
    test_review_params();
    test_review_attack();
    test_review_refuse_early();
    test_review_budget();
    test_review_work();
    test_review_core();
    test_resume_core();
    test_resume_scan();
    test_driver_shape();
    test_strict_setup();
    test_driver_info();
    test_info_scan();
}
