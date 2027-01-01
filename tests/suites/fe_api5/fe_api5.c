/* fe_api5: FE_API 5 (branch fe/usbdrive) on traffic_escape.nds (free homebrew, read in place; the ROM streamed
 * through this file's rom_read so the game reads the cartridge during play):
 *   - nds_core_state_save_fp writes the bytes nds_core_state_save writes (the same frame);
 *   - a state loaded with nds_core_state_load_fp runs the same frames as one loaded by path;
 *   - nds_core_backup_flush_fp / _load_fp: the path forms' bytes; a load of a wrong size refused;
 *   - a state cut part-way (review-usbdrive2 N2): -2 by stream and by path, the core runs nothing until a reset or a
 *     whole load;
 *   - nds_core_request_stop from inside a ROM read: nds_core_run returns without handing that frame over, and a
 *     next nds_core_run goes on;
 *   - geom3 (review-usbdrive3 R9): with spuev=16 (slice mode's SPU event every 16 samples) a state by stream first,
 *     then by path at the same frame: the same bytes (the stream form mixes the samples due first, as the path form). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "fe_api.h"
#include "devices.h"
#include "../../../src/core/cpu/cpu_select.h"   /* (the lockstep test mode, its counters) */

#define ROM NDSPIRE_TESTROMS_DIR "traffic_escape.nds"
#define D "build/tests/fe_api5"
static uint8_t *rom;
static uint32_t romn, reads, stop_at_read, vblanks;
static int save_at = -1, save_rc[2] = { 1, 1 }, stream_first;
extern uint32_t nds_spu_events;   /* spu.cpp: ev1 spuev=N */
static uint32_t hashes[600];

uint32_t rom_size(void) { return romn; }
int32_t rom_read(uint32_t off, void *dst, uint32_t len)
{
    reads++;
    if (stop_at_read && reads == stop_at_read) nds_core_request_stop();
    if (off >= romn) return 0;
    if (len > romn - off) len = romn - off;
    memcpy(dst, rom + off, len);
    return (int32_t) len;
}

static uint32_t fnv(const uint32_t *p, uint32_t h)
{
    for (int i = 0; p && i < NDS_SCREEN_W * NDS_SCREEN_H; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}
int fe_vblank(const nds_frame_t *f)
{
    vblanks++;
    if (f->frame_no < 600) hashes[f->frame_no] = fnv(f->fb[1], fnv(f->fb[0], 2166136261u));
    nds_core_set_keys(f->frame_no >= 60 && f->frame_no < 64 ? NDS_KEY_START : f->frame_no % 50 < 3 ? NDS_KEY_A : 0);
    if ((int) f->frame_no == save_at) {
        if (!stream_first) save_rc[0] = nds_core_state_save(D "/path.st");
        FILE *s = fopen(D "/fp.st", "wb");
        save_rc[1] = s ? nds_core_state_save_fp(s) : -9;
        if (s && fclose(s)) save_rc[1] = -8;
        if (stream_first) save_rc[0] = nds_core_state_save(D "/path.st");
    }
    return 0;
}
static int same_file(const char *a, const char *b, long *n)
{
    FILE *x = fopen(a, "rb"), *y = fopen(b, "rb");
    int same = x && y;
    long k = 0;
    for (int c; same && (c = fgetc(x)) != EOF; k++) same = c == fgetc(y);
    if (same && y && fgetc(y) != EOF) same = 0;
    if (x) fclose(x);
    if (y) fclose(y);
    *n = k;
    return same;
}
static int32_t save_8k(const uint8_t *h, uint32_t n) { (void) h; (void) n; return 8192; }
static int32_t save_unknown(const uint8_t *h, uint32_t n) { (void) h; (void) n; return -1; }
int fe_api5_test_spi_autodetect(void);

static int write_buf(const char *path, const void *buf, size_t len)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int ok = (len == 0 || fwrite(buf, 1, len, f) == len);
    ok = (fclose(f) == 0) && ok;
    return ok ? 0 : -1;
}

static long read_buf(const char *path, uint8_t *dst, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || (size_t) n > cap || (n > 0 && fread(dst, 1, (size_t) n, f) != (size_t) n)) { fclose(f); return -1; }
    fclose(f);
    return n;
}

/* FE_API 9: the frontend's switches reach the core's (gpu_3d.cpp, irq_memo_glue.h, snd_hle.cpp, interp.c) */
extern int nds_dlcache, nds_dlcull, nds_gx32, nds_dlcoal, nds_dlwatch, nds_memo_x, nds_snd_hle, nds_spu_ring_fail;
extern void *(*interp_calloc_hook)(size_t n, size_t size);
uint32_t nds_snd_hle_why(uint32_t out[4]);
static void *no_calloc(size_t n, size_t size) { (void) n; (void) size; return NULL; }
static void switches(void)
{
    int *const sw[] = { &nds_dlcache, &nds_dlcull, &nds_gx32, &nds_dlcoal, &nds_dlwatch, &nds_memo_x };
    int was[6], driver = nds_core_sound_driver();
    for (int i = 0; i < 6; i++) was[i] = *sw[i];
    for (int i = 0; i < 6; i++) CHECK_EQ_U32(was[i], i == 5 ? 7 : 1);   /* (what a core starts with is what 1 asks for) */
    nds_core_set_speedups(0);
    for (int i = 0; i < 6; i++) CHECK_EQ_U32(*sw[i], 0);
    nds_core_set_speedups(1);
    for (int i = 0; i < 6; i++) CHECK_EQ_U32(*sw[i], was[i]);
    for (int m = 0; m <= 3; m++) {
        nds_core_set_sound_driver(m);
        CHECK_EQ_U32(nds_snd_hle, m);
        CHECK_EQ_U32(nds_core_sound_driver(), m);
    }
    nds_core_set_sound_driver(driver);
    uint32_t a[4], b[4];
    CHECK_EQ_U32(nds_core_sound_driver_why(a), nds_snd_hle_why(b));
    CHECK_MEM(a, b, sizeof a);
    CHECK_EQ_U32(nds_core_test_no_memory(no_calloc, 1), 0);
    CHECK(interp_calloc_hook == no_calloc && nds_spu_ring_fail == 1);
    CHECK_EQ_U32(nds_core_test_no_memory(NULL, 0), 0);
    CHECK(!interp_calloc_hook && !nds_spu_ring_fail);
}

void suite_run(void)
{
    switches();
    static uint32_t first[600];
    long n;
    CHECK(system("mkdir -p " D) == 0);
    FILE *r = fopen(ROM, "rb");
    CHECK(r != NULL);
    if (!r) return;
    fseek(r, 0, SEEK_END);
    romn = (uint32_t) ftell(r);
    fseek(r, 0, SEEK_SET);
    rom = malloc(romn);
    CHECK(rom && fread(rom, 1, romn, r) == romn);
    fclose(r);
    nds_options_t opt = { FE_API_VERSION, NDS_OPT_ROM_STREAM, 0, 4096 };

    /* the two save forms at one frame: the same bytes */
    CHECK(nds_core_open(&opt) == 0);
    CHECK(nds_core_state_save(NULL) == -1);
    CHECK(nds_core_state_save("/dev/full") == -1);
    save_at = 199;
    CHECK_EQ_U32(nds_core_run(500), 500);
    CHECK(save_rc[0] == 0 && save_rc[1] == 0);
    CHECK(same_file(D "/path.st", D "/fp.st", &n) && n > 100000);
    printf("  fe_api5: a state by path and by stream: %ld bytes, the same\n", n);
    memcpy(first, hashes, sizeof first);
    nds_core_close();

    /* loaded by stream: the frames after it are the run's own */
    save_at = -1;
    memset(hashes, 0, sizeof hashes);
    CHECK(nds_core_open(&opt) == 0);
    FILE *s = fopen(D "/fp.st", "rb");
    CHECK(s && nds_core_state_load_fp(s) == 0);
    if (s) fclose(s);
    CHECK_EQ_U32(nds_core_frame_count(), 200);
    nds_core_set_keys(0);
    CHECK_EQ_U32(nds_core_run(500), 500);
    int same = 0;
    for (int i = 201; i < 500; i++) same += first[i] == hashes[i];
    CHECK_EQ_U32(same, 299);
    /* a stream that is no state: refused, the machine as it was */
    FILE *g = fopen(D "/garbage", "wb+");
    for (int i = 0; i < 4096; i++) fputc(i & 0xFF, g);
    CHECK(nds_core_state_load_fp(g) != 0);
    fclose(g);
    CHECK_EQ_U32(nds_core_frame_count(), 500);
    /* review-usbdrive2 N2: a state cut part-way (its first 2 MB, a read that fails in the machine's parts): -2, and
     * the core is dead (no frame runs) until a reset; the path form the same */
    {
        FILE *in = fopen(D "/fp.st", "rb"), *cut = fopen(D "/cut.st", "wb");
        for (long i = 0; in && cut && i < 2L * 1024 * 1024; i++) { int c = fgetc(in); if (c == EOF) break; fputc(c, cut); }
        if (in) fclose(in);
        if (cut) fclose(cut);
        FILE *c = fopen(D "/cut.st", "rb");
        CHECK(c && nds_core_state_load_fp(c) == -2);
        if (c) fclose(c);
        uint32_t v = vblanks, fc = nds_core_frame_count();
        CHECK_EQ_U32(nds_core_run(fc + 10), fc);
        CHECK_EQ_U32(vblanks, v);   /* (dead: nothing run, nothing handed over) */
        CHECK(nds_core_reset() == 0);
        fc = nds_core_frame_count();
        CHECK_EQ_U32(nds_core_run(fc + 10), fc + 10);
        CHECK(vblanks > v);
        CHECK(nds_core_state_load(D "/cut.st") == -2);
        v = vblanks;
        fc = nds_core_frame_count();
        CHECK_EQ_U32(nds_core_run(fc + 10), fc);
        CHECK_EQ_U32(vblanks, v);
        CHECK(nds_core_state_load(D "/fp.st") == 0);   /* (a whole load brings it back) */
        CHECK_EQ_U32(nds_core_run(210), 210);
    }
    nds_core_close();

    /* geom3 (review-usbdrive3 R9): spuev=16 in slice mode, the stream form first: it mixes the samples due before it
     * writes (the path form after it then finds none due): the same bytes. Without the stream form's syncLate the
     * bytes differ */
    {
        int slices_was = nds_cpu_slices;
        nds_cpu_slices = 1;
        nds_spu_events = 16;
        nds_options_t oa = opt;
        oa.flags |= NDS_OPT_AUDIO;
        CHECK(nds_core_open(&oa) == 0);
        save_at = 199;
        stream_first = 1;
        save_rc[0] = save_rc[1] = 1;
        CHECK_EQ_U32(nds_core_run(220), 220);
        CHECK(save_rc[0] == 0 && save_rc[1] == 0);
        CHECK(same_file(D "/path.st", D "/fp.st", &n) && n > 100000);
        printf("  fe_api5: spuev=16, a state by stream then by path: %ld bytes, %s\n", n,
               same_file(D "/path.st", D "/fp.st", &n) ? "the same" : "DIFFERENT");
        nds_core_close();
        save_at = -1;
        stream_first = 0;
        nds_spu_events = 0;
        nds_cpu_slices = slices_was;
    }

    /* the battery save by stream and path; Issue #92 (B2): padded, .dsv footer, short, empty, non-padding,
     * with database type known (8 KB) and unknown (-1), plus next flush and file bytes after each */
    {
        static uint8_t base8k[8192], work[512 * 1024 + 256], outbuf[512 * 1024 + 256];
        static const char dsv_magic[16] = "|-DESMUME SAVE-|";
        for (size_t i = 0; i < sizeof base8k; i++) base8k[i] = (uint8_t) ((i * 37u + 13u) & 0xFFu);

        noods_set_save_db(save_8k);
        nds_options_t o2 = opt;
        o2.flags |= NDS_OPT_SAVE_DB;
        CHECK(nds_core_open(&o2) == 0);
        CHECK_EQ_U32(nds_core_run(5), 5);
        CHECK_EQ_U32(nds_core_backup_flush(D "/path.sav"), 0);
        FILE *b = fopen(D "/fp.sav", "wb");
        CHECK(b && nds_core_backup_flush_fp(b) == 0);
        if (b) fclose(b);
        CHECK(same_file(D "/path.sav", D "/fp.sav", &n) && n == 8192);
        b = fopen(D "/fp.sav", "rb");
        CHECK(b && nds_core_backup_load_fp(b) == 0);
        if (b) fclose(b);

        /* 1. Exact 8 KB */
        CHECK(write_buf(D "/imp.sav", base8k, 8192) == 0);
        CHECK(nds_core_backup_load(D "/imp.sav") == 0);
        CHECK(nds_core_backup_flush(D "/imp_out.sav") == 0);
        CHECK(read_buf(D "/imp_out.sav", outbuf, sizeof outbuf) == 8192 && !memcmp(outbuf, base8k, 8192));

        /* 2. Padded to 64 KB and 512 KB with 0x00 and 0xFF -> trimmed back to 8 KB */
        static const size_t pad_sizes[2] = { 64 * 1024, 512 * 1024 };
        static const uint8_t pad_bytes[2] = { 0x00, 0xFF };
        for (int si = 0; si < 2; si++) {
            for (int pi = 0; pi < 2; pi++) {
                memcpy(work, base8k, 8192);
                memset(work + 8192, pad_bytes[pi], pad_sizes[si] - 8192);
                CHECK(write_buf(D "/imp.sav", work, pad_sizes[si]) == 0);
                CHECK(nds_core_backup_load(D "/imp.sav") == 0);
                CHECK(nds_core_backup_flush(D "/imp_out.sav") == 0);
                CHECK(read_buf(D "/imp_out.sav", outbuf, sizeof outbuf) == 8192 && !memcmp(outbuf, base8k, 8192));
            }
        }

        /* 3. DeSmuME .dsv footer (8,192 + 122 = 8,314 B) and padded + footer -> stripped and trimmed to 8 KB */
        memcpy(work, base8k, 8192);
        memset(work + 8192, 0x55, 122);
        memcpy(work + 8192 + 122 - 16, dsv_magic, 16);
        CHECK(write_buf(D "/imp.sav", work, 8192 + 122) == 0);
        CHECK(nds_core_backup_load(D "/imp.sav") == 0);
        CHECK(nds_core_backup_flush(D "/imp_out.sav") == 0);
        CHECK(read_buf(D "/imp_out.sav", outbuf, sizeof outbuf) == 8192 && !memcmp(outbuf, base8k, 8192));

        memcpy(work, base8k, 8192);
        memset(work + 8192, 0xFF, 64 * 1024 - 8192);
        memset(work + 64 * 1024, 0x22, 122);
        memcpy(work + 64 * 1024 + 122 - 16, dsv_magic, 16);
        CHECK(write_buf(D "/imp.sav", work, 64 * 1024 + 122) == 0);
        CHECK(nds_core_backup_load(D "/imp.sav") == 0);
        CHECK(nds_core_backup_flush(D "/imp_out.sav") == 0);
        CHECK(read_buf(D "/imp_out.sav", outbuf, sizeof outbuf) == 8192 && !memcmp(outbuf, base8k, 8192));

        /* 4. Cut short (4,096 B) and 5. empty (0 B) -> filled up with 0xFF to the chip's 8 KB */
        for (size_t cut = 4096; ; cut = 0) {
            CHECK(write_buf(D "/imp.sav", base8k, 8192) == 0);
            CHECK(nds_core_backup_load(D "/imp.sav") == 0);
            CHECK(write_buf(D "/imp.sav", base8k, cut) == 0);
            CHECK(nds_core_backup_load(D "/imp.sav") == 0);
            memset(work, 0xFF, 8192);
            memcpy(work, base8k, cut);
            CHECK(nds_core_backup_flush(D "/imp_out.sav") == 0);
            CHECK(read_buf(D "/imp_out.sav", outbuf, sizeof outbuf) == 8192 && !memcmp(outbuf, work, 8192));
            if (!cut) break;
        }

        /* 5b. Missing / unreadable path -> temporary I/O error (-2), distinct from invalid format (-1) */
        CHECK(nds_core_backup_load(D "/no_such_save.sav") == -2);

        /* 6. Non-padding tail with invalid chip size (9,000 B) -> refused, core save untouched */
        CHECK(write_buf(D "/imp.sav", base8k, 8192) == 0);
        CHECK(nds_core_backup_load(D "/imp.sav") == 0);
        memcpy(work, base8k, 8192);
        memset(work + 8192, 0x42, 9000 - 8192);
        CHECK(write_buf(D "/imp.sav", work, 9000) == 0);
        CHECK(nds_core_backup_load(D "/imp.sav") != 0);
        CHECK(nds_core_backup_flush(D "/imp_out.sav") == 0);
        CHECK(read_buf(D "/imp_out.sav", outbuf, sizeof outbuf) == 8192 && !memcmp(outbuf, base8k, 8192));

        /* 7. Non-padding tail with another valid chip size (64 KB) -> silently accepted as 64 KB */
        memcpy(work, base8k, 8192);
        memset(work + 8192, 0x3C, 64 * 1024 - 8192);
        CHECK(write_buf(D "/imp.sav", work, 64 * 1024) == 0);
        CHECK(nds_core_backup_load(D "/imp.sav") == 0);
        CHECK(nds_core_backup_flush(D "/imp_out.sav") == 0);
        CHECK(read_buf(D "/imp_out.sav", outbuf, sizeof outbuf) == 64 * 1024 && !memcmp(outbuf, work, 64 * 1024));
        nds_core_close();

        /* 8. Database type unknown (-1): valid sizes & .dsv accepted; empty (0 B): no save yet, the chip open; cut short
         * (whole blocks or not): any chip's, so 512 KB filled up with 0xFF until the game's accesses tell the chip
         * (tests/suites/save_files plays all of these) */
        noods_set_save_db(save_unknown);
        CHECK(nds_core_open(&o2) == 0);
        CHECK(write_buf(D "/imp.sav", base8k, 0) == 0);
        CHECK(nds_core_backup_load(D "/imp.sav") == 0 && !nds_core_backup_dirty());
        for (size_t cut = 4096; cut <= 4100; cut += 4) {
            CHECK(write_buf(D "/imp.sav", base8k, cut) == 0);
            CHECK(nds_core_backup_load(D "/imp.sav") == 0 && !nds_core_backup_dirty());
            memset(work, 0xFF, 512 * 1024);
            memcpy(work, base8k, cut);
            CHECK(nds_core_backup_flush(D "/imp_out.sav") == 0);
            CHECK(read_buf(D "/imp_out.sav", outbuf, sizeof outbuf) == 512 * 1024 && !memcmp(outbuf, work, 512 * 1024));
        }
        CHECK(write_buf(D "/imp.sav", base8k, 8192) == 0);
        CHECK(nds_core_backup_load(D "/imp.sav") == 0);
        CHECK(nds_core_backup_flush(D "/imp_out.sav") == 0);
        CHECK(read_buf(D "/imp_out.sav", outbuf, sizeof outbuf) == 8192 && !memcmp(outbuf, base8k, 8192));
        /* .dsv footer stripped when DB unknown */
        memcpy(work, base8k, 8192);
        memset(work + 8192, 0x77, 122);
        memcpy(work + 8192 + 122 - 16, dsv_magic, 16);
        CHECK(write_buf(D "/imp.sav", work, 8192 + 122) == 0);
        CHECK(nds_core_backup_load(D "/imp.sav") == 0);
        CHECK(nds_core_backup_flush(D "/imp_out.sav") == 0);
        CHECK(read_buf(D "/imp_out.sav", outbuf, sizeof outbuf) == 8192 && !memcmp(outbuf, base8k, 8192));
        /* 64 KB and 512 KB valid chip sizes accepted when DB unknown */
        memcpy(work, base8k, 8192);
        memset(work + 8192, 0xFF, 64 * 1024 - 8192);
        CHECK(write_buf(D "/imp.sav", work, 64 * 1024) == 0);
        CHECK(nds_core_backup_load(D "/imp.sav") == 0);
        CHECK(nds_core_backup_flush(D "/imp_out.sav") == 0);
        CHECK(read_buf(D "/imp_out.sav", outbuf, sizeof outbuf) == 64 * 1024);
        nds_core_close();
        noods_set_save_db(NULL);

        /* 9. Dynamic SPI autodetection when DB is unknown and no save file exists */
        CHECK_EQ_U32(fe_api5_test_spi_autodetect(), 0);
    }

    /* nds_core_request_stop from inside a ROM read in play: no frame handed over for it; the next run goes on */
    CHECK(nds_core_open(&opt) == 0);
    CHECK_EQ_U32(nds_core_run(150), 150);
    uint32_t v0 = vblanks;
    stop_at_read = reads + 1;
    uint32_t got = nds_core_run(400);
    printf("  fe_api5: stopped in frame %u at ROM read %u; frames handed over after the stop: %u\n", got, stop_at_read, vblanks - v0 - (got - 150));
    CHECK(got >= 150 && got < 400);
    CHECK_EQ_U32(vblanks - v0, got - 150);   /* (the stopped frame: no fe_vblank) */
    stop_at_read = 0;
    CHECK_EQ_U32(nds_core_run(got + 20), got + 20);
    nds_core_close();
    /* review-usbdrive2 N17: the same with a lockstep shadow (test mode): no frame handed over, no divergence */
    nds_lockstep = 1;
    nds_lockstep_quiet = 1;
    CHECK(nds_core_open(&opt) == 0);
    CHECK_EQ_U32(nds_core_run(150), 150);
    v0 = vblanks;
    stop_at_read = reads + 1;
    got = nds_core_run(400);
    printf("  fe_api5: lockstep: stopped in frame %u; frames handed over after the stop: %u\n", got, vblanks - v0 - (got - 150));
    CHECK(got >= 150 && got < 400);
    CHECK_EQ_U32(vblanks - v0, got - 150);
    stop_at_read = 0;
    CHECK_EQ_U32(nds_core_run(got + 20), got + 20);
    nds_cpu_counters_t k;
    nds_cpu_counters(&k);
    CHECK(k.lockstep_compared > 0 && k.lockstep_divergences == 0);
    nds_core_close();
    nds_lockstep = 0;
    free(rom);
}
