/* irq_fast (dec05 irq; DEVNOTES "Interrupts and hand-offs in translated code"): interrupts taken by a running CPU,
 * the interrupt pending at an HLE BIOS return, and the exit behind a store that starts a DMA, each run three ways:
 * the JIT with the lane's switches off (jitx 1048575), the JIT with them on (the default), and the slice interpreter
 * (the oracle). Synthetic guests (guest.S: a ROM image made here, booted directly); the handler acknowledges one request
 * an entry and mixes where (the interrupted CPSR, the return address) and when (a free-running timer's counter, the
 * thread's loop count) it was entered into a data word, so an entry one guest instruction or one cycle off shows in
 * the data, the frames' state files or both. Cases (the CPU under test first):
 *    1 arm           ARM9, an ARM loop in system mode; H-blank, timer 0 and timer 1 4 cycles apart; the ARM7 halted
 *    2 thumb         ARM9, a Thumb loop in supervisor mode
 *    3 enable        ARM9, IME / IE / CPSR's I turned off and on around work, IF written by the thread
 *    4 dma           ARM9, an immediate DMA with an end interrupt started in a loop (the transfer's event at + 1)
 *    5 user          ARM9, user mode and a BIOS call
 *    6 halt          ARM9, spinning and halting by turns (the entries from halt are the general path's / the replay's)
 *    7-11 modes      case 1 in FIQ, IRQ, supervisor, abort and undefined mode with I clear
 *   12 both          case 1 with the ARM7 spinning (both CPUs run: nothing is entered at the return)
 *   13 dma both      case 4 with the ARM7 spinning
 *   14-16 arm7       the ARM7 running cases 1, 3 and 6, the ARM9 halted
 *   17 arm7 both     the ARM7 running case 1, the ARM9 spinning
 *   18 frame         case 1 with the IRQ stack in main RAM, an H-blank DMA writing a word of the interrupt frame and
 *                    entries back to back: a transfer's event due by a return's end writes what the entry overwrites,
 *                    an event that does not commute with the entry (the head-time condition of the entry at a return)
 *   19 stacks        (dec05 irq2) case 1 with the IRQ stack moved by the handler from entry to entry: a frame across
 *                    two 16 KB pages, in main RAM, in the DTCM, on the code's page (slow for stores): the entry leaf
 *                    (jit_hle_irq_enter) takes the second and third and declines the others (the general entry then)
 * and cases 1 and 4 again with the sound mixed (the SPU's events in the queue).
 * Every pair of runs compares both screens of every frame, the PCM, the state file saved in the middle and the one at
 * the end byte for byte, and 64 data words. On ARM the paths' counters say they ran (and did not, where they must not). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "fe_api.h"
#include "cpu_select.h"
#include "jit.h"
#include "guest_words.h"

uint32_t noods_dbg_read(int arm7, uint32_t address, int size, int tcm);

#define FRAMES 6
#define MID 2
#define OFF 1048575            /* jitx with the lane's switches clear */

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
    memcpy(rom, "IRQFAST ", 8);
    memcpy(rom + 0x0C, "IRQF", 4);
    put32(0x20, 0x200); put32(0x24, 0x02000000u); put32(0x28, 0x02000000u); put32(0x2C, 4 * n9);
    put32(0x30, 0x800); put32(0x34, 0x02380000u); put32(0x38, 0x02380000u); put32(0x3C, 4 * n7);
    put32(0x80, sizeof rom); put32(0x84, 0x4000);
    for (uint32_t k = 0; k < n9; k++) put32(0x200 + 4 * k, arm9[k]);
    for (uint32_t k = 0; k < n7; k++) put32(0x800 + 4 * k, arm7[k]);
}
typedef struct {
    uint32_t hash[FRAMES][2], pcm, pcm_n;
    uint32_t data[64];
    uint64_t tot[7];        /* jit_totals deltas: per CPU hit links, chained, by the stub's call; the events counted (memo_ev) */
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
typedef struct { const char *name; const uint32_t *g9; uint32_t n9; const uint32_t *g7; uint32_t n7; uint32_t data; int cpu, both; } case_t;
#define W(a) a, (uint32_t) (sizeof a / 4)
static const case_t cases[] = {
    { "arm", W(guest9_1), W(other7_halt), 0x02100000u, 0, 0 },
    { "thumb", W(guest9_2), W(other7_halt), 0x02100000u, 0, 0 },
    { "enable", W(guest9_3), W(other7_halt), 0x02100000u, 0, 0 },
    { "dma", W(guest9_4), W(other7_halt), 0x02100000u, 0, 0 },
    { "user", W(guest9_5), W(other7_halt), 0x02100000u, 0, 0 },
    { "halt", W(guest9_6), W(other7_halt), 0x02100000u, 0, 0 },
    { "fiq mode", W(guest9_1_0x11), W(other7_halt), 0x02100000u, 0, 0 },
    { "irq mode", W(guest9_1_0x12), W(other7_halt), 0x02100000u, 0, 0 },
    { "svc mode", W(guest9_1_0x13), W(other7_halt), 0x02100000u, 0, 0 },
    { "abt mode", W(guest9_1_0x17), W(other7_halt), 0x02100000u, 0, 0 },
    { "und mode", W(guest9_1_0x1B), W(other7_halt), 0x02100000u, 0, 0 },
    { "both", W(guest9_1), W(other7_spin), 0x02100000u, 0, 1 },
    { "dma both", W(guest9_4), W(other7_spin), 0x02100000u, 0, 1 },
    { "arm7", W(other9_halt), W(guest7_1), 0x02100400u, 1, 0 },
    { "arm7 enable", W(other9_halt), W(guest7_3), 0x02100400u, 1, 0 },
    { "arm7 halt", W(other9_halt), W(guest7_6), 0x02100400u, 1, 0 },
    { "arm7 both", W(other9_spin), W(guest7_1), 0x02100400u, 1, 1 },
    { "frame", W(guest9_7), W(other7_halt), 0x02100000u, 0, 0 },
    { "stacks", W(guest9_8), W(other7_halt), 0x02100000u, 0, 0 },
};
#define NCASES ((int) (sizeof cases / sizeof cases[0]))

/* one run: the case, the core's flags, the JIT's switches (0 = the slice interpreter) */
static void run(result_t *r, const case_t *c, uint32_t flags, int jitx, const char *mid, const char *end)
{
    uint64_t t0[7];
    make_rom(c->g9, c->n9, c->g7, c->n7);
    memset(r, 0, sizeof *r);
    r->pcm = 2166136261u;
    cur = r;
    int x0 = nds_jit_x;
    /* (the switches directly, never NDS_OPT_JIT: an open without the flag after one with it puts nds_cpu_slices back
     * to what it was before, noods_core.cpp, and the oracle would not be the slice interpreter) */
    nds_cpu_slices = 1;
    nds_cpu_jit = jitx != 0;
    if (jitx) nds_jit_x = jitx;
    for (int k = 0; k < 7; k++) t0[k] = jit_totals()[11 + k];
    nds_options_t opt = { FE_API_VERSION, flags, 0, 0 };
    if (nds_core_open(&opt)) { CHECK(0); nds_jit_x = x0; return; }
    r->ok = nds_core_run(MID + 1) == MID + 1;
    CHECK(nds_core_state_save(mid) == 0);
    r->ok = r->ok && nds_core_run(FRAMES) == FRAMES;
    for (int k = 0; k < 64; k++) r->data[k] = noods_dbg_read(0, c->data + 4 * (uint32_t) k, 4, 0);
    CHECK(nds_core_state_save(end) == 0);
    nds_core_close();
    for (int k = 0; k < 7; k++) r->tot[k] = jit_totals()[11 + k] - t0[k];
    nds_jit_x = x0;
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
#define ST(t, w) "build/tests/irq_fast_" t "_" w ".state"
/* the two runs are one run */
static void same(const char *name, const char *what, const result_t *a, const result_t *b, const char *am, const char *ae)
{
    int ok = a->ok && b->ok && !memcmp(a->hash, b->hash, sizeof a->hash) && a->pcm == b->pcm && a->pcm_n == b->pcm_n &&
             !memcmp(a->data, b->data, sizeof a->data);
    int fm = files_equal(am, ST("b", "mid")), fe = files_equal(ae, ST("b", "end"));
    if (!ok || !fm || !fe)
        printf("  %s, %s: the runs differ (frames %d, pcm %08x/%08x %u/%u, data %d, state mid %d end %d; history %08x / %08x)\n", name, what,
               memcmp(a->hash, b->hash, sizeof a->hash) != 0, a->pcm, b->pcm, a->pcm_n, b->pcm_n,
               memcmp(a->data, b->data, sizeof a->data) != 0, !fm, !fe, a->data[15], b->data[15]);
    CHECK(ok && fm && fe);
}

void suite_run(void)
{
    static result_t a, b, o;
    nds_cpu_block = 1; nds_cpu_quantum = 0;
    for (int v = 0; v < 2; v++) {   /* 0: the SPU silent; 1: cases 1 and 4 with the sound mixed */
        uint32_t flags = v ? NDS_OPT_AUDIO : NDS_OPT_SPU_SILENT;
        for (int k = 0; k < NCASES; k++) {
            const case_t *c = &cases[k];
            if (v && k != 0 && k != 3) continue;
            run(&a, c, flags, OFF, ST("a", "mid"), ST("a", "end"));
            run(&b, c, flags, nds_jit_x, ST("b", "mid"), ST("b", "end"));
            run(&o, c, flags, 0, ST("o", "mid"), ST("o", "end"));
            same(c->name, "off / on", &a, &b, ST("a", "mid"), ST("a", "end"));
            same(c->name, "interpreter / on", &o, &b, ST("o", "mid"), ST("o", "end"));
            const uint64_t *t = b.tot + 3 * c->cpu;
            printf("  case %d (%s%s): entries by source h-blank %u timer0 %u timer1 %u dma3 %u, thread %u, history %08x; "
                   "hit links %u chained %u by the stub %u\n", k + 1, c->name, v ? ", sound" : "", b.data[17], b.data[19], b.data[20], b.data[27],
                   b.data[32], b.data[15], (unsigned) t[0], (unsigned) t[1], (unsigned) t[2]);
            /* the guest did what the case is for */
            if (k == 17) {                                             /* a transfer's word came back as the thread's r12 */
                printf("    entries %u, the last saved r12 %u\n", b.data[50], b.data[49]);
                CHECK(b.data[50] > 10000 && b.data[49] > 1000 && b.data[49] < b.data[50]);
            }
            if (k == 18) {                                             /* the frames were where the case puts them */
                uint32_t all = b.data[17] + b.data[19] + b.data[20];
                printf("    entries %u (handler %u), at a return or an event %u\n", all, b.data[50], (unsigned) (t[1] + t[2]));
                CHECK_EQ_U32(b.data[50], all + b.data[16]);           /* (16: an entry with nothing pending) */
#ifdef __arm__
                CHECK(t[1] + t[2] > all / 4 && t[1] + t[2] < all * 3 / 4);   /* about half declined (the general entry) */
#endif
            }
            CHECK(b.data[32] > 1000);                                  /* the thread ran */
            CHECK(b.data[19] > 100 * (FRAMES - 1));                    /* timer 0's interrupts (about 550 a frame) */
            if (!c->cpu) CHECK(b.data[17] > 200 * (FRAMES - 1));       /* the H-blank interrupts */
            if (k == 3 || k == 12) CHECK(b.data[27] > 1000); else CHECK(b.data[20] > 100 * (FRAMES - 1));   /* DMA 3's / timer 1's */
            for (int q = 0; q < 6; q++) CHECK_EQ_U32((uint32_t) a.tot[q], 0);   /* off: none of the paths */
            /* the replay's event count (irq_memo.h "In a row": every interrupt delivery is counted): an entry made at
             * an HLE return counts as the event it replaces, so the paths on and off count the same */
            CHECK(a.tot[6] > 1000);
            CHECK_EQ_U32((uint32_t) b.tot[6], (uint32_t) a.tot[6]);
#ifdef __arm__
            /* the paths ran (translated code under qemu-arm) */
            if (k == 5 || k == 15) continue;                           /* (halting by turns: whatever comes) */
            if (k == 6) { CHECK_EQ_U32((uint32_t) (t[1] + t[2]), 0); continue; }   /* FIQ's bank: the general entry always */
            CHECK(t[2] > 100);                                         /* entered at their event by the stub's call */
            if (c->both) CHECK_EQ_U32((uint32_t) t[1], 0);             /* both CPUs running: never at the return */
            else if (k != 2 && k != 14) CHECK(t[1] > 100);             /* alone: the second request at the return */
            if (k == 3) CHECK(t[0] >= 1);                              /* the exit behind the DMA's store is linked */
#endif
        }
    }
}
