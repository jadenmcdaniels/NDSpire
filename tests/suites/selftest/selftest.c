/* selftest: the harness counts, reports failures, exits 1 on failure and compares memory. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"

/* `selftest fail`: two checks, one of them wrong; the harness must print "1 failed" and exit 1. */
int suite_probe(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "fail")) {
        CHECK(1 == 1);
        CHECK(1 == 2);
        return check_finish();
    }
    return -1;
}

void suite_run(void)
{
    check_counts_t c = check_counts();
    CHECK(1);
    CHECK(c.checks == 0 && c.failed == 0);   /* a fresh suite starts at zero (this check is the first one) */
    check_counts_t d = check_counts();
    CHECK_EQ_U32(d.checks, 2);               /* CHECK counted twice, this one is third */
    CHECK_EQ_U32(check_counts().checks, 3);

    /* CHECK_EQ_U32 truncates to 32 bits and compares as unsigned */
    CHECK_EQ_U32(0xFFFFFFFFu, -1);
    CHECK_EQ_U32(0x100000001ull, 1);
    CHECK_EQ_U32((int8_t) -1, 0xFFFFFFFFu);

    /* failures are counted: a silent scope sees them, the suite does not */
    check_push();
    CHECK(0);
    CHECK_EQ_U32(1, 2);
    CHECK(1);
    check_counts_t in = check_pop();
    CHECK_EQ_U32(in.checks, 3);
    CHECK_EQ_U32(in.failed, 2);
    CHECK_EQ_U32(check_counts().failed, 0);
    CHECK_EQ_U32(check_counts().checks, 10);   /* the scope's checks were rolled back: 3 + 3 (u32) + 3 (scope) + 1 */

    /* CHECK_MEM: equal, one byte off at the start / end, zero length ignores content */
    uint8_t a[16], b[16];
    for (int i = 0; i < 16; i++) a[i] = b[i] = (uint8_t) (i * 7);
    CHECK_MEM(a, b, sizeof a);
    check_push();
    b[0] ^= 1;
    CHECK_MEM(a, b, 16);
    b[0] ^= 1;
    b[15] ^= 0x80;
    CHECK_MEM(a, b, 16);
    CHECK_MEM(a, b, 15);           /* the last byte is outside the range: equal */
    CHECK_MEM(a, b, 0);
    in = check_pop();
    CHECK_EQ_U32(in.checks, 4);
    CHECK_EQ_U32(in.failed, 2);

    /* nesting */
    check_push();
    CHECK(0);
    check_push();
    CHECK(0);
    CHECK(0);
    CHECK_EQ_U32(check_pop().failed, 2);
    CHECK_EQ_U32(check_pop().failed, 1);

    /* the failure exit status, through a child run of this binary in failing mode */
    char cmd[512];
    snprintf(cmd, sizeof cmd, "'%s' fail 2>&1", check_argv[0]);
    FILE *p = popen(cmd, "r");
    CHECK(p != NULL);
    char out[512] = "";
    if (p) {
        size_t n = fread(out, 1, sizeof out - 1, p);
        out[n] = 0;
        int st = pclose(p);
        CHECK(st != -1 && (st & 0xFF) == 0 && ((st >> 8) & 0xFF) == 1);   /* exited normally with status 1 */
        CHECK(strstr(out, "selftest 2 checks, 1 failed") != NULL);
        CHECK(strstr(out, "FAIL") != NULL && strstr(out, "1 == 2") != NULL);   /* the failing expression is shown */
    }
}
