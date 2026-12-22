/* The calculator autotest's data channel: requests answered from memory (nn_proto.h). No library call that keeps
 * state, no allocation, nothing of the OS: nn_proto_request runs in the OS's task for a link connection. */
#include <string.h>
#include "nn_proto.h"

static uint32_t be32(const uint8_t *b) { return (uint32_t) b[0] << 24 | (uint32_t) b[1] << 16 | (uint32_t) b[2] << 8 | b[3]; }
static uint32_t be16(const uint8_t *b) { return (uint32_t) b[0] << 8 | b[1]; }
static void put32(uint8_t *b, uint32_t v) { b[0] = (uint8_t) (v >> 24); b[1] = (uint8_t) (v >> 16); b[2] = (uint8_t) (v >> 8); b[3] = (uint8_t) v; }
static void put16(uint8_t *b, uint32_t v) { b[0] = (uint8_t) (v >> 8); b[1] = (uint8_t) v; }

static size_t error(nn_proto_t *p, uint8_t *out, uint8_t code)
{
    p->bad++;
    out[0] = 'E';
    out[1] = code;
    return 2;
}

static size_t busy(nn_proto_t *p, uint8_t *out)
{
    p->busy++;
    out[0] = 'B';
    return 1;
}

static size_t status(nn_proto_t *p, uint8_t *out)
{
    uint32_t seq, total, file;
    /* the three as one result's: read again if the main task changed it meanwhile (a few tries: it is short) */
    for (int i = 0; ; i++) {
        seq = p->seq; total = p->total; file = p->file;
        if (!(seq & 1) && seq == p->seq) break;
        if (i == 3) { seq = 0; total = 0; file = 0; break; }   /* being written: none to read yet */
    }
    out[0] = 'S';
    out[1] = (uint8_t) p->state;
    put32(out + 2, seq);
    put32(out + 6, total);
    put32(out + 10, file);
    put32(out + 14, p->jobs);
    return 18;
}

static size_t result(nn_proto_t *p, const uint8_t *req, size_t n, uint8_t *out)
{
    if (n < 11) return error(p, out, NN_E_SHORT);
    uint32_t want_seq = be32(req + 1), at = be32(req + 5), want = be16(req + 9);
    uint32_t seq = p->seq, total = p->total;
    if ((seq & 1) || !seq || (want_seq && want_seq != seq)) return busy(p, out);
    if (total > NN_RESULT_MOST) total = NN_RESULT_MOST;
    if (!want) return error(p, out, NN_E_RANGE);
    if (want > NN_CHUNK_MOST) want = NN_CHUNK_MOST;
    uint32_t k = at < total ? total - at : 0;
    if (k > want) k = want;
    memcpy(out + NN_R_HEAD, p->result + (k ? at : 0), k);
    if (p->seq != seq) return busy(p, out);   /* changed under the copy: not sent */
    out[0] = 'R';
    put32(out + 1, seq);
    put32(out + 5, total);
    put32(out + 9, at);
    return NN_R_HEAD + k;
}

static size_t job(nn_proto_t *p, const uint8_t *req, size_t n, uint8_t *out)
{
    if (n < 5) return error(p, out, NN_E_SHORT);
    uint32_t at = be16(req + 1), total = be16(req + 3), k = (uint32_t) n - 5;
    if (p->job_ready) return busy(p, out);
    if (!total || total > NN_JOB_MOST || !k) return error(p, out, NN_E_RANGE);
    if (at == 0) { p->job_len = 0; p->job_total = total; }
    if (at != p->job_len || total != p->job_total) return error(p, out, NN_E_ORDER);
    if (k > total - at) return error(p, out, NN_E_RANGE);
    memcpy(p->job + at, req + 5, k);
    p->job_len = at + k;
    out[0] = 'J';
    put16(out + 1, p->job_len);
    if (p->job_len == total) {
        p->job[total] = 0;
        p->job_ready = 1;   /* the main task's from here */
    }
    return 3;
}

static size_t done(nn_proto_t *p, const uint8_t *req, size_t n, uint8_t *out)
{
    if (n < 5) return error(p, out, NN_E_SHORT);
    uint32_t seq = be32(req + 1);
    if (!seq || (seq & 1)) return error(p, out, NN_E_RANGE);   /* (never a result's number) */
    if (seq != p->seq) return busy(p, out);
    p->done = seq;
    out[0] = 'D';
    return 1;
}

static size_t command(nn_proto_t *p, const uint8_t *req, size_t n, uint8_t *out)
{
    if (n < 2) return error(p, out, NN_E_SHORT);
    if (n - 1 > NN_CMD_MOST) return error(p, out, NN_E_RANGE);
    if (p->cmd_ready) return busy(p, out);
    memcpy(p->cmd, req + 1, n - 1);
    p->cmd[n - 1] = 0;
    uint32_t c = p->cmd_n + 1;
    p->cmd_n = c ? c : 1;
    out[0] = 'C';
    put32(out + 1, p->cmd_n);
    p->cmd_ready = 1;   /* the main task's from here */
    return 5;
}

static size_t answer(nn_proto_t *p, const uint8_t *req, size_t n, uint8_t *out)
{
    if (n < 5) return error(p, out, NN_E_SHORT);
    uint32_t want = be32(req + 1), k = 0;
    if (!want) return error(p, out, NN_E_RANGE);
    if (want != p->reply_n) return busy(p, out);
    while (k < NN_CMD_MOST && p->reply[k]) k++;
    out[0] = 'A';
    put32(out + 1, want);
    memcpy(out + 5, p->reply, k);
    return 5 + k;
}

size_t nn_proto_request(nn_proto_t *p, const uint8_t *req, size_t n, uint8_t *out)
{
    p->reqs++;
    if (!n) return error(p, out, NN_E_SHORT);
    switch (req[0]) {
    case 'P':
        out[0] = 'P';
        memcpy(out + 1, "ndspire", 7);
        out[8] = NN_VERSION;
        return 9;
    case 'S': return status(p, out);
    case 'R': return result(p, req, n, out);
    case 'J': return job(p, req, n, out);
    case 'D': return done(p, req, n, out);
    case 'C': return command(p, req, n, out);
    case 'A': return answer(p, req, n, out);
    default:  return error(p, out, NN_E_UNKNOWN);
    }
}

void nn_seq_start(nn_proto_t *p, uint32_t seconds) { p->seq = seconds << 1 | 1; }   /* (odd: none to read yet) */

void nn_result_begin(nn_proto_t *p)
{
    p->seq |= 1;
    p->total = 0;
    p->file = 0;
}

void nn_result_end(nn_proto_t *p, uint32_t held, uint32_t file)
{
    p->total = held > NN_RESULT_MOST ? NN_RESULT_MOST : held;
    p->file = file;
    uint32_t next = (p->seq | 1) + 1;
    p->seq = next ? next : 2;   /* (even, and never 0: 0 says "no result") */
}

int nn_job_take(nn_proto_t *p, char *text, size_t room)
{
    if (!p->job_ready) return 0;
    uint32_t n = p->job_total;
    if (n > NN_JOB_MOST) n = NN_JOB_MOST;
    if (room) {
        if (n > room - 1) n = (uint32_t) (room - 1);
        memcpy(text, p->job, n);
        text[n] = 0;
    }
    p->job_len = 0;
    p->job_total = 0;
    p->job_ready = 0;   /* the callback's again */
    return room != 0;
}

int nn_cmd_take(nn_proto_t *p, char *text)
{
    if (!p->cmd_ready) return 0;
    memcpy(text, p->cmd, NN_CMD_MOST + 1);
    text[NN_CMD_MOST] = 0;
    return 1;   /* (held until its answer: cmd_n is still its number then) */
}

void nn_cmd_reply(nn_proto_t *p, const char *text)
{
    uint32_t k = 0;
    p->reply_n = 0;
    while (k < NN_CMD_MOST && text[k]) { p->reply[k] = text[k]; k++; }
    p->reply[k] = 0;
    p->reply_n = p->cmd_n;
    p->cmd_ready = 0;   /* the callback's again */
}
