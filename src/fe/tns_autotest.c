/* Calculator autotest server (make tns-autotest): the headless runner (src/fe/headless_main.c, the same source as the
 * PC and arm-qemu builds) on the calculator, run job after job from files a PC sends over USB (tools/calc_run.sh), so
 * after one start by hand no one has to touch the calculator.
 *
 * Between jobs the program sleeps in the OS (nspire_os_sleep, gpSP's and ND Screen Mirror's TCC_Sleep), so the OS's
 * own USB link keeps working and nspire-link can put and get files while it waits. During a job the OS gets no time:
 * the calculator does not answer USB until the job ends. Each job runs under the SP805 watchdog
 * (measured against the real-time clock; see wd_calibrate): a job that hangs restarts the calculator.
 *
 * Files, all in the folder the program is in (the OS adds .tns to every name):
 *   ndspire_autotest_job.txt.tns      sent by the PC: the headless runner's arguments, ROM first, then FRAMES, then
 *                                     key=value (headless_main.c's list). White space separates them; a line starting
 *                                     with # is a comment. Relative paths (the ROM, args=, out=, loadstate=,
 *                                     savestate=N:, wav=, cpustats=) are taken from this folder. timeout=SECONDS is
 *                                     the program's own (the watchdog's time, default 600), not passed on. The server
 *                                     deletes the job when it takes it.
 *   ndspire_autotest_result.txt.tns   written whole when the job ends (written as ..._part first, then renamed, so a
 *                                     PC never reads half of one): "autotest_begin", "mhz N", the runner's standard
 *                                     output, "exit N", "autotest_end".
 *   ndspire_autotest_err.txt.tns      the runner's standard error, written before the result appears.
 *   ndspire_autotest_ping.tns         sent by the PC; deleted by the server within about a second: it is up.
 *   ndspire_autotest_quit.tns         sent by the PC: the server quits (as does the Esc key).
 *   ndspire_autotest_running.tns      marker holding the job, present while a job runs. Found at start (the job hung
 *                                     and the watchdog restarted the calculator, or it crashed): a result
 *                                     "status previous_run_did_not_end" with the job is written, the marker removed,
 *                                     and the server goes on. A job file found at start is run as the first job.
 *
 * Between jobs the runner's own globals (headless_main.c's statics) are put back as loaded: its .data and .bss are
 * renamed hl_data and hl_bss when it is compiled (mk/tns.mk) and copied back before each job. The core's switches
 * that the runner sets from arguments (nds_r3d_mode and the like) are not: a job that depends on one names it.
 *
 * No message box on the way (a box waits for a key). Speed numbers are not printed: USB power caps the clock at
 * 288 MHz; use the frontend's Speed test on battery for those. */
#include <os.h>
#include <libndls.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ptimer.h"
#include "nspire_os.h"

int headless_main(int argc, char **argv);   /* headless_main.c, compiled with -Dmain=headless_main */

#define REG(a) (*(volatile uint32_t *) (a))
#define JOB_NAME    "ndspire_autotest_job.txt.tns"
#define RESULT_NAME "ndspire_autotest_result.txt.tns"
#define PART_NAME   "ndspire_autotest_result_part.txt.tns"
#define IDLE_NAME   "ndspire_autotest_idle.txt.tns"
#define IDLE2_NAME  "ndspire_autotest_idle2.txt.tns"
#define ERR_NAME    "ndspire_autotest_err.txt.tns"
#define MARK_NAME   "ndspire_autotest_running.tns"
#define PING_NAME   "ndspire_autotest_ping.tns"
#define QUIT_NAME   "ndspire_autotest_quit.tns"
#define MAX_ARGS    128
#define DEFAULT_TIMEOUT_S 600
#define SLEEPS_PER_CHECK  50          /* OS ticks (10 ms) between looks at the files */

static char dir[256];
static char p_job[300], p_result[300], p_part[300], p_idle[300], p_idle2[300], p_err[300], p_mark[300], p_ping[300], p_quit[300];
static int in_job;

/* The watchdog during a job (the SP805 at 0x90060000; nspire_os.c's names). Its speed is measured once, at start,
 * against the real-time clock's seconds (0x90090000, its own 32 kHz crystal): the SP804 timer nspire_ticks follows
 * may not be ours to read (then its ticks only count calls, and nspire_os_backstop_arm's measure against them made a
 * "60 s" watchdog fire within a frame, restarting the calculator in a healthy job). Armed for WATCHDOG_S (reset at the
 * second time-out, so the load is half of it), fed at every frame (headless_frame_hook) while the job is inside its
 * timeout by the same clock. A job that makes no frame for WATCHDOG_S, or runs past its timeout, restarts the
 * calculator. */
#define WATCHDOG_S 60u
#define RTC_S      (*(volatile uint32_t *) 0x90090000)
#define WD_LOAD    0x90060000u
#define WD_VALUE   0x90060004u
#define WD_CONTROL 0x90060008u
#define WD_INTCLR  0x9006000Cu
#define WD_LOCK    0x90060C00u
#define WD_KEY     0x1ACCE551u
static uint32_t wd_per_s, job_s0, job_timeout_s, frames_seen;

static int rtc_next_second(void)   /* waits for the RTC's next second (bounded); 1 when it came */
{
    uint32_t s0 = RTC_S;
    for (uint32_t i = 0; i < 400000000u; i++)
        if (RTC_S != s0) return 1;
    return 0;
}

static void wd_calibrate(void)
{
    REG(WD_LOCK) = WD_KEY;
    REG(WD_CONTROL) = 0;
    REG(WD_LOAD) = 0xFFFFFFFFu;
    REG(WD_INTCLR) = 1;
    REG(WD_CONTROL) = 1;   /* counting, no reset */
    uint32_t v0 = 0, v1 = 0;
    if (rtc_next_second()) { v0 = REG(WD_VALUE); if (rtc_next_second()) v1 = REG(WD_VALUE); }
    REG(WD_CONTROL) = 0;
    REG(WD_LOCK) = 0;
    wd_per_s = v0 > v1 && v1 ? v0 - v1 : 0;
}

static void wd_arm(void)
{
    if (!wd_per_s) return;
    uint64_t load = (uint64_t) wd_per_s * WATCHDOG_S / 2;
    REG(WD_LOCK) = WD_KEY;
    REG(WD_CONTROL) = 0;
    REG(WD_LOAD) = load > 0xFFFFFFF0u ? 0xFFFFFFF0u : (uint32_t) load;
    REG(WD_INTCLR) = 1;
    REG(WD_CONTROL) = 3;   /* interrupt at the first time-out, reset at the second */
    REG(WD_LOCK) = 0;
}

static void wd_off(void)
{
    REG(WD_LOCK) = WD_KEY;
    REG(WD_CONTROL) = 0;
    REG(WD_INTCLR) = 1;
    REG(WD_LOCK) = 0;
}

void headless_frame_hook(uint32_t frame)
{
    frames_seen = frame + 1;
    if (RTC_S - job_s0 >= job_timeout_s) return;   /* past its time: no more feeding */
    REG(WD_LOCK) = WD_KEY;   /* a write to the interrupt clear reloads the count */
    REG(WD_INTCLR) = 1;
    REG(WD_LOCK) = 0;
}

/* ---- the timer nspire_os.c times its sleeps by: platform_nspire.c's timer_init, timer_restore and platform_ticks
 * (the SP804 at 0x900C0000: borrowed when the OS runs it in a mode that can be followed, else run free by us and put
 * back at the end; without one the ticks only move when asked) ---- */
#define T(off) (*(volatile uint32_t *) (0x900C0000 + (off)))
static int timer_mode;          /* 0 none, 1 own, 2 borrowed */
static uint32_t saved_load, saved_control, raw_last, timer_rate, ticks_acc, frac_acc, fallback_ticks;
static uint64_t scale32;

static uint32_t cpu_mhz(void) { return ((REG(0x90140030) >> 24) & 0x3F) * 12; }   /* as tns_main.c's measure_mhz */

uint32_t nspire_ticks(void)
{
    if (!timer_mode) return ++fallback_ticks;
    return ptimer_follow(T(0x04), &raw_last, timer_mode == 2 && (saved_control & SP804_PERIODIC), saved_load, scale32,
                         &frac_acc, &ticks_acc);
}

static void timer_init(void)
{
    saved_load = T(0x00);
    saved_control = T(0x08);
    int os_runs = (saved_control & SP804_ENABLE) != 0;
    if (os_runs && (!(saved_control & SP804_32BIT) || (saved_control & SP804_ONESHOT))) return;
    if (os_runs) timer_mode = 2;
    else {
        T(0x08) = 0;
        T(0x00) = 0xFFFFFFFFu;
        T(0x08) = 0x82;
        timer_mode = 1;
    }
    uint32_t loops = 4000000, a = T(0x04);   /* 16M CPU cycles */
    __asm__ volatile ("1: subs %0, %0, #1\n\tbne 1b" : "+r" (loops) : : "cc");
    uint32_t b = T(0x04), moved = a - b;
    if (timer_mode == 2 && (saved_control & SP804_PERIODIC) && b > a) moved = a + (saved_load - b) + 1;
    scale32 = ptimer_scale(moved, cpu_mhz(), &timer_rate);
    if (!scale32 || (timer_mode == 2 && !ptimer_borrowable(saved_control, saved_load, timer_rate))) {
        if (timer_mode == 1) { T(0x08) = 0; T(0x0C) = 1; T(0x00) = saved_load; T(0x08) = saved_control; }
        timer_mode = 0;
        return;
    }
    raw_last = T(0x04);
}

static void timer_restore(void)
{
    if (timer_mode == 1) { T(0x08) = 0; T(0x0C) = 1; T(0x00) = saved_load; T(0x08) = saved_control; }
    timer_mode = 0;
}

/* ---- the runner's globals put back between jobs (hl_data, hl_bss: mk/tns.mk renames headless_main.o's sections;
 * ld makes __start_ and __stop_ symbols for them) ---- */
extern char __start_hl_data[] __attribute__((weak)), __stop_hl_data[] __attribute__((weak));
extern char __start_hl_bss[] __attribute__((weak)), __stop_hl_bss[] __attribute__((weak));
static char *hl_data_copy;

static void runner_snapshot(void)
{
    size_t n = (size_t) (__stop_hl_data - __start_hl_data);
    if (__start_hl_data && n && (hl_data_copy = malloc(n))) memcpy(hl_data_copy, __start_hl_data, n);
}

static void runner_reset(void)
{
    if (hl_data_copy) memcpy(__start_hl_data, hl_data_copy, (size_t) (__stop_hl_data - __start_hl_data));
    if (__start_hl_bss) memset(__start_hl_bss, 0, (size_t) (__stop_hl_bss - __start_hl_bss));
}

/* ---- files ---- */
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

static char *with_abs(const char *a, size_t k)   /* a's first k characters kept, the rest made absolute */
{
    char *v = abs_path(a + k), *r = v ? malloc(k + strlen(v) + 1) : NULL;
    if (r) { memcpy(r, a, k); strcpy(r + k, v); }
    free(v);
    return r;
}

/* key=value arguments whose value is a path, and savestate=N:PATH */
static char *resolve_arg(const char *a)
{
    static const char *const keys[] = { "args=", "out=", "loadstate=", "wav=", "cpustats=", NULL };
    for (int i = 0; keys[i]; i++)
        if (!strncmp(a, keys[i], strlen(keys[i]))) return with_abs(a, strlen(keys[i]));
    if (!strncmp(a, "savestate=", 10)) {
        const char *c = strchr(a + 10, ':');
        if (c && c[1]) return with_abs(a, (size_t) (c + 1 - a));
    }
    return strdup(a);
}

/* The job's text (at most size - 1 bytes; NUL-terminated); 0 if it can't be read. */
static int read_text(const char *path, char *text, size_t size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(text, 1, size - 1, f);
    fclose(f);
    text[n] = 0;
    return 1;
}

/* The job's arguments (argv[0] = "headless"; *timeout_s from timeout=); argc, or -1. */
static int parse_job(char *text, char **argv, uint32_t *timeout_s)
{
    int argc = 0;
    argv[argc++] = "headless";
    *timeout_s = DEFAULT_TIMEOUT_S;
    for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        while (*line == ' ' || *line == '\t') line++;
        if (*line == '#') continue;
        char *save = NULL;
        for (char *t = strtok_r(line, " \t\r", &save); t; t = strtok_r(NULL, " \t\r", &save)) {
            if (!strncmp(t, "timeout=", 8)) { *timeout_s = (uint32_t) strtoul(t + 8, NULL, 10); continue; }
            if (argc == MAX_ARGS - 1) return -1;
            argv[argc] = argc == 1 ? abs_path(t) : resolve_arg(t);   /* argv[1] is the ROM */
            if (!argv[argc]) return -1;
            argc++;
        }
    }
    argv[argc] = NULL;
    return argc;
}

/* The result made visible whole: stdout and stderr moved off the files (closing them, not the streams: closing
 * stdout itself hung the quit on the calculator), the part renamed. */
static void result_publish(void)
{
    fflush(stdout);
    fflush(stderr);
    freopen(p_idle, "wb", stdout);
    freopen(p_idle2, "wb", stderr);
    remove(p_result);
    rename(p_part, p_result);
}

static void result_status(const char *status, const char *job)
{
    if (!freopen(p_part, "wb", stdout)) return;
    printf("autotest_begin\nstatus %s\n", status);
    if (job && *job) printf("job %s\n", job);
    printf("autotest_end\n");
    result_publish();
}

/* the runner's exit() on a few errors, and abort(): the result still ends, the marker goes, the server is over */
static void at_exit(void)
{
    if (in_job) {
        printf("exit via_exit\nnote frames %lu\nautotest_end\n", (unsigned long) frames_seen);
        result_publish();
        remove(p_mark);
        wd_off();
    }
    timer_restore();
}

/* make tns links with --wrap=abort (the frontend's own puts the LCD and timer back): here exit() runs at_exit */
void __wrap_abort(void)
{
    printf("status abort\n");
    exit(1);
}

/* make tns links with --wrap=nspire_os_backstop_arm (the frontend's dev_exit_wraps.c logs the arming): passed on
 * (nspire_os.c's own exit paths may call it; the server does not) */
uint32_t __real_nspire_os_backstop_arm(uint32_t ms);
uint32_t __wrap_nspire_os_backstop_arm(uint32_t ms) { return __real_nspire_os_backstop_arm(ms); }

static void run_job(void)
{
    static char text[2048], copy[2048];
    static char *jargv[MAX_ARGS];
    uint32_t timeout_s;

    if (!read_text(p_job, text, sizeof text)) return;
    remove(p_job);
    memcpy(copy, text, sizeof copy);
    for (char *c = copy; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
    int jargc = parse_job(text, jargv, &timeout_s);
    if (jargc < 3) { result_status("bad_job", copy); return; }

    FILE *m = fopen(p_mark, "wb");
    if (m) { fputs(copy, m); fclose(m); }
    if (!freopen(p_part, "wb", stdout)) { remove(p_mark); return; }
    freopen(p_err, "wb", stderr);
    printf("autotest_begin\nmhz %u\n", (unsigned) cpu_mhz());
    fflush(stdout);
    runner_reset();
    job_timeout_s = timeout_s;
    frames_seen = 0;
    job_s0 = RTC_S;
    wd_arm();
    in_job = 1;
    int rc = headless_main(jargc, jargv);
    in_job = 0;
    wd_off();
    printf("exit %d\n", rc);
    printf(wd_per_s ? "note watchdog_counts_per_s %lu\n" : "note watchdog_not_armed\n", (unsigned long) wd_per_s);
    printf("note seconds %lu timer_mode %d\n", (unsigned long) (RTC_S - job_s0), timer_mode);
    printf("autotest_end\n");
    result_publish();
    remove(p_mark);
    for (int i = 1; i < jargc; i++) free(jargv[i]);
}

static int esc_down(void) { return isKeyPressed(KEY_NSPIRE_ESC); }

int main(int argc, char **argv)
{
    snprintf(dir, sizeof dir, "%s", argc > 0 ? argv[0] : "");
    char *slash = strrchr(dir, '/');
    if (slash) slash[1] = 0; else dir[0] = 0;
#define P(var, name) snprintf(var, sizeof var, "%s%s", dir, name)
    P(p_job, JOB_NAME); P(p_result, RESULT_NAME); P(p_part, PART_NAME); P(p_idle, IDLE_NAME); P(p_idle2, IDLE2_NAME); P(p_err, ERR_NAME);
    P(p_mark, MARK_NAME); P(p_ping, PING_NAME); P(p_quit, QUIT_NAME);

    if (!is_cx2) { show_msgbox("ndspire autotest", "This needs a TI-Nspire CX II."); return 0; }
    freopen(p_idle, "wb", stdout);
    freopen(p_idle2, "wb", stderr);
    runner_snapshot();
    timer_init();
    wd_calibrate();
    atexit(at_exit);
    remove(p_quit);
    remove(p_ping);

    char hung[2048];
    if (read_text(p_mark, hung, sizeof hung)) {
        remove(p_mark);
        result_status("previous_run_did_not_end", hung);
    }

    if (!nspire_os_ready()) {   /* no OS sleep: no USB while waiting; one job (if there is one), then quit */
        if (file_exists(p_job)) run_job();
        else result_status("no_os_sleep", NULL);
        return 0;
    }
    for (;;) {
        if (file_exists(p_job)) run_job();
        if (file_exists(p_ping)) remove(p_ping);
        if (file_exists(p_quit)) { remove(p_quit); break; }
        int quit = 0;
        for (int i = 0; i < SLEEPS_PER_CHECK && !quit; i++) {
            nspire_os_sleep();
            quit = esc_down();
        }
        if (quit) break;
    }
    return 0;
}
