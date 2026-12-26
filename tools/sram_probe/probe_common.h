/* What the SRAM probes share (sram_probe.c: levels 1 and 2; sram3_probe.c: level 3), moved here unchanged from
 * sram_probe.c, whose build ran on a CX II (EXP-0056): the screen, the keypad's words, the log closed after every line,
 * the timer, the OS's own sleep, the keypad's interrupt, and the page test. Before it: MARKER, LOG, HOLD (file names) and
 * PROBE_TITLE. In a host build (SRAM_PROBE_HOST) the program gives os_sleep_find and os_sleep_once. As a job of the
 * autotest's server (SRAM_PROBE_JOB, sram3_probe only) the screen, the keypad, the OS's sleep and the watchdog are the
 * server's (src/fe/autotest.h). */
#ifndef SRAM_PROBE_COMMON_H
#define SRAM_PROBE_COMMON_H

static __attribute__((unused)) uint32_t crc4k(const volatile uint8_t *p)
{
    uint32_t c = ~0u;
    for (uint32_t i = 0; i < 4096; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & -(c & 1));
    }
    return ~c;
}
static const char *log_path = LOG, *marker_path = MARKER;
static __attribute__((unused)) char log_buf[600], marker_buf[600], hold_buf[600];   /* beside the probe (argv[0]'s folder) */
static const char *hold_path = HOLD;

/* the screen (calculator): the main program's display path for its text pages (lcd_init(SCR_320x240_565), a 320x240
 * RGB565 frame drawn with src/app/uikit.c's fonts, lcd_blit), from the first line to the key at the end; the OS's
 * hardware cursor (the PL111's, the pointer the touchpad moves) parked off the panel and switched off as the main
 * program does (src/app/dev/nspire_os.c nspire_os_hw_note_start / after_os_time), both put back at the end */
static void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#ifdef SRAM_PROBE_JOB
static int nlines;
static void cursor_off(void) { }   /* (the server's screen is not the OS's) */
static void screen_draw(const char *big, const char *foot)
{
    char t[96];
    snprintf(t, sizeof t, "%s  %s", big ? big : "", foot ? foot : "");
    autotest_show(t);
}
static void screen_line(const char *text) { autotest_show(text); }
static uint32_t cpu_mhz(void) { return ((*(volatile uint32_t *) 0x90140030u >> 24) & 0x3F) * 12; }
#elif !defined(SRAM_PROBE_HOST)
#define LCD_CURSOR    (*(volatile uint32_t *) 0xC0000C00u)
#define LCD_CURSOR_XY (*(volatile uint32_t *) 0xC0000C10u)
static uint16_t frame[SCREEN_W * SCREEN_H], scratch[SCREEN_W * 16];
static uint16_t *target = frame;
uint16_t *platform_screen(void) { return target; }
void platform_log(const char *fmt, ...) { (void) fmt; }
static int screen_on, cursor_saved;
static uint32_t cursor_was, cursor_xy_was;
static char lines[9][48];
static int nlines;
static void cursor_off(void)
{
    if (LCD_CURSOR & 1) LCD_CURSOR &= ~1u;
    if (LCD_CURSOR_XY != 0x01C001C0u) LCD_CURSOR_XY = 0x01C001C0u;
}
static void screen_draw(const char *big, const char *foot)
{
    if (!screen_on) return;
    uk_fill(0xFFFF);
    uk_text(12, 18, PROBE_TITLE, &uk_font_bold, 0x0000);
    uk_text(12, 34, "Opt-in: checks the on-chip memory pages.", &uk_font, 0x4208);
    for (int i = 0; i < nlines; i++) uk_text(12, 58 + 13 * i, lines[i], &uk_font, 0x0000);
    if (big) {   /* the status in letters twice the size: drawn into a strip, each pixel doubled */
        target = scratch;
        for (int i = 0; i < SCREEN_W * 16; i++) scratch[i] = 0xFFFF;
        int w = uk_text(0, 12, big, &uk_font_bold, 0x0000);
        target = frame;
        if (w > SCREEN_W / 2 - 6) w = SCREEN_W / 2 - 6;
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < w; x++) {
                uint16_t c = scratch[y * SCREEN_W + x], *d = frame + (180 + 2 * y) * SCREEN_W + 12 + 2 * x;
                d[0] = d[1] = d[SCREEN_W] = d[SCREEN_W + 1] = c;
            }
    }
    if (foot) uk_text(12, 232, foot, &uk_font_bold, 0x0000);
    lcd_blit(frame, SCR_320x240_565);
}
static void screen_line(const char *text)
{
    if (nlines == 9) { memmove(lines[0], lines[1], sizeof lines - sizeof lines[0]); nlines--; }
    snprintf(lines[nlines++], sizeof lines[0], "%s", text);
    screen_draw(0, "Working: do not press keys.");
}
static int screen_start(void)
{
    cursor_was = LCD_CURSOR;
    cursor_xy_was = LCD_CURSOR_XY;
    cursor_saved = 1;
    cursor_off();
    if (!lcd_init(SCR_320x240_565)) return 0;
    screen_on = 1;
    screen_line("Started.");
    return 1;
}
/* the LCD back if the probe set it up, and the OS's pointer as it was in any case (review-sram1, fourth pass: without a
 * screen the pointer had been parked and switched off before lcd_init failed, and was left so on Stop) */
static void screen_end(void)
{
    if (screen_on) lcd_init(SCR_TYPE_INVALID);
    screen_on = 0;
    if (cursor_saved) {
        LCD_CURSOR_XY = cursor_xy_was;
        LCD_CURSOR = cursor_was;
        cursor_saved = 0;
    }
}
/* The probe froze on a CX II (run6) between its title line and its first R line, where it then waited for a
 * key with Ndless's wait_no_key_pressed / isKeyPressed / msleep (any_key_pressed scans the touchpad over the OS's I2C
 * and idle() / msleep wait for the OS's timer interrupt 19 with a WFI; none of them ever ran in our code on that
 * calculator). Now no Ndless key or wait call at all: the keypad's four words read directly (all 0 with no key down;
 * the main program's keys_raw_down, platform_nspire.c:239-249, and gpSP's) and a delay timed by the CPU's own loop
 * (the main program's timer_init times its timer with the same loop, platform_nspire.c:100-104); every wait bounded. */
static uint32_t cpu_mhz(void)
{
    uint32_t m = ((*(volatile uint32_t *) 0x90140030u >> 24) & 0x3F) * 12;   /* (tns_main.c measure_mhz) */
    return m >= 24 && m <= 600 ? m : 396;
}
static void delay_ms(uint32_t ms)   /* SUBS + taken BNE: 4 cycles a turn (platform_nspire.c timer_init's loop) */
{
    uint32_t loops = ms * cpu_mhz() * 250u;
    if (loops) __asm__ volatile ("1: subs %0, %0, #1\n\tbne 1b" : "+r" (loops) : : "cc");
}
static int keys_down(void)
{
    volatile uint32_t *kp = (volatile uint32_t *) 0x900E0010u;
    return (kp[0] | kp[1] | kp[2] | kp[3]) != 0;
}
/* ESC: the keypad's row 0x1C, bit 0x80 (Ndless keys.h KEY_NSPIRE_ESC = KEY_(0x1C, 0x080), the same on the touchpad
 * models): the main program reads it the same way at its start (app.c jit_boot(platform_key_down(KEY_ESC)): its
 * keypad words, platform_nspire.c platform_poll) */
static int esc_down(void) { return (*(volatile uint32_t *) 0x900E001Cu & 0x80u) != 0; }
/* the start's 5 s: ESC held at any poll (every 10 ms) stops it */
static int countdown_stop(void)
{
    char foot[48];
    for (int s = 5; s > 0; s--) {
        snprintf(foot, sizeof foot, "Starting in %d s.", s);
        screen_draw("HOLD ESC TO STOP", foot);
        for (int i = 0; i < 100; i++) {
            if (esc_down()) return 1;
            delay_ms(10);
        }
    }
    return 0;
}
static void screen_wait_end(const char *status)
{
    uint32_t i;
    screen_draw(status, "Back to the OS in 30 s (a key: now).");
    for (i = 0; i < 300 && keys_down(); i++) delay_ms(10);    /* a key still down from before: 3 s at most */
    for (i = 0; i < 3000 && !keys_down(); i++) delay_ms(10);  /* 30 s at most */
    logf_("end: %s", i < 3000 ? "a key, back to the OS" : "30 s passed, back to the OS");
    for (i = 0; i < 300 && keys_down(); i++) delay_ms(10);    /* let go: 3 s at most */
}
#else
/* (the stand-in: no screen; the end's wait bounded as on the calculator, no key ever down) */
static int screen_on, nlines;
static void screen_line(const char *text) { (void) text; }
static int screen_start(void) { return screen_on = 1; }
static int host_esc;   /* (host_checks "stop": ESC held in the start's countdown) */
static int countdown_stop(void) { return host_esc; }
static void screen_end(void) { screen_on = 0; }
static void screen_wait_end(const char *status) { (void) status; logf_("end: 30 s passed, back to the OS"); }
#endif

static void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void logf_(const char *fmt, ...)
{
    FILE *f = fopen(log_path, "ab");
    __builtin_va_list ap;
    if (!f) return;
    __builtin_va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    __builtin_va_end(ap);
    fputc('\n', f);
    fflush(f);
    fclose(f);   /* (closed every line: the line is on flash before the next step) */
#ifdef SRAM_PROBE_JOB
    autotest_feed();
#endif
}

#ifdef SRAM_PROBE_HOST
static uint8_t *fake;
static uint32_t now;
static __attribute__((unused)) uint32_t ticks(void) { return now += 50; }
static volatile uint32_t *P(uint32_t pa) { return (volatile uint32_t *) (void *) (fake + (pa - 0xA4000000u)); }
static int guard(uint32_t pa, uint32_t len) { return pa >= 0xA4008000u && pa + len <= 0xA403F000u && (pa & ~0xFFFu) != 0xA4035000u; }
static const char *os_sleep_find(void);
static void os_sleep_once(void);
static __attribute__((unused)) uint32_t keypad_retaken;
static void keypad_off(void) { }
static void keypad_keep_off(void) { }
static void keypad_back(void) { }
static int timer_mode = 1;
static uint32_t tick_hz = 32768;   /* (the stand-in's ticks) */
static __attribute__((unused)) uint32_t tcc_at;
static uint32_t irq_off(void) { return 0; }
static void irq_restore(uint32_t c) { (void) c; }
static __attribute__((unused)) void clean_range(const void *a, uint32_t n) { (void) a; (void) n; }
static void flush_range(const void *a, uint32_t n) { (void) a; (void) n; }
static __attribute__((unused)) void icache_inval(void) { }
#else
/* review-sram1 finding 6: the timer by the frontend's rules (src/app/platform_nspire.c timer_init / timer_restore, gpSP
 * r19 R12): the first SP804 timer at 0x900C0000. If the OS runs it (enable set, 32-bit, not one-shot): "borrowed",
 * read only. If not: "own", started free running at whatever clock the OS selected (its load and control words
 * written, never the clock select at 0x900C0080, which the OS's USB timer shares), put back at the end with its raw
 * interrupt cleared. Any other mode of the OS's: no timer (ticks 0). The X and M lines compare two counts of the same
 * timer, so its rate does not matter. */
#define T1(off) (*(volatile uint32_t *) (0x900C0000 + (off)))
static int timer_mode;   /* 0 none, 1 own, 2 borrowed */
static uint32_t saved_load, saved_control;
static const char *timer_name(void) { return timer_mode == 1 ? "own" : timer_mode == 2 ? "borrowed" : "none"; }
static void timer_start(void)
{
    saved_load = T1(0x00);
    saved_control = T1(0x08);
    if (saved_control & 0x80) timer_mode = (saved_control & 0x02) && !(saved_control & 0x01) ? 2 : 0;
    else { T1(0x08) = 0; T1(0x00) = 0xFFFFFFFFu; T1(0x08) = 0x82; timer_mode = 1; }
}
static void timer_stop(void)
{
    if (timer_mode == 1) { T1(0x08) = 0; T1(0x0C) = 1; T1(0x00) = saved_load; T1(0x08) = saved_control; }
    timer_mode = 0;
}
/* counts up; a borrowed periodic timer that wrapped once between two reads is followed (the probe's intervals are
 * milliseconds against the OS's periods of seconds) */
/* the timer's rate, timed against the CPU's clock as the main program does (platform_nspire.c timer_init): 4,000,000
 * turns of SUBS + BNE = 16M cycles. (The OS selects the timer's clock: on a CX II X's 8,064 ticks for ~0.9 ms
 * of cold calls say about 10 MHz, not the 32 kHz part H assumed: its 5 s were 14 ms.) 0 = unknown (H counts sleeps) */
static uint32_t tick_hz;
static uint32_t last_raw, acc;
static uint32_t ticks(void)
{
    if (!timer_mode) return 0;
    uint32_t raw = T1(0x04);
    uint32_t d = last_raw - raw;   /* counts down */
    if (timer_mode == 2 && (saved_control & 0x40) && raw > last_raw) d = last_raw + (saved_load - raw) + 1;
    last_raw = raw;
    return acc += d;
}
static volatile uint32_t *P(uint32_t pa) { return (volatile uint32_t *) (uintptr_t) pa; }
static int guard(uint32_t pa, uint32_t len) { return sram_test_guard(pa, len); }
static uint32_t irq_off(void)
{
    uint32_t old, off;
    __asm__ volatile ("mrs %0, cpsr\n\torr %1, %0, #0xC0\n\tmsr cpsr_c, %1" : "=r" (old), "=r" (off) : : "memory");
    return old;
}
static void irq_restore(uint32_t old) { __asm__ volatile ("msr cpsr_c, %0" : : "r" (old) : "memory"); }
static void clean_range(const void *s, uint32_t n)
{
    uint32_t a = (uint32_t) s & ~31u, e = (uint32_t) s + n;
    for (; a < e; a += 32) __asm__ volatile ("mcr p15, 0, %0, c7, c10, 1" : : "r" (a) : "memory");
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" : : "r" (0) : "memory");
}
static void flush_range(const void *s, uint32_t n)   /* clean and drop: the next read comes from memory */
{
    uint32_t a = (uint32_t) s & ~31u, e = (uint32_t) s + n;
    for (; a < e; a += 32) __asm__ volatile ("mcr p15, 0, %0, c7, c14, 1" : : "r" (a) : "memory");
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" : : "r" (0) : "memory");
}
static void icache_inval(void) { __asm__ volatile ("mcr p15, 0, %0, c7, c5, 0" : : "r" (0) : "memory"); }
static uint32_t ttb(void) { uint32_t t; __asm__ volatile ("mrc p15, 0, %0, c2, c0, 0" : "=r" (t)); return t & 0xFFFFC000u; }
/* review-sram1 L2-2: the OS's own sleep, the way the frontend lets the OS run (src/app/dev/nspire_os.c, gpSP's): Nucleus's
 * TCC_Sleep at its known place on OS 6.4.0.74, checked by its first three words and its body's FNV-1a hash (a branch
 * out of it kept to its condition and opcode), the current task a Nucleus task ("TASK" at +0x0c, nothing at +0x38), the
 * OS's tick on (its timer at 0x900D0000 and interrupt 19); called with the CPU's IRQ mask cleared for it, the SP805
 * watchdog turned off again after it if the OS turned it on (the frontend's R3). Ndless's msleep is not this: it masks
 * everything but its own timer at the controller and waits with WFI, so no OS code runs. */
#define W32(a) (*(volatile uint32_t *) (uintptr_t) (a))
#ifdef SRAM_PROBE_JOB
/* the server's: the same TCC_Sleep, found and called by src/app/dev/nspire_os.c, with what the server does after each */
static uint32_t naps_refused;
static const char *os_sleep_find(void) { return nspire_os_ready() ? 0 : "the server has no OS sleep"; }
static void os_sleep_once(void) { if (!autotest_nap()) naps_refused++; }
static void keypad_off(void) { }      /* (the server has the keypad's line off from its start) */
static void keypad_keep_off(void) { }
static void keypad_back(void) { }
#else
static void (*tcc_sleep)(unsigned);
static uint32_t tcc_at, task_var;
static int sleep_code_ok(uint32_t at)
{
    uint32_t hash = 2166136261u;
    if (W32(at) != 0xe92d4010u || W32(at + 4) != 0xe24dd008u || W32(at + 8) != 0xe1a04000u) return 0;
    for (uint32_t i = 0; i < 16; i++) {
        uint32_t op = W32(at + i * 4);
        if ((op & 0x0e000000u) == 0x0a000000u) {
            uint32_t target = at + i * 4 + 8 + (uint32_t) ((int32_t) (op << 8) >> 6);
            if ((op & 0x01000000u) || target < at || target >= at + 64) op &= 0xff000000u;
        }
        hash = (hash ^ op) * 16777619u;
    }
    return hash == 0x13e2fde1u;
}
static int task_ok(void)
{
    uint32_t t;
    if ((task_var & 3) || task_var < 0x10000000u || task_var >= 0x14000000u) return 0;
    t = W32(task_var);
    return !(t & 3) && t >= 0x10000000u && t < 0x14000000u - 0x44 && W32(t + 0x0c) == 0x5441534bu && W32(t + 0x38) == 0;
}
static const char *os_sleep_find(void)
{
    uint32_t op;
    if (W32(0x10000020u) != 0x10429ec0u) return "not OS 6.4.0.74";
    tcc_at = 0x1042926cu;
    if (!sleep_code_ok(tcc_at)) return "TCC_Sleep is not where OS 6.4.0.74 has it";
    op = W32(tcc_at + 0x18);
    if ((op & 0xffff0000u) == 0xe59f0000u) task_var = W32(tcc_at + 0x18 + 8 + (op & 0xfff));
    else return "TCC_Sleep's task literal not found";
    if (!task_ok()) return "the current task does not look like a Nucleus task";
    if (!(W32(0xDC000010u) & (1u << 19)) || (W32(0x900D0008u) & 0xA0u) != 0xA0u) return "the OS's tick is off";
    tcc_sleep = (void (*)(unsigned)) (uintptr_t) tcc_at;
    return 0;
}
static void os_sleep_once(void)
{
    uint32_t old, on;
    if (!tcc_sleep || !task_ok()) return;
    __asm__ volatile ("mrs %0, cpsr\n\tbic %1, %0, #0x80\n\tmsr cpsr_c, %1" : "=r" (old), "=r" (on) : : "memory");
    tcc_sleep(1);
    __asm__ volatile ("msr cpsr_c, %0" : : "r" (old) : "memory");
    if (W32(0x90060008u) & 3) { W32(0x90060C00u) = 0x1ACCE551u; W32(0x90060008u) = 0; W32(0x90060C00u) = 0; }
}
/* review-sram1 N2: the OS's keypad interrupt (line 16) off around the OS's time in H0 and H, as the frontend has it
 * (src/app/dev/nspire_os.c nspire_os_keypad_irq: 0xDC000014 disables, 0xDC000010 reads and enables): a key pressed
 * meanwhile does not reach the OS (ON would bring its power-off dialog with our bytes in the pages); off again after
 * each sleep if the OS turned it on, put back as it was after */
#define IRQ_ENABLE  0xDC000010u
#define IRQ_DISABLE 0xDC000014u
#define KEYPAD_IRQ  (1u << 16)
static uint32_t keypad_was, keypad_retaken;
static void keypad_off(void) { keypad_was = W32(IRQ_ENABLE) & KEYPAD_IRQ; W32(IRQ_DISABLE) = KEYPAD_IRQ; }
static void keypad_keep_off(void) { if (W32(IRQ_ENABLE) & KEYPAD_IRQ) { W32(IRQ_DISABLE) = KEYPAD_IRQ; keypad_retaken++; } }
static void keypad_back(void) { if (keypad_was) W32(IRQ_ENABLE) = KEYPAD_IRQ; }
#endif
#endif

static __attribute__((unused)) uint32_t sum4k(volatile const uint32_t *p)
{
    uint32_t s = 0;
    for (uint32_t i = 0; i < 1024; i++) s = (s << 5 | s >> 27) ^ p[i];
    return s;
}

/* H0 and H: the OS's own time, about 5 s of its sleeps (TCC_Sleep with interrupts on, as the frontend's OS time; at most
 * 3,000, or 500 without a timer), the OS's keypad line off (N2), its pointer kept off; at the 50th sleep a file written
 * and deleted through the OS's file system (its code runs too). The same in both parts. */
struct os_time { uint32_t sleeps, ticks, fok, dok; };
static void os_time_run(struct os_time *o)
{
    uint32_t t0 = ticks();
    o->sleeps = o->fok = o->dok = 0;
    keypad_off();
    while (o->sleeps < 3000 && (timer_mode && tick_hz ? ticks() - t0 < 5u * tick_hz : o->sleeps < 500)) {
        os_sleep_once();
        keypad_keep_off();
#ifndef SRAM_PROBE_HOST
        cursor_off();   /* (the OS may switch its pointer back on in its time: off again, as the main program does) */
#endif
        o->sleeps++;
        if (o->sleeps == 50) {
            static uint8_t fbuf[8192];
            FILE *f = fopen(hold_path, "wb");
            memset(fbuf, 0x6B, sizeof fbuf);
            o->fok = f && fwrite(fbuf, 1, sizeof fbuf, f) == sizeof fbuf;
            o->fok = f && fclose(f) == 0 && o->fok;
            o->dok = remove(hold_path) == 0;
        }
    }
    keypad_back();
    o->ticks = ticks() - t0;
}
/* what went wrong in an OS time, for the lines (N3): 0 = nothing */
static const char *os_time_fault(const struct os_time *o)
{
    return o->sleeps < 50 ? "too few OS sleeps" : !o->fok ? "the file write failed" : !o->dok ? "the file delete failed" : 0;
}
/* W: one page: save, a pattern, its inverse, each read back from memory, the saved bytes back. 0 = all as written. */
static int page_test(uint32_t pa, uint8_t *save, uint32_t *bad_out)
{
    volatile uint32_t *p = P(pa);
    uint32_t bad = 0, c;
    *bad_out = 0;
    if (!guard(pa, 4096)) return -1;
    c = irq_off();
    flush_range((const void *) p, 4096);
    memcpy(save, (const void *) p, 4096);
    for (int round = 0; round < 2; round++) {
        uint32_t x = round ? 0xFFFFFFFFu : 0;
        for (uint32_t i = 0; i < 1024; i++) p[i] = (i * 0x9E3779B1u + pa) ^ x;
        flush_range((const void *) p, 4096);
        for (uint32_t i = 0; i < 1024; i++) bad += p[i] != ((i * 0x9E3779B1u + pa) ^ x);
    }
    memcpy((void *) p, save, 4096);
    flush_range((const void *) p, 4096);
    bad += memcmp((const void *) p, save, 4096) != 0;
    irq_restore(c);
    *bad_out = bad;
    return bad ? 1 : 0;
}

#ifndef SRAM_PROBE_HOST
/* X: 1 KB of "add r0, r0, #1" and a bx lr: 255 for a call */
static void make_code(volatile uint32_t *w, uint32_t words)
{
    for (uint32_t i = 0; i + 1 < words; i++) w[i] = 0xE2800001u;
    w[words - 1] = 0xE12FFF1Eu;
}
typedef uint32_t (*fn_t)(uint32_t);
/* calls fn n times, the instruction cache invalidated before each call (every fetch a line fill): the ticks */
static uint32_t time_cold(fn_t fn, uint32_t n, uint32_t *ret)
{
    uint32_t t0 = ticks(), r = 0;
    for (uint32_t i = 0; i < n; i++) { icache_inval(); r = fn(0); }
    *ret = r;
    return ticks() - t0;
}
#endif

#endif
