/* sram_probe.tns: OPT-IN, CX II only. Checks on the calculator, in one short run, that the on-chip SRAM pages
 * level 1 of M7 uses (src/core/sram/sram.c: 0xA4030000-33FFF, 0xA4024000-26FFF, 0xA403D000-3EFFF and the table page
 * 0xA402B000, the pages nothing had written in two CX II SRAM dumps; gpSP r19 uses the same) can be saved, written,
 * read back, executed from and put back, and that the mover itself (sram.c, the same code nds4nspire runs) maps a page
 * of this program onto one of them and back. handoff-2026-11-09/sram/RESEARCH.txt section 8 is the plan this follows
 * (parts R, W, X, M; H, holding the pages while the OS runs for a minute, is left to nds4nspire's own first runs).
 * Level 2 (0xA4008000-0xA4021FFF and its table page 0xA4022000, the boot loader's bytes): part L reads their CRC-32
 * against the dumps' (read only); H0 (review-sram1 N1) classifies each of the 27 and watches them, writing nothing,
 * while the OS runs exactly as in H, and excludes a page the OS changed or whose content nobody accounts for; W writes
 * and reads back each page not excluded (only pages exactly as in the dumps, and none at all when the watch did not run
 * or pass: review-sram1 P1), H holds a pattern in them for 5 s while the OS runs (interrupts on, the OS's
 * keypad line off: N2) and compares, and M2 has the mover map at level 2 with tables in the second table page, only
 * when level 2's plan needs no excluded page. The last line says which pages level 2 may use and why not (N3).
 *
 * Never touches 0xA4000000-0xA4007FFF (vectors, OS clock code, MMU table), 0xA4035000 (the clock switch's page),
 * 0xA403F000 (the top page) or any page outside the list: every write goes through sram.c's sram_guard
 * (sram_test_guard). Page tables: only through sram.c's mover in part M.
 *
 * The log nds4nspire_sram_probe.txt.tns is opened, appended and CLOSED before every step that could freeze, so the
 * last line on flash names the step a freeze happened in. The marker nds4nspire_sram_probe_running.tns is written
 * before the first SRAM write and removed after the last byte is back; if it is there at start, a run froze: the probe
 * touches nothing and says which step the log ends with. Interrupts (IRQ and FIQ) are off around every SRAM write.
 *
 * Host build (-DSRAM_PROBE_HOST): the same steps on a malloc'd stand-in with a fake clock; parts X and M are skipped
 * (64-bit host; the mover is tested by tests/suites/sram_map under qemu). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef SRAM_PROBE_HOST
#include <os.h>
#include <libndls.h>
#include "../../src/core/sram/sram.h"
#include "../../src/app/uikit.h"
#endif

#define MARKER "nds4nspire_sram_probe_running.tns"
#define LOG    "nds4nspire_sram_probe.txt.tns"
#define HOLD   "nds4nspire_sram_probe_hold.tmp.tns"
#define PROBE_TITLE "NDSPIRE SRAM PROBE"
#define NPAGES1 10
#define NPAGES2 27
#define NPAGES (NPAGES1 + NPAGES2)
static uint32_t page_pa[NPAGES] = { 0xA402B000u, 0xA4030000u, 0xA4031000u, 0xA4032000u, 0xA4033000u,
                                    0xA4024000u, 0xA4025000u, 0xA4026000u, 0xA403D000u, 0xA403E000u };   /* (+ level 2's) */
/* level 2's pages as the boot loader leaves them (sram.c l2_crc_dumps: zlib's CRC-32 of 0xA4008000 + n x 4 KB) */
static const uint32_t l2_crc[NPAGES2] = {
    0x90e553c2u, 0xadf255f1u, 0x08b68ba4u, 0x759984d8u, 0x1d280356u, 0xb91d8da8u, 0x5b28c57bu, 0xd97ce95bu,
    0x12aa274bu, 0x881b2a31u, 0x78778ddeu, 0x1612edbdu, 0x9b2f84b9u, 0x032100bbu, 0xc6074b1au, 0x38b16ad6u,
    0x94a1dcecu, 0x1e61b117u, 0x9784e60bu, 0x24025774u, 0x318197cbu, 0xfdfd3980u, 0x166934e7u, 0xe77f2463u,
    0x98d56685u, 0x27b0fddfu, 0xa963fddau };
#include "probe_common.h"

#ifdef SRAM_PROBE_HOST
/* (host checks of H0 and H, argv[3]: the stand-in's level 2 pages hold the boot loader's kind of bytes, text, and are
 * the dumps (L passes) unless argv[4] is "undumped"; then "blank" zeroes 0xA4014000 and "fill" puts noise into
 * 0xA4009000 after the dumps' CRCs were taken, "text" puts other text into 0xA4015000, "os" has the stand-in OS change
 * a word of 0xA4012000 in H0's time and "osh" in H's only, "nowatch" finds no OS sleep, "watchfail" has H0's file
 * write fail, "stop" holds ESC in the start's countdown) */
enum { HM_NONE, HM_TEXT, HM_FILL, HM_OS, HM_OSH, HM_BLANK, HM_NOWATCH, HM_WATCHFAIL, HM_STOP };
static int host_mode, host_dumped = 1;
static uint32_t host_crc[NPAGES2];
static uint32_t dump_crc(int n) { return host_dumped ? host_crc[n] : l2_crc[n]; }
static const char *os_sleep_find(void) { return host_mode == HM_NOWATCH ? "no OS sleep (host check)" : 0; }
static uint32_t host_sleeps;   /* ("osh": the change in H's time only, after H0's 3,000 sleeps) */
static void os_sleep_once(void) { if (host_mode == HM_OS || (host_mode == HM_OSH && ++host_sleeps > 3000)) fake[0x12000 + 64]++; }
#else
static uint32_t dump_crc(int n) { return l2_crc[n]; }
/* sram.c's sram_core_on asks the JIT for regions: the probe's part M2 gives its own (level 2: max 2) */
static sram_region_t m2_rg[3];
static int m2_n;
void jit_sram_regions(void *ctx, sram_region_t *out, int *n, int max)
{
    (void) ctx;
    *n = 0;
    for (int k = 0; k < m2_n && max >= 2; k++) out[(*n)++] = m2_rg[k];
}
static int marker_hook(int on) { (void) on; return 1; }   /* (the probe's own marker is on flash since step W) */
#endif

/* H0 (review-sram1 N1): each of level 2's pages by what it holds. boot: as in the two dumps (the boot loader's code and
 * data, RESEARCH 2.3; written again at every boot, read by nobody after it as far as the dumps, the OS's USB code and
 * Ndless show), blank: one byte value throughout, fill: no byte value more than 64 times and at least 240 of them (the
 * power-on pattern, or compressed or encrypted data), STRUCTURED: anything else. Only boot pages are written
 * (review-sram1 P1): blank is also what zeroed live data looks like, fill also what packed data looks like, so neither
 * says who owns the page; the mover never uses a page that is not as in the dumps either. */
enum { PG_BOOT, PG_BLANK, PG_FILL, PG_STRUCT };
static const char *const pg_name[4] = { "boot (as in the dumps)", "blank", "fill (never written)", "STRUCTURED (unknown content)" };
static int page_class(const volatile uint8_t *p, uint32_t crc, uint32_t dump_crc)
{
    static uint16_t hist[256];
    uint32_t distinct = 0, most = 0;
    if (crc == dump_crc) return PG_BOOT;
    memset(hist, 0, sizeof hist);
    for (uint32_t i = 0; i < 4096; i++) hist[p[i]]++;
    for (int b = 0; b < 256; b++) { distinct += hist[b] != 0; if (hist[b] > most) most = hist[b]; }
    return most == 4096 ? PG_BLANK : distinct >= 240 && most <= 64 ? PG_FILL : PG_STRUCT;
}

int main(int argc, char **argv)
{
    static uint8_t save[4096];
    uint32_t bad = 0, sums_before[NPAGES], sums_after[NPAGES];
#ifdef SRAM_PROBE_HOST
    if (argc > 1) marker_path = argv[1];
    if (argc > 2) log_path = argv[2];
    fake = (uint8_t *) calloc(1, 0x40000);
    if (!fake) return 1;
    {
        static const char *const names[] = { "none", "text", "fill", "os", "osh", "blank", "nowatch", "watchfail", "stop" };
        for (int k = 0; argc > 3 && k < 9; k++) if (!strcmp(argv[3], names[k])) host_mode = k;
        host_dumped = !(argc > 4 && !strcmp(argv[4], "undumped"));
        for (int i = 0; i < 27 * 4096; i++) fake[0x8000 + i] = (uint8_t) "mf-data{validated} launching <%s> image "[i % 40];
        for (int n = 0; n < NPAGES2; n++) host_crc[n] = crc4k(fake + 0x8000 + 0x1000u * n);
    }
    if (host_mode == HM_TEXT)
        for (int i = 0; i < 4096; i++) fake[0x15000 + i] = (uint8_t) "some other structured text "[i % 27];
    if (host_mode == HM_FILL) {
        uint32_t x = 2463534242u;
        for (int i = 0; i < 4096; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; fake[0x9000 + i] = (uint8_t) (x >> 24); }
    }
    if (host_mode == HM_BLANK) memset(fake + 0x14000, 0, 4096);
    if (host_mode == HM_WATCHFAIL) hold_path = "/nonexistent-dir/nds4nspire_sram_probe_hold.tmp.tns";
#else
    if (!is_cx2) { show_msgbox("ndspire sram probe", "This needs a TI-Nspire CX II."); return 0; }
    /* the log, the marker and part H's file beside the probe: argv[0] is its path (Ndless); a relative name would land
     * in the documents' root (the OS's current folder), as the first run on the calculator showed */
    if (argc > 0 && argv[0] && strrchr(argv[0], '/')) {
        int d = (int) (strrchr(argv[0], '/') - argv[0]);
        snprintf(log_buf, sizeof log_buf, "%.*s/%s", d, argv[0], LOG);
        snprintf(marker_buf, sizeof marker_buf, "%.*s/%s", d, argv[0], MARKER);
        snprintf(hold_buf, sizeof hold_buf, "%.*s/nds4nspire_sram_probe_hold.tmp.tns", d, argv[0]);
        log_path = log_buf; marker_path = marker_buf; hold_path = hold_buf;
    }
#endif
    FILE *m = fopen(marker_path, "rb");
    if (m) {
        fclose(m);
        logf_("status previous_run_did_not_end_nothing_touched (the line before this one names the step it froze in)");
#ifndef SRAM_PROBE_HOST
        show_msgbox("ndspire sram probe", "A previous run did not end (the calculator froze). Nothing was touched. "
                    "Send nds4nspire_sram_probe.txt.tns to the PC; delete the marker file to try again.");
#endif
        return 0;
    }
    remove(log_path);
    logf_("nds4nspire sram probe, level 1 and level 2 pages (src/core/sram/sram.c)");
    /* the start (calculator run6 froze here, after the title line: see screen_wait_end): the question in the OS's own
     * dialog first, nothing of ours before it; then the screen; each step logged (closed on flash) before it starts */
    /* only calls proven on a calculator before the first R line (the rule after run6): the
     * one-button OS message (the main program's start messages, tns_main.c:32/:38, platform_nspire.c:429), the
     * screen as the main program sets it up, then 5 s to hold ESC, read from the keypad's word and timed by the CPU */
    logf_("start: the OS's one-button message next");
#ifndef SRAM_PROBE_HOST
    show_msgbox("ndspire sram probe", "An opt-in check of the on-chip memory pages, about 15 s. Back up your documents "
                "to the PC first. Nothing on USB; don't press keys while it works. OK starts it. To stop: hold ESC "
                "after pressing OK.");
#else
    host_esc = host_mode == HM_STOP;
#endif
    logf_("start: OK; the OS's pointer parked and lcd_init next");
    if (!screen_start()) {
        logf_("status stopped_at_the_start_nothing_written (lcd_init failed)");
        screen_end();   /* (the OS's pointer as it was) */
#ifdef SRAM_PROBE_HOST
        free(fake);
#endif
        return 0;
    }
    logf_("start: screen drawn; 5 s to hold ESC next");
    if (countdown_stop()) {
        logf_("status stopped_at_the_start_nothing_written (ESC held)");
        screen_end();
#ifdef SRAM_PROBE_HOST
        free(fake);
#endif
        return 0;
    }
    logf_("start: no ESC, going on");
    nlines = 0;
    screen_line("R: the page table (reads only)");
    for (int n = 0; n < NPAGES2; n++) page_pa[NPAGES1 + n] = 0xA4008000u + 0x1000u * n;

    /* R: reads only */
#ifndef SRAM_PROBE_HOST
    {
        const volatile uint32_t *t = (const volatile uint32_t *) ttb();
        void *blk = malloc(64 * 1024);   /* (review-sram1 finding 15: a heap block's megabyte: where the JIT's arena goes) */
        uint32_t own = (uint32_t) (uintptr_t) main, heap = (uint32_t) (uintptr_t) blk, c1, c3, c10;
        __asm__ volatile ("mrc p15, 0, %0, c1, c0, 0" : "=r" (c1));    /* control (read only) */
        __asm__ volatile ("mrc p15, 0, %0, c3, c0, 0" : "=r" (c3));    /* domain access */
        __asm__ volatile ("mrc p15, 0, %0, c10, c0, 0" : "=r" (c10));  /* TLB lockdown (finding 9's case) */
        logf_("R ttb %08x sram_entry %08x own_mb %03x:%08x heap_mb %03x:%08x record_magic %08x %08x %08x", (unsigned) ttb(),
              (unsigned) t[0xA40], (unsigned) (own >> 20), (unsigned) t[own >> 20], (unsigned) (heap >> 20),
              (unsigned) (blk ? t[heap >> 20] : 0), (unsigned) *(volatile uint32_t *) 0xA402BC00u,
              (unsigned) *(volatile uint32_t *) 0xA402BE00u, (unsigned) *(volatile uint32_t *) 0xA402B800u);
        logf_("R cp15 control %08x domains %08x tlb_lockdown %08x", (unsigned) c1, (unsigned) c3, (unsigned) c10);
        free(blk);
        uint32_t tables = 0;
        for (uint32_t i = 0; i < 4096; i++) {
            uint32_t e = t[i], b = e & ((e & 3) == 1 ? 0xFFFFFC00u : 0xFFFFF000u);
            if (((e & 3) == 1 || (e & 3) == 3) && b >= 0xA4000000u && b < 0xA4040000u) {
                logf_("R entry %03x has a table in the SRAM at %08x", (unsigned) i, (unsigned) b);
                tables++;
            }
        }
        if (ttb() != 0xA4004000u || (t[0xA40] & 0xFFF00003u) != 0xA4000002u || !((t[0xA40] >> 10) & 3) || tables) {
            logf_("status not_as_expected_nothing_written");
            screen_line("Not as expected: nothing written.");
            screen_wait_end("NOT AS EXPECTED");
            screen_end();
            return 0;
        }
    }
#endif
    for (int n = 0; n < NPAGES; n++) sums_before[n] = sum4k(P(page_pa[n]));
    /* L: level 2's pages against the dumps' CRC-32 (read only): equal = nothing wrote them since the boot loader */
    screen_line("L: level 2's pages, read only");
    int l2_same = 0;
    for (int n = 0; n < NPAGES2; n++) {
        uint32_t c = crc4k((const volatile uint8_t *) P(0xA4008000u + 0x1000u * n));
        if (c == dump_crc(n)) l2_same++;
        else logf_("L %08x crc %08x, the dumps' %08x: DIFFERS", (unsigned) (0xA4008000u + 0x1000u * n), (unsigned) c,
                   (unsigned) dump_crc(n));
    }
    logf_("L level 2: %d of %d pages as in the dumps", l2_same, NPAGES2);
    /* review-sram1 L2-5: said before any write */
    logf_("note: parts W, H and M2 also write level 2's 27 pages (0xA4008000-0xA4022FFF, the boot loader's bytes), "
          "each put back with interrupts off");

    /* the marker, closed, before the first SRAM write */
    m = fopen(marker_path, "wb");
    if (!m) {
        logf_("status cannot_write_marker_nothing_written");
#ifndef SRAM_PROBE_HOST
        screen_line("No marker file: nothing written.");
        screen_wait_end("NOTHING WRITTEN");
        screen_end();
#endif
        return 1;
    }
    fputs("nds4nspire sram probe running: if this file is here at start, the last run froze\n", m);
    fflush(m);
    fclose(m);
#ifndef SRAM_PROBE_HOST
    timer_start();
    last_raw = T1(0x04);
    if (timer_mode) {
        uint32_t loops = 4000000u, a = ticks(), b;
        __asm__ volatile ("1: subs %0, %0, #1\n\tbne 1b" : "+r" (loops) : : "cc");
        b = ticks();
        tick_hz = (b - a) / 16u * cpu_mhz();   /* ticks in 16M cycles at cpu_mhz MHz */
        if (tick_hz < 1000u || tick_hz > 100000000u) tick_hz = 0;
    }
    logf_("R timer %s (control %08x, %u Hz by the CPU's clock at %u MHz)", timer_name(), (unsigned) saved_control,
          (unsigned) tick_hz, (unsigned) cpu_mhz());
#endif

    /* H0 (review-sram1 N1): before any write, level 2's 27 pages read and classified, the OS let run exactly as in H
     * (the same sleeps, the file written and deleted) with nothing written, the pages read again: a page the OS
     * changed meanwhile, or one whose content nobody accounts for, is excluded: W, H and M2 never write it and level 2
     * may not use it (the last line). Without the OS's sleep: not run, and neither is H. */
    static uint8_t excl[NPAGES2];
    int h0ok = -1, nexcl = 0;
    const char *nos = os_sleep_find(), *h0fault = 0;
    if (nos) logf_("H0 level 2 watch not run: %s", nos);
    else {
        static int cls[NPAGES2];
        static uint32_t crc0[NPAGES2];
        struct os_time o;
        screen_line("H0: watching 27 pages, OS runs 5 s");
        logf_("H0 level 2 watch next (nothing written: the 27 pages read, the OS's own sleeps for 5 s and a file as in H, "
              "read again)");
        for (int n = 0; n < NPAGES2; n++) {
            const volatile uint8_t *pg = (const volatile uint8_t *) P(page_pa[NPAGES1 + n]);
            flush_range((const void *) pg, 4096);
            crc0[n] = crc4k(pg);
            cls[n] = page_class(pg, crc0[n], dump_crc(n));
        }
        os_time_run(&o);
        for (int n = 0; n < NPAGES2; n++) {
            const volatile uint8_t *pg = (const volatile uint8_t *) P(page_pa[NPAGES1 + n]);
            flush_range((const void *) pg, 4096);
            int changed = crc4k(pg) != crc0[n];
            excl[n] = changed || cls[n] != PG_BOOT;   /* (review-sram1 P1: only the boot loader's own bytes are written) */
            nexcl += excl[n];
            logf_("H0 %08x %s, %s%s", (unsigned) page_pa[NPAGES1 + n], pg_name[cls[n]],
                  changed ? "CHANGED BY THE OS" : "unchanged", excl[n] ? ": EXCLUDED" : "");
        }
        h0fault = os_time_fault(&o);
        h0ok = !h0fault;
        logf_("H0 level 2 watch: %s%s (%d of %d pages usable; %u OS sleeps in %u ticks, the keypad line taken back %u "
              "times; the file written %s, deleted %s)", h0ok ? "ok" : "FAILED: ", h0fault ? h0fault : "",
              NPAGES2 - nexcl, NPAGES2, (unsigned) o.sleeps, (unsigned) o.ticks, (unsigned) keypad_retaken,
              o.fok ? "ok" : "FAILED", o.dok ? "ok" : "FAILED");
    }

    /* review-sram1 P1: no level 2 page is written unwatched: when the watch did not run or did not pass, all 27 are
     * excluded (W skips them, H does not run) */
    if (h0ok != 1) {
        for (int n = 0; n < NPAGES2; n++) { nexcl += !excl[n]; excl[n] = 1; }
        logf_("H0: the watch %s: level 2's 27 pages excluded, none written", h0ok < 0 ? "did not run" : "did not pass");
    }

    /* W: each page (H0's excluded ones skipped) */
    screen_line("W: writing the pages, each put back");
    int wfail = 0;
    for (int n = 0; n < NPAGES && !wfail; n++) {   /* (review-sram1 finding 15: stop at the first that fails) */
        if (n >= NPAGES1 && excl[n - NPAGES1]) {
            logf_("W %08x skipped (excluded in H0)", (unsigned) page_pa[n]);
            continue;
        }
        logf_("W %08x next", (unsigned) page_pa[n]);
        int r = page_test(page_pa[n], save, &bad);
        logf_("W %08x %s (%u words wrong)", (unsigned) page_pa[n], r == 0 ? "ok" : r < 0 ? "REFUSED" : "WRONG", (unsigned) bad);
        wfail |= r != 0;
    }

    /* H (review-sram1 L2-2): level 2's pages that H0 kept hold a pattern while the OS runs, exactly as in H0: about 5 s
     * of the OS's own sleeps (TCC_Sleep with interrupts on, as the frontend's OS time; its keypad line off: N2), and a
     * file written and deleted in the middle (the file system's code runs too); compared, put back. Without the OS's
     * sleep (another OS): not run. */
    int hok = -1;
    uint32_t hbad = 0, hpages = 0;
    const char *hfault = 0;
    static uint8_t hsave[NPAGES2][4096];
    if (!wfail && h0ok != 1) logf_("H level 2 hold not run: %s", nos ? nos : "the watch did not pass");
    if (!wfail && h0ok == 1) screen_line("H: holding the pages, the OS runs 5 s");
    if (!wfail && h0ok == 1) {
        uint32_t c;
        struct os_time o;
        logf_("H level 2 hold next (the OS's own sleeps for 5 s, TCC_Sleep at %08x; a file written and deleted meanwhile)",
              (unsigned) tcc_at);
        c = irq_off();
        for (int n = 0; n < NPAGES2; n++) {
            volatile uint32_t *p = P(page_pa[NPAGES1 + n]);
            if (excl[n]) continue;
            if (!guard(page_pa[NPAGES1 + n], 4096)) { hbad++; continue; }
            flush_range((const void *) p, 4096);
            memcpy(hsave[n], (const void *) p, 4096);
            for (uint32_t i = 0; i < 1024; i++) p[i] = (i * 0x9E3779B1u) ^ page_pa[NPAGES1 + n] ^ 0x5A5A5A5Au;
            flush_range((const void *) p, 4096);
            hpages++;
        }
        irq_restore(c);
        os_time_run(&o);
        c = irq_off();
        for (int n = 0; n < NPAGES2; n++) {
            volatile uint32_t *p = P(page_pa[NPAGES1 + n]);
            if (excl[n] || !guard(page_pa[NPAGES1 + n], 4096)) continue;
            flush_range((const void *) p, 4096);
            for (uint32_t i = 0; i < 1024; i++) hbad += p[i] != ((i * 0x9E3779B1u) ^ page_pa[NPAGES1 + n] ^ 0x5A5A5A5Au);
            memcpy((void *) p, hsave[n], 4096);
            flush_range((const void *) p, 4096);
        }
        irq_restore(c);
        hfault = os_time_fault(&o);
        hok = hbad == 0 && !hfault;
        logf_("H level 2 hold: %s%s (%u words changed in %u pages; %u OS sleeps in %u ticks, the keypad line taken back %u "
              "times; the file written %s, deleted %s)", hok ? "ok" : hbad ? "CHANGED" : "FAILED: ", hbad || !hfault ? "" : hfault,
              (unsigned) hbad, (unsigned) hpages, (unsigned) o.sleeps, (unsigned) o.ticks, (unsigned) keypad_retaken,
              o.fok ? "ok" : "FAILED", o.dok ? "ok" : "FAILED");
    }

    /* level 2's plan (the mover's own list, sram.c: its 26 pages and the table page 0xA4022000) against H0's exclusions */
    int plan_ok = 1;
    char plan_need[160] = "";
    for (int n = 0; n < NPAGES2; n++) {
        int used = n == NPAGES2 - 1;   /* (0xA4022000: level 2's table page) */
#ifndef SRAM_PROBE_HOST
        for (int k = SRAM_PAGES1; k < SRAM_PAGES && !used; k++) used = sram_test_page(k) == page_pa[NPAGES1 + n];
#else
        used = 1;
#endif
        if (used && excl[n]) {
            plan_ok = 0;
            if (strlen(plan_need) < sizeof plan_need - 10)
                snprintf(plan_need + strlen(plan_need), sizeof plan_need - strlen(plan_need), " %08x", (unsigned) page_pa[NPAGES1 + n]);
        }
    }

    int xok = -1, mok = -1, m2ok = -1;
#ifndef SRAM_PROBE_HOST
    /* X: code run from an SRAM page at its own (1:1, write-through cached) address, and the same from SDRAM */
    if (!wfail) screen_line("X: code from the on-chip memory");
    if (!wfail) {
        uint32_t pa = 0xA4030000u, c, r1 = 0, r2 = 0, tx, ts;
        volatile uint32_t *p = P(pa);
        uint32_t *sd = (uint32_t *) malloc(8192), *sda = (uint32_t *) (((uintptr_t) sd + 4095) & ~(uintptr_t) 4095);
        logf_("X %08x next", (unsigned) pa);
        if (sd && guard(pa, 1024)) {
            c = irq_off();
            flush_range((const void *) p, 1024);
            memcpy(save, (const void *) p, 1024);
            make_code(p, 256);
            make_code(sda, 256);
            clean_range((const void *) p, 1024);
            clean_range(sda, 1024);
            icache_inval();
            tx = time_cold((fn_t) (uintptr_t) pa, 256, &r1);
            ts = time_cold((fn_t) (void *) sda, 256, &r2);
            memcpy((void *) p, save, 1024);
            flush_range((const void *) p, 1024);
            icache_inval();
            irq_restore(c);
            xok = r1 == 255 && r2 == 255 && !memcmp((const void *) p, save, 1024);
            /* 256 calls x 32 lines: ticks of the timer 0x900C0000 at the rate the R timer line says (about 10 MHz on the
             * a CX II); X and M compare two counts of the same timer */
            logf_("X %s: results %u %u; 256 cold calls of 1 KB: SRAM %u ticks, SDRAM %u ticks", xok ? "ok" : "WRONG",
                  (unsigned) r1, (unsigned) r2, (unsigned) tx, (unsigned) ts);
        } else logf_("X skipped (no memory or refused)");
        free(sd);
    }
    /* M: the mover maps mpage (this program's own page, filled with code) onto the first SRAM page and back */
    if (!wfail && xok == 1) screen_line("M: the mover, one page");
    /* (two heap pages aligned at run time, so that the moved page holds nothing but this code: the image's own base
     * is not on a page boundary, so a page of .data could share its page with variables written meanwhile) */
    uint32_t *mraw = (uint32_t *) malloc(3 * 4096), *mpage = (uint32_t *) (((uintptr_t) mraw + 4095) & ~(uintptr_t) 4095);
    if (!wfail && xok == 1 && mraw) {
        /* (dynamic: the rewrite below changes it through the mapping, as the JIT changes its arena: review-sram1
         * finding 5; a static page would read as "CHANGED by someone else" at the stop) */
        sram_region_t rg = { (uint32_t) (uintptr_t) mpage, 4096, 1, 1 };
        uint32_t r1 = 0, r2 = 0, tm, tn;
        make_code(mpage, 256);
        make_code(mpage + 1024, 256);   /* (its twin in the next page, not moved) */
        clean_range(mpage, 8192);
        icache_inval();
        sram_set_marker(marker_hook);
        logf_("M map %08x next (onto the hot stretch's first SRAM page, 0xA4032000)", (unsigned) rg.va);
        int e = sram_enable(&rg, 1);
        logf_("M %s", sram_state());
        if (!e) {
            uint32_t c = irq_off();
            tm = time_cold((fn_t) (void *) mpage, 256, &r1);
            tn = time_cold((fn_t) (void *) (mpage + 1024), 256, &r2);
            irq_restore(c);
            logf_("M called through the mapping: results %u %u; 256 cold calls: moved %u ticks, not moved %u ticks",
                  (unsigned) r1, (unsigned) r2, (unsigned) tm, (unsigned) tn);
            /* the JIT's case: a word of code rewritten through the moved page's own address with jit_write_code's
             * sequence (src/core/jit/jit_cache.c: clean the D-line by address, drain, invalidate the I-line by address),
             * then run: 256 if the new word is the one that runs */
            uint32_t r3 = 0, a = (uint32_t) (uintptr_t) mpage;
            logf_("M rewrite next");
            mpage[0] = 0xE2800002u;   /* add r0, r0, #2 */
            __asm__ volatile ("mcr p15, 0, %0, c7, c10, 1" : : "r" (a) : "memory");
            __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" : : "r" (0) : "memory");
            __asm__ volatile ("mcr p15, 0, %0, c7, c5, 1" : : "r" (a) : "memory");
            r3 = ((fn_t) (void *) mpage)(0);
            logf_("M rewritten word %s (result %u)", r3 == 256 ? "ran" : "DID NOT RUN", (unsigned) r3);
            r1 = r3 == 256 ? r1 : 0;
            logf_("M undo next");
            sram_stop();
            logf_("M %s", sram_state());
            mok = r1 == 255 && r2 == 255 && strstr(sram_state(), "hot stretch was on (4 KB") != 0 &&
                  mpage[0] == 0xE2800002u;   /* (the rewritten word came back to normal memory with the page) */
        } else mok = 0;
    }
    /* M2: the mover at level 2 (after part M passed and level 2's pages read as the dumps): the hot stretch's mapping
     * takes the code page (its level 1 page), the dynamic mapping three heap pages a megabyte apart, so that two of
     * its tables go into the second table page 0xA4022000 and its pages onto level 2's (0xA4011000 up); a word written
     * through each mapped heap page comes back to normal memory at the stop */
    uint8_t *hraw = mok == 1 && hok == 1 && h0ok == 1 && plan_ok && l2_same == NPAGES2 ? (uint8_t *) malloc((3u << 20) + 2 * 4096) : 0;
    if (hraw) screen_line("M2: the mover at level 2");
    if (hraw) {
        uint32_t *code = mpage, base = ((uint32_t) (uintptr_t) hraw + 4095) & ~4095u, r1 = 0, ok = 1;
        sram_region_t rg = { (uint32_t) (uintptr_t) code, 4096, 1, 1 };
        for (int k = 0; k < 3; k++) {
            uint32_t a = base + ((uint32_t) k << 20);   /* (three pages a megabyte apart: three megabytes) */
            memset((void *) (uintptr_t) a, 0x40 + k, 4096);
            m2_rg[k] = (sram_region_t) { a, 4096, 1, 1 };
        }
        m2_n = 3;
        make_code(code, 256);
        clean_range(code, 4096);
        for (int k = 0; k < 3; k++) clean_range((const void *) (uintptr_t) m2_rg[k].va, 4096);
        icache_inval();
        nds_sram = 2;
        logf_("M2 map next (level 2: the code page, then 3 heap pages %08x %08x %08x)", (unsigned) m2_rg[0].va,
              (unsigned) m2_rg[1].va, (unsigned) m2_rg[2].va);
        int e = sram_enable(&rg, 1);
        int e2 = e ? -1 : sram_core_on((void *) 1);
        logf_("M2 %s", sram_state());
        if (!e && !e2) {
            uint32_t c = irq_off();
            uint32_t t2 = time_cold((fn_t) (void *) code, 16, &r1);
            irq_restore(c);
            for (int k = 0; k < 3; k++) {
                volatile uint32_t *w = (volatile uint32_t *) (uintptr_t) m2_rg[k].va;
                ok &= w[1] == (0x40u + (uint32_t) k) * 0x01010101u;
                w[2] = 0xC0DE0000u + (uint32_t) k;   /* (through the mapping: the SRAM copy) */
            }
            logf_("M2 called through the mapping: result %u (%u ticks); the heap pages read %s", (unsigned) r1,
                  (unsigned) t2, ok ? "as written" : "WRONG");
            logf_("M2 undo next");
            sram_core_off();
            sram_stop();
            logf_("M2 %s", sram_state());
            for (int k = 0; k < 3; k++)
                ok &= ((volatile uint32_t *) (uintptr_t) m2_rg[k].va)[2] == 0xC0DE0000u + (uint32_t) k;
            m2ok = ok && r1 == 255 && strstr(sram_state(), "arena was on (12 KB") != 0 && strstr(sram_state(), "level 2") != 0;
        } else {
            sram_core_off();
            sram_stop();
            m2ok = 0;
        }
        nds_sram = 0;
        m2_n = 0;
    } else if (mok == 1) logf_("M2 skipped (%s)", h0ok != 1 ? "part H0 did not pass" : !plan_ok ? "level 2's plan needs a page H0 "
                                "excluded" : hok != 1 ? "part H did not pass" : l2_same != NPAGES2 ?
                                "level 2's pages are not as in the dumps" : "no 3 MB free");
    free(hraw);
    free(mraw);
    timer_stop();
#endif
    int same = 1, nwatched = 0;
    for (int n = 0; n < NPAGES; n++) {   /* (the pages H0 excluded were never written: what the OS did there is not ours) */
        if (n >= NPAGES1 && excl[n - NPAGES1]) continue;
        sums_after[n] = sum4k(P(page_pa[n]));
        same &= sums_after[n] == sums_before[n];
        nwatched++;
    }
    logf_("restore: the %d pages %s", nwatched, same ? "hold their bytes from before the run" : "DIFFER from before the run");
    remove(marker_path);   /* only after every byte is back */
    logf_("status %s write %s code %s mover %s", !wfail && same && xok != 0 && mok != 0 ? "ok" : "FAILED",
          wfail ? "FAILED" : "ok", xok < 0 ? "not_run" : xok ? "ok" : "FAILED", mok < 0 ? "not_run" : mok ? "ok" : "FAILED");
    /* level 2's own line (review-sram1 N1, N3): which pages it may use, and the first reason it may not, named */
    char why[240] = "";
    int l2ok = l2_same == NPAGES2 && h0ok == 1 && plan_ok && hok == 1 && m2ok != 0 && same;
    if (l2_same != NPAGES2) snprintf(why, sizeof why, "%d of %d pages not as in the dumps (the L lines)", NPAGES2 - l2_same, NPAGES2);
    else if (h0ok < 0) snprintf(why, sizeof why, "the watch did not run: %s", nos ? nos : "?");
    else if (!h0ok) snprintf(why, sizeof why, "the watch failed: %s (the H0 line)", h0fault);
    else if (!plan_ok) snprintf(why, sizeof why, "level 2's plan needs the excluded page(s)%s (the H0 lines)", plan_need);
    else if (hok < 0) snprintf(why, sizeof why, "the hold did not run (%s)", wfail ? "W failed" : "?");
    else if (!hok && hbad) snprintf(why, sizeof why, "the hold: %u words changed (the H line)", (unsigned) hbad);
    else if (!hok) snprintf(why, sizeof why, "the hold: %s (the H line)", hfault ? hfault : "?");
    else if (m2ok == 0) snprintf(why, sizeof why, "the mover at level 2 failed (the M2 lines)");
    else if (!same) snprintf(why, sizeof why, "the pages differ from before the run (the restore line)");
    logf_("level2 %s: %d of %d pages usable%s%s; pages %s watch %s hold %s mover2 %s", l2ok ? "ok" : "no", NPAGES2 - nexcl,
          NPAGES2, l2ok ? "" : "; ", why, l2_same == NPAGES2 ? "as_dumped" : "DIFFER",
          h0ok < 0 ? "not_run" : !h0ok ? "FAILED" : nexcl ? "EXCLUDED" : "ok",
          hok < 0 ? "not_run" : hok ? "ok" : hbad ? "CHANGED" : "FAILED", m2ok < 0 ? "not_run" : m2ok ? "ok" : "FAILED");
    {
        char t[64];
        int all = !wfail && same && xok != 0 && mok != 0;
        snprintf(t, sizeof t, "Level 1 %s, level 2 %s", all ? "ok" : "FAILED", l2ok ? "ok" : "no");
        screen_line(t);
        if (!l2ok) {   /* (the reason, cut to the screen's width: the log has it whole) */
            snprintf(t, sizeof t, "%.40s", why);
            screen_line(t);
        }
        screen_line("Send nds4nspire_sram_probe.txt.tns");
        screen_line("(beside this program) to the PC.");
        screen_wait_end(all ? "STATUS OK" : "STATUS FAILED");
        screen_end();
    }
#ifdef SRAM_PROBE_HOST
    free(fake);
#endif
    return 0;
}
