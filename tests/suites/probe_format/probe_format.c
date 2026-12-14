/* probe_format: the host build of calc_probe against the fake platform (known values), the results-file
 * formatter, and the parser (round trip and malformed input). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "probe_core.h"

void probe_fake_platform(probe_platform_t *p, const char *read_path, const char *scratch_path);

#define DIR "build/tests/probe_format_tmp"
static void make_file(const char *path, uint32_t mb)
{
    FILE *f = fopen(path, "wb");
    static uint8_t blk[1 << 20];
    for (uint32_t i = 0; i < sizeof blk; i++) blk[i] = (uint8_t) (i ^ (i >> 9));
    for (uint32_t i = 0; f && i < mb; i++) fwrite(blk, 1, sizeof blk, f);
    if (f) fclose(f);
}

void suite_run(void)
{
    system("mkdir -p " DIR);
    make_file(DIR "/read.bin", 33);
    probe_platform_t p; probe_results_t r;
    probe_fake_platform(&p, DIR "/read.bin", DIR "/scratch.tmp");
    probe_run(&p, &r);

    CHECK_EQ_U32(r.heap_largest_mb, 14);
    CHECK_EQ_U32(r.heap_total_mb, 14);
    CHECK(!strcmp(r.profile, "A"));
    CHECK_EQ_U32(r.touch_scan_total_us, 64087);   /* 2100 ticks */
    CHECK_EQ_U32(r.touch_scan_us_x10, 641);
    CHECK_EQ_U32(r.touch_w, 2048);
    CHECK_EQ_U32(r.touch_h, 1536);
    CHECK_EQ_U32(r.read_done, 1);
    CHECK_EQ_U32(r.read_bytes, 32u << 20);
    CHECK_EQ_U32(r.read_mbps_x100, 1048576);      /* 32 MiB in 100 ticks */
    CHECK_EQ_U32(r.rand_reads, 100);
    CHECK_EQ_U32(r.rand_avg_ms_x100, 305);
    CHECK_EQ_U32(r.rand_max_ms_x100, 305);
    CHECK_EQ_U32(r.write_done, 1);
    CHECK_EQ_U32(r.write_max_mb, 48);
    CHECK_EQ_U32(r.write_mbps_x100, 262144);
    CHECK_EQ_U32(r.sector_done, 1);
    CHECK_EQ_U32(r.sector_ok, 1);
    CHECK_EQ_U32(r.turn320_ms_x100, 15);
    CHECK_EQ_U32(r.turn256_ms_x100, 15);
    CHECK_EQ_U32(r.dma_done, 1);
    CHECK_EQ_U32(r.dma_ok, 1);
    CHECK_EQ_U32(r.dma_ms_x100, 31);
    CHECK_EQ_U32(r.mhz, 396);
    CHECK_EQ_U32(r.cx2, 1);
    CHECK_EQ_U32(r.lcd, 5);
    FILE *g = fopen(DIR "/scratch.tmp", "rb");   /* the probe cleans up after itself */
    CHECK(g == NULL);
    if (g) fclose(g);

    /* formatter: about 25 lines, each "key value\n", exact first lines */
    char text[2048];
    size_t n = probe_format(&r, text, sizeof text);
    CHECK(n > 0 && n == strlen(text));
    int lines = 0;
    for (char *c = text; *c; c++) lines += *c == '\n';
    CHECK_EQ_U32(lines, 26);
    CHECK(!strncmp(text, "profile A\nheap_largest_mb 14\nheap_total_mb 14\n", 45));
    CHECK(strstr(text, "\nread_mbps_x100 1048576\n") != NULL);
    CHECK(probe_format(&r, text, 20) == 0);        /* too small: refused, not truncated */

    /* parser: round trip */
    probe_results_t back;
    n = probe_format(&r, text, sizeof text);
    CHECK(probe_parse(text, &back));
    CHECK_MEM(&back, &r, sizeof r);

    /* parser: malformed input is rejected */
    char bad[2048];
    CHECK(!probe_parse("", &back));                                          /* nothing */
    strcpy(bad, text); bad[strlen(bad) - 1] = 0;
    CHECK(!probe_parse(bad, &back));                                         /* missing final newline */
    snprintf(bad, sizeof bad, "%s%s", text, "mhz 1\n");
    CHECK(!probe_parse(bad, &back));                                         /* duplicate key */
    snprintf(bad, sizeof bad, "%s%s", text, "bogus 1\n");
    CHECK(!probe_parse(bad, &back));                                         /* unknown key */
    strcpy(bad, text);
    char *at = strstr(bad, "mhz 396");
    at[4] = 'x';
    CHECK(!probe_parse(bad, &back));                                         /* non-numeric value */
    strcpy(bad, text);
    at = strstr(bad, "mhz 396\n");
    memmove(at, at + 8, strlen(at + 8) + 1);
    CHECK(!probe_parse(bad, &back));                                         /* a key missing */
    strcpy(bad, text);
    at = strstr(bad, "mhz 396");
    memcpy(at, "mhz 99999999999", 15);                                       /* overflows u32 (and eats a line) */
    CHECK(!probe_parse(bad, &back));

    /* no read file: the read step is skipped, not faked */
    probe_fake_platform(&p, DIR "/absent.bin", DIR "/scratch.tmp");
    probe_run(&p, &r);
    CHECK_EQ_U32(r.read_done, 0);
    CHECK_EQ_U32(r.read_mbps_x100, 0);
    CHECK_EQ_U32(r.rand_reads, 0);
    CHECK_EQ_U32(r.heap_largest_mb, 14);
    system("rm -rf " DIR);
}
