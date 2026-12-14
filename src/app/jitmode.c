/* The fast CPU switch, its self-test and its crash marker (jitmode.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "jitmode.h"
#include "config.h"
#include "devices.h"   /* src/noods/devices.h: nds_jit_selftest_mask, nds_jit_info, nds_jit_fatal_text, nds_core_set_log */
#include "platform.h"

uint32_t jit_opt_fake_mask;
int jit_opt_exact;
#define UNTESTED 0xFFFFFFFFu
#define MASK_NOMEM 0x001u    /* jit.h JST_NOMEM: the test could not get its 170 KB; it did not run (review-fejit 8) */
static int tested_ok;        /* the self-test passed in this run (a game opens with the JIT only then) */
static uint32_t tested_mask = UNTESTED;   /* its mask in this run. It runs at most once a run: review-jit2-hw finding
                                           * 1, a second run after a failed one executes stale lines of the first */
static int notice;           /* jit_boot's message: JIT_NOTICE_* */
static int booting;          /* in jit_boot: no USB yet, the settings are written directly */
static int running;          /* a game is open with the JIT (marker RUNNING) */
static char fatal_seen[160]; /* the core's fatal line, as the log hook got it (nds_jit_fatal_text is the same text) */

/* The marker and what goes with it, in the program file now. write_must: 1 = written (or no change was needed), 0 =
 * failed; it may go ahead after USB's 10 s (the OK writes: the marker must not stay TESTING/RUNNING). write_try: the
 * same, or -1 = not written because the USB tree stayed busy (review-fejit 5: the writes before an optional step are
 * never forced; the step is skipped instead). */
static int write_must(void) { return booting ? config_save() : app_settings_now(); }
static int write_try(void) { return booting ? config_save() : app_settings_try(); }

static void set_state(const char *what, const char *game)
{
    if (game) snprintf(cfg.jit_state, sizeof cfg.jit_state, "%s %s", what, game);
    else snprintf(cfg.jit_state, sizeof cfg.jit_state, "%s", what);
}

enum { ST_PASS, ST_FAILED, ST_NOMEM, ST_BUSY, ST_NOWRITE, ST_NOTBUILT };
/* review-fejit2 N4: a build without the JIT (CPU=noods: nds_jit_heap_bytes() is 0, devices.h) has nothing to test:
 * the fast CPU goes off in memory, said once (JIT_TOAST_NOJIT), and the marker is not touched (no TESTING, no OK write) */
static int not_built_said;
static int jit_not_built(void) { return nds_jit_heap_bytes() == 0; }
/* TESTING on disk (with cpu_jit 0 beside it: review-fejit 7, the 1 reaches the disk only with the OK after a pass),
 * then the test, then OK with the result. keep: cpu_jit when the test does not decide (busy, no write, no memory). */
static int selftest(int keep, uint32_t *mask)
{
    if (jit_not_built()) {
        cfg.cpu_jit = 0;
        *mask = NDS_JIT_NOT_BUILT;
        platform_log("jit: no fast cpu in this build: off, the marker as it is");
        return ST_NOTBUILT;
    }
    cfg.cpu_jit = 0;
    set_state("TESTING", NULL);
    int w = write_try();
    if (w <= 0) {
        set_state("OK", NULL);
        cfg.cpu_jit = keep;
        platform_log("jit: the marker TESTING %s: no self-test", w < 0 ? "not written (USB busy)" : "could not be written");
        return w < 0 ? ST_BUSY : ST_NOWRITE;
    }
    uint32_t m = nds_jit_selftest_mask();   /* the marker TESTING is in the program file (closed) before this call */
    if (jit_opt_fake_mask) m = jit_opt_fake_mask;
    *mask = m;
    set_state("OK", NULL);
    if (m == NDS_JIT_NOT_BUILT) {   /* (defence: the build check above said there is a JIT) */
        cfg.cpu_jit = 0;
        write_must();
        platform_log("jit: the self-test says no fast cpu in this build");
        return ST_NOTBUILT;
    }
    if (m == MASK_NOMEM) {   /* not run: nothing remembered, the next open tries again */
        cfg.cpu_jit = keep;
        write_must();
        platform_log("jit: self-test mask 001: no memory for it, not run");
        return ST_NOMEM;
    }
    tested_mask = m;
    tested_ok = m == 0;
    cfg.jit_mask = (int) (m & 0xFFFFu);
    cfg.jit_seen[0] = 0;   /* tested again: the old reason is gone */
    cfg.cpu_jit = m == 0;
    platform_log("jit: self-test mask %03x: the fast cpu %s", (unsigned) m, m ? "stays off" : "may run");
    if (!write_must() && !m) {
        /* passed, but its OK (and cpu_jit 1) not in the file: the file still says TESTING, so not on in this run
         * either (review-fejit 9: said as "settings not written"; the next start finds TESTING and says so too) */
        cfg.cpu_jit = 0;
        /* review-fejit2 N3: and not "passed" in this run (a second test after a passed one runs no stale lines;
         * review-jit2 finding 1 forbids it only after a failed one) */
        tested_ok = 0;
        tested_mask = UNTESTED;
        platform_log("jit: the marker OK after the self-test could not be written: the fast cpu stays off");
        return ST_NOWRITE;
    }
    return m ? ST_FAILED : ST_PASS;
}

void jit_boot(int esc_held)
{
    nds_core_set_log(jit_core_log);
    tested_ok = notice = running = not_built_said = 0;   /* (once a program run; the unit tests start it again) */
    tested_mask = UNTESTED;
    fatal_seen[0] = 0;
    booting = 1;
    platform_log("jit: at the start: cpu_jit %d marker %s mask %d esc %d", cfg.cpu_jit, cfg.jit_state, cfg.jit_mask, esc_held);
    /* fe/trim (2026-12-13: the on-chip memory and JIT settings were never turned off, so their switches are gone): no
     * tile, so on at every start, whatever the block says (an older build's Off, a failed self-test's or the last
     * start's switch-off: those held for one run). What this start finds below switches it off for this run, as
     * before; the self-test runs before the first game with it, as before. Nothing written here: the first game's
     * marker write (jit_opening) or any later settings write carries cpu_jit 1 */
    if (!cfg.cpu_jit) {
        cfg.cpu_jit = 1;
        cfg.jit_seen[0] = 0;   /* (as the tile did: on again, the old reason gone) */
        platform_log("jit: on at the start (no switch since fe/trim; the settings said cpu_jit 0)");
    }
    if (strcmp(cfg.jit_state, "OK")) {
        /* the last start froze, reset or aborted in the self-test or a game with the JIT */
        snprintf(cfg.jit_seen, sizeof cfg.jit_seen, "%s", cfg.jit_state);
        cfg.cpu_jit = 0;
        set_state("OK", NULL);
        notice = JIT_NOTICE_UNFINISHED;
        if (!write_must()) notice |= JIT_NOTICE_NOWRITE;
        platform_log("jit: switched off: the last start did not finish (%s)", cfg.jit_seen);
    }
    if (esc_held && cfg.cpu_jit) {
        /* review-fejit 1's backstop: ESC held while the program starts */
        cfg.cpu_jit = 0;
        notice = JIT_NOTICE_ESC;   /* (never with UNFINISHED: that one set cpu_jit 0) */
        if (!write_must()) notice |= JIT_NOTICE_NOWRITE;
        platform_log("jit: switched off: ESC held at the start");
    }
    if (jit_opt_exact && cfg.cpu_jit) {   /* (PC tests about other things: --exact-cpu; not written here: a later write of
                                           * the settings carries the 0, which the next start turns on again) */
        cfg.cpu_jit = 0;
        platform_log("jit: off in this run (--exact-cpu)");
    }
    /* no self-test here (review-fejit 1): it runs just before the first game opened with the JIT */
    booting = 0;
}

int jit_boot_notice(void)
{
    int n = notice;
    notice = 0;
    return n;
}

int jit_ready(void) { return cfg.cpu_jit && (tested_ok || tested_mask == UNTESTED); }

int jit_wanted(const char **why)
{
    static char t[64];
    uint32_t m = 0;
    *why = NULL;
    if (!cfg.cpu_jit) return 0;
    if (tested_ok) return 1;
    if (tested_mask != UNTESTED) return 0;   /* (cannot be: a failed test turns it off) */
    /* the self-test, once a run, just before the first game with the JIT (review-fejit 1): a hang now freezes the
     * game list (our LCD) after the player picked a game; the next start shows the list with SETTINGS reachable */
    switch (selftest(1, &m)) {
    case ST_PASS: return 1;
    case ST_NOMEM: *why = JIT_TOAST_MEMORY; return 0;
    case ST_BUSY: *why = JIT_TOAST_BUSY; return 0;
    case ST_NOWRITE: *why = JIT_TOAST_NOWRITE; return 0;
    case ST_NOTBUILT: *why = not_built_said++ ? NULL : JIT_TOAST_NOJIT; return 0;
    }
    snprintf(t, sizeof t, "FAST CPU OFF: SELF-TEST FAILED, MASK %03X", (unsigned) m);
    *why = t;
    return 0;
}

int jit_opening(const char *game_file, const char **why)
{
    char was[sizeof cfg.jit_fatal];
    snprintf(was, sizeof was, "%s", cfg.jit_fatal);
    set_state("RUNNING", game_file);
    cfg.jit_fatal[0] = 0;   /* an error kept in the file is always the last game's with it */
    int w = write_try();
    if (w <= 0) {
        set_state("OK", NULL);
        snprintf(cfg.jit_fatal, sizeof cfg.jit_fatal, "%s", was);
        *why = w < 0 ? JIT_TOAST_BUSY : JIT_TOAST_NOWRITE;
        platform_log("jit: the marker RUNNING %s: this game without the fast cpu", w < 0 ? "not written (USB busy)" : "could not be written");
        return 0;
    }
    running = 1;
    return 1;
}

void jit_opened(int on)
{
    platform_log("jit: the game runs %s", on ? "with the fast cpu" : "without the fast cpu");
    if (on || !running) return;
    running = 0;
    set_state("OK", NULL);
    write_must();
}

void jit_closing(void)
{
    nds_jit_info_t ji;
    if (!running || nds_jit_info(&ji)) return;
    snprintf(cfg.jit_info, sizeof cfg.jit_info, "%u,%u,%u,%u,%u,%u", (unsigned) (ji.arena_used[0] >> 10),
             (unsigned) (ji.arena_bytes[0] >> 10), (unsigned) ji.flushes[0], (unsigned) (ji.arena_used[1] >> 10),
             (unsigned) (ji.arena_bytes[1] >> 10), (unsigned) ji.flushes[1]);
    cfg.jit_fatal[0] = 0;   /* the newest thing known: a game that closed normally */
    platform_log("jit: at the close: blocks %u/%u flushes %u/%u arena %u/%u KB, %u/%u KB", (unsigned) ji.blocks[0],
                 (unsigned) ji.blocks[1], (unsigned) ji.flushes[0], (unsigned) ji.flushes[1],
                 (unsigned) (ji.arena_used[0] >> 10), (unsigned) (ji.arena_bytes[0] >> 10),
                 (unsigned) (ji.arena_used[1] >> 10), (unsigned) (ji.arena_bytes[1] >> 10));
}

void jit_closed(void)
{
    if (!running) return;
    running = 0;
    set_state("OK", NULL);
}

void jit_on_abort(void)
{
    /* Only the JIT's own fatal error is written: it is raised by the JIT's dispatcher with the heap intact. Any other
     * abort (an uncaught bad_alloc: the heap may be what failed) writes nothing; the marker in the file says RUNNING
     * all the same. cfg's marker is the one in the file (RUNNING while a game runs with it), so it stays. */
    const char *t = nds_jit_fatal_text();
    if (!t || !t[0]) t = fatal_seen;
    if (!t[0]) return;
    snprintf(cfg.jit_fatal, sizeof cfg.jit_fatal, "%s", t);
    cfg.jit_info[0] = 0;
    config_save();   /* right after devices_abort (USB stopped), before the keypad hand-back (review-fejit 2) */
}

void jit_core_log(const char *line)
{
    platform_log("%s", line);
    if (strstr(line, " fatal: ")) snprintf(fatal_seen, sizeof fatal_seen, "%s", line);
}

/* ---- what the player reads ---- */

void jit_about_lines(char *status, size_t ns, char *d1, char *d2, size_t nd)
{
    char *d[2] = { d1, d2 };
    int k = 0;
    d1[0] = d2[0] = 0;
    if (cfg.cpu_jit) snprintf(status, ns, tested_ok ? "ON, SELF-TEST OK" : "ON, NOT TESTED YET");
    else if (cfg.jit_seen[0]) snprintf(status, ns, "OFF: A START DID NOT END");
    else if (cfg.jit_mask > 0) snprintf(status, ns, "OFF, SELF-TEST MASK %03X", (unsigned) cfg.jit_mask);
    else snprintf(status, ns, cfg.jit_mask == 0 ? "OFF, SELF-TEST OK" : "OFF");
    if (cfg.jit_fatal[0]) {
        /* the error of the last game with it (jit_opening clears it): what ended that start, so it alone, on two lines
         * (ABOUT wraps a detail that has d2 empty) */
        const char *t = cfg.jit_fatal, *f;
        char cpu[8] = "";
        if (!strncmp(t, "jit: ", 5)) t += 5;
        if ((f = strstr(t, " fatal: ")) && f - t < 6) {   /* "ARM9 fatal: what (v), next_pc p" -> "ERROR ARM9: what ..." */
            snprintf(cpu, sizeof cpu, "%.*s", (int) (f - t), t);
            t = f + 8;
        }
        snprintf(d[k++], nd, "ERROR%s%s: %s", cpu[0] ? " " : "", cpu, t);
        return;
    }
    if (cfg.jit_seen[0] && !cfg.cpu_jit) {
        if (!strncmp(cfg.jit_seen, "RUNNING ", 8)) snprintf(d[k++], nd, "NOT ENDED: %s", cfg.jit_seen + 8);
        else snprintf(d[k++], nd, "NOT ENDED: THE SELF-TEST");
    }
    /* "u9,size9,flush9,u7,size7,flush7" (strtoul, not sscanf: newlib's scanf costs the image 20 KB) */
    unsigned long v[6];
    const char *p = cfg.jit_info;
    int nv = 0;
    while (*p && nv < 6) {
        char *e;
        v[nv++] = strtoul(p, &e, 10);
        if (e == p || (*e && *e != ',')) { nv = 0; break; }
        p = *e ? e + 1 : e;
    }
    if (nv == 6 && k == 0) {
        snprintf(d[0], nd, "LAST GAME: ARM9 %lu OF %lu KB, %lu FLUSHES", v[0], v[1], v[2]);
        snprintf(d[1], nd, "ARM7 %lu OF %lu KB, %lu FLUSHES", v[3], v[4], v[5]);
    }
}
