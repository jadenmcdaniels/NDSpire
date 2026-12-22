/* EXPERIMENT, the PC side of the calculator autotest's data channel (src/fe/tns_autotest.c, "EXPERIMENT (cmd nn)";
 * the requests are src/fe/nn_proto.h's): connects to the server's own service in the calculator's link.
 *
 *   calc_nn ping                    "ndspire" and the protocol's version, if the service answers
 *   calc_nn status                  "state waiting|running seq N total N file N jobs N" (seq: the result held, 0 none)
 *   calc_nn result [FILE] [SEQ]     the result held (or only result SEQ), whole, to FILE ("-" or none: standard output);
 *                                   the server is then told, and deletes the file names it made of the same result
 *   calc_nn job FILE                FILE's text to the server as a job, in place of the job file
 *   calc_nn pad N                   for testing the link: a request of N bytes the server does not know (it answers 'E')
 *   calc_nn many N                  for testing the link: N connections in one run of this tool
 *
 * CALC_NN_CHUNK: a result's bytes asked for in one answer (default 240, one small link packet; up to 1400 on a
 * CX II: one answer of 309 bytes arrived whole, 2026-12-21).
 * CALC_NN_WAIT: seconds the handshake or one answer may take (default 15, 0 no limit). What comes after the command's
 * work is done (the disconnect) gets 5 at most, and running out of them does not change the exit code.
 * CALC_NN_TRACE: the steps to standard error ([init], [write], [read]): where a call that never returns was.
 * Exit: 0 done, 1 the service did not answer or refused, 2 usage or no calculator, 3 result: there is none, or not SEQ.
 *
 * Built against libnspire's source (https://github.com/Vogtinator/libnspire), whose service and data layers are not
 * in its installed header: make calc-nn LIBNSPIRE=/path/to/libnspire */
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "nspire.h"
#include "handle.h"
#include "service.h"
#include "data.h"
#include "nn_proto.h"

#define NN_SID 0x4E44
#define JOB_PIECE 200u   /* a job's bytes in one request (a request stays one small link packet) */
#define BUSY_TRIES 20

static nspire_handle_t *handle;

/* A call into libnspire that does not come back: when the calculator's link stands still its handshake waits up to
 * 10 times 60 s. After WAIT_S (CALC_NN_WAIT) without an answer the tool says so and ends (exit 1). */
#define WAIT_S 15
#define AFTER_S 5   /* the same once the command's work is done (its_done) */
static unsigned wait_s = WAIT_S;
static volatile sig_atomic_t exit_code = 1;
static void too_long(int sig)
{
    static const char m[] = "the calculator's link did not answer in time (docs/CALC-CHANNEL.md, \"The link's limit\")\n";
    (void) sig;
    if (write(2, m, sizeof m - 1) < 0) { }
    _exit(exit_code);
}

/* The command's work is done and its exit code known: what is still said to the calculator cannot change it, and
 * may not take long. (Standard output is written out here: _exit does not.) */
static void its_done(int code)
{
    fflush(stdout);
    exit_code = code;
    if (!wait_s || wait_s > AFTER_S) wait_s = AFTER_S;
}

/* On a CX II the disconnect waits for the calculator's answer as every packet does: up to 10 times 60 s. */
static void disconnect(void)
{
    alarm(wait_s);
    service_disconnect(handle);
    alarm(0);
}

static uint32_t be32(const uint8_t *b) { return (uint32_t) b[0] << 24 | (uint32_t) b[1] << 16 | (uint32_t) b[2] << 8 | b[3]; }
static void put32(uint8_t *b, uint32_t v) { b[0] = (uint8_t) (v >> 24); b[1] = (uint8_t) (v >> 16); b[2] = (uint8_t) (v >> 8); b[3] = (uint8_t) v; }

/* One request, one answer: 0 and the answer's length in *got, or 1 (said). An 'E' answer is said and is 1. */
static int ask(const uint8_t *req, size_t req_len, uint8_t *answer, size_t room, size_t *got)
{
    *got = 0;
    int trace = getenv("CALC_NN_TRACE") != NULL;
    if (trace) fprintf(stderr, "[write]");
    alarm(wait_s);
    int err = data_write(handle, (void *) req, req_len);
    if (trace) fprintf(stderr, "[write done %d][read]", err);
    if (!err) err = data_read(handle, answer, room, got);
    alarm(0);
    if (trace) fprintf(stderr, "[read done %d]\n", err);
    if (err) { fprintf(stderr, "the service did not answer: %s\n", nspire_strerror(err)); return 1; }
    if (!*got) { fprintf(stderr, "the service answered with nothing\n"); return 1; }
    if (answer[0] == 'E') { fprintf(stderr, "the service refused the request '%c' (error %d)\n", req[0], *got > 1 ? answer[1] : 0); return 1; }
    return 0;
}

static int do_ping(void)
{
    uint8_t a[64];
    size_t got;
    if (ask((const uint8_t *) "P", 1, a, sizeof a, &got)) return 1;
    if (got < 9 || memcmp(a, "Pndspire", 8)) { fprintf(stderr, "not the autotest's answer (%zu bytes)\n", got); return 1; }
    printf("ndspire %u\n", a[8]);
    if (a[8] != NN_VERSION) { fprintf(stderr, "the server speaks version %u, this tool %u\n", a[8], NN_VERSION); return 1; }
    return 0;
}

static int do_ping_quiet(void)
{
    uint8_t a[64];
    size_t got;
    return ask((const uint8_t *) "P", 1, a, sizeof a, &got) || got < 9;
}

static int do_status(void)
{
    uint8_t a[64];
    size_t got;
    if (ask((const uint8_t *) "S", 1, a, sizeof a, &got)) return 1;
    if (got < 18 || a[0] != 'S') { fprintf(stderr, "not a status (%zu bytes, '%c')\n", got, a[0]); return 1; }
    printf("state %s seq %lu total %lu file %lu jobs %lu\n", a[1] == NN_WAITING ? "waiting" : a[1] == NN_RUNNING ? "running" : "unknown",
           (unsigned long) be32(a + 2), (unsigned long) be32(a + 6), (unsigned long) be32(a + 10), (unsigned long) be32(a + 14));
    return 0;
}

/* The result, read into memory whole and only then written: a result that changes on the way is read again from
 * its start (the server answers 'B'), and nothing of a read that failed reaches FILE. */
static int do_result(const char *path, uint32_t want_seq)
{
    static uint8_t all[NN_RESULT_MOST], a[NN_ANSWER_MOST + 64];
    uint32_t chunk = 240, seq = want_seq, at = 0, total = 1;
    const char *c = getenv("CALC_NN_CHUNK");
    size_t got;
    int busy = 0;
    if (c && *c) chunk = (uint32_t) strtoul(c, NULL, 10);
    if (chunk < 1 || chunk > NN_CHUNK_MOST) { fprintf(stderr, "CALC_NN_CHUNK: 1 to %u\n", NN_CHUNK_MOST); return 2; }
    while (at < total) {
        uint8_t req[11] = { 'R' };
        put32(req + 1, seq);
        put32(req + 5, at);
        req[9] = (uint8_t) (chunk >> 8); req[10] = (uint8_t) chunk;
        if (ask(req, sizeof req, a, sizeof a, &got)) return 1;
        if (a[0] == 'B') {
            /* being written, none yet, or (with a seq) not that one. With SEQ given by the caller: no such result. */
            if (want_seq || ++busy > BUSY_TRIES) { fprintf(stderr, want_seq ? "the server does not hold result %lu\n" : "no result to read\n", (unsigned long) want_seq); return 3; }
            usleep(100000);
            seq = 0; at = 0; total = 1;
            continue;
        }
        if (a[0] != 'R' || got < NN_R_HEAD) { fprintf(stderr, "not a result's piece (%zu bytes, '%c')\n", got, a[0]); return 1; }
        uint32_t s = be32(a + 1), t = be32(a + 5), k = (uint32_t) got - NN_R_HEAD;
        if (seq && s != seq) { fprintf(stderr, "a piece of another result (%lu, asked %lu)\n", (unsigned long) s, (unsigned long) seq); return 1; }
        if (be32(a + 9) != at) { fprintf(stderr, "a late answer: the piece at %lu, asked for %lu\n", (unsigned long) be32(a + 9), (unsigned long) at); return 1; }
        if (t > NN_RESULT_MOST || (at && t != total)) { fprintf(stderr, "the result's length changed (%lu, was %lu)\n", (unsigned long) t, (unsigned long) total); return 1; }
        seq = s;
        total = t;
        if (!total) break;
        if (!k || k > total - at) { fprintf(stderr, "a piece of %lu bytes at %lu of %lu\n", (unsigned long) k, (unsigned long) at, (unsigned long) total); return 1; }
        memcpy(all + at, a + NN_R_HEAD, k);
        at += k;
    }
    if (!total) at = 0;
    FILE *out = path && strcmp(path, "-") ? fopen(path, "wb") : stdout;
    if (!out) { perror(path); return 2; }
    int bad = fwrite(all, 1, at, out) != at;
    if (out != stdout) bad |= fclose(out) != 0; else bad |= fflush(out) != 0;
    if (bad) { fprintf(stderr, "could not write the result\n"); return 2; }
    fprintf(stderr, "result %lu: %lu bytes\n", (unsigned long) seq, (unsigned long) at);
    /* The server may delete its file names of this result now. No answer, or 'E' from an older server: they stay,
     * and tools/calc_run.sh deletes them before its next job. */
    its_done(0);
    uint8_t req[5] = { 'D' };
    put32(req + 1, seq);
    alarm(wait_s);
    if (!data_write(handle, req, sizeof req)) data_read(handle, a, sizeof a, &got);
    alarm(0);
    return 0;
}

static int do_job(const char *path)
{
    static uint8_t text[NN_JOB_MOST + 2];
    uint8_t req[5 + JOB_PIECE], a[64];
    size_t got;
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return 2; }
    size_t n = fread(text, 1, sizeof text, f);
    fclose(f);
    if (!n || n > NN_JOB_MOST) { fprintf(stderr, "%s: a job is 1 to %u bytes (this is %s)\n", path, NN_JOB_MOST, n ? "longer" : "empty"); return 2; }
    for (size_t at = 0; at < n;) {
        size_t k = n - at < JOB_PIECE ? n - at : JOB_PIECE;
        req[0] = 'J';
        req[1] = (uint8_t) (at >> 8); req[2] = (uint8_t) at;
        req[3] = (uint8_t) (n >> 8); req[4] = (uint8_t) n;
        memcpy(req + 5, text + at, k);
        if (ask(req, 5 + k, a, sizeof a, &got)) return 1;
        if (a[0] == 'B') { fprintf(stderr, "the server holds a job it has not taken yet\n"); return 1; }
        if (a[0] != 'J' || got < 3 || (size_t) (a[1] << 8 | a[2]) != at + k) { fprintf(stderr, "the job's piece at %zu was not taken\n", at); return 1; }
        at += k;
    }
    fprintf(stderr, "job sent: %zu bytes\n", n);
    return 0;
}

/* A request of N bytes the server does not know ('X' and padding): its answer is 'E', which says a request of
 * that length reached the server's read. For testing the link, not the protocol. */
static int do_pad(const char *arg)
{
    uint8_t req[NN_REQUEST_MOST], a[64];
    size_t got, n = (size_t) strtoul(arg, NULL, 10);
    if (!n || n > sizeof req) { fprintf(stderr, "pad: 1 to %u bytes\n", (unsigned) sizeof req); return 2; }
    memset(req, 'x', sizeof req);
    req[0] = 'X';
    got = 0;
    alarm(wait_s);
    int err = data_write(handle, req, n);
    if (!err) err = data_read(handle, a, sizeof a, &got);
    alarm(0);
    if (err) { fprintf(stderr, "the service did not answer: %s\n", nspire_strerror(err)); return 1; }
    printf("pad %zu: answer of %zu bytes, '%c' %d\n", n, got, got ? a[0] : '?', got > 1 ? a[1] : -1);
    return 0;
}

/* N connections one after another in this one run (one handshake with the calculator): connect, a ping,
 * disconnect. For telling a limit on handshakes from one on connections (docs/CALC-CHANNEL.md, "The link's
 * limit"). Not yet run on a calculator. */
static int do_many(const char *arg)
{
    unsigned long n = strtoul(arg, NULL, 10), i;
    for (i = 0; i < n; i++) {
        if (i && service_connect(handle, NN_SID)) break;
        if (do_ping_quiet()) break;
        disconnect();
        fprintf(stderr, "\r%lu", i + 1);   /* (how far it came, when the next one never returns) */
    }
    fprintf(stderr, "\n");
    printf("many: %lu of %lu answered\n", i, n);
    return i == n ? 0 : 1;
}

int main(int argc, char **argv)
{
    const char *cmd = argc > 1 ? argv[1] : "";
    int known = !strcmp(cmd, "ping") || !strcmp(cmd, "status") || !strcmp(cmd, "result") || !strcmp(cmd, "job") || !strcmp(cmd, "pad") || !strcmp(cmd, "many");
    if (!known || ((!strcmp(cmd, "job") || !strcmp(cmd, "pad") || !strcmp(cmd, "many")) && argc != 3) || (strcmp(cmd, "job") && strcmp(cmd, "pad") && strcmp(cmd, "many") && strcmp(cmd, "result") && argc != 2) || argc > 4) {
        fprintf(stderr, "usage: calc_nn ping | status | result [FILE] [SEQ] | job FILE | pad N | many N\n");
        return 2;
    }
    int trace = getenv("CALC_NN_TRACE") != NULL;   /* (where a call that never returns was: the last word printed) */
    setvbuf(stderr, NULL, _IONBF, 0);
    if (getenv("CALC_NN_WAIT")) wait_s = (unsigned) strtoul(getenv("CALC_NN_WAIT"), NULL, 10);   /* (0: no limit) */
    signal(SIGALRM, too_long);
    if (trace) fprintf(stderr, "[init]");
    alarm(wait_s);
    int err = nspire_init(&handle);
    alarm(0);
    if (trace) fprintf(stderr, "[init done %d]", err);
    if (err) { fprintf(stderr, "connecting to the calculator: %s\n", nspire_strerror(err)); return 2; }
    int result = 1;
    if ((err = service_connect(handle, NN_SID))) fprintf(stderr, "service_connect: %s\n", nspire_strerror(err));
    else if (!strcmp(cmd, "ping")) result = do_ping();
    else if (!strcmp(cmd, "status")) result = do_status();
    else if (!strcmp(cmd, "result")) result = do_result(argc > 2 ? argv[2] : NULL, argc > 3 ? (uint32_t) strtoul(argv[3], NULL, 10) : 0);
    else if (!strcmp(cmd, "pad")) result = do_pad(argv[2]);
    else if (!strcmp(cmd, "many")) result = do_many(argv[2]);
    else result = do_job(argv[2]);
    its_done(result);
    disconnect();
    nspire_free(handle);
    return result;
}
