/* spu_mix: the fast SPU mixer (Spu::runSampleFast) against a plain model of the sound unit (spu_ref.cpp, written from
 * SPEC.md and GBATEK: the oracle), driven through register writes only. The two, each on its own stand-in Core
 * (spu_core_stub.h: flat 16 KB RAM mirrored over the address space, same contents for both), get the same writes; after every sample the mixed stereo sample, every
 * register a game can read (SOUNDxCNT with the busy bit, SOUNDCNT, SOUNDBIAS, SNDCAPxCNT, SNDCAPxDAD) and a running
 * hash of every capture store (address, size, value, in order) must be equal; at the end of each case the whole RAM
 * and the saved states (byte for byte) too. Directed cases: every format, loop mode and period class, loop start and
 * length edges, volume/divider/pan extremes with full-scale data on 16 channels (the 32-bit range proof in spu.cpp),
 * hold, start/stop/restart, master enable and volume, the output selections and bypasses, SOUNDBIAS, the 10-bit
 * output mode, both capture units in every mode; then seeded random register streams (1,000 runs of 2,000 samples
 * with random writes at random samples), a state saved by the oracle loaded into the fast one in the middle of each.
 * Probe `bench` (not a check): tools/bench/spu_bench.sh runs it under the ARM926 plugin for instructions per sample. */
extern "C" {
#include "check.h"
/* fast-gates: the ARM run's fixture files carry an "arm-" prefix, so the host and ARM targets can run at the same
 * time (SUITE_<name>_SPLIT in the .mk; the host's paths are unchanged) */
#ifdef __arm__
#define TGT "arm-"
#else
#define TGT ""
#endif
}
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include "spu_core_stub.h"
#include "spu.h"
#include "spu_ref.h"

int Settings::emulateAudio = 1, Settings::audio16Bit = 1, Settings::fpsLimiter = 0;
extern uint64_t spu_locked_tests[2]; // spu.cpp (SPU_UNIT_CORE): Spu::captureLocked's answers, false / true
extern uint64_t spu_capture_quick; // spu.cpp (SPU_UNIT_CORE): capture stores made by captureSample's inline case (ev1)

namespace {

#ifdef __arm__
const int RUNS = 1000, RUN_SAMPLES = 2000;
#else
const int RUNS = 1000, RUN_SAMPLES = 2000;
#endif
const uint32_t RAM = 0x02380000, RAM_MASK = 0x3FFF; // 16 KB used; the stub mirrors 64 KB, all addresses masked here

uint32_t rng = 1;
uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
uint32_t rndn(uint32_t n) { return rnd() % n; }

struct Pair {
    Core ca, cb;
    SpuRef *a = nullptr;
    Spu *b = nullptr;
    uint32_t hashA = 2166136261u, hashB = 2166136261u;
    uint64_t samples = 0, diffs = 0;
    const char *label = "";
};

uint64_t total_samples = 0, window_samples = 0, in_window = 0;
uint32_t g_win = 0; // spu2: > 1 = the fast Spu mixes through windows of this many samples (Spu::setLazy, runSample)
uint32_t g_sil = 0; // spu3: 1 = the second Spu in silent mode 1, both with the capture stores dropped
uint64_t sil_samples = 0;

void fill_ram(Pair &p, uint32_t seed, int kind) {
    rng = seed | 1;
    for (uint32_t i = 0; i < StubMemory::SIZE; i++) {
        uint8_t v = rnd();
        if (kind == 1) v = (i & 1) ? 0x80 : 0x00;       // PCM16 -0x8000, PCM8 alternating -128 / 0
        if (kind == 2) v = (i & 1) ? 0x7F : 0xFF;       // PCM16 0x7FFF, PCM8 -1 / 127
        if (kind == 3) v = 0x80;                        // PCM8 -128, PCM16 -0x7F80
        p.ca.memory.ram[i] = p.cb.memory.ram[i] = v;
    }
}

// The model's memory: the pair's first Core
uint32_t ref_read(void *core, uint32_t address, int bytes) {
    StubMemory &m = ((Core*)core)->memory;
    return bytes == 1 ? m.read<uint8_t>(true, address) : bytes == 2 ? m.read<uint16_t>(true, address) : m.read<uint32_t>(true, address);
}
void ref_store(void *core, uint32_t address, uint32_t value, int bytes) {
    StubMemory &m = ((Core*)core)->memory;
    if (bytes == 1) m.write<uint8_t>(true, address, (uint8_t)value); else m.write<uint16_t>(true, address, (uint16_t)value);
}
void ref_sample(Pair &p, int16_t out[2]) {
    p.a->setOutput16(Settings::audio16Bit != 0);
    p.a->sample(out);
}

void pair_new(Pair &p, uint32_t seed, int kind = 0) {
    delete p.a;
    delete p.b;
    fill_ram(p, seed, kind);
    p.a = new SpuRef(SpuRef::Bus{ &p.ca, ref_read, ref_store });
    p.b = new Spu(&p.cb);
    p.b->tapEnable();
    p.b->setLazy(g_win);
    p.ca.memory.dropWrites = p.cb.memory.dropWrites = g_sil != 0;
    if (g_sil) p.b->setSilent(g_sil);
    p.hashA = p.hashB = 2166136261u;
    p.samples = p.diffs = 0;
    p.ca.memory.writes = p.cb.memory.writes = 0;
}

// A register write as memory.cpp makes it: offset from 0x4000400, the byte lanes in mask (value already in place)
void w(Pair &p, uint32_t off, uint32_t mask, uint32_t value) {
    if (getenv("SPU_MIX_DEBUG")) printf("  w %03X %08X %08X at sample %llu\n", off, mask, value, (unsigned long long)p.samples);
    p.a->write(off & ~3u, mask, value); // (the register; the lanes are in mask)
    Spu *u = p.b;
    if (off < 0x100) {
        int ch = off >> 4;
        switch (off & 0xC) {
        case 0x0: u->writeSoundCnt(ch, mask, value); break;
        case 0x4: u->writeSoundSad(ch, mask, value); break;
        case 0x8:
            if (mask & 0xFFFF) u->writeSoundTmr(ch, mask, value);
            if (mask >> 16) u->writeSoundPnt(ch, mask >> 16, value >> 16);
            break;
        case 0xC: u->writeSoundLen(ch, mask, value); break;
        }
    }
    else switch (off) {
        case 0x100: u->writeMainSoundCnt(mask, value); break;
        case 0x104: u->writeSoundBias(mask, value); break;
        case 0x108:
            if (mask & 0xFF) u->writeSndCapCnt(0, value);
            if (mask & 0xFF00) u->writeSndCapCnt(1, value >> 8);
            break;
        case 0x110: u->writeSndCapDad(0, mask, value); break;
        case 0x114: u->writeSndCapLen(0, mask, value); break;
        case 0x118: u->writeSndCapDad(1, mask, value); break;
        case 0x11C: u->writeSndCapLen(1, mask, value); break;
    }
}

// The 32-bit arithmetic of the fast path against the model's rules, at the extremes of the range proofs
void test_arith() {
    // volume / divider / pan: every x in -0x8000..0x7FFF at the extreme factors, random factors elsewhere
    const int ms[] = { 0, 1, 2, 63, 64, 126, 128 }, ps[] = { 0, 1, 64, 126, 128 }, ds[] = { 0, 1, 2, 4 };
    uint32_t bad = 0, n = 0;
    auto ref = [](int32_t x, int m, int pan, int d, bool left) { return SpuRef::panned(x, m, left ? 128 - pan : pan, 4 - d); };
    for (int mi = 0; mi < 7; mi++)
        for (int pi = 0; pi < 5; pi++)
            for (int di = 0; di < 4; di++) {
                int m = ms[mi], pan = ps[pi], d = ds[di];
                for (int32_t x = -0x8000; x <= 0x7FFF; x += (mi == 6 || pi == 0 || pi == 4) ? 1 : 97) {
                    int32_t l = Spu::spuVol(x, m * (128 - pan), (1 << (3 + d)) - 1, 6 + d);
                    int32_t r = Spu::spuVol(x, m * pan, (1 << (3 + d)) - 1, 6 + d);
                    bad += l != ref(x, m, pan, d, true);
                    bad += r != ref(x, m, pan, d, false);
                    n += 2;
                }
            }
    rng = 99;
    for (int k = 0; k < 200000; k++) {
        int32_t x = (int32_t)(rnd() & 0xFFFF) - 0x8000;
        int m = rndn(129), pan = rndn(129), d = ds[rndn(4)];
        bad += Spu::spuVol(x, m * (128 - pan), (1 << (3 + d)) - 1, 6 + d) != ref(x, m, pan, d, true);
        n++;
    }
    CHECK_EQ_U32(bad, 0);
    // master volume over |S| <= 2^27 (16 channels of 2^23): the ends, around 0, every residue mod 256, random
    bad = 0;
    for (int mv = 0; mv <= 128; mv++) {
        auto chk = [&](int32_t s) { bad += Spu::spuMaster(s, mv) != SpuRef::mastered(s, mv); n++; };
        for (int32_t s = -70000; s <= 70000; s++) chk(s);
        for (int32_t s = 0; s < 4096; s++) { chk((1 << 27) - s); chk(-(1 << 27) + s); chk(s * 32771); chk(-s * 32771); }
        for (int k = 0; k < 20000; k++) chk((int32_t)(rnd() % (1u << 28)) - (1 << 27));
    }
    CHECK_EQ_U32(bad, 0);
    printf("spu_mix arithmetic: %u values compared\n", n);
}

bool same_regs(Pair &p, char *why) {
    SpuRef *a = p.a;
    Spu *b = p.b;
    for (int i = 0; i < 16; i++)
        if (a->read(i * 16) != b->readSoundCnt(i)) { sprintf(why, "SOUND%dCNT %08X vs %08X", i, a->read(i * 16), b->readSoundCnt(i)); return false; }
    if (a->read(0x100) != b->readMainSoundCnt()) { strcpy(why, "SOUNDCNT"); return false; }
    if (a->read(0x104) != b->readSoundBias()) { strcpy(why, "SOUNDBIAS"); return false; }
    for (int i = 0; i < 2; i++) {
        if ((a->read(0x108) >> (8 * i) & 0xFF) != b->readSndCapCnt(i)) { sprintf(why, "SNDCAP%dCNT", i); return false; }
        if (a->read(0x110 + 8 * i) != b->readSndCapDad(i)) { sprintf(why, "SNDCAP%dDAD", i); return false; }
    }
    if (p.ca.memory.writes != p.cb.memory.writes) { sprintf(why, "capture stores %u vs %u", p.ca.memory.writes, p.cb.memory.writes); return false; }
    return true;
}

void run(Pair &p, int n) {
    int16_t la[2], lb[2];
    char why[96];
    for (int k = 0; k < n; k++) {
        if (g_sil) { // spu3: silent against the model: every readable register at every sample (nothing is mixed)
            ref_sample(p, la);
            p.b->runSample();
            p.samples++;
            total_samples++;
            sil_samples++;
            why[0] = 0;
            if (p.b->tapAvail() || !same_regs(p, why)) {
                if (!why[0]) strcpy(why, "an output sample");
                if (p.diffs++ < 2) printf("spu_mix silent %s: sample %llu differs: %s\n", p.label, (unsigned long long)(p.samples - 1), why);
            }
            continue;
        }
        ref_sample(p, la);
        if (g_win) p.b->runSample(); else p.b->runSampleFast();
        if (p.b->windowOpen()) in_window++;
        p.samples++;
        total_samples++;
        uint32_t gb = p.b->tapRead(lb, 1);
        why[0] = 0;
        bool ok = gb == 1 && la[0] == lb[0] && la[1] == lb[1];
        if (!ok) sprintf(why, "sample model %d,%d fast %d,%d", la[0], la[1], lb[0], lb[1]);
        else ok = same_regs(p, why);
        if (!ok && p.diffs++ < 2) {
            printf("spu_mix %s: sample %llu differs: %s\n", p.label, (unsigned long long)(p.samples - 1), why);
            if (getenv("SPU_MIX_DEBUG")) {
                printf("  SOUNDCNT %04X BIAS %03X CAP %02X %02X\n", p.a->read(0x100), p.a->read(0x104),
                    p.a->read(0x108) & 0xFF, p.a->read(0x108) >> 8);
                for (int i = 0; i < 16; i++)
                    printf("  ch%d %08X %08X\n", i, p.a->read(i * 16), p.b->readSoundCnt(i));
            }
        }
    }
}

bool same_state(Pair &p) {
    static uint8_t x[SpuRef::STATE_BYTES], y[SpuRef::STATE_BYTES + 1];
    FILE *g = fopen("build/tests/" TGT "spu_mix_b.state", "w+b");
    if (!g) return false;
    p.a->save(x);
    p.b->saveState(g);
    rewind(g);
    bool same = fread(y, 1, sizeof y, g) == sizeof x && !memcmp(x, y, sizeof x);
    fclose(g);
    return same;
}

// Both directions of state transfer: SpuRef -> Spu and Spu -> SpuRef
void cross_load(Pair &p) {
    static uint8_t x[SpuRef::STATE_BYTES];
    FILE *f = fopen("build/tests/" TGT "spu_mix_x.state", "w+b");
    if (!f) return;
    p.a->save(x);
    fwrite(x, 1, sizeof x, f);
    rewind(f);
    p.b->loadState(f);
    fclose(f);
}

void reverse_cross_load(Pair &p) {
    static uint8_t x[SpuRef::STATE_BYTES];
    FILE *f = fopen("build/tests/" TGT "spu_mix_r.state", "w+b");
    if (!f) return;
    p.b->saveState(f);
    rewind(f);
    CHECK(fread(x, 1, sizeof x, f) == sizeof x);
    fclose(f);
    p.a->load(x);
}

void check_end(Pair &p) {
    CHECK(p.diffs == 0);
    CHECK(!memcmp(p.ca.memory.ram, p.cb.memory.ram, StubMemory::SIZE));
    CHECK(same_state(p));
    if (p.diffs) printf("spu_mix %s: %llu of %llu samples differ\n", p.label, (unsigned long long)p.diffs, (unsigned long long)p.samples);
}

// SOUNDxCNT: volume m, divider d, hold, pan, duty, mode (0 manual, 1 loop, 2 one-shot, 3), format, start
uint32_t cnt(int m, int d, int pan, int duty, int mode, int fmt, int start, int hold = 0) {
    return (uint32_t)m | (d << 8) | (hold << 15) | (pan << 16) | (duty << 24) | (mode << 27) | (fmt << 29) | ((uint32_t)start << 31);
}

void chan(Pair &p, int ch, uint32_t c, uint32_t sadOff, uint16_t tmr, uint16_t pnt, uint32_t len) {
    w(p, ch * 16 + 4, 0xFFFFFFFF, RAM + (sadOff & RAM_MASK & ~3u));
    w(p, ch * 16 + 8, 0xFFFFFFFF, tmr | ((uint32_t)pnt << 16));
    w(p, ch * 16 + 0xC, 0xFFFFFFFF, len);
    w(p, ch * 16, 0xFFFFFFFF, c);
}

const uint16_t periods[] = { 0x0000, 0x0001, 0x4000, 0xF000, 0xFBFF, 0xFC00, 0xFD08, 0xFDFF, 0xFE00, 0xFE01, 0xFF00,
    0xFF80, 0xFFC0, 0xFFF0, 0xFFFE, 0xFFFF };
const int NPER = sizeof periods / sizeof periods[0];

void master(Pair &p, int vol, int sel = 0, int byp = 0, int on = 1) {
    w(p, 0x100, 0xFFFF, vol | (sel << 8) | (byp << 12) | (on << 15));
}

// ---- directed cases ----
void test_formats(Pair &p) {
    // every format (PSG/noise on their channels, format 3 silent on 0-7) x every loop mode x every period class
    for (int fmt = 0; fmt < 4; fmt++)
        for (int mode = 0; mode < 4; mode++)
            for (int pi = 0; pi < NPER; pi++) {
                pair_new(p, 100 + fmt * 64 + mode * 16 + pi);
                p.label = "formats";
                w(p, 0x104, 0xFFFF, 0x200);
                master(p, 127);
                for (int ch = 0; ch < 16; ch++) {
                    uint16_t tmr = periods[(pi + ch) % NPER];
                    chan(p, ch, cnt(40 + ch * 5, ch & 3, ch * 8, ch & 7, mode, fmt, 1), ch * 0x300, tmr,
                        (ch * 3) & 15, 4 + ch * 6);
                }
                run(p, 300);
                check_end(p);
            }
}

void test_adpcm_edges(Pair &p) {
    // ADPCM headers at the extremes (value -0x8000 / 0x7FFF, index 0, 88 and above 88, clamped) with data that keeps
    // the value pinned (0x88: plus, diff 0 at index 0; 0x00: minus; 0xFF / 0x77: biggest steps), loops restarting
    const uint16_t vals[] = { 0x8000, 0x7FFF, 0x8001, 0x0000 };
    const uint8_t idxs[] = { 0, 1, 88, 89, 127 }, datas[] = { 0x88, 0x00, 0xFF, 0x77, 0x8F, 0xF8, 0x08 };
    for (int v = 0; v < 4; v++)
        for (int x = 0; x < 5; x++)
            for (int d = 0; d < 7; d++) {
                pair_new(p, 11 + v * 64 + x * 8 + d);
                p.label = "adpcm edges";
                master(p, 127);
                for (int ch = 0; ch < 16; ch++) {
                    uint32_t off = ch * 0x100;
                    for (int k = 0; k < 0x100; k++)
                        p.ca.memory.ram[off + k] = p.cb.memory.ram[off + k] = (k < 4) ? 0 : (ch & 1) ? datas[d] : datas[(d + k) % 7];
                    uint8_t hdr[4] = { (uint8_t)vals[v], (uint8_t)(vals[v] >> 8), idxs[x], 0 };
                    memcpy(p.ca.memory.ram + off, hdr, 4);
                    memcpy(p.cb.memory.ram + off, hdr, 4);
                    chan(p, ch, cnt(127, 0, 64, 0, ch & 2 ? 1 : 2, 2, 1), off, periods[(ch + d) % NPER], (ch & 4) ? 1 : 0,
                        1 + (ch & 3) * 5);
                }
                run(p, 500);
                check_end(p);
            }
}

// The first +0 step from a -32768 header stays there, but -0 clips it to
// -32767. Check both nibble positions before the page crossing, then loop
// past that crossing with the shortest and longest reload periods too.
void test_adpcm_signed_zero(Pair &p) {
    const uint16_t timers[] = { 0, 0xFDFF, 0xFE00, 0xFE01, 0xFFFF };
    const uint8_t first[] = { 0x88, 0x08, 0x80, 0x00 };
    for (uint16_t timer : timers) {
        for (uint8_t data : first) {
            pair_new(p, 17);
            p.label = "adpcm signed zero";
            master(p, 127);
            const uint8_t start[] = { 0, 0x80, 0, 0, data, 0x17, 0xF8, 0x70 };
            memcpy(p.ca.memory.ram + 0xFF8, start, sizeof start);
            memcpy(p.cb.memory.ram + 0xFF8, start, sizeof start);
            chan(p, 0, cnt(127, 0, 32, 0, 1, 2, 1), 0xFF8, timer, 3, 2);
            run(p, timer == 0 ? 4353 : 79);
            check_end(p);
        }
    }
}

void test_psg_duties(Pair &p) {
    for (int duty = 0; duty < 8; duty++) {
        pair_new(p, 7 + duty);
        p.label = "psg duties";
        master(p, 127);
        for (int ch = 8; ch < 16; ch++)
            chan(p, ch, cnt(127, 0, ch * 15 % 128, duty, 1, 3, 1), 0, periods[(duty + ch) % NPER], 0, 0);
        run(p, 600);
        // restart mid-stream with other periods
        for (int ch = 8; ch < 16; ch++) {
            w(p, ch * 16, 0xFFFFFFFF, cnt(127, 0, 64, duty, 1, 3, 0));
            w(p, ch * 16 + 8, 0xFFFF, 0xFFFF - ch * 37);
            w(p, ch * 16, 0xFFFFFFFF, cnt(127, 0, 64, duty, 1, 3, 1));
        }
        run(p, 600);
        check_end(p);
    }
}

void test_loop_edges(Pair &p) {
    // loop start and length: len 0 (loop point at the end), pnt 0, pnt past len, short loops at fast rates
    const uint16_t pnts[] = { 0, 1, 2, 7, 64 };
    const uint32_t lens[] = { 0, 1, 2, 3, 17 };
    for (int fmt = 0; fmt < 3; fmt++)
        for (int a = 0; a < 5; a++)
            for (int b = 0; b < 5; b++) {
                pair_new(p, 900 + fmt * 25 + a * 5 + b);
                p.label = "loop edges";
                master(p, 100);
                for (int ch = 0; ch < 16; ch++) {
                    int mode = ch & 1 ? 1 : 2;
                    chan(p, ch, cnt(127, ch & 3, (ch * 9) & 127, 0, mode, fmt, 1), ch * 0x100, periods[ch % NPER],
                        pnts[a], lens[b]);
                }
                run(p, 400);
                // SOUNDPNT / SOUNDLEN rewritten while playing (no restart)
                for (int ch = 0; ch < 16; ch++) {
                    w(p, ch * 16 + 8, 0xFFFF0000, (uint32_t)pnts[(a + ch) % 5] << 16);
                    w(p, ch * 16 + 0xC, 0xFFFFFFFF, lens[(b + ch) % 5]);
                }
                run(p, 400);
                check_end(p);
            }
}

void test_volume_extremes(Pair &p) {
    // full-scale data on all 16 channels, every divider, volume and pan extreme: the mixer at its 2^27 bound
    const int vols[] = { 0, 1, 64, 126, 127 }, pans[] = { 0, 1, 64, 126, 127 };
    for (int kind = 1; kind <= 3; kind++)
        for (int fmt = 0; fmt < 2; fmt++)
            for (int d = 0; d < 4; d++)
                for (int vi = 0; vi < 5; vi++)
                    for (int pi = 0; pi < 5; pi++) {
                        pair_new(p, 1, kind);
                        p.label = "volume extremes";
                        master(p, (vi * 31 + pi) % 2 ? 127 : 126);
                        for (int ch = 0; ch < 16; ch++)
                            chan(p, ch, cnt(vols[vi], d, pans[pi], 0, 1, fmt, 1), 0, 0xFE00, 0, 0x100);
                        run(p, 8);
                        for (int sel = 0; sel < 16; sel++) { master(p, 127, sel & 15, sel & 3); run(p, 2); }
                        check_end(p);
                    }
    // psg / noise at +-0x7FFF, all extremes, both master volumes
    for (int vi = 0; vi < 5; vi++)
        for (int d = 0; d < 4; d++) {
            pair_new(p, 2);
            p.label = "psg extremes";
            master(p, vi & 1 ? 127 : 0);
            for (int ch = 8; ch < 16; ch++) chan(p, ch, cnt(vols[vi], d, pans[ch % 5], 3, 1, 3, 1), 0, 0xFFF0, 0, 0);
            run(p, 64);
            check_end(p);
        }
}

void test_master_bias(Pair &p) {
    // master enable off/on (channels stop, restart), volume, every output selection and bypass, SOUNDBIAS, 10-bit mode
    for (int bits16 = 1; bits16 >= 0; bits16--) {
        Settings::audio16Bit = bits16;
        for (int sel = 0; sel < 16; sel++)
            for (int byp = 0; byp < 4; byp++) {
                pair_new(p, 3000 + sel * 4 + byp);
                p.label = bits16 ? "output selection" : "output selection 10-bit";
                w(p, 0x104, 0xFFFF, (sel * 67 + byp * 300) & 0x3FF);
                master(p, (sel * 8 + byp) & 127, sel, byp);
                for (int ch = 0; ch < 16; ch++)
                    chan(p, ch, cnt(127 - ch, ch & 3, ch * 8, ch & 7, 1, ch < 8 ? ch % 3 : 3, 1), ch * 0x200,
                        periods[(sel + ch) % NPER] | 0xF000, 0, 64);
                run(p, 100);
                master(p, 127, sel, byp, 0); // master off: every channel stops (busy bits stay set)
                run(p, 20);
                w(p, 0x104, 0xFFFF, 0x3FF);
                run(p, 5);
                w(p, 0x104, 0xFF, 0x00);
                run(p, 5);
                master(p, 64, sel, byp, 1); // on again: channels with the busy bit start over
                run(p, 100);
                check_end(p);
            }
    }
    Settings::audio16Bit = 1;
    // Directed check for SOUNDCNT byte-lane writes (mask=0x00FF must not trigger bit 15, mask=0xFF00 must toggle bit 15
    // on/off cleanly) and Spu::saveState() -> SpuRef::load() round-trip on active non-zero state.
    pair_new(p, 3900);
    p.label = "soundcnt byte lanes + ref load";
    w(p, 0x104, 0xFFFF, 0x200);
    w(p, 0x100, 0xFFFF, 0x0040); // master off, vol 64
    chan(p, 0, cnt(127, 0, 64, 0, 1, 2, 1), 0x100, 0xFE80, 4, 32); // busy set while master off
    chan(p, 9, cnt(100, 1, 32, 3, 1, 3, 1), 0, 0xFF00, 0, 16);
    chan(p, 14, cnt(90, 2, 96, 0, 1, 3, 1), 0, 0xFF40, 0, 16);
    run(p, 10);
    // Low-byte write whose value carries bit 15 outside mask=0x00FF: must NOT start channels
    w(p, 0x100, 0x00FF, 0x807F);
    run(p, 16);
    // High-byte write turning master ON: channels with busy bit start
    w(p, 0x100, 0xFF00, 0x8000);
    run(p, 40);
    // Round-trip active non-zero state from Spu -> SpuRef::load() and keep running
    reverse_cross_load(p);
    run(p, 40);
    // High-byte write turning master OFF: channels stop playing while busy stays set
    w(p, 0x100, 0xFF00, 0x0000);
    run(p, 20);
    // Another low-byte write with stray bit 15 while master is off again
    w(p, 0x100, 0x00FF, 0x8055);
    run(p, 10);
    check_end(p);
}

void test_start_stop(Pair &p) {
    // start, stop, restart, SAD rewrite (restart), hold bit, between any two samples
    for (int r = 0; r < 40; r++) {
        pair_new(p, 5000 + r);
        p.label = "start/stop";
        master(p, 127);
        rng = 77 + r;
        for (int k = 0; k < 400; k++) {
            int ch = rndn(16), fmt = rndn(4);
            switch (rndn(5)) {
            case 0: chan(p, ch, cnt(rndn(128), rndn(4), rndn(128), rndn(8), rndn(4), fmt, 1, rndn(2)), rndn(0x4000),
                        periods[rndn(NPER)], rndn(8), rndn(40)); break;
            case 1: w(p, ch * 16 + 3, 0xFF000000, 0); break;                   // stop (byte write to bit 31)
            case 2: w(p, ch * 16, 0xFF000000, 0x80000000 | (fmt << 29) | (rndn(4) << 27)); break; // start/format
            case 3: w(p, ch * 16 + 4, 0xFFFFFFFF, RAM + (rndn(0x4000) & ~3u)); break; // SAD: restart
            case 4: w(p, ch * 16, 0x0000FFFF, rndn(0x10000)); break;           // volume, divider, hold
            }
            run(p, rndn(4));
        }
        check_end(p);
    }
}

void test_capture(Pair &p) {
    // both capture units, every SNDCAPCNT low nibble (add, source, one-shot, PCM8), lengths 0..short, the buffer
    // overlapping the data channels 1 and 3 play (capture written back into what is mixed)
    for (int mode = 0; mode < 16; mode++)
        for (int lenc = 0; lenc < 4; lenc++) {
            pair_new(p, 7000 + mode * 4 + lenc);
            p.label = "capture";
            master(p, 127, lenc & 3, lenc >> 1);
            for (int ch = 0; ch < 16; ch++)
                chan(p, ch, cnt(100, ch & 3, ch * 8, 2, 1, ch == 1 || ch == 3 ? 1 : ch % 3, 1), 0x1000 + ch * 0x40,
                    periods[(mode + ch) % NPER], 0, 32);
            const uint16_t caplens[] = { 0, 1, 8, 300 };
            w(p, 0x110, 0xFFFFFFFF, RAM + 0x1040);   // unit 0 into channel 1's data
            w(p, 0x114, 0xFFFF, caplens[lenc]);
            w(p, 0x118, 0xFFFFFFFF, RAM + 0x3000);
            w(p, 0x11C, 0xFFFF, caplens[3 - lenc]);
            w(p, 0x108, 0xFFFF, (0x80 | mode) | ((0x80 | (mode ^ 0xC)) << 8));
            run(p, 700);
            w(p, 0x108, 0xFF, 0);                    // stop unit 0, restart it, rewrite DAD while on
            run(p, 50);
            w(p, 0x108, 0xFF, 0x80 | mode);
            run(p, 50);
            w(p, 0x118, 0xFFFFFFFF, RAM + 0x2000);
            run(p, 300);
            check_end(p);
        }
}

void test_reverb(Pair &p) {
    // spu2: the SDK's reverb set-up: channel 1 / 3 (PCM16, loop, SOUNDTMR 0xFE00) play the buffer capture unit 0 / 1
    // writes (same address and length), the unit started k samples after the channel, so the channel's read position
    // leads the store position by every distance (Spu::captureLocked: ahead unless a store of the window is read in
    // it); buffers of 128, 256 and 1024 bytes; once with channel 3 at 0xFE01 (not in step: mixed at each sample)
    const uint32_t lens[] = { 32, 64, 256 }; // words
    for (int li = 0; li < 3; li++)
        for (uint32_t k = 0; k < 150; k += (li == 2 ? 13 : 3)) {
            pair_new(p, 9000 + li * 200 + k);
            p.label = "reverb";
            master(p, 127, 0, (k / 3) & 3);
            for (int ch = 0; ch < 8; ch += 2)
                chan(p, ch, cnt(90, 0, ch * 16, 0, 1, ch % 3, 1), 0x2000 + ch * 0x200, periods[(k + ch) % NPER], 0, 100);
            chan(p, 1, cnt(127, 0, 0, 0, 1, 1, 1), 0x1000, 0xFE00, 0, lens[li]);
            chan(p, 3, cnt(127, 0, 127, 0, 1, 1, 1), 0x1800, k == 9 ? 0xFE01 : 0xFE00, 0, lens[li]);
            run(p, k);
            w(p, 0x110, 0xFFFFFFFF, RAM + 0x1000);
            w(p, 0x114, 0xFFFF, lens[li]);
            w(p, 0x118, 0xFFFFFFFF, RAM + 0x1800);
            w(p, 0x11C, 0xFFFF, lens[li]);
            w(p, 0x108, 0xFFFF, 0x8080);
            run(p, 300);
            w(p, 0x100, 0xFFFF, 0x807F); // a write: rewinds, the next windows start short
            run(p, 300);
            check_end(p);
        }
}

void test_busy_exact(Pair &p) {
    // one-shot channels ending at a known sample: busy bit 31 must clear at the same sample in both
    for (int fmt = 0; fmt < 3; fmt++)
        for (int pi = 0; pi < NPER; pi++) {
            pair_new(p, 8000 + fmt * NPER + pi);
            p.label = "busy";
            master(p, 127);
            for (int ch = 0; ch < 16; ch++)
                chan(p, ch, cnt(127, 0, 64, 0, 2, fmt, 1), ch * 0x40, periods[pi], ch & 3, 1 + ch);
            bool cleared = false;
            for (int k = 0; k < 3000 && !cleared; k++) {
                run(p, 1);
                cleared = !(p.b->readSoundCnt(15) & BIT(31));
            }
            run(p, 4);
            check_end(p);
        }
}

// ---- random register streams ----
void random_write(Pair &p) {
    int ch = rndn(16);
    uint32_t lane = rndn(7); // 8-bit lanes 0-3, 16-bit 4-5, 32-bit 6
    uint32_t mask = lane < 4 ? 0xFFu << (8 * lane) : lane < 6 ? 0xFFFFu << (16 * (lane - 4)) : 0xFFFFFFFFu;
    uint32_t v;
    switch (rndn(16)) {
    case 0: case 1: case 2: case 3: // SOUNDxCNT, biased to playable values
        v = rnd();
        if (rndn(4)) v = (v & 0x7FFFFFFF) | (rndn(3) ? 0x80000000 : 0);
        w(p, ch * 16, mask, v);
        break;
    case 4: w(p, ch * 16 + 4, mask, RAM + (rnd() & RAM_MASK)); break;
    case 5: case 6: w(p, ch * 16 + 8, mask, periods[rndn(NPER)] | (rndn(4) ? (rndn(16) << 16) : (rnd() & 0xFFFF0000))); break;
    case 7: w(p, ch * 16 + 0xC, mask, rndn(4) ? rndn(64) : rnd()); break;
    case 8: w(p, 0x100, mask & 0xFFFF, (rnd() & 0x7FFF) | (rndn(8) ? 0x8000 : 0)); break;
    case 9: w(p, 0x104, mask & 0xFFFF, rnd()); break;
    case 10: case 11: w(p, 0x108, mask & 0xFFFF, rnd()); break;
    case 12: w(p, 0x110 + rndn(2) * 8, mask, (rndn(8) ? RAM : 0x03FFC000) + (rnd() & RAM_MASK)); break; // near I/O too
    case 13: w(p, 0x114 + rndn(2) * 8, mask & 0xFFFF, rndn(4) ? rndn(64) : rnd()); break;
    default: { // a whole channel at once
        uint32_t c = cnt(rndn(128), rndn(4), rndn(128), rndn(8), rndn(4), rndn(4), 1, rndn(2));
        chan(p, ch, c, rnd(), periods[rndn(NPER)] ^ (rndn(2) ? rndn(0x200) : 0), rndn(32), rndn(64));
        break;
    }
    }
}

void test_random(Pair &p, int runs) {
    uint64_t bad = 0;
    const char *only = getenv("SPU_MIX_RUN"); // debugging: one run only (SPU_MIX_DEBUG=1 logs its writes)
    for (int r = 0; r < runs; r++) {
        if (only && atoi(only) != r) continue;
        pair_new(p, 0x9E3779B9u * (r + 1));
        static char lab[32];
        sprintf(lab, "random run %d", r);
        p.label = lab;
        rng = 12345 + r * 7919;
        Settings::audio16Bit = (r % 5) != 4;
        master(p, rndn(128), 0, 0);
        for (int k = 0; k < 8; k++) random_write(p);
        int done = 0;
        while (done < RUN_SAMPLES) {
            int n = rndn(8) ? rndn(24) : rndn(200);
            if (done + n > RUN_SAMPLES) n = RUN_SAMPLES - done;
            run(p, n);
            done += n;
            int writes = rndn(3) ? 1 : rndn(6);
            for (int k = 0; k < writes; k++) random_write(p);
            if (done >= RUN_SAMPLES / 2 && done - n < RUN_SAMPLES / 2) cross_load(p); // fast mixer from the oracle's state
            else if (g_win && !rndn(6) && !same_state(p)) p.diffs++; // a save inside a window: the state as of now
        }
        if (p.diffs || memcmp(p.ca.memory.ram, p.cb.memory.ram, StubMemory::SIZE) || !same_state(p)) {
            if (bad++ < 3) printf("spu_mix random run %d: %llu samples differ\n", r, (unsigned long long)p.diffs);
        }
    }
    Settings::audio16Bit = 1;
    CHECK(bad == 0);
}

void test_silence(Pair &p) {
    // nothing playing: the bias the game set, every sample, in both output modes
    for (int bits16 = 0; bits16 < 2; bits16++) {
        Settings::audio16Bit = bits16;
        pair_new(p, 4);
        p.label = "silence";
        for (int b = 0; b < 0x400; b += 37) { w(p, 0x104, 0xFFFF, b); master(p, b & 127, b & 15, b & 3, b & 1); run(p, 3); }
        check_end(p);
    }
    Settings::audio16Bit = 1;
    // Directed check for SOUNDCNT byte-lane writes (mask=0x00FF must not trigger bit 15, mask=0xFF00 must toggle bit 15
    // on/off cleanly) and Spu::saveState() -> SpuRef::load() round-trip on active non-zero state.
    pair_new(p, 3900);
    p.label = "soundcnt byte lanes + ref load";
    w(p, 0x104, 0xFFFF, 0x200);
    w(p, 0x100, 0xFFFF, 0x0040); // master off, vol 64
    chan(p, 0, cnt(127, 0, 64, 0, 1, 2, 1), 0x100, 0xFE80, 4, 32); // busy set while master off
    chan(p, 9, cnt(100, 1, 32, 3, 1, 3, 1), 0, 0xFF00, 0, 16);
    chan(p, 14, cnt(90, 2, 96, 0, 1, 3, 1), 0, 0xFF40, 0, 16);
    run(p, 10);
    // Low-byte write whose value carries bit 15 outside mask=0x00FF: must NOT start channels
    w(p, 0x100, 0x00FF, 0x807F);
    run(p, 16);
    // High-byte write turning master ON: channels with busy bit start
    w(p, 0x100, 0xFF00, 0x8000);
    run(p, 40);
    // Round-trip active non-zero state from Spu -> SpuRef::load() and keep running
    reverse_cross_load(p);
    run(p, 40);
    // High-byte write turning master OFF: channels stop playing while busy stays set
    w(p, 0x100, 0xFF00, 0x0000);
    run(p, 20);
    // Another low-byte write with stray bit 15 while master is off again
    w(p, 0x100, 0x00FF, 0x8055);
    run(p, 10);
    check_end(p);
}

} // namespace

// ---- bench (tools/bench/spu_bench.sh): instructions per sample under the ARM926 plugin ----
extern "C" void __attribute__((noinline)) bench_mark(void) { __asm__ volatile("" ::: "memory"); }

static void bench(const char *only, int onlyMixer) {
    static Pair p;
    struct { const char *name; int nch, fmt; uint16_t tmr; } cases[] = {
        { "silence", 0, 0, 0 },
        { "pcm8x1", 1, 0, 0xFD08 },      // 22,050 Hz
        { "pcm16x1", 1, 1, 0xFD08 },
        { "adpcmx1", 1, 2, 0xFD08 },
        { "adpcmx1_32k", 1, 2, 0xFE00 },
        { "psgx1", 1, 3, 0xFFC0 },
        { "noisex1", 1, 4, 0xFF00 },
        { "pcm16x12", 12, 1, 0xFD08 },
        { "adpcmx12", 12, 2, 0xFD08 },
        { "mixed16", 16, 5, 0xFD08 },    // 6 ADPCM, 4 PCM16, 2 PCM8, 2 PSG, 2 noise
    };
    const int N = 1000;
    static const char *const mixers[3] = { nullptr, "fast", "win33" }; // win33: spu2's windows of 33 samples
    for (unsigned c = 0; c < sizeof cases / sizeof cases[0]; c++)
        for (int mixer = 1; mixer < 3; mixer++) {
            if (only && (strcmp(only, cases[c].name) || mixer != onlyMixer)) continue; // one case, one mixer (annotation)
            g_win = mixer == 2 ? 33 : 0;
            pair_new(p, 5);
            g_win = 0;
            master(p, 127);
            for (int k = 0; k < cases[c].nch; k++) {
                int fmt = cases[c].fmt, ch = k;
                if (fmt == 3) ch = 8 + k;
                if (fmt == 4) { fmt = 3; ch = 14 + k; }
                if (fmt == 5) { static const int f[16] = { 2,2,2,2,2,2,1,1,1,1,0,0,3,3,3,3 }; fmt = f[k]; }
                chan(p, ch, cnt(100, 0, 64, 3, 1, fmt, 1), ch * 0x400, cases[c].tmr, 0, 0xF00 / 4);
            }
            Spu *s = p.b;
            bench_mark();
            for (int k = 0; k < N; k++) {
                if (mixer == 2) s->runSample(); else s->runSampleFast();
            }
            bench_mark();
            printf("KERNEL %s %s %d\n", cases[c].name, mixers[mixer], N);
            bench_mark();
        }
}

extern "C" int suite_probe(int argc, char **argv) {
    // bench [CASE [MIXER]]: MIXER 1 fast (default), 2 win33
    if (argc > 1 && !strcmp(argv[1], "bench")) { bench(argc > 2 ? argv[2] : nullptr, argc > 3 ? atoi(argv[3]) : 1); return 0; }
    return -1;
}

// spu2 (DEVNOTES "Sound mixed in batches"): every directed case and random streams again with the fast Spu in
// windows of 2, 5, 33 and 64 samples (decoded ahead, rewound at the writes and saves that fall inside them), sample
// by sample against the model
static void window_cases(Pair &p) {
    const uint32_t wins[] = { 2, 5, 33, 64 };
    const char *only = getenv("SPU_MIX_WIN");
    for (unsigned k = 0; k < sizeof wins / sizeof wins[0]; k++) {
        if (only && (uint32_t)atoi(only) != wins[k]) continue;
        g_win = wins[k];
        uint64_t before = total_samples, inw = in_window, lk0 = spu_locked_tests[0], lk1 = spu_locked_tests[1];
        test_silence(p);
        test_formats(p);
        test_adpcm_edges(p);
        test_adpcm_signed_zero(p);
        test_psg_duties(p);
        test_loop_edges(p);
        test_volume_extremes(p);
        test_master_bias(p);
        test_start_stop(p);
        uint64_t q0 = spu_capture_quick;
        test_capture(p);
        test_reverb(p);
        CHECK(spu_capture_quick > q0); // ev1: windowSample's capture by the inline case too
        test_busy_exact(p);
        test_random(p, wins[k] == 33 ? RUNS : RUNS / 4);
        printf("spu_mix windows of %u: %llu samples compared, %llu of them with a window open after the sample; "
            "channels on a capture buffer in step: %llu ahead, %llu not\n", g_win,
            (unsigned long long)(total_samples - before), (unsigned long long)(in_window - inw),
            (unsigned long long)(spu_locked_tests[1] - lk1), (unsigned long long)(spu_locked_tests[0] - lk0));
        if (g_win > 2) CHECK(spu_locked_tests[1] > lk1 && spu_locked_tests[0] > lk0); // both answers come up
        CHECK(in_window - inw > (total_samples - before) / 4); // the windows are really used
        window_samples += total_samples - before;
    }
    g_win = 0;
}

// ev1 spuev (Spu::setLate, class S): the fast Spu with one event every N samples (runSample at every Nth sample's
// time; a register write at a time between two samples first mixes the samples due; a register read too) against
// the model at every sample, on the same writes at the same times: every output sample, every readable register
// at random points and at the end, RAM (capture stores) and the state. Windows (spubatch) on and off.
static uint32_t g_clock; // the core's time (Core::globalCycles) the late Spu reads
static void late_case(Pair &p, uint32_t n, uint32_t win, uint32_t seed, int samples, uint64_t &bad, uint64_t &catches) {
    g_win = win;
    pair_new(p, seed);
    g_clock = 0;
    p.b->setLate(n, &g_clock);
    rng = seed * 31 + 7;
    Settings::audio16Bit = (seed % 5) != 4;
    master(p, rndn(128), 0, 0);
    for (int k = 0; k < 8; k++) random_write(p);
    int16_t la[2], lb[2];
    char why[96];
    uint32_t pending = 0; // samples A mixed that B may not have yet: the last ones of made
    static int16_t made[2 * 2048];
    uint32_t nmade = 0;
    auto next_of_a = [&]() { memcpy(la, &made[2 * ((nmade - pending) % 2048)], 4); };
    for (int s = 0; s < samples; s++) {
        uint32_t t = 1024u * (uint32_t)(s + 1); // this sample's time (Core::Core schedules the first at 1024)
        ref_sample(p, &made[2 * (nmade++ % 2048)]);
        pending++;
        if ((uint32_t)(s + 1) % n == 0) { g_clock = t; p.b->runSample(); } // B's event (every n samples)
        p.samples++;
        total_samples++;
        bool look = !rndn(9);
        if (look) { g_clock = t + rndn(1024); why[0] = 0; if (!same_regs(p, why)) { if (bad++ < 3) printf("spu_mix late %u: sample %d: %s\n", n, s, why); } }
        if (look || pending > 600) { // B has mixed everything up to t now (the reads caught up): the outputs so far
            if (!look) { g_clock = t; p.b->syncLate(); }
            catches++;
            for (; pending; pending--) {
                next_of_a();
                if (p.b->tapRead(lb, 1) != 1 || la[0] != lb[0] || la[1] != lb[1]) {
                    if (bad++ < 3) printf("spu_mix late %u: output differs before sample %d (%d,%d / %d,%d)\n", n, s, la[0], la[1], lb[0], lb[1]);
                    pending = 1;
                }
            }
        }
        if (!rndn(5)) { // writes between this sample and the next
            g_clock = t + rndn(1024);
            int writes = rndn(3) ? 1 : rndn(6);
            for (int k = 0; k < writes; k++) random_write(p);
        }
    }
    g_clock = 1024u * (uint32_t)(samples + 1) - 1;
    p.b->syncLate();
    for (; pending; pending--) {
        next_of_a();
        if (p.b->tapRead(lb, 1) != 1 || la[0] != lb[0] || la[1] != lb[1]) { if (bad++ < 3) printf("spu_mix late %u: final outputs differ\n", n); break; }
    }
    if (memcmp(p.ca.memory.ram, p.cb.memory.ram, StubMemory::SIZE) || !same_state(p)) { if (bad++ < 3) printf("spu_mix late %u: RAM or state differs\n", n); }
    g_win = 0;
}

static void test_late(Pair &p) {
    const uint32_t ns[] = { 2, 7, 33 };
    uint64_t bad = 0, catches = 0, before = total_samples;
    for (unsigned k = 0; k < sizeof ns / sizeof ns[0]; k++)
        for (int r = 0; r < 120; r++)
            late_case(p, ns[k], (r & 1) ? 33 : 0, 0x51ED27u * (r + 1) + k, 1500, bad, catches);
    printf("spu_mix late (ev1 spuev): %llu samples, %llu catch-ups compared\n", (unsigned long long)(total_samples - before),
        (unsigned long long)catches);
    Settings::audio16Bit = 1;
    CHECK(bad == 0);
    CHECK(catches > 1000);
}

// dec13 spu-late (Spu::setDefer; DEVNOTES "SPU samples deferred while the ARM7 is halted"): the fast Spu with
// deferral, its event on the stub's queue, against the model at every sample. The stub's ARM7 halt bit goes on
// and off at random times (on: Spu::deferAhead may defer; off: Interpreter::unhaltAct's deferWake). While the ARM7
// runs, its writes and reads come at random times between samples and nothing may be pending; while it is halted,
// writes and reads (its DMA's), the capture units switched on, state saves and the frontend's drains come in the
// middle of deferred runs. Every output sample (each drain must hand over exactly the samples whose time has come),
// every readable register, RAM and the state equal the oracle's; every capture store is in RAM by its own sample (the
// ARM9 reads the buffers without any SPU access); the event is never missed and never late.
static void defer_case(Pair &p, uint32_t n, uint32_t win, uint32_t seed, int samples, uint64_t *st) {
    g_win = win;
    pair_new(p, seed);
    g_win = 0;
    g_clock = 0;
    p.cb.clock = &g_clock;
    p.cb.spuEventAt = 1024; // Core::Core's first sample event
    p.cb.spuEventQueued = true;
    p.cb.interpreter[1].halted = 0;
    p.cb.interpreter[1].spuWake = 0;
    p.b->setDefer(n, &g_clock);
    rng = seed * 977 + 11;
    Settings::audio16Bit = (seed % 7) != 3;
    master(p, 127 - rndn(3) * rndn(64), 0, 0);
    for (int ch = 0; ch < 6; ch++) // looping channels on main RAM: windows open on all of them
        chan(p, rndn(16), cnt(rndn(128), rndn(4), rndn(128), rndn(8), 1, rndn(4), 1), rnd(), periods[rndn(NPER)], rndn(8), 4 + rndn(60));
    if (rndn(3)) for (int k = 0; k < 4; k++) random_write(p);
    if (rndn(4)) w(p, 0x108, 0xFFFF, 0); // (capture units on: no deferral at all; a quarter of the cases)
    static int16_t wantA[2 * 4096];
    uint32_t pendA = 0; // outputs of A not yet compared
    int16_t lb[2];
    char why[96];
    uint64_t &bad = st[0];
    for (int s = 0; s < samples; s++) {
        uint32_t t = 1024u * (uint32_t)(s + 1);
        ref_sample(p, &wantA[2 * pendA]);
        if (++pendA >= 4096) { if (bad++ < 3) printf("spu_mix defer: nothing drained for 4,096 samples\n"); pendA = 0; }
        if (p.cb.spuEventQueued && (int32_t)(p.cb.spuEventAt - t) < 0) { if (bad++ < 3) printf("spu_mix defer: event missed at sample %d\n", s); p.cb.spuEventQueued = false; }
        if (!p.cb.spuEventQueued) { if (bad++ < 3) printf("spu_mix defer: no event queued at sample %d\n", s); }
        if (p.cb.spuEventQueued && p.cb.spuEventAt == t) { g_clock = t; p.cb.spuEventQueued = false; p.b->runSample(); st[1]++; }
        p.samples++;
        total_samples++;
        // the ARM9 may read the capture buffers at any time (NSMB, MKDS): every store up to this sample made, none late
        if (p.ca.memory.writes != p.cb.memory.writes || (!rndn(64) && memcmp(p.ca.memory.ram, p.cb.memory.ram, StubMemory::SIZE))) {
            if (bad++ < 3) printf("spu_mix defer: capture stores differ at sample %d (%u / %u)\n", s, p.ca.memory.writes, p.cb.memory.writes);
            p.cb.memory.writes = p.ca.memory.writes;
        }
        bool halted = p.cb.interpreter[1].halted != 0;
        if (halted) st[6]++;
        if (p.b->deferPending()) st[2]++;
        // integ/spu: runSample's one-byte gate equals its full test at every sample (each capture-on/off transition
        // recomputes it), and unhaltAct's flag is set whenever samples are pending
        if (!p.b->deferGateOk()) { if (bad++ < 3) printf("spu_mix defer: runSample's gate is stale at sample %d\n", s); }
        st[p.b->deferGateOpen() ? 9 : 10]++;
        if (p.b->deferPending() && !p.cb.interpreter[1].spuWake) { if (bad++ < 3) printf("spu_mix defer: spuWake clear with samples pending (sample %d)\n", s); }
        if (!halted && p.b->deferPending()) { if (bad++ < 3) printf("spu_mix defer: samples pending while the ARM7 runs (sample %d)\n", s); }
        int action = rndn(halted ? 120 : 6);
        g_clock = t + 1 + rndn(1023);
        bool pend = p.b->deferPending();
        if (action == 0) { // a write (the ARM7's, or its DMA's while it is halted)
            uint8_t cap0 = p.b->readSndCapCnt(0) | p.b->readSndCapCnt(1);
            if (pend) st[3]++;
            int writes = rndn(3) ? 1 : rndn(6);
            for (int k = 0; k < writes; k++) random_write(p);
            if (rndn(8) && ((p.b->readSndCapCnt(0) | p.b->readSndCapCnt(1)) & 0x80)) w(p, 0x108, 0xFFFF, 0); // (mostly off)
            if (pend && !(cap0 & 0x80) && ((p.b->readSndCapCnt(0) | p.b->readSndCapCnt(1)) & 0x80)) st[4]++; // capture on
        }
        else if (action == 1) { // reads
            why[0] = 0;
            if (!same_regs(p, why)) { if (bad++ < 3) printf("spu_mix defer: sample %d: %s\n", s, why); }
        }
        if (!rndn(halted ? 40 : 70)) { // the ARM7 halts (no hook), or wakes up (Interpreter::unhaltAct)
            g_clock = t + 1 + rndn(1023);
            if (halted) { // (unhaltAct's flag test and spu_defer_wake's body)
                if (p.b->deferPending()) st[5]++;
                p.cb.interpreter[1].halted = 0;
                if (p.cb.interpreter[1].spuWake) { p.cb.interpreter[1].spuWake = 0; p.b->deferWake(); }
            }
            else p.cb.interpreter[1].halted = 1;
        }
        if (!rndn(50) || pendA > 3000) { // the frontend's drain: exactly the samples whose time has come
            g_clock = t + rndn(1024);
            if (p.b->deferPending()) st[7]++;
            uint32_t got = p.b->tapAvail();
            if (got != pendA) { if (bad++ < 3) printf("spu_mix defer: drain at sample %d has %u of %u\n", s, got, pendA); }
            for (uint32_t k = 0; k < pendA; k++)
                if (p.b->tapRead(lb, 1) != 1 || lb[0] != wantA[2 * k] || lb[1] != wantA[2 * k + 1]) {
                    if (bad++ < 3) printf("spu_mix defer: output differs before sample %d (%d,%d / %d,%d)\n", s, wantA[2 * k], wantA[2 * k + 1], lb[0], lb[1]);
                    break;
                }
            pendA = 0;
        }
        if (!rndn(400)) { g_clock = t + 1 + rndn(1023); if (p.b->deferPending()) st[8]++; if (!same_state(p)) { if (bad++ < 3) printf("spu_mix defer: state differs at sample %d\n", s); } }
    }
    g_clock = 1024u * (uint32_t)(samples + 1) - 1;
    for (uint32_t k = 0; k < pendA; k++)
        if (p.b->tapRead(lb, 1) != 1 || lb[0] != wantA[2 * k] || lb[1] != wantA[2 * k + 1]) { if (bad++ < 3) printf("spu_mix defer: final outputs differ\n"); break; }
    if (memcmp(p.ca.memory.ram, p.cb.memory.ram, StubMemory::SIZE) || !same_state(p)) { if (bad++ < 3) printf("spu_mix defer: RAM or state differs at the end\n"); }
    p.cb.clock = nullptr;
    p.b->setDefer(0, nullptr);
}

static void test_defer(Pair &p) {
    // st: bad, events, samples pending, writes / captures on / wake-ups / drains / saves while samples were pending,
    // samples with the ARM7 halted; integ/spu: sample-times with runSample's gate open / closed
    uint64_t st[11] = {}, before = total_samples;
    const uint32_t ns[] = { 2, 8, 32 }, wins[] = { 0, 4, 33 };
    for (unsigned k = 0; k < 3; k++)
        for (unsigned v = 0; v < 3; v++)
            for (int r = 0; r < 40; r++)
                defer_case(p, ns[k], wins[v], 0xD3F3u * (r + 1) + k * 3 + v, 3000, st);
    uint64_t samples = total_samples - before;
    printf("spu_mix defer (dec13 spu-late): %llu samples (%llu with the ARM7 halted), %llu events, %llu sample-times "
        "with samples pending; while pending: %llu writes (%llu switching a capture unit on), %llu wake-ups, %llu drains, "
        "%llu saves\n", (unsigned long long)samples, (unsigned long long)st[6], (unsigned long long)st[1],
        (unsigned long long)st[2], (unsigned long long)st[3], (unsigned long long)st[4], (unsigned long long)st[5],
        (unsigned long long)st[7], (unsigned long long)st[8]);
    Settings::audio16Bit = 1;
    CHECK(st[0] == 0);
    CHECK(st[1] < samples - st[6] / 4); // events were dropped while the ARM7 was halted
    CHECK(st[3] > 100 && st[4] > 0 && st[5] > 100 && st[7] > 100 && st[8] > 10);
    printf("spu_mix defer: runSample's gate open at %llu sample-times, closed at %llu\n", (unsigned long long)st[9],
        (unsigned long long)st[10]);
    CHECK(st[9] > 1000 && st[10] > 1000);
}

// p60/A3 (spu.cpp startWindow, spuHleWindow): windows bounded by the audible SND HLE's next event (the stub's
// hleEventAt on the suite's clock: 192 Hz, 170.5 samples apart) and, at full length, up to nds_spu_batch_hle samples.
// Against SpuRef at every sample as everywhere (outputs, readable registers, capture stores; RAM and the states
// at the end), with the driver's writes at each event's time, writes at other times (rewinds) and the reverb set-up on
// half the runs. Each window must be closed after the last sample at or before the event's time (the driver's writes
// then rewind nothing); without the bound (spubatchhle=0) windows are open there.
static uint64_t hle_case(Pair &p, uint32_t seed, int samples, uint64_t st[4]) {
    g_win = 33;
    pair_new(p, seed);
    p.label = "hle window";
    g_clock = 0;
    p.cb.clock = &g_clock;
    rng = seed * 31 + 7;
    master(p, 127, (seed & 2) ? 1 : 0, 0);
    for (int ch = 0; ch < 12; ch++)
        chan(p, ch, cnt(60 + 5 * ch, ch & 3, ch * 10, 0, 1 + (ch == 5), ch % 3, 1), 0x2000 + ch * 0x100,
            periods[(seed + ch) % NPER] | (ch == 1 || ch == 3 ? 0xFE00 : 0), 0, 40 + 3 * ch);
    if (seed & 1) { // the SDK's reverb (test_reverb): channel 1 / 3 on unit 0 / 1's buffer, in step
        chan(p, 1, cnt(127, 0, 0, 0, 1, 1, 1), 0x1000, 0xFE00, 0, 64);
        chan(p, 3, cnt(127, 0, 127, 0, 1, 1, 1), 0x1800, 0xFE00, 0, 64);
        w(p, 0x110, 0xFFFFFFFF, RAM + 0x1000);
        w(p, 0x114, 0xFFFF, 64);
        w(p, 0x118, 0xFFFFFFFF, RAM + 0x1800);
        w(p, 0x11C, 0xFFFF, 64);
        w(p, 0x108, 0xFFFF, 0x8080);
    }
    uint32_t ev = 1024u * (3 + rndn(40)) + rndn(1024);
    p.cb.hleEventAt = ev;
    p.cb.hleEventQueued = true;
    uint64_t open = 0;
    for (int s = 0; s < samples; s++) {
        uint32_t t = 1024u * (uint32_t)(s + 1);
        g_clock = t;
        run(p, 1);
        if (p.b->windowLength() > st[2]) st[2] = p.b->windowLength();
        if (p.cb.hleEventQueued && t + 1024 > ev) { // the event (never behind t), after the last sample at or before it
            st[0]++;
            if (p.b->windowOpen()) open++;
            g_clock = ev;
            int writes = 1 + rndn(4);
            for (int k = 0; k < writes; k++) { // the driver's: volume, pan, timer of a channel playing
                int ch = rndn(12);
                if (rndn(2)) w(p, ch * 16, 0x00FF00FF, cnt(rndn(128), 0, rndn(128), 0, 0, 0, 0));
                else w(p, ch * 16 + 8, 0xFFFF, periods[rndn(NPER)] | (ch == 1 || ch == 3 ? 0xFE00 : 0));
            }
            ev += (st[0] & 1) ? 174592 : 174592 + 1024 * rndn(3); // (170.5 samples, and late ones)
            p.cb.hleEventAt = ev;
        }
        if (!rndn(400)) { g_clock = t + 1 + rndn(1023); random_write(p); st[1]++; } // another writer: a rewind
        if (!rndn(1500)) { // the HLE off (no event, no writes), then on again past the windows opened meanwhile
            p.cb.hleEventQueued = !p.cb.hleEventQueued;
            ev = t + 1024 * (34 + rndn(200)) + rndn(1024);
            p.cb.hleEventAt = ev;
        }
    }
    check_end(p);
    p.cb.hleEventQueued = false;
    p.cb.clock = nullptr;
    g_win = 0;
    st[3] += p.diffs;
    return open;
}

extern "C" uint32_t nds_spu_batch_hle;
static void test_hle_window(Pair &p) {
    uint64_t st[4] = {}, open = 0, before = total_samples, inw = in_window;
    for (int r = 0; r < 40; r++) open += hle_case(p, 0xA3A3u * (r + 1), 3000, st);
    printf("spu_mix hle windows (p60/A3): %llu samples, %llu events, %llu other writes, longest window %llu, "
        "%llu events met an open window\n", (unsigned long long)(total_samples - before), (unsigned long long)st[0],
        (unsigned long long)st[1], (unsigned long long)st[2], (unsigned long long)open);
    CHECK(st[3] == 0);
    CHECK(open == 0);                    // the driver's writes find every window closed
    CHECK(st[0] > 300 && st[1] > 100);
    CHECK(st[2] > 33 && st[2] <= 256);   // longer than spubatch, at most spubatchhle
    CHECK(in_window - inw > (total_samples - before) / 2);
    uint32_t keep = nds_spu_batch_hle;   // without the bound: the same outputs, windows open at the events
    nds_spu_batch_hle = 0;
    uint64_t st0[4] = {}, open0 = 0;
    for (int r = 0; r < 8; r++) open0 += hle_case(p, 0xA3A3u * (r + 1), 3000, st0);
    nds_spu_batch_hle = keep;
    printf("spu_mix hle windows off: %llu events, %llu met an open window, longest window %llu\n",
        (unsigned long long)st0[0], (unsigned long long)open0, (unsigned long long)st0[2]);
    CHECK(st0[3] == 0);
    CHECK(open0 > st0[0] / 2 && st0[2] <= 33);
}

// spu3 (DEVNOTES "No sound device: no mixing"): silent mode 1 against the model, both with the capture stores
// dropped: every directed case and the random streams, every readable register at every sample, the saved state
// (positions, timers, ADPCM decoders, loop values, duty and noise, the capture units: Spu::saveState brings them
// up to date) and RAM at the end of each case and in the middle of the random runs; an oracle's state loaded in
static void silent_cases(Pair &p) {
    g_sil = 1;
    uint64_t before = sil_samples;
    test_silence(p);
    test_formats(p);
    test_adpcm_edges(p);
    test_psg_duties(p);
    test_loop_edges(p);
    test_volume_extremes(p);
    test_master_bias(p);
    test_start_stop(p);
    test_capture(p);
    test_reverb(p);
    test_busy_exact(p);
    test_random(p, RUNS);
    g_sil = 0;
    printf("spu_mix silent (spu3 mode 1): %llu samples compared\n", (unsigned long long)(sil_samples - before));
    CHECK(sil_samples - before > 1000000);
}

// spu3: silent modes 1 and 2 switched on and off at random times (between samples, from the suite's clock), windows on
// and off, against the model at every sample with the capture stores dropped on both: the readable registers at
// every sample, the output sample at every sample the Spu mixes, the state at random points and at the end. Mode 2's
// event (the stub's queue) must come at a sample's time, never late, and at every sample when mixing or in mode 1.
static void silent_switch_case(Pair &p, uint32_t mode, uint32_t win, uint32_t seed, int samples, uint64_t &bad,
    uint64_t &switches, uint64_t &events, uint64_t &silentSamples, uint32_t quiet = 1) {
    g_win = win;
    pair_new(p, seed);
    g_win = 0;
    p.ca.memory.dropWrites = p.cb.memory.dropWrites = true;
    g_clock = 0;
    p.cb.clock = &g_clock;
    p.b->setClock(&g_clock);
    p.cb.spuEventAt = 1024; // Core::Core's first sample event
    p.cb.spuEventQueued = true;
    rng = seed * 131 + 3;
    Settings::audio16Bit = (seed % 3) != 0;
    master(p, rndn(128), 0, 0);
    for (int k = 0; k < 8; k++) random_write(p);
    if (quiet > 1) { // one-shot channels ending past SIL_PLAN (2^18 samples): planned again at a re-anchoring
        master(p, 127, 0, 0);
        chan(p, 0, cnt(100, 0, 64, 0, 2, 0, 1), 0x100, 0x0000, 0, 600);  // PCM8, a step every 128 samples: ~307,000
        chan(p, 2, cnt(100, 0, 64, 0, 2, 2, 1), 0x1000, 0x0000, 1, 300); // ADPCM: 2,392 nibbles, ~306,000
        chan(p, 4, cnt(100, 0, 64, 0, 1, 1, 1), 0x2000, 0xFF00, 0, 64);  // PCM16 looping
    }
    uint32_t longEnds = 0;
    int on = 0;
    if (quiet > 1 || rndn(2)) { p.b->setSilent(mode); on = 1; }
    int16_t la[2], lb[2];
    char why[96];
    for (int s = 0; s < samples; s++) {
        uint32_t t = 1024u * (uint32_t)(s + 1);
        ref_sample(p, la);
        bool due = p.cb.spuEventQueued && p.cb.spuEventAt == t;
        if (p.cb.spuEventQueued && (int32_t)(p.cb.spuEventAt - t) < 0) { if (bad++ < 3) printf("spu_mix silent switch: event missed at sample %d\n", s); p.cb.spuEventQueued = false; }
        if ((!on || mode == 1) && !due) { if (bad++ < 3) printf("spu_mix silent switch: no event at sample %d (on %d)\n", s, on); }
        if (due) { g_clock = t; p.cb.spuEventQueued = false; p.b->runSample(); events++; }
        if (quiet > 1 && s > 300000 && s < 320000 && !(p.a->read(0x00) & BIT(31))) longEnds |= 1;
        if (quiet > 1 && s > 300000 && s < 320000 && !(p.a->read(0x20) & BIT(31))) longEnds |= 2;
        p.samples++;
        total_samples++;
        if (on) silentSamples++;
        if (!on) {
            uint32_t gb = p.b->tapRead(lb, 1);
            if (gb != 1 || la[0] != lb[0] || la[1] != lb[1]) { if (bad++ < 3) printf("spu_mix silent switch: output differs at sample %d (%d,%d / %d,%d)\n", s, la[0], la[1], lb[0], lb[1]); }
        }
        else if (p.b->tapAvail()) { if (bad++ < 3) printf("spu_mix silent switch: silent but an output at sample %d\n", s); }
        g_clock = t + 1 + rndn(1023);
        why[0] = 0;
        if (!same_regs(p, why)) { if (bad++ < 3) printf("spu_mix silent switch: sample %d: %s\n", s, why); }
        if (quiet == 1 && !rndn(5)) {
            int writes = rndn(3) ? 1 : rndn(6);
            for (int k = 0; k < writes; k++) { g_clock = t + 1 + rndn(1023); random_write(p); }
        }
        if (!rndn(300 * quiet) && !same_state(p)) { if (bad++ < 3) printf("spu_mix silent switch: state differs at sample %d (on %d)\n", s, on); }
        if (!rndn(250 * quiet)) {
            g_clock = t + 1 + rndn(1023);
            p.b->setSilent(on ? 0 : mode);
            on ^= 1;
            switches++;
        }
    }
    g_clock = 1024u * (uint32_t)(samples + 1) - 1;
    if (memcmp(p.ca.memory.ram, p.cb.memory.ram, StubMemory::SIZE) || !same_state(p)) { if (bad++ < 3) printf("spu_mix silent switch: RAM or state differs at the end\n"); }
    if (quiet > 1 && longEnds != 3) { if (bad++ < 3) printf("spu_mix silent switch: the long one-shot ends did not come (%u)\n", longEnds); }
    p.cb.clock = nullptr;
}

// spu3: the noise generator's steps taken at once (Spu::silNoiseFlush's 32,767-step period) against one by one: a
// noise channel in silent mode at its fastest rate (512 steps a sample), the state compared after long stretches
static void test_silent_long(Pair &p) {
    uint64_t bad = 0;
    for (int r = 0; r < 12; r++) {
        g_sil = 1;
        pair_new(p, 77 + r);
        g_sil = 0;
        p.label = "silent long";
        master(p, 127);
        for (int ch = 0; ch < 16; ch++) // noise and PSG at the fastest rates, looping ADPCM / PCM with long periods
            chan(p, ch, cnt(127, 0, 64, ch & 7, 1, ch >= 8 ? 3 : ch % 3, 1), ch * 0x200, ch >= 14 ? (r & 1 ? 0xFFFF : 0xFFF0 + r) : periods[(r + ch) % NPER], ch & 3, 3 + ch * 5);
        g_sil = 1;
        run(p, 3000 + r * 977);
        g_sil = 0;
        if (p.diffs || !same_state(p)) bad++;
    }
    CHECK(bad == 0);
}

static void test_tap_wrap(Pair &p) {
    pair_new(p, 331);
    constexpr unsigned frames = Spu::TAP_FRAMES;
    constexpr unsigned overflow = 43;
    static int16_t expected[2 * (frames + overflow)], actual[2 * frames];

    for (unsigned i = 0; i < frames + overflow; ++i) {
        const uint16_t bias = (i ^ (i >> 10)) & 0x3FF;
        w(p, 0x104, 0x3FF, bias);
        ref_sample(p, expected + 2 * i);
        p.b->runSampleFast();
    }
    CHECK_EQ_U32(p.b->tapAvail(), frames);
    CHECK_EQ_U32(p.b->tapRead(actual, 0), 0);
    CHECK_EQ_U32(p.b->tapRead(actual, frames - overflow - 1), frames - overflow - 1);
    // This read starts one sample before the ring tail and continues into the head.
    CHECK_EQ_U32(p.b->tapRead(actual + 2 * (frames - overflow - 1), overflow + 2), overflow + 1);
    CHECK_EQ_U32(p.b->tapRead(actual, 1), 0);
    CHECK(memcmp(actual, expected + 2 * overflow, sizeof actual) == 0);
}

static void test_memo_window(Pair &p) {
    g_win = 4;
    pair_new(p, 509);
    p.label = "memo with a decoded audio window";
    master(p, 127);
    chan(p, 0, cnt(127, 0, 64, 0, 1, 0, 1), 0x100, 0xFE00, 0, 8);

    CHECK(p.b->memoDecodedSamples() == 0);
    run(p, 1);
    CHECK_EQ_U32(p.b->memoDecodedSamples(), 3);
    int16_t expected[6], actual[6];
    for (int i = 0; i < 3; ++i) ref_sample(p, expected + 2 * i);
    p.b->memoMixDecoded(3);
    CHECK_EQ_U32(p.b->tapRead(actual, 3), 3);
    CHECK(memcmp(expected, actual, sizeof actual) == 0);
    CHECK_EQ_U32(p.b->memoDecodedSamples(), 0);
    w(p, 0x110, 0xFFFFFFFF, RAM + 0x800);
    w(p, 0x114, 0xFFFF, 32);
    w(p, 0x108, 0xFF, 0x80);
    run(p, 1);
    CHECK(p.b->windowOpen());
    CHECK(p.b->memoDecodedSamples() == 0);
    check_end(p);
    g_win = 0;
}

extern "C" void suite_run(void) {
    static Pair p;
    test_arith();
    test_tap_wrap(p);
    test_memo_window(p);
    test_silence(p);
    test_formats(p);
    test_adpcm_edges(p);
    test_psg_duties(p);
    test_loop_edges(p);
    test_volume_extremes(p);
    test_master_bias(p);
    test_start_stop(p);
    uint64_t q0 = spu_capture_quick;
    test_capture(p);
    test_reverb(p);
    CHECK(spu_capture_quick > q0); // ev1: captureSample's inline stores are among the ones compared
    test_busy_exact(p);
    test_random(p, RUNS);
    window_cases(p);
    test_late(p);
    test_defer(p);
    test_hle_window(p);
    silent_cases(p);
    test_silent_long(p);
    {
        uint64_t bad = 0, switches = 0, events = 0, silentSamples = 0, before = total_samples;
        for (uint32_t mode = 1; mode <= 2; mode++)
            for (int r = 0; r < 150; r++)
                silent_switch_case(p, mode, (r & 1) ? 33 : 0, 0xC0FFEEu * (r + 1) + mode, 1500, bad, switches, events, silentSamples);
        // long stretches without writes (looping channels left alone): the re-anchorings (every 2^17 samples) and mode
        // 2's put-off event (at most 2^17 samples) come; 600,000 samples each
        uint64_t ev0 = events;
        for (uint32_t mode = 1; mode <= 2; mode++)
            for (int r = 0; r < 2; r++)
                silent_switch_case(p, mode, 0, 0xBEEF00u + r * 7 + mode, 600000, bad, switches, events, silentSamples, 2000);
        printf("spu_mix silent long stretches: %llu events\n", (unsigned long long)(events - ev0));
        printf("spu_mix silent switch (spu3 modes 1, 2): %llu samples, %llu of them silent, %llu switches, %llu events\n",
            (unsigned long long)(total_samples - before), (unsigned long long)silentSamples, (unsigned long long)switches,
            (unsigned long long)events);
        Settings::audio16Bit = 1;
        CHECK(bad == 0);
        CHECK(switches > 1000 && silentSamples > 100000);
        CHECK(events < total_samples - before); // mode 2 dropped events
    }
    printf("spu_mix: %llu capture stores by captureSample's inline case (ev1)\n", (unsigned long long)spu_capture_quick);
    printf("spu_mix: %llu samples compared (%llu with windows)\n", (unsigned long long)total_samples,
        (unsigned long long)window_samples);
}
