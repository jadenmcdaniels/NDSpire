#include <stdio.h>
#include <string.h>
#include "check.h"

#ifndef SUITE_NAME
#define SUITE_NAME "suite"
#endif
#define MAX_PRINTED 8
#define MAX_DEPTH 4

int check_argc;
char **check_argv;

static check_counts_t total;
static check_counts_t saved[MAX_DEPTH];
static int depth;
static uint32_t printed;

__attribute__((weak)) int suite_probe(int argc, char **argv) { (void) argc; (void) argv; return -1; }

static void fail_head(const char *file, int line)
{
    if (depth) return;
    if (printed++ < MAX_PRINTED)
        printf("  FAIL %s:%d: ", file, line);
}
static int show(void) { return !depth && printed <= MAX_PRINTED; }

static void count(int ok)
{
    total.checks++;
    if (!ok) total.failed++;
}

void check_report(int ok, const char *expr, const char *file, int line)
{
    count(ok);
    if (ok) return;
    fail_head(file, line);
    if (show()) printf("%s\n", expr);
}

void check_report_u32(uint32_t a, uint32_t b, const char *ea, const char *eb, const char *file, int line)
{
    count(a == b);
    if (a == b) return;
    fail_head(file, line);
    if (show()) printf("%s == %s: 0x%08x vs 0x%08x\n", ea, eb, (unsigned) a, (unsigned) b);
}

void check_report_mem(const void *a, const void *b, size_t n, const char *ea, const char *eb,
                      const char *file, int line)
{
    size_t i = 0;
    const uint8_t *pa = a, *pb = b;
    while (i < n && pa[i] == pb[i]) i++;
    count(i == n);
    if (i == n) return;
    fail_head(file, line);
    if (show()) printf("%s == %s over %u bytes: first difference at +%u: 0x%02x vs 0x%02x\n", ea, eb,
                       (unsigned) n, (unsigned) i, pa[i], pb[i]);
}

check_counts_t check_counts(void) { return total; }

void check_push(void)
{
    if (depth < MAX_DEPTH) saved[depth] = total;
    depth++;
    total.checks = total.failed = 0;
}

check_counts_t check_pop(void)
{
    check_counts_t inner = total;
    depth--;
    total = saved[depth];
    return inner;
}

int check_finish(void)
{
    printf("%s %u checks, %u failed\n", SUITE_NAME, (unsigned) total.checks, (unsigned) total.failed);
    fflush(stdout);
    return total.failed ? 1 : 0;
}

int main(int argc, char **argv)
{
    check_argc = argc;
    check_argv = argv;
    if (argc > 1) {
        int r = suite_probe(argc, argv);
        if (r >= 0) return r;
    }
    suite_run();
    return check_finish();
}
