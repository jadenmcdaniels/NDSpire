/* noods_audio: sound out (FE_API 2) on the NooDS core with the free homebrew ROM delve.nds (plays music from boot).
 *  (a) ring semantics: overflow keeps the newest 8192 frames and drops the oldest, read returns what avail said and
 *      never more than max_frames, nothing is kept without NDS_OPT_AUDIO;
 *  (b) samples per video frame, derived from NooDS's scheduler: the SPU event fires every 512*2 = 1024 cycles of the
 *      33,513,982 Hz clock (spu.cpp runSample, core.cpp:88), a line is 355*6 = 2130 cycles, 263 lines make a frame
 *      of 560,190 cycles, and the core hands the picture over when line 192 starts (gpu.cpp scanline355 case 192), so
 *      frame N (0-based) ends at N*560190 + 192*2130 cycles and by then floor(that / 1024) samples were mixed;
 *  (c) the same run twice gives the same PCM hash; (d) pictures are identical with audio on and off; (e) reset
 *      gives the frames and the PCM of a fresh open, and the battery save bytes survive.
 * The arm build runs fewer frames (qemu without the plugin is slow); the formulas hold for any count. */
#include <stdio.h>
#include <string.h>
#include "check.h"
#include "fe_api.h"
#include "devices.h"
#include "rom_flat.h"

#define ROM NDSPIRE_TESTROMS_DIR "delve.nds"
#ifdef __arm__
#define LONG_FRAMES 150
#define RESET_FRAMES 40
#else
#define LONG_FRAMES 600
#define RESET_FRAMES 120
#endif
#define MAXF 600
#define RING 8192

static uint32_t pic[MAXF];
static uint32_t cum_frames[MAXF];      /* PCM frames drained up to and including video frame i */
static uint32_t pcm_hash_at[MAXF];     /* running FNV-1a over the PCM bytes after video frame i */
static uint32_t pcm_hash, pcm_total;
static int pcm_min, pcm_max;
static int drain_mode;                 /* 0 none, 1 drain every vblank */
static int bad_avail, over_read;
static int16_t *keep;                  /* when set: every drained frame is also copied here */
static uint32_t keep_cap;
static int16_t chunk[2048 * 2];

static uint32_t fnv(const uint32_t *p, uint32_t h)
{
    for (int i = 0; i < NDS_SCREEN_W * NDS_SCREEN_H; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

static uint32_t keys_for(uint32_t f)
{
    if (f >= 20 && f <= 22) return NDS_KEY_A;
    if (f >= 100 && f <= 102) return NDS_KEY_DOWN;
    if (f >= 110 && f <= 112) return NDS_KEY_A;
    if (f >= 200 && f <= 202) return NDS_KEY_B;
    if (f >= 300 && f <= 360) return NDS_KEY_RIGHT;
    return 0;
}

int fe_vblank(const nds_frame_t *f)
{
    uint32_t n = f->frame_no;
    pic[n] = fnv(f->fb[1], fnv(f->fb[0], 2166136261u));
    if (drain_mode) {
        uint32_t want = nds_core_audio_avail(), got = 0, r;
        while ((r = nds_core_audio_read(chunk, 2048)) != 0) {
            if (r > 2048) over_read++;
            for (uint32_t i = 0; i < r * 2; i++) {
                int v = chunk[i];
                if (v < pcm_min) pcm_min = v;
                if (v > pcm_max) pcm_max = v;
                pcm_hash = (pcm_hash ^ (uint8_t) v) * 16777619u;
                pcm_hash = (pcm_hash ^ (uint8_t) (v >> 8)) * 16777619u;
            }
            if (keep && pcm_total + r <= keep_cap) memcpy(keep + (size_t) pcm_total * 2, chunk, (size_t) r * 4);
            pcm_total += r;
            got += r;
        }
        if (got != want) bad_avail++;
        if (nds_core_audio_avail() != 0) bad_avail++;
    }
    cum_frames[n] = pcm_total;
    pcm_hash_at[n] = pcm_hash;
    nds_core_set_keys(keys_for(n + 1));
    return 0;
}

static void clear_pcm(void)
{
    pcm_hash = 2166136261u;
    pcm_total = 0;
    pcm_min = 32767;
    pcm_max = -32768;
    bad_avail = over_read = 0;
}

/* One run from power-on: returns 0 when everything opened */
static int run(uint32_t flags, int drain, uint32_t frames)
{
    nds_options_t opt = { FE_API_VERSION, flags, 0, 0 };
    drain_mode = drain;
    clear_pcm();
    if (nds_core_open(&opt)) return -1;
    nds_core_set_keys(keys_for(0));
    nds_core_run(frames);
    return 0;
}

static uint32_t expect_samples(uint32_t video_frame)   /* mixed by the time frame `video_frame` (0-based) is handed over */
{
    return (uint32_t) (((uint64_t) video_frame * 560190u + 192u * 355u * 6u) / 1024u);
}

void suite_run(void)
{
    static uint32_t picA[MAXF], picC[MAXF];
    static uint32_t cumA[MAXF], hashA[MAXF];
    uint32_t hashRun1, hashRun2, totalRun1, totalRun2;
    int16_t small[16];

    CHECK(rom_flat_open(ROM) == 0);
    /* no core: nothing to read */
    CHECK_EQ_U32(nds_core_audio_avail(), 0);
    CHECK_EQ_U32(nds_core_audio_read(small, 16), 0);

    /* (a) ring semantics. Reference: 30 frames drained at every vblank, copied out */
    enum { REF_FRAMES = 30, REF_CAP = 20000 };
    static int16_t ref[REF_CAP * 2], got[RING * 2];
    keep = ref;
    keep_cap = REF_CAP;
    CHECK(run(NDS_OPT_AUDIO, 1, REF_FRAMES) == 0);
    keep = NULL;
    uint32_t ref_total = pcm_total;
    CHECK(ref_total > RING + 4000 && ref_total < REF_CAP);
    CHECK_EQ_U32(bad_avail, 0);
    CHECK_EQ_U32(over_read, 0);
    nds_core_close();
    /* the same run, never drained: the ring is full and holds the newest 8192 frames */
    CHECK(run(NDS_OPT_AUDIO, 0, REF_FRAMES) == 0);
    CHECK_EQ_U32(nds_core_audio_avail(), RING);
    CHECK_EQ_U32(nds_core_audio_read(got, 0), 0);
    CHECK_EQ_U32(nds_core_audio_avail(), RING);
    CHECK_EQ_U32(nds_core_audio_read(got, 100), 100);          /* never more than asked */
    CHECK_EQ_U32(nds_core_audio_avail(), RING - 100);
    CHECK_EQ_U32(nds_core_audio_read(got + 200, 20000), RING - 100);   /* asks for more than is there: gets avail */
    CHECK_EQ_U32(nds_core_audio_avail(), 0);
    CHECK_EQ_U32(nds_core_audio_read(got, 10), 0);
    CHECK_MEM(got, ref + (size_t) (ref_total - RING) * 2, (size_t) RING * 4);  /* oldest dropped, order kept */
    /* more frames after a partial read: avail counts up again from what is left */
    nds_core_run(REF_FRAMES + 1);
    uint32_t one = nds_core_audio_avail();
    CHECK(one >= 547 && one <= 548);
    nds_core_close();
    /* without the flag nothing is kept */
    CHECK(run(0, 0, 20) == 0);
    CHECK_EQ_U32(nds_core_audio_avail(), 0);
    CHECK_EQ_U32(nds_core_audio_read(got, 100), 0);
    nds_core_close();

    /* (b) run A: audio on, drained every frame, LONG_FRAMES frames */
    CHECK(run(NDS_OPT_AUDIO, 1, LONG_FRAMES) == 0);
    CHECK_EQ_U32(nds_core_frame_count(), LONG_FRAMES);
    CHECK_EQ_U32(bad_avail, 0);
    CHECK_EQ_U32(over_read, 0);
    uint32_t want = expect_samples(LONG_FRAMES - 1);
    CHECK(pcm_total + 1 >= want && pcm_total <= want + 1);
    CHECK_EQ_U32(pcm_total, want);
    int per_frame_ok = 1;
    for (uint32_t i = 1; i < LONG_FRAMES; i++) {
        uint32_t d = cum_frames[i] - cum_frames[i - 1];
        if (d != 547 && d != 548) per_frame_ok = 0;
    }
    CHECK(per_frame_ok);
    CHECK(cum_frames[0] >= 399 && cum_frames[0] <= 400);
    /* sound, not silence: the output swings (a constant or 0 would be p2p 0) */
    CHECK(pcm_max - pcm_min > 2000);
    memcpy(picA, pic, sizeof picA);
    memcpy(cumA, cum_frames, sizeof cumA);
    memcpy(hashA, pcm_hash_at, sizeof hashA);
    hashRun1 = pcm_hash;
    totalRun1 = pcm_total;
    int distinct = 0;
    for (uint32_t i = 1; i < LONG_FRAMES; i++) distinct += picA[i] != picA[i - 1];
    CHECK(distinct >= 2);
    nds_core_close();

    /* (c) determinism */
    CHECK(run(NDS_OPT_AUDIO, 1, LONG_FRAMES) == 0);
    hashRun2 = pcm_hash;
    totalRun2 = pcm_total;
    CHECK_EQ_U32(hashRun1, hashRun2);
    CHECK_EQ_U32(totalRun1, totalRun2);
    CHECK(memcmp(picA, pic, sizeof picA) == 0);
    nds_core_close();

    /* (d) pictures with audio off */
    CHECK(run(0, 0, LONG_FRAMES) == 0);
    memcpy(picC, pic, sizeof picC);
    CHECK_MEM(picA, picC, (size_t) LONG_FRAMES * 4);
    nds_core_close();

    /* (e) reset: frames and PCM of a fresh open, battery save kept. Run past the reset point first (keys, music),
     * put a known 8 KB save in, reset, run RESET_FRAMES frames. */
    static uint8_t sav[8192], sav2[8192];
    for (int i = 0; i < 8192; i++) sav[i] = (uint8_t) (i * 7 + (i >> 8));
    FILE *f = fopen("build/tests/noods_audio_in.sav", "wb");
    CHECK(f != NULL);
    if (f) { fwrite(sav, 1, sizeof sav, f); fclose(f); }
    CHECK(run(NDS_OPT_AUDIO, 1, LONG_FRAMES / 2 + 10) == 0);
    CHECK_EQ_U32(nds_core_backup_load("build/tests/noods_audio_in.sav"), 0);
    int dirty_before = nds_core_backup_dirty();
    CHECK_EQ_U32(dirty_before, 0);   /* a loaded save is clean */
    CHECK(nds_core_audio_avail() == 0);
    CHECK_EQ_U32(nds_core_reset(), 0);
    CHECK_EQ_U32(nds_core_frame_count(), 0);
    CHECK_EQ_U32(nds_core_audio_avail(), 0);   /* the ring starts empty */
    CHECK_EQ_U32(nds_core_backup_dirty(), dirty_before);
    clear_pcm();
    nds_core_set_keys(keys_for(0));
    CHECK_EQ_U32(nds_core_run(RESET_FRAMES), RESET_FRAMES);
    CHECK_MEM(pic, picA, (size_t) RESET_FRAMES * 4);
    CHECK_EQ_U32(pcm_total, cumA[RESET_FRAMES - 1]);
    CHECK_EQ_U32(pcm_hash, hashA[RESET_FRAMES - 1]);
    CHECK_EQ_U32(bad_avail, 0);
    CHECK_EQ_U32(nds_core_backup_flush("build/tests/noods_audio_out.sav"), 0);
    memset(sav2, 0, sizeof sav2);
    f = fopen("build/tests/noods_audio_out.sav", "rb");
    CHECK(f != NULL);
    if (f) { CHECK_EQ_U32(fread(sav2, 1, sizeof sav2, f), sizeof sav2); fclose(f); }
    CHECK_MEM(sav, sav2, sizeof sav);
    /* a second reset keeps running too (and the options: audio is still on) */
    CHECK_EQ_U32(nds_core_reset(), 0);
    nds_core_set_keys(keys_for(0));
    nds_core_run(5);
    CHECK(nds_core_audio_avail() > 0 || pcm_total > cumA[RESET_FRAMES - 1]);
    nds_core_close();
    CHECK_EQ_U32(nds_core_reset(), -1);   /* nothing open */
    rom_flat_close();
}
