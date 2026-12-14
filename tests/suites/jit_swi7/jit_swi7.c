/* jit_swi7 (dec05 arm7; DEVNOTES "The ARM7's table SWIs in translated code"): the ARM7's HLE BIOS calls SWI 0x1B
 * (GetPitchTable) and 0x1C (GetVolumeTable), translated as a table read (src/core/jit/jit_emit.c emit_swi7), run
 * three ways: the JIT with the path off (jitswi7=0: the C case, stub_fallback / jit_sys / HleBios), with it on (the
 * default) and the slice interpreter (the oracle). A synthetic guest (guest.S: a ROM image made here, booted
 * directly) calls both in ARM and in Thumb state with r0 on and around the tables' ends, far past them and sweeping
 * them, the flags set before each call, and mixes every result, the flags after it and a free-running timer's count
 * into a hash, while timer 1 interrupts it; so a value, a flag, a cycle or an interrupt entry off shows in the hash,
 * the frames or the state files. Cases: the ARM9 halted (the ARM7 runs to each event), the ARM9 spinning (both run:
 * short slices, slice ends at the calls' check points), and the first with the sound mixed.
 * Every pair of runs compares both screens of every frame, the PCM, the state file saved in the middle and the one at
 * the end byte for byte, and the data words. On ARM the C cases counted show that the path ran: with it on, the ARM7's
 * C cases are fewer by exactly the calls whose r0 is inside the table (the others keep the C case). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "fe_api.h"
#include "devices.h"
#include "cpu_select.h"
#include "guest_words.h"

uint32_t noods_dbg_read(int arm7, uint32_t address, int size, int tcm);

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
    memcpy(rom, "JITSWI7 ", 8);
    memcpy(rom + 0x0C, "JSW7", 4);
    put32(0x20, 0x200); put32(0x24, 0x02000000u); put32(0x28, 0x02000000u); put32(0x2C, 4 * n9);
    put32(0x30, 0x800); put32(0x34, 0x02380000u); put32(0x38, 0x02380000u); put32(0x3C, 4 * n7);
    put32(0x80, sizeof rom); put32(0x84, 0x4000);
    for (uint32_t k = 0; k < n9; k++) put32(0x200 + 4 * k, arm9[k]);
    for (uint32_t k = 0; k < n7; k++) put32(0x800 + 4 * k, arm7[k]);
}
typedef struct {
    uint32_t hash[FRAMES][2], pcm, pcm_n;
    uint32_t data[8];
    uint32_t helpers7, fallbacks7;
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

/* one run: the case, the core's flags, jit (0 = the slice interpreter), the path's switch */
static void run(result_t *r, const case_t *c, uint32_t flags, int jit, int swi7, const char *mid, const char *end)
{
    make_rom(c->g9, c->n9, guest7, (uint32_t) (sizeof guest7 / 4));
    memset(r, 0, sizeof *r);
    r->pcm = 2166136261u;
    cur = r;
    int s0 = nds_jit_swi7;
    /* (the switches directly, never NDS_OPT_JIT: see irq_fast.c) */
    nds_cpu_slices = 1;
    nds_cpu_jit = jit;
    nds_jit_swi7 = swi7;
    nds_options_t opt = { FE_API_VERSION, flags, 0, 0 };
    if (nds_core_open(&opt)) { CHECK(0); nds_jit_swi7 = s0; return; }
    r->ok = nds_core_run(MID + 1) == MID + 1;
    CHECK(nds_core_state_save(mid) == 0);
    r->ok = r->ok && nds_core_run(FRAMES) == FRAMES;
    for (int k = 0; k < 8; k++) r->data[k] = noods_dbg_read(0, DATA + 4 * (uint32_t) k, 4, 0);
    nds_jit_info_t ji;
    if (nds_jit_info(&ji) == 0) { r->helpers7 = ji.helpers[1]; r->fallbacks7 = ji.fallbacks[1]; }
    CHECK(nds_core_state_save(end) == 0);
    nds_core_close();
    nds_jit_swi7 = s0;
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
#define ST(t, w) "build/tests/jit_swi7_" t "_" w ".state"
/* the two runs are one run */
static void same(const char *name, const char *what, const result_t *a, const result_t *b, const char *am, const char *ae)
{
    int ok = a->ok && b->ok && !memcmp(a->hash, b->hash, sizeof a->hash) && a->pcm == b->pcm && a->pcm_n == b->pcm_n &&
             !memcmp(a->data, b->data, sizeof a->data);
    int fm = files_equal(am, ST("b", "mid")), fe = files_equal(ae, ST("b", "end"));
    if (!ok || !fm || !fe)
        printf("  %s, %s: the runs differ (frames %d, pcm %08x/%08x %u/%u, data %d, state mid %d end %d; hash %08x / %08x)\n", name,
               what, memcmp(a->hash, b->hash, sizeof a->hash) != 0, a->pcm, b->pcm, a->pcm_n, b->pcm_n,
               memcmp(a->data, b->data, sizeof a->data) != 0, !fm, !fe, a->data[0], b->data[0]);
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
            uint32_t calls = 4 * b.data[1], inside = b.data[2];
            printf("  case %d (%s%s): iterations %u, calls %u, inside a table %u, interrupt entries %u, hash %08x; "
                   "ARM7 C cases off %u on %u\n", k + 1, c->name, v ? ", sound" : "", b.data[1], calls, inside, b.data[3],
                   b.data[0], a.helpers7, b.helpers7);
            /* the guest did what the case is for */
            CHECK(b.data[1] > 2000);                                   /* the loop ran */
            CHECK(inside > calls / 2 && inside < calls);               /* both kinds of r0 */
            CHECK(b.data[3] > 100 * (FRAMES - 1));                     /* timer 1's entries (about 560 a frame) */
#ifdef __arm__
            /* translated code under qemu-arm: the path ran for every call inside a table and for no other. The C cases
             * counted since the open (the guest's own msr cpsr_c and the calls out of range besides) */
            CHECK(a.helpers7 > b.helpers7);
            uint32_t gone = a.helpers7 - b.helpers7;
            if (gone < inside || gone > inside + 4) printf("    C cases gone %u, calls inside %u\n", gone, inside);
            CHECK(gone >= inside && gone <= inside + 4);   /* (+ the calls of the iteration in progress at the end) */
            CHECK_EQ_U32(b.fallbacks7, a.fallbacks7);
#endif
        }
    }
}
