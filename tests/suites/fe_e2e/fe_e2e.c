/* fe_e2e: the PC frontend (build/pc/nds4nspire) end to end on a free homebrew ROM (traffic_escape.nds, read in place
 * through a symlink named as on the calculator): the scripted run of main.script with PNG shots in
 * build/shots/fe/, its log checked line by line; the settings round trip through the program file; the pacer on a
 * simulated fast and slow machine. The fast CPU (jitmode.h, FE_API 4 NDS_OPT_JIT) on spirits_ds.nds (its frames tell
 * slice timing from exact timing): the frames equal the headless runner's `slices=1 jit=1` from boot, after a state
 * load and after Restart game; abort() and the JIT's fatal error leave the marker RUNNING and the next start switches
 * it off; the memory check and a failed open fall back to the game without it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include "check.h"

#define D "build/tests/fe_e2e"
/* (fe/trim: the fast CPU is on at every start; the runs about other things keep the exact CPU: --exact-cpu. The fast
 * CPU's, ON-CHIP MEMORY's and CPU SPEED's runs (FEJ) have it on, as the calculator does) */
#define FE NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " D "/games --files " D "/files --shots build/shots/fe --log " D "/fe.log "

static int run(const char *cmd) { int r = system(cmd); return r == -1 ? -1 : WEXITSTATUS(r); }
static int has_in(const char *log, const char *text)
{
    char cmd[512];
    snprintf(cmd, sizeof cmd, "grep -qF -- '%s' %s", text, log);
    return run(cmd) == 0;
}
static int has(const char *text) { return has_in(D "/fe.log", text); }
static int count_in(const char *log, const char *text)
{
    char cmd[512], line[32];
    snprintf(cmd, sizeof cmd, "grep -cF -- '%s' %s", text, log);
    FILE *p = popen(cmd, "r");
    int n = p && fgets(line, sizeof line, p) ? atoi(line) : -1;
    if (p) pclose(p);
    return n;
}
static long shot_size(const char *name)
{
    char p[256];
    struct stat st;
    snprintf(p, sizeof p, "build/shots/fe/%s.png", name);
    return stat(p, &st) ? -1 : (long) st.st_size;
}
/* "exit after N presents, M virtual ms" and "game ended at frame F" */
static void timing(unsigned *frames, unsigned *ms)
{
    FILE *f = fopen(D "/fe.log", "r");
    char line[256];
    *frames = *ms = 0;
    while (f && fgets(line, sizeof line, f)) {
        unsigned a, b;
        if (sscanf(line, "game ended at frame %u", &a) == 1) *frames = a;
        if (sscanf(line, "exit after %u presents, %u virtual ms", &a, &b) == 2) *ms = b;
    }
    if (f) fclose(f);
}

/* dec12-pace: the game's pace in all (app.c's "pacer:" line at its end) and fast forward's stretch (the line at its
 * end); 0s when absent */
typedef struct { unsigned frames, drawn, ms, ff_frames, ff_drawn, ff_ms; } pace_t;
static pace_t pace_of(void)
{
    pace_t r = { 0, 0, 0, 0, 0, 0 };
    FILE *f = fopen(D "/fe.log", "r");
    char line[256];
    while (f && fgets(line, sizeof line, f)) {
        unsigned a, b, c;
        if (sscanf(line, "pacer: %u frames, %u drawn, %u ms", &a, &b, &c) == 3) { r.frames = a; r.drawn = b; r.ms = c; }
        if (sscanf(line, "fast forward off: %u frames, %u drawn, %u ms", &a, &b, &c) == 3) { r.ff_frames = a; r.ff_drawn = b; r.ff_ms = c; }
    }
    if (f) fclose(f);
    printf("  pace: %u frames, %u drawn, %u ms (%.1f fps, %.1f pictures a second)", r.frames, r.drawn, r.ms,
           r.ms ? r.frames * 1000.0 / r.ms : 0.0, r.ms ? r.drawn * 1000.0 / r.ms : 0.0);
    if (r.ff_ms) printf("; fast forward %u frames, %u drawn, %u ms (%.1f fps, %.1f pictures a second)", r.ff_frames,
                        r.ff_drawn, r.ff_ms, r.ff_frames * 1000.0 / r.ff_ms, r.ff_drawn * 1000.0 / r.ff_ms);
    printf("\n");
    return r;
}

/* ---------------------------------------------------------------- the fast CPU ---- */
#define J D "/jit"
#define JROM NDSPIRE_TESTROMS_DIR "spirits_ds.nds"
#define FEJ NDSPIRE_BUILD_DIR "/pc/nds4nspire --games " J "/games --files " J "/files --program " J "/prog.tns --shots build/shots/fejit "
#define GAME "--game " J "/games/spirits_ds.nds.tns --no-savedb --frameskip 1 "

/* a program file (3000 bytes) whose settings area holds text, as selfstore.c writes it */
static void program_at(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    for (int i = 0; i < 3000; i++) fputc((i * 37 + 11) & 0xFF, f);
    size_t n = strlen(text);
    fwrite(text, 1, n, f);
    for (size_t i = n; i < 4096; i++) fputc(0, f);
    unsigned char ft[16] = { 'N', 'D', 'S', '4', 'N', 'C', 'F', 'G', (unsigned char) n, (unsigned char) (n >> 8), 0, 0, 0, 16, 0, 0 };
    fwrite(ft, 1, 16, f);
    fclose(f);
}
static void program_with(const char *text) { program_at(J "/prog.tns", text); }
#define JIT_ON "nds4nspire settings 1\ncpu_jit=1\njit_mask=0\njit_state=OK\nhelp_seen=1\n"
static int prog_has(const char *line)
{
    char cmd[400];
    snprintf(cmd, sizeof cmd, "grep -aqx -- '%s' " J "/prog.tns", line);
    return run(cmd) == 0;
}
static int fej(const char *log, const char *args, const char *script)
{
    char cmd[1024];
    snprintf(cmd, sizeof cmd, ": > " J "/%s.log && " FEJ "%s --log " J "/%s.log --script tests/suites/fe_e2e/%s.script 2>/dev/null",
             log, args, log, script);
    return run(cmd);
}
/* "memory: the open needs N KB more (... jit J, ..." of a log: N, and J in KB */
static unsigned geom_kb_of_log, dl_kb_of_log;   /* geom2: the geometry skip's heap in the last need_of's line (KB); the display-list cache's */
static void need_of(const char *log, unsigned *kb, unsigned *jit_kb)
{
    FILE *f = fopen(log, "r");
    char line[512];
    *kb = *jit_kb = 0;
    while (f && fgets(line, sizeof line, f)) {
        unsigned a, c, e, b, j, r, s, u, g, d;
        if (sscanf(line, "memory: the open needs %u KB more (core %u, extra %u, block caches %u, jit %u, 3d arena %u, save %u, "
                   "usb drive %u; geometry skip %u; display lists %u", &a, &c, &e, &b, &j, &r, &s, &u, &g, &d) == 10) {
            *kb = a; *jit_kb = j >> 10; geom_kb_of_log = g >> 10; dl_kb_of_log = d >> 10;
        }
    }
    if (f) fclose(f);
}

/* M7: ON-CHIP MEMORY in the PC program (64-bit: nothing is mapped; the frontend's protocol runs): a game with it on logs
 * the mover's state at the open and the close and the logger's header line; the marker of a run that did not end turns
 * it off at the next start, told once, written; abort() runs sram_mode_abort before app_on_abort */
static void sram_checks(void)
{
    char cmd[1024];
    program_with("nds4nspire settings 1\nsram=1\nhelp_seen=1\n");
    CHECK(run("rm -f " J "/files/nds4nspire_sram.run") == 0);
    CHECK(fej("sram_run", GAME, "jit_short") == 0);
    const char *L = J "/sram_run.log";
    CHECK(!has_in(L, "script: FAILED"));
    CHECK(has_in(L, "sram: at the start: setting 1"));
    /* fe/trim: an older build's On (level 1) is On 2 now, written at the start */
    CHECK(has_in(L, "sram: On 2 at the start (no switch since fe/trim; the settings said 1)"));
    CHECK(has_in(L, "sram: after open: sram: off (not a 32-bit build)"));
    CHECK(has_in(L, "sram: after close: "));
    CHECK(prog_has("sram=3"));
    CHECK(run("grep -q 'H on-chip memory: setting On 2, 0 pages moved' " J "/files/nds4nspire_log.txt.tns") == 0);
    CHECK(run("test ! -e " J "/files/nds4nspire_sram.run") == 0);
    /* the marker of a run that did not end */
    CHECK(run("printf 'left\\nstarted at clock 1 s\\n' > " J "/files/nds4nspire_sram.run") == 0);
    CHECK(fej("sram_after", "", "sram_after") == 0);
    CHECK(!has_in(J "/sram_after.log", "script: FAILED"));
    L = J "/sram_after.log";
    CHECK(has_in(L, "sram: the marker was there: the last run with it did not end"));
    CHECK(has_in(L, "message: On-chip memory was switched off"));
    CHECK(has_in(L, "about: on-chip OFF: A START DID NOT END"));
    CHECK(prog_has("sram=0") && prog_has("sram_seen=NOT ENDED"));
    CHECK(run("test ! -e " J "/files/nds4nspire_sram.run") == 0);
    /* fe/trim check (b): that start had it off; the start after has it On 2 again (no tile), no message, the reason
     * dropped */
    CHECK(fej("sram_again", "", "sram_again") == 0);
    L = J "/sram_again.log";
    CHECK(!has_in(L, "script: FAILED") && !has_in(L, "message:"));
    CHECK(has_in(L, "sram: On 2 at the start (no switch since fe/trim; the settings said 0)"));
    CHECK(has_in(L, "about: on-chip ON, NOT ON THIS MACHINE"));
    CHECK(prog_has("sram=3") && !prog_has("sram_seen=NOT ENDED"));
    /* abort() with it on: the mappings off first (nothing mapped here), then app_on_abort */
    program_with("nds4nspire settings 1\nsram=1\nhelp_seen=1\n");
    snprintf(cmd, sizeof cmd, ": > " J "/sram_abort.log; " FEJ GAME "--log " J "/sram_abort.log --script "
             "tests/suites/fe_e2e/jit_abort.script 2>/dev/null; test $? -eq 134");
    CHECK(run(cmd) == 0);
    CHECK(run("awk '/sram: after open/ {o=NR} /abort: app_on_abort/ {a=NR} END {exit !(o && a && o < a)}' " J "/sram_abort.log") == 0);
}

/* clock1: CPU SPEED (clockmode.h) in the PC program on gpSP's fake switch (NSPIRE_CLOCK_FAKE_HW): a game at 432 (the
 * marker written and closed before the raise, normal for the menus and a state's write, raised again after each,
 * normal and the marker gone at the quit, the logger's header line); a freeze (the program ends raised: the marker
 * stays), the next start normal and saved, gpSP's toast once in the game; abort() at 432 (put back before
 * app_on_abort, the marker kept); a raise that stops on the way up; the USB cable's 288 MHz */
#define CLOCK_ON "nds4nspire settings 1\ncpu_speed=3\nhelp_seen=1\n"
/* (fe/trim: the fast CPU is on at every start; the clock's game runs keep the exact CPU, so a freeze at 432 leaves only
 * the clock's marker: the two markers at one start are clock_both's) */
#define CGAME "--exact-cpu --game " J "/games/spirits_ds.nds.tns --no-savedb --frameskip 1 --shots build/shots/clock1 "
static int awk_ok(const char *prog, const char *log)
{
    char cmd[1024];
    snprintf(cmd, sizeof cmd, "awk '%s' %s", prog, log);
    return run(cmd) == 0;
}
static void clock_checks(void)
{
    char cmd[1024];
    CHECK(run("mkdir -p build/shots/clock1 && rm -f " J "/files/nds4nspire_clock.run") == 0);
    program_with(CLOCK_ON);
    CHECK(fej("clock_run", CGAME, "clock_run") == 0);
    const char *L = J "/clock_run.log";
    CHECK(!has_in(L, "script: FAILED") && !has_in(L, "ui: text cut short"));
    CHECK(has_in(L, "clock: at the start: setting 3 seen \"\" esc 0"));
    CHECK(has_in(L, "clock: message: CPU 432 MHz"));
    CHECK(has_in(L, "clock: game: setting 3, raised 1, measured 432 MHz, marker 1 (x36); clock register 24020303 (x36)"));
    /* the marker opened (and closed: nspire_clock.c's fclose comes before the switch) before the first raise */
    CHECK(awk_ok("/clock: the marker opened [(]w[)]/ && !m {m=NR} /clock: game: setting 3, raised 1/ && !g {g=NR} "
                 "END {exit !(m && g && m < g)}", L));
    /* the state's write at the OS's speed: normal, the save, raised again (the marker not written again) */
    CHECK(awk_ok("/clock: normal:/ {e=\"n\"} /clock: game: setting 3, raised 1/ {e=\"g\"; if (t && !r) r=1} "
                 "/state save slot 1: 0/ && !s {s=1; ok=(e==\"n\")} /thumbs: slot 1 to/ && s && !t {t=1; ok2=(e==\"n\")} "
                 "END {exit !(s && ok && t && ok2 && r)}", L));
    CHECK(count_in(L, "clock: the marker opened (w)") == 1);
    /* the menu at normal, the game raised again after it, the quit normal with the marker removed */
    CHECK(count_in(L, "clock: normal:") >= 3);
    /* the rule since 2026-12-12: no check at the start: the first game start raises at once, no page, no replay,
     * no real-time-clock second */
    CHECK(!has_in(L, "clock check") && !has_in(L, "Checking") && !has_in(L, "real-time clock measures") && !has_in(L, "check raise"));
    CHECK(awk_ok("/open .*spirits_ds/ && !o {o=NR} /clock: game: setting 3, raised 1/ && !g {g=NR} END {exit !(o && g && o < g)}", L));
    CHECK(count_in(L, "clock: game: setting 3, raised 1") >= 2);   /* after the state, after the menu */
    CHECK(!has_in(L, "WRITE WHILE RAISED"));
    CHECK(has_in(L, "clock: the marker removed"));
    CHECK(has_in(L, "clock: quit: setting 3, raised 0, measured 396 MHz, marker 0"));
    CHECK(run("test ! -e " J "/files/nds4nspire_clock.run") == 0);
    CHECK(run("grep -q 'H cpu speed: 432 MHz, raised, measured 432 MHz; .*clock register 24020303 (x36)' " J
              "/files/nds4nspire_log.txt.tns") == 0);
    CHECK(shot_size("../clock1/clock1-10-game-toast-432") > 1000 && shot_size("../clock1/clock1-11-game-hud-432") > 1000);
    /* a freeze at 432 (--clock-fake freeze=36: the program ends at the raise, nothing put back): the marker stays */
    snprintf(cmd, sizeof cmd, ": > " J "/clock_freeze.log; " FEJ CGAME "--clock-fake freeze=36 --log " J "/clock_freeze.log "
             "--script tests/suites/fe_e2e/clock_froze.script 2>/dev/null; test $? -eq 86");
    CHECK(run(cmd) == 0);
    CHECK(has_in(J "/clock_freeze.log", "clock fake: the calculator froze at x36"));
    CHECK(run("grep -qx 36 " J "/files/nds4nspire_clock.run && grep -q 'spirits_ds.nds.tns' " J "/files/nds4nspire_clock.run") == 0);
    CHECK(prog_has("cpu_speed=3"));
    /* the next start: normal, saved at once; gpSP's toast once in the game; no switch */
    CHECK(fej("clock_froze", CGAME, "clock_froze") == 0);
    L = J "/clock_froze.log";
    CHECK(!has_in(L, "script: FAILED"));
    CHECK(has_in(L, "clock: the marker was there (x36, "));
    CHECK(prog_has("cpu_speed=0") && prog_has("cpu_seen=432"));
    CHECK(count_in(L, "clock: message: A raised CPU speed froze it last time: back to normal") == 1);
    CHECK(!has_in(L, "raised 1") && !has_in(L, "clock: the marker opened"));
    CHECK(run("test ! -e " J "/files/nds4nspire_clock.run") == 0);
    /* abort() at 432: the clock put back (no file call) before app_on_abort, the marker kept; the next start normal */
    program_with(CLOCK_ON);
    snprintf(cmd, sizeof cmd, ": > " J "/clock_abort.log; " FEJ CGAME "--log " J "/clock_abort.log --script "
             "tests/suites/fe_e2e/jit_abort.script 2>/dev/null; test $? -eq 134");
    CHECK(run(cmd) == 0);
    L = J "/clock_abort.log";
    CHECK(has_in(L, "clock: abort: setting 3, raised 0, measured 396 MHz, marker 1 (x36); clock register 21020303 (x33)"));
    CHECK(awk_ok("/abort: app_on_abort/ {a=NR} /clock: abort:/ {c=NR} END {exit !(a && c && a < c)}", L));
    CHECK(run("test -e " J "/files/nds4nspire_clock.run") == 0);
    CHECK(fej("clock_after_abort", "", "clock_after") == 0);
    CHECK(has_in(J "/clock_after_abort.log", "clock: the marker was there (x36, "));
    CHECK(prog_has("cpu_speed=0") && prog_has("cpu_seen=432"));
    /* a step stuck on the way up: measured 420, not 432: gpSP's "not raised", back at 396, the marker gone */
    program_with(CLOCK_ON);
    CHECK(fej("clock_stuck", CGAME "--clock-fake stuck=35", "clock_stuck") == 0);
    L = J "/clock_stuck.log";
    CHECK(has_in(L, "clock: message: CPU speed not raised (still 396 MHz)"));
    CHECK(has_in(L, "clock register 21020303 (x33); last switch 23020303 -> 21020303"));   /* stopped at x35, put back */
    CHECK(!has_in(L, "raised 1"));
    CHECK(run("test ! -e " J "/files/nds4nspire_clock.run") == 0);
    /* every lowering refused (gpSP OS-1): the quit says to reset; the marker kept with why; the next start normal */
    program_with(CLOCK_ON);
    CHECK(fej("clock_nolower", CGAME "--clock-fake nolower", "clock_nolower") == 0);
    L = J "/clock_nolower.log";
    CHECK(!has_in(L, "script: FAILED"));
    CHECK(has_in(L, "message: The CPU speed could not be put back Reset the calculator before using it."));
    CHECK(run("grep -qx 36 " J "/files/nds4nspire_clock.run") == 0);   /* (its reason line: no write while raised) */
    CHECK(fej("clock_after_nolower", "", "clock_after") == 0);
    CHECK(has_in(J "/clock_after_nolower.log", "clock: the marker was there (x36, "));
    CHECK(prog_has("cpu_speed=0") && prog_has("cpu_seen=432"));
    /* the marker of a raised speed and the fast CPU's at one start: one page naming both, first */
    program_with("nds4nspire settings 1\ncpu_jit=1\njit_mask=0\njit_state=RUNNING spirits_ds.nds.tns\nhelp_seen=1\ncpu_speed=3\n");
    CHECK(run("printf '36\\n/x/spirits_ds.nds.tns\\n' > " J "/files/nds4nspire_clock.run") == 0);
    CHECK(fej("clock_both", "--shots build/shots/clock1", "clock_both") == 0);
    L = J "/clock_both.log";
    CHECK(!has_in(L, "script: FAILED"));
    CHECK(has_in(L, "message: A run at a raised CPU speed did not end CPU speed set to normal, the fast CPU switched off. The "
                 "raised speed is the likely cause; the others are on again at the next start."));
    CHECK(prog_has("cpu_speed=0") && prog_has("cpu_jit=0"));
    /* S2-1: the adapter plugged in during the game at 432: normal in the frame the live read sees it, before the
     * sound driver's poll asks the OS for time */
    program_with(CLOCK_ON);
    CHECK(fej("clock_plug", CGAME, "clock_plug") == 0);
    L = J "/clock_plug.log";
    CHECK(!has_in(L, "script: FAILED") && !has_in(L, "WRITE WHILE RAISED"));
    CHECK(awk_ok("/fake usb: adapter plugged in/ && !p {p=NR} /clock: message: USB in: CPU speed normal/ && p && !n {n=NR} "
                 "p && !n && /fake os: sleep|offered|usb sound: / {bad=1} END {exit !(p && n && !bad)}", L));
    CHECK(!has_in(L, "raised 1, measured 432 MHz, marker 1 (x36); clock register 24020303 (x36); last switch 21020303 -> 24020303"
                  " after"));
    /* the USB cable with 432 chosen: nothing raised, said (review 2 of clock1, 1) */
    program_with(CLOCK_ON);
    CHECK(fej("clock_cable432", CGAME "--clock-fake cable", "clock_stuck") == 0);
    L = J "/clock_cable432.log";
    CHECK(has_in(L, "clock: message: USB in: CPU speed stays normal") && !has_in(L, "clock: the marker opened"));
    CHECK(run("test ! -e " J "/files/nds4nspire_clock.run") == 0);
    /* the USB cable: the OS at 288; normal setting: no switch; the HUD and SPEED TEST's band say it */
    program_with("nds4nspire settings 1\nhelp_seen=1\n");
    CHECK(fej("clock_cable", CGAME "--clock-fake cable", "clock_cable") == 0);
    L = J "/clock_cable.log";
    CHECK(!has_in(L, "script: FAILED") && !has_in(L, "ui: text cut short"));
    CHECK(!has_in(L, "clock: the marker opened"));
    CHECK(run("grep -q 'H cpu speed: Normal, not raised, measured 0 MHz.*clock register 18020303 (x24).*USB CABLE: 288 MHZ' " J
              "/files/nds4nspire_log.txt.tns") == 0);
    CHECK(shot_size("../clock1/clock1-15-game-hud-cable") > 1000 && shot_size("../clock1/clock1-16-speedtest-cable") > 1000);
}

static void jit_checks(void)
{
    char cmd[1024];
    CHECK(run("mkdir -p " J "/games " J "/files build/shots/fejit && rm -f " J "/files/spirits_ds.nds.st1.tns " J
              "/files/spirits_ds.nds.thm.tns") == 0);
    CHECK(run("ln -sf " JROM " " J "/games/spirits_ds.nds.tns") == 0);

    /* a game with it: the frames are the JIT's (slice timing), from boot, after a state load, after Restart game */
    program_with(JIT_ON);
    remove(J "/files/nds4nspire_log.txt.tns");
    CHECK(fej("run", GAME "--hashes", "jit_run") == 0);
    const char *L = J "/run.log";
    CHECK(!has_in(L, "script: FAILED"));
    CHECK(has_in(L, "jit: self-test mask 000 (passed)"));
    /* review-fejit 1: the self-test runs at the game's open, not at the start. review-fejit2 N2: a test at the start
     * ran inside jit_boot, before app_main's "settings:" line; at the open it comes after it (and before the open's
     * memory check) */
    CHECK(run("awk '/^settings: layout/ && !s {s=NR} /self-test mask 000 [(]passed/ && !t {t=NR} /^memory: the open needs/ && !m {m=NR} "
              "END {exit !(s && t && m && s < t && t < m)}' " J "/run.log") == 0);
    CHECK(has_in(L, "jit: the game runs with the fast cpu"));
    CHECK_EQ_U32(count_in(L, "jit: on: ARM9 arena "), 2);   /* the open, and nds_core_reset keeps the JIT */
    CHECK(has_in(L, "state save slot 1: 0") && has_in(L, "state load slot 1: 0") && has_in(L, "reset: 0"));
    CHECK(has_in(J "/files/nds4nspire_log.txt.tns", "D state save slot 1 result 0 io_ms "));
    CHECK(has_in(J "/files/nds4nspire_log.txt.tns", "D state load slot 1 result 0 io_ms "));
    CHECK(run("grep -q 'jit: at the close: blocks [1-9][0-9]*/[1-9]' " J "/run.log") == 0);
    CHECK(prog_has("jit_state=OK") && prog_has("cpu_jit=1"));
    CHECK(run("grep -aq '^jit_info=[1-9][0-9]*,2048,[0-9]*,[1-9][0-9]*,512,[0-9]*$' " J "/prog.tns") == 0);
    CHECK(run(NDSPIRE_BUILD_DIR "/pc/nds4nspire-headless " JROM " 400 slices=1 jit=1 r3d=fast hash=all > " J "/h_boot.txt 2>/dev/null") == 0);
    CHECK(run(NDSPIRE_BUILD_DIR "/pc/nds4nspire-headless " JROM " 500 loadstate=" J "/files/spirits_ds.nds.st1.tns slices=1 jit=1 r3d=fast "
              "hash=all > " J "/h_load.txt 2>/dev/null") == 0);
    CHECK(run(NDSPIRE_BUILD_DIR "/pc/nds4nspire-headless " JROM " 400 r3d=fast hash=all > " J "/h_exact.txt 2>/dev/null") == 0);
    CHECK(run("python3 -I tests/suites/fe_e2e/jit_hashes.py " J "/run.log " J "/h_boot.txt " J "/h_load.txt " J "/h_exact.txt") == 0);
    /* the next start: no test (no game opened), no message; ABOUT has the last game's numbers */
    CHECK(fej("about", "", "jit_about") == 0);
    CHECK(!has_in(J "/about.log", "script: FAILED") && !has_in(J "/about.log", "message:"));
    CHECK(!has_in(J "/about.log", "self-test mask"));
    CHECK(run("grep -q '^about: fast cpu ON, NOT TESTED YET | LAST GAME: ARM9 [1-9][0-9]* OF 2048 KB, [0-9]* FLUSHES | ARM7 "
              "[1-9][0-9]* OF 512 KB, [0-9]* FLUSHES$' " J "/about.log") == 0);

    /* abort() in a game with it (not the JIT's error): the marker stays RUNNING, nothing else written */
    snprintf(cmd, sizeof cmd, ": > " J "/abort.log; " FEJ GAME "--log " J "/abort.log --script tests/suites/fe_e2e/jit_abort.script "
             "2>/dev/null; test $? -eq 134");
    CHECK(run(cmd) == 0);
    CHECK(has_in(J "/abort.log", "script: abort") && has_in(J "/abort.log", "abort: app_on_abort"));
    CHECK(prog_has("jit_state=RUNNING spirits_ds.nds.tns") && prog_has("cpu_jit=1"));
    CHECK(run("! grep -aq '^jit_fatal=' " J "/prog.tns") == 0);
    /* the next start: off, the message once, what it found */
    CHECK(fej("after1", "", "jit_after") == 0);
    CHECK(!has_in(J "/after1.log", "script: FAILED"));
    CHECK(has_in(J "/after1.log", "jit: switched off: the last start did not finish (RUNNING spirits_ds.nds.tns)"));
    CHECK(has_in(J "/after1.log", "about: fast cpu OFF: A START DID NOT END | NOT ENDED: spirits_ds.nds.tns | "));
    CHECK(prog_has("jit_state=OK") && prog_has("cpu_jit=0") && prog_has("jit_seen=RUNNING spirits_ds.nds.tns"));

    /* the JIT's fatal error: its text kept in the file (the marker RUNNING), shown in ABOUT after the next start */
    program_with(JIT_ON);
    snprintf(cmd, sizeof cmd, ": > " J "/fatal.log; " FEJ GAME "--log " J "/fatal.log --script tests/suites/fe_e2e/jit_fatal.script "
             "2>/dev/null; test $? -eq 134");
    CHECK(run(cmd) == 0);
    CHECK(prog_has("jit_state=RUNNING spirits_ds.nds.tns"));
    CHECK(prog_has("jit_fatal=jit: ARM9 fatal: a test of the abort path (00000000), next_pc 02000000"));
    CHECK(fej("after2", "", "jit_after") == 0);
    CHECK(!has_in(J "/after2.log", "script: FAILED"));
    CHECK(has_in(J "/after2.log", "about: fast cpu OFF: A START DID NOT END | ERROR ARM9: a test of the abort path "
                 "(00000000), next_pc 02000000 | "));
    CHECK(run("test -s build/shots/fejit/about_cpu_error.png") == 0);

    /* memory: room without the JIT but not with it -> without it, a toast; the marker never RUNNING (geom2: the
     * geometry skip's heap goes first, so the room is short of the need without it) */
    unsigned need, jit_kb;
    need_of(L, &need, &jit_kb);
    unsigned gkb = geom_kb_of_log;
    CHECK(need > 10000 && jit_kb > 2560 && gkb == 456); /* (geom3: the recordings, the matrix and state logs) */
    program_with(JIT_ON);
    char a[256];
    snprintf(a, sizeof a, GAME "--heap-kb %u", need - gkb - dl_kb_of_log - 1);
    CHECK(fej("short", a, "jit_short") == 0);
    CHECK(!has_in(J "/short.log", "script: FAILED"));
    CHECK(has_in(J "/short.log", "memory: this game opens without the fast cpu"));
    CHECK(has_in(J "/short.log", "osd: NOT ENOUGH MEMORY FOR THE FAST CPU"));
    CHECK(has_in(J "/short.log", "jit: the game runs without the fast cpu") && !has_in(J "/short.log", "jit: on: ARM9"));
    CHECK(prog_has("jit_state=OK") && prog_has("cpu_jit=1"));   /* the setting stays: the next game may fit */
    CHECK(run("test -s build/shots/fejit/game_cpu_no_memory.png") == 0);
    /* review-jit2-hw finding 4: enough heap in all, but no run as long as an arena (the probe's malloc of exactly the
     * ARM9 arena's 2 MB + 8 KB, then the ARM7's 512 KB + 8 KB (M7: JIT_ARENA_EXTRA), refused): without it, a toast */
    static const char *const runs[2] = { "2105344", "532480" };
    for (int k = 0; k < 2; k++) {
        char lg[16];
        snprintf(lg, sizeof lg, "frag%d", k);
        snprintf(a, sizeof a, GAME "--probe-refuse %s", runs[k]);
        CHECK(fej(lg, a, "jit_short") == 0);
        snprintf(a, sizeof a, J "/%s.log", lg);
        CHECK(!has_in(a, "script: FAILED"));
        CHECK(has_in(a, "memory: this game opens without the fast cpu") && has_in(a, "osd: NOT ENOUGH MEMORY FOR THE FAST CPU"));
        CHECK(has_in(a, "jit: the game runs without the fast cpu") && !has_in(a, "jit: on: ARM9"));
        CHECK(prog_has("jit_state=OK"));
    }
    /* not even without it: the message as before */
    snprintf(a, sizeof a, GAME "--heap-kb %u", need - jit_kb - gkb - 1);
    CHECK(fej("nomem", a, "jit_nomem") == 0);
    CHECK(!has_in(J "/nomem.log", "script: FAILED") && has_in(J "/nomem.log", "message: Not enough memory for this game"));
    CHECK(!has_in(J "/nomem.log", "jit: the game runs") && prog_has("jit_state=OK"));
    /* the open with it fails (-3: the JIT's ARM9 arena refused): once more without it */
    CHECK(fej("retry", GAME "--fail-alloc 2105344", "jit_short") == 0);
    CHECK(!has_in(J "/retry.log", "script: FAILED"));
    CHECK(has_in(J "/retry.log", "fail-alloc: 2105344 bytes refused"));
    CHECK(has_in(J "/retry.log", "open with the fast cpu: -3: again without it"));
    CHECK(has_in(J "/retry.log", "osd: NOT ENOUGH MEMORY FOR THE FAST CPU"));
    CHECK(has_in(J "/retry.log", "jit: the game runs without the fast cpu") && has_in(J "/retry.log", "game ended at frame"));
    CHECK(prog_has("jit_state=OK"));

    /* review-fejit 3, since fe/trim (no tile to change in a game): a game whose open with the fast CPU failed runs
     * without it; Restart game opens it again through the marker (the core's mode and the wanted one differ), trying
     * the fast CPU again (here failing again) */
    program_with(JIT_ON);
    CHECK(fej("restart", GAME "--fail-alloc 2105344", "jit_restart") == 0);
    CHECK(!has_in(J "/restart.log", "script: FAILED"));
    CHECK_EQ_U32(count_in(J "/restart.log", "open with the fast cpu: -3: again without it"), 2);
    CHECK(has_in(J "/restart.log", "reset: the fast cpu wanted differs from the running core"));
    CHECK(run("awk '/reset: the fast cpu wanted differs/ {r=1} r && /jit: the game runs without the fast cpu/ {ok=1} END {exit !ok}' "
              J "/restart.log") == 0);
    CHECK_EQ_U32(count_in(J "/restart.log", "jit: on: ARM9 arena "), 0);
    CHECK(prog_has("jit_state=OK") && prog_has("cpu_jit=1"));
    /* fe/trim check (a), end to end: a block from an older build with both tiles Off (a passed self-test kept): the
     * game runs with the fast CPU, On 2 asked for (64-bit: nothing mapped), both written, the rest as it was */
    program_with("nds4nspire settings 1\ncpu_jit=0\njit_mask=0\njit_state=OK\nsram=0\nvolume=9\nhelp_seen=1\n");
    CHECK(fej("oldoff", GAME, "jit_old") == 0);
    L = J "/oldoff.log";
    CHECK(!has_in(L, "script: FAILED") && !has_in(L, "message:"));
    CHECK(has_in(L, "jit: on at the start (no switch since fe/trim; the settings said cpu_jit 0)"));
    CHECK(has_in(L, "sram: On 2 at the start (no switch since fe/trim; the settings said 0)"));
    CHECK(has_in(L, "jit: self-test mask 000 (passed)") && has_in(L, "jit: the game runs with the fast cpu"));
    CHECK(has_in(L, "jit: on: ARM9 arena "));
    CHECK(has_in(L, "sram: after open: sram: off (not a 32-bit build)"));
    CHECK(has_in(L, "about: fast cpu ON, SELF-TEST OK") && has_in(L, "about: on-chip ON, NOT ON THIS MACHINE"));
    CHECK(has_in(L, " volume 9 "));
    CHECK(prog_has("cpu_jit=1") && prog_has("sram=3") && prog_has("volume=9") && prog_has("jit_state=OK"));

    /* integ/r7 (perf/core-stack): __wrap_abort is cs_leave(abort_steps), the steps below in abort_steps on the OS's stack */
    CHECK(run("awk '/^void __wrap_abort/ {f=1} f && /cs_leave[(]abort_steps[)];/ {c=1} f && /^}/ {f=0} END {exit !c}' "
              "src/app/platform_nspire.c") == 0);
    /* review-fejit 2 and 6 (calculator code, checked in the source): __wrap_abort's settings write comes after
     * devices_abort and platform_restore (review-fejit2 N1), before the keypad hand-back; tns_main has no settings work before
     * nspire_exit_start and platform_init (the settings load and jit_boot are app_main's) */
    CHECK(run("awk '/^static void abort_steps[(]void[)]$/ {f=1} f && /devices_abort[(][)];/ && !d {d=NR} f && /app_on_abort[(][)];/ && !a {a=NR} "
              "f && /platform_restore[(]1[)];/ && !r {r=NR} f && /nspire_os_hand_back[(][)];/ && !h {h=NR} f && /^}/ {f=0} "
              "END {exit !(d && a && r && h && d < r && r < a && a < h)}' src/app/platform_nspire.c") == 0);
    /* M7 (review-sram1 finding 2): the SRAM mappings off right after devices_abort, before the settings write */
    CHECK(run("awk '/^static void abort_steps[(]void[)]$/ {f=1} f && /devices_abort[(][)];/ && !d {d=NR} f && /sram_mode_abort[(][)];/ && !s {s=NR} "
              "f && /app_on_abort[(][)];/ && !a {a=NR} f && /^}/ {f=0} END {exit !(d && s && a && d < s && s < a)}' "
              "src/app/platform_nspire.c") == 0);
    /* clock1 (review-clock1 S2-6): the CPU clock back first, then the USB stops, then the LCD and timer */
    CHECK(run("awk '/^static void abort_steps[(]void[)]$/ {f=1} f && /clock_mode_abort[(][)];/ && !c {c=NR} f && /devices_abort[(][)];/ && !d {d=NR} "
              "f && /platform_restore[(]1[)];/ && !r {r=NR} f && /^}/ {f=0} END {exit !(c && d && r && c < d && d < r)}' "
              "src/app/platform_nspire.c") == 0);
    CHECK(run("! grep -Eq 'app_boot|platform_early|config_load|jit_boot' src/fe/tns_main.c") == 0);
    CHECK(run("awk '/nspire_exit_start[(][)];/ && !e {e=NR} /platform_init[(]/ && !p {p=NR} /app_main[(][)];/ && !m {m=NR} "
              "END {exit !(e && p && m && e < p && p < m)}' src/fe/tns_main.c") == 0);
    CHECK(run("awk '/^int app_main/ {f=1} f && /config_load[(][)];/ && !c {c=NR} f && /jit_boot[(]/ && !j {j=NR} "
              "f && /devices_start[(]/ && !d {d=NR} END {exit !(c && j && d && c < j && j < d)}' src/app/app.c") == 0);

    /* review-fejit 8: no memory for the self-test (--jit-mask 1): not a failure; the game without it, the memory
     * toast; the tile stays on, nothing remembered */
    program_with(JIT_ON);
    CHECK(fej("nomemtest", GAME "--jit-mask 1", "jit_short") == 0);
    CHECK(!has_in(J "/nomemtest.log", "script: FAILED"));
    CHECK(has_in(J "/nomemtest.log", "jit: self-test mask 001: no memory for it, not run"));
    CHECK(has_in(J "/nomemtest.log", "osd: NOT ENOUGH MEMORY FOR THE FAST CPU"));
    CHECK(prog_has("cpu_jit=1") && prog_has("jit_mask=0") && prog_has("jit_state=OK"));

    /* review-fejit 9: a self-test that fails at the open: the game without it, the toast; the tile off */
    CHECK(fej("failopen", GAME "--jit-mask 4", "jit_failopen") == 0);
    CHECK(!has_in(J "/failopen.log", "script: FAILED"));
    CHECK(has_in(J "/failopen.log", "osd: FAST CPU OFF: SELF-TEST FAILED, MASK 004"));
    CHECK(prog_has("cpu_jit=0") && prog_has("jit_mask=4") && prog_has("jit_state=OK"));

    /* review-fejit 5: the USB tree busy at the open (SOUND=1 builds: the fake adapter): nothing forced, no TESTING or
     * RUNNING written, the game without it, the toast */
    if (run("grep -q 'SOUND=1' " NDSPIRE_BUILD_DIR "/pc/app/.sound") == 0) {
        program_with(JIT_ON);
        CHECK(fej("busy", GAME, "jit_busy") == 0);
        CHECK(!has_in(J "/busy.log", "script: FAILED"));
        CHECK(has_in(J "/busy.log", "jit: the marker TESTING not written (USB busy): no self-test"));
        CHECK(has_in(J "/busy.log", "osd: USB BUSY: FAST CPU NOT USED"));
        CHECK(!has_in(J "/busy.log", "self-test mask"));
        CHECK(has_in(J "/busy.log", "jit: the game runs without the fast cpu"));
        CHECK(prog_has("cpu_jit=1") && prog_has("jit_state=OK"));
        /* nothing went ahead: the wait gave up (dev_quiet_wait_skip), no forced write counted or logged */
        CHECK(has_in(J "/busy.log", "usb quiet: the settings not written after "));
        CHECK(!has_in(J "/busy.log", "went ahead after"));
        CHECK(has_in(J "/busy.log", "usb quiet at exit: busy 1, went ahead 0, writes while busy 0"));
        CHECK(run("test -s build/shots/fejit/game_cpu_usb_busy.png") == 0);
    }
}

/* ---------------------------------------------------------------- the geometry skip (geom2, FE_API 6) ---- */
/* Always on (jamclown: 3D from its first frames): with frameskip 3 every frame handed out equals the run without it (--no-geomskip), and it skipped; no room
 * for its 456 KB: off, the game the same; the logger's header line and its two interval columns (gskip, grepl) */
#define G D "/geom"
#define FEG(dir, more) NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " G "/games --files " G "/" dir " --log " G "/" dir ".log --seen-help --hashes " \
    "--frameskip 3 --game " G "/games/jamclown.nds.tns --script tests/suites/fe_e2e/geomskip.script " more " 2>/dev/null"
static void test_geomskip(void)
{
    CHECK(run("mkdir -p " G "/games " G "/on " G "/off " G "/noheap && rm -f " G "/on/* " G "/off/* " G "/noheap/* " G "/*.log") == 0);
    CHECK(run("ln -sf " NDSPIRE_TESTROMS_DIR "jamclown.nds " G "/games/jamclown.nds.tns") == 0);
    CHECK(run(FEG("on", "")) == 0);
    CHECK(run(FEG("off", "--no-geomskip")) == 0);
    CHECK(!has_in(G "/on.log", "script: FAILED") && !has_in(G "/off.log", "script: FAILED"));
    CHECK(count_in(G "/on.log", "fhash ") > 400);
    CHECK(run("grep 'fhash ' " G "/on.log > " G "/on.h && grep 'fhash ' " G "/off.log > " G "/off.h && cmp -s " G "/on.h " G "/off.h") == 0);
    CHECK(run("test $(grep -c 'fhash .* top=[0-9a-f]' " G "/on.h) -ge 100") == 0);   /* (frames drawn: 1 in 3) */
    CHECK(has_in(G "/on.log", "geometry skip: on"));
    CHECK(run("grep -Eq 'geometry skip: [1-9][0-9]* of [0-9]+ 3D frames left unbuilt' " G "/on.log") == 0);
    CHECK(has_in(G "/off.log", "geometry skip: off (not asked)") && has_in(G "/off.log", "geometry skip: 0 of "));
    /* the heap: room for the game but not for the skip -> off, the same frames */
    unsigned need, jit_kb;
    need_of(G "/on.log", &need, &jit_kb);
    CHECK(need > 10000 && geom_kb_of_log == 456);
    char cmd[1024];
    snprintf(cmd, sizeof cmd, FEG("noheap", "--heap-kb %u"), need - dl_kb_of_log - 1);
    CHECK(run(cmd) == 0);
    CHECK(!has_in(G "/noheap.log", "script: FAILED"));
    CHECK(has_in(G "/noheap.log", "memory: no room for the geometry skip: it is off for this game"));
    CHECK(has_in(G "/noheap.log", "geometry skip: off (no heap)") && has_in(G "/noheap.log", "geometry skip: 0 of "));
    /* review-dec05-C F1: without the heap for the recording the lazy geometry path stays off too (it would take the
     * same 456 KB at the game's second swap): no replay ran, with no room and when not asked */
    CHECK(run("grep -Eq 'geometry skip: 0 of [0-9]+ 3D frames left unbuilt, 0 replays' " G "/noheap.log") == 0);
    CHECK(run("grep -Eq 'geometry skip: 0 of [0-9]+ 3D frames left unbuilt, 0 replays' " G "/off.log") == 0);
    CHECK(run("grep 'fhash ' " G "/noheap.log > " G "/noheap.h && cmp -s " G "/on.h " G "/noheap.h") == 0);
    /* the logger: the header says it, every interval line has the two columns and parses, some interval skipped */
#define GL G "/on/nds4nspire_log.txt.tns"
    const char *L = GL;
    CHECK(has_in(L, "H geometry skip: on (the 3D of frames not drawn is not built; 456 KB at the first such frame)"));
    CHECK(has_in(L, " usbrd usbms gskip grepl | n lay snd"));
    CHECK(has_in(G "/noheap/nds4nspire_log.txt.tns", "H geometry skip: off (no room for its heap)"));
    CHECK(has_in(G "/off/nds4nspire_log.txt.tns", "H geometry skip: off (not asked)"));
    CHECK(run("python3 tools/proflog.py " GL " --check > " G "/check.txt") == 0);
    CHECK(run("python3 -I -c \"import sys\n"
              "sys.path.insert(0, 'tools')\n"
              "import proflog\n"
              "iv = [i for r in proflog.read_runs('" G "/on/nds4nspire_log.txt.tns') for i in r['intervals']]\n"
              "assert iv and all(len(i['n']) == len(proflog.COUNTERS) for i in iv)\n"
              "s = sum(i['n']['gskip'] for i in iv)\n"
              "print('geom skip in the log: %d intervals, %d 3D frames skipped, %d replays' % (len(iv), s, sum(i['n']['grepl'] for i in iv)))\n"
              "assert s > 100\n\"") == 0);
}

/* ---------------------------------------------------------------- the logger (fe/prof1) ---- */
#define P D "/prof"
#define FEP(dir) NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " P "/games --files " P "/" dir " --log " P "/" dir ".log --seen-help --hashes " \
    "--frameskip 2 --game " P "/games/traffic_escape.nds.tns --script tests/suites/fe_e2e/prof.script "
static void test_prof(void)
{
    CHECK(run("mkdir -p " P "/games " P "/on " P "/off " P "/bk && rm -f " P "/on/* " P "/off/* " P "/bk/* " P "/on.log " P "/off.log "
              P "/bk.log") == 0);
    CHECK(run("ln -sf " NDSPIRE_TESTROMS_DIR "traffic_escape.nds " P "/games/traffic_escape.nds.tns") == 0);
    CHECK(run(FEP("on") "2>/dev/null") == 0);
    CHECK(run(FEP("off") "--no-prof 2>/dev/null") == 0);
    /* logger-off: the settings key proflog=1 (the buckets, the core's tasks wrapped, part B's D lines); the virtual
     * clock with a touchpad scan of 33 ticks and a flip of 100 a present, so the D lines' spans are known */
    program_at(P "/prog.tns", "nds4nspire settings 1\nproflog=1\nhelp_seen=1\n");
    CHECK(run(FEP("bk") "--program " P "/prog.tns --prof-virtual --padcost 33 --drawcost 100 2>/dev/null") == 0);
    CHECK(!has_in(P "/on.log", "script: FAILED"));
    CHECK(!has_in(P "/off.log", "script: FAILED"));
    CHECK(!has_in(P "/bk.log", "script: FAILED"));
    /* off changes nothing: every frame's hashes and the state file are the same (logger-off: and the key's run) */
    CHECK(count_in(P "/on.log", "fhash ") > 690);
    CHECK(run("grep 'fhash ' " P "/on.log > " P "/on.h && grep 'fhash ' " P "/off.log > " P "/off.h && cmp -s " P "/on.h " P "/off.h") == 0);
    CHECK(run("grep 'fhash ' " P "/bk.log > " P "/bk.h && cmp -s " P "/on.h " P "/bk.h") == 0);
    CHECK(run("test -s " P "/on/traffic_escape.nds.st1.tns && cmp -s " P "/on/traffic_escape.nds.st1.tns " P "/off/traffic_escape.nds.st1.tns") == 0);
    CHECK(run("cmp -s " P "/on/traffic_escape.nds.st1.tns " P "/bk/traffic_escape.nds.st1.tns") == 0);
    /* logger-off: the default has no buckets (and no D lines); the key's run has both and they add up */
    CHECK(has_in(P "/on/nds4nspire_log.txt.tns", "H profiling: buckets off"));
    CHECK(!has_in(P "/on/nds4nspire_log.txt.tns", "D usb "));
    CHECK(has_in(P "/bk/nds4nspire_log.txt.tns", "H profiling: CPU includes"));
    CHECK(has_in(P "/bk/nds4nspire_log.txt.tns", "H diagnostics: on"));
    CHECK(run("python3 tools/proflog.py " P "/bk/nds4nspire_log.txt.tns --check > " P "/bkcheck.txt") == 0);
    CHECK(run("python3 tools/proflog.py " P "/bk/nds4nspire_log.txt.tns > " P "/bktable.txt") == 0);
    CHECK(has_in(P "/bktable.txt", "  diagnostics over "));
    CHECK(run("python3 -I tools/test_proflog.py 2> " P "/test_proflog.txt") == 0);
    CHECK(run("python3 -I tools/speed/test_scoreboard.py 2> " P "/test_scoreboard.txt") == 0);   /* (the bench's tables) */
    /* part B over the PC back end: every interval has all seven lines; the pad's span is 33 ticks a scan and the
     * flip's 100 a present (each interval's microseconds cut once: within 1 us an interval); the frames split into
     * changed and held, their extremes inside the interval; the pacer waited; the fake clock register's MHz */
    CHECK(run("python3 -I -c \"import sys\n"
              "sys.path.insert(0, 'tools')\n"
              "import proflog\n"
              "run, = proflog.read_runs('" P "/bk/nds4nspire_log.txt.tns')\n"
              "iv = run['intervals']\n"
              "assert len(iv) >= 5 and not run['bad'], (len(iv), run['bad'])\n"
              "assert all(sorted(i.get('diag', {})) == sorted(proflog.DIAG_KEYS) for i in iv)\n"
              "us = lambda t: t * 1000000 // 32768\n"
              "for i in iv:\n"
              "    d = i['diag']\n"
              "    assert d['pad']['scans'] > 0 and abs(d['pad']['scan_us'] - us(33 * d['pad']['scans'])) <= 1, d['pad']\n"
              "    p = d['pres']\n"
              "    n = p['turned'] + p['same'] + p['direct'] + p['full']\n"
              "    assert abs(p['flip_us'] - us(100 * n)) <= 1 and p['drain_us'] == 0, p\n"
              "    c, h = d['chg'], d['held']\n"
              "    assert c['frames'] + h['frames'] <= i['frames'], (c, h, i['frames'])\n"
              "    assert all(r['frames'] == 0 or r['min_us'] <= r['us'] // r['frames'] <= r['max_us'] for r in (c, h))\n"
              "s = proflog.diag_sums(iv)\n"
              "assert s['chg']['frames'] > 100 and s['held']['frames'] > 100, s\n"
              "assert s['pres']['full'] > 100 and s['pres']['hud_n'] > 0, s['pres']\n"
              "assert s['pace']['wait_us'] > 0 and s['clock']['mhz'] > 0, s\n"
              "print('diag', len(iv), s['pres'], s['chg'], s['held'])\n\" > " P "/bkdiag.txt") == 0);
    CHECK(run("test -s " P "/on/nds4nspire_log.txt.tns && ! test -e " P "/off/nds4nspire_log.txt.tns") == 0);
    CHECK(!has_in(P "/off.log", "proflog:"));
    /* written only at the safe points: the two menus and the close (the quit has nothing new) */
    CHECK_EQ_U32(count_in(P "/on.log", "proflog: written at the menu"), 2);
    CHECK_EQ_U32(count_in(P "/on.log", "proflog: written at the close"), 1);
    CHECK_EQ_U32(count_in(P "/on.log", "proflog: written"), 3);
    /* the format: every interval line parses, its buckets add up to its wall time within 2% (tools/proflog.py) */
    CHECK(run("python3 tools/proflog.py " P "/on/nds4nspire_log.txt.tns --check > " P "/check.txt") == 0);
    CHECK(has_in(P "/check.txt", "1 runs,"));
    CHECK(has_in(P "/on/nds4nspire_log.txt.tns", "H game "));
    /* Frame zero now delivers across the LCD swap. Manual 1-in-2 starts
     * there, shifting the scripted menu poll to the next frame. */
    CHECK(has_in(P "/on.log", "fhash 0 top=b3bd35c5 bottom=-"));
    CHECK(has_in(P "/on/nds4nspire_log.txt.tns", "S total: 702 game frames (to frame 702), 350 drawn,"));
    CHECK(has_in(P "/on/nds4nspire_log.txt.tns", "S slowest interval"));
    CHECK(has_in(P "/on/nds4nspire_log.txt.tns", "M menu "));
    CHECK(run("python3 tools/proflog.py " P "/on/nds4nspire_log.txt.tns --frames 100-600 > " P "/table.txt") == 0);
    CHECK(has_in(P "/table.txt", "  sum "));
    /* the speed test (SETTINGS > MORE > SPEED TEST): three blocks of 600 frames, the page, the game goes on */
    CHECK(run("mkdir -p " P "/st && rm -f " P "/st/nds4nspire_log.txt.tns " P "/st.log") == 0);
    CHECK(run(NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --games " P "/games --files " P "/st --log " P "/st.log --seen-help --shots build/shots/prof1 "
              "--game " P "/games/traffic_escape.nds.tns --script tests/suites/fe_e2e/speedtest.script 2>/dev/null") == 0);
    CHECK(!has_in(P "/st.log", "script: FAILED"));
    CHECK(has_in(P "/st.log", "message: SPEED TEST ALL DRAWN, BOTH SCREENS: "));
    CHECK(has_in(P "/st.log", "game ended at frame 2101"));
    const char *L = P "/st/nds4nspire_log.txt.tns";
    CHECK(has_in(L, "T speed test way 1 (all frames drawn, both screens): from frame 121"));
    CHECK(has_in(L, "T speed test way 3 (nothing drawn): from frame 1321"));
    CHECK(has_in(L, "T way 1: 600 frames,"));
    CHECK(has_in(L, "T way 2: 600 frames,"));
    CHECK(has_in(L, "T way 3: 600 frames,"));
    CHECK(has_in(L, "T result: "));
    CHECK(run("python3 tools/proflog.py " P "/st/nds4nspire_log.txt.tns --check > /dev/null") == 0);
    CHECK(shot_size("../prof1/speedtest_where") > 1000 && shot_size("../prof1/speedtest_result") > 1000);
}

/* Replay the same inputs through the RGB6 conversion path and compare the visible
 * screens, cursor, menu and saved thumbnail with the normal RGB565 handoff. */
static void check_rgb565_presentation(void)
{
#define RGB6 D "/rgb6"
    CHECK(run("mkdir -p " RGB6 "/files " RGB6 "/shots && rm -f " RGB6 "/files/traffic_escape.nds.st1.tns "
              RGB6 "/files/traffic_escape.nds.thm.tns && head -c 3000 /dev/zero > " RGB6 "/program.tns") == 0);
    CHECK(run(": > " RGB6 "/game.log && " NDSPIRE_BUILD_DIR "/pc/nds4nspire --exact-cpu --no-rgb565 --games " D "/games --files " RGB6 "/files --shots " RGB6 "/shots "
              "--program " RGB6 "/program.tns --log " RGB6 "/game.log --script tests/suites/fe_e2e/main.script 2>/dev/null") == 0);
    CHECK(!has_in(RGB6 "/game.log", "script: FAILED"));
    static const char *const shots[] = {
        "game_L1_top", "game_L1_bottom", "touch_cursor", "touch_pen", "single_resume", "touch_peek",
        "game_L2", "game_L3", "game_L4", "menu", "menu_saved", "saves_one", "after_load"
    };
    for (unsigned i = 0; i < sizeof shots / sizeof *shots; i++) {
        char cmd[256];
        snprintf(cmd, sizeof cmd, "cmp -s build/shots/fe/%s.png " RGB6 "/shots/%s.png", shots[i], shots[i]);
        CHECK(run(cmd) == 0);
    }
    /* The first slot's 96x72 RGB565 pixels start after the file and record headers. */
    CHECK(run("cmp -s -i 32 -n 13824 " D "/files/traffic_escape.nds.thm.tns " RGB6 "/files/traffic_escape.nds.thm.tns") == 0);
#undef RGB6
}

void suite_run(void)
{
    CHECK(run("mkdir -p " D "/games " D "/files build/shots/fe && rm -f " D "/fe.log " D "/files/traffic_escape.nds.st1.tns " D "/files/traffic_escape.nds.thm.tns") == 0);
    CHECK(run("ln -sf " NDSPIRE_TESTROMS_DIR "traffic_escape.nds " D "/games/traffic_escape.nds.tns") == 0);
    CHECK(run("ln -sf " NDSPIRE_TESTROMS_DIR "jamclown.nds " D "/games/jamclown.nds.tns") == 0);
    CHECK(run("head -c 3000 /dev/urandom > " D "/program.tns") == 0);
    test_prof();
    test_geomskip();

    CHECK(run(FE "--program " D "/program.tns --script tests/suites/fe_e2e/main.script 2>/dev/null") == 0);
    CHECK(has("list: 2 games"));
    CHECK(!has("script: FAILED"));
    CHECK(has("open " D "/games/traffic_escape.nds.tns (save db 1)"));
    /* swap (tab) and the shown-screen mask */
    CHECK(has("layout 0 swap 1"));
    CHECK(has("shown 2"));
    /* touch: centre of the pad = DS (128,96), the pen only with the click, only when the bottom is shown */
    CHECK(has("pad contact 1 -> ds 128,96 pen 0"));
    CHECK(has("pen 1 at 128,96"));
    CHECK(has("pad contact 1 -> ds 0,191 pen 0"));
    /* the corner touch with the top shown must not press; with touch-peek it does */
    CHECK(run("test $(grep -c 'pen 1 at 0,191' " D "/fe.log) = 1") == 0);   /* once: the touch-peek one */
    /* cycle (cat): L2, L3, L4 with both screens, back to L1 */
    CHECK(has("layout 1 swap 0"));
    CHECK(has("layout 2 swap 0"));
    CHECK(has("layout 3 swap 0"));
    CHECK(has("shown 3"));
    /* save and load state through the menu */
    CHECK(has("state save slot 1: 0"));
    CHECK(has("state load slot 1: 0"));
    CHECK(run("test -s " D "/files/traffic_escape.nds.st1.tns && ! ls " D "/files/*.tmp " D "/files/*.rollback 2>/dev/null") == 0);
    /* F3: the state's picture beside it, one file for the game's slots; the toasts; the help page once */
    CHECK(run("test $(stat -c %s " D "/files/traffic_escape.nds.thm.tns) = 69216") == 0);
    CHECK(has("osd: SAVED TO SLOT 1"));
    CHECK(has("osd: LOADED SLOT 1"));
    CHECK(has("help page (first run 1)"));
    CHECK(!has("ui: text cut short"));
    /* every shot written */
    static const char *const shots[] = { "list", "help_first", "game_L1_top", "game_L1_bottom", "touch_cursor", "touch_pen",
        "touch_peek", "game_L2", "game_L3", "game_L4", "menu", "menu_saved", "saves_one", "after_load", "layout_page",
        "list_again" };
    for (unsigned i = 0; i < sizeof shots / sizeof *shots; i++) CHECK(shot_size(shots[i]) > 1000);
    check_rgb565_presentation();

    /* settings through the program file: the layout chosen in the menu comes back */
    CHECK(run("rm -f " D "/fe.log") == 0);
    CHECK(run(FE "--program " D "/program.tns --script tests/suites/fe_e2e/reopen.script 2>/dev/null") == 0);
    CHECK(has("layout 1 swap 0"));
    CHECK(!has("layout 0 swap"));
    CHECK(!has("help page"));
    CHECK(!has("script: FAILED"));
    CHECK(run("test $(stat -c %s " D "/program.tns) = $((3000 + 4096 + 16))") == 0);

    /* the pacer (dec12-pace: gpSP's rule, pacer.h): a fast machine (50 ticks a frame) is capped at 59.83 fps, every
     * frame shown; automatic has no fixed 1/n (the log says auto) */
    unsigned frames, ms;
    pace_t pc;
    CHECK(run("rm -f " D "/fe.log") == 0);
    CHECK(run(FE "--game " D "/games/jamclown.nds.tns --cost 50 --frameskip 0 --script tests/suites/fe_e2e/pace.script 2>/dev/null") == 0);
    timing(&frames, &ms);
    CHECK(frames >= 240 && frames < 250);
    CHECK(ms * 1000 >= frames * 16600u && ms * 1000 <= frames * 16900u);   /* 16.715 ms a frame */
    CHECK(run("test \"$(grep ^frameskip " D "/fe.log | tail -1 | cut -d' ' -f2)\" = auto") == 0);
    pc = pace_of();
    CHECK(pc.frames >= 240 && pc.drawn + 1 >= pc.frames);   /* (the pacer before: a probe skip each 120 frames) */
    /* rule 1 at full speed (gpSP pace_test rule-b): 10.5 ms a frame not drawn (344 ticks), 17.2 drawn (+220): full
     * speed, a picture left out only where the time needs it: about 55.6 a second (the pacer before: 1 in 2, 29.9) */
    CHECK(run("rm -f " D "/fe.log") == 0);
    CHECK(run(FE "--game " D "/games/jamclown.nds.tns --cost 344 --drawcost 220 --frameskip 0 --script tests/suites/fe_e2e/pace.script 2>/dev/null") == 0);
    pc = pace_of();
    CHECK(pc.ms && pc.frames * 1000 >= 59 * pc.ms && pc.drawn * 1000 >= 54 * pc.ms && pc.drawn * 1000 <= 57 * pc.ms);
    /* below full speed (NSMB World 1-1 on the calculator today: 18 ms not drawn, 28 more to draw): the floor, one in 2
     * (15.6 pictures a second at 31 fps; the pacer before: 1 in 9 or 10, about 5 pictures at 47 fps); the floor 4 (gpSP's
     * default value, --frameskip-max): one in 5 */
    CHECK(run("rm -f " D "/fe.log") == 0);
    CHECK(run(FE "--game " D "/games/jamclown.nds.tns --cost 590 --drawcost 917 --frameskip 0 --script tests/suites/fe_e2e/pace.script 2>/dev/null") == 0);
    pc = pace_of();
    CHECK(pc.ms && pc.drawn * 2 + 2 >= pc.frames && pc.drawn * 2 <= pc.frames + 2 && pc.drawn * 1000 >= 15 * pc.ms);
    CHECK(run("rm -f " D "/fe.log") == 0);
    CHECK(run(FE "--game " D "/games/jamclown.nds.tns --cost 590 --drawcost 917 --frameskip 0 --frameskip-max 4 --script tests/suites/fe_e2e/pace.script 2>/dev/null") == 0);
    pc = pace_of();
    /* Include Jamclown's recovered first picture in the scripted total. */
    CHECK(pc.ms && pc.frames == 242 && pc.drawn == 50);
    /* a slow machine (20000 ticks = 0.61 s a frame): never waits, one frame in 2 drawn (the floor) */
    CHECK(run("rm -f " D "/fe.log") == 0);
    CHECK(run(FE "--game " D "/games/jamclown.nds.tns --cost 20000 --drawcost 4000 --frameskip 0 --script tests/suites/fe_e2e/pace.script 2>/dev/null") == 0);
    timing(&frames, &ms);
    CHECK(frames >= 240);
    /* all the time is the machine's own: frames x 20000 ticks + drawn frames x 4000, no waits on top */
    CHECK(ms >= frames * 20000u / 33 && ms <= frames * 24000u / 32);
    pc = pace_of();
    CHECK(pc.drawn * 2 + 2 >= pc.frames && pc.drawn * 2 <= pc.frames + 2);
    /* fast forward (the F key, gpSP's): with time to spare 60 pictures a second, never more, and the rest of the time
     * game frames (3 ms not drawn, +2 to draw: about 240 a second); the toasts; the HUD's FF */
    CHECK(run("rm -f " D "/fe.log") == 0);
    CHECK(run(FE "--game " D "/games/jamclown.nds.tns --cost 98 --drawcost 66 --frameskip 0 --script tests/suites/fe_e2e/ffwd.script 2>/dev/null") == 0);
    pc = pace_of();
    CHECK(pc.ff_frames >= 600 && pc.ff_ms && pc.ff_frames * 1000 >= 150 * pc.ff_ms);
    CHECK(pc.ff_drawn * 1000 >= 58 * pc.ff_ms && pc.ff_drawn * 1000 <= 61 * pc.ff_ms);   /* (2.5 s: a picture's edge) */
    CHECK(has("osd: FAST FORWARD ON") && has("osd: FAST FORWARD OFF"));
    CHECK(has("fast forward on") && !has("script: FAILED"));
    /* below full speed fast forward is normal play's rule (3): the floor */
    CHECK(run("rm -f " D "/fe.log") == 0);
    CHECK(run(FE "--game " D "/games/jamclown.nds.tns --cost 590 --drawcost 917 --frameskip 0 --script tests/suites/fe_e2e/ffwd.script 2>/dev/null") == 0);
    pc = pace_of();
    CHECK(pc.ff_frames >= 600 && pc.ff_drawn * 2 + 2 >= pc.ff_frames && pc.ff_drawn * 2 <= pc.ff_frames + 2);

    jit_checks();
    sram_checks();
    clock_checks();
}
