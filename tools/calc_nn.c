/* EXPERIMENT, the PC side of the calculator autotest's data channel (src/fe/tns_autotest.c, "EXPERIMENT (cmd nn)"):
 * connects to the server's own service in the calculator's link and reads the last result whole, with no file names.
 *
 *   calc_nn ping            "ndspire" if the service answers
 *   calc_nn result [FILE]   the last job's result, to FILE or standard output
 *
 * Exit: 0 done, 1 the service did not answer, 2 usage or no calculator.
 *
 * Built against libnspire's source (https://github.com/Vogtinator/libnspire), whose service and data layers are not
 * in its installed header: make calc-nn LIBNSPIRE=/path/to/libnspire */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nspire.h"
#include "handle.h"
#include "service.h"
#include "data.h"

#define NN_SID 0x4E44

static nspire_handle_t *handle;

static int ask(const uint8_t *req, size_t req_len, uint8_t *answer, size_t room, size_t *got)
{
    int err = data_write(handle, (void *) req, req_len);
    if (!err) err = data_read(handle, answer, room, got);
    if (err) fprintf(stderr, "the service did not answer: %s\n", nspire_strerror(err));
    return err;
}

int main(int argc, char **argv)
{
    uint8_t answer[2048];
    size_t got = 0;
    int result = 1;
    if (argc < 2 || (strcmp(argv[1], "ping") && strcmp(argv[1], "result"))) {
        fprintf(stderr, "usage: calc_nn ping | result [FILE]\n");
        return 2;
    }
    int err = nspire_init(&handle);
    if (err) { fprintf(stderr, "connecting to the calculator: %s\n", nspire_strerror(err)); return 2; }
    if ((err = service_connect(handle, NN_SID))) {
        fprintf(stderr, "service_connect: %s\n", nspire_strerror(err));
    } else if (!strcmp(argv[1], "ping")) {
        if (!ask((const uint8_t *) "P", 1, answer, sizeof answer, &got)) {
            printf("%.*s\n", (int) got, (const char *) answer);
            result = !(got == 7 && !memcmp(answer, "ndspire", 7));
        }
    } else {
        FILE *out = argc > 2 ? fopen(argv[2], "wb") : stdout;
        uint32_t at = 0, total = 1;
        if (!out) { perror(argv[2]); nspire_free(handle); return 2; }
        result = 0;
        while (at < total) {
            uint8_t req[5] = { 'R', (uint8_t) (at >> 24), (uint8_t) (at >> 16), (uint8_t) (at >> 8), (uint8_t) at };
            if (ask(req, sizeof req, answer, sizeof answer, &got) || got <= 4) { result = 1; break; }   /* (no bytes past the 4: it would not end) */
            total = (uint32_t) answer[0] << 24 | (uint32_t) answer[1] << 16 | (uint32_t) answer[2] << 8 | answer[3];
            fwrite(answer + 4, 1, got - 4, out);
            at += (uint32_t) (got - 4);
        }
        if (out != stdout) fclose(out);
        if (!result) fprintf(stderr, "%lu bytes\n", (unsigned long) at);
    }
    service_disconnect(handle);
    nspire_free(handle);
    return result;
}
