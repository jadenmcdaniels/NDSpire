/* usb_saves (branch fe/usbdrive): the battery saves and states of a game on the USB drive, through the real saves.c,
 * usbfile.c, vfs.c and gpSP's nspire_drive.c over nspire-usbms (msc.c, usbms.c, msfs) on the library's own pretend
 * drive (tests/fake_drive.c, a FAT32 image made here with mkfs.vfat), the core faked (a backup memory and a state
 * written as the core writes them: the state ends with the "FRMS" trailer).
 *   - a save written to usb:/zNDS4NSPIRE_files at a safe point, the calculator's copy removed;
 *   - the drive out, full or read-only at a save: kept on the calculator (said), written at the next safe point with
 *     the drive back, or at the game's next open (before the drive's own is read); never lost;
 *   - the drive pulled at every command of a save's write in turn (a sweep): the drive's file is the old or the new
 *     save, whole, and when not the new one the new one is on the calculator;
 *   - a state's copy pulled at every command in turn: after a replug the slot is the old state or the new one, whole;
 *     a ".tmp" with a size that is not a whole state (a write the drive filled) is dropped, never takes the name;
 *   - the leave of a pulled drive's page (saves_hold_now) and the drop of a game that read 0xFF (saves_drop). */
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "check.h"
#include "platform.h"
#include "saves.h"
#include "usbfile.h"
#include "gamelist.h"
#include "lz4s.h"
#include "vfs.h"
#include "dev_quiet.h"
#include "nspire_drive.h"
#include "usbms.h"
#include "usbms_platform.h"
#include "tests/fake_drive.h"

#define D "build/tests/usb_saves"
#define GAME "usb:/nds/Game.ndz"
#define SAV "usb:/zNDS4NSPIRE_files/Game.ndz.sav.tns"
#define SLOT_ONE "usb:/zNDS4NSPIRE_files/Game.ndz.st1.tns"
#define HELD D "/files/Game.ndz.AAAE.sav.usb.tns"   /* (review-usbdrive2 N3: the game code in its name) */
#define SAVE_N 8192u
#define STATE_N 300000u

static int run(const char *cmd) { int r = system(cmd); return r == -1 ? -1 : WEXITSTATUS(r); }

/* ---- the platform and the device layer, as little as saves.c and nspire_drive.c ask ---- */
static uint32_t ticks;
static char said[200];
uint32_t platform_ticks(void) { return ticks; }
void platform_wait_ui(uint32_t t) { ticks = t; }
const char *platform_files_dir(void) { return D "/files"; }
#include <stdarg.h>
static int verbose;
void platform_log(const char *fmt, ...) { if (!verbose) return; va_list ap; va_start(ap, fmt); printf("    log: "); vprintf(fmt, ap); printf("\n"); va_end(ap); }
void app_osd(const char *text) { snprintf(said, sizeof said, "%s", text); }
void app_busy_draw(const char *text, unsigned step) { (void) text; (void) step; }
/* the USB tree busy for busy_ticks more menu passes (review-usbdrive3 R3's test) */
static unsigned busy_ticks, menu_ticks;
const char *devices_usb_busy_why(void) { return busy_ticks ? "the test's busy tree" : NULL; }
void devices_menu_tick(void) { menu_ticks++; if (busy_ticks) busy_ticks--; }
static unsigned drive_calls, drive_returns;
void devices_call_begin(void) { drive_calls++; }
void devices_call_end(void) { drive_returns++; }
uint32_t nspire_ticks(void) { return ticks; }
unsigned nspire_os_wanted;
int nspire_os_sleep(void) { ticks += 328; return 1; }
void nspire_os_sleep_hold(int on) { (void) on; }
void nspire_usbport_os_report(int what, unsigned cls, unsigned vid) { (void) what; (void) cls; (void) vid; }
int nspire_usbport_os(void) { return 0; }
void nspire_padlog_add(int kind, int a, int b, int c, uint32_t w0, uint32_t w1, uint32_t w2)
{ (void) kind; (void) a; (void) b; (void) c; (void) w0; (void) w1; (void) w2; }
void nspire_osd_message(const char *format, ...) { (void) format; }
void nspire_link_log(const char *fmt, ...) { (void) fmt; }
uint32_t nspire_rom_load_need_mb;

/* ---- the core: its backup memory and its state, written and read as noods_core.cpp does ---- */
static uint8_t save_mem[SAVE_N], loaded[SAVE_N];
static int dirty, loads;
static uint32_t state_frame, state_loaded_frame;
static unsigned stream_saves, path_saves;
enum { STATE_WRITE_OK, STATE_WRITE_FAIL, STATE_WRITE_BAD_TAIL, STATE_WRITE_FAIL_SYNC };
static int state_write_mode;
int nds_core_backup_dirty(void) { return dirty; }
int nds_core_backup_flush(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int ok = fwrite(save_mem, 1, SAVE_N, f) == SAVE_N;
    ok = fclose(f) == 0 && ok;
    if (ok) dirty = 0;
    return ok ? 0 : -1;
}
int nds_core_backup_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    int ok = fread(loaded, 1, SAVE_N, f) == SAVE_N;
    fclose(f);
    loads += ok;
    return ok ? 0 : -1;
}
/* Noise, which does not pack, or as a real state is: about half of it empty, the rest with much that repeats. */
static int state_kind;
static void state_bytes(uint8_t *b, uint32_t frame)
{
    uint32_t x = frame * 2654435761u + 1;
    for (uint32_t i = 0; i < STATE_N; i++) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        b[i] = state_kind && (i >> 12) % 2 ? 0 : state_kind && (i >> 5) % 3 ? (uint8_t) (i >> 2 & 31) : (uint8_t) x;
    }
    memcpy(b + STATE_N - 8, "FRMS", 4);
    memcpy(b + STATE_N - 4, &frame, 4);
}
int nds_core_state_save(const char *path)
{
    path_saves++;
    static uint8_t b[STATE_N];
    state_bytes(b, state_frame);
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int ok = fwrite(b, 1, STATE_N, f) == STATE_N;
    ok = fclose(f) == 0 && ok;
    return ok ? 0 : -1;
}
/* review-usbdrive2 N2: the loads as the real one reads (noods_core.cpp state_read): the header checked first (-1, the
 * machine untouched), then the parts read over the machine without a check of each read (NooDS's), a short or failed
 * read told only after them (-2: the machine damaged); a whole read of wrong bytes loads them (state_garbage) */
static int machine_damaged, state_garbage;
extern int saves_test_refuse_load_memory;
static int state_load_stream(FILE *f)
{
    static uint8_t b[STATE_N], want[STATE_N];
    long size;
    if (fseek(f, 0, SEEK_END) || (size = ftell(f)) < 16 || fseek(f, 0, SEEK_SET)) return -1;
    if (fread(b, 1, 8, f) != 8) return -1;
    machine_damaged = 1;
    size_t got = fread(b + 8, 1, STATE_N - 16, f);
    if (ferror(f) || feof(f) || got != STATE_N - 16) return -2;
    machine_damaged = 0;
    uint32_t frame = 0;
    if (fseek(f, -4, SEEK_END) || fread(&frame, 4, 1, f) != 1) frame = 0;
    if (fseek(f, -8, SEEK_END) == 0) (void) !fread(b + STATE_N - 8, 1, 8, f);
    state_bytes(want, frame);
    state_garbage = size != STATE_N || memcmp(b, want, STATE_N) != 0;
    state_loaded_frame = frame;
    return 0;
}
int nds_core_state_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    int r = state_load_stream(f);
    fclose(f);
    return r;
}

/* FE_API 5's stream forms, the same bytes */
int nds_core_backup_load_fp(FILE *f)
{
    if (fseek(f, 0, SEEK_END) || ftell(f) != SAVE_N || fseek(f, 0, SEEK_SET)) return -1;
    int ok = fread(loaded, 1, SAVE_N, f) == SAVE_N;
    loads += ok;
    return ok ? 0 : -1;
}
int nds_core_backup_flush_fp(FILE *f)
{
    if (fwrite(save_mem, 1, SAVE_N, f) != SAVE_N || fflush(f)) return -1;
    dirty = 0;
    return 0;
}
int nds_core_state_save_fp(FILE *f)
{
    static uint8_t b[STATE_N];
    stream_saves++;
    state_bytes(b, state_frame);
    if (state_write_mode == STATE_WRITE_BAD_TAIL) b[STATE_N - 8] = 0;
    if (fwrite(b, 1, STATE_N, f) != STATE_N || ferror(f)) return -1;
    if (state_write_mode == STATE_WRITE_FAIL) {
        /* A failed serializer can have flushed bytes ending in FRMS. */
        (void) fflush(f);
        return -1;
    }
    if (state_write_mode == STATE_WRITE_FAIL_SYNC) {
        /* msfs will write the temp directory entry and then try to sync. */
        if (fflush(f)) return -1;
        fake.sync_failures = 2;  /* MSC makes two attempts */
    }
    return 0;
}
int nds_core_state_load_fp(FILE *f) { return state_load_stream(f); }

/* ---- the drive ---- */
static void plug(void)
{
    fake.gone_after = 0;
    fake.stall = 0;
    fake.write_protect = 0;
    CHECK(fake_plug(D "/drive.img") == 0);
    nspire_drive_poll();
}
static void pull(void)
{
    fake_unplug();
    nspire_drive_poll();
}
static int held_there(void) { struct stat st; return stat(HELD, &st) == 0; }
/* the drive's save as bytes: 1 equal to want, 0 not there, -1 something else */
static int drive_save_is(const uint8_t *want)
{
    static uint8_t b[SAVE_N + 1];
    usbfile *u = usbfile_open(SAV);
    if (!u) return 0;
    int r = usbfile_size(u) == SAVE_N && !usbfile_read(u, 0, b, SAVE_N) && !memcmp(b, want, SAVE_N) ? 1 : -1;
    usbfile_close(u);
    return r;
}
static void fill(uint8_t *b, int v) { for (uint32_t i = 0; i < SAVE_N; i++) b[i] = (uint8_t) (i ^ v); }

static const uint8_t code_a[4] = { 'A', 'A', 'A', 'E' }, code_b[4] = { 'B', 'B', 'B', 'E' };
/* ---- lz4s.h ---- */
typedef struct { uint8_t *b; uint32_t n, cap, fail_at; } membuf;
static int buf_out(void *c, const void *d, uint32_t n)
{
    membuf *m = c;
    if (m->fail_at && m->n + n > m->fail_at) return -1;
    if (m->n + n > m->cap) { m->cap = (m->n + n) * 2; m->b = realloc(m->b, m->cap); }
    memcpy(m->b + m->n, d, n);
    m->n += n;
    return 0;
}
static int buf_in(void *c, uint32_t off, void *d, uint32_t n)
{
    membuf *m = c;
    if (off > m->n || n > m->n - off) return -1;
    memcpy(d, m->b + off, n);
    return 0;
}
static void test_lz4s(void)
{
    /* Canonical IEEE CRC-32 check values (nibble-table implementation in usbfile.c). */
    CHECK_EQ_U32(usbfile_crc32(0, "", 0), 0x00000000u);
    CHECK_EQ_U32(usbfile_crc32(0, "123456789", 9), 0xCBF43926u);
    CHECK_EQ_U32(usbfile_crc32(usbfile_crc32(0, "1234", 4), "56789", 5), 0xCBF43926u);
    CHECK_EQ_U32(lz4s_xxh32("", 0), 0x02CC5D05u);
    CHECK_EQ_U32(lz4s_xxh32("a", 1), 0x550D7456u);
    CHECK_EQ_U32(lz4s_xxh32("abc", 3), 0x32D153FFu);
    CHECK_EQ_U32(lz4s_xxh32("Nobody inspects the spammish repetition", 39), 0xE2293B2Fu);
    static const uint32_t sizes[] = { 16, 17, 30, 4096, LZ4S_BLOCK - 1, LZ4S_BLOCK, LZ4S_BLOCK + 1, LZ4S_BLOCK + 13, 200000, 300001 };
    uint8_t *d = malloc(300001 + 1), *back = malloc(300001 + 1);
    uint32_t x = 99;
    for (int kind = 0; kind < 6; kind++) {
        for (unsigned s = 0; s < sizeof sizes / sizeof *sizes; s++) {
            uint32_t n = sizes[s];
            for (uint32_t i = 0; i < n; i++) {
                x ^= x << 13; x ^= x >> 17; x ^= x << 5;
                d[i] = kind == 0 ? 0 : kind == 1 ? (uint8_t) x : kind == 2 ? (uint8_t) (i % 7 * 31) : kind == 3 ? (x % 50 ? 0 : 1) :
                       kind == 4 ? ((i >> 9) % 3 ? (uint8_t) x : 0) : (uint8_t) (x % 3);
            }
            membuf m = { 0 };
            lz4s_pack *p = lz4s_pack_new(buf_out, &m);
            CHECK(p != NULL);
            for (uint32_t at = 0, k; at < n; at += k) {       /* in pieces of any length */
                k = 1 + x % 70000;
                x = x * 1664525u + 1013904223u;
                if (k > n - at) k = n - at;
                CHECK(lz4s_pack_add(p, d + at, k) == 0);
            }
            CHECK(lz4s_pack_end(p) == 0);
            lz4s_pack_free(p);
            CHECK(m.n <= n + 4 * (n / LZ4S_BLOCK + 1) + 7 + 8 + LZ4S_TAIL);      /* (never much more than it was) */
            CHECK(lz4s_is_packed(m.b, m.n) && lz4s_size(m.b + m.n - LZ4S_TAIL) == n && !memcmp(m.b + m.n - 8, d + n - 8, 8));
            back[n] = 0xA5;
            CHECK(lz4s_unpack(buf_in, &m, m.n, back, n, NULL, NULL) == 0 && !memcmp(back, d, n) && back[n] == 0xA5);
            membuf o = { 0 };
            CHECK(lz4s_unpack(buf_in, &m, m.n, NULL, n, buf_out, &o) == 0 && o.n == n && !memcmp(o.b, d, n));
            free(o.b);
            /* a byte changed, the end cut off, another size asked for: refused (or the same bytes), nothing written past */
            for (int t = 0; t < 40; t++) {
                x = x * 1664525u + 1013904223u;
                uint32_t at = (x >> 8) % m.n, cut = t % 4 == 3 ? at : m.n;
                uint8_t was = m.b[at];
                if (cut == m.n) m.b[at] ^= (uint8_t) (1u << (x >> 5 & 7));
                membuf c = { m.b, cut, cut, 0 };
                int r = lz4s_unpack(buf_in, &c, cut, back, n, NULL, NULL);
                CHECK((r == -1 || (r == 0 && !memcmp(back, d, n))) && back[n] == 0xA5);
                m.b[at] = was;
            }
            CHECK(lz4s_unpack(buf_in, &m, m.n, back, n - 1, NULL, NULL) == -1 && lz4s_unpack(buf_in, &m, m.n, back, n + 1, NULL, NULL) == -1);
            membuf full = { 0 };
            full.fail_at = m.n / 2;
            p = lz4s_pack_new(buf_out, &full);
            CHECK(lz4s_pack_add(p, d, n) != 0 || lz4s_pack_end(p) != 0);         /* (its writer's failure is told) */
            lz4s_pack_free(p);
            free(full.b);
            free(m.b);
        }
    }
    free(d);
    free(back);
}

/* A state as real ones are: packed on the drive, and every way of it back */
extern int usbfile_test_refuse_pack;
static void test_packed_state(void)
{
    uint32_t size = 0, raw_size = 0;
    char calc[600];
    saves_open(GAME);
    state_kind = 1;
    state_frame = 800;
    uint32_t c0 = fake_commands();
    CHECK(saves_state_save(GAME, 3, NULL) == 0);
    uint32_t packed_cmds = fake_commands() - c0;
    saves_state_path(GAME, 3, calc, sizeof calc);
    CHECK(usbfile_find(calc, &size) == 1 && size < STATE_N * 2 / 3);
    for (int staged = 0; staged < 2; staged++) {
        saves_test_refuse_load_memory = staged;
        state_loaded_frame = 0;
        CHECK(saves_state_load(GAME, 3, NULL) == 0 && state_loaded_frame == 800 && !state_garbage && !machine_damaged);
    }
    saves_test_refuse_load_memory = 0;
    /* without memory for the packer, and as earlier versions wrote them: as it is, and read the same */
    usbfile_test_refuse_pack = 1;
    state_frame = 801;
    c0 = fake_commands();
    CHECK(saves_state_save(GAME, 3, NULL) == 0);
    printf("  a %u-byte state: %u bytes and %u commands packed, %u as it is\n", (unsigned) STATE_N, (unsigned) size,
           (unsigned) packed_cmds, (unsigned) (fake_commands() - c0));
    CHECK(packed_cmds < fake_commands() - c0);
    usbfile_test_refuse_pack = 0;
    CHECK(usbfile_find(calc, &raw_size) == 1 && raw_size == STATE_N);
    /* usbfile_read_small reads exact sectors instead of a 64 KB cache window on scattered probes. */
    {
        pull();
        plug();
        usbfile *u = usbfile_open(calc);
        CHECK(u != NULL && usbfile_size(u) == STATE_N);
        uint8_t s1[512], s2[512];
        uint32_t br0 = fake.blocks_read;
        CHECK(usbfile_read_small(u, 0, s1, 512) == 0);
        CHECK(usbfile_read_small(u, STATE_N / 2u, s2, 512) == 0);
        uint32_t small_blks = fake.blocks_read - br0;
        CHECK(small_blks > 0 && small_blks <= 4u);
        uint8_t full1[512], full2[512];
        CHECK(usbfile_read(u, 0, full1, 512) == 0 && !memcmp(s1, full1, 512));
        CHECK(usbfile_read(u, STATE_N / 2u, full2, 512) == 0 && !memcmp(s2, full2, 512));
        usbfile_close(u);
    }
    for (int staged = 0; staged < 2; staged++) {
        saves_test_refuse_load_memory = staged;
        CHECK(saves_state_load(GAME, 3, NULL) == 0 && state_loaded_frame == 801 && !state_garbage);
    }
    saves_test_refuse_load_memory = 0;
    /* a byte of a packed one changed on the drive: refused, the machine as it was */
    state_frame = 802;
    CHECK(saves_state_save(GAME, 3, NULL) == 0);
    {
        static uint8_t b[STATE_N];
        usbfile *u = usbfile_open(calc);
        size = usbfile_size(u);
        CHECK(size < sizeof b && usbfile_read(u, 0, b, size) == 0);
        usbfile_close(u);
        b[size / 3] ^= 0x10;
        CHECK(vfs_put(calc, b, size));
        state_loaded_frame = 0;
        machine_damaged = 0;
        CHECK(saves_state_load(GAME, 3, NULL) == -1 && state_loaded_frame == 0 && !machine_damaged && saves_state_reason() == VFS_DRIVE_FAILED);
        b[size / 3] ^= 0x10;
        /* the file copied into the calculator's folder by hand, for the same game there */
        char local[600];
        saves_state_path("/games/Hand.ndz.tns", 1, local, sizeof local);
        FILE *f = fopen(local, "wb");
        CHECK(f && fwrite(b, 1, size, f) == size && fclose(f) == 0);
        for (int staged = 0; staged < 2; staged++) {
            saves_test_refuse_load_memory = staged;
            state_loaded_frame = 0;
            CHECK(saves_state_load("/games/Hand.ndz.tns", 1, NULL) == 0 && state_loaded_frame == 802 && !state_garbage);
        }
        saves_test_refuse_load_memory = 0;
        remove(local);
    }
    /* pulled out at every command of a save over another: old or new, whole */
    unsigned n, was_old = 0, was_new = 0, bad = 0;
    for (n = 1; n < 400; n++) {
        plug();
        state_frame = 810;
        if (saves_state_save(GAME, 3, NULL)) { bad++; break; }
        state_frame = 811;
        fake.gone_after = fake_commands() + n;
        int r = saves_state_save(GAME, 3, NULL), why = saves_state_reason();
        int cut = fake.gone_after == 0 || usbms_platform_attached() == 0;
        fake.gone_after = 0;
        plug();
        state_loaded_frame = 0;
        int l = saves_state_load(GAME, 3, NULL);
        if (!l && state_loaded_frame == 811 && !state_garbage && (!r || why == VFS_DRIVE_UNCERTAIN)) was_new++;
        else if (!l && state_loaded_frame == 810 && !state_garbage && r) was_old++;
        else bad++;
        if (!cut) break;
    }
    printf("  a packed state cut at commands 1..%u: new %u, old %u, other %u\n", n, was_new, was_old, bad);
    CHECK(n > 6 && bad == 0 && was_old > 0 && was_new > 0);
    plug();
    state_kind = 0;
    saves_close();
}

void suite_run(void)
{
    test_lz4s();

    uint8_t a[SAVE_N], b[SAVE_N];
    saves_set_code(code_a);
    CHECK(run("mkdir -p " D "/files && truncate -s 0 " D "/drive.img && truncate -s 40M " D "/drive.img && "
              "mkfs.vfat -F 32 -s 1 -n SAVETEST " D "/drive.img >/dev/null && MTOOLS_SKIP_CHECK=1 mmd -i " D "/drive.img ::/nds") == 0);
    /* (what an earlier run left in the calculator's files folder) */
    static const char *const left[] = { HELD, HELD ".tmp", HELD ".part", HELD ".rollback", HELD ".mark",
                                        D "/files/Game.ndz.BBBE.sav.usb.tns", D "/files/Game.ndz.BBBE.sav.usb.tns.mark",
                                        D "/files/Other.ndz.AAAE.sav.usb.tns", D "/files/usbdrive.st.tns" };
    for (unsigned i = 0; i < sizeof left / sizeof *left; i++) remove(left[i]);
    /* review-usbdrive2 N14: a state's copy a reset left on the calculator (STAGE), removed at the run's first open */
    {
        FILE *st = fopen(D "/files/usbdrive.st.tns", "wb");
        fputs("half a state", st);
        fclose(st);
    }
    fake_scratch(1);
    nspire_drive_start();
    CHECK(nspire_drive_state() == DRIVE_NONE);
    plug();
    CHECK(usbfile_drive_live() && nspire_drive_state() == DRIVE_READY);

    /* 1. no save yet; the game saves A: on the drive at the safe point, nothing left on the calculator */
    saves_open(GAME);
    {
        struct stat sb;
        CHECK(stat(D "/files/usbdrive.st.tns", &sb) != 0);   /* (N14) */
    }
    CHECK_EQ_U32(loads, 0);
    fill(a, 1); memcpy(save_mem, a, SAVE_N); dirty = 1;
    saves_tick();
    CHECK(dirty);                         /* (no write in a game's frame for a game on the drive) */
    CHECK(saves_flush() == 0 && !dirty);
    CHECK(drive_save_is(a) == 1 && !held_there() && !saves_held());
    saves_close();
    saves_open(GAME);                     /* read back at the open */
    CHECK(loads == 1 && !memcmp(loaded, a, SAVE_N));

    /* 2. the drive out at the save: kept on the calculator, said; back: written at the next safe point */
    fill(b, 2); memcpy(save_mem, b, SAVE_N); dirty = 1;
    pull();
    said[0] = 0;
    CHECK(saves_flush() == 0 && !dirty && held_there() && saves_held());
    CHECK(strstr(said, "USB drive out") != NULL);
    plug();
    CHECK(saves_flush() == 0 && !held_there() && drive_save_is(b) == 1);

    /* 3. out at the game's end, the program quits; the next open with the drive: the kept one first, then played */
    fill(a, 3); memcpy(save_mem, a, SAVE_N); dirty = 1;
    pull();
    saves_close();
    CHECK(held_there());
    plug();
    loads = 0;
    saves_open(GAME);
    CHECK(!held_there() && drive_save_is(a) == 1 && loads == 1 && !memcmp(loaded, a, SAVE_N));

    /* 4. read-only and full drives keep it on the calculator; the open then plays the kept one */
    fill(b, 4); memcpy(save_mem, b, SAVE_N); dirty = 1;
    fake.write_protect = 1;
    said[0] = 0;
    CHECK(saves_flush() == 0 && held_there() && strstr(said, "read-only") != NULL && drive_save_is(a) == 1);
    saves_close();
    pull(); fake_plug(D "/drive.img"); fake.write_protect = 1; nspire_drive_poll();   /* (a protected drive plugged in) */
    loads = 0;
    saves_open(GAME);
    CHECK(held_there() && loads == 1 && !memcmp(loaded, b, SAVE_N));
    saves_close();
    plug();
    saves_open(GAME);
    CHECK(!held_there() && drive_save_is(b) == 1);
    saves_close();

    /* 5. the drive pulled at every command of the save's write in turn: old or new, whole, and never lost */
    unsigned n, cut_old = 0, cut_new = 0, bad = 0, lost = 0;
    for (n = 1; n < 200; n++) {
        fill(a, 5); fill(b, 6);
        /* the old save A on the drive */
        plug();
        saves_open(GAME);
        memcpy(save_mem, a, SAVE_N); dirty = 1;
        saves_flush();
        if (drive_save_is(a) != 1 || held_there()) { printf("  (n %u: A not on the drive: %d, held %d)\n", n, drive_save_is(a), held_there()); bad++; break; }
        /* B, cut at command n */
        memcpy(save_mem, b, SAVE_N); dirty = 1;
        fake.gone_after = fake_commands() + n;
        saves_flush();
        int cut = fake.gone_after == 0 || usbms_platform_attached() == 0;
        fake.gone_after = 0;
        saves_close();
        plug();
        /* the drive as the cut left it, its leftovers settled as a save: A or B, whole; not B: B on the calculator */
        usbfile_settle_checked(SAV, USBF_SAVE);
        if (drive_save_is(b) == 1) cut_new++;
        else if (drive_save_is(a) == 1) { cut_old++; if (!held_there()) lost++; }
        else { printf("  (n %u: neither A nor B: %d %d)\n", n, drive_save_is(a), drive_save_is(b)); bad++; }
        saves_open(GAME);   /* (the kept one written first) */
        saves_close();
        if (drive_save_is(b) != 1 || held_there()) { printf("  (n %u: after the open: B %d, held %d)\n", n, drive_save_is(b), held_there()); lost++; }
        if (!cut) break;    /* the whole write fitted before n: the sweep is done */
    }
    printf("  save write cut at commands 1..%u: new %u, old %u (the new one kept on the calculator), other %u, lost %u\n",
           n, cut_new, cut_old, bad, lost);
    CHECK(n > 5 && n < 200);
    CHECK_EQ_U32(bad, 0);
    CHECK_EQ_U32(lost, 0);
    remove(HELD);

    /* 6. a state copied to slot 1, pulled at every command in turn: after a replug the slot is old or new, whole */
    unsigned s_old = 0, s_new = 0, s_bad = 0;
    plug();
    saves_open(GAME);
    const unsigned load_phases = (1u << STATE_WAIT) | (1u << STATE_STAGE) | (1u << STATE_PAYLOAD);
    const unsigned save_phases = (1u << STATE_STAGE) | (1u << STATE_PAYLOAD) | (1u << STATE_COMMIT);
    state_timing timing = { .clock = platform_ticks };
    state_frame = 100;
    CHECK(saves_state_save(GAME, 1, &timing) == 0);
    CHECK_EQ_U32(timing.ran, save_phases);
    CHECK_EQ_U32(stream_saves, 1);
    CHECK_EQ_U32(path_saves, 0);
    state_loaded_frame = 0;
    timing = (state_timing) { .clock = platform_ticks };
    CHECK(saves_state_load(GAME, 1, &timing) == 0 && state_loaded_frame == 100);
    CHECK_EQ_U32(timing.ran, load_phases);
    state_frame = 200;
    for (int mode = STATE_WRITE_FAIL; mode <= STATE_WRITE_BAD_TAIL; mode++) {
        uint32_t tmp_size = 1;
        uint32_t written = fake.blocks_written;
        state_write_mode = mode;
        timing = (state_timing) { .clock = platform_ticks };
        CHECK(saves_state_save(GAME, 1, &timing) != 0);
        CHECK_EQ_U32(timing.ran, save_phases & ~(1u << STATE_COMMIT));
        CHECK(fake.blocks_written - written >= (STATE_N - LZ4S_BLOCK) / 512);   /* (the packer's last piece was not whole) */
        CHECK(usbfile_find(SLOT_ONE ".tmp", &tmp_size) == 0 || tmp_size == 0);
        CHECK(saves_state_load(GAME, 1, NULL) == 0 && state_loaded_frame == 100 && !state_garbage);
    }
    state_write_mode = STATE_WRITE_OK;
    fake.write_protect = 1;
    CHECK(saves_state_save(GAME, 1, NULL) != 0 && saves_state_reason() == VFS_DRIVE_PROTECTED);
    pull();
    plug();
    CHECK(saves_state_load(GAME, 1, NULL) == 0 && state_loaded_frame == 100 && !state_garbage);
    state_write_mode = STATE_WRITE_FAIL_SYNC;
    CHECK(saves_state_save(GAME, 1, NULL) != 0 && saves_state_reason() == VFS_DRIVE_FAILED);
    CHECK(fake.sync_failures == 0 && usbms_platform_attached() != 0);
    CHECK(usbfile_find(SLOT_ONE ".tmp", NULL) == 0);
    CHECK(saves_state_load(GAME, 1, NULL) == 0 && state_loaded_frame == 100 && !state_garbage);
    /* The SYNC before the slot's folder entry is written fails, and the drive refuses all writes from then on: the slot
     * is as it was, and that is certain. */
    fake.protect_after_sync_failure = 1;
    timing = (state_timing) { .clock = platform_ticks };
    CHECK(saves_state_save(GAME, 1, &timing) != 0 && saves_state_reason() == VFS_DRIVE_FAILED);
    CHECK_EQ_U32(timing.ran, save_phases);
    CHECK(fake.sync_failures == 0 && usbms_platform_attached() != 0);
    CHECK(usbfile_find(SLOT_ONE ".tmp", NULL) == 0);
    fake.protect_after_sync_failure = 0;
    pull();
    plug();
    CHECK(saves_state_load(GAME, 1, NULL) == 0 && state_loaded_frame == 100 && !state_garbage);
    /* The one after it: the entry may be on the medium or not, which the player is told. */
    fake.protect_after_sync_failure = 1;
    fake.sync_pass = 1;
    timing = (state_timing) { .clock = platform_ticks };
    CHECK(saves_state_save(GAME, 1, &timing) != 0 && saves_state_reason() == VFS_DRIVE_UNCERTAIN);
    CHECK_EQ_U32(timing.ran, save_phases);
    CHECK(fake.sync_failures == 0 && fake.sync_pass == 0 && usbms_platform_attached() != 0);
    CHECK(usbfile_find(SLOT_ONE ".tmp", NULL) == 0);
    fake.protect_after_sync_failure = 0;
    state_write_mode = STATE_WRITE_OK;
    pull();
    plug();
    CHECK(saves_state_load(GAME, 1, NULL) == 0 && state_loaded_frame == 200 && !state_garbage);
    for (n = 1; n < 2000; n++) {
        state_frame = 100;
        plug();
        if (saves_state_save(GAME, 1, NULL)) { s_bad++; break; }
        state_frame = 200;
        fake.gone_after = fake_commands() + n;
        int r = saves_state_save(GAME, 1, NULL), why = saves_state_reason();
        int cut = fake.gone_after == 0 || usbms_platform_attached() == 0;
        fake.gone_after = 0;
        plug();
        state_loaded_frame = 0;
        int l = saves_state_load(GAME, 1, NULL);
        /* (the new state there: said to be saved, or that it may be; never that the slot is as it was) */
        if (!l && state_loaded_frame == 200 && !state_garbage && (!r || why == VFS_DRIVE_UNCERTAIN)) s_new++;
        else if (!l && state_loaded_frame == 100 && !state_garbage && r) s_old++;
        else s_bad++;
        if (!cut) break;
    }
    printf("  state copy cut at commands 1..%u: new %u, old %u, other %u\n", n, s_new, s_old, s_bad);
    /* 300 KB state on 512 B-cluster FAT32 fits in ~16 SCSI commands with 4 KiB FAT write-behind
     * + deferred .tmp creation + atomic single-sector replace (down from ~55). */
    CHECK(n > 10 && n < 2000);
    CHECK_EQ_U32(s_bad, 0);
    /* a .tmp with a size that is no whole state (the part a full drive took) is dropped, the slot kept */
    {
        static uint8_t part[4096];
        memset(part, 0x5A, sizeof part);
        CHECK(vfs_put(SLOT_ONE ".tmp", part, sizeof part));
        state_loaded_frame = 0;
        CHECK(saves_state_load(GAME, 1, NULL) == 0 && state_loaded_frame == 200);
        CHECK(!usbfile_stat(SLOT_ONE ".tmp", NULL, NULL));
    }
    /* Leave less than a state free, verify that the short overwrite reaches
     * the drive, then use the same space again after the abort. */
    {
        static const uint8_t pad[65536];
        usbms_file_t *reserve = usbms_create("/reserve.bin");
        CHECK(reserve != NULL);
        if (reserve) {
            CHECK(usbms_write(reserve, pad, sizeof pad) == sizeof pad);
            CHECK(usbms_commit(reserve) == USBMS_OK);
        }
        usbms_file_t *filler = usbms_create("/fill.bin");
        CHECK(filler != NULL);
        if (filler) {
            long put = sizeof pad;
            for (unsigned block = 0; block <= 40 * 16 && put == sizeof pad; block++)
                put = usbms_write(filler, pad, sizeof pad);
            CHECK(put == USBMS_E_FULL);
            CHECK(usbms_commit(filler) == USBMS_E_FULL);
            state_frame = 300;
            CHECK(saves_state_save(GAME, 1, NULL) != 0 && saves_state_reason() == VFS_DRIVE_FULL);
            CHECK(saves_state_load(GAME, 1, NULL) == 0 && state_loaded_frame == 200 && !state_garbage);
            CHECK(usbms_remove("/reserve.bin") == USBMS_OK);
            uint32_t written = fake.blocks_written;
            CHECK(saves_state_save(GAME, 1, NULL) != 0 && saves_state_reason() == VFS_DRIVE_FULL);
            CHECK(fake.blocks_written - written >= sizeof pad / 512);
            uint32_t tmp_size = 1;
            CHECK(usbfile_find(SLOT_ONE ".tmp", &tmp_size) == 0 || tmp_size == 0);
            CHECK(saves_state_load(GAME, 1, NULL) == 0 && state_loaded_frame == 200 && !state_garbage);
            reserve = usbms_create("/reserve.bin");
            CHECK(reserve != NULL);
            if (reserve) {
                CHECK(usbms_write(reserve, pad, sizeof pad) == sizeof pad);
                CHECK(usbms_commit(reserve) == USBMS_OK);
                CHECK(usbms_remove("/reserve.bin") == USBMS_OK);
            }
            CHECK(usbms_remove("/fill.bin") == USBMS_OK);
        }
    }
    /* Check both load paths at every disconnect point. The core may only see
     * the complete state. */
    for (int staged = 0; staged <= 1; staged++) {
        unsigned whole = 0, none = 0, half = 0;
        saves_test_refuse_load_memory = staged;
        for (n = 1; n < 400; n++) {
            plug();
            machine_damaged = 0;
            state_loaded_frame = 0;
            fake.gone_after = fake_commands() + n;
            int l = saves_state_load(GAME, 1, NULL);
            int cut = fake.gone_after == 0 || usbms_platform_attached() == 0;
            fake.gone_after = 0;
            if (l == 0 && state_loaded_frame == 200 && !state_garbage && !machine_damaged) whole++;
            else if (l == -1 && !machine_damaged && saves_state_reason() != STATE_EMPTY) none++;
            else half++;
            if (!cut) break;
        }
        printf("  %s state load cut at commands 1..%u: whole %u, not loaded %u, half %u\n",
               staged ? "staged" : "RAM", n, whole, none, half);
        CHECK(n > 3 && n < 400 && none > 0);
        CHECK_EQ_U32(half, 0);
        plug();
        CHECK(saves_state_load(GAME, 4, NULL) == -1 && saves_state_reason() == STATE_EMPTY);   /* (N15: empty is empty) */
    }
    unsigned before_copy = drive_calls, before_return = drive_returns;
    CHECK(usbfile_get_to(SLOT_ONE, D "/files/usbdrive.st.tns") == 0);
    CHECK_EQ_U32(drive_calls - before_copy, 6);  /* One open and five reads for 300,000 bytes. */
    CHECK_EQ_U32(drive_returns - before_return, 6);
    CHECK(remove(D "/files/usbdrive.st.tns") == 0);
    /* A flash write can fail after a successful USB read. The staged bytes
     * must be discarded before a retry, and must never reach the core. */
    {
        struct rlimit old_limit;
        void (*old_handler)(int) = signal(SIGXFSZ, SIG_IGN);
        CHECK(old_handler != SIG_ERR);
        CHECK(getrlimit(RLIMIT_FSIZE, &old_limit) == 0);
        struct rlimit limit = { STATE_N - 1, old_limit.rlim_max };
        CHECK(setrlimit(RLIMIT_FSIZE, &limit) == 0);
        state_loaded_frame = 0;
        timing = (state_timing) { .clock = platform_ticks };
        CHECK(saves_state_load(GAME, 1, &timing) == -1 && !state_loaded_frame && !machine_damaged);
        CHECK_EQ_U32(timing.ran, load_phases & ~(1u << STATE_PAYLOAD));
        CHECK(access(D "/files/usbdrive.st.tns", F_OK) != 0);
        CHECK(setrlimit(RLIMIT_FSIZE, &old_limit) == 0);
        CHECK(signal(SIGXFSZ, old_handler) != SIG_ERR);
        timing = (state_timing) { .clock = platform_ticks };
        CHECK(saves_state_load(GAME, 1, &timing) == 0 && state_loaded_frame == 200 && !state_garbage);
        CHECK_EQ_U32(timing.ran, load_phases);
    }
    saves_test_refuse_load_memory = 0;
    /* no drive: the state save fails at once and says why */
    pull();
    CHECK(saves_state_save(GAME, 2, NULL) != 0 && saves_state_reason() == VFS_DRIVE_GONE);
    plug();

    /* 7. the pulled drive's leave: the core's save kept on the calculator now; a game that read 0xFF writes nothing */
    fill(a, 7); memcpy(save_mem, a, SAVE_N); dirty = 1;
    pull();
    CHECK(saves_hold_now() == 1 && held_there() && !dirty);
    saves_drop();
    fill(b, 8); memcpy(save_mem, b, SAVE_N); dirty = 1;   /* (what the game did on 0xFF reads) */
    CHECK(saves_flush_wait() == 0 && dirty);
    saves_close();
    {
        FILE *f = fopen(HELD, "rb");
        static uint8_t h[SAVE_N];
        CHECK(f && fread(h, 1, SAVE_N, f) == SAVE_N && !memcmp(h, a, SAVE_N));
        if (f) fclose(f);
    }
    plug();
    dirty = 0;
    saves_open(GAME);
    CHECK(!held_there() && drive_save_is(a) == 1);
    saves_close();

    /* review-usbdrive 14: a folder with the save's name is an error: saving off for that game, said, nothing written
     * (and usbfile_put_from refuses such a name: E_EXIST, nothing left as .tmp) */
    {
        CHECK(vfs_mkdir("usb:/zNDS4NSPIRE_files/Other.ndz.sav.tns") == 0);
        said[0] = 0;
        saves_open("usb:/nds/Other.ndz");
        CHECK(strstr(said, "not read yet") != NULL);   /* (review-usbdrive2 N4: not told; kept on the calculator) */
        fill(a, 9); memcpy(save_mem, a, SAVE_N); dirty = 1;
        CHECK(saves_flush() == 0 && !dirty);
        struct stat st;
        CHECK(stat(D "/files/Other.ndz.AAAE.sav.usb.tns", &st) == 0);
        /* the retries at the safe points fail (a folder stays a folder): the save stays on the calculator, said */
        said[0] = 0;
        (void) saves_flush();
        (void) saves_flush();
        CHECK(strstr(said, "stays on calculator") != NULL);
        saves_close();
        CHECK(stat(D "/files/Other.ndz.AAAE.sav.usb.tns", &st) == 0);
        remove(D "/files/Other.ndz.AAAE.sav.usb.tns");
        remove(D "/files/Other.ndz.AAAE.sav.usb.tns.mark");
        FILE *t = fopen(D "/t.sav", "wb");
        fwrite(a, 1, SAVE_N, t);
        fclose(t);
        CHECK(usbfile_put_from(D "/t.sav", "usb:/zNDS4NSPIRE_files/Other.ndz.sav.tns", USBF_SAVE) == VFS_DRIVE_FAILED);
        CHECK(!usbfile_stat("usb:/zNDS4NSPIRE_files/Other.ndz.sav.tns.tmp", NULL, NULL));   /* (no .tmp left behind) */
        dirty = 0;
    }

    /* ---- the review's findings (review-usbdrive.md) ---- */
    uint8_t c3[SAVE_N];
    #define GAME2 "usb:/nds/hack/Game.ndz"
    #define SAV2 "usb:/zNDS4NSPIRE_files/Game.ndz~BBBE.sav.tns"
    remove(HELD);
    remove(HELD ".mark");
    plug();
    /* 2: a drive save that can't be read is no "no save": saving off for the session, said, the drive's left alone */
    saves_set_code(code_a);
    saves_open(GAME);
    fill(a, 20); memcpy(save_mem, a, SAVE_N); dirty = 1;
    CHECK(saves_flush() == 0 && drive_save_is(a) == 1);
    saves_close();
    /* review-usbdrive2 N4: a passing "can't tell" at the open (a stall): not read yet, said; the game's saves kept on the
     * calculator; the drive tried again at the next safe point: told then, the drive's own save stays the game's and
     * this session's is kept beside it as "(other N)", both named. Re-mount cleanly so the read cache is cold before
     * stalling (with msfs's tighter allocation the whole save set otherwise stays hot in usbms's 4x64 KB cache). */
    pull(); plug();
    CHECK(usbfile_drive_live());
    fake.stall = 1;
    said[0] = 0; loads = 0;
    saves_open(GAME);
    CHECK(strstr(said, "not read yet") != NULL && loads == 0);
    fill(b, 21); memcpy(save_mem, b, SAVE_N); dirty = 1;
    CHECK(saves_flush() == 0 && !dirty && held_there());
    pull();
    plug();
    said[0] = 0;
    CHECK(saves_flush() == 0 && !held_there());
    CHECK(drive_save_is(a) == 1 && strstr(said, "Two saves: drive's used, other: (other 1)") != NULL);
    {
        usbfile *o = usbfile_open("usb:/zNDS4NSPIRE_files/Game.ndz (other 1).sav.tns");
        static uint8_t ob[SAVE_N];
        CHECK(o && !usbfile_read(o, 0, ob, SAVE_N) && !memcmp(ob, b, SAVE_N));
        usbfile_close(o);
    }
    /* review-usbdrive3 R1 (the reviewer's probe): after "(other 1)", one more save in the game (HELD and MARK), then a
     * reset (no close) and the next open: the drive's own save is never replaced by the line that began empty */
    {
        static uint8_t c[SAVE_N];
        fill(c, 23); memcpy(save_mem, c, SAVE_N); dirty = 1;
        for (int i = 0; i < 62; i++) saves_tick();
        CHECK(held_there() && drive_save_is(a) == 1);
        said[0] = 0;
        loads = 0;
        saves_open(GAME);   /* (the next run: no saves_close, as after a reset or a freeze) */
        CHECK(drive_save_is(a) == 1 && drive_save_is(c) != 1 && !held_there());
        CHECK(loads == 2 && !memcmp(loaded, a, SAVE_N) && strstr(said, "Two saves: drive's used") != NULL);
        CHECK(vfs_remove("usb:/zNDS4NSPIRE_files/Game.ndz (other 2).sav.tns") == 0);
    }
    saves_close();
    CHECK(vfs_remove("usb:/zNDS4NSPIRE_files/Game.ndz (other 1).sav.tns") == 0);
    /* review-usbdrive3 R2 (the reviewer's probe 2): the drive's save x (MARK x); an in-game save y kept as HELD; a
     * reset; the next open can't tell the drive: at the safe point the ordinary reconcile puts y (the newest) */
    {
        static uint8_t x[SAVE_N], y[SAVE_N];
        dirty = 0;
        saves_open(GAME);
        fill(x, 36); memcpy(save_mem, x, SAVE_N); dirty = 1;
        CHECK(saves_flush() == 0 && drive_save_is(x) == 1);
        fill(y, 37); memcpy(save_mem, y, SAVE_N); dirty = 1;
        for (int i = 0; i < 62; i++) saves_tick();
        CHECK(held_there());
        pull();
        said[0] = 0;
        saves_open(GAME);   /* (after a reset; the drive can't be told at the open) */
        CHECK(strstr(said, "not read yet") != NULL);
        pull(); plug();
        said[0] = 0;
        CHECK(saves_flush() == 0);
        CHECK(drive_save_is(y) == 1 && !held_there() && strstr(said, "Two saves") == NULL);
        CHECK(usbfile_find("usb:/zNDS4NSPIRE_files/Game.ndz (other 1).sav.tns", NULL) == 0);
        saves_close();
        CHECK(vfs_put(SAV, a, SAVE_N));   /* (the drive's save as the next block expects it) */
    }
    dirty = 0;
    /* 3: the 60-frame rule writes the kept copy on the calculator in the game, the drive only at a safe point */
    saves_open(GAME);
    fill(b, 22); memcpy(save_mem, b, SAVE_N); dirty = 1;
    for (int i = 0; i < 62; i++) saves_tick();
    CHECK(!dirty && held_there() && drive_save_is(a) == 1);
    CHECK(saves_flush() == 0 && !held_there() && drive_save_is(b) == 1);
    saves_close();
    /* 2 and 4: a kept copy left in its replace's rename window (HELD.tmp, no HELD): recovered, loaded first, then
     * written (with the drive out: still loaded, still kept) */
    {
        /* (its MARK beside it, written before it as saves.c does: the drive's b) */
        uint32_t m[4] = { 0x4B52414Du, 1, SAVE_N, usbfile_crc32(0, b, SAVE_N) };
        FILE *mk = fopen(HELD ".mark", "wb");
        fwrite(m, 4, 4, mk);
        fclose(mk);
        FILE *t = fopen(HELD ".tmp", "wb");
        fill(a, 23);
        fwrite(a, 1, SAVE_N, t);
        fclose(t);
        loads = 0;
        saves_open(GAME);
        CHECK(loads == 1 && !memcmp(loaded, a, SAVE_N) && !held_there() && drive_save_is(a) == 1);
        saves_close();
    }
    /* 6: another game of the same file name (another code): its own files ("~CODE"), the first game's untouched */
    saves_set_code(code_b);
    loads = 0;
    saves_open(GAME2);
    CHECK(loads == 0);
    {
        char p2[600];
        saves_battery_path(GAME2, p2, sizeof p2);
        CHECK(!strcmp(p2, SAV2));
    }
    fill(b, 24); memcpy(save_mem, b, SAVE_N); dirty = 1;
    CHECK(saves_flush() == 0 && drive_save_is(a) == 1 && usbfile_find(SAV2, NULL) == 1);
    saves_close();
    saves_set_code(code_a);
    /* 7: a kept copy whose drive save was changed meanwhile by another writer: both kept, told once */
    saves_open(GAME);   /* (the drive's A read: MARK = A) */
    fill(b, 25); memcpy(save_mem, b, SAVE_N); dirty = 1;
    pull();
    CHECK(saves_flush() == 0 && held_there());
    saves_close();
    plug();
    fill(c3, 26);
    CHECK(vfs_put(SAV, c3, SAVE_N));   /* (a PC wrote its own save of the game onto the drive) */
    said[0] = 0;
    loads = 0;
    saves_open(GAME);
    /* (review-usbdrive2 6/7/N16: the drive's changed since MARK: it is the newer, used; the kept one beside it) */
    CHECK(loads == 2 && !memcmp(loaded, c3, SAVE_N));
    CHECK(strstr(said, "Two saves: drive's used, other: (other 1)") != NULL && !held_there() && drive_save_is(c3) == 1);
    {
        usbfile *o = usbfile_open("usb:/zNDS4NSPIRE_files/Game.ndz (other 1).sav.tns");
        static uint8_t ob[SAVE_N];
        CHECK(o && !usbfile_read(o, 0, ob, SAVE_N) && !memcmp(ob, b, SAVE_N));
        usbfile_close(o);
    }
    saves_close();
    /* 16: the drive swapped for another with its own save of the game in the middle of a session: kept as well */
    saves_open(GAME);
    fill(c3, 27);
    CHECK(vfs_put(SAV, c3, SAVE_N));   /* (another drive's save of the game, met after a replug) */
    fill(a, 28); memcpy(save_mem, a, SAVE_N); dirty = 1;
    said[0] = 0;
    CHECK(saves_flush() == 0 && drive_save_is(a) == 1 && !held_there());
    CHECK(strstr(said, "Two saves: calc's used, other: (other 2)") != NULL);   /* (in a session: the one it plays) */
    CHECK(usbfile_find("usb:/zNDS4NSPIRE_files/Game.ndz (other 2).sav.tns", NULL) == 1);
    CHECK(usbfile_find("usb:/zNDS4NSPIRE_files/Game.ndz (other 3).sav.tns", NULL) == 0);
    saves_close();

    /* ---- review-usbdrive2 ---- */
    /* N9: the drive lost its save (deleted on the PC) while MARK says it had one: the kept copy goes there, said once */
    saves_open(GAME);
    fill(a, 30); memcpy(save_mem, a, SAVE_N); dirty = 1;
    pull();
    CHECK(saves_flush() == 0 && held_there());
    plug();
    CHECK(vfs_remove(SAV) == 0);
    said[0] = 0;
    CHECK(saves_flush() == 0 && !held_there() && drive_save_is(a) == 1);
    CHECK(strstr(said, "Drive's save was gone: this one written") != NULL);
    saves_close();
    /* N3: two games of one file name on two drives (the second drive's .id names its own game): the first one's kept
     * copy is never loaded into the second, and survives it */
    saves_open(GAME);
    fill(a, 31); memcpy(save_mem, a, SAVE_N); dirty = 1;
    pull();
    saves_close();                                   /* (game A left with its save kept on the calculator) */
    CHECK(held_there());
    plug();
    CHECK(vfs_put("usb:/zNDS4NSPIRE_files/Game.ndz.id", code_b, 4));   /* ("drive 2": the name is B's there) */
    fill(b, 32);
    CHECK(vfs_put(SAV, b, SAVE_N));
    saves_set_code(code_b);
    loads = 0;
    saves_open(GAME);
    CHECK(loads == 1 && !memcmp(loaded, b, SAVE_N));   /* (B's own save; A's kept copy not loaded) */
    fill(c3, 33); memcpy(save_mem, c3, SAVE_N); dirty = 1;
    CHECK(saves_flush() == 0 && drive_save_is(c3) == 1);
    saves_close();
    CHECK(held_there());                             /* (A's kept copy as it was) */
    {
        FILE *f = fopen(HELD, "rb");
        static uint8_t h[SAVE_N];
        CHECK(f && fread(h, 1, SAVE_N, f) == SAVE_N && !memcmp(h, a, SAVE_N));
        if (f) fclose(f);
    }
    remove(HELD);
    remove(HELD ".mark");
    saves_set_code(code_a);
    /* review-usbdrive3 R4: a save under the name and no .id (copied onto the drive by hand): gpSP's rule, the name is
     * claimed: the save is used and gets its .id at the open */
    CHECK(vfs_remove("usb:/zNDS4NSPIRE_files/Game.ndz.id") == 0);
    fill(b, 35);
    CHECK(vfs_put(SAV, b, SAVE_N));
    loads = 0;
    saves_open(GAME);
    {
        char p2[600];
        saves_battery_path(GAME, p2, sizeof p2);
        CHECK(!strcmp(p2, SAV));
    }
    CHECK(loads == 1 && !memcmp(loaded, b, SAVE_N));
    CHECK(usbfile_find("usb:/zNDS4NSPIRE_files/Game.ndz.id", NULL) == 1);
    saves_close();
    /* N10: the name claimed before its first save: a new name's first save cut at every command in turn never leaves a
     * save without its .id */
    {
        unsigned bad = 0, k;
        for (k = 1; k < 200; k++) {
            plug();
            (void) vfs_remove("usb:/zNDS4NSPIRE_files/New.ndz.id");
            (void) vfs_remove("usb:/zNDS4NSPIRE_files/New.ndz.sav.tns");
            remove(D "/files/New.ndz.AAAE.sav.usb.tns");
            remove(D "/files/New.ndz.AAAE.sav.usb.tns.mark");
            saves_open("usb:/nds/New.ndz");
            fill(a, 34); memcpy(save_mem, a, SAVE_N); dirty = 1;
            fake.gone_after = fake_commands() + k;
            (void) saves_flush();
            int cut = fake.gone_after == 0 || usbms_platform_attached() == 0;
            fake.gone_after = 0;
            saves_close();
            plug();
            if (usbfile_find("usb:/zNDS4NSPIRE_files/New.ndz.sav.tns", NULL) == 1 &&
                usbfile_find("usb:/zNDS4NSPIRE_files/New.ndz.id", NULL) != 1) bad++;
            if (!cut) break;
        }
        printf("  a new name's first save cut at commands 1..%u: a save without its .id %u\n", k, bad);
        CHECK(k > 3 && k < 200);
        CHECK_EQ_U32(bad, 0);
        remove(D "/files/New.ndz.AAAE.sav.usb.tns");
        remove(D "/files/New.ndz.AAAE.sav.usb.tns.mark");
        dirty = 0;
    }

    /* review-usbdrive3 R3: a drive state's load through STAGE (no memory for it) waits for a busy USB tree first and
     * ends its clock: no calculator write while busy */
    {
        unsigned b0, f0, w0, b1, f1, w1;
        plug();
        saves_open(GAME);
        state_frame = 400;
        CHECK(saves_state_save(GAME, 3, NULL) == 0);
        dev_quiet_counts(&b0, &f0, &w0);
        saves_test_refuse_load_memory = 1;
        busy_ticks = 50;
        menu_ticks = 0;
        state_loaded_frame = 0;
        timing = (state_timing) { .clock = platform_ticks };
        CHECK(saves_state_load(GAME, 3, &timing) == 0 && state_loaded_frame == 400);
        CHECK_EQ_U32(timing.ran, load_phases);
        CHECK(timing.ticks[STATE_WAIT] >= 50 * (TICK_HZ / 100));
        CHECK(timing.ticks[STATE_STAGE] < timing.ticks[STATE_WAIT]);
        saves_test_refuse_load_memory = 0;
        dev_quiet_counts(&b1, &f1, &w1);
        CHECK(menu_ticks >= 50 && busy_ticks == 0);   /* (it waited for the tree) */
        CHECK_EQ_U32(w1, w0);                         /* (the STAGE copy not written while busy) */
        CHECK_EQ_U32(f1, f0);
        busy_ticks = 3;                               /* (the clock was ended: a new wait starts anew, not "forced") */
        CHECK(dev_quiet_wait(QW_STATE) == 1);
        dev_quiet_done(QW_STATE);
        saves_close();
    }
    test_packed_state();

    /* The longest name the list shows (gamelist.h GAME_FILE_MAX): its battery save, kept copy, states and .id, over a
     * replug. Nothing it is made into is cut to another game's name. */
    {
        static uint8_t back[SAVE_N];
        char game[300] = "usb:/nds/", near_[300];
        for (int i = 0; i < 73; i++) strcat(game, "\xE6\xBC\xA2");
        strcat(game, "A.ndz");
        CHECK(strlen(game) - 9 == GAME_FILE_MAX);
        strcpy(near_, game);
        near_[strlen(near_) - 5] = 'B';           /* (the same but for its last letter) */
        for (int k = 0; k < 2; k++) {
            saves_open(k ? near_ : game);
            fill(back, 90 + k); memcpy(save_mem, back, SAVE_N); dirty = 1;
            CHECK(saves_flush() == 0);
            state_frame = 700 + k;
            CHECK(saves_state_save(k ? near_ : game, 2, NULL) == 0);
            saves_close();
        }
        pull();
        plug();
        for (int k = 0; k < 2; k++) {
            memset(loaded, 0, SAVE_N);
            saves_open(k ? near_ : game);
            fill(back, 90 + k);
            CHECK(!memcmp(loaded, back, SAVE_N));
            CHECK(saves_state_load(k ? near_ : game, 2, NULL) == 0 && state_loaded_frame == 700u + k);
            saves_close();
        }
    }

    /* review-usbdrive3 R5: a state saved under a new name claims it (its .id) as a battery save does */
    {
        (void) vfs_remove("usb:/zNDS4NSPIRE_files/Stately.ndz.id");
        saves_open("usb:/nds/Stately.ndz");
        state_frame = 500;
        CHECK(saves_state_save("usb:/nds/Stately.ndz", 1, NULL) == 0);
        CHECK(usbfile_find("usb:/zNDS4NSPIRE_files/Stately.ndz.id", NULL) == 1);
        saves_close();
    }

    /* A claim whose first SYNC failed left nothing on the drive: the next save claims the name. */
    {
        const char *game = "usb:/nds/ClaimAgain.ndz", *id = "usb:/zNDS4NSPIRE_files/ClaimAgain.ndz.id";
        saves_open(game);
        fake.sync_failures = 2;
        CHECK(saves_state_save(game, 1, NULL) != 0);
        CHECK(usbfile_find(id, NULL) == 0 && usbfile_find("usb:/zNDS4NSPIRE_files/ClaimAgain.ndz.id.tmp", NULL) == 0);
        CHECK(saves_state_save(game, 1, NULL) == 0 && usbfile_find(id, NULL) == 1);
        saves_close();
    }
    /* A complete claim can be on the drive though the save that made it failed: its second SYNC refused, or (whole, as
     * "<name>.id.tmp") left by an earlier version. Reuse it on retry and after a replug. */
    for (int left = 0; left < 2; left++) {
        const char *game = left ? "usb:/nds/ClaimLeft.ndz" : "usb:/nds/ClaimRetry.ndz";
        const char *id = left ? "usb:/zNDS4NSPIRE_files/ClaimLeft.ndz.id" : "usb:/zNDS4NSPIRE_files/ClaimRetry.ndz.id";
        const char *tmp = left ? "usb:/zNDS4NSPIRE_files/ClaimLeft.ndz.id.tmp" : "usb:/zNDS4NSPIRE_files/ClaimRetry.ndz.id.tmp";
        uint32_t size = 0;
        unsigned writes = vfs_drive_writes(), sectors = fake.blocks_written;
        saves_open(game);
        CHECK_EQ_U32(vfs_drive_writes(), writes);
        CHECK_EQ_U32(fake.blocks_written, sectors);
        if (left) {
            CHECK(vfs_put(tmp, code_a, sizeof code_a));
        } else {
            fake.sync_failures = 2;
            fake.sync_pass = 1;
            CHECK(saves_state_save(game, 1, NULL) != 0);
        }
        CHECK(usbfile_find(id, NULL) == !left);
        CHECK(usbfile_find(left ? tmp : id, &size) == 1 && size == sizeof code_a);
        pull();
        plug();
        writes = vfs_drive_writes();
        uint32_t commands = fake_commands();
        sectors = fake.blocks_written;
        CHECK(saves_state_save(game, 1, NULL) == 0);
        printf("  claim retry and state save: %u USB commands, %u sectors written\n",
               (unsigned) (fake_commands() - commands), (unsigned) (fake.blocks_written - sectors));
        CHECK_EQ_U32(vfs_drive_writes(), writes);
        CHECK(usbfile_find(id, NULL) == 1 && usbfile_find(tmp, NULL) == 0);
        saves_close();
        pull();
        plug();
        saves_open(game);
        timing = (state_timing) { .clock = platform_ticks };
        CHECK(saves_state_save(game, 2, &timing) == 0);
        CHECK(!(timing.ran & (1u << STATE_CLAIM)));
        saves_close();
    }
    {
        const char *game = "usb:/nds/ClaimCollision.ndz";
        const char *id = "usb:/zNDS4NSPIRE_files/ClaimCollision.ndz.id";
        const char *slot = "usb:/zNDS4NSPIRE_files/ClaimCollision.ndz.st1.tns";
        const char *tagged = "usb:/zNDS4NSPIRE_files/ClaimCollision.ndz~BBBE.st1.tns";
        saves_open(game);
        fake.sync_failures = 2;
        fake.sync_pass = 1;
        CHECK(saves_state_save(game, 1, NULL) != 0);
        saves_close();
        pull();
        plug();
        saves_set_code(code_b);
        saves_open(game);
        CHECK(saves_state_save(game, 1, NULL) == 0);
        CHECK(usbfile_find(tagged, NULL) == 1 && usbfile_find(slot, NULL) == 0);
        uint8_t code[4];
        usbfile *owner = usbfile_open(id);
        CHECK(owner && !usbfile_read(owner, 0, code, sizeof code) && !memcmp(code, code_a, sizeof code));
        usbfile_close(owner);
        saves_close();
        saves_set_code(code_a);
    }
    {
        const char *game = "usb:/nds/ClaimSwap.ndz";
        const char *id = "usb:/zNDS4NSPIRE_files/ClaimSwap.ndz.id";
        const char *tmp = "usb:/zNDS4NSPIRE_files/ClaimSwap.ndz.id.tmp";
        const char *slot = "usb:/zNDS4NSPIRE_files/ClaimSwap.ndz.st1.tns";
        CHECK(vfs_put(tmp, code_a, sizeof code_a - 1));
        saves_open(game);
        CHECK(usbfile_find(tmp, NULL) == 0 && usbfile_find(id, NULL) == 0);
        pull();
        plug();
        CHECK(vfs_put(id, code_b, sizeof code_b));   /* a replacement drive with an established owner */
        unsigned writes = vfs_drive_writes();
        CHECK(saves_state_save(game, 1, NULL) != 0);
        CHECK_EQ_U32(vfs_drive_writes(), writes);
        CHECK(usbfile_find(slot, NULL) == 0);
        uint8_t code[4];
        usbfile *owner = usbfile_open(id);
        CHECK(owner && !usbfile_read(owner, 0, code, sizeof code) && !memcmp(code, code_b, sizeof code));
        usbfile_close(owner);
        saves_close();
    }

    /* Issue #91 (B1): drive out and calculator flash full: HELD write fails, reports once, backs off and retries,
     * succeeds when calculator space returns, and moves to the drive once replugged. */
    {
        struct rlimit old_limit;
        void (*old_handler)(int) = signal(SIGXFSZ, SIG_IGN);
        CHECK(old_handler != SIG_ERR);
        CHECK(getrlimit(RLIMIT_FSIZE, &old_limit) == 0);
        struct rlimit limit = { SAVE_N - 1, old_limit.rlim_max };

        plug();
        saves_open(GAME);
        fill(a, 41); memcpy(save_mem, a, SAVE_N); dirty = 1;
        CHECK(saves_flush() == 0 && drive_save_is(a) == 1 && !saves_unsaved());

        fill(b, 42); memcpy(save_mem, b, SAVE_N); dirty = 1;
        pull();
        said[0] = 0;
        CHECK(setrlimit(RLIMIT_FSIZE, &limit) == 0);
        CHECK(saves_flush() == -1 && saves_unsaved() && !held_there());
        CHECK(strstr(said, "Calculator full: the save is not written") != NULL);
        /* Notice is shown once while still failing. */
        said[0] = 0;
        CHECK(saves_flush() == -1 && saves_unsaved() && said[0] == 0);
        /* Room returns: in-frame retry writes HELD, then replug + flush writes to the drive. */
        CHECK(setrlimit(RLIMIT_FSIZE, &old_limit) == 0);
        for (int i = 0; i < 400 && !held_there(); i++) saves_tick();
        CHECK(held_there() && !saves_unsaved());

        /* with an older HELD already present and drive out, a failed HELD write must NOT
         * show "save kept on the calculator" (put_held must not run after flush_core failed). */
        fill(c3, 43); memcpy(save_mem, c3, SAVE_N); dirty = 1;
        said[0] = 0;
        CHECK(setrlimit(RLIMIT_FSIZE, &limit) == 0);
        CHECK(saves_flush() == -1 && saves_unsaved());
        CHECK(strstr(said, "Calculator full: the save is not written") != NULL);
        CHECK(strstr(said, "save kept on the calculator") == NULL);

        CHECK(setrlimit(RLIMIT_FSIZE, &old_limit) == 0);
        plug();
        CHECK(saves_flush() == 0 && !held_there() && drive_save_is(c3) == 1);

        /* a successful USB state load clears bj.retry after a failed HELD write. */
        state_frame = 77;
        CHECK(saves_state_save(GAME, 1, NULL) == 0);
        fill(a, 44); memcpy(save_mem, a, SAVE_N); dirty = 1;
        CHECK(setrlimit(RLIMIT_FSIZE, &limit) == 0);
        CHECK(saves_flush() == -1 && saves_unsaved());
        CHECK(setrlimit(RLIMIT_FSIZE, &old_limit) == 0);
        CHECK(signal(SIGXFSZ, old_handler) != SIG_ERR);
        fill(b, 45); memcpy(save_mem, b, SAVE_N); dirty = 0;   /* simulate state's older save loaded into RAM */
        CHECK(saves_state_load(GAME, 1, NULL) == 0);
        CHECK(!saves_unsaved());
        CHECK(saves_flush() == 0 && !held_there() && drive_save_is(c3) == 1);
        saves_close();

        /* saves_hold_now() rename failure after nds_core_backup_flush clears dirty must set bj.retry = 1,
         * so choosing Wait and retrying Leave or replugging the drive still persists the save. */
        {
            char tmp_h[600], blk_h[640];
            snprintf(tmp_h, sizeof tmp_h, "%s.tmp", HELD);
            snprintf(blk_h, sizeof blk_h, "%s/block", tmp_h);
            remove(blk_h); rmdir(tmp_h);
            plug();
            saves_open(GAME);
            fill(a, 71); memcpy(save_mem, a, SAVE_N); dirty = 1;
            CHECK(saves_flush() == 0 && drive_save_is(a) == 1);
            fill(b, 72); memcpy(save_mem, b, SAVE_N); dirty = 1;
            pull();
            CHECK(mkdir(tmp_h, 0777) == 0);
            { FILE *bf = fopen(blk_h, "wb"); CHECK(bf != NULL); if (bf) { fputc('x', bf); fclose(bf); } }
            /* write_held writes HELD.part (clearing dirty), then rename(part, tmp) fails -> -1 AND saves_unsaved() */
            CHECK(saves_hold_now() == -1);
            CHECK(!dirty && saves_unsaved() && !held_there());
            /* Simulate Wait + space/unblock -> retry saves_hold_now() succeeds, then replug + flush writes to drive */
            remove(blk_h);
            CHECK(rmdir(tmp_h) == 0);
            CHECK(saves_hold_now() == 1);
            CHECK(held_there() && !saves_unsaved());
            plug();
            CHECK(saves_flush() == 0 && !held_there() && drive_save_is(b) == 1);
            saves_close();
        }

        /* an empty (0 B) or cut-off save on the drive must not beat a whole one kept on the calculator,
         * even when .mark is missing. */
        for (int drop_mark = 0; drop_mark < 2; drop_mark++) {
            for (int bad_len = 0; bad_len <= 4096; bad_len += 4096) {
                plug();
                saves_open(GAME);
                fill(a, 50 + drop_mark * 4 + bad_len / 4096); memcpy(save_mem, a, SAVE_N); dirty = 1;
                CHECK(saves_flush() == 0 && drive_save_is(a) == 1);
                fill(b, 60 + drop_mark * 4 + bad_len / 4096); memcpy(save_mem, b, SAVE_N); dirty = 1;
                pull();
                CHECK(saves_flush() == 0 && held_there());
                saves_close();
                if (drop_mark) remove(HELD ".mark");

                plug();
                uint8_t trunc[4096];
                memset(trunc, 0xEE, sizeof trunc);
                CHECK(vfs_put(SAV, trunc, (uint32_t) bad_len));
                memset(loaded, 0, SAVE_N);
                saves_open(GAME);
                CHECK(!memcmp(loaded, b, SAVE_N));
                CHECK(drive_save_is(b) == 1 && !held_there());
                saves_close();
            }
        }
    }

    /* the driver's stop: no drive callback left, nothing of the drive held */
    CHECK(nspire_drive_stop_within(1000) == 0 && nspire_drive_state() == DRIVE_OFF);
    fake_scratch(0);
}
