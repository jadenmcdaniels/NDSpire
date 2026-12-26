/* sram3_probe.tns: OPT-IN, CX II only (EXP-0116). Checks on the calculator whether level 3's 13 on-chip SRAM pages
 * (0xA4023000, 0xA4027000-0xA402A000, 0xA4034000, 0xA4036000-0xA403C000: src/core/sram/sram.c) can be used. Run it
 * after sram_probe.tns has said "level2 ok". Two SRAM dumps say what they hold: the boot loader's data in some 64-byte
 * blocks, power-on noise (other bytes after every reset) in the rest, so no CRC of a whole page can be compared as
 * level 2's are. Instead, in this order, each step logged and the log closed before it runs:
 *   R   the page table and the timer (reads only)
 *   K   the blocks both dumps have alike against their CRC-32 (reads only): a page with another byte there is excluded,
 *       unless the block is text: the boot loader's console text is in 0xA4038000, and says how the calculator was woken
 *   H0  the pages copied into RAM, then the OS's own time in three parts, nothing written: its sleeps for 5 s, files
 *       written, read back and deleted, and the USB cable plugged in (the OS answers the PC); after each part every
 *       word compared with the copy: a page with one word changed is excluded
 *   W   each page left: written, read back, put back
 *   H   a pattern held in them through the same OS time (an OS write of what the page held already shows only here):
 *       first the pages with noise in them (nothing wrote those since power-on), then all of them with files and USB
 *   M3  the mover itself at level 3 (the code nds4nspire runs) on heap pages: the 64 KB entry, every page called and
 *       written through the mapping, the OS's time once more with it on, the undo
 * The last line gives the pages that passed as the mask `make tns SRAM_L3=<mask>` takes. An excluded page is never
 * written; a part that did not run (no OS sleep found, no cable) passes nothing.
 *
 * Never touches 0xA4000000-0xA4007FFF (vectors, OS clock code, MMU table), 0xA402C000-0xA402F000, 0xA4035000 (the clock
 * switch's page) or 0xA403F000: every write goes through sram.c's sram_guard (sram_test_guard). Level 1's and 2's pages
 * are written by the mover only (M3), which puts them back. The start is sram_probe's, which ran on a CX II (EXP-0056):
 * the OS's one-button message, the screen, 5 s to hold ESC, no other OS or Ndless call before the first R line. The
 * marker nds4nspire_sram3_probe_running.tns is on flash from before the first write until every byte is back.
 *
 * As a job of the autotest's server (-DSRAM_PROBE_JOB; make tns-autotest SRAM_PROBE=1, tools/sram_probe/calc_sram3.sh)
 * nobody touches the calculator: the server's start, screen and OS sleep, which ran there many times, in place of the
 * above, its watchdog fed at every sleep and log line, and the cable pulled and put back by the server's soft detach
 * while the PC lists the folder and sends files. "cable=1": by hand, as in the program. R, K, H0, W, H, M3 are the same
 * code. One run for each start of the server.
 *
 * Host build (-DSRAM_PROBE_HOST): the same steps on a stand-in (tools/sram_probe/host_checks3.sh); M3 is skipped there
 * (64-bit; tests/suites/sram_map has the mover's level 3 under qemu). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef SRAM_PROBE_HOST
#include <os.h>
#include <libndls.h>
#include "../../src/core/sram/sram.h"
#ifdef SRAM_PROBE_JOB
#include "../../src/app/dev/nspire_os.h"
#include "../../src/fe/autotest.h"
#else
#include "../../src/app/uikit.h"
#endif
#endif

#define MARKER "nds4nspire_sram3_probe_running.tns"
#define LOG    "nds4nspire_sram3_probe.txt.tns"
#define HOLD   "nds4nspire_sram3_probe_hold.tmp.tns"
#define PROBE_TITLE "NDSPIRE SRAM PROBE, LEVEL 3"
#define NPAGES3 13
static const uint32_t pg3[NPAGES3] = { 0xA4023000u, 0xA4027000u, 0xA4028000u, 0xA4029000u, 0xA402A000u, 0xA4034000u, 0xA4036000u,
                                       0xA4037000u, 0xA4038000u, 0xA4039000u, 0xA403A000u, 0xA403B000u, 0xA403C000u };
#include "l3_known.h"
#include "probe_common.h"

#ifdef SRAM_PROBE_HOST
/* (host_checks3.sh, argv[3]: "sleep", "file", "usb": the stand-in's OS changes a word of 0xA4038000 in that part of H0;
 * "hold": a word of 0xA4036000 in H's time only; "known": 0xA4028000 has another byte in a known block; "text": text in one; "nocable": the
 * cable never comes; "nousb": the controller does not read; "nowatch": no OS sleep; "watchfail": the file fails;
 * "stop": ESC held. argv[4]: a real dump to stand in for the SRAM, checked against the real table) */
static const char *host_mode = "none";
static int host_is(const char *s) { return !strcmp(host_mode, s); }
static uint32_t host_table[NPAGES3][64];
static const uint32_t (*known)[64] = (const uint32_t (*)[64]) host_table;
static int host_part, host_holding, host_plug, host_polls;
static const char *os_sleep_find(void) { return host_is("nowatch") ? "no OS sleep (host check)" : 0; }
static void os_sleep_once(void)
{
    if (!host_holding && ((host_is("sleep") && host_part == 0) || (host_is("file") && host_part == 1) || (host_is("usb") && host_part == 2)))
        fake[0x38000 + 0x120] ^= 1, host_mode = "changed";
    if (host_holding && host_is("hold")) fake[0x36000 + 0x44] = 0, fake[0x36000 + 0x45] = 0;
}
static int usb_plugged(void)   /* (the cable follows the request after 20 looks) */
{
    if (host_is("nousb")) return -1;
    if (++host_polls > 20 && !host_is("nocable")) { host_polls = 0; host_plug = !host_plug; }
    return host_plug;
}
static void screen_ask(const char *big, const char *foot) { (void) big; (void) foot; }
#else
static const uint32_t (*known)[64] = l3_known;
/* the main program's look at the CX II's USB controller (src/app/dev/nspire_os.c nspire_usb_plugged), reads only: 1 a
 * cable with a powered end, 0 none, -1 its registers do not read */
static int usb_plugged(void)
{
    uint32_t v;
    if ((W32(0xB0000000u) & 0xFFFF00FFu) != 0x01000010u) return -1;
    v = W32(0xB0000080u);
    if (!v || v == 0xFFFFFFFFu) return -1;
    return (v & 0x00330000u) == 0x00310000u ? 0 : 1;   /* the device's end, acting as one, no session, the session ended */
}
static void screen_ask(const char *big, const char *foot) { screen_draw(big, foot); }
/* the mover asks the JIT for the dynamic mapping's regions: part M3's */
static sram_region_t m3_rg;
void jit_sram_regions(void *ctx, sram_region_t *out, int *n, int max)
{
    (void) ctx;
    *n = 0;
    if (max >= 1 && m3_rg.len) out[(*n)++] = m3_rg;
}
static int marker_hook(int on) { (void) on; return 1; }   /* (the probe's own marker is on flash since step W) */
#endif

static uint32_t crc64b(const volatile uint8_t *p)
{
    uint32_t c = ~0u;
    for (int i = 0; i < 64; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & -(c & 1));
    }
    return ~c;
}

/* all of it printable, or line ends: no noise and no data of 64 bytes is */
static int block_text(const volatile uint8_t *p, char out[65])
{
    int text = 1;
    for (int i = 0; i < 64; i++) {
        int printable = p[i] >= 0x20 && p[i] < 0x7F;
        out[i] = printable ? (char) p[i] : '.';
        text &= printable || p[i] == '\r' || p[i] == '\n';
    }
    out[64] = 0;
    return text;
}

/* ---- the OS's time in three parts; each returns what went wrong, 0 = nothing ---- */
static uint32_t os_sleeps;
static void os_nap(void)
{
    os_sleep_once();
    keypad_keep_off();
#ifndef SRAM_PROBE_HOST
    cursor_off();
#endif
    os_sleeps++;
}
static const char *part_sleeps(void)
{
    static struct os_time o;
    os_time_run(&o);
    os_sleeps += o.sleeps;
    return os_time_fault(&o);
}
/* six files of 48 KB written in 4 KB pieces, read back, deleted, the OS's sleeps between */
static const char *part_files(void)
{
    static uint8_t buf[4096], back[4096];
    const char *fault = 0;
    keypad_off();
    for (int r = 0; r < 6 && !fault; r++) {
        FILE *f = fopen(hold_path, "wb");
        int ok = f != 0;
        for (int k = 0; k < 12 && ok; k++) { memset(buf, 0x30 + r + k, sizeof buf); ok = fwrite(buf, 1, sizeof buf, f) == sizeof buf; }
        if (f && fclose(f)) ok = 0;
        if (!ok) fault = "a file write failed";
        for (int i = 0; i < 20; i++) os_nap();
        if (!fault && (f = fopen(hold_path, "rb")) != 0) {
            for (int k = 0; k < 12 && ok; k++) {
                memset(buf, 0x30 + r + k, sizeof buf);
                ok = fread(back, 1, sizeof back, f) == sizeof back && !memcmp(buf, back, sizeof buf);
            }
            fclose(f);
            if (!ok) fault = "a file read back wrong";
        } else if (!fault) fault = "a file did not open";
        if (remove(hold_path) && !fault) fault = "a file delete failed";
        for (int i = 0; i < 20; i++) os_nap();
    }
    keypad_back();
    return fault;
}
/* the OS's sleeps until the cable is as wanted (or, want < 0, for the whole time), s seconds at most: 1 = it is */
static int usb_wait(int want, uint32_t s, const char *ask)
{
    uint32_t t0 = ticks(), left = ~0u;
    char foot[48];
    for (uint32_t n = 0; n < s * 100u; n++) {   /* (a sleep is about 10 ms: EXP-0056) */
        uint32_t gone = tick_hz ? (ticks() - t0) / tick_hz : n / 100u;
        if (gone >= s) break;
        if (s - gone != left) { left = s - gone; snprintf(foot, sizeof foot, "%u s left.", (unsigned) left); screen_ask(ask, foot); }
        if (want >= 0 && usb_plugged() == want) return 1;
        os_nap();
    }
    return want < 0;
}
/* the cable out if it is in, then in: the OS sees the plug and answers the PC, and 12 s more with it in */
static const char *part_usb(void)
{
    const char *fault = 0;
    int at = usb_plugged();
    if (at < 0) return "the USB controller does not read";
    keypad_off();
    logf_("   USB: the cable is %s; the request %snext", at ? "in" : "out", at ? "to unplug it and plug it in again " : "to plug it in ");
    if (at && !usb_wait(0, 60, "UNPLUG THE USB")) fault = "the USB cable was not unplugged in 60 s";
    if (!fault && !usb_wait(1, 60, "PLUG IN THE USB")) fault = "no USB cable was plugged in within 60 s";
    if (!fault) {
        logf_("   USB: plugged in; 12 s of the OS's sleeps next");
        usb_wait(-1, 12, "LEAVE IT PLUGGED");
        if (usb_plugged() != 1) fault = "the USB cable did not stay in";
    }
    keypad_back();
    return fault;
}
#ifdef SRAM_PROBE_JOB
/* the job's: twice on the bus for 20 s and off it for 3 s, by the server's soft detach; the PC, seeing the calculator come,
 * lists the folder and sends and deletes a file. On the bus: the controller's frame number moves (its 0x10C) or it was
 * given an address (0x104); both only read. cable=1: the hand's, on the bus first */
static int job_cable;
static const char *part_bus(void)
{
    const char *fault = 0;
    if (job_cable) {
        if (!autotest_bus(1)) return "the USB controller is not a device's";
        for (int i = 0; i < 300; i++) os_nap();
        return part_usb();
    }
    for (int round = 0; round < 2 && !fault; round++) {
        uint32_t events = autotest_events(), last = 0, moved = 0;
        logf_("   USB: on the bus next, 20 s");
        screen_ask("USB: ON THE BUS", "");
        if (!autotest_bus(1)) return "the USB controller is not a device's";
        for (int i = 0; i < 2000; i++) {
            uint32_t f = W32(0xB000010Cu) & 0x3FFFu;
            moved += f != last;
            last = f;
            os_nap();
        }
        logf_("   USB: frame numbers %u, address %u, the OS's events %u; off the bus next, 3 s", (unsigned) moved,
              (unsigned) (W32(0xB0000104u) & 0x7Fu), (unsigned) (autotest_events() - events));
        if (moved < 100 && !(W32(0xB0000104u) & 0x7Fu)) fault = "the USB bus did not come up";
        autotest_bus(0);
        for (int i = 0; i < 300; i++) os_nap();
    }
    return fault;
}
static const char *(*const part[3])(void) = { part_sleeps, part_files, part_bus };
#else
static const char *(*const part[3])(void) = { part_sleeps, part_files, part_usb };
#endif
static const char *const part_name[3] = { "the OS's sleeps, 5 s", "files", "USB" };
static const char *run_part(int k)
{
#ifdef SRAM_PROBE_HOST
    host_part = k;
#endif
#ifdef SRAM_PROBE_JOB
    const char *f = part[k]();
    return f ? f : naps_refused ? "the OS's sleep was refused" : 0;
#else
    return part[k]();
#endif
}

static uint32_t pattern(int n, uint32_t i) { return (i * 0x9E3779B1u) ^ pg3[n] ^ 0x5A5A5A5Au; }
static uint8_t snap[NPAGES3][4096] __attribute__((aligned(4)));   /* the pages as H0 found them */

/* H: a pattern in the pages of mask through parts 0..last; the words found changed (by page in bad[]) */
static uint32_t hold(uint32_t mask, int last, uint32_t bad[NPAGES3], const char **fault)
{
    uint32_t c, all = 0;
    c = irq_off();
    for (int n = 0; n < NPAGES3; n++) {
        volatile uint32_t *p = P(pg3[n]);
        bad[n] = 0;
        if (!(mask >> n & 1)) continue;
        if (!guard(pg3[n], 4096)) { bad[n] = 1024; continue; }
        for (uint32_t i = 0; i < 1024; i++) p[i] = pattern(n, i);
        flush_range((const void *) p, 4096);
    }
    irq_restore(c);
#ifdef SRAM_PROBE_HOST
    host_holding = 1;
#endif
    *fault = 0;
    for (int k = 0; k <= last && !*fault; k++) *fault = run_part(k);
#ifdef SRAM_PROBE_HOST
    host_holding = 0;
#endif
    c = irq_off();
    for (int n = 0; n < NPAGES3; n++) {
        volatile uint32_t *p = P(pg3[n]);
        if (!(mask >> n & 1) || !guard(pg3[n], 4096)) continue;
        flush_range((const void *) p, 4096);
        for (uint32_t i = 0; i < 1024; i++) bad[n] += p[i] != pattern(n, i);
        memcpy((void *) p, snap[n], 4096);
        flush_range((const void *) p, 4096);
        all += bad[n];
    }
    irq_restore(c);
    return all;
}

static int popcount(uint32_t m) { int n = 0; for (; m; m &= m - 1) n++; return n; }

#ifndef SRAM_PROBE_HOST
/* M3: heap pages mapped by the mover at level 3 with the pages of mask: the hot stretch's mapping 28 pages from a 64 KB
 * boundary (the one 64 KB entry, 0xA4010000-1FFFF, which no level used before, then level 1's pages and level 3's), the
 * dynamic one 20 pages in another megabyte. Page k holds a function that returns 255 + k, data, and a word written
 * through the mapping that has to be in normal memory after the undo. 1 = all right */
#define M3_A 28
#define M3_B 20
static uint32_t m3_word(uint32_t k, uint32_t i) { return (i * 0x01000193u) ^ (k * 0x9E3779B1u); }
static uint32_t m3_look(uint32_t *const page[], uint32_t npages, const char *when)
{
    uint32_t wrong = 0;
    for (uint32_t k = 0; k < npages; k++) {
        uint32_t bad = ((fn_t) (void *) page[k])(0) != 255 + k;
        for (uint32_t i = 256; i < 1020; i++) bad += page[k][i] != m3_word(k, i);
        if (bad) logf_("M3 page %u at %08x: %u wrong %s", (unsigned) k, (unsigned) (uintptr_t) page[k], (unsigned) bad, when);
        wrong += bad;
    }
    return wrong;
}
static int part_m3(uint32_t mask)
{
    static uint32_t *page[M3_A + M3_B];
    uint8_t *raw = (uint8_t *) malloc(0x10000u + M3_A * 4096u + 0x100000u + M3_B * 4096u);
    uint32_t a = ((uint32_t) (uintptr_t) raw + 0xFFFFu) & ~0xFFFFu, b = (a + M3_A * 4096u + 0xFFFFFu) & ~0xFFFFFu;
    uint32_t want = 35u + (uint32_t) popcount(mask), wrong = 0, r = 0, t1, t2, c, on;
    int ok = 0;
    if (!raw) { logf_("M3 skipped (no 1.3 MB free)"); return -1; }
    for (uint32_t k = 0; k < M3_A + M3_B; k++) {
        page[k] = (uint32_t *) (uintptr_t) (k < M3_A ? a + k * 4096u : b + (k - M3_A) * 4096u);
        make_code(page[k], 256);
        page[k][0] = 0xE2800001u + k;   /* add r0, r0, #1 + k */
        for (uint32_t i = 256; i < 1024; i++) page[k][i] = m3_word(k, i);
        clean_range(page[k], 4096);
    }
    icache_inval();
    wrong = m3_look(page, M3_A + M3_B, "before");
    sram_region_t rg = { a, M3_A * 4096u, M3_A, 1 };
    m3_rg = (sram_region_t) { b, M3_B * 4096u, M3_B, 1 };
    nds_sram = 5;
    nds_sram_l3 = mask;
    sram_set_marker(marker_hook);
    logf_("M3 map next (level 3, mask %x: %u pages; %08x and %08x)", (unsigned) mask, (unsigned) want, (unsigned) a, (unsigned) b);
    int e = sram_enable(&rg, 1), e2 = e ? -1 : sram_core_on((void *) 1);
    on = sram_pages_on();
    logf_("M3 %s", sram_state());
    if (!e && !e2 && on == want && !wrong) {
        icache_inval();
        wrong = m3_look(page, M3_A + M3_B, "through the mapping");
        c = irq_off();
        t1 = time_cold((fn_t) (void *) page[0], 64, &r);                      /* (the 64 KB entry's) */
        t2 = time_cold((fn_t) (void *) page[M3_A + M3_B - 1], 64, &r);        /* (level 3's, or not moved with a small mask) */
        irq_restore(c);
        logf_("M3 every page called and read: %u wrong; 64 cold calls: %u and %u ticks", (unsigned) wrong, (unsigned) t1, (unsigned) t2);
        for (uint32_t k = 0; k < M3_A + M3_B; k++) page[k][1023] = 0xC0DE0000u + k;
        logf_("M3 the OS's time with the mapping on next");
        const char *f = part_sleeps();
        icache_inval();
        wrong += m3_look(page, M3_A + M3_B, "after the OS's time");
        logf_("M3 after the OS's time: %u wrong%s%s", (unsigned) wrong, f ? "; " : "", f ? f : "");
        ok = !wrong && !f;
    } else logf_("M3 not as wanted: %u pages on, %u wrong", (unsigned) on, (unsigned) wrong);
    logf_("M3 undo next");
    sram_core_off();
    sram_stop();
    logf_("M3 %s", sram_state());
    icache_inval();
    wrong = m3_look(page, M3_A + M3_B, "after the undo");
    for (uint32_t k = 0; k < M3_A + M3_B && ok; k++) wrong += page[k][1023] != 0xC0DE0000u + k;
    ok = ok && !wrong && !sram_pages_on() && !strstr(sram_state(), "CHANGED") && !strstr(sram_state(), "NOT put back");
    nds_sram = 0;
    m3_rg.len = 0;
    free(raw);
    return ok;
}
#endif

#ifdef SRAM_PROBE_JOB
/* the log into the job's result; the job's exit: 0 when pages passed. show: only the log there is, from a run before */
static int job_log(int rc, long from, long most)   /* the log's bytes from "from" on, most at the most (0: all) */
{
    char t[256];
    FILE *f = fopen(log_path, "rb");
    if (!f) { printf("no log %s\n", log_path); return 2; }
    if (fseek(f, from, SEEK_SET)) from = 0;
    for (size_t n, k = 0; (n = most && most - (long) k < (long) sizeof t ? (size_t) (most - (long) k) : sizeof t) && (n = fread(t, 1, n, f)); k += n) fwrite(t, 1, n, stdout);
    fclose(f);
    return rc;
}
static int job_end(int rc) { return job_log(rc, 0, 0); }
int sram3_probe_job(const char *folder, int show, int cable, long from)
#else
int main(int argc, char **argv)
#endif
{
    static uint8_t save[4096];
    static char why[NPAGES3][56];
    uint32_t good = (1u << NPAGES3) - 1, written = 0, bad = 0;
#ifdef SRAM_PROBE_HOST
    if (argc > 1) marker_path = argv[1];
    if (argc > 2) log_path = argv[2];
    if (argc > 3) host_mode = argv[3];
    fake = (uint8_t *) calloc(1, 0x40000);
    if (!fake) return 1;
    if (argc > 4) {   /* a real dump and the real table */
        FILE *d = fopen(argv[4], "rb");
        if (!d || fread(fake, 1, 0x40000, d) != 0x40000) return 1;
        fclose(d);
        known = l3_known;
    } else {
        uint32_t x = 2463534242u;
        for (int n = 0; n < NPAGES3; n++) {
            uint8_t *p = fake + (pg3[n] - 0xA4000000u);
            for (int i = 0; i < 4096; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; p[i] = l3_known[n][i / 64] ? (uint8_t) (i / 7) : (uint8_t) (x >> 24); }
            for (int b = 0; b < 64; b++) host_table[n][b] = l3_known[n][b] ? crc64b(p + 64 * b) : 0;
        }
    }
    if (host_is("known")) fake[0x28000 + 5] ^= 0x10;
    if (host_is("text")) for (int b = 0, i = 0; b < 64 && !i; b++) if (known[8][b]) for (; i < 64; i++) fake[0x38000 + 64 * b + i] = (uint8_t) (i % 16 == 15 ? '\n' : 'A' + i % 16);
    if (host_is("watchfail")) hold_path = "/nonexistent-dir/nds4nspire_sram3_probe_hold.tmp.tns";
#elif defined(SRAM_PROBE_JOB)
    static int ran;
    snprintf(log_buf, sizeof log_buf, "%s%s", folder, LOG);
    snprintf(marker_buf, sizeof marker_buf, "%s%s", folder, MARKER);
    snprintf(hold_buf, sizeof hold_buf, "%s%s", folder, HOLD);
    log_path = log_buf; marker_path = marker_buf; hold_path = hold_buf;
    if (show) { int rc = job_log(0, from, 1000); printf("\n"); return rc; }   /* (a piece that comes whole as file names) */
    if (ran++) { printf("one run for each start of the server\n"); return 2; }
    job_cable = cable;
#else
    if (!is_cx2) { show_msgbox("ndspire sram probe", "This needs a TI-Nspire CX II."); return 0; }
    if (argc > 0 && argv[0] && strrchr(argv[0], '/')) {   /* (its files beside the probe) */
        int d = (int) (strrchr(argv[0], '/') - argv[0]);
        snprintf(log_buf, sizeof log_buf, "%.*s/%s", d, argv[0], LOG);
        snprintf(marker_buf, sizeof marker_buf, "%.*s/%s", d, argv[0], MARKER);
        snprintf(hold_buf, sizeof hold_buf, "%.*s/%s", d, argv[0], HOLD);
        log_path = log_buf; marker_path = marker_buf; hold_path = hold_buf;
    }
#endif
    FILE *m = fopen(marker_path, "rb");
    if (m) {
        fclose(m);
        logf_("status previous_run_did_not_end_nothing_touched (the line before this one names the step it froze in)");
#ifdef SRAM_PROBE_JOB
        return job_end(3);
#elif !defined(SRAM_PROBE_HOST)
        show_msgbox("ndspire sram probe", "A previous run did not end (the calculator froze). Nothing was touched. "
                    "Send nds4nspire_sram3_probe.txt.tns to the PC; delete the marker file to try again.");
#endif
        return 0;
    }
    remove(log_path);
    logf_("nds4nspire sram probe, level 3's 13 pages (src/core/sram/sram.c)");
#ifdef SRAM_PROBE_JOB
    logf_("start: a job of the autotest's server, the cable %s", cable ? "by hand" : "by the soft detach");
#else
    logf_("start: the OS's one-button message next");
#ifndef SRAM_PROBE_HOST
    show_msgbox("ndspire sram probe", "An opt-in check of 13 more on-chip memory pages, 1 to 2 minutes. Back up your "
                "documents first. Have a USB cable to a PC at hand, not plugged in: the screen says when. Don't press "
                "keys while it works. OK starts it. To stop: hold ESC after pressing OK.");
#else
    host_esc = host_is("stop");
#endif
    logf_("start: OK; the OS's pointer parked and lcd_init next");
    if (!screen_start()) {
        logf_("status stopped_at_the_start_nothing_written (lcd_init failed)");
        screen_end();
        return 0;
    }
    logf_("start: screen drawn; 5 s to hold ESC next");
    if (countdown_stop()) {
        logf_("status stopped_at_the_start_nothing_written (ESC held)");
        screen_end();
        return 0;
    }
    logf_("start: no ESC, going on");
#endif
    nlines = 0;
    screen_line("R: the page table (reads only)");
#ifndef SRAM_PROBE_HOST
    {
        const volatile uint32_t *t = (const volatile uint32_t *) ttb();
        uint32_t tables = 0;
        logf_("R ttb %08x sram_entry %08x", (unsigned) ttb(), (unsigned) t[0xA40]);
        for (uint32_t i = 0; i < 4096; i++) {
            uint32_t e = t[i], b = e & ((e & 3) == 1 ? 0xFFFFFC00u : 0xFFFFF000u);
            if (((e & 3) == 1 || (e & 3) == 3) && b >= 0xA4000000u && b < 0xA4040000u) {
                logf_("R entry %03x has a table in the SRAM at %08x", (unsigned) i, (unsigned) b);
                tables++;
            }
        }
        if (ttb() != 0xA4004000u || (t[0xA40] & 0xFFF00003u) != 0xA4000002u || !((t[0xA40] >> 10) & 3) || tables) {
            logf_("status not_as_expected_nothing_written");
#ifdef SRAM_PROBE_JOB
            return job_end(1);
#else
            screen_line("Not as expected: nothing written.");
            screen_wait_end("NOT AS EXPECTED");
            screen_end();
            return 0;
#endif
        }
    }
    timer_start();
    last_raw = T1(0x04);
    if (timer_mode) {
        uint32_t loops = 4000000u, a = ticks(), b;
        __asm__ volatile ("1: subs %0, %0, #1\n\tbne 1b" : "+r" (loops) : : "cc");
        b = ticks();
        tick_hz = (b - a) / 16u * cpu_mhz();
        if (tick_hz < 1000u || tick_hz > 100000000u) tick_hz = 0;
    }
    logf_("R timer %s (control %08x, %u Hz by the CPU's clock at %u MHz)", timer_name(), (unsigned) saved_control,
          (unsigned) tick_hz, (unsigned) cpu_mhz());
#endif

    /* K: the known blocks */
    screen_line("K: the known blocks, read only");
    uint32_t noise = 0;   /* the pages with blocks nothing wrote since power-on */
    for (int n = 0; n < NPAGES3; n++) {
        const volatile uint8_t *p = (const volatile uint8_t *) P(pg3[n]);
        int nk = 0, differ = 0, first = -1;
        flush_range((const void *) p, 4096);
        for (int b = 0; b < 64; b++)
            if (known[n][b]) {
                char t[65];
                if (crc64b(p + 64 * b) == known[n][b]) nk++;
                else if (pg3[n] == 0xA4038000u && block_text(p + 64 * b, t))
                    logf_("K %08x: +%03x is other text of the boot loader's: \"%s\"", (unsigned) pg3[n], b * 64, t);
                else { nk++; if (!differ++) first = b; }
            }
        if (nk < 62) noise |= 1u << n;
        if (differ) { good &= ~(1u << n); snprintf(why[n], sizeof why[n], "K: %d known blocks differ", differ); }
        logf_("K %08x: %d of %d known blocks as in the dumps", (unsigned) pg3[n], nk - differ, nk);
        if (differ) logf_("K %08x: the first other block at +%03x: EXCLUDED", (unsigned) pg3[n], (unsigned) first * 64);
    }

    /* H0: nothing written */
    int h0ok = -1, hok = -1, mok = -1, wok = -1;
    const char *nos = os_sleep_find(), *fault = 0;
    for (int n = 0; n < NPAGES3; n++) memcpy(snap[n], (const void *) P(pg3[n]), 4096);
    if (nos) { fault = nos; logf_("H0 not run: %s", nos); }
    for (int k = 0; k < 3 && !fault; k++) {
        char t[48];
        snprintf(t, sizeof t, "H0: watching 13 pages: %s", k == 0 ? "sleeps" : part_name[k]);
        screen_line(t);
        logf_("H0 %s next (nothing written)", part_name[k]);
        os_sleeps = 0;
        fault = run_part(k);
        for (int n = 0; n < NPAGES3; n++) {
            volatile uint32_t *p = P(pg3[n]);
            uint32_t ch = 0, first = 0, now_ = 0, was = 0;
            flush_range((const void *) p, 4096);
            for (uint32_t i = 0; i < 1024; i++) {
                uint32_t v = p[i], w = ((const uint32_t *) (const void *) snap[n])[i];
                if (v != w && !ch++) { first = i * 4; now_ = v; was = w; }
            }
            if (!ch) continue;
            logf_("H0 %08x: %u words CHANGED BY THE OS (the first at +%03x: %08x, was %08x): EXCLUDED", (unsigned) pg3[n],
                  (unsigned) ch, (unsigned) first, (unsigned) now_, (unsigned) was);
            if (good >> n & 1) snprintf(why[n], sizeof why[n], "H0: %u words changed (%s)", (unsigned) ch, k ? part_name[k] : "sleeps");
            good &= ~(1u << n);
        }
        logf_("H0 %s: %s%s (%u OS sleeps)", part_name[k], fault ? "FAILED: " : "done", fault ? fault : "", (unsigned) os_sleeps);
    }
    if (!nos) h0ok = !fault;
    if (h0ok != 1) { good = 0; logf_("H0: the watch did not %s: no page is written", nos ? "run" : "finish"); }
    else logf_("H0: %d of 13 pages unchanged and as known (mask %x)", popcount(good), (unsigned) good);

    if (good) {
        m = fopen(marker_path, "wb");   /* closed on flash before the first SRAM write */
        if (!m) { logf_("cannot write the marker: nothing written"); fault = "the marker file could not be written"; good = 0; }
        else {
            fputs("nds4nspire level 3 sram probe running: if this file is here at start, the last run froze\n", m);
            fclose(m);
        }
    }
    if (good) {
        /* W */
        uint32_t held = 0, b1[NPAGES3], left = good;
        wok = 1;
        screen_line("W: writing the pages, each put back");
        for (int n = 0; n < NPAGES3 && wok; n++) {
            if (!(good >> n & 1)) { logf_("W %08x skipped (excluded)", (unsigned) pg3[n]); continue; }
            logf_("W %08x next", (unsigned) pg3[n]);
            written |= 1u << n;
            int r = page_test(pg3[n], save, &bad);
            logf_("W %08x %s (%u words wrong)", (unsigned) pg3[n], r == 0 ? "ok" : r < 0 ? "REFUSED" : "WRONG", (unsigned) bad);
            wok = r == 0;
        }
        /* H */
        for (int step = 0; step < 2 && wok && !fault; step++) {
            uint32_t mask = step ? good : good & noise;
            if (!mask) continue;
            screen_line(step ? "H: holding all: sleeps, files, USB" : "H: holding the pages with noise");
            logf_("H hold next: mask %x, %s", (unsigned) mask, step ? "the OS's sleeps, files and USB" : "the OS's sleeps");
            os_sleeps = 0;
            held = hold(mask, step ? 2 : 0, b1, &fault);
            for (int n = 0; n < NPAGES3; n++)
                if (b1[n]) {
                    logf_("H %08x: %u words CHANGED: EXCLUDED", (unsigned) pg3[n], (unsigned) b1[n]);
                    snprintf(why[n], sizeof why[n], "H: %u words changed", (unsigned) b1[n]);
                    left &= ~(1u << n);
                }
            logf_("H hold: %s%s (%u words changed in %d pages; %u OS sleeps)", fault ? "FAILED: " : held ? "CHANGED" : "ok",
                  fault ? fault : "", (unsigned) held, popcount(mask), (unsigned) os_sleeps);
            good = left;
        }
        if (wok) hok = !fault;
        if (hok != 1) good = 0;
#ifndef SRAM_PROBE_HOST
        if (good) {
            uint32_t s0 = 0, s1 = 0;
            for (int k = 0; k < SRAM_PAGES; k++) s0 = s0 * 31u + sum4k(P(sram_test_page(k)));
            screen_line("M3: the mover at level 3");
            mok = part_m3(good);
            for (int k = 0; k < SRAM_PAGES; k++) s1 = s1 * 31u + sum4k(P(sram_test_page(k)));
            logf_("M3 %s; level 1's and 2's pages %s", mok > 0 ? "ok" : mok < 0 ? "not run" : "FAILED", s0 == s1 ? "as before" : "DIFFER");
            if (s0 != s1) mok = 0;
        }
#else
        if (good) logf_("M3 not in the host build");
#endif
    }
#ifndef SRAM_PROBE_HOST
    timer_stop();
    int run = good && mok == 1;
#else
    int run = good != 0;
#endif
    int same = 1;
    for (int n = 0; n < NPAGES3; n++) {   /* (a page K or H0 excluded was never written: what is there is the OS's) */
        if (!(written >> n & 1)) continue;
        flush_range((const void *) P(pg3[n]), 4096);
        same &= !memcmp((const void *) P(pg3[n]), snap[n], 4096);
    }
    if (wok >= 0) logf_("restore: the pages written %s", same ? "hold their bytes from before the run" : "DIFFER from before the run");
    remove(marker_path);   /* only after every byte is back */
    for (int n = 0; n < NPAGES3; n++) if (why[n][0]) logf_("page %08x no (%s)", (unsigned) pg3[n], why[n]);
    if (!same) run = 0;
    if (!run) good = 0;
    logf_("level3 %s: %d of 13 pages passed%s%s%s; watch %s write %s hold %s mover %s", good ? "ok" : "no", popcount(good),
          fault ? " (" : "", fault ? fault : "", fault ? ")" : "", h0ok < 0 ? "not_run" : h0ok ? "ok" : "FAILED",
          wok < 0 ? "not_run" : wok ? "ok" : "FAILED", hok < 0 ? "not_run" : hok ? "ok" : "FAILED",
          mok < 0 ? "not_run" : mok ? "ok" : "FAILED");
    logf_("mask: SRAM_L3=%x", (unsigned) good);
#ifdef SRAM_PROBE_JOB
    return job_end(good ? 0 : 1);
#else
    {
        char t[48];
        snprintf(t, sizeof t, "Level 3: %d of 13 pages, mask %x", popcount(good), (unsigned) good);
        screen_line(t);
        if (fault) { snprintf(t, sizeof t, "%.44s", fault); screen_line(t); }
        screen_line("Send nds4nspire_sram3_probe.txt.tns");
        screen_line("(beside this program) to the PC.");
        screen_wait_end(good == (1u << NPAGES3) - 1 ? "ALL 13 PASSED" : good ? "SOME PASSED" : "NONE PASSED");
        screen_end();
    }
#ifdef SRAM_PROBE_HOST
    free(fake);
#endif
    return 0;
#endif
}
