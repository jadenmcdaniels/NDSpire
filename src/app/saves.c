#define _GNU_SOURCE   /* fopencookie (the memory-backed state reader) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include "dev_quiet.h"
#include "fe_api.h"
#include "lz4s.h"
#include "platform.h"
#include "saves.h"
#include "usbdev.h"
#include "usbfile.h"
/* clock1 (clockmode.h): the battery save written at the OS's speed; weak: suites that link saves.c without the clock */
int clock_mode_hold(void) __attribute__((weak));
void clock_mode_release(int held) __attribute__((weak));
#include "vfs.h"

static char battery[512];
static uint32_t quiet, retry_wait;
static int was_dirty, have_game, full_said, no_save_chip;
#define RETRY_MIN 60u
#define RETRY_MAX 1920u

/* ---- A game on the USB drive (branch fe/usbdrive; DEVNOTES "Frontend: the USB drive", "Saves on the drive") ----
 * Its save and states live on the drive in DRIVE_FILES, named after the game's file as gpSP r19 names them
 * (zgpSP_files/<game>.sav.tns on a gpSP drive), with gpSP's guard for two games of one name (nspire_states.c
 * ZIP-6 on the drive: "<name>.id" holds the game code of the first game that used the name; a game with another code
 * gets "<name>~CODE"): review-usbdrive 6.
 * The battery save: the core writes HELD on the calculator (<files>/<name>[~CODE].sav.usb.tns, the calculator game's
 * safe replace) by the calculator game's 60-frame rule (review-usbdrive 3); at the safe points (the menu, Restart,
 * the game's end, the pulled drive's Leave) HELD goes onto the drive (usbfile_put_from: the library's steps) and is
 * removed. MARK beside it (<held>.mark: the drive's save as the game read it or last wrote it: there or not, size,
 * CRC-32) is gpSP's reconcile (DEVNOTES:8343-8354): HELD replaces the drive's save only while the drive's still is
 * what MARK says; otherwise both are kept (the drive's renamed "<name> (other N).sav.tns") and the player is told once
 * (review-usbdrive 7, 16). A drive save that can't be read is no "no save": saving is off for that game this session
 * and the player is told (review-usbdrive 2, PocketSNES review-drive B3). States: through the core's stream forms
 * (FE_API 5) directly to a drive transaction, and loaded whole into memory or through STAGE on the calculator. */
#define DRIVE_FILES "usb:/zNDS4NSPIRE_files"
#define PEND_TRIES 3   /* review-usbdrive2 N4: safe points a drive save that could not be told is tried again at */
static int on_drive, dropped, held_said, id_claim, told_conflict;
static int pending;        /* the drive's save (and name) not told yet: HELD written meanwhile, tried at the safe points */
static int pend_tries, drive_saves_off, use_other, stage_cleaned;
static char held[512], mark_path[540], game_name[256], id_path[600], name_tag[16], code_tag[8], other_path[600];
static uint8_t game_code[4];
static struct { int known, there; uint32_t size, crc; } mark;   /* the drive's save as we last knew it */

void app_osd(const char *text);   /* app.c: the message line (the menu's band, the game's toast) */
static int on_usb(const char *p) { return vfs_on_drive(p); }
static void stage_path(char *out, size_t n) { snprintf(out, n, "%s/usbdrive.st.tns", platform_files_dir()); }

static void base_name(const char *game_path, char *out, size_t n)
{
    const char *b = strrchr(game_path, '/');
    b = b ? b + 1 : game_path;
    size_t len = strlen(b);
    if (len > 4 && !strcmp(b + len - 4, ".tns")) len -= 4;
    snprintf(out, n, "%.*s", (int) len, b);
}

/* the open drive game's "~CODE" when its name belongs to another game on the drive */
static const char *tag_of(const char *game_path)
{
    char b[256];
    base_name(game_path, b, sizeof b);
    return have_game && on_drive && !strcmp(b, game_name) ? name_tag : "";
}

void saves_battery_path(const char *game_path, char *out, size_t n)
{
    char b[256];
    base_name(game_path, b, sizeof b);
    if (on_usb(game_path)) snprintf(out, n, DRIVE_FILES "/%s%s.sav.tns", b, tag_of(game_path));
    else snprintf(out, n, "%s/%s.sav.tns", platform_files_dir(), b);
}

void saves_state_path(const char *game_path, int slot, char *out, size_t n)
{
    char b[256];
    base_name(game_path, b, sizeof b);
    if (on_usb(game_path)) snprintf(out, n, DRIVE_FILES "/%s%s.st%d.tns", b, tag_of(game_path), slot);
    else snprintf(out, n, "%s/%s.st%d.tns", platform_files_dir(), b, slot);
}

void saves_set_code(const uint8_t code[4]) { memcpy(game_code, code, 4); }
void saves_set_no_save(int no_save) { no_save_chip = no_save != 0; }

static int exists(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0;
}

/* review-fe-hw 10 (PocketSNES DEVNOTES "Saving", ps-port DEVNOTES:315-322): the core writes NAME.part; only a
 * whole, checked one is renamed NAME.tmp; then NAME -> NAME.rollback, NAME.tmp -> NAME, the rollback removed. So
 * at recovery a .part is a cut-off write (removed) and a .tmp is a whole new one (it wins over NAME and over the
 * rollback). */
void saves_recover(const char *name)
{
    char part[600], tmp[600], rb[600];
    if (on_usb(name)) { (void) usbfile_settle_checked(name, USBF_ANY); return; }   /* (the drive's own settle) */
    snprintf(part, sizeof part, "%s.part", name);
    snprintf(tmp, sizeof tmp, "%s.tmp", name);
    snprintf(rb, sizeof rb, "%s.rollback", name);
    if (exists(part)) remove(part);
    if (exists(tmp)) {
        if (!platform_replace_file(tmp, name)) { if (exists(rb)) remove(rb); return; }
    }
    if (exists(rb)) {
        if (!exists(name)) rename(rb, name);
        else remove(rb);
    }
}

/* the core's write into NAME.part, then .part -> .tmp (whole), then the replace */
static int write_replace(const char *name, int (*write)(const char *), state_timing *timing)
{
    char part[600], tmp[600];
    snprintf(part, sizeof part, "%s.part", name);
    snprintf(tmp, sizeof tmp, "%s.tmp", name);
    uint32_t start = state_now(timing);
    int r = write(part);
    state_elapsed(timing, STATE_PAYLOAD, start);
    if (r) { remove(part); return r; }
    start = state_now(timing);
    if (exists(tmp)) remove(tmp);
    if (rename(part, tmp)) { remove(part); r = -1; }
    else r = platform_replace_file(tmp, name);
    state_elapsed(timing, STATE_COMMIT, start);
    return r;
}

int saves_write_file(const char *name, int (*write)(const char *)) { return write_replace(name, write, NULL); }
/* ---- the drive game's own files on the calculator: HELD and MARK ---- */
static int mark_write(const char *p)
{
    FILE *f = fopen(p, "wb");
    if (!f) return -1;
    /* there: 0 no save on the drive, 1 one of size and CRC, 2 not known (a kept save from before MARK) */
    /* review-usbdrive3 R1: while this session's saves go to "(other N)" (use_other) the kept copy is not the line of
     * play MARK's drive save came from: "not known", so the next open uses the drive's and puts HELD beside it */
    uint32_t w[4] = { 0x4B52414Du /* "MARK" */, mark.known && !use_other ? (uint32_t) mark.there : 2u, mark.size, mark.crc };
    int ok = fwrite(w, 4, 4, f) == 4;
    ok = fclose(f) == 0 && ok;
    return ok ? 0 : -1;
}
static void mark_read(void)
{
    uint32_t w[4];
    FILE *f;
    mark.known = 0;
    saves_recover(mark_path);
    if (!(f = fopen(mark_path, "rb"))) return;
    if (fread(w, 4, 4, f) == 4 && w[0] == 0x4B52414Du && w[1] < 2) {
        mark.known = 1;
        mark.there = w[1] != 0;
        mark.size = w[2];
        mark.crc = w[3];
    }
    fclose(f);
}

static void say_once(const char *t)
{
    if (held_said) return;
    held_said = 1;
    app_osd(t);
}

static void say_calc_full(void)
{
    if (full_said) return;
    full_said = 1;
    app_osd("Calculator full: the save is not written");
}

/* HELD (and MARK beside it) from the core: the calculator game's safe replace; 0 written, -1 not (said by the caller) */
static int write_held(void)
{
    dev_quiet_note_write();
    int r = write_replace(mark_path, mark_write, NULL);   /* (first: what HELD is to replace on the drive) */
    if (!r) r = write_replace(held, nds_core_backup_flush, NULL);
    platform_log("battery kept on the calculator %s: %d", held, r);
    return r;
}

/* "<name> (other N).sav.tns": a free name beside the game's save on the drive (review-usbdrive 7); 0 found (in to,
 * its N in *k), -1 none or can't tell */
static int other_name(char *to, size_t n, int *k)
{
    for (*k = 1; *k < 10; (*k)++) {
        snprintf(to, n, DRIVE_FILES "/%s%s (other %d).sav.tns", game_name, name_tag, *k);
        int f = usbfile_find(to, NULL);
        if (f < 0) return -1;
        if (f == 0) return 0;
    }
    return -1;
}

static void tell_two(const char *used, int k)
{
    char t[64];
    if (told_conflict) return;
    told_conflict = 1;
    held_said = 1;
    /* review-usbdrive2 N16 (decided: no question page; the message names both): which one is the game's
     * save on the drive now, and the other one's file there ("<name> (other N).sav.tns") */
    snprintf(t, sizeof t, "Two saves: %s used, other: (other %d)", used, k);
    platform_log("battery: two saves: %s used, the other kept as %s%s (other %d).sav.tns", used, game_name, name_tag, k);
    app_osd(t);
}

static void say_put_failed(int e)
{
    say_once(e == VFS_DRIVE_GONE ? "USB drive out: save kept on the calculator"
           : e == VFS_DRIVE_FULL ? "USB drive full: save kept on the calculator"
           : e == VFS_DRIVE_PROTECTED ? "USB drive read-only: save on calculator"
           : "USB drive failed: save kept on calculator");
}

/* 1 ownership read, 0 unclaimed, -1 unreadable or failed recovery. */
static int read_drive_owner(uint8_t code[4])
{
    uint32_t size;
    int f = usbfile_find(id_path, &size);
    /* A cut can leave the complete temp before rename, or an empty final
     * entry during an exFAT rename. A complete final ID takes precedence. */
    if (f == 0 || (f == 1 && size == 0)) {
        if (usbfile_settle_checked(id_path, USBF_ID)) return -1;
        f = usbfile_find(id_path, &size);
    }
    if (f <= 0) return f;
    if (size != sizeof game_code) return -1;
    FILE *i = vfs_fopen(id_path, "rb");
    size_t got = i ? fread(code, 1, sizeof game_code, i) : 0;
    if (i) fclose(i);
    return got == sizeof game_code ? 1 : -1;
}

/* gpSP's guard (nspire_states.c ZIP-6, nspire_game_drive_base): "<name>.id" with the game code of the name's game.
 * 0 the name is ours (tag ""), 1 another game's (tag "~CODE"), -1 can't be told. No .id: the name is claimed by this
 * game, a save already under it included (gpSP's rule, r19 nspire_states.c:528-536; review-usbdrive3 R4: a save copied
 * onto the drive by hand is used, and gets its .id at once: open_drive_save) */
static int drive_name(void)
{
    uint8_t code[4];
    name_tag[0] = 0;
    id_claim = 0;
    snprintf(id_path, sizeof id_path, DRIVE_FILES "/%s.id", game_name);
    int f = read_drive_owner(code);
    if (f < 0) return -1;
    if (f == 0) { id_claim = 1; return 0; }   /* (claimed before the name's first save or state: claim_name) */
    if (!memcmp(code, game_code, 4)) return 0;
    snprintf(name_tag, sizeof name_tag, "~%s", code_tag);
    return 1;
}

/* review-usbdrive2 N10: the name claimed (its .id written) before the name's first save goes onto the drive; 0 done
 * or not needed, -1 not written (the save is not put either) */
static int claim_name(void)
{
    if (!id_claim) return 0;
    uint8_t code[4];
    int f = read_drive_owner(code);
    /* A previous attempt or a replug can change what is on disk. Keep the
     * session's paths and MARK intact if that name now belongs to another game. */
    if (f < 0 || (f == 1 && memcmp(code, game_code, sizeof code)) ||
        (f == 0 && !vfs_put(id_path, game_code, sizeof game_code))) {
        platform_log("battery: %s not claimed: the save waits", id_path);
        return -1;
    }
    id_claim = 0;
    platform_log("battery: %s claims the name", id_path);
    return 0;
}

/* the drive's save path and its name told (drive_name, then the settle of a cut write's leftovers, as gpSP's
 * nspire_backup.c judges them); 1 told, 0 can't tell now */
static int resolve_drive(const char *game_path)
{
    int n = drive_name();
    if (n < 0) return 0;
    saves_battery_path(game_path, battery, sizeof battery);
    if (n) platform_log("battery: %s belongs to another game on the drive: this one's are %s", game_name, battery);
    (void) usbfile_settle_checked(battery, USBF_SAVE);
    return 1;
}
static char open_path[512];
/* the name told before a state of the drive game is read or written (its path has the name's tag) */
static int drive_told(void)
{
    if (!pending) return 1;
    if (!resolve_drive(open_path)) return 0;
    pending = 0;   /* (MARK stays unknown: the battery's reconcile treats it so) */
    return 1;
}

static void held_crc(uint32_t *hsize, uint32_t *hcrc)
{
    FILE *h = fopen(held, "rb");
    uint8_t buf[4096];
    size_t k;
    *hsize = *hcrc = 0;
    while (h && (k = fread(buf, 1, sizeof buf, h)) > 0) { *hcrc = usbfile_crc32(*hcrc, buf, (uint32_t) k); *hsize += (uint32_t) k; }
    if (h) fclose(h);
}

static void held_done(uint32_t hsize, uint32_t hcrc, int as_game_save)
{
    if (as_game_save) { mark.there = 1; mark.size = hsize; mark.crc = hcrc; mark.known = 1; }
    dev_quiet_note_write();
    platform_remove(held);   /* (a .tns name that may be in the OS's list: noted, fe/polish1 item 4) */
    remove(mark_path);
    held_said = 0;
}

/* The safe points' HELD onto the drive (gpSP's reconcile, review-usbdrive 7; review-usbdrive2 N4, N9, N10, N16): 0
 * written (HELD and MARK removed), 1 kept (said once), -1 none to write */
static int put_held(void)
{
    if (!exists(held) || dropped) return -1;
    if (drive_saves_off) { say_once("Drive save not read: save stays on calculator"); return 1; }
    if (!usbfile_drive_live()) { say_once("USB drive out: save kept on the calculator"); return 1; }
    uint32_t size = 0, crc = 0, hsize, hcrc;
    int now = -1;
    if (pending) {
        /* N4: the drive's save could not be told at the open: tried again here (its name, then the save), PEND_TRIES
         * safe points */
        if (!resolve_drive(open_path) || (now = usbfile_crc(battery, &size, &crc)) < 0) {
            if (++pend_tries >= PEND_TRIES) {
                drive_saves_off = 1;
                held_said = 0;
                platform_log("battery: the drive's save could not be told %d times: the save stays on the calculator", pend_tries);
                say_once("Drive save not read: save stays on calculator");
            } else say_once("USB drive failed: save kept on calculator");
            return 1;
        }
        pending = 0;
    } else now = usbfile_crc(battery, &size, &crc);
    if (now < 0) { say_once("USB drive failed: save kept on calculator"); return 1; }
    held_crc(&hsize, &hcrc);
    if (use_other) {
        /* this session's saves go to their "(other N)" file, the drive's own save stays the game's (N4's retry) */
        int e = usbfile_put_from(held, other_path, USBF_SAVE);
        platform_log("battery to the drive %s: %d", other_path, e);
        if (e != VFS_DRIVE_OK) { say_put_failed(e); return 1; }
        held_done(hsize, hcrc, 0);
        return 0;
    }
    if (now == 1 && size == hsize && crc == hcrc) {
        /* (a drive that holds HELD already: a put cut after its rename, the data there) */
        platform_log("battery: the drive holds the kept save already (%u bytes)", (unsigned) size);
        held_done(hsize, hcrc, 1);
        return 0;
    }
    if (now == 0 && mark.known && mark.there) {
        /* N9: the drive's save is gone (deleted on the PC, or another drive with no save of the game): nothing to
         * keep; the calculator's copy goes there, said once */
        platform_log("battery: the drive's save is gone (MARK had one): the calculator's copy written to it");
        if (!told_conflict) { told_conflict = 1; held_said = 1; app_osd("Drive's save was gone: this one written"); }
    } else if (now == 1 && !(mark.known && mark.there && size == mark.size && crc == mark.crc)) {
        char to[600];
        int k;
        if (other_name(to, sizeof to, &k)) { say_once("USB drive failed: save kept on calculator"); return 1; }
        if (!mark.known && size >= hsize) {
            /* N4's retry: this session started without the drive's save (not told at the open): the drive's is the
             * game's, this one is kept beside it as "(other N)", and so are its later saves this session */
            snprintf(other_path, sizeof other_path, "%s", to);
            use_other = 1;
            mark.known = 1; mark.there = 1; mark.size = size; mark.crc = crc;
            int e = usbfile_put_from(held, other_path, USBF_SAVE);
            platform_log("battery to the drive %s (the drive's own save kept as the game's): %d", other_path, e);
            if (e != VFS_DRIVE_OK) { say_put_failed(e); return 1; }
            tell_two("drive's", k);
            held_done(hsize, hcrc, 0);
            return 0;
        }
        /* another writer changed the drive's save since MARK, in this session (the game plays HELD's): both kept,
         * the calculator's in use (the drive's renamed), told once with the other's name */
        if (claim_name()) { say_once("USB drive failed: save kept on calculator"); return 1; }
        int r = vfs_rename(battery, to);
        platform_log("battery: the drive's other save kept as %s: %d", to, r);
        if (r) { say_once("USB drive failed: save kept on calculator"); return 1; }
        tell_two("calc's", k);
    }
    if (claim_name()) { say_once("USB drive failed: save kept on calculator"); return 1; }   /* N10: the .id first */
    int e = usbfile_put_from(held, battery, USBF_SAVE);
    platform_log("battery to the drive %s: %d", battery, e);
    if (e != VFS_DRIVE_OK) { say_put_failed(e); return 1; }
    held_done(hsize, hcrc, 1);
    return 0;
}

/* a file the core refuses (or a kept copy that can't be read): saving off for the session (nothing else is safe) */
static void drive_off(const char *why)
{
    dropped = 1;
    platform_log("battery: %s: saving off for this game", why);
    app_osd("Can't read the save: saving off for this game");
}

/* review-usbdrive2 N4: the drive's save could not be told now: HELD kept on the calculator, the drive tried again at
 * the next safe points */
static void drive_pending(const char *why, int have_held)
{
    pending = 1;
    /* review-usbdrive3 R2: with a kept copy the MARK read beside it still says what the drive held: the retry is the
     * ordinary reconcile; without one the core plays an empty save, which must never replace the drive's */
    if (!have_held) mark.known = 0;
    platform_log("battery: %s: the save is kept on the calculator, the drive tried again at the next safe points", why);
    held_said = 1;
    app_osd("Drive save not read yet: kept on calculator");
}

static void open_drive_save(const char *game_path)
{
    base_name(game_path, game_name, sizeof game_name);
    snprintf(open_path, sizeof open_path, "%s", game_path);
    held_said = told_conflict = pending = pend_tries = drive_saves_off = use_other = 0;
    mark.known = 0;
    /* review-usbdrive2 N3: the calculator's copy named by the game code as well as the file name: two games of one
     * file name (on two drives) never share it */
    snprintf(code_tag, sizeof code_tag, "%c%c%c%c", game_code[0], game_code[1], game_code[2], game_code[3]);
    for (char *c = code_tag; *c; c++) if (*c < '0' || (*c > '9' && *c < 'A') || (*c > 'Z' && *c < 'a') || *c > 'z') *c = '_';
    snprintf(held, sizeof held, "%s/%s.%s.sav.usb.tns", platform_files_dir(), game_name, code_tag);
    snprintf(mark_path, sizeof mark_path, "%s.mark", held);
    /* review-usbdrive 4: what a reset left of HELD's own replace, first */
    dev_quiet_wait(QW_BATTERY);
    saves_recover(held);
    mark_read();
    dev_quiet_done(QW_BATTERY);
    int have_held = exists(held);
    if (have_held) {
        /* a save kept on the calculator from before (the drive out, a Leave, a freeze): loaded first (review-usbdrive
         * 2), then reconciled with the drive's, removed only once it is there */
        int r = nds_core_backup_load(held);
        platform_log("battery load %s (kept): %d", held, r);
        if (r) { drive_off("the kept save can't be read"); return; }
    }
    if (!resolve_drive(game_path)) { drive_pending("the drive's name file can't be read now", have_held); return; }
    uint32_t size = 0, crc = 0;
    int f = usbfile_crc(battery, &size, &crc);
    if (f < 0) { drive_pending("the drive's save can't be told now", have_held); return; }
    if (have_held) {
        uint32_t hsize, hcrc;
        held_crc(&hsize, &hcrc);
        /* (HELD is the whole chip. A shorter file on the drive, or an empty one, was cut short there: loading fills it up
         * with 0xFF, and it must not win over a whole save) */
        int cut_off = f == 1 && size < hsize;
        if (cut_off) platform_log("battery: the drive's save is cut short (%u of %u bytes): the kept one plays", (unsigned) size, (unsigned) hsize);
        int drive_newer = f == 1 && !cut_off && !(size == hsize && crc == hcrc) &&
                          !(mark.known && mark.there && size == mark.size && crc == mark.crc);
        if (drive_newer) {
            /* review-usbdrive2 6/7/N16: the drive's save changed since this calculator last knew it (MARK), or MARK
             * is not known: the drive's is the newer, used; the calculator's kept beside it as "(other N)" */
            char to[600];
            int k;
            FILE *d = vfs_fopen(battery, "rb");
            int r = d ? nds_core_backup_load_fp(d) : -1;
            if (d) fclose(d);
            dev_quiet_wait(QW_BATTERY);
            int e = r || other_name(to, sizeof to, &k) ? -1 : usbfile_put_from(held, to, USBF_SAVE);
            if (!r && !e) {
                mark.known = 1; mark.there = 1; mark.size = size; mark.crc = crc;
                tell_two("drive's", k);
                held_done(hsize, hcrc, 0);
                dev_quiet_done(QW_BATTERY);
                platform_log("battery load %s (the newer): 0; the kept one now %s", battery, to);
                return;
            }
            dev_quiet_done(QW_BATTERY);
            platform_log("battery: the drive's newer save not used (load %d, put %d): the kept one plays", r, e);
            if (!r) (void) nds_core_backup_load(held);   /* (back to the kept one, which the reconcile keeps) */
        }
        dev_quiet_wait(QW_BATTERY);
        (void) put_held();
        dev_quiet_done(QW_BATTERY);
        return;
    }
    if (f == 0) {
        mark.known = 1; mark.there = 0; mark.size = mark.crc = 0;
        platform_log("battery: none on the drive (%s)", battery);
        return;
    }
    /* FE_API 5: straight from the drive (no calculator file) */
    FILE *s = vfs_fopen(battery, "rb");
    int r = s ? nds_core_backup_load_fp(s) : -1;
    if (s) fclose(s);
    platform_log("battery load %s: %d", battery, r);
    if (r) { drive_off("the drive's save can't be loaded"); return; }
    mark.known = 1; mark.there = 1; mark.size = size; mark.crc = crc;
    if (id_claim) {   /* R4: a save without its .id (copied by hand): used, and the name is this game's now */
        dev_quiet_wait(QW_BATTERY);
        (void) claim_name();
        dev_quiet_done(QW_BATTERY);
    }
}

/* Issue #92 (B2): when a calculator game's primary save (<base>.sav.tns) exists and cannot be loaded, keep it
 * untouched and visible. Scan existing "<base> (other N).sav.tns" (N = 1..999): load the highest valid one and
 * write back to it, or otherwise start fresh and save to the first free "(other M)". */
#define CALC_OTHER_MAX 999
static void open_calc_unreadable(const char *game_path)
{
    char b[256], prefix[300], cand[512], msg[96];
    const char *dir = platform_files_dir();
    base_name(game_path, b, sizeof b);
    snprintf(prefix, sizeof prefix, "%s (other ", b);
    size_t plen = strlen(prefix);
    static const char suffix[] = ").sav.tns";
    size_t slen = sizeof suffix - 1;

    uint32_t seen[(CALC_OTHER_MAX + 32) / 32] = { 0 };
    int max_k = 0;
    DIR *d = opendir(dir);
    if (!d) {
        dropped = 1;
        platform_log("battery: primary unreadable and can't open %s: saving off for this game", dir);
        app_osd("Can't read the save: saving off for this game");
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        const char *name = e->d_name;
        size_t nlen = strlen(name);
        /* Also notice interrupted .tmp / .rollback of an (other N) save so saves_recover can restore it. */
        if (nlen > 4 && !strcmp(name + nlen - 4, ".tmp")) nlen -= 4;
        else if (nlen > 9 && !strcmp(name + nlen - 9, ".rollback")) nlen -= 9;
        if (nlen <= plen + slen) continue;
        if (memcmp(name, prefix, plen) != 0) continue;
        if (memcmp(name + nlen - slen, suffix, slen) != 0) continue;
        const char *p = name + plen, *end = name + nlen - slen;
        if (*p < '1' || *p > '9') continue;
        int k = 0, ok = 1;
        for (; p < end; p++) {
            if (*p < '0' || *p > '9') { ok = 0; break; }
            k = k * 10 + (*p - '0');
            if (k > CALC_OTHER_MAX) { ok = 0; break; }
        }
        if (ok && k >= 1 && k <= CALC_OTHER_MAX) {
            seen[k >> 5] |= 1u << (k & 31);
            if (k > max_k) max_k = k;
        }
    }
    closedir(d);

    for (int k = max_k; k >= 1; k--) {
        if (!(seen[k >> 5] & (1u << (k & 31)))) continue;
        int n = snprintf(cand, sizeof cand, "%s/%s (other %d).sav.tns", dir, b, k);
        if (n < 0 || (size_t) n >= sizeof cand || (size_t) n >= sizeof battery) continue;
        saves_recover(cand);
        if (!exists(cand)) continue;
        int cr = nds_core_backup_load(cand);
        if (cr == 0) {
            memcpy(battery, cand, (size_t) n + 1);
            snprintf(msg, sizeof msg, "Save unreadable: using (other %d)", k);
            platform_log("battery: primary unreadable; loaded latest valid %s", battery);
            app_osd(msg);
            return;
        }
        if (cr < -1) {
            dropped = 1;
            platform_log("battery: temporary load failure (%d) on %s: saving off for this game", cr, cand);
            app_osd("Can't read the save: saving off for this game");
            return;
        }
    }

    for (int k = 1; k <= CALC_OTHER_MAX; k++) {
        if (seen[k >> 5] & (1u << (k & 31))) continue;
        int n = snprintf(cand, sizeof cand, "%s/%s (other %d).sav.tns", dir, b, k);
        if (n < 0 || (size_t) n >= sizeof cand || (size_t) n >= sizeof battery) break;
        memcpy(battery, cand, (size_t) n + 1);
        snprintf(msg, sizeof msg, "Save unreadable: saving as (other %d)", k);
        platform_log("battery: primary unreadable; saving session to %s", battery);
        app_osd(msg);
        return;
    }

    dropped = 1;
    platform_log("battery: primary unreadable and no free (other N) slot: saving off for this game");
    app_osd("Can't read the save: saving off for this game");
}

static void bj_reset_state(void);

void saves_open(const char *game_path)
{
    if (!stage_cleaned) {
        /* review-usbdrive2 N14: a STAGE a reset left in the middle of a state's copy (6 MB of the calculator's room) */
        char stage[512];
        stage_cleaned = 1;
        stage_path(stage, sizeof stage);
        if (exists(stage)) {
            dev_quiet_wait(QW_STATE);
            dev_quiet_note_write();
            platform_log("saves: a state's copy a reset left (%s) removed: %d", stage, platform_remove(stage));
            dev_quiet_done(QW_STATE);
        }
    }
    bj_reset_state();
    saves_battery_path(game_path, battery, sizeof battery);
    have_game = 1;
    quiet = 0;
    retry_wait = RETRY_MIN;
    was_dirty = 0;
    dropped = 0;
    held_said = 0;
    full_said = 0;
    on_drive = on_usb(game_path);
    if (on_drive) { open_drive_save(game_path); return; }
    saves_recover(battery);
    if (exists(battery)) {
        int r = nds_core_backup_load(battery);
        platform_log("battery load %s: %d", battery, r);
        if (r == -1) {
            if (no_save_chip) {
                dropped = 1;
                platform_log("battery: game has no save chip; leaving stray %s untouched", battery);
            } else {
                open_calc_unreadable(game_path);
            }
        }
        else if (r < 0) {
            /* Temporary load failure (I/O error or out of memory): do not treat the primary save as corrupt
             * or divert progress into "(other N)", which a later launch would ignore once the primary loads. */
            dropped = 1;
            platform_log("battery: temporary load failure (%d): saving off for this game", r);
            app_osd("Can't read the save: saving off for this game");
        }
    }
}

int saves_held(void) { return have_game && on_drive && exists(held); }

uint32_t saves_quiet_frames(void) { return quiet; }

/* ---- fe/polish1 item 5: a calculator game's in-game battery save by steps (gpSP r19 nspire_backup.c BJ_CREATE /
 * BJ_WRITE / BJ_CLOSE / BJ_PLACE, its DEVNOTES "A save's OS calls"): the save memory taken at once (the core's
 * nds_core_backup_flush_fp into memory: its dirty flag cleared then), then one file call a frame: NAME.part made,
 * written 64 KB a frame, closed; .part -> .tmp; NAME -> NAME.rollback; .tmp -> NAME; the rollback removed. The same
 * files in the same order as write_replace + platform_replace_file, so saves_recover reads a cut at any step as
 * before (a .part is a cut-off write, a .tmp a whole one); the stats those make are known here (saves_open's recover
 * left no .part, .tmp or .rollback; NAME is there after a load or a write). The menu, Restart and the game's end finish
 * a job under way first (bj_finish). No memory for the copy, or a game on the drive: the whole write in the frame. */
enum { BJ_IDLE, BJ_OPEN, BJ_WRITE, BJ_CLOSE, BJ_TMP, BJ_ASIDE, BJ_PLACE, BJ_DROP };
#define BJ_PIECE (64u * 1024u)
static struct {
    int step, have_name, retry;     /* retry: a job that failed: the next safe point or tick writes the save whole */
    uint8_t *buf;
    size_t size, cap, done;
    FILE *f;
    uint32_t t0, frames, calls, worst_ticks;
    const char *worst;
} bj;
static const char *const bj_names[] = { "", "make .part", "write", "close", ".part -> .tmp", "NAME -> .rollback",
                                        ".tmp -> NAME", "the rollback removed" };
static ssize_t bj_put(void *c, const char *b, size_t n)
{
    (void) c;
    if (bj.size + n > bj.cap) {
        size_t cap = bj.cap ? bj.cap * 2 : 64 * 1024;
        while (cap < bj.size + n) cap *= 2;
        uint8_t *nb = realloc(bj.buf, cap);
        if (!nb) return -1;
        bj.buf = nb;
        bj.cap = cap;
    }
    memcpy(bj.buf + bj.size, b, n);
    bj.size += n;
    return (ssize_t) n;
}
static void bj_paths(char *part, char *tmp, char *rb, size_t n)
{
    snprintf(part, n, "%s.part", battery);
    snprintf(tmp, n, "%s.tmp", battery);
    snprintf(rb, n, "%s.rollback", battery);
}
static void bj_free(void) { free(bj.buf); bj.buf = NULL; bj.size = bj.cap = bj.done = 0; bj.step = BJ_IDLE; }
static void bj_reset_state(void)
{
    if (bj.f) { fclose(bj.f); bj.f = NULL; }
    bj.retry = 0;
    bj_free();
}
/* take the save memory (0), or -1: no memory (the caller writes it whole) */
static int bj_take(void)
{
    cookie_io_functions_t io = { NULL, bj_put, NULL, NULL };
    bj.size = bj.done = 0;
    FILE *m = fopencookie(NULL, "wb", io);
    if (!m) return -1;
    setvbuf(m, NULL, _IONBF, 0);
    int r = nds_core_backup_flush_fp(m);
    fclose(m);
    if (r || !bj.size) { bj_free(); return -1; }
    bj.have_name = exists(battery);   /* (the .part, .tmp and .rollback are not there: saves_open's recover, or a job's end) */
    bj.step = BJ_OPEN;
    bj.t0 = platform_ticks();
    bj.frames = bj.calls = bj.worst_ticks = 0;
    bj.worst = "";
    return 0;
}
/* one file call; 1 when the job is over (written, or failed: bj.retry) */
static int bj_step(void)
{
    char part[600], tmp[600], rb[600];
    bj_paths(part, tmp, rb, sizeof part);
    uint32_t t = platform_ticks();
    int ok = 1, step = bj.step;
    switch (bj.step) {
    case BJ_OPEN:
        dev_quiet_note_write();
        bj.f = fopen(part, "wb");
        ok = bj.f != NULL;
        bj.step = BJ_WRITE;
        break;
    case BJ_WRITE: {
        size_t k = bj.size - bj.done < BJ_PIECE ? bj.size - bj.done : BJ_PIECE;
        ok = fwrite(bj.buf + bj.done, 1, k, bj.f) == k;
        bj.done += k;
        if (bj.done >= bj.size) bj.step = BJ_CLOSE;
        break;
    }
    case BJ_CLOSE:
        ok = fflush(bj.f) == 0 && !ferror(bj.f);
        ok = fclose(bj.f) == 0 && ok;   /* review-fe-hw 4: the last block reaches the disk only in fclose */
        bj.f = NULL;
        bj.step = BJ_TMP;
        break;
    case BJ_TMP:
        ok = platform_rename(part, tmp) == 0;
        bj.step = bj.have_name ? BJ_ASIDE : BJ_PLACE;
        break;
    case BJ_ASIDE:
        ok = platform_rename(battery, rb) == 0;
        bj.step = BJ_PLACE;
        break;
    case BJ_PLACE:
        ok = platform_rename(tmp, battery) == 0;
        if (!ok && bj.have_name) platform_rename(rb, battery);
        bj.step = bj.have_name ? BJ_DROP : BJ_IDLE;
        break;
    case BJ_DROP:
        remove(rb);   /* (not a .tns name: nothing for the OS's list) */
        bj.step = BJ_IDLE;
        break;
    }
    t = platform_ticks() - t;
    bj.calls++;
    if (t >= bj.worst_ticks) { bj.worst_ticks = t; bj.worst = bj_names[step]; }
    if (!ok) {
        /* the files as the whole write leaves them after a failure: no .part, the old NAME */
        if (bj.f) { fclose(bj.f); bj.f = NULL; }
        remove(part);
        if (step >= BJ_TMP) saves_recover(battery);
        platform_log("battery write %s by steps: failed at \"%s\": written whole at the next chance", battery, bj_names[step]);
        bj.retry = 1;
        bj_free();
        return 1;
    }
    if (bj.step == BJ_IDLE) {
        platform_log("battery write %s by steps: 0 (%u bytes, %u file calls over %u frames, %u ms, the longest %u ms: %s)",
                     battery, (unsigned) bj.size, (unsigned) bj.calls, (unsigned) bj.frames + 1,
                     (unsigned) ((uint64_t) (platform_ticks() - bj.t0) * 1000 / TICK_HZ),
                     (unsigned) ((uint64_t) bj.worst_ticks * 1000 / TICK_HZ), bj.worst);
        bj_free();
        return 1;
    }
    return 0;
}
static void bj_finish(void)
{
    while (bj.step != BJ_IDLE && !bj_step()) { }
}

int saves_job_step_test(void) { return bj.step != BJ_IDLE; }
void saves_job_cut_test(void)
{
    if (bj.f) fclose(bj.f);
    bj.f = NULL;
    bj_free();
}
void saves_drop(void) { bj_finish(); bj.retry = 0; dropped = 1; }   /* (a job's copy was taken before: its save is whole) */

int saves_hold_now(void)
{
    if (!have_game || !on_drive || dropped) return 0;
    if (!nds_core_backup_dirty() && !bj.retry) return exists(held) ? 1 : 0;
    dev_quiet_wait(QW_BATTERY);
    int r = write_held();
    dev_quiet_done(QW_BATTERY);
    if (!r) {
        bj.retry = 0;
        full_said = 0;
        retry_wait = RETRY_MIN;
        quiet = 0;
        was_dirty = 0;
        say_once("USB drive out: save kept on the calculator");
    } else {
        bj.retry = 1;
    }
    return r ? -1 : 1;
}

int saves_unsaved(void)
{
    return have_game && !dropped && (bj.retry || nds_core_backup_dirty() || bj.step != BJ_IDLE);
}

/* the in-frame write (the 60-frame rule): the calculator's file only (a drive game's HELD), in the sound's bracket */
static int flush_core(void)
{
    bj_finish();   /* (a job under way first: the files in their order) */
    if (!nds_core_backup_dirty() && !bj.retry) return 0;
    devices_call_begin();   /* (in a game's frame: inside the sound's bracket, gpSP final/pace6's rule; a menu: nothing) */
    int r;
    if (on_drive) r = write_held();
    else {
        dev_quiet_note_write();
        r = write_replace(battery, nds_core_backup_flush, NULL);
        platform_log("battery write %s: %d", battery, r);
    }
    devices_call_end();
    bj.retry = r != 0;
    if (r) {
        say_calc_full();
        retry_wait = retry_wait < RETRY_MAX / 2u ? retry_wait * 2u : RETRY_MAX;
    } else {
        full_said = 0;
        retry_wait = RETRY_MIN;
    }
    quiet = 0;
    was_dirty = 0;
    return r ? -1 : 0;
}

/* the safe points (the menu, Restart, the game's end): a drive game's HELD onto the drive too */
int saves_flush(void)
{
    if (!have_game || dropped) return 0;
    int r = flush_core();
    if (r != 0) return r;
    if (on_drive) (void) put_held();
    return 0;
}

/* The core has one dirty flag and no write counter, so "quiet" is counted from when the flag was first seen set:
 * the game writes its save in a burst of commands over a few frames; 60 frames after the burst began (DESIGN 2.4:
 * 60 frames after the last write) is the earliest a flush can come. A write later in the burst sets nothing new,
 * so the flush may come before a long burst ends; the next flush catches the rest. A drive game the same, into HELD
 * on the calculator (review-usbdrive 3): the drive is written only at the safe points. */
void saves_tick(void)
{
    if (!have_game || dropped) return;
    if (bj.step != BJ_IDLE) {
        /* fe/polish1 item 5: a job under way: its next file call, when the USB tree lets storage write (dev_quiet.h) */
        bj.frames++;
        if (dev_quiet_ready(QW_BATTERY)) {
            devices_call_begin();
            (void) bj_step();
            devices_call_end();
            dev_quiet_done(QW_BATTERY);
        }
        return;
    }
    if (!nds_core_backup_dirty() && !bj.retry) { was_dirty = 0; quiet = 0; return; }
    if (!was_dirty) { was_dirty = 1; quiet = 0; return; }
    /* the USB rule (dev_quiet.h): while the tree is busy the save waits (the core keeps its dirty flag, nothing is
     * lost), QUIET_ACT_MAX_MS at the most. After a failed write, retry_wait backs off so a full disk is not hammered
     * every second. */
    uint32_t wait = bj.retry ? retry_wait : RETRY_MIN;
    if (++quiet >= wait && dev_quiet_ready(QW_BATTERY)) {
        /* item 5: a calculator game's save by steps (bj_take: the save memory copied, then a file call a frame); a
         * drive game's, a failed job's retry or no memory for the copy: whole, as before. clock1 (review 2 of clock1,
         * 2): no flash write at a raised clock: when the hold had to lower it, the save is written whole under that
         * one hold (two clock switches), not by steps (two switches a step) */
        int held = clock_mode_hold ? clock_mode_hold() : 0;
        if (!held && !on_drive && !bj.retry && !bj_take()) {
            quiet = 0;
            was_dirty = 0;
        } else
            flush_core();
        if (clock_mode_release) clock_mode_release(held);
        dev_quiet_done(QW_BATTERY);
    }
}

int saves_flush_wait(void)
{
    if (!have_game || dropped || (!nds_core_backup_dirty() && !bj.retry && bj.step == BJ_IDLE && !(on_drive && exists(held)))) return 0;
    dev_quiet_wait(QW_BATTERY);
    int r = saves_flush();
    dev_quiet_done(QW_BATTERY);
    return r;
}

void saves_close(void)
{
    saves_flush_wait();
    bj_reset_state();
    have_game = 0;
    no_save_chip = 0;
}

/* ---- states ---- */
static int state_reason;
int saves_state_reason(void) { return state_reason; }

int saves_state_save(const char *game_path, int slot, state_timing *timing)
{
    char path[512];
    state_reason = VFS_DRIVE_OK;
    if (on_usb(game_path)) {
        uint32_t start = state_now(timing);
        int told = drive_told();
        if (told) saves_state_path(game_path, slot, path, sizeof path);
        int live = told && usbfile_drive_live();
        state_elapsed(timing, STATE_STAGE, start);
        if (!told) { state_reason = VFS_DRIVE_FAILED; platform_log("state save slot %d: the drive's names not told", slot); return -1; }
        if (!live) { state_reason = VFS_DRIVE_GONE; platform_log("state save slot %d: no drive", slot); return -1; }
        /* The name claim is a separate transaction. Already claimed names skip it. */
        if (id_claim) {
            start = state_now(timing);
            int r = claim_name();
            state_elapsed(timing, STATE_CLAIM, start);
            if (r) { state_reason = VFS_DRIVE_FAILED; platform_log("state save slot %d: the name not claimed", slot); return -1; }
        }
        dev_quiet_note_write();
        state_reason = usbfile_save_state(path, nds_core_state_save_fp, timing);
        platform_log("state save slot %d (USB drive, streamed): %d", slot, state_reason);
        return state_reason ? -1 : 0;
    }
    saves_state_path(game_path, slot, path, sizeof path);
    dev_quiet_note_write();
    int r = write_replace(path, nds_core_state_save, timing);
    if (r) state_reason = VFS_DRIVE_FAILED;
    platform_log("state save slot %d: %d", slot, r);
    return r;
}

/* review-usbdrive2 N2: a state from the drive is never half-loaded: read whole into memory (or, without the memory,
 * onto the calculator through STAGE: only ever from the paused page or the menu), its size and its "FRMS" trailer
 * checked, and only then given to the core */
struct memrd { const uint8_t *p; size_t n, at; };
#ifdef __NEWLIB__
typedef off_t cookie_off;   /* (newlib's cookie_seek_function_t takes an off_t) */
#else
typedef off64_t cookie_off;
#endif
static ssize_t mem_read(void *c, char *b, size_t n)
{
    struct memrd *m = c;
    size_t k = m->n - m->at < n ? m->n - m->at : n;
    memcpy(b, m->p + m->at, k);
    m->at += k;
    return (ssize_t) k;
}
static int mem_seek(void *c, cookie_off *o, int w)
{
    struct memrd *m = c;
    cookie_off to = w == SEEK_SET ? *o : w == SEEK_CUR ? (cookie_off) m->at + *o : (cookie_off) m->n + *o;
    if (to < 0 || to > (cookie_off) m->n) return -1;
    m->at = (size_t) to;
    *o = to;
    return 0;
}
static int whole_state(const uint8_t *tail, uint32_t size) { uint32_t t; memcpy(&t, tail, 4); return size >= 16 && t == 0x534D5246u; }

int saves_test_refuse_load_memory;   /* (tests: the STAGE way of a drive state's load) */

static int load_from_memory(const uint8_t *buf, uint32_t size)
{
    struct memrd m = { buf, size, 0 };
    cookie_io_functions_t io = { mem_read, NULL, mem_seek, NULL };
    FILE *mf = fopencookie(&m, "rb", io);
    int r = mf ? nds_core_state_load_fp(mf) : -1;
    if (mf) fclose(mf);
    return r;
}

static int file_in(void *f, uint32_t off, void *dst, uint32_t n)
{
    return fseek(f, (long) off, SEEK_SET) || fread(dst, 1, n, f) != n;
}
static int file_out(void *f, const void *data, uint32_t n) { return fwrite(data, 1, n, f) != n; }

/* A packed state (lz4s.h) of `size` bytes, its file read through in: unpacked whole, its checksum and its trailer right,
 * and only then given to the core; in memory, or without the memory through STAGE. *good: it was whole. */
static int load_packed(lz4s_in in, void *ctx, uint32_t file_size, uint32_t size, int *good, state_timing *timing)
{
    char stage[512];
    int r = -1;
    uint32_t start = state_now(timing);
    *good = 0;
    uint8_t *buf = saves_test_refuse_load_memory ? NULL : malloc(size);
    if (buf) {
        int u = lz4s_unpack(in, ctx, file_size, buf, size, NULL, NULL);
        *good = !u && whole_state(buf + size - 8, size);
        state_elapsed(timing, STATE_STAGE, start);
        if (*good) {
            start = state_now(timing);
            r = load_from_memory(buf, size);
            state_elapsed(timing, STATE_PAYLOAD, start);
        }
        free(buf);
        if (u != LZ4S_NO_MEMORY) return r;
        start = state_now(timing);
    }
    stage_path(stage, sizeof stage);
    dev_quiet_note_write();
    FILE *f = fopen(stage, "wb");
    int ok = f && !lz4s_unpack(in, ctx, file_size, NULL, size, file_out, f);
    if (f && fclose(f)) ok = 0;
    if (ok) {
        uint8_t tail[8];
        ok = (f = fopen(stage, "rb")) && !fseek(f, -8, SEEK_END) && fread(tail, 1, 8, f) == 8 && whole_state(tail, size);
        if (f) fclose(f);
    }
    *good = ok;
    state_elapsed(timing, STATE_STAGE, start);
    if (ok) {
        start = state_now(timing);
        r = nds_core_state_load(stage);
        state_elapsed(timing, STATE_PAYLOAD, start);
    }
    platform_remove(stage);
    return r;
}

/* The size of the state in a file of n bytes that ends in tail: 0 not a packed one */
static uint32_t packed_size(const uint8_t tail[LZ4S_TAIL], uint32_t n)
{
    uint32_t size = n > LZ4S_TAIL ? lz4s_size(tail) : 0;
    return size >= 16 && size <= 64u << 20 ? size : 0;
}
static int drive_state_load(const char *path, int slot, state_timing *timing)
{
    char stage[512];
    int r = -1;
    uint32_t size = 0;
    uint32_t start = state_now(timing);
    (void) usbfile_settle_checked(path, USBF_STATE);
    int f = usbfile_find(path, &size);
    state_elapsed(timing, STATE_STAGE, start);
    if (f == 0) { state_reason = STATE_EMPTY; platform_log("state load slot %d (USB drive): none", slot); return -1; }
    state_reason = VFS_DRIVE_FAILED;
    if (f < 0) { platform_log("state load slot %d (USB drive): can't tell", slot); return -1; }
    start = state_now(timing);
    usbfile *u = usbfile_open(path);
    uint8_t end[LZ4S_TAIL];
    int known = u && usbfile_size(u) == size &&
                (size < sizeof end || !(size > 196608u ? usbfile_read_small : usbfile_read)(u, size - sizeof end, end, sizeof end));
    uint32_t unpacked = known ? packed_size(end, size) : 0;
    if (unpacked) {
        int good;
        r = load_packed(usbfile_in, u, size, unpacked, &good, timing);
        usbfile_close(u);
        if (good && (!r || r == -2)) state_reason = VFS_DRIVE_OK;
        platform_log("state load slot %d (USB drive, %u bytes packed, %u whole): %d", slot, (unsigned) size, (unsigned) unpacked, r);
        return r;
    }
    uint8_t *buf = size >= 16 && !saves_test_refuse_load_memory ? malloc(size) : NULL;
    if (buf) {
        int ok = known;
        for (uint32_t at = 0; ok && at < size; at += 65536u)
            ok = usbfile_read(u, at, buf + at, size - at < 65536u ? size - at : 65536u) == 0;
        usbfile_close(u);
        ok = ok && whole_state(buf + size - 8, size);
        state_elapsed(timing, STATE_STAGE, start);
        if (ok) {
            start = state_now(timing);
            r = load_from_memory(buf, size);
            state_elapsed(timing, STATE_PAYLOAD, start);
            if (!r || r == -2) state_reason = VFS_DRIVE_OK;
        }
        free(buf);
        platform_log("state load slot %d (USB drive, %u bytes read whole into memory): %d", slot, (unsigned) size, r);
        return r;
    }
    usbfile_close(u);
    /* no memory for it: through STAGE on the calculator (the page or the menu: paused, inside the quiet wait) */
    stage_path(stage, sizeof stage);
    dev_quiet_note_write();
    int ok = usbfile_get_to(path, stage) == 0;
    if (ok) {
        FILE *c = fopen(stage, "rb");
        uint8_t tail[8];
        long n = -1;
        ok = c && fseek(c, 0, SEEK_END) == 0 && (n = ftell(c)) == (long) size && fseek(c, -8, SEEK_END) == 0 &&
                 fread(tail, 1, 8, c) == 8 && whole_state(tail, size);
        if (c) fclose(c);
    }
    state_elapsed(timing, STATE_STAGE, start);
    if (ok) {
        start = state_now(timing);
        r = nds_core_state_load(stage);
        state_elapsed(timing, STATE_PAYLOAD, start);
        if (!r || r == -2) state_reason = VFS_DRIVE_OK;
    }
    platform_remove(stage);
    platform_log("state load slot %d (USB drive, through the calculator): %d", slot, r);
    return r;
}

int saves_state_load(const char *game_path, int slot, state_timing *timing)
{
    char path[512];
    uint32_t start = state_now(timing);
    state_reason = VFS_DRIVE_OK;
    if (bj.step != BJ_IDLE) {
        dev_quiet_wait(QW_BATTERY);
        int held = clock_mode_hold ? clock_mode_hold() : 0;
        devices_call_begin();
        bj_finish();
        devices_call_end();
        if (clock_mode_release) clock_mode_release(held);
        dev_quiet_done(QW_BATTERY);
    }
    if (on_usb(game_path)) {
        int told = drive_told();
        if (told) saves_state_path(game_path, slot, path, sizeof path);
        state_elapsed(timing, STATE_STAGE, start);
        if (!told) { state_reason = VFS_DRIVE_FAILED; platform_log("state load slot %d: the drive's names not told", slot); return -1; }
        /* The USB-quiet rule also covers the calculator STAGE file. */
        start = state_now(timing);
        dev_quiet_wait(QW_STATE);
        state_elapsed(timing, STATE_WAIT, start);
        int r = drive_state_load(path, slot, timing);
        dev_quiet_done(QW_STATE);
        if (r == 0) {
            bj.retry = 0;
            was_dirty = 0;
            quiet = 0;
            retry_wait = RETRY_MIN;
            full_said = 0;
        }
        return r;
    }
    saves_state_path(game_path, slot, path, sizeof path);
    saves_recover(path);
    int present = exists(path);
    state_elapsed(timing, STATE_STAGE, start);
    if (!present) { state_reason = STATE_EMPTY; platform_log("state load slot %d: none", slot); return -1; }
    int r;
    uint32_t size = 0, unpacked = 0;
    uint8_t end[LZ4S_TAIL];
    FILE *f = fopen(path, "rb");      /* (one copied here from a drive's folder is packed) */
    if (f && !fseek(f, 0, SEEK_END) && (size = (uint32_t) ftell(f)) > sizeof end && !file_in(f, size - sizeof end, end, sizeof end))
        unpacked = packed_size(end, size);
    if (unpacked) {
        int good;
        r = load_packed(file_in, f, size, unpacked, &good, timing);
        fclose(f);
    } else {
        if (f) fclose(f);
        start = state_now(timing);
        r = nds_core_state_load(path);
        state_elapsed(timing, STATE_PAYLOAD, start);
    }
    if (r == -1) state_reason = VFS_DRIVE_FAILED;
    if (r == 0) {
        /* A loaded state replaces backup RAM with the state's older save (saveDirty == 0). Clear any
         * pending retry so the next tick/flush never overwrites the newer save file on disk. */
        bj.retry = 0;
        was_dirty = 0;
        quiet = 0;
        retry_wait = RETRY_MIN;
        full_said = 0;
    }
    platform_log("state load slot %d: %d", slot, r);
    return r;
}

void saves_state_label(const char *game_path, int slot, char *out, size_t n)
{
    char path[512];
    struct stat st;
    saves_state_path(game_path, slot, path, sizeof path);
    if (stat(path, &st)) { snprintf(out, n, "empty"); return; }
    /* civil date from days since 1970 (Howard Hinnant's algorithm), no localtime (rtc_fixed.cpp wraps it) */
    long t = (long) st.st_mtim.tv_sec, days = t / 86400, sec = t % 86400;
    long zz = days + 719468, era = zz / 146097, doe = zz - era * 146097;
    long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    snprintf(out, n, "%02ld-%02ld %02ld:%02ld", m, d, sec / 3600, sec / 60 % 60);
}
