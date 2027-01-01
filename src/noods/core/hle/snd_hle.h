/* snd_hle: the audible ARM7 SND HLE's layer between HleArm7 (hle_arm7.cpp, the silent HLE's gate, engage point,
 * handoff) and SndDrv (snd_drv.cpp, NitroSDK's driver as host code). One SndHle exists per Core only while the key
 * (nds_snd_hle) is on or a version-14 state (or 12) was loaded; it is allocated apart from the Core, so with the key off the
 * Core, HleArm7 and their code keep the base's layout (DEVNOTES "perf/snd-hle2"). This object and snd_drv.o are linked
 * after everything else (Makefile SND_COLD_SRCS, src/core/sram/cold_tail_*.ld). */
#pragma once

#include <cstdio>
#include "snd_drv.h"
#include "../core.h"

// The audible driver's scheduler task: the slot of GBA_SPU_SAMPLE, which no NDS-mode game schedules (the HLE runs only
// with !gbaMode, and Core::enterGbaMode calls fastDisable first, which gives the slot back). A task of its own would
// grow Core::tasks by 12 bytes and move globalCycles and everything after it.
static const SchedTask ARM7_SND_HLE = GBA_SPU_SAMPLE;

class SndHle final : public SndPort {
public:
    explicit SndHle(Core *c);
    Core *core;
    SndDrv drv;                // the audible driver (its state is SndDrvState)
    Arm7SndAud aud = {};
    uint32_t seedAddr = 0;     // the real driver's random seed, from begin to the engage (not across a state)
    uint32_t alarmAddr = 0;    // its interval alarm (SndScan::alarmAddr), the same span
    SndDrvInfo info = {};      // (sound/r4) READ_DRIVER_INFO's addresses (SndScan; drv.info), found again at a load
    // (integ/r3, review note 11) a state's audible driver whose fingerprint and lock addresses this binary does not
    // have (sndScanDriver run again at the load), or that this mode does not take: handed off at the next fastSync
    // (sndHleWrong), with the lock masks not written. Never part of a state.
    bool loadWrong = false;
    bool inEvent = false;      // inside event() (never across a state: the event has returned)
    bool taskOn = false;       // the ARM7_SND_HLE slot holds eventTask (savedFn / savedObj / savedArg: what it held)
    void (*savedFn)(void *, int) = nullptr;
    void *savedObj = nullptr;
    int savedArg = 0;
    // (sound/resume) A state without 'A7S3' loaded with the key on (resumeBegin): the real driver plays until it is idle
    // and every list sent before has run (resumeCheck); SndDrv then takes what that left (resumeTake) and follows the
    // lists, and HleArm7's engage block engages it at the next list (the real driver's finishCommandTag caught up).
    // 0 none, 1 waiting for the idle point, 2 taken (the engage is next). Never part of a state: a state saved while
    // waiting has no 'A7S3' and waits again.
    uint8_t resume = 0;
    SndResumeScan rs = {};     // the driver's addresses resumeCheck reads (sndResumeScan at begin; sharedVar 0: none)
    uint32_t resumeWork = 0;   // the driver's SNDi_SharedWork (Arm7SndState::work stays 0 until resumeTake)

    // SndPort: the audible driver's machine
    uint8_t rd8(uint32_t a) override;
    uint16_t rd16(uint32_t a) override;
    uint32_t rd32(uint32_t a) override;
    void wr16(uint32_t a, uint16_t v) override;
    void wr32(uint32_t a, uint32_t v) override;
    uint32_t ioRead(uint32_t a, int size) override;
    void ioWrite(uint32_t a, int size, uint32_t v) override;
    bool chanActive(int ch, int site) override;
    uint32_t activeMask(int site) override;
    bool capActive(int unit) override;
    void alarmStart(int i, uint32_t tick, uint32_t period, uint8_t id) override;
    void alarmStop(int i) override;
    void intervalRestart() override;
    void infoWrite(uint32_t a, const uint32_t *w, uint32_t n) override;   // (sound/r4) READ_DRIVER_INFO's block

    // HleArm7's hooks (hle_arm7.cpp)
    void begin(uint32_t work, bool load = false); // SND_Init's list goes to the real driver: is this a driver SndDrv
                                          // knows? (load: resumeBegin's, where no driver yet waits for SND_Init)
    void mirror(uint32_t list);           // a list the real driver answers (before the engage)
    void engage();                        // the silent HLE engages: the audible driver begins (or not)
    int answer(uint32_t list);            // a list for the audible driver: 1 taken, 0 the real driver's, -1 neither
    void iterate(bool periodic);          // one driver iteration (periodic, or the wake word's)
    void onHandoff(bool restoring);       // HleArm7::sndHandoff
    bool restoreStep();                   // HleArm7::sndRestoreStep's first parts: false while one was sent
    void disable();                       // HleArm7::fastDisable
    void saveTrailer(FILE *file);
    void loadBegin();
    void loadTrailer(FILE *file, const Arm7SndState &s);
    void setInfo(const SndScan &sc);      // (sound/r4) info and drv.info from the driver's scan (begin, loadTrailer)
    void resumeBegin();                   // (sound/resume) sndHleLoadEnd: no audible trailer taken
    void resumeCheck(uint32_t list);      // a list the real driver answers while resume is on (sndHleMirror)

    static void eventTask(void *obj, int arg);

private:
    void strict();                        // SndDrv::allow as the key says (1: k_seen)
    void followWork();                    // Arm7SndState::work follows SndDrv's SHARED_WORK (integ/r2 review 2)
    void refuse();                        // SndDrv met what it does not do or may not (strict): the real driver's turn
    void book(uint32_t list);
    void queue(uint32_t list);
    void event();
    void now();
    int32_t realPhase();
    int32_t tickIn(uint32_t fire);        // (realPhase's clock) cycles to the OS tick at fire, or -1
public:
    int stuckChannels();                  // (the headless report) channels playing that neither SndDrv nor the game holds
private:
    void advance(uint32_t elapsed);
    void schedule();
    void toSilent();
    void taskSet(bool on);
    bool resumeIdle();                    // resumeCheck's test at a frame's end: the real driver idle, every list run
    void resumeTake();                    // ... and what SndDrv takes from it then
    void engaged();                       // engage's note (and a resume's frame)
};

// This Core's audible layer (Core::sndHle: null until the key or a version-14 state (or 12) needs one). One SndHle exists, in
// static memory (snd_hle.cpp): a Core whose pointer names it while another Core owns it sees none.
static inline SndHle *sndHleOf(Core *c) { SndHle *h = c->sndHle; return (h && h->core == c) ? h : nullptr; }
SndHle *sndHleGet(Core *c);               // ... made for this Core if it has none

// HleArm7's hooks (hle_arm7.cpp), each one call there; with the key off they return at once
bool sndHleAllow(Core *c);                // sound on: may the fast path run (the key on, the driver not given up)
bool sndHleWrong(Core *c, bool silent);   // the HLE engaged must hand the sound back (audible with the key off, or
                                          // the silent HLE with sound on)
void sndHleDisable(Core *c);              // HleArm7::fastDisable
void sndHleHandoff(Core *c);              // HleArm7::sndHandoff (Arm7SndState::restoring as it is before it)
bool sndHleRestoreStep(Core *c);          // HleArm7::sndRestoreStep's first parts: false while one was sent
void sndHleSaveTrailer(Core *c, FILE *file);
void sndHleLoadBegin(Core *c);
void sndHleLoadTrailer(Core *c, FILE *file);
void sndHleLoadEnd(Core *c);              // the end of every trailer load: a stale ARM7_SND_HLE event goes
bool sndHleWake(Core *c);                 // the wake word: true when the audible driver ran an iteration for it
bool sndHleBegin(Core *c, uint32_t list); // SND_Init's list goes to the real driver (true: a driver it follows)
void sndHleEngage(Core *c);               // the silent HLE engages
void sndHleMirror(Core *c, uint32_t list);// a list the real driver answers
int sndHleAnswer(Core *c, uint32_t list); // a list for the HLE: 1 the audible driver has it, -1 the real driver's, 0 the
                                          // silent HLE's
bool sndHleAudible(Core *c);              // the audible driver plays (not the silent sequencer)
// (sound/r4) READ_DRIVER_INFO (33) goes to the audible driver: it follows the lists or plays, sound is on, the driver's
// code gave the block's addresses (sndInfoScan) and the mode allows the command (strict: SndDrv::k_seen)
bool sndHleInfo(Core *c);
// integ/r2: every SPU sample whose time is <= Core::globalCycles mixed (deferred by spu-late or its event still queued),
// as both one event a sample and spudefer=N must leave the SPU before the audible driver reads or writes it; returns
// the sample events it ran ahead of the scheduler (0 in silent mode, with spuev, or while the ARM7 runs)
uint32_t sndHleSpuSync(Core *c);
// (sound/resume) Which driver plays and why, for the frontend's log (proflog.c's "D sound" line when the count
// changes): the count of changes (engage, give-up, a load's wait) since the program started; out (may be null): the
// last one's kind (SND_WHY_*, the order proflog.c's texts follow), its frame (~0 inside a state's load), two numbers
extern "C" uint32_t nds_snd_hle_why(uint32_t out[4]);
enum { SND_WHY_NONE, SND_WHY_INIT, SND_WHY_RESUMED, SND_WHY_TRAILER, SND_WHY_WAIT, SND_WHY_UNKNOWN, SND_WHY_NO_RESUME,
       SND_WHY_FAIL, SND_WHY_HANDOFF, SND_WHY_NO_FAST };
// snd-games: cycles from now to the next time a 16-bit timer at f/64 (it overflows at cycle end, reloads from reload)
// reads tick, or -1 when that is more than half its range ahead (a tick just passed whose IRQ is not taken yet)
int32_t sndTickIn(uint32_t now, uint32_t end, uint16_t reload, uint16_t tick);
