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

#include <chrono>
#include <cstddef>
#include <cstring>
#include <new>

#ifdef SPU_UNIT_CORE
#include SPU_UNIT_CORE // tests/suites/spu_mix: a stand-in Core (flat memory) to drive two Spu objects side by side
#else
#include "../core.h"
#endif

const int Spu::indexTable[] = {
    -1, -1, -1, -1, 2, 4, 6, 8
};

const int16_t Spu::adpcmTable[] = {
    0x0007, 0x0008, 0x0009, 0x000A, 0x000B, 0x000C, 0x000D, 0x000E, 0x0010, 0x0011, 0x0013, 0x0015,
    0x0017, 0x0019, 0x001C, 0x001F, 0x0022, 0x0025, 0x0029, 0x002D, 0x0032, 0x0037, 0x003C, 0x0042,
    0x0049, 0x0050, 0x0058, 0x0061, 0x006B, 0x0076, 0x0082, 0x008F, 0x009D, 0x00AD, 0x00BE, 0x00D1,
    0x00E6, 0x00FD, 0x0117, 0x0133, 0x0151, 0x0173, 0x0198, 0x01C1, 0x01EE, 0x0220, 0x0256, 0x0292,
    0x02D4, 0x031C, 0x036C, 0x03C3, 0x0424, 0x048E, 0x0502, 0x0583, 0x0610, 0x06AB, 0x0756, 0x0812,
    0x08E0, 0x09C3, 0x0ABD, 0x0BD0, 0x0CFF, 0x0E4C, 0x0FBA, 0x114C, 0x1307, 0x14EE, 0x1706, 0x1954,
    0x1BDC, 0x1EA5, 0x21B6, 0x2515, 0x28CA, 0x2CDF, 0x315B, 0x364B, 0x3BB9, 0x41B2, 0x4844, 0x4F7E,
    0x5771, 0x602F, 0x69CE, 0x7462, 0x7FFF
};

#define SPU_MAP_BYTES ((uint32_t)(decltype(core->memory)::MAP_BYTES))
// The ARM builds mix the channels with spu_arm.S (the same steps as the C loop in runSampleFast, which it falls back
// on through spu_arm_chan for every unusual case); SPU_NO_ASM=1 or any other CPU: the C loop
#if defined(__arm__) && !defined(SPU_NO_ASM)
#define SPU_ARM_ASM 1
#else
#define SPU_ARM_ASM 0
#endif
struct SpuMixCtx { // spu_arm.S's offsets: keep in step
    Spu::Hot *hot;     // 0
    uint8_t **map;     // 4: Memory::readMap7
    Spu *spu;          // 8
    uint32_t todo;     // 12: enabled
    uint32_t bypass;   // 16: SOUNDCNT bits 12-13 (channel 1, channel 3 not mixed)
    int32_t mixL, mixR;// 20, 24
    int32_t ch[2][2];  // 28: channel 1 L/R, 36: channel 3 L/R
};
extern "C" void spu_mix_channels_arm(SpuMixCtx *ctx);

#ifdef SPU_CHECK
// SPU=check: every register write goes to the shadow too, and the shadow mixes with NooDS's code beside the fast one
#define SPU_SHADOW(call) do { if (shadow) shadow->call; } while (0)
#else
#define SPU_SHADOW(call) do {} while (0)
#endif

#if !defined(SPU_UNIT_CORE) && defined(NDS_CPU_BLOCK)
#include "../../../core/cpu/cpu_select.h"
#endif
// spu2: slice mode mixes in batches of up to this many samples (headless `spubatch=N`; 0 or 1 = one mix per event).
// Read at core construction; exact mode (NooDS's timing) always mixes at every event.
extern "C" { uint32_t nds_spu_batch = 33; }
// p60/A3: while the audible SND HLE's next event bounds a window (startWindow, spuHleWindow), windows of up to this many
// samples once they are back at nds_spu_batch's length (headless `spubatchhle=N`, at most 256; 0 = no bound, the
// windows of nds_spu_batch alone as before)
extern "C" { uint32_t nds_spu_batch_hle = 256; }
// ev1 class S: one SPU event every N samples in slice mode (headless `spuev=N`; 0 or 1 = every sample, the default)
extern "C" { uint32_t nds_spu_events = 0; }
// spu3: silent mode (spu.h, "silent mode" below), the mode a core is built with (headless spusilent=N; 0 = mixing)
#if !defined(SPU_NOODS) && !defined(SPU_CHECK)
#define SPU_SILENT_OK 1
#else
#define SPU_SILENT_OK 0
#endif
extern "C" { uint32_t nds_spu_silent = 0; }
// FE_API 7: NDS_OPT_SPU_SILENT of the open being made (noods_core.cpp; mode 1 unless nds_spu_silent says otherwise)
extern "C" { uint32_t nds_spu_silent_open = 0; }
#if !defined(__arm__)
// spu3 (fast-model, 2026-12-13): the samples this process's SPUs mixed (mixSample and memoMixDecoded; silent mode mixes
// none). Host builds only: the PC frontend logs it at exit and fe_sound's spu3 compares a silent and a mixing run by
// it, a count that does not move with the machine's load as the logger's spu bucket (wall time) did. The ARM builds
// have no counter (their code is unchanged).
extern "C" { uint64_t nds_spu_mixed_samples = 0; }
#define SPU_COUNT_MIXED(n) (nds_spu_mixed_samples += (n))
#else
#define SPU_COUNT_MIXED(n) ((void)0)
#endif
// dec13 spu-late (spu.h setDefer): the samples a sample's event may defer while the ARM7 is halted (headless
// spudefer=N; 0 or 1 = off). Read at core construction; on in loose slice mode only (core.cpp nds_loose).
#if !defined(SPU_NOODS) && !defined(SPU_CHECK) && !defined(SPU_STATS)
#define SPU_DEFER_OK 1
#else
#define SPU_DEFER_OK 0
#endif
extern "C" { uint32_t nds_spu_defer = 256; } // (p60/A3: 32 before; up to a window's end, which the HLE's event bounds)
static bool spuQueued(Core *c, uint32_t &t);

Spu::Spu(Core *core): core(core) {
    // Mark the buffer as not ready
    ready.store(false);
    rebuildDerived();
#ifdef SPU_CHECK
    shadow = new Spu(core, true);
    tapEnable(); // the comparison reads the last sample of both rings
    shadow->tapEnable();
#endif
#if !defined(SPU_UNIT_CORE) && defined(NDS_CPU_BLOCK) && !defined(SPU_NOODS)
    if (nds_cpu_slices) setLazy(nds_spu_batch);
    if (nds_cpu_slices && nds_spu_events > 1 && !nds_spu_silent && !nds_spu_silent_open)
        setLate(nds_spu_events, &core->globalCycles);
#if SPU_DEFER_OK
    if (nds_cpu_slices && nds_loose && !lateN) setDefer(nds_spu_defer, &core->globalCycles); // (silent: unused until mixing)
#endif
#endif
#if !defined(SPU_UNIT_CORE) && SPU_SILENT_OK
    lateClock = &core->globalCycles;
    if (nds_spu_silent || nds_spu_silent_open) { // spu3 (nothing is queued yet: Core::Core's first event at 1024)
        silent = (nds_spu_silent >= 2 || nds_loose) && nds_cpu_slices ? 2 : 1; // dec11 loose: the sparse event
        nextSample = 1024;
        sQueued = 1;
        sHaveQ = true;
        silEnter(false);
    }
#endif
}

#ifdef SPU_CHECK
Spu::Spu(Core *core, bool isShadow): core(core), isShadow(isShadow) {
    ready.store(false);
    rebuildDerived();
}
#endif

Spu::~Spu() {
    // Free the buffers
    delete[] bufferIn;
    delete[] bufferOut;
    delete[] tapRing;
#ifdef SPU_CHECK
    if (shadow) {
        fprintf(stderr, "spu check: %llu samples compared, %llu differing\n", (unsigned long long)checkSamples,
            (unsigned long long)checkDiffs);
        if (batchMax)
            fprintf(stderr, "spu check: windows of %u samples, %llu samples of them\n", (unsigned)batchMax,
                (unsigned long long)winSamples);
        delete shadow;
    }
#endif
}

// ---- nds4nspire: sound-out ring (FE_API 2) ----
extern "C" { int nds_spu_ring_fail = 0; } // spu3: the PC frontend's --fail-ring (a ring that cannot be had: -3)
bool Spu::tapEnable() {
    if (nds_spu_ring_fail && !tapRing) return false;
    if (silent) setSilent(0); // spu3: someone listens
    if (!tapRing) tapRing = new (std::nothrow) int16_t[TAP_FRAMES * 2];
    tapWrite = tapCount = 0;
    return tapRing != nullptr;
}

uint32_t Spu::tapRead(int16_t *dst, uint32_t maxFrames) {
    deferDrain(); // dec13 spu-late: the deferred samples due by now first (pure: the ring as one event a sample has it)
    // Oldest first: the ring holds tapCount frames ending just before tapWrite
    uint32_t n = tapCount < maxFrames ? tapCount : maxFrames;
    if (!n) return 0;
    uint32_t pos = (tapWrite - tapCount) & (TAP_FRAMES - 1);
    uint32_t first = std::min<uint32_t>(n, TAP_FRAMES - pos);
    memcpy(dst, tapRing + pos * 2, first * 2 * sizeof(*dst));
    if (first != n) memcpy(dst + first * 2, tapRing, (n - first) * 2 * sizeof(*dst));
    tapCount -= n;
    return n;
}

void Spu::saveState(FILE *file) {
    // dec13 spu-late: (SaveStates::saveState and state_write did this before any part: the queued event is the Core's)
    if (deferOn) deferExit(*lateClock);
    rewind(); // spu2: the window back to the current sample (the channels' state as of now)
    if (silent) silFlush(); // spu3: every channel, decoder and capture unit brought to now, exactly
    hotToCanon(); // nds4nspire: the fast mixer's position, timer and ADPCM values into NooDS's arrays
    // Write state data to the file
    fwrite(&gbaFrameSequencer, sizeof(gbaFrameSequencer), 1, file);
    fwrite(gbaSoundTimers, 4, sizeof(gbaSoundTimers) / 4, file);
    fwrite(gbaEnvelopes, 1, sizeof(gbaEnvelopes), file);
    fwrite(gbaEnvTimers, 1, sizeof(gbaEnvTimers), file);
    fwrite(&gbaSweepTimer, sizeof(gbaSweepTimer), 1, file);
    fwrite(&gbaWaveDigit, sizeof(gbaWaveDigit), 1, file);
    fwrite(&gbaNoiseValue, sizeof(gbaNoiseValue), 1, file);
    fwrite(gbaWaveRam, 1, sizeof(gbaWaveRam), file);
    fwrite(&gbaSampleA, sizeof(gbaSampleA), 1, file);
    fwrite(&gbaSampleB, sizeof(gbaSampleB), 1, file);
    fwrite(&enabled, sizeof(enabled), 1, file);
    fwrite(adpcmValue, 4, sizeof(adpcmValue) / 4, file);
    fwrite(adpcmLoopValue, 4, sizeof(adpcmLoopValue) / 4, file);
    fwrite(adpcmIndex, 1, sizeof(adpcmIndex), file);
    fwrite(adpcmLoopIndex, 1, sizeof(adpcmLoopIndex), file);
    fwrite(adpcmToggle, sizeof(bool), sizeof(adpcmToggle) / sizeof(bool), file);
    fwrite(dutyCycles, 1, sizeof(dutyCycles), file);
    fwrite(noiseValues, 2, sizeof(noiseValues) / 2, file);
    fwrite(soundCurrent, 4, sizeof(soundCurrent) / 4, file);
    fwrite(soundTimers, 2, sizeof(soundTimers) / 2, file);
    fwrite(sndCapCurrent, 4, sizeof(sndCapCurrent) / 4, file);
    fwrite(sndCapTimers, 2, sizeof(sndCapTimers) / 2, file);
    fwrite(gbaSoundCntL, 1, sizeof(gbaSoundCntL), file);
    fwrite(gbaSoundCntH, 2, sizeof(gbaSoundCntH) / 2, file);
    fwrite(gbaSoundCntX, 2, sizeof(gbaSoundCntX) / 2, file);
    fwrite(&gbaMainSoundCntL, sizeof(gbaMainSoundCntL), 1, file);
    fwrite(&gbaMainSoundCntH, sizeof(gbaMainSoundCntH), 1, file);
    fwrite(&gbaMainSoundCntX, sizeof(gbaMainSoundCntX), 1, file);
    fwrite(&gbaSoundBias, sizeof(gbaSoundBias), 1, file);
    fwrite(soundCnt, 4, sizeof(soundCnt) / 4, file);
    fwrite(soundSad, 4, sizeof(soundSad) / 4, file);
    fwrite(soundTmr, 2, sizeof(soundTmr) / 2, file);
    fwrite(soundPnt, 2, sizeof(soundPnt) / 2, file);
    fwrite(soundLen, 4, sizeof(soundLen) / 4, file);
    fwrite(&mainSoundCnt, sizeof(mainSoundCnt), 1, file);
    fwrite(&soundBias, sizeof(soundBias), 1, file);
    fwrite(sndCapCnt, 1, sizeof(sndCapCnt), file);
    fwrite(sndCapDad, 4, sizeof(sndCapDad) / 4, file);
    fwrite(sndCapLen, 2, sizeof(sndCapLen) / 2, file);
    SaveStates::writeFifo(gbaFifos[0], file);
    SaveStates::writeFifo(gbaFifos[1], file);
}

void Spu::loadState(FILE *file) {
    deferOn = 0; // dec13 spu-late: the loaded event is the next sample's (nothing deferred in a state)
    winLen = 0; // spu2: a window is dropped (everything it decoded ahead is replaced)
    endMask = 0;
    // Read state data from the file
    fread(&gbaFrameSequencer, sizeof(gbaFrameSequencer), 1, file);
    fread(gbaSoundTimers, 4, sizeof(gbaSoundTimers) / 4, file);
    fread(gbaEnvelopes, 1, sizeof(gbaEnvelopes), file);
    fread(gbaEnvTimers, 1, sizeof(gbaEnvTimers), file);
    fread(&gbaSweepTimer, sizeof(gbaSweepTimer), 1, file);
    fread(&gbaWaveDigit, sizeof(gbaWaveDigit), 1, file);
    fread(&gbaNoiseValue, sizeof(gbaNoiseValue), 1, file);
    fread(gbaWaveRam, 1, sizeof(gbaWaveRam), file);
    fread(&gbaSampleA, sizeof(gbaSampleA), 1, file);
    fread(&gbaSampleB, sizeof(gbaSampleB), 1, file);
    fread(&enabled, sizeof(enabled), 1, file);
    fread(adpcmValue, 4, sizeof(adpcmValue) / 4, file);
    fread(adpcmLoopValue, 4, sizeof(adpcmLoopValue) / 4, file);
    fread(adpcmIndex, 1, sizeof(adpcmIndex), file);
    fread(adpcmLoopIndex, 1, sizeof(adpcmLoopIndex), file);
    fread(adpcmToggle, sizeof(bool), sizeof(adpcmToggle) / sizeof(bool), file);
    fread(dutyCycles, 1, sizeof(dutyCycles), file);
    fread(noiseValues, 2, sizeof(noiseValues) / 2, file);
    fread(soundCurrent, 4, sizeof(soundCurrent) / 4, file);
    fread(soundTimers, 2, sizeof(soundTimers) / 2, file);
    fread(sndCapCurrent, 4, sizeof(sndCapCurrent) / 4, file);
    fread(sndCapTimers, 2, sizeof(sndCapTimers) / 2, file);
    fread(gbaSoundCntL, 1, sizeof(gbaSoundCntL), file);
    fread(gbaSoundCntH, 2, sizeof(gbaSoundCntH) / 2, file);
    fread(gbaSoundCntX, 2, sizeof(gbaSoundCntX) / 2, file);
    fread(&gbaMainSoundCntL, sizeof(gbaMainSoundCntL), 1, file);
    fread(&gbaMainSoundCntH, sizeof(gbaMainSoundCntH), 1, file);
    fread(&gbaMainSoundCntX, sizeof(gbaMainSoundCntX), 1, file);
    fread(&gbaSoundBias, sizeof(gbaSoundBias), 1, file);
    fread(soundCnt, 4, sizeof(soundCnt) / 4, file);
    fread(soundSad, 4, sizeof(soundSad) / 4, file);
    fread(soundTmr, 2, sizeof(soundTmr) / 2, file);
    fread(soundPnt, 2, sizeof(soundPnt) / 2, file);
    fread(soundLen, 4, sizeof(soundLen) / 4, file);
    fread(&mainSoundCnt, sizeof(mainSoundCnt), 1, file);
    fread(&soundBias, sizeof(soundBias), 1, file);
    fread(sndCapCnt, 1, sizeof(sndCapCnt), file);
    deferGate(); // integ/spu: runSample's test for the loaded capture units (deferOn is 0 above)
    fread(sndCapDad, 4, sizeof(sndCapDad) / 4, file);
    fread(sndCapLen, 2, sizeof(sndCapLen) / 2, file);
    SaveStates::readFifo(gbaFifos[0], file);
    SaveStates::readFifo(gbaFifos[1], file);
    rebuildDerived(); // the fast path's derived values are not in the state
#ifdef SPU_CHECK
    syncShadow();
#endif
    lateResync(); // ev1 spuev: the next sample from the queued event (SaveStates::saveState mixed the ones due)
#if SPU_SILENT_OK
    if (silent) { // spu3: everything anchored at now again (mode 2: the grid from the queued event, which moves)
        if (silent == 2) silGrid();
        silEnter(true);
    }
#endif
#if !defined(SPU_UNIT_CORE)
    // spu3: a state saved in silent mode 2 has the SPU's event at a later sample; every other mode has it at the next
    // sample after now (this changes nothing for the others' states: their event is at most 1024 cycles on)
    uint32_t b, g = core->globalCycles;
    if (silent != 2 && !lateN && spuQueued(core, b) && (int32_t)(b - g) > 1024) {
        core->unschedule(NDS_SPU_SAMPLE);
        core->schedule(NDS_SPU_SAMPLE, b - 1024 * ((b - g - 1) / 1024) - g);
    }
#endif
}

uint32_t *Spu::getSamples(int count) {
    // Initialize the buffers
    if (bufferSize != count) {
        delete[] bufferIn;
        delete[] bufferOut;
        bufferIn = new uint32_t[count];
        bufferOut = new uint32_t[count];
        bufferSize = count;
        bufferPointer = 0;
    }

    bool wait;

    // If FPS limit is enabled, try to wait until the buffer is filled
    // If the emulation isn't full speed, waiting would starve the audio buffer
    // So if it's taking too long, just let it play an empty buffer
    if (Settings::fpsLimiter == 2) { // Accurate
        std::chrono::steady_clock::time_point waitTime = std::chrono::steady_clock::now();
        wait = false;

        // Use a while loop to constantly check if the wait condition has been satisfied
        // This is wasteful, but ensures a swift break from the wait state
        while (!ready.load()) {
            if (std::chrono::steady_clock::now() - waitTime > std::chrono::microseconds(1000000 / 60)) {
                wait = true;
                break;
            }
        }
    }
    else { // Disabled/Light
        // Use a condition variable to save CPU cycles
        // This might take longer than expected due to the OS scheduler and other factors
        std::unique_lock<std::mutex> lock(mutex2);
        wait = !cond2.wait_for(lock, std::chrono::microseconds(1000000 / 60), [&]{ return ready.load(); });
    }

    uint32_t *out = new uint32_t[count];
    
    if (wait) {
        // Fill the output buffer with the last played sample to prevent crackles when running slow
        for (int i = 0; i < count; i++)
            out[i] = bufferOut[count - 1];
    }
    else {
        // Fill the output buffer with new data
        memcpy(out, bufferOut, count * sizeof(uint32_t));
    }

    { // Signal that the buffer was played
        std::lock_guard<std::mutex> guard(mutex1);
        ready.store(false);
        cond1.notify_one();
    }

    return out;
}

void Spu::runGbaSample() {
    // Push a dummy sample if disabled and schedule the next one
    core->schedule(GBA_SPU_SAMPLE, 512);
    if (!Settings::emulateAudio) return pushSample(0, 0);

    // Generate an audio sample
    int32_t sampleLeft = 0, sampleRight = 0;
    if (gbaMainSoundCntX & BIT(7)) {
        // Run the tone channels
        int32_t data[4] = {};
        for (int i = 0; i < 2; i++) {
            if (!(gbaMainSoundCntX & BIT(i)))
                continue;

            // Run the frequency sweeper at 128Hz when enabled (first channel only)
            if (i == 0 && gbaFrameSequencer % 256 == 128 && (gbaSoundCntL[i] & 0x70) && --gbaSweepTimer <= 0) {
                // Calculate the frequency change
                uint16_t frequency = (gbaSoundCntX[i] & 0x07FF);
                int sweep = frequency >> (gbaSoundCntL[i] & 0x07);
                if (gbaSoundCntL[i] & BIT(3)) sweep = -sweep;

                // Sweep the frequency
                frequency += sweep;

                if (frequency < 0x800) {
                    // Set the new frequency and reload the sweep timer
                    gbaSoundCntX[i] = (gbaSoundCntX[i] & ~0x07FF) | frequency;
                    gbaSweepTimer = (gbaSoundCntL[i] & 0x70) >> 4;
                }
                else {
                    // Disable the channel if the frequency is too high
                    gbaMainSoundCntX &= ~BIT(i);
                    continue;
                }
            }

            // Decrement and reload the sound timer
            gbaSoundTimers[i] -= 4;
            while ((gbaSoundTimers[i]) <= 0)
                gbaSoundTimers[i] += 2048 - (gbaSoundCntX[i] & 0x07FF);

            // Determine the point in the duty cycle where the sample switches from low to high
            int duty;
            switch ((gbaSoundCntH[i] & 0x00C0) >> 6) {
                case 0: duty = (2048 - (gbaSoundCntX[i] & 0x07FF)) * 7 / 8; break;
                case 1: duty = (2048 - (gbaSoundCntX[i] & 0x07FF)) * 6 / 8; break;
                case 2: duty = (2048 - (gbaSoundCntX[i] & 0x07FF)) * 4 / 8; break;
                case 3: duty = (2048 - (gbaSoundCntX[i] & 0x07FF)) * 2 / 8; break;
            }

            // Set the sample to low or high based on the position in the duty cycle
            data[i] = (gbaSoundTimers[i] < duty) ? -0x80 : 0x80;

            // Run the length counter at 256Hz when enabled
            if (gbaFrameSequencer % 128 == 0 && (gbaSoundCntX[i] & BIT(14)) && (gbaSoundCntH[i] & 0x003F)) {
                // Decrement the length counter
                gbaSoundCntH[i] = (gbaSoundCntH[i] & ~0x003F) | ((gbaSoundCntH[i] & 0x003F) - 1);

                // Disable the channel when the counter hits zero
                if ((gbaSoundCntH[i] & 0x003F) == 0)
                    gbaMainSoundCntX &= ~BIT(i);
            }

            // Run the envelope timer at 64Hz
            if (gbaFrameSequencer == 448 && --gbaEnvTimers[i] <= 0) {
                if (gbaEnvTimers[i] == 0) {
                    // Adjust the envelope volume if the timer period was non-zero
                    if ((gbaSoundCntH[i] & BIT(11)) && gbaEnvelopes[i] < 15)
                        gbaEnvelopes[i]++;
                    else if (!(gbaSoundCntH[i] & BIT(11)) && gbaEnvelopes[i] > 0)
                        gbaEnvelopes[i]--;
                }
                else {
                    // The envelope seems to reset with a period of zero?
                    gbaEnvelopes[i] = (gbaSoundCntH[i] & 0xF000) >> 12;
                }

                // Reload the envelope timer
                gbaEnvTimers[i] = (gbaSoundCntH[i] & 0x0700) >> 8;
            }

            // Apply the envelope volume
            data[i] = data[i] * gbaEnvelopes[i] / 15;
        }

        // Run the wave channel
        if ((gbaMainSoundCntX & BIT(2)) && (gbaSoundCntL[1] & BIT(7))) {
            // Decrement and reload the sound timer
            // Each reload increases the current wave digit
            gbaSoundTimers[2] -= 64;
            while ((gbaSoundTimers[2]) <= 0) {
                gbaSoundTimers[2] += (2048 - (gbaSoundCntX[2] & 0x07FF));
                gbaWaveDigit = (gbaWaveDigit + 1) % 64;
            }

            // Determine which wave RAM bank to read from
            // If the dimension is set to 2, samples from the other bank will play after the first 32 samples
            int bank = (gbaSoundCntL[1] & BIT(6)) >> 6;
            if ((gbaSoundCntL[1] & BIT(5)) && gbaWaveDigit >= 32)
                bank = !bank;

            // Read the current 4-bit sample from the wave RAM
            data[2] = gbaWaveRam[bank][(gbaWaveDigit % 32) / 2];
            if (gbaWaveDigit & 1)
                data[2] &= 0x0F;
            else
                data[2] >>= 4;

            // Run the length counter at 256Hz when enabled
            if (gbaFrameSequencer % 128 == 0 && (gbaSoundCntX[2] & BIT(14)) && (gbaSoundCntH[2] & 0x00FF)) {
                // Decrement the length counter
                gbaSoundCntH[2] = (gbaSoundCntH[2] & ~0x00FF) | ((gbaSoundCntH[2] & 0x00FF) - 1);

                // Disable the channel when the counter hits zero
                if ((gbaSoundCntH[2] & 0x00FF) == 0)
                    gbaMainSoundCntX &= ~BIT(2);
            }

            // Apply volume
            // If bit 15 is set, the volume shift is overridden and 75% is forced
            switch ((gbaSoundCntH[2] & 0xE000) >> 13) {
                case 0: data[2] >>= 4; break;
                case 1: data[2] >>= 0; break;
                case 2: data[2] >>= 1; break;
                case 3: data[2] >>= 2; break;
                default: data[2] = data[2] * 3 / 4; break;
            }

            // Convert the sample to an 8-bit value
            data[2] = (data[2] * 0x100 / 0xF);
        }

        // Run the noise channel
        if (gbaMainSoundCntX & BIT(3)) {
            // Decrement and reload the sound timer
            // Each reload advances the random generator
            gbaSoundTimers[3] -= 16;
            while ((gbaSoundTimers[3]) <= 0) {
                int divisor = (gbaSoundCntX[3] & 0x0007) * 16;
                if (divisor == 0) divisor = 8;
                gbaSoundTimers[3] += (divisor << ((gbaSoundCntX[3] & 0x00F0) >> 4));

                // Advance the random generator and save the carry bit to bit 15
                gbaNoiseValue &= ~BIT(15);
                if (gbaNoiseValue & BIT(0))
                    gbaNoiseValue = BIT(15) | ((gbaNoiseValue >> 1) ^ ((gbaSoundCntH[3] & BIT(3)) ? 0x60 : 0x6000));
                else
                    gbaNoiseValue >>= 1;
            }

            // Set the sample to low or high based on the last carry bits
            data[3] = (gbaNoiseValue & BIT(15)) ? 0x80 : -0x80;

            // Run the length counter at 256Hz when enabled
            if (gbaFrameSequencer % 128 == 0 && (gbaSoundCntX[3] & BIT(14)) && (gbaSoundCntH[3] & 0x003F)) {
                // Decrement the length counter
                gbaSoundCntH[3] = (gbaSoundCntH[3] & ~0x003F) | ((gbaSoundCntH[3] & 0x003F) - 1);

                // Disable the channel when the counter hits zero
                if ((gbaSoundCntH[3] & 0x003F) == 0)
                    gbaMainSoundCntX &= ~BIT(3);
            }

            // Run the envelope timer at 64Hz
            if (gbaFrameSequencer == 448 && --gbaEnvTimers[2] <= 0) {
                if (gbaEnvTimers[2] == 0) {
                    // Adjust the envelope volume if the timer period was non-zero
                    if ((gbaSoundCntH[3] & BIT(11)) && gbaEnvelopes[2] < 15)
                        gbaEnvelopes[2]++;
                    else if (!(gbaSoundCntH[3] & BIT(11)) && gbaEnvelopes[2] > 0)
                        gbaEnvelopes[2]--;
                }
                else {
                    // The envelope seems to reset with a period of zero?
                    gbaEnvelopes[2] = (gbaSoundCntH[3] & 0xF000) >> 12;
                }

                // Reload the envelope timer
                gbaEnvTimers[2] = (gbaSoundCntH[3] & 0x0700) >> 8;
            }

            // Apply the envelope volume
            data[3] = data[3] * gbaEnvelopes[2] / 15;
        }

        // Mix the PSG channels
        // The maximum volume is +/-0x80 per channel
        for (int i = 0; i < 4; i++) {
            // Apply the DMA mixing volume
            switch (gbaMainSoundCntH & 0x0003) {
                case 0: data[i] >>= 2; break;
                case 1: data[i] >>= 1; break;
                case 2: data[i] >>= 0; break;
            }

            // Add the data to the samples
            if (gbaMainSoundCntL & BIT(12 + i))
                sampleLeft += data[i] * ((gbaMainSoundCntL & 0x0070) >> 4) / 7;
            if (gbaMainSoundCntL & BIT(8 + i))
                sampleRight += data[i] * (gbaMainSoundCntL & 0x0007) / 7;
        }

        // Mix FIFO channel A
        // The maximum volume is +/-0x200, achieved by shifting the data left by 2
        if (gbaMainSoundCntH & BIT(9))
            sampleLeft += gbaSampleA << ((gbaMainSoundCntH & BIT(2)) ? 2 : 1);
        if (gbaMainSoundCntH & BIT(8))
            sampleRight += gbaSampleA << ((gbaMainSoundCntH & BIT(2)) ? 2 : 1);

        // Mix FIFO channel B
        // The maximum volume is +/-0x200, achieved by shifting the data left by 2
        if (gbaMainSoundCntH & BIT(13))
            sampleLeft += gbaSampleB << ((gbaMainSoundCntH & BIT(3)) ? 2 : 1);
        if (gbaMainSoundCntH & BIT(12))
            sampleRight += gbaSampleB << ((gbaMainSoundCntH & BIT(3)) ? 2 : 1);

        // Increment the frame sequencer
        // The frame sequencer runs at 512Hz, and has 8 steps before repeating
        // Audio is generated at 32768Hz, so every multiple of 64 is a new step
        gbaFrameSequencer = (gbaFrameSequencer + 1) % 512;
    }

    // Apply sound bias and clipping, and expand samples to signed 16-bit
    sampleLeft = (std::max(0, std::min<int32_t>(0x3FF, sampleLeft + (gbaSoundBias & 0x3FF))) - 0x200) << 6;
    sampleRight = (std::max(0, std::min<int32_t>(0x3FF, sampleRight + (gbaSoundBias & 0x3FF))) - 0x200) << 6;
    pushSample(sampleLeft, sampleRight);
}

void Spu::runSample() {
#if SPU_DEFER_OK
    // dec13 spu-late (spu.h setDefer): one byte test here (deferGo: deferral on and no capture unit, or samples
    // pending), the rest out of line in deferSample (integ/spu: runSample is in the hot stretch; with capture on, as
    // in NSMB and MKDS, the plain event below costs a load and a branch more than without deferral). First, so that
    // it is a branch before the frame is pushed: deferSample tests silent mode first, and deferGo is 0 while lateN
    // is set (setLate).
    if (deferGo) { deferSample(); return; }
#endif
#if SPU_SILENT_OK
    if (__builtin_expect(silent != 0, 0)) { silentEvent(); return; } // spu3: nothing mixed
#endif
#if !defined(SPU_NOODS)
    if (__builtin_expect(lateN != 0, 0)) { // ev1 spuev: the next event N samples on, then the samples due
        core->schedule(NDS_SPU_SAMPLE, 512 * 2 * lateN);
        lateCatchUp(*lateClock);
        return;
    }
#endif
    // Schedule the next sample, then mix this one (see spu.h; DEVNOTES "SPU mixer speed")
    core->schedule(NDS_SPU_SAMPLE, 512 * 2);
    mixSample();
}

void Spu::mixSample() {
    SPU_COUNT_MIXED(1);
#if defined(SPU_NOODS)
    runSampleNoods();
#else
#ifdef SPU_STATS
    statSample();
#endif
    if (!batchMax) {
#if defined(SPU_CHECK)
        checkSample();
#else
        runSampleFast();
#endif
        return;
    }
#if defined(SPU_CHECK)
    checkWindowSample();
#else
    windowSample();
#endif
#endif
}

// ev1 spuev (spu.h): every sample whose time is <= now, each as its own event would have mixed it (at most a
// frame's worth: a bound, not a case that happens)
void Spu::setLate(uint32_t n, const uint32_t *clock) {
    if (deferOn) deferExit(*lateClock); // dec13 spu-late: the two are exclusive (spuev's own events)
    lateN = n > 1 ? (n < SPU_WIN ? n : (uint32_t)SPU_WIN) : 0;
    deferN = lateN ? 0 : deferCfg;
    deferGate();
    lateClock = clock;
    lateResync(); // (at construction nothing is queued yet: the first sample stays at 1024)
}
// The next sample to mix from the queued NDS_SPU_SAMPLE event: every sample up to now was mixed (a state save mixes
// first), the next is the first after now on that event's grid of 1024 cycles (one event a sample: the event itself)
void Spu::lateResync() {
#if !defined(SPU_UNIT_CORE)
    for (size_t i = 0; i < core->events.size(); i++)
        if (core->events[i].task == NDS_SPU_SAMPLE) {
            uint32_t b = core->events[i].cycles, g = core->globalCycles;
            nextSample = (int32_t)(b - g) > 0 ? b - 1024 * ((b - g - 1) / 1024) : b;
            return;
        }
#endif
}
__attribute__((noinline)) void Spu::lateCatchUp(uint32_t now) {
    for (uint32_t k = 0; k < SPU_WIN && (int32_t)(now - nextSample) >= 0; k++) {
        nextSample += 1024;
        mixSample();
    }
}
__attribute__((noinline)) void Spu::lateSync() {
    if (lateN) lateCatchUp(*lateClock);
    else deferExit(*lateClock);
}

// ---- dec13 spu-late: samples deferred while the ARM7 is halted (spu.h setDefer; DEVNOTES "SPU samples deferred
// while the ARM7 is halted") ----
// Why it is exact. (1) The SPU's registers are reached only by the ARM7 and its DMA (memory.cpp ioRead7/ioWrite7);
// a deferral begins only at a sample event that finds the ARM7 halted, and Interpreter::unhaltAct mixes the deferred
// samples due and puts the event back at the next sample before the ARM7 runs again (deferWake), so every ARM7
// access meets the SPU exactly as one event a sample leaves it: at the first sample after the ARM7's last slice check
// point (interp.c's slice driver; the old spuev path met it at the access's own time instead, which moved 1.1% of
// Platinum's accesses one sample). A DMA's access (an event at its time) first mixes the samples due (syncLate).
// integ/r2: with the key sndhle on, the audible SND HLE (hle/snd_hle.cpp) reads and writes the registers while the
// ARM7 stays halted, from its own event and from the ARM9's wake word: not an ARM7 access, so (1) does not cover it.
// Its sndHleSpuSync first mixes every sample whose time is <= now in both modes (the deferred ones, and a sample whose
// event is due but still queued), so both leave it the same SPU (ev_switch test_defer_hle, snd_shadow_games defer).
// (2) The deferred samples read no guest memory and store nothing: no capture unit runs and every enabled channel
// is decoded ahead in the open window (memoDecodedSamples' rule), or no channel is enabled; their output depends
// only on the window's sums, the registers (unchanged: no access) and the ring. (3) The next window starts at an
// event at its own sample's time, as with one event a sample, so the channels read their data at the same times.
void Spu::setDefer(uint32_t n, const uint32_t *clock) {
#if SPU_DEFER_OK
    if (deferOn) deferExit(*lateClock);
    deferCfg = n > 1 ? (n < SPU_WIN ? n : (uint32_t)SPU_WIN) : 0;
    deferN = lateN ? 0 : deferCfg;
    if (clock) lateClock = clock;
    if (!lateClock) deferN = deferCfg = 0;
    deferGate();
#else
    (void)n; (void)clock;
#endif
}

#if !defined(SPU_UNIT_CORE)
void spu_defer_wake(Core *core) { core->interpreter[1].spuWake = 0; core->spu.deferWake(); }
#endif

// After a sample's mix at an event: how many of the next samples may go without one (0: the next sample's event)
uint32_t Spu::deferAhead() const {
    if (!core->interpreter[1].halted || capturing() || silent) return 0;
    uint32_t r;
    if (winLen) {
        if (enabled & ~winA) return 0; // a channel mixed at its sample reads its data then
        r = winLen - winPos;           // the rest of the window; the next sample after it starts the next one
    }
    else if (!enabled) r = deferN;     // nothing plays: the bias alone (no window to start)
    else return 0;                     // (no windows: spubatch off, DSi mode, data outside main RAM / ARM7 WRAM)
    return r < deferN ? r : deferN;
}

// runSample while deferGo: only where samples are pending or may be deferred after this one (the ARM7 halted, no
// capture) deferEvent, otherwise the plain event (NSMB's and MKDS's capture: +8,600 instructions a frame through
// deferEvent at every sample, DEVNOTES). The capture test first: it is on the SPU's own lines.
__attribute__((noinline)) void Spu::deferSample() {
#if SPU_SILENT_OK
    if (__builtin_expect(silent != 0, 0)) { silentEvent(); return; } // (runSample's order: spu3 first)
#endif
    if (deferOn || (deferN && !capturing() && core->interpreter[1].halted)) { deferEvent(); return; }
    core->schedule(NDS_SPU_SAMPLE, 512 * 2);
    mixSample();
}

// runSample with deferral on: the samples deferred before this event's (all of them: it is at deferEnd), this one,
// then the next event at the next sample or, while the ARM7 is halted, after the samples that may be deferred
__attribute__((noinline)) void Spu::deferEvent() {
    uint32_t now = *lateClock;
    if (deferOn) {
        deferRun((deferEnd - nextSample) >> 10);
        deferOn = 0;
    }
    mixSample();
    nextSample = now + 1024;
    uint32_t r = deferAhead();
    if (r) {
        deferOn = 1;
        deferEnd = now + 1024 * (r + 1);
    }
    core->interpreter[1].spuWake = (uint8_t)deferOn; // unhaltAct's test (spu_defer_wake clears it)
    core->schedule(NDS_SPU_SAMPLE, 1024 * (r + 1));
}

// The deferred samples whose time is <= now, in order (the last one before deferEnd at most: the event's own sample
// is the event's); all of them done: the queued event is the next sample's, as with one event a sample
__attribute__((noinline)) void Spu::deferMix(uint32_t now) {
    if (!deferOn || (int32_t)(now - nextSample) < 0) return;
    uint32_t n = ((now - nextSample) >> 10) + 1, left = (deferEnd - nextSample) >> 10;
    if (n >= left) {
        n = left;
        deferOn = 0;
    }
    nextSample += n << 10;
    deferRun(n);
}

// A register access (the ARM7's DMA), the ARM7's wake-up, a state save, a switch of mode: the samples due, then the
// event back at the next sample (later deferrals start again at an event that finds the ARM7 halted)
__attribute__((noinline)) void Spu::deferExit(uint32_t now) {
    deferMix(now);
    if (!deferOn) return;
    deferOn = 0;
    core->unschedule(NDS_SPU_SAMPLE);
    core->schedule(NDS_SPU_SAMPLE, nextSample - now);
}

// n deferred samples: the open window's sums through the output stage in one loop (windowSample's work for a sample
// whose channels are all decoded ahead, with no capture, no output selection and no one-shot end in the run), the
// bias alone when nothing plays; anything else sample by sample (windowSample / runSampleFast: pure here too)
void Spu::deferRun(uint32_t n) {
    if (!n) return;
    if (Settings::emulateAudio && !bufferSize && !capturing() && !(mainSoundCnt & 0x0F00)) {
        if (winLen && !endMask && !(enabled & ~winA) && n <= winLen - winPos) {
            SPU_COUNT_MIXED(n); // (fe_sound's spu3 count: deferred samples are mixed samples)
            outputRun(&winMix[winPos * 2], n);
            winPos += n;
            if (winPos == winLen) winLen = 0;
            return;
        }
        if (!winLen && !enabled) {
            if (!hotOwner) { // (runSampleFast's)
                for (int i = 0; i < 16; i++) canonToHot(i);
                hotOwner = true;
            }
            SPU_COUNT_MIXED(n);
            outputRun(nullptr, n);
            return;
        }
    }
    while (n--) mixSample();
}

// outputSample over n mixer pairs (mix: left, right a sample; null: zeros): master volume, bias, clipping, the ring
void Spu::outputRun(const int32_t *mix, uint32_t n) {
    int16_t *ring = tapRing;
    if (!ring) return; // (outputSample stores nothing else: no buffer, bufferSize 0)
    const int32_t mv = mainSoundCnt & 0x007F, bias = soundBias;
    const bool b16 = Settings::audio16Bit;
    uint32_t w = tapWrite;
    for (uint32_t k = 0; k < n; k++) {
        int32_t l = 0, r = 0;
        if (mix) {
            l = mix[k * 2];
            r = mix[k * 2 + 1];
            if (mv == 127) {
                l >>= 8;
                r >>= 8;
            } else if (l | r) {
                l = spuMaster(l, mv);
                r = spuMaster(r, mv);
            }
        }
        if (b16) {
            l = std::max(0, std::min<int32_t>(0xFFFF, l + (bias << 6))) - 0x8000;
            r = std::max(0, std::min<int32_t>(0xFFFF, r + (bias << 6))) - 0x8000;
        } else {
            l = (std::max(0, std::min<int32_t>(0x3FF, (l >> 6) + bias)) - 0x200) * 64;
            r = (std::max(0, std::min<int32_t>(0x3FF, (r >> 6) + bias)) - 0x200) * 64;
        }
        ring[w * 2] = (int16_t)l;
        ring[w * 2 + 1] = (int16_t)r;
        w = (w + 1) & (TAP_FRAMES - 1);
    }
    tapWrite = w;
    tapCount = tapCount + n < (uint32_t)TAP_FRAMES ? tapCount + n : (uint32_t)TAP_FRAMES;
}

// ---- spu3: silent mode (spu.h; DEVNOTES "No sound device: no mixing") ----
// What the game can read of the SPU does not depend on any sample value: SOUNDxCNT's busy bit falls when a one-shot
// channel's position reaches its end, SNDCAPxCNT's bit 7 when a one-shot capture unit's does, and the positions move
// by the timers alone. So without anyone listening nothing is read, decoded, mixed or stored; each channel keeps the
// state it had after sample sAnchor (Hot's position and timer, the duty counter) and is brought to the present by
// arithmetic when something needs it (a register write to it, a state save, the switch back, every SIL_REBASE
// samples). A one-shot end's sample is computed when the channel is set up (silPlan) and its event clears the bit at
// that sample, as the mixer would. The ADPCM decoder (value, index, the loop values) and the noise generator are kept
// behind (dec, noisePend) and brought up to date, exactly, only by a state save, the switch back to mixing, a new
// start that needs the old loop values, or a change of the data's layout while the channel plays. The capture units
// store nothing (DEVNOTES: what NSMB's and MKDS's ARM9 does with what it reads there). Mode 2 also drops the event
// of every sample: one event at the next sample where something is due.
// Samples between re-anchorings of every channel (mode 1: an observable of its own; mode 2: done at the first event
// after it), the longest a mode-2 event is put off (sKeep: so that re-anchorings come; < 2^28 cycles on), and how far
// ahead an end is planned (beyond both: planned again at a re-anchoring). A channel's anchor is then at most 2^18
// samples old: 512 x m < 2^28 in silTimer.
enum { SIL_REBASE = 1u << 17, SIL_KEEP = 1u << 17, SIL_PLAN = 1u << 18 };

// The timer over m samples (m <= SIL_REBASE) from T with reload tmr: the steps it takes, and the timer after them.
// NooDS adds 512 a sample and at an overflow of the 16-bit counter adds tmr, and again while that overflows: the
// counter's first overflow comes d = 0x10000 - T cycles on, then one every r = 0x10000 - tmr (spu.cpp stepPcm's n).
static inline uint32_t silTimer(uint32_t T, uint32_t tmr, uint32_t m, uint16_t &out) {
    uint32_t x = m << 9, d = 0x10000 - T;
    if (x < d) { out = (uint16_t)(T + x); return 0; }
    uint32_t r = 0x10000 - tmr, v = x - d, q = v / r;
    out = (uint16_t)(tmr + v - q * r);
    return q + 1;
}
// The samples after which the k-th step (k >= 1) has been taken: the least m with 512 m >= d + (k - 1) r
static inline uint64_t silSamplesFor(uint32_t T, uint32_t tmr, uint32_t k) {
    uint64_t need = (uint64_t)(0x10000 - T) + (uint64_t)(k - 1) * (0x10000 - tmr);
    return (need + 511) >> 9;
}
// Positions in units (bytes for PCM8 / PCM16 and the capture units, nibbles 2 x cur + toggle for ADPCM), 1 << sh a
// step, e the end, l the loop position (where NooDS puts a looping one when a step reaches e). Steps from p until
// one reaches the end (NooDS tests after every step; already at or past it: the first step does)
static inline uint32_t silToEnd(uint32_t p, uint32_t e, uint32_t sh) {
    return p < e ? ((e - p) + (1u << sh) - 1) >> sh : 1;
}
// The position after k steps of a looping one (or of any before its end): at the end it goes to l, then around
// the loop of silToEnd(l, e) steps
static inline uint32_t silAdvance(uint32_t p, uint32_t e, uint32_t l, uint32_t sh, uint32_t k) {
    uint32_t j = silToEnd(p, e, sh);
    if (k < j) return p + (k << sh);
    return l + (((k - j) % silToEnd(l, e, sh)) << sh);
}

#if defined(SPU_UNIT_CORE)
static bool spuQueued(Core *c, uint32_t &t) { t = c->spuEventAt; return c->spuEventQueued; }
static bool spuHleQueued(Core *c, uint32_t &t, uint32_t &now) {
    t = c->hleEventAt;
    now = c->clock ? *c->clock : 0;
    return c->hleEventQueued;
}
#else
static bool spuQueued(Core *c, uint32_t &t) {
    for (size_t i = 0; i < c->events.size(); i++)
        if (c->events[i].task == NDS_SPU_SAMPLE) { t = c->events[i].cycles; return true; }
    return false;
}
// p60/A3: the audible SND HLE's event (snd_hle.h ARM7_SND_HLE = GBA_SPU_SAMPLE's slot; in NDS mode a queued one is the
// audible driver's: sndHleLoadEnd drops any other) and the time now
static bool spuHleQueued(Core *c, uint32_t &t, uint32_t &now) {
    if (!c->sndHle || c->gbaMode) return false;
    now = c->globalCycles;
    for (size_t i = 0; i < c->events.size(); i++)
        if (c->events[i].task == GBA_SPU_SAMPLE) { t = c->events[i].cycles; return true; }
    return false;
}
#endif

// p60/A3: a window's length (n without the HLE, up to cap with it) so that it ends at the audible SND HLE's next event.
// Its periodic iteration (snd_hle.cpp iterate, 192 Hz: 3.2 a frame) writes the channels' registers after sndHleSpuSync
// has mixed every sample whose time is <= its time; a window still open then was rewound (its decode thrown away, the
// samples played decoded again, then windows of 4, 8, ...: 15% of Platinum's decode). A window whose last sample is
// the last at or before the event's time is closed by then. Only the window's length changes (rule 1 of "Sound mixed
// in batches": nothing the game sees depends on it); a write the HLE makes at another time (an ARM9 wake word, an
// event that ran late) or by the ARM7 rewinds as before.
static inline uint32_t spuHleWindow(Core *core, uint32_t n, uint32_t cap) {
    uint32_t t, now;
    if (!spuHleQueued(core, t, now)) return n;
    uint32_t d = t - now;
    if ((int32_t)d < 0) return n;
    d = (d >> 10) + 1; // the samples at now, now + 1024, ... up to the event's time
    return d < cap ? d : cap;
}

// A byte of sample data for a decoder brought up to date: through the ARM7's page map only (a read of an unmapped
// page, the I/O registers among them, could have side effects at a time the mixer would not have read it: 0)
static inline uint8_t silRead8(Core *core, uint32_t a) {
    if (a >= SPU_MAP_BYTES) return 0;
    const uint8_t *pg = core->memory.readMap7[a >> 12];
    return pg ? pg[a & 0xFFF] : 0;
}

void Spu::setSilent(uint32_t mode) {
#if SPU_SILENT_OK
    if (mode > 2) mode = 2;
    if (mode == 2 && !lateClock) mode = 1;
    if (mode == silent) return;
    if (silent) { // leave: everything up to now, exact; then an event every sample again from the next one
        silFlush();
        if (silent == 2) {
            core->unschedule(NDS_SPU_SAMPLE);
            core->schedule(NDS_SPU_SAMPLE, nextSample - *lateClock);
        }
        silent = 0;
        if (!mode) return; // (the Hot records are the state: hotOwner)
    }
    if (lateN) { lateCatchUp(*lateClock); lateN = 0; } // (the silent modes have their own events)
    if (deferOn) deferExit(*lateClock); // dec13 spu-late: the deferred samples, the event back at the next sample
    rewind();
    silent = mode;
    if (mode == 2) silGrid();
    silEnter(true);
#else
    (void)mode;
#endif
}

// Mode 2: the grid of sample times from the queued event (the next sample's time after now) and its sample
void Spu::silGrid() {
    uint32_t b, g = lateClock ? *lateClock : 0;
    sHaveQ = spuQueued(core, b);
    if (!sHaveQ) return;
    nextSample = (int32_t)(b - g) > 0 ? b - 1024 * ((b - g - 1) / 1024) : b;
    sQueued = sNow + 1 + ((b - nextSample) >> 10);
}

// Every channel and unit anchored at now, nothing behind, the ends planned (entering, or a state load)
void Spu::silEnter(bool queue) {
    if (!hotOwner) {
        for (int i = 0; i < 16; i++) canonToHot(i);
        hotOwner = true;
    }
    sEndBits = 0;
    capEndBits = 0;
    decOldMask = 0;
    for (int i = 0; i < 16; i++) {
        sAnchor[i] = sNow;
        dec[i].pending = 0;
        silPlan(i);
    }
    noisePend[0] = noisePend[1] = 0;
    for (int u = 0; u < 2; u++) {
        capAnchor[u] = sNow;
        silCapPlan(u);
    }
    sRebase = sNow + SIL_REBASE;
    // mode 2: the queued event stays where it is (a state's own, or the next sample's), so a run from a state
    // schedules as the run that saved it; it re-anchors and is put off by SIL_KEEP at most from then on
    sKeep = silent == 2 && sHaveQ ? sQueued : sNow + SIL_KEEP;
    silNextObs();
    if (queue) silQueue();
}

// Everything brought to now, exactly: positions, timers, the decoders and the noise generators (a state save, the
// switch back to mixing). Changes nothing the game can see.
void Spu::silFlush() {
    uint32_t s = silNow();
    silSyncAll(s);
    for (int i = 0; i < 16; i++) silDecFlush(i);
    silNoiseFlush(14);
    silNoiseFlush(15);
}

// Mode 2: the samples whose time has come (Core::globalCycles = the access's or the event's time); their ends
void Spu::silAdvanceClock(uint32_t now) {
    if ((int32_t)(now - nextSample) < 0) return;
    uint32_t k = 1 + ((now - nextSample) >> 10);
    sNow += k;
    nextSample += k << 10;
    if ((int32_t)(sObs - sNow) <= 0) silObs(sNow);
}

uint32_t Spu::silNow() {
    if (silent == 2) silAdvanceClock(*lateClock);
    return sNow;
}

// The SPU event in a silent mode. Mode 1: every sample, as when mixing (the same slices). Mode 2: at sObs only.
void Spu::silentEvent() {
    if (silent == 1) {
        core->schedule(NDS_SPU_SAMPLE, 512 * 2);
        if (++sNow == sObs) silObs(sNow);
        return;
    }
    silAdvanceClock(*lateClock);
    if ((int32_t)(sRebase - sNow) <= 0) silObs(sNow); // (the re-anchoring is done at events only)
    sKeep = sNow + SIL_KEEP;
    silNextObs();
    sHaveQ = false; // this event was the queued one, and the run loop takes it off after this
    silQueue();
}

// Whatever is due at sample s: the one-shot ends of channels and capture units, the re-anchoring; then the next one
void Spu::silObs(uint32_t s) {
    for (uint32_t m = sEndBits; m; m &= m - 1) {
        int i = __builtin_ctz(m);
        if ((int32_t)(sEnd[i] - s) <= 0) silChanEnd(i);
    }
    for (int u = 0; u < 2; u++)
        if (((capEndBits >> u) & 1) && (int32_t)(capEndS[u] - s) <= 0) silCapEnd(u);
    if ((int32_t)(sRebase - s) <= 0) {
        silSyncAll(s);
        for (int i = 0; i < 16; i++) silPlan(i);
        silCapPlan(0);
        silCapPlan(1);
        sRebase = s + SIL_REBASE;
    }
    silNextObs();
}

void Spu::silNextObs() {
    uint32_t best = (silent == 2 ? sKeep : sRebase) - sNow;
    for (uint32_t m = sEndBits; m; m &= m - 1) {
        uint32_t d = sEnd[__builtin_ctz(m)] - sNow;
        if (d < best) best = d;
    }
    for (int u = 0; u < 2; u++)
        if (((capEndBits >> u) & 1) && capEndS[u] - sNow < best) best = capEndS[u] - sNow;
    sObs = sNow + best;
}

// Mode 2: the event at sample sObs's time (moved when sObs moved). Not from inside the SPU's own event (its entry is
// the one the run loop takes off after it: silentEvent sets sQueued so that this only adds the next one).
void Spu::silQueue() {
    if (silent != 2 || (sHaveQ && sObs == sQueued)) return;
    if (sHaveQ) core->unschedule(NDS_SPU_SAMPLE);
    core->schedule(NDS_SPU_SAMPLE, nextSample + ((sObs - sNow - 1) << 10) - *lateClock);
    sQueued = sObs;
    sHaveQ = true;
}

void Spu::silSyncAll(uint32_t s) {
    for (int i = 0; i < 16; i++) silChanSync(i, s);
    silCapSync(0, s);
    silCapSync(1, s);
}

// A channel from its anchor to sample s (no one-shot end of it in between: silObs ran first)
void Spu::silChanSync(int i, uint32_t s) {
    uint32_t m = s - sAnchor[i];
    sAnchor[i] = s;
    if (!m || !(enabled & BIT(i))) return;
    Hot &h = hot[i];
    uint16_t t;
    uint32_t k = silTimer(h.timer, h.tmr, m, t);
    h.timer = t;
    if (!k) return;
    switch (h.kind) {
    case K_PCM8: case K_PCM16:
        h.cur = silAdvance(h.cur, h.end, h.loopPos, h.kind, k);
        break;
    case K_ADPCM: {
        uint32_t p = 2 * h.cur + h.toggle;
        silDecAdd(i, p, k);
        p = silAdvance(p, 2 * h.end, 2 * h.loopPos, 0, k);
        h.cur = p >> 1;
        h.toggle = p & 1;
        break;
    }
    case K_PSG: dutyCycles[i - 8] = (dutyCycles[i - 8] + k) & 7; break;
    case K_NOISE: noisePend[i - 14] += k; break;
    default: break; // format 3 on channels 0-7: the timer alone
    }
}

// The one-shot end at sample sEnd: the steps before it, then in its sample those up to the one that reaches the end
// (NooDS stops there: the timer as after that step's reload); busy and enabled bits clear
void Spu::silChanEnd(int i) {
    Hot &h = hot[i];
    uint32_t m = sEnd[i] - sAnchor[i], sh = h.kind == K_PCM16, p = h.kind == K_ADPCM ? 2 * h.cur + h.toggle : h.cur;
    uint32_t e = h.kind == K_ADPCM ? 2 * h.end : h.end, j = silToEnd(p, e, sh);
    uint16_t t;
    uint32_t kb = silTimer(h.timer, h.tmr, m - 1, t);
    h.timer = (uint16_t)(t + 512 + (j - kb) * h.tmr);
    if (h.kind == K_ADPCM) {
        silDecAdd(i, p, j);
        p += j;
        h.cur = p >> 1;
        h.toggle = p & 1;
    }
    else {
        h.cur = p + (j << sh);
    }
    soundCnt[i] &= ~BIT(31);
    enabled &= ~BIT(i);
    sAnchor[i] = sEnd[i];
    sEndBits &= ~BIT(i);
}

// The sample of a one-shot channel's end from its anchor (beyond the next re-anchoring: planned again there)
void Spu::silPlan(int i) {
    sEndBits &= ~BIT(i);
    const Hot &h = hot[i];
    if (!(enabled & BIT(i)) || h.kind > K_ADPCM || h.loopMode == 1) return;
    uint32_t j = h.kind == K_ADPCM ? silToEnd(2 * h.cur + h.toggle, 2 * h.end, 0) : silToEnd(h.cur, h.end, h.kind);
    uint64_t m = silSamplesFor(h.timer, h.tmr, j);
    if (m > SIL_PLAN) return;
    sEnd[i] = sAnchor[i] + (uint32_t)m;
    sEndBits |= BIT(i);
}

// The capture units: positions and timers as the channels' (the reload is channel 1 / 3's SOUNDTMR, wrap to SNDCAPDAD);
// a one-shot unit takes every step of its end's sample (NooDS's `continue`) and stops after it
void Spu::silCapSync(int u, uint32_t s) {
    uint32_t m = s - capAnchor[u];
    capAnchor[u] = s;
    if (!m || !(sndCapCnt[u] & BIT(7))) return;
    uint16_t t;
    uint32_t k = silTimer(sndCapTimers[u], soundTmr[1 + 2 * u], m, t);
    sndCapTimers[u] = t;
    if (k) sndCapCurrent[u] = silAdvance(sndCapCurrent[u], sndCapDad[u] + sndCapLen[u] * 4, sndCapDad[u],
        (sndCapCnt[u] & BIT(3)) ? 0 : 1, k);
}

void Spu::silCapEnd(int u) {
    uint16_t t;
    uint32_t k = silTimer(sndCapTimers[u], soundTmr[1 + 2 * u], capEndS[u] - capAnchor[u], t);
    sndCapTimers[u] = t;
    sndCapCurrent[u] += k << ((sndCapCnt[u] & BIT(3)) ? 0 : 1);
    sndCapCnt[u] &= ~BIT(7);
    deferGate();
    capAnchor[u] = capEndS[u];
    capEndBits &= ~BIT(u);
}

void Spu::silCapPlan(int u) {
    capEndBits &= ~BIT(u);
    if ((sndCapCnt[u] & 0x84) != 0x84) return; // on and one-shot
    uint32_t j = silToEnd(sndCapCurrent[u], sndCapDad[u] + sndCapLen[u] * 4, (sndCapCnt[u] & BIT(3)) ? 0 : 1);
    uint64_t m = silSamplesFor(sndCapTimers[u], soundTmr[1 + 2 * u], j);
    if (m > SIL_PLAN) return;
    capEndS[u] = capAnchor[u] + (uint32_t)m;
    capEndBits |= BIT(u);
}

// k more ADPCM steps from nibble position p for the decoder behind (it starts there, with the layout of now)
void Spu::silDecAdd(int i, uint32_t p, uint32_t k) {
    Dec &d = dec[i];
    if (!d.pending) {
        const Hot &h = hot[i];
        d.n = p;
        d.e2 = 2 * h.end;
        d.l2 = 2 * h.loopPos;
        d.value = h.value;
        d.index = h.index;
        d.loopMode = h.loopMode;
        d.ownsCur = 1;
    }
    d.pending += k;
}

// k of NooDS's ADPCM steps (runSampleNoods) on the decoder d, with its layout; a loop's every lap from the loop
// position starts from the same values (the loop values, saved again there unchanged), so only the last lap is
// decoded: at most the steps to the end once and one lap
void Spu::silDecRun(int i, Dec &d, uint64_t k) {
    uint32_t n = d.n, e2 = d.e2, l2 = d.l2;
    int32_t value = d.value;
    int index = d.index;
    uint64_t first = silToEnd(n, e2, 0);
    if (k > first) {
        uint64_t lap = silToEnd(l2, e2, 0);
        k = first + (k - first) % lap; // (one-shot decoders never hold steps past their end)
    }
    for (uint64_t s = 0; s < k; s++) {
        if (n == l2) { adpcmLoopValue[i] = value; adpcmLoopIndex[i] = index; } // cur at the loop position, toggle 0
        uint32_t nib = silRead8(core, n >> 1);
        nib = (n & 1) ? (nib >> 4) : (nib & 0xF);
        int32_t step = adpcmTable[index], diff = step >> 3;
        if (nib & 1) diff += step >> 2;
        if (nib & 2) diff += step >> 1;
        if (nib & 4) diff += step;
        if (nib & 8) { value += diff; if (value > 0x7FFF) value = 0x7FFF; }
        else { value -= diff; if (value < -0x7FFF) value = -0x7FFF; }
        index += indexTable[nib & 7];
        if (index < 0) index = 0;
        if (index > 88) index = 88;
        n++;
        if (n >= e2 && d.loopMode == 1) { n = l2; value = adpcmLoopValue[i]; index = adpcmLoopIndex[i]; }
    }
    d.n = n;
    d.value = value;
    d.index = (uint8_t)index;
    d.pending = 0;
}

// The decoder brought up to date: the channel's ADPCM value, index and loop values as NooDS's (its position is
// already the channel's when it still owns it; a later start of another format took the position, not these). The
// loop values an earlier play left (decOld) are decoded first only if this decoder can use them or end with them:
// when its steps reach its own loop position before its first end, NooDS saves new ones there before any use.
void Spu::silDecFlush(int i) {
    Dec &d = dec[i];
    if ((decOldMask >> i) & 1) {
        uint32_t c = d.l2 - d.n;
        if (!(d.pending && d.l2 >= d.n && c < silToEnd(d.n, d.e2, 0) && c < d.pending)) silDecOld(i);
        decOldMask &= ~BIT(i);
    }
    if (!d.pending) return;
    silDecRun(i, d, d.pending);
    hot[i].value = d.value;
    hot[i].index = d.index;
}

// The loop values of decOld: its value and index at its loop position (pending = the steps up to it)
void Spu::silDecOld(int i) {
    Dec &o = decOld[i];
    silDecRun(i, o, o.pending);
    adpcmLoopValue[i] = o.value;
    adpcmLoopIndex[i] = (int8_t)o.index;
}

// The noise generator's steps: its low 15 bits are a maximal LFSR (32,767 states but 0, which stays 0), bit 15 the
// last step's carry, so after one step the state repeats every 32,767 steps
void Spu::silNoiseFlush(int i) {
    uint64_t k = noisePend[i - 14];
    if (!k) return;
    noisePend[i - 14] = 0;
    if (k > 32768) k = 1 + (k - 1) % 32767;
    uint32_t noise = noiseValues[i - 14];
    for (uint32_t s = 0; s < k; s++) {
        noise &= ~BIT(15);
        if (noise & BIT(0)) noise = BIT(15) | ((noise >> 1) ^ 0x6000);
        else noise >>= 1;
    }
    noiseValues[i - 14] = (uint16_t)noise;
}

// startChannel in a silent mode (the channel is at now): what a start resets of the decoders behind
void Spu::silStart(int i) {
    uint32_t format = (soundCnt[i] >> 29) & 3;
    Dec &d = dec[i];
    if (d.pending) {
        if (format == 2) { // only the loop values stay, and they changed only if its steps went through its loop position
            uint32_t c = d.l2 - d.n;     // before its first end: then they are its value and index there (decOld,
            if (d.l2 >= d.n && c < silToEnd(d.n, d.e2, 0) && c < d.pending) { // decoded when needed); else the
                decOld[i] = d;          // older ones stay as they are
                decOld[i].pending = c;
                decOldMask |= BIT(i);
            }
            d.pending = 0;
        }
        else d.ownsCur = 0; // (kept: a start of another format leaves NooDS's ADPCM values as they are)
    }
    if (i >= 14 && format == 3) noisePend[i - 14] = 0; // reset to 0x7FFF
}

// After a write to channel i / capture unit u (brought to now before it): its end planned, the event moved
void Spu::silChanPost(int i) {
    silPlan(i);
    silNextObs();
    silQueue();
}
void Spu::silCapPost(int u) {
    silCapPlan(u);
    silNextObs();
    silQueue();
}

#ifdef SPU_STATS
// make pc SPU=stats (build/spustats): the SPU's register writes and its windows, cumulative, a line every 100
// frames' worth of samples on stderr (DEVNOTES "Sound mixed in batches")
static struct {
    uint64_t samples, cap, writes, wslots, lastW, inWin, windows, rewinds, redecoded, ahead, now;
} st;
void Spu::statAccess(bool write) {
    if (write) { st.writes++; if (st.lastW != st.samples) { st.wslots++; st.lastW = st.samples; } }
    if (write && winLen) { st.rewinds++; st.redecoded += winPos; }
}
void Spu::statSample() { // before the sample's event: the window state it finds
    st.samples++;
    if (capturing()) st.cap++;
    if (winLen) st.inWin++;
    else if (batchMax && enabled) st.windows++; // a window is tried (one with no channel ahead mixes at once)
    st.ahead += __builtin_popcount(winLen ? winA & enabled : 0);
    st.now += __builtin_popcount(winLen ? enabled & ~winA : enabled);
    if (st.samples % (547 * 100) == 0)
        fprintf(stderr, "spustats samples=%llu cap=%llu writes=%llu wslots=%llu inwin=%llu windows=%llu rewinds=%llu "
            "redecoded=%llu ahead=%llu now=%llu enabled=%04x cap=%02x,%02x dad=%07x,%07x len=%u,%u\n",
            (unsigned long long)st.samples, (unsigned long long)st.cap, (unsigned long long)st.writes,
            (unsigned long long)st.wslots, (unsigned long long)st.inWin, (unsigned long long)st.windows,
            (unsigned long long)st.rewinds, (unsigned long long)st.redecoded, (unsigned long long)st.ahead,
            (unsigned long long)st.now, enabled, sndCapCnt[0], sndCapCnt[1], sndCapDad[0], sndCapDad[1], sndCapLen[0],
            sndCapLen[1]);
    if (st.samples % (547 * 100) == 0)
        for (int u = 0; u < 2; u++) {
            int i = 1 + 2 * u;
            fprintf(stderr, "spustats unit %d: ch%d kind %u loop %u sad %07x pnt %u end %07x tmr %04x timer %04x cur %07x | "
                "cap tmr %04x timer %04x cur %07x end %07x locked %d\n", u, i, hot[i].kind, hot[i].loopMode, soundSad[i],
                soundPnt[i], hot[i].end, hot[i].tmr, hot[i].timer, hot[i].cur, soundTmr[i], sndCapTimers[u],
                sndCapCurrent[u], sndCapDad[u] + sndCapLen[u] * 4, (int)captureLocked(u, i));
        }
}
#endif

// ---- spu2: windows (DEVNOTES "Sound mixed in batches") ----
// What a game can see of the SPU is its registers (SOUNDxCNT's busy bit is the only one the mixer changes), the
// capture stores, and, through the frontend, the output. All of these stay at the sample's own event; only the
// channels' decoding (their position, timer, ADPCM decoder and their contribution to the mix) runs ahead, for the
// channels whose every read is of memory without side effects that no capture store of the window can reach
// (winA). A channel whose one-shot end falls in the window keeps its busy bit until that sample's event. The other
// channels (reads outside main RAM / ARM7 WRAM, or a capture unit's buffer in reach) are mixed at each event, in
// NooDS's order, before the capture. A register write and a state save first rewind the window: the winA
// channels' state at the window start comes back and they are decoded again up to the current sample. So the only
// difference from mixing at each event is the moment the winA channels read their data: up to batchMax - 1
// samples early (rule 3: a game that rewrites sample data while it plays).
void Spu::setLazy(uint32_t batch) {
    if (deferOn) deferExit(*lateClock); // dec13 spu-late: the window's deferred samples first
    rewind();
    batchMax = batch > 1 ? (batch < SPU_WIN ? batch : (uint32_t)SPU_WIN) : 0;
    winNext = batchMax;
}

// Decode the channels of winA for n samples from their present state, adding into the window's sums. A one-shot end
// clears the busy and enabled bits as in NooDS; the caller decides what the game may see of that.
uint32_t Spu::decodeAhead(uint32_t n) {
    uint32_t todo = winA, byp = (mainSoundCnt >> 12) & 3, ended = 0;
    while (todo) {
        int i = __builtin_ctz(todo);
        todo &= todo - 1;
        uint32_t ran;
        if ((i & ~2) == 1 && ((winKept >> (i >> 1)) & 1)) { // channel 1 / 3 kept apart (selection, bypass)
            int u = i >> 1;
            ran = chanBatch(i, n, winCh[u]);
            if (!((byp >> u) & 1))
                for (uint32_t s = 0; s < ran * 2; s++) winMix[s] += winCh[u][s];
        }
        else {
            ran = chanBatch(i, n, winMix);
        }
        if (ran < n || !(enabled & BIT(i))) { endAt[i] = ran - 1; ended |= BIT(i); } // ended at that sample
    }
    return ended;
}

// Main RAM: 4 MB mirrored over 0x02000000-0x02FFFFFF. The unit suite's stand-in memory mirrors one block over the
// whole address space (spu_core_stub.h), ARM7 WRAM included: its size, and every channel counts as main RAM.
#ifdef SPU_UNIT_CORE
#define SPU_MAIN_MIRROR SPU_STUB_MIRROR
#define SPU_ONE_MEMORY 1
#else
#define SPU_MAIN_MIRROR 0x400000
#define SPU_ONE_MEMORY 0
#endif

// A read range [lo, e): bit 0 inside main RAM or ARM7 WRAM (may go ahead), bit 1 inside main RAM (the stand-in
// memory of the unit suite mirrors everything: all of it counts as main RAM)
static inline uint32_t spuRangeFlags(uint32_t lo, uint32_t e) {
    if (lo >= 0x02000000 && e <= 0x03000000) return 3;
    if (lo >= 0x03800000 && e <= 0x04000000) return SPU_ONE_MEMORY ? 3 : 1;
    return 0;
}

// The bytes the channel can read but for its position: the positions SOUNDSAD to the end of its data - 1, the loop
// position (which can be at or past the end) and ADPCM's first byte (SAD + 4), PCM16's pair at a position & ~1 (so
// up to the highest position | 1); below 2^32 (SAD <= 0x07FFFFFC, (PNT + LEN) * 4 < 2^25); kept at every SOUNDSAD /
// PNT / LEN write
void Spu::updateRange(int i) {
    uint32_t lo = soundSad[i], end = hot[i].end;
    uint32_t e = (std::max(std::max(end ? end - 1 : 0, hot[i].loopPos), lo + 4) | 1) + 1;
    range[i].lo = lo;
    range[i].len = e - lo;
    range[i].flags = spuRangeFlags(lo, e);
}

// Do [alo, alo + alen) and [blo, blo + blen) (lengths above 0) share a byte of a memory of `size` bytes (a power of 2)
// mirrored over the address space? On the circle of `size` bytes, with a's start at 0 and b's at d: b starts inside a,
// or a starts inside b.
static inline bool spuMirrorOverlap(uint32_t alo, uint32_t alen, uint32_t blo, uint32_t blen, uint32_t size) {
    if (alen >= size || blen >= size) return true;
    uint32_t d = (blo - alo) & (size - 1);
    return d < alen || d == 0 || size - d < blen;
}

// dec05 memo (spu.h): the hook of the interrupt response replay. Read only.
bool Spu::memoApart(const uint32_t *pg, uint32_t mask) const {
    if (silent != 0) return true; // nothing is mixed and the capture units store nothing (silentEvent)
    if (capturing()) return false;
    if (!mask) return true;
    for (int i = 0; i < 16; i++) {
        if (!((soundCnt[i] >> 31) | ((enabled >> i) & 1))) continue;
        if (((soundCnt[i] >> 29) & 3) == 3) continue; // PSG, noise, nothing: no memory read
        uint32_t sad = soundSad[i], end = sad + (soundPnt[i] + soundLen[i]) * 4, loop = sad + soundPnt[i] * 4;
        uint32_t lo = std::min(std::min(sad, soundCurrent[i]), hot[i].cur) & ~3u;
        uint32_t hi = std::max(std::max(end, loop), std::max(std::max(soundCurrent[i], hot[i].cur), sad + 4)) + 8;
        if (hi < lo) return false;
        if (hi <= 0x02000000 || lo >= 0x03000000) continue; // no byte of main RAM (4 MB mirrored over that range)
        for (uint32_t m = mask; m; m &= m - 1)
            if (spuMirrorOverlap(lo, hi - lo, pg[__builtin_ctz(m)] << 14, 0x4000, 0x400000)) return false;
    }
    return true;
}

#ifdef SPU_UNIT_CORE
uint64_t spu_locked_tests[2];
#endif
// A channel that plays the buffer capture unit u writes, in step with it (the reverb set-up of the SDK: channel 1 / 3
// on the buffer of unit 0 / 1): both PCM16 and looping over the same bytes [B, B + L) (SOUNDSAD = SNDCAPDAD, SOUNDPNT 0,
// the same end), both one step a sample (SOUNDTMR 0xFE00 for the channel and for the unit's timer, channel 1 / 3's,
// and both timers at or above it: timer + 512 overflows once and the reload gives the timer back). Then the channel
// reads R(s) = B + (c0 - B + 2s) mod L at the window's sample s (before its step) and the unit writes W(s) = B + (w0 -
// B + 2s) mod L at s (after the mix). A read of the window sees a store of the window only if W(s1) = R(s2) for some
// s1 < s2, i.e. w0 - c0 = 2 (s2 - s1) mod L with 1 <= s2 - s1 <= n - 1; when 2 (n - 1) < L and the difference is not
// one of those, every read of the window gets what was there at the window's start: the channel may go ahead. (Same
// sample: the read comes first, as in NooDS.)
bool Spu::captureLocked(int u, int i) const {
    const Hot &h = hot[i];
    uint32_t b = sndCapDad[u], e = b + sndCapLen[u] * 4, l = e - b, n = winNext;
    if ((sndCapCnt[u] & 0x0C) || h.kind != K_PCM16 || h.loopMode != 1 || soundSad[i] != b || soundPnt[i] != 0 ||
        h.end != e || h.tmr != 0xFE00 || soundTmr[1 + 2 * u] != 0xFE00 || h.timer < 0xFE00 || sndCapTimers[u] < 0xFE00)
        return false;
    uint32_t c0 = h.cur, w0 = sndCapCurrent[u];
    if (c0 < b || c0 >= e || w0 < b || w0 >= e || ((c0 | w0 | l) & 1) || 2 * (n - 1) >= l) return false;
    uint32_t d = w0 >= c0 ? w0 - c0 : w0 + l - c0;
#ifdef SPU_UNIT_CORE
    spu_locked_tests[d == 0 || d > 2 * (n - 1)]++; // spu_mix checks that both answers come up
#endif
    return d == 0 || d > 2 * (n - 1);
}

bool Spu::startWindow() {
    if (!enabled || !Settings::emulateAudio) return false; // (nothing playing: runSampleFast's bias alone)
#ifndef SPU_UNIT_CORE
    if (core->dsiMode) return false; // (the safe ranges are the DS's)
#endif
    if (!hotOwner) {
        for (int i = 0; i < 16; i++) canonToHot(i);
        hotOwner = true;
    }
    // The bytes a channel can read in the window, [lo, lo + len): from its position (which an earlier SOUNDSAD can have
    // left anywhere while the format was 3) or SOUNDSAD to the end of its data, the loop position (which can be at or
    // past the end) and PCM16's second byte included (all below 2^32: SAD <= 0x07FFFFFC, (PNT + LEN) * 4 < 2^25). It
    // may go ahead when that is inside main RAM (0x02000000-0x02FFFFFF) or ARM7 WRAM (0x03800000-0x03FFFFFF): both
    // always mapped for the ARM7 (Memory::updateMap7) and to the same memory, so a read there has no side effect and
    // gives the byte that is there whenever it is made. PSG, noise and format 3 on channels 0-7 read nothing.
    // The range without the position is kept by register writes (updateRange); the position is nearly always inside it.
    uint32_t p = 0, inRam = 0;
    uint32_t lo[16], len[16];
    for (uint32_t todo = enabled; todo; todo &= todo - 1) {
        int i = __builtin_ctz(todo);
        const Hot &h = hot[i];
        if (h.kind >= K_PSG) continue;
        uint32_t l = range[i].lo, n = range[i].len, f = range[i].flags;
        if (h.cur - l >= n) { // outside: the range with the position
            uint32_t e = std::max(l + n, (h.cur | 1) + 1);
            l = std::min(l, h.cur) & ~3u;
            n = e - l;
            f = spuRangeFlags(l, e);
        }
        if (!(f & 1)) { p |= BIT(i); continue; }
        if (f & 2) inRam |= BIT(i);
        lo[i] = l;
        len[i] = n;
    }
    // The length: batchMax, but after a rewind 4, then doubling (a game writes its registers in bursts that span a
    // few samples: a full window after each write of a burst would be decoded for nothing); p60/A3: up to the audible
    // SND HLE's next event (spuHleWindow), and then longer than batchMax once back at it
    uint32_t n0 = winNext, n = n0;
    if (nds_spu_batch_hle) // (at most 256: endAt holds a window sample in a byte)
        n = spuHleWindow(core, n0, n0 < batchMax ? n0 : std::min<uint32_t>(std::max(nds_spu_batch_hle, batchMax), 256));
    if (capturing()) {
        winNext = n; // (captureLocked's window: this one)
        for (int u = 0; u < 2; u++) { // a capture unit's stores in this window: [cl, ch)
            if (!(sndCapCnt[u] & BIT(7))) continue;
            uint32_t cur = sndCapCurrent[u], end = sndCapDad[u] + sndCapLen[u] * 4;
            uint32_t cl = std::min(cur, sndCapDad[u]);
            uint32_t ch = (sndCapCnt[u] & BIT(2)) ? std::max(cur, end) + 1026 // one sample's steps past a one-shot end
                : std::max(cur + 2, end);                                    // (captureUnit); a loop wraps at the end
            if (cl < 0x02000000 || ch > 0x03000000) { p = enabled; break; } // not inside main RAM: nothing goes ahead
            for (uint32_t todo = inRam & ~p; todo; todo &= todo - 1) { // main RAM: 4 MB, mirrored
                int i = __builtin_ctz(todo);
                if (spuMirrorOverlap(cl, ch - cl, lo[i], len[i], SPU_MAIN_MIRROR) && !captureLocked(u, i)) p |= BIT(i);
            }
        }
        winNext = n0;
    }
    uint32_t a = enabled & ~p;
    if (!a) return false;
    uint32_t sel = mainSoundCnt & 0x0F00, byp = (mainSoundCnt >> 12) & 3;
    winNext = std::min(n0 * 2, batchMax);
    winA = a;
    winKept = sel ? 3 : byp;
    memset(winMix, 0, n * 8);
    for (int u = 0; u < 2; u++)
        if ((winKept >> u) & 1) memset(winCh[u], 0, n * 8);
    for (uint32_t todo = a; todo; todo &= todo - 1) { // the state rewindWindow goes back to
        int i = __builtin_ctz(todo);
        ck[i].h = hot[i];
        ck[i].loopValue = adpcmLoopValue[i];
        ck[i].loopIndex = adpcmLoopIndex[i];
    }
    memcpy(ckDuty, dutyCycles, sizeof ckDuty);
    memcpy(ckNoise, noiseValues, sizeof ckNoise);
    endMask = decodeAhead(n);
    for (uint32_t todo = endMask; todo; todo &= todo - 1) { // an end the game sees at its own sample: busy until then
        int i = __builtin_ctz(todo);
        enabled |= BIT(i);
        soundCnt[i] |= BIT(31);
    }
    winPos = 0;
    winLen = n;
    return true;
}

// One sample's event inside a window: the other channels now (NooDS's order), the capture, the output, the ends
// ev1: the per-sample path of a window (one call a sample, the code cold every time: the event runs between other
// work) kept to a few cache lines; the parts the games rarely need are out of line (windowOthers / windowSelect /
// windowEnds, captureUnit). The same steps in the same order as before.
void Spu::windowSample() {
    if (__builtin_expect(!winLen, 0) && !startWindow()) {
        runSampleFast();
        return;
    }
#ifdef SPU_CHECK
    winSamples++;
#endif
    uint32_t j = winPos;
    int32_t mixerLeft = winMix[j * 2], mixerRight = winMix[j * 2 + 1];
    if (__builtin_expect(enabled & ~winA, 0)) windowOthers(j, mixerLeft, mixerRight);
    if (capturing()) captureSample(mixerLeft, mixerRight);
    int32_t sampleLeft = mixerLeft, sampleRight = mixerRight;
    if (__builtin_expect(mainSoundCnt & 0x0F00, 0)) windowSelect(j, sampleLeft, sampleRight);
    outputSample(sampleLeft, sampleRight);
    if (__builtin_expect(endMask != 0, 0)) windowEnds(j);
    if (++winPos == winLen) winLen = 0;
}

void Spu::memoMixDecoded(uint32_t samples) {
    // The caller has already checked memoDecodedSamples and left the window untouched.
    SPU_COUNT_MIXED(samples);
    while (samples--) {
#ifdef SPU_STATS
        statSample();
#endif
        windowSample();
    }
}

// The channels not decoded ahead, mixed at their sample (NooDS's order)
__attribute__((noinline)) void Spu::windowOthers(uint32_t j, int32_t &mixerLeft, int32_t &mixerRight) {
    uint32_t todo = enabled & ~winA;
#if SPU_ARM_ASM
    SpuMixCtx ctx = { hot, core->memory.readMap7, this, todo, (uint32_t)(mainSoundCnt >> 12) & 3, 0, 0,
        { { 0, 0 }, { 0, 0 } } };
    spu_mix_channels_arm(&ctx);
    mixerLeft += ctx.mixL;
    mixerRight += ctx.mixR;
    for (int u = 0; u < 2; u++)
        if (((todo >> (2 * u + 1)) & 1) && ((winKept >> u) & 1)) {
            winCh[u][j * 2] = ctx.ch[u][0];
            winCh[u][j * 2 + 1] = ctx.ch[u][1];
        }
#else
    uint32_t byp = (mainSoundCnt >> 12) & 3;
    do {
        int i = __builtin_ctz(todo);
        todo &= todo - 1;
        Hot *h = &hot[i];
        int32_t data = chanSample(i, h->timer + 512);
        int32_t dataLeft = spuVol(data, h->volL, h->rnd, h->shift);
        int32_t dataRight = spuVol(data, h->volR, h->rnd, h->shift);
        if ((i & ~2) == 1 && ((winKept >> (i >> 1)) & 1)) {
            winCh[i >> 1][j * 2] = dataLeft;
            winCh[i >> 1][j * 2 + 1] = dataRight;
            if ((byp >> (i >> 1)) & 1) continue;
        }
        mixerLeft += dataLeft;
        mixerRight += dataRight;
    } while (todo);
#endif
}

// The output selection (SOUNDCNT bits 8-11)
__attribute__((noinline)) void Spu::windowSelect(uint32_t j, int32_t &sampleLeft, int32_t &sampleRight) {
    int32_t *cl = &winCh[0][j * 2], *cr = cl + 1, *dl = &winCh[1][j * 2], *dr = dl + 1;
    switch ((mainSoundCnt & 0x0300) >> 8) {
        case 1: sampleLeft = *cl; break;
        case 2: sampleLeft = *dl; break;
        case 3: sampleLeft = *cl + *dl; break;
    }
    switch ((mainSoundCnt & 0x0C00) >> 10) {
        case 1: sampleRight = *cr; break;
        case 2: sampleRight = *dr; break;
        case 3: sampleRight = *cr + *dr; break;
    }
}

// The busy bits of the channels ahead whose one-shot end is this sample
__attribute__((noinline)) void Spu::windowEnds(uint32_t j) {
    for (uint32_t m = endMask; m; m &= m - 1) {
        int i = __builtin_ctz(m);
        if (endAt[i] != j) continue;
        soundCnt[i] &= ~BIT(31);
        enabled &= ~BIT(i);
        endMask &= ~BIT(i);
    }
}

// Back to the current sample: the winA channels from the window's start, decoded again for the samples already
// played (the ends among them clear their bits again: the game saw those already); the rest of the window is dropped
void Spu::rewindWindow() {
    uint32_t j = winPos;
    winLen = 0;
    winNext = std::min<uint32_t>(4, batchMax);
    endMask = 0;
    for (uint32_t todo = winA; todo; todo &= todo - 1) {
        int i = __builtin_ctz(todo);
        hot[i] = ck[i].h;
        adpcmLoopValue[i] = ck[i].loopValue;
        adpcmLoopIndex[i] = ck[i].loopIndex;
        enabled |= BIT(i);
        soundCnt[i] |= BIT(31);
        if (i >= 14) noiseValues[i - 14] = ckNoise[i - 14]; // (channels not in winA keep theirs: mixed at each event)
        else if (i >= 8) dutyCycles[i - 8] = ckDuty[i - 8];
    }
    if (j) decodeAhead(j); // into the window's sums, which are not used again
}

// One channel over k samples, added into out (left, right a sample): chanSample's steps, sample after sample, with the channel's
// position, timer and decoder in locals for the usual cases (PCM8/PCM16: at most one step a sample below the end;
// ADPCM: one plain step a sample, not at the loop position) and chanSample's own code, on the Hot record, for every
// other sample. A one-shot end stops the channel after the sample it ends in (that sample still counts, as in
// NooDS). Returns the samples it ran. The ARM builds have it in assembler (spu_arm.S spu_batch_arm).
#if SPU_ARM_ASM
struct SpuBatchCtx { // spu_arm.S spu_batch_arm's offsets: keep in step
    Spu::Hot *h;       // 0
    int32_t *out;      // 4
    int32_t *outEnd;   // 8
    uint8_t **map;     // 12: Memory::readMap7
    Spu *spu;          // 16
    int channel;       // 20
    uint16_t *enabled; // 24
};
static_assert(offsetof(SpuBatchCtx, enabled) == 24, "spu_arm.S's SpuBatchCtx offsets");
extern "C" int32_t *spu_batch_arm(SpuBatchCtx *ctx);
#endif
uint32_t Spu::chanBatch(int i, uint32_t k, int32_t *out) {
    Hot *h = &hot[i];
    const int32_t vl = h->volL, vr = h->volR;
    const uint32_t rnd = h->rnd, shift = h->shift, tmr = h->tmr;
    uint32_t s = 0;
#if SPU_ARM_ASM
    if (h->kind <= K_ADPCM && h->end) { // spu_arm.S; a PCM sample outside a mapped page here (chanSample)
        int32_t *o = out, *e = out + k * 2;
        SpuBatchCtx c = { h, o, e, core->memory.readMap7, this, i, &enabled };
        for (;;) {
            c.out = o;
            o = spu_batch_arm(&c);
            if (o == e) return k;
            if (!(enabled & BIT(i))) return (uint32_t)(o - out) / 2; // ended (in a sample spu_arm.S mixed)
            int32_t data = chanSample(i, h->timer + 512);
            o[0] += spuVol(data, vl, rnd, shift);
            o[1] += spuVol(data, vr, rnd, shift);
            o += 2;
            if (!(enabled & BIT(i))) return (uint32_t)(o - out) / 2;
        }
    }
#endif
    if (h->kind <= K_PCM16) {
        const uint32_t size = 1 + h->kind;
        uint32_t cur = h->cur, timer = h->timer, page = ~0u;
        const uint8_t *pg = nullptr;
        for (; s < k; s++) {
            if ((cur >> 12) != page) {
                page = cur >> 12;
                pg = cur < SPU_MAP_BYTES ? core->memory.readMap7[page] : nullptr;
            }
            int32_t data;
            if (__builtin_expect(!pg, 0)) { // not a mapped page: chanSample's whole sample
                h->cur = cur;
                h->timer = timer;
                data = chanSample(i, timer + 512);
                cur = h->cur;
                timer = h->timer;
            }
            else {
                data = size == 1 ? (int32_t)(int8_t)pg[cur & 0xFFF] * 256 : *(const int16_t*)(pg + (cur & 0xFFE));
                uint32_t t = timer + 512;
                if (t <= 0xFFFF) timer = t;
                else if (t - 0x10000 + tmr <= 0xFFFF && cur + size < h->end) { cur += size; timer = t - 0x10000 + tmr; }
                else {
                    h->cur = cur;
                    stepPcm(i, t);
                    cur = h->cur;
                    timer = h->timer;
                }
            }
            out[s * 2] += spuVol(data, vl, rnd, shift);
            out[s * 2 + 1] += spuVol(data, vr, rnd, shift);
            if (__builtin_expect(!(enabled & BIT(i)), 0)) { s++; break; }
        }
        h->cur = cur;
        h->timer = timer;
        return s;
    }
    if (h->kind == K_ADPCM) {
        uint32_t cur = h->cur, timer = h->timer, toggle = h->toggle, index = h->index;
        int32_t value = h->value;
        const uint32_t end = h->end, loopPos = h->loopPos;
        uint32_t page = ~0u;
        const uint8_t *pg = nullptr;
        for (; s < k; s++) {
            int32_t data = value;
            uint32_t t = timer + 512;
            if (t <= 0xFFFF) timer = t;
            else {
                if ((cur >> 12) != page) {
                    page = cur >> 12;
                    pg = cur < SPU_MAP_BYTES ? core->memory.readMap7[page] : nullptr;
                }
                uint32_t t2 = (t & 0xFFFF) + tmr;
                if (__builtin_expect(t2 > 0xFFFF || cur == loopPos || !pg, 0)) { // stepAdpcm, on the Hot record
                    h->cur = cur; h->timer = timer; h->toggle = toggle; h->index = index; h->value = value;
                    stepAdpcm(i, t);
                    cur = h->cur; timer = h->timer; toggle = h->toggle; index = h->index; value = h->value;
                    page = ~0u;
                }
                else { // NooDS's step (spu.cpp runSampleNoods; chanSample's K_ADPCM)
                    uint32_t nib = pg[cur & 0xFFF];
                    nib = toggle ? (nib >> 4) : (nib & 0xF);
                    int32_t step = adpcmTable[index], diff = step >> 3;
                    if (nib & 1) diff += step >> 2;
                    if (nib & 2) diff += step >> 1;
                    if (nib & 4) diff += step;
                    if (nib & 8) { value += diff; if (value > 0x7FFF) value = 0x7FFF; }
                    else { value -= diff; if (value < -0x7FFF) value = -0x7FFF; }
                    int ix = (int)index + indexTable[nib & 7];
                    index = ix < 0 ? 0 : ix > 88 ? 88 : ix;
                    cur += toggle;
                    toggle ^= 1;
                    timer = t2;
                    if (__builtin_expect(cur >= end, 0)) {
                        h->cur = cur; h->toggle = toggle; h->index = index; h->value = value;
                        const uint8_t *p2 = nullptr;
                        adpcmEnd(i, h, p2);
                        cur = h->cur; toggle = h->toggle; index = h->index; value = h->value;
                        page = ~0u;
                    }
                }
            }
            out[s * 2] += spuVol(data, vl, rnd, shift);
            out[s * 2 + 1] += spuVol(data, vr, rnd, shift);
            if (__builtin_expect(!(enabled & BIT(i)), 0)) { s++; break; }
        }
        h->cur = cur; h->timer = timer; h->toggle = toggle; h->index = index; h->value = value;
        return s;
    }
    if (h->kind == K_PSG) { // chanSample's K_PSG and stepPsg, in locals (a PSG channel never ends)
        uint32_t timer = h->timer, duty = dutyCycles[i - 8], thr = 7 - ((soundCnt[i] >> 24) & 7), r = 0x10000 - tmr;
        for (; s < k; s++) {
            int32_t data = duty < thr ? -0x7FFF : 0x7FFF;
            uint32_t t = timer + 512;
            if (t <= 0xFFFF) timer = t;
            else {
                uint32_t v0 = t - 0x10000, n = 1;
                while (v0 >= r) { v0 -= r; n++; }
                duty = (duty + n) & 7;
                timer = tmr + v0;
            }
            out[s * 2] += spuVol(data, vl, rnd, shift);
            out[s * 2 + 1] += spuVol(data, vr, rnd, shift);
        }
        dutyCycles[i - 8] = duty;
        h->timer = timer;
        return k;
    }
    for (; s < k; s++) { // noise, format 3 on 0-7
        int32_t data = chanSample(i, h->timer + 512);
        out[s * 2] += spuVol(data, vl, rnd, shift);
        out[s * 2 + 1] += spuVol(data, vr, rnd, shift);
        if (!(enabled & BIT(i))) return s + 1;
    }
    return k;
}

// NooDS's mixer, unchanged but for the schedule call (moved to runSample) and, in SPU=check builds only, the capture
// stores also logged (SPU_CAP_LOG) for the comparison with the fast path
#ifdef SPU_CHECK
#define SPU_CAP_LOG(addr, size, value) do { if (capLogCount + 2 <= 8192) { capLog[capLogCount++] = ((addr) << 4) | (size); \
    capLog[capLogCount++] = (value); } } while (0)
#else
#define SPU_CAP_LOG(addr, size, value) do {} while (0)
#endif

void Spu::runSampleNoods() {
    if (hotOwner) { hotToCanon(); hotOwner = false; } // nds4nspire: the fast mixer ran last (spu_mix alternates them)
    // Push a dummy sample if disabled
    if (!Settings::emulateAudio) return pushSample(0, 0);

    // Mix the sound channels
    int64_t mixerLeft = 0, mixerRight = 0;
    int64_t channelsLeft[2] = {}, channelsRight[2] = {};
    for (int i = 0; enabled >> i; i++) {
        // Skip disabled channels
        if (!(enabled & BIT(i))) continue;
        uint8_t format = (soundCnt[i] >> 29) & 0x3;
        int64_t data = 0;

        // Read the sample data
        switch (format) {
        case 0: // PCM8
            data = (int32_t)(int8_t)core->memory.read<uint8_t>(1, soundCurrent[i]) * 256;
            break;

        case 1: // PCM16
            data = (int16_t)core->memory.read<uint16_t>(1, soundCurrent[i]);
            break;

        case 2: // ADPCM
            data = adpcmValue[i];
            break;

        case 3: // Pulse/Noise
            if (i >= 8 && i <= 13) { // Pulse waves
                // Set the sample to low or high depending on the position in the duty cycle
                uint8_t duty = 7 - ((soundCnt[i] & 0x07000000) >> 24);
                data = (dutyCycles[i - 8] < duty) ? -0x7FFF : 0x7FFF;
            }
            else if (i >= 14) { // Noise
                // Set the sample to low or high depending on the carry bit (saved as bit 15)
                data = (noiseValues[i - 14] & BIT(15)) ? -0x7FFF : 0x7FFF;
            }
            break;
        }

        // Increment the timer for the length of a sample
        // The SPU runs at 16756991Hz with a sample rate of 32768Hz
        // 16756991 / 32768 = ~512 cycles per sample
        soundTimers[i] += 512;
        bool overflow = (soundTimers[i] < 512);

        // Handle timer overflow
        while (overflow) {
            // Reload the timer
            soundTimers[i] += soundTmr[i];
            overflow = (soundTimers[i] < soundTmr[i]);

            switch (format) {
            case 0: case 1: // PCM8/PCM16
                // Increment the data pointer by the size of one sample
                soundCurrent[i] += 1 + format;
                break;

            case 2: { // ADPCM
                // Save the ADPCM values at the loop position
                if (soundCurrent[i] == soundSad[i] + soundPnt[i] * 4 && !adpcmToggle[i]) {
                    adpcmLoopValue[i] = adpcmValue[i];
                    adpcmLoopIndex[i] = adpcmIndex[i];
                }

                // Get the 4-bit ADPCM data
                uint8_t adpcmData = core->memory.read<uint8_t>(1, soundCurrent[i]);
                adpcmData = adpcmToggle[i] ? ((adpcmData & 0xF0) >> 4) : (adpcmData & 0x0F);

                // Calculate the sample difference
                int32_t diff = adpcmTable[adpcmIndex[i]] / 8;
                if (adpcmData & BIT(0)) diff += adpcmTable[adpcmIndex[i]] / 4;
                if (adpcmData & BIT(1)) diff += adpcmTable[adpcmIndex[i]] / 2;
                if (adpcmData & BIT(2)) diff += adpcmTable[adpcmIndex[i]] / 1;

                // Apply the sample difference to the sample
                if (adpcmData & BIT(3)) {
                    adpcmValue[i] += diff;
                    if (adpcmValue[i] > 0x7FFF) adpcmValue[i] = 0x7FFF;
                }
                else {
                    adpcmValue[i] -= diff;
                    if (adpcmValue[i] < -0x7FFF) adpcmValue[i] = -0x7FFF;
                }

                // Calculate the next index
                adpcmIndex[i] += indexTable[adpcmData & 0x7];
                if (adpcmIndex[i] < 0) adpcmIndex[i] = 0;
                if (adpcmIndex[i] > 88) adpcmIndex[i] = 88;

                // Move to the next 4-bit ADPCM data
                adpcmToggle[i] = !adpcmToggle[i];
                if (!adpcmToggle[i]) soundCurrent[i]++;

                break;
            }

            case 3: // Pulse/Noise
                if (i >= 8 && i <= 13) { // Pulse waves
                    // Increment the duty cycle counter
                    dutyCycles[i - 8] = (dutyCycles[i - 8] + 1) % 8;
                }
                else if (i >= 14) { // Noise
                    // Clear the previous saved carry bit
                    noiseValues[i - 14] &= ~BIT(15);

                    // Advance the random generator and save the carry bit to bit 15
                    if (noiseValues[i - 14] & BIT(0))
                        noiseValues[i - 14] = BIT(15) | ((noiseValues[i - 14] >> 1) ^ 0x6000);
                    else
                        noiseValues[i - 14] >>= 1;
                }
                break;
            }

            // Repeat or end the sound if the end of the data is reached
            if (format != 3 && soundCurrent[i] >= soundSad[i] + (soundPnt[i] + soundLen[i]) * 4) {
                if ((soundCnt[i] & 0x18000000) >> 27 == 1) { // Loop infinite
                    soundCurrent[i] = soundSad[i] + soundPnt[i] * 4;

                    // Restore the ADPCM values from the loop position
                    if (format == 2) {
                        adpcmValue[i] = adpcmLoopValue[i];
                        adpcmIndex[i] = adpcmLoopIndex[i];
                        adpcmToggle[i] = false;
                    }
                }
                else { // One-shot
                    soundCnt[i] &= ~BIT(31);
                    enabled &= ~BIT(i);
                    break;
                }
            }
        }

        // Apply the volume divider
        // The sample now has 4 fractional bits
        int divShift = (soundCnt[i] & 0x00000300) >> 8;
        if (divShift == 3) divShift++;
        data *= 1 << (4 - divShift);

        // Apply the volume factor
        // The sample now has 11 fractional bits
        int mulFactor = (soundCnt[i] & 0x0000007F);
        if (mulFactor == 127) mulFactor++;
        data = (data * 128) * mulFactor / 128;

        // Apply panning
        // The samples are now rounded to 8 fractional bits
        int panValue = (soundCnt[i] & 0x007F0000) >> 16;
        if (panValue == 127) panValue++;
        int64_t dataLeft = (data * (128 - panValue) / 128) >> 3;
        int64_t dataRight = (data * panValue / 128) >> 3;

        // Redirect channels 1 and 3 if enabled
        if (i == 1 || i == 3) {
            channelsLeft[i >> 1] = dataLeft;
            channelsRight[i >> 1] = dataRight;
            if (mainSoundCnt & BIT(12 + (i >> 1)))
                continue;
        }

        // Add the channel to the mixer
        mixerLeft += dataLeft;
        mixerRight += dataRight;
    }

    // Capture sound
    for (int i = 0; i < 2; i++) {
        // Skip disabled capture channels
        if (!(sndCapCnt[i] & BIT(7)))
            continue;

        // Increment the timer for the length of a sample
        sndCapTimers[i] += 512;
        bool overflow = (sndCapTimers[i] < 512);

        // Handle timer overflow
        while (overflow) {
            // Reload the timer
            sndCapTimers[i] += soundTmr[1 + (i << 1)];
            overflow = (sndCapTimers[i] < soundTmr[1 + (i << 1)]);

            // Get a sample from the mixer, clamped to be within range
            int64_t sample = ((i == 0) ? mixerLeft : mixerRight);
            if (sample > 0x7FFFFF) sample = 0x7FFFFF;
            if (sample < -0x800000) sample = -0x800000;

            // Write a sample to the buffer
            if (sndCapCnt[i] & BIT(3)) { // PCM8
                SPU_CAP_LOG(sndCapCurrent[i], 1, (uint8_t)(sample >> 16));
#ifdef SPU_CHECK
                if (!isShadow)
#endif
                core->memory.write<uint8_t>(1, sndCapCurrent[i], sample >> 16);
                sndCapCurrent[i]++;
            }
            else { // PCM16
                SPU_CAP_LOG(sndCapCurrent[i], 2, (uint16_t)(sample >> 8));
#ifdef SPU_CHECK
                if (!isShadow)
#endif
                core->memory.write<uint16_t>(1, sndCapCurrent[i], sample >> 8);
                sndCapCurrent[i] += 2;
            }

            // Repeat or end the capture if the end of the buffer is reached
            if (sndCapCurrent[i] >= sndCapDad[i] + sndCapLen[i] * 4) {
                if (sndCapCnt[i] & BIT(2)) { // One-shot
                    sndCapCnt[i] &= ~BIT(7);
                    continue;
                }
                else { // Loop
                    sndCapCurrent[i] = sndCapDad[i];
                }
            }
        }
    }

    // Get the left output sample
    int64_t sampleLeft;
    switch ((mainSoundCnt & 0x0300) >> 8) { // Left output selection
        case 0: sampleLeft = mixerLeft; break; // Mixer
        case 1: sampleLeft = channelsLeft[0]; break; // Channel 1
        case 2: sampleLeft = channelsLeft[1]; break; // Channel 3
        case 3: sampleLeft = channelsLeft[0] + channelsLeft[1]; break; // Channel 1 + 3
    }

    // Get the right output sample
    int64_t sampleRight;
    switch ((mainSoundCnt & 0x0C00) >> 10) { // Right output selection
        case 0: sampleRight = mixerRight; break; // Mixer
        case 1: sampleRight = channelsRight[0]; break; // Channel 1
        case 2: sampleRight = channelsRight[1]; break; // Channel 3
        case 3: sampleRight = channelsRight[0] + channelsRight[1]; break; // Channel 1 + 3
    }

    // Apply the master volume
    // The samples are now rounded to no fractional bits
    int masterVol = (mainSoundCnt & 0x007F);
    if (masterVol == 127) masterVol++;
    sampleLeft = (sampleLeft * masterVol / 128) >> 8;
    sampleRight = (sampleRight * masterVol / 128) >> 8;

    // Process samples depending on audio settings
    if (Settings::audio16Bit) {
        // Apply sound bias and clipping, and convert to signed 16-bit
        sampleLeft = (std::max(0, std::min<int32_t>(0xFFFF, sampleLeft + (soundBias << 6))) - 0x8000);
        sampleRight = (std::max(0, std::min<int32_t>(0xFFFF, sampleRight + (soundBias << 6))) - 0x8000);
    }
    else {
        // Convert to 10-bit, apply sound bias and clipping, and expand to signed 16-bit
        sampleLeft = (std::max(0, std::min<int32_t>(0x3FF, (sampleLeft >> 6) + soundBias)) - 0x200) * 64;
        sampleRight = (std::max(0, std::min<int32_t>(0x3FF, (sampleRight >> 6) + soundBias)) - 0x200) * 64;
    }
    if (tapRing) { // nds4nspire: keep the mixed sample (drops the oldest when full)
        tapRing[tapWrite * 2] = (int16_t)sampleLeft;
        tapRing[tapWrite * 2 + 1] = (int16_t)sampleRight;
        tapWrite = (tapWrite + 1) & (TAP_FRAMES - 1);
        if (tapCount < TAP_FRAMES) tapCount++;
    }
    pushSample(sampleLeft, sampleRight);
}

// ---- nds4nspire: the fast mixer (DEVNOTES "SPU mixer speed") ----
// Same results as runSampleNoods, bit for bit: the PCM, every register, every internal value it saves, every capture
// store (address, size, value, order). How:
// - each channel's hot values live in one 40-byte record (Spu::Hot): position, end, loop position, timer, period,
//   the ADPCM decoder, the volume factors and the decoded format. While the fast mixer runs (hotOwner) the record's
//   position, timer and ADPCM value/index/toggle are the real ones and the NooDS arrays are behind: hotToCanon()
//   writes them back before anything else reads them (a state save, the oracle, SPU=check); canonToHot() takes them
//   over (the first fast sample after construction, a state load or an oracle sample, and every channel start).
//   Nothing of it is saved; the state format is NooDS's;
// - only the channels in `enabled` are visited (lowest first, as NooDS), the format already decoded into Hot::kind
//   at every SOUNDCNT write (updateFastCnt);
// - volume, divider and pan become two products and a shift (updateFastCnt), all in 32 bits. NooDS computes in 64
//   bits: a = x << (4 - d) (d = 0, 1, 2, 4), b = (a << 7) * m / 128 = a * m (exact: (a << 7) * m is a multiple of
//   128), L = (b * (128 - p) / 128) >> 3 with / truncating toward zero. With s = 4 - d and k = 7 - s = 3 + d:
//   b * q / 128 = x * m * q * 2^s / 2^7 = x * (m * q) / 2^k exactly, so L = trunc(x * M / 2^k) >> 3, M = m * q.
//   trunc(v / 2^k) = floor((v + (v < 0 ? 2^k - 1 : 0)) / 2^k), and floor(floor(y / 2^k) / 8) = floor(y / 2^(k+3)),
//   so L = (v + ((v >> 31) & (2^k - 1))) >> (k + 3), v = x * M (Spu::spuVol).
//   Range: |x| <= 2^15 (PCM16 -0x8000, PCM8 -128 << 8; ADPCM -0x8000 from a header, PSG, noise 0x7FFF), M <= 128 *
//   128 = 2^14, so |v| <= 2^29 and |v| + 127 < 2^31: no overflow. |L| <= 2^29 / 2^6 = 2^23; 16 channels sum to <=
//   2^27 (int32). spu_mix checks spuVol against NooDS's expression for every x at the extreme factors, and the mixer
//   with full-scale data on 16 channels;
// - master volume: NooDS's (S * mv / 128) >> 8 in 64 bits (S * mv reaches 2^27 * 128 = 2^34) is done in 32
//   (Spu::spuMaster): = floor((P + (P < 0 ? 127 : 0)) / 2^15), P = S * mv. With a = S >> 8, b = S & 255, a * mv =
//   q * 128 + r (r = 0..127): P + c = q * 2^15 + r * 256 + b * mv + c, and r * 256 + b * mv + c <= 32512 + 32640 +
//   127 < 2^16, so the result is q + ((r * 256 + b * mv + c) >> 15). |a * mv| <= 2^19 * 128 = 2^26 (spu_mix: against
//   the 64-bit expression for every mv at both ends of the range, around 0, and at random);
// - a timer that does not overflow in this sample costs one add; one that does takes n = 1 + floor(v0 / r) steps
//   (v0 = timer + 512 - 0x10000, r = 0x10000 - SOUNDTMR), which NooDS's loop takes one by one; the timer ends at
//   SOUNDTMR + v0 mod r. PCM8/16 advance by n samples at once when that stays below the end (else NooDS's loop,
//   stepsExact); PSG adds n to the duty counter; ADPCM and noise step (each step is the decoder's or the LFSR's work);
// - ADPCM: NooDS's arithmetic on its own small tables (a 4 KB table of whole steps was tried: fewer instructions, more
//   data-cache misses in the model); the byte is read through the page pointer, looked up once per 4 KB page;
// - the capture units run as in NooDS, only when one is on; nothing playing and no capture costs only the bias stage.

void Spu::updateFastCnt(int i) {
    Hot &h = hot[i];
    uint32_t cnt = soundCnt[i];
    int32_t m = cnt & 0x7F;
    if (m == 127) m = 128;
    int32_t p = (cnt >> 16) & 0x7F;
    if (p == 127) p = 128;
    int d = (cnt >> 8) & 3;
    if (d == 3) d = 4;
    h.volL = (int16_t)(m * (128 - p));
    h.volR = (int16_t)(m * p);
    h.rnd = (1 << (3 + d)) - 1;
    h.shift = 3 + d + 3;
    uint32_t format = (cnt >> 29) & 3;
    h.kind = format != 3 ? (int)format : i >= 14 ? (int)K_NOISE : i >= 8 ? (int)K_PSG : (int)K_NONE;
    h.loopMode = (cnt >> 27) & 3;
}

void Spu::updateFastLoop(int i) {
    hot[i].loopPos = soundSad[i] + soundPnt[i] * 4;
    hot[i].end = soundSad[i] + (soundPnt[i] + soundLen[i]) * 4;
    updateRange(i);
}

void Spu::canonToHot(int i) {
    Hot &h = hot[i];
    h.cur = soundCurrent[i];
    h.timer = soundTimers[i];
    h.value = adpcmValue[i];
    h.index = adpcmIndex[i];
    h.toggle = adpcmToggle[i];
}

void Spu::hotToCanon() {
    if (!hotOwner) return;
    for (int i = 0; i < 16; i++) {
        Hot &h = hot[i];
        soundCurrent[i] = h.cur;
        soundTimers[i] = h.timer;
        adpcmValue[i] = h.value;
        adpcmIndex[i] = h.index;
        adpcmToggle[i] = h.toggle;
    }
}

void Spu::rebuildDerived() {
    for (int i = 0; i < 16; i++) {
        updateFastCnt(i);
        updateFastLoop(i);
        hot[i].tmr = soundTmr[i];
    }
    hotOwner = false; // the NooDS arrays hold the state; the next fast sample takes it over
}

// NooDS's per-step loop for a PCM channel whose steps reach the end of the data in this sample, from a timer that has
// just overflowed (its 16-bit value); keeps NooDS's order of every operation.
void Spu::stepsExact(int i, uint16_t timer) {
    Hot &h = hot[i];
    uint32_t size = 1 + h.kind; // PCM8/PCM16
    bool overflow = true;
    while (overflow) {
        timer += h.tmr;
        overflow = (timer < h.tmr);
        h.cur += size;
        if (h.cur >= h.end) {
            if (h.loopMode == 1) { // Loop infinite
                h.cur = h.loopPos;
            }
            else { // One-shot
                soundCnt[i] &= ~BIT(31);
                enabled &= ~BIT(i);
                break;
            }
        }
    }
    h.timer = timer;
}

static_assert(sizeof(Spu::Hot) == 32 && offsetof(Spu::Hot, value) == 12 && offsetof(Spu::Hot, volL) == 16 &&
    offsetof(Spu::Hot, timer) == 20 && offsetof(Spu::Hot, tmr) == 22 && offsetof(Spu::Hot, rnd) == 24 &&
    offsetof(Spu::Hot, kind) == 26 && offsetof(Spu::Hot, index) == 27 && offsetof(Spu::Hot, toggle) == 28,
    "spu_arm.S's Hot offsets");
#if SPU_ARM_ASM
static_assert(offsetof(SpuMixCtx, mixL) == 20 && offsetof(SpuMixCtx, ch) == 28, "spu_arm.S's SpuMixCtx offsets");
#endif
#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "the fast mixer's halfword loads assume a little-endian host"
#endif

// A channel's timer overflowed in this sample (timer = SOUNDxTMR's counter + 512, above 0xFFFF): the steps. Out of
// line, so the channel loop keeps its registers (most samples of a channel at 32 kHz or less take 0 or 1 step).
__attribute__((noinline)) void Spu::stepPcm(int i, uint32_t t) {
    Hot &h = hot[i];
    uint32_t v0 = t - 0x10000, tmr = h.tmr, r = 0x10000 - tmr, n = 1;
    while (v0 >= r) { v0 -= r; n++; }
    uint32_t cur = h.cur + (n << h.kind); // 1 or 2 bytes a step
    if (cur < h.end) {
        h.cur = cur;
        h.timer = tmr + v0;
    }
    else {
        stepsExact(i, t);
    }
}

// One ADPCM step of NooDS's loop body (spu.cpp runSampleNoods) on the Hot record h; returns false when a one-shot
// channel ended (NooDS's break). The byte is read through the record's page pointer (memory.read<uint8_t>'s mapped
// case; looked up at the start of the steps of each sample, again when the position enters another 4 KB page or
// loops: the map cannot change within a sample); no page: NooDS's read.
inline bool Spu::adpcmStep(int i, Hot *h, const uint8_t *&pg) {
    uint32_t cur = h->cur;
    uint32_t toggle = h->toggle;
    int32_t value = h->value;
    int index = h->index;
    // Save the ADPCM values at the loop position
    if (__builtin_expect(cur == h->loopPos, 0) && !toggle) {
        adpcmLoopValue[i] = value;
        adpcmLoopIndex[i] = index;
    }
    uint32_t nib = pg ? pg[cur & 0xFFF] : core->memory.read<uint8_t>(1, cur);
    nib = toggle ? (nib >> 4) : (nib & 0xF);
    // NooDS's difference and index arithmetic on its tables (adpcmTable is positive: / 8 is >> 3)
    int32_t step = adpcmTable[index];
    int32_t diff = step >> 3;
    if (nib & 1) diff += step >> 2;
    if (nib & 2) diff += step >> 1;
    if (nib & 4) diff += step;
    if (nib & 8) {
        value += diff;
        if (value > 0x7FFF) value = 0x7FFF;
    }
    else {
        value -= diff;
        if (value < -0x7FFF) value = -0x7FFF;
    }
    index += indexTable[nib & 7];
    if (index < 0) index = 0;
    if (index > 88) index = 88;
    h->value = value;
    h->index = index;
    h->toggle = toggle ^ 1;
    if (toggle) { // the second nibble: next byte
        h->cur = ++cur;
        if (!(cur & 0xFFF)) pg = cur < SPU_MAP_BYTES ? core->memory.readMap7[cur >> 12] : nullptr;
    }
    if (__builtin_expect(cur >= h->end, 0)) return adpcmEnd(i, h, pg);
    return true;
}

// The end of the data: loop (restore the loop values) or stop
__attribute__((noinline)) bool Spu::adpcmEnd(int i, Hot *h, const uint8_t *&pg) {
    if (h->loopMode == 1) { // Loop infinite
        h->cur = h->loopPos;
        h->value = adpcmLoopValue[i];
        h->index = adpcmLoopIndex[i];
        h->toggle = 0;
        pg = h->cur < SPU_MAP_BYTES ? core->memory.readMap7[h->cur >> 12] : nullptr;
        return true;
    }
    soundCnt[i] &= ~BIT(31); // One-shot
    enabled &= ~BIT(i);
    return false;
}

__attribute__((noinline)) void Spu::stepAdpcm(int i, uint32_t t) {
    Hot *h = &hot[i];
    const uint8_t *pg = h->cur < SPU_MAP_BYTES ? core->memory.readMap7[h->cur >> 12] : nullptr;
    uint32_t timer = (t & 0xFFFF) + h->tmr;
    bool on = adpcmStep(i, h, pg);
    if (__builtin_expect(timer > 0xFFFF, 0) && on) // NooDS: overflow = (timer < SOUNDTMR) after the 16-bit add
        timer = stepAdpcmMore(i, timer & 0xFFFF, pg);
    h->timer = timer;
}

// More than one step in this sample (SOUNDTMR above 0xFE00: faster than 32 kHz)
__attribute__((noinline)) uint32_t Spu::stepAdpcmMore(int i, uint32_t timer, const uint8_t *pg) {
    Hot *h = &hot[i];
    for (;;) {
        timer += h->tmr;
        if (!adpcmStep(i, h, pg) || timer <= 0xFFFF) return timer;
        timer &= 0xFFFF;
    }
}

__attribute__((noinline)) void Spu::stepPsg(int i, uint32_t t) {
    Hot &h = hot[i];
    uint32_t v0 = t - 0x10000, tmr = h.tmr, r = 0x10000 - tmr, n = 1;
    while (v0 >= r) { v0 -= r; n++; }
    if (h.kind == K_PSG) dutyCycles[i - 8] = (dutyCycles[i - 8] + n) & 7; // K_NONE: the timer alone
    h.timer = tmr + v0;
}

__attribute__((noinline)) void Spu::stepNoise(int i, uint32_t t) {
    Hot &h = hot[i];
    uint32_t noise = noiseValues[i - 14];
    uint32_t timer = t & 0xFFFF, tmr = h.tmr;
    for (;;) {
        timer += tmr;
        noise &= ~BIT(15);
        if (noise & BIT(0))
            noise = BIT(15) | ((noise >> 1) ^ 0x6000);
        else
            noise >>= 1;
        if (timer <= 0xFFFF) break;
        timer &= 0xFFFF;
    }
    noiseValues[i - 14] = noise;
    h.timer = timer;
}

// One channel's sample: its data (NooDS's "Read the sample data") and its timer steps. The C mixer's channel body, and
// what the ARM kernel (spu_arm.S) calls for every case it does not do itself.
int32_t Spu::chanSample(int i, uint32_t t) {
    Hot *h = &hot[i];
    int32_t data;
    switch (h->kind) {
    case K_PCM8: {
        // memory.read<uint8_t>(1, cur), its mapped-page case inline (memory.h Memory::read)
        uint32_t cur = h->cur;
        const uint8_t *pg = cur < SPU_MAP_BYTES ? core->memory.readMap7[cur >> 12] : nullptr;
        data = (int32_t)(pg ? (int8_t)pg[cur & 0xFFF] : (int8_t)core->memory.read<uint8_t>(1, cur)) * 256;
        if (t <= 0xFFFF) h->timer = t; else stepPcm(i, t);
        break;
    }
    case K_PCM16: {
        // memory.read<uint16_t>(1, cur): NooDS assembles the halfword from two bytes, LSB first; both hosts are
        // little-endian, so one aligned halfword load is the same value
        uint32_t cur = h->cur;
        const uint8_t *pg = cur < SPU_MAP_BYTES ? core->memory.readMap7[cur >> 12] : nullptr;
        data = pg ? *(const int16_t*)(pg + (cur & 0xFFE)) : (int16_t)core->memory.read<uint16_t>(1, cur);
        if (t <= 0xFFFF) h->timer = t; else stepPcm(i, t);
        break;
    }
    case K_ADPCM: {
        data = h->value;
        if (t <= 0xFFFF) { h->timer = t; break; }
        // The usual case inline: one step (the period is 512 cycles or more), not at the loop position, the
        // byte in a mapped page; anything else takes stepAdpcm
        uint32_t timer = (t & 0xFFFF) + h->tmr, cur = h->cur;
        const uint8_t *pg = cur < SPU_MAP_BYTES ? core->memory.readMap7[cur >> 12] : nullptr;
        if (timer > 0xFFFF || cur == h->loopPos || !pg) { stepAdpcm(i, t); break; }
        uint32_t toggle = h->toggle, nib = pg[cur & 0xFFF];
        nib = toggle ? (nib >> 4) : (nib & 0xF);
        int index = h->index;
        int32_t step = adpcmTable[index], diff = step >> 3, value = data;
        if (nib & 1) diff += step >> 2;
        if (nib & 2) diff += step >> 1;
        if (nib & 4) diff += step;
        if (nib & 8) { value += diff; if (value > 0x7FFF) value = 0x7FFF; }
        else { value -= diff; if (value < -0x7FFF) value = -0x7FFF; }
        index += indexTable[nib & 7];
        if (index < 0) index = 0;
        if (index > 88) index = 88;
        h->value = value;
        h->index = index;
        h->toggle = toggle ^ 1;
        h->timer = timer;
        cur += toggle;
        h->cur = cur;
        if (__builtin_expect(cur >= h->end, 0)) { const uint8_t *p2 = nullptr; adpcmEnd(i, h, p2); }
        break;
    }
    case K_PSG:
        data = (dutyCycles[i - 8] < 7 - ((soundCnt[i] >> 24) & 7)) ? -0x7FFF : 0x7FFF;
        if (t <= 0xFFFF) h->timer = t; else stepPsg(i, t);
        break;
    case K_NOISE:
        data = (noiseValues[i - 14] & BIT(15)) ? -0x7FFF : 0x7FFF;
        if (t <= 0xFFFF) h->timer = t; else stepNoise(i, t);
        break;
    default: // format 3 on channels 0-7: silent, the timer still runs
        data = 0;
        if (t <= 0xFFFF) h->timer = t; else stepPsg(i, t);
        break;
    }
    return data;
}

extern "C" int32_t spu_arm_chan(Spu *spu, int i, uint32_t t) { return spu->chanSample(i, t); }
extern "C" void spu_arm_adpcm(Spu *spu, int i, uint32_t t) { spu->stepAdpcmPublic(i, t); }
extern "C" void spu_arm_pcm(Spu *spu, int i, uint32_t t) { spu->stepPcmPublic(i, t); }

// One capture unit's steps exactly as runSampleNoods does them (sndCapTimers already advanced by 512 and overflowed)
__attribute__((noinline)) void Spu::captureExact(int i, int32_t sample) {
    bool overflow = true;
    while (overflow) {
        sndCapTimers[i] += soundTmr[1 + (i << 1)];
        overflow = (sndCapTimers[i] < soundTmr[1 + (i << 1)]);
        if (sndCapCnt[i] & BIT(3)) { // PCM8
            SPU_CAP_LOG(sndCapCurrent[i], 1, (uint8_t)(sample >> 16));
            core->memory.write<uint8_t>(1, sndCapCurrent[i], sample >> 16);
            sndCapCurrent[i]++;
        }
        else { // PCM16
            SPU_CAP_LOG(sndCapCurrent[i], 2, (uint16_t)(sample >> 8));
            core->memory.write<uint16_t>(1, sndCapCurrent[i], sample >> 8);
            sndCapCurrent[i] += 2;
        }
        if (sndCapCurrent[i] >= sndCapDad[i] + sndCapLen[i] * 4) {
            if (sndCapCnt[i] & BIT(2)) { // One-shot
                sndCapCnt[i] &= ~BIT(7);
                deferGate();
                continue;
            }
            else { // Loop
                sndCapCurrent[i] = sndCapDad[i];
            }
        }
    }
}

// The capture units (NooDS's code in runSampleNoods, with the unit's registers in locals: the mixer sample is the same
// for all of a sample's steps). Kept: NooDS's one-shot end does not leave the loop (its `continue` goes on writing
// past the end for the rest of the sample's steps), and every store goes through memory.write.
__attribute__((noinline)) void Spu::captureUnit(int i, int32_t sample) {
    uint32_t timer = sndCapTimers[i] + 512;
    if (timer <= 0xFFFF) { sndCapTimers[i] = timer; return; }
    if (sample > 0x7FFFFF) sample = 0x7FFFFF;
    if (sample < -0x800000) sample = -0x800000;
    uint32_t tmr = soundTmr[1 + (i << 1)];
    uint32_t cur = sndCapCurrent[i], end = sndCapDad[i] + sndCapLen[i] * 4;
    // A buffer at or near the I/O registers (a store there could write the SPU's own registers, which this loop
    // keeps in locals): NooDS's loop as it is. The stores of a sample stay below max(cur, end) + 1024
    uint32_t lo = cur < sndCapDad[i] ? cur : sndCapDad[i], hi = (cur > end ? cur : end) + 1024;
    if (__builtin_expect(hi >= 0x04000000 && lo < 0x05000000, 0)) {
        sndCapTimers[i] = timer;
        captureExact(i, sample);
        return;
    }
    bool pcm8 = sndCapCnt[i] & BIT(3);
    timer &= 0xFFFF;
    bool overflow = true;
    while (overflow) {
        timer += tmr;
        overflow = timer > 0xFFFF; // NooDS: timer < SOUNDTMR after the 16-bit add
        timer &= 0xFFFF;
        if (pcm8) { // PCM8
            SPU_CAP_LOG(cur, 1, (uint8_t)(sample >> 16));
            core->memory.write<uint8_t>(1, cur, sample >> 16);
            cur++;
        }
        else { // PCM16
            SPU_CAP_LOG(cur, 2, (uint16_t)(sample >> 8));
            core->memory.write<uint16_t>(1, cur, sample >> 8);
            cur += 2;
        }
        if (cur >= end) {
            if (sndCapCnt[i] & BIT(2)) { // One-shot: off, but this sample's steps go on (NooDS's continue)
                sndCapCnt[i] &= ~BIT(7);
                deferGate();
            }
            else // Loop
                cur = sndCapDad[i];
        }
    }
    sndCapTimers[i] = timer;
    sndCapCurrent[i] = cur;
}

#ifdef SPU_UNIT_CORE
uint64_t spu_capture_quick; // spu_mix: stores captureSample made inline
#endif
// ev1: the capture units of one sample with the usual case inline (a unit that stores once this sample: PCM16, the 16-bit timer add
// after the overflow does not overflow again, the store is not the buffer's last halfword, the buffer is below the
// I/O registers, the store lands in a plain page): exactly captureUnit's steps for that case; every other unit and
// sample goes to captureUnit
inline void Spu::captureSample(int32_t mixerLeft, int32_t mixerRight) {
#pragma GCC unroll 1
    for (int i = 0; i < 2; i++) {
        uint32_t cnt = sndCapCnt[i];
        if (!(cnt & BIT(7))) continue;
        uint32_t timer = sndCapTimers[i] + 512;
        if (timer <= 0xFFFF) { sndCapTimers[i] = timer; continue; }
        int32_t sample = i == 0 ? mixerLeft : mixerRight;
        uint32_t t2 = (timer & 0xFFFF) + soundTmr[1 + (i << 1)];
        uint32_t cur = sndCapCurrent[i], end = sndCapDad[i] + sndCapLen[i] * 4;
        uint8_t *p;
        if (__builtin_expect(t2 > 0xFFFF || (cnt & BIT(3)) || cur + 2 >= end || end >= 0x04000000 - 1024 ||
            !(p = core->memory.storePtr7h(cur)), 0)) {
            captureUnit(i, sample);
            continue;
        }
        if (sample > 0x7FFFFF) sample = 0x7FFFFF;
        if (sample < -0x800000) sample = -0x800000;
        uint16_t v = (uint16_t)(sample >> 8);
        SPU_CAP_LOG(cur, 2, v);
#ifdef SPU_UNIT_CORE
        spu_capture_quick++;
#endif
        p[0] = (uint8_t)v;
        p[1] = (uint8_t)(v >> 8);
        sndCapTimers[i] = (uint16_t)t2;
        sndCapCurrent[i] = cur + 2;
    }
}

void Spu::runSampleFast() {
    if (!Settings::emulateAudio) return pushSample(0, 0);
    if (!hotOwner) {
        for (int i = 0; i < 16; i++) canonToHot(i);
        hotOwner = true;
    }
    if (!enabled && !capturing()) return outputSample(0, 0); // nothing playing: the bias alone

    int32_t mixerLeft = 0, mixerRight = 0;
    int32_t channelsLeft[2] = {}, channelsRight[2] = {};
#if SPU_ARM_ASM
    SpuMixCtx ctx = { hot, core->memory.readMap7, this, enabled, (uint32_t)(mainSoundCnt >> 12) & 3, 0, 0,
        { { 0, 0 }, { 0, 0 } } };
    spu_mix_channels_arm(&ctx);
    mixerLeft = ctx.mixL;
    mixerRight = ctx.mixR;
    channelsLeft[0] = ctx.ch[0][0];
    channelsRight[0] = ctx.ch[0][1];
    channelsLeft[1] = ctx.ch[1][0];
    channelsRight[1] = ctx.ch[1][1];
#else
    uint32_t todo = enabled;
    while (todo) {
        int i = __builtin_ctz(todo);
        todo &= todo - 1;
        Hot *h = &hot[i];
        int32_t data = chanSample(i, h->timer + 512);
        int32_t dataLeft = spuVol(data, h->volL, h->rnd, h->shift);
        int32_t dataRight = spuVol(data, h->volR, h->rnd, h->shift);

        // Redirect channels 1 and 3 if enabled
        if ((i & ~2) == 1) {
            channelsLeft[i >> 1] = dataLeft;
            channelsRight[i >> 1] = dataRight;
            if (mainSoundCnt & BIT(12 + (i >> 1)))
                continue;
        }
        mixerLeft += dataLeft;
        mixerRight += dataRight;
    }
#endif

    // Capture sound (the mixer values fit 32 bits, see above)
    if (capturing()) captureSample(mixerLeft, mixerRight);

    // Output selection (SOUNDCNT bits 8-11)
    int32_t sampleLeft, sampleRight;
    if (!(mainSoundCnt & 0x0F00)) { sampleLeft = mixerLeft; sampleRight = mixerRight; }
    else {
    switch ((mainSoundCnt & 0x0300) >> 8) {
        case 0: sampleLeft = mixerLeft; break;
        case 1: sampleLeft = channelsLeft[0]; break;
        case 2: sampleLeft = channelsLeft[1]; break;
        default: sampleLeft = channelsLeft[0] + channelsLeft[1]; break;
    }
    switch ((mainSoundCnt & 0x0C00) >> 10) {
        case 0: sampleRight = mixerRight; break;
        case 1: sampleRight = channelsRight[0]; break;
        case 2: sampleRight = channelsRight[1]; break;
        default: sampleRight = channelsRight[0] + channelsRight[1]; break;
    }
    }
    outputSample(sampleLeft, sampleRight);
}

// Master volume, bias, clipping, the tap ring (runSampleFast's tail)
void Spu::outputSample(int32_t sampleLeft, int32_t sampleRight) {
    int masterVol = mainSoundCnt & 0x007F;
    if (masterVol == 127) { // the hardware treats 127 as 128
        sampleLeft >>= 8;
        sampleRight >>= 8;
    } else if (sampleLeft | sampleRight) {
        sampleLeft = spuMaster(sampleLeft, masterVol);
        sampleRight = spuMaster(sampleRight, masterVol);
    }
    int32_t bias = soundBias;
    if (Settings::audio16Bit) {
        sampleLeft = (std::max(0, std::min<int32_t>(0xFFFF, sampleLeft + (bias << 6))) - 0x8000);
        sampleRight = (std::max(0, std::min<int32_t>(0xFFFF, sampleRight + (bias << 6))) - 0x8000);
    }
    else {
        sampleLeft = (std::max(0, std::min<int32_t>(0x3FF, (sampleLeft >> 6) + bias)) - 0x200) * 64;
        sampleRight = (std::max(0, std::min<int32_t>(0x3FF, (sampleRight >> 6) + bias)) - 0x200) * 64;
    }
    if (int16_t *ring = tapRing) {
        uint32_t w = tapWrite, n = tapCount;
        ring[w * 2] = (int16_t)sampleLeft;
        ring[w * 2 + 1] = (int16_t)sampleRight;
        tapWrite = (w + 1) & (TAP_FRAMES - 1);
        if (n < TAP_FRAMES) tapCount = n + 1;
    }
    if (bufferSize) pushSample(sampleLeft, sampleRight);
}

#ifdef SPU_CHECK
// ---- SPU=check: the oracle beside the fast path, compared every sample ----
#define SPU_NDS_FIELDS(X) X(enabled) X(adpcmValue) X(adpcmLoopValue) X(adpcmIndex) X(adpcmLoopIndex) X(adpcmToggle) \
    X(dutyCycles) X(noiseValues) X(soundCurrent) X(soundTimers) X(sndCapCurrent) X(sndCapTimers) X(soundCnt) \
    X(soundSad) X(soundTmr) X(soundPnt) X(soundLen) X(mainSoundCnt) X(soundBias) X(sndCapCnt) X(sndCapDad) X(sndCapLen)

void Spu::syncShadow() {
    if (!shadow) return;
#define X(f) memcpy(&shadow->f, &f, sizeof(f));
    SPU_NDS_FIELDS(X)
#undef X
    shadow->rebuildDerived();
}

// Windows (slice mode) against NooDS's mixer at every event: the output sample, the capture stores and every
// register the game can read at every sample; everything else whenever no window is open (then the channels' state
// is as of now, as NooDS's)
void Spu::checkWindowSample() {
    capLogCount = shadow->capLogCount = 0;
    shadow->runSampleNoods();
    windowSample();
    checkSamples++;
    uint32_t a = (tapWrite - 1) & (TAP_FRAMES - 1), b = (shadow->tapWrite - 1) & (TAP_FRAMES - 1);
    const char *what = nullptr;
    if (memcmp(&tapRing[a * 2], &shadow->tapRing[b * 2], 4)) what = "output";
    else if (capLogCount != shadow->capLogCount || memcmp(capLog, shadow->capLog, capLogCount * 4)) what = "capture stores";
#define X(f) if (!what && memcmp(&shadow->f, &f, sizeof(f))) what = #f;
    X(enabled) X(soundCnt) X(mainSoundCnt) X(soundBias) X(sndCapCnt) X(sndCapDad) X(sndCapLen) X(sndCapCurrent)
    X(sndCapTimers)
    if (!winLen) {
        hotToCanon();
        SPU_NDS_FIELDS(X)
    }
#undef X
    if (!what) return;
    if (++checkDiffs > 3) return;
    fprintf(stderr, "spu check: sample %llu differs (%s; window %u/%u, ahead %04X): fast L %d R %d, noods L %d R %d\n",
        (unsigned long long)(checkSamples - 1), what, winPos, winLen, winA, tapRing[a * 2], tapRing[a * 2 + 1],
        shadow->tapRing[b * 2], shadow->tapRing[b * 2 + 1]);
}

void Spu::checkSample() {
    capLogCount = shadow->capLogCount = 0;
    shadow->runSampleNoods();
    runSampleFast();
    hotToCanon();
    checkSamples++;
    uint32_t a = (tapWrite - 1) & (TAP_FRAMES - 1), b = (shadow->tapWrite - 1) & (TAP_FRAMES - 1);
    bool same = !memcmp(&tapRing[a * 2], &shadow->tapRing[b * 2], 4) && capLogCount == shadow->capLogCount &&
        !memcmp(capLog, shadow->capLog, capLogCount * 4);
    const char *what = same ? nullptr : "output or capture stores";
#define X(f) if (!what && memcmp(&shadow->f, &f, sizeof(f))) what = #f;
    SPU_NDS_FIELDS(X)
#undef X
    if (!what) return;
    if (++checkDiffs > 3) return;
    fprintf(stderr, "spu check: sample %llu differs (%s): fast L %d R %d, noods L %d R %d; caps %u/%u stores; "
        "SOUNDCNT %04X BIAS %03X CAP %02X %02X\n", (unsigned long long)(checkSamples - 1), what, tapRing[a * 2],
        tapRing[a * 2 + 1], shadow->tapRing[b * 2], shadow->tapRing[b * 2 + 1], capLogCount / 2,
        shadow->capLogCount / 2, mainSoundCnt, soundBias, sndCapCnt[0], sndCapCnt[1]);
    for (int i = 0; i < 16; i++) {
        if (!((enabled | shadow->enabled) & BIT(i)) && soundCnt[i] == shadow->soundCnt[i]) continue;
        fprintf(stderr, "  ch%-2d cnt %08X/%08X sad %07X tmr %04X pnt %04X len %06X cur %07X/%07X timer %04X/%04X "
            "adpcm %d,%d,%d/%d,%d,%d\n", i, soundCnt[i], shadow->soundCnt[i], soundSad[i], soundTmr[i], soundPnt[i],
            soundLen[i], soundCurrent[i], shadow->soundCurrent[i], soundTimers[i], shadow->soundTimers[i],
            adpcmValue[i], adpcmIndex[i], adpcmToggle[i], shadow->adpcmValue[i], shadow->adpcmIndex[i],
            shadow->adpcmToggle[i]);
    }
}
#endif

void Spu::pushSample(int16_t sampleLeft, int16_t sampleRight) {
    // Write the samples to the buffer
    if (!bufferSize) return;
    bufferIn[bufferPointer++] = (sampleRight << 16) | (sampleLeft & 0xFFFF);
    if (bufferPointer != bufferSize) return;

    // Wait until the buffer has been played, keeping the emulator throttled to 60 FPS
    // Synchronizing to the audio eliminites the potential for nasty audio crackles
    if (Settings::fpsLimiter == 2) { // Accurate
        std::chrono::steady_clock::time_point waitTime = std::chrono::steady_clock::now();
        while (ready.load() && std::chrono::steady_clock::now() - waitTime <= std::chrono::microseconds(1000000));
    }
    else if (Settings::fpsLimiter == 1) { // Light
        std::unique_lock<std::mutex> lock(mutex1);
        cond1.wait_for(lock, std::chrono::microseconds(1000000), [&]{ return !ready.load(); });
    }

    // Swap the buffers
    SWAP(bufferOut, bufferIn);

    { // Signal that the buffer is ready to play
        std::lock_guard<std::mutex> guard(mutex2);
        ready.store(true);
        cond2.notify_one();
    }

    // Reset the buffer pointer
    bufferPointer = 0;
}

void Spu::startChannel(int channel) {
#if SPU_SILENT_OK
    if (silent) silStart(channel); // spu3: what the start resets of the decoders kept behind
#endif
    if (hotOwner) hotToCanon(); // nds4nspire: NooDS's arrays current before this channel's are reset (fast mixer)
    // Reload the channel's internal registers
    soundCurrent[channel] = soundSad[channel];
    soundTimers[channel] = soundTmr[channel];

    switch ((soundCnt[channel] & 0x60000000) >> 29) { // Format
    case 2: { // ADPCM
        // Read the ADPCM header
        uint32_t header = core->memory.read<uint32_t>(1, soundSad[channel]);
        adpcmValue[channel] = (int16_t)header;
        adpcmIndex[channel] = (header & 0x007F0000) >> 16;
        if (adpcmIndex[channel] > 88) adpcmIndex[channel] = 88;
        adpcmToggle[channel] = false;
        soundCurrent[channel] += 4;
        break;
    }

    case 3: // Pulse/Noise
        // Reset the pulse or noise values
        if (channel >= 8 && channel <= 13) // Pulse waves
            dutyCycles[channel - 8] = 0;
        else if (channel >= 14) // Noise
            noiseValues[channel - 14] = 0x7FFF;
        break;
    }

    // Enable the channel
    enabled |= BIT(channel);
    if (hotOwner) canonToHot(channel);
}

void Spu::gbaFifoTimer(int timer) {
    if (((gbaMainSoundCntH & BIT(10)) >> 10) == timer) { // FIFO A
        // Get a new sample
        if (!gbaFifos[0].empty()) {
            gbaSampleA = gbaFifos[0].front();
            gbaFifos[0].pop_front();
        }

        // Request more data from the DMA if half empty
        if (gbaFifos[0].size() <= 16)
            core->dma[1].trigger(3, 0x02);
    }

    if (((gbaMainSoundCntH & BIT(14)) >> 14) == timer) { // FIFO B
        // Get a new sample
        if (!gbaFifos[1].empty()) {
            gbaSampleB = gbaFifos[1].front();
            gbaFifos[1].pop_front();
        }

        // Request more data from the DMA if half empty
        if (gbaFifos[1].size() <= 16)
            core->dma[1].trigger(3, 0x04);
    }
}

void Spu::writeGbaSoundCntL(int channel, uint8_t value) {
    // Write to one of the GBA SOUNDCNT_L registers
    if (!(gbaMainSoundCntX & BIT(7))) return;
    uint8_t mask = (channel == 0) ? 0x7F : 0xE0;
    gbaSoundCntL[channel / 2] = (gbaSoundCntL[channel / 2] & ~mask) | (value & mask);
}

void Spu::writeGbaSoundCntH(int channel, uint16_t mask, uint16_t value) {
    // Write to one of the GBA SOUNDCNT_H registers
    if (!(gbaMainSoundCntX & BIT(7))) return;
    switch (channel) {
        case 2: mask &= 0xE0FF; break;
        case 3: mask &= 0xFF3F; break;
    }
    gbaSoundCntH[channel] = (gbaSoundCntH[channel] & ~mask) | (value & mask);
}

void Spu::writeGbaSoundCntX(int channel, uint16_t mask, uint16_t value) {
    // Write to one of the GBA SOUNDCNT_X registers
    if (!(gbaMainSoundCntX & BIT(7))) return;
    mask &= (channel == 3) ? 0x40FF : 0x47FF;
    gbaSoundCntX[channel] = (gbaSoundCntX[channel] & ~mask) | (value & mask);

    // Restart the channel if audio emulation is enabled
    if (!Settings::emulateAudio || !(value & BIT(15))) return;
    gbaMainSoundCntX |= BIT(channel);
    if (channel < 2) { // Tone
        if (channel == 0) gbaSweepTimer = (gbaSoundCntL[0] & 0x70) >> 4;
        gbaEnvelopes[channel] = (gbaSoundCntH[channel] & 0xF000) >> 12;
        gbaEnvTimers[channel] = (gbaSoundCntH[channel] & 0x0700) >> 8;
        gbaSoundTimers[channel] = 2048 - (gbaSoundCntX[channel] & 0x07FF);
    }
    else if (channel == 2) { // Wave
        gbaWaveDigit = 0;
        gbaSoundTimers[2] = 2048 - (gbaSoundCntX[2] & 0x07FF);
    }
    else { // Noise
        gbaNoiseValue = (gbaSoundCntH[3] & BIT(3)) ? 0x40 : 0x4000;
        gbaEnvelopes[2] = (gbaSoundCntH[3] & 0xF000) >> 12;
        gbaEnvTimers[2] = (gbaSoundCntH[3] & 0x0700) >> 8;

        int divisor = (gbaSoundCntX[3] & 0x0007) * 16;
        if (divisor == 0) divisor = 8;
        gbaSoundTimers[3] = (divisor << ((gbaSoundCntX[3] & 0x00F0) >> 4));
    }
}

void Spu::writeGbaMainSoundCntL(uint16_t mask, uint16_t value) {
    // Write to the main GBA SOUNDCNT_L register
    if (!(gbaMainSoundCntX & BIT(7))) return;
    mask &= 0xFF77;
    gbaMainSoundCntL = (gbaMainSoundCntL & ~mask) | (value & mask);
}

void Spu::writeGbaMainSoundCntH(uint16_t mask, uint16_t value) {
    // Write to the main GBA SOUNDCNT_H register
    mask &= 0x770F;
    gbaMainSoundCntH = (gbaMainSoundCntH & ~mask) | (value & mask);

    // Empty FIFO A if requested
    if (value & BIT(11)) {
        while (!gbaFifos[0].empty())
            gbaFifos[0].pop_front();
    }

    // Empty FIFO B if requested
    if (value & BIT(15)) {
        while (!gbaFifos[1].empty())
            gbaFifos[1].pop_front();
    }
}

void Spu::writeGbaMainSoundCntX(uint8_t value) {
    // Write to the main GBA SOUNDCNT_X register
    gbaMainSoundCntX = (gbaMainSoundCntX & ~0x80) | (value & 0x80);

    // Reset the PSG channels when disabled
    if (!(gbaMainSoundCntX & BIT(7))) {
        for (int i = 0; i < 4; i++) {
            if (i < 2) gbaSoundCntL[i] = 0;
            gbaSoundCntH[i] = 0;
            gbaSoundCntX[i] = 0;
        }
        gbaMainSoundCntL = 0;
        gbaMainSoundCntX &= ~0x0F;
        gbaFrameSequencer = 0;
    }
}

void Spu::writeGbaSoundBias(uint16_t mask, uint16_t value) {
    // Write to the GBA SOUNDBIAS register
    mask &= 0xC3FE;
    gbaSoundBias = (gbaSoundBias & ~mask) | (value & mask);
}

void Spu::writeGbaWaveRam(int index, uint8_t value) {
    // Write to the currently inactive GBA wave RAM bank
    gbaWaveRam[!(gbaSoundCntL[1] & BIT(6))][index] = value;
}

void Spu::writeGbaFifoA(uint32_t mask, uint32_t value) {
    // Push PCM8 data to the GBA sound FIFO A
    for (int i = 0; i < 32; i += 8)
        if (gbaFifos[0].size() < 32 && (mask & (0xFF << i)))
            gbaFifos[0].push_back(value >> i);
}

void Spu::writeGbaFifoB(uint32_t mask, uint32_t value) {
    // Push PCM8 data to the GBA sound FIFO B
    for (int i = 0; i < 32; i += 8)
        if (gbaFifos[1].size() < 32 && (mask & (0xFF << i)))
            gbaFifos[1].push_back(value >> i);
}

// spu2: a write rewinds an open window first (syncW), but for one that changes nothing (the game's sound driver
// rewrites its registers with the values they hold; see each write for why it changes nothing) and SOUNDBIAS and the
// master volume, which only the output stage reads (at each event)
void Spu::writeSoundCnt(int channel, uint32_t mask, uint32_t value) {
    syncLate(); // ev1 spuev: the samples due first
    SND_TAP_W(0, channel, mask, value);
    if (winLen) { // the same value: no start (bit 31 was set already), nothing to stop (it is set), the same decoding
        uint32_t v = Settings::emulateAudio ? value : value & ~BIT(31), m = mask & 0xFF7F837F;
        if (((soundCnt[channel] & ~m) | (v & m)) == soundCnt[channel]) { SPU_SHADOW(writeSoundCnt(channel, mask, value)); return; }
    }
    if (silent) { // spu3: the channel to now; a change of format or loop mode while it plays: its decoder too
        silChanSync(channel, silNow());
        uint32_t m = mask & 0xFF7F837F;
        if (dec[channel].pending && (enabled & BIT(channel)) && ((((soundCnt[channel] & ~m) | (value & m)) ^
            soundCnt[channel]) & 0x78000000))
            silDecFlush(channel);
    }
    syncW();
    // Prevent channels from starting if audio emulation is disabled
    if (!Settings::emulateAudio) value &= ~BIT(31);
    bool enable = (!(soundCnt[channel] & BIT(31)) && (value & mask & BIT(31)));

    // Write to one of the SOUNDCNT registers
    mask &= 0xFF7F837F;
    soundCnt[channel] = (soundCnt[channel] & ~mask) | (value & mask);

    // Start the channel if the enable bit changes from 0 to 1 and the other conditions are met
    if (enable && (mainSoundCnt & BIT(15)) && (soundSad[channel] != 0 || ((soundCnt[channel] & 0x60000000) >> 29) == 3))
        startChannel(channel);
    else if (!(soundCnt[channel] & BIT(31)))
        enabled &= ~BIT(channel);
    updateFastCnt(channel);
    if (silent) silChanPost(channel);
    SPU_SHADOW(writeSoundCnt(channel, mask, value));
}

void Spu::writeSoundSad(int channel, uint32_t mask, uint32_t value) {
    syncLate(); // ev1 spuev: the samples due first
    SND_TAP_W(1, channel, mask, value);
    if (silent) silChanSync(channel, silNow()); // spu3
    syncW();
    SPU_SHADOW(writeSoundSad(channel, mask, value));
    // Write to one of the SOUNDSAD registers
    mask &= 0x07FFFFFC;
    soundSad[channel] = (soundSad[channel] & ~mask) | (value & mask);
    updateFastLoop(channel);

    // Restart the channel if the source address is valid and the other conditions are met
    if (((soundCnt[channel] & 0x60000000) >> 29) != 3) { // Not pulse/noise
        if (soundSad[channel] != 0 && (mainSoundCnt & BIT(15)) && (soundCnt[channel] & BIT(31)))
            startChannel(channel);
        else
            enabled &= ~BIT(channel);
    }
    if (silent) silChanPost(channel);
}

void Spu::writeSoundTmr(int channel, uint16_t mask, uint16_t value) {
    syncLate(); // ev1 spuev: the samples due first
    SND_TAP_W(2, channel, mask, value);
    if (((soundTmr[channel] & ~mask) | (value & mask)) == soundTmr[channel]) { SPU_SHADOW(writeSoundTmr(channel, mask, value)); return; }
    if (silent) { // spu3: the channel and, for channel 1 / 3, capture unit 0 / 1 (whose reload this is) to now
        uint32_t s = silNow();
        silChanSync(channel, s);
        if ((channel & ~2) == 1) silCapSync(channel >> 1, s);
    }
    syncW();
    // Write to one of the SOUNDTMR registers
    soundTmr[channel] = (soundTmr[channel] & ~mask) | (value & mask);
    hot[channel].tmr = soundTmr[channel];
    if (silent) {
        if ((channel & ~2) == 1) silCapPlan(channel >> 1);
        silChanPost(channel);
    }
    SPU_SHADOW(writeSoundTmr(channel, mask, value));
}

void Spu::writeSoundPnt(int channel, uint16_t mask, uint16_t value) {
    syncLate(); // ev1 spuev: the samples due first
    SND_TAP_W(3, channel, mask, value);
    if (((soundPnt[channel] & ~mask) | (value & mask)) == soundPnt[channel]) { SPU_SHADOW(writeSoundPnt(channel, mask, value)); return; }
    if (silent) { // spu3: the channel to now; its decoder too if it plays (its layout changes)
        silChanSync(channel, silNow());
        if (enabled & BIT(channel)) silDecFlush(channel);
    }
    syncW();
    // Write to one of the SOUNDPNT registers
    soundPnt[channel] = (soundPnt[channel] & ~mask) | (value & mask);
    updateFastLoop(channel);
    if (silent) silChanPost(channel);
    SPU_SHADOW(writeSoundPnt(channel, mask, value));
}

void Spu::writeSoundLen(int channel, uint32_t mask, uint32_t value) {
    syncLate(); // ev1 spuev: the samples due first
    SND_TAP_W(4, channel, mask, value);
    if (((soundLen[channel] & ~(mask & 0x003FFFFF)) | (value & mask & 0x003FFFFF)) == soundLen[channel]) {
        SPU_SHADOW(writeSoundLen(channel, mask, value));
        return;
    }
    if (silent) { // spu3: as SOUNDPNT
        silChanSync(channel, silNow());
        if (enabled & BIT(channel)) silDecFlush(channel);
    }
    syncW();
    // Write to one of the SOUNDLEN registers
    mask &= 0x003FFFFF;
    soundLen[channel] = (soundLen[channel] & ~mask) | (value & mask);
    updateFastLoop(channel);
    if (silent) silChanPost(channel);
    SPU_SHADOW(writeSoundLen(channel, mask, value));
}

void Spu::writeMainSoundCnt(uint16_t mask, uint16_t value) {
    syncLate(); // ev1 spuev: the samples due first
    SND_TAP_W(5, 0, mask, value);
    // Only the master volume changes (and no start, NooDS's test of bit 15 being on the value, not the mask): the
    // output stage's; channels are stopped by a clear bit 15 only, and none play while it is clear
    bool enable = (!(mainSoundCnt & BIT(15)) && (value & BIT(15)));
    if (!enable && !((((mainSoundCnt & ~(mask & 0xBF7F)) | (value & mask & 0xBF7F)) ^ mainSoundCnt) & ~0x7F)) {
        SPU_SHADOW(writeMainSoundCnt(mask, value));
        mainSoundCnt = (mainSoundCnt & ~(mask & 0xBF7F)) | (value & mask & 0xBF7F);
        return;
    }
    if (silent) { // spu3: every channel to now (all of them may start or stop)
        uint32_t s = silNow();
        for (int i = 0; i < 16; i++) silChanSync(i, s);
    }
    syncW();
    SPU_SHADOW(writeMainSoundCnt(mask, value));
    // Write to the main SOUNDCNT register
    mask &= 0xBF7F;
    mainSoundCnt = (mainSoundCnt & ~mask) | (value & mask);

    if (enable) {
        // Start the channels if the enable bit changes from 0 to 1 and the other conditions are met
        for (int i = 0; i < 16; i++) {
            if ((soundCnt[i] & BIT(31)) && (soundSad[i] != 0 || ((soundCnt[i] & 0x60000000) >> 29) == 3))
                startChannel(i);
        }
    }
    else if (!(mainSoundCnt & BIT(15))) {
        // Disable all channels if the master enable is turned off
        enabled = 0;
    }
    if (silent) {
        for (int i = 0; i < 16; i++) silPlan(i);
        silNextObs();
        silQueue();
    }
}

void Spu::writeSoundBias(uint16_t mask, uint16_t value) {
    syncLate(); // ev1 spuev: the samples due first
    SPU_SHADOW(writeSoundBias(mask, value));
    // Write to the SOUNDBIAS register
    mask &= 0x03FF;
    soundBias = (soundBias & ~mask) | (value & mask);
}

void Spu::writeSndCapCnt(int channel, uint8_t value) {
    syncLate(); // ev1 spuev: the samples due first
    SND_TAP_W(6, channel, 0xFF, value);
    if ((value & 0x8F) == sndCapCnt[channel]) { SPU_SHADOW(writeSndCapCnt(channel, value)); return; } // (no start: on)
    if (silent) silCapSync(channel, silNow()); // spu3
    syncW();
    SPU_SHADOW(writeSndCapCnt(channel, value));
    // Start the capture if the enable bit changes from 0 to 1
    if (!(sndCapCnt[channel] & BIT(7)) && (value & BIT(7))) {
        sndCapCurrent[channel] = sndCapDad[channel];
        sndCapTimers[channel] = soundTmr[1 + (channel << 1)];
    }

    // Write to one of the SNDCAPCNT registers
    sndCapCnt[channel] = (value & 0x8F);
    deferGate(); // integ/spu: runSample's test (capture on: closed; off: open)
    if (silent) silCapPost(channel);
}

void Spu::writeSndCapDad(int channel, uint32_t mask, uint32_t value) {
    syncLate(); // ev1 spuev: the samples due first
    SND_TAP_W(7, channel, mask, value);
    if (silent) silCapSync(channel, silNow()); // spu3
    syncW();
    SPU_SHADOW(writeSndCapDad(channel, mask, value));
    // Write to one of the SNDCAPDAD registers
    mask &= 0x07FFFFFC;
    sndCapDad[channel] = (sndCapDad[channel] & ~mask) | (value & mask);

    // Restart the capture
    sndCapCurrent[channel] = sndCapDad[channel];
    sndCapTimers[channel] = soundTmr[1 + (channel << 1)];
    if (silent) silCapPost(channel);
}

void Spu::writeSndCapLen(int channel, uint16_t mask, uint16_t value) {
    syncLate(); // ev1 spuev: the samples due first
    SND_TAP_W(8, channel, mask, value);
    if (((sndCapLen[channel] & ~mask) | (value & mask)) == sndCapLen[channel]) { SPU_SHADOW(writeSndCapLen(channel, mask, value)); return; }
    if (silent) silCapSync(channel, silNow()); // spu3
    syncW();
    SPU_SHADOW(writeSndCapLen(channel, mask, value));
    // Write to one of the SNDCAPLEN registers
    sndCapLen[channel] = (sndCapLen[channel] & ~mask) | (value & mask);
    if (silent) silCapPost(channel);
}

uint8_t Spu::readGbaSoundCntL(int channel) {
    // Read from one of the GBA SOUNDCNT_L registers
    // There are only two of these, on channels 0 and 2
    return gbaSoundCntL[channel / 2];
}

uint16_t Spu::readGbaSoundCntH(int channel) {
    // Read from one of the GBA SOUNDCNT_H registers
    // The sound length is write-only, so mask it out
    return gbaSoundCntH[channel] & ~((channel == 2) ? 0x00FF : 0x003F);

}
uint16_t Spu::readGbaSoundCntX(int channel) {
    // Read from one of the GBA SOUNDCNT_X registers
    // The frequency is write-only, so mask it out
    return gbaSoundCntX[channel] & ~((channel == 3) ? 0x0000 : 0x07FF);
}

uint8_t Spu::readGbaWaveRam(int index) {
    // Read from the currently inactive GBA wave RAM bank
    return gbaWaveRam[!(gbaSoundCntL[1] & BIT(6))][index];
}
