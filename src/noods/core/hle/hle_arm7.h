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

#include <cstddef>
#include <cstdint>
#include <cstdio>

class Core;

// The audible SND HLE's switch (hidden config key "sndhle" 0..3, headless sndhle=N): 0 off (the core's default, so the
// headless runner's and the suites': the real ARM7 plays whenever sound is on), 1 on, strict: the driver builds the
// shadow gate has verified (snd_hle.cpp k_snd_known), and of what SndDrv implements only what the gate compared
// (SndDrv::k_seen; anything else hands the sound to the real driver before it runs); 2 as 1 with every implemented
// path; 3 as 2 for any driver sndScanDriver recognises (integ/r3: the calculator's default, src/app/config.h
// CONFIG_SNDHLE_DEFAULT; recognition is structural and fails closed: sndDriverShapeOk).
// Everything of the audible layer lives in snd_hle.cpp / snd_drv.cpp, linked after the rest (Makefile SND_COLD_SRCS,
// src/core/sram/cold_tail_*.ld): with the key off this file's objects and the Core's layout are the base's.
extern "C" int nds_snd_hle;

// DraStic-style silent ARM7 fast-path switch (default 1 = on when SPU silent in slice mode;
// headless arm7fast=0|1 for A/B, or explicit bitmask >= 2 for tuning).
extern "C" int nds_arm7_fast;

enum Arm7FastFlags {
    ARM7F_SHIFT_MASK = 0x07, // ARM7 timer clock scale shift (0..7 -> 1x..128x)
    ARM7F_VCOUNT     = 0x08, // Suppress ARM7 VCount (auto-touch) IRQs while stylus idle
    ARM7F_VBLANK     = 0x10, // Suppress ARM7 VBlank IRQs while halted
    ARM7F_IPC_TOUCH  = 0x20, // Fast-reply NitroSDK manual touch poll (0xC0000006) while stylus idle
    ARM7F_IPC_PM     = 0x40, // Fast-reply NitroSDK SPI-dev0 PMIC polls (0xC0194008 / 0x8018C008+0x40400248)
    ARM7F_IPC_SND    = 0x80, // HLE NitroSDK PXI Tag 7 (SND) when muted so ARM7 skips 192 Hz synthesis
    ARM7F_DEFAULT    = 6 | ARM7F_VCOUNT | ARM7F_VBLANK | ARM7F_IPC_TOUCH | ARM7F_IPC_PM | ARM7F_IPC_SND
};

// One sequence track of the silent SND HLE's sequencer (NitroSDK has 32 for all players)
struct Arm7SndTrack {
    uint32_t pos;              // next command
    uint32_t stack[3];         // call returns / loop starts (one stack, NitroSDK's depth 3)
    int32_t  wait;             // ticks until the next command
    uint32_t soundEnd;         // the player's tick at which this track's notes have all finished sounding
    uint16_t program;          // 0x81
    uint8_t  loopCnt[3];       // loop counts of the stack entries (0 = for ever)
    uint8_t  depth;            // stack entries in use
    uint8_t  player;           // owning player
    uint8_t  no;               // track number in the player (0-15)
    uint8_t  flags;            // SNDT_*
    uint8_t  pad[3];
};
// ACTIVE: in use; NOTEWAIT, CMP: NitroSDK's track flags; DONE: past its FIN, alive until its notes have sounded
enum { SNDT_ACTIVE = 1, SNDT_NOTEWAIT = 2, SNDT_CMP = 4, SNDT_DONE = 8 };

// The silent SND HLE's state (fixed-width fields only: it is written as the optional 'A7S2' state trailer, read back
// field for field on any host). The real ARM7 always gets SND_Init's SHARED_WORK (the HLE starts at a later list);
// while the HLE answers, the real driver holds SHARED_WORK(NULL) (detached) and gets the work back at a handoff.
struct Arm7SndState {
    uint32_t magic;            // 'A7S2' (0x32533741) in the state trailer
    uint32_t size;             // sizeof(Arm7SndState) in the trailer
    uint32_t work;             // SNDSharedWork* in Main RAM
    uint32_t tag0;             // finishCommandTag when SHARED_WORK was forwarded
    uint32_t playerStatus;     // 16-bit active player mask
    uint32_t rng;              // the sequencer's random numbers (0xA0 prefix, 0xB6)
    uint32_t seqBase[16];      // SSEQ/SSAR data base per player (jumps, calls, open track are relative to it)
    uint32_t seqAddr[16];      // prepared/started sequence start per player (base + offset)
    uint32_t seqBank[16];      // bank per player (INVALIDATE_BANK)
    uint32_t alarmTick[8];     // initial delay in OS_Tick
    uint32_t alarmPeriod[8];   // period in OS_Tick
    int32_t  alarmAcc[8];      // remaining ticks until next fire
    Arm7SndTrack track[32];
    uint16_t channelStatus;    // 16-bit active channel mask
    uint16_t captureStatus;    // 2-bit active capture mask
    uint16_t playerPaused;     // 16-bit paused player mask
    uint16_t fwdLists;         // lists forwarded to the real ARM7 since SHARED_WORK (before the HLE starts)
    uint16_t playerTempo[16];  // tempo (BPM) per player
    uint16_t tickFrac[16];     // tick accumulator: BPM * 4 a frame, a tick every 300 (NitroSDK: BPM / 74.8 a frame)
    uint16_t chInitFrames[16]; // configured duration per channel (0xFFFF = looping)
    uint16_t chFrames[16];     // remaining frames per channel (0xFFFF = looping)
    uint8_t  alarmId[8];       // callback id (bits 14..21 of PXI word)
    uint8_t  alarmActive;      // 8-bit running alarm mask
    uint8_t  active;           // 1 = NitroSDK SND HLE active (lists answered here)
    uint8_t  noEngage;         // 1 = the real driver got a start command before the HLE began: never begin
    uint8_t  wakeFrames;       // watchdog: frames in a row with a wake word and no list
    uint8_t  wakeSeen;         // a wake word this frame
    uint8_t  listSeen;         // a list this frame
    uint8_t  detached;         // the real ARM7 was sent SHARED_WORK(NULL): its driver writes nothing to the work
    uint8_t  restoring;        // handing off: the real driver gets the HLE's players (still answered here) first
    uint16_t restoreSync;      // players whose state the real (detached) driver still has to be given
    uint8_t  restoreWait;      // frames with an empty FIFO before the next restore command
    uint8_t  restoreFrames;    // frames the restore has taken (at 120 the rest is not given: SHARED_WORK at once)
    uint32_t paramVal[16][4];  // PLAYER_PARAM (volume, fader...) per player, given again at a handoff's START_SEQ
    uint8_t  paramOff[16][4];  // its offset (0xFF: slot free)
    uint8_t  paramSize[16][4]; // its size
    uint16_t allocTracks[16];  // ALLOCATABLE_CHANNEL per player: track mask (0: none given)
    uint16_t allocChannels[16];// its channel mask
    uint8_t  restorePart;      // the restore's step within a player: 0 start/stop, 1 channels, 2-5 parameters
    uint8_t  pad2[3];
    uint32_t playerTick[16];   // ticks since the player started (soundEnd's clock)
};

// Counters for tests and the headless runner's "arm7fast:" line (not part of any state)
struct Arm7FastStats {
    uint32_t engaged, handoffs, lists, forwarded, watchdog, unknownIds;
    uint32_t overwritten; // frames that found the shared work's player/channel status changed behind the HLE
};
extern "C" Arm7FastStats nds_arm7_fast_stats;
static_assert(sizeof(Arm7SndTrack) == 36 && sizeof(Arm7SndState) == 2136, "Arm7SndState is the A7S2 trailer: fixed layout");

// The audible layer's state beside SndDrvState: with it the 'A7S3' state trailer (state version 14), written before
// the 'A7S2' one whenever the audible driver answers. Times are cycles of the scheduler (33.51 MHz). Kept in SndHle
// (snd_hle.h), which exists only while the key is on or a version-14 state (or 12) is loaded: not a member of the Core.
struct Arm7SndAud {
    uint32_t magic;            // 'A7S3' (0x33533741) in the trailer
    uint32_t size;             // sizeof(Arm7SndAud) + sizeof(SndDrvState) in the trailer
    uint32_t evLeft;           // the delay the pending ARM7_SND_HLE event was scheduled with
    int32_t  tickLeft;         // from that event's scheduling to the next periodic iteration
    int32_t  alarmLeft[8];     // ... to each running alarm's next callback
    uint32_t alarmPeriod[8];   // its period (0: once)
    uint32_t listQ[8];         // lists received and not yet run (SND_CommandProc's queue)
    uint32_t hash;             // the driver's fingerprint (sndScanDriver)
    uint8_t  alarmIdv[8];      // the id each alarm was started with
    uint8_t  alarmOn;          // alarms running here
    uint8_t  listN;
    uint8_t  audible;          // 1: SndDrv answers the lists and plays (Arm7SndState::active is 1 too)
    uint8_t  mirror;           // 1: SndDrv follows the lists the real driver answers (before the HLE begins)
    uint8_t  gaveUp;           // 1: not recognised, something not done was met, or the real driver plays: not again
    uint8_t  restoreG;         // the handoff's first parts (sndRestoreStep): 0 SURROUND_DECAY, 1 MASTER_PAN, 2 done
    uint8_t  pad[2];
    uint32_t lockAddr;         // the real driver's sLockChannel and sWeakLockChannel (sndScanDriver): a handoff
    uint32_t weakAddr;         // writes SndDrv's masks there
};
static_assert(sizeof(Arm7SndAud) == 140, "Arm7SndAud is in the A7S3 trailer: fixed layout");

// What sndScanDriver finds of NitroSDK's sound driver in the ARM7's memory
struct SndScan {
    uint32_t alarmAddr;        // the driver thread's interval alarm (OSAlarm: fire +0x0C, period +0x1C), or 0
    uint32_t seqMain;          // SND_SeqMain's entry (the shadow gate's hook)
    uint32_t seedAddr;         // SND_CalcRandom's state
    uint32_t hash;             // the driver code's fingerprint (addresses and call targets left out)
    int32_t  dbsq0;            // SNDi_DecibelSquareTable[0]
    uint32_t lockAddr;         // SND_LockChannel's two variables: sLockChannel
    uint32_t weakAddr;         // and sWeakLockChannel
    uint32_t infoWork;         // (sound/r4) READ_DRIVER_INFO as SndDrv writes it (sndInfoScan): SNDi_Work, or 0
    uint32_t infoCallback;     // and the sequencer's SNDExChannel callback
    uint32_t sharedFn;         // (sound/resume) SND_UpdateSharedWork's entry (sndResumeScan)
    uint32_t cmdProc;          // and SND_CommandProc's
};
bool sndScanDriver(Core *core, SndScan *out);
// integ/r3 (mode 3 for every recognised driver): what sndScanDriver requires of the matched driver beyond its tables
// and its loop, in THIS binary, for every driver (known builds pass it: NSMB, MKDS, Platinum): the interval alarm and
// SND_CalcRandom's seed found in RAM; SND_CommandProc (the loop's 4th call before SND_CalcRandom: cmdProc, its first
// n4 words) dispatches with "cmp rX,#0x21; addls pc,pc,rX,lsl #2" and 35 branches (a default and ids 0-33, the
// command numbering SndDrv implements), or (sound/r4, Golden Sun: Dark Dawn's 2010 driver) with "cmp rX,#0x21; bhi
// default; add rY,pc,rX,lsl #1; ldrh rY,[rY,#4]; add pc,pc,rY" and 34 halfword offsets; SND_UpdateSharedWork (the 1st: sharedWork, n1 words) stores the channel
// and capture status with "strh rX,[rY,#8]" and "strh rX,[rY,#0xA]" (SNDSharedWork's layout, hle_arm7.cpp)
bool sndDriverShapeOk(const uint32_t *cmdProc, uint32_t n4, const uint32_t *sharedWork, uint32_t n1, uint32_t alarmAddr,
                      uint32_t seedAddr);
// SND_LockChannel's end at address c ("if (flags & 1) sWeakLockChannel |= mask; else sLockChannel |= mask"), in
// either of the two forms the games' drivers were compiled to (snd_hle.cpp): the two variables' addresses, or false.
// rd reads a word of the ARM7's memory; lo bounds the backward look for a base register's load.
typedef uint32_t (*SndRd32)(void *ctx, uint32_t a);
bool sndLockVars(SndRd32 rd, void *ctx, uint32_t c, uint32_t lo, uint32_t *weak, uint32_t *lock);
// (sound/r4) READ_DRIVER_INFO in the matched driver (snd_hle.cpp): SND_CommandProc's (at cmdProc) case 33 copies
// SNDi_Work, 0x1180 bytes, with MI_CpuCopy32, stores its address at +0x11C0, SND_GetChannelControl(0..15) at +0x1180
// and SND_GetLockedChannel(0) at +0x11C4, the SDK's code for each with the lock variables sndScanDriver found; SNDi_Work
// holds the 8 SNDAlarms at +0xF80 (SND_AlarmInit, SND_SetupAlarm); the sequencer's channel callback (the function
// SND_SeqMain's notes give SND_AllocExChannel) frees a finished channel (prio +0x22) and unlinks it from its track's
// list (+0x3C, SNDExChannel.nextLink +0x50). Every word found where the SDK's code has it, or false (the real driver
// answers the command). lo / hi bound the code searched; rd reads a word of the ARM7's memory.
bool sndInfoScan(SndRd32 rd, void *ctx, uint32_t cmdProc, uint32_t seqMain, uint32_t lo, uint32_t hi, uint32_t weakAddr,
                 uint32_t lockAddr, uint32_t *work, uint32_t *callback);
// (sound/resume) What taking the driver over after a state without 'A7S3' reads (SndHle::resumeCheck): the variable
// SNDi_SharedWork (SND_UpdateSharedWork's first literal, loaded and tested for NULL), the usedCount of SND_CommandProc's
// message queue (the queue its loop test receives from; OSMessageQueue ends msgArray, msgCount, firstIndex, usedCount,
// the array right after it), sMasterPan and sSurroundDecay (the variables the functions of the MASTER_PAN and
// SURROUND_DECAY cases store r0 to first, "ldr r1, =var" ... "str r0, [r1]"). Each where the SDK's code has it, or false.
struct SndResumeScan { uint32_t sharedVar, queueUsed, panVar, surroundVar; };
bool sndResumeScan(SndRd32 rd, void *ctx, uint32_t sharedFn, uint32_t cmdProc, SndResumeScan *out);

// Counters of the audible layer (tests, the headless runner's "sndhle" line; not part of any state)
struct SndHleStats { uint32_t engaged, periodic, wake, lists, failWhy, failInfo, handoffs, unknownDriver, hash;
                     uint32_t phased;      // engages whose first iteration followed the real driver's grid
                     uint32_t spuSync;     // integ/r2 sndHleSpuSync: SPU sample events due at an access run before it
                     uint32_t zone, zoneTold;  // zone14: the last wish told the JIT (1: lend the ARM7's zone), how often
                     uint32_t loadWrong;       // integ/r3: state loads whose audible driver this binary or mode does not take
                     // (sound/resume) state loads without 'A7S3' that wait for the game's driver to be idle, the engages
                     // after one (the last at frame resumeAt), and the loads whose driver cannot be taken over
                     uint32_t resumeWait, resumed, resumeAt, resumeNo; };
extern "C" SndHleStats nds_snd_hle_stats;

// fix/touch: Arm7FastState::vcount, what fastArm7IrqTask needs to hold the touch-sampling chain only where the game's own
// ARM7 code has it at a frame edge (hle_arm7.cpp "The VCount hold"). Runtime only (no state carries it; fastDisable
// clears it at a load, a reset and GBA mode).
enum {
    VC_WCUR  = 1, // since the last frame edge: the ARM7 changed DISPSTAT's VCount compare or its IRQ enable
                  // (Gpu::writeDispStat), or the ARM9 sent the real ARM7 a touch word (fastTryIpc)
    VC_WPREV = 2, // the same in the frame before the last edge (fastFrame shifts VC_WCUR here)
    VC_HOLD  = 4  // the last VCount IRQ the hook saw at a halted ARM7 was held (cleared without running it)
};

struct Arm7FastState {
    void (*savedIrqFn)(void *obj, int arg) = nullptr;
    void *savedIrqObj = nullptr;
    int savedIrqArg = 0;
    uint8_t active = 0;
    uint8_t irqHooked = 0;
    uint8_t touchGrace = 0;
    uint8_t unthrottleFrames = 0;
    uint8_t pmPending = 0;
    uint8_t mode = 0;
    uint8_t injecting = 0; // sndInject's words go to the real ARM7's FIFO untouched
    uint8_t vcount = 0;    // fix/touch: VC_* bits. In the byte of padding before snd: no member of the Core moves
    Arm7SndState snd = {};
};
static_assert(offsetof(Arm7FastState, snd) == 2 * sizeof(void *) + sizeof(int) + 8,
              "Arm7FastState::vcount sits in padding: snd and every member of the Core after it keep their offsets");

class HleArm7 {
public:
    HleArm7(Core *core): core(core) {}
    void init();

    void saveState(FILE *file);
    void loadState(FILE *file);

    void ipcSync(uint8_t value);
    void ipcFifo(uint32_t value);
    void runFrame();

    // Silent ARM7 fast-path hooks (active only when SPU is silent + slice mode + NitroSDK ready)
    void fastFrame();
    void fastKeys();   // fix/touch: the frame's input was just applied (noods_core.cpp apply_input_to)
    void fastSync();
    void fastBeforeSave();
    void fastDisable();
    bool fastTryIpc(uint32_t value, bool fifoEmpty);
    bool isFastActive() const;
    void fastSaveTrailer(FILE *file) const;
    void fastLoadTrailer(FILE *file);

    static void fastArm7IrqTask(void *obj, int arg);
    uint32_t stateVersion() const;                // 14 while the audible driver answers (its trailer follows), else 13

private:
    friend class SndHle;                          // the audible layer (snd_hle.cpp) hands back through this class
    Core *core;
    bool inited = false;
    bool autoTouch = false;
    // (integ/r3, review note 9) a MIC message was seen (PXI tag 9): the ARM7's timers stay at full speed from then on
    // (auto-sampling runs on them; 8 frames, unthrottleFrames, would leave a recording 64 times slower after). Not
    // part of a state (a load sets it again at the game's next MIC message); in the padding after autoTouch.
    bool micOn = false;

    void pollTouch(uint32_t value);
    void applyFastState(bool want, uint8_t mode);
    bool fastTrySnd(uint32_t value);
    void fastLoadSnd(FILE *file);         // fastLoadTrailer's parts before sndHleLoadEnd
    void fastSndFrame();
    void sndHandoff();
    void sndRestoreStep();
    void sndFinishHandoff();
    bool sndInject(uint32_t at, uint32_t id, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3);
    void sndStartPlayer(uint32_t p);
    void sndStopPlayer(uint32_t p);
    void sndOpenTrack(uint32_t p, uint32_t no, uint32_t pos);
    void sndStepTrack(Arm7SndTrack &t);
    uint32_t sndNoteTicks(uint32_t p, uint32_t program, uint32_t key, int32_t len) const;

public:
    // The silent sequencer: one 60 Hz frame of every playing player (tracks, variables, tickCounter, player ends)
    void sndSeqFrame();
};
