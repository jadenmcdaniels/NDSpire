/* jit_halt (dec06 cpucuts item 1; DEVNOTES "Halts in translated code"): the ARM9's wait for interrupt (MCR c7,c0,4 and
 * c7,c8,2) and the ARM7's HLE BIOS halt (SWI 0x06, ARM and Thumb) in translated code (src/core/jit/jit_emit.c
 * emit_halt), run three ways: the JIT with the path off (jitcut without JCUT_HALT: the C case, stub_fallback /
 * jit_c_fallback / jit_sys), with it on (the default) and the slice interpreter (the oracle). Synthetic guests
 * (guest.S: a ROM image made here, booted directly) halt in a loop with a varying stretch of work between halts and the
 * flags set before each one; the halt is the block's last record, or records follow it in its block; the CPU is woken
 * by an interrupt it enters, or (CPSR's I set; on the ARM7 also IME clear) by a request it does not enter, and goes on
 * after the halt; each wake-up's flags and time (a free-running timer) go into a hash, each entry's place and time into
 * a history. Cases: both CPUs halting; one halting with the other spinning (both run: short slices) or halted for
 * good; the first with the sound mixed. Every pair of runs compares both screens of every frame, the PCM, the state
 * file saved in the middle and the one at the end byte for byte, and both CPUs' data words. On ARM the C cases counted
 * show the path ran: with it on, each CPU's C cases are fewer by its halts. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "fe_api.h"
#include "cpu_select.h"
#include "devices.h"
#include "guest_words.h"

uint32_t noods_dbg_read(int arm7, uint32_t address, int size, int tcm);

#define FRAMES 8
#define MID 3
#define DATA9 0x02100000u
#define DATA7 0x02100400u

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
    memcpy(rom, "JITHALT ", 8);
    memcpy(rom + 0x0C, "JHLT", 4);
    put32(0x20, 0x200); put32(0x24, 0x02000000u); put32(0x28, 0x02000000u); put32(0x2C, 4 * n9);
    put32(0x30, 0x1000); put32(0x34, 0x02380000u); put32(0x38, 0x02380000u); put32(0x3C, 4 * n7);
    put32(0x80, sizeof rom); put32(0x84, 0x4000);
    for (uint32_t k = 0; k < n9; k++) put32(0x200 + 4 * k, arm9[k]);
    for (uint32_t k = 0; k < n7; k++) put32(0x1000 + 4 * k, arm7[k]);
}
typedef struct {
    uint32_t hash[FRAMES][2], pcm, pcm_n;
    uint32_t data[2][6];      /* per CPU: hash, halts, -, entries, history, work rounds (words 0, 1, 2, 3, 4, 0x80) */
    uint32_t helpers[2], fallbacks[2];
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
typedef struct { const char *name; const uint32_t *g9; uint32_t n9; const uint32_t *g7; uint32_t n7; int h9, h7; } case_t;
#define W(a) a, (uint32_t) (sizeof a / 4)
static const case_t cases[] = {
    { "both halting", W(halt9), W(halt7), 1, 1 },
    { "arm9 halting, arm7 spinning", W(halt9), W(spin7), 1, 0 },
    { "arm7 halting, arm9 spinning", W(spin9), W(halt7), 0, 1 },
    { "arm9 halting, arm7 halted", W(halt9), W(idle7), 1, 0 },
    { "arm7 halting, arm9 halted", W(idle9), W(halt7), 0, 1 },
};
#define NCASES ((int) (sizeof cases / sizeof cases[0]))

/* one run: the case, the core's flags, jit (0 = the slice interpreter), the path's switch */
static void run(result_t *r, const case_t *c, uint32_t flags, int jit, int on, const char *mid, const char *end)
{
    static const uint32_t words[6] = { 0, 4, 8, 12, 16, 0x80 };
    make_rom(c->g9, c->n9, c->g7, c->n7);
    memset(r, 0, sizeof *r);
    r->pcm = 2166136261u;
    cur = r;
    int s0 = nds_jit_cut;
    /* (the switches directly, never NDS_OPT_JIT: see irq_fast.c) */
    nds_cpu_slices = 1;
    nds_cpu_jit = jit;
    nds_jit_cut = on ? s0 | JCUT_HALT : s0 & ~JCUT_HALT;
    nds_options_t opt = { FE_API_VERSION, flags, 0, 0 };
    if (nds_core_open(&opt)) { CHECK(0); nds_jit_cut = s0; return; }
    r->ok = nds_core_run(MID + 1) == MID + 1;
    CHECK(nds_core_state_save(mid) == 0);
    r->ok = r->ok && nds_core_run(FRAMES) == FRAMES;
    for (int k = 0; k < 6; k++) {
        r->data[0][k] = noods_dbg_read(0, DATA9 + words[k], 4, 0);
        r->data[1][k] = noods_dbg_read(0, DATA7 + words[k], 4, 0);
    }
    nds_jit_info_t ji;
    if (nds_jit_info(&ji) == 0)
        for (int k = 0; k < 2; k++) { r->helpers[k] = ji.helpers[k]; r->fallbacks[k] = ji.fallbacks[k]; }
    CHECK(nds_core_state_save(end) == 0);
    nds_core_close();
    nds_jit_cut = s0;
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
#define ST(t, w) "build/tests/jit_halt_" t "_" w ".state"
/* the two runs are one run */
static void same(const char *name, const char *what, const result_t *a, const result_t *b, const char *am, const char *ae)
{
    int ok = a->ok && b->ok && !memcmp(a->hash, b->hash, sizeof a->hash) && a->pcm == b->pcm && a->pcm_n == b->pcm_n &&
             !memcmp(a->data, b->data, sizeof a->data);
    int fm = files_equal(am, ST("b", "mid")), fe = files_equal(ae, ST("b", "end"));
    if (!ok || !fm || !fe)
        printf("  %s, %s: the runs differ (frames %d, pcm %08x/%08x %u/%u, data %d, state mid %d end %d; hash9 %08x / %08x, "
               "hash7 %08x / %08x)\n", name, what, memcmp(a->hash, b->hash, sizeof a->hash) != 0, a->pcm, b->pcm, a->pcm_n,
               b->pcm_n, memcmp(a->data, b->data, sizeof a->data) != 0, !fm, !fe, a->data[0][0], b->data[0][0], a->data[1][0],
               b->data[1][0]);
    CHECK(ok && fm && fe);
}

void suite_run(void)
{
    static result_t a, b, o;
    nds_cpu_block = 1; nds_cpu_quantum = 0;
    for (int v = 0; v < 2; v++) {   /* 0: the SPU silent; 1: case 1 with the sound mixed */
        uint32_t flags = v ? NDS_OPT_AUDIO : NDS_OPT_SPU_SILENT;
        for (int k = 0; k < NCASES; k++) {
            const case_t *c = &cases[k];
            if (v && k) continue;
            run(&a, c, flags, 1, 0, ST("a", "mid"), ST("a", "end"));
            run(&b, c, flags, 1, 1, ST("b", "mid"), ST("b", "end"));
            run(&o, c, flags, 0, 1, ST("o", "mid"), ST("o", "end"));
            same(c->name, "off / on", &a, &b, ST("a", "mid"), ST("a", "end"));
            same(c->name, "interpreter / on", &o, &b, ST("o", "mid"), ST("o", "end"));
            printf("  case %d (%s%s): ARM9 halts %u entries %u hash %08x; ARM7 halts %u entries %u hash %08x; "
                   "C cases off %u / %u, on %u / %u\n", k + 1, c->name, v ? ", sound" : "", b.data[0][1], b.data[0][3],
                   b.data[0][0], b.data[1][1], b.data[1][3], b.data[1][0], a.helpers[0], a.helpers[1], b.helpers[0],
                   b.helpers[1]);
            /* the guest did what the case is for: halts of all four forms, woken by entries and by requests alone */
            for (int p = 0; p < 2; p++) {
                if (!(p ? c->h7 : c->h9)) continue;
                CHECK(b.data[p][1] > 400);                             /* the halts (about 60 a frame and more) */
                CHECK(b.data[p][3] > b.data[p][1] / 2);                /* the entries */
            }
#ifdef __arm__
            /* translated code under qemu-arm: each halt was a C case with the path off and none with it on (the halts
             * in progress at the end apart; an idle CPU's one halt besides) */
            for (int p = 0; p < 2; p++) {
                uint32_t halts = (p ? c->h7 : c->h9) ? b.data[p][1] : 0, gone = a.helpers[p] - b.helpers[p];
                if (gone < halts || gone > halts + 4) printf("    ARM%d: C cases gone %u, halts %u\n", p ? 7 : 9, gone, halts);
                CHECK(a.helpers[p] >= b.helpers[p] && gone >= halts && gone <= halts + 4);
                CHECK_EQ_U32(b.fallbacks[p], a.fallbacks[p]);
            }
#endif
        }
    }
}
