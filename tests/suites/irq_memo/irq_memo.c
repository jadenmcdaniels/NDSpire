/* irq_memo (dec05 memo, src/core/cpu/irq_memo.h; DEVNOTES "Interrupt response replay"): the replay of a repeating
 * interrupt response against the same run with the path off. A synthetic guest (guest.S: a ROM image made here, booted
 * directly): the ARM9 sits in an idle loop that halts by CP15's wait for interrupt and takes the H-blank interrupt
 * 263 times a frame through the HLE BIOS; the ARM7 halts for good. The handler's body is the case:
 *   1 exact      the same every time (words loaded and stored whole and in part, IE read, stack)     -> replayed
 *   2 counter    a word incremented every time (the value loaded differs)                           -> never
 *   3 nested     the handler lets a second interrupt in                                             -> never
 *   4 timer      a timer overflow inside every response's time                                      -> never
 *   5 io         a store to a register outside the allowed ones (BG0HOFS)                           -> never
 *   6 rewritten  an instruction of the handler rewritten between two responses                      -> replayed
 *                before and after, each with its own record: the word it stores follows the new code
 *   7 two states a divider operand, a register of the idle loop and a word toggle every time        -> replayed,
 *                two records by turns (the exit state's registers and I/O registers applied)
 *   8 io key     the handler stores DIV_NUMER on; the test writes the register between two responses -> replayed
 *                before and after, the new value stored on (nothing else in the key differs)
 *   9 dma        a DMA at every H-blank of a drawn line writes a word the handler loads: the same value but
 *                for 50 lines in the middle of a frame; the handler counts its changes                -> replayed,
 *                never in a row across a DMA (an event between two responses that is not a plain line's)
 *  10 v-count    the V-count interrupt at line 100 as well, counted by the handler                   -> replayed,
 *                the H-blank ones in a row; the V-count one is not taken for one of them (IF is the key)
 *  11, 12, 14    two states by turns that differ in a word of memory only / in a register only / in a
 *                divider operand only                                                                -> replayed,
 *                never in a row
 *  15, 16        (sound mixed, the ARM7's channel 0 playing) a response longer than a sample's time, so that an
 *                SPU event that mixes falls inside every one. 15: the channel's bytes on a page the handler
 *                does not store to -> replayed, in a row. 16: they are on the handler's page, and it stores to
 *                them at its end -> never replayed with per-sample decoding, the same PCM
 *  17, 18        (sound mixed, a capture unit of the ARM7 storing the mixer's samples to a word the handler
 *                keeps) 17: at the end of a long response, 18: in a short one -> 17 never replayed, 18 never in
 *                a row (an SPU event that captures stores to guest memory); both replayed with the sound silent
 *  13 timer irq  timer 0's interrupt every 7 lines and 6 cycles, counted: for some rounds its event falls
 *                inside the H-blank response's time                                                  -> replayed
 *                in a row but for those
 *  19 killed     a DMA at every H-blank of a drawn line rewrites an instruction of the handler (two that do
 *                nothing, by turns): every record dies before its first use (review dec05-A D1)       -> the
 *                recordings back off; with the DMA stopped after two frames and one more rewrite later (a
 *                record in use), no back-off is left after it
 *  20 running    HBlank interrupts while executing, with a code or data change during the run
 *  21-24         interrupted register or flag read, saved word used as data, or r4 clobbered -> never replayed
 * and of case 1: the ARM7 spinning instead (never tried), a word the response loads poked between two responses (the
 * new value is stored on), sound mixed (the SPU's events inside a response's time: fewer replays, the same PCM), the
 * hand-over (memocut: every recording given up part way), the self-check (host builds: memo=2), a state saved in
 * the middle loaded into a fresh core, and the slice interpreter without the JIT (the path is not there; the same
 * machine).
 * Every pair of runs compares: both screens of every frame, the PCM, the state file saved after frame 3 and the one
 * at the end byte for byte, the data words and the divider's result read back. Host and ARM (qemu-arm -cpu arm926). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "fe_api.h"
#include "cpu_select.h"
#include "irq_memo.h"
#include "guest_words.h"

uint32_t noods_dbg_read(int arm7, uint32_t address, int size, int tcm);
void noods_dbg_write(int arm7, uint32_t address, int size, uint32_t value, int tcm);

#define FRAMES 8
#define MID 3              /* a state is saved after this frame; fe_vblank changes something after the next (act) */
#define DATA 0x02100000u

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
    memcpy(rom, "MEMOTEST", 8);
    memcpy(rom + 0x0C, "MEMO", 4);
    put32(0x20, 0x200); put32(0x24, 0x02000000u); put32(0x28, 0x02000000u); put32(0x2C, 4 * n9);
    put32(0x30, 0x800); put32(0x34, 0x02380000u); put32(0x38, 0x02380000u); put32(0x3C, 4 * n7);
    put32(0x80, sizeof rom); put32(0x84, 0x4000);
    for (uint32_t k = 0; k < n9; k++) put32(0x200 + 4 * k, arm9[k]);
    for (uint32_t k = 0; k < n7; k++) put32(0x800 + 4 * k, arm7[k]);
}

typedef struct {
    uint32_t hash[FRAMES][2], pcm, pcm_n;
    uint32_t data[20], div[2];
    uint32_t stat[48];      /* memo_stat deltas */
    uint32_t mark[2][3];    /* recordings skipped (back-off), replays, records made: after frame MID + 1 and the last */
    int ok;
} result_t;
static result_t *cur;
static int act;             /* what fe_vblank does after frame MID + 1: 6 rewrites the handler, 8 writes DIV_NUMER, 99 pokes the data */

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
    if (n == MID + 1 && act == 6) noods_dbg_write(0, GUEST_PATCH, 4, 0xE3A02022u, 0);   /* mov r2, #0x22 */
    if (n == MID + 1 && act == 8) noods_dbg_write(0, 0x04000290u, 4, 0x777, 0);        /* DIV_NUMER */
    if (n == MID + 1 && act == 120) noods_dbg_write(0, GUEST_PATCH20, 4, 0xE3A02006u, 0);
    if (n == MID + 1 && act == 99) noods_dbg_write(0, DATA, 4, 0x1234ABCDu, 0);
    if (n == MID + 1 || n == FRAMES - 1) {
        uint32_t *m = cur->mark[n == FRAMES - 1];
        m[0] = memo_stat(7); m[1] = memo_stat(1); m[2] = memo_stat(2);
    }
    if (n == 1 && act == 19) noods_dbg_write(0, 0x040000B8u, 4, 0, 0);                  /* DMA0CNT: the DMA stopped */
    if (n == MID + 1 && act == 19)                                   /* the instruction rewritten once more (a record in use) */
        noods_dbg_write(0, GUEST_PATCH19, 4, noods_dbg_read(0, GUEST_PATCH19, 4, 0) ^ 0x1001u, 0);
    return 0;
}
static const uint32_t *guest9(int c, uint32_t *n)
{
    switch (c) {
#define G(k) case k: *n = sizeof guest9_##k / 4; return guest9_##k
    G(1); G(2); G(3); G(4); G(5); G(6); G(7); G(8); G(9); G(10); G(11); G(12); G(13); G(14); G(15); G(16); G(17); G(18);
    G(20); G(21); G(22); G(23); G(24);
    default: *n = sizeof guest9_19 / 4; return guest9_19;
#undef G
    }
}
/* one run: guest case c, the ARM7 spinning or not, the core's flags, memo = nds_memo, from power-on or from a state */
static void run(result_t *r, int c, int spin, uint32_t flags, int memo, int what, const char *mid, const char *end, const char *from)
{
    uint32_t n9, s0[48];
    const uint32_t *g9 = guest9(c, &n9);
    /* spin: 0 = the ARM7 halts for good, 1 = it spins, 2 / 3 = it first starts a sound channel (page of its own / the
     * handler's), 4 = a channel and a capture unit */
    static const uint32_t *const g7[] = { guest7, guest7_spin, guest7_snda, guest7_sndb, guest7_sndc };
    static const uint32_t n7[] = { sizeof guest7 / 4, sizeof guest7_spin / 4, sizeof guest7_snda / 4, sizeof guest7_sndb / 4, sizeof guest7_sndc / 4 };
    make_rom(g9, n9, g7[spin], n7[spin]);
    memset(r, 0, sizeof *r);
    r->pcm = 2166136261u;
    cur = r;
    act = what;
    nds_memo = memo;
    for (int k = 0; k < 48; k++) s0[k] = memo_stat(k);
    nds_options_t opt = { FE_API_VERSION, flags, 0, 0 };
    if (nds_core_open(&opt)) { CHECK(0); return; }
    if (what == 121) {
        /* Brighten the backdrop only inside two windows. Include a wrapped
         * window and different Y transitions on the two engines. */
        for (uint32_t e = 0; e < 2; ++e) {
            uint32_t base = 0x04000000u + e * 0x1000;
            noods_dbg_write(0, base, 4, 0x16000, 0);
            noods_dbg_write(0, base + 0x40, 4, 0x80F81070, 0);
            noods_dbg_write(0, base + 0x44, 4, e ? 0x95183042 : 0xA10F236A, 0);
            noods_dbg_write(0, base + 0x48, 2, 0x2020, 0);
            noods_dbg_write(0, base + 0x50, 2, 0xA0, 0);
            noods_dbg_write(0, base + 0x54, 1, 16, 0);
        }
    }
    if (from && nds_core_state_load(from)) { CHECK(0); nds_core_close(); return; }
    /* (the state in the middle is saved between two runs: inside fe_vblank the frame is not counted yet) */
    if (!from) { r->ok = nds_core_run(MID + 1) == MID + 1; if (mid) CHECK(nds_core_state_save(mid) == 0); }
    else r->ok = nds_core_frame_count() == MID + 1;
    r->ok = r->ok && nds_core_run(FRAMES) == FRAMES;
    for (int k = 0; k < 20; k++) r->data[k] = noods_dbg_read(0, DATA + 4 * (uint32_t) k, 4, 0);
    if (end) CHECK(nds_core_state_save(end) == 0);
    r->div[0] = noods_dbg_read(0, 0x040002A0u, 4, 0);   /* DIV_RESULT, DIVREM_RESULT (after the state: the read computes) */
    r->div[1] = noods_dbg_read(0, 0x040002A8u, 4, 0);
    nds_core_close();
    for (int k = 0; k < 48; k++) r->stat[k] = memo_stat(k) - s0[k];
    nds_memo = 1;
    nds_memo_cut = 0;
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
/* the two runs are one run */
static void same(const char *name, const result_t *a, const result_t *b, int mid)
{
    int ok = a->ok && b->ok && !memcmp(a->hash, b->hash, sizeof a->hash) && a->pcm == b->pcm && a->pcm_n == b->pcm_n &&
             !memcmp(a->data, b->data, sizeof a->data) && !memcmp(a->div, b->div, sizeof a->div);
    if (ok && mid) ok = files_equal("build/tests/irq_memo_a_mid.state", "build/tests/irq_memo_b_mid.state");
    if (ok) ok = files_equal("build/tests/irq_memo_a_end.state", "build/tests/irq_memo_b_end.state");
    if (!ok) printf("  %s: the runs differ (frames %d, pcm %08x/%08x %u/%u, data %d, divider %d)\n", name,
                    memcmp(a->hash, b->hash, sizeof a->hash) != 0, a->pcm, b->pcm, a->pcm_n, b->pcm_n,
                    memcmp(a->data, b->data, sizeof a->data) != 0, memcmp(a->div, b->div, sizeof a->div) != 0);
    CHECK(ok);
}
enum { S_TRIG, S_REPLAY, S_RECORD, S_ABORT, S_CHECK, S_ARM7, S_STATE, S_COOL, S_MISS, S_DROP,
       S_RJ_IO = 11, S_RJ_WINDOW, S_RJ_MEM, S_RJ_TLB, S_MA_SIZE = 21, S_MA_LONG, S_MA_IO, S_MA_INSN, S_MA_IRQ, S_MA_MEM, S_MA_GEN, S_ROW = 41 };
#define A_MID "build/tests/irq_memo_a_mid.state"
#define A_END "build/tests/irq_memo_a_end.state"
#define B_MID "build/tests/irq_memo_b_mid.state"
#define B_END "build/tests/irq_memo_b_end.state"

extern uint32_t nds_spu_batch, nds_spu_defer;
extern int nds_loose; /* core.cpp: dec11 loose timing */
void suite_run(void)
{
    static result_t a, b;
    const uint32_t JIT = NDS_OPT_JIT | NDS_OPT_SPU_SILENT;
    nds_cpu_block = 1; nds_cpu_quantum = 0;
    /* Running HBlank. Compare every saved byte including the IRQ bank and stack.
     * A changed data word or instruction must invalidate the old effect. */
    for (int k = 19; k <= 24; k++) {
        int c = k < 20 ? 20 : k, what = k == 19 ? 99 : 120;
        if (c > 20) what = 0;
        run(&a, c, 0, NDS_OPT_JIT | NDS_OPT_AUDIO, 0, what, A_MID, A_END, 0);
        uint32_t before = memo_stat(42);
        run(&b, c, 0, NDS_OPT_JIT | NDS_OPT_AUDIO, 1, what, B_MID, B_END, 0);
        same("running HBlank", &a, &b, 1);
        uint32_t hits = memo_stat(42) - before;
        printf("  running case %d change %d: %u replays\n", c, what, hits);
        if (c == 20) CHECK(hits > 200 * (FRAMES - 1));
        else CHECK_EQ_U32(hits, 0);
    }
    for (int c = 1; c <= 14; c++) {
        static const char *const names[] = { "", "exact", "counter", "nested", "timer", "io", "rewritten", "two states", "io key", "dma", "v-count",
                                             "two states in memory", "two states in a register", "timer irq", "two states in the divider" };
        run(&a, c, 0, JIT, 0, c, A_MID, A_END, 0);
        uint32_t bt0 = nds_memo_batched;
        run(&b, c, 0, JIT, 1, c, B_MID, B_END, 0);
        uint32_t batched = nds_memo_batched - bt0;
        same(names[c], &a, &b, 1);
        printf("  case %d: %u lines batched\n", c, batched);
        if (c == 1) CHECK(batched > 0);
        CHECK_EQ_U32(a.stat[S_TRIG], 0);                       /* off: the task is not wrapped */
        CHECK(b.stat[S_TRIG] > 250 * (FRAMES - 1));            /* on: every H-blank interrupt is taken from halt */
        printf("  case %d (%s): from-halt %u replays %u in a row %u records %u given up %u (io %u, irq %u, long %u) window %u memory %u\n", c, names[c],
               b.stat[S_TRIG], b.stat[S_REPLAY], b.stat[S_ROW], b.stat[S_RECORD], b.stat[S_ABORT], b.stat[S_MA_IO], b.stat[S_MA_IRQ], b.stat[S_MA_LONG],
               b.stat[S_RJ_WINDOW], b.stat[S_RJ_MEM]);
        switch (c) {
        case 1:
            CHECK(b.stat[S_REPLAY] > 240 * (FRAMES - 1));      /* all but the lines whose end-of-line event is not quiet */
            CHECK(b.stat[S_RECORD] >= 1 && b.stat[S_RECORD] <= 4);
            CHECK(b.stat[S_ROW] > 230 * (FRAMES - 1));          /* all but the first after each thing that ends a row */
            CHECK_EQ_U32(b.data[1], b.data[0]);
            break;
        case 2:
            CHECK_EQ_U32(b.stat[S_REPLAY], 0);
            CHECK(b.stat[S_RECORD] >= 1 && b.stat[S_RJ_MEM] >= 1);   /* recorded, never matched; backs off */
            CHECK(b.stat[S_RECORD] < 100);                      /* (40 of 2,033: the recordings thin out) */
            CHECK(b.data[8] > 250 * (FRAMES - 1));              /* the count of the interrupts */
            break;
        case 3:
            CHECK_EQ_U32(b.stat[S_REPLAY], 0);
            CHECK_EQ_U32(b.stat[S_RECORD], 0);
            CHECK(b.stat[S_MA_IRQ] >= 1);
            CHECK_EQ_U32(b.data[9], 0);                         /* (the inner one cleared the flag) */
            break;
        case 4:
            CHECK_EQ_U32(b.stat[S_REPLAY], 0);
            CHECK_EQ_U32(b.stat[S_RECORD], 0);
            CHECK(b.stat[S_MA_LONG] + b.stat[S_RJ_WINDOW] >= 1);
            break;
        case 5:
            CHECK_EQ_U32(b.stat[S_REPLAY], 0);
            CHECK_EQ_U32(b.stat[S_RECORD], 0);
            CHECK(b.stat[S_MA_IO] >= 1);
            break;
        case 6:
            CHECK(b.stat[S_REPLAY] > 240 * (FRAMES - 1) - 8);
            CHECK(b.stat[S_RECORD] >= 2);                       /* one for the code before, one for the code after */
            CHECK_EQ_U32(b.data[12], 0x22);                     /* the rewritten instruction's value, not the record's */
            break;
        case 7:
            CHECK(b.stat[S_REPLAY] > 240 * (FRAMES - 1) - 8);
            CHECK(b.stat[S_RECORD] >= 2);
            CHECK(b.div[0] == 1000 / 7 || b.div[0] == (1000 ^ 0xFF) / 7);
            CHECK(b.data[13] == 0 || b.data[13] == 3);
            CHECK_EQ_U32(b.stat[S_ROW], 0);                     /* (neither record leaves a machine it matches again) */
            break;
        case 9:
            CHECK(b.stat[S_REPLAY] > 200 * (FRAMES - 1) && b.stat[S_RECORD] >= 3);
            CHECK(b.stat[S_ROW] > 60 * (FRAMES - 1) && b.stat[S_ROW] < 72 * FRAMES);   /* the lines without a DMA: 192 .. 262 */
            CHECK_EQ_U32(b.data[18], 3);                        /* the first value, there and back */
            break;
        case 10:
            CHECK(b.stat[S_REPLAY] > 240 * (FRAMES - 1) - 16 && b.stat[S_ROW] > 230 * (FRAMES - 1) - 16);
            CHECK_EQ_U32(b.data[17], FRAMES);                   /* one V-count interrupt a frame */
            break;
        case 11: case 12: case 14:
            CHECK(b.stat[S_REPLAY] > 240 * (FRAMES - 1) - 8 && b.stat[S_RECORD] >= 2);
            CHECK_EQ_U32(b.stat[S_ROW], 0);
            break;
        case 13:
            CHECK(b.stat[S_REPLAY] > 150 * (FRAMES - 1) && b.stat[S_ROW] > 100 * (FRAMES - 1));
            CHECK(b.data[17] > 30 * (FRAMES - 1) && b.stat[S_RJ_WINDOW] + b.stat[S_MA_LONG] >= 1);   /* 37.6 timer interrupts a frame */
            break;
        default:
            CHECK(b.stat[S_REPLAY] > 240 * (FRAMES - 1) - 8);
            CHECK(b.stat[S_RECORD] >= 2 && b.stat[S_RJ_IO] >= 1);
            CHECK_EQ_U32(b.data[14], 0x777);
            break;
        }
    }
    /* records killed before their first use (review dec05-A D1), case 19: a DMA at every H-blank of a drawn line
     * rewrites an instruction of the handler (two that do nothing, by turns), so a record made in the drawn lines is
     * dead (the decoded block invalidated) at the next interrupt. Act 20: all run long; act 19: the test stops the DMA
     * after frame 1 and rewrites the instruction once more after frame MID + 1 (a kill of a record in use) */
    for (int k = 20; k >= 19; k--) {
        run(&a, 19, 0, JIT, 0, k, A_MID, A_END, 0);
        run(&b, 19, 0, JIT, 1, k, B_MID, B_END, 0);
        same(k == 20 ? "killed before use" : "killed before use, then not", &a, &b, 1);
        uint32_t cool = b.mark[1][0] - b.mark[0][0], rep = b.mark[1][1] - b.mark[0][1], rec = b.mark[1][2] - b.mark[0][2];
        printf("  killed before use%s: from-halt %u replays %u in a row %u records %u backoff %u given up %u (code %u) no-record %u;"
               " frames %d-%d: backoff %u replays %u records %u\n", k == 20 ? "" : ", then not", b.stat[S_TRIG], b.stat[S_REPLAY],
               b.stat[S_ROW], b.stat[S_RECORD], b.stat[S_COOL], b.stat[S_ABORT], b.stat[S_MA_GEN], b.stat[S_MISS], MID + 2, FRAMES - 1,
               cool, rep, rec);
        if (k == 20) {   /* every recording dead unused at the next interrupt: they back off (1,533 recordings without) */
            CHECK(b.stat[S_RECORD] < 15 * FRAMES);
            CHECK(b.stat[S_COOL] > 200 * (FRAMES - 1));
        } else {         /* the same for two frames (382 recordings without); then one kill of a record in use: no
                          * recording skipped after it, the new record applied from the next interrupt on */
            CHECK(b.stat[S_RECORD] < 40);
            CHECK_EQ_U32(cool, 0);
            CHECK(rec >= 1 && rec <= 2);
            CHECK(rep > 250 * (FRAMES - MID - 2));
        }
    }
    /* the ARM7 awake: never tried */
    run(&a, 1, 1, JIT, 0, 0, A_MID, A_END, 0);
    run(&b, 1, 1, JIT, 1, 0, B_MID, B_END, 0);
    same("ARM7 spinning", &a, &b, 1);
    CHECK_EQ_U32(b.stat[S_REPLAY] + b.stat[S_RECORD], 0);
    CHECK(b.stat[S_ARM7] > 250 * (FRAMES - 1));
    /* a word the response loads changed between two responses (by nobody the path sees: a debugger's poke): the
     * record no longer matches, the new value is stored on */
    run(&a, 1, 0, JIT, 0, 99, A_MID, A_END, 0);
    run(&b, 1, 0, JIT, 1, 99, B_MID, B_END, 0);
    same("poked", &a, &b, 1);
    CHECK_EQ_U32(b.data[0], 0x1234ABCDu);
    CHECK_EQ_U32(b.data[1], 0x1234ABCDu);
    CHECK(b.stat[S_RJ_MEM] >= 1 && b.stat[S_RECORD] >= 2 && b.stat[S_REPLAY] > 240 * (FRAMES - 1) - 8);
    /* sound mixed, no channel playing: an SPU event that mixes reads no memory and stores none: applied all the same */
    run(&a, 7, 0, NDS_OPT_JIT | NDS_OPT_AUDIO, 0, 0, A_MID, A_END, 0);
    run(&b, 7, 0, NDS_OPT_JIT | NDS_OPT_AUDIO, 1, 0, B_MID, B_END, 0);
    same("sound mixed", &a, &b, 1);
    CHECK(a.pcm_n > 4000 && b.stat[S_REPLAY] > 240 * (FRAMES - 1) - 8);
    printf("  sound mixed: from-halt %u replays %u window %u\n", b.stat[S_TRIG], b.stat[S_REPLAY], b.stat[S_RJ_WINDOW]);
    /* sound mixed, a channel playing, an SPU event inside every response: apart from the handler's stores (15) or not (16) */
    {
        uint32_t quiet = a.pcm;
        run(&a, 15, 2, NDS_OPT_JIT | NDS_OPT_AUDIO, 0, 0, A_MID, A_END, 0);
        uint32_t before = nds_memo_batched;
        run(&b, 15, 2, NDS_OPT_JIT | NDS_OPT_AUDIO, 1, 0, B_MID, B_END, 0);
        same("sound mixed, the channel apart", &a, &b, 1);
        CHECK(nds_memo_batched > before);
        CHECK(a.pcm != quiet);                                   /* (the channel is heard) */
        CHECK(b.stat[S_REPLAY] > 240 * (FRAMES - 1) - 8 && b.stat[S_ROW] > 230 * (FRAMES - 1));
        printf("  sound mixed, the channel apart: from-halt %u replays %u in a row %u window %u\n", b.stat[S_TRIG], b.stat[S_REPLAY],
               b.stat[S_ROW], b.stat[S_RJ_WINDOW]);
        uint32_t apart = a.pcm;
        /* Frequent refills inside long HBlank handlers. Compare both replay
         * paths and require the range to actually cross refill boundaries. */
        uint32_t defer = nds_spu_defer;
        int mode = nds_memo_x;
        nds_spu_defer = 2;
        nds_memo_x = 3;
        before = nds_memo_batched;
        run(&a, 15, 2, NDS_OPT_JIT | NDS_OPT_AUDIO, 1, 121, A_MID, A_END, 0);
        uint32_t old = nds_memo_batched - before;
        nds_memo_x = 7;
        before = nds_memo_batched;
        run(&b, 15, 2, NDS_OPT_JIT | NDS_OPT_AUDIO, 1, 121, B_MID, B_END, 0);
        same("HBlank ranges across SPU refills", &a, &b, 1);
        CHECK(nds_memo_batched - before > old);
        nds_memo_x = mode;
        nds_spu_defer = defer;
        run(&a, 16, 3, NDS_OPT_JIT | NDS_OPT_AUDIO, 0, 0, A_MID, A_END, 0);
        run(&b, 16, 3, NDS_OPT_JIT | NDS_OPT_AUDIO, 1, 0, B_MID, B_END, 0);
        same("sound mixed, the channel on the handler's page", &a, &b, 1);
        CHECK(a.pcm != quiet && a.pcm != apart);
        uint32_t batch = nds_spu_batch;
        nds_spu_batch = 0;
        run(&a, 16, 3, NDS_OPT_JIT | NDS_OPT_AUDIO, 0, 0, A_MID, A_END, 0);
        run(&b, 16, 3, NDS_OPT_JIT | NDS_OPT_AUDIO, 1, 0, B_MID, B_END, 0);
        same("sound mixed, overlap with per-sample decoding", &a, &b, 1);
        nds_spu_batch = batch;
        CHECK_EQ_U32(b.stat[S_REPLAY], 0);
        CHECK(b.stat[S_RJ_WINDOW] > 240 * (FRAMES - 1) - 8);
        printf("  sound mixed, the channel on the handler's page: from-halt %u replays %u records %u window %u\n", b.stat[S_TRIG],
               b.stat[S_REPLAY], b.stat[S_RECORD], b.stat[S_RJ_WINDOW]);
        /* the same two with the sound silent: an SPU event stores and reads nothing then */
        run(&a, 16, 3, JIT, 0, 0, A_MID, A_END, 0);
        run(&b, 16, 3, JIT, 1, 0, B_MID, B_END, 0);
        same("silent, the channel on the handler's page", &a, &b, 1);
        CHECK(b.stat[S_REPLAY] > 240 * (FRAMES - 1) - 8);
        /* a capture unit storing to a word the handler keeps: inside a long response (17), between short ones (18) */
        for (int c = 17; c <= 18; c++) {
            run(&a, c, 4, NDS_OPT_JIT | NDS_OPT_AUDIO, 0, 0, A_MID, A_END, 0);
            run(&b, c, 4, NDS_OPT_JIT | NDS_OPT_AUDIO, 1, 0, B_MID, B_END, 0);
            same(c == 17 ? "sound mixed, a capture inside the response" : "sound mixed, a capture between responses", &a, &b, 1);
            CHECK(a.data[19] != 0);                              /* (the unit stores, the handler sees it) */
            CHECK_EQ_U32(b.stat[S_ROW], 0);
            if (c == 17) CHECK_EQ_U32(b.stat[S_REPLAY], 0);
            printf("  sound mixed, a capture unit, case %d: from-halt %u replays %u in a row %u records %u window %u memory %u\n", c,
                   b.stat[S_TRIG], b.stat[S_REPLAY], b.stat[S_ROW], b.stat[S_RECORD], b.stat[S_RJ_WINDOW], b.stat[S_RJ_MEM]);
            run(&a, c, 4, JIT, 0, 0, A_MID, A_END, 0);
            run(&b, c, 4, JIT, 1, 0, B_MID, B_END, 0);
            same("silent, a capture unit", &a, &b, 1);
            CHECK(b.stat[S_REPLAY] > 240 * (FRAMES - 1) - 8);
        }
    }
    /* the hand-over (memocut): recordings given up part way, at every point of the response in turn (the limit moves
     * through 53 cycles; the guest's response is shorter): the rest is the slice functions' again. Case 4 is never
     * recorded (all given up), case 2 is recorded when the limit is past its end and never matched, cases 1 and 7 are
     * replayed from the records that got through */
    for (int c = 1; c <= 7; c++) {
        if (c == 3 || c == 5 || c == 6) continue;
        run(&a, c, 0, JIT, 0, 0, A_MID, A_END, 0);
        for (uint32_t cut = 1; cut <= 31; cut += 15) {
            nds_memo_cut = cut;
            run(&b, c, 0, JIT, 1, 0, B_MID, B_END, 0);
            same("hand-over", &a, &b, 1);
            if (cut == 1) printf("  hand-over case %d: from-halt %u replays %u records %u given up %u\n", c, b.stat[S_TRIG], b.stat[S_REPLAY], b.stat[S_RECORD], b.stat[S_ABORT]);
            if (cut == 1) CHECK(c == 4 ? b.stat[S_ABORT] == b.stat[S_TRIG] : c == 2 ? b.stat[S_ABORT] >= 10 && b.stat[S_RECORD] >= 10 : b.stat[S_REPLAY] > 1000);
        }
    }
#ifndef __arm__
    /* the self-check: nothing replayed, every match verified against the real response (a failure aborts) */
    for (int c = 1; c <= 14; c++) {
        if (c != 1 && c < 6) continue;
        nds_memo_full = 16;
        run(&a, c, 0, JIT, 0, c, A_MID, A_END, 0);
        run(&b, c, 0, JIT, 2, c, B_MID, B_END, 0);
        same("self-check", &a, &b, 1);
        CHECK_EQ_U32(b.stat[S_REPLAY], 0);
        CHECK(b.stat[S_CHECK] > 240 * (FRAMES - 1) - 8);
    }
    nds_memo_full = 64;
#endif
    /* a state saved in the middle (by a core with records live) loaded into a fresh core: with the path off and on
     * the same end. (Both load: with the path off as well, the run that went straight through leaves 12 other bytes
     * in its state file here: the pipeline words of the ARM7 that never wakes and two fields near them.) */
    run(&b, 7, 0, JIT, 1, 0, A_MID, B_END, 0);
    run(&a, 7, 0, JIT, 0, 0, 0, A_END, A_MID);
    run(&b, 7, 0, JIT, 1, 0, 0, B_END, A_MID);
    CHECK(files_equal(A_END, B_END));
    CHECK(a.ok && b.ok && !memcmp(a.hash, b.hash, sizeof a.hash) && !memcmp(a.data, b.data, sizeof a.data) && !memcmp(a.div, b.div, sizeof a.div));
    CHECK(b.stat[S_REPLAY] > 240 * (FRAMES - MID - 1));
    /* the slice interpreter without the JIT: the path is not attached; the same machine as the JIT's with it.
     * (dec11: with loose timing off. The open without NDS_OPT_JIT puts back the slice mode of before the suite's
     * first JIT open, 0, noods_core.cpp nds_core_open: run a is exact mode, which never takes loose timing, and with
     * it the JIT run's silent SPU event would sit at another time, mode 2's, in the states) */
    nds_loose = 0;
    nds_cpu_slices = 1; nds_cpu_jit = 0;
    run(&a, 7, 0, NDS_OPT_SPU_SILENT, 1, 0, A_MID, A_END, 0);
    CHECK_EQ_U32(a.stat[S_TRIG], 0);
    nds_cpu_slices = 0;
    run(&b, 7, 0, JIT, 1, 0, B_MID, B_END, 0);
    nds_loose = 1;
    same("slice interpreter", &a, &b, 1);
    CHECK(b.stat[S_REPLAY] > 240 * (FRAMES - 1) - 8);
}
