/* snd_shadow (PC builds only; headless sndshadow=1): the shadow gate of the audible ARM7 SND HLE. The game's own
 * sound driver runs on the emulated ARM7 as always; a second driver, SndDrv (snd_drv.cpp), is fed the same command
 * lists and steps in lockstep with the real one's thread loop, and what the two do is compared at every iteration:
 *   - the SPU register writes (the taps in spu.cpp / spu.h: register, channel, mask, value), one for one, in order;
 *   - SNDSharedWork (finishCommandTag, player / channel / capture status, the sequence variables, tickCounter): the
 *     shadow writes a private copy, compared with the game's memory;
 *   - SND_CalcRandom's state (the same number of draws).
 * The real loop is found in the ARM7's memory (sndScanDriver, hle_arm7.cpp): the block at SND_SeqMain's entry is the
 * hook (jit.c nds_snd_hook_pc), r0 its doPeriodicProc. At hook N the shadow runs iteration N-1's second half
 * (SND_SeqMain, SND_ExChannelMain, SND_UpdateSharedWork, SND_CalcRandom) with the channel-active bits the real driver
 * read (the read taps), then iteration N's first half (SND_UpdateExChannel and the lists the ARM7 has taken from the
 * FIFO), and compares. Nothing here changes the emulated machine. */
#ifndef __arm__
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>
#include "../core.h"
#include "snd_drv.h"

extern "C" {
int nds_snd_shadow = 0;
uint32_t nds_snd_hook_pc __attribute__((weak));
void (*nds_snd_hook)(uint32_t r0) __attribute__((weak));
void (*nds_snd_tap_w)(int reg, int ch, uint32_t mask, uint32_t value) = nullptr;
void (*nds_snd_tap_r)(int reg, int ch, uint32_t value) = nullptr;
void (*nds_snd_tap_list)(void *core, uint32_t word) = nullptr;
}

namespace {

struct RegW { uint8_t reg, ch; uint32_t mask, value; };
struct RegR { uint8_t reg, ch; uint32_t value; };
enum { K_START, K_VOL, K_PAN, K_FORMAT, K_HOLD, K_SAD, K_TMR, K_PNT, K_LEN, K_MAIN, K_CAP, K_ORDER, K_EXTRA_REAL,
       K_EXTRA_HLE, K_WIDTH, K_TAG, K_PLAYERS, K_CHANNELS, K_CAPTURES, K_VARS, K_TICKS, K_RNG, K_READS, K_LOCK,
       K_INFO_CH, K_INFO_PLY, K_INFO_TRK, K_INFO_ALARM, K_INFO_CTRL, K_INFO_TAIL,
       K_IMG_CH, K_IMG_PLY, K_IMG_TRK, K_IMG_ALARM, K_COUNT };
const char *const k_names[K_COUNT] = { "cnt.start", "cnt.volume", "cnt.pan", "cnt.format", "cnt.hold", "sad", "tmr",
    "pnt", "len", "soundcnt", "capture", "order", "extra.real", "extra.hle", "width", "work.tag", "work.players",
    "work.channels", "work.captures", "work.vars", "work.ticks", "rng", "reads", "lock",
    "info.ch", "info.ply", "info.trk", "info.alarm", "info.ctrl", "info.tail",
    "image.ch", "image.ply", "image.trk", "image.alarm" };

struct Shadow final : SndPort {
    Core *core = nullptr;
    SndDrv drv;
    SndDrvStats stats;
    SndScan scan;
    bool started = false, first = true, prevPeriodic = false, noDriver = false, inShadow = false;
    bool seqNow = false; // SND_SHADOW_SEQ_NOW: SND_SeqMain replayed at its entry's hook (hook)
    uint32_t work = 0;
    uint8_t workBuf[0x280];
    uint32_t regCnt[16], regSad[16], regLen[16], capDad[2];
    uint16_t regTmr[16], regPnt[16], mainCnt, capLen[2];
    uint8_t capCnt[2];
    std::vector<RegW> real, mine;
    std::vector<RegR> reads;
    std::vector<uint32_t> lists;
    // snd-games: each list's commands as the ARM7 received it (SND_CommandProc's nodes: next, id, four arguments).
    // The ARM9 takes a finished list's nodes back into its free list as soon as finishCommandTag passes it, and
    // relinks them: read again at the hook, a list could run on into another one (Resident Evil, iteration 1,899: a
    // STOP_TIMER run twice; Rhythm Heaven, iteration 5,239: two CHANNEL_VOLUMEs and a STOP_TIMER twice)
    struct Node { uint32_t a, w[6]; };
    std::vector<std::vector<Node>> snaps;
    const std::vector<Node> *overlay = nullptr; // (the list SndDrv is reading)
    // the previous iteration's reads, as the real driver made them
    uint32_t r1[16], r2[16];
    uint16_t r1Have = 0, r1Used = 0;
    bool r2Have = false;
    uint8_t capRead[2];
    bool capHave = false;
    // results
    uint64_t iters = 0, badIters = 0, writesReal = 0, writesHle = 0, kind[K_COUNT] = {};
    uint32_t maxTmr = 0, maxVol = 0, printed = 0, firstBad = 0, alarmStarts = 0, alarmStops = 0, restarts = 0;
    uint32_t failWhy = 0, failInfo = 0, failIter = 0, infoReads = 0; // (infoReads: lists with READ_DRIVER_INFO)
    // (sound/r4) READ_DRIVER_INFO: SndDrv's block as it wrote it in this iteration's lists (address: word; the last
    // one a word got), compared with the game's memory after them; SNDi_Work's image against the real one each hook
    SndDrvInfo info = {};
    std::map<uint32_t, uint32_t> infoW;
    uint32_t infoBase = 0, infoEnd = 0;
    std::vector<uint32_t> infoBases;
    std::vector<RegR> tail;    // the SOUNDxCNT reads after SND_UpdateSharedWork's: SND_CommandProc's (READ_DRIVER_INFO)
    size_t tailPos = 0;
    uint64_t infoBlocks = 0, infoWords = 0, infoMachine = 0, infoCtrlTap = 0, infoCtrlNow = 0, imgIters = 0, imgBad = 0;
    uint32_t imgPrinted = 0;
    uint32_t frame() const;

    // ---- SndPort: guest data from the machine, SNDSharedWork from the copy, registers from the shadow file
    bool inWork(uint32_t a, uint32_t n) const { return work && a >= work && a + n <= work + 0x280u; }
    uint8_t rd8(uint32_t a) override { return inWork(a, 1) ? workBuf[a - work] : core->memory.read<uint8_t>(1, a); }
    uint16_t rd16(uint32_t a) override {
        if (inWork(a, 2)) { uint16_t v; memcpy(&v, workBuf + (a - work), 2); return v; }
        return core->memory.read<uint16_t>(1, a);
    }
    uint32_t rd32(uint32_t a) override {
        if (overlay)
            for (const Node &n : *overlay)
                if (a - n.a < 24u && !(a & 3u)) return n.w[(a - n.a) >> 2];
        if (inWork(a, 4)) { uint32_t v; memcpy(&v, workBuf + (a - work), 4); return v; }
        return core->memory.read<uint32_t>(1, a);
    }
    void wr16(uint32_t a, uint16_t v) override { if (inWork(a, 2)) memcpy(workBuf + (a - work), &v, 2); }
    void wr32(uint32_t a, uint32_t v) override { if (inWork(a, 4)) memcpy(workBuf + (a - work), &v, 4); }
    void infoWrite(uint32_t a, const uint32_t *w, uint32_t n) override {
        if (a != infoEnd) { infoBase = a; infoBases.push_back(a); infoBlocks++; }
        for (uint32_t i = 0; i < n; i++) infoW[a + 4u * i] = w[i];
        infoEnd = a + 4u * n;
    }
    // SND_GetChannelControl: the bits SndDrv's register writes left (the SPU's writable ones), and the busy bit the
    // real driver read (its SND_CommandProc's reads, after SND_UpdateSharedWork's: tail), else the SPU's now
    uint32_t chanCtrl(int ch) override {
        uint32_t busy;
        if (ch == 0) // (the next run of 16 reads, channels 0-15 in order: READ_DRIVER_INFO's)
            for (bool run = false; !run && tailPos + 16 <= tail.size(); tailPos += run ? 0 : 1) {
                run = true;
                for (size_t i = 0; i < 16 && run; i++) run = tail[tailPos + i].ch == i;
            }
        if (tailPos < tail.size() && tail[tailPos].ch == ch) { busy = tail[tailPos++].value; infoCtrlTap++; }
        else { busy = core->spu.readSoundCnt(ch); infoCtrlNow++; }
        return (regCnt[ch] & 0x7F7F837Fu) | (busy & 0x80000000u);
    }
    uint32_t reg32(uint32_t a) const { // the aligned word at a
        if (a >= 0x04000400u && a < 0x04000500u) {
            uint32_t c = (a >> 4) & 15u;
            switch (a & 0xCu) {
            case 0: return regCnt[c];
            case 4: return regSad[c];
            case 8: return regTmr[c] | (uint32_t)regPnt[c] << 16;
            default: return regLen[c];
            }
        }
        if (a == 0x04000500u) return mainCnt;
        if (a == 0x04000508u) return capCnt[0] | (uint32_t)capCnt[1] << 8;
        return 0;
    }
    uint32_t ioRead(uint32_t a, int size) override {
        uint32_t v = reg32(a & ~3u) >> (8 * (a & 3u));
        return size == 1 ? v & 0xFFu : size == 2 ? v & 0xFFFFu : v;
    }
    void ioWrite(uint32_t a, int size, uint32_t v) override {
        uint32_t sh = 8 * (a & 3u), mask = (size == 1 ? 0xFFu : size == 2 ? 0xFFFFu : 0xFFFFFFFFu) << sh;
        v = (v << sh) & mask;
        RegW w = { 0xFF, 0, mask, v };
        if (a >= 0x04000400u && a < 0x04000500u) {
            uint32_t c = (a >> 4) & 15u;
            w.ch = (uint8_t)c;
            switch (a & 0xCu) {
            case 0: w.reg = 0; regCnt[c] = (regCnt[c] & ~mask) | v; break;
            case 4: w.reg = 1; regSad[c] = (regSad[c] & ~mask) | v; break;
            case 8:
                if (a & 2u) { w.reg = 3; w.mask >>= 16; w.value >>= 16; regPnt[c] = (uint16_t)((regPnt[c] & ~w.mask) | w.value); }
                else { w.reg = 2; regTmr[c] = (uint16_t)((regTmr[c] & ~mask) | v); }
                break;
            default: w.reg = 4; regLen[c] = (regLen[c] & ~mask) | v; break;
            }
        }
        else if ((a & ~3u) == 0x04000500u) { w.reg = 5; mainCnt = (uint16_t)((mainCnt & ~mask) | v); }
        else if ((a & ~3u) == 0x04000508u) { // SNDCAP0CNT / SNDCAP1CNT: one tap a byte, as Spu::writeSndCapCnt
            for (uint32_t u = 0; u < 2; u++)
                if (mask >> (8 * u) & 0xFFu) {
                    RegW b = { 6, (uint8_t)u, 0xFFu, (v >> (8 * u)) & 0xFFu };
                    capCnt[u] = (uint8_t)b.value;
                    mine.push_back(b);
                }
            return;
        }
        else if ((a & ~0xFu) == 0x04000510u) {
            uint32_t u = (a >> 3) & 1u;
            w.ch = (uint8_t)u;
            if (a & 4u) { w.reg = 8; capLen[u] = (uint16_t)v; }
            else { w.reg = 7; capDad[u] = v; }
        }
        mine.push_back(w);
    }
    bool phaseOnly = false, phaseHave = false; // nds_snd_phase_begin
    uint32_t phaseLag = 0;                      // SND_PHASE_LAG: cycles after the real driver's SND_SeqMain entry
    uint32_t phaseAt = 0;
    bool front = false; // SND_UpdateExChannel / SND_CommandProc's part: the machine's registers as they are now
    bool chanActive(int ch, int site) override {
        if (front) return (core->spu.readSoundCnt(ch) & 0x80000000u) != 0;
        if (site == 0) {
            if (r1Have >> ch & 1u) { r1Used |= (uint16_t)(1u << ch); return (r1[ch] & 0x80000000u) != 0; }
            kind[K_READS]++;
            return (core->spu.readSoundCnt(ch) & 0x80000000u) != 0;
        }
        return ((r2Have ? r2[ch] : core->spu.readSoundCnt(ch)) & 0x80000000u) != 0;
    }
    bool capActive(int unit) override { return ((capHave && !front ? capRead[unit] : core->spu.readSndCapCnt(unit)) & 0x80u) != 0; }
    void alarmStart(int, uint32_t, uint32_t, uint8_t) override { alarmStarts++; }
    void alarmStop(int) override { alarmStops++; }
    void intervalRestart() override { restarts++; }

    void start(uint32_t workAddr);
    void splitReads();
    void compareWrites();
    void compareWork();
    void compareInfo();
    void compareImage();
    void hook(uint32_t r0);
    void note(int k) { kind[k]++; }
};

Shadow *g_sh;

uint32_t Shadow::frame() const { return core ? core->gpu.readVCount() : 0; } // (the line: the report says "line")

void Shadow::start(uint32_t workAddr) {
    memset(&stats, 0, sizeof(stats));
    drv.port = this;
    drv.stats = &stats;
    drv.reset(scan.dbsq0);
    info.work = scan.infoWork;
    info.seqCallback = scan.infoCallback;
    drv.info = info.work ? &info : nullptr;
    work = workAddr;
    for (uint32_t i = 0; i < 0x280u; i++) workBuf[i] = core->memory.read<uint8_t>(1, workAddr + i);
    inShadow = true; // (no read taps for the seeding)
    for (int c = 0; c < 16; c++) {
        regCnt[c] = core->spu.readSoundCnt(c);
        regSad[c] = regLen[c] = 0; // (write-only: the driver never reads them)
        regTmr[c] = regPnt[c] = 0;
    }
    mainCnt = core->spu.readMainSoundCnt();
    capCnt[0] = core->spu.readSndCapCnt(0);
    capCnt[1] = core->spu.readSndCapCnt(1);
    inShadow = false;
    started = true;
    first = true;
    real.clear();
    mine.clear();
    reads.clear();
    if (&nds_snd_hook_pc) nds_snd_hook_pc = scan.seqMain;
}

// The reads since the last hook: SND_ExChannelMain's (ascending channels), then SND_UpdateSharedWork's 16 and the two
// capture units'. Everything after the first capture read belongs to the next iteration's first half.
void Shadow::splitReads() {
    r1Have = r1Used = 0;
    r2Have = capHave = false;
    size_t k = 0;
    while (k < reads.size() && reads[k].reg != 1) k++;
    if (k < reads.size() && k >= 16) {
        r2Have = true;
        for (int c = 0; c < 16; c++) {
            const RegR &r = reads[k - 16 + (size_t)c];
            if (r.ch != c) r2Have = false;
            r2[c] = r.value;
        }
        capRead[0] = (uint8_t)reads[k].value;
        capRead[1] = k + 1 < reads.size() && reads[k + 1].reg == 1 ? (uint8_t)reads[k + 1].value : capRead[0];
        capHave = r2Have;
    }
    size_t n1 = r2Have ? k - 16 : (k < reads.size() ? k : reads.size());
    for (size_t i = 0; i < n1; i++)
        if (reads[i].reg == 0 && !(r1Have >> reads[i].ch & 1u)) { r1[reads[i].ch] = reads[i].value; r1Have |= (uint16_t)(1u << reads[i].ch); }
    // (sound/r4) after the capture reads: this iteration's SND_CommandProc's (READ_DRIVER_INFO's 16)
    tail.clear();
    tailPos = 0;
    if (capHave)
        for (size_t i = k + 1; i < reads.size(); i++)
            if (reads[i].reg == 0) tail.push_back(reads[i]);
    reads.clear();
}

void Shadow::compareWrites() {
    writesReal += real.size();
    writesHle += mine.size();
    size_t n = real.size() < mine.size() ? real.size() : mine.size();
    bool bad = false;
    auto show = [&](const char *what, size_t i) {
        if (printed >= 40) return;
        printed++;
        printf("snd_shadow: iter %llu line %u #%zu %s:", (unsigned long long)iters, frame(), i, what);
        if (i < real.size()) printf(" real r%u ch%u m%08x v%08x", real[i].reg, real[i].ch, real[i].mask, real[i].value);
        if (i < mine.size()) printf(" hle r%u ch%u m%08x v%08x", mine[i].reg, mine[i].ch, mine[i].mask, mine[i].value);
        printf(" (writes real %zu hle %zu)\n", real.size(), mine.size());
    };
    for (size_t i = 0; i < n; i++) {
        const RegW &a = real[i], &b = mine[i];
        if (a.reg == b.reg && a.ch == b.ch && a.mask == b.mask && a.value == b.value) continue;
        bad = true;
        if (a.reg != b.reg || a.ch != b.ch) { note(K_ORDER); show("order", i); break; }
        if (a.mask != b.mask) { note(K_WIDTH); show("width", i); continue; }
        uint32_t d = a.value ^ b.value;
        switch (a.reg) {
        case 0:
            if (d & 0x80000000u) note(K_START);
            if (d & 0x0000037Fu) {
                note(K_VOL);
                uint32_t x = a.value & 0x7Fu, y = b.value & 0x7Fu;
                if ((x > y ? x - y : y - x) > maxVol) maxVol = x > y ? x - y : y - x;
            }
            if (d & 0x007F0000u) note(K_PAN);
            if (d & 0x7F000000u) note(K_FORMAT);
            if (d & 0x00008000u) note(K_HOLD);
            break;
        case 1: note(K_SAD); break;
        case 2: {
            note(K_TMR);
            uint32_t x = a.value & 0xFFFFu, y = b.value & 0xFFFFu;
            if ((x > y ? x - y : y - x) > maxTmr) maxTmr = x > y ? x - y : y - x;
            break;
        }
        case 3: note(K_PNT); break;
        case 4: note(K_LEN); break;
        case 5: note(K_MAIN); break;
        default: note(K_CAP); break;
        }
        show("value", i);
    }
    if (real.size() > n) { kind[K_EXTRA_REAL] += real.size() - n; bad = true; show("extra.real", n); }
    if (mine.size() > n) { kind[K_EXTRA_HLE] += mine.size() - n; bad = true; show("extra.hle", n); }
    if (bad) { if (!badIters) firstBad = (uint32_t)iters; badIters++; }
    real.clear();
    mine.clear();
}

void Shadow::compareWork() {
    uint8_t g[0x280];
    for (uint32_t i = 0; i < 0x280u; i++) g[i] = core->memory.read<uint8_t>(1, work + i);
    if (!memcmp(g, workBuf, 0x280)) return;
    auto diff = [&](uint32_t off, uint32_t n) { return memcmp(g + off, workBuf + off, n) != 0; };
    bool vars = diff(0x260, 0x20), ticks = false;
    for (uint32_t p = 0; p < 16; p++) {
        vars = vars || diff(0x20 + p * 0x24, 0x20);
        ticks = ticks || diff(0x20 + p * 0x24 + 0x20, 4);
    }
    if (diff(0, 4)) note(K_TAG);
    if (diff(4, 4)) note(K_PLAYERS);
    if (diff(8, 2)) note(K_CHANNELS);
    if (diff(10, 2)) note(K_CAPTURES);
    if (vars) note(K_VARS);
    if (ticks) note(K_TICKS);
    if (printed < 40) {
        printed++;
        uint32_t a[3], b[3];
        memcpy(a, g, 12);
        memcpy(b, workBuf, 12);
        printf("snd_shadow: iter %llu work: real tag %u players %04x ch/cap %08x, hle tag %u players %04x ch/cap %08x%s%s\n",
               (unsigned long long)iters, a[0], a[1], a[2], b[0], b[1], b[2], vars ? " vars" : "", ticks ? " ticks" : "");
    }
    // bytes 0x0C-0x1F are padding; the copy follows the game's memory from here (each difference is counted once)
    memcpy(workBuf, g, 0x280);
}

// (sound/r4) READ_DRIVER_INFO: every word SndDrv wrote in this iteration's lists against the game's memory (the real
// driver's copy, made in the same SND_CommandProc), by part of SNDDriverInfo. The alarms' OSAlarm words come from the
// machine on both sides (SndDrv::alarmImage reads them there): counted apart, not compared.
void Shadow::compareInfo() {
    if (infoW.empty()) return;
    for (const auto &e : infoW) {
        uint32_t base = 0;
        for (uint32_t b : infoBases) if (e.first >= b && e.first < b + SNDI_SIZE) base = b;
        uint32_t off = e.first - base;
        if (off >= SNDI_ALARM && off < SNDI_WORK && ((off - SNDI_ALARM) & 0x3Fu) >= 0x14u) { infoMachine++; continue; }
        infoWords++;
        uint32_t g = core->memory.read<uint32_t>(1, e.first);
        if (g == e.second) continue;
        int k = off < SNDI_PLY ? K_INFO_CH : off < SNDI_TRK ? K_INFO_PLY : off < SNDI_ALARM ? K_INFO_TRK :
                off < SNDI_WORK ? K_INFO_ALARM : off < SNDI_ADDR ? K_INFO_CTRL : K_INFO_TAIL;
        note(k);
        if (printed < 40) {
            printed++;
            printf("snd_shadow: iter %llu info +%04x (%s): real %08x hle %08x\n", (unsigned long long)iters, off, k_names[k], g, e.second);
        }
    }
    infoW.clear();
    infoBases.clear();
    infoEnd = 0;
}

// (sound/r4) SNDi_Work's image (SndDrv::workImage) against the real driver's, after the same SND_CommandProc
void Shadow::compareImage() {
    if (!info.work) return;
    static uint32_t img[SNDI_WORK / 4u];
    drv.workImage(img);
    imgIters++;
    bool bad = false;
    for (uint32_t i = 0; i < SNDI_WORK / 4u; i++) {
        uint32_t off = i * 4u;
        if (off >= SNDI_ALARM && ((off - SNDI_ALARM) & 0x3Fu) >= 0x14u) continue; // (the OSAlarm: the machine's)
        uint32_t g = core->memory.read<uint32_t>(1, info.work + off);
        if (g == img[i]) continue;
        bad = true;
        int k = off < SNDI_PLY ? K_IMG_CH : off < SNDI_TRK ? K_IMG_PLY : off < SNDI_ALARM ? K_IMG_TRK : K_IMG_ALARM;
        note(k);
        if (imgPrinted < 40) {
            imgPrinted++;
            printf("snd_shadow: iter %llu image +%04x (%s): real %08x hle %08x\n", (unsigned long long)iters, off, k_names[k], g, img[i]);
        }
    }
    if (bad) imgBad++;
}

void Shadow::hook(uint32_t r0) {
    if (!started) return;
    if (phaseOnly) { // (sndphase=1: only when the real driver's periodic iterations begin)
        if (r0) { phaseAt = core->globalCycles; phaseHave = true; }
        return;
    }
    inShadow = true;
    uint32_t seed = core->memory.read<uint32_t>(1, scan.seedAddr);
    if (!first) {
        splitReads();
        if (!seqNow) drv.seqMain(prevPeriodic);
        drv.exChannelMain(prevPeriodic);
        drv.updateSharedWork();
        drv.calcRandom();
        if (r1Have & ~r1Used) note(K_READS);
        if (drv.st.rng != seed) note(K_RNG);
    }
    else reads.clear();
    drv.st.rng = seed;
    front = true;
    drv.updateExChannel();
    // The lists SND_CommandProc ran in this iteration: the game's finishCommandTag says how many (a list the ARM7
    // took from the FIFO after that function's last look at its queue waits for the next iteration)
    uint32_t tagReal = core->memory.read<uint32_t>(1, work), tagMine, nRun;
    memcpy(&tagMine, workBuf, 4);
    nRun = tagReal - tagMine;
    if (nRun > lists.size()) nRun = (uint32_t)lists.size();
    for (size_t i = 0; i < nRun; i++) {
        overlay = &snaps[i];
        drv.commandList(lists[i]);
        overlay = nullptr;
        // READ_DRIVER_INFO (33): the real driver copies its work (SNDi_Work), the channels' SOUNDxCNT and the lock mask
        // to the ARM9's SNDDriverInfo and changes nothing of its own. (sound/r4) SndDrv writes the same block when the
        // driver's code gave its addresses (sndInfoScan): compareInfo, below. Else the shadow notes the first one and
        // goes on comparing the rest
        if (drv.st.fail == SNDF_CMD && drv.st.failInfo == 33u) {
            if (!failWhy) { failWhy = drv.st.fail; failInfo = drv.st.failInfo; failIter = (uint32_t)iters + 1u; }
            drv.st.fail = 0;
            drv.st.failInfo = 0;
            infoReads++;
        }
    }
    static int dbg = -1;
    if (dbg < 0) dbg = getenv("SND_SHADOW_DEBUG") != nullptr;
    if (dbg) printf("snd_shadow_dbg iter %llu r0=%u prev=%d lists=%zu real=%zu hle=%zu players=%08x\n", (unsigned long long)iters + 1, r0,
                    (int)prevPeriodic, lists.size(), real.size(), mine.size(), rd32(work + 4));
    lists.erase(lists.begin(), lists.begin() + nRun);
    snaps.erase(snaps.begin(), snaps.begin() + nRun);
    // the real driver's lock masks (sndScanDriver's two addresses: a handoff writes SndDrv's there)
    if (core->memory.read<uint32_t>(1, scan.lockAddr) != drv.st.lockMask ||
        core->memory.read<uint32_t>(1, scan.weakAddr) != drv.st.weakLockMask)
        note(K_LOCK);
    front = false;
    iters++;
    compareWrites();
    compareWork();
    compareInfo();
    compareImage();
    if (drv.st.fail && !failWhy) { failWhy = drv.st.fail; failInfo = drv.st.failInfo; failIter = (uint32_t)iters; }
    // SND_SHADOW_SEQ_NOW (snd-games): SND_SeqMain replayed here, as the real driver's starts, instead of at the next
    // hook with SND_ExChannelMain (one period later). It reads no register and writes none (what it changes in the
    // channels goes out in the next SND_UpdateExChannel), so only the game's memory it reads differs: a bank or a
    // sequence the ARM9 changes while the driver plays. The real driver reads during its SND_SeqMain, between the
    // two: Golden Sun: Dark Dawn clears a bank's wave-archive link after it (the default replay finds no wave for a
    // note the real driver started, and every channel choice after differs: 24,986 mismatches in 19,197
    // iterations; here 0), Platinum's walk changes one before it (default 0; here 158 from iteration 49,729)
    if (seqNow) {
        front = true;
        drv.seqMain(r0 != 0);
        front = false;
        if (drv.st.fail && !failWhy) { failWhy = drv.st.fail; failInfo = drv.st.failInfo; failIter = (uint32_t)iters + 1u; }
    }
    prevPeriodic = r0 != 0;
    first = false;
    inShadow = false;
}

void tapW(int reg, int ch, uint32_t mask, uint32_t value) {
    if (!g_sh || !g_sh->started || g_sh->inShadow || g_sh->phaseOnly) return;
    RegW w = { (uint8_t)reg, (uint8_t)ch, mask, value & mask };
    g_sh->real.push_back(w);
}
void tapR(int reg, int ch, uint32_t value) {
    if (!g_sh || !g_sh->started || g_sh->inShadow || g_sh->phaseOnly) return;
    RegR r = { (uint8_t)reg, (uint8_t)ch, value };
    g_sh->reads.push_back(r);
}
void tapHook(uint32_t r0) { if (g_sh) g_sh->hook(r0); }
void tapList(void *core, uint32_t word) {
    Shadow *s = g_sh;
    if (!s || (word & 0x1Fu) != 7u || !(word & 0x80000000u)) return;
    uint32_t list = (word & ~0x3Fu) >> 6;
    if (list < 0x02000000u || list >= 0x02400000u) return;
    s->core = (Core *)core;
    if (!s->started && !s->noDriver) {
        // SND_Init's list: SHARED_WORK
        uint32_t workAddr = 0, cur = list;
        for (int n = 0; cur && n < 256 && cur >= 0x02000000u && cur < 0x02400000u; n++) {
            if (s->core->memory.read<uint32_t>(1, cur + 4) == 29u) workAddr = s->core->memory.read<uint32_t>(1, cur + 8);
            cur = s->core->memory.read<uint32_t>(1, cur);
        }
        if (!workAddr) return;
        if (!sndScanDriver(s->core, &s->scan)) { s->noDriver = true; return; }
        s->start(workAddr);
    }
    if (s->started && !s->phaseOnly) {
        s->lists.push_back(list);
        std::vector<Shadow::Node> v;
        for (uint32_t cur = list, n = 0; cur && n < 256 && !(cur & 3u) && cur >= 0x02000000u && cur < 0x02400000u; n++) {
            Shadow::Node x;
            x.a = cur;
            for (uint32_t k = 0; k < 6; k++) x.w[k] = s->core->memory.read<uint32_t>(1, cur + 4u * k);
            v.push_back(x);
            cur = x.w[0];
        }
        s->snaps.push_back(std::move(v));
    }
}
// The cycles from now to the real driver's next periodic iteration (its last one + 174,592), or -1 when none was seen
int32_t phaseLeft() {
    Shadow *s = g_sh;
    if (!s || !s->phaseHave) return -1;
    uint32_t since = s->core->globalCycles - s->phaseAt, period = 2728u * 64u;
    return (int32_t)(period - (since + period - s->phaseLag % period) % period);
}

} // namespace

int32_t (*nds_snd_phase)(void) = nullptr;
// A test's switch (headless sndphase=1): the audible HLE's periodic iterations begin in phase with the real driver's
// (the calculator build has no such hook: there the HLE's first iteration comes one period after it engages, so its
// sequence ticks lie up to 5.33 ms off the real driver's; this switch takes that constant out of a PCM comparison)
extern "C" void nds_snd_phase_begin(void) {
    if (g_sh) return;
    g_sh = new Shadow();
    g_sh->phaseOnly = true;
    if (const char *lag = getenv("SND_PHASE_LAG")) g_sh->phaseLag = (uint32_t)strtoul(lag, nullptr, 0);
    nds_snd_tap_list = tapList;
    if (&nds_snd_hook) nds_snd_hook = tapHook;
    nds_snd_phase = phaseLeft;
}

extern "C" void nds_snd_shadow_begin(void) {
    if (g_sh) return;
    g_sh = new Shadow();
    nds_snd_tap_w = tapW;
    nds_snd_tap_r = tapR;
    nds_snd_tap_list = tapList;
    if (&nds_snd_hook) nds_snd_hook = tapHook;
    g_sh->seqNow = getenv("SND_SHADOW_SEQ_NOW") != nullptr;
}

// The gate's report: one "snd_shadow ..." line of totals, one of mismatches by kind, the census lines
extern "C" int nds_snd_shadow_report(void) {
    Shadow *s = g_sh;
    if (!s || s->phaseOnly) return -1;
    if (!s->started) {
        printf("snd_shadow driver=%s\n", s->noDriver ? "unrecognised" : "none");
        return s->noDriver ? 2 : 1;
    }
    uint64_t bad = 0;
    for (int k = 0; k < K_COUNT; k++) bad += s->kind[k];
    printf("snd_shadow driver=sdk hash=%08x dbsq0=%d iters=%llu periodic=%u wake=%u lists=%u writes_real=%llu writes_hle=%llu "
           "bad_iters=%llu first_bad=%u mismatches=%llu max_tmr=%u max_vol=%u fail=%u:%08x@%u\n",
           s->scan.hash, s->scan.dbsq0, (unsigned long long)s->iters, s->stats.iterPeriodic, s->stats.iterWake, s->stats.lists,
           (unsigned long long)s->writesReal, (unsigned long long)s->writesHle, (unsigned long long)s->badIters, s->firstBad,
           (unsigned long long)bad, s->maxTmr, s->maxVol, s->failWhy, s->failInfo, s->failIter);
    if (s->seqNow) printf("snd_shadow replay: SND_SeqMain at its entry (SND_SHADOW_SEQ_NOW)\n");
    if (s->infoReads) printf("snd_shadow read_driver_info lists=%u (not answered by SndDrv: compared past it)\n", s->infoReads);
    printf("snd_shadow info work=%08x callback=%08x blocks=%llu words=%llu machine_words=%llu ctrl_tap=%llu ctrl_now=%llu "
           "image_iters=%llu image_bad_iters=%llu\n", s->info.work, s->info.seqCallback, (unsigned long long)s->infoBlocks,
           (unsigned long long)s->infoWords, (unsigned long long)s->infoMachine, (unsigned long long)s->infoCtrlTap,
           (unsigned long long)s->infoCtrlNow, (unsigned long long)s->imgIters, (unsigned long long)s->imgBad);
    printf("snd_shadow kinds");
    for (int k = 0; k < K_COUNT; k++) if (s->kind[k]) printf(" %s=%llu", k_names[k], (unsigned long long)s->kind[k]);
    printf("\n");
    const SndDrvStats &t = s->stats;
    printf("snd_census cmd");
    for (int i = 0; i < 40; i++) if (t.cmd[i]) printf(" %d:%u", i, t.cmd[i]);
    uint32_t notes = 0;
    for (int i = 0; i < 128; i++) notes += t.op[i];
    printf("\nsnd_census seq notes:%u", notes);
    for (int i = 128; i < 256; i++) if (t.op[i]) printf(" %02x:%u", i, t.op[i]);
    printf("\nsnd_census notes on=%u tie=%u noinst=%u allocfail=%u steal=%u inst pcm=%u psg=%u noise=%u direct=%u dummy=%u other=%u "
           "wave pcm8=%u pcm16=%u adpcm=%u loop=%u lfo pitch=%u vol=%u pan=%u porta=%u sweep=%u envtrack=%u rand=%u var=%u "
           "condskip=%u seqticks=%u alarm start=%u stop=%u skiprestart=%u stepsmax=%u\n",
           t.noteOn, t.noteTie, t.noInst, t.allocFail, t.steal, t.inst[1], t.inst[2], t.inst[3], t.inst[4], t.inst[5], t.inst[0],
           t.waveFmt[0], t.waveFmt[1], t.waveFmt[2], t.waveLoop, t.lfo[0], t.lfo[1], t.lfo[2], t.porta, t.sweep, t.envTrack,
           t.randArg, t.varArg, t.skipCond, t.seqTicks, s->alarmStarts, s->alarmStops, s->restarts,
           s->drv.steps > s->drv.stepsMax ? s->drv.steps : s->drv.stepsMax);
    // (integ/r3) the channel set-up commands' arguments (SETUP_CHANNEL_PCM's format and loop mode, PSG's duty)
    printf("snd_census setup pcm8=%u pcm16=%u adpcm=%u fmt3=%u loop0=%u loop1=%u loop2=%u loop3=%u duty",
           t.setupFmt[0], t.setupFmt[1], t.setupFmt[2], t.setupFmt[3], t.setupLoop[0], t.setupLoop[1], t.setupLoop[2],
           t.setupLoop[3]);
    for (int i = 0; i < 9; i++) printf("%c%u", i ? ',' : '=', t.setupDuty[i]);
    printf("\n");
    // Strict mode's table (SndDrv::k_seen): each implemented item the gate has not compared, with this run's count.
    // An item counted here in a run with 0 mismatches may be added to k_seen (snd_drv.cpp), deliberately.
    const SndDrvAllow *seen = &SndDrv::k_seen, *all = &SndDrv::k_all;
    uint32_t covered = 0;
    printf("snd_strict unseen");
    for (uint32_t i = 0; i < 64; i++)
        if (SndDrv::allowed(all, SNDU_CMD, i) && !SndDrv::allowed(seen, SNDU_CMD, i)) {
            uint32_t n = i < 34 ? t.cmd[i] : 0;
            printf(" cmd%u:%u", i, n);
            covered += n != 0;
        }
    for (uint32_t i = 0x80; i < 0x100; i++)
        if (SndDrv::allowed(all, SNDU_OP, i) && !SndDrv::allowed(seen, SNDU_OP, i)) {
            printf(" seq%02x:%u", i, t.op[i]);
            covered += t.op[i] != 0;
        }
    for (uint32_t i = 0xA0; i <= 0xA2; i++)
        if (!SndDrv::allowed(seen, SNDU_PREFIX, i)) {
            printf(" prefix%02x:%u", i, t.prefix[i - 0xA0]);
            covered += t.prefix[i - 0xA0] != 0;
        }
    static const char *const wname[4] = { "pcm8", "pcm16", "adpcm", "fmt3" };
    for (uint32_t i = 0; i < 3; i++)
        if (!SndDrv::allowed(seen, SNDU_WAVE, i)) {
            printf(" wave_%s:%u", wname[i], t.waveFmt[i]);
            covered += t.waveFmt[i] != 0;
        }
    for (uint32_t i = 0; i < 4; i++)   // (integ/r3: SETUP_CHANNEL_PCM's formats and loop modes, judged by strict mode too)
        if (!SndDrv::allowed(seen, SNDU_SETUP, i)) {
            printf(" setup_%s:%u", wname[i], t.setupFmt[i]);
            covered += t.setupFmt[i] != 0;
        }
    for (uint32_t i = 0; i < 4; i++)
        if (!SndDrv::allowed(seen, SNDU_LOOP, i)) {
            printf(" setup_loop%u:%u", i, t.setupLoop[i]);
            covered += t.setupLoop[i] != 0;
        }
    static const char *const iname[6] = { "", "pcm", "psg", "noise", "direct", "dummy" };
    for (uint32_t i = 1; i <= 5; i++)
        if (!SndDrv::allowed(seen, SNDU_INST, i)) {
            printf(" inst_%s:%u", iname[i], t.inst[i]);
            covered += t.inst[i] != 0;
        }
    printf("\nsnd_strict covered=%u%s\n", covered, covered ? (bad ? " (with mismatches: not to be widened)" :
                                                                  " (0 mismatches: may be widened, snd_drv.cpp k_seen)") : "");
    return bad ? 3 : 0;
}
#endif
