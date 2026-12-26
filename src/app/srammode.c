/* ON-CHIP MEMORY: the setting, the crash marker and the status lines (srammode.h). The marker protocol is gpSP r19's
 * (nspire_sram.c marker_write / marker_found / nspire_sram_start, nspire_host_main.c:1636-1639 and :913-915); the
 * settings-write rules are jitmode.c's (direct at the start, before USB; later through the USB-quiet wait, an optional
 * write skipped when the USB tree stays busy, a must write going ahead after the wait). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "srammode.h"
#include "config.h"
#include "jitmode.h"     /* app_settings_now */
#include "platform.h"
#include "proflog.h"
#include "dev_quiet.h"
#include "../core/sram/sram.h"

static int booting;          /* in sram_mode_boot: no USB yet, files written directly */
static const char *notice_title, *notice_text;
static int seen_changed;     /* this run turned it off after a page was found changed */

static int quiet_try_default(void) { return dev_quiet_wait_skip(QW_SETTINGS); }
int (*sram_mode_quiet_try)(void) = quiet_try_default;

static void marker_path(char *p, size_t n) { snprintf(p, n, "%s/%s", platform_files_dir(), SRAM_MARKER_FILE); }

/* The marker (gpSP's marker_write): written and closed before the first SRAM write; 1 only when fclose said it is on
 * flash. Removed when all is back. Not a .tns (gpSP fast17: the OS's file list never shows it). */
static int marker(int on)
{
    char path[600];
    marker_path(path, sizeof path);
    if (on) {
        if (!booting && !sram_mode_quiet_try()) {
            platform_log("sram: the USB tree stayed busy: the marker not written, nothing moved");
            return 0;
        }
        if (!booting) dev_quiet_note_write();
        FILE *f = fopen(path, "w");
        int ok = 0;
        if (f) {
            ok = fprintf(f, "ndspire runs its hot code from the on-chip SRAM. If this file is here when ndspire "
                            "starts, that run didn't end: ON-CHIP MEMORY is turned off.\nstarted at clock %lu s\n",
                         (unsigned long) platform_time()) >= 0;
            if (fclose(f) != 0) ok = 0;
        }
        if (!booting) dev_quiet_done(QW_SETTINGS);
        platform_log("sram: the marker %s", ok ? "written" : "could not be written");
        return ok;
    }
    if (!booting) { dev_quiet_wait(QW_SETTINGS); dev_quiet_note_write(); }   /* (a must write: the marker must not stay) */
    remove(path);
    if (!booting) dev_quiet_done(QW_SETTINGS);
    platform_log("sram: the marker removed");
    return 1;
}

static int marker_found(void)
{
    char path[600];
    marker_path(path, sizeof path);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    fclose(f);
    return 1;
}

static const char *log_line(void)
{
    static char t[360];
    /* (the hot stretch's and the open game's arena's pages apart: an arena whose mapping was refused shows as 0) */
    snprintf(t, sizeof t, "on-chip memory: setting %s, %u pages moved (hot stretch %u, arena %u); %s", sram_mode_value(),
             (unsigned) sram_pages_on(), (unsigned) (sram_pages_on() - sram_pages_arena()), (unsigned) sram_pages_arena(),
             sram_state());
    return t;
}

/* the settings' value (0 Off, 1 On, 2 Test, 3 On 2, 4 Test 2) as the core's switch (sram.h: 0, 1, 3 TEST, 2 level 2,
 * 4 TEST 2). EXP-0116: in a build that has level 3's pages (make tns SRAM_L3=MASK) On 2 asks for level 3 (5); refused, the
 * mover goes down to level 2 by itself */
static int core_value(int v) { return v == 2 ? 3 : v == 3 ? (sram_has_level3() ? 5 : 2) : v; }

void sram_mode_boot(int esc_held)
{
    int changed = 0, found = 0;   /* found: this start switched it off, or found it off with a reason (below) */
    booting = 1;
    notice_title = notice_text = NULL;
    seen_changed = 0;
    sram_set_marker(marker);
    proflog_header_hook = log_line;
    platform_log("sram: at the start: setting %d seen \"%s\" esc %d", cfg.sram, cfg.sram_seen, esc_held);
    /* gpSP's start: a mapping a run left (the program died, the OS lived) is undone first. This runs at every start,
     * with the setting Off too (TESTING section 6). The notice says which (review-sram1 S2-6): a mapping still on
     * (sram_boot 4), one of ours undone (1), gpSP's undone (2: gpSP's own run died; our setting stays as it is), the
     * marker of a run of ours that did not end; and whether the setting was already Off. */
    int b = sram_boot(), was_on = cfg.sram != 0;
    if (b) platform_log("sram: %s", sram_state());
    if (b & 5) {
        snprintf(cfg.sram_seen, sizeof cfg.sram_seen, "%s", b & 4 ? "LEFT" : "UNDONE");
        if (cfg.sram) changed = 1;
        cfg.sram = 0;
        found = 1;
        notice_title = was_on ? "On-chip memory was switched off" : "On-chip memory (already Off)";
        /* fe/trim: no tile: it is on again at the next start that finds nothing (a mapping still left: off again) */
        notice_text = b & 4 ? "A run that did not end left its memory mapping on. Reset the calculator: it stays off until then."
                    : was_on ? "A run with it did not end; what it had moved was put back. Off for this start only."
                             : "A run with it did not end; what it had moved was put back.";
    } else if (b & 2) {
        notice_title = "gpSP's on-chip memory mapping was undone";
        notice_text = "gpSP's last run did not end; what it had moved was put back, as gpSP's own start does.";
    }
    if (marker_found()) {
        char path[600];
        marker_path(path, sizeof path);
        remove(path);   /* (not a .tns: nothing for the OS's list) */
        /* (Off with a reason kept: the marker was left on purpose (a page found changed) or was told already) */
        int told = !was_on && cfg.sram_seen[0];
        if (!(b & 5) && !cfg.sram_seen[0]) snprintf(cfg.sram_seen, sizeof cfg.sram_seen, "NOT ENDED");
        platform_log("sram: the marker was there: the last run with it did not end");
        if (cfg.sram) {
            cfg.sram = 0;
            changed = 1;
        }
        found = 1;
        if (!(b & 5) && !told) {   /* (gpSP's notice, if any, gives way: ours is the one that turns something off) */
            notice_title = was_on ? "On-chip memory was switched off" : "On-chip memory (already Off)";
            notice_text = was_on ? "The last start with it did not end. Off for this start only."
                                 : "The last start with it did not end.";
        }
    }
    if (esc_held) {
        if (cfg.sram) {
            changed = 1;
            notice_title = "On-chip memory was switched off: ESC was held.";
            notice_text = "Off for this start only.";
        }
        cfg.sram = 0;
        found = 1;
    }
    if (changed && !config_save()) {
        notice_text = "The settings could not be written: off for this start only.";
        platform_log("sram: the switch-off could not be written");
    }
    /* fe/trim (2026-12-13: the on-chip memory and JIT settings were never turned off, so their switches are gone): no
     * tile, so On 2 at every start that found nothing above: a block's 0 (an older build's Off, or the start after a
     * crash, which switched it off for itself just above) or 1 (an older build's On) is On 2 now, written at once (as
     * the tile's change was, so a crash in this run finds was_on at the next start and says so). Everything above is
     * as before fe/trim: what a start finds turns it off for that start. 2 and 4 (Test, Test 2: the speed test's
     * TLB-only measurement) are kept as hidden values: no tile sets them, a settings block can */
    if (!found && cfg.sram != 2 && cfg.sram != 3 && cfg.sram != 4) {
        platform_log("sram: On 2 at the start (no switch since fe/trim; the settings said %d)", cfg.sram);
        cfg.sram = 3;
        cfg.sram_seen[0] = 0;   /* (as the tile did: on again, the old reason gone) */
        if (!config_save()) platform_log("sram: On 2 could not be written: on for this start all the same");
    }
    /* gpSP's sram_enable at the start: the hot code mapped now, left until the quit */
    nds_sram = core_value(cfg.sram);
    if (cfg.sram) {
        sram_start();
        platform_log("sram: %s", sram_state());
    }
    booting = 0;
}

const char *sram_mode_boot_notice(const char **text)
{
    const char *t = notice_title;
    *text = notice_text;
    notice_title = notice_text = NULL;
    return t;
}

void sram_mode_before_open(void) { nds_sram = core_value(cfg.sram); }

void sram_mode_after(const char *when)
{
    platform_log("sram: after %s: %s", when, sram_state());
    if (sram_was_changed() && !seen_changed) {
        /* review-sram1 finding 1: a page was found changed: off for the rest of the run (the core refuses too), the
         * setting off and saved, the marker left for the next start */
        seen_changed = 1;
        cfg.sram = 0;
        nds_sram = 0;
        snprintf(cfg.sram_seen, sizeof cfg.sram_seen, "CHANGED");
        app_settings_now();
    }
}

void sram_mode_quit(void)
{
    if (!sram_active()) return;
    sram_quit();
    platform_log("sram: at the quit: %s", sram_state());
}

void sram_mode_abort(void) { sram_abort(); }

const char *sram_mode_value(void)
{
    return cfg.sram == 4 ? "Test 2" : cfg.sram == 3 ? "On 2" : cfg.sram == 2 ? "Test" : cfg.sram ? "On" : "Off";
}

void sram_mode_about_line(char *out, size_t n)
{
    if (sram_active() && cfg.sram == 2) snprintf(out, n, "TEST, TABLES ONLY");
    else if (sram_active() && cfg.sram == 4) snprintf(out, n, sram_level() == 2 ? "TEST 2, TABLES ONLY" : "TEST (TEST 2 REFUSED)");
    else if (sram_active() && sram_level() == 3) snprintf(out, n, "ON 3, %u PAGES", (unsigned) sram_pages_on());
    else if (sram_active() && sram_level() == 2) snprintf(out, n, nds_sram == 5 ? "ON 2 (3 REFUSED), %u PAGES" : "ON 2, %u PAGES",
                                                          (unsigned) sram_pages_on());
    else if (sram_active() && cfg.sram == 3) snprintf(out, n, "ON (ON 2 REFUSED), %u PAGES", (unsigned) sram_pages_on());
    else if (sram_active()) snprintf(out, n, "ON, %u PAGES", (unsigned) sram_pages_on());
    else if (cfg.sram) snprintf(out, n, strstr(sram_state(), "not a 32-bit") ? "ON, NOT ON THIS MACHINE" : "ON, NOT MAPPED");
    else if (!strcmp(cfg.sram_seen, "CHANGED")) snprintf(out, n, "OFF: CHANGED IN A RUN");
    else if (!strcmp(cfg.sram_seen, "LEFT")) snprintf(out, n, "OFF: RESET FIRST");
    else if (cfg.sram_seen[0]) snprintf(out, n, "OFF: A START DID NOT END");
    else snprintf(out, n, "OFF");
}

const char *sram_mode_log_line(void) { return log_line(); }
