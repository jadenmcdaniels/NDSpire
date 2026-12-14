/* The device log: nds4nspire's one diagnostics file, DEV_LOG_FILE in the files folder (the aim is as few files
 * on the calculator as possible). After PocketSNES frontend/dev/dev_log.c (a 12 KB ring of gpSP's link log lines,
 * f166d34), much smaller: lines go into a RAM ring (never a file write when they are made: a write while the
 * adapter streams stalls the USB callbacks 100-290 ms, gpSP R11t), and the new ones are appended to the file only
 * (1) when a menu opens and the USB tree is quiet (dev_quiet.h), (2) by the exit's hand-back (nspire_exit.c calls
 * nspire_link_exit_close with the exit marker's lines, after every USB shutdown) and (3) the line after the
 * hand-back. Each run starts with a header line; the file is started anew when it passes DEV_LOG_MAX. The menu's
 * "USB log" page shows the ring (devices_log_line). */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "dev_compat.h"
#include "dev_quiet.h"
#include "platform.h"

#define DEV_LOG_FILE  "nds4nspire_usb.txt.tns"
#define DEV_LOG_MAX   65536
#define LINES 96
#define LINE_LEN 120

static char ring[LINES][LINE_LEN];
static unsigned n_lines, n_written, run_header;
static int want_flush;

void nspire_link_log(const char *fmt, ...)
{
    va_list ap;
    char *l = ring[n_lines % LINES];
    int k = snprintf(l, LINE_LEN, "%7u ", (unsigned) (nspire_ticks() / 33));   /* ~ms */
    va_start(ap, fmt);
    vsnprintf(l + k, LINE_LEN - (size_t) k, fmt, ap);
    va_end(ap);
    n_lines++;
    platform_log("devlog: %s", l + k);
}

int nspire_link_log_started(void) { return n_lines != 0; }
void nspire_link_log_request_flush(void) { want_flush = 1; }
int dev_log_has_lines(void) { return n_lines != n_written; }

const char *dev_log_last_line(unsigned n)
{
    if (n >= n_lines || n >= LINES) return NULL;
    return ring[(n_lines - 1 - n) % LINES];
}

static void write_new(const char *extra)
{
    char path[600];
    struct { long size; } s = { 0 };
    FILE *f;
    nspire_save_file(path, sizeof path, DEV_LOG_FILE);
    f = fopen(path, "r");
    if (f) {
        fseek(f, 0, SEEK_END);
        s.size = ftell(f);
        fclose(f);
    }
    dev_quiet_note_write();
    f = fopen(path, s.size > DEV_LOG_MAX ? "w" : "a");
    if (!f) return;
    if (!run_header) {
        run_header = 1;
        fprintf(f, "---- nds4nspire run (device log; build %s %s)\n", __DATE__, __TIME__);
    }
    if (n_lines - n_written > LINES) {
        fprintf(f, "(%u lines lost from the ring)\n", n_lines - n_written - LINES);
        n_written = n_lines - LINES;
    }
    for (; n_written < n_lines; n_written++) fprintf(f, "%s\n", ring[n_written % LINES]);
    if (extra) fprintf(f, "%s\n", extra);
    fclose(f);
    want_flush = 0;
}

/* A menu opened (app.c) or the exit's timeout path: the new lines out, if the tree is quiet. */
void nspire_link_log_flush(void)
{
    if ((n_lines != n_written || want_flush) && dev_quiet_for_writes()) write_new(NULL);
}

void nspire_link_exit_close(const char *lines)
{
    char head[64];
    snprintf(head, sizeof head, "exit: clean at %u s", (unsigned) nspire_rtc_seconds());
    nspire_link_log("%s", head);
    write_new(lines);
}

void nspire_link_exit_after(const char *line) { write_new(line); }

/* devices_abort: the log out now, whatever the tree (an abort's only file call) */
void dev_log_write_now(const char *extra) { write_new(extra); }
