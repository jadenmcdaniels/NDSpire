/* Runs every kernel once, each between two marks for the plugin (mark=bench_mark: the frame lines of the
 * plugin's output, every third one, are the kernels' instruction counts), and prints "KERNEL name hash". */
#include <stdio.h>
#include "kernels.h"

void __attribute__((noinline)) bench_mark(void) { __asm__ volatile("" ::: "memory"); }

int main(void)
{
    bench_init();
    for (int i = 0; i < n_kernels; i++) {
        const kernel_t *k = &kernels[i];
        bench_clear_out(k);
        bench_mark();
        k->fast();
        bench_mark();
        printf("KERNEL %s %08x\n", k->name, (unsigned) fnv_bytes(k->out(), k->out_bytes));
        bench_mark();
    }
    bench_mark();
    return 0;
}
