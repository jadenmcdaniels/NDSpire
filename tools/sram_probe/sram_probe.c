/* sram_probe.tns: OPT-IN, CX II only. Checks on the calculator, in one short run, that the on-chip SRAM pages
 * level 1 of M7 uses (src/core/sram/sram.c: 0xA4030000-33FFF, 0xA4024000-26FFF, 0xA403D000-3EFFF and the table page
 * 0xA402B000, the pages nothing had written in two CX II SRAM dumps; gpSP r19 uses the same) can be saved, written,
 * read back, executed from and put back, and that the mover itself (sram.c, the same code nds4nspire runs) maps a page
 * of this program onto one of them and back. handoff-2026-11-09/sram/RESEARCH.txt section 8 is the plan this follows
 * (parts R, W, X, M; H, holding the pages while the OS runs for a minute, is left to nds4nspire's own first runs).
 * Level 2 (0xA4008000-0xA4021FFF and its table page 0xA4022000, the boot loader's bytes): part L reads their CRC-32
 * against the dumps' (read only); H0 (review-sram1 N1) classifies each of the 27 and watches them, writing nothing,
 * while the OS runs exactly as in H, and excludes a page the OS changed or whose content nobody accounts for; W writes
 * and reads back each page not excluded (only pages exactly as in the dumps, and none at all when the watch did not run
 * or pass: review-sram1 P1), H holds a pattern in them for 5 s while the OS runs (interrupts on, the OS's
 * keypad line off: N2) and compares, and M2 has the mover map at level 2 with tables in the second table page, only
 * when level 2's plan needs no excluded page. The last line says which pages level 2 may use and why not (N3).
 *
 * Never touches 0xA4000000-0xA4007FFF (vectors, OS clock code, MMU table), 0xA4035000 (the clock switch's page),
 * 0xA403F000 (the top page) or any page outside the list: every write goes through sram.c's sram_guard
 * (sram_test_guard). Page tables: only through sram.c's mover in part M.
 *
 * The log nds4nspire_sram_probe.txt.tns is opened, appended and CLOSED before every step that could freeze, so the
 * last line on flash names the step a freeze happened in. The marker nds4nspire_sram_probe_running.tns is written
 * before the first SRAM write and removed after the last byte is back; if it is there at start, a run froze: the probe
 * touches nothing and says which step the log ends with. Interrupts (IRQ and FIQ) are off around every SRAM write.
 *
 * Host build (-DSRAM_PROBE_HOST): the same steps on a malloc'd stand-in with a fake clock; parts X and M are skipped
 * (64-bit host; the mover is tested by tests/suites/sram_map under qemu). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef SRAM_PROBE_HOST
#include <os.h>
#include <libndls.h>
#include "../../src/core/sram/sram.h"
#include "../../src/app/uikit.h"
#endif

#define MARKER "nds4nspire_sram_probe_running.tns"
#define LOG    "nds4nspire_sram_probe.txt.tns"
#define NPAGES1 10
#define NPAGES2 27
#define NPAGES (NPAGES1 + NPAGES2)
static uint32_t page_pa[NPAGES] = { 0xA402B000u, 0xA4030000u, 0xA4031000u, 0xA4032000u, 0xA4033000u,
                                    0xA4024000u, 0xA4025000u, 0xA4026000u, 0xA403D000u, 0xA403E000u };   /* (+ level 2's) */
/* level 2's pages as the boot loader leaves them (sram.c l2_crc_dumps: zlib's CRC-32 of 0xA4008000 + n x 4 KB) */
static const uint32_t l2_crc[NPAGES2] = {
    0x90e553c2u, 0xadf255f1u, 0x08b68ba4u, 0x759984d8u, 0x1d280356u, 0xb91d8da8u, 0x5b28c57bu, 0xd97ce95bu,
    0x12aa274bu, 0x881b2a31u, 0x78778ddeu, 0x1612edbdu, 0x9b2f84b9u, 0x032100bbu, 0xc6074b1au, 0x38b16ad6u,
    0x94a1dcecu, 0x1e61b117u, 0x9784e60bu, 0x24025774u, 0x318197cbu, 0xfdfd3980u, 0x166934e7u, 0xe77f2463u,
    0x98d56685u, 0x27b0fddfu, 0xa963fddau };
static uint32_t crc4k(const volatile uint8_t *p)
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
static const char *hold_path = "nds4nspire_sram_probe_hold.tmp.tns";

/* the screen (calculator): the main program's display path for its text pages (lcd_init(SCR_320x240_565), a 320x240
 * RGB565 frame drawn with src/app/uikit.c's fonts, lcd_blit), from the first line to the key at the end; the OS's
 * hardware cursor (the PL111's, the pointer the touchpad moves) parked off the panel and switched off as the main
 * program does (src/app/dev/nspire_os.c nspire_os_hw_note_start / after_os_time), both put back at the end */
static void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#ifndef SRAM_PROBE_HOST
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
    uk_text(12, 18, "NDSPIRE SRAM PROBE", &uk_font_bold, 0x0000);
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
}

#ifdef SRAM_PROBE_HOST
static uint8_t *fake;
static uint32_t now;
static __attribute__((unused)) uint32_t ticks(void) { return now += 50; }
static volatile uint32_t *P(uint32_t pa) { return (volatile uint32_t *) (void *) (fake + (pa - 0xA4000000u)); }
static int guard(uint32_t pa, uint32_t len) { return pa >= 0xA4008000u && pa + len <= 0xA403F000u && (pa & ~0xFFFu) != 0xA4035000u; }
/* (host checks of H0 and H, argv[3]: the stand-in's level 2 pages hold the boot loader's kind of bytes, text, and are
 * the dumps (L passes) unless argv[4] is "undumped"; then "blank" zeroes 0xA4014000 and "fill" puts noise into
 * 0xA4009000 after the dumps' CRCs were taken, "text" puts other text into 0xA4015000, "os" has the stand-in OS change
 * a word of 0xA4012000 in H0's time and "osh" in H's only, "nowatch" finds no OS sleep, "watchfail" has H0's file
 * write fail, "stop" holds ESC in the start's countdown) */
enum { HM_NONE, HM_TEXT, HM_FILL, HM_OS, HM_OSH, HM_BLANK, HM_NOWATCH, HM_WATCHFAIL, HM_STOP };
static int host_mode, host_dumped = 1;
static uint32_t host_crc[NPAGES2];
static uint32_t dump_crc(int n) { return host_dumped ? host_crc[n] : l2_crc[n]; }
static const char *os_sleep_find(void) { return host_mode == HM_NOWATCH ? "no OS sleep (host check)" : 0; }
static uint32_t host_sleeps;   /* ("osh": the change in H's time only, after H0's 3,000 sleeps) */
static void os_sleep_once(void) { if (host_mode == HM_OS || (host_mode == HM_OSH && ++host_sleeps > 3000)) fake[0x12000 + 64]++; }
static uint32_t keypad_retaken;
static void keypad_off(void) { }
static void keypad_keep_off(void) { }
static void keypad_back(void) { }
static int timer_mode = 1;
static uint32_t tick_hz = 32768;   /* (the stand-in's ticks) */
static uint32_t tcc_at;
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
static uint32_t dump_crc(int n) { return l2_crc[n]; }
/* sram.c's sram_core_on asks the JIT for regions: the probe's part M2 gives its own (level 2: max 2) */
static sram_region_t m2_rg[3];
static int m2_n;
void jit_sram_regions(void *ctx, sram_region_t *out, int *n, int max)
{
    (void) ctx;
    *n = 0;
    for (int k = 0; k < m2_n && max >= 2; k++) out[(*n)++] = m2_rg[k];
}
static int marker_hook(int on) { (void) on; return 1; }   /* (the probe's own marker is on flash since step W) */
#endif

static uint32_t sum4k(volatile const uint32_t *p)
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
/* H0 (review-sram1 N1): each of level 2's pages by what it holds. boot: as in the two dumps (the boot loader's code and
 * data, RESEARCH 2.3; written again at every boot, read by nobody after it as far as the dumps, the OS's USB code and
 * Ndless show), blank: one byte value throughout, fill: no byte value more than 64 times and at least 240 of them (the
 * power-on pattern, or compressed or encrypted data), STRUCTURED: anything else. Only boot pages are written
 * (review-sram1 P1): blank is also what zeroed live data looks like, fill also what packed data looks like, so neither
 * says who owns the page; the mover never uses a page that is not as in the dumps either. */
enum { PG_BOOT, PG_BLANK, PG_FILL, PG_STRUCT };
static const char *const pg_name[4] = { "boot (as in the dumps)", "blank", "fill (never written)", "STRUCTURED (unknown content)" };
static int page_class(const volatile uint8_t *p, uint32_t crc, uint32_t dump_crc)
{
    static uint16_t hist[256];
    uint32_t distinct = 0, most = 0;
    if (crc == dump_crc) return PG_BOOT;
    memset(hist, 0, sizeof hist);
    for (uint32_t i = 0; i < 4096; i++) hist[p[i]]++;
    for (int b = 0; b < 256; b++) { distinct += hist[b] != 0; if (hist[b] > most) most = hist[b]; }
    return most == 4096 ? PG_BLANK : distinct >= 240 && most <= 64 ? PG_FILL : PG_STRUCT;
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

int main(int argc, char **argv)
{
    static uint8_t save[4096];
    uint32_t bad = 0, sums_before[NPAGES], sums_after[NPAGES];
#ifdef SRAM_PROBE_HOST
    if (argc > 1) marker_path = argv[1];
    if (argc > 2) log_path = argv[2];
    fake = (uint8_t *) calloc(1, 0x40000);
    if (!fake) return 1;
    {
        static const char *const names[] = { "none", "text", "fill", "os", "osh", "blank", "nowatch", "watchfail", "stop" };
        for (int k = 0; argc > 3 && k < 9; k++) if (!strcmp(argv[3], names[k])) host_mode = k;
        host_dumped = !(argc > 4 && !strcmp(argv[4], "undumped"));
        for (int i = 0; i < 27 * 4096; i++) fake[0x8000 + i] = (uint8_t) "mf-data{validated} launching <%s> image "[i % 40];
        for (int n = 0; n < NPAGES2; n++) host_crc[n] = crc4k(fake + 0x8000 + 0x1000u * n);
    }
    if (host_mode == HM_TEXT)
        for (int i = 0; i < 4096; i++) fake[0x15000 + i] = (uint8_t) "some other structured text "[i % 27];
    if (host_mode == HM_FILL) {
        uint32_t x = 2463534242u;
        for (int i = 0; i < 4096; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; fake[0x9000 + i] = (uint8_t) (x >> 24); }
    }
    if (host_mode == HM_BLANK) memset(fake + 0x14000, 0, 4096);
    if (host_mode == HM_WATCHFAIL) hold_path = "/nonexistent-dir/nds4nspire_sram_probe_hold.tmp.tns";
#else
    if (!is_cx2) { show_msgbox("ndspire sram probe", "This needs a TI-Nspire CX II."); return 0; }
    /* the log, the marker and part H's file beside the probe: argv[0] is its path (Ndless); a relative name would land
     * in the documents' root (the OS's current folder), as the first run on the calculator showed */
    if (argc > 0 && argv[0] && strrchr(argv[0], '/')) {
        int d = (int) (strrchr(argv[0], '/') - argv[0]);
        snprintf(log_buf, sizeof log_buf, "%.*s/%s", d, argv[0], LOG);
        snprintf(marker_buf, sizeof marker_buf, "%.*s/%s", d, argv[0], MARKER);
        snprintf(hold_buf, sizeof hold_buf, "%.*s/nds4nspire_sram_probe_hold.tmp.tns", d, argv[0]);
        log_path = log_buf; marker_path = marker_buf; hold_path = hold_buf;
    }
#endif
    FILE *m = fopen(marker_path, "rb");
    if (m) {
        fclose(m);
        logf_("status previous_run_did_not_end_nothing_touched (the line before this one names the step it froze in)");
#ifndef SRAM_PROBE_HOST
        show_msgbox("ndspire sram probe", "A previous run did not end (the calculator froze). Nothing was touched. "
                    "Send nds4nspire_sram_probe.txt.tns to the PC; delete the marker file to try again.");
#endif
        return 0;
    }
    remove(log_path);
    logf_("nds4nspire sram probe, level 1 and level 2 pages (src/core/sram/sram.c)");
    /* the start (calculator run6 froze here, after the title line: see screen_wait_end): the question in the OS's own
     * dialog first, nothing of ours before it; then the screen; each step logged (closed on flash) before it starts */
    /* only calls proven on a calculator before the first R line (the rule after run6): the
     * one-button OS message (the main program's start messages, tns_main.c:32/:38, platform_nspire.c:429), the
     * screen as the main program sets it up, then 5 s to hold ESC, read from the keypad's word and timed by the CPU */
    logf_("start: the OS's one-button message next");
#ifndef SRAM_PROBE_HOST
    show_msgbox("ndspire sram probe", "An opt-in check of the on-chip memory pages, about 15 s. Back up your documents "
                "to the PC first. Nothing on USB; don't press keys while it works. OK starts it. To stop: hold ESC "
                "after pressing OK.");
#else
    host_esc = host_mode == HM_STOP;
#endif
    logf_("start: OK; the OS's pointer parked and lcd_init next");
    if (!screen_start()) {
        logf_("status stopped_at_the_start_nothing_written (lcd_init failed)");
        screen_end();   /* (the OS's pointer as it was) */
#ifdef SRAM_PROBE_HOST
        free(fake);
#endif
        return 0;
    }
    logf_("start: screen drawn; 5 s to hold ESC next");
    if (countdown_stop()) {
        logf_("status stopped_at_the_start_nothing_written (ESC held)");
        screen_end();
#ifdef SRAM_PROBE_HOST
        free(fake);
#endif
        return 0;
    }
    logf_("start: no ESC, going on");
    nlines = 0;
    screen_line("R: the page table (reads only)");
    for (int n = 0; n < NPAGES2; n++) page_pa[NPAGES1 + n] = 0xA4008000u + 0x1000u * n;

    /* R: reads only */
#ifndef SRAM_PROBE_HOST
    {
        const volatile uint32_t *t = (const volatile uint32_t *) ttb();
        void *blk = malloc(64 * 1024);   /* (review-sram1 finding 15: a heap block's megabyte: where the JIT's arena goes) */
        uint32_t own = (uint32_t) (uintptr_t) main, heap = (uint32_t) (uintptr_t) blk, c1, c3, c10;
        __asm__ volatile ("mrc p15, 0, %0, c1, c0, 0" : "=r" (c1));    /* control (read only) */
        __asm__ volatile ("mrc p15, 0, %0, c3, c0, 0" : "=r" (c3));    /* domain access */
        __asm__ volatile ("mrc p15, 0, %0, c10, c0, 0" : "=r" (c10));  /* TLB lockdown (finding 9's case) */
        logf_("R ttb %08x sram_entry %08x own_mb %03x:%08x heap_mb %03x:%08x record_magic %08x %08x %08x", (unsigned) ttb(),
              (unsigned) t[0xA40], (unsigned) (own >> 20), (unsigned) t[own >> 20], (unsigned) (heap >> 20),
              (unsigned) (blk ? t[heap >> 20] : 0), (unsigned) *(volatile uint32_t *) 0xA402BC00u,
              (unsigned) *(volatile uint32_t *) 0xA402BE00u, (unsigned) *(volatile uint32_t *) 0xA402B800u);
        logf_("R cp15 control %08x domains %08x tlb_lockdown %08x", (unsigned) c1, (unsigned) c3, (unsigned) c10);
        free(blk);
        uint32_t tables = 0;
        for (uint32_t i = 0; i < 4096; i++) {
            uint32_t e = t[i], b = e & ((e & 3) == 1 ? 0xFFFFFC00u : 0xFFFFF000u);
            if (((e & 3) == 1 || (e & 3) == 3) && b >= 0xA4000000u && b < 0xA4040000u) {
                logf_("R entry %03x has a table in the SRAM at %08x", (unsigned) i, (unsigned) b);
                tables++;
            }
        }
        if (ttb() != 0xA4004000u || (t[0xA40] & 0xFFF00003u) != 0xA4000002u || !((t[0xA40] >> 10) & 3) || tables) {
            logf_("status not_as_expected_nothing_written");
            screen_line("Not as expected: nothing written.");
            screen_wait_end("NOT AS EXPECTED");
            screen_end();
            return 0;
        }
    }
#endif
    for (int n = 0; n < NPAGES; n++) sums_before[n] = sum4k(P(page_pa[n]));
    /* L: level 2's pages against the dumps' CRC-32 (read only): equal = nothing wrote them since the boot loader */
    screen_line("L: level 2's pages, read only");
    int l2_same = 0;
    for (int n = 0; n < NPAGES2; n++) {
        uint32_t c = crc4k((const volatile uint8_t *) P(0xA4008000u + 0x1000u * n));
        if (c == dump_crc(n)) l2_same++;
        else logf_("L %08x crc %08x, the dumps' %08x: DIFFERS", (unsigned) (0xA4008000u + 0x1000u * n), (unsigned) c,
                   (unsigned) dump_crc(n));
    }
    logf_("L level 2: %d of %d pages as in the dumps", l2_same, NPAGES2);
    /* review-sram1 L2-5: said before any write */
    logf_("note: parts W, H and M2 also write level 2's 27 pages (0xA4008000-0xA4022FFF, the boot loader's bytes), "
          "each put back with interrupts off");

    /* the marker, closed, before the first SRAM write */
    m = fopen(marker_path, "wb");
    if (!m) {
        logf_("status cannot_write_marker_nothing_written");
#ifndef SRAM_PROBE_HOST
        screen_line("No marker file: nothing written.");
        screen_wait_end("NOTHING WRITTEN");
        screen_end();
#endif
        return 1;
    }
    fputs("nds4nspire sram probe running: if this file is here at start, the last run froze\n", m);
    fflush(m);
    fclose(m);
#ifndef SRAM_PROBE_HOST
    timer_start();
    last_raw = T1(0x04);
    if (timer_mode) {
        uint32_t loops = 4000000u, a = ticks(), b;
        __asm__ volatile ("1: subs %0, %0, #1\n\tbne 1b" : "+r" (loops) : : "cc");
        b = ticks();
        tick_hz = (b - a) / 16u * cpu_mhz();   /* ticks in 16M cycles at cpu_mhz MHz */
        if (tick_hz < 1000u || tick_hz > 100000000u) tick_hz = 0;
    }
    logf_("R timer %s (control %08x, %u Hz by the CPU's clock at %u MHz)", timer_name(), (unsigned) saved_control,
          (unsigned) tick_hz, (unsigned) cpu_mhz());
#endif

    /* H0 (review-sram1 N1): before any write, level 2's 27 pages read and classified, the OS let run exactly as in H
     * (the same sleeps, the file written and deleted) with nothing written, the pages read again: a page the OS
     * changed meanwhile, or one whose content nobody accounts for, is excluded: W, H and M2 never write it and level 2
     * may not use it (the last line). Without the OS's sleep: not run, and neither is H. */
    static uint8_t excl[NPAGES2];
    int h0ok = -1, nexcl = 0;
    const char *nos = os_sleep_find(), *h0fault = 0;
    if (nos) logf_("H0 level 2 watch not run: %s", nos);
    else {
        static int cls[NPAGES2];
        static uint32_t crc0[NPAGES2];
        struct os_time o;
        screen_line("H0: watching 27 pages, OS runs 5 s");
        logf_("H0 level 2 watch next (nothing written: the 27 pages read, the OS's own sleeps for 5 s and a file as in H, "
              "read again)");
        for (int n = 0; n < NPAGES2; n++) {
            const volatile uint8_t *pg = (const volatile uint8_t *) P(page_pa[NPAGES1 + n]);
            flush_range((const void *) pg, 4096);
            crc0[n] = crc4k(pg);
            cls[n] = page_class(pg, crc0[n], dump_crc(n));
        }
        os_time_run(&o);
        for (int n = 0; n < NPAGES2; n++) {
            const volatile uint8_t *pg = (const volatile uint8_t *) P(page_pa[NPAGES1 + n]);
            flush_range((const void *) pg, 4096);
            int changed = crc4k(pg) != crc0[n];
            excl[n] = changed || cls[n] != PG_BOOT;   /* (review-sram1 P1: only the boot loader's own bytes are written) */
            nexcl += excl[n];
            logf_("H0 %08x %s, %s%s", (unsigned) page_pa[NPAGES1 + n], pg_name[cls[n]],
                  changed ? "CHANGED BY THE OS" : "unchanged", excl[n] ? ": EXCLUDED" : "");
        }
        h0fault = os_time_fault(&o);
        h0ok = !h0fault;
        logf_("H0 level 2 watch: %s%s (%d of %d pages usable; %u OS sleeps in %u ticks, the keypad line taken back %u "
              "times; the file written %s, deleted %s)", h0ok ? "ok" : "FAILED: ", h0fault ? h0fault : "",
              NPAGES2 - nexcl, NPAGES2, (unsigned) o.sleeps, (unsigned) o.ticks, (unsigned) keypad_retaken,
              o.fok ? "ok" : "FAILED", o.dok ? "ok" : "FAILED");
    }

    /* review-sram1 P1: no level 2 page is written unwatched: when the watch did not run or did not pass, all 27 are
     * excluded (W skips them, H does not run) */
    if (h0ok != 1) {
        for (int n = 0; n < NPAGES2; n++) { nexcl += !excl[n]; excl[n] = 1; }
        logf_("H0: the watch %s: level 2's 27 pages excluded, none written", h0ok < 0 ? "did not run" : "did not pass");
    }

    /* W: each page (H0's excluded ones skipped) */
    screen_line("W: writing the pages, each put back");
    int wfail = 0;
    for (int n = 0; n < NPAGES && !wfail; n++) {   /* (review-sram1 finding 15: stop at the first that fails) */
        if (n >= NPAGES1 && excl[n - NPAGES1]) {
            logf_("W %08x skipped (excluded in H0)", (unsigned) page_pa[n]);
            continue;
        }
        logf_("W %08x next", (unsigned) page_pa[n]);
        int r = page_test(page_pa[n], save, &bad);
        logf_("W %08x %s (%u words wrong)", (unsigned) page_pa[n], r == 0 ? "ok" : r < 0 ? "REFUSED" : "WRONG", (unsigned) bad);
        wfail |= r != 0;
    }

    /* H (review-sram1 L2-2): level 2's pages that H0 kept hold a pattern while the OS runs, exactly as in H0: about 5 s
     * of the OS's own sleeps (TCC_Sleep with interrupts on, as the frontend's OS time; its keypad line off: N2), and a
     * file written and deleted in the middle (the file system's code runs too); compared, put back. Without the OS's
     * sleep (another OS): not run. */
    int hok = -1;
    uint32_t hbad = 0, hpages = 0;
    const char *hfault = 0;
    static uint8_t hsave[NPAGES2][4096];
    if (!wfail && h0ok != 1) logf_("H level 2 hold not run: %s", nos ? nos : "the watch did not pass");
    if (!wfail && h0ok == 1) screen_line("H: holding the pages, the OS runs 5 s");
    if (!wfail && h0ok == 1) {
        uint32_t c;
        struct os_time o;
        logf_("H level 2 hold next (the OS's own sleeps for 5 s, TCC_Sleep at %08x; a file written and deleted meanwhile)",
              (unsigned) tcc_at);
        c = irq_off();
        for (int n = 0; n < NPAGES2; n++) {
            volatile uint32_t *p = P(page_pa[NPAGES1 + n]);
            if (excl[n]) continue;
            if (!guard(page_pa[NPAGES1 + n], 4096)) { hbad++; continue; }
            flush_range((const void *) p, 4096);
            memcpy(hsave[n], (const void *) p, 4096);
            for (uint32_t i = 0; i < 1024; i++) p[i] = (i * 0x9E3779B1u) ^ page_pa[NPAGES1 + n] ^ 0x5A5A5A5Au;
            flush_range((const void *) p, 4096);
            hpages++;
        }
        irq_restore(c);
        os_time_run(&o);
        c = irq_off();
        for (int n = 0; n < NPAGES2; n++) {
            volatile uint32_t *p = P(page_pa[NPAGES1 + n]);
            if (excl[n] || !guard(page_pa[NPAGES1 + n], 4096)) continue;
            flush_range((const void *) p, 4096);
            for (uint32_t i = 0; i < 1024; i++) hbad += p[i] != ((i * 0x9E3779B1u) ^ page_pa[NPAGES1 + n] ^ 0x5A5A5A5Au);
            memcpy((void *) p, hsave[n], 4096);
            flush_range((const void *) p, 4096);
        }
        irq_restore(c);
        hfault = os_time_fault(&o);
        hok = hbad == 0 && !hfault;
        logf_("H level 2 hold: %s%s (%u words changed in %u pages; %u OS sleeps in %u ticks, the keypad line taken back %u "
              "times; the file written %s, deleted %s)", hok ? "ok" : hbad ? "CHANGED" : "FAILED: ", hbad || !hfault ? "" : hfault,
              (unsigned) hbad, (unsigned) hpages, (unsigned) o.sleeps, (unsigned) o.ticks, (unsigned) keypad_retaken,
              o.fok ? "ok" : "FAILED", o.dok ? "ok" : "FAILED");
    }

    /* level 2's plan (the mover's own list, sram.c: its 26 pages and the table page 0xA4022000) against H0's exclusions */
    int plan_ok = 1;
    char plan_need[160] = "";
    for (int n = 0; n < NPAGES2; n++) {
        int used = n == NPAGES2 - 1;   /* (0xA4022000: level 2's table page) */
#ifndef SRAM_PROBE_HOST
        for (int k = SRAM_PAGES1; k < SRAM_PAGES && !used; k++) used = sram_test_page(k) == page_pa[NPAGES1 + n];
#else
        used = 1;
#endif
        if (used && excl[n]) {
            plan_ok = 0;
            if (strlen(plan_need) < sizeof plan_need - 10)
                snprintf(plan_need + strlen(plan_need), sizeof plan_need - strlen(plan_need), " %08x", (unsigned) page_pa[NPAGES1 + n]);
        }
    }

    int xok = -1, mok = -1, m2ok = -1;
#ifndef SRAM_PROBE_HOST
    /* X: code run from an SRAM page at its own (1:1, write-through cached) address, and the same from SDRAM */
    if (!wfail) screen_line("X: code from the on-chip memory");
    if (!wfail) {
        uint32_t pa = 0xA4030000u, c, r1 = 0, r2 = 0, tx, ts;
        volatile uint32_t *p = P(pa);
        uint32_t *sd = (uint32_t *) malloc(8192), *sda = (uint32_t *) (((uintptr_t) sd + 4095) & ~(uintptr_t) 4095);
        logf_("X %08x next", (unsigned) pa);
        if (sd && guard(pa, 1024)) {
            c = irq_off();
            flush_range((const void *) p, 1024);
            memcpy(save, (const void *) p, 1024);
            make_code(p, 256);
            make_code(sda, 256);
            clean_range((const void *) p, 1024);
            clean_range(sda, 1024);
            icache_inval();
            tx = time_cold((fn_t) (uintptr_t) pa, 256, &r1);
            ts = time_cold((fn_t) (void *) sda, 256, &r2);
            memcpy((void *) p, save, 1024);
            flush_range((const void *) p, 1024);
            icache_inval();
            irq_restore(c);
            xok = r1 == 255 && r2 == 255 && !memcmp((const void *) p, save, 1024);
            /* 256 calls x 32 lines: ticks of the timer 0x900C0000 at the rate the R timer line says (about 10 MHz on the
             * a CX II); X and M compare two counts of the same timer */
            logf_("X %s: results %u %u; 256 cold calls of 1 KB: SRAM %u ticks, SDRAM %u ticks", xok ? "ok" : "WRONG",
                  (unsigned) r1, (unsigned) r2, (unsigned) tx, (unsigned) ts);
        } else logf_("X skipped (no memory or refused)");
        free(sd);
    }
    /* M: the mover maps mpage (this program's own page, filled with code) onto the first SRAM page and back */
    if (!wfail && xok == 1) screen_line("M: the mover, one page");
    /* (two heap pages aligned at run time, so that the moved page holds nothing but this code: the image's own base
     * is not on a page boundary, so a page of .data could share its page with variables written meanwhile) */
    uint32_t *mraw = (uint32_t *) malloc(3 * 4096), *mpage = (uint32_t *) (((uintptr_t) mraw + 4095) & ~(uintptr_t) 4095);
    if (!wfail && xok == 1 && mraw) {
        /* (dynamic: the rewrite below changes it through the mapping, as the JIT changes its arena: review-sram1
         * finding 5; a static page would read as "CHANGED by someone else" at the stop) */
        sram_region_t rg = { (uint32_t) (uintptr_t) mpage, 4096, 1, 1 };
        uint32_t r1 = 0, r2 = 0, tm, tn;
        make_code(mpage, 256);
        make_code(mpage + 1024, 256);   /* (its twin in the next page, not moved) */
        clean_range(mpage, 8192);
        icache_inval();
        sram_set_marker(marker_hook);
        logf_("M map %08x next (onto the hot stretch's first SRAM page, 0xA4032000)", (unsigned) rg.va);
        int e = sram_enable(&rg, 1);
        logf_("M %s", sram_state());
        if (!e) {
            uint32_t c = irq_off();
            tm = time_cold((fn_t) (void *) mpage, 256, &r1);
            tn = time_cold((fn_t) (void *) (mpage + 1024), 256, &r2);
            irq_restore(c);
            logf_("M called through the mapping: results %u %u; 256 cold calls: moved %u ticks, not moved %u ticks",
                  (unsigned) r1, (unsigned) r2, (unsigned) tm, (unsigned) tn);
            /* the JIT's case: a word of code rewritten through the moved page's own address with jit_write_code's
             * sequence (src/core/jit/jit.c: clean the D-line by address, drain, invalidate the I-line by address),
             * then run: 256 if the new word is the one that runs */
            uint32_t r3 = 0, a = (uint32_t) (uintptr_t) mpage;
            logf_("M rewrite next");
            mpage[0] = 0xE2800002u;   /* add r0, r0, #2 */
            __asm__ volatile ("mcr p15, 0, %0, c7, c10, 1" : : "r" (a) : "memory");
            __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" : : "r" (0) : "memory");
            __asm__ volatile ("mcr p15, 0, %0, c7, c5, 1" : : "r" (a) : "memory");
            r3 = ((fn_t) (void *) mpage)(0);
            logf_("M rewritten word %s (result %u)", r3 == 256 ? "ran" : "DID NOT RUN", (unsigned) r3);
            r1 = r3 == 256 ? r1 : 0;
            logf_("M undo next");
            sram_stop();
            logf_("M %s", sram_state());
            mok = r1 == 255 && r2 == 255 && strstr(sram_state(), "hot stretch was on (4 KB") != 0 &&
                  mpage[0] == 0xE2800002u;   /* (the rewritten word came back to normal memory with the page) */
        } else mok = 0;
    }
    /* M2: the mover at level 2 (after part M passed and level 2's pages read as the dumps): the hot stretch's mapping
     * takes the code page (its level 1 page), the dynamic mapping three heap pages a megabyte apart, so that two of
     * its tables go into the second table page 0xA4022000 and its pages onto level 2's (0xA4011000 up); a word written
     * through each mapped heap page comes back to normal memory at the stop */
    uint8_t *hraw = mok == 1 && hok == 1 && h0ok == 1 && plan_ok && l2_same == NPAGES2 ? (uint8_t *) malloc((3u << 20) + 2 * 4096) : 0;
    if (hraw) screen_line("M2: the mover at level 2");
    if (hraw) {
        uint32_t *code = mpage, base = ((uint32_t) (uintptr_t) hraw + 4095) & ~4095u, r1 = 0, ok = 1;
        sram_region_t rg = { (uint32_t) (uintptr_t) code, 4096, 1, 1 };
        for (int k = 0; k < 3; k++) {
            uint32_t a = base + ((uint32_t) k << 20);   /* (three pages a megabyte apart: three megabytes) */
            memset((void *) (uintptr_t) a, 0x40 + k, 4096);
            m2_rg[k] = (sram_region_t) { a, 4096, 1, 1 };
        }
        m2_n = 3;
        make_code(code, 256);
        clean_range(code, 4096);
        for (int k = 0; k < 3; k++) clean_range((const void *) (uintptr_t) m2_rg[k].va, 4096);
        icache_inval();
        nds_sram = 2;
        logf_("M2 map next (level 2: the code page, then 3 heap pages %08x %08x %08x)", (unsigned) m2_rg[0].va,
              (unsigned) m2_rg[1].va, (unsigned) m2_rg[2].va);
        int e = sram_enable(&rg, 1);
        int e2 = e ? -1 : sram_core_on((void *) 1);
        logf_("M2 %s", sram_state());
        if (!e && !e2) {
            uint32_t c = irq_off();
            uint32_t t2 = time_cold((fn_t) (void *) code, 16, &r1);
            irq_restore(c);
            for (int k = 0; k < 3; k++) {
                volatile uint32_t *w = (volatile uint32_t *) (uintptr_t) m2_rg[k].va;
                ok &= w[1] == (0x40u + (uint32_t) k) * 0x01010101u;
                w[2] = 0xC0DE0000u + (uint32_t) k;   /* (through the mapping: the SRAM copy) */
            }
            logf_("M2 called through the mapping: result %u (%u ticks); the heap pages read %s", (unsigned) r1,
                  (unsigned) t2, ok ? "as written" : "WRONG");
            logf_("M2 undo next");
            sram_core_off();
            sram_stop();
            logf_("M2 %s", sram_state());
            for (int k = 0; k < 3; k++)
                ok &= ((volatile uint32_t *) (uintptr_t) m2_rg[k].va)[2] == 0xC0DE0000u + (uint32_t) k;
            m2ok = ok && r1 == 255 && strstr(sram_state(), "arena was on (12 KB") != 0 && strstr(sram_state(), "level 2") != 0;
        } else {
            sram_core_off();
            sram_stop();
            m2ok = 0;
        }
        nds_sram = 0;
        m2_n = 0;
    } else if (mok == 1) logf_("M2 skipped (%s)", h0ok != 1 ? "part H0 did not pass" : !plan_ok ? "level 2's plan needs a page H0 "
                                "excluded" : hok != 1 ? "part H did not pass" : l2_same != NPAGES2 ?
                                "level 2's pages are not as in the dumps" : "no 3 MB free");
    free(hraw);
    free(mraw);
    timer_stop();
#endif
    int same = 1, nwatched = 0;
    for (int n = 0; n < NPAGES; n++) {   /* (the pages H0 excluded were never written: what the OS did there is not ours) */
        if (n >= NPAGES1 && excl[n - NPAGES1]) continue;
        sums_after[n] = sum4k(P(page_pa[n]));
        same &= sums_after[n] == sums_before[n];
        nwatched++;
    }
    logf_("restore: the %d pages %s", nwatched, same ? "hold their bytes from before the run" : "DIFFER from before the run");
    remove(marker_path);   /* only after every byte is back */
    logf_("status %s write %s code %s mover %s", !wfail && same && xok != 0 && mok != 0 ? "ok" : "FAILED",
          wfail ? "FAILED" : "ok", xok < 0 ? "not_run" : xok ? "ok" : "FAILED", mok < 0 ? "not_run" : mok ? "ok" : "FAILED");
    /* level 2's own line (review-sram1 N1, N3): which pages it may use, and the first reason it may not, named */
    char why[240] = "";
    int l2ok = l2_same == NPAGES2 && h0ok == 1 && plan_ok && hok == 1 && m2ok != 0 && same;
    if (l2_same != NPAGES2) snprintf(why, sizeof why, "%d of %d pages not as in the dumps (the L lines)", NPAGES2 - l2_same, NPAGES2);
    else if (h0ok < 0) snprintf(why, sizeof why, "the watch did not run: %s", nos ? nos : "?");
    else if (!h0ok) snprintf(why, sizeof why, "the watch failed: %s (the H0 line)", h0fault);
    else if (!plan_ok) snprintf(why, sizeof why, "level 2's plan needs the excluded page(s)%s (the H0 lines)", plan_need);
    else if (hok < 0) snprintf(why, sizeof why, "the hold did not run (%s)", wfail ? "W failed" : "?");
    else if (!hok && hbad) snprintf(why, sizeof why, "the hold: %u words changed (the H line)", (unsigned) hbad);
    else if (!hok) snprintf(why, sizeof why, "the hold: %s (the H line)", hfault ? hfault : "?");
    else if (m2ok == 0) snprintf(why, sizeof why, "the mover at level 2 failed (the M2 lines)");
    else if (!same) snprintf(why, sizeof why, "the pages differ from before the run (the restore line)");
    logf_("level2 %s: %d of %d pages usable%s%s; pages %s watch %s hold %s mover2 %s", l2ok ? "ok" : "no", NPAGES2 - nexcl,
          NPAGES2, l2ok ? "" : "; ", why, l2_same == NPAGES2 ? "as_dumped" : "DIFFER",
          h0ok < 0 ? "not_run" : !h0ok ? "FAILED" : nexcl ? "EXCLUDED" : "ok",
          hok < 0 ? "not_run" : hok ? "ok" : hbad ? "CHANGED" : "FAILED", m2ok < 0 ? "not_run" : m2ok ? "ok" : "FAILED");
    {
        char t[64];
        int all = !wfail && same && xok != 0 && mok != 0;
        snprintf(t, sizeof t, "Level 1 %s, level 2 %s", all ? "ok" : "FAILED", l2ok ? "ok" : "no");
        screen_line(t);
        if (!l2ok) {   /* (the reason, cut to the screen's width: the log has it whole) */
            snprintf(t, sizeof t, "%.40s", why);
            screen_line(t);
        }
        screen_line("Send nds4nspire_sram_probe.txt.tns");
        screen_line("(beside this program) to the PC.");
        screen_wait_end(all ? "STATUS OK" : "STATUS FAILED");
        screen_end();
    }
#ifdef SRAM_PROBE_HOST
    free(fake);
#endif
    return 0;
}
