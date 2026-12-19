/* Calculator autotest (make tns-autotest): the headless runner (src/fe/headless_main.c, the same source as the PC
 * and arm-qemu builds) on the calculator, driven by a job file instead of a command line, so a PC script
 * (tools/calc_run.sh) can send the job over USB, have it run, and fetch the result without anyone reading the screen.
 *
 * Files, all in the folder the program is in (the OS adds .tns to every name):
 *   ndspire_autotest_job.txt.tns      the job: the headless runner's arguments, ROM first, then FRAMES, then key=value
 *                                     (headless_main.c's list). White space separates them; a line starting with # is
 *                                     a comment. Relative paths (the ROM, args=, out=, loadstate=, savestate=N:, wav=)
 *                                     are taken from this folder. One job per run: the runner keeps its settings in
 *                                     globals, so a second job in the same run would inherit the first's.
 *   ndspire_autotest_result.txt.tns   written: "autotest_begin", "mhz N", the runner's standard output, then
 *                                     "exit N" and "autotest_end". No "autotest_end": the run did not finish.
 *   ndspire_autotest_err.txt.tns      the runner's standard error.
 *   ndspire_autotest_running.tns      marker, present while a job runs. Found at start (the last run froze or
 *                                     crashed): nothing runs, the result says "status previous_run_did_not_end" and the
 *                                     marker is removed, so a startup-folder setup cannot loop on a crashing job.
 *
 * No message box is shown on the way (a box waits for a key); only when there is no job file. Speed numbers are not
 * printed: run on battery and use the frontend's Speed test for those (USB power caps the clock at 288 MHz). */
#include <os.h>
#include <libndls.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int headless_main(int argc, char **argv);   /* headless_main.c, compiled with -Dmain=headless_main */

#define REG(a) (*(volatile uint32_t *) (a))
#define JOB_NAME    "ndspire_autotest_job.txt.tns"
#define RESULT_NAME "ndspire_autotest_result.txt.tns"
#define ERR_NAME    "ndspire_autotest_err.txt.tns"
#define MARK_NAME   "ndspire_autotest_running.tns"
#define MAX_ARGS    128

static char dir[256];
static char mark[300];
static int done;

/* the runner leaves with exit() on a few errors: the result still ends and the marker goes */
static void at_exit(void)
{
    if (done) return;
    printf("exit via_exit\nautotest_end\n");
    fflush(stdout);
    remove(mark);
}

static void path_in_dir(char *out, size_t n, const char *name)
{
    snprintf(out, n, "%s%s", dir, name);
}

static int file_exists(const char *p)
{
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

/* A copy of s with a relative path made absolute against dir (Ndless's fopen wants absolute paths). */
static char *abs_path(const char *s)
{
    size_t n = strlen(dir) + strlen(s) + 1;
    char *p = malloc(n);
    if (p) snprintf(p, n, "%s%s", s[0] == '/' ? "" : dir, s);
    return p;
}

/* key=value arguments whose value is a path, and savestate=N:PATH */
static char *resolve_arg(const char *a)
{
    static const char *const keys[] = { "args=", "out=", "loadstate=", "wav=", "cpustats=", NULL };
    for (int i = 0; keys[i]; i++) {
        size_t k = strlen(keys[i]);
        if (!strncmp(a, keys[i], k)) {
            char *v = abs_path(a + k), *r = v ? malloc(k + strlen(v) + 1) : NULL;
            if (r) { memcpy(r, a, k); strcpy(r + k, v); }
            free(v);
            return r;
        }
    }
    if (!strncmp(a, "savestate=", 10)) {
        const char *c = strchr(a + 10, ':');
        if (c && c[1]) {
            size_t k = (size_t) (c + 1 - a);
            char *v = abs_path(c + 1), *r = v ? malloc(k + strlen(v) + 1) : NULL;
            if (r) { memcpy(r, a, k); strcpy(r + k, v); }
            free(v);
            return r;
        }
    }
    return strdup(a);
}

/* Reads the job into argv (argv[0] = "headless"); returns argc, or -1. */
static int read_job(const char *path, char **argv)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    int argc = 0;
    argv[argc++] = "headless";
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == '#') continue;
        for (char *t = strtok(s, " \t\r\n"); t; t = strtok(NULL, " \t\r\n")) {
            if (argc == MAX_ARGS - 1) { fclose(f); return -1; }
            argv[argc] = argc == 1 ? abs_path(t) : resolve_arg(t);   /* argv[1] is the ROM */
            if (!argv[argc]) { fclose(f); return -1; }
            argc++;
        }
    }
    fclose(f);
    argv[argc] = NULL;
    return argc;
}

/* make tns links with --wrap=abort (the frontend's own puts the LCD and timer back): here the result says so and
 * exit() runs at_exit; the runner never touches the LCD or the timer */
void __wrap_abort(void)
{
    printf("status abort\n");
    exit(1);
}

int main(int argc, char **argv)
{
    char job[300], result[300], err[300];
    static char *jargv[MAX_ARGS];

    snprintf(dir, sizeof dir, "%s", argc > 0 ? argv[0] : "");
    char *slash = strrchr(dir, '/');
    if (slash) slash[1] = 0; else dir[0] = 0;
    path_in_dir(job, sizeof job, JOB_NAME);
    path_in_dir(result, sizeof result, RESULT_NAME);
    path_in_dir(err, sizeof err, ERR_NAME);
    path_in_dir(mark, sizeof mark, MARK_NAME);

    if (!file_exists(job)) {
        show_msgbox("ndspire autotest", "No job: put " JOB_NAME " next to this program (tools/calc_run.sh does).");
        return 0;
    }
    if (!freopen(result, "wb", stdout)) return 0;
    printf("autotest_begin\n");
    if (file_exists(mark)) {
        remove(mark);
        printf("status previous_run_did_not_end\nautotest_end\n");
        fflush(stdout);
        return 0;
    }
    if (!is_cx2) {
        printf("status not_cx2\nautotest_end\n");
        fflush(stdout);
        return 0;
    }
    printf("mhz %u\n", (unsigned) (((REG(0x90140030) >> 24) & 0x3F) * 12));   /* as tns_main.c's measure_mhz */
    int jargc = read_job(job, jargv);
    if (jargc < 3) {
        printf("status bad_job\nautotest_end\n");
        fflush(stdout);
        return 0;
    }
    FILE *m = fopen(mark, "wb");
    if (m) fclose(m);
    atexit(at_exit);
    freopen(err, "wb", stderr);
    fflush(stdout);   /* the header is on flash before the run, should it freeze */

    int rc = headless_main(jargc, jargv);
    done = 1;

    printf("exit %d\nautotest_end\n", rc);
    fflush(stdout);
    fflush(stderr);
    remove(mark);   /* stdout and stderr stay open: closing them hung the quit on the calculator (the C library's
                     * exit still uses them) */
    return 0;
}
