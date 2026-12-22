/* The calculator autotest's data channel: what a request is answered with (src/fe/tns_autotest.c runs it inside the
 * OS's link, tools/calc_nn.c is the PC's side, docs/CALC-CHANNEL.md the working document). Nothing here knows the OS:
 * only memory. So the calculator's service callback may call nn_proto_request (it is run by the OS in a task of its
 * own, where no library state and no syscall is safe), and the PC's unit test (tests/suites/nn_proto) runs the same
 * code.
 *
 * One request, one answer, each in one link packet. Numbers are big-endian. A request is under 255 bytes (the small
 * packet of every calculator); an answer is as long as the PC asked for, NN_CHUNK_MOST at most.
 *
 *   'P'                              -> 'P' "ndspire" version:1
 *   'S'                              -> 'S' state:1 seq:4 total:4 file:4 jobs:4
 *                                       state NN_WAITING or NN_RUNNING. seq names the result held: it changes with
 *                                       every result, and is 0 when there is none. total: its bytes held here;
 *                                       file: the result file's bytes (more than total: the end is only on the
 *                                       calculator). jobs: jobs run since the start.
 *   'R' seq:4 at:4 want:2            -> 'R' seq:4 total:4 at:4 bytes   up to want bytes of result seq from at (seq
 *                                       0: of the result held now; the answer says which). No bytes: at is at the
 *                                       end. at is said again so that the PC can tell a late answer to an earlier
 *                                       request from the one it waits for.
 *                                    -> 'B'                       the result is being changed, or is not seq any more
 *   'J' at:2 total:2 bytes           -> 'J' have:2                a piece of a job's text (at 0 starts one, total
 *                                       1..NN_JOB_MOST, pieces in order); have is what is held. With have == total
 *                                       the job is the main task's to take (nn_job_take) and run.
 *                                    -> 'B'                       a job is held and not taken yet
 *   'D' seq:4                        -> 'D'                       the PC has result seq whole: the server may drop the
 *                                       other copy it made for the PC (the file names)
 *                                    -> 'B'                       seq is not the result held
 *   'C' text                         -> 'C' n:4                a command (1..NN_CMD_MOST characters, tns_autotest.c's
 *                                       cmd_run) for the main task, "quit" among them; n names its answer
 *                                    -> 'B'                       one is held and not taken yet
 *   'A' n:4                          -> 'A' n:4 text           command n's answer
 *                                    -> 'B'                       not answered yet, or n is not the last one
 *   anything else, or one of these cut short or out of place -> 'E' code:1 (NN_E_*)
 *
 * Two tasks use one nn_proto_t: the callback's (nn_proto_request) and the server's main task (the rest). The result
 * is guarded as a sequence lock: seq is odd while the main task changes it, and a read that saw it change is answered
 * 'B' (the PC asks again). The job's text is the callback's until it is whole (job_ready), then the main task's until
 * it has taken it. */
#ifndef NN_PROTO_H
#define NN_PROTO_H
#include <stddef.h>
#include <stdint.h>

#define NN_VERSION      3        /* 2: 'R' answers say their at; 3: 'C' and 'A', and no file names of a job sent by 'J' */
#define NN_R_HEAD       13u      /* an 'R' answer's bytes before the result's */
#define NN_RESULT_MOST  65536u
#define NN_JOB_MOST     2046u    /* as a job file's (tns_autotest.c) */
#define NN_CHUNK_MOST   1400u    /* a result's bytes in one answer (a CX II's link packet takes 1440) */
#define NN_ANSWER_MOST  (NN_R_HEAD + NN_CHUNK_MOST)
#define NN_REQUEST_MOST 254u
#define NN_CMD_MOST     63u

enum { NN_WAITING = 0, NN_RUNNING = 1 };
enum { NN_E_UNKNOWN = 1, NN_E_SHORT = 2, NN_E_RANGE = 3, NN_E_ORDER = 4 };

typedef struct {
    /* the result (the main task writes, between nn_result_begin and nn_result_end) */
    volatile uint32_t seq, total, file;
    char result[NN_RESULT_MOST];
    /* a job on its way in (the callback writes until job_ready, then the main task) */
    volatile int job_ready;
    uint32_t job_len, job_total;
    char job[NN_JOB_MOST + 1];
    /* said in 'S' (the main task writes) */
    volatile uint32_t state, jobs;
    /* counted by the callback, read by the main task */
    volatile uint32_t reqs, bad, busy;
    /* the seq the PC said it has ('D'; the main task puts it back to 0 when it has seen it) */
    volatile uint32_t done;
    /* a command (the callback writes until cmd_ready, then the main task) and the last answer (the main task's) */
    volatile int cmd_ready;
    volatile uint32_t cmd_n, reply_n;
    char cmd[NN_CMD_MOST + 1], reply[NN_CMD_MOST + 1];
} nn_proto_t;

/* The callback's. The answer to request req (n bytes) into out (room NN_ANSWER_MOST): its length, never 0. */
size_t nn_proto_request(nn_proto_t *p, const uint8_t *req, size_t n, uint8_t *out);

/* The main task's, once, before its first result: seqs go on from the clock's seconds (two a second), so that a server
 * started again does not give its first result the number the one before gave its own: the PC tells results by it. */
void nn_seq_start(nn_proto_t *p, uint32_t seconds);
/* The main task's. A new result: nn_result_begin, then up to NN_RESULT_MOST bytes into p->result, then
 * nn_result_end with their count and the whole result's length. */
void nn_result_begin(nn_proto_t *p);
void nn_result_end(nn_proto_t *p, uint32_t held, uint32_t file);
/* A whole job that came: its text (ended with a 0) into text, 1; none: 0. room: NN_JOB_MOST + 1 or more. */
int nn_job_take(nn_proto_t *p, char *text, size_t room);
/* A command that came: its text into text (room NN_CMD_MOST + 1), 1; none: 0. Then its answer (cut at NN_CMD_MOST). */
int nn_cmd_take(nn_proto_t *p, char *text);
void nn_cmd_reply(nn_proto_t *p, const char *text);
#endif
