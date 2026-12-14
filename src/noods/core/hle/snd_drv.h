/* snd_drv: NitroSDK's ARM7 sound driver (SND_main / command / seq / exChannel / channel / bank / alarm / capture)
 * as host code: the audible layer of the ARM7 SND HLE (hle_arm7.cpp) and the shadow gate's second driver
 * (snd_shadow.cpp). One loop iteration of the real driver's thread is
 *     updateExChannel(); commands of the lists received; seqMain(periodic); exChannelMain(periodic);
 *     updateSharedWork(); calcRandom();
 * a periodic one every 2,728 OS ticks (174,592 cycles of 33.51 MHz, 192 Hz), a wake one at SND_FlushCommand's
 * immediate word. The driver touches the machine only through SndPort (sound registers, the game's sequence, bank and
 * wave data, SNDSharedWork), in the real driver's order and access widths: the shadow gate compares the register
 * writes one for one. Its state is SndDrvState: fixed-width fields only (it is written into the 'A7S3' state trailer);
 * SndDrvPlayer and SndDrvTrack keep NitroSDK's layouts, because SND_COMMAND_PLAYER_PARAM / TRACK_PARAM store by
 * offset. No float, no 64-bit division (the sweep's rare wide quotient is a shift-and-subtract loop). */
#pragma once

#include <cstdint>

struct SndPort {
    virtual uint8_t rd8(uint32_t a) = 0;                    // the game's data (ARM7 view)
    virtual uint16_t rd16(uint32_t a) = 0;
    virtual uint32_t rd32(uint32_t a) = 0;
    virtual void wr16(uint32_t a, uint16_t v) = 0;          // SNDSharedWork
    virtual void wr32(uint32_t a, uint32_t v) = 0;
    virtual uint32_t ioRead(uint32_t a, int size) = 0;      // sound registers, the real driver's width
    virtual void ioWrite(uint32_t a, int size, uint32_t v) = 0;
    // SND_IsChannelActive (site 0: SND_ExChannelMain, 1: SND_UpdateSharedWork) and SND_IsCaptureActive
    virtual bool chanActive(int ch, int site) { (void)site; return (ioRead(0x04000403u + (uint32_t)ch * 16u, 1) & 0x80u) != 0; }
    // SND_UpdateSharedWork's 16 channel reads in one call (bit c: channel c plays)
    virtual uint32_t activeMask(int site) {
        uint32_t m = 0;
        for (int i = 0; i < 16; i++) if (chanActive(i, site)) m |= 1u << i;
        return m;
    }
    virtual bool capActive(int unit) { return (ioRead(0x04000508u + (uint32_t)unit, 1) & 0x80u) != 0; }
    virtual void alarmStart(int i, uint32_t tick, uint32_t period, uint8_t id) = 0; // OS ticks (64 cycles)
    virtual void alarmStop(int i) = 0;
    virtual void intervalRestart() = 0;                     // SND_SkipSeq: the next periodic iteration 0x10000 ticks on
    // (sound/r4) READ_DRIVER_INFO: n words of the SNDDriverInfo block to the game's memory at a (main RAM, aligned),
    // and SND_GetChannelControl (SOUNDxCNT as the real driver reads it there)
    virtual void infoWrite(uint32_t a, const uint32_t *w, uint32_t n) { for (uint32_t i = 0; i < n; i++) wr32(a + 4u * i, w[i]); }
    virtual uint32_t chanCtrl(int ch) { return ioRead(0x04000400u + (uint32_t)ch * 16u, 4); }
    virtual ~SndPort() {}
};

// (sound/r4) READ_DRIVER_INFO (command 33) in the game's driver (sndInfoScan, snd_hle.h: found in its code, every
// address and size there checked; see SndDrv::driverInfo). The real handler copies SNDi_Work (16 SNDExChannels of
// 0x54 bytes, 16 SNDPlayers of 0x24, 32 SNDTracks of 0x40, 8 SNDAlarms of 0x40: 0x1180 bytes) to the ARM9's
// SNDDriverInfo, then the 16 SOUNDxCNT words (+0x1180), SNDi_Work's address (+0x11C0) and SND_GetLockedChannel(0)
// (+0x11C4). SndDrv writes the same bytes from its own state, with the ARM7 pointers the real structures hold.
struct SndDrvInfo {
    uint32_t work;              // SNDi_Work's address (0: the command is refused: the real driver's)
    uint32_t seqCallback;       // the sequencer's SNDExChannel callback (an ARM7 code address)
};
enum { SNDI_CH = 0x54u, SNDI_PLY = 0x540u, SNDI_TRK = 0x780u, SNDI_ALARM = 0xF80u, SNDI_WORK = 0x1180u,
       SNDI_CTRL = 0x1180u, SNDI_ADDR = 0x11C0u, SNDI_LOCK = 0x11C4u, SNDI_SIZE = 0x11C8u };

struct SndDrvLfo { uint8_t target, speed, depth, range; uint16_t delay; }; // SNDLfoParam

struct SndDrvChannel {          // SNDExChannel's fields (own layout: nothing stores into it by offset)
    uint8_t type;               // 0 PCM, 1 PSG, 2 noise
    uint8_t envStatus;          // 0 attack, 1 decay, 2 sustain, 3 release
    uint8_t flags;              // SNDC_*
    uint8_t sync;               // SNDS_*
    uint8_t panRange, rootKey, midiKey, velocity;
    int8_t initPan, userPan;
    int16_t userDecay2;
    int16_t userDecay, userPitch;
    int32_t envAtten, sweepCounter, sweepLength;
    uint8_t envAttack, envSustain;
    uint16_t envDecay;
    uint16_t envRelease;
    uint8_t prio, pan;
    uint16_t volume, timer;
    SndDrvLfo lfo;
    uint16_t lfoDelayCounter, lfoCounter;
    int16_t sweepPitch;
    int32_t length;
    uint8_t waveFormat, waveLoop;
    uint16_t waveRate, waveTimer, waveLoopStart;
    uint32_t waveLoopLen;
    uint32_t data;              // the wave's samples, or the PSG duty
    uint8_t cbTrack;            // the track whose note this is (its callback), 0xFF: none
    uint8_t next;               // the next channel of that track's list, 0xFF: end
    uint8_t pad[2];
};
enum { SNDC_ACTIVE = 1, SNDC_START = 2, SNDC_AUTOSWEEP = 4 };
enum { SNDS_START = 1, SNDS_STOP = 2, SNDS_TIMER = 4, SNDS_VOLUME = 8, SNDS_PAN = 16 };

struct SndDrvPlayer {           // SNDPlayer, 0x24 bytes, NitroSDK's layout
    uint8_t flags;              // SNDP_*
    uint8_t id;
    uint8_t pad0[2];
    uint8_t prio, volume;
    int16_t extFader;
    uint8_t tracks[16];         // track of SndDrvState::trk per track number, 0xFF: none
    uint16_t tempo, tempoRatio, tempoCounter;
    uint8_t pad1[2];
    uint32_t bank;
};
enum { SNDP_ACTIVE = 1, SNDP_PREPARED = 2, SNDP_PAUSED = 4 };

struct SndDrvTrack {            // SNDTrack, 0x40 bytes, NitroSDK's layout
    uint8_t flags;              // SNDK_*
    uint8_t panRange;
    uint16_t program;
    uint8_t volume, expression;
    int8_t pitchBend;
    uint8_t bendRange;
    int8_t pan, extPan;
    int16_t extFader, extPitch;
    uint8_t envAttack, envDecay, envSustain, envRelease;
    uint8_t priority;
    int8_t transpose;
    uint8_t portaKey, portaTime;
    int16_t sweepPitch;
    SndDrvLfo mod;
    uint16_t channelMask;
    int32_t wait;
    uint32_t base, cur;
    uint32_t stack[3];
    uint8_t loopCount[3];
    uint8_t depth;
    uint8_t chHead;             // the first channel of its list, 0xFF: none (NitroSDK: a pointer)
    uint8_t pad[3];
};
enum { SNDK_ACTIVE = 1, SNDK_NOTEWAIT = 2, SNDK_MUTED = 4, SNDK_TIE = 8, SNDK_FINWAIT = 16, SNDK_PORTA = 32,
       SNDK_CMP = 64, SNDK_CHMASK = 128 };

struct SndDrvAlarm { uint32_t tick, period; uint8_t id, enable, pad[2]; };

struct SndDrvState {
    SndDrvChannel ch[16];
    SndDrvPlayer ply[16];
    SndDrvTrack trk[32];
    SndDrvAlarm alarm[8];
    uint32_t work;              // SNDi_SharedWork (0: none)
    uint32_t rng;               // SND_CalcRandom's state
    int32_t masterPan;          // -1: none
    int32_t surroundDecay;
    uint32_t lockMask, weakLockMask;
    int32_t dbsq0;              // SNDi_DecibelSquareTable[0] of the game's driver (-32768; -723 in the 2005 one)
    uint8_t orgPan[16], orgVol[16];
    uint8_t fail;               // SNDF_*: something this driver does not do was met (the host hands the sound back)
    uint8_t quiet;              // 1: commands only keep the state (lists the real driver answers before the HLE begins)
    uint8_t pad[2];
    uint32_t failInfo;          // the command id / sequence byte / address
};
enum { SNDF_NONE = 0, SNDF_CMD = 1, SNDF_SEQ = 2, SNDF_PARAM = 3, SNDF_LIST = 4, SNDF_TEST = 5, SNDF_UNSEEN = 6 };
// SNDF_UNSEEN's failInfo: the kind in the top byte, the command id / sequence byte / format / type below
enum { SNDU_CMD = 0x01000000u, SNDU_OP = 0x02000000u, SNDU_PREFIX = 0x03000000u, SNDU_WAVE = 0x04000000u,
       SNDU_INST = 0x05000000u, SNDU_LOOP = 0x06000000u, SNDU_SETUP = 0x07000000u };
// (integ/r3) SNDU_LOOP / SNDU_SETUP: SETUP_CHANNEL_PCM's loop mode / wave format (the channel set-up path's own: the
// notes' formats are SNDU_WAVE)

// Strict mode (perf/snd-hle2): what SndDrv may run. Everything SndDrv implements came from the driver's code, but
// only what the shadow gate has compared with the real driver, 0 mismatches, is "seen" (SndDrv::k_seen,
// snd_drv.cpp); with SndDrv::allow set, anything else is refused (SNDF_UNSEEN: the host hands the sound to the real
// driver before it plays). Widened by hand, one item at a time, when a shadow run covers it (snd_census unseen).
struct SndDrvAllow {
    uint64_t cmd;               // command ids (bit n: id n)
    uint32_t op[4];             // sequence bytes 0x80-0xFF (op[0] bit 0: 0x80); the notes 0x00-0x7F always run
    uint8_t prefix;             // argument prefixes: bit 0 a0 (random), 1 a1 (variable), 2 a2 (conditional)
    uint8_t wave;               // the notes' wave formats: bit 0 PCM8, 1 PCM16, 2 ADPCM
    uint8_t inst;               // instrument types: bit n type n (1 PCM, 2 PSG, 3 noise, 4 direct PCM, 5 dummy)
    uint8_t loop;               // (integ/r3) SETUP_CHANNEL_PCM's loop modes: bit n mode n (0 manual, 1 loop, 2 one-shot)
    uint8_t setup;              // (integ/r3) SETUP_CHANNEL_PCM's wave formats: bit n format n (0 PCM8, 1 PCM16, 2 ADPCM, 3)
    uint8_t pad[3];
};

static_assert(sizeof(SndDrvPlayer) == 0x24 && sizeof(SndDrvTrack) == 0x40, "NitroSDK's SNDPlayer / SNDTrack layouts");
static_assert(sizeof(SndDrvChannel) == 76 && sizeof(SndDrvAlarm) == 12, "SndDrvState is in the A7S3 trailer");
static_assert(sizeof(SndDrvState) == 16 * 76 + 16 * 0x24 + 32 * 0x40 + 8 * 12 + 68, "SndDrvState is in the A7S3 trailer");

// The census the shadow gate prints (never part of a state; null in the calculator's build)
struct SndDrvStats {
    uint32_t cmd[40];           // commands by id (34-39: unknown ids)
    uint32_t op[256];           // sequence bytes run (notes under their key's 0x00-0x7F: summed when printed)
    uint32_t inst[8];           // notes by instrument type (1 PCM, 2 PSG, 3 noise, 4 direct PCM, 5 dummy, 0 other)
    uint32_t noteOn, noteTie, noInst, allocFail, steal;
    uint32_t waveFmt[4], waveLoop;
    uint32_t lfo[3];            // notes started with modulation depth != 0 by target (pitch, volume, pan)
    uint32_t porta, sweep, envTrack, randArg, varArg, skipCond;
    uint32_t iterPeriodic, iterWake, lists, seqTicks;
    uint32_t prefix[3];         // sequence bytes behind a0, a1, a2
    // (integ/r3) the channel set-up commands' arguments: SETUP_CHANNEL_PCM's format and loop mode (a3 bits 24-25,
    // 26-27), SETUP_CHANNEL_PSG's duty (a3, 0-7; 8: anything else)
    uint32_t setupFmt[4], setupLoop[4], setupDuty[9];
};

class SndDrv {
public:
    SndDrvState st;
    SndPort *port = nullptr;
    SndDrvStats *stats = nullptr;
    const SndDrvAllow *allow = nullptr;   // strict mode (null: everything SndDrv implements); never part of a state
    const SndDrvInfo *info = nullptr;     // (sound/r4) READ_DRIVER_INFO's addresses (null: refused); never in a state
    // (perf/snd-hle2 4) which channels / players an iteration looks at: a superset of the channels that are active or
    // have a register update pending and of the active players (a bit goes when its slot is seen idle, comes back
    // when a note or a sequence starts there), so an iteration does not touch the idle slots' cache lines. Not part
    // of a state: lookAll() after st is replaced from outside.
    uint16_t chLook = 0xFFFF, plyLook = 0xFFFF;
    void lookAll() { chLook = plyLook = 0xFFFF; }
    // (integ/r2 review 5) host time bounded: sequence bytes and player ticks run in one iteration (from
    // updateExChannel; SndHle resets it before lists it runs on their own); past k_step_budget the iteration fails
    // (SNDF_SEQ: the real driver's turn), as does a SKIP_SEQ of more ticks. stepsMax: the most an iteration took.
    // Not part of a state.
    static const uint32_t k_step_budget = 8192;
    uint32_t steps = 0, stepsMax = 0;
    static const SndDrvAllow k_seen;      // what the shadow gate has compared (snd_drv.cpp)
    static const SndDrvAllow k_all;       // everything implemented
    static bool allowed(const SndDrvAllow *a, uint32_t kind, uint32_t v);   // SNDU_* kind, value
    uint32_t listRefused(uint32_t list);  // a list's first command strict mode refuses (SNDU_CMD | id), 0: none
    uint32_t setupRefused(uint32_t a3) const;   // (integ/r3) SETUP_CHANNEL_PCM's format / loop mode strict mode refuses

    void reset(int32_t dbsq0);
    // one loop iteration's parts, in the real driver's order
    void updateExChannel();
    bool commandList(uint32_t list);      // one list's commands and finishCommandTag; false: a broken chain
    void seqMain(bool periodic);
    void exChannelMain(bool periodic);
    void updateSharedWork();
    uint32_t calcRandom();
    void iterate(bool periodic, const uint32_t *lists, uint32_t n) {
        updateExChannel();
        for (uint32_t i = 0; i < n; i++) commandList(lists[i]);
        seqMain(periodic);
        exChannelMain(periodic);
        updateSharedWork();
        calcRandom();
    }
    void command(uint32_t id, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3);
    void stopSeqChannels();               // a handoff: every channel a sequence note plays stops now
    // (sound/r4) SNDi_Work's image as the real driver holds it (0x1180 bytes at out, 4-aligned), from SndDrvState and
    // `info` (not null); the alarms' OSAlarm parts (+0x14-0x3F of each, the ARM7 OS's) are read from the real
    // SNDi_Work (port->rd32). Channel / player / track / alarm k start at the SNDI_* offsets.
    void workImage(uint32_t *out);
    void chImage(int i, uint32_t *out) const;   // 21 words
    void trkImage(int i, uint32_t *out) const;  // 16 words
    void alarmImage(int i, uint32_t *out);      // 16 words
    void driverInfo(uint32_t dst);        // READ_DRIVER_INFO

    // the driver's tables and arithmetic (public: the unit suite checks them against NitroSDK's values)
    static const int16_t dbSquare[128];   // SNDi_DecibelSquareTable ([0]: SndDrvState::dbsq0)
    static const int8_t sinTable[33];
    static const uint8_t attackTable[19];
    static const uint8_t allocOrder[16];
    static uint16_t calcChannelVolume(int32_t db);
    static uint16_t calcTimer(int32_t timer, int32_t pitch);
    static uint16_t calcDecayCoeff(int32_t v);
    static uint8_t calcAttack(int32_t attack);
    static int32_t sinIdx(int32_t x);
    static int32_t sweepValue(int32_t pitch, int32_t length, int32_t counter);
    static int32_t surround(int32_t vol, int32_t pan, int32_t decay);

private:
    inline int32_t dbsq(uint32_t i) const { return i ? dbSquare[i & 127] : st.dbsq0; }
    void fail(uint8_t why, uint32_t info) { if (!st.fail) { st.fail = why; st.failInfo = info; } }
    void iow(uint32_t a, int size, uint32_t v) { if (!st.quiet) port->ioWrite(a, size, v); }
    // SND_channel.c
    void setupPcm(int c, uint32_t data, uint32_t format, uint32_t loop, uint32_t loopStart, uint32_t loopLen,
                  int32_t volume, uint32_t shift, uint32_t timer, int32_t pan);
    void setupPsg(int c, uint32_t duty, int32_t volume, uint32_t shift, uint32_t timer, int32_t pan);
    void setupNoise(int c, int32_t volume, uint32_t shift, uint32_t timer, int32_t pan);
    void stopChannel(int c, uint32_t hold);
    void setChannelVolume(int c, int32_t volume, uint32_t shift);
    void setChannelTimer(int c, uint32_t timer);
    void setChannelPan(int c, int32_t pan);
    // SND_exChannel.c
    void chanCallback(int c, int status);
    int allocExChannel(uint32_t mask, int prio, bool strong, uint8_t track);
    void startExChannel(SndDrvChannel &ch, int32_t length);
    bool updateExStartStop(int i);
    void exChannelEnd(int i, bool stop);
    void exChannelEnvelope(SndDrvChannel &ch);
    int32_t exChannelSweep(SndDrvChannel &ch, bool periodic);
    int32_t exChannelLfo(const SndDrvChannel &ch);
    void dropChannel(int c);
    // SND_bank.c
    bool readInst(uint32_t bank, int32_t program, int32_t key, uint8_t &type, uint32_t &param);
    uint32_t waveOf(uint32_t bank, uint8_t type, uint32_t param);
    bool noteOn(int c, int32_t key, int32_t velocity, int32_t length, uint32_t bank, uint8_t type, uint32_t param);
    // SND_seq.c
    SndDrvTrack *playerTrack(SndDrvPlayer &p, int n);
    int allocTrack();
    void trackInit(SndDrvTrack &t);
    void playerInit(SndDrvPlayer &p, uint32_t bank);
    void trackUpdateChannel(SndDrvTrack &t, SndDrvPlayer &p, bool release);
    void trackReleaseChannels(SndDrvPlayer &p, SndDrvTrack &t, int32_t release);
    void trackFreeChannels(SndDrvTrack &t);
    void playerStopTrack(SndDrvPlayer &p, int n);
    void playerStop(SndDrvPlayer &p);
    void trackPlayNote(SndDrvTrack &t, SndDrvPlayer &p, int32_t key, int32_t velocity, int32_t length);
    int trackStep(SndDrvTrack &t, SndDrvPlayer &p, bool play);
    bool playerStep(SndDrvPlayer &p, bool play);
    void playerSeqMain(SndDrvPlayer &p);
    int32_t parseValue(SndDrvTrack &t, SndDrvPlayer &p, int type);
    uint32_t varAddr(const SndDrvPlayer &p, uint32_t v) const;
    void prepareSeq(uint32_t player, uint32_t seq, uint32_t offset, uint32_t bank);
    void stopSeq(uint32_t player);
};
