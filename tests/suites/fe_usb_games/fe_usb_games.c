/* fe_usb_games (make test-games, branch fe/usbdrive): NSMB from the PC's pretend USB drive (src/app/dev/dev_host.c;
 * the .ndz is build/ndz-usb/nsmb.ndz, packed beforehand with tools/ndz.py --strict --split 0,
 * read in place by mcopy into a FAT32 image under build/tests/fe_usb_games), booted by the PC frontend with the
 * noods_games key script: the frames it is handed for 3399 and 3699 have the fast goldens' hashes (as fe_games's from
 * the calculator's folder; the top screen: the layout shows only it); the game's battery save is due at the menu with the drive pulled out: kept on the
 * calculator and said; the drive back, written onto it (8 KB, zNDS4NSPIRE_files/nsmb.ndz.sav.tns) and the
 * calculator's copy removed. */
#include <stdio.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include "check.h"

#define D "build/tests/fe_usb_games"
#define NDZ "build/ndz-usb/nsmb.ndz"

static int run(const char *cmd) { int r = system(cmd); return r == -1 ? -1 : WEXITSTATUS(r); }
static int has(const char *text)
{
    char cmd[600];
    snprintf(cmd, sizeof cmd, "grep -qF -- '%s' " D "/fe.log", text);
    return run(cmd) == 0;
}

/* the kept copies of nsmb.ndz on the calculator (nsmb.ndz.<CODE>.sav.usb.tns and its .mark) */
static int kept(const char *n) { return !strncmp(n, "nsmb.ndz.", 9) && strstr(n, ".sav.usb.tns") != NULL; }
static unsigned kept_count(void)
{
    unsigned k = 0;
    DIR *d = opendir(D "/files");
    for (struct dirent *e; d && (e = readdir(d)); ) k += kept(e->d_name);
    if (d) closedir(d);
    return k;
}
static void remove_kept(void)
{
    char p[600];
    DIR *d = opendir(D "/files");
    for (struct dirent *e; d && (e = readdir(d)); )
        if (kept(e->d_name)) { snprintf(p, sizeof p, D "/files/%s", e->d_name); remove(p); }
    if (d) closedir(d);
}

/* integ/r3: a program file whose settings say sndhle=0 (the app's default is the sound HLE on, mode 3; the goldens
 * these frames are checked against were made with the game's own driver, the headless default) */
static void program_sndhle_off(void)
{
    static const char text[] = "nds4nspire settings 1\nsndhle=0\n";
    FILE *f = fopen(D "/prog.tns", "wb");
    if (!f) return;
    for (int i = 0; i < 3000; i++) fputc(i & 0xFF, f);
    fwrite(text, 1, sizeof text - 1, f);
    for (size_t i = sizeof text - 1; i < 4096; i++) fputc(0, f);
    unsigned char ft[16] = { 'N', 'D', 'S', '4', 'N', 'C', 'F', 'G', (unsigned char) (sizeof text - 1), 0, 0, 0, 0, 16, 0, 0 };
    fwrite(ft, 1, 16, f);
    fclose(f);
}

void suite_run(void)
{
    if (run("test -s " NDZ)) { printf("  fe_usb_games: %s not there: skipped\n", NDZ); CHECK(1); return; }
    CHECK(run("mkdir -p " D "/games " D "/files build/shots/usbdrive") == 0);
    remove_kept();
    CHECK(run("truncate -s 0 " D "/drive.img && truncate -s 96M " D "/drive.img && mkfs.vfat -F 32 -n NDSDRIVE " D "/drive.img >/dev/null "
              "&& MTOOLS_SKIP_CHECK=1 mmd -i " D "/drive.img ::/nds && MTOOLS_SKIP_CHECK=1 mcopy -i " D "/drive.img " NDZ " ::/nds/nsmb.ndz") == 0);
    program_sndhle_off();
    CHECK(run(": > " D "/fe.log && " NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " D "/games --files " D "/files --usb " D "/drive.img "
              "--program " D "/prog.tns "
              "--game usb:/nds/nsmb.ndz --frameskip 1 --seen-help --hashes --shots build/shots/usbdrive --log " D "/fe.log "
              "--script tests/suites/fe_usb_games/nsmb.script >/dev/null 2>&1") == 0);
    CHECK(!has("script: FAILED"));
    CHECK(has("open usb:/nds/nsmb.ndz (save db 1)"));
    CHECK(has("fhash 3399 top=c3e2354a "));
    CHECK(has("fhash 3699 top=3f1fecf6 "));
    /* (review-usbdrive2 N3: the kept copy's name has the game code) */
    CHECK(run("grep -Eq 'battery kept on the calculator " D "/files/nsmb[.]ndz[.][A-Z0-9_]{4}[.]sav[.]usb[.]tns: 0' " D "/fe.log") == 0);
    CHECK(has("osd: USB drive out: save kept on the calculator") && !has("ui: text cut short"));
    CHECK(has("battery to the drive usb:/zNDS4NSPIRE_files/nsmb.ndz.sav.tns: 0"));
    CHECK(kept_count() == 0);
    CHECK(run("MTOOLS_SKIP_CHECK=1 mdir -i " D "/drive.img ::/zNDS4NSPIRE_files | grep -Eq 'nsmb +ndz.sav.tns +8192|8192.*nsmb.ndz.sav.tns'") == 0);

    /* review-usbdrive 5: Leave with a save the calculator can't keep: asked again, Wait back to the page */
    CHECK(run("mkdir -p " D "/files_ro && chmod 555 " D "/files_ro") == 0);
    /* (a drive with no save of NSMB yet: the game makes one at once, so its save is due) */
    CHECK(run("truncate -s 0 " D "/drive.img && truncate -s 96M " D "/drive.img && mkfs.vfat -F 32 -n NDSDRIVE " D "/drive.img >/dev/null "
              "&& MTOOLS_SKIP_CHECK=1 mmd -i " D "/drive.img ::/nds && MTOOLS_SKIP_CHECK=1 mcopy -i " D "/drive.img " NDZ " ::/nds/nsmb.ndz") == 0);
    CHECK(run(": > " D "/full.log && " NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " D "/games --files " D "/files_ro --usb " D "/drive.img "
              "--game usb:/nds/nsmb.ndz --frameskip 1 --seen-help --cache 1024 --shots build/shots/usbdrive --log " D "/full.log "
              "--script tests/suites/fe_usb_games/full.script >/dev/null 2>&1") == 0);
    CHECK(run("chmod 755 " D "/files_ro") == 0);
    CHECK(run("! grep -q 'script: FAILED' " D "/full.log") == 0);
    CHECK(run("grep -q 'drive: the battery save could not be kept on the calculator: asked again' " D "/full.log") == 0);
}
