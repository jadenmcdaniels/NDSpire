/* jit_io7 (dec05 arm7-io; DEVNOTES "The ARM7's sound registers without the C path"): the ARM7's I/O registers of the
 * lane served by the direct path and the thunks (src/core/cpu/interp_glue.cpp jit_io7_read / jit_io7_write,
 * jit_io7_family / jit_io7_thunk: stages 1-5 of notes/brief-arm7-io.md; BUILT below: the families checked as served;
 * guest.S counts each family's accesses apart), run three ways: the JIT with the lane's families off (jitio7=0: the C path), on
 * (the default) and the slice interpreter (the oracle). A synthetic guest (guest.S: a ROM image made here, booted
 * directly) starts one-shot channels and a capture unit, polls every channel's busy bit through one moving `ldrb`,
 * reads SOUNDxCNT / SNDCAPxCNT / SOUNDCNT at every width served, waits for busy bits to fall and mixes every value
 * and a free-running timer's count into a hash, while timer 1 interrupts it (and its handler reprograms timer 1).
 * Cases: the ARM9 halted (the ARM7 runs to each event) and spinning (both run: short slices), each in the SPU's three
 * modes (spusilent 0 with the sound mixed: PCM compared; 1: silent, an event every sample; 2: one event at the next
 * one-shot end). Every pair of runs compares both screens of every frame, the PCM, the state files saved in the middle
 * and at the end byte for byte, and the data words. On ARM the ARM7's slow accesses counted show the path ran: with it
 * on they are fewer by about the guest's count of served-form reads (each site's first read and a few after
 * recompiles keep the C path). dec05 io7t (review2-dec05-E2 N1): the guest also runs LDM / STM over the lane's
 * registers (jit.c jit_ioblk_try's run thunks: IPCFIFORECV pops, RCNT + RTC both ways, DISPSTAT and SOUNDCNT stores,
 * the SOUNDCNT read, ARM IA / IB with and without writeback and Thumb LDMIA / STMIA; and the runs that keep
 * jit_c_block: a word with no register function after a lane register, a sound channel's registers); a fourth run, the
 * JIT with the lane on under lockstep (nds_jit_lockstep: a shadow core on the slice interpreter compared after every
 * block); every pair also compares both CPUs' IME / IE / IF, the next event and its time, the events pending and the
 * halt bits; on ARM the ARM7's live run thunks (blk_test_jit_ioblk) are the guest's 17 sites on and 0 off, and their
 * words are among the C-path accesses gone. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "fe_api.h"
#include "devices.h"
#include "cpu_select.h"
#include "guest_words.h"

uint32_t noods_dbg_read(int arm7, uint32_t address, int size, int tcm);
void *blk_test_current(void);
uint64_t blk_test_slow(void *c, int cpu);
uint64_t blk_test_irq_get(void *c, int cpu);           /* (interp_glue.cpp's test hooks) */
uint32_t blk_test_next_event(void *c, uint32_t *global);
uint32_t blk_test_events(void *c);
uint32_t blk_test_halted(void *c, int cpu);
uint32_t blk_test_jit_ioblk(void *c, int cpu);         /* dec05 io7t: the live LDM / STM run thunks */
extern uint32_t nds_spu_silent;   /* spu.cpp: 2 = the sparse events (read when the core is built) */

#define FRAMES 8
#define MID 3
#define DATA 0x02100400u

static uint8_t rom[0x8000];
uint32_t rom_size(void) { return sizeof rom; }
int32_t rom_read(uint32_t off, void *dst, uint32_t len)
{
    if (off >= sizeof rom) return 0;
    if (len > sizeof rom - off) len = sizeof rom - off;
    memcpy(dst, rom + off, len);
    return (int32_t) len;
}
static void put32(uint32_t off, uint32_t v) { for (int k = 0; k < 4; k++) rom[off + k] = (uint8_t) (v >> (8 * k)); }
static void make_rom(const uint32_t *arm9, uint32_t n9, const uint32_t *arm7, uint32_t n7)
{
    memset(rom, 0, sizeof rom);
    memcpy(rom, "JITIO7  ", 8);
    memcpy(rom + 0x0C, "JIO7", 4);
    put32(0x20, 0x200); put32(0x24, 0x02000000u); put32(0x28, 0x02000000u); put32(0x2C, 4 * n9);
    put32(0x30, 0x800); put32(0x34, 0x02380000u); put32(0x38, 0x02380000u); put32(0x3C, 4 * n7);
    put32(0x80, sizeof rom); put32(0x84, 0x4000);
    for (uint32_t k = 0; k < n9; k++) put32(0x200 + 4 * k, arm9[k]);
    for (uint32_t k = 0; k < n7; k++) put32(0x800 + 4 * k, arm7[k]);
}
#define NDATA 17   /* (+60: the ARM9's wakes / words sent; +64: the save chip, guest.S) */
typedef struct {
    uint32_t hash[FRAMES][2], pcm, pcm_n;
    uint32_t data[NDATA];
    uint64_t irq[2];                      /* dec05 io7t: both CPUs' IME / IE / IF, the next event, its global time, the */
    uint32_t next_ev, global, events, halted[2];   /* events pending, the halt bits at the end */
    uint64_t slow7;
    uint32_t ioblk7;                      /* the ARM7's live LDM / STM run thunks at the end (blk_test_jit_ioblk) */
    int ok;
} result_t;
static result_t *cur;

static uint32_t fnv(const void *p, size_t n, uint32_t h)
{
    const uint8_t *b = (const uint8_t *) p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
    return h;
}
int fe_vblank(const nds_frame_t *f)
{
    uint32_t n = f->frame_no;
    if (n < FRAMES) for (int s = 0; s < 2; s++) cur->hash[n][s] = f->fb[s] ? fnv(f->fb[s], NDS_SCREEN_W * NDS_SCREEN_H * 4, 2166136261u) : 0;
    int16_t buf[2 * 1024];
    uint32_t got;
    while ((got = nds_core_audio_read(buf, 1024))) { cur->pcm = fnv(buf, got * 4, cur->pcm); cur->pcm_n += got; }
    return 0;
}
typedef struct { const char *name; const uint32_t *g9; uint32_t n9; } case_t;
#define W(a) a, (uint32_t) (sizeof a / 4)
static const case_t cases[] = {
    { "arm9 halted", W(other9_halt) },
    { "arm9 spinning", W(other9_spin) },
};
#define NCASES ((int) (sizeof cases / sizeof cases[0]))

/* one run: the case, the SPU mode (0 mixed, 1, 2), jit (0 = the slice interpreter), the lane's switch, lockstep (the
 * JIT's core compared with a shadow core running the slice interpreter after every block: noods_core.cpp) */
static void run(result_t *r, const case_t *c, uint32_t mode, int jit, int io7, int lock, const char *mid, const char *end)
{
    make_rom(c->g9, c->n9, guest7, (uint32_t) (sizeof guest7 / 4));
    memset(r, 0, sizeof *r);
    r->pcm = 2166136261u;
    cur = r;
    int s0 = nds_jit_io7;
    uint32_t sil0 = nds_spu_silent;
    /* (the switches directly, never NDS_OPT_JIT: see irq_fast.c) */
    nds_cpu_slices = 1;
    nds_cpu_jit = jit;
    nds_jit_io7 = io7;
    nds_jit_lockstep = lock;
    nds_spu_silent = mode == 2 ? 2 : 0;
    nds_options_t opt = { FE_API_VERSION, mode == 0 ? NDS_OPT_AUDIO : mode == 1 ? NDS_OPT_SPU_SILENT : 0, 0, 0 };
    if (nds_core_open(&opt)) { CHECK(0); nds_jit_io7 = s0; nds_spu_silent = sil0; nds_jit_lockstep = 0; return; }
    r->ok = nds_core_run(MID + 1) == MID + 1;
    CHECK(nds_core_state_save(mid) == 0);
    r->ok = r->ok && nds_core_run(FRAMES) == FRAMES;
    for (int k = 0; k < NDATA; k++) r->data[k] = noods_dbg_read(0, DATA + 4 * (uint32_t) k, 4, 0);
    void *core = blk_test_current();
    r->slow7 = core ? blk_test_slow(core, 1) : 0;
    if (core) {
        for (int k = 0; k < 2; k++) { r->irq[k] = blk_test_irq_get(core, k); r->halted[k] = blk_test_halted(core, k); }
        r->next_ev = blk_test_next_event(core, &r->global);
        r->events = blk_test_events(core);
        r->ioblk7 = blk_test_jit_ioblk(core, 1);
    }
    CHECK(nds_core_state_save(end) == 0);
    nds_core_close();
    nds_jit_io7 = s0;
    nds_spu_silent = sil0;
    nds_jit_lockstep = 0;
}
static int files_equal(const char *a, const char *b)
{
    FILE *fa = fopen(a, "rb"), *fb = fopen(b, "rb");
    int eq = fa && fb, n = 0;
    while (eq) {
        static char x[4096], y[4096];
        size_t ka = fread(x, 1, sizeof x, fa), kb = fread(y, 1, sizeof y, fb);
        if (ka != kb || memcmp(x, y, ka)) eq = 0;
        if (!ka) break;
        n++;
    }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    return eq && n > 0;
}
#define ST(t, w) "build/tests/jit_io7_" t "_" w ".state"
/* the two runs are one run */
static void same(const char *name, uint32_t mode, const char *what, const result_t *a, const result_t *b, const char *am, const char *ae)
{
    int ok = a->ok && b->ok && !memcmp(a->hash, b->hash, sizeof a->hash) && a->pcm == b->pcm && a->pcm_n == b->pcm_n &&
             !memcmp(a->data, b->data, sizeof a->data) && !memcmp(a->irq, b->irq, sizeof a->irq) && a->next_ev == b->next_ev &&
             a->global == b->global && a->events == b->events && !memcmp(a->halted, b->halted, sizeof a->halted);
    int fm = files_equal(am, ST("b", "mid")), fe = files_equal(ae, ST("b", "end"));
    if (!ok || !fm || !fe)
        printf("  %s, spusilent %u, %s: the runs differ (ok %d/%d, frames %d, pcm %08x/%08x %u/%u, data %d, state mid %d end %d; "
               "hash %08x / %08x; irq %d, next event %u/%u at %u/%u, events %u/%u, halts %u.%u/%u.%u)\n",
               name, mode, what, a->ok, b->ok, memcmp(a->hash, b->hash, sizeof a->hash) != 0, a->pcm, b->pcm, a->pcm_n, b->pcm_n,
               memcmp(a->data, b->data, sizeof a->data) != 0, !fm, !fe, a->data[0], b->data[0],
               memcmp(a->irq, b->irq, sizeof a->irq) != 0, a->next_ev, b->next_ev, a->global, b->global, a->events, b->events,
               a->halted[0], a->halted[1], b->halted[0], b->halted[1]);
    CHECK(ok && fm && fe);
}

/* the lane's families built so far (cpu_select.h JIO7_*), and the guest's data word counting each one's accesses of
 * the forms served (guest.S: +8 / +12 sound reads, +28 sound stores, +32 timer stores, +36 SPI, +40 RCNT / EXTKEYIN /
 * RTC, +44 DISPSTAT stores, +48 IPCFIFORECV reads; dec05 io7t: +52 the words of the LDM / STM runs a run thunk serves,
 * +56 those of the runs that keep jit_c_block; issue #79: +64 the save chip) */
#define BUILT JIO7_ALL
#define RUN_BITS (JIO7_SND_R | JIO7_SND_W | JIO7_KEYRTC | JIO7_DISP_W | JIO7_FIFO_R)   /* (the guest's run thunks' families) */
#define RUN_SITES 17   /* the guest's LDM / STM sites with a run thunk: 14 ARM, 3 Thumb (guest.S) */
static uint32_t served_forms(const result_t *r)
{
    static const struct { int bit, word; } fam[] = { { JIO7_SND_W, 7 }, { JIO7_TMR_W, 8 }, { JIO7_SPI, 9 }, { JIO7_KEYRTC, 10 },
                                                     { JIO7_DISP_W, 11 }, { JIO7_FIFO_R, 12 }, { JIO7_AUX, 16 } };
    uint32_t n = r->data[2] + r->data[3];   /* (stage 1: the loop's sound reads, and one in each interrupt entry) */
    for (unsigned k = 0; k < sizeof fam / sizeof fam[0]; k++) if (BUILT & fam[k].bit) n += r->data[fam[k].word];
    if ((BUILT & RUN_BITS) == RUN_BITS) n += r->data[13];
    return n;
}

void suite_run(void)
{
    static result_t a, b, o, l;
    nds_cpu_block = 1; nds_cpu_quantum = 0;
    for (uint32_t mode = 0; mode < 3; mode++)
        for (int k = 0; k < NCASES; k++) {
            const case_t *c = &cases[k];
            run(&a, c, mode, 1, 0, 0, ST("a", "mid"), ST("a", "end"));
            run(&b, c, mode, 1, JIO7_ALL, 0, ST("b", "mid"), ST("b", "end"));
            run(&o, c, mode, 0, JIO7_ALL, 0, ST("o", "mid"), ST("o", "end"));
            run(&l, c, mode, 1, JIO7_ALL, 1, ST("l", "mid"), ST("l", "end"));   /* (dec05 io7t: with lockstep; a divergence
                                                                                 * ends the run early: l.ok 0) */
            same(c->name, mode, "off / on", &a, &b, ST("a", "mid"), ST("a", "end"));
            same(c->name, mode, "interpreter / on", &o, &b, ST("o", "mid"), ST("o", "end"));
            same(c->name, mode, "lockstep / on", &l, &b, ST("l", "mid"), ST("l", "end"));
            uint32_t reads = served_forms(&b);
            printf("  %s, spusilent %u: iterations %u (%u saw the busy bit fall), served-form accesses %u (sound reads %u, "
                   "stores %u, timers %u, SPI %u, RCNT/EXTKEYIN/RTC %u, DISPSTAT %u, IPCFIFORECV %u, save chip %u), interrupt entries %u, "
                   "hash %08x, pcm %u frames; ARM7 slow accesses off %llu on %llu; LDM / STM run words: by run thunks %u, "
                   "through jit_c_block %u; ARM7 run thunks off %u on %u lockstep %u\n", c->name, mode, b.data[1], b.data[6], reads,
                   b.data[2] + b.data[3], b.data[7], b.data[8], b.data[9], b.data[10], b.data[11], b.data[12], b.data[16], b.data[3],
                   b.data[0], b.pcm_n, (unsigned long long) a.slow7, (unsigned long long) b.slow7, b.data[13], b.data[14],
                   a.ioblk7, b.ioblk7, l.ioblk7);
            /* the guest did what the case is for */
            CHECK(b.data[1] > 20);                       /* the loop ran */
            CHECK(reads > 1000);
            CHECK(b.data[6] > 20);                       /* waits that ended on a busy bit's fall */
            CHECK(b.data[3] > 100 * (FRAMES - 1));       /* timer 1's entries */
            CHECK(b.data[7] > 20 && b.data[8] > 300 && b.data[9] > 160 && b.data[10] > 160 && b.data[11] > 20 && b.data[12] > 20 && b.data[16] > 220);
            CHECK(b.data[13] > 23 * 20 && b.data[14] > 15 * 20);   /* (dec05 io7t: the runs ran) */
            if (!mode) CHECK(b.pcm_n > 0);
#ifdef __arm__
            /* translated code under qemu-arm: the C path's accesses went for the served reads (each site's first read
             * is the C path's, and the reads of the iteration in progress at the end are not in the count yet) */
            CHECK(a.slow7 > b.slow7);
            uint64_t gone = a.slow7 - b.slow7;
            if (gone + 64 < reads || gone > reads + 640) printf("    slow accesses gone %llu, served-form accesses %u\n", (unsigned long long) gone, reads);
            CHECK(gone + 64 >= reads && gone <= reads + 640);
            /* dec05 io7t: the run thunks were made (each of the guest's 17 sites one, live at the end) with the bits on
             * and none with them off; their words are in `gone` above (+52 is in `reads`). In the lockstep run the core
             * blk_test_current gives (the last attached) is the shadow, which has no JIT: 0 there shows the shadow ran
             * (the JIT core's own count is on stderr: "jit: ARM7 ... lockstep N compared 0 diverged ... thunks M") */
            CHECK_EQ_U32(b.ioblk7, RUN_SITES);
            CHECK_EQ_U32(a.ioblk7, 0);
            CHECK_EQ_U32(l.ioblk7, 0);
#endif
        }
}
