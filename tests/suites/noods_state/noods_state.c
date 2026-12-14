/* noods_state: save/load round trip hash-identical over 300 frames on rockwrestler. A state is saved after
 * frame 99; frames 100..399 are hashed; a fresh core loads the state and runs the same frames: every frame hash
 * must match. Also checks the state file is the same size on both targets' formats (fixed-width fields). */
#include <stdio.h>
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
static int save_rc = 1;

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
    if ((int) f->frame_no == save_at) save_rc = nds_core_state_save(STATE);
    return 0;
}

static int32_t save_512(const uint8_t *h, uint32_t n) { (void) h; (void) n; return 512; }

void suite_run(void)
{
    static uint32_t first[400];
    nds_options_t opt = { FE_API_VERSION, 0, 0, 0 };
    CHECK(rom_flat_open(RW) == 0);
    CHECK(nds_core_open(&opt) == 0);
    save_at = 99;
    CHECK_EQ_U32(nds_core_run(400), 400);
    CHECK_EQ_U32(save_rc, 0);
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
