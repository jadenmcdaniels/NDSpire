/* slice_det: M3c-2 block slices (slices=1) are deterministic, and where a slice ends depends only on the guest code
 * and the emulated times, never on block, batch or cache boundaries (DESIGN 2.1 "Cycles and checks"). Per homebrew
 * ROM (key scripts of tools/speed/scenes.txt), with slices on:
 *   1. the same run twice: every frame of both screens and the mixed PCM identical (and the PCM not silent where
 *      exact mode's is not);
 *   2. a state saved at two pseudo-random frames, loaded into a fresh core, run to the end: every following frame
 *      equal to the uninterrupted run's;
 *   3. a 64-block cache (cacheblocks=64: a flush every few dozen blocks) against the standard one: every frame equal;
 *   4. the quantum matters (the other of 128 / 512 differs from the default somewhere, or the ROM is not
 *      timing-sensitive: reported);
 *   5. dec11 loose timing (core.cpp nds_loose, the calculator's default): the same run twice identical, both states
 *      loaded give the uninterrupted run's frames, the PCM not silent where exact mode's is not.
 * Runs 1-4 are with loose timing off (nds_loose = 0: the exact slice timing, whose last picture is exact mode's).
 * Runs 1-3 use the default quantum (nds_cpu_quantum as the program starts: the one slice mode ships with).
 * Exact mode (slices=0) is left as it was: its runs here must not differ from a run before any slice run.
 * Host; links the CPU=block objects (tests/suites/block_interp/block_interp.mk). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "fe_api.h"
#include "rom_flat.h"
#include "cpu_select.h"
#include "interp.h"
#include "interp_ops.h"

#define ROMS NDSPIRE_TESTROMS_DIR
#define MAXF 2700
/* same_end: slice mode's last frame equals exact mode's (the scene ends on a still picture both reach; stage 2
 * fix-up: spirits_ds and speedtrap went black after their loading screens before it) */
static struct { const char *rom; uint32_t frames; const char *keys; int same_end; } scenes[] = {
    { "rockwrestler.nds", 600, "", 1 },
    { "spirits_ds.nds", 1700, "700-705:a,800-805:a,900-905:a,1000-1005:a,1100-1105:a,1200-1205:a,1300-1305:a,1400-1700:right", 1 },
    /* (not minecraftds: its frames after a state load differ from the uninterrupted run with NooDS's own interpreter
     *  too, frame 302 after a save at 190 - a NooDS state that misses something; FINDINGS Part 14) */
    { "delve.nds", 1000, "200-205:start,300-305:a,400-405:a,500-505:a,600-605:a,700-760:right,760-820:down,820-880:left,880-940:up,940-1000:right", 0 },
    { "speedtrap.nds", 2700, "1450-1460:a,1620-1625:a,1720-1725:a,1820-1825:a,1920-1925:a,2000-2700:a", 1 },
};

/* Stage 2 fix-up regression: in slice mode every check point decodes to its OP_S_* handler, whichever path of
 * interp_decode_one made the record. Before the fix the ARM cond-15 words (BLX label, the HLE IRQ return word 0xFF000000,
 * DLDI) and the Thumb BL/BLX suffixes, BLX reg and SWI returned early and kept their exact-mode handlers: an HLE IRQ
 * return that halted the CPU again (IntrWait) then did not end the slice, the halted ARM9 ran on, and spirits_ds and
 * speedtrap stopped with the ARM9 halted and IME = 0. Exact mode decodes none of them. */
static interp_ctx_t dctx;
static uint16_t dec_op(int slices, int arm7, uint32_t word, uint32_t pc, int thumb)
{
    interp_rec_t x;
    dctx.slices = slices;
    dctx.cpu[arm7].ctx = &dctx;
    dctx.cpu[arm7].arm7 = arm7;
    interp_decode_one(&dctx.cpu[arm7], &x, word, pc, thumb);
    return x.op == OP_COND || x.op == OP_SETPC ? x.op2 : x.op;
}
static void check_decode(void)
{
    static const struct { int arm7, thumb; uint32_t word, pc; uint16_t exact, slice; } t[] = {
        { 0, 0, 0xFA000000u, 0x02000000u, OP_RESERVED, OP_S_RESERVED },     /* BLX label */
        { 0, 0, 0xFF000000u, 0xFFFF0000u, OP_RESERVED, OP_S_RESERVED },     /* HLE IRQ return word */
        { 0, 0, 0xEAFFFFFEu, 0x02000000u, OP_B, OP_S_B },                   /* B . (backward) */
        { 0, 0, 0xEA000004u, 0x02000000u, OP_B, OP_B },                     /* B forward: not a check point */
        { 0, 0, 0xEB000004u, 0x02000000u, OP_BL, OP_S_BL },
        { 0, 0, 0x012FFF1Eu, 0x02000000u, OP_BX, OP_S_BX },                 /* BXEQ lr (OP_COND prefix) */
        { 0, 0, 0xEF000005u, 0x02000000u, OP_SWI, OP_S_SWI },
        { 0, 0, 0xE1A0F00Eu, 0x02000000u, OP_ALU_PC, OP_S_ALU_PC },         /* MOV pc, lr */
        { 0, 0, 0xE8BD8010u, 0x02000000u, OP_LDM_PC, OP_S_LDM_PC },         /* LDMIA sp!, {r4, pc} */
        { 0, 0, 0xE59FF000u, 0x02000000u, OP_LD_PC, OP_S_LD_PC },           /* LDR pc, [pc] */
        { 0, 1, 0xF800u, 0x02000002u, OP_BL_SUFFIX, OP_S_BL_SUFFIX },       /* Thumb BL suffix */
        { 0, 1, 0xE800u, 0x02000002u, OP_BLX_SUFFIX, OP_S_BLX_SUFFIX },     /* Thumb BLX suffix */
        { 0, 1, 0xDF05u, 0x02000000u, OP_SWI, OP_S_SWI },                   /* Thumb SWI */
        { 0, 1, 0x4780u, 0x02000000u, OP_BLX_REG, OP_S_BLX_REG },           /* Thumb BLX r0 */
        { 0, 1, 0x47F8u, 0x02000000u, OP_BLX_REG, OP_S_BLX_REG },           /* Thumb BLX pc (OP_SETPC prefix) */
        { 0, 1, 0x4770u, 0x02000000u, OP_BX, OP_S_BX },                     /* Thumb BX lr */
        { 0, 1, 0xE7FEu, 0x02000000u, OP_B, OP_S_B },                       /* Thumb B . */
        { 0, 1, 0xD0FEu, 0x02000000u, OP_B, OP_S_B },                       /* Thumb BEQ . */
        { 1, 0, 0xFF000000u, 0x00000000u, OP_RESERVED, OP_S_RESERVED },     /* ARM7 HLE IRQ return */
        { 1, 1, 0xF800u, 0x03800002u, OP_BL_SUFFIX, OP_S_BL_SUFFIX },
        { 1, 1, 0xDF04u, 0x03800000u, OP_SWI, OP_S_SWI },
        { 1, 1, 0xE800u, 0x03800002u, OP_NOP, OP_NOP },                     /* BLX suffix is a no-op on the ARM7 */
    };
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        uint16_t e = dec_op(0, t[i].arm7, t[i].word, t[i].pc, t[i].thumb), sl = dec_op(1, t[i].arm7, t[i].word, t[i].pc, t[i].thumb);
        CHECK_EQ_U32(e, t[i].exact);
        CHECK_EQ_U32(sl, t[i].slice);
        if (sl != t[i].slice) printf("  decode %u: ARM%d %s %08x: slice op %u, want %u\n", i, t[i].arm7 ? 7 : 9,
                                     t[i].thumb ? "Thumb" : "ARM", t[i].word, sl, t[i].slice);
    }
}

static uint32_t hashes[MAXF][2], ref[MAXF][2];
static uint32_t audio_h, audio_nz, audio_n;
static uint32_t save_at[2];
static const char *save_path[2];
static struct { uint32_t from, to, key; } kr[32];
static int nkr;

static uint32_t fnv(const void *p, size_t n, uint32_t h)
{
    const uint8_t *b = (const uint8_t *) p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
    return h;
}
static void keys_parse(const char *s)
{
    nkr = 0;
    while (s && *s && nkr < 32) {
        unsigned a, b; char k[16];
        if (sscanf(s, "%u-%u:%15[a-z]", &a, &b, k) != 3) break;
        kr[nkr].from = a; kr[nkr].to = b;
        kr[nkr].key = !strcmp(k, "a") ? NDS_KEY_A : !strcmp(k, "right") ? NDS_KEY_RIGHT : !strcmp(k, "up") ? NDS_KEY_UP :
                      !strcmp(k, "down") ? NDS_KEY_DOWN : !strcmp(k, "left") ? NDS_KEY_LEFT : !strcmp(k, "start") ? NDS_KEY_START : 0;
        nkr++;
        s = strchr(s, ',');
        if (s) s++;
    }
}
static void latch(uint32_t n)
{
    uint32_t keys = 0;
    for (int i = 0; i < nkr; i++) if (n >= kr[i].from && n <= kr[i].to) keys |= kr[i].key;
    nds_core_set_keys(keys);
}
int fe_vblank(const nds_frame_t *f)
{
    uint32_t n = f->frame_no;
    if (n < MAXF) for (int s = 0; s < 2; s++) hashes[n][s] = f->fb[s] ? fnv(f->fb[s], NDS_SCREEN_W * NDS_SCREEN_H * 4, 2166136261u) : 0;
    int16_t buf[2 * 1024];
    uint32_t got;
    while ((got = nds_core_audio_read(buf, 1024))) {
        audio_h = fnv(buf, got * 4, audio_h);
        for (uint32_t i = 0; i < 2 * got; i++) audio_nz += buf[i] != 0;
        audio_n += got;
    }
    for (int k = 0; k < 2; k++) if (save_path[k] && n == save_at[k]) CHECK(nds_core_state_save(save_path[k]) == 0);
    latch(n + 1);
    return 0;
}
/* one run from boot (or from a state) to frames; returns 0 when it ran */
static int run(uint32_t frames, const char *state)
{
    nds_options_t opt = { FE_API_VERSION, NDS_OPT_AUDIO, 0, 0 };
    memset(hashes, 0, sizeof hashes);
    audio_h = 2166136261u; audio_nz = audio_n = 0;
    if (nds_core_open(&opt)) return -1;
    if (state && nds_core_state_load(state)) { nds_core_close(); return -1; }
    latch(nds_core_frame_count());
    uint32_t done = nds_core_run(frames);
    nds_core_close();
    return done == frames ? 0 : -1;
}
static int same(uint32_t from, uint32_t to)
{
    for (uint32_t f = from; f < to; f++) if (hashes[f][0] != ref[f][0] || hashes[f][1] != ref[f][1]) return 0;
    return 1;
}

extern int nds_loose; /* core.cpp: dec11 loose timing (1 by default) */
void suite_run(void)
{
    check_decode();
    nds_cpu_block = 1;
    int loose_default = nds_loose;
    nds_loose = 0;
    uint32_t q_default = nds_cpu_quantum, q_other = q_default == 128 ? 512 : 128;
    printf("  default quantum %u (compared with %u)\n", q_default, q_other);
    for (unsigned i = 0; i < sizeof scenes / sizeof scenes[0]; i++) {
        char path[256];
        snprintf(path, sizeof path, ROMS "%s", scenes[i].rom);
        if (rom_flat_open(path)) { printf("  %s: not found, skipped\n", scenes[i].rom); continue; }
        keys_parse(scenes[i].keys);
        uint32_t F = scenes[i].frames;
        /* exact mode first: the reference the slice runs must not disturb */
        nds_cpu_slices = 0; nds_cpu_cache_blocks = 0;
        CHECK(run(F, 0) == 0);
        uint32_t exact_last = hashes[F - 1][0] ^ hashes[F - 1][1] * 3u, exact_nz = audio_nz;
        uint32_t exact_end[2] = { hashes[F - 1][0], hashes[F - 1][1] };
        /* 1. twice */
        nds_cpu_slices = 1; nds_cpu_quantum = q_default;
        save_at[0] = 100 + (i * 977u) % (F / 3); save_at[1] = F / 2 + (i * 331u) % (F / 4);
        save_path[0] = "build/tests/slice_det_a.state"; save_path[1] = "build/tests/slice_det_b.state";
        CHECK(run(F, 0) == 0);
        memcpy(ref, hashes, sizeof ref);
        uint32_t a_h = audio_h, a_nz = audio_nz, a_n = audio_n;
        save_path[0] = save_path[1] = 0;
        CHECK(run(F, 0) == 0);
        CHECK(same(0, F));
        CHECK_EQ_U32(audio_h, a_h);
        CHECK_EQ_U32(audio_n, a_n);
        CHECK(!exact_nz || a_nz > 0);   /* not silent where exact mode is not (rockwrestler has no sound) */
        int end_ok = !scenes[i].same_end || (ref[F - 1][0] == exact_end[0] && ref[F - 1][1] == exact_end[1]);
        CHECK(end_ok);   /* the scene's last picture as in exact mode (stage 2 fix-up: not a black screen) */
        /* 2. state loads */
        int st_ok = 1;
        for (int k = 0; k < 2; k++) {
            CHECK(run(F, k ? "build/tests/slice_det_b.state" : "build/tests/slice_det_a.state") == 0);
            st_ok &= same(save_at[k] + 1, F);
        }
        CHECK(st_ok);
        /* 3. a 64-block cache */
        nds_cpu_cache_blocks = 64;
        CHECK(run(F, 0) == 0);
        int small_ok = same(0, F);
        CHECK(small_ok);
        nds_cpu_cache_blocks = 0;
        /* 4. the quantum */
        nds_cpu_quantum = q_other;
        CHECK(run(F, 0) == 0);
        int q_same = same(0, F);
        nds_cpu_quantum = q_default;
        /* 5. loose timing: twice the same, the states' frames as the uninterrupted run's */
        nds_loose = 1;
        save_path[0] = "build/tests/slice_det_a.state"; save_path[1] = "build/tests/slice_det_b.state";
        CHECK(run(F, 0) == 0);
        memcpy(ref, hashes, sizeof ref);
        uint32_t l_h = audio_h, l_n = audio_n, l_nz = audio_nz;
        save_path[0] = save_path[1] = 0;
        CHECK(run(F, 0) == 0);
        int loose_ok = same(0, F) && audio_h == l_h && audio_n == l_n;
        CHECK(loose_ok);
        CHECK(!exact_nz || l_nz > 0);
        for (int k = 0; k < 2; k++) {
            CHECK(run(F, k ? "build/tests/slice_det_b.state" : "build/tests/slice_det_a.state") == 0);
            int ok = same(save_at[k] + 1, F);
            CHECK(ok);
            loose_ok &= ok;
        }
        nds_loose = 0;
        /* exact mode afterwards: as before */
        nds_cpu_slices = 0;
        CHECK(run(F, 0) == 0);
        CHECK_EQ_U32(hashes[F - 1][0] ^ hashes[F - 1][1] * 3u, exact_last);
        printf("  %-18s %u frames: twice equal, states at %u/%u %s, 64-block cache %s, audio %u frames %u non-zero, "
               "quantum %u %s, last frame %s; loose timing: twice and states %s (%u non-zero)\n", scenes[i].rom, F,
               save_at[0], save_at[1], st_ok ? "equal" : "DIFFER",
               small_ok ? "equal" : "DIFFERS", a_n, a_nz, q_other, q_same ? "same frames" : "different frames",
               !scenes[i].same_end ? "not compared" : end_ok ? "as exact mode" : "DIFFERS from exact mode",
               loose_ok ? "equal" : "DIFFER", l_nz);
        rom_flat_close();
    }
    nds_cpu_slices = 0;
    nds_loose = loose_default;
}
