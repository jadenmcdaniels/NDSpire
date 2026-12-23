/* The autotest's own 396 MHz with the cable in (clock=set396). The OS lowers a CX II to 288 MHz on USB power, and the
 * soft detach does not change its mind (2026-12-22: 5 minutes at 288 with the data lines off). This does the switch as
 * the OS does, with the frontend's code (clock_switch_nspire.S, run from the on-chip SRAM while normal memory sleeps).
 *
 * The frontend only ever starts from 396 MHz and keeps memory controller register 0x74 as it was. The OS writes it for
 * the speed it goes to (its code at 0xA40016F4: 0x74 from its caller, 0x1C always 0x502): 0x55 at 396 MHz, 0x11 at 32.
 * So here it is 0x55 on the way up, and what the OS had on the way back. */
#include <libndls.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "autotest_clock.h"

#define REG(a) (*(volatile uint32_t *) (a))
#define CLOCK      0x90140030u
#define PMU_CMD    0x90140020u
#define MEMC_STATE 0x90120004u
#define MEMC_1C    0x9012001Cu
#define MEMC_74    0x90120074u
#define T2(off)    REG(0x900D0000u + (off))
#define LCD_BASE   0xC0000010u
#define LCD_NOW    0xC000002Cu
#define SWITCH_AT  ((uint8_t *) 0xA4035000)   /* the frontend's place for it, put back after (nspire_clock.c) */
#define OS_LCD_BYTES (320u * 240u * 2u)
extern const uint8_t clock_switch_code[], clock_switch_code_end[];

static uint32_t os_clock, os_74;   /* the OS's, while ours is on */
static int raised;

static void sync_code(void)
{
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4\n\tmcr p15, 0, %0, c7, c5, 0" : : "r" (0) : "memory");
}

/* 1 when the LCD reads the OS's buffer (on-chip: normal memory may sleep) */
static int lcd_on_chip(uint32_t os)
{
    if (os < 0xA8000000u || os + OS_LCD_BYTES > 0xA8040000u) return 0;
    REG(LCD_BASE) = os;
    for (uint32_t i = 0; i < 4000000u; i++) {   /* (a picture is 1/60 s) */
        uint32_t at = REG(LCD_NOW);
        if (at >= os && at < os + OS_LCD_BYTES) return 1;
    }
    return 0;
}

static const char *go(uint32_t mult, uint32_t timing, uint32_t os_lcd, uint32_t *result)
{
    static uint8_t saved[1024];
    uint32_t size = (uint32_t) (clock_switch_code_end - clock_switch_code), now = REG(CLOCK), lcd = REG(LCD_BASE);
    const char *why = NULL;
    *result = 0;
    if (size > sizeof saved) return "switch code too big";
    if ((now & 0x00FFFFFFu) != 0x020303u) return "clock register in an unknown mode";
    if ((REG(PMU_CMD) & ~0x100u) != 0x10000000u) return "power controller in an unknown state";
    if (REG(MEMC_1C) != 0x502u) return "memory timings not the known ones";
    if (REG(MEMC_STATE) & 0x400u) return "memory asleep";
    if (!lcd_on_chip(os_lcd)) why = "the LCD reads normal memory";
    else {
        uint32_t cpsr, off;
        __asm__ volatile ("mrs %0, cpsr\n\torr %1, %0, #0xC0\n\tmsr cpsr_c, %1" : "=r" (cpsr), "=r" (off) : : "memory");
        uint32_t control = T2(8), load = T2(0), speed = T2(0x80);
        T2(8) = 0;
        T2(0x80) = 0xA;   /* 32768 Hz: the switch's own time limit */
        memcpy(saved, SWITCH_AT, size);
        memcpy(SWITCH_AT, clock_switch_code, size);
        sync_code();
        *result = ((uint32_t (*)(uint32_t, uint32_t, uint32_t)) SWITCH_AT)(mult << 24, 1092, timing);
        memcpy(SWITCH_AT, saved, size);
        sync_code();
        T2(8) = 0;
        T2(0xC) = 1;
        T2(0x80) = speed;
        T2(8) = control & 0x7F;
        T2(0) = load;
        T2(8) = control;
        __asm__ volatile ("msr cpsr_c, %0" : : "r" (cpsr) : "memory");
        if (*result & 0xF00u) why = "a step of the switch failed";
    }
    REG(LCD_BASE) = lcd;
    return why;
}

static int near(uint32_t mhz, uint32_t want) { return mhz * 100 >= want * 99 && mhz * 100 <= want * 101; }
/* the register says what the CPU was measured at (a step that did not happen leaves it ahead), for the OS's switches */
static void register_true(uint32_t mhz)
{
    uint32_t m = (mhz + 6) / 12;
    if (m >= 20 && m <= 33 && near(mhz, m * 12) && REG(CLOCK) >> 24 != m) REG(CLOCK) = (REG(CLOCK) & 0x00FFFFFFu) | m << 24;
}

const char *autotest_clock_396(uint32_t os_lcd, uint32_t (*measured)(void), char *said, unsigned n)
{
    uint32_t r = 0, before = measured(), t74 = REG(MEMC_74), after = 0;
    const char *why = NULL;
    if (raised) return NULL;
    os_clock = REG(CLOCK);
    if (os_clock >> 24 != 24 || !near(before, 288)) why = "not at 288 MHz to start with";
    else if (t74 < 0x11 || t74 > 0x55) why = "memory timings not the known ones";
    else {
        os_74 = t74;
        raised = 1;
        /* (a step is sometimes not done in its time, seen at 300 and 312 MHz: again from where the CPU is) */
        for (int tries = 0; tries < 4; tries++) {
            why = go(33, 0x55, os_lcd, &r);
            after = measured();
            if (!why || (r & 0xF00u) != 0x200u) break;
            register_true(after);
        }
        if (!why && !near(after, 396)) why = "396 MHz not reached";
        if (why) { register_true(after); autotest_clock_back(os_lcd, measured); }
    }
    snprintf(said, n, "clock set %lu to %lu MHz, register %08lx, 74 %02lx to %02lx, switch %lx%s%s", (unsigned long) before,
             (unsigned long) after, (unsigned long) os_clock, (unsigned long) t74, (unsigned long) REG(MEMC_74),
             (unsigned long) r, why ? ": " : "", why ? why : "");
    return why;
}

/* back to the OS's speed; 0 when it could not (ours is then still on). Nothing to do when the OS switched since. */
int autotest_clock_back(uint32_t os_lcd, uint32_t (*measured)(void))
{
    if (!raised) return 1;
    for (int i = 0; i < 2; i++) {
        uint32_t r;
        if (REG(CLOCK) == os_clock && REG(MEMC_74) == os_74) { raised = 0; return 1; }
        /* (still at the OS's own speed after a switch that was refused, or its last write not made) */
        const char *why = go(os_clock >> 24, os_74, os_lcd, &r);
        uint32_t mhz = measured();
        if (!why && near(mhz, 288)) { raised = 0; return 1; }
        register_true(mhz);
    }
    return 0;
}
