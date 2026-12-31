/* Helpers for the plugin suites (host side): build the test programs, run one under qemu-arm with the ARM926
 * plugin, read the plugin's output file. Tests run from the repo root. */
#ifndef PLUGTEST_H
#define PLUGTEST_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

#define PT_QEMU "qemu-arm"   /* last resort: PT_QEMU in the environment, else ~/nspire/build/tools/qemu-plugins/... */
#ifndef NDSPIRE_BUILD_DIR
#define NDSPIRE_BUILD_DIR "build"
#endif
#define PT_PLUGIN NDSPIRE_BUILD_DIR "/speed/arm926.so"
#define PT_PROGS NDSPIRE_BUILD_DIR "/plugin_tests/progs.elf"

static int pt_sh(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static int pt_sh(const char *fmt, ...)
{
    char cmd[2048];
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    vsnprintf(cmd, sizeof cmd, fmt, ap);
    __builtin_va_end(ap);
    return system(cmd);
}

/* Builds the plugin and the test programs (make rules in the root Makefile) in this suite's build folder: 0 on success */
static int pt_build(void)
{
    return pt_sh("make -s BUILD='%s' %s %s >/dev/null 2>&1", NDSPIRE_BUILD_DIR, PT_PLUGIN, PT_PROGS);
}

/* Address (hex digits as a string) of a symbol in the test programs */
static int pt_sym(const char *sym, char *out, size_t n)
{
    char cmd[256], line[256];
    FILE *p;
    snprintf(cmd, sizeof cmd, "arm-none-eabi-nm %s", PT_PROGS);
    p = popen(cmd, "r");
    out[0] = 0;
    if (!p)
        return -1;
    while (fgets(line, sizeof line, p)) {
        char addr[32], type, name[128];
        if (sscanf(line, "%31s %c %127s", addr, &type, name) == 3 && !strcmp(name, sym))
            snprintf(out, n, "%s", addr);
    }
    pclose(p);
    return out[0] ? 0 : -1;
}

static const char *pt_qemu(void)
{
    static char buf[512];
    const char *q = getenv("PT_QEMU");
    if (q && *q)
        return q;
    const char *h = getenv("HOME");
    if (h && *h) {
        snprintf(buf, sizeof buf, "%s/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm", h);
        FILE *f = fopen(buf, "rb");
        if (f) { fclose(f); return buf; }
    }
    return PT_QEMU;
}

/* Runs program PROG ('0'..'4') with the plugin: "mark=...,out=OUT" plus EXTRA (starting with a comma, or ""). */
static int pt_run(char prog, const char *out, const char *extra)
{
    char mark[32];
    if (pt_sym("mark", mark, sizeof mark))
        return -1;
    return pt_sh("tools/speed/qemu_guest.sh %s -cpu arm926 -plugin %s,mark=%s,out=%s%s -- %s '%c' >/dev/null 2>&1", pt_qemu(), PT_PLUGIN, mark,
                 out, extra, PT_PROGS, prog);
}

/* The Nth (0-based) number after the first token of the line that starts with KEY; -1 if absent.
 * "cycles 5 instructions 6 ..." : pt_field(f, "cycles", "instructions") reads the value after a label */
static int64_t pt_value(const char *file, const char *key, const char *label, int index)
{
    char line[65536];
    FILE *f = fopen(file, "r");
    int64_t v = -1;
    if (!f)
        return -1;
    while (fgets(line, sizeof line, f)) {
        char *save, *t;
        if (strncmp(line, key, strlen(key)) || line[strlen(key)] != ' ')
            continue;
        t = strtok_r(line, " \n", &save);
        if (label) {
            while ((t = strtok_r(NULL, " \n", &save)) && strcmp(t, label))
                ;
            if (!t)
                break;
            t = strtok_r(NULL, " \n", &save);
            if (t)
                v = strtoll(t, NULL, 10);
            break;
        }
        for (int i = 0; i <= index; i++)
            t = strtok_r(NULL, " \n", &save);
        if (t)
            v = strtoll(t, NULL, 10);
        break;
    }
    fclose(f);
    return v;
}
#endif
