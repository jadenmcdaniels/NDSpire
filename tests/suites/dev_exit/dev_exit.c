/* dev_exit: the exit trail of gpSP r19's nspire_exit.c as nds4nspire uses it (review-fe2 N10). A run with nothing on
 * the USB port writes only the trail's first line (the rest kept in memory), one with the port used writes each step;
 * the clean hand-back (exit(), its atexit handler) leaves no trail file either way. Each run is a child process (the
 * hand-back is an atexit handler). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "check.h"
#include "dev_compat.h"
#include "nspire_exit.h"
#include "nspire_os.h"

#define DIR "build/tests/dev_exit"
static uint32_t ticks, port_changes, probes;

/* the stand-ins */
u32 nspire_ticks(void) { return ticks += 33; }
int nspire_timer_runs(void) { return 1; }
void nspire_timer_log_text(char *t, u32 n) { snprintf(t, n, "timer"); }
int nspire_timer_clock_text(char *t, u32 n) { snprintf(t, n, "clock"); return 1; }
void nspire_timer_hand_back(void) {}
u32 nspire_rtc_seconds(void) { return 0; }
void nspire_wait_until(u32 t) { if ((int32_t) (t - ticks) > 0) ticks = t; }
int keys_raw_down(void) { return 0; }
void nspire_osd_message(const char *f, ...) { (void) f; }
void nspire_osd_withdraw(const char *t) { (void) t; }
void nspire_link_log(const char *f, ...) { (void) f; }
int nspire_link_log_started(void) { return 0; }
void nspire_link_log_flush(void) {}
void nspire_link_log_request_flush(void) {}
void nspire_link_exit_close(const char *l) { (void) l; }
void nspire_link_exit_after(const char *l) { (void) l; }
void nspire_picture_log_text(char *t, u32 n) { if (n) t[0] = 0; }
void nspire_save_file(char *out, size_t size, const char *name) { snprintf(out, size, DIR "/%s", name); }
void nspire_padlog_exit_mark(int w, u32 v) { (void) w; (void) v; }
void nspire_padlog_exit_timeout(const char *s, u32 m) { (void) s; (void) m; }
struct ui_theme ui_theme;
const struct ui_font ui_font_small_strong;
void ui_clip(int a, int b) { (void) a; (void) b; }
void ui_rect(int x, int y, int w, int h, u16 c) { (void) x; (void) y; (void) w; (void) h; (void) c; }
int ui_text_center(int c, int y, const char *s, const struct ui_font *f, u16 col) { (void) c; (void) y; (void) s; (void) f; (void) col; return 0; }
void ui_present(void) {}
void nspire_usb_quiet_exit(void) {}
void (*nspire_os_sleep_guard)(void);
void nspire_os_hw_note_start(void) {}
int nspire_os_keypad_irq(int on) { (void) on; return 0; }
void nspire_os_hand_back(void) {}
void nspire_os_hand_back_text(char *t, unsigned n) { if (n) t[0] = 0; }
void nspire_os_after_hand_back_text(char *t, unsigned n) { if (n) t[0] = 0; }
void nspire_os_irq_text(char *t, unsigned n, const char *w) { (void) w; if (n) t[0] = 0; }
uint32_t nspire_os_backstop_arm(uint32_t ms) { (void) ms; return 0; }
void nspire_os_backstop_disarm(void) {}
void nspire_os_restart(void) {}
uint32_t nspire_os_busy_slept(uint32_t *c) { if (c) *c = 0; return 0; }
uint32_t nspire_os_sleeps(void) { return 0; }
uint32_t nspire_os_ready_cost(uint32_t *at) { if (at) *at = 0; return 0; }
uint32_t nspire_usbport_changed_counter(void) { return port_changes; }
uint32_t ua_seen_probes(void) { return probes; }

static int lines(void)
{
    FILE *f = fopen(DIR "/gpsp_exit.run", "r");
    int n = 0, c;
    if (!f) return -1;
    while ((c = fgetc(f)) != EOF) n += c == '\n';
    fclose(f);
    return n;
}

/* a child: the exit's steps, the trail's lines checked before the hand-back (exit code 10 + lines), then exit() */
static int one_run(uint32_t changes, uint32_t seen)
{
    pid_t p = fork();
    if (!p) {
        port_changes = changes;
        probes = seen;
        nspire_exit_start();
        nspire_exit_begin();
        static const char *steps[] = { "the quitting screen", "USB sound's stop", "the USB shutdowns' end", "a", "b", "c" };
        for (int i = 0; i < 6; i++) nspire_exit_trail(steps[i]);
        FILE *o = fopen(DIR "/lines.txt", "w");
        if (o) { fprintf(o, "%d\n", lines()); fclose(o); }
        exit(0);   /* the hand-back (atexit) */
    }
    int st = 0;
    waitpid(p, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int child_lines(void)
{
    FILE *f = fopen(DIR "/lines.txt", "r");
    int n = -2;
    if (f) { if (fscanf(f, "%d", &n) != 1) n = -2; fclose(f); }
    return n;
}

void suite_run(void)
{
    CHECK(system("mkdir -p " DIR) == 0);
    /* nothing on the port all run: one line written (the rest in memory), no file after the clean exit */
    CHECK_EQ_U32(one_run(0, 0), 0);
    CHECK_EQ_U32(child_lines(), 1);
    CHECK_EQ_U32(lines(), (uint32_t) -1);
    /* the port used (a change seen, or a device offered): every step written, still none after the clean exit */
    CHECK_EQ_U32(one_run(1, 0), 0);
    CHECK_EQ_U32(child_lines(), 6);
    CHECK_EQ_U32(lines(), (uint32_t) -1);
    CHECK_EQ_U32(one_run(0, 2), 0);
    CHECK_EQ_U32(child_lines(), 6);
    CHECK_EQ_U32(lines(), (uint32_t) -1);
}
