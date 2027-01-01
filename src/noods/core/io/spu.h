/*
    Copyright 2019-2026 Hydr8gon

    This file is part of NooDS.

    NooDS is free software: you can redistribute it and/or modify it
    under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    NooDS is distributed in the hope that it will be useful, but
    WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
    General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with NooDS. If not, see <https://www.gnu.org/licenses/>.
*/

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <queue>
#include <mutex>

class Core;
// dec13 spu-late: Interpreter::unhaltAct's call for the ARM7 while its spuWake is set (out of line: unhaltAct is
// inlined in the hot stretch; not cold: Platinum's ARM7 wakes with samples deferred at most events, and the re-rank
// takes it into the stretch); clears spuWake
__attribute__((noinline)) void spu_defer_wake(Core *core);

// The ARM7 SND HLE's shadow gate (PC builds only; hle/snd_shadow.cpp): every sound register write (reg 0 SOUNDxCNT,
// 1 SAD, 2 TMR, 3 PNT, 4 LEN, 5 SOUNDCNT, 6 SNDCAPxCNT, 7 DAD, 8 LEN) and every read of SOUNDxCNT (0) / SNDCAPxCNT (1)
#if !defined(__arm__) && !defined(SPU_UNIT_CORE) // (not in the suites that compile spu.cpp over a stand-in Core)
extern "C" void (*nds_snd_tap_w)(int reg, int ch, uint32_t mask, uint32_t value);
extern "C" void (*nds_snd_tap_r)(int reg, int ch, uint32_t value);
#define SND_TAP_W(r, c, m, v) do { if (__builtin_expect(nds_snd_tap_w != nullptr, 0)) nds_snd_tap_w(r, c, (uint32_t)(m), (uint32_t)(v)); } while (0)
#define SND_TAP_R(r, c, v) do { if (__builtin_expect(nds_snd_tap_r != nullptr, 0)) nds_snd_tap_r(r, c, (uint32_t)(v)); } while (0)
#else
#define SND_TAP_W(r, c, m, v) do { } while (0)
#define SND_TAP_R(r, c, v) do { } while (0)
#endif

class Spu {
public:
    Spu(Core *core);
    ~Spu();

    void saveState(FILE *file);
    void loadState(FILE *file);

    uint32_t *getSamples(int count);
    void runGbaSample();
    void runSample();

    // nds4nspire SPU mixer speed (DEVNOTES "SPU mixer speed"): runSample schedules the next sample and makes this one with
    // runSampleFast (or a window, below). What it has to make is in tests/suites/spu_mix/SPEC.md, and spu_ref.cpp there is
    // a plain model of it, written from that page and GBATEK. Suite spu_mix compares the two through register writes, and
    // SPU=check (PC) in a running game, at every sample. Public for that suite.
    // (Keep the line count above the inline methods below stable when not retraining gpu/interp_glue, since
    // GCC's PGO checks inline method line numbers in callers that include spu.h.)
    void runSampleFast();
    void rebuildDerived(); // the fast path's derived per-channel values, from the registers (load, construction)

    // The fast path's 32-bit arithmetic (range proofs in spu.cpp; spu_mix checks them against SpuRef's 64-bit forms)
    // Volume: NooDS's ((x << (4 - d) << 7) * m / 128 * q / 128) >> 3 = trunc(x * M / 2^k) >> 3, M = m * q, k = 3 + d
    int32_t chanSample(int channel, uint32_t timer); // one channel's data and steps (C loop; spu_arm.S's fallback)
    void stepAdpcmPublic(int channel, uint32_t timer) { stepAdpcm(channel, timer); } // spu_arm.S's ADPCM fallback
    void stepPcmPublic(int channel, uint32_t timer) { stepPcm(channel, timer); }      // spu_arm.S's PCM steps (spu2)
    static int32_t spuVol(int32_t x, int32_t m, uint32_t rnd, uint32_t shift) {
        int32_t v = x * m;
        return (v + (int32_t)((uint32_t)(v >> 31) & rnd)) >> shift;
    }
    // Master volume: NooDS's (int64_t)(S * mv / 128) >> 8 for |S| <= 2^27, mv = 0..128
    static int32_t spuMaster(int32_t s, int32_t mv) {
        int32_t t = (s >> 8) * mv;
        uint32_t u = ((uint32_t)(t & 127) << 8) + (uint32_t)(s & 255) * mv + ((uint32_t)(s >> 31) & 127);
        return (t >> 7) + (int32_t)(u >> 15);
    }
    void gbaFifoTimer(int timer);

    // nds4nspire sound out (FE_API 2): every mixed stereo sample of runSample goes into a ring of TAP_FRAMES
    // frames when tapEnable() was called (nothing is kept otherwise). Not part of the state. See PROVENANCE.md.
    enum { TAP_FRAMES = 8192 };
    bool tapEnable();
    uint32_t tapAvail() { deferDrain(); return tapCount; }
    uint32_t tapRead(int16_t *dst, uint32_t maxFrames);

    // nds4nspire spu2 (DEVNOTES "Sound mixed in batches"): in slice mode the channels are decoded up to batchMax
    // samples ahead in one pass per channel (a window); each sample's event still runs and does what the game can see
    // at that time: the capture stores, a one-shot channel's busy bit, the output sample. A register write (and a
    // state save) first rewinds the window to the current sample (rewind). setLazy(0 or 1) = no windows (exact mode).
    void setLazy(uint32_t batch);
    uint32_t lazyBatch() const { return batchMax; }
    bool windowOpen() const { return winLen != 0; }
    uint32_t windowLength() const { return winLen; } // (spu_mix: the open window's length, 0 when none)
#ifdef SPU_STATS
    void syncW() { statAccess(true); rewind(); }
    void statAccess(bool write);
#else
    void syncW() { rewind(); }
#endif
    void rewind() { if (__builtin_expect(winLen != 0, 0)) rewindWindow(); }

    // ev1 class S (headless spuev=N, slice mode only, default off; DEVNOTES "The event diet"): one NDS_SPU_SAMPLE
    // event every N samples instead of every sample; the samples due are mixed at that event, and before every SPU
    // register access and every state save (lateCatchUp: every sample whose time is <= now, in order, as the event of
    // each would have). Not exact: the slices end at other times (fewer deadlines), a capture store is made up to N - 1
    // samples late (the ARM9 of NSMB and MKDS reads the capture buffers: FINDINGS Part 24), and sample data are read
    // late by as much. lateN = 0: one event a sample (the default; exact mode always).
    void setLate(uint32_t n, const uint32_t *clock);
    uint32_t lateEvents() const { return lateN; }
    void syncLate() { if (__builtin_expect((lateN | deferOn) != 0, 0)) lateSync(); }
    void lateCatchUp(uint32_t now);
    void lateResync();
    void lateShift(uint32_t cycles) { nextSample -= cycles; deferEnd -= cycles; } // Core::resetCycles

    // dec13 spu-late (DEVNOTES "SPU samples deferred while the ARM7 is halted"; headless spudefer=N, nds_spu_defer,
    // default 256 (32 before p60/A3) in loose slice mode; 0 = off): a sample's event that finds the ARM7 halted and no capture unit
    // running, with every enabled channel decoded ahead in the open window (or none enabled), queues the next event
    // at the window's next start (at most N samples on) instead of the next sample. The samples between are pure:
    // they read no guest memory and store nothing (memoDecodedSamples' rule), so they are mixed later (deferMix: at
    // that event, before any SPU register access, at the ARM7's wake-up (Interpreter::unhaltAct -> deferWake), at a
    // state save, at the frontend's drain of the ring) with the same output. Every register access stays at its own
    // sample (only the ARM7 or its DMA reach the registers, and the ARM7 is halted; integ/r2: or the audible SND HLE,
    // which mixes every sample due first, snd_hle.cpp sndHleSpuSync), and every window still starts
    // at an event at its own sample's time (the same data reads). Exact: the same PCM, registers, RAM and states as
    // one event a sample; only the events between go (DEVNOTES has the proof and the residual tie order).
    void setDefer(uint32_t n, const uint32_t *clock);
    uint32_t deferBatch() const { return deferN; }
    bool deferPending() const { return deferOn != 0; }
    // integ/spu: runSample's gate as it must be (spu_mix test_defer checks it at every sample)
    bool deferGateOk() const { return (deferGo != 0) == (deferOn || (deferN && !capturing())); }
    bool deferGateOpen() const { return deferGo != 0; }
    void deferWake() { if (__builtin_expect(deferOn != 0, 0)) deferExit(*lateClock); }
    void deferDrain() { if (__builtin_expect(deferOn != 0, 0)) deferMix(*lateClock); }

    // spu3 silent mode (DEVNOTES "No sound device: no mixing"; headless spusilent=N, nds_spu_silent at construction,
    // nds_core_spu_silent at run time; default 0 = off). Nothing is decoded or mixed and nothing is stored by the
    // capture units: each channel's position, timer, PSG duty and the capture units' positions advance by arithmetic
    // from the elapsed samples, so every register the game reads is as when mixing (SOUNDxCNT's busy bit and
    // SNDCAPxCNT's bit 7 clear at their own sample's event); the ADPCM decoders and the noise generators are brought
    // up to date only when something needs them (a state save, the switch back to mixing): exactly, from the data.
    // Mode 1: the event every sample stays (the same slices). Mode 2 (slice mode only): one event at the next sample
    // where something can be seen (a one-shot end of a channel or a capture unit), at most every SIL_KEEP samples.
    // tapEnable() (a sound ring: someone listens) switches it off.
    void setSilent(uint32_t mode);
    uint32_t silentMode() const { return silent; }
    // dec05 memo (src/core/cpu/irq_memo.h): what a sample's event can do to an interrupt response replayed around
    // it. true = the event stores to no guest memory (a silent mode, or no capture unit running) and, when it mixes,
    // no channel that plays sample data can read a byte of the 16 KB main RAM pages pg[j] (address >> 14) of the bits
    // set in mask. Conservative: all of an enabled channel's data, its loop position and its position count.
    bool memoApart(const uint32_t *pg, uint32_t mask) const;
    // Samples already decoded on all enabled channels. These sample events only
    // consume the mixer window and produce audio, without guest memory access.
    uint32_t memoDecodedSamples() const {
#if defined(SPU_CHECK)
        return 0;
#else
        return !lateN && !deferOn && !capturing() && winLen && !(enabled & ~winA) ? winLen - winPos : 0;
#endif
    }
    void memoMixDecoded(uint32_t samples);
    void setClock(const uint32_t *clock) { lateClock = clock; } // Core::globalCycles (the unit suite's own clock)

    uint8_t readGbaSoundCntL(int channel);
    uint16_t readGbaSoundCntH(int channel);
    uint16_t readGbaSoundCntX(int channel);
    uint16_t readGbaMainSoundCntL() { return gbaMainSoundCntL; }
    uint16_t readGbaMainSoundCntH() { return gbaMainSoundCntH; }
    uint8_t readGbaMainSoundCntX() { return gbaMainSoundCntX; }
    uint16_t readGbaSoundBias() { return gbaSoundBias; }
    uint8_t readGbaWaveRam(int index);

    uint32_t readSoundCnt(int channel) { syncLate(); SND_TAP_R(0, channel, soundCnt[channel]); return soundCnt[channel]; }
    uint16_t readMainSoundCnt() { syncLate(); return mainSoundCnt; }
    uint16_t readSoundBias() { syncLate(); return soundBias; }
    uint8_t readSndCapCnt(int channel) { syncLate(); SND_TAP_R(1, channel, sndCapCnt[channel]); return sndCapCnt[channel]; }
    uint32_t readSndCapDad(int channel) { return sndCapDad[channel]; }

    void writeGbaSoundCntL(int channel, uint8_t value);
    void writeGbaSoundCntH(int channel, uint16_t mask, uint16_t value);
    void writeGbaSoundCntX(int channel, uint16_t mask, uint16_t value);
    void writeGbaMainSoundCntL(uint16_t mask, uint16_t value);
    void writeGbaMainSoundCntH(uint16_t mask, uint16_t value);
    void writeGbaMainSoundCntX(uint8_t value);
    void writeGbaSoundBias(uint16_t mask, uint16_t value);
    void writeGbaWaveRam(int index, uint8_t value);
    void writeGbaFifoA(uint32_t mask, uint32_t value);
    void writeGbaFifoB(uint32_t mask, uint32_t value);

    void writeSoundCnt(int channel, uint32_t mask, uint32_t value);
    void writeSoundSad(int channel, uint32_t mask, uint32_t value);
    void writeSoundTmr(int channel, uint16_t mask, uint16_t value);
    void writeSoundPnt(int channel, uint16_t mask, uint16_t value);
    void writeSoundLen(int channel, uint32_t mask, uint32_t value);
    void writeMainSoundCnt(uint16_t mask, uint16_t value);
    void writeSoundBias(uint16_t mask, uint16_t value);
    void writeSndCapCnt(int channel, uint8_t value);
    void writeSndCapDad(int channel, uint32_t mask, uint32_t value);
    void writeSndCapLen(int channel, uint16_t mask, uint16_t value);

private:
    Core *core;

    uint32_t *bufferIn = nullptr, *bufferOut = nullptr;
    uint32_t bufferSize = 0, bufferPointer = 0;

    std::condition_variable cond1, cond2;
    std::mutex mutex1, mutex2;
    std::atomic<bool> ready;

    int16_t gbaFrameSequencer = 0;
    int32_t gbaSoundTimers[4] = {};
    int8_t gbaEnvelopes[3] = {};
    int8_t gbaEnvTimers[3] = {};
    int8_t gbaSweepTimer = 0;
    int8_t gbaWaveDigit = 0;
    uint16_t gbaNoiseValue = 0;

    uint8_t gbaWaveRam[2][16] = {};
    std::deque<int8_t> gbaFifos[2];
    int8_t gbaSampleA = 0, gbaSampleB = 0;

    uint16_t enabled = 0;

    static const int indexTable[8];
    static const int16_t adpcmTable[89];

    int32_t adpcmValue[16] = {}, adpcmLoopValue[16] = {};
    int8_t adpcmIndex[16] = {}, adpcmLoopIndex[16] = {};
    bool adpcmToggle[16] = {};

    uint8_t dutyCycles[6] = {};
    uint16_t noiseValues[2] = {};
    uint32_t soundCurrent[16] = {};
    uint16_t soundTimers[16] = {};
    uint32_t sndCapCurrent[2] = {};
    uint16_t sndCapTimers[2] = {};

    uint8_t gbaSoundCntL[2] = {};
    uint16_t gbaSoundCntH[4] = {};
    uint16_t gbaSoundCntX[4] = {};
    uint16_t gbaMainSoundCntL = 0;
    uint16_t gbaMainSoundCntH = 0;
    uint8_t gbaMainSoundCntX = 0;
    uint16_t gbaSoundBias = 0;

    uint32_t soundCnt[16] = {};
    uint32_t soundSad[16] = {};
    uint16_t soundTmr[16] = {};
    uint16_t soundPnt[16] = {};
    uint32_t soundLen[16] = {};
    uint16_t mainSoundCnt = 0;
    uint16_t soundBias = 0;
    uint8_t sndCapCnt[2] = {};
    uint32_t sndCapDad[2] = {};
    uint16_t sndCapLen[2] = {};

    int16_t *tapRing = nullptr; // TAP_FRAMES x (L, R), allocated once by tapEnable
    uint32_t tapWrite = 0, tapCount = 0;

    void pushSample(int16_t sampleLeft, int16_t sampleRight);
    void startChannel(int channel);

public:
    // ---- fast path (not saved: rebuilt from the registers and NooDS's arrays; see spu.cpp "the fast mixer") ----
    enum { K_PCM8, K_PCM16, K_ADPCM, K_PSG, K_NOISE, K_NONE };
    struct Hot {             // 32 bytes
        uint32_t cur;        // soundCurrent (the real one while hotOwner)
        uint32_t end;        // soundSad + (soundPnt + soundLen) * 4
        uint32_t loopPos;    // soundSad + soundPnt * 4
        int32_t value;       // adpcmValue (while hotOwner)
        int16_t volL, volR;  // m * (128 - p), m * p: the volume factor (127 -> 128) times the pan weights, <= 16384
        uint16_t timer;      // soundTimers (while hotOwner)
        uint16_t tmr;        // soundTmr
        uint8_t rnd;         // 2^k - 1: rounds a negative product toward zero before the shift (k = 3 + divider)
        uint8_t shift;       // k + 3
        uint8_t kind;        // K_*: the format, PSG/noise/none decided by the channel number
        uint8_t index;       // adpcmIndex (while hotOwner)
        uint8_t toggle;      // adpcmToggle (while hotOwner)
        uint8_t loopMode;    // SOUNDCNT bits 27-28
        uint8_t pad[2];
    };
private:
    Hot hot[16];
    uint32_t lateN = 0;           // ev1 spuev: samples an event (0 = one event a sample)
    uint32_t nextSample = 1024;   // ev1 spuev: the time of the next sample to mix (Core::Core's first event)
    const uint32_t *lateClock = nullptr; // Core::globalCycles
    void mixSample();             // one sample's mix (runSample's work)
    void lateSync();              // syncLate's slow part: spuev's catch-up, or the deferred samples and their event
    // dec13 spu-late (setDefer): the samples nextSample, + 1024, ... before deferEnd (the queued event's time) are
    // deferred while deferOn; deferN = 0 off, deferCfg the configured N (setLate turns it off and back on)
    uint32_t deferN = 0, deferCfg = 0, deferOn = 0, deferEnd = 0;
    void deferEvent();            // runSample with deferral on
    void deferSample();           // runSample while deferGo: the deferral test, deferEvent or the plain event
    // runSample's one test (integ/spu): deferOn, or deferN with no capture unit on; any capture-on transition
    // recomputes it (writeSndCapCnt, loadState), so it is never 0 where runSample's full test would defer; a stale 1
    // only sends an event through deferSample's full test
    void deferGate() { deferGo = deferOn || (deferN && !capturing()); }
    void deferMix(uint32_t now);  // the deferred samples whose time is <= now (the event's own one excluded)
    void deferExit(uint32_t now); // deferMix, then the event back at the next sample
    void deferRun(uint32_t n);    // n deferred samples, in order (pure: decoded ahead, or nothing playing)
    uint32_t deferAhead() const;  // after a sample's mix: how many of the next samples may be deferred
    void outputRun(const int32_t *mix, uint32_t n); // outputSample over n mixer pairs (null: n zero pairs)
    bool hotOwner = false;  // the Hot records hold the position, timer and ADPCM decoder (the fast mixer ran last)
    uint8_t deferGo = 0;    // integ/spu (deferGate): in the padding after hotOwner (no member moves)
    void updateFastCnt(int channel);
    void updateFastLoop(int channel);
    void canonToHot(int channel);
    void hotToCanon();
    void stepsExact(int channel, uint16_t timer);
    void stepAdpcm(int channel, uint32_t timer);
    uint32_t stepAdpcmMore(int channel, uint32_t timer, const uint8_t *page);
    inline bool adpcmStep(int channel, Hot *h, const uint8_t *&page);
    bool adpcmEnd(int channel, Hot *h, const uint8_t *&page);
    void stepPcm(int channel, uint32_t timer);
    void stepPsg(int channel, uint32_t timer);
    void stepNoise(int channel, uint32_t timer);
    void outputSample(int32_t sampleLeft, int32_t sampleRight);
    void captureSample(int32_t mixerLeft, int32_t mixerRight); // the capture units of a sample (ev1: the one-store
    void captureUnit(int unit, int32_t sample);                 // case inline, the rest in captureUnit)
    void windowOthers(uint32_t j, int32_t &mixerLeft, int32_t &mixerRight); // windowSample's rare parts (ev1: out of
    void windowSelect(uint32_t j, int32_t &sampleLeft, int32_t &sampleRight); // its hot path)
    void windowEnds(uint32_t j);
    void captureExact(int unit, int32_t sample);
    bool capturing() const { return (sndCapCnt[0] | sndCapCnt[1]) & 0x80; }

    // ---- windows (spu2) ----
    enum { SPU_WIN = 548 };     // the longest window (a frame: 547 or 548 samples; the default is 33)
    uint32_t batchMax = 0;      // the window length; 0 = no windows (one mix at each event)
    uint32_t winPos = 0, winLen = 0; // the next sample of the window, its length (0: no window)
    uint32_t winNext = 0;       // the next window's length (startWindow)
    uint16_t winA = 0;          // the channels decoded ahead for the window
    uint16_t endMask = 0;       // channels of winA whose one-shot end is in the window, not yet reached
    uint8_t winKept = 0;        // channel 1 / 3 (bit 0 / 1) kept apart in winCh (output selection or bypass)
    uint8_t endAt[16];          // the window sample at which a channel of endMask ends
    struct { uint32_t lo, len, flags; } range[16]; // updateRange: the bytes a channel reads, but for its position
    struct Ck { Hot h; int32_t loopValue; int8_t loopIndex; };
    Ck ck[16];                  // the channels of winA at the window's start (rewindWindow)
    uint8_t ckDuty[6];
    uint16_t ckNoise[2];
    int32_t winMix[SPU_WIN * 2], winCh[2][SPU_WIN * 2]; // per sample: left, right (the mixer; channels 1 and 3)
    bool startWindow();
    void windowSample();
    void rewindWindow();
    uint32_t chanBatch(int channel, uint32_t n, int32_t *out);
    uint32_t decodeAhead(uint32_t n);
    void updateRange(int channel);
    bool captureLocked(int unit, int channel) const;

    // ---- spu3: silent mode (spu.cpp "silent mode") ----
    uint32_t silent = 0;          // 0 mixing, 1 silent (an event a sample), 2 silent with sparse events
    uint32_t sNow = 0;            // the samples done (their events ran)
    uint32_t sObs = 0;            // the next sample where something is due (an end, the re-anchoring)
    uint32_t sRebase = 0;         // the next re-anchoring of every channel (keeps the arithmetic in 32 bits)
    uint32_t sQueued = 0;         // mode 2: the sample of the queued NDS_SPU_SAMPLE event
    uint32_t sKeep = 0;           // mode 2: the latest sample for the next event (re-anchoring)
    uint32_t sAnchor[16] = {};         // a channel's position, timer and duty are as after sample sAnchor
    uint32_t sEnd[16] = {};            // its one-shot end's sample (bits in sEndBits)
    uint32_t capAnchor[2] = {}, capEndS[2] = {};
    uint16_t sEndBits = 0;
    uint8_t capEndBits = 0;
    bool sHaveQ = false;          // mode 2: sQueued is queued
    struct Dec {                  // an ADPCM decoder behind the channel's position: `pending` steps from nibble n
        uint64_t pending;
        uint32_t n, e2, l2;       // its nibble position, end and loop position (2 x the byte ones) when it began
        int32_t value;
        uint8_t index, loopMode, ownsCur, pad;
    };
    Dec dec[16] = {};
    Dec decOld[16] = {};          // a restarted channel's old decoder up to its loop position: the loop values it left,
    uint16_t decOldMask = 0;      //   decoded only if they are ever needed (silDecFlush)
    uint64_t noisePend[2] = {};        // noise generator steps not taken yet
    uint32_t silNow();
    void silAdvanceClock(uint32_t now);
    void silentEvent();
    void silObs(uint32_t s);
    void silNextObs();
    void silQueue();
    void silChanSync(int i, uint32_t s);
    void silChanEnd(int i);
    void silPlan(int i);
    void silCapSync(int u, uint32_t s);
    void silCapEnd(int u);
    void silCapPlan(int u);
    void silSyncAll(uint32_t s);
    void silDecAdd(int i, uint32_t p, uint32_t k);
    void silDecRun(int i, Dec &d, uint64_t k);
    void silDecFlush(int i);
    void silDecOld(int i);
    void silNoiseFlush(int i);
    void silStart(int i);
    void silEnter(bool queue);
    void silFlush();
    void silGrid();
    void silChanPost(int i);
    void silCapPost(int u);
#ifdef SPU_STATS
    void statSample();
#endif
#ifdef SPU_CHECK
public:
    void checkSample();
    void checkWindowSample();
    void checkSample(bool window);
    void syncShadow();
private:
    class SpuRef *shadow = nullptr; // tests/suites/spu_mix/spu_ref.h
    static uint32_t refRead(void *spu, uint32_t address, int bytes);
    static void refStore(void *spu, uint32_t address, uint32_t value, int bytes);
    uint32_t capLog[8192], capLogCount = 0; // capture stores of one sample: (address << 4) | size, then the value
    uint32_t refLog[8192], refLogCount = 0; // the model's
    uint64_t checkSamples = 0, checkDiffs = 0, winSamples = 0;
#endif
};
