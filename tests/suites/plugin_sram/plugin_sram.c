/* The data fast region reproduces FINDINGS.md "On-chip SRAM": 32-bit reads cost 7.4 cycles per 16-bit pixel from
 * SDRAM and 1.8 from SRAM (+-5%). Program 4 of tools/calc_speed/plugin_progs.S reads 4 KB twice (warm, then
 * all hits) and then 64 KB once (cold); memory cost per pixel = cold cycles / 32768 - hot cycles / 2048. */
#include "check.h"
#include "plugtest.h"

#define OUT NDSPIRE_BUILD_DIR "/plugin_tests/sram.out"

static double per_pixel_prog(char prog, const char *extra)
{
    int64_t hot, cold;
    if (pt_run(prog, OUT, extra))
        return -1;
    hot = pt_value(OUT, "frames", NULL, 1);	/* frames line: warm, hot, cold */
    cold = pt_value(OUT, "frames", NULL, 2);
    return (double) cold / 32768.0 - (double) hot / 2048.0;
}
static double per_pixel(const char *extra) { return per_pixel_prog('4', extra); }

/* M7 sram1: pages remapped onto the SRAM (gpSP's mover keeps their addresses): instruction fetches and data reads
 * from marked lines fill in fastfill cycles (default fill / 4), stores stay write-back. Program 6 runs 32 KB of
 * straight-line code once (1,024 cold lines); 7 the same after fastmark(coldcode, 32 KB, 1); 8 after marking and
 * clearing again; 9 is program 4's read loop after fastmark(coldbuf, 68 KB, 1). */
static void code_checks(void)
{
    char code[32], mark[32], buf[96], ex[256];
    int64_t c6, c7, c7f, c8, c6r, c59;
    double d9;
    CHECK(pt_sym("coldcode", code, sizeof code) == 0);
    CHECK(pt_sym("fastmark", mark, sizeof mark) == 0);
    snprintf(buf, sizeof buf, ",fastmark=%s", mark);
    const char *t = ",fill=118,write=6,word=6,writeback=60";
    snprintf(ex, sizeof ex, "%s%s", t, buf);
    CHECK(pt_run('6', OUT, ex) == 0);
    c6 = pt_value(OUT, "frames", NULL, 0);
    CHECK(pt_value(OUT, "fast", "ifills", 0) == 0);
    CHECK(pt_run('7', OUT, ex) == 0);
    c7 = pt_value(OUT, "frames", NULL, 0);
    CHECK(pt_value(OUT, "fast", "ifills", 0) == 1024);	/* every line of coldcode, nothing else */
    CHECK(pt_value(OUT, "fast", "marks", 0) == 1);
    CHECK(pt_value(OUT, "fast", "fill", 0) == 29);	/* the default: fill / 4 */
    CHECK(pt_run('8', OUT, ex) == 0);
    c8 = pt_value(OUT, "frames", NULL, 0);
    CHECK(pt_value(OUT, "fast", "ifills", 0) == 0);
    CHECK(pt_value(OUT, "fast", "marks", 0) == 2);
    /* the same lines named at start (fast=LO-HI) */
    snprintf(ex, sizeof ex, "%s,fast=%s-%lx", t, code, strtoul(code, NULL, 16) + 32768);
    CHECK(pt_run('6', OUT, ex) == 0);
    c7f = pt_value(OUT, "frames", NULL, 0);
    snprintf(ex, sizeof ex, "%s,fast=%s-%lx,fastfill=59", t, code, strtoul(code, NULL, 16) + 32768);
    CHECK(pt_run('6', OUT, ex) == 0);
    c59 = pt_value(OUT, "frames", NULL, 0);
    /* without the fastmark= hook the call is an ordinary function */
    CHECK(pt_run('7', OUT, t) == 0);
    c6r = pt_value(OUT, "frames", NULL, 0);
    printf("  code: %lld cycles cold from SDRAM, %lld from SRAM (%.1f cycles a line less), fastfill 59: %lld\n",
           (long long) c6, (long long) c7, (double) (c6 - c7) / 1024.0, (long long) c59);
    CHECK(c6 > 0 && c7 > 0);
    CHECK(c7 == c7f);		/* marked at run time = marked at start */
    CHECK(c8 == c6);		/* cleared again */
    CHECK(c6r == c6);
    CHECK((c6 - c7) == 1024 * (118 - 29));	/* each cold line fills at 29 instead of 118, nothing else moves */
    CHECK((c6 - c59) == 1024 * (118 - 59));
    /* the data side through the same marks (write-back, not the dfast region's write-through) */
    snprintf(ex, sizeof ex, "%s%s", t, buf);
    d9 = per_pixel_prog('9', ex);
    printf("  remapped data: %.3f cycles per pixel\n", d9);
    CHECK(d9 > 1.8 * 0.95 && d9 < 1.8 * 1.05);
}

void suite_run(void)
{
    char lo[32], ex[160];
    double sdram, sram, sram_wt;
    CHECK(pt_build() == 0);
    CHECK(pt_sym("coldbuf", lo, sizeof lo) == 0);
    sdram = per_pixel(",fill=118,write=6,word=6,writeback=60");
    snprintf(ex, sizeof ex, ",fill=118,write=6,word=6,writeback=60,dfastlo=%s,dfasthi=%lx", lo,
             strtoul(lo, NULL, 16) + 4096 + 65536);
    sram = per_pixel(ex);
    printf("  SDRAM %.3f, SRAM %.3f cycles per pixel\n", sdram, sram);
    CHECK(sdram > 7.4 * 0.95 && sdram < 7.4 * 1.05);
    CHECK(sram > 1.8 * 0.95 && sram < 1.8 * 1.05);
    /* the region is part of the plugin's output; dfill moves the SRAM figure */
    snprintf(ex, sizeof ex, ",fill=118,dfastlo=%s,dfasthi=%lx,dfill=58", lo, strtoul(lo, NULL, 16) + 4096 + 65536);
    sram_wt = per_pixel(ex);
    CHECK(sram_wt > 3.4 && sram_wt < 3.9);
    code_checks();
}
