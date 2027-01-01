/* noods_state: save/load round trip hash-identical over 300 frames on rockwrestler. A state is saved after
 * frame 99; frames 100..399 are hashed; a fresh core loads the state and runs the same frames: every frame hash
 * must match. Also checks the state file is the same size on both targets' formats (fixed-width fields).
 * Issue #115: the same for a state in the layout before version 13 (what NooDS kept for the DSi still in it), and that
 * a state loaded and saved again is the same file, whichever layout it came from. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "fe_api.h"
#include "devices.h"
#include "rom_flat.h"

#define RW NDSPIRE_TESTROMS_DIR "rockwrestler.nds"
/* fast-gates: the ARM run's fixture files carry an "arm-" prefix, so the host and ARM targets can run at the same
 * time (SUITE_<name>_SPLIT in the .mk; the host's paths are unchanged) */
#ifdef __arm__
#define TGT "arm-"
#else
#define TGT ""
#endif
#define STATE "build/tests/" TGT "noods_state.bin"
static uint32_t hashes[400];
static int save_at = -1;
static int save_rc = 1, save_old_rc = 1;
extern int nds_state_old;   /* noods_core.cpp: states are written in the layout before version 13 */

static uint32_t fnv(const uint32_t *p, uint32_t h)
{
    for (int i = 0; i < NDS_SCREEN_W * NDS_SCREEN_H; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

/* scripted input so the picture changes: A at 20-22, DOWN at 100-102, A at 110-112, B at 200-202 */
static uint32_t keys_for(uint32_t f)
{
    if (f >= 20 && f <= 22) return NDS_KEY_A;
    if (f >= 100 && f <= 102) return NDS_KEY_DOWN;
    if (f >= 110 && f <= 112) return NDS_KEY_A;
    if (f >= 200 && f <= 202) return NDS_KEY_B;
    return 0;
}

int fe_vblank(const nds_frame_t *f)
{
    hashes[f->frame_no] = fnv(f->fb[1], fnv(f->fb[0], 2166136261u));
    nds_core_set_keys(keys_for(f->frame_no + 1));
    if ((int) f->frame_no == save_at) {
        save_rc = nds_core_state_save(STATE);
        nds_state_old = 1;
        save_old_rc = nds_core_state_save(STATE ".old");
        nds_state_old = 0;
    }
    return 0;
}

static int32_t save_512(const uint8_t *h, uint32_t n) { (void) h; (void) n; return 512; }

typedef struct { uint8_t *p; size_t n; } file_t;
static file_t slurp(const char *path)
{
    file_t r = { NULL, 0 };
    FILE *f = fopen(path, "rb");
    if (!f) return r;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n > 0 && (r.p = malloc((size_t) n + 8)) != NULL) r.n = fread(r.p, 1, (size_t) n, f);
    fclose(f);
    return r;
}
static int same_file(const char *a, const char *b)
{
    file_t x = slurp(a), y = slurp(b);
    int same = x.n && x.n == y.n && !memcmp(x.p, y.p, x.n);
    free(x.p);
    free(y.p);
    return same;
}
static int put_file(const char *path, const void *p, size_t n)
{
    FILE *f = fopen(path, "wb");
    size_t put = f ? fwrite(p, 1, n, f) : 0;
    return f && fclose(f) == 0 && put == n;
}
static uint32_t word(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static void set_word(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

/* the frames 100..399 of a run from the state at path, against first[] */
static int same_frames(const char *path, const uint32_t *first)
{
    static const nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
    int same = 0;
    save_at = -1;
    for (int i = 0; i < 400; i++) hashes[i] = 0;
    CHECK(nds_core_open(&opt) == 0);
    CHECK_EQ_U32(nds_core_state_load(path), 0);
    CHECK_EQ_U32(nds_core_frame_count(), 100);
    nds_core_set_keys(keys_for(100));
    CHECK_EQ_U32(nds_core_run(400), 400);
    for (int i = 100; i < 400; i++) same += first[i] == hashes[i];
    nds_core_close();
    return same;
}

/* issue #115: states of the versions 10 to 12, which have the DSi's fields */
static void old_layout(const uint32_t *first)
{
    static const nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
    file_t now = slurp(STATE), old = slurp(STATE ".old");
    CHECK(now.p && old.p);
    if (!now.p || !old.p) { free(now.p); free(old.p); return; }
    CHECK_EQ_U32(word(now.p + 4), 13);
    CHECK_EQ_U32(word(old.p + 4), 11);
    CHECK_EQ_U32((uint32_t) (old.n - now.n), 1 + 2 * 9);   /* dsiMode; per CPU dsiCycle, IE2, IF2 */
    CHECK_EQ_U32(same_frames(STATE ".old", first), 300);

    /* loaded and saved again: the same file; from the old layout (the versions 10 and 11, and 12 without its trailer)
     * the new one; also with events of the tasks that are gone (32 to 36) and of 82b2356's 37 in the queue */
    CHECK(nds_core_open(&opt) == 0);
    CHECK_EQ_U32(nds_core_state_load(STATE), 0);
    CHECK_EQ_U32(nds_core_state_save(STATE ".again"), 0);
    CHECK(same_file(STATE, STATE ".again"));
    for (uint32_t v = 10; v <= 12; v++) {
        set_word(old.p + 4, v);
        CHECK(put_file(STATE ".v", old.p, old.n));
        CHECK_EQ_U32(nds_core_state_load(STATE ".v"), 0);
        CHECK_EQ_U32(nds_core_state_save(STATE ".again"), 0);
        CHECK(same_file(STATE, STATE ".again"));
    }
    set_word(old.p + 4, 11);
    const size_t queue = 8 + 3 + 4;   /* the header, the three modes, globalCycles: the number of events, then they */
    const uint32_t events = word(old.p + queue);
    CHECK(events > 0 && events < 64);
    for (uint32_t task = 32; task <= 37; task++) {
        uint8_t *q = malloc(old.n + 8);
        if (!q) { CHECK(0); break; }
        memcpy(q, old.p, queue + 4 + 8);
        set_word(q + queue, events + 1);
        set_word(q + queue + 4 + 8, task);   /* second in the queue */
        set_word(q + queue + 4 + 12, word(old.p + queue + 8));
        memcpy(q + queue + 4 + 16, old.p + queue + 4 + 8, old.n - (queue + 4 + 8));
        CHECK(put_file(STATE ".v", q, old.n + 8));
        free(q);
        CHECK_EQ_U32(nds_core_state_load(STATE ".v"), 0);
        CHECK_EQ_U32(nds_core_state_save(STATE ".again"), 0);
        CHECK(same_file(STATE, STATE ".again"));
    }

    /* no state: a version that is none of these, the DSi mode on, another tag. Refused with the machine as it was */
    static const uint32_t bad[] = { 0, 9, 15, 0xFFFFFFFFu };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        set_word(now.p + 4, bad[i]);
        CHECK(put_file(STATE ".v", now.p, now.n));
        CHECK_EQ_U32((uint32_t) nds_core_state_load(STATE ".v"), (uint32_t) -1);
    }
    set_word(now.p + 4, 13);
    for (uint32_t v = 10; v <= 12; v++) {
        set_word(old.p + 4, v);
        old.p[9] = 1;
        CHECK(put_file(STATE ".v", old.p, old.n));
        CHECK_EQ_U32((uint32_t) nds_core_state_load(STATE ".v"), (uint32_t) -1);
        old.p[9] = 0;
    }
    now.p[0] ^= 1;
    CHECK(put_file(STATE ".v", now.p, now.n));
    CHECK_EQ_U32((uint32_t) nds_core_state_load(STATE ".v"), (uint32_t) -1);
    now.p[0] ^= 1;
    CHECK_EQ_U32(nds_core_state_save(STATE ".again"), 0);
    CHECK(same_file(STATE, STATE ".again"));

    /* cut short in either layout, in the events, in the parts behind them and in the last one: refused, and a whole
     * state brings the machine back */
    for (int k = 0; k < 2; k++) {
        file_t *s = k ? &old : &now;
        const size_t cut[] = { 16, queue + 2, queue + 4 + 12, s->n / 64, s->n / 2, s->n - 9 };
        for (size_t i = 0; i < sizeof cut / sizeof cut[0]; i++) {
            CHECK(put_file(STATE ".v", s->p, cut[i]));
            CHECK_EQ_U32((uint32_t) nds_core_state_load(STATE ".v"), (uint32_t) -2);
            CHECK_EQ_U32(nds_core_state_load(k ? STATE : STATE ".old"), 0);
        }
    }
    CHECK_EQ_U32(nds_core_state_save(STATE ".again"), 0);
    CHECK(same_file(STATE, STATE ".again"));
    nds_core_close();
    free(now.p);
    free(old.p);
}

void suite_run(void)
{
    static uint32_t first[400];
    nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
    CHECK(rom_flat_open(RW) == 0);
    CHECK(nds_core_open(&opt) == 0);
    save_at = 99;
    CHECK_EQ_U32(nds_core_run(400), 400);
    CHECK_EQ_U32(save_rc, 0);
    CHECK_EQ_U32(save_old_rc, 0);
    for (int i = 0; i < 400; i++) first[i] = hashes[i];
    nds_core_close();
    for (int i = 0; i < 400; i++) hashes[i] = 0;

    save_at = -1;
    CHECK(nds_core_open(&opt) == 0);
    CHECK_EQ_U32(nds_core_state_load(STATE), 0);
    CHECK_EQ_U32(nds_core_frame_count(), 100);
    nds_core_set_keys(keys_for(100));
    CHECK_EQ_U32(nds_core_run(400), 400);
    int same = 0;
    for (int i = 100; i < 400; i++) same += first[i] == hashes[i];
    CHECK_EQ_U32(same, 300);
    int distinct = 0;
    for (int i = 101; i < 400; i++) distinct += first[i] != first[i - 1];
    CHECK(distinct >= 2); /* the picture moves, so the comparison means something */
    nds_core_close();
    old_layout(first);
    CHECK(nds_core_open(&opt) == 0);
    /* review-fe-hw 3: a full disk (/dev/full: every write fails at the flush) is a failed state save */
    CHECK(nds_core_state_save("/dev/full") != 0);
    CHECK_EQ_U32(nds_core_state_save(STATE), 0);
    nds_core_close();

    /* review-fe-hw 3: a 0-byte state is refused and its handle closed (1100 tries: more than the PC's 1024 descriptors; Ndless has 17 file slots) */
    FILE *z = fopen(STATE ".empty", "wb");
    if (z) fclose(z);
    CHECK(nds_core_open(&opt) == 0);
    int refused = 0;
    for (int i = 0; i < 1100; i++) refused += nds_core_state_load(STATE ".empty") != 0;
    CHECK_EQ_U32(refused, 1100);
    FILE *probe[16];
    int opened = 0;
    for (int i = 0; i < 16; i++) opened += (probe[i] = fopen(STATE, "rb")) != NULL;
    for (int i = 0; i < 16; i++) if (probe[i]) fclose(probe[i]);
    CHECK_EQ_U32(opened, 16);
    nds_core_close();

    /* review-fe-hw 4: the battery save to a full disk fails (and stays dirty); to a file, its whole size */
    noods_set_save_db(save_512);
    nds_options_t o2 = { FE_API_VERSION, NDS_OPT_SAVE_DB, 0, 0 };
    CHECK(nds_core_open(&o2) == 0);
    save_at = -1;
    CHECK_EQ_U32(nds_core_run(5), 5);
    CHECK(nds_core_backup_flush("/dev/full") != 0);
    CHECK_EQ_U32(nds_core_backup_flush(STATE ".sav"), 0);
    FILE *sv = fopen(STATE ".sav", "rb");
    long svn = -1;
    if (sv) { fseek(sv, 0, SEEK_END); svn = ftell(sv); fclose(sv); }
    CHECK_EQ_U32((uint32_t) svn, 512);
    nds_core_close();
    noods_set_save_db(NULL);
    rom_flat_close();
}
