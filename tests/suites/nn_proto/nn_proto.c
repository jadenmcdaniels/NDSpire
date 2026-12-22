/* nn_proto: the calculator autotest's data channel, a request and its answer (src/fe/nn_proto.c; the calculator's
 * service callback and tools/calc_nn.c speak it). Only the protocol: nothing of the OS's link is tested here. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "nn_proto.h"

static nn_proto_t p;
static uint8_t out[NN_ANSWER_MOST + 16];
#define GUARD 0xA5

static uint32_t be32(const uint8_t *b) { return (uint32_t) b[0] << 24 | (uint32_t) b[1] << 16 | (uint32_t) b[2] << 8 | b[3]; }

/* one request; the answer's length (never 0, never past NN_ANSWER_MOST) */
static size_t ask(const uint8_t *req, size_t n)
{
    memset(out, GUARD, sizeof out);
    size_t k = nn_proto_request(&p, req, n, out);
    CHECK(k > 0 && k <= NN_ANSWER_MOST);
    for (size_t i = NN_ANSWER_MOST; i < sizeof out; i++) if (out[i] != GUARD) { CHECK(!"wrote past the answer's room"); break; }
    return k;
}

static size_t ask_r(uint32_t seq, uint32_t at, uint32_t want)
{
    uint8_t r[11] = { 'R', (uint8_t) (seq >> 24), (uint8_t) (seq >> 16), (uint8_t) (seq >> 8), (uint8_t) seq,
                      (uint8_t) (at >> 24), (uint8_t) (at >> 16), (uint8_t) (at >> 8), (uint8_t) at, (uint8_t) (want >> 8), (uint8_t) want };
    return ask(r, sizeof r);
}

static size_t ask_j(uint32_t at, uint32_t total, const char *bytes, size_t k)
{
    uint8_t r[NN_REQUEST_MOST] = { 'J', (uint8_t) (at >> 8), (uint8_t) at, (uint8_t) (total >> 8), (uint8_t) total };
    memcpy(r + 5, bytes, k);
    return ask(r, 5 + k);
}

static void set_result(const char *bytes, uint32_t n, uint32_t file)
{
    nn_result_begin(&p);
    memcpy(p.result, bytes, n);
    nn_result_end(&p, n, file);
}

void suite_run(void)
{
    static char big[NN_RESULT_MOST], got[NN_RESULT_MOST], text[NN_JOB_MOST + 1], job[NN_JOB_MOST];
    size_t k;

    /* ping, and what is not a request */
    k = ask((const uint8_t *) "P", 1);
    CHECK(k == 9 && !memcmp(out, "Pndspire", 8) && out[8] == NN_VERSION);
    k = ask((const uint8_t *) "?", 1);
    CHECK(k == 2 && out[0] == 'E' && out[1] == NN_E_UNKNOWN);
    k = ask((const uint8_t *) "", 0);
    CHECK(k == 2 && out[0] == 'E' && out[1] == NN_E_SHORT);
    CHECK_EQ_U32(p.reqs, 3);
    CHECK_EQ_U32(p.bad, 2);

    /* no result yet: status says seq 0, a read is "busy" (nothing to give) */
    k = ask((const uint8_t *) "S", 1);
    CHECK(k == 18 && out[0] == 'S' && out[1] == NN_WAITING);
    CHECK_EQ_U32(be32(out + 2), 0);
    k = ask_r(0, 0, 100);
    CHECK(k == 1 && out[0] == 'B');
    k = ask((const uint8_t *) "R\0\0", 3);
    CHECK(k == 2 && out[0] == 'E' && out[1] == NN_E_SHORT);

    /* a result, read whole in pieces of several sizes */
    for (uint32_t i = 0; i < sizeof big; i++) big[i] = (char) (i * 7 + (i >> 8));
    set_result(big, 5000, 5000);
    k = ask((const uint8_t *) "S", 1);
    uint32_t seq = be32(out + 2);
    CHECK(seq && !(seq & 1));
    CHECK_EQ_U32(be32(out + 6), 5000);
    CHECK_EQ_U32(be32(out + 10), 5000);
    static const uint32_t wants[] = { 1, 240, 1400, 65535 };
    for (unsigned w = 0; w < 4; w++) {
        uint32_t at = 0, total = 1, rounds = 0;
        memset(got, 0, sizeof got);
        while (at < total && rounds++ < 6000) {
            k = ask_r(seq, at, wants[w]);
            if (out[0] != 'R' || k <= NN_R_HEAD) { CHECK(!"a piece did not come"); break; }
            CHECK_EQ_U32(be32(out + 1), seq);
            total = be32(out + 5);
            CHECK_EQ_U32(be32(out + 9), at);   /* (which piece it is) */
            CHECK(k - NN_R_HEAD <= wants[w] && k - NN_R_HEAD <= NN_CHUNK_MOST);
            memcpy(got + at, out + NN_R_HEAD, k - NN_R_HEAD);
            at += (uint32_t) (k - NN_R_HEAD);
        }
        CHECK_EQ_U32(at, 5000);
        CHECK_MEM(got, big, 5000);
    }
    /* at the end and past it: an answer with no bytes; a want of 0: refused; seq 0: whichever is held */
    k = ask_r(seq, 5000, 100);
    CHECK(k == NN_R_HEAD && out[0] == 'R');
    k = ask_r(seq, 0xFFFFFFF0u, 100);
    CHECK(k == NN_R_HEAD && out[0] == 'R');
    CHECK_EQ_U32(be32(out + 9), 0xFFFFFFF0u);
    k = ask_r(seq, 0, 0);
    CHECK(k == 2 && out[0] == 'E' && out[1] == NN_E_RANGE);
    k = ask_r(0, 4990, 100);
    CHECK(k == NN_R_HEAD + 10 && out[0] == 'R' && be32(out + 1) == seq);
    CHECK_MEM(out + NN_R_HEAD, big + 4990, 10);

    /* a new result: the old seq is refused, the new one is another number; while one is written every read is busy */
    set_result("second", 6, 6);
    k = ask_r(seq, 0, 100);
    CHECK(k == 1 && out[0] == 'B');
    k = ask((const uint8_t *) "S", 1);
    uint32_t seq2 = be32(out + 2);
    CHECK(seq2 != seq && seq2 && !(seq2 & 1));
    k = ask_r(seq2, 0, 100);
    CHECK(k == NN_R_HEAD + 6 && !memcmp(out + NN_R_HEAD, "second", 6));
    nn_result_begin(&p);
    k = ask_r(0, 0, 100);
    CHECK(k == 1 && out[0] == 'B');
    k = ask_r(seq2, 0, 100);
    CHECK(k == 1 && out[0] == 'B');
    k = ask((const uint8_t *) "S", 1);
    CHECK_EQ_U32(be32(out + 2), 0);
    nn_result_end(&p, 0, 0);
    k = ask_r(0, 0, 100);   /* an empty result is a result */
    CHECK(k == NN_R_HEAD && out[0] == 'R' && be32(out + 5) == 0);

    /* the largest result, and a file longer than what is held */
    set_result(big, NN_RESULT_MOST, NN_RESULT_MOST + 123);
    k = ask((const uint8_t *) "S", 1);
    CHECK_EQ_U32(be32(out + 6), NN_RESULT_MOST);
    CHECK_EQ_U32(be32(out + 10), NN_RESULT_MOST + 123);
    k = ask_r(0, NN_RESULT_MOST - 5, 1400);
    CHECK(k == NN_R_HEAD + 5);
    CHECK_MEM(out + NN_R_HEAD, big + NN_RESULT_MOST - 5, 5);
    nn_result_begin(&p);
    nn_result_end(&p, NN_RESULT_MOST + 999, 0);   /* (more than there is room for is not believed) */
    CHECK_EQ_U32(p.total, NN_RESULT_MOST);
    /* the seq never becomes 0 ("none") when it wraps */
    p.seq = 0xFFFFFFFEu;
    nn_result_begin(&p);
    nn_result_end(&p, 1, 1);
    CHECK_EQ_U32(p.seq, 2);

    /* a server started again: another number than the run before gave its first result, and none until there is one */
    static const uint32_t starts[] = { 1797880000u, 1797880001u, 0, 0x7FFFFFFFu, 0xFFFFFFFFu };
    uint32_t firsts[5];
    for (unsigned i = 0; i < 5; i++) {
        nn_seq_start(&p, starts[i]);
        k = ask((const uint8_t *) "S", 1);
        CHECK_EQ_U32(be32(out + 2), 0);
        set_result("x", 1, 1);
        k = ask((const uint8_t *) "S", 1);
        firsts[i] = be32(out + 2);
        CHECK(firsts[i] && !(firsts[i] & 1));
    }
    CHECK(firsts[0] != firsts[1]);
    p.seq = 2;

    /* "the PC has it": only of the result held, and by its number */
    uint8_t d[5] = { 'D', 0, 0, 0, 2 };
    CHECK_EQ_U32(p.done, 0);
    k = ask(d, 4);
    CHECK(k == 2 && out[0] == 'E' && out[1] == NN_E_SHORT);
    d[4] = 0;
    k = ask(d, 5);
    CHECK(k == 2 && out[0] == 'E' && out[1] == NN_E_RANGE);
    d[4] = 4;
    k = ask(d, 5);
    CHECK(k == 1 && out[0] == 'B');
    CHECK_EQ_U32(p.done, 0);
    d[4] = 2;
    k = ask(d, 5);
    CHECK(k == 1 && out[0] == 'D');
    CHECK_EQ_U32(p.done, 2);
    p.done = 0;
    nn_result_begin(&p);   /* (being changed: not the one the PC has) */
    k = ask(d, 5);
    CHECK(k == 1 && out[0] == 'B');
    nn_result_end(&p, 1, 1);
    CHECK_EQ_U32(p.done, 0);

    /* a job in pieces */
    for (uint32_t i = 0; i < sizeof job; i++) job[i] = (char) ('a' + i % 26);
    CHECK(!nn_job_take(&p, text, sizeof text));
    k = ask_j(0, 500, job, 200);
    CHECK(k == 3 && out[0] == 'J' && out[1] == 0 && out[2] == 200);
    CHECK(!nn_job_take(&p, text, sizeof text));   /* not whole yet */
    k = ask_j(100, 500, job + 100, 200);          /* out of place */
    CHECK(k == 2 && out[0] == 'E' && out[1] == NN_E_ORDER);
    k = ask_j(200, 499, job + 200, 200);          /* another total in the middle */
    CHECK(k == 2 && out[0] == 'E' && out[1] == NN_E_ORDER);
    k = ask_j(200, 500, job + 200, 200);
    CHECK(k == 3 && out[0] == 'J' && (out[1] << 8 | out[2]) == 400);
    k = ask_j(400, 500, job + 400, 101);          /* past the total */
    CHECK(k == 2 && out[0] == 'E' && out[1] == NN_E_RANGE);
    k = ask_j(400, 500, job + 400, 100);
    CHECK(k == 3 && out[0] == 'J' && (out[1] << 8 | out[2]) == 500);
    k = ask_j(0, 10, job, 10);                    /* held, not taken yet: the next one waits */
    CHECK(k == 1 && out[0] == 'B');
    memset(text, 'x', sizeof text);
    CHECK(nn_job_take(&p, text, sizeof text));
    CHECK(strlen(text) == 500);
    CHECK_MEM(text, job, 500);
    CHECK(!nn_job_take(&p, text, sizeof text));
    /* a job started again from 0 drops the half that was there */
    k = ask_j(0, 300, job, 100);
    k = ask_j(0, 20, job + 5, 20);
    CHECK(k == 3 && out[0] == 'J' && out[2] == 20);
    CHECK(nn_job_take(&p, text, sizeof text));
    CHECK(strlen(text) == 20);
    CHECK_MEM(text, job + 5, 20);
    /* the longest job, and what is refused: no bytes, no total, too long, a header cut short */
    for (uint32_t at = 0; at < NN_JOB_MOST; at += 249) {
        uint32_t n = NN_JOB_MOST - at < 249 ? NN_JOB_MOST - at : 249;
        k = ask_j(at, NN_JOB_MOST, job + at, n);
        CHECK(k == 3 && out[0] == 'J');
    }
    CHECK(nn_job_take(&p, text, sizeof text));
    CHECK(strlen(text) == NN_JOB_MOST);
    CHECK_MEM(text, job, NN_JOB_MOST);
    k = ask_j(0, 10, job, 0);
    CHECK(k == 2 && out[0] == 'E' && out[1] == NN_E_RANGE);
    k = ask_j(0, 0, job, 10);
    CHECK(k == 2 && out[0] == 'E' && out[1] == NN_E_RANGE);
    k = ask_j(0, NN_JOB_MOST + 1, job, 10);
    CHECK(k == 2 && out[0] == 'E' && out[1] == NN_E_RANGE);
    k = ask((const uint8_t *) "J\0\0\0", 4);
    CHECK(k == 2 && out[0] == 'E' && out[1] == NN_E_SHORT);
    CHECK(!nn_job_take(&p, text, sizeof text));
    /* a short buffer takes what fits, ended */
    k = ask_j(0, 50, job, 50);
    memset(text, 'x', sizeof text);
    CHECK(nn_job_take(&p, text, 11));
    CHECK(strlen(text) == 10 && text[11] == 'x');

    /* the state and the count of jobs are said as set */
    p.state = NN_RUNNING;
    p.jobs = 0x01020304;
    k = ask((const uint8_t *) "S", 1);
    CHECK(k == 18 && out[1] == NN_RUNNING);
    CHECK_EQ_U32(be32(out + 14), 0x01020304);

    /* a command: held until answered, its answer by its number only, both cut at their length */
    {
        char c[NN_CMD_MOST + 1], longest[1 + NN_CMD_MOST + 1], many[200];
        uint8_t a[5] = { 'A' };
        CHECK(!nn_cmd_take(&p, c));
        k = ask((const uint8_t *) "Cidle 900", 9);
        CHECK(k == 5 && out[0] == 'C');
        uint32_t n = be32(out + 1);
        memcpy(a + 1, out + 1, 4);
        CHECK(n != 0);
        k = ask(a, 5);
        CHECK(k == 1 && out[0] == 'B');
        k = ask((const uint8_t *) "Cquit", 5);
        CHECK(k == 1 && out[0] == 'B');
        CHECK(nn_cmd_take(&p, c) && !strcmp(c, "idle 900"));
        nn_cmd_reply(&p, "1_idle_900");
        CHECK(!nn_cmd_take(&p, c));
        k = ask(a, 5);
        CHECK(k == 15 && out[0] == 'A' && be32(out + 1) == n);
        CHECK_MEM(out + 5, "1_idle_900", 10);
        memset(longest, 'c', sizeof longest);
        longest[0] = 'C';
        k = ask((const uint8_t *) longest, sizeof longest);
        CHECK(k == 2 && out[0] == 'E' && out[1] == NN_E_RANGE);
        k = ask((const uint8_t *) longest, sizeof longest - 1);
        CHECK(k == 5 && be32(out + 1) == n + 1);
        k = ask(a, 5);   /* (the one before is still the last answered) */
        CHECK(k == 15);
        CHECK(nn_cmd_take(&p, c) && strlen(c) == NN_CMD_MOST);
        memset(many, 'r', sizeof many - 1);
        many[sizeof many - 1] = 0;
        nn_cmd_reply(&p, many);
        k = ask(a, 5);
        CHECK(k == 1 && out[0] == 'B');
        a[4]++;
        k = ask(a, 5);
        CHECK(k == 5 + NN_CMD_MOST);
        k = ask((const uint8_t *) "C", 1);
        CHECK(k == 2 && out[1] == NN_E_SHORT);
        k = ask((const uint8_t *) "A\0\0\0", 4);
        CHECK(k == 2 && out[1] == NN_E_SHORT);
        k = ask((const uint8_t *) "A\0\0\0\0", 5);
        CHECK(k == 2 && out[1] == NN_E_RANGE);
    }

    /* any bytes at all: an answer inside its room, nothing written outside the struct's fields (the guards hold) */
    srand(1);
    for (int i = 0; i < 200000; i++) {
        uint8_t r[NN_REQUEST_MOST];
        size_t n = (size_t) rand() % (NN_REQUEST_MOST + 1);
        for (size_t j = 0; j < n; j++) r[j] = (uint8_t) rand();
        if (n && (i & 1)) r[0] = "PSRJDCA"[(i >> 1) % 7];
        k = ask(r, n);
        if (p.job_ready) { CHECK(p.job_total <= NN_JOB_MOST && p.job_len == p.job_total); nn_job_take(&p, text, sizeof text); }
        if (p.cmd_ready) { char c[NN_CMD_MOST + 1]; CHECK(nn_cmd_take(&p, c) && strlen(c) <= NN_CMD_MOST); nn_cmd_reply(&p, c); }
        if (p.job_len > p.job_total || p.job_total > NN_JOB_MOST) { CHECK(!"the job's counts left their bounds"); break; }
    }
}
