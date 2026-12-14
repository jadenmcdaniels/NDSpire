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

#include <cstring>
#include "../core.h"
#include "snd_hle.h" // the audible layer (key nds_snd_hle): sndHle* are out of line, in snd_hle.o, linked last
#ifdef NDS_CPU_BLOCK
#include "../../../core/cpu/cpu_select.h"
#endif

extern "C" {
int nds_arm7_fast = 1;
}

// "A7S2": the silent SND HLE's optional state trailer (hle_arm7.h Arm7SndState). 23476e5's "A7SN" trailer (that
// commit was never merged) is not read: its real ARM7 never got SHARED_WORK.
static const uint32_t k_snd_magic = 0x32533741u;
static const uint32_t k_work_size = 0x280u; // sizeof(SNDSharedWork)

extern "C" {
Arm7FastStats nds_arm7_fast_stats;
}

static inline uint8_t resolveFastMode() {
    if (!nds_arm7_fast) return 0;
    return (nds_arm7_fast == 1) ? (uint8_t)ARM7F_DEFAULT : (uint8_t)(nds_arm7_fast & 0xFF);
}

static inline bool sliceModeEligible() {
#ifdef NDS_CPU_BLOCK
    return nds_cpu_slices != 0 && !nds_jit_lockstep;
#else
    return false;
#endif
}

static inline bool inMainRam(uint32_t a, uint32_t size) {
    return a >= 0x02000000u && a < 0x02400000u && size <= 0x02400000u - a;
}

bool HleArm7::isFastActive() const {
    return core->arm7Fast.active != 0 || core->arm7Fast.snd.active != 0;
}

// NitroSDK's X/Y/Debug/Lid word from KEYXY (fix/touch: HleArm7::fastKeys). Out of line: one copy of Memory::write's
// inlined body (about 250 B) for its two callers, so the code before the cold block's pin stays within its page
static __attribute__((noinline)) void writeKeyXY(Core *core) {
    uint16_t ext = core->input.readExtKeyIn();
    core->memory.write<uint16_t>(1, 0x2FFFFA8, (uint16_t)(((ext & 0xB) << 10) | ((ext & 0x80) << 8)));
}

// The ARM7 timers' scale (applyFastState). fix/touch: when it rises from 0 the X/Y word's alarm slows, so from here the
// word is the fast path's, from the input applied (fastKeys). Out of line: applyFastState keeps its size, and the
// call-order group of hot_sections.ld its addresses after it (DEVNOTES "fix/touch")
static __attribute__((noinline)) void setScaleKeys(Core *core, uint8_t shift) {
    if (shift && !core->timers[1].getScale()) writeKeyXY(core);
    core->timers[1].setScale(shift);
}

void HleArm7::applyFastState(bool want, uint8_t mode) {
    Arm7FastState &f = core->arm7Fast;
    if (!want) {
        if (f.pmPending == 1) {
            f.pmPending = 2;
            core->ipc.writeIpcFifoSend(0, -1, 0x8018C008u);
        }
        if (f.irqHooked) {
            core->tasks[ARM7_INTERRUPT].fn = f.savedIrqFn;
            core->tasks[ARM7_INTERRUPT].obj = f.savedIrqObj;
            core->tasks[ARM7_INTERRUPT].arg = f.savedIrqArg;
            f.irqHooked = 0;
        }
        core->timers[1].setScale(0);
        f.active = 0;
        f.mode = 0;
        f.pmPending = 0;
        return;
    }

    f.active = 1;
    f.mode = mode;

    // Hook ARM7_INTERRUPT task if VCount or VBlank filtering is enabled
    bool wantHook = (mode & (ARM7F_VCOUNT | ARM7F_VBLANK)) != 0;
    if (wantHook && !f.irqHooked) {
        f.savedIrqFn = core->tasks[ARM7_INTERRUPT].fn;
        f.savedIrqObj = core->tasks[ARM7_INTERRUPT].obj;
        f.savedIrqArg = core->tasks[ARM7_INTERRUPT].arg;
        core->tasks[ARM7_INTERRUPT].fn = &HleArm7::fastArm7IrqTask;
        core->tasks[ARM7_INTERRUPT].obj = core;
        core->tasks[ARM7_INTERRUPT].arg = 0;
        f.irqHooked = 1;
    }
    else if (!wantHook && f.irqHooked) {
        core->tasks[ARM7_INTERRUPT].fn = f.savedIrqFn;
        core->tasks[ARM7_INTERRUPT].obj = f.savedIrqObj;
        core->tasks[ARM7_INTERRUPT].arg = f.savedIrqArg;
        f.irqHooked = 0;
    }

    // The ARM7's timers run slow only while this HLE answers the sound lists: the real driver's sequencer runs on
    // them, so whenever it is in charge (Sound Off mid-game, an audio-on state loaded silent, a list handed back) they
    // run at full speed
    uint8_t shift = (f.unthrottleFrames || micOn || !f.snd.active || f.snd.restoring) ? 0 : (uint8_t)(mode & ARM7F_SHIFT_MASK);
    setScaleKeys(core, shift);
}

void HleArm7::fastSync() {
    uint8_t mode = resolveFastMode();
    // 0x02FFFF8C: the ARM7's registered PXI tags. NitroSDK's own ARM7 (tags 4-7) and no USER_0/USER_1 handler (a
    // game with ARM7 code of its own registers those: none of this is safe for it)
    uint32_t tags = core->memory.read<uint32_t>(1, 0x2FFFF8C);
    // (the audible driver, nds_snd_hle, needs no silence; with its key off, or the silent HLE with sound on: the real
    // driver's turn)
    bool silent = core->spu.silentMode() != 0;
    bool want = mode && !core->gbaMode && !core->arm7Hle &&
                (silent || (core->sndHle && sndHleAllow(core))) && sliceModeEligible() &&
                (tags & 0x00F0u) == 0x00F0u && (tags & 0x0006u) == 0;
    // (integ/r2 review 12: with no SndHle, the key off, no cold code is called: sndHleWrong's answer is !silent)
    if ((!want || (core->arm7Fast.snd.active && (core->sndHle ? sndHleWrong(core, silent) : !silent))) &&
        (core->arm7Fast.snd.work || core->arm7Fast.snd.active)) sndHandoff();
    applyFastState(want, mode);
}

void HleArm7::fastBeforeSave() {
    Arm7FastState &f = core->arm7Fast;
    if (f.active) {
        if (f.pmPending == 1) {
            f.pmPending = 2;
            core->ipc.writeIpcFifoSend(0, -1, 0x8018C008u);
            f.pmPending = 0;
        }
        core->timers[1].setScale(0);
    }
}

void HleArm7::fastDisable() {
    Arm7FastState &f = core->arm7Fast;
    f.unthrottleFrames = 0;
    micOn = false;
    f.touchGrace = 0;
    f.vcount = 0; // (fix/touch: a loaded chain's place is not known: nothing is held until it is seen stepping again)
    memset(&f.snd, 0, sizeof(f.snd));
    sndHleDisable(core);
    applyFastState(false, 0);
}

// A one-command list for the real ARM7 built inside the shared work, then the wake word so its SND thread runs it at
// once (two free FIFO words needed). at 0x0C: SNDSharedWork.padding[5] (0x0C-0x1F, used by neither side) holds next,
// id and arg[0-2]; arg[3] is read from player[0].variable[0-1] (read only: for SHARED_WORK). at 0x08: the whole node
// from channelStatus/captureStatus (next = 0: both held at 0 while it waits) to the padding's end, arg[3] included.
// The caller waits for the real driver to have run it before building the next one.
bool HleArm7::sndInject(uint32_t at, uint32_t id, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    Arm7FastState &f = core->arm7Fast;
    uint32_t w = f.snd.work;
    if (!w || core->ipc.fifoCount(0) > 14u || !(core->ipc.readIpcFifoCnt(0) & BIT(15))) return false;
    uint32_t n = w + at;
    core->memory.write<uint32_t>(1, n + 0x00u, 0);
    core->memory.write<uint32_t>(1, n + 0x04u, id);
    core->memory.write<uint32_t>(1, n + 0x08u, a0);
    core->memory.write<uint32_t>(1, n + 0x0Cu, a1);
    core->memory.write<uint32_t>(1, n + 0x10u, a2);
    if (at == 0x08u) core->memory.write<uint32_t>(1, n + 0x14u, a3);
    f.injecting = 1;
    core->ipc.writeIpcFifoSend(0, -1, (n << 6) | 7u);
    core->ipc.writeIpcFifoSend(0, -1, 0x00000007u);
    f.injecting = 0;
    return true;
}

// The real ARM7 takes over the sound lists. It got SND_Init's SHARED_WORK (never swallowed); while the HLE answered it
// held SHARED_WORK(NULL) (detached), so its driver's periodic updates, which write the whole player, channel and
// capture masks from its own state, left the shared work alone. The handoff first gives the detached driver the
// HLE's players, one command a frame (it writes nothing to the work and counts no finishCommandTag while detached):
// START_SEQ for each playing one (the tune starts again from its beginning), STOP_SEQ for one the game stopped while
// this ran; the HLE answers the game's lists until then. Last comes SHARED_WORK(work) (finishCommandTag one lower
// first: running it adds one), and from that word on every list goes to the real driver, after it in the FIFO. NNS
// sees the same players playing throughout. Alarms the HLE was running go on here (an NNS stream's refills) until a
// list forwarded to the real ARM7 sets one up, starts or stops it.
void HleArm7::sndHandoff() {
    Arm7SndState &s = core->arm7Fast.snd;
    sndHleHandoff(core); // (the audible driver's notes stop, its players go to the real driver as below; not again)
    if (s.active && s.detached) {
        if (!s.restoring) {
            s.restoring = 1;
            s.restoreSync = (uint16_t)s.playerStatus;
            s.restoreWait = 0;
            s.restorePart = 0;
            core->memory.write<uint32_t>(1, s.work + 0x08u, 0); // (sndInject's node at 0x08)
        }
        return; // sndRestoreStep, every frame
    }
    sndFinishHandoff();
}

void HleArm7::sndRestoreStep() {
    Arm7SndState &s = core->arm7Fast.snd;
    if (s.restoreFrames < 255) s.restoreFrames++;
    if (core->ipc.fifoCount(0) != 0) { s.restoreWait = 1; return; } // (the real ARM7 has not read the last one yet)
    if (s.restoreWait) { s.restoreWait--; return; }
    if (!sndHleRestoreStep(core)) return; // (after the audible driver: what it left in the driver, first)
    if (s.restoreSync && s.restoreFrames < 120) {
        uint32_t p = 0;
        while (!(s.restoreSync & (1u << p))) p++;
        bool playing = (s.playerStatus & (1u << p)) != 0;
        // the next part this player has: 0 START_SEQ / STOP_SEQ, 1 ALLOCATABLE_CHANNEL, 2-5 PLAYER_PARAM
        uint32_t part = s.restorePart;
        while (part >= 1u && part <= 5u && playing &&
               !(part == 1u ? s.allocTracks[p] != 0 : s.paramOff[p][part - 2u] != 0xFFu))
            part++;
        if (part > 5u || (part > 0u && !playing)) {
            s.restoreSync &= (uint16_t)~(1u << p);
            s.restorePart = 0;
            return;
        }
        bool ok;
        if (part == 0u)
            ok = playing ? sndInject(0x08u, 0u, p, s.seqBase[p], s.seqAddr[p] - s.seqBase[p], s.seqBank[p]) // START_SEQ
                         : sndInject(0x08u, 1u, p, 0, 0, 0);                                                  // STOP_SEQ
        else if (part == 1u)
            ok = sndInject(0x08u, 9u, p, s.allocTracks[p], s.allocChannels[p], 0);
        else
            ok = sndInject(0x08u, 6u, p, s.paramOff[p][part - 2u], s.paramVal[p][part - 2u], s.paramSize[p][part - 2u]);
        if (ok) { s.restorePart = (uint8_t)(part + 1u); s.restoreWait = 1; }
        return;
    }
    uint32_t tag = core->memory.read<uint32_t>(1, s.work);
    core->memory.write<uint32_t>(1, s.work, tag - 1u);
    if (!sndInject(0x0Cu, 29u, s.work, 0, 0, 0)) { core->memory.write<uint32_t>(1, s.work, tag); return; }
    core->memory.write<uint32_t>(1, s.work + 0x08u, (uint32_t)s.channelStatus | ((uint32_t)s.captureStatus << 16));
    s.detached = 0;
    sndFinishHandoff();
    applyFastState(core->arm7Fast.active, core->arm7Fast.mode);
}

void HleArm7::sndFinishHandoff() {
    Arm7SndState &s = core->arm7Fast.snd;
    if (s.active) {
        nds_arm7_fast_stats.handoffs++;
        if (s.work && !s.restoring) { // (never restored: nothing of the HLE's plays on; NNS sees its players end)
            core->memory.write<uint32_t>(1, s.work + 0x04u, 0);
            core->memory.write<uint16_t>(1, s.work + 0x08u, 0);
            core->memory.write<uint16_t>(1, s.work + 0x0Au, 0);
        }
    }
    Arm7SndState keep = s;
    memset(&s, 0, sizeof(s));
    s.alarmActive = keep.alarmActive;
    memcpy(s.alarmTick, keep.alarmTick, sizeof(s.alarmTick));
    memcpy(s.alarmPeriod, keep.alarmPeriod, sizeof(s.alarmPeriod));
    memcpy(s.alarmAcc, keep.alarmAcc, sizeof(s.alarmAcc));
    memcpy(s.alarmId, keep.alarmId, sizeof(s.alarmId));
    core->timers[1].setScale(0);
}

void HleArm7::fastSaveTrailer(FILE *file) const {
    const Arm7SndState &s = core->arm7Fast.snd;
    sndHleSaveTrailer(core, file); // ('A7S3', state version 12, while the audible driver plays)
    if (!s.work && !s.active && !s.alarmActive) return;
    Arm7SndState out = s;
    out.magic = k_snd_magic;
    out.size = (uint32_t)sizeof(out);
    fwrite(&out, sizeof(out), 1, file);
}

// 23476e5's trailer ("A7SN", state version 10; that commit was not merged): its real ARM7 never got SHARED_WORK, the
// same as a detached one here
namespace {
struct LegacySnd {
    uint32_t magic, work, finishTag, playerStatus, seqAddr[16];
    uint16_t channelStatus, captureStatus, playerPaused, playerFrames[16], chInitFrames[16], chFrames[16], pad0;
    uint32_t alarmTick[8], alarmPeriod[8];
    int32_t alarmAcc[8];
    uint8_t alarmId[8], alarmActive, active, pad[2];
};
static_assert(sizeof(LegacySnd) == 292, "23476e5's Arm7SndState");
}

void HleArm7::fastLoadTrailer(FILE *file) {
    fastLoadSnd(file);
    sndHleLoadEnd(core); // (integ/r2 review 3: no audible trailer taken, no ARM7_SND_HLE event in NDS mode)
}

void HleArm7::fastLoadSnd(FILE *file) {
    Arm7SndState &s = core->arm7Fast.snd;
    memset(&s, 0, sizeof(s));
    sndHleLoadBegin(core);
    LegacySnd old;
    if (fseek(file, -(long)(8 + sizeof(LegacySnd)), SEEK_END) == 0 && fread(&old, sizeof(old), 1, file) == 1 &&
        old.magic == 0x4E533741u && old.active && inMainRam(old.work, k_work_size)) {
        s.work = old.work;
        s.playerStatus = 0; // (no track positions: its players end, NNS lets their handles go)
        for (int p = 0; p < 16; p++) {
            s.seqBase[p] = s.seqAddr[p] = old.seqAddr[p];
            s.playerTempo[p] = 120;
            s.chInitFrames[p] = old.chInitFrames[p];
            s.chFrames[p] = old.chFrames[p];
        }
        s.channelStatus = old.channelStatus;
        s.captureStatus = old.captureStatus;
        s.playerPaused = old.playerPaused;
        memcpy(s.alarmTick, old.alarmTick, sizeof(s.alarmTick));
        memcpy(s.alarmPeriod, old.alarmPeriod, sizeof(s.alarmPeriod));
        memcpy(s.alarmAcc, old.alarmAcc, sizeof(s.alarmAcc));
        memcpy(s.alarmId, old.alarmId, sizeof(s.alarmId));
        s.alarmActive = old.alarmActive;
        s.active = 1;
        s.detached = 1;
        return;
    }
    if (fseek(file, -(long)(8 + sizeof(Arm7SndState)), SEEK_END) != 0) return;
    Arm7SndState in;
    if (fread(&in, sizeof(in), 1, file) != 1 || in.magic != k_snd_magic || in.size != sizeof(in)) return;
    if (in.work && !inMainRam(in.work, k_work_size)) return;
    if (in.active && !in.work) in.active = 0;
    s = in;
    s.magic = 0;
    s.size = 0;
    // (fastSync after this drops the HLE when the load is not silent: sndHandoff)
    sndHleLoadTrailer(core, file); // (the audible driver's 'A7S3', before this one)
}

// The silent sequencer: NitroSDK's SSEQ interpreter (snd seq.c's track step) without the notes. It keeps what the ARM9
// can read back: which players play (a track's FIN, every track ended), the sequence variables (0xB0-0xBD write the
// player's local variables 0-15 and the global ones 16-31 in the shared work: games wait for them, MKDS's title starts
// its demo when the title tune sets player 1's variables), and tickCounter. Jumps, calls and open-track offsets are
// relative to the player's seqBase (an SSAR's data block for its sequences, seqOffset != 0).
namespace {
inline uint8_t rd8(Core *c, uint32_t a) { return c->memory.read<uint8_t>(1, a); }
inline uint32_t rdU24(Core *c, uint32_t a) {
    return rd8(c, a) | ((uint32_t)rd8(c, a + 1) << 8) | ((uint32_t)rd8(c, a + 2) << 16);
}
inline uint32_t varAddr(uint32_t work, uint32_t p, uint32_t v) {
    return v < 16u ? work + 0x20u + p * 0x24u + v * 2u : work + 0x260u + (v - 16u) * 2u;
}
}

void HleArm7::sndStopPlayer(uint32_t p) {
    Arm7SndState &s = core->arm7Fast.snd;
    for (int i = 0; i < 32; i++)
        if ((s.track[i].flags & SNDT_ACTIVE) && s.track[i].player == p) memset(&s.track[i], 0, sizeof(s.track[i]));
    s.playerStatus &= ~(1u << p);
    s.playerPaused &= (uint16_t)~(1u << p);
}

void HleArm7::sndOpenTrack(uint32_t p, uint32_t no, uint32_t pos) {
    Arm7SndState &s = core->arm7Fast.snd;
    Arm7SndTrack *t = nullptr;
    for (int i = 0; i < 32 && !t; i++)
        if ((s.track[i].flags & SNDT_ACTIVE) && s.track[i].player == p && s.track[i].no == no) t = &s.track[i];
    for (int i = 0; i < 32 && !t; i++)
        if (!(s.track[i].flags & SNDT_ACTIVE)) t = &s.track[i];
    if (!t) return; // (all 32 in use: NitroSDK does not open it either)
    memset(t, 0, sizeof(*t));
    t->pos = pos;
    t->player = (uint8_t)p;
    t->no = (uint8_t)no;
    t->flags = SNDT_ACTIVE | SNDT_NOTEWAIT | SNDT_CMP;
}

void HleArm7::sndStartPlayer(uint32_t p) {
    Arm7SndState &s = core->arm7Fast.snd;
    sndStopPlayer(p);
    if (!inMainRam(s.seqBase[p], 1) || !inMainRam(s.seqAddr[p], 1)) return;
    sndOpenTrack(p, 0, s.seqAddr[p]);
    s.playerStatus |= (1u << p);
    s.playerTempo[p] = 120;
    s.tickFrac[p] = 0;
    s.playerTick[p] = 0;
    core->memory.write<uint32_t>(1, s.work + 0x20u + p * 0x24u + 0x20u, 0); // tickCounter
}

// How long a note sounds, in the player's ticks: NitroSDK's track (and so its player) stays alive after FIN until its
// channels have finished, so a voice clip or a jingle's last note keeps the player playing (MKDS's title waits for
// that). A length gives the note-off (the wave may end sooner); length 0 plays a one-shot wave to its end. The wave:
// the player's bank (SBNK as loaded: waveArcLink[4] at 0x18, instCount 0x38, instOffset[] 0x3C: type in the low
// byte, offset above), the program's instrument (1 PCM; 0x10 drum set: min, max, 12-byte entries; 0x11 key split:
// 8 top keys, 12-byte entries), its wave archive (SWAR: waveCount 0x38, waveOffset[] 0x3C) and the wave's
// SNDWaveParam (format, loop flag, rate, timer, loop start, loop length in words), played at rate * 2^(key-orig/12).
// A looping wave, PSG, noise or anything not found: only the length (0: none past FIN).
uint32_t HleArm7::sndNoteTicks(uint32_t p, uint32_t program, uint32_t key, int32_t len) const {
    const Arm7SndState &s = core->arm7Fast.snd;
    auto rd32 = [&](uint32_t a) { return core->memory.read<uint32_t>(1, a); };
    auto rd16 = [&](uint32_t a) { return (uint32_t)core->memory.read<uint16_t>(1, a); };
    uint32_t lenTicks = len > 0 ? (uint32_t)len : 0;
    uint32_t bank = s.seqBank[p];
    if (!inMainRam(bank, 0x40) || (bank & 3u) || rd32(bank) != 0x4B4E4253u) return lenTicks; // "SBNK"
    uint32_t count = rd32(bank + 0x38);
    if (program >= count || count > 0x1000u || !inMainRam(bank + 0x3Cu, count * 4u)) return lenTicks;
    uint32_t ent = rd32(bank + 0x3Cu + program * 4u), type = ent & 0xFFu, inst = bank + (ent >> 8), param = 0;
    if (!inMainRam(inst, 0x80)) return lenTicks;
    if (type == 1u) param = inst;
    else if (type == 0x10u) {
        uint32_t lo = rd8(core, inst), hi = rd8(core, inst + 1);
        if (key < lo || key > hi) return lenTicks;
        uint32_t e = inst + 2u + (key - lo) * 12u;
        if (!inMainRam(e, 12) || rd8(core, e) != 1u) return lenTicks;
        param = e + 2u;
    }
    else if (type == 0x11u) {
        uint32_t i = 0;
        while (i < 8u && rd8(core, inst + i) && key > rd8(core, inst + i)) i++;
        if (i == 8u || !rd8(core, inst + i)) return lenTicks;
        uint32_t e = inst + 8u + i * 12u;
        if (rd8(core, e) != 1u) return lenTicks;
        param = e + 2u;
    }
    else return lenTicks;
    uint32_t waveNo = rd16(param), arcNo = rd16(param + 2), orig = rd8(core, param + 4);
    if (arcNo >= 4u) return lenTicks;
    uint32_t arc = rd32(bank + 0x18u + arcNo * 8u);
    if (!inMainRam(arc, 0x40) || (arc & 3u) || rd32(arc) != 0x52415753u) return lenTicks; // "SWAR"
    uint32_t waves = rd32(arc + 0x38);
    if (waveNo >= waves || waves > 0x10000u) return lenTicks;
    uint32_t off = rd32(arc + 0x3Cu + waveNo * 4u);
    uint32_t wave = off < 0x02000000u ? arc + off : off;
    if (!inMainRam(wave, 12)) return lenTicks;
    uint32_t format = rd8(core, wave), loop = rd8(core, wave + 1), rate = rd16(wave + 2);
    if (loop || !rate || format > 2u) return lenTicks;
    uint32_t words = rd16(wave + 6) + (rd32(wave + 8) & 0x3FFFFFu);
    uint32_t samples = format == 0u ? words * 4u : format == 1u ? words * 2u : (words ? (words - 1u) * 8u : 0u);
    if (samples > 0x400000u) samples = 0x400000u;
    // 2^(n/12) in 1/4096
    static const uint16_t semis[12] = { 4096, 4340, 4598, 4871, 5161, 5468, 5793, 6137, 6502, 6889, 7298, 7732 };
    int32_t dk = (int32_t)key - (int32_t)orig + 120;
    if (dk < 0) dk = 0;
    if (dk > 239) dk = 239;
    uint32_t eff = (rate * semis[dk % 12]) >> 12; // (rate < 65536: under 2^31)
    int sh = dk / 12 - 10;
    eff = sh >= 0 ? eff << sh : eff >> -sh;
    if (eff < 64u) eff = 64u;
    uint32_t secQ8 = (samples << 8) / eff;                  // seconds in 1/256
    if (secQ8 > 600u * 256u) secQ8 = 600u * 256u;
    uint32_t tempo = s.playerTempo[p] ? s.playerTempo[p] : 120u;
    uint32_t waveTicks = (secQ8 * tempo * 4u) / (5u * 256u); // 48 ticks a beat: tempo * 0.8 ticks a second
    return (lenTicks && lenTicks < waveTicks) ? lenTicks : waveTicks;
}

void HleArm7::sndStepTrack(Arm7SndTrack &t) {
    Arm7SndState &s = core->arm7Fast.snd;
    if ((t.flags & SNDT_DONE) || (t.wait > 0 && --t.wait > 0)) return;
    const uint32_t p = t.player, base = s.seqBase[p];
    for (int guard = 0; t.wait <= 0; guard++) {
        uint32_t a = t.pos;
        if (guard >= 256 || !inMainRam(a, 16)) { t.flags |= SNDT_DONE; return; } // (a loop with no wait, off the RAM)
        uint8_t op = rd8(core, a++);
        bool run = true;
        int argMode = 0; // 1 random (s16 min, s16 max), 2 variable (u8 number)
        for (int k = 0; k < 3 && op >= 0xA0u && op <= 0xA2u; k++) {
            if (op == 0xA2u) run = run && (t.flags & SNDT_CMP);
            else argMode = op == 0xA0u ? 1 : 2;
            op = rd8(core, a++);
        }
        // the command's last argument: 0 variable length, 1 u8, 2 s16 (or what a prefix gives instead)
        auto last = [&](int kind) -> int32_t {
            if (argMode == 1) {
                int32_t lo = (int16_t)(rd8(core, a) | (rd8(core, a + 1) << 8));
                int32_t hi = (int16_t)(rd8(core, a + 2) | (rd8(core, a + 3) << 8));
                a += 4;
                if (hi < lo) { int32_t x = lo; lo = hi; hi = x; }
                s.rng = s.rng * 1664525u + 1013904223u;
                return lo + (int32_t)((s.rng >> 16) % (uint32_t)(hi - lo + 1));
            }
            if (argMode == 2) {
                uint8_t v = rd8(core, a++);
                return v < 32u ? (int32_t)(int16_t)core->memory.read<uint16_t>(1, varAddr(s.work, p, v)) : 0;
            }
            if (kind == 1) return rd8(core, a++);
            if (kind == 2) { int32_t v = (int16_t)(rd8(core, a) | (rd8(core, a + 1) << 8)); a += 2; return v; }
            uint32_t v = 0;
            for (int i = 0; i < 4; i++) {
                uint8_t b = rd8(core, a++);
                v = (v << 7) | (b & 0x7Fu);
                if (!(b & 0x80u)) break;
            }
            return (int32_t)v;
        };

        if (op < 0x80u) { // note: velocity, length; in note-wait mode (the default) the track waits for it
            a++;
            int32_t len = last(0);
            t.pos = a;
            if (run) {
                uint32_t end = s.playerTick[p] + sndNoteTicks(p, t.program, op, len);
                if ((int32_t)(end - t.soundEnd) > 0) t.soundEnd = end;
                if (t.flags & SNDT_NOTEWAIT) t.wait = len;
            }
            continue;
        }
        switch (op) {
        case 0x80u: { int32_t v = last(0); t.pos = a; if (run) t.wait = v; break; } // wait
        case 0x81u: { int32_t v = last(0); t.pos = a; if (run) t.program = (uint16_t)v; break; } // program
        case 0x93u: {                                                                   // open track
            uint32_t no = rd8(core, a) & 15u, off = rdU24(core, a + 1);
            t.pos = a + 4;
            if (run) sndOpenTrack(p, no, base + off);
            break;
        }
        case 0x94u: { uint32_t off = rdU24(core, a); t.pos = run ? base + off : a + 3; break; } // jump
        case 0x95u: {                                                                            // call
            uint32_t off = rdU24(core, a);
            t.pos = a + 3;
            if (run && t.depth < 3) {
                t.stack[t.depth] = a + 3;
                t.loopCnt[t.depth] = 0;
                t.depth++;
                t.pos = base + off;
            }
            break;
        }
        case 0xE0u: case 0xE3u: last(2); t.pos = a; break;
        case 0xE1u: { int32_t v = last(2); t.pos = a; if (run && v > 0) s.playerTempo[p] = (uint16_t)(v > 1023 ? 1023 : v); break; }
        case 0xFCu: // loop end
            t.pos = a;
            if (run && t.depth) {
                uint8_t &c = t.loopCnt[t.depth - 1];
                if (c == 0) t.pos = t.stack[t.depth - 1];          // for ever
                else if (--c == 0) t.depth--;
                else t.pos = t.stack[t.depth - 1];
            }
            break;
        case 0xFDu: // return
            t.pos = a;
            if (run && t.depth) { t.depth--; t.pos = t.stack[t.depth]; }
            break;
        case 0xFEu: t.pos = a + 2; break; // track allocation mask (tracks are taken at open)
        case 0xFFu: if (run) { t.flags |= SNDT_DONE; return; } t.pos = a; break;
        default:
            if (op >= 0xB0u && op <= 0xBDu) { // variable operations: number, s16
                uint32_t v = rd8(core, a++);
                int32_t val = last(2);
                t.pos = a;
                if (!run || v >= 32u) break;
                uint32_t va = varAddr(s.work, p, v);
                int32_t x = (int16_t)core->memory.read<uint16_t>(1, va);
                bool cmp = false, isCmp = op >= 0xB8u;
                switch (op) {
                case 0xB0u: x = val; break;
                case 0xB1u: x += val; break;
                case 0xB2u: x -= val; break;
                case 0xB3u: x *= val; break;
                case 0xB4u: if (val) x /= val; break;
                case 0xB5u: x = val >= 0 ? (int32_t)((uint32_t)x << (val & 31)) : x >> ((-val) & 31); break;
                case 0xB6u: {
                    s.rng = s.rng * 1664525u + 1013904223u;
                    uint32_t r = (s.rng >> 16) % (uint32_t)((val < 0 ? -val : val) + 1);
                    x = val < 0 ? -(int32_t)r : (int32_t)r;
                    break;
                }
                case 0xB8u: cmp = x == val; break;
                case 0xB9u: cmp = x >= val; break;
                case 0xBAu: cmp = x > val; break;
                case 0xBBu: cmp = x <= val; break;
                case 0xBCu: cmp = x < val; break;
                case 0xBDu: cmp = x != val; break;
                default: break; // (0xB7)
                }
                if (isCmp) t.flags = (uint8_t)(cmp ? (t.flags | SNDT_CMP) : (t.flags & ~SNDT_CMP));
                else core->memory.write<uint16_t>(1, va, (uint16_t)x);
                break;
            }
            if (op >= 0xC0u && op <= 0xDFu) { // one-byte parameters
                int32_t v = last(1);
                t.pos = a;
                if (!run) break;
                if (op == 0xC7u) t.flags = (uint8_t)(v ? (t.flags | SNDT_NOTEWAIT) : (t.flags & ~SNDT_NOTEWAIT));
                else if (op == 0xD4u && t.depth < 3) { // loop start: count (0 = for ever)
                    t.stack[t.depth] = a;
                    t.loopCnt[t.depth] = (uint8_t)v;
                    t.depth++;
                }
                break;
            }
            t.flags |= SNDT_DONE; // a command NitroSDK does not have: the track ends (never a hang)
            return;
        }
    }
}

void HleArm7::sndSeqFrame() {
    Arm7SndState &s = core->arm7Fast.snd;
    for (uint32_t p = 0; p < 16; p++) {
        uint32_t bit = 1u << p;
        if (!(s.playerStatus & bit) || (s.playerPaused & bit)) continue;
        uint32_t frac = s.tickFrac[p] + (uint32_t)s.playerTempo[p] * 4u;
        uint32_t tAddr = s.work + 0x20u + p * 0x24u + 0x20u;
        while (frac >= 300u && (s.playerStatus & bit)) {
            frac -= 300u;
            bool any = false;
            for (int i = 0; i < 32; i++) {
                Arm7SndTrack &t = s.track[i];
                if ((t.flags & SNDT_ACTIVE) && t.player == p) {
                    sndStepTrack(t);
                    if ((t.flags & SNDT_DONE) && (int32_t)(t.soundEnd - s.playerTick[p]) <= 0) t.flags = 0;
                    else any = true;
                }
            }
            s.playerTick[p]++;
            core->memory.write<uint32_t>(1, tAddr, core->memory.read<uint32_t>(1, tAddr) + 1u);
            if (!any) sndStopPlayer(p);
        }
        s.tickFrac[p] = (uint16_t)frac;
    }
}

namespace {
struct ListScan { uint32_t work; bool start, unknown, broken; };
}

static ListScan scanList(Core *core, uint32_t cur) {
    ListScan r = { 0, false, false, false };
    for (int n = 0; cur; n++) {
        if (n >= 256 || (cur & 3u) || !inMainRam(cur, 24)) { r.broken = true; break; }
        uint32_t id = core->memory.read<uint32_t>(1, cur + 4);
        if (id == 29u) { // SHARED_WORK
            uint32_t a0 = core->memory.read<uint32_t>(1, cur + 8);
            if (!inMainRam(a0, k_work_size) || (a0 & 3u)) r.broken = true;
            else r.work = a0;
        }
        else if (id == 0u || id == 3u || id == 12u) r.start = true; // START_SEQ, START_PREPARED_SEQ, START_TIMER
        // READ_DRIVER_INFO (33) and anything newer: the real driver answers (sound/r4: 33 the audible driver's when
        // it can: sndHleInfo, asked only for a list that has one; mix-gate: silent too)
        else if (id > 32u && !(id == 33u && core->sndHle && sndHleInfo(core))) r.unknown = true;
        cur = core->memory.read<uint32_t>(1, cur);
    }
    return r;
}

bool HleArm7::fastTrySnd(uint32_t value) {
    Arm7FastState &f = core->arm7Fast;
    Arm7SndState &s = f.snd;
    Arm7FastStats &st = nds_arm7_fast_stats;

    // The wake word (SND_FlushCommand's SND_COMMAND_IMMEDIATE): the HLE answered the list already
    if (value == 0x00000007u) {
        if (s.active) { if (!(core->sndHle && sndHleWake(core))) s.wakeSeen = 1; return true; } // (the audible driver: an iteration)
        if (f.active) {
            if (f.unthrottleFrames < 2) f.unthrottleFrames = 2;
            core->timers[1].setScale(0);
        }
        return false;
    }

    uint32_t cur = (value & ~0x3Fu) >> 6;
    if (!(value & 0x80000000u) || cur < 0x02000000u || cur >= 0x02400000u) {
        // a tag-7 word this HLE does not know: the real driver answers it, and from now on everything else
        // (a message word, no list: no finishCommandTag; it goes on to the real driver, detached or not)
        if (s.active && !s.restoring) {
            st.watchdog++;
            sndHandoff();
            applyFastState(f.active, f.mode);
        }
        return false;
    }

    ListScan ls = scanList(core, cur);
    if (s.active) {
        // A command this HLE cannot answer (READ_DRIVER_INFO) or a broken chain: answered as far as known (its
        // finishCommandTag must come: the detached driver would count none), and the real driver takes over
        if ((ls.unknown || ls.broken) && !s.restoring) {
            if (ls.unknown) st.unknownIds++;
            else st.watchdog++;
            sndHandoff();
            applyFastState(f.active, f.mode);
        }
        if (s.active) {
            s.listSeen = 1;
            st.lists++;
            goto answer;
        }
    }

    // The real ARM7 gets this list. Alarms left running here by a handoff stop when it sets one up or starts/stops it
    if (s.alarmActive) {
        uint32_t c = cur;
        for (int n = 0; c && n < 256 && !(c & 3u) && inMainRam(c, 24); n++) {
            uint32_t id = core->memory.read<uint32_t>(1, c + 4);
            uint32_t a0 = core->memory.read<uint32_t>(1, c + 8);
            uint32_t a2 = core->memory.read<uint32_t>(1, c + 16);
            if (id == 18u) s.alarmActive &= (uint8_t)~(1u << (a0 & 7u));
            else if (id == 12u || id == 13u) s.alarmActive &= (uint8_t)~(a2 & 0xFFu);
            c = core->memory.read<uint32_t>(1, c);
        }
    }
    st.forwarded++;
    if (ls.broken) return false;
    if (ls.work) {
        // SND_Init's SHARED_WORK always reaches the real ARM7 (so it can take over at any time); the HLE may begin
        // at a later list
        bool keepAlarms = s.alarmActive != 0;
        Arm7SndState old = s;
        memset(&s, 0, sizeof(s));
        if (keepAlarms) {
            s.alarmActive = old.alarmActive;
            memcpy(s.alarmTick, old.alarmTick, sizeof(s.alarmTick));
            memcpy(s.alarmPeriod, old.alarmPeriod, sizeof(s.alarmPeriod));
            memcpy(s.alarmAcc, old.alarmAcc, sizeof(s.alarmAcc));
            memcpy(s.alarmId, old.alarmId, sizeof(s.alarmId));
        }
        // (integ/r2 review 4) the key on with sound: the fast path is off until the audible driver knows the game's
        // (sndHleAllow); sndHleBegin turns it on for a known one
        if (!(f.active && (f.mode & ARM7F_IPC_SND)) && nds_snd_hle && !core->spu.silentMode()) sndHleBegin(core, cur);
        if (f.active && (f.mode & ARM7F_IPC_SND)) {
            s.work = ls.work;
            s.tag0 = core->memory.read<uint32_t>(1, ls.work);
            s.fwdLists = 1;
            s.noEngage = ls.start ? 1 : 0;
            sndHleBegin(core, cur);
        }
        return false;
    }
    if (!s.work) return false;
    // The HLE begins at a list after SHARED_WORK once the real driver has finished every list forwarded so far (its
    // finishCommandTag read-modify-write must not meet ours) and has started nothing (no player or channel of its own)
    // (integ/r2 review 4: with sound on, only while the audible driver follows)
    if (!s.noEngage && f.active && (f.mode & ARM7F_IPC_SND) && !ls.unknown && core->ipc.fifoCount(0) <= 14u &&
        (core->spu.silentMode() || (core->sndHle && sndHleAllow(core))) &&
        core->memory.read<uint32_t>(1, s.work) - s.tag0 == s.fwdLists) {
        uint32_t work = s.work;
        uint8_t alarms = s.alarmActive;
        Arm7SndState old = s;
        memset(&s, 0, sizeof(s));
        s.work = work;
        s.alarmActive = alarms;
        memcpy(s.alarmTick, old.alarmTick, sizeof(s.alarmTick));
        memcpy(s.alarmPeriod, old.alarmPeriod, sizeof(s.alarmPeriod));
        memcpy(s.alarmAcc, old.alarmAcc, sizeof(s.alarmAcc));
        memcpy(s.alarmId, old.alarmId, sizeof(s.alarmId));
        s.active = 1;
        s.listSeen = 1;
        memset(s.paramOff, 0xFF, sizeof(s.paramOff));
        s.rng = 0x12345678u;
        // the real driver lets go of the shared work (its finishCommandTag++ for this list goes through NULL)
        s.detached = sndInject(0x0Cu, 29u, 0, 0, 0, 0) ? 1 : 0;
        sndHleEngage(core); // (the audible driver begins here if it followed every list)
        st.engaged++;
        st.forwarded--;
        st.lists++;
        applyFastState(f.active, f.mode);
        goto answer;
    }
    if (ls.start || ls.unknown) s.noEngage = 1;
    if (s.fwdLists < 0xFFFFu) s.fwdLists++;
    if (core->sndHle) sndHleMirror(core, cur);
    return false;

answer:
    // The audible driver runs a list where the real one does: at the wake word after it, or the next periodic iteration
    if (int r = core->sndHle ? sndHleAnswer(core, cur) : 0) return r > 0;
    // Walk the linked list of SNDCommands in Main RAM (scanList checked the chain)
    for (int n = 0; cur && n < 256 && !(cur & 3u) && inMainRam(cur, 24); n++) {
        uint32_t nxt = core->memory.read<uint32_t>(1, cur);
        uint32_t cid = core->memory.read<uint32_t>(1, cur + 4);
        uint32_t a0  = core->memory.read<uint32_t>(1, cur + 8);
        uint32_t a1  = core->memory.read<uint32_t>(1, cur + 12);
        uint32_t a2  = core->memory.read<uint32_t>(1, cur + 16);
        uint32_t a3  = core->memory.read<uint32_t>(1, cur + 20);

        // (a handoff under way: a player the game changes now is given to the real driver again)
        if (s.restoring && cid <= 5u) {
            uint32_t p = a0 & 15u, cur0 = 0;
            while (cur0 < 16u && !(s.restoreSync & (1u << cur0))) cur0++;
            if (cur0 == p) s.restorePart = 0;
            s.restoreSync |= (uint16_t)(1u << p);
        }
        else if (s.restoring && (cid == 30u || cid == 31u)) s.restoreSync |= (uint16_t)s.playerStatus;
        switch (cid) {
        case 0: { // START_SEQ: player, seqBase, seqOffset, bank (the local variables start at -1)
            uint32_t p = a0 & 15u;
            s.seqBase[p] = a1;
            s.seqAddr[p] = a1 + a2;
            s.seqBank[p] = a3;
            for (uint32_t v = 0; v < 16; v++) core->memory.write<uint16_t>(1, varAddr(s.work, p, v), 0xFFFFu);
            memset(s.paramOff[p], 0xFF, sizeof(s.paramOff[p]));
            s.allocTracks[p] = 0;
            sndStartPlayer(p);
            break;
        }
        case 1: // STOP_SEQ
            sndStopPlayer(a0 & 15u);
            break;
        case 2: { // PREPARE_SEQ
            uint32_t p = a0 & 15u;
            sndStopPlayer(p);
            s.seqBase[p] = a1;
            s.seqAddr[p] = a1 + a2;
            s.seqBank[p] = a3;
            for (uint32_t v = 0; v < 16; v++) core->memory.write<uint16_t>(1, varAddr(s.work, p, v), 0xFFFFu);
            memset(s.paramOff[p], 0xFF, sizeof(s.paramOff[p]));
            s.allocTracks[p] = 0;
            break;
        }
        case 3: // START_PREPARED_SEQ
            sndStartPlayer(a0 & 15u);
            break;
        case 5: { // SKIP_SEQ: player, ticks (run at once, at most 16384)
            uint32_t p = a0 & 15u;
            if (!(s.playerStatus & (1u << p))) break;
            uint32_t tempo = s.playerTempo[p];
            uint16_t frac = s.tickFrac[p];
            s.playerTempo[p] = 75; // (one tick per 300 below)
            uint32_t n = a1 < 16384u ? a1 : 16384u;
            for (uint32_t i = 0; i < n && (s.playerStatus & (1u << p)); i++) {
                s.tickFrac[p] = 0;
                uint16_t keepPause = s.playerPaused;
                s.playerPaused = 0;
                for (uint32_t q = 0; q < 16; q++) // (only this player)
                    if (q != p && (s.playerStatus & (1u << q))) s.playerPaused |= (uint16_t)(1u << q);
                sndSeqFrame();
                s.playerPaused = keepPause;
            }
            s.playerTempo[p] = (uint16_t)tempo;
            s.tickFrac[p] = frac;
            break;
        }
        case 4: { // PAUSE_SEQ
            uint32_t p = a0 & 15u;
            if (a1) s.playerPaused |= (uint16_t)(1u << p);
            else s.playerPaused &= (uint16_t)~(1u << p);
            break;
        }
        case 6: { // PLAYER_PARAM: player, offset, value, size (kept for a handoff: the last one per offset)
            uint32_t p = a0 & 15u, slot = 4;
            for (uint32_t i = 0; i < 4 && slot == 4; i++)
                if (s.paramOff[p][i] == (uint8_t)a1 || s.paramOff[p][i] == 0xFFu) slot = i;
            if (slot < 4) { s.paramOff[p][slot] = (uint8_t)a1; s.paramVal[p][slot] = a2; s.paramSize[p][slot] = (uint8_t)a3; }
            break;
        }
        case 9: // ALLOCATABLE_CHANNEL: player, track mask, channel mask (kept for a handoff)
            s.allocTracks[a0 & 15u] = (uint16_t)a1;
            s.allocChannels[a0 & 15u] = (uint16_t)a2;
            break;
        case 10: { // PLAYER_LOCAL_VAR
            uint32_t p = a0 & 15u;
            uint32_t v = a1 & 15u;
            core->memory.write<uint16_t>(1, s.work + 0x20u + p * 0x24u + v * 2u, (uint16_t)a2);
            break;
        }
        case 11: { // PLAYER_GLOBAL_VAR
            uint32_t v = a0 & 15u;
            core->memory.write<uint16_t>(1, s.work + 0x260u + v * 2u, (uint16_t)a1);
            break;
        }
        case 12: { // START_TIMER
            uint16_t chM = (uint16_t)(a0 & 0xFFFFu);
            uint16_t capM = (uint16_t)(a1 & 0x3u);
            uint8_t alM = (uint8_t)(a2 & 0xFFu);
            s.channelStatus |= chM;
            for (int c = 0; c < 16; c++) {
                if (chM & (1u << c))
                    s.chFrames[c] = s.chInitFrames[c] ? s.chInitFrames[c] : 0xFFFFu;
            }
            s.captureStatus |= capM;
            s.alarmActive |= alM;
            for (int a = 0; a < 8; a++) {
                if (alM & (1u << a))
                    s.alarmAcc[a] = (int32_t)s.alarmTick[a];
            }
            break;
        }
        case 13: { // STOP_TIMER
            uint16_t chM = (uint16_t)(a0 & 0xFFFFu);
            s.channelStatus &= (uint16_t)~chM;
            for (int c = 0; c < 16; c++) {
                if (chM & (1u << c)) s.chFrames[c] = 0;
            }
            s.captureStatus &= (uint16_t)~(a1 & 0x3u);
            s.alarmActive &= (uint8_t)~(a2 & 0xFFu);
            break;
        }
        case 14: { // SETUP_CHANNEL_PCM
            uint32_t c = a0 & 15u;
            uint32_t loopMode = (a3 >> 26) & 3u;   // (integ/r3, review C2: the loop mode is arg[3]'s, as SndDrv reads it; was a0's timer bits)
            s.chInitFrames[c] = (loopMode == 2u) ? 20u : 0xFFFFu; // 2 = one-shot
            break;
        }
        case 15: case 16: { // SETUP_CHANNEL_PSG / NOISE
            s.chInitFrames[a0 & 15u] = 0xFFFFu;
            break;
        }
        case 18: { // SETUP_ALARM
            uint32_t a = a0 & 7u;
            s.alarmTick[a] = a1;
            s.alarmPeriod[a] = a2;
            s.alarmId[a] = (uint8_t)a3;
            break;
        }
        case 30: case 31: { // INVALIDATE_SEQ / INVALIDATE_BANK (start, end): the players using that data stop
            for (int p = 0; p < 16; p++) {
                uint32_t a = (cid == 30u) ? s.seqAddr[p] : s.seqBank[p];
                if ((s.playerStatus & (1u << p)) && a >= a0 && a <= a1) sndStopPlayer((uint32_t)p);
            }
            break;
        }
        case 29: // SHARED_WORK again (the sound system set up anew): the HLE answers in the new one
            if (inMainRam(a0, k_work_size) && !(a0 & 3u)) s.work = a0;
            break;
        default: // parameters, capture, channel locks, INVALIDATE_WAVE: nothing the ARM9 reads back
            break;
        }
        cur = nxt;
    }

    // finishCommandTag: read-modify-write, as the real driver does it
    core->memory.write<uint32_t>(1, s.work + 0x00u, core->memory.read<uint32_t>(1, s.work) + 1u);
    core->memory.write<uint32_t>(1, s.work + 0x04u, s.playerStatus);
    if (!s.restoring) { // (while restoring, sndInject's node sits at 0x08)
        core->memory.write<uint16_t>(1, s.work + 0x08u, s.channelStatus);
        core->memory.write<uint16_t>(1, s.work + 0x0Au, s.captureStatus);
    }
    return true;
}

void HleArm7::fastSndFrame() {
    Arm7SndState &s = core->arm7Fast.snd;
    if (core->sndHle && sndHleAudible(core)) return; // (the audible driver runs on its own event)
    if (s.active && s.restoring) {
        sndRestoreStep();
        if (!s.active && !s.alarmActive) return;
    }

    if (s.active && s.work) {
        if (!s.restoring && (core->memory.read<uint32_t>(1, s.work + 0x04u) != s.playerStatus ||
            core->memory.read<uint16_t>(1, s.work + 0x08u) != s.channelStatus))
            nds_arm7_fast_stats.overwritten++;
        sndSeqFrame();

        // Advance one-shot PCM channels
        for (int c = 0; c < 16; c++) {
            uint16_t bit = (uint16_t)(1u << c);
            if (!(s.channelStatus & bit) || s.chFrames[c] == 0xFFFFu) continue;
            if (s.chFrames[c] > 1u) s.chFrames[c]--;
            else {
                s.chFrames[c] = 0;
                s.channelStatus &= (uint16_t)~bit;
            }
        }

        core->memory.write<uint32_t>(1, s.work + 0x04u, s.playerStatus);
        if (!s.restoring) {
            core->memory.write<uint16_t>(1, s.work + 0x08u, s.channelStatus);
            core->memory.write<uint16_t>(1, s.work + 0x0Au, s.captureStatus);
        }
    }

    // Tick NitroSDK SND alarms (1 frame = 560,190 ARM9 cyc / 64 = 8,753 OS_Ticks); at most 4 callbacks a frame, the
    // ones a shorter period would add dropped (the count of missed periods does not grow without bound)
    if (s.alarmActive) {
        for (int a = 0; a < 8; a++) {
            if (!(s.alarmActive & (1u << a))) continue;
            s.alarmAcc[a] -= 8753;
            int guard = 0;
            while (s.alarmAcc[a] <= 0 && guard++ < 4) {
                uint32_t msg = ((uint32_t)s.alarmId[a] << 14) | ((uint32_t)a << 6) | 7u;
                core->ipc.writeIpcFifoSend(1, -1, msg);
                if (s.alarmPeriod[a] > 0) s.alarmAcc[a] += (int32_t)s.alarmPeriod[a];
                else { s.alarmActive &= (uint8_t)~(1u << a); break; }
            }
            if (s.alarmAcc[a] <= 0 && s.alarmPeriod[a] > 0)
                s.alarmAcc[a] = (s.alarmPeriod[a] < 0x40000000u) ? (int32_t)s.alarmPeriod[a] : 0x40000000;
        }
    }

    // Watchdog: a wake word in frame after frame with no list means the ARM9 waits for something this HLE does not
    // give: the real driver takes over
    if (s.active) {
        if (s.wakeSeen && !s.listSeen) {
            if (++s.wakeFrames >= 120 && !s.restoring) {
                nds_arm7_fast_stats.watchdog++;
                sndHandoff();
                applyFastState(core->arm7Fast.active, core->arm7Fast.mode);
                return;
            }
        }
        else s.wakeFrames = 0;
        s.wakeSeen = 0;
        s.listSeen = 0;
    }
}

void HleArm7::fastFrame() {
    Arm7FastState &f = core->arm7Fast;
    uint16_t ext = core->input.readExtKeyIn();
    if (!(ext & BIT(6))) // Pen down
        f.touchGrace = 8;
    else if (f.touchGrace)
        f.touchGrace--;

    // The frame edge (fix/touch, "The VCount hold" at fastArm7IrqTask): the compare's changes of the frame ending become
    // the previous frame's
    f.vcount = (uint8_t)((f.vcount & VC_HOLD) | ((f.vcount & VC_WCUR) << 1));

    if (f.unthrottleFrames)
        f.unthrottleFrames--;

    fastSync();

    if (f.snd.active || f.snd.alarmActive)
        fastSndFrame();
}

// NitroSDK's X/Y/Debug/Lid word (0x02FFFFA8). The game's own ARM7 copies KEYXY there from an OS alarm every 4 ms (Timer 1,
// so 0-63 lines after the input; Platinum with arm7fast=0: 13 lines after it in one frame, 28 in another). While the
// ARM7's timers run slowed (the HLE answers the sound) that alarm comes 64 times less often, so the word is written
// here, when the frontend has just applied the frame's input (noods_core.cpp apply_input_to), before any code of the
// frame runs: no later than the game's own ARM7 would. While they run at full speed the alarm keeps the word as on the
// game's own ARM7, to the line. fix/touch: it was written at the frame's end (fastFrame, before the next input), so X
// and Y reached the game a frame late with the HLE answering (Platinum's X menu 2 pictures late)
void HleArm7::fastKeys() {
    if (core->arm7Fast.active && core->timers[1].getScale()) writeKeyXY(core);
}

// The VCount hold (fix/touch). NitroSDK's touch auto-sampling is a chain of V-count alarms (NSMB and Rhythm Heaven
// lines 0, 65, 131, 197; MKDS 10, 75, 141, 207): at each the ARM7 OS's handler samples, sets DISPSTAT's compare to the
// next alarm's line and sends the ARM9 the sample (its slot in the PXI word). While the pen is up the hook below clears
// the VCount IRQ without running it, so the compare stays and the chain stands still. The game's own ARM7 code, at the
// frame edge where a new input is applied (endFrame, line 192), has its compare at the chain's first line after the
// edge, and takes its first pen-down sample there. Before this fix the chain stood wherever it was cleared: Rhythm
// Heaven's at 65, so its first pen-down sample came at line 65 of the next frame, two samples (197, 0) late, and the
// title's flick was not taken (DEVNOTES "fix/touch"). Now an idle VCount IRQ is held only when the compare was set
// before the last frame edge (no change since, VC_WCUR clear) by a chain that was stepping in the frame before it
// (VC_WPREV) or is held already (VC_HOLD): the first alarm after the edge. Otherwise it runs, and the chain goes on to
// that alarm, where it stays. A compare changed by anything else, a touch word to the real ARM7, a load or a reset
// leave nothing held until the chain is seen stepping again.
void HleArm7::fastArm7IrqTask(void *obj, int) {
    Core *c = (Core *)obj;
    Arm7FastState &f = c->arm7Fast;
    Interpreter &arm7 = c->interpreter[1];
    if (f.active && arm7.halted && arm7.readIme()) {
        uint32_t pend = arm7.readIe(0) & arm7.readIrf(0);
        if (pend && !(arm7.readIe(1) & arm7.readIrf(1))) {
            // Hold the 4x/frame auto-touch VCount wakes while the stylus is idle, at the first alarm after the edge
            if (pend == BIT(2) && (f.mode & ARM7F_VCOUNT)) {
                bool penDown = !(c->input.readExtKeyIn() & BIT(6));
                if (!penDown && !f.touchGrace && !(f.vcount & VC_WCUR) && (f.vcount & (VC_WPREV | VC_HOLD))) {
                    f.vcount |= VC_HOLD;
                    arm7.writeIrf(0, BIT(2), BIT(2));
                    return;
                }
            }
            // Suppress idle ARM7 VBlank wakes
            if (pend == BIT(0) && (f.mode & ARM7F_VBLANK)) {
                arm7.writeIrf(0, BIT(0), BIT(0));
                return;
            }
        }
    }
    if (arm7.readIe(0) & arm7.readIrf(0) & BIT(2)) f.vcount &= ~VC_HOLD; // (a VCount IRQ that runs steps the chain)
    f.savedIrqFn(f.savedIrqObj, f.savedIrqArg);
}

bool HleArm7::fastTryIpc(uint32_t value, bool fifoEmpty) {
    Arm7FastState &f = core->arm7Fast;
    if (f.pmPending == 2 || f.injecting) return false;

    uint32_t tag = value & 0x1Fu;

    // NitroSDK SND (PXI Tag 7) HLE — stays active once engaged so finishCommandTag never stalls
    if (tag == 7u) {
        if (!f.active && !f.snd.active) fastSync();
        // (integ/r2 review 4: with the key on, SND_Init's list reaches the audible driver's check with the fast path off)
        if (f.snd.active || f.snd.work || f.snd.alarmActive || (f.active && (f.mode & ARM7F_IPC_SND)) || nds_snd_hle) {
            if (fastTrySnd(value)) return true;
        }
    }

    if (!f.active) return false;

    // If a deferred PM word was held and another word arrives that isn't its pair, flush it first
    if (f.pmPending == 1) {
        if ((f.mode & ARM7F_IPC_PM) && value == 0x40400248u && fifoEmpty) {
            f.pmPending = 0;
            core->ipc.writeIpcFifoSend(1, -1, 0xC038C008u);
            return true;
        }
        f.pmPending = 2;
        core->ipc.writeIpcFifoSend(0, -1, 0x8018C008u);
        f.pmPending = 0;
        fifoEmpty = false;
    }

    // Unthrottle ARM7 timers while the ARM7 works for the ARM9 with its own timeouts and alarms: NVRAM (4), MIC (9:
    // sampling runs on an ARM7 timer), WM (10: WM_Initialize, Download Play, Wi-Fi, local wireless), FS/CARD backup
    // (11), OS (12), CTRDG (13), CARD (14), WVR (15)
    if (tag == 4u || (tag >= 9u && tag <= 15u)) {
        f.unthrottleFrames = 8;
        if (tag == 9u) micOn = true;   // (integ/r3, review note 9: sticky, fastFrame's timer scale)
        core->timers[1].setScale(0);
        return false;
    }

    // Immediate SND command flush request when SND HLE is not engaged (legacy state fallback)
    if (value == 0x00000007u) {
        if (f.unthrottleFrames < 2) f.unthrottleFrames = 2;
        core->timers[1].setScale(0);
        return false;
    }

    // Fast-reply NitroSDK manual touch poll (0xC0000006) when stylus is idle. fix/touch: not in the 8 lines before the
    // frame edge (184-191): the game's own ARM7 samples 0-5 lines after the request (arm7fast=0, seven games), so there
    // its sample can already see the next frame's input (applied at line 192), which an answer now would not
    if ((f.mode & ARM7F_IPC_TOUCH) && value == 0xC0000006u && fifoEmpty) {
        bool penDown = !(core->input.readExtKeyIn() & BIT(6));
        if (!penDown && !f.touchGrace && (uint32_t)(core->gpu.readVCount() - 184u) >= 8u) {
            core->memory.write<uint16_t>(1, 0x2FFFFAA, 0x000);
            core->memory.write<uint16_t>(1, 0x2FFFFAC, 0x600);
            core->ipc.writeIpcFifoSend(1, -1, 0xC0200006u);
            return true;
        }
    }
    // (fix/touch: a touch word the real ARM7 takes may start, stop or move the sampling chain: nothing is held until the
    // chain is seen stepping again; fastArm7IrqTask)
    if (tag == 6u) f.vcount |= VC_WCUR;

    // Fast-reply NitroSDK SPI-dev0 PMIC polls (stubbed to 0 in NooDS Spi)
    if ((f.mode & ARM7F_IPC_PM) && fifoEmpty) {
        if (value == 0xC0194008u) {
            core->ipc.writeIpcFifoSend(1, -1, 0xC03C0008u);
            return true;
        }
        if (value == 0x8018C008u) {
            f.pmPending = 1;
            return true;
        }
    }

    return false;
}

void HleArm7::init() {
    // Permanently halt the ARM7 and set initial IPC state
    core->interpreter[1].halt(2);
    core->ipc.writeIpcSync(1, -1, 0x700);
    core->ipc.writeIpcFifoCnt(1, -1, 0x8000);
}

void HleArm7::saveState(FILE *file) {
    // Write state data to the file
    fwrite(&inited, 1, sizeof(inited), file);
    fwrite(&autoTouch, 1, sizeof(autoTouch), file);
}

void HleArm7::loadState(FILE *file) {
    // Read state data from the file
    fread(&inited, 1, sizeof(inited), file);
    fread(&autoTouch, 1, sizeof(autoTouch), file);
}

void HleArm7::ipcSync(uint8_t value) {
    // Catch unhandled HLE IPC sync requests
    if (inited) {
        LOG_CRIT("Unhandled HLE IPC sync sent after initialization\n");
        return;
    }

    // During init, decrement the sync value and send it back
    if (value > 0)
        return core->ipc.writeIpcSync(1, -1, (value - 1) << 8);

    // Set subsystem init flags and finish the init process
    core->memory.write<uint32_t>(1, 0x2FFFF8C, 0x3FFF0);
    inited = true;
}

void HleArm7::ipcFifo(uint32_t value) {
    // Handle FIFO commands based on the subsystem tag
    if (!inited) return;
    switch (value & 0x1F) { // Subsystem
    case 0x6: // Touch screen
        // Poll touch input manually or enable auto-polling
        if ((value & 0xC0000000) == 0xC0000000) {
            pollTouch(value | BIT(21));
        }
        else if ((value & 0xC0000000) == 0x40000000) {
            autoTouch = (value & BIT(22));
            pollTouch(0xC0204006);
        }
        return;

    default:
        // Stub unknown FIFO commands by replying with the same value
        LOG_CRIT("Unknown HLE IPC FIFO command: 0x%X\n", value);
        return core->ipc.writeIpcFifoSend(1, -1, value);
    }
}

void HleArm7::runFrame() {
    // Automatically poll extra keys and touch if enabled
    if (!inited) return;
    core->memory.write<uint16_t>(1, 0x2FFFFA8, (core->input.readExtKeyIn() & 0xB) << 10);
    if (autoTouch) pollTouch(0xC0240006);
}

void HleArm7::pollTouch(uint32_t value) {
    // Update touch values in shared memory and send a FIFO reply
    if (core->input.readExtKeyIn() & BIT(6)) { // Released
        core->memory.write<uint16_t>(1, 0x2FFFFAA, 0x000);
        core->memory.write<uint16_t>(1, 0x2FFFFAC, 0x600);
    }
    else { // Pressed
        core->memory.write<uint16_t>(1, 0x2FFFFAA, (core->spi.touchX >> 0));
        core->memory.write<uint16_t>(1, 0x2FFFFAC, (core->spi.touchY >> 4) | 0x100);
    }
    core->ipc.writeIpcFifoSend(1, -1, value);
}
