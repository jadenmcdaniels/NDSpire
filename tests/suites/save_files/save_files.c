/* save_files: battery saves of every kind a player can have, through the real core and a program that saves as games do
 * (saver.c). Issue #92's list: a save as it is, padded to 64 KB and 512 KB with 0x00 and with 0xFF, with DeSmuME's footer,
 * cut short, empty and none at all, for a game whose chip gamedb.bin knows and for one it does not know. After each: what
 * the game read, its own next save, and the file's bytes. Then the frontend (build/pc/nds4nspire): the question before an
 * unwritten save is lost (issue #91), and a file that is no save stays as it is. No ROM is needed: CI runs this. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include "check.h"
#include "fe_api.h"
#include "devices.h"

#define D "build/tests/save_files"
#define KB 1024u
#define MAXS (512 * KB)
enum { REC = 0x40, FRAMES = 60 };

static uint8_t rom[0x8000];
uint32_t rom_size(void) { return sizeof rom; }
int32_t rom_read(uint32_t off, void *dst, uint32_t len)
{
    if (off >= sizeof rom) return 0;
    if (len > sizeof rom - off) len = (uint32_t) sizeof rom - off;
    memcpy(dst, rom + off, len);
    return (int32_t) len;
}
int fe_vblank(const nds_frame_t *f) { (void) f; return 0; }
static int32_t db_says;
static int32_t db(const uint8_t *h, uint32_t n) { (void) h; (void) n; return db_says; }
int fe_api5_test_spi_autodetect(void);

/* ---- the game ---- */
typedef struct { const char *name; uint32_t size, width, wcmd, begin; } chip_t;
static void w32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t) (v >> (8 * i)); }
static int make_rom(const chip_t *c, const char *code)
{
    memset(rom, 0, sizeof rom);
    memcpy(rom, "SAVER", 5);
    memcpy(rom + 0x0C, code, 4);
    FILE *f = fopen(SAVER_BIN, "rb");
    size_t n = f ? fread(rom + 0x4000, 1, 0x3000, f) : 0;
    if (f) fclose(f);
    if (n < 0x100 || memcmp(rom + 0x4004, "SAVR", 4)) return -1;
    w32(rom + 0x4008, c->width); w32(rom + 0x400C, c->wcmd); w32(rom + 0x4010, c->begin); w32(rom + 0x4014, c->size - 16);
    w32(rom + 0x7000, 0xEAFFFFFEu);   /* the ARM7: b . */
    w32(rom + 0x20, 0x4000); w32(rom + 0x24, 0x02000000); w32(rom + 0x28, 0x02000000); w32(rom + 0x2C, 0x3000);
    w32(rom + 0x30, 0x7000); w32(rom + 0x34, 0x02380000); w32(rom + 0x38, 0x02380000); w32(rom + 0x3C, 4);
    w32(rom + 0x80, sizeof rom); w32(rom + 0x84, 0x4000);
    return 0;
}

/* ---- files ---- */
static int put(const char *path, const uint8_t *p, size_t n)
{
    FILE *f = fopen(path, "wb");
    int ok = f && fwrite(p, 1, n, f) == n;
    if (f) ok = fclose(f) == 0 && ok;
    return ok ? 0 : -1;
}
static long get(const char *path, uint8_t *p, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    long n = (long) fread(p, 1, cap, f);
    if (fgetc(f) != EOF) n = -2;
    fclose(f);
    return n;
}
/* DeSmuME's footer (its mc.cpp BackupDevice::flushBackup): the text, six numbers, the mark */
static size_t dsv(uint8_t *p, size_t n, uint32_t written, uint32_t addr_bytes)
{
    const char *text = "|<--Snip above here to create a raw sav by excluding this DeSmuME savedata footer:";
    size_t k = strlen(text);
    memcpy(p + n, text, k);
    w32(p + n + k, written); w32(p + n + k + 4, (uint32_t) n); w32(p + n + k + 8, 0); w32(p + n + k + 12, addr_bytes);
    w32(p + n + k + 16, 0); w32(p + n + k + 20, 0);
    memcpy(p + n + k + 24, "|-DESMUME SAVE-|", 16);
    return n + k + 40;
}

static int run(const char *cmd);
static uint8_t base[MAXS], file[MAXS + 256], out[MAXS + 256], want[MAXS];

/* One start of the game with FILE (len < 0: none): the load's result, what the game read, the file after its save. BEFORE:
 * the bytes the chip must hold when the game starts, CHIP of them; the file afterwards is those and the game's record. */
static void play(const char *what, long len, int listed, const chip_t *c, const uint8_t *before, uint32_t chip)
{
    char t[200];
    nds_options_t opt = { FE_API_VERSION, NDS_OPT_ROM_STREAM | NDS_OPT_SAVE_DB, 0, 4096 };
    snprintf(t, sizeof t, "%s, %s, %s", c->name, listed ? "listed" : "not listed", what);
    db_says = listed ? (int32_t) c->size : -1;
    int bad = 0;
#define MUST(x) do { if (!(x)) { bad++; printf("  %s: %s\n", t, #x); } } while (0)
    MUST(nds_core_open(&opt) == 0);
    remove(D "/in.sav"); remove(D "/out.sav");
    if (len >= 0) {
        MUST(put(D "/in.sav", file, (size_t) len) == 0);
        MUST(nds_core_backup_load(D "/in.sav") == 0);
        MUST(!nds_core_backup_dirty());
    }
    MUST(nds_core_run(FRAMES) == FRAMES);
    MUST(nds_core_backup_dirty());
    MUST(nds_core_backup_flush(D "/out.sav") == 0);
    long n = get(D "/out.sav", out, sizeof out);
    MUST(n == (long) chip);
    if (n == (long) chip) {
        memcpy(want, before, chip);
        memcpy(want + REC, "SAVED BY SAVER 1", 16);
        memcpy(want + REC + 16, before, 16);
        /* (the last 16 bytes of the game's chip; behind an unlisted chip found so far: erased) */
        if (c->size <= chip) memcpy(want + REC + 32, before + c->size - 16, 16);
        else memset(want + REC + 32, 0xFF, 16);
        MUST(!memcmp(out + REC, want + REC, 16));
        MUST(!memcmp(out + REC + 16, want + REC + 16, 16));
        MUST(!memcmp(out + REC + 32, want + REC + 32, 16));
        MUST(!memcmp(out, want, chip));
    }
    nds_core_close();
    check_report(!bad, t, __FILE__, __LINE__);
}
/* FILE of len bytes is refused and the save memory stays */
static void refused(const char *what, long len, int listed, const chip_t *c)
{
    char t[200];
    nds_options_t opt = { FE_API_VERSION, NDS_OPT_ROM_STREAM | NDS_OPT_SAVE_DB, 0, 4096 };
    db_says = listed ? (int32_t) c->size : -1;
    snprintf(t, sizeof t, "%s, %s, %s: refused", c->name, listed ? "listed" : "not listed", what);
    int ok = nds_core_open(&opt) == 0 && put(D "/in.sav", file, (size_t) len) == 0 && nds_core_backup_load(D "/in.sav") == -1;
    nds_core_close();
    check_report(ok, t, __FILE__, __LINE__);
}

static const uint32_t pads[2] = { 64 * KB, 512 * KB };
static const uint8_t pad_byte[2] = { 0x00, 0xFF };

static void every_file(const chip_t *c)
{
    char t[100];
    CHECK(make_rom(c, "ZZZZ") == 0);
    for (int listed = 0; listed < 2; listed++) {
        /* a chip this list's rules can not tell apart when the game does not say it at the start: left out below */
        const int told = c->begin == 1 || c->width == 2 || listed;
        const uint32_t s = c->size;
        for (uint32_t i = 0; i < s; i++) base[i] = (uint8_t) (i * 37u + (i >> 8) * 11u + 13u);
        base[s - 1] = 0x5A;

        memcpy(file, base, s);
        if (told) play("as it is", s, listed, c, base, s);
        for (int p = 0; p < 2; p++)
            for (int b = 0; b < 2; b++) {
                if (pads[p] <= s || !told) continue;
                memset(file + s, pad_byte[b], pads[p] - s);
                /* listed: cut to the chip. Not listed: to 0.5 KB, or to 64 KB, which every chip of two address bytes reads alike */
                uint32_t chip = listed || c->width == 1 ? s : c->width == 2 ? 64 * KB : pads[p];
                static uint8_t held[MAXS];
                memcpy(held, file, chip);
                snprintf(t, sizeof t, "padded to %u KB with %02X", pads[p] / KB, pad_byte[b]);
                play(t, pads[p], listed, c, held, chip);
            }
        /* padded twice, by a tool and by a flash card: 0xFF and then 0x00, and the other way round */
        for (int b = 0; b < 2 && told && s < 64 * KB; b++) {
            memcpy(file, base, s);
            memset(file + s, pad_byte[b], 64 * KB - s);
            memset(file + 64 * KB, pad_byte[!b], 448 * KB);
            uint32_t chip = listed || c->width == 1 ? s : 64 * KB;
            static uint8_t held[MAXS];
            memcpy(held, file, chip);
            snprintf(t, sizeof t, "padded with %02X, then %02X", pad_byte[b], pad_byte[!b]);
            play(t, 512 * KB, listed, c, held, chip);
        }
        memcpy(file, base, s);
        play("DeSmuME", (long) dsv(file, s, s, c->width), listed, c, base, s);
        if (s < 64 * KB && c->width < 3) {
            /* padded, then given the footer by a converter: the address bytes in it say the chip even with begin 0 */
            memset(file + s, 0xFF, 512 * KB - s);
            memset(base + s, 0xFF, 64 * KB - s);
            play("padded to 512 KB, DeSmuME", (long) dsv(file, 512 * KB, s, c->width), listed, c, base,
                 listed || c->width == 1 ? s : 64 * KB);
        }

        /* cut short, at whole blocks and between them. Not listed, up to 64 KB: the file may be any chip's, so the game's
         * accesses tell it (as with a padded one); longer ones, and those of a chip's own size, are the next chip up */
        static uint8_t cut[MAXS];
        const uint32_t cuts[] = { 1, 300, s / 2, s / 2 + 904, s - 1, 12 * KB, 40 * KB, 100000 };
        for (unsigned k = 0; k < sizeof cuts / sizeof *cuts; k++) {
            const uint32_t n = cuts[k];
            if (n >= s || !told) continue;
            uint32_t chip = s;
            if (!listed) {
                static const uint32_t sizes[] = { 512, 8 * KB, 32 * KB, 64 * KB, 128 * KB, 256 * KB, 512 * KB };
                unsigned i = 0;
                while (sizes[i] < n) i++;
                if (c->width == 3 && n <= 64 * KB && sizes[i] == n) continue;   /* (another chip's own file, whole) */
                chip = n > 64 * KB || sizes[i] == n ? sizes[i] : c->width == 1 ? 512 : c->width == 2 ? 64 * KB : 512 * KB;
                if (c->wcmd == 0x0A && chip == 128 * KB) chip = 256 * KB;       /* (grows at the FLASH's first write) */
            }
            memset(cut, 0xFF, sizeof cut);
            memcpy(cut, base, n);
            memcpy(file, base, s);
            snprintf(t, sizeof t, "cut short to %u bytes", (unsigned) n);
            play(t, n, listed, c, cut, chip);
        }
        memset(cut, 0xFF, sizeof cut);
        uint32_t fresh = listed ? s : c->width == 2 ? 8 * KB : s;   /* (two address bytes: 8 KB until the game writes behind) */
        if (told) {
            play("empty", 0, listed, c, cut, fresh);
            play("none", -1, listed, c, cut, fresh);
        }
    }
}

static void core_tests(void)
{
    static const chip_t chips[] = {
        { "EEPROM 0.5 KB", 512, 1, 0x02, 1 },
        { "EEPROM 8 KB", 8 * KB, 2, 0x02, 1 },
        { "EEPROM 8 KB (begins as Castlevania)", 8 * KB, 2, 0x02, 0 },
        { "EEPROM 8 KB (begins as Super Mario 64 DS)", 8 * KB, 2, 0x02, 2 },
        { "EEPROM 64 KB", 64 * KB, 2, 0x02, 1 },
        { "EEPROM 128 KB", 128 * KB, 3, 0x02, 1 },
        { "FLASH 256 KB", 256 * KB, 3, 0x0A, 1 },
    };
    noods_set_save_db(db);
    for (unsigned i = 0; i < sizeof chips / sizeof *chips; i++) every_file(&chips[i]);

    /* a FLASH game that has written little: nearly all of its own file is erased, and it must not be taken for a small
     * chip's padded save; test both with and without a 1-byte probe at start */
    const chip_t *fl = &chips[6], *ee = &chips[1];
    CHECK(make_rom(fl, "ZZZZ") == 0);
    memset(base, 0xFF, sizeof base);
    for (int i = 0; i < 3000; i++) base[i] = (uint8_t) (i * 7 + 1);
    memcpy(file, base, 256 * KB);
    play("nearly empty", 256 * KB, 0, fl, base, 256 * KB);
    memcpy(file, base, 512 * KB);
    play("nearly empty, in a file of 512 KB", 512 * KB, 0, fl, base, 512 * KB);
    {
        static const chip_t fl_no_probe = { "FLASH 256 KB (no probe)", 256 * KB, 3, 0x0A, 0 };
        CHECK(make_rom(&fl_no_probe, "ZZZZ") == 0);
        memcpy(file, base, 256 * KB);
        play("nearly empty", 256 * KB, 0, &fl_no_probe, base, 256 * KB);
    }

    /* cut-short 128 KB unlisted FLASH: loaded as 128 KB, grows to 256 KB on 0x0A write without losing the first 128 KB */
    {
        static uint8_t cut128[MAXS];
        CHECK(make_rom(fl, "ZZZZ") == 0);
        memset(cut128, 0xFF, sizeof cut128);
        for (uint32_t i = 0; i < 128 * KB; i++) cut128[i] = (uint8_t) (i * 19u + (i >> 8) * 3u + 5u);
        cut128[128 * KB - 1] = 0xA5;
        memcpy(file, cut128, 128 * KB);
        play("cut short 128 KB", 128 * KB, 0, fl, cut128, 256 * KB);
    }

    /* GAMEDB_NONE (chip == 0): resizeSave(0, false) with no UB; empty file ok, non-empty files refused */
    {
        nds_options_t opt0 = { FE_API_VERSION, NDS_OPT_ROM_STREAM | NDS_OPT_SAVE_DB, 0, 4096 };
        CHECK(make_rom(ee, "ZZZZ") == 0);
        db_says = 0;
        CHECK(nds_core_open(&opt0) == 0);
        CHECK(put(D "/in.sav", file, 0) == 0);
        CHECK(nds_core_backup_load(D "/in.sav") == 0);
        memcpy(file, "CORRUPT_SAVE_DATA", 17);
        CHECK(put(D "/in.sav", file, 17) == 0);
        CHECK(nds_core_backup_load(D "/in.sav") == -1);
        memset(file, 0x5A, 8 * KB);
        CHECK(put(D "/in.sav", file, 8 * KB) == 0);
        CHECK(nds_core_backup_load(D "/in.sav") == -1);
        CHECK_EQ_U32(nds_core_run(FRAMES), FRAMES);
        CHECK(!nds_core_backup_dirty());
        CHECK(nds_core_backup_flush(D "/out.sav") == 0);
        nds_core_close();
    }

    /* the database is wrong: real data behind the chip it names, and the size of another chip */
    CHECK(make_rom(ee, "ZZZZ") == 0);
    for (uint32_t i = 0; i < 64 * KB; i++) base[i] = (uint8_t) (i * 5 + (i >> 8) + 1);
    memcpy(file, base, 64 * KB);
    play("64 KB of real data", 64 * KB, 1, ee, base, 64 * KB);
    /* no save of this game: real data behind the chip's end, and no chip's size; above 512 KB non-chip on unlisted; and longer than any chip */
    memcpy(file, base, 17000);
    refused("17,000 bytes", 17000, 1, ee);
    memcpy(file, base, 9000);
    refused("9,000 bytes", 9000, 1, ee);
    CHECK(run("truncate -s 524400 " D "/wrap.sav") == 0);
    CHECK(run("truncate -s 1048600 " D "/over1m.sav") == 0);
    CHECK(run("truncate -s 1048576 " D "/ok1m.sav") == 0);
    {
        nds_options_t unl = { FE_API_VERSION, NDS_OPT_ROM_STREAM | NDS_OPT_SAVE_DB, 0, 4096 };
        db_says = -1;
        CHECK(nds_core_open(&unl) == 0);
        CHECK(nds_core_backup_load(D "/wrap.sav") == -1);
        CHECK(nds_core_backup_load(D "/over1m.sav") == -1);
        CHECK(nds_core_backup_load(D "/ok1m.sav") == 0);
        nds_core_close();
    }
    CHECK(run("truncate -s 9000000 " D "/big.sav") == 0);
    for (int listed = 0; listed < 2; listed++) {
        nds_options_t big = { FE_API_VERSION, NDS_OPT_ROM_STREAM | NDS_OPT_SAVE_DB, 0, 4096 };
        db_says = listed ? (int32_t) ee->size : -1;
        CHECK(nds_core_open(&big) == 0 && nds_core_backup_load(D "/big.sav") == -1);
        nds_core_close();
    }
    CHECK_EQ_U32((uint32_t) nds_core_backup_load(D "/in.sav"), (uint32_t) -1);   /* (no game open) */

    /* a reset before the game's first read keeps the question open, one after it keeps the answer */
    nds_options_t opt = { FE_API_VERSION, NDS_OPT_ROM_STREAM | NDS_OPT_SAVE_DB, 0, 4096 };
    for (int first = 0; first < 2; first++) {
        db_says = -1;
        memset(base, 0xFF, sizeof base);
        for (int i = 0; i < 8000; i++) base[i] = (uint8_t) (i * 3 + 7);
        CHECK(put(D "/in.sav", base, 512 * KB) == 0);
        CHECK(nds_core_open(&opt) == 0 && nds_core_backup_load(D "/in.sav") == 0);
        if (first) CHECK_EQ_U32(nds_core_run(10), 10);
        CHECK(nds_core_reset() == 0);
        CHECK_EQ_U32(nds_core_run(FRAMES), FRAMES);
        CHECK(nds_core_backup_flush(D "/out.sav") == 0);
        CHECK(get(D "/out.sav", out, sizeof out) == 64 * (long) KB && !memcmp(out + REC + 16, base, 16));
        nds_core_close();
    }
    noods_set_save_db(NULL);
    CHECK_EQ_U32(fe_api5_test_spi_autodetect(), 0);
}

/* ---- the frontend ---- */
static int run(const char *cmd) { int r = system(cmd); return r == -1 ? -1 : WEXITSTATUS(r); }
static int lines(const char *log, const char *text)
{
    char l[1024];
    int n = 0;
    FILE *f = fopen(log, "r");
    while (f && fgets(l, sizeof l, f)) n += strstr(l, text) != NULL;
    if (f) fclose(f);
    return f ? n : -1;
}
#define SAV D "/files/saver.nds.sav.tns"
static int front(const char *script)
{
    char cmd[700];
    snprintf(cmd, sizeof cmd, "rm -f " D "/fe.log && " FRONTEND " --exact-cpu --games " D "/games --files " D "/files --shots " D
             " --log " D "/fe.log --program " D "/p.tns --seen-help --no-prof --game " D "/games/saver.nds.tns "
             "--script tests/suites/save_files/%s.script >/dev/null 2>&1", script);
    return run(cmd);
}
static void frontend_tests(void)
{
    static const chip_t ee = { "EEPROM 8 KB", 8 * KB, 2, 0x02, 1 };
    const char *log = D "/fe.log";
    CHECK(run("rm -rf " D "/games " D "/files && mkdir -p " D "/games " D "/files") == 0);
    CHECK(make_rom(&ee, "A2DE") == 0 && put(D "/games/saver.nds.tns", rom, sizeof rom) == 0);   /* (listed: EEPROM 8 KB) */

    /* the save can not be written (its .part is a folder with something in it): said once; the menu's QUIT asks; Go back
     * goes back; Leave leaves */
    CHECK(run("mkdir -p " SAV ".part/full") == 0);
    CHECK(front("full") == 0);
    CHECK(lines(log, "script: FAILED") == 0);
    CHECK_EQ_U32((uint32_t) lines(log, "osd: Calculator full: the save is not written"), 1);
    CHECK(lines(log, "expect ok: dialog Go back") == 2 && lines(log, "expect ok: dialog Leave") == 1);
    CHECK(lines(log, "game ended at frame") == 1 && get(SAV, out, sizeof out) == -1);
    /* room again: nothing asked, the save there */
    CHECK(run("rm -rf " SAV ".part") == 0);
    CHECK(front("quit") == 0);
    CHECK(lines(log, "script: FAILED") == 0 && lines(log, "Calculator full") == 0);
    CHECK(get(SAV, out, sizeof out) == 8 * (long) KB && !memcmp(out + REC, "SAVED BY SAVER 1", 16));

    /* the player's file is padded and has a footer: loaded without a word, and the next save is the game's own size */
    for (uint32_t i = 0; i < 8 * KB; i++) file[i] = (uint8_t) (i * 9 + 2);
    memcpy(base, file, 8 * KB);
    memset(file + 8 * KB, 0, 504 * KB);
    CHECK(put(SAV, file, dsv(file, 512 * KB, 8 * KB, 2)) == 0);
    CHECK(front("quit") == 0);
    CHECK(lines(log, "script: FAILED") == 0 && lines(log, "osd: ") == 0);
    CHECK(get(SAV, out, sizeof out) == 8 * (long) KB && !memcmp(out + REC + 16, base, 16) && !memcmp(out + 0x100, base + 0x100, 0x1F00));

    /* no save at all: said, never written; the game's own goes beside it, and is the one loaded next time */
    memcpy(file, base, 8 * KB);
    memset(file + 8 * KB, 0x42, 1000);
    CHECK(put(SAV, file, 9192) == 0);
    for (int start = 0; start < 2; start++) {
        CHECK(front("quit") == 0);
        CHECK(lines(log, "script: FAILED") == 0);
        CHECK(lines(log, start ? "osd: Save unreadable: using (other 1)" : "osd: Save unreadable: saving as (other 1)") == 1);
        CHECK(get(SAV, out, sizeof out) == 9192 && !memcmp(out, file, 9192));
        CHECK(get(D "/files/saver.nds (other 1).sav.tns", out, sizeof out) == 8 * (long) KB && !memcmp(out + REC, "SAVED BY SAVER 1", 16));
    }
    CHECK(run("test ! -e '" D "/files/saver.nds (other 2).sav.tns'") == 0);
}

void suite_run(void)
{
    CHECK(run("mkdir -p " D) == 0);
    core_tests();
    frontend_tests();
}
