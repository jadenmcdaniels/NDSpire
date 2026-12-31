/* Each video kernel's output equals its C reference (host), the ARM build's output hash equals the host's,
 * and its instruction count under the ARM926 plugin is within 2% of tools/bench/counts.txt. */
#include <string.h>
#include "check.h"
#include "kernels.h"
#include "plugtest.h"

void suite_run(void)
{
    uint32_t host_hash[32];
    bench_init();
    for (int i = 0; i < n_kernels; i++) {
        const kernel_t *k = &kernels[i];
        uint32_t hf, hr;
        bench_clear_out(k);
        k->fast();
        hf = fnv_bytes(k->out(), k->out_bytes);
        bench_clear_out(k);
        k->ref();
        hr = fnv_bytes(k->out(), k->out_bytes);
        if (hf != hr)
            printf("  kernel %s: fast %08x ref %08x\n", k->name, hf, hr);
        CHECK(hf == hr);
        host_hash[i] = hf;
    }

    /* ARM run under the plugin: tools/bench/bench.sh prints "name instructions cycles hash" */
    FILE *p = popen("BUILD='" NDSPIRE_BUILD_DIR "' tools/bench/bench.sh 2>&1", "r");
    FILE *c = fopen("tools/bench/counts.txt", "r");
    char line[256], name[64], hash[32];
    long insns, cyc;
    int seen = 0;
    CHECK(p != NULL && c != NULL);
    if (!p || !c)
        return;
    while (fgets(line, sizeof line, p)) {
        if (sscanf(line, "%63s %ld %ld %31s", name, &insns, &cyc, hash) != 4)
            continue;
        for (int i = 0; i < n_kernels; i++) {
            if (strcmp(name, kernels[i].name))
                continue;
            char exp[32];
            snprintf(exp, sizeof exp, "%08x", (unsigned) host_hash[i]);
            CHECK(!strcmp(exp, hash));
            long want = -1, got;
            char cl[256], cn[64];
            rewind(c);
            while (fgets(cl, sizeof cl, c))
                if (sscanf(cl, "%63s %ld", cn, &got) == 2 && !strcmp(cn, name))
                    want = got;
            if (want < 0 || insns < want * 98 / 100 || insns > want * 102 / 100)
                printf("  kernel %s: %ld instructions, committed %ld\n", name, insns, want);
            CHECK(want > 0 && insns >= want * 98 / 100 && insns <= want * 102 / 100);
            seen++;
        }
    }
    pclose(p);
    fclose(c);
    CHECK(seen == n_kernels);
}
