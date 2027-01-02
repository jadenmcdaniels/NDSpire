/* fe_usb (branch fe/usbdrive): the USB drive through the PC frontend (build/pc/nds4nspire) on nspire-usbms's pretend
 * drive (src/app/dev/dev_host.c: fake_drive.c under the real msc.c, usbms.c, FatFs and gpSP's nspire_drive.c; a FAT32
 * image made of a folder), with free homebrew read in place through symlinks (traffic_escape.nds, spirits_ds.nds
 * packed into an .ndz under build/ by tools/ndz.py, rockwrestler.nds as "another game of the same name").
 *   list    no drive: the USB DRIVE item says "plug in"; plugged in later: opening, then its size; its top folder (nds/,
 *           BACK), the folder (the games' banner titles, BACK), BACK twice to the USB DRIVE item; pulled: "plug in"
 *   before  in before the start: "unplug ... plug it in again"; replugged it opens
 *   play    a game played from the drive: every frame's hashes equal the same game's from the calculator's folder
 *   pull    pulled out in the game (a 64 KB ROM cache, so the game reads the drive in play): the game waits on the
 *           page, plugged back it goes on, and every frame to 600 still equals the calculator's (no byte of the pause
 *           reached the game)
 *   leave   pulled out, the player leaves: the list again, no frame of the game after the pause
 *   other   another drive with a file of the same name: "not the same game file", the game waits; the right one: on
 *   states  a state saved to slot 1 on the drive (in zNDS4NSPIRE_files, with its picture) and loaded; the drive out:
 *           the save fails and says so
 *   sound   the adapter and the drive together: the adapter streams while the game reads the drive, the reads in the
 *           sound's bracket; both drivers stopped at the quit
 *   nomem   a heap too small: "Not enough memory for this game" for a drive game, nothing opened
 *   abort   abort()'s USB stop with a drive attached stops the drive's driver too (PocketSNES review R1)
 *   replugN / replugNu, hubempty, hubbefore, hubsound, hubpull, hubdead: review-usbdrive 9 on dev_host.c's model of
 *           TI's suspend of what nobody uses (--sleepy): the page's replug after 1, 5, 30 s (u: an OS whose code isn't
 *           the known one), a drive into a hub put in empty, a hub in before the start, the drive pulled from the hub
 *           while the sound streams, the hub pulled, a dead hub said (no power restart)
 *   hubquiet, statecut, suspendport(u), staledev, hubidle: review-usbdrive2 N1, N2, N8, N11, N13
 *   mixgate the core mixes only while the sound driver has an adapter set up (mix-gate): a drive alone (play), silent;
 *           drive + adapter (sound, hubsound), mixing; an adapter into the hub mid-game, mixing from the frame after its
 *           set-up; pulled, silent from the next frame
 *   jit     the FAST CPU tile on (the brief's point 7): a drive game with the JIT, the drive pulled, the player leaves:
 *           the marker in the program file is OK again after the close, never on the drive; the paused game's marker
 *           RUNNING (the game was open with the JIT), which a freeze there would leave for the next start */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include "check.h"

#define D "build/tests/fe_usb"
#define S "tests/suites/fe_usb/"
#define R NDSPIRE_TESTROMS_DIR
#define SHOTS "build/shots/usbdrive"
/* (fe/trim: the fast CPU is on at every start; FE keeps the exact CPU for the runs about other things, FEJ (the runs
 * whose program file says cpu_jit=1) has it on as before) */
#define FEJ NDSPIRE_BUILD_DIR "/pc/nds4nspire --games " D "/games --files " D "/files --frameskip 1 --seen-help --shots " SHOTS " "
#define FE FEJ "--exact-cpu "

static int run(const char *cmd) { int r = system(cmd); return r == -1 ? -1 : WEXITSTATUS(r); }

static int fe_with(const char *how, const char *name, const char *args)
{
    char cmd[1000];
    snprintf(cmd, sizeof cmd, ": > " D "/%s.log && %s%s --log " D "/%s.log --script " S "%s.script >/dev/null 2>&1",
             name, how, args, name, name);
    return run(cmd);
}
static int fe(const char *name, const char *args) { return fe_with(FE, name, args); }
static int fej(const char *name, const char *args) { return fe_with(FEJ, name, args); }
static int has(const char *log, const char *text)
{
    char cmd[700];
    snprintf(cmd, sizeof cmd, "grep -qF -- '%s' " D "/%s.log", text, log);
    return run(cmd) == 0;
}
static unsigned count(const char *log, const char *text)
{
    char cmd[700], line[64];
    unsigned n = 0;
    snprintf(cmd, sizeof cmd, "grep -cF -- '%s' " D "/%s.log", text, log);
    FILE *p = popen(cmd, "r");
    if (p && fgets(line, sizeof line, p)) n = (unsigned) strtoul(line, NULL, 10);
    if (p) pclose(p);
    return n;
}
static void ok_run(const char *log)
{
    CHECK(!has(log, "script: FAILED"));
    CHECK(has(log, "exit after"));
    CHECK(!has(log, "ui: text cut short"));
    CHECK(has(log, "fake usb at exit: registered 0 pipes 0 transfers 0 queued 0 callbacks 0"));
    CHECK(has(log, "drive at exit: driver stopped, attached 0"));
}

static void put_le32(uint8_t *dst, uint32_t word)
{
    for (unsigned i = 0; i < 4; i++) dst[i] = word >> (8 * i);
}

static void state_sync_failure(void)
{
    /* At VCOUNT 192 the guest reads one word from one of four rotating
     * cartridge pages. The 64 KiB cache cannot hold the four 32 KiB pages. */
    static const uint32_t arm9[] = {
        0xe59f0068, 0xe59f3068, 0xe59f5068, 0xe3a04487, 0xe28f8044, 0xe1a09008,
        0xe1d010b0, 0xe35100c0, 0x1afffffc, 0xe4986004, 0xe3560000, 0x01a08009,
        0x04986004, 0xe5836004, 0xe5834000, 0xe5931000, 0xe3110502, 0x0afffffc,
        0xe5952000, 0xe1d010b0, 0xe35100c0, 0x0afffffc, 0xeaffffee,
        0x800000b7, 0x000100b7, 0x800100b7, 0x000200b7, 0,
        0x04000006, 0x040001a4, 0x04100010
    };
    static uint8_t rom[0x40000];
    CHECK(run("mkdir -p " D "/sync/games " D "/sync/files") == 0);
    memcpy(rom, "STATE PROBE ####", 16);
    put_le32(rom + 0x20, 0x200);
    put_le32(rom + 0x24, 0x02000000);
    put_le32(rom + 0x28, 0x02000000);
    put_le32(rom + 0x2c, sizeof arm9);
    put_le32(rom + 0x30, 0x400);
    put_le32(rom + 0x34, 0x03800000);
    put_le32(rom + 0x38, 0x03800000);
    put_le32(rom + 0x3c, 4);
    put_le32(rom + 0x80, sizeof rom);
    put_le32(rom + 0x84, 0x200);
    for (unsigned i = 0; i < sizeof arm9 / sizeof *arm9; i++)
        put_le32(rom + 0x200 + 4 * i, arm9[i]);
    put_le32(rom + 0x400, 0xeafffffe);   /* ARM7 idle loop */
    for (unsigned i = 1; i < sizeof rom / 0x8000; i++)
        memset(rom + i * 0x8000, i, 0x8000);
    CHECK(run("truncate -s 0 " D "/sync/drive.img && truncate -s 48M " D "/sync/drive.img && "
              "mkfs.vfat -F 32 " D "/sync/drive.img >/dev/null") == 0);
    FILE *f = popen("MTOOLS_SKIP_CHECK=1 mcopy -i " D "/sync/drive.img - ::/probe.nds", "w");
    CHECK(f != NULL);
    if (!f) return;
    CHECK(fwrite(rom, 1, sizeof rom, f) == sizeof rom);
    CHECK(pclose(f) == 0);
    remove(D "/sync/files/nds4nspire_log.txt.tns");
    CHECK(run(": > " D "/sync.log && " NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " D "/sync/games --files " D
              "/sync/files --frameskip 1 --seen-help --hashes --usb " D "/sync/drive.img --game usb:/probe.nds "
              "--cache 64 --log " D "/sync.log --script " S "sync.script >/dev/null 2>&1") == 0);
    ok_run("sync");
    CHECK(run("awk '/osd: SAVE INTERRUPTED[.] CHECK SLOT 1[.]/ {msg=NR} "
              "/drive: a ROM read failed in play/ {miss=NR} /the game goes on/ {reopen=NR} "
              "END {exit !(msg && msg < miss && miss < reopen)}' " D "/sync.log") == 0);
    CHECK(run("grep -Eq 'drive reads in play: [1-9][0-9]* reads.* failed [1-9][0-9]*, reopened 2,' "
              D "/sync.log") == 0);
    /* The write-protect status for this attachment is still cached, so the
     * checked load reads the replaced slot (whose synced data and updated
     * directory entry reached the drive before the second SYNC failed) without writing. */
    CHECK(run("awk '/state load slot 1 .*: 0$/ {load=1; next} load && /^fhash / {ok=($2 == 28); exit} "
              "END {exit !ok}' " D "/sync.log") == 0);
    const char *prof = D "/sync/files/nds4nspire_log.txt.tns";
    char cmd[512];
    snprintf(cmd, sizeof cmd, "python3 tools/proflog.py %s --check", prof);
    CHECK(run(cmd) == 0);
    snprintf(cmd, sizeof cmd, "grep -Eq '^D state save slot 1 result 0 .*context input .*medium usb reason 0 .*"
             "claim_ms [0-9]+ stage_ms [0-9]+ payload_ms [0-9]+ commit_ms [0-9]+ thumb_ms [0-9]+$' %s", prof);
    CHECK(run(cmd) == 0);
    snprintf(cmd, sizeof cmd, "grep -Eq '^D state save slot 1 result -1 .*context input .*medium usb reason 6 .*"
             "claim_ms -1 stage_ms [0-9]+ payload_ms [0-9]+ commit_ms [0-9]+ thumb_ms -1$' %s", prof);
    CHECK(run(cmd) == 0);
    snprintf(cmd, sizeof cmd, "grep -Eq '^D state load slot 1 result 0 .*context input .*medium usb reason 0 .*"
             "claim_ms -1 stage_ms [0-9]+ payload_ms [0-9]+ commit_ms -1 thumb_ms [0-9]+$' %s", prof);
    CHECK(run(cmd) == 0);
    snprintf(cmd, sizeof cmd, "grep -Eq '^D state save slot 2 result 0 .*context menu .*medium usb reason 0 .*"
             "claim_ms -1 stage_ms [0-9]+ payload_ms [0-9]+ commit_ms [0-9]+ thumb_ms [0-9]+$' %s", prof);
    CHECK(run(cmd) == 0);
    snprintf(cmd, sizeof cmd, "grep -Eq '^D state load slot 2 result 0 .*context menu .*medium usb reason 0 .*"
             "claim_ms -1 stage_ms [0-9]+ payload_ms [0-9]+ commit_ms -1 thumb_ms [0-9]+$' %s", prof);
    CHECK(run(cmd) == 0);
}

int suite_probe(int argc, char **argv)
{
    if (argc != 2 || strcmp(argv[1], "save-fault")) return -1;
    state_sync_failure();
    return check_finish();
}

/* the frames 0..last of log a: hashes equal to log b's (every frame of a there in b alike); the count compared */
static int same_frames(const char *a, const char *b, unsigned last, unsigned *n)
{
    char cmd[900], line[64];
    snprintf(cmd, sizeof cmd, "python3 -I -c \"import re,sys\n"
             "def h(p):\n"
             "    d = {}\n"
             "    for l in open(p):\n"
             "        m = re.match(r'fhash (\\d+) (top=\\S+ bottom=\\S+)', l)\n"
             "        if m and int(m.group(1)) <= %u: d[int(m.group(1))] = m.group(2)\n"
             "    return d\n"
             "a = h('" D "/%s.log'); b = h('" D "/%s.log')\n"
             "bad = [k for k in a if b.get(k) != a[k]]\n"
             "print(len(a) if not bad else -1)\"", last, a, b);
    FILE *p = popen(cmd, "r");
    int ok = 0;
    *n = 0;
    if (p && fgets(line, sizeof line, p)) { long v = strtol(line, NULL, 10); ok = v > 0; *n = v > 0 ? (unsigned) v : 0; }
    if (p) pclose(p);
    return ok;
}

void suite_run(void)
{
    unsigned n;
    state_sync_failure();
    CHECK(run("mkdir -p " D "/games " D "/gref " D "/files " D "/drive/nds " D "/other/nds " SHOTS) == 0);
    CHECK(run("ln -sf " R "delve.nds " D "/games/delve.nds.tns && ln -sf " R "traffic_escape.nds " D "/gref/traffic_escape.nds.tns && "
              "ln -sf " R "traffic_escape.nds " D "/drive/nds/traffic_escape.nds && ln -sf " R "rockwrestler.nds " D "/other/nds/traffic_escape.nds") == 0);
    CHECK(run("python3 tools/ndz.py -o " D "/drive/nds " R "spirits_ds.nds >/dev/null") == 0);
    CHECK(run("test -s " D "/drive/nds/spirits_ds.ndz") == 0);
    /* (no state of an earlier run in the calculator's files folder) */
    remove(D "/files/traffic_escape.nds.sav.usb.tns");

    /* ---- list ---- */
    CHECK(fe("list", "") == 0);
    ok_run("list");
    CHECK(has("list", "menu drive line: Plug in a USB drive"));   /* (attached and opened in one menu pass here: no "Opening" line) */
    CHECK(has("list", "menu drive line: USB drive, ") && has("list", "list: 0 games in usb:/ (2 items)"));
    CHECK(has("list", "list: 2 games in usb:/nds (3 items)"));   /* (BACK is not a game) */
    CHECK(count("list", "menu drive line: Plug in a USB drive") == 2);   /* (and again once pulled) */
    CHECK(count("list", "expect ok:") == 4);

    /* ---- review-usbdrive 10: no memory for the drive: no refresh storm, enter retries ---- */
    CHECK(fe("nomemdrive", "") == 0);
    CHECK(!has("nomemdrive", "script: FAILED"));
    CHECK(count("nomemdrive", "list: 0 games in usb:/") <= 3);
    CHECK(has("nomemdrive", "expect ok: games nds/"));

    /* ---- before ---- */
    CHECK(fe("before", "--usb-before " D "/drive") == 0);
    ok_run("before");
    CHECK(has("before", "menu drive line: Unplug the OTG adapter, plug it in again"));
    /* review-usbdrive 15: an unknown port layout is not the host's end: no replug line */
    CHECK(fe("layout", "--usb-before " D "/drive") == 0);
    CHECK(!has("layout", "script: FAILED"));
    CHECK(has("layout", "menu drive line: Plug in a USB drive") && !has("layout", "Unplug the OTG adapter"));
    CHECK(has("before", "devlog: drive: ready"));

    /* ---- play: the drive's frames are the calculator's ---- */
    {
        FILE *f = fopen(D "/ref.script", "w");
        fputs("waitframe 700\nquit\n", f);
        fclose(f);
        CHECK(run(": > " D "/ref.log && " NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " D "/gref --files " D "/files --frameskip 1 --seen-help --hashes "
                  "--game " D "/gref/traffic_escape.nds.tns --log " D "/ref.log --script " D "/ref.script >/dev/null 2>&1") == 0);
    }
    CHECK(fe("play", "--usb " D "/drive --hashes --cache 64") == 0);
    ok_run("play");
    CHECK(has("play", "open usb:/nds/traffic_escape.nds"));
    /* mix-gate: a drive and no adapter: nothing can play the sound, the core is silent the whole game (before: the drive
     * at the port's host end counted as a sound device, "core mixing 1") */
    CHECK(has("play", "core mixing 0"));
    CHECK(!has("play", "sound: the core mixes"));
    CHECK(same_frames("play", "ref", 600, &n) && n >= 590);
    printf("  play: %u frames from the drive equal to the calculator's\n", n);
    /* the merge with fe/prof1: the logger's interval lines carry the drive's ROM reads (usbrd) and their ms (usbms),
     * and tools/proflog.py reads every line */
    CHECK(run("python3 tools/proflog.py " D "/files/nds4nspire_log.txt.tns --check >/dev/null") == 0);
    CHECK(run("awk -F'|' '/^I / {split($3, c, \" \"); if (c[8] > 0 && c[9] > 0) ok = 1} END {exit !ok}' " D
              "/files/nds4nspire_log.txt.tns") == 0);
    CHECK(run("grep -Eq 'drive reads in play: [1-9][0-9]* reads' " D "/play.log") == 0);

    /* ---- pull and plug back in ---- */
    CHECK(fe("pull", "--usb " D "/drive --hashes --cache 64") == 0);
    ok_run("pull");
    CHECK(has("pull", "drive: a ROM read failed in play") && has("pull", "drive lost: the game waits"));
    CHECK(has("pull", "found again (size, first 4096 bytes and 32 pieces through it the same): the game goes on"));
    CHECK(run("grep -Eq 'drive reads in play: .* failed [1-9][0-9]*, reopened 1,' " D "/pull.log") == 0);
    CHECK(same_frames("pull", "ref", 600, &n) && n >= 590);
    printf("  pull: %u frames, the pause inside them, equal to the calculator's\n", n);

    /* ---- review-usbdrive 11: a replug between two reads: opened on the page, not in the frame; on by itself ---- */
    CHECK(fe("quick", "--usb " D "/drive --hashes --cache 64") == 0);
    ok_run("quick");
    CHECK(run("awk '/drive: a ROM read failed in play/ {f=NR} /devlog: drive: ready/ {r=NR} END {exit !(f && r > f)}' " D "/quick.log") == 0);
    CHECK(has("quick", "the game goes on") && !has("quick", "screen drive_lost unread"));
    CHECK(same_frames("quick", "ref", 400, &n) && n >= 390);

    /* ---- review-usbdrive 13: no memory to open it on the page: enter tries again ---- */
    CHECK(fe("pagenomem", "--usb " D "/drive --hashes --cache 64") == 0);
    ok_run("pagenomem");
    CHECK(has("pagenomem", "the game goes on"));
    CHECK(same_frames("pagenomem", "ref", 400, &n) && n >= 390);

    /* ---- pull and leave ---- */
    CHECK(fe("leave", "--usb " D "/drive --hashes --cache 64") == 0);
    ok_run("leave");
    CHECK(has("leave", "drive: the player left the game"));
    CHECK(run("awk '/drive: a ROM read failed in play at frame/ {split($0, w, \"frame \"); f = w[2] + 0} "
              "/^fhash / && f && $2 + 0 > f {bad = 1} END {exit !(f && !bad)}' " D "/leave.log") == 0);
    /* FE_API 5's stop: the game ends in the frame the read failed in (that frame never handed over) */
    CHECK(run("awk '/drive: a ROM read failed in play at frame/ {split($0, w, \"frame \"); f = w[2] + 0} "
              "/^game ended at frame/ {g = $5 + 0} END {exit !(f && g == f)}' " D "/leave.log") == 0);
    CHECK(same_frames("leave", "ref", 600, &n) && n >= 150);

    /* ---- another drive ---- */
    CHECK(fe("other", "--usb " D "/drive --hashes --cache 64") == 0);
    ok_run("other");
    CHECK(has("other", "is there again but is not the same file") && has("other", "the game goes on"));
    CHECK(same_frames("other", "ref", 400, &n) && n >= 390);

    /* ---- review-usbdrive 16: a raw .nds of the same size and first 4 KB but changed further in: not the same ---- */
    CHECK(run("mkdir -p " D "/other2/nds && python3 -I -c \"import sys\n"
              "d = bytearray(open(sys.argv[1], 'rb').read())\n"
              "d[len(d) // 2] ^= 0xFF\n"
              "open(sys.argv[2], 'wb').write(d)\" " R "traffic_escape.nds " D "/other2/nds/traffic_escape.nds") == 0);
    CHECK(fe("other2", "--usb " D "/drive --hashes --cache 64") == 0);
    ok_run("other2");
    CHECK(has("other2", "is there again but is not the same file") && has("other2", "the game goes on"));

    /* ---- states on the drive ---- */
    CHECK(fe("states", "--usb " D "/drive --cache 64") == 0);
    CHECK(!has("states", "script: FAILED"));
    CHECK(has("states", "state save slot 1 (USB drive, streamed): 0") && has("states", "state load slot 1 (USB drive, "));
    CHECK(has("states", "state save slot 2: no drive") && has("states", "menu status: NO USB DRIVE: SLOT 2 NOT SAVED."));
    CHECK(run("MTOOLS_SKIP_CHECK=1 mdir -b -i " D "/drive.img ::/zNDS4NSPIRE_files > " D "/states_dir.txt 2>&1") == 0);
    CHECK(run("grep -q 'traffic_escape.nds.st1.tns$' " D "/states_dir.txt && grep -q 'traffic_escape.nds.thm.tns$' " D "/states_dir.txt "
              "&& ! grep -q '\\.tmp$' " D "/states_dir.txt") == 0);
    CHECK(run("test ! -e " D "/files/usbdrive.st.tns") == 0);   /* the copy's calculator file removed */

    /* ---- review-usbdrive 1, 8: the state keys of a drive game: their page, never in a frame ---- */
    CHECK(fe("keys", "--usb " D "/drive --cache 64") == 0);
    ok_run("keys");
    CHECK(has("keys", "drive state page: Saving slot 1") && has("keys", "drive state page: Loading slot 1"));
    CHECK(has("keys", "osd: SAVED TO SLOT 1") && has("keys", "osd: LOADED SLOT 1"));
    CHECK(run("awk '/drive state page: Saving slot 1/ {p=NR} /state save slot 1 [(]USB drive/ {w=NR} "
              "/drive state page: Loading slot 1/ {q=NR} /state load slot 1 [(]USB drive, .*: 0$/ {l=NR} "
              "END {exit !(p && w > p && q > w && l > q)}' " D "/keys.log") == 0);
    CHECK(run("test -s " SHOTS "/usb_page_saving.png") == 0);

    /* ---- sound beside the drive ---- */
    CHECK(fe("sound", "--usb " D "/drive --cache 64") == 0);
    ok_run("sound");
    CHECK(run("grep -Eq 'drive bracket: [1-9][0-9]* calls, [1-9][0-9]* with the adapter streaming' " D "/sound.log") == 0);
    CHECK(run("grep -Eq 'fake usb: streaming 48000 Hz, [1-9][0-9]* completions' " D "/sound.log") == 0);
    CHECK(run("grep -Eq 'fake drive: in 1 attached [1-9]' " D "/sound.log") == 0);
    CHECK(has("sound", "core mixing 1"));   /* mix-gate: the adapter set up beside the drive: mixing from the open */

    /* ---- memory ---- */
    {
        FILE *f = fopen(D "/nomem.script", "w");
        fputs("wait 20\nquit\n", f);
        fclose(f);
        CHECK(run(": > " D "/nomem.log && " NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " D "/games --files " D "/files --frameskip 1 --seen-help "
                  "--usb " D "/drive --game usb:/nds/traffic_escape.nds --heap-kb 8000 --log " D "/nomem.log --script " D "/nomem.script "
                  ">/dev/null 2>&1") == 0);
        CHECK(has("nomem", "message: Not enough memory for this game"));
        CHECK(run("grep -Eq 'memory: the open needs .* usb drive 114688;' " D "/nomem.log") == 0);
        CHECK(!has("nomem", "open usb:/nds/traffic_escape.nds"));
    }

    /* ---- the FAST CPU's marker across a failed drive read ---- */
    {
        static const char text[] = "nds4nspire settings 1\ncpu_jit=1\njit_mask=0\njit_state=OK\nhelp_seen=1\n";
        FILE *f = fopen(D "/prog.tns", "wb");
        for (int i = 0; i < 3000; i++) fputc((i * 37 + 11) & 0xFF, f);
        fwrite(text, 1, sizeof text - 1, f);
        for (size_t i = sizeof text - 1; i < 4096; i++) fputc(0, f);
        unsigned char ft[16] = { 'N', 'D', 'S', '4', 'N', 'C', 'F', 'G', (unsigned char) (sizeof text - 1), 0, 0, 0, 0, 16, 0, 0 };
        fwrite(ft, 1, 16, f);
        fclose(f);
        CHECK(run(": > " D "/jit.log && " FEJ "--usb " D "/drive --hashes --cache 64 --program " D "/prog.tns --log " D "/jit.log "
                  "--script " S "leave.script >/dev/null 2>&1") == 0);
        CHECK(!has("jit", "script: FAILED"));
        CHECK(has("jit", "jit: the game runs with the fast cpu") && has("jit", "drive: the player left the game"));
        CHECK(has("jit", "jit: at the close"));
        CHECK(run("grep -aqx 'jit_state=OK' " D "/prog.tns && grep -aqx 'cpu_jit=1' " D "/prog.tns") == 0);
        /* the drive holds the game's files only: its folder of saves, never the settings or the marker */
        CHECK(run("MTOOLS_SKIP_CHECK=1 mdir -b -/ -i " D "/drive.img ::/ > " D "/jit_dir.txt 2>&1") == 0);
        CHECK(run("! grep -Ei 'prog|settings|\\.cfg|jit' " D "/jit_dir.txt") == 0);
    }

    /* ---- review-usbdrive 12: a calculator game in a run with no drive keeps no room for one ---- */
    CHECK(run(": > " D "/room.log && " NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " D "/gref --files " D "/files --frameskip 1 --seen-help "
              "--game " D "/gref/traffic_escape.nds.tns --log " D "/room.log --script " D "/nomem.script >/dev/null 2>&1") == 0);
    CHECK(run("grep -Eq 'memory: the open needs .* usb drive 0;' " D "/room.log") == 0);

    /* ---- review-usbdrive 9: TI's suspend of what nobody uses (--sleepy: dev_host.c's model of TI's code as gpSP read
     * it), with the donors' watch (dev_usbwatch.c: the OS kept awake, the transceiver woken, the hub watched) ---- */
    {
        /* the pulled-drive page, the drive (alone on the OTG adapter) plugged back 1 s, 5 s, 30 s later; "u": an OS
         * build whose code is not the known one (no awake patch: the bus is suspended 1.45 s after the pull, the
         * transceiver's wake alone brings the replug back) */
        static const unsigned waits[] = { 60, 300, 1800 };
        for (unsigned i = 0; i < 3; i++)
            for (int unknown = 0; unknown < 2; unknown++) {
                char name[32], cmd[1200];
                snprintf(name, sizeof name, "replug%u%s", waits[i] / 60, unknown ? "u" : "");
                snprintf(cmd, sizeof cmd, D "/%s.script", name);
                FILE *f = fopen(cmd, "w");
                fprintf(f, "screen games\nselect USB drive\npress enter\nscreen games\nselect nds/\npress enter\nscreen games\n"
                           "wait 220\nselect Traffic Escape DS\npress enter\nscreen game\nwaitframe 200\ndrive pull\n"
                           "screen drive_lost 600\nwait %u\nos log\ndrive plug " D "/drive.img\nscreen game 2000\n"
                           "waitframe 400\nos log\nquit\n", waits[i]);
                fclose(f);
                snprintf(cmd, sizeof cmd, ": > " D "/%s.log && " FE "--sleepy %s--usb " D "/drive --cache 64 --log " D "/%s.log "
                         "--script " D "/%s.script >/dev/null 2>&1", name, unknown ? "--awake-unknown " : "", name, name);
                CHECK(run(cmd) == 0);
                ok_run(name);
                CHECK(has(name, "the game goes on"));
                if (!unknown) {
                    CHECK(has(name, "USB is kept awake for this run"));
                    CHECK(has(name, "fake os: the awake patch out (0)"));   /* (the exit's last USB step) */
                    CHECK(!has(name, "fake os: nothing used the bus"));
                } else {
                    CHECK(has(name, "awake: not the OS build whose code is known"));
                    if (waits[i] >= 300)   /* (suspended after 1.45 s: woken on the empty port, the replug offered) */
                        CHECK(has(name, "fake os: nothing used the bus") && has(name, "woken (1)") &&
                              has(name, "fake os: a device on the port: the controller resumed"));
                }
                CHECK(!has(name, "connected, not enabled"));
            }
    }
    /* a hub plugged in empty at the list, the drive into it 5 s later */
    CHECK(fe("hubempty", "--sleepy") == 0);
    ok_run("hubempty");
    CHECK(run("awk '/fake os: a hub plugged in [(]empty[)]/ {h=NR} /menu drive line: USB drive, / && h {d=NR} END {exit !d}' "
              D "/hubempty.log") == 0);
    CHECK(has("hubempty", "hub: a USB hub on the port") && !has("hubempty", "fake os: nothing used the bus"));
    /* a hub with the drive and the adapter in before the start (suspended at the home screen): the line asks for the
     * OTG adapter; the drive replugged into the sleeping hub is never seen; the OTG adapter out and in: both come up */
    CHECK(fe("hubbefore", "--sleepy --hub-before --usb-before " D "/drive") == 0);
    ok_run("hubbefore");
    CHECK(has("hubbefore", "menu drive line: Unplug the OTG adapter, plug it in again"));
    CHECK(run("awk '/fake drive: plugged in, offered after/ && !p {p=NR} /fake drive: offered and attached/ {a=NR} "
              "/the OTG adapter pulled out: the controller is set up anew/ {o=NR} END {exit !(p && o > p && a > o)}' "
              D "/hubbefore.log") == 0);
    CHECK(has("hubbefore", "sound: setup -> streaming (0d8c:0014, 48000 Hz)"));
    CHECK(run("test -s " SHOTS "/usb_list_hubbefore.png") == 0);
    /* the drive and the adapter on a hub: the drive pulled from the hub in a game with the sound streaming, back 5 s
     * later: the game goes on (the adapter kept the hub awake; the watch's hub lines) */
    CHECK(fe("hubsound", "--sleepy --cache 64") == 0);
    ok_run("hubsound");
    CHECK(has("hubsound", "the game goes on") && has("hubsound", "hub: a USB hub on the port (4 ports)"));
    CHECK(run("grep -Eq 'fake usb: streaming 48000 Hz, [1-9][0-9]* completions' " D "/hubsound.log") == 0);
    CHECK(!has("hubsound", "fake os: nothing used the bus"));
    CHECK(has("hubsound", "core mixing 1"));   /* mix-gate: drive + adapter on a hub: mixing */
    /* mix-gate: a drive on a hub and no adapter: the game opens silent; the adapter plugged into the hub mid-game: the
     * core mixes from the frame after the driver has it streaming; the adapter pulled: silent from the next frame (before:
     * mixing from the open, the drive counted, and an adapter once set up counted for the rest of the session) */
    CHECK(fe("mixgate", "--sleepy --cache 64 --hashes") == 0);
    ok_run("mixgate");
    CHECK(has("mixgate", "open usb:/nds/traffic_escape.nds"));
    CHECK(has("mixgate", "core mixing 0"));
    CHECK_EQ_U32(count("mixgate", "sound: the core mixes after frame"), 1);
    CHECK_EQ_U32(count("mixgate", "sound: the core is silent after frame"), 1);
    /* the order: open silent, plugged, streaming, mixing; pulled, silent. Each switch in the first frame after the
     * driver's change: the frame whose audio_pump sees the device's new rate ("audio: device rate"), with no fhash line
     * (a frame's hashes) between the two lines. (The pull reaches the driver at the fake OS's next sleep, a few frames
     * after the script's line; the device log's "streaming -> gone" is flushed a few lines after the switch.) */
    CHECK(run("awk '/core mixing 0/ {o=NR} /fake usb: adapter plugged in/ {p=NR} /sound: setup -> streaming/ {s=NR} "
              "/audio: device rate 48000 from/ {a=NR} /sound: the core mixes after frame/ {m=NR} "
              "/fake usb: adapter pulled out/ {g=NR} /audio: device rate 0 from/ {z=NR} "
              "/sound: the core is silent after frame/ {q=NR} /^fhash / {if (a && !m) fa++; if (z && !q) fz++} "
              "END {exit !(o && p > o && s > p && m > s && a < m && a > p && g > m && z > g && q > z && !fa && !fz)}' "
              D "/mixgate.log") == 0);
    CHECK(run("grep -Eq 'fake usb: streaming 48000 Hz, [1-9][0-9]* completions' " D "/mixgate.log") == 0);
    CHECK(!has("mixgate", "drive lost") && count("mixgate", "fhash ") >= 500);
    /* the hub itself pulled in the game, back with the drive 5 s later: the game goes on (without the awake patch the
     * empty port sleeps 1.45 s after the pull and the hub plugged back stays "connected, not enabled") */
    CHECK(fe("hubpull", "--sleepy --cache 64") == 0);
    ok_run("hubpull");
    CHECK(has("hubpull", "hub: the USB hub left the port") && has("hubpull", "the game goes on"));
    CHECK(!has("hubpull", "connected, not enabled"));
    /* gpSP's Hub 5: the hub dead after a fall of its power, the sound stalled: its power restarted, the adapter back */
    CHECK(run(": > " D "/hubdead.log && " NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " D "/gref --files " D "/files --frameskip 1 --seen-help "
              "--sleepy --log " D "/hubdead.log --script " S "hubdead.script >/dev/null 2>&1") == 0);
    ok_run("hubdead");
    /* review-usbdrive2 (no automatic power restart): the dead hub is said, nothing else */
    CHECK(has("hubdead", "power fell under the hub (OTGCSR"));
    CHECK(has("hubdead", "message: USB hub stopped: unplug the OTG adapter, plug it in"));
    CHECK(!has("hubdead", "fake os: the port") || !has("hubdead", "power cut (a restart)"));
    CHECK(!has("hubdead", "reenum:") && !has("hubdead", "recovery"));

    /* ---- review-usbdrive2 ---- */
    /* N1: the USB-quiet rule sees a device being set up behind a hub: a state saved right after waits for it */
    remove(D "/files_q/traffic_escape.nds.st1.tns");
    CHECK(run("mkdir -p " D "/files_q && : > " D "/hubquiet.log && " NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " D "/gref --files " D "/files_q "
              "--frameskip 1 --seen-help --sleepy --log " D "/hubquiet.log --script " S "hubquiet.script >/dev/null 2>&1") == 0);
    ok_run("hubquiet");
    CHECK(has("hubquiet", "usb quiet: a save state waits (a device on a hub port not set up yet)"));
    CHECK(run("awk '/a save state waits/ {w=NR} /state save slot 1: 0/ {s=NR} /a save state written after/ {d=NR} "
              "END {exit !(w && s > w && d > s)}' " D "/hubquiet.log") == 0);
    CHECK(has("hubquiet", "writes while busy 0"));
    /* N2: a state whose read fails part-way (slot 2: the first 2 MB of slot 1's): the game closes, nothing of it is
     * written, said (the core dead: FE_API 5's -2) */
    {
        FILE *in = fopen(D "/files_q/traffic_escape.nds.st1.tns", "rb"), *cut = fopen(D "/files_q/traffic_escape.nds.st2.tns", "wb");
        CHECK(in && cut);
        for (long i = 0; in && cut && i < 2L * 1024 * 1024; i++) { int c = fgetc(in); if (c == EOF) break; fputc(c, cut); }
        if (in) fclose(in);
        if (cut) fclose(cut);
        CHECK(run(": > " D "/statecut.log && " NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " D "/gref --files " D "/files_q --frameskip 1 "
                  "--seen-help --shots " SHOTS " --log " D "/statecut.log --script " S "statecut.script >/dev/null 2>&1") == 0);
        ok_run("statecut");
        CHECK(has("statecut", "state load slot 2: -2") && has("statecut", "osd: State not read: game closed, save untouched"));
        CHECK(run("awk '/state load slot 2: -2/ {l=NR} /game ended at frame/ && l {e=NR} /state save|battery flush|thumbs: wrote/ && l {w=NR} "
                  "END {exit !(l && e > l && !w)}' " D "/statecut.log") == 0);
    }
    /* N8: a port suspended under a device no driver of ours has, the controller running: resumed with the OS's code
     * kept awake (the donor's rule), never on an OS whose code is not the known one */
    CHECK(fe("suspendport", "--sleepy") == 0);
    CHECK(!has("suspendport", "script: FAILED") && has("suspendport", "fake os: the port resumed"));
    CHECK(run(": > " D "/suspendportu.log && " FE "--sleepy --awake-unknown --log " D "/suspendportu.log --script " S
              "suspendport.script >/dev/null 2>&1") == 0);
    CHECK(!has("suspendportu", "script: FAILED") && has("suspendportu", "fake os: the port suspended under its device"));
    CHECK(!has("suspendportu", "fake os: the port resumed") && !has("suspendportu", "usb: the port was suspended under"));
    /* N11: the hub's bus learnt once: the adapter's stale device pointer does not lose the hub */
    CHECK(fe("staledev", "--sleepy") == 0);
    ok_run("staledev");
    CHECK(has("staledev", "device pointer stale 1") && !has("staledev", "hub: the USB hub left the port"));
    CHECK(count("staledev", "bus structure learnt from a device") == 1);
    /* review-usbdrive3 R6: the OTG adapter replugged (a new bus structure in the model): the hub seen again */
    CHECK(fe("otgbus", "--sleepy") == 0);
    ok_run("otgbus");
    CHECK(count("otgbus", "hub: a USB hub on the port (4 ports)") == 2);
    CHECK(count("otgbus", "bus structure learnt from a device") == 2);
    /* review-usbdrive3 R8: a power dip under an idle hub at the list: nothing said */
    CHECK(fe("hubblip", "--sleepy") == 0);
    ok_run("hubblip");
    CHECK(has("hubblip", "power fell under the hub (OTGCSR") && has("hubblip", "nor before it: not said"));
    CHECK(!has("hubblip", "message: USB hub stopped"));
    /* N13: an idle adapter on the hub does not stop the hub's OS ticks in a game (gpSP's serves_os rule) */
    CHECK(run(": > " D "/hubidle.log && " NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " D "/gref --files " D "/files_q --frameskip 1 --seen-help "
              "--sleepy --cost 20000 --log " D "/hubidle.log --script " S "hubidle.script >/dev/null 2>&1") == 0);
    ok_run("hubidle");
    CHECK(run("grep -q 'idle 1' " D "/hubidle.log && grep -Eq 'usb watch: [1-9][0-9]* hub ticks in games' " D "/hubidle.log") == 0);
    /* logger-off part B: the same with the settings key proflog=1: the D pace lines carry the hub's OS ticks (their
     * count and time apart from the sound's OS time); every diagnostic line parses */
    {
        FILE *pf = fopen(D "/hubdiag.tns", "wb");
        const char *t = "nds4nspire settings 1\nproflog=1\nhelp_seen=1\n";
        size_t n = strlen(t);
        for (int i = 0; i < 3000; i++) fputc((i * 37 + 11) & 0xFF, pf);
        fwrite(t, 1, n, pf);
        for (size_t i = n; i < 4096; i++) fputc(0, pf);
        unsigned char ft[16] = { 'N', 'D', 'S', '4', 'N', 'C', 'F', 'G', (unsigned char) n, 0, 0, 0, 0, 16, 0, 0 };
        fwrite(ft, 1, 16, pf);
        fclose(pf);
    }
    remove(D "/files_hd/nds4nspire_log.txt.tns");
    CHECK(run("mkdir -p " D "/files_hd && : > " D "/hubdiag.log && " NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " D "/gref --files " D "/files_hd "
              "--program " D "/hubdiag.tns --frameskip 1 --seen-help --sleepy --cost 20000 --log " D "/hubdiag.log --script "
              S "hubidle.script >/dev/null 2>&1") == 0);
    ok_run("hubdiag");
    CHECK(run("python3 tools/proflog.py " D "/files_hd/nds4nspire_log.txt.tns --check >/dev/null") == 0);
    CHECK(run("python3 -I -c \"import sys\n"
              "sys.path.insert(0, 'tools')\n"
              "import proflog\n"
              "r = proflog.read_runs('" D "/files_hd/nds4nspire_log.txt.tns')[-1]\n"
              "s = proflog.diag_sums(r['intervals'])\n"
              "print(s['pace'], s['usb'])\n"
              "assert s['pace']['hub_n'] > 0 and s['pace']['hub_us'] > 0 and s['pace']['poll_us'] >= 0, s['pace']\n"
              "assert s['usb']['ringmin'] == -1, s['usb']\n\" > " D "/hubdiag.txt") == 0);

    /* ---- fe/usbfix: a controller that can't be read every other 133 ms (a CX II with no USB device, calc
     * run3): one port state logged and quiet after the start's 3 s; a computer's cable (the device's end, flapping the
     * same): one change, quiet 3 s later; no write held ---- */
    CHECK(fe("flap", "--port-flap") == 0);
    ok_run("flap");
    /* fe/polish2 (calculator run4): the start's first look (unreadable, bits 0) is no change: the cable's is the only
     * one, the only busy time */
    CHECK_EQ_U32(count("flap", "devlog: seamless: port "), 1);
    CHECK(has("flap", "seamless: port DEVICE_END (bits 20000021) was EMPTY"));
    CHECK_EQ_U32(count("flap", "devlog: usb quiet: busy ("), 1);
    CHECK_EQ_U32(count("flap", "devlog: usb quiet: quiet again after 3015 ms"), 1);
    CHECK(has("flap", "usb quiet at exit: busy 1, went ahead 0, writes while busy 0") && !has("flap", "Waiting for USB"));
    CHECK(run("awk '/usb quiet: busy/ {exit !c} /seamless: port DEVICE_END/ {c = 1}' " D "/flap.log") == 0);

    /* fe/polish2: the start's own writes (the fast CPU's marker before its self-test and the open, the settings), with
     * nothing plugged in (the port unreadable at the first look, as a CX II): written at once, no busy time,
     * no "Waiting for USB to settle..."; with a drive in at the start: they wait for its come-up as before */
    {
        FILE *f = fopen(D "/startq.tns", "wb");
        const char *t = "nds4nspire settings 1\ncpu_jit=1\njit_mask=0\njit_state=OK\nhelp_seen=1\n";
        for (int i = 0; i < 3000; i++) fputc((i * 37 + 11) & 0xFF, f);
        fwrite(t, 1, strlen(t), f);
        for (size_t i = strlen(t); i < 4096; i++) fputc(0, f);
        unsigned char ft[16] = { 'N', 'D', 'S', '4', 'N', 'C', 'F', 'G', (unsigned char) strlen(t), 0, 0, 0, 0, 16, 0, 0 };
        fwrite(ft, 1, 16, f);
        fclose(f);
    }
    CHECK(run("cp " D "/startq.tns " D "/startq0.tns && cp " D "/startq.tns " D "/startq1.tns") == 0);
    CHECK(fej("startq", "--port-flap --program " D "/startq0.tns --game " D "/gref/traffic_escape.nds.tns") == 0);
    ok_run("startq");
    CHECK(has("startq", "jit: the game runs with the fast cpu"));
    CHECK(!has("startq", "usb quiet: busy") && !has("startq", "waits (") && !has("startq", "Waiting for USB"));
    CHECK(!has("startq", "devlog: seamless: port "));
    CHECK(fej("startqd", "--usb-before " D "/drive --program " D "/startq1.tns --game " D "/gref/traffic_escape.nds.tns") == 0);
    CHECK(has("startqd", "usb quiet: busy") && has("startqd", "waits ("));
    CHECK(!has("flap", "awake:"));   /* (a port that can't be read is not the host's end) */

    /* ---- abort ---- */
    CHECK(fe("abort", "--usb " D "/drive") == 0);
    CHECK(has("abort", "devlog: abort: the USB drive"));
    CHECK(has("abort", "drive driver stopped, attached 0"));
}
