/* Independently replay the ARM frontend's draw requests on the native host. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/app/pacer.h"

int main(int argc, char **argv)
{
    if (argc != 3) return 2;
    char *end;
    long every = strtol(argv[2], &end, 10);
    if (!argv[2][0] || *end || every < 0 || every > 10) return 2;
    FILE *file = fopen(argv[1], "r");
    if (!file) return 1;
    pacer_t p;
    pacer_init(&p, (int)every);
    char line[160], hash[10];
    unsigned frame, ticks, requested, divisor, records = 0;
    int next = 1;
    while (fgets(line, sizeof line, file)) {
        if (sscanf(line, "%u %*u %u %u %u %9s", &frame, &ticks, &requested, &divisor, hash) != 5) return 1;
        int want = every ? frame % every == 0 : next;
        int delivered = strcmp(hash, "-") != 0;
        if (requested != (unsigned)want || divisor != (unsigned)p.n || delivered != want) {
            fprintf(stderr, "draw cadence differs at frame %u (ARM %u at 1/%u, PC %d at 1/%d)\n",
                    frame, requested, divisor, want, p.n);
            return 1;
        }
        pacer_frame(&p, delivered, ticks);
        next = pacer_draw_next(&p);
        records++;
    }
    fclose(file);
    if (!records) return 1;
    printf("PC pacer matched all %u ARM frame decisions\n", records);
    return 0;
}
